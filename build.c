// pipe's build tool. `make X` compiles this file and runs it; it prints every program it starts.
//   linux (default, quick, for developing; with FAKE=1 into out/fake: invented videos, no network) | release | run | test | kit | android | kit-android | clean
// How it works and what it needs: docs/BUILD.md
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "build_util.c"
#include "build_compile.c"

static const Target LINUX = {.name = "linux", .platform = "linux-x86_64", .system = "linux", .core_ext = "so"};
static const Target FAKE = {.name = "fake", .platform = "linux-x86_64", .system = "linux", .core_ext = "so", .fake = true};
static const Target RELEASE = {.name = "linux-release", .platform = "linux-x86_64", .system = "linux", .core_ext = "so", .optimize = true};

// Fetches and builds third-party parts if something is missing. Asks the kit script only when it or its lists changed.
static void need_kit(const Target *t) {
    char *stamp = fmt("%s/ready-%s", KIT, t->platform);
    int64_t made = mtime(stamp);
    static const char *const PARTS[] = {"kit.py", "kit.txt", "kit_base.py", "kit_android.py", "kit_ffmpeg.py", "kit_runtime.py"};
    bool old = !made;
    for (int i = 0; i < 6; i++) old |= mtime(fmt("tools/%s", PARTS[i])) >= made;
    if (!old) return;
    RUN("python3", "-I", "-B", "tools/kit.py", t->platform);
    spit(stamp, "");
}

#include "build_module.c"
#include "build_android.c"
#include "build_test.c"

static void run_program(void) {
    build_program(&LINUX);
    execl("out/linux/pipe", "out/linux/pipe", (char *)NULL);
    die("cannot start out/linux/pipe");
}
static void fetch_kit(void) {
    RUN("python3", "-I", "-B", "tools/kit.py", "refresh", LINUX.platform);
    spit(fmt("%s/ready-%s", KIT, LINUX.platform), "");
}

// The same number for everything that is made from the same files.
static void stamp_build(void) {
    static const char *const FROM[] = {"abi", "core", "host", "worker", "assets", "android", "third_party", "tools/qjs_main.c"};
    int64_t best = 0;
    for (size_t i = 0; i < sizeof FROM / sizeof *FROM; i++) {
        int64_t t = newest_in(FROM[i]);
        if (t > best) best = t;
    }
    time_t s = (time_t)(best / 1000000000);
    // One release is built on several machines: they agree on the number through the environment.
    const char *fixed = getenv("PIPE_BUILD");
    if (fixed && *fixed) {
        if (strspn(fixed, "0123456789") != strlen(fixed) || strlen(fixed) > 12) die("PIPE_BUILD is not a number");
        s = (time_t)strtoll(fixed, NULL, 10);
    }
    struct tm tm;
    gmtime_r(&s, &tm);
    BUILD = fmt("%lld", (long long)s);
    VERSION = fmt("%04d.%02d.%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    FEED = getenv("PIPE_FEED") ? getenv("PIPE_FEED") : "";
    if (strpbrk(FEED, "\"\\ \n")) die("PIPE_FEED is not a usable address");
}

int main(int argc, char **argv) {
    double began = clock_s();
    const char *what = argc > 1 ? argv[1] : "linux", *home = getenv("HOME");
    if (!home) die("HOME is not set");
    if (access("abi/pipe_abi.h", R_OK)) die("start me from the top folder of pipe");
    KIT = getenv("PIPE_KIT") ? getenv("PIPE_KIT") : fmt("%s/.cache/pipe-kit", home);
    ANDROID = fmt("%s/android", KIT);
    if (!strcmp(what, "clean")) return remove_tree("out"), 0;
    stamp_build();
    if (!strcmp(what, "linux")) build_program(getenv("FAKE") ? &FAKE : &LINUX);
    else if (!strcmp(what, "release")) build_program(&RELEASE);
    else if (!strcmp(what, "run")) run_program();
    else if (!strcmp(what, "test")) run_tests(argc > 2 ? argv[2] : NULL);
    else if (!strcmp(what, "kit")) fetch_kit();
    else if (!strcmp(what, "android")) build_android();
    else if (!strcmp(what, "kit-android")) kit_android();
    else die("unknown target '%s'; there are: linux release run test kit android kit-android clean", what);
    printf("%s: done in %.1fs\n", what, clock_s() - began);
    return 0;
}
