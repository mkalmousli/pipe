// `make android`: one APK for phones, tablets and TVs with both CPUs, and the cores for the update feed.
// What lies where in the APK and why: docs/ANDROID.md. Included by build.c.

static const Target DROIDS[2] = {
    {.name = "android/aarch64", .platform = "android-aarch64", .system = "android", .core_ext = "so", .optimize = true},
    {.name = "android/x86_64", .platform = "android-x86_64", .system = "android", .core_ext = "so", .optimize = true},
};
static const char *const ABIS[2] = {"arm64-v8a", "x86_64"};
#define APK "out/android/apk"   // the contents, as they go into the APK

static void kit_android(void) {
    for (int i = 0; i < 2; i++) need_kit(&DROIDS[i]);
}

// A shell line, for what needs a pattern or another folder. Paths come in as arguments and are not parsed.
#define SHELL(script, ...) RUN("sh", "-ec", script, "sh", __VA_ARGS__)

static char *build_launcher(const Target *t) {
    List c = {0}, in = {0};
    char *python = fmt("%s/python/android", KIT);
    ADD(&in, "host/host_android_python.c", fmt("%s/.recipe", python));
    compiler(t, &c);
    ADD(&c, "-std=gnu11", "-D_GNU_SOURCE", "-DPIPE_PYTHON_LAUNCHER", "-O2", "-fPIC", "-Wall", "-Wextra", "-Wshadow", "-Werror",
        "-isystem", fmt("%s/include/%s", python, cpu(t)), "host/host_android_python.c", "-pie");
    link_flags(t, &c);
    ADD(&c, fmt("-L%s/jni/%s", python, cpu(t)), "-lpython3.14", "-ldl", "-Wl,-rpath,$ORIGIN", "-Wl,--enable-new-dtags");
    char *out = fmt("out/%s/libpipepy.so", t->name);
    link_to(out, &c, &in);
    return out;
}

// Every library must find what it needs: in the APK or among the libraries Android promises to apps.
// With 16 KB pages, a segment aligned to less does not load.
static void check_libraries(const char *dir) {
    static const char SCRIPT[] =
        "public=' libandroid.so liblog.so libEGL.so libGLESv2.so libmediandk.so libaaudio.so libnativewindow.so libz.so libdl.so libm.so libc.so '\n"
        "for f in \"$1\"/*.so; do\n"
        "  for n in $(llvm-readelf-18 -d \"$f\" | sed -n 's/.*(NEEDED).*\\[\\(.*\\)\\]/\\1/p'); do\n"
        "    case \"$public\" in *\" $n \"*) ;; *) [ -e \"$1/$n\" ] || { echo \"$f needs $n\"; exit 1; } ;; esac\n"
        "  done\n"
        "  for a in $(llvm-readelf-18 -lW \"$f\" | awk '$1 == \"LOAD\" {print $NF}'); do\n"
        "    [ $((a % 16384)) = 0 ] || { echo \"$f has a segment aligned to $a\"; exit 1; }\n"
        "  done\n"
        "done";
    SHELL(SCRIPT, dir);
}

static void put_libraries(int i) {
    const Target *t = &DROIDS[i];
    char *dir = fmt(APK "/lib/%s", ABIS[i]);
    char *host = build_host(t), *core = build_core(t), *qjs = build_qjs(t), *python = build_launcher(t);
    mkdirs(dir);
    RUN("cp", host, qjs, python, dir);
    RUN("cp", core, fmt("%s/libpipecore.so", dir));
    RUN("cp", core, fmt("out/android/core-%s.so", t->platform));   // the same bytes, for the feed
    SHELL("cp \"$1\"/*.so \"$2\"", fmt("%s/python/android/jni/%s", KIT, cpu(t)), dir);
    check_libraries(dir);
}

