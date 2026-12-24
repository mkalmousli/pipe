// Everything between Java (android/java/app/pipe) and the host, both directions.
// n... functions run on Android's UI thread, java_... functions on the render thread.
#include "host_android.h"

#include <android/asset_manager_jni.h>
#include <android/native_window_jni.h>
#include <stdlib.h>

// Main.java and Screen.java repeat these numbers.
_Static_assert(PIPE_KEY_BACK == 264 && PIPE_KEY_PLAY_PAUSE == 266 && PIPE_KEY_FORWARD == 273 && PIPE_EV_POINTER_DOWN == 4 &&
               PIPE_EV_WHEEL == 8 && PIPE_FORM_TOUCH == 1 && PIPE_FORM_TV == 2 && PIPE_EV_BACK_MOVE == 14 && PIPE_EV_BACK_CANCEL == 15 &&
               PIPE_KEY_SHUFFLE == 276 && PIPE_KEY_CLOSE == 277 && PIPE_NOW_PLAYING == 1 && PIPE_NOW_SHUFFLE == 16, "numbers in Java");

static jclass main_class;            // app.pipe.Main, global reference
static _Thread_local JNIEnv *render_env;

static bool failed(JNIEnv *e)
{
    if (!(*e)->ExceptionCheck(e)) return false;
    (*e)->ExceptionDescribe(e);      // into logcat
    (*e)->ExceptionClear(e);
    return true;
}

static Buf from_java(JNIEnv *e, jstring s)
{
    Buf out = {0};
    buf_add(&out, "", 0);
    const jchar *p = s ? (*e)->GetStringChars(e, s, NULL) : NULL;
    if (p) {
        utf16_add(&out, p, (size_t)(*e)->GetStringLength(e, s));
        (*e)->ReleaseStringChars(e, s, p);
    }
    return out;
}

// ---- render thread to Java ----
void java_attach(void)
{
    JavaVMAttachArgs args = {JNI_VERSION_1_6, "pipe", NULL};
    if ((*droid.vm)->AttachCurrentThread(droid.vm, &render_env, &args) != JNI_OK) abort();
}

void java_detach(void)
{
    render_env = NULL;
    (*droid.vm)->DetachCurrentThread(droid.vm);
}

static jmethodID method(JNIEnv *e, const char *name, const char *signature)
{
    jmethodID m = (*e)->GetStaticMethodID(e, main_class, name, signature);
    if (failed(e)) LOGE("Main.%s is missing", name);
    return m;
}

void java_flag(const char *name, bool on)
{
    JNIEnv *e = render_env;
    jmethodID m = method(e, name, "(Z)V");
    if (m) (*e)->CallStaticVoidMethod(e, main_class, m, (jboolean)on);
    failed(e);
}

void java_text(const char *name, const char *utf8)
{
    JNIEnv *e = render_env;
    jmethodID m = method(e, name, "(Ljava/lang/String;)V");
    size_t n;
    u16 *wide = utf16_from(str(utf8), &n);
    jstring s = n <= INT32_MAX ? (*e)->NewString(e, wide, (jsize)n) : NULL;
    if (m && s) (*e)->CallStaticVoidMethod(e, main_class, m, s);
    failed(e);
    if (s) (*e)->DeleteLocalRef(e, s);   // this thread never returns to Java, so nothing cleans up for it
    free(wide);
}

static jstring to_java(JNIEnv *e, const char *utf8)
{
    size_t n;
    u16 *wide = utf16_from(str(utf8 ? utf8 : ""), &n);
    jstring s = n <= INT32_MAX ? (*e)->NewString(e, wide, (jsize)n) : NULL;
    free(wide);
    return s;
}

void java_now(const PipeNow *now)
{
    static const PipeNow nothing;
    const PipeNow *p = now ? now : &nothing;
    JNIEnv *e = render_env;
    jmethodID m = method(e, "now", "(ZLjava/lang/String;Ljava/lang/String;Ljava/lang/String;JJFI)V");
    jstring title = to_java(e, p->title), artist = to_java(e, p->artist), picture = to_java(e, p->picture);
    if (m && title && artist && picture)
        (*e)->CallStaticVoidMethod(e, main_class, m, (jboolean)(now != NULL), title, artist, picture, (jlong)(p->position_us / 1000),
                                   (jlong)(p->duration_us / 1000), (jdouble)p->rate, (jint)p->flags);
    failed(e);
    jstring all[] = {title, artist, picture};
    for (int i = 0; i < COUNT(all); i++)
        if (all[i]) (*e)->DeleteLocalRef(e, all[i]);
}

char *java_clipboard(void)
{
    JNIEnv *e = render_env;
    jmethodID m = method(e, "paste", "()Ljava/lang/String;");
    jstring s = m ? (*e)->CallStaticObjectMethod(e, main_class, m) : NULL;
    if (failed(e)) s = NULL;
    Buf b = from_java(e, s);
    if (s) (*e)->DeleteLocalRef(e, s);
    return b.p;
}

