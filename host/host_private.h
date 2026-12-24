// Shared by the host_core_*.c files only. See host_core.h for the public side.
#ifndef PIPE_HOST_PRIVATE_H
#define PIPE_HOST_PRIVATE_H
#include "host_core.h"

#define HOST_PATH 1024
#define TRIAL_NS (10ull * 1000000000ull)   // this long without a crash, and a build is proven
#define MAX_MODULES 3                      // current + retired + being prepared; later offers wait

// ---- host_module_posix.c, host_module_windows.c ----
void *module_open(const char *path, char *err, size_t err_len);
void *module_symbol(void *lib, const char *name);
void module_close(void *lib);
i64 uptime_s(void);                        // since boot, sleep included
// A file that only one living process can hold. The system lets go of it when the process dies, in any way.
typedef struct HeldFile { intptr_t h; bool on; } HeldFile;
typedef enum { HELD_OK, HELD_BUSY, HELD_FAILED } HeldResult;
HeldResult held_open(HeldFile *f, const char *path);   // creates it; BUSY: another process has it
size_t held_read(HeldFile *f, char *out, size_t cap);
// Replaces the contents. durable: file and name are on the disk when it returns.
bool held_write(HeldFile *f, const char *path, const char *p, size_t n, bool durable);
void held_close(HeldFile *f, const char *path, bool remove);

// ---- host_trial.c: which builds may be used ----
// Files in <data>/cores: trial-<build> (held while a build is on trial), proven-<build>, bad-<build>.
typedef enum { TRIAL_GO, TRIAL_BAD, TRIAL_BUSY } TrialVerdict;
typedef struct Trial { HeldFile file; u64 build; } Trial;
// Call before a build's code runs for the first time. A mark left by a dead process is counted here: one
// crash makes an unproven build bad, three in a row a trusted (proven or bundled) one.
// BUSY: another process has it on trial right now; a trusted build may be used all the same.
TrialVerdict trial_begin(Trial *t, const char *cores, u64 build, bool trusted);
void trial_drop(Trial *t, const char *cores);     // no verdict: clean exit, replaced, suspended
void trial_pass(Trial *t, const char *cores, bool write_proven);
void build_condemn(const char *cores, u64 build);
bool build_is_bad(const char *cores, u64 build);
bool build_is_proven(const char *cores, u64 build);

// ---- host_module.c: finding, checking, loading ----
typedef struct Module {
    void *lib;
    const PipeCore *core;
    u64 build;
    bool bundled, proven;
    Trial trial;            // side thread only, once that runs
    int refs;               // instances, and the hold of a candidate; main thread only
} Module;
typedef struct Store { const char *platform, *bundled; const u8 *key; bool keyed; char cores[HOST_PATH]; } Store;
// Signature, platform, ABI, size and hash of <dir>/core.*. No code of the module runs.
bool core_check(const Store *s, const char *dir, u64 *build, char *err, size_t err_len);
// Trial mark, load, self test. On failure nothing stays loaded. dir NULL: the bundled core.
// newer_than: builds up to this one are refused. last_resort: the bundled core is loaded whatever its past.
Module *core_load(const Store *s, const char *dir, u64 newer_than, bool last_resort, char *err, size_t err_len);
void core_unload(const Store *s, Module *m, bool condemn);
// The best core not listed in `failed`; newest first, then the bundled one, whatever its past, last.
Module *core_load_best(const Store *s, const u64 *failed, int n_failed, char *err, size_t err_len);
void cores_clean(const Store *s, u64 current);    // keeps the current and the newest proven one before it

// ---- host_side.c: the side thread and its orders ----
// OFFER: m is the current core, dir the new one. PASS: m is proven. CONDEMN: never use m's build
// again. UNLOAD: the last hold on m is gone.
typedef enum { JOB_OFFER, JOB_PASS, JOB_SUSPEND, JOB_RESUME, JOB_UNLOAD, JOB_CONDEMN } JobKind;
typedef struct Job { struct Job *next; JobKind kind; Module *m; char dir[HOST_PATH]; } Job;
typedef struct Side {
    PipeHost *host;
    const Store *store;
    pthread_mutex_t mu;     // never held during slow work
    pthread_cond_t cv;
    Job *first, *last;
    Module *loaded;         // result of JOB_OFFER; the main thread takes it
    bool stop;
    Thread thread;
    atomic_int answers;     // finished offers
    atomic_int modules;     // loaded now
    atomic_int rejected;
} Side;
bool side_start(Side *s, PipeHost *host, const Store *store);
void side_stop(Side *s);    // finishes the queue first, except offers
void side_post(Side *s, JobKind kind, Module *m, const char *dir);
#endif