// The stamp is the hash of the files, not of the zip, which contains times.
static void put_runtime(void) {
    const char *dir = "out/android/runtime", *lib = "out/android/runtime/python/lib";
    remove_tree(dir);
    mkdirs(lib), mkdirs(APK "/assets");
    RUN("cp", fmt("%s/python/android/python314.zip", KIT), lib);
    RUN("cp", fmt("%s/python/android/LICENSE.txt", KIT), "out/android/runtime/python");
    RUN("cp", fmt("%s/common/yt-dlp", KIT), fmt("%s/roots/cacert.pem", KIT), dir);
    SHELL("cd \"$1\"; zip -qrX ../apk/assets/runtime.zip .\n"
          "find . -type f | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -c1-16 > ../apk/assets/runtime.stamp", dir);
}

static void put_java(void) {
    char *jar = fmt("%s/android.jar", ANDROID);
    remove_tree("out/android/classes");
    RUN("java", "-jar", fmt("%s/ecj.jar", ANDROID), "-source", "8", "-target", "8", "-nowarn", "-cp", jar, "-d", "out/android/classes", "android/java");
    SHELL("cd \"$1\"; rm -f ../classes.jar; zip -qr ../classes.jar .", "out/android/classes");
    RUN("java", "-cp", fmt("%s/d8.jar", ANDROID), "com.android.tools.r8.D8", "--release", "--min-api", "26", "--lib", jar,
        "--output", APK, "out/android/classes.jar");
}

// $PIPE_KEYSTORE with $PIPE_KEYSTORE_PASS, one key in it. Without them a key of this computer: Android
// then refuses to update an app that was signed elsewhere, but everything else works.
static void sign_apk(const char *from, const char *to) {
    const char *store = getenv("PIPE_KEYSTORE"), *pass = "env:PIPE_KEYSTORE_PASS";
    if (store && *store) {
        if (!getenv("PIPE_KEYSTORE_PASS")) die("PIPE_KEYSTORE is set, but PIPE_KEYSTORE_PASS is not");
        if (access(store, R_OK)) die("cannot read the keystore in PIPE_KEYSTORE");
    } else {
        store = fmt("%s/.config/pipe/android-debug.keystore", getenv("HOME")), pass = "pass:android";
        if (!exists(store)) {
            mkdirs_for(store);
            RUN("keytool", "-genkeypair", "-keystore", store, "-storepass", "android", "-alias", "pipe", "-keyalg", "RSA",
                "-keysize", "3072", "-validity", "20000", "-dname", "CN=pipe debug");
        }
        printf("  signing with this computer's debug key\n");
    }
    char *tool = fmt("%s/apksigner.jar", ANDROID);
    RUN("java", "-jar", tool, "sign", "--ks", store, "--ks-pass", pass, "--v4-signing-enabled", "false", "--out", to, from);
    RUN("java", "-jar", tool, "verify", "--min-sdk-version", "26", to);
}

static void build_android(void) {
    kit_android();
    remove_tree(APK);
    write_update_key();
    write_assets();
    for (int i = 0; i < 2; i++) put_libraries(i);
    put_runtime();
    put_java();
    char *aapt = fmt("%s/aapt2", ANDROID), *align = fmt("%s/zipalign", ANDROID);
    RUN(aapt, "compile", "--dir", "android/res", "-o", "out/android/res.zip");
    RUN(aapt, "link", "-o", "out/android/raw.apk", "-I", fmt("%s/android.jar", ANDROID), "out/android/res.zip", "--manifest",
        "android/AndroidManifest.xml", "--min-sdk-version", "26", "--target-sdk-version", "35", "--version-code", BUILD, "--version-name", VERSION);
    // runtime.zip stays as it is, so that the app can map it; it is compressed already.
    SHELL("cd \"$1\"; zip -q0rX ../raw.apk assets; zip -qrX ../raw.apk classes.dex lib", APK);
    RUN(align, "-P", "16", "-f", "4", "out/android/raw.apk", "out/android/aligned.apk");
    RUN(align, "-c", "-P", "16", "4", "out/android/aligned.apk");
    sign_apk("out/android/aligned.apk", "out/android/pipe.apk");
    RUN("rm", "-f", "out/android/raw.apk", "out/android/aligned.apk", "out/android/res.zip", "out/android/classes.jar");
    report("out/android/pipe.apk");
    for (int i = 0; i < 2; i++) report(fmt("out/android/core-%s.so", DROIDS[i].platform));
}
