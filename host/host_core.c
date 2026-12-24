// The life of cores on the main thread: first start, frames, swap between two frames, retirement.
#include "host_private.h"
#include "../core/update/meta.h"
#include <stdlib.h>

#define MS 1000000ull
#define FIRST_LOAD_NS (10000 * MS)      // a core that is not ready after this at the start does not work
#define PREPARE_LIMIT_NS (60000 * MS)   // of wall time, before a new core is given up
#define BUDGET_NS (2 * MS)              // for prepare() between two frames, while something moves
#define BUDGET_IDLE_NS (8 * MS)         // while the picture stands still

typedef struct Inst { void *self; Module *m; } Inst;
typedef struct Retired { Inst in; u64 since, next_poll, step; } Retired;
typedef enum { OFFER_NONE, OFFER_WAITING } OfferState;

struct HostCore {
    PipeHost host;              // first: the PipeHost* cores hold is a HostCore*
    Store store;
    Side side;
    u8 key[32];

    Inst cur;
    bool started, context, suspended;
    u64 good_since;             // when the trial clock of the current core started, 0: not running
    bool passed;                // JOB_PASS is posted
    u64 failed[16];             // builds that did not get through their first load in this process
    int n_failed;

    Module *cand;               // checked and loaded, about to take over
    void *cand_self;
    u64 cand_since;
    int cand_rounds;            // how often prepare() said it was done
    bool cand_ready;
    Buf preview;
    bool loading;               // an offer is with the side thread
    int answers_seen;

    PipeHandoff saved;          // taken out of the core while there is no GL context
    Buf saved_state;
    bool have_saved;

    Retired *retired;
    int n_retired, cap_retired;

    u64 frame_ns, last_wait, cost;   // cost: what a frame of the current core takes, smoothed upwards fast
    u32 pointers;               // bit set of pointers that are down
    u64 pointers_at;            // of the last pointer event
    int swaps, main_rejected;
    u64 longest_prepare, last_longest, last_swap_ns;

    pthread_mutex_t offer_mu;   // guards offer
    char offer[HOST_PATH];
    atomic_int offer_state, swap_state;
};

// ---- what cores call, from any thread ----
static int offer_core(PipeHost *h, const char *dir) {
    HostCore *hc = (HostCore *)h;
    if (!dir || !*dir || strlen(dir) >= sizeof hc->offer || !hc->store.keyed) return 1;
    pthread_mutex_lock(&hc->offer_mu);
    scopy(hc->offer, sizeof hc->offer, dir);   // a newer offer replaces one that still waits
    pthread_mutex_unlock(&hc->offer_mu);
    atomic_store(&hc->swap_state, PIPE_SWAP_LOADING);
    atomic_store(&hc->offer_state, OFFER_WAITING);
    h->wake(h);
    return 0;
}
static int swap_state(PipeHost *h) { return atomic_load(&((HostCore *)h)->swap_state); }
static void default_log(PipeHost *h, int level, const char *line) {
    (void)h;
    log_msg(level, "%s", line);
}

// ---- instances ----
static void inst_open(Inst *i, Module *m, void *self) {
    i->self = self;
    i->m = m;
    m->refs++;
}

static void module_release(HostCore *hc, Module *m) {
    if (--m->refs == 0) side_post(&hc->side, JOB_UNLOAD, m, NULL);
}

// The instance is done with: from now on it only winds down.
static void retire(HostCore *hc, Inst in) {
    // Usually one or two. A GL context lost again and again during one long video adds more.
    if (hc->n_retired == hc->cap_retired) {
        hc->cap_retired = hc->cap_retired * 2 + 4;
        hc->retired = xrealloc(hc->retired, mul_size((size_t)hc->cap_retired, sizeof *hc->retired));
    }
    hc->retired[hc->n_retired++] = (Retired){.in = in, .since = now_ns()};
}

// Returns ns until the next look is due.
static u64 poll_retired(HostCore *hc, u64 now) {
    u64 wait = UINT64_MAX;
    for (int i = 0; i < hc->n_retired; i++) {
        Retired *r = &hc->retired[i];
        if (now >= r->next_poll) {
            if (r->in.m->core->retired(r->in.self) == 1) {
                Inst in = r->in;
                hc->retired[i--] = hc->retired[--hc->n_retired];
                in.m->core->destroy(in.self);
                module_release(hc, in.m);
                continue;
            }
            // Every frame at first, for GL clean-up; later just often enough not to waste memory for long.
            r->step = now - r->since < 500 * MS ? hc->frame_ns : MIN(MAX(r->step * 2, 50 * MS), 2000 * MS);
            r->next_poll = now + r->step;
        }
        wait = MIN(wait, r->next_poll - now);
    }
    return wait;
}

