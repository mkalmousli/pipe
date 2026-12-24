// The main thread's side: questions into the inbox, answers out of the outbox. Never waits for the worker.
#include "manager.h"
#include <stdlib.h>

const XTune x_default_tune = {.ready_ms = 120000, .op_ms = 45000, .full_ms = 180000, .probe_ms = 240000,
                              .grace_ms = 5000, .backoff_ms = 250, .check_s = 6 * 3600, .broken_s = 600};

Extract *extract_new_tuned(PipeHost *host, Http *http, const XFeed *feed, const XTune *tune)
{
    Extract *x = NEW(Extract);
    x->host = host;
    x->http = http;
    x->feed = *feed;
    x->tune = *tune;
    x->next_ticket = 1;
    x->next_id = 10;  // 0 and 1 are for cancelling and probing
    x->inbox_end = &x->inbox;
    pthread_mutex_init(&x->lock, NULL);
    cond_init(&x->cond);
    xw_paths(&x->rt, host);
    if (!thread_start(&x->manager, "extract", xm_run, x)) {
        scopy(x->status.problem, sizeof(x->status.problem), "The extractor could not be started.");
        atomic_store(&x->stopped, true);
    }
    return x;
}

Extract *extract_new(PipeHost *host, Http *http)
{
    return extract_new_tuned(host, http, &x_public_feed, &x_default_tune);
}

void extract_shutdown(Extract *x)
{
    atomic_store(&x->cancel.stop, true);
    pthread_mutex_lock(&x->lock);
    atomic_store(&x->stop, true);
    pthread_cond_signal(&x->cond);
    pthread_mutex_unlock(&x->lock);
}

bool extract_stopped(const Extract *x)
{
    return atomic_load(&x->stopped);
}

void extract_free(Extract *x)
{
    if (!x)
        return;
    extract_shutdown(x);
    thread_join(&x->manager);
    for (XReq *r = x->inbox, *next; r; r = next) {
        next = r->next;
        xm_req_free(r);
    }
    for (int i = 0; i < x->n_out; ++i)
        xresult_free(x->outbox[i]);
    free(x->outbox);
    free(x->cancels);
    arena_free(&x->rt.arena);
    pthread_cond_destroy(&x->cond);
    pthread_mutex_destroy(&x->lock);
    free(x);
}

bool extract_idle(const Extract *x)
{
    return !atomic_load(&x->open) && !atomic_load(&x->updating);
}

u64 extract_ask(Extract *x, XKind kind, const char *query_or_url, int offset)
{
    XReq *r = NEW(XReq);
    r->kind = kind;
    r->query = xstrdup(query_or_url ? query_or_url : "");
    r->offset = MAX(offset, 0);
    atomic_fetch_add(&x->open, 1);
    pthread_mutex_lock(&x->lock);
    u64 ticket = r->ticket = x->next_ticket++;
    bool runs = !atomic_load(&x->stopped);
    if (runs) {
        *x->inbox_end = r;
        x->inbox_end = &r->next;
        pthread_cond_signal(&x->cond);
    }
    pthread_mutex_unlock(&x->lock);
    if (!runs) {
        xm_deliver(x, xr_error(ticket, kind, XE_BROKEN, S("The extractor is not running.")));
        xm_req_free(r);
    }
    return ticket;
}

void extract_cancel(Extract *x, u64 ticket)
{
    if (!ticket)
        return;
    pthread_mutex_lock(&x->lock);
    if (x->n_cancels == x->cap_cancels) {
        x->cap_cancels = x->cap_cancels ? x->cap_cancels * 2 : 16;
        x->cancels = xrealloc(x->cancels, mul_size((size_t)x->cap_cancels, sizeof(*x->cancels)));
    }
    x->cancels[x->n_cancels++] = ticket;
    pthread_cond_signal(&x->cond);
    pthread_mutex_unlock(&x->lock);
}

XResult *extract_poll(Extract *x)
{
    pthread_mutex_lock(&x->lock);
    XResult *r = NULL;
    if (x->n_out) {
        r = x->outbox[0];
        memmove(x->outbox, x->outbox + 1, (size_t)--x->n_out * sizeof(*x->outbox));
    }
    pthread_mutex_unlock(&x->lock);
    return r;
}

XStatus extract_status(const Extract *x)
{
    Extract *own = (Extract *)x;  // the lock is not part of what const promises
    pthread_mutex_lock(&own->lock);
    XStatus s = own->status;
    pthread_mutex_unlock(&own->lock);
    return s;
}

void extract_check_now(Extract *x)
{
    pthread_mutex_lock(&x->lock);
    x->force = true;
    pthread_cond_signal(&x->cond);
    pthread_mutex_unlock(&x->lock);
}
