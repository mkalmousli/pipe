// From one yt-dlp to the next: when to look, trying the new one beside the running one, switching, going back.
//
// A probe costs requests to YouTube, so only a version that was just downloaded is probed. It is turned down
// only if it fails where the running one works: if both fail, or the probe cannot tell, the newer one is better.
#include "manager.h"

enum { REJECT_S = 6 * 3600, RETRY_S = 600, LOCK_S = 60, BROKEN_ENOUGH = 3 };

static void finish(Extract *x, bool switched)
{
    x->trial = NULL;             // the manager stops it; this may run inside one of its answers
    xl_drop(&x->update_lock);
    x->phase = U_IDLE;
    x->want_check = x->forced = false;
    xm_release(x, switched);
}

static void save(Extract *x)
{
    if (!xu_save(x->rt.root, &x->store))
        scopy(x->problem, sizeof(x->problem), "The extractor state could not be saved.");
}

static void start_trial(Extract *x, const char *version, XTrial reason)
{
    XWorker *w = x->trial = xm_slot(x);
    x->reason = reason;
    x->phase = U_START;
    if (!xw_prepare(&x->rt) || !xw_start(w, &x->rt, version, xm_ms(x->tune.ready_ms)))
        xu_trial_lost(x);
}

// The trial worker becomes the current one. The old one keeps what it was asked and ends after that.
static void commit(Extract *x)
{
    XStore *s = &x->store;
    if (x->reason == T_UPDATE) {
        memcpy(s->previous, s->active, sizeof(s->previous));
        memcpy(s->active, x->trial->install, sizeof(s->active));
        if (xu_compare(s->active, s->highest) > 0)
            memcpy(s->highest, s->active, sizeof(s->highest));
        *s->rejected = 0;
        s->rejected_until = 0;
        s->updated = wall_s();
        x->rejections = 0;
    } else if (x->reason == T_ROLLBACK) {
        memcpy(s->rejected, s->active, sizeof(s->rejected));
        s->rejected_until = INT64_MAX;
        memcpy(s->active, x->trial->install, sizeof(s->active));
        *s->previous = 0;
    }
    if (x->reason != T_ADOPT)
        save(x);
    x->old = x->cur->live ? x->cur : NULL;
    x->cur = x->trial;
    x->trial = NULL;
    x->fails = 0;
    if (x->reason != T_ADOPT)
        xu_prune(x->rt.root, s, "");
    LOGI("extractor: now yt-dlp %s", x->cur->version);
    finish(x, true);
}

static void reject(Extract *x, const char *why)
{
    XStore *s = &x->store;
    memcpy(s->rejected, x->download.candidate, sizeof(s->rejected));
    i64 gap = (i64)REJECT_S << MIN(x->rejections++, 5u);
    s->rejected_until = wall_s() + gap;
    save(x);
    scopy(x->problem, sizeof(x->problem), why);
    LOGW("extractor: yt-dlp %s turned down: %s", s->rejected, why);
    finish(x, false);
}

void xu_trial_lost(Extract *x)
{
    if (!x->trial)
        return;
    if (x->reason == T_UPDATE)
        reject(x, "The new extractor version does not start.");
    else
        finish(x, false);
}

void xu_probe_answer(Extract *x, XWorker *w, bool broken)
{
    if (x->phase == U_PROBE_NEW && w == x->trial) {
        if (!broken || !x->cur->live || !x->cur->ready) {
            commit(x);
            return;
        }
        x->phase = U_PROBE_OLD;
        x->until = xm_ms(x->tune.probe_ms);
        xw_probe(x->cur);
    } else if (x->phase == U_PROBE_OLD && w == x->cur) {
        if (broken)
            commit(x);
        else
            reject(x, "The new extractor version failed its test.");
    }
}

void xu_previous_answer(Extract *x, bool works)
{
    if (x->phase != U_TRY_PREVIOUS)
        return;
    if (works)
        commit(x);
    else
        finish(x, false);
}

// Without a test: the active version does not start at all, everything is better than that.
bool xu_fall_back(Extract *x)
{
    if (x->phase != U_IDLE || !xu_lock(&x->update_lock, x->rt.root))
        return false;
    XStore *s = &x->store;
    memcpy(s->rejected, s->active, sizeof(s->rejected));
    s->rejected_until = INT64_MAX;
    memcpy(s->active, s->previous, sizeof(s->active));
    *s->previous = 0;
    save(x);
    xl_drop(&x->update_lock);
    x->fails = 0;
    LOGW("extractor: back from yt-dlp %s", s->rejected);
    return true;
}

// ---- looking for a new one ----

static void *download(void *arg)
{
    Extract *x = arg;
    (void)xu_download(&x->download);
    pthread_mutex_lock(&x->lock);
    atomic_store(&x->downloaded, true);
    pthread_cond_signal(&x->cond);
    pthread_mutex_unlock(&x->lock);
    return NULL;
}

