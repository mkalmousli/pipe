// The crash guard: which builds may run, decided from marks that survive any kind of death.
#include "host_private.h"
#include <stdlib.h>

enum { CRASHES_NEW = 1, CRASHES_TRUSTED = 3, POWER_LOSSES = 2 };

static char *mark_path(Arena *a, const char *cores, const char *kind, u64 build) {
    return arena_fmt(a, "%s/%s-%llu", cores, kind, (unsigned long long)build);
}

static bool mark_exists(const char *cores, const char *kind, u64 build) {
    Arena a = {0};
    bool yes = file_exists(mark_path(&a, cores, kind, build));
    arena_free(&a);
    return yes;
}

static void mark_write(const char *cores, const char *kind, u64 build) {
    Arena a = {0};
    if (!file_write_atomic(mark_path(&a, cores, kind, build), "1\n", 2)) LOGW("cannot write the mark %s-%llu", kind, (unsigned long long)build);
    arena_free(&a);
}

void build_condemn(const char *cores, u64 build) {
    LOGW("core %llu will not be used again", (unsigned long long)build);
    mark_write(cores, "bad", build);
}
bool build_is_bad(const char *cores, u64 build) { return mark_exists(cores, "bad", build); }
bool build_is_proven(const char *cores, u64 build) { return mark_exists(cores, "proven", build); }

// When this computer was switched on, in unix seconds. Two readings of the same run differ by clock
// corrections only, two runs by at least a reboot.
static i64 boot_time(void) { return wall_s() - uptime_s(); }
static bool same_boot(i64 a, i64 b) { return a - b <= 5 && b - a <= 5; }

TrialVerdict trial_begin(Trial *t, const char *cores, u64 build, bool trusted) {
    Arena a = {0};
    const char *path = mark_path(&a, cores, "trial", build);
    TrialVerdict v = TRIAL_BUSY;
    HeldResult held = held_open(&t->file, path);
    t->build = build;
    if (held != HELD_OK) {
        // A data folder that cannot be written must not keep a trusted build from starting.
        if (held == HELD_FAILED) LOGW("cannot write %s", path);
        goto out;
    }
    char text[96];
    Str rest = {text, held_read(&t->file, text, sizeof text)};
    i64 boot = 0, crashes = 0, losses = 0, now = boot_time();
    bool left = str_i64(str_cut(&rest, ' '), &boot) && str_i64(str_cut(&rest, ' '), &crashes) && str_i64(str_cut(&rest, '\n'), &losses);
    if (left && crashes >= 0 && crashes < 100 && losses >= 0 && losses < 100) {
        // Holding the file means whoever wrote it is dead, and it did not get as far as removing it.
        if (same_boot(boot, now)) crashes++;
        else losses++;
        LOGW("core %llu did not survive its last start", (unsigned long long)build);
    } else crashes = losses = 0;
    v = TRIAL_GO;
    if (crashes >= (trusted ? CRASHES_TRUSTED : CRASHES_NEW) || losses >= (trusted ? CRASHES_TRUSTED : POWER_LOSSES)) {
        build_condemn(cores, build);
        held_close(&t->file, path, true);
        v = TRIAL_BAD;
        goto out;
    }
    const char *mark = arena_fmt(&a, "%lld %lld %lld\n", (long long)now, (long long)crashes, (long long)losses);
    // Only an unproven build is worth waiting for the disk; the page cache survives a crash of the process.
    if (!held_write(&t->file, path, mark, strlen(mark), !trusted)) {
        LOGW("cannot write %s", path);
        held_close(&t->file, path, true);
        v = TRIAL_BUSY;
    }
out:
    arena_free(&a);
    return v;
}

static void trial_end(Trial *t, const char *cores) {
    Arena a = {0};
    held_close(&t->file, mark_path(&a, cores, "trial", t->build), true);
    arena_free(&a);
}
void trial_drop(Trial *t, const char *cores) { trial_end(t, cores); }

void trial_pass(Trial *t, const char *cores, bool write_proven) {
    if (write_proven) mark_write(cores, "proven", t->build);   // first, so a power loss in between is harmless
    trial_end(t, cores);
}
