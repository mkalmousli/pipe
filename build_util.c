// Ground for the build tool: text, files, running one command, running many at once. Included by build.c.

static void die(const char *f, ...) {
    va_list a;
    va_start(a, f);
    fflush(stdout);
    fprintf(stderr, "build: ");
    vfprintf(stderr, f, a);
    fprintf(stderr, "\n");
    va_end(a);
    exit(1);
}

// Nothing is ever freed: the tool runs for seconds.
static char *fmt(const char *f, ...) {
    va_list a;
    va_start(a, f);
    char *s;
    if (vasprintf(&s, f, a) < 0) die("out of memory");
    va_end(a);
    return s;
}

// ---------- lists of words: arguments, objects, sources ----------
typedef struct List { char **v; int n, cap; } List;

static void add1(List *l, const char *s) {
    if (l->n + 2 > l->cap) {
        l->cap = l->cap ? l->cap * 2 : 32;
        l->v = realloc(l->v, sizeof *l->v * (size_t)l->cap);
        if (!l->v) die("out of memory");
    }
    l->v[l->n++] = (char *)s;
    l->v[l->n] = NULL;
}
static void add_all(List *l, const char *const *v) {
    for (; *v; v++) add1(l, *v);
}
#define ADD(l, ...) add_all(l, (const char *const[]){__VA_ARGS__, NULL})
static void add_list(List *l, const List *more) {
    for (int i = 0; i < more->n; i++) add1(l, more->v[i]);
}
static int by_name(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// ---------- files ----------
static bool ends(const char *s, const char *end) {
    size_t n = strlen(s), m = strlen(end);
    return n >= m && !strcmp(s + n - m, end);
}
static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}
static void mkdirs(const char *path) {
    char *p = fmt("%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') *s = 0, mkdir(p, 0755), *s = '/';
    if (mkdir(p, 0755) && errno != EEXIST) die("cannot create %s", path);
}
static void mkdirs_for(const char *file) {
    char *p = fmt("%s", file), *s = strrchr(p, '/');
    if (s) *s = 0, mkdirs(p);
}
static char *slurp(const char *path, size_t *len) {  // NULL if it cannot be read
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *b = n < 0 ? NULL : malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) die("cannot read %s", path);
    b[n] = 0;
    fclose(f);
    if (len) *len = (size_t)n;
    return b;
}
static void spit(const char *path, const char *text) {
    mkdirs_for(path);
    FILE *f = fopen(path, "wb");
    if (!f || fputs(text, f) < 0 || fclose(f)) die("cannot write %s", path);
}
// Keeps the old file, and so its age, if the text is the same: then nothing that depends on it is rebuilt.
static void spit_if_new(const char *path, const char *text) {
    char *old = slurp(path, NULL);
    if (!old || strcmp(old, text)) spit(path, text);
}
static bool exists(const char *path) { return !access(path, F_OK); }
static int64_t mtime(const char *path) {
    struct stat st;
    return stat(path, &st) ? 0 : st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}
static int64_t newest_in(const char *path) {
    DIR *d = opendir(path);
    if (!d) return mtime(path);
    int64_t best = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "__pycache__")) continue;
        int64_t t = newest_in(fmt("%s/%s", path, e->d_name));
        if (t > best) best = t;
    }
    closedir(d);
    return best;
}
static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st)) return;
    if (!S_ISDIR(st.st_mode)) { unlink(path); return; }
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d));)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) remove_tree(fmt("%s/%s", path, e->d_name));
    if (d) closedir(d);
    rmdir(path);
}
static void report(const char *path) {
    struct stat st;
    if (stat(path, &st)) die("%s was not made", path);
    printf("  %s  %.1f MB\n", path, (double)st.st_size / 1e6);
}

