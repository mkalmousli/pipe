// The manager thread: gives questions to the worker, matches answers, restarts a worker that died or hangs.
#include "manager.h"
#include <stdlib.h>

u64 xm_ms(u32 ms)
{
    return now_ns() + (u64)ms * 1000000;
}

void xm_req_free(XReq *r)
{
    xresult_free(r->failure);
    free(r->query);
    free(r);
}

void xm_deliver(Extract *x, XResult *r)
{
    bool final = r->final;
    pthread_mutex_lock(&x->lock);
    if (x->n_out == x->cap_out) {
        x->cap_out = x->cap_out ? x->cap_out * 2 : 16;
        x->outbox = xrealloc(x->outbox, mul_size((size_t)x->cap_out, sizeof(XResult *)));
    }
    x->outbox[x->n_out++] = r;
    pthread_mutex_unlock(&x->lock);
    if (final)
        atomic_fetch_sub(&x->open, 1);
    x->host->wake(x->host);
}

XWorker *xm_slot(Extract *x)
{
    for (int i = 0; i < COUNT(x->slots); ++i)
        if (!x->slots[i].live && &x->slots[i] != x->cur && &x->slots[i] != x->old && &x->slots[i] != x->trial)
            return &x->slots[i];
    return NULL;
}

// ---- requests ----

static void drop_leg(XLeg *l)
{
    if (l->open && l->sent && l->on)
        xw_cancel(l->on, l->id);  // a late answer has an unknown id then and is ignored
    *l = (XLeg){0};
}

static void remove_req(Extract *x, XReq *r)
{
    for (XReq **p = &x->reqs; *p; p = &(*p)->next)
        if (*p == r) {
            *p = r->next;
            break;
        }
    drop_leg(&r->leg[QUICK]);
    drop_leg(&r->leg[FULL]);
    xm_req_free(r);
}

static void open_legs(XReq *r)
{
    r->leg[QUICK] = (XLeg){.open = r->kind == X_RESOLVE && !r->delivered};
    r->leg[FULL] = (XLeg){.open = true};
}

void xm_send_leg(Extract *x, XReq *r, int which, XWorker *w)
{
    bool full = r->kind == X_RESOLVE && which == FULL;
    r->leg[which] = (XLeg){.id = x->next_id++, .deadline = xm_ms(full ? x->tune.full_ms : x->tune.op_ms),
                           .on = w, .open = true, .sent = true};
    xw_request(w, r->leg[which].id, r->kind, which == FULL, str(r->query), r->offset);
}

void xm_release(Extract *x, bool ask_again)
{
    for (XReq *r = x->reqs, *next; r; r = next) {
        next = r->next;
        if (!r->held)
            continue;
        r->held = false;
        r->renewed = true;
        if (ask_again) {
            xresult_free(r->failure);
            r->failure = NULL;
            open_legs(r);
        } else {
            xm_deliver(x, r->failure);
            r->failure = NULL;
            remove_req(x, r);
        }
    }
}

// A leg has ended with `r`. Decides whether the user hears it now, later or not at all.
static void settle(Extract *x, XReq *q, int which, XResult *r, bool durable)
{
    q->leg[which] = (XLeg){0};
    bool other = q->leg[!which].open;
    if (r->error == XE_NONE) {
        r->final = which == FULL || durable || !other;
        bool final = r->final;
        q->delivered = true;
        xm_deliver(x, r);
        if (final)
            remove_req(x, q);
        return;
    }
    if (other) {
        xresult_free(q->failure);
        q->failure = r;
        return;
    }
    if (which == QUICK && q->failure) {  // the full one has the better reason
        XResult *better = q->failure;
        q->failure = r;
        r = better;
    }
    if (r->error == XE_BROKEN && !q->delivered && !q->renewed && xu_may_help(x)) {
        xresult_free(q->failure);
        q->failure = r;
        q->held = true;
        return;
    }
    xm_deliver(x, r);
    remove_req(x, q);
}