// ---- the candidate ----
static void drop_candidate_instance(HostCore *hc) {
    if (!hc->cand_self) return;
    // It never drew, but may have started threads: it winds down like any other.
    PipeHandoff h = {.size = sizeof h};
    Inst in;
    hc->cand->core->handoff(hc->cand_self, &h);
    if (h.player.ops) h.player.ops->close(h.player.self);
    inst_open(&in, hc->cand, hc->cand_self);
    hc->cand_self = NULL;
    retire(hc, in);
}

static void candidate_failed(HostCore *hc, const char *why, bool condemn) {
    Module *m = hc->cand;
    LOGW("core %llu cannot take over: %s", (unsigned long long)m->build, why);
    if (condemn) side_post(&hc->side, JOB_CONDEMN, m, NULL);
    drop_candidate_instance(hc);
    module_release(hc, m);   // the hold from advance_swap
    hc->cand = NULL;
    hc->main_rejected++;
    atomic_store(&hc->swap_state, PIPE_SWAP_REJECTED);
}

static bool take_preview(HostCore *hc) {
    PipeHandoff h = {.size = sizeof h};
    hc->cur.m->core->snapshot(hc->cur.self, &h);
    bool same = h.state_len == hc->preview.n && (!h.state_len || !memcmp(h.state, hc->preview.p, hc->preview.n));
    if (!same) {
        hc->preview.n = 0;
        buf_add(&hc->preview, h.state ? h.state : "", h.state ? (size_t)h.state_len : 0);
    }
    return same;
}

static u64 budget(const HostCore *hc) {
    if (hc->last_wait > 5 * hc->frame_ns) return BUDGET_IDLE_NS;
    u64 used = hc->cost + hc->frame_ns / 3;   // a third stays free for the driver, the compositor and bad luck
    u64 left = used < hc->frame_ns ? hc->frame_ns - used : 0;
    return CLAMP(left, 300000, BUDGET_NS);
}

// One slice of work for the candidate between two frames.
static void prepare_candidate(HostCore *hc, u64 now) {
    const PipeCore *c = hc->cand->core;
    if (!hc->cand_self) {
        atomic_store(&hc->swap_state, PIPE_SWAP_PREPARING);
        hc->cand_since = now;
        hc->cand_rounds = 0;
        hc->longest_prepare = 0;
        hc->preview.n = 0;
        hc->cand_self = c->create(&hc->host);
        if (!hc->cand_self) return candidate_failed(hc, "create failed", true);
        take_preview(hc);
        return;
    }
    PipeHandoff preview = {.size = sizeof preview, .state = hc->preview.p ? hc->preview.p : "", .state_len = hc->preview.n};
    u64 t0 = now_ns();
    int r = c->prepare(hc->cand_self, &preview, budget(hc));
    u64 took = now_ns() - t0;
    hc->longest_prepare = MAX(hc->longest_prepare, took);
    if (r < 0) return candidate_failed(hc, "prepare failed", true);
    if (r == 0) {
        if (now - hc->cand_since > PREPARE_LIMIT_NS) candidate_failed(hc, "not ready in time", false);
        return;
    }
    // Done for the picture it was shown. The user may have moved on meanwhile: look again, but a clock in the
    // state must not keep this going for ever.
    hc->cand_ready = take_preview(hc) || ++hc->cand_rounds >= 3;
}

static bool hands_off(const HostCore *hc, u64 now) {
    // A finger that is down belongs to a gesture only the old core knows about. The limit is for a platform
    // that lost an UP event.
    return !hc->pointers || now - hc->pointers_at > 30000 * MS;
}

