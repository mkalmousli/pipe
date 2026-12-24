# Android and Android TV

One APK for phones, tablets and TVs. Package `app.pipe`, minSdk 26, targetSdk 35, `arm64-v8a` and `x86_64`.
Built with clang, ecj, d8 and aapt2 from `~/Android/kit`: no SDK, no NDK, no Gradle.

## What the APK contains (contract with build_android.c)

    AndroidManifest.xml, res/, resources.arsc       aapt2, from android/AndroidManifest.xml and android/res
    classes.dex                                     ecj + d8 from android/java
    assets/runtime.stamp                            text, see below
    assets/runtime.zip                              the runtime, the same for both CPUs
    lib/<abi>/libpipe.so                            host: host/host_android*.c + the shared host files
    lib/<abi>/libpipecore.so                        the bundled core, the same file the feed offers as core.so
    lib/<abi>/libpipepy.so                          executable: host/host_android_python.c alone
    lib/<abi>/libpipeqjs.so                         executable: the QuickJS command line program
    lib/<abi>/libpython3.14.so                      and what python.org's Android build brings with it:
    lib/<abi>/libcrypto_python.so, libssl_python.so, libsqlite3_python.so
    lib/<abi>/libpyext_<module>.so                  every file of lib-dynload, renamed

- **Names.** The installer only unpacks `lib/<abi>/lib*.so`; anything else stays invisible in the APK. That is why
  programs are called `.so` too, and why `_ssl.cpython-314-aarch64-linux-android.so` becomes `libpyext__ssl.so`:
  `libpyext_` + the import name with `.` as `-` + `.so`. The launcher teaches Python this rule.
- **extractNativeLibs="true"** (in the manifest): programs must exist as files. Libraries may be deflated in the APK.
- **16 KB pages**: link everything with `-Wl,-z,max-page-size=16384`. All LOAD segments of prebuilt files have to be
  aligned to 0x4000 as well. `zipalign -P 16 -f 4`; if the kit's zipalign has no `-P`, `-p 4` is enough,
  because unpacked libraries are never mapped out of the APK.
- `assets/runtime.zip` is put into the APK **stored** (`zip -0`), so that it can be mapped instead of
  copied into memory. Inside it, entries may be stored or deflated.
- versionCode = build number (unix seconds), versionName = version of the bundled core.

### runtime.zip

    worker.py                        the worker
    lib/python3.14/**                pure Python standard library, without lib-dynload, test, idlelib, tkinter, ...
    lib/python314.zip                instead of the folder, if wanted: entries STORED (zlib is not importable yet)
    cacert.pem                       CA roots for Python's TLS. Android's own store has names OpenSSL 3 cannot look up.

Only plain files and folders; paths relative, no `..`, no links, no encryption, no ZIP64, at most 20000 entries and
512 MB. Anything else is refused as a whole (`host/host_android_unpack.c`).

`runtime.stamp` is one line of 1 to 64 characters from `[0-9A-Za-z._-]` that changes when the contents of
runtime.zip change. Best: the first 16 hex digits of its hash.

### Commands

    CC = clang --target=<cpu>-linux-android26 --sysroot=$KIT/sysroot -resource-dir=$KIT/resource -fuse-ld=lld
         --rtlib=compiler-rt --unwindlib=libunwind -std=gnu11 -D_GNU_SOURCE -O2 -fPIC -fvisibility=hidden
         -Wl,-z,max-page-size=16384 -Wl,--no-undefined
    libpipe.so    $CC -shared <host files, all host/host_android*.c included>
                      -landroid -llog -lEGL -lGLESv2 -lz -ldl -lm
    libpipepy.so  $CC -pie -DPIPE_PYTHON_LAUNCHER -I<python prefix>/include/python3.14 host/host_android_python.c
                      -L<python prefix>/lib -lpython3.14 -Wl,-rpath,'$ORIGIN' -Wl,--enable-new-dtags
    Java          ecj -source 8 -target 8 -cp $KIT/android.jar android/java ; d8 --min-api 26
    Resources     aapt2 compile --dir android/res ; aapt2 link --min-sdk-version 26 --target-sdk-version 35

`host_android_python.c` is empty without `PIPE_PYTHON_LAUNCHER`, so a wildcard over the host files is safe.
JNI functions are registered in `JNI_OnLoad`; it is the only symbol libpipe.so has to export.