static bool on_line(void *ctx, XWorker *w, const J *j)
{
    Extract *x = ctx;
    Str event = json_str(j, "event");
    if (str_eq(event, S("ready"))) {
        Str v = json_str(j, "version");
        scopy(w->version, sizeof(w->version), "");
        if (v.n < sizeof(w->version)) {
            memcpy(w->version, v.p, v.n);
            w->version[v.n] = 0;
        }
        w->ready = true;
        return true;
    }
    if (event.n)
        return false;  // broken: it cannot start
    i64 id = json_int(j, "id", -1);
    if (id == 1) {
        xu_probe_answer(x, w, !json_bool(j, "ok", false) && str_eq(json_str(j, "error"), S("broken")));
        return true;
    }
    for (XReq *q = x->reqs; q && id > 1; q = q->next)
        for (int i = 0; i < 2; ++i) {
            XLeg *l = &q->leg[i];
            if (!l->open || l->on != w || l->id != (u64)id)
                continue;
            XResult *r = xr_parse(q->ticket, q->kind, j);
            if (l->late && r->error == XE_CANCELLED) {
                xresult_free(r);
                r = xr_error(q->ticket, q->kind, XE_OFFLINE, S("The site did not answer in time."));
            }
            if (r->error == XE_NONE) {
                w->broken = 0;
                if (w == x->cur)
                    x->fails = 0;
            } else if (r->error == XE_BROKEN) {
                ++w->broken;
            }
            if (w != x->trial && (r->error == XE_BROKEN || json_bool(j, "degraded", false)))
                x->want_check = true;
            bool trial = w == x->trial, works = r->error == XE_NONE;
            settle(x, q, i, r, json_bool(j, "durable", false));
            if (trial)
                xu_previous_answer(x, works);
            return true;
        }
    return true;
}

// ---- the worker ----

// The questions a dead worker had: once more to the next one, but not for ever, they may be what kills it.
static void hand_back(Extract *x, const XWorker *w)
{
    for (XReq *q = x->reqs, *next; q; q = next) {
        next = q->next;
        bool hit[2] = {q->leg[0].open && q->leg[0].on == w, q->leg[1].open && q->leg[1].on == w};
        if (!hit[0] && !hit[1])
            continue;
        bool again = q->crashes++ < 1;
        for (int i = 0; i < 2; ++i)
            if (hit[i] && again)
                q->leg[i] = (XLeg){.open = true};
        if (again)
            continue;
        if (hit[0] && hit[1])
            q->leg[QUICK] = (XLeg){0};
        settle(x, q, hit[1] ? FULL : QUICK,
               xr_error(q->ticket, q->kind, XE_BROKEN, S("The extractor stopped unexpectedly.")), false);
    }
}

static void fail_waiting(Extract *x)
{
    for (XReq *q = x->reqs, *next; q; q = next) {
        next = q->next;
        if (q->held || (q->leg[0].open && q->leg[0].sent) || (q->leg[1].open && q->leg[1].sent))
            continue;
        q->leg[QUICK] = (XLeg){0};
        settle(x, q, FULL, xr_error(q->ticket, q->kind, XE_BROKEN, S("The extractor could not be started.")), false);
    }
}

static void lost(Extract *x, XWorker *w)
{
    xw_stop(w);
    if (w == x->trial) {
        xu_trial_lost(x);
        return;
    }
    hand_back(x, w);
    if (w == x->old) {
        x->old = NULL;
        return;
    }
    ++x->fails;
    x->restart_at = xm_ms(MIN(x->tune.backoff_ms << MIN(x->fails - 1, 7u), 30000u));
    if (x->fails >= 3 && *x->store.active && xu_fall_back(x))
        return;
    if (x->fails >= 2) {
        x->want_check = true;  // an update may repair it
        fail_waiting(x);
    }
}

static void start_current(Extract *x)
{
    if (x->cur->live || now_ns() < x->restart_at)
        return;
    if (x->rt.marker && !file_exists(x->rt.marker)) {  // Android still unpacks the runtime
        x->restart_at = xm_ms(300);
        return;
    }
    if (!xw_prepare(&x->rt) || !xw_start(x->cur, &x->rt, x->store.active, xm_ms(x->tune.ready_ms)))
        lost(x, x->cur);
}

static void watch_clock(Extract *x)
{
    u64 now = now_ns();
    for (int i = 0; i < COUNT(x->slots); ++i) {
        XWorker *w = &x->slots[i];
        if (w->live && !w->ready && now > w->deadline)
            lost(x, w);
    }
    for (XReq *q = x->reqs; q; q = q->next)
        for (int i = 0; i < 2; ++i) {
            XLeg *l = &q->leg[i];
            if (!l->open || !l->sent || now < l->deadline)
                continue;
            if (l->late) {
                lost(x, l->on);   // it changes the list: the rest waits for the next turn
                return;
            }
            l->late = true;
            l->deadline = xm_ms(x->tune.grace_ms);
            xw_cancel(l->on, l->id);
        }
}