static bool broken_check_due(const Extract *x)
{
    i64 since = wall_s() - x->store.broken_check;
    return since < 0 || since >= x->tune.broken_s;
}

bool xu_may_help(const Extract *x)
{
    return x->phase != U_IDLE || broken_check_due(x);
}

static bool due(const Extract *x)
{
    i64 now = wall_s(), since = now - x->store.checked;
    return x->forced || (x->want_check && broken_check_due(x)) ||
           ((since < 0 || since >= x->tune.check_s) && now >= x->retry_at);
}

static void begin(Extract *x)
{
    if (!xu_lock(&x->update_lock, x->rt.root)) {  // another pipe is at it, its result is adopted later
        x->retry_at = wall_s() + LOCK_S;
        finish(x, false);
        return;
    }
    x->store = xu_load(x->rt.root);
    xu_prune(x->rt.root, &x->store, "");  // what was turned down or left behind; versions in use are safe
    if (x->want_check) {
        x->store.broken_check = wall_s();
        save(x);
    }
    const XStore *s = &x->store;
    if (*s->active && strcmp(s->active, x->cur->install) && xu_compare(s->active, x->cur->version) > 0) {
        start_trial(x, s->active, T_ADOPT);
        return;
    }
    x->download = (XDownload){.http = x->http, .cancel = &x->cancel, .feed = &x->feed, .root = x->rt.root};
    const char *floor = x->cur->version;
    bool barred = *s->rejected && wall_s() < s->rejected_until;
    if (barred && xu_compare(s->rejected, floor) > 0)
        floor = s->rejected;
    if (strcmp(s->highest, s->rejected) && xu_compare(s->highest, floor) > 0)
        floor = s->highest;
    scopy(x->download.floor, sizeof(x->download.floor), floor);
    atomic_store(&x->downloaded, false);
    x->phase = U_DOWNLOAD;
    if (!thread_start(&x->downloader, "yt-dlp update", download, x))
        finish(x, false);
}

static void downloaded(Extract *x)
{
    thread_join(&x->downloader);
    const char *problem = x->download.problem;
    scopy(x->problem, sizeof(x->problem), problem ? problem : "");
    if (problem) {
        LOGW("extractor: %s", problem);
        x->retry_gap = CLAMP(x->retry_gap * 2, RETRY_S, x->tune.check_s);
        x->retry_at = wall_s() + x->retry_gap;
    } else {
        x->retry_gap = x->retry_at = 0;
        x->store.checked = wall_s();
        save(x);
    }
    if (*x->download.candidate) {
        start_trial(x, x->download.candidate, T_UPDATE);
        return;
    }
    // Nothing newer, and this one fails again and again: perhaps the one before still works.
    bool waiting = false;
    for (const XReq *q = x->reqs; q; q = q->next)
        waiting |= q->held;
    if (waiting && *x->store.active && x->cur->broken >= BROKEN_ENOUGH)
        start_trial(x, x->store.previous, T_ROLLBACK);
    else
        finish(x, false);
}

static void trial_ready(Extract *x)
{
    XWorker *w = x->trial;
    if (x->reason == T_ADOPT) {
        commit(x);
    } else if (x->reason == T_UPDATE) {
        // The signature covers the file, not the name of the release: an old file must not pass as new.
        if (strcmp(w->version, w->install)) {
            reject(x, "The new extractor is not the version it claims to be.");
            return;
        }
        x->phase = U_PROBE_NEW;
        x->until = xm_ms(x->tune.probe_ms);
        xw_probe(w);
    } else {
        for (XReq *q = x->reqs; q; q = q->next)
            if (q->held) {       // the user's own question is the test
                q->held = false;
                q->renewed = true;
                x->phase = U_TRY_PREVIOUS;
                xm_send_leg(x, q, FULL, w);
                return;
            }
        finish(x, false);        // it was cancelled meanwhile
    }
}

void xu_step(Extract *x)
{
    bool settled = x->cur->ready || x->fails >= 2;
    if (x->phase == U_IDLE) {
        if (settled && !x->old && due(x))
            begin(x);
    } else if (x->phase == U_DOWNLOAD) {
        if (atomic_load(&x->downloaded))
            downloaded(x);
    } else if (x->phase == U_START) {
        if (x->trial->ready)
            trial_ready(x);
    } else if (x->phase == U_TRY_PREVIOUS) {
        bool asked = false;      // cancelled by the user: nothing to learn any more
        for (const XReq *q = x->reqs; q; q = q->next)
            asked |= q->leg[FULL].open && q->leg[FULL].on == x->trial;
        if (!asked)
            finish(x, false);
    } else if (now_ns() > x->until || (x->phase == U_PROBE_OLD && !x->cur->live)) {
        xu_probe_answer(x, x->phase == U_PROBE_NEW ? x->trial : x->cur, true);
    }
}

void xu_stop(Extract *x)
{
    thread_join(&x->downloader);
    xl_drop(&x->update_lock);
}
