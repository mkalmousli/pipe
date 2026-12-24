// Fixed resolver workers let a request leave getaddrinfo without leaving an unowned thread.
#include "net_internal.h"
#include <stdio.h>
#include <stdlib.h>
#ifndef _WIN32
#include <arpa/inet.h>
#endif

// A waiting request owns its job. A worker takes ownership if the running job is abandoned.
struct NetDnsJob {
    NetDnsJob *next;
    char host[254], service[6];
    struct addrinfo *result;
    bool running, done, abandoned;
};

static void *resolve_worker(void *arg)
{
    Http *h = arg;
    pthread_mutex_lock(&h->dns_lock);
    while (!h->stopping) {
        NetDnsJob *job = h->head;
        if (!job) {
            pthread_cond_wait(&h->dns_work, &h->dns_lock);
            continue;
        }
        h->head = job->next;
        if (!h->head) h->tail = NULL;
        h->queued--;
        job->running = true;
        pthread_mutex_unlock(&h->dns_lock);

        const struct addrinfo hints = {
            .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP,
            .ai_flags = AI_NUMERICSERV
        };
        struct addrinfo *result = NULL;
        if (getaddrinfo(job->host, job->service, &hints, &result)) result = NULL;

        pthread_mutex_lock(&h->dns_lock);
        if (job->abandoned) {
            pthread_mutex_unlock(&h->dns_lock);
            if (result) freeaddrinfo(result);
            free(job);
            pthread_mutex_lock(&h->dns_lock);
        } else {
            job->result = result;
            job->done = true;
            pthread_cond_broadcast(&h->dns_done);
        }
    }
    pthread_mutex_unlock(&h->dns_lock);
    return NULL;
}

void net_dns_start(Http *h)
{
    pthread_mutex_init(&h->dns_lock, NULL);
    cond_init(&h->dns_work);
    cond_init(&h->dns_done);
    while (h->worker_count < NET_DNS_WORKERS) {
        if (pthread_create(&h->workers[h->worker_count], NULL, resolve_worker, h)) break;
        h->worker_count++;
    }
}

void net_dns_stop(Http *h)
{
    pthread_mutex_lock(&h->dns_lock);
    h->stopping = true;
    pthread_cond_broadcast(&h->dns_work);
    pthread_mutex_unlock(&h->dns_lock);
    // At most NET_DNS_WORKERS lookups remain. NSS may block without a portable time limit.
    for (unsigned i = 0; i < h->worker_count; i++) pthread_join(h->workers[i], NULL);
    pthread_cond_destroy(&h->dns_work);
    pthread_cond_destroy(&h->dns_done);
    pthread_mutex_destroy(&h->dns_lock);
}

static void remove_job(Http *h, NetDnsJob *job)
{
    NetDnsJob *prev = NULL;
    NetDnsJob *it = h->head;
    while (it != job) {
        prev = it;
        it = it->next;
    }
    if (prev) prev->next = job->next;
    else h->head = job->next;
    if (h->tail == job) h->tail = prev;
    h->queued--;
}

HttpError net_resolve(Http *h, const NetUrl *url, NetWait *w, struct addrinfo **out)
{
    HttpError error = net_check(w);
    if (error) return error;
    char service[6];
    snprintf(service, sizeof(service), "%u", url->port);
    const struct addrinfo numeric = {
        .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP,
        .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV
    };
    struct in_addr ip4;
    if (strchr(url->host, ':') || inet_pton(AF_INET, url->host, &ip4) == 1) {
        if (getaddrinfo(url->host, service, &numeric, out)) return HTTP_DNS;
        return HTTP_OK;
    }

    NetDnsJob *job = NEW(NetDnsJob);
    memcpy(job->host, url->host, strlen(url->host) + 1);
    memcpy(job->service, service, strlen(service) + 1);
    pthread_mutex_lock(&h->dns_lock);
    if (!h->worker_count || h->queued == NET_DNS_QUEUE) {
        pthread_mutex_unlock(&h->dns_lock);
        free(job);
        return HTTP_DNS;
    }
    if (h->tail) h->tail->next = job;
    else h->head = job;
    h->tail = job;
    h->queued++;
    pthread_cond_signal(&h->dns_work);

    while (!job->done && !(error = net_check(w)))
        cond_wait_ns(&h->dns_done, &h->dns_lock, (u64)net_poll_ms(w) * 1000000);
    if (!job->done && job->running) {
        job->abandoned = true;
        pthread_mutex_unlock(&h->dns_lock);
        return error;
    }
    if (!job->done) remove_job(h, job);
    pthread_mutex_unlock(&h->dns_lock);
    *out = job->result;
    free(job);
    if (error) return error;
    return *out ? HTTP_OK : HTTP_DNS;
}
