// The only contract between the three things that are replaced independently:
//   host    the installed program: window, input, GL context, module loading. Rarely changes.
//   core    everything else, one shared library. Replaced while running, between two frames.
//   player  a playing video. Belongs to the core that opened it and OUTLIVES that core's UI: after a
//           swap the new core drives the old player through PipePlayerOps until the video ends.
//
// Rules, because old and new code meet here:
//   - Only append fields to the end of a struct. Never reorder, resize or remove. `size` says what exists;
//     use PIPE_HAS before reading a field that was added after ABI 1.
//   - Memory is freed by the module that allocated it. Never free() something from the other side.
//   - An incompatible change bumps PIPE_ABI; such a core is only used with a host that supports it.
#ifndef PIPE_ABI_H
#define PIPE_ABI_H
#include <stddef.h>
#include <stdint.h>

#define PIPE_ABI 1u
#define PIPE_HAS(p, field) ((p)->size >= offsetof(__typeof__(*(p)), field) + sizeof((p)->field))

#if defined _WIN32
#define PIPE_EXPORT __declspec(dllexport)
#else
#define PIPE_EXPORT __attribute__((visibility("default")))
#endif

// ---- input ----
enum { PIPE_EV_NONE, PIPE_EV_KEY_DOWN, PIPE_EV_KEY_UP, PIPE_EV_TEXT, PIPE_EV_POINTER_DOWN, PIPE_EV_POINTER_MOVE,
       PIPE_EV_POINTER_UP, PIPE_EV_POINTER_CANCEL, PIPE_EV_WHEEL, PIPE_EV_FOCUS, PIPE_EV_BLUR, PIPE_EV_OPEN_URL,
       PIPE_EV_SUSPEND, PIPE_EV_RESUME,
       PIPE_EV_BACK_MOVE,      // the system's back gesture is under way, x: how far, 0 to 1. Then KEY_BACK, or
       PIPE_EV_BACK_CANCEL,    // it was let go
       PIPE_EV_SEEK };         // the system's controls: go to x seconds of the video
// Printable keys use their lower-case ASCII code. A TV remote maps onto the same keys.
enum { PIPE_KEY_ENTER = 13, PIPE_KEY_ESCAPE = 27, PIPE_KEY_SPACE = 32, PIPE_KEY_BACKSPACE = 8, PIPE_KEY_TAB = 9,
       PIPE_KEY_DELETE = 127, PIPE_KEY_UP = 256, PIPE_KEY_DOWN, PIPE_KEY_LEFT, PIPE_KEY_RIGHT, PIPE_KEY_HOME, PIPE_KEY_END,
       PIPE_KEY_PAGE_UP, PIPE_KEY_PAGE_DOWN, PIPE_KEY_BACK, PIPE_KEY_MENU, PIPE_KEY_PLAY_PAUSE, PIPE_KEY_PLAY, PIPE_KEY_PAUSE,
       PIPE_KEY_STOP, PIPE_KEY_NEXT, PIPE_KEY_PREV, PIPE_KEY_REWIND, PIPE_KEY_FORWARD, PIPE_KEY_SEARCH, PIPE_KEY_F11,
       PIPE_KEY_SHUFFLE, PIPE_KEY_CLOSE };  // CLOSE ends the video
enum { PIPE_MOD_SHIFT = 1, PIPE_MOD_CTRL = 2, PIPE_MOD_ALT = 4, PIPE_MOD_META = 8, PIPE_MOD_REPEAT = 16 };
typedef struct PipeEvent {
    uint32_t type;
    int32_t key;       // KEY_*
    uint32_t mods;
    int32_t pointer;   // finger number; the mouse is 0
    int32_t button;    // 0 left or finger, 1 middle, 2 right
    uint32_t touch;    // 1 if it came from a touch screen
    float x, y;        // physical pixels, origin top left
    float dx, dy;      // WHEEL, in physical pixels
    const char *text;  // TEXT, OPEN_URL: UTF-8, valid during the call
} PipeEvent;

