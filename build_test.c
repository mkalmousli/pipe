// `make test`: every tests/test_*.c as its own program with ASan + UBSan, and again with TSan; tests/test_*.py
// with the Python we ship. They run at the same time. `make test T=http` runs what has "http" in its name.
// Included by build.c.

// A test gets the libraries whose headers it includes.
static const char *const TEST_LIBS[][2] = {{"<EGL/", "-lEGL"}, {"<GLES2/", "-lGLESv2"}, {"<png.h>", "-lpng"}, {"<jpeglib.h>", "-ljpeg"},
    {"<openssl/", "-lssl"}, {"<openssl/", "-lcrypto"}, {"<X11/", "-lX11"}, {"<zlib.h>", "-lz"}};
// Mesa's own threads are not instrumented, so TSan reports races inside the driver.
static const char *const NO_TSAN[] = {"<EGL/"};

static void add_test_args(List *c, const char *name) {
    if (strcmp(name, "test_http")) return;
    char *dir = fmt("%s/out/test/tls", getcwd(NULL, 0));
    char *ca = fmt("%s/ca.pem", dir), *cert = fmt("%s/server.pem", dir), *key = fmt("%s/server.key", dir);
    if (!exists(cert)) {   // a throwaway authority; it exists only for this test
        mkdirs(dir);
        RUN("openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-days", "3650", "-subj",
            "/CN=pipe test CA", "-keyout", fmt("%s/ca.key", dir), "-out", ca);
        RUN("openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-days", "3650", "-subj",
            "/CN=localhost", "-addext", "subjectAltName=DNS:localhost", "-addext", "basicConstraints=critical,CA:FALSE",
            "-CA", ca, "-CAkey", fmt("%s/ca.key", dir), "-keyout", key, "-out", cert);
    }
    ADD(c, ca, cert, key);
}
static void queue_test(Jobs *q, const Target *t, const char *program, const char *name, const List *more) {
    char *here = getcwd(NULL, 0), *dir = fmt("%s/out/%s/run/%s", here, t->name, name);
    remove_tree(dir);
    mkdirs(dir);
    List c = {0};
    ADD(&c, "timeout", "-k", "5", "240", program);
    add_list(&c, more);
    Job *j = job_new(q);
    *j = (Job){.cmd = c, .label = fmt("%s (%s)", name, t->sanitize ? t->sanitize : "python"), .dir = dir, .log = fmt("%s.log", dir)};
}

// The libraries a test needs follow from what it includes, the shared part of the UI tests too.
static char *test_text(const char *src) {
    char *text = slurp(src, NULL);
    if (strstr(text, "\"touch_harness.h\"")) text = fmt("%s%s", text, slurp("tests/touch_harness.h", NULL));
    return strstr(text, "\"ui_harness.h\"") ? fmt("%s%s", text, slurp("tests/ui_harness.h", NULL)) : text;
}

static void build_tests(const Target *t, const char *only, Jobs *q) {
    List lib = {0}, objects = {0}, all = {0}, tests = {0}, ar = {0};
    core_sources(t, &lib);
    List host = {0};
    find_sources(t, "host", &host);
    for (int i = 0; i < host.n; i++)   // the window programs have their own main()
        if (strncmp(host.v[i], "host/host_linux", 15)) add1(&lib, host.v[i]);
    ADD(&lib, "host/host_android_logic.c", "host/host_android_unpack.c");  // no Android in them, so tested here
    find_sources(NULL, "tests", &all);
    for (int i = 0; i < all.n; i++) {
        const char *src = all.v[i];
        if (strncmp(src, "tests/test_", 11) || strchr(src + 11, '/') || (only && !strstr(src, only)) ||
            (!for_target(t, src) && !strstr(src, "android_logic"))) continue;   // that one needs no Android
        char *text = test_text(src);
        if (!strcmp(t->sanitize, "thread") && strstr(text, NO_TSAN[0])) continue;
        add1(&tests, src);
    }
    if (!tests.n) return;
    compile(t, &lib, &objects);
    char *archive = fmt("out/%s/libpipe.a", t->name);
    bool old = !mtime(archive);
    for (int i = 0; i < objects.n && !old; i++) old = mtime(objects.v[i]) >= mtime(archive);
    if (old) {
        unlink(archive);
        ADD(&ar, "llvm-ar-18", "rcs", archive);
        add_list(&ar, &objects);
        run_in(NULL, &ar);
    }
    List test_objects = {0};
    compile(t, &tests, &test_objects);
    for (int i = 0; i < tests.n; i++) {
        char *text = test_text(tests.v[i]), *name = fmt("%s", base_name(tests.v[i]));
        *strrchr(name, '.') = 0;
        List c = {0}, inputs = {0}, more = {0};
        compiler(t, &c);
        ADD(&c, "-fuse-ld=lld", fmt("-fsanitize=%s", t->sanitize), "-rdynamic", test_objects.v[i], archive);
        ffmpeg_libs(t, &c);
        for (size_t k = 0; k < sizeof TEST_LIBS / sizeof *TEST_LIBS; k++)
            if (strstr(text, TEST_LIBS[k][0])) add1(&c, TEST_LIBS[k][1]);
        if (strstr(text, "host_android_unpack") || strstr(text, "host_android.h")) add1(&c, "-lz");
        system_libs(t, &c);
        ADD(&inputs, test_objects.v[i], archive);
        char *program = fmt("%s/out/%s/%s", getcwd(NULL, 0), t->name, name);
        link_to(program, &c, &inputs);
        add_test_args(&more, name);
        queue_test(q, t, program, name, &more);
    }
}

static void run_tests(const char *only) {
    static const Target ASAN = {.name = "test/asan", .platform = "linux-x86_64", .system = "linux", .core_ext = "so", .sanitize = "address,undefined"};
    static const Target TSAN = {.name = "test/tsan", .platform = "linux-x86_64", .system = "linux", .core_ext = "so", .sanitize = "thread"};
    static const Target PYTHON = {.name = "test/python", .platform = "linux-x86_64", .system = "linux"};
    prepare(&LINUX);
    Jobs q = {0};
    build_tests(&ASAN, only, &q);
    build_tests(&TSAN, only, &q);
    DIR *d = opendir("tests");
    char *here = getcwd(NULL, 0);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (strncmp(e->d_name, "test_", 5) || !ends(e->d_name, ".py") || (only && !strstr(e->d_name, only))) continue;
        List more = {0};
        ADD(&more, "-I", "-B", fmt("%s/tests/%s", here, e->d_name));
        queue_test(&q, &PYTHON, fmt("%s/python/linux-x86_64/python/bin/python3", KIT), e->d_name, &more);
    }
    if (d) closedir(d);
    if (!q.n) die("no test matches '%s'", only ? only : "");
    setenv("PIPE_SOURCE", here, 1);
    setenv("ASAN_OPTIONS", "abort_on_error=0:detect_stack_use_after_return=1", 0);
    setenv("UBSAN_OPTIONS", "print_stacktrace=1", 0);
    setenv("TSAN_OPTIONS", "halt_on_error=0:second_deadlock_stack=1", 0);
    int width = parallel(500);
    printf("running %d tests, %d at once; output in out/test/*/run/*.log\n", q.n, width);
    int failed = jobs_run(&q, width, false);
    if (failed) die("%d of %d tests failed", failed, q.n);
    printf("all %d tests passed\n", q.n);
}
