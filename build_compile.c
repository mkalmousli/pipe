// What is compiled for which platform, with which flags, and when it is up to date. Included by build.c.

typedef struct Target {
    const char *name;        // folder in out/
    const char *platform;    // "linux-x86_64": folder in the kit, name in the feed
    const char *system;      // the _suffix of its sources
    const char *core_ext;    // so, dll, dylib
    const char *sanitize;    // tests only
    bool optimize;
    bool fake;               // see faked() in build_module.c
} Target;

static const char *KIT, *ANDROID;   // folders, absolute
static char *BUILD, *VERSION, *FEED;

static char *kit_ffmpeg(const Target *t) { return fmt("%s/ffmpeg/%s", KIT, t->platform); }
static bool is(const Target *t, const char *system) { return !strcmp(t->system, system); }
static const char *cpu(const Target *t) { return strchr(t->platform, '-') + 1; }

// ---------- sources ----------
// A platform's name between underscores in a file name means: only there. _posix is everything but Windows.
static bool for_target(const Target *t, const char *file) {
    static const char *const SYSTEMS[] = {"linux", "windows", "android", "macos", "posix"};
    char *stem = fmt("%s", base_name(file));
    *strrchr(stem, '.') = 0;
    strtok(stem, "_");
    for (char *word; (word = strtok(NULL, "_"));)
        for (int i = 0; i < 5; i++)
            if (!strcmp(word, SYSTEMS[i]))
                return i == 4 ? !is(t, "windows") : is(t, SYSTEMS[i]);
    return true;
}
static void find_sources(const Target *t, const char *dir, List *out) {
    DIR *d = opendir(dir);
    if (!d) return;
    List names = {0};
    for (struct dirent *e; (e = readdir(d));)
        if (e->d_name[0] != '.') add1(&names, fmt("%s/%s", dir, e->d_name));
    closedir(d);
    if (names.n) qsort(names.v, (size_t)names.n, sizeof *names.v, by_name);
    for (int i = 0; i < names.n; i++) {
        struct stat st;
        if (stat(names.v[i], &st)) continue;
        if (S_ISDIR(st.st_mode)) find_sources(t, names.v[i], out);
        else if (ends(names.v[i], ".c") && (!t || for_target(t, names.v[i]))) add1(out, names.v[i]);
    }
}

// ---------- flags ----------
static void compiler(const Target *t, List *c) {
    if (is(t, "windows")) ADD(c, "clang", "--target=x86_64-w64-mingw32");
    else if (is(t, "macos")) ADD(c, fmt("%s/zig/zig", KIT), "cc", "-target", fmt("%s-macos.11.0", cpu(t)));
    else if (is(t, "android"))
        ADD(c, "clang", fmt("--target=%s-linux-android26", cpu(t)), fmt("--sysroot=%s/sysroot", ANDROID),
            fmt("-resource-dir=%s/resource", ANDROID));
    else ADD(c, "clang", fmt("--target=%s-linux-gnu", cpu(t)));
}
typedef enum { OWN, VENDOR } Kind;

