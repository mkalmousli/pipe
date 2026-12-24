# Android and Android TV

One APK for phones, tablets and TVs. Package `app.pipe`, minSdk 26, targetSdk 35, `arm64-v8a` and `x86_64`.
`make android` writes `out/android/pipe.apk` and, for the update feed, `out/android/core-android-aarch64.so` and
`core-android-x86_64.so`. No SDK, no NDK, no Gradle: `tools/kit_android.py` fetches the few files needed
into the kit, pinned by hash (`make kit-android` does only that and FFmpeg and Python). The computer brings:

    clang lld llvm (18)  default-jre-headless  zip make meson ninja-build python3

Signing: `$PIPE_KEYSTORE` (a file with one key) and `$PIPE_KEYSTORE_PASS`. Without them a key is made once in
`~/.config/pipe/android-debug.keystore`; Android only updates an app with one signed by the same key.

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
  aligned to 0x4000 as well. `zipalign -P 16 -f 4`; the build checks every library.
- `assets/runtime.zip` is put into the APK **stored** (`zip -0`), so that it can be mapped instead of
  copied into memory. Inside it, entries may be stored or deflated.
- versionCode = build number (unix seconds), versionName = version of the bundled core.

### runtime.zip

    python/lib/python314.zip         the standard library, precompiled, entries stored
    yt-dlp                           the version the install starts with
    cacert.pem                       CA roots for Python's TLS. Android's own store has names OpenSSL 3 cannot look up.

Only plain files and folders; paths relative, no `..`, no links, no encryption, no ZIP64, at most 20000 entries and
512 MB. Anything else is refused as a whole (`host/host_android_unpack.c`).

`runtime.stamp` is one line of 1 to 64 characters from `[0-9A-Za-z._-]`: the hash of the files inside.
The host unpacks to `<files>/runtime-<stamp>.tmp` on its own thread, syncs, renames to `runtime-<stamp>`, then deletes
other versions. `runtime_dir` names the final folder from the start; the file `.ready` in it says that it can be used.

## Host

- **A small Java part** (`android/java/app/pipe`), because four things exist only there: the keyboard's
  InputConnection, intents, the foreground service with media session and audio focus, and picture in picture.
  `Main` is the window, `Screen` the surface with touch and typing, `Play` the service, `Install` the APK installer.
  Everything else is C. A plain Activity instead of NativeActivity: the render thread belongs to the process,
  so playback goes on when Android throws the activity away.
- **Threads.** The render thread is the ABI's main thread: GL, frames by AChoreographer, no frame while nothing
  changes. Java's UI thread only queues events. While hidden the core gets SUSPEND, then no frames
  except for keys (lock screen, headset) and, while something plays, a few per second on `wake()`.
- **`keep_awake(1)` means "a video plays".** The host derives the service, audio focus and the playing/paused state from
  it, and the notification's title from `set_title`. So the core must leave it on while playing in the background.
  Paused in the background, the service stays ten minutes, because it could not be started again from there.
- **BACK** always goes to the core as PIPE_KEY_BACK; on its first screen the core has to call `quit()`.
- **TV**: scale is height / 540, so 2.0 at 1080p. Pressing Home pauses. Remote, gamepad and media keys: `droid_key()`.
- **Insets** include the keyboard at the bottom. Full screen on phones and tablets means landscape without bars.
- **Links**: VIEW for YouTube addresses and SEND of text; the first http(s) link becomes PIPE_EV_OPEN_URL. Since
  Android 12 the user has to switch on "open supported links" for the app in the system settings.

## Video

`core/media/decoder_android.c`: MediaCodec writes into an AImageReader, each AHardwareBuffer becomes an EGLImage on an
external texture; nothing is copied. Android's software codecs are not used, dav1d and FFmpeg are quicker. If the hardware
fails or GL cannot show its buffers, the player opens the stream again with FFmpeg.

## What can be updated without a new APK

Android lets an app load (`dlopen`) a library from its own data folder, but start programs only from
`nativeLibraryDir`, which only the installer writes. So:

| Part | Updates by itself |
|---|---|
| core, yt-dlp (pure Python) | yes |
| host, Java, Python, QuickJS | with a new APK |

A downloaded core should be made read-only before it is loaded: Android demands that for more and more kinds of code.

`Install.apk(activity, path)` installs a new APK; since Android 12 without a question once Pipe has installed itself
before. No core calls it yet: with a new ABI people have to install the new APK themselves.