static void swap_now(HostCore *hc) {
    u64 t0 = now_ns();
    Inst old = hc->cur;
    PipeHandoff h = {.size = sizeof h};
    old.m->core->handoff(old.self, &h);
    inst_open(&hc->cur, hc->cand, hc->cand_self);
    hc->cur.m->core->adopt(hc->cur.self, &h);
    module_release(hc, hc->cand);
    hc->last_swap_ns = now_ns() - t0;
    hc->last_longest = hc->longest_prepare;
    hc->cand = NULL;
    hc->cand_self = NULL;
    hc->cand_ready = false;
    hc->good_since = 0;
    hc->passed = false;
    hc->cost = 0;
    hc->swaps++;
    retire(hc, old);
    LOGI("core %llu took over from %llu: handover %d us, longest slice %d us", (unsigned long long)hc->cur.m->build,
         (unsigned long long)old.m->build, (int)(hc->last_swap_ns / 1000), (int)(hc->last_longest / 1000));
    atomic_store(&hc->swap_state, PIPE_SWAP_DONE);
}

// Returns true when the next frame should come without waiting for input.
static bool advance_swap(HostCore *hc, u64 now) {
    if (hc->loading && atomic_load(&hc->side.answers) != hc->answers_seen) {
        hc->answers_seen++;
        hc->loading = false;
        pthread_mutex_lock(&hc->side.mu);
        hc->cand = hc->side.loaded;
        hc->side.loaded = NULL;
        pthread_mutex_unlock(&hc->side.mu);
        if (hc->cand) hc->cand->refs++;
        else atomic_store(&hc->swap_state, PIPE_SWAP_REJECTED);
    }
    if (hc->cand) {
        if (!hc->cand_ready) prepare_candidate(hc, now);
        else if (hands_off(hc, now)) swap_now(hc);
        else return false;   // the UP event brings the next frame
        return hc->cand != NULL;
    }
    if (!hc->loading && atomic_load(&hc->offer_state) == OFFER_WAITING && atomic_load(&hc->side.modules) < MAX_MODULES) {
        char dir[HOST_PATH];
        pthread_mutex_lock(&hc->offer_mu);
        atomic_store(&hc->offer_state, OFFER_NONE);
        scopy(dir, sizeof dir, hc->offer);
        pthread_mutex_unlock(&hc->offer_mu);
        atomic_store(&hc->swap_state, PIPE_SWAP_LOADING);
        hc->loading = true;
        side_post(&hc->side, JOB_OFFER, hc->cur.m, dir);
    }
    return false;
}

// ---- start ----
static bool open_best(HostCore *hc, char *err, size_t err_len) {
    while (hc->n_failed < COUNT(hc->failed)) {
        Module *m = core_load_best(&hc->store, hc->failed, hc->n_failed, err, err_len);
        if (!m) return false;
        void *self = m->core->create(&hc->host);
        if (self) {
            inst_open(&hc->cur, m, self);
            LOGI("core %llu (%s%s)", (unsigned long long)m->build, m->core->version ? m->core->version : "", m->bundled ? ", bundled" : "");
            return true;
        }
        hc->failed[hc->n_failed++] = m->build;
        scopy(err, err_len, "create failed");
        core_unload(&hc->store, m, !m->bundled);
    }
    return false;
}

static bool finish_loading(HostCore *hc) {
    const PipeCore *c = hc->cur.m->core;
    PipeHandoff preview = hc->saved;
    preview.player = (PipePlayer){0};
    u64 t0 = now_ns();
    for (;;) {
        u64 t = now_ns();
        int r = c->prepare(hc->cur.self, hc->have_saved ? &preview : NULL, 50 * MS);
        if (r == 1) break;
        if (r < 0) return false;
        if (now_ns() - t0 > (hc->have_saved ? 1000 * MS : FIRST_LOAD_NS)) return hc->have_saved;   // pictures may come later
        if (now_ns() - t < MS) sleep_ns(MS);
    }
    return true;
}

// Loads what needs GL; falls back to the next best core if this one cannot.
static bool start_core(HostCore *hc) {
    while (!finish_loading(hc)) {
        Module *m = hc->cur.m;
        LOGW("core %llu cannot draw here", (unsigned long long)m->build);
        if (hc->n_failed < COUNT(hc->failed)) hc->failed[hc->n_failed++] = m->build;
        m->core->destroy(hc->cur.self);
        // Loading below reads the marks: the side thread has to be through with this module first.
        side_stop(&hc->side);
        m->refs--;
        if (!m->refs) {
            core_unload(&hc->store, m, !m->bundled);
            atomic_fetch_sub(&hc->side.modules, 1);
        }
        hc->cur = (Inst){0};
        char err[256] = "";
        bool ok = open_best(hc, err, sizeof err);
        hc->side.stop = false;
        if (!side_start(&hc->side, &hc->host, &hc->store) || !ok) {
            LOGE("no core works: %s", err);
            return false;
        }
        atomic_fetch_add(&hc->side.modules, 1);
    }
    hc->cur.m->core->adopt(hc->cur.self, hc->have_saved ? &hc->saved : NULL);
    hc->have_saved = false;
    hc->started = true;
    return true;
}

