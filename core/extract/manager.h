// The manager thread's state. extract.c is the main thread's side, manager.c the requests and the running
// worker, rollover.c the way from one yt-dlp version to the next. Fields below `manager only` need no lock.
#ifndef PIPE_EXTRACT_MANAGER_H
#define PIPE_EXTRACT_MANAGER_H
#include "worker_client.h"

typedef struct XTune {           // shorter in tests
    u32 ready_ms, op_ms, full_ms, probe_ms, grace_ms, backoff_ms;
    i64 check_s, broken_s;       // between looks for a new version: normally, and when something is broken
} XTune;
extern const XTune x_default_tune;

enum { QUICK, FULL };            // only X_RESOLVE has the quick one
typedef struct XLeg {            // one question to a worker
    u64 id, deadline;
    XWorker *on;
    bool open, sent, late;       // late: it was cancelled for being slow; no answer to that means a hang
} XLeg;
typedef struct XReq {
    struct XReq *next;
    u64 ticket;
    XKind kind;
    char *query;
    int offset, crashes;
    XLeg leg[2];
    XResult *failure;            // kept until the other leg or a newer yt-dlp had its chance
    bool delivered, renewed, held, degraded;
} XReq;

typedef enum { U_IDLE, U_DOWNLOAD, U_START, U_PROBE_NEW, U_PROBE_OLD, U_TRY_PREVIOUS } XPhase;
typedef enum { T_UPDATE, T_ADOPT, T_ROLLBACK } XTrial;

struct Extract {
    PipeHost *host;
    Http *http;
    XFeed feed;
    XTune tune;
    Thread manager;
    atomic_bool stop, stopped, downloaded;
    atomic_int open;             // asked and not finally answered
    atomic_bool updating;
    Cancel cancel;               // of the download
    pthread_mutex_t lock;        // held only to move pointers
    pthread_cond_t cond;
    XReq *inbox, **inbox_end;
    u64 *cancels;
    int n_cancels, cap_cancels;
    XResult **outbox;
    int n_out, cap_out;
    u64 next_ticket;
    bool force;
    XStatus status;
    // manager only
    XRuntime rt;
    XWorker slots[3], *cur, *old, *trial;  // old finishes its requests, then it ends
    XReq *reqs;
    u64 next_id, restart_at;
    unsigned fails;              // of the current worker, in a row
    bool want_check, forced;     // want_check: an answer was broken
    XStore store;
    XLock update_lock;           // one pipe process at a time updates
    XPhase phase;
    XTrial reason;
    u64 until;                   // end of a probe
    i64 retry_at, retry_gap;
    unsigned rejections;
    XDownload download;
    Thread downloader;
    char problem[160];
};

Extract *extract_new_tuned(PipeHost *host, Http *http, const XFeed *feed, const XTune *tune);

void *xm_run(void *arg);
void xm_deliver(Extract *x, XResult *r);         // takes ownership
XWorker *xm_slot(Extract *x);
void xm_send_leg(Extract *x, XReq *r, int which, XWorker *w);
void xm_release(Extract *x, bool ask_again);     // the held requests
void xm_req_free(XReq *r);
u64 xm_ms(u32 ms);                               // that far from now

void xu_step(Extract *x);                        // once per turn of the manager
void xu_probe_answer(Extract *x, XWorker *w, bool broken);
void xu_trial_lost(Extract *x);
void xu_previous_answer(Extract *x, bool works);
bool xu_fall_back(Extract *x);                   // the current version does not even start
bool xu_may_help(const Extract *x);              // is an update running or allowed now?
void xu_stop(Extract *x);
#endif