// ---------- commands ----------
static double clock_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}
static char *join(const List *l) {
    size_t n = 1, at = 0;
    for (int i = 0; i < l->n; i++) n += strlen(l->v[i]) + 1;
    char *s = malloc(n);
    if (!s) die("out of memory");
    for (int i = 0; i < l->n; i++) {
        size_t w = strlen(l->v[i]);
        memcpy(s + at, l->v[i], w);
        at += w;
        s[at++] = ' ';
    }
    s[at] = 0;
    return s;
}
// As it was run, except that hundreds of object files are only counted.
static void show(const List *cmd) {
    int objects = 0;
    for (int i = 0; i < cmd->n; i++) objects += ends(cmd->v[i], ".o");
    printf("  $");
    for (int i = 0; i < cmd->n; i++)
        if (objects < 6 || !ends(cmd->v[i], ".o")) printf(" %s", cmd->v[i]);
    if (objects >= 6) printf("  (%d objects)", objects);
    printf("\n");
    fflush(stdout);
}
static pid_t start(const List *cmd, const char *log, const char *dir) {
    fflush(stdout);
    pid_t p = fork();
    if (p < 0) die("cannot start %s", cmd->v[0]);
    if (p) return p;
    if (log) {
        int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0) _exit(126);
        close(fd);
    }
    if (dir && chdir(dir)) _exit(126);
    execvp(cmd->v[0], cmd->v);
    fprintf(stderr, "build: cannot run %s\n", cmd->v[0]);
    _exit(127);
}
static int exit_code(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status); }
static int try_in(const char *dir, const List *cmd) {
    double t = clock_s();
    show(cmd);
    int st;
    if (waitpid(start(cmd, NULL, dir), &st, 0) < 0) die("lost %s", cmd->v[0]);
    double took = clock_s() - t;
    if (took > 1) printf("    %.1fs\n", took);
    return exit_code(st);
}
static void run_in(const char *dir, const List *cmd) {
    int code = try_in(dir, cmd);
    if (code) die("%s failed (%d)", cmd->v[0], code);
}
#define RUN_IN(dir, ...) do { List cmd_ = {0}; ADD(&cmd_, __VA_ARGS__); run_in(dir, &cmd_); } while (0)
#define RUN(...) RUN_IN(NULL, __VA_ARGS__)

// ---------- many commands at once ----------
typedef struct Job {
    List cmd;
    const char *label, *log, *dir;
    char *out, *cmd_text;    // a compiler job: the object, and the command it was made with
    pid_t pid;
    double start;
    struct timespec began;
    int code;
} Job;
typedef struct Jobs { Job *v; int n, cap; } Jobs;

static Job *job_new(Jobs *q) {
    if (q->n == q->cap) {
        q->cap = q->cap ? q->cap * 2 : 64;
        q->v = realloc(q->v, sizeof *q->v * (size_t)q->cap);
        if (!q->v) die("out of memory");
    }
    q->v[q->n] = (Job){0};
    return &q->v[q->n++];
}
// As many as there are processors, but every compiler needs memory too.
static int parallel(long mb_each) {
    const char *set = getenv("PIPE_JOBS");
    if (set && strtol(set, NULL, 10) > 0) return (int)strtol(set, NULL, 10);
    long cores = sysconf(_SC_NPROCESSORS_ONLN), kb = 4L << 20;
    FILE *f = fopen("/proc/meminfo", "r");
    char line[128];
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "MemAvailable: %ld", &kb) == 1) break;
    if (f) fclose(f);
    long fit = kb / 1024 / mb_each;
    long n = fit < cores ? fit : cores;
    return n < 1 ? 1 : (int)n;
}
static void job_done(Job *j, int done, int total, bool quiet) {
    size_t n = 0;
    char *text = j->log ? slurp(j->log, &n) : NULL;
    if (j->cmd_text && !j->code) {
        // The object counts as old as the start of its compiler: a source saved meanwhile is newer.
        struct timespec t[2] = {j->began, j->began};
        utimensat(AT_FDCWD, j->out, t, 0);
        spit(fmt("%s.cmd", j->out), j->cmd_text);
    } else if (j->cmd_text) unlink(j->out);
    if (!quiet || j->code || n)
        printf("  [%d/%d] %s  %.1fs%s\n", done, total, j->label, clock_s() - j->start,
               j->code ? fmt("  FAILED (%d)", j->code) : "");
    if (j->code) show(&j->cmd);
    if (n && (j->code || j->cmd_text)) fwrite(text, 1, n, stdout);
    fflush(stdout);
}
// Returns how many failed. With stop_early nothing new is started after a failure.
static int jobs_run(Jobs *q, int width, bool stop_early) {
    int next = 0, running = 0, done = 0, failed = 0;
    while (running || (next < q->n && !(failed && stop_early))) {
        if (next < q->n && running < width && !(failed && stop_early)) {
            Job *j = &q->v[next++];
            j->start = clock_s();
            clock_gettime(CLOCK_REALTIME, &j->began);
            j->pid = start(&j->cmd, j->log, j->dir);
            running++;
            continue;
        }
        int st;
        pid_t p = waitpid(-1, &st, 0);
        if (p < 0) die("lost a child process");
        for (int i = 0; i < next; i++) {
            if (q->v[i].pid != p) continue;
            q->v[i].pid = 0;
            q->v[i].code = exit_code(st);
            failed += q->v[i].code != 0;
            running--;
            job_done(&q->v[i], ++done, q->n, false);
        }
    }
    return failed;
}
