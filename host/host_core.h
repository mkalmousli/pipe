// What every platform main shares: choosing, loading, swapping and rolling back cores.
//
// A platform main does this and nothing more about cores:
//
//     PipeHost p = { .platform = "linux-x86_64", .data_dir = ..., .wake = ..., .gl_proc = ..., ... };
//     HostCore *hc = hostcore_init(&p, &(HostCoreOptions){ .bundled_core = "/app/core.so" }, err, sizeof err);
//     loop:
//         gather events; skip drawing while the window is hidden (see hostcore_frame)
//         u64 wait = hostcore_frame(hc, &frame);       // GL context current
//         swap buffers (vsync on)
//         wait == 0: next frame at once. Otherwise block until input, wake(), or `wait` ns have passed.
//     hostcore_shutdown(hc);                           // GL context still current
//
// Threads: every function here belongs to the ONE thread that owns the GL context (the "main thread"
// of abi/pipe_abi.h; on Android the render thread), hostcore_init included. host_core has one side
// thread of its own for files, hashing, module loading and self tests. From it, and from core threads, it
// calls only PipeHost.wake and PipeHost.log: these two must be callable from any thread, at any time
// between hostcore_init and the return of hostcore_shutdown, and must not block.
#ifndef PIPE_HOST_CORE_H
#define PIPE_HOST_CORE_H
#include "../abi/pipe_abi.h"
#include "../core/base/base.h"

#if defined _WIN32
#define PIPE_CORE_FILE "core.dll"
#elif defined __APPLE__
#define PIPE_CORE_FILE "core.dylib"
#else
#define PIPE_CORE_FILE "core.so"     // Android too
#endif

typedef struct HostCore HostCore;
typedef struct HostCoreOptions {
    // The core shipped with the install, absolute path, trusted by its location. On Android the file in
    // nativeLibraryDir (needs extractNativeLibs), or a bare "libpipe_core.so" for the system loader to find.
    const char *bundled_core;
    u64 frame_ns;             // display refresh interval, 0: 16.67 ms. Change it with hostcore_set_refresh.
    const u8 *update_key;     // 32 bytes, NULL: PIPE_UPDATE_KEY. All zero: downloaded cores are never used.
} HostCoreOptions;

// The platform fills `platform`: everything in PipeHost except what host_core supplies itself:
//   size, abi               always set here
//   offer_core, swap_state  always set here
//   wake                    supplied by the platform, required
//   log                     optional; NULL: log_msg() of base.h, so log_to() decides where lines go
// All other pointers are required. The struct is COPIED; the strings in it are not and must live until
// hostcore_shutdown returns. Cores see the copy: `self` is still the platform's, but later changes (say
// native[2], the window on Android) must be made in the struct hostcore_host() returns.
// Loads the best core and creates it, so it is quick but not free. It makes no GL calls: the context may be
// created before or after, it must be current from the first hostcore_frame on.
// NULL: not even the bundled core works; err says why.
HostCore *hostcore_init(const PipeHost *platform, const HostCoreOptions *opt, char *err, size_t err_len);
PipeHost *hostcore_host(HostCore *hc);

// Draws one frame with the core that is current, and does a swap if one is due. ALWAYS draws, so always
// present afterwards. Returns ns until it wants to be called again: 0 = next vsync, UINT64_MAX = when
// something happens (input, wake, resize, expose). f->size and f->now_ns (now_ns() of base.h) must be set.
// The first call finishes loading (shaders, fonts) and takes longer. UINT64_MAX is never returned
// while a swap is under way: host_core paces that itself.
// Window hidden or minimised: do not call it, but send one frame with PIPE_EV_SUSPEND first and one with
// PIPE_EV_RESUME when it is back. While suspended the process may be killed without this counting as a
// crash of a new core. A swap waits until frames are drawn again.
// Events must be real pairs: a swap waits while a pointer is down, so an UP or CANCEL must always follow.
u64 hostcore_frame(HostCore *hc, const PipeFrame *f);
void hostcore_set_refresh(HostCore *hc, u64 frame_ns);

// Android, when the EGLContext dies (a lost EGLSurface alone needs neither call; keep the context).
//   context_lost:    call BEFORE eglDestroyContext with the context current; after EGL_CONTEXT_LOST call it
//                    with no context current. May take up to 300 ms. The state and a playing video are taken
//                    out of the core. Audio plays on. No hostcore_frame until context_created.
//   context_created: with the new context current. The next hostcore_frame shows a fresh instance of the same
//                    module with the same state and the same player.
// A core has to release its GL objects in its first retired() calls. The player is told through its gl_lost()
// and makes new textures at the next texture().
void hostcore_context_lost(HostCore *hc);
void hostcore_context_created(HostCore *hc);

// Clean exit: closes players, ends every thread, unloads. Context current. Then hc is gone.
void hostcore_shutdown(HostCore *hc);

typedef struct HostCoreStats {
    u64 build;                // of the current core
    int modules;              // loaded now: the current one, retired ones, one being prepared
    int swaps, rejected;      // since the start
    bool proven;              // the current core passed its trial
    u64 longest_prepare_ns;   // of the last swap: the longest single prepare() call
    u64 swap_ns;              // of the last swap: handoff + adopt
} HostCoreStats;
HostCoreStats hostcore_stats(const HostCore *hc);
#endif