HostCore *hostcore_init(const PipeHost *platform, const HostCoreOptions *opt, char *err, size_t err_len) {
    HostCore *hc = NEW(HostCore);
    hc->host = *platform;
    hc->host.size = sizeof hc->host;
    hc->host.abi = PIPE_ABI;
    hc->host.offer_core = offer_core;
    hc->host.swap_state = swap_state;
    if (!hc->host.log) hc->host.log = default_log;
    memcpy(hc->key, opt->update_key ? opt->update_key : PIPE_UPDATE_KEY, sizeof hc->key);
    u8 any = 0;
    for (int i = 0; i < COUNT(hc->key); i++) any |= hc->key[i];
    hc->store = (Store){.platform = hc->host.platform, .bundled = opt->bundled_core, .key = hc->key, .keyed = any != 0};
    Buf cores = {0};
    buf_fmt(&cores, "%s/cores", hc->host.data_dir);
    bool fits = cores.n < sizeof hc->store.cores - 64;
    if (fits) scopy(hc->store.cores, sizeof hc->store.cores, cores.p);
    buf_free(&cores);
    hc->frame_ns = opt->frame_ns ? opt->frame_ns : 16666667;
    hc->context = true;
    pthread_mutex_init(&hc->offer_mu, NULL);
    if (!fits) scopy(err, err_len, "the data folder's path is too long");
    else {
        if (!dir_make(hc->store.cores)) LOGW("cannot create %s", hc->store.cores);
        if (open_best(hc, err, err_len)) {
            atomic_store(&hc->side.modules, 1);
            if (side_start(&hc->side, &hc->host, &hc->store)) return hc;
            hc->cur.m->core->destroy(hc->cur.self);
            core_unload(&hc->store, hc->cur.m, false);
            scopy(err, err_len, "cannot start a thread");
        }
    }
    pthread_mutex_destroy(&hc->offer_mu);
    free(hc);
    return NULL;
}

PipeHost *hostcore_host(HostCore *hc) { return &hc->host; }
void hostcore_set_refresh(HostCore *hc, u64 frame_ns) { if (frame_ns) hc->frame_ns = frame_ns; }

// ---- frames ----
static void watch_events(HostCore *hc, const PipeFrame *f) {
    for (int i = 0; i < f->n_events; i++) {
        const PipeEvent *e = &f->events[i];
        u32 bit = 1u << ((u32)e->pointer & 31);
        if (e->type == PIPE_EV_POINTER_DOWN) hc->pointers |= bit;
        else if (e->type == PIPE_EV_POINTER_UP || e->type == PIPE_EV_POINTER_CANCEL) hc->pointers &= ~bit;
        else if (e->type == PIPE_EV_SUSPEND) hc->suspended = true, hc->pointers = 0;
        else if (e->type == PIPE_EV_RESUME) hc->suspended = false;
        if (e->type >= PIPE_EV_POINTER_DOWN && e->type <= PIPE_EV_POINTER_CANCEL) hc->pointers_at = now_ns();
    }
}

// The trial of the current core. Returns ns until it is over.
static u64 watch_trial(HostCore *hc, bool was_suspended, u64 now) {
    if (hc->passed) return UINT64_MAX;
    if (was_suspended != hc->suspended) side_post(&hc->side, hc->suspended ? JOB_SUSPEND : JOB_RESUME, hc->cur.m, NULL);
    if (hc->suspended) return hc->good_since = 0, UINT64_MAX;
    if (!hc->good_since) hc->good_since = now;
    u64 good = now - hc->good_since;
    if (good < TRIAL_NS) return TRIAL_NS - good;
    hc->passed = true;
    side_post(&hc->side, JOB_PASS, hc->cur.m, NULL);
    return UINT64_MAX;
}

