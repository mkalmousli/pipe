// Drives host_core offscreen (EGL pbuffer) at 60 Hz against test cores and measures.
//   harness --data D --bundled F [--key HEX] [--frames N] [--offer FRAME:DIR]... [--chain BASE:N]
//           [--play FRAME] [--close FRAME] [--lose FRAME] [--hashes FILE] [--expect-build B] [--expect-rejected N]
// --chain offers DIR BASE<k> one after the other, each as soon as the one before runs.
// --lose destroys the GL context at FRAME and makes a new one. --hashes writes one hash per frame, without
// the version mark. Input: a press lasting 9 frames every 37 frames. Exit code 0: all expectations hold.
#include "../../host/host_core.h"
#include "probe.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#define W 320
#define H 180
#define FRAME 16666667ull
const u8 PIPE_UPDATE_KEY[32];

static EGLDisplay dpy;
static EGLConfig cfg;
static EGLContext ctx;
static EGLSurface surface;
static atomic_int wakes;
static bool quit;

static void make_context(void) {
    static const EGLint attr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, attr);
    if (!eglMakeCurrent(dpy, surface, surface, ctx)) exit(3);
}
static void open_gl(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)(uintptr_t)eglGetProcAddress("eglGetPlatformDisplayEXT");
    dpy = get(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    static const EGLint want[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    static const EGLint size[] = {EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE};
    EGLint n = 0;
    if (!eglInitialize(dpy, NULL, NULL) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(dpy, want, &cfg, 1, &n) || !n) exit(3);
    surface = eglCreatePbufferSurface(dpy, cfg, size);
    make_context();
}

static void h_wake(PipeHost *h) { (void)h; atomic_fetch_add(&wakes, 1); }
static void *h_proc(PipeHost *h, const char *n) { (void)h; return (void *)(uintptr_t)eglGetProcAddress(n); }
static void h_title(PipeHost *h, const char *s) { (void)h; (void)s; }
static void h_int(PipeHost *h, int v) { (void)h; (void)v; }
static int h_is_full(PipeHost *h) { (void)h; return 0; }
static void h_input(PipeHost *h, int on, float x, float y, float w, float hh) { (void)h; (void)on; (void)x; (void)y; (void)w; (void)hh; }
static const char *h_clip(PipeHost *h) { (void)h; return ""; }
static void h_quit(PipeHost *h) { (void)h; quit = true; }

static int count_dir(const char *path) {
    int n = 0;
    DIR *d = opendir(path);
    while (d && readdir(d)) n++;
    if (d) closedir(d);
    return n - 2;
}
static int maps_with(const char *needle, int *all) {
    FILE *f = fopen("/proc/self/maps", "r");
    char line[2048];
    int n = 0;
    for (*all = 0; f && fgets(line, sizeof line, f); ++*all) n += strstr(line, needle) != NULL;
    if (f) fclose(f);
    return n;
}
static long rss_kb(void) {
    FILE *f = fopen("/proc/self/statm", "r");
    long a = 0, b = 0;
    if (f && fscanf(f, "%ld %ld", &a, &b) != 2) b = 0;
    if (f) fclose(f);
    return b * (sysconf(_SC_PAGESIZE) / 1024);
}
static u64 cpu_ns(void) {   // of this thread: what others do on the machine does not count
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (u64)t.tv_sec * 1000000000ull + (u64)t.tv_nsec;
}
static int by_size(const void *a, const void *b) { u64 x = *(const u64 *)a, y = *(const u64 *)b; return x < y ? -1 : x > y; }

typedef struct Offer { int at; const char *dir; } Offer;

int main(int argc, char **argv) {
    const char *data = NULL, *bundled = NULL, *hashes = NULL, *chain = NULL;
    Offer offers[16];
    int n_offers = 0, frames = 300, play = -1, stop = -1, lose = -1, chain_n = 0, chain_done = 0, expect_rejected = -1;
    u64 expect_build = 0;
    u8 key[32] = {0};
    for (int i = 1; i + 1 < argc; i += 2) {
        const char *k = argv[i];
        char *v = argv[i + 1];
        if (!strcmp(k, "--data")) data = v;
        else if (!strcmp(k, "--bundled")) bundled = v;
        else if (!strcmp(k, "--hashes")) hashes = v;
        else if (!strcmp(k, "--frames")) frames = (int)strtol(v, NULL, 10);
        else if (!strcmp(k, "--play")) play = (int)strtol(v, NULL, 10);
        else if (!strcmp(k, "--close")) stop = (int)strtol(v, NULL, 10);
        else if (!strcmp(k, "--lose")) lose = (int)strtol(v, NULL, 10);
        else if (!strcmp(k, "--expect-build")) expect_build = strtoull(v, NULL, 10);
        else if (!strcmp(k, "--expect-rejected")) expect_rejected = (int)strtol(v, NULL, 10);
        else if (!strcmp(k, "--key")) for (int j = 0; j < 32; j++) sscanf(v + 2 * j, "%2hhx", &key[j]);
        else if (!strcmp(k, "--offer") && n_offers < 16) { char *c = strchr(v, ':'); offers[n_offers++] = (Offer){(int)strtol(v, NULL, 10), c + 1}; }
        else if (!strcmp(k, "--chain")) { char *c = strrchr(v, ':'); *c = 0; chain = v; chain_n = (int)strtol(c + 1, NULL, 10); }
        else return fprintf(stderr, "unknown option %s\n", k), 2;
    }
    if (!data || !bundled) return 2;
    open_gl();
    PipeHost p = {.platform = "linux-x86_64", .data_dir = data, .cache_dir = data, .runtime_dir = "", .exec_dir = data, .gles = 1, .wake = h_wake, .gl_proc = h_proc,
        .set_title = h_title, .set_fullscreen = h_int, .is_fullscreen = h_is_full, .text_input = h_input, .set_clipboard = h_title, .get_clipboard = h_clip,
        .open_url = h_title, .keep_awake = h_int, .quit = h_quit};
    char err[256] = "";
    u64 t0 = now_ns();
    HostCore *hc = hostcore_init(&p, &(HostCoreOptions){.bundled_core = bundled, .update_key = key}, err, sizeof err);
    if (!hc) return fprintf(stderr, "hostcore_init: %s\n", err), 4;
    PipeHost *h = hostcore_host(hc);
    char probe_path[1100];
    snprintf(probe_path, sizeof probe_path, "%s/probe", data);
    int fd = open(probe_path, O_RDWR);
    Probe *probe = mmap(NULL, sizeof *probe, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    atomic_store(&probe->longest_gap, 0), atomic_store(&probe->gaps_over_20ms, 0), atomic_store(&probe->last_tick, 0);

    u64 *work = NEW_N(u64, frames), *shown = NEW_N(u64, frames), swap_worst = 0, prev_build = 0, slice_worst = 0, handover_worst = 0, next = 0, first_ms = 0;
    u8 *px = xalloc(W * H * 4);
    FILE *out = hashes ? fopen(hashes, "w") : NULL;
    u64 cpu_quiet = 0, cpu_swap = 0;
    int late_own = 0;
    int late = 0, late_near_swap = 0, last_swap_frame = -1000, busy_late = 0, modules_max = 0, maps0 = 0, maps1 = 0, threads0 = 0, fds0 = 0, n = 0;
    long rss0 = 0;
    bool lost_bad = false;
    for (n = 0; n < frames && !quit; n++) {
        PipeEvent ev[4];
        int ne = 0;
        if (n % 37 == 20) ev[ne++] = (PipeEvent){.type = PIPE_EV_POINTER_DOWN, .x = 5, .y = 5};
        if (n % 37 == 29) ev[ne++] = (PipeEvent){.type = PIPE_EV_POINTER_UP, .x = 5, .y = 5};
        if (n == play) ev[ne++] = (PipeEvent){.type = PIPE_EV_KEY_DOWN, .key = 'p'};
        if (n == stop) ev[ne++] = (PipeEvent){.type = PIPE_EV_KEY_DOWN, .key = 'c'};
        for (int i = 0; i < n_offers; i++) if (offers[i].at == n && h->offer_core(h, offers[i].dir)) printf("offer refused at once\n");
        HostCoreStats before = hostcore_stats(hc);
        if (chain && chain_done < chain_n && n > 30 && before.swaps == chain_done) {
            static int asked = -1;
            if (asked != chain_done) {
                char dir[1100];
                snprintf(dir, sizeof dir, "%s%d", chain, chain_done);
                asked = chain_done;
                h->offer_core(h, dir);
            }
        }
        if (n == 30) maps_with("/", &maps0), threads0 = count_dir("/proc/self/task"), fds0 = count_dir("/proc/self/fd"), rss0 = rss_kb();
        if (n == lose) {
            u64 ticks = atomic_load(&probe->ticks);
            hostcore_context_lost(hc);
            eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(dpy, ctx);
            sleep_ns(50000000);
            if (play >= 0 && atomic_load(&probe->ticks) == ticks) lost_bad = true;
            make_context();
            hostcore_context_created(hc);
            next = 0;
        }
        PipeFrame f = {.size = sizeof f, .width = W, .height = H, .scale = 1, .now_ns = (u64)n * FRAME, .events = ev, .n_events = ne};
        u64 cpu = cpu_ns(), a = now_ns();
        hostcore_frame(hc, &f);
        glFinish();
        u64 b = now_ns();
        work[n] = b - a;
        cpu = cpu_ns() - cpu;
        if (!n) first_ms = b - t0, next = 0;
        // Vsync: a picture that is not ready at its deadline is shown one interval later.
        if (!next) next = b;
        next += FRAME;
        while (b > next) next += FRAME;
        shown[n] = next;
        HostCoreStats st = hostcore_stats(hc);
        modules_max = MAX(modules_max, st.modules);
        if (st.swaps != before.swaps) {
            last_swap_frame = n;
            swap_worst = MAX(swap_worst, work[n]);
            slice_worst = MAX(slice_worst, st.longest_prepare_ns);
            handover_worst = MAX(handover_worst, st.swap_ns);
            printf("swap in frame %d: %llu -> %llu, frame %.2f ms, longest slice %.2f ms, handover %.3f ms\n", n, (unsigned long long)prev_build, (unsigned long long)st.build, (double)work[n] / 1e6, (double)st.longest_prepare_ns / 1e6, (double)st.swap_ns / 1e6);
            chain_done = st.swaps;
        }
        prev_build = st.build;
        int phase = h->swap_state(h);
        bool swapping = phase == PIPE_SWAP_LOADING || phase == PIPE_SWAP_PREPARING || n - last_swap_frame <= 5;
        if (n > 5 && n != lose) {
            if (swapping) cpu_swap = MAX(cpu_swap, cpu);
            else cpu_quiet = MAX(cpu_quiet, cpu);
        }
        if (n && n != lose && shown[n] - shown[n - 1] > FRAME * 3 / 2) {
            late++;
            late_own += cpu > FRAME * 3 / 4;
            if (n - last_swap_frame <= 5) late_near_swap++;
            else if (swapping) busy_late++;
        }
        if (out) {
            glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);
            u64 hash = 1469598103934665603ull;
            for (int y = 0; y < H; y++) for (int x = y < 8 ? 8 : 0; x < W; x++) for (int k = 0; k < 3; k++) hash = (hash ^ px[(y * W + x) * 4 + k]) * 1099511628211ull;
            fprintf(out, "%d %016llx\n", n, (unsigned long long)hash);
        }
        u64 now = now_ns();
        if (now < next) sleep_ns(next - now);
        if (chain && chain_done == chain_n && n > last_swap_frame + 90) { n++; break; }
    }
    HostCoreStats st = hostcore_stats(hc);
    int maps_all = 0, threads1 = count_dir("/proc/self/task"), fds1 = count_dir("/proc/self/fd");
    int core_maps = maps_with("/core.so", &maps1);
    int bundled_maps = maps_with(strrchr(bundled, '/') + 1, &maps_all);
    qsort(work, (size_t)n, sizeof *work, by_size);
    printf("frames %d, first picture after %.0f ms, work p50 %.2f p99 %.2f max %.2f ms, intervals > 1.5x: %d (within 5 frames of a swap: %d, while loading: %d)\n", n, (double)first_ms / 1e6,
           (double)work[n / 2] / 1e6, (double)work[n * 99 / 100] / 1e6, (double)work[n - 2] / 1e6, late, late_near_swap, busy_late);
    printf("swaps %d, rejected %d, build %llu, proven %d, modules now %d max %d, worst swap frame %.2f ms, slice %.2f ms, handover %.3f ms\n", st.swaps, st.rejected, (unsigned long long)st.build, st.proven,
           st.modules, modules_max, (double)swap_worst / 1e6, (double)slice_worst / 1e6, (double)handover_worst / 1e6);
    printf("own CPU per frame: max %.2f ms while a swap is under way, %.2f ms otherwise; late frames that were our own doing: %d\n", (double)cpu_swap / 1e6, (double)cpu_quiet / 1e6, late_own);
    printf("sound: %llu blocks, longest gap %.2f ms, gaps > 20 ms: %llu\n", (unsigned long long)atomic_load(&probe->ticks), (double)atomic_load(&probe->longest_gap) / 1e6, (unsigned long long)atomic_load(&probe->gaps_over_20ms));
    printf("maps %d -> %d, threads %d -> %d, fds %d -> %d, rss %ld -> %ld kB; mappings of the bundled core %d, of downloaded cores %d\n", maps0, maps1, threads0, threads1, fds0, fds1, rss0, rss_kb(), bundled_maps, core_maps);
    bool ok = !quit && !lost_bad && (!expect_build || st.build == expect_build) && (expect_rejected < 0 || st.rejected == expect_rejected);
    hostcore_shutdown(hc);
    if (out) fclose(out);
    munmap(probe, sizeof *probe);
    free(work), free(shown), free(px);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx), eglDestroySurface(dpy, surface), eglTerminate(dpy);
    printf("%s\n", ok ? "ok" : "NOT AS EXPECTED");
    return !ok;
}
