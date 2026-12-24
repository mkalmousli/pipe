// Finding, checking and loading core modules.
#include "host_private.h"
#include "../core/update/meta.h"
#include <stdlib.h>

static void fail(char *err, size_t n, const char *why) {
    if (err && n) scopy(err, n, why);
}

bool core_check(const Store *s, const char *dir, u64 *build, char *err, size_t err_len) {
    if (!s->keyed) return fail(err, err_len, "this install takes no downloaded cores"), false;
    Arena a = {0};
    Buf text = {0};
    CoreMeta m = {0};
    bool ok = false;
    if (!file_read(arena_fmt(&a, "%s/core.meta", dir), 4096, &text)) fail(err, err_len, "no core.meta");
    else if (!meta_verify((Str){text.p, text.n}, s->key, &m, err, err_len)) {}
    else if (m.abi != PIPE_ABI) fail(err, err_len, "made for another host");
    else if (strcmp(m.platform, s->platform)) fail(err, err_len, "made for another platform");
    else if (!meta_check_file(&m, arena_fmt(&a, "%s/%s", dir, PIPE_CORE_FILE))) fail(err, err_len, "size or hash is wrong");
    else ok = true;
    *build = m.build;
    buf_free(&text);
    arena_free(&a);
    return ok;
}

static bool entry_ok(const PipeCore *c, char *err, size_t err_len) {
    if (!c) return fail(err, err_len, "the core refuses this host"), false;
    if (c->abi != PIPE_ABI || !PIPE_HAS(c, destroy)) return fail(err, err_len, "wrong ABI"), false;
    if (!c->build || !c->self_test || !c->create || !c->prepare || !c->adopt || !c->frame || !c->snapshot || !c->handoff || !c->retired || !c->destroy)
        return fail(err, err_len, "incomplete function table"), false;
    return true;
}

static bool open_checked(Module *m, const char *path, u64 want, char *err, size_t err_len) {
    m->lib = module_open(path, err, err_len);
    if (!m->lib) return false;
    PipeCoreEntry entry = (PipeCoreEntry)(uintptr_t)module_symbol(m->lib, PIPE_CORE_ENTRY);
    if (!entry) return fail(err, err_len, "no " PIPE_CORE_ENTRY), false;
    m->core = entry(PIPE_ABI);
    if (!entry_ok(m->core, err, err_len)) return false;
    m->build = m->core->build;
    if (want && m->build != want) return fail(err, err_len, "the build number inside differs from its description"), false;
    return true;
}

Module *core_load(const Store *s, const char *dir, u64 newer_than, bool last_resort, char *err, size_t err_len) {
    Module *m = NEW(Module);
    Arena a = {0};
    bool condemn = false;
    u64 build = 0;
    m->bundled = !dir;
    if (dir) {
        if (!core_check(s, dir, &build, err, err_len)) goto bad;
        if (build <= newer_than) { fail(err, err_len, "not newer than the running core"); goto bad; }
        if (build_is_bad(s->cores, build)) { fail(err, err_len, "this build failed before"); goto bad; }
        m->proven = build_is_proven(s->cores, build);
        TrialVerdict v = trial_begin(&m->trial, s->cores, build, m->proven);
        if (v == TRIAL_BAD) { fail(err, err_len, "this build crashed"); goto bad; }
        if (v == TRIAL_BUSY && !m->proven) { fail(err, err_len, "another process is trying this build"); goto bad; }
        condemn = true;   // from here on it is the signed module's own fault
        if (!open_checked(m, arena_fmt(&a, "%s/%s", dir, PIPE_CORE_FILE), build, err, err_len)) goto bad;
        if (!m->proven) {
            char why[256] = "";
            if (m->core->self_test(why, sizeof why)) {
                why[sizeof why - 1] = 0;
                fail(err, err_len, arena_fmt(&a, "self test: %s", why));
                goto bad;
            }
        }
    } else {
        if (!open_checked(m, s->bundled, 0, err, err_len)) goto bad;
        if (!last_resort && build_is_bad(s->cores, m->build)) { fail(err, err_len, "the bundled core failed before"); goto bad; }
        if (trial_begin(&m->trial, s->cores, m->build, true) == TRIAL_BAD && !last_resort) { fail(err, err_len, "the bundled core crashed"); goto bad; }
    }
    arena_free(&a);
    return m;
bad:
    arena_free(&a);
    if (dir) m->build = build;
    core_unload(s, m, condemn);
    return NULL;
}