u64 hostcore_frame(HostCore *hc, const PipeFrame *f) {
    if (!hc->context || !hc->cur.self) return UINT64_MAX;
    if (!hc->started && !start_core(hc)) {
        hc->host.quit(&hc->host);
        return UINT64_MAX;
    }
    bool was_suspended = hc->suspended;
    watch_events(hc, f);
    u64 now = now_ns();
    u64 poll = poll_retired(hc, now);
    // The swap is decided before the frame: whoever is current now gets this frame's events and draws it.
    bool busy = !hc->suspended && advance_swap(hc, now);
    u64 t0 = now_ns();
    u64 wait = hc->cur.m->core->frame(hc->cur.self, f);
    u64 cost = now_ns() - t0;
    hc->cost = cost > hc->cost ? cost : hc->cost - (hc->cost - cost) / 16;
    hc->last_wait = wait;
    wait = MIN(wait, MIN(poll, watch_trial(hc, was_suspended, now)));
    return busy ? 0 : wait;
}

// ---- a GL context comes and goes ----
void hostcore_context_lost(HostCore *hc) {
    if (!hc->context) return;
    hc->context = false;
    if (hc->cand) {
        drop_candidate_instance(hc);   // the module stays; it starts over with the new context
        hc->cand_ready = false;
    }
    if (hc->cur.self && hc->started) {
        Inst old = hc->cur;
        hc->saved = (PipeHandoff){.size = sizeof hc->saved};
        old.m->core->handoff(old.self, &hc->saved);
        hc->saved_state.n = 0;
        buf_add(&hc->saved_state, hc->saved.state ? hc->saved.state : "", hc->saved.state ? (size_t)hc->saved.state_len : 0);
        hc->saved.state = hc->saved_state.p;
        hc->saved.state_len = hc->saved_state.n;
        hc->have_saved = true;
        // The player lives on in the next context: it forgets its textures there and then.
        const PipePlayerOps *ops = hc->saved.player.ops;
        if (ops && PIPE_HAS(ops, gl_lost) && ops->gl_lost) ops->gl_lost(hc->saved.player.self);
        hc->cur.self = NULL;       // cur.m stays for context_created
        hc->cur.m->refs++;
        retire(hc, old);
        hc->started = false;
    }
    // GL names of the old context mean something else in the next one: give everybody time to drop them now.
    for (u64 end = now_ns() + 300 * MS; hc->n_retired && now_ns() < end; sleep_ns(2 * MS)) {
        for (int i = 0; i < hc->n_retired; i++) hc->retired[i].next_poll = 0;
        poll_retired(hc, now_ns());
    }
}

void hostcore_context_created(HostCore *hc) {
    if (hc->context) return;
    hc->context = true;
    if (hc->cur.self) return;      // lost before the first frame: nothing was made yet
    Module *m = hc->cur.m;
    void *self = m->core->create(&hc->host);
    m->refs--;                     // the hold context_lost took
    if (self) inst_open(&hc->cur, m, self);
    else {
        LOGE("core %llu cannot be created again", (unsigned long long)m->build);
        m->refs++;                 // shutdown lets go of it
        hc->host.quit(&hc->host);
    }
}

// ---- end ----
static void destroy_inst(HostCore *hc, Inst in) {
    in.m->core->destroy(in.self);
    module_release(hc, in.m);
}

void hostcore_shutdown(HostCore *hc) {
    // The current core first: it closes the player, whose threads an older core below may be waiting for.
    if (hc->cur.self) destroy_inst(hc, hc->cur);
    else if (hc->cur.m) module_release(hc, hc->cur.m);
    if (hc->have_saved && hc->saved.player.ops) hc->saved.player.ops->close(hc->saved.player.self);
    if (hc->cand) {
        if (hc->cand_self) hc->cand->core->destroy(hc->cand_self);
        module_release(hc, hc->cand);
    }
    for (int i = hc->n_retired - 1; i >= 0; i--) destroy_inst(hc, hc->retired[i].in);
    side_stop(&hc->side);
    if (hc->side.loaded) core_unload(&hc->store, hc->side.loaded, false);   // an offer nobody took
    free(hc->retired);
    buf_free(&hc->preview);
    buf_free(&hc->saved_state);
    pthread_mutex_destroy(&hc->offer_mu);
    free(hc);
}

HostCoreStats hostcore_stats(const HostCore *hc) {
    return (HostCoreStats){.build = hc->cur.m ? hc->cur.m->build : 0, .modules = atomic_load(&hc->side.modules), .swaps = hc->swaps,
        .rejected = atomic_load(&hc->side.rejected) + hc->main_rejected, .proven = hc->passed,
        .longest_prepare_ns = hc->last_longest, .swap_ns = hc->last_swap_ns};
}
