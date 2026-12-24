// A worker owns these pipes and its whole process group. Only the manager uses them.
#ifndef PIPE_EXTRACT_PROCESS_H
#define PIPE_EXTRACT_PROCESS_H
#include "../base/base.h"

typedef struct XProcess {
#ifdef _WIN32
    void *job, *child, *input, *output, *write_event;
    void *write_state;            // owns the buffer until the overlapped write completes
#else
    int pid, input, output;
#endif
} XProcess;

typedef struct XEnv { const char *name, *value; } XEnv;
bool xp_start(XProcess *p, const char *const argv[], const XEnv *env, size_t nenv);
// Positive byte count, zero when busy, -1 for EOF or failure.
int xp_read(XProcess *p, void *data, size_t n);
int xp_write(XProcess *p, const void *data, size_t n);
void xp_stop(XProcess *p);

typedef struct XLock { intptr_t handle; bool held; } XLock;
// Nonblocking advisory locks. Closing releases the lock, including on process exit.
bool xl_take(XLock *lock, const char *path, bool shared);
void xl_drop(XLock *lock);
#endif