void core_unload(const Store *s, Module *m, bool condemn) {
    if (condemn) build_condemn(s->cores, m->build);
    trial_drop(&m->trial, s->cores);
    if (m->lib) module_close(m->lib);
    free(m);
}

// ---- the folder ----
typedef struct Builds { u64 v[64]; int n; } Builds;

static bool build_number(const char *name, u64 *out) {
    i64 n;
    if (name[0] < '1' || name[0] > '9' || !str_i64(str(name), &n) || n <= 0) return false;
    *out = (u64)n;
    return true;
}

static bool collect(void *ctx, const char *name, bool is_dir) {
    Builds *b = ctx;
    u64 build;
    if (is_dir && b->n < COUNT(b->v) && build_number(name, &build)) b->v[b->n++] = build;
    return true;
}

static int newest_first(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? 1 : x > y ? -1 : 0;
}

static Builds list_builds(const Store *s) {
    Builds b = {0};
    dir_list(s->cores, collect, &b);
    qsort(b.v, (size_t)b.n, sizeof *b.v, newest_first);
    return b;
}

static bool listed(const u64 *v, int n, u64 build) {
    for (int i = 0; i < n; i++) if (v[i] == build) return true;
    return false;
}

static Module *load_folder(const Store *s, u64 build) {
    Arena a = {0};
    char why[256] = "";
    Module *m = core_load(s, arena_fmt(&a, "%s/%llu", s->cores, (unsigned long long)build), 0, false, why, sizeof why);
    if (m && m->build != build) {   // a renamed folder
        core_unload(s, m, false);
        m = NULL;
        scopy(why, sizeof why, "folder and contents differ");
    }
    if (!m) LOGW("core %llu is not usable: %s", (unsigned long long)build, why);
    arena_free(&a);
    return m;
}

Module *core_load_best(const Store *s, const u64 *failed, int n_failed, char *err, size_t err_len) {
    Module *bundled = core_load(s, NULL, 0, false, err, err_len);
    if (bundled && listed(failed, n_failed, bundled->build)) {
        core_unload(s, bundled, false);
        bundled = NULL;
    }
    if (s->keyed) {
        Builds b = list_builds(s);
        // Without a usable bundled core an older download is better than nothing.
        for (int i = 0; i < b.n && b.v[i] > (bundled ? bundled->build : 0); i++) {
            if (listed(failed, n_failed, b.v[i]) || build_is_bad(s->cores, b.v[i])) continue;
            Module *m = load_folder(s, b.v[i]);
            if (!m) continue;
            if (bundled) core_unload(s, bundled, false);
            return m;
        }
    }
    if (bundled) return bundled;
    bundled = core_load(s, NULL, 0, true, err, err_len);
    if (bundled && listed(failed, n_failed, bundled->build)) {
        core_unload(s, bundled, false);
        fail(err, err_len, "no core works");
        return NULL;
    }
    return bundled;
}

typedef struct Clean { const Store *s; u64 current, previous; } Clean;

static bool clean_one(void *ctx, const char *name, bool is_dir) {
    const Clean *c = ctx;
    Arena a = {0};
    u64 build = 0;
    const char *path = arena_fmt(&a, "%s/%s", c->s->cores, name);
    if (is_dir) {
        Str n = str(name);
        bool part = str_ends(n, S(".part"));
        if (part) n.n -= 5;
        // A part of a newer build is a download that will go on.
        if (build_number(str_c(&a, n), &build) && build != c->current && (part || build != c->previous) &&
            (build < c->current || (!part && build_is_bad(c->s->cores, build))) && !dir_remove(path))
            LOGD("%s stays for now", path);
    } else if (!strncmp(name, "proven-", 7) && build_number(name + 7, &build) && build < c->current && build != c->previous) {
        file_remove(path);
    }
    // bad-<build> marks stay: a few bytes that keep an old feed from bringing the build back.
    arena_free(&a);
    return true;
}

void cores_clean(const Store *s, u64 current) {
    Clean c = {.s = s, .current = current};
    Builds b = list_builds(s);
    for (int i = 0; i < b.n && !c.previous; i++)
        if (b.v[i] < current && build_is_proven(s->cores, b.v[i]) && !build_is_bad(s->cores, b.v[i])) c.previous = b.v[i];
    dir_list(s->cores, clean_one, &c);
}