// ---- host ----
enum { PIPE_FORM_DESKTOP, PIPE_FORM_TOUCH, PIPE_FORM_TV };
enum { PIPE_SWAP_NONE, PIPE_SWAP_LOADING, PIPE_SWAP_PREPARING, PIPE_SWAP_DONE, PIPE_SWAP_REJECTED };
enum { PIPE_HAPTIC_TICK, PIPE_HAPTIC_FIRM };   // something snapped into place; something was picked up
typedef struct PipeHost PipeHost;
// What plays, for the controls of the system: a notification, the lock screen, headphones.
enum { PIPE_NOW_PLAYING = 1, PIPE_NOW_WAITING = 2, PIPE_NOW_LIVE = 4, PIPE_NOW_NEXT = 8, PIPE_NOW_SHUFFLE = 16 };
typedef struct PipeNow {
    uint32_t size, flags;     // PIPE_NOW_*; NEXT: there is something after it, SHUFFLE: a queue that can be mixed
    const char *title, *artist;
    const char *picture;      // path of a JPEG, PNG or WebP file, which may appear a little later; "" none
    int64_t position_us, duration_us;  // position: at this moment, goes on with `rate` while PLAYING without WAITING
    float rate;
} PipeNow;
struct PipeHost {
    uint32_t size, abi;
    void *self;
    const char *platform;     // "linux-x86_64", "windows-x86_64", "android-aarch64", "macos-aarch64", ...
    const char *data_dir;     // kept: settings, history, cores, extractor. Absolute, no trailing slash.
    const char *cache_dir;    // may be emptied by the system at any time
    const char *runtime_dir;  // read-only bundle: Python, QuickJS. "" if the install has none.
    const char *exec_dir;     // where bundled executables may be started from (Android: nativeLibraryDir)
    uint64_t host_build;
    uint32_t gles;            // 1: OpenGL ES 2+, 0: desktop OpenGL 2.1+
    // Any thread:
    void (*wake)(PipeHost *);                                  // draw a frame soon
    void (*log)(PipeHost *, int level, const char *line);      // 0 debug 1 info 2 warning 3 error
    int (*offer_core)(PipeHost *, const char *dir);            // dir holds core.<ext> + core.meta; 0 = queued
    int (*swap_state)(PipeHost *);                             // PIPE_SWAP_*
    // Main thread only:
    void *(*gl_proc)(PipeHost *, const char *name);
    void (*set_title)(PipeHost *, const char *utf8);
    void (*set_fullscreen)(PipeHost *, int on);
    int (*is_fullscreen)(PipeHost *);
    void (*text_input)(PipeHost *, int on, float x, float y, float w, float h);  // on-screen keyboard
    void (*set_clipboard)(PipeHost *, const char *utf8);
    const char *(*get_clipboard)(PipeHost *);                  // valid until the next call, never NULL
    void (*open_url)(PipeHost *, const char *url);
    void (*keep_awake)(PipeHost *, int on);                    // no screen saver while a video plays
    void (*quit)(PipeHost *);
    void *native[4];          // Android: JavaVM*, activity jobject, ANativeWindow*, AAssetManager*. Else NULL.
    // Appended; look at `size` before reading.
    const char *language;     // what the system speaks, "de-DE" or "de_DE.UTF-8"; NULL or "" unknown
    void (*haptic)(PipeHost *, int kind);     // main thread, NULL if the device cannot: PIPE_HAPTIC_*
    // Main thread, may be NULL. Called when something changed that time alone does not explain. NULL: nothing is open.
    void (*now_playing)(PipeHost *, const PipeNow *);
};