// Number and version change with every edit, so only the files that name them get to see them.
static void add_stamps(List *c, const char *src) {
    char *text = slurp(src, NULL);
    if (!text) die("cannot read %s", src);
    if (strstr(text, "PIPE_BUILD")) ADD(c, fmt("-DPIPE_BUILD=%sull", BUILD));
    if (strstr(text, "PIPE_HOST_BUILD")) ADD(c, fmt("-DPIPE_HOST_BUILD=%sull", BUILD));
    if (strstr(text, "PIPE_VERSION")) ADD(c, fmt("-DPIPE_VERSION=\"%s\"", VERSION));
    if (strstr(text, "PIPE_FEED")) ADD(c, fmt("-DPIPE_FEED=\"%s\"", FEED));
    free(text);
}
static List compile_command(const Target *t, const char *src, const char *obj) {
    Kind kind = strncmp(src, "third_party/", 12) ? OWN : VENDOR;
    List c = {0};
    compiler(t, &c);
    if (ends(src, ".S")) {
        ADD(&c, "-c", src, "-o", obj);
        return c;
    }
    ADD(&c, "-std=gnu11", "-D_GNU_SOURCE", "-fvisibility=hidden", "-fno-math-errno");
    if (!is(t, "windows")) ADD(&c, "-fPIC");
    else ADD(&c, "-D__USE_MINGW_ANSI_STDIO=1");
    if (kind == OWN) ADD(&c, "-Wall", "-Wextra", "-Wshadow", "-Werror");
    else ADD(&c, "-w");
    if (t->sanitize)
        ADD(&c, "-O1", "-g", fmt("-fsanitize=%s", t->sanitize), "-fno-sanitize-recover=all", "-fno-omit-frame-pointer");
    else if (t->optimize) ADD(&c, "-O2", "-DNDEBUG", "-ffunction-sections", "-fdata-sections");
    else ADD(&c, kind == OWN ? "-O1" : "-O2", "-g");
    ADD(&c, "-I.", "-DMBEDTLS_CONFIG_FILE=\"core/net/mbedtls_config.h\"", "-isystem", "third_party/mbedtls/include",
        "-isystem", "third_party/monocypher", "-isystem", "third_party/stb", "-isystem", "third_party/webp/src", "-isystem", fmt("%s/include", kit_ffmpeg(t)));
    if (strstr(src, "/mbedtls/")) ADD(&c, "-Ithird_party/mbedtls/library");
    if (strstr(src, "/webp/")) ADD(&c, "-Ithird_party/webp", "-DWEBP_USE_THREAD");   // threads: safe table set-up
    if (strstr(src, "/quickjs/") || ends(src, "qjs_main.c"))
        ADD(&c, "-DQJS_BUILD_LIBC", "-DQUICKJS_NG_BUILD", "-isystem", "third_party/quickjs");
    if (kind == OWN) add_stamps(&c, src);
    ADD(&c, "-MMD", "-MF", fmt("%s.d", obj), "-c", src, "-o", obj);
    return c;
}

// ---------- up to date ----------
static bool fresh(const char *obj, const char *cmd_text) {
    int64_t made = mtime(obj);
    if (!made) return false;
    char *old = slurp(fmt("%s.cmd", obj), NULL);
    if (!old || strcmp(old, cmd_text)) return false;
    char *deps = slurp(fmt("%s.d", obj), NULL), *at = deps ? strstr(deps, ": ") : NULL;
    for (char *w = at ? strtok(at + 2, " \\\r\n") : NULL; w; w = strtok(NULL, " \\\r\n")) {
        int64_t m = mtime(w);
        if (!m || m >= made) return false;
    }
    free(deps);
    return true;
}
// Compiles what is out of date and appends all objects to `objects`.
static void compile(const Target *t, const List *sources, List *objects) {
    Jobs q = {0};
    for (int i = 0; i < sources->n; i++) {
        const char *src = sources->v[i];
        char *obj = fmt("out/%s/obj/%s.o", t->name, strncmp(src, "out/", 4) ? src : src + 4);
        List cmd = compile_command(t, src, obj);
        char *text = join(&cmd);
        add1(objects, obj);
        bool embeds = ends(src, ".S");   // .incbin files are not in the compiler's list of dependencies
        int64_t assets = embeds ? newest_in("assets") : 0, worker = embeds ? newest_in("worker") : 0;
        if (fresh(obj, text) && (!embeds || (mtime(src) < mtime(obj) && assets < mtime(obj) && worker < mtime(obj)))) continue;
        mkdirs_for(obj);
        Job *j = job_new(&q);
        *j = (Job){.cmd = cmd, .cmd_text = text, .out = obj, .log = fmt("%s.log", obj), .label = src};
    }
    if (!q.n) return;
    int width = parallel(350);
    printf("%s: compiling %d of %d files, %d at once\n", t->name, q.n, sources->n, width);
    show(&q.v[0].cmd);
    if (jobs_run(&q, width, true)) die("%s does not compile", t->name);
}

// Links into a new file and swaps it in: a program that is running keeps the old one.
static bool link_to(const char *out, const List *cmd, const List *inputs) {
    char *text = join(cmd);
    int64_t made = mtime(out);
    bool old = !made;
    for (int i = 0; i < inputs->n && !old; i++) old = mtime(inputs->v[i]) >= made;
    char *note = fmt("%.*s.%s.cmd", (int)(base_name(out) - out), out, base_name(out));   // hidden, beside the file
    char *before = slurp(note, NULL);
    if (!old && before && !strcmp(before, text)) return false;
    mkdirs_for(out);
    List c = *cmd;
    c.v = NULL, c.n = c.cap = 0;
    add_list(&c, cmd);
    char *fresh_file = fmt("%s.new", out);
    ADD(&c, "-o", fresh_file);
    run_in(NULL, &c);
    if (rename(fresh_file, out)) die("cannot replace %s", out);
    spit(note, text);
    return true;
}
