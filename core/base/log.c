// Log formatting and publication of the active sink.
#include <stdio.h>
#include "base.h"

#include <stdlib.h>

static pthread_mutex_t sink_lock = PTHREAD_MUTEX_INITIALIZER;
static void (*log_sink)(void *, int, const char *);
static void *sink_ctx;

void log_to(void (*sink)(void *, int, const char *), void *ctx)
{
    pthread_mutex_lock(&sink_lock);
    log_sink = sink;
    sink_ctx = ctx;
    pthread_mutex_unlock(&sink_lock);
}

void log_msg(int level, const char *fmt, ...)
{
    char local[512];
    const char *line = local;
    char *heap = NULL;

    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int n = vsnprintf(local, sizeof(local), fmt, ap);
    va_end(ap);
    if (n < 0)
        line = "log formatting failed";
    else if ((size_t)n >= sizeof(local)) {
        heap = xalloc((size_t)n + 1);
        line = vsnprintf(heap, (size_t)n + 1, fmt, copy) == n ? heap : "log formatting failed";
    }
    va_end(copy);

    pthread_mutex_lock(&sink_lock);
    void (*sink)(void *, int, const char *) = log_sink;
    void *ctx = sink_ctx;
    pthread_mutex_unlock(&sink_lock);

    // A sink may log or change the callback. Keep it outside the lock.
    if (sink)
        sink(ctx, level, line);
    else
        fprintf(stderr, "%s\n", line);
    free(heap);
}
