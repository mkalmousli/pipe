// Manager-owned protocol buffers and worker paths. A worker retains its installation lease.
#ifndef PIPE_EXTRACT_WORKER_CLIENT_H
#define PIPE_EXTRACT_WORKER_CLIENT_H
#include "updater.h"

typedef struct XRuntime {
    Arena arena;
    const char *python, *qjs, *bundled, *script, *cache, *code, *root, *marker, *ca;
    XEnv env[3];
    size_t nenv;
    bool prepared;
} XRuntime;

typedef struct XWorker {
    XProcess process;
    XLock lease;
    Buf in, out;
    size_t sent;
    u64 deadline;
    XVersion install;
    char version[XVERSION];
    unsigned broken;            // answers in a row that say yt-dlp itself failed
    bool live, ready;
} XWorker;

void xw_paths(XRuntime *r, const PipeHost *host);
bool xw_prepare(XRuntime *r);
bool xw_start(XWorker *w, const XRuntime *r, const char *install, u64 deadline);
void xw_stop(XWorker *w);
bool xw_step(XWorker *w, bool (*line)(void *, XWorker *, const J *), void *ctx);
void xw_request(XWorker *w, u64 id, XKind kind, bool full, Str query, int offset);
void xw_cancel(XWorker *w, u64 id);
void xw_probe(XWorker *w);

XResult *xr_error(u64 ticket, XKind kind, XError error, Str message);
XResult *xr_parse(u64 ticket, XKind kind, const J *j);
#endif