// ---- Java to host ----
static void push(PipeEvent ev)
{
    events_push(&droid.events, ev);
    droid_wake();
}

static void push_key(i32 key, u32 mods, bool down)
{
    push((PipeEvent){.type = down ? PIPE_EV_KEY_DOWN : PIPE_EV_KEY_UP, .key = key, .mods = mods});
}

static char *read_stamp(AAssetManager *assets)
{
    char text[80] = "";
    AAsset *a = AAssetManager_open(assets, "runtime.stamp", AASSET_MODE_BUFFER);
    int n = a ? AAsset_read(a, text, sizeof text - 1) : 0;
    if (a) AAsset_close(a);
    text[MAX(n, 0)] = 0;
    Str s = str_trim(str(text));
    if (!stamp_ok(s)) {
        LOGE("assets/runtime.stamp is missing or damaged");
        return xstrdup("");
    }
    text[s.p - text + (ptrdiff_t)s.n] = 0;
    return xstrdup(s.p);
}

static void log_line(void *ctx, int level, const char *line) { (void)ctx, droid_log(level, line); }

// Paths never change while the process lives: set them once, before the render thread exists.
static void first_start(JNIEnv *e, jstring files, jstring cache, jstring libs, jobject assets)
{
    log_to(log_line, NULL);
    events_init(&droid.events);
    droid.files = from_java(e, files).p;
    droid.cache = from_java(e, cache).p;
    droid.libs = from_java(e, libs).p;
    droid.assets_java = (*e)->NewGlobalRef(e, assets);   // keeps the native one alive
    droid.assets = AAssetManager_fromJava(e, droid.assets_java);
    droid.stamp = read_stamp(droid.assets);
    Buf data = {0}, runtime = {0};
    buf_fmt(&data, "%s/data", droid.files);
    if (*droid.stamp) buf_fmt(&runtime, "%s/runtime-%s", droid.files, droid.stamp);
    else buf_str(&runtime, "");
    droid.data = data.p, droid.runtime = runtime.p;
    if (!dir_make(droid.data)) LOGE("cannot make the data folder");
    // For the worker process: Android sets neither, and Python looks for both.
    setenv("HOME", droid.data, 1);
    setenv("TMPDIR", droid.cache, 1);
}

static void nStart(JNIEnv *e, jclass c, jobject activity, jstring files, jstring cache, jstring libs, jobject assets)
{
    (void)c;
    if (!droid.files) first_start(e, files, cache, libs, assets);
    pthread_mutex_lock(&droid.lock);
    if (droid.old_activity) (*e)->DeleteGlobalRef(e, droid.old_activity);
    droid.old_activity = droid.activity;
    droid.activity = (*e)->NewGlobalRef(e, activity);
    bool alive = droid.running && !atomic_load(&droid.quit);
    pthread_mutex_unlock(&droid.lock);
    if (alive) {
        droid_wake();
        return;
    }
    thread_join(&droid.thread);      // the previous one, if it is still closing
    atomic_store(&droid.quit, false);
    atomic_store(&droid.told, false);
    atomic_store(&droid.playing, false);
    atomic_store(&droid.unpack_stop, false);
    droid.running = true;            // no other thread is there to see it
    if (!thread_start(&droid.thread, "pipe-render", droid_main, NULL)) {
        droid.running = false;
        LOGE("cannot start a thread");
    }
}

static void nStop(JNIEnv *e, jclass c)
{
    (void)e, (void)c;
    atomic_store(&droid.told, true);
    atomic_store(&droid.quit, true);
    droid_wake();
}

static void nSurface(JNIEnv *e, jclass c, jobject surface, jint w, jint h)
{
    (void)c;
    ANativeWindow *window = surface ? ANativeWindow_fromSurface(e, surface) : NULL;
    if (window) {
        pthread_mutex_lock(&droid.lock);
        droid.screen.width = w, droid.screen.height = h;
        pthread_mutex_unlock(&droid.lock);
    }
    droid_window(window);
}

static void nScreen(JNIEnv *e, jclass c, jint form, jfloat density, jfloat hz, jint l, jint t, jint r, jint b)
{
    (void)e, (void)c;
    pthread_mutex_lock(&droid.lock);
    Screen *s = &droid.screen;
    s->form = form == PIPE_FORM_TV ? PIPE_FORM_TV : PIPE_FORM_TOUCH;
    s->density = density, s->hz = hz;
    s->inset[0] = (float)l, s->inset[1] = (float)t, s->inset[2] = (float)r, s->inset[3] = (float)b;
    pthread_mutex_unlock(&droid.lock);
    droid_wake();
}

