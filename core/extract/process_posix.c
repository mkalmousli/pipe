// Starts an isolated POSIX process with only the protocol pipes and a null stderr.
#ifndef _WIN32
#include "process.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <spawn.h>
#else
#include <sys/syscall.h>
#endif

extern char **environ;

static bool matches(const char *entry, const char *name)
{
    size_t n = strlen(name);
    return !strncmp(entry, name, n) && entry[n] == '=';
}

static char **environment(Arena *a, const XEnv *env, size_t nenv, const char **path)
{
    size_t count = 0, used = 0;
    while (environ[count])
        ++count;
    char **out = arena_alloc(a, (count + nenv + 1) * sizeof(*out));
    for (size_t i = 0; i < count; ++i) {
        size_t k = 0;
        while (k < nenv && !matches(environ[i], env[k].name))
            ++k;
        if (k == nenv)
            out[used++] = environ[i];
    }
    for (size_t k = 0; k < nenv; ++k)
        if (env[k].value)
            out[used++] = arena_fmt(a, "%s=%s", env[k].name, env[k].value);
    *path = "/usr/local/bin:/usr/bin:/bin";
    for (size_t i = 0; i < used; ++i)
        if (matches(out[i], "PATH"))
            *path = out[i] + 5;
    return out;
}

static int above_stdio(int fd)
{
    if (fd < 0 || fd > 2)
        return fd;
    int moved = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    close(fd);
    return moved;
}

static bool nonblock(int fd)
{
    return fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
}

static bool pipes(int fds[2])
{
#if defined(__APPLE__)
    if (pipe(fds))
        return false;
#else
    if (pipe2(fds, O_CLOEXEC))
        return false;
#endif
    for (int i = 0; i < 2; ++i)
        fds[i] = above_stdio(fds[i]);
    return fds[0] >= 0 && fds[1] >= 0 &&
           fcntl(fds[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(fds[1], F_SETFD, FD_CLOEXEC) == 0;
}

#if defined(__APPLE__)
static pid_t launch(const char *file, const char *const argv[], char **env, int in, int out, int err)
{
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    if (posix_spawnattr_init(&attr))
        return -1;
    pid_t pid = -1;
    if (!posix_spawn_file_actions_init(&actions)) {
        if (!posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP) &&
            !posix_spawnattr_setpgroup(&attr, 0) &&
            !posix_spawn_file_actions_adddup2(&actions, in, 0) &&
            !posix_spawn_file_actions_adddup2(&actions, out, 1) &&
            !posix_spawn_file_actions_adddup2(&actions, err, 2) &&
            posix_spawn(&pid, file, &actions, &attr, (char *const *)argv, env))
            pid = -1;
        posix_spawn_file_actions_destroy(&actions);
    }
    posix_spawnattr_destroy(&attr);
    return pid;
}
#else
static pid_t launch(const char *file, const char *const argv[], char **env, int in, int out, int err)
{
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) || lim.rlim_max > INT32_MAX)
        return -1;
    int max_fd = (int)lim.rlim_max;
    pid_t pid = fork();
    if (pid == 0) {
        if (setpgid(0, 0) || dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(err, 2) < 0)
            _exit(126);
#ifdef SYS_close_range
        if (syscall(SYS_close_range, 3u, ~0u, 0u))
#endif
            for (int fd = 3; fd < max_fd; ++fd)
                close(fd);
        execve(file, (char *const *)argv, env);
        _exit(127);
    }
    if (pid > 0)
        (void)setpgid(pid, pid);
    return pid;
}
#endif

bool xp_start(XProcess *p, const char *const argv[], const XEnv *env, size_t nenv)
{
    Arena mem = {0};
    const char *path;
    char **child_env = environment(&mem, env, nenv, &path);
    const char *file = argv[0];
    if (!strchr(file, '/')) {
        file = NULL;
        Str rest = str(path);
        while (rest.n) {
            Str dir = str_cut(&rest, ':');
            if (!dir.n)
                continue;
            const char *candidate = arena_fmt(&mem, "%.*s/%s", (int)dir.n, dir.p, argv[0]);
            if (access(candidate, X_OK) == 0) {
                file = candidate;
                break;
            }
        }
    }
    int to[2] = {-1, -1}, from[2] = {-1, -1};
    int null = above_stdio(open("/dev/null", O_WRONLY | O_CLOEXEC));
    pid_t pid = -1;
    if (file && null >= 0 && pipes(to) && pipes(from) && nonblock(to[1]) && nonblock(from[0]))
        pid = launch(file, argv, child_env, to[0], from[1], null);
    if (null >= 0)
        close(null);
    if (to[0] >= 0)
        close(to[0]);
    if (from[1] >= 0)
        close(from[1]);
    arena_free(&mem);
    if (pid > 0) {
        *p = (XProcess){pid, to[1], from[0]};
        return true;
    }
    if (to[1] >= 0)
        close(to[1]);
    if (from[0] >= 0)
        close(from[0]);
    return false;
}

int xp_read(XProcess *p, void *data, size_t n)
{
    ssize_t got = read(p->output, data, n);
    if (got < 0 && (errno == EAGAIN || errno == EINTR))
        return 0;
    return got > 0 ? (int)got : -1;
}

int xp_write(XProcess *p, const void *data, size_t n)
{
    // SIGPIPE belongs to the calling thread. Consume only a signal from this write.
    sigset_t mask, old, pending;
    sigemptyset(&mask);
    sigaddset(&mask, SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK, &mask, &old))
        return -1;
    bool had_signal = sigpending(&pending) != 0 || sigismember(&pending, SIGPIPE);
    ssize_t sent = write(p->input, data, n);
    int error = errno;
    if (sent < 0 && error == EPIPE && !had_signal &&
        !sigpending(&pending) && sigismember(&pending, SIGPIPE)) {
        int signo;
        (void)sigwait(&mask, &signo);
    }
    (void)pthread_sigmask(SIG_SETMASK, &old, NULL);
    return sent < 0 && (error == EAGAIN || error == EINTR) ? 0 : (int)sent;
}

void xp_stop(XProcess *p)
{
    if (!p->pid)
        return;
    // Keep the leader unreaped until after the group signal so its ID cannot be reused.
    (void)kill(-p->pid, SIGKILL);
    (void)kill(p->pid, SIGKILL);
    close(p->input);
    close(p->output);
    while (waitpid(p->pid, NULL, 0) < 0 && errno == EINTR) {}
    *p = (XProcess){0};
}

bool xl_take(XLock *lock, const char *path, bool shared)
{
    int fd = open(path, O_CLOEXEC | O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
    if (fd < 0)
        return false;
    if (flock(fd, LOCK_NB | (shared ? LOCK_SH : LOCK_EX))) {
        close(fd);
        return false;
    }
    *lock = (XLock){fd, true};
    return true;
}

void xl_drop(XLock *lock)
{
    if (lock->held)
        close((int)lock->handle);
    *lock = (XLock){0};
}
#endif
