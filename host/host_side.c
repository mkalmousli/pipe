// The side thread: everything about cores that touches the disk or takes long.
#include "host_private.h"
#include <stdlib.h>

static void do_offer(Side *s, const Job *j) {
    char why[256] = "";
    u64 t0 = now_ns();
    atomic_fetch_add(&s->modules, 1);
    Module *m = core_load(s->store, j->dir, j->m->build, false, why, sizeof why);
    if (m) {
        LOGI("core %llu checked and loaded in %d ms", (unsigned long long)m->build, (int)((now_ns() - t0) / 1000000));
    } else {
        atomic_fetch_sub(&s->modules, 1);
        atomic_fetch_add(&s->rejected, 1);
        LOGW("offered core rejected: %s", why);
    }
    pthread_mutex_lock(&s->mu);
    s->loaded = m;
    pthread_mutex_unlock(&s->mu);
    atomic_fetch_add(&s->answers, 1);
    s->host->wake(s->host);
}

static void run_job(Side *s, Job *j) {
    const Store *st = s->store;
    Module *m = j->m;
    switch (j->kind) {
    case JOB_OFFER: do_offer(s, j); break;
    case JOB_PASS:
        trial_pass(&m->trial, st->cores, !m->bundled && !m->proven);
        m->proven = true;
        cores_clean(st, m->build);
        break;
    case JOB_SUSPEND: trial_drop(&m->trial, st->cores); break;
    case JOB_RESUME:
        if (!m->trial.file.on) trial_begin(&m->trial, st->cores, m->build, m->bundled || m->proven);
        break;
    case JOB_CONDEMN: build_condemn(st->cores, m->build); break;
    case JOB_UNLOAD: {
        u64 build = m->build;
        core_unload(st, m, false);
        atomic_fetch_sub(&s->modules, 1);
        LOGI("core %llu unloaded", (unsigned long long)build);
        s->host->wake(s->host);   // a waiting offer may go on
        break;
    }
    }
}

static void *side_main(void *arg) {
    Side *s = arg;
    pthread_mutex_lock(&s->mu);
    for (;;) {
        while (!s->first && !s->stop) pthread_cond_wait(&s->cv, &s->mu);
        Job *j = s->first;
        if (!j) break;
        s->first = j->next;
        if (!s->first) s->last = NULL;
        bool skip = s->stop && j->kind == JOB_OFFER;
        pthread_mutex_unlock(&s->mu);
        if (skip) atomic_fetch_add(&s->answers, 1);   // answered with nothing
        else run_job(s, j);
        free(j);
        pthread_mutex_lock(&s->mu);
    }
    pthread_mutex_unlock(&s->mu);
    return NULL;
}

bool side_start(Side *s, PipeHost *host, const Store *store) {
    s->host = host;
    s->store = store;
    pthread_mutex_init(&s->mu, NULL);
    pthread_cond_init(&s->cv, NULL);
    if (thread_start(&s->thread, "pipe-host", side_main, s)) return true;
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
    return false;
}

void side_stop(Side *s) {
    if (!s->thread.on) return;
    pthread_mutex_lock(&s->mu);
    s->stop = true;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
    thread_join(&s->thread);
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
}

void side_post(Side *s, JobKind kind, Module *m, const char *dir) {
    Job *j = NEW(Job);
    j->kind = kind;
    j->m = m;
    if (dir) scopy(j->dir, sizeof j->dir, dir);
    pthread_mutex_lock(&s->mu);
    if (s->last) s->last->next = j;
    else s->first = j;
    s->last = j;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}
