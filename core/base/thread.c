// Joinable threads, condition waits, clocks, and operating-system randomness.
#include <stdio.h>
#include "base.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#elif !defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#ifdef __ANDROID__
#include <sys/syscall.h>
#else
#include <sys/random.h>
#endif
#endif

#define NS_PER_S UINT64_C(1000000000)

typedef struct ThreadStart {
    void *(*fn)(void *);
    void *arg;
    char name[64];
} ThreadStart;

static void check(int error)
{
    if (error) {
        fputs("pipe: thread or clock operation failed\n", stderr);
        abort();
    }
}

static struct timespec clock_time(clockid_t clock)
{
    struct timespec ts;
    check(clock_gettime(clock, &ts));
    return ts;
}

u64 now_ns(void)
{
    struct timespec ts = clock_time(CLOCK_MONOTONIC);
    return (u64)ts.tv_sec * NS_PER_S + (u64)ts.tv_nsec;
}

i64 wall_s(void)
{
    return (i64)time(NULL);
}

void sleep_ns(u64 ns)
{
    while (ns) {
        u64 chunk = MIN(ns, 86400 * NS_PER_S);
        struct timespec req = {(time_t)(chunk / NS_PER_S), (long)(chunk % NS_PER_S)};
        while (nanosleep(&req, &req) != 0)
            check(errno == EINTR ? 0 : errno);
        ns -= chunk;
    }
}

static void set_thread_name(const char *name)
{
    if (!*name)
        return;
#ifdef _WIN32
    typedef HRESULT (WINAPI *SetDescription)(HANDLE, PCWSTR);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    FARPROC proc = kernel ? GetProcAddress(kernel, "SetThreadDescription") : NULL;
    if (proc) {
        SetDescription set_description;
        memcpy(&set_description, &proc, sizeof(set_description));
        wchar_t wide[64];
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wide, COUNT(wide)))
            set_description(GetCurrentThread(), wide);
    }
#elif defined(__APPLE__)
    pthread_setname_np(name);
#else
    char short_name[16];
    scopy(short_name, sizeof(short_name), name);
    pthread_setname_np(pthread_self(), short_name);
#endif
}

static void *run_thread(void *arg)
{
    ThreadStart start = *(ThreadStart *)arg;
    free(arg);
    set_thread_name(start.name);
    return start.fn(start.arg);
}

bool thread_start(Thread *t, const char *name, void *(*fn)(void *), void *arg)
{
    if (t->on || !fn)
        return false;
    ThreadStart *start = NEW(ThreadStart);
    start->fn = fn;
    start->arg = arg;
    if (name)
        scopy(start->name, sizeof(start->name), name);
    if (pthread_create(&t->t, NULL, run_thread, start)) {
        free(start);
        return false;
    }
    t->on = true;
    return true;
}

void thread_join(Thread *t)
{
    if (t->on) {
        check(pthread_join(t->t, NULL));
        *t = (Thread){0};
    }
}

void cond_init(pthread_cond_t *c)
{
#if defined(_WIN32) || defined(__APPLE__)
    check(pthread_cond_init(c, NULL));
#else
    pthread_condattr_t attr;
    check(pthread_condattr_init(&attr));
    check(pthread_condattr_setclock(&attr, CLOCK_MONOTONIC));
    check(pthread_cond_init(c, &attr));
    check(pthread_condattr_destroy(&attr));
#endif
}

#if !defined(__APPLE__)
static struct timespec deadline(clockid_t clock, u64 ns)
{
    struct timespec when = clock_time(clock);
    u64 sec = ns / NS_PER_S;
    long nano = when.tv_nsec + (long)(ns % NS_PER_S);
    if (nano >= (long)NS_PER_S) {
        nano -= (long)NS_PER_S;
        ++sec;
    }
    const u64 max_sec = sizeof(time_t) == 4 ? INT32_MAX : INT64_MAX;
    if (sec > max_sec || when.tv_sec > (time_t)(max_sec - sec))
        return (struct timespec){(time_t)max_sec, (long)(NS_PER_S - 1)};
    return (struct timespec){when.tv_sec + (time_t)sec, nano};
}
#endif

bool cond_wait_ns(pthread_cond_t *c, pthread_mutex_t *m, u64 ns)
{
#ifdef __APPLE__
    struct timespec when = {(time_t)(ns / NS_PER_S), (long)(ns % NS_PER_S)};
    int result = pthread_cond_timedwait_relative_np(c, m, &when);
#elif defined(_WIN32)
    u64 start = now_ns();
    int result;
    for (u64 left = ns;;) {
        struct timespec when = deadline(CLOCK_REALTIME, MIN(left, 86400 * NS_PER_S));
        result = pthread_cond_timedwait(c, m, &when);
        if (result != ETIMEDOUT)
            break;
        u64 elapsed = now_ns() - start;
        if (elapsed >= ns)
            break;
        left = ns - elapsed;
    }
#else
    struct timespec when = deadline(CLOCK_MONOTONIC, ns);
    int result = pthread_cond_timedwait(c, m, &when);
#endif
    if (result == ETIMEDOUT)
        return false;
    check(result);
    return true;
}

bool random_bytes(void *p, size_t n)
{
#if defined(__APPLE__)
    if (n)
        arc4random_buf(p, n);
    return true;
#elif defined(_WIN32)
    u8 *out = p;
    while (n) {
        ULONG chunk = (ULONG)MIN(n, (size_t)INT_MAX);
        if (BCryptGenRandom(NULL, out, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
            return false;
        out += chunk;
        n -= chunk;
    }
    return true;
#else
    u8 *out = p;
    while (n) {
        size_t chunk = MIN(n, (size_t)256 * 1024);
#ifdef __ANDROID__
        // Bionic did not export getrandom until API 28.
        ssize_t got = syscall(SYS_getrandom, out, chunk, 0);
#else
        ssize_t got = getrandom(out, chunk, 0);
#endif
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0 && (errno == ENOSYS || errno == EPERM))
            break;
        if (got <= 0)
            return false;
        out += (size_t)got;
        n -= (size_t)got;
    }
    if (!n)
        return true;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    while (n) {
        ssize_t got = read(fd, out, MIN(n, (size_t)256 * 1024));
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0)
            break;
        out += (size_t)got;
        n -= (size_t)got;
    }
    close(fd);
    return n == 0;
#endif
}