static void ask_current(Extract *x)
{
    if (!x->cur->live || !x->cur->ready)
        return;
    for (XReq *q = x->reqs; q; q = q->next)
        for (int i = 0; i < 2 && !q->held; ++i)
            if (q->leg[i].open && !q->leg[i].sent)
                xm_send_leg(x, q, i, x->cur);
}

static bool in_use(const Extract *x, const XWorker *w)
{
    for (const XReq *q = x->reqs; q; q = q->next)
        if ((q->leg[0].open && q->leg[0].on == w) || (q->leg[1].open && q->leg[1].on == w))
            return true;
    return false;
}

// ---- the thread ----

static void take_inbox(Extract *x, bool busy)
{
    pthread_mutex_lock(&x->lock);
    if (!x->inbox && !x->n_cancels && !x->force && !atomic_load(&x->stop))
        (void)cond_wait_ns(&x->cond, &x->lock, busy ? 8000000 : 500000000);
    XReq *in = x->inbox;
    x->inbox = NULL;
    x->inbox_end = &x->inbox;
    u64 *cancels = x->cancels;
    int n = x->n_cancels;
    x->cancels = NULL;
    x->n_cancels = x->cap_cancels = 0;
    x->forced |= x->force;
    x->force = false;
    pthread_mutex_unlock(&x->lock);

    XReq **end = &x->reqs;
    while (*end)
        end = &(*end)->next;
    *end = in;
    for (XReq *q = in; q; q = q->next)
        open_legs(q);
    if (in && !x->cur->live)     // somebody waits: no long pause
        x->restart_at = MIN(x->restart_at, xm_ms(x->tune.backoff_ms));
    for (int i = 0; i < n; ++i)
        for (XReq *q = x->reqs; q; q = q->next)
            if (q->ticket == cancels[i]) {
                xm_deliver(x, xr_error(q->ticket, q->kind, XE_CANCELLED, (Str){0}));
                remove_req(x, q);
                break;
            }
    free(cancels);
}

static void publish(Extract *x)
{
    XStatus s = {.checked_at = x->store.checked, .updated_at = x->store.updated,
                 .checking = x->phase != U_IDLE, .ready = x->cur->live && x->cur->ready};
    scopy(s.version, sizeof(s.version), x->cur->version);
    scopy(s.problem, sizeof(s.problem), x->fails >= 2 ? "The extractor could not be started." : x->problem);
    atomic_store(&x->updating, s.checking);
    pthread_mutex_lock(&x->lock);
    if (!*s.version)
        scopy(s.version, sizeof(s.version), x->status.version);
    x->status = s;
    pthread_mutex_unlock(&x->lock);
}

void *xm_run(void *arg)
{
    Extract *x = arg;
    x->cur = &x->slots[0];
    x->store = xu_load(x->rt.root);
    while (!atomic_load(&x->stop)) {
        start_current(x);
        for (int i = 0; i < COUNT(x->slots); ++i)
            if (x->slots[i].live && !xw_step(&x->slots[i], on_line, x))
                lost(x, &x->slots[i]);
        for (int i = 0; i < COUNT(x->slots); ++i) {
            XWorker *w = &x->slots[i];
            if (w->live && w != x->cur && w != x->old && w != x->trial)
                xw_stop(w);      // a trial that was turned down
        }
        watch_clock(x);
        ask_current(x);
        xu_step(x);
        if (x->old && !in_use(x, x->old)) {
            xw_stop(x->old);
            x->old = NULL;
        }
        publish(x);
        take_inbox(x, x->reqs || x->phase > U_DOWNLOAD || !x->cur->ready || x->cur->out.n);
    }
    xu_stop(x);
    for (int i = 0; i < COUNT(x->slots); ++i)
        xw_stop(&x->slots[i]);
    for (XReq *q = x->reqs, *next; q; q = next) {
        next = q->next;
        xm_req_free(q);
    }
    x->reqs = NULL;
    pthread_mutex_lock(&x->lock);
    x->status.ready = x->status.checking = false;
    atomic_store(&x->stopped, true);
    pthread_mutex_unlock(&x->lock);
    return NULL;
}
