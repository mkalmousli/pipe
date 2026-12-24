// Included by host_linux.c. Resolves XDG paths and owns the per-data-directory socket.
#ifdef PIPE_LINUX_MAIN
enum { URL_LIMIT = 8192 };
static const char instance_name[] = ".pipe-instance.sock";

static const char *join_linux(Linux *w, const char *dir, const char *leaf)
{
    size_t n = strlen(dir);
    return arena_fmt(&w->paths, "%s%s%s", dir, n && dir[n - 1] == '/' ? "" : "/", leaf);
}

static const char *absolute_linux(Linux *w, const char *path)
{
    char cwd[PATH_MAX];
    if (*path != '/') {
        if (!getcwd(cwd, sizeof(cwd))) return NULL;
        path = join_linux(w, cwd, path);
    }
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') --n;
    return str_c(&w->paths, (Str){path, n});
}

static const char *xdg_linux(Linux *w, const char *override, const char *variable, const char *fallback)
{
    const char *value = getenv(override);
    if (value && *value) return absolute_linux(w, value);
    value = getenv(variable);
    if (value && value[0] == '/') return absolute_linux(w, join_linux(w, value, "pipe"));
    const char *home = getenv("HOME");
    if (!home || home[0] != '/') return NULL;
    return join_linux(w, home, fallback);
}

static bool paths_linux(Linux *w)
{
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0 || n >= (ssize_t)sizeof(exe) - 1) return false;
    exe[n] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash) return false;
    w->host.exec_dir = str_c(&w->paths, (Str){exe, slash == exe ? 1u : (size_t)(slash - exe)});
    const char *runtime = join_linux(w, w->host.exec_dir, "runtime");
    struct stat info;
    w->host.runtime_dir = stat(runtime, &info) == 0 && S_ISDIR(info.st_mode) ? runtime : "";
    static const char *const names[] = {"LC_ALL", "LC_MESSAGES", "LANG"};   // the first one that is set decides
    for (int i = 0; i < COUNT(names) && !w->host.language; i++) {
        const char *v = getenv(names[i]);
        if (v && *v) w->host.language = str_c(&w->paths, str(v));
    }
    w->host.data_dir = xdg_linux(w, "PIPE_DATA", "XDG_DATA_HOME", ".local/share/pipe");
    w->host.cache_dir = xdg_linux(w, "PIPE_CACHE", "XDG_CACHE_HOME", ".cache/pipe");
    return w->host.data_dir && w->host.cache_dir &&
           dir_make(w->host.data_dir) && dir_make(w->host.cache_dir);
}

static bool url_linux(const char *url)
{
    size_t n = strnlen(url, URL_LIMIT + 1);
    if (!n || n > URL_LIMIT) return false;
    size_t scheme;
    if (!strncasecmp(url, "https://", 8)) scheme = 8;
    else if (!strncasecmp(url, "http://", 7)) scheme = 7;
    else return false;
    if (scheme >= n || strchr("/?#", url[scheme])) return false;
    for (size_t i = scheme; i < n; ++i)
        if ((unsigned char)url[i] <= 32 || (unsigned char)url[i] == 127) return false;
    return true;
}

static bool same_user_linux(int fd)
{
    struct ucred peer;
    socklen_t size = sizeof(peer);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
           size == sizeof(peer) && peer.uid == geteuid();
}

static int connect_instance_linux(LinuxInstance *instance, const char *url)
{
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int result = -1;
    if (connect(fd, (struct sockaddr *)&instance->address, sizeof(instance->address)) == 0 &&
        same_user_linux(fd)) {
        size_t n = strlen(url) + 1;
        if (send(fd, url, n, MSG_NOSIGNAL) == (ssize_t)n) result = 0;
    }
    close(fd);
    return result;
}

static int start_instance_linux(Linux *w, const char *url)
{
    LinuxInstance *instance = &w->instance;
    struct stat info;
    instance->dir = open(w->host.data_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (instance->dir < 0 || fstat(instance->dir, &info) ||
        info.st_uid != geteuid() || (info.st_mode & (S_IWGRP | S_IWOTH))) return -1;
    instance->lock = openat(instance->dir, ".pipe-instance.lock",
                            O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_RDONLY | O_NONBLOCK, 0600);
    if (instance->lock < 0 || fstat(instance->lock, &info) || !S_ISREG(info.st_mode) ||
        info.st_uid != geteuid() || (info.st_mode & 077)) return -1;
    instance->address.sun_family = AF_UNIX;
    int n = snprintf(instance->address.sun_path, sizeof(instance->address.sun_path),
                     "/proc/self/fd/%d/%s", instance->dir, instance_name);
    if (n < 0 || n >= (int)sizeof(instance->address.sun_path)) return -1;
    u64 deadline = after_linux(now_ns(), 2000000000);
    for (;;) {
        if (flock(instance->lock, LOCK_EX | LOCK_NB) == 0) break;
        if (errno != EWOULDBLOCK && errno != EINTR) return -1;
        if (!connect_instance_linux(instance, url)) return 0;
        if (now_ns() >= deadline) return -1;
        sleep_ns(10000000);
    }
    if (fstatat(instance->dir, instance_name, &info, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISSOCK(info.st_mode) || info.st_uid != geteuid() ||
            unlinkat(instance->dir, instance_name, 0)) return -1;
    } else if (errno != ENOENT) return -1;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    mode_t previous = umask(0177);
    int status = bind(fd, (struct sockaddr *)&instance->address, sizeof(instance->address));
    umask(previous);
    if (status) {
        close(fd);
        return -1;
    }
    instance->listener = fd;
    return listen(fd, COUNT(instance->clients)) == 0 ? 1 : -1;
}

static void raise_linux(Linux *w);

static void accept_linux(Linux *w)
{
    LinuxInstance *instance = &w->instance;
    for (int i = 0; i < COUNT(instance->clients); ++i) {
        if (instance->clients[i].fd < 0) {
            int fd = accept4(instance->listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
            if (fd < 0) continue;
            if (!same_user_linux(fd)) {
                close(fd);
                continue;
            }
            instance->clients[i].fd = fd;
            instance->clients[i].until = after_linux(now_ns(), 1000000000);
        }
        int fd = instance->clients[i].fd;
        char url[URL_LIMIT + 1];
        ssize_t n = recv(fd, url, sizeof(url), MSG_TRUNC);
        if (n < 0 && (errno == EAGAIN || errno == EINTR) && now_ns() < instance->clients[i].until)
            continue;
        if (n > 0 && n <= (ssize_t)sizeof(url) && url[n - 1] == 0 &&
            strlen(url) == (size_t)n - 1 && (!*url || url_linux(url))) {
            if (*url) enqueue_linux(w, (PipeEvent){.type = PIPE_EV_OPEN_URL, .text = url});
            raise_linux(w);
        }
        close(fd);
        instance->clients[i].fd = -1;
    }
}

static void close_instance_linux(LinuxInstance *instance)
{
    for (int i = 0; i < COUNT(instance->clients); ++i)
        if (instance->clients[i].fd >= 0) close(instance->clients[i].fd);
    if (instance->listener >= 0) {
        unlinkat(instance->dir, instance_name, 0);
        close(instance->listener);
    }
    if (instance->lock >= 0) close(instance->lock);
    if (instance->dir >= 0) close(instance->dir);
}
#endif
