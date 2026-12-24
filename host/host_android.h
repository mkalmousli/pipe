// Shared by host_android.c (render thread, GL, frames) and host_android_jni.c (everything Java).
#ifndef PIPE_HOST_ANDROID_H
#define PIPE_HOST_ANDROID_H
#include "host_android_logic.h"
#include "host_core.h"

#include <android/looper.h>
#include <android/native_window.h>
#include <jni.h>

typedef struct Screen {      // what Java knows about the display; guarded by Droid.lock
    int width, height;
    float inset[4];          // left, top, right, bottom in pixels, the keyboard included
    float density, hz;
    u32 form;
} Screen;

// One per process, like the activity. The UI thread writes what the render thread should have; the render
// thread takes it over between two frames.
typedef struct Droid {
    pthread_mutex_t lock;
    pthread_cond_t changed;  // the render thread took over `window`, or ended
    JavaVM *vm;
    Thread thread;           // UI thread only
    bool running;            // guarded by lock
    ALooper *looper;         // guarded by lock, NULL while the render thread is not there
    ANativeWindow *window;   // wanted; one reference
    u32 window_wish, window_done;    // counts changes of `window`
    bool visible;
    Screen screen;
    jobject activity, old_activity;  // global references; old: the render thread may still show it to the core
    jobject assets_java;
    void *assets;            // AAssetManager*
    char *files, *data, *cache, *libs, *runtime, *stamp;
    atomic_bool woken, quit, playing, unpack_stop;
    atomic_bool told;        // Java said stop: do not close the activity, by then it may be the next one
    EventQueue events;
} Droid;
extern Droid droid;

// ---- host_android.c ----
void *droid_main(void *unused);      // the render thread
void droid_wake(void);               // any thread
void droid_window(ANativeWindow *w); // UI thread; takes the reference. Returns when the old one is no longer used.
void droid_log(int level, const char *line);

// ---- host_android_jni.c: calls into Java, from the render thread ----
void java_attach(void);
void java_detach(void);
void java_flag(const char *method, bool on);    // static void method(boolean)
void java_text(const char *method, const char *utf8);   // static void method(String)
void java_now(const PipeNow *now);               // static void now(...)
char *java_clipboard(void);                     // free() it; never NULL
#endif