// ---- player (stable: driven across a core swap) ----
enum { PIPE_PLAYER_OPENING, PIPE_PLAYER_PLAYING, PIPE_PLAYER_PAUSED, PIPE_PLAYER_BUFFERING, PIPE_PLAYER_ENDED, PIPE_PLAYER_ERROR };
enum { PIPE_TEX_NONE, PIPE_TEX_RGBA, PIPE_TEX_I420, PIPE_TEX_NV12, PIPE_TEX_EXTERNAL };
typedef struct PipeTexture {
    uint32_t size, kind;
    uint32_t id[3];          // GL texture names, owned by the player
    int32_t width, height;   // visible picture
    float display_aspect;
    float uv[4];             // visible part: x0 y0 x1 y1
    float transform[16];     // EXTERNAL only
    float yuv[12];           // 3x4 row-major: rgb = M * (y, u, v, 1), already includes range
    uint32_t transfer;       // 0 SDR, 1 PQ, 2 HLG
    uint64_t serial;         // changes when the picture changes
} PipeTexture;
typedef struct PipePlayerState {
    uint32_t size, status;
    int64_t position_us, duration_us, buffered_us;  // duration 0: live or not known yet
    uint32_t live, needs_refresh;   // needs_refresh: the links stopped working, call refresh() with new ones
    int32_t height, fps;
    float volume, rate;
    char video_codec[16], audio_codec[16];
    uint32_t hardware;              // 1: video is decoded by hardware
    uint64_t frames_shown, frames_dropped, audio_underruns;
    char error[160];
} PipePlayerState;
typedef struct PipeStream {
    uint32_t size;
    const char *id;            // format id, equal ids are byte-identical files
    const char *url;
    const char *headers;       // "Name: value\r\n" lines, may be ""
    const char *vcodec, *acodec;  // "" when it has no such track
    int32_t height, fps, bitrate;
    int64_t bytes;             // 0 unknown
    uint32_t hls;
} PipeStream;
typedef struct PipePlayerOps {
    uint32_t size;
    // Main thread, never block:
    void (*state)(void *self, PipePlayerState *out);  // caller sets out->size
    void (*pause)(void *self, int paused);
    void (*seek)(void *self, int64_t us);
    void (*volume)(void *self, float v);
    void (*rate)(void *self, float r);
    void (*max_height)(void *self, int32_t h);        // 0: automatic, -1: only the sound
    void (*refresh)(void *self, const PipeStream *s, int32_t n);  // same video, fresh links; copies everything
    int (*texture)(void *self, uint64_t now_ns, PipeTexture *out);  // GL thread; 1 if there is a picture
    void (*close)(void *self);  // GL thread. Returns at once; threads wind down in the background.
    // Main thread: the GL context is gone and every texture name with it. Forget them without a GL call; the
    // next texture() makes new ones and shows the current picture again. Sound goes on.
    void (*gl_lost)(void *self);
} PipePlayerOps;
typedef struct PipePlayer {
    uint32_t size, abi;
    void *self;
    const PipePlayerOps *ops;
} PipePlayer;

// ---- core ----
typedef struct PipeFrame {
    uint32_t size;
    int32_t width, height;                 // physical pixels
    float scale;                           // physical pixels per design unit
    float inset_l, inset_t, inset_r, inset_b;  // covered by notches and system bars
    uint32_t form;                         // PIPE_FORM_*
    uint64_t now_ns;                       // monotonic
    const PipeEvent *events;
    int32_t n_events;
} PipeFrame;
// What one core leaves to the next. `state` is JSON: readers ignore keys they do not know and
// use defaults for missing ones, so any version can follow any other.
typedef struct PipeHandoff {
    uint32_t size;
    const char *state;     // valid until the old core is destroyed
    uint64_t state_len;
    PipePlayer player;     // ops == NULL: nothing was playing. Ownership moves to the receiver.
} PipeHandoff;
typedef struct PipeCore {
    uint32_t size, abi;
    uint64_t build;        // unix seconds; bigger is newer
    const char *version;
    // Any thread, before create(): exercise the module without window, GL or shared files. 0 = good.
    int (*self_test)(char *err, size_t err_len);
    void *(*create)(PipeHost *);       // main thread, fast, NULL on failure
    // Main thread with GL, repeated while the OLD core still draws: load fonts, shaders and the pictures
    // that are on screen in `preview` (NULL at a normal start). Return 1 when done, 0 for more, -1 failed.
    // Spend at most budget_ns per call, so no frame is late.
    int (*prepare)(void *core, const PipeHandoff *preview, uint64_t budget_ns);
    void (*adopt)(void *core, const PipeHandoff *from);  // NULL at a normal start
    // Draws. Returns ns until the next frame is needed: 0 = next vsync, UINT64_MAX = when something happens.
    uint64_t (*frame)(void *core, const PipeFrame *);
    void (*snapshot)(void *core, PipeHandoff *out);      // state only, gives nothing away
    void (*handoff)(void *core, PipeHandoff *out);       // gives the player away; no more frame() calls
    // After handoff(), main thread with GL, polled. 1: no thread and no player of this module is left, and
    // its GL objects are gone; the host unloads it. Never blocks.
    int (*retired)(void *core);
    void (*destroy)(void *core);       // program exit, or after retired() returned 1. May block briefly.
} PipeCore;
#define PIPE_CORE_ENTRY "pipe_core_entry"
typedef const PipeCore *(*PipeCoreEntry)(uint32_t host_abi);  // NULL if this host is too old
#endif