static void nVisible(JNIEnv *e, jclass c, jboolean on)
{
    (void)e, (void)c;
    pthread_mutex_lock(&droid.lock);
    droid.visible = on;
    pthread_mutex_unlock(&droid.lock);
    droid_wake();
}

static void nFocus(JNIEnv *e, jclass c, jboolean on)
{
    (void)e, (void)c;
    push((PipeEvent){.type = on ? PIPE_EV_FOCUS : PIPE_EV_BLUR});
}

static jboolean nKey(JNIEnv *e, jclass c, jboolean down, jint code, jint meta, jint repeat, jint base, jint typed)
{
    (void)e, (void)c;
    i32 key = droid_key(code, base > 0 ? (u32)base : 0);
    u32 mods = droid_mods(meta, repeat);
    if (key) push_key(key, mods, down);
    bool text = typed >= 32 && typed != 127 && typed <= 0x10FFFF && !(mods & (PIPE_MOD_CTRL | PIPE_MOD_META));
    if (down && text) {
        char utf8[5] = "";
        utf8[utf8_put(utf8, (u32)typed)] = 0;
        push((PipeEvent){.type = PIPE_EV_TEXT, .mods = mods, .text = utf8});
    }
    return key || text;
}

static void nTap(JNIEnv *e, jclass c, jint key)
{
    (void)e, (void)c;
    push_key(key, 0, true);
    push_key(key, 0, false);
}

static void nSeek(JNIEnv *e, jclass c, jfloat seconds)
{
    (void)e, (void)c;
    if (seconds >= 0) push((PipeEvent){.type = PIPE_EV_SEEK, .x = seconds});
}

static void nPointer(JNIEnv *e, jclass c, jint type, jint pointer, jint button, jboolean touch, jfloat x, jfloat y,
                     jfloat dx, jfloat dy)
{
    (void)e, (void)c;
    if (type < PIPE_EV_POINTER_DOWN || type > PIPE_EV_WHEEL || pointer < 0 || pointer > 31) return;
    push((PipeEvent){.type = (u32)type, .pointer = pointer, .button = button, .touch = touch, .x = x, .y = y, .dx = dx, .dy = dy});
}

static void nBack(JNIEnv *e, jclass c, jint type, jfloat progress)
{
    (void)e, (void)c;
    if (type == PIPE_EV_BACK_MOVE || type == PIPE_EV_BACK_CANCEL) push((PipeEvent){.type = (u32)type, .x = progress});
}

// The keyboard changed its line from `old` to `now`.
static void nType(JNIEnv *e, jclass c, jstring old, jstring now)
{
    (void)c;
    Buf a = from_java(e, old), b = from_java(e, now);
    size_t tail;
    for (int gone = ime_diff((Str){a.p, a.n}, (Str){b.p, b.n}, &tail); gone > 0; gone--) {
        push_key(PIPE_KEY_BACKSPACE, 0, true);
        push_key(PIPE_KEY_BACKSPACE, 0, false);
    }
    if (tail < b.n) push((PipeEvent){.type = PIPE_EV_TEXT, .text = b.p + tail});
    buf_free(&a), buf_free(&b);
}

static void nOpen(JNIEnv *e, jclass c, jstring text)
{
    (void)c;
    Buf b = from_java(e, text);
    char link[4096];
    if (find_link((Str){b.p, b.n}, link, sizeof link)) push((PipeEvent){.type = PIPE_EV_OPEN_URL, .text = link});
    buf_free(&b);
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *unused)
{
    (void)unused;
    static const JNINativeMethod methods[] = {
        {"nStart", "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Landroid/content/res/AssetManager;)V", (void *)nStart},
        {"nStop", "()V", (void *)nStop},
        {"nSurface", "(Landroid/view/Surface;II)V", (void *)nSurface},
        {"nScreen", "(IFFIIII)V", (void *)nScreen},
        {"nVisible", "(Z)V", (void *)nVisible},
        {"nFocus", "(Z)V", (void *)nFocus},
        {"nKey", "(ZIIIII)Z", (void *)nKey},
        {"nTap", "(I)V", (void *)nTap},
        {"nSeek", "(F)V", (void *)nSeek},
        {"nPointer", "(IIIZFFFF)V", (void *)nPointer},
        {"nBack", "(IF)V", (void *)nBack},
        {"nType", "(Ljava/lang/String;Ljava/lang/String;)V", (void *)nType},
        {"nOpen", "(Ljava/lang/String;)V", (void *)nOpen},
    };
    JNIEnv *e;
    droid.vm = vm;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = (*e)->FindClass(e, "app/pipe/Main");
    if (!c || (*e)->RegisterNatives(e, c, methods, COUNT(methods)) != JNI_OK) return JNI_ERR;
    main_class = (*e)->NewGlobalRef(e, c);
    return main_class ? JNI_VERSION_1_6 : JNI_ERR;
}
