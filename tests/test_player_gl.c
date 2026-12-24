// The player with a real GL (EGL without a window, usually Mesa's software one): the pictures arrive in the
// textures, and after the context is lost a second context gets new ones while the sound goes on.
#include "fakes/media.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

typedef void (*GetTexImage)(unsigned, int, unsigned, unsigned, void *);
typedef void (*BindTexture)(unsigned, unsigned);
typedef unsigned (*GetError)(void);
typedef unsigned char (*IsTexture)(unsigned);

static void *gl_proc(PipeHost *h, const char *name) { (void)h; return (void *)eglGetProcAddress(name); }

static int picture(PipePlayer *p, unsigned *id)
{
    static u8 luma[160 * 90];
    PipeTexture t = {.size = sizeof t};
    if (!p->ops->texture(p->self, now_ns(), &t)) return -1;
    CHECK(t.kind == PIPE_TEX_I420 && t.id[0] && t.id[1] && t.id[2] && t.width == 160 && t.height == 90);
    ((BindTexture)eglGetProcAddress("glBindTexture"))(0x0DE1, t.id[0]);
    ((GetTexImage)eglGetProcAddress("glGetTexImage"))(0x0DE1, 0, 0x1903 /* red */, 0x1401, luma);
    ((BindTexture)eglGetProcAddress("glBindTexture"))(0x0DE1, 0);
    CHECK(((GetError)eglGetProcAddress("glGetError"))() == 0);
    *id = t.id[0];
    return picture_number(luma[45 * 160 + 40], luma[45 * 160 + 120]);
}

static i64 position(PipePlayer *p)
{
    PipePlayerState s = {.size = sizeof s};
    p->ops->state(p->self, &s);
    CHECK(s.status != PIPE_PLAYER_ERROR);
    return s.position_us;
}

int main(void)
{
    static Site site;
    setenv("PULSE_SERVER", "unix:/nonexistent", 1);     // the silent clock, not the speakers
    setenv("ALSA_CONFIG_PATH", "/dev/null", 1);
    PFNEGLGETPLATFORMDISPLAYEXTPROC get = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy = get(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
    CHECK(eglInitialize(dpy, NULL, NULL) && eglBindAPI(EGL_OPENGL_API));
    EGLContext one = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL);
    CHECK(one && eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, one));

    make_clips(&site, 8);
    site_start(&site);
    Http *http = http_new(NULL);
    PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .platform = "test", .wake = host_wake, .gl_proc = gl_proc};
    Links l;
    links_make(&l, &site, "");
    PlayerOpen o = {.host = &host, .http = http, .streams = l.s, .n_streams = 2, .screen_height = 1080, .rate = 1};
    PipePlayer p;
    CHECK(player_open(&o, &p));
    unsigned id = 0;
    u64 limit = now_ns() + 20000000000;
    while (picture(&p, &id) < 30) { CHECK(now_ns() < limit); usleep(10000); }

    p.ops->pause(p.self, 1);
    usleep(300000);
    int before = picture(&p, &id);
    i64 at = position(&p);
    CHECK(eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) && eglDestroyContext(dpy, one));
    p.ops->gl_lost(p.self);
    EGLContext two = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL);
    CHECK(two && eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, two));
    CHECK(picture(&p, &id) == before && position(&p) == at);      // paused: the very same picture again
    CHECK(((IsTexture)eglGetProcAddress("glIsTexture"))(id));

    // Lost while playing: the clock does not stop.
    p.ops->pause(p.self, 0);
    while (picture(&p, &id) < before + 10) { CHECK(now_ns() < limit); usleep(10000); }
    at = position(&p);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, two);
    p.ops->gl_lost(p.self);
    usleep(300000);
    CHECK(position(&p) - at > 200000);
    EGLContext three = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL);
    CHECK(three && eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, three));
    int n = picture(&p, &id);
    CHECK(n >= before + 10);
    while (picture(&p, &id) < n + 10) { CHECK(now_ns() < limit); usleep(10000); }
    p.ops->close(p.self);
    CHECK(!((IsTexture)eglGetProcAddress("glIsTexture"))(id));
    while (player_live_count()) usleep(1000);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, three);
    http_free(http);
    site_stop(&site);
    puts("gl: ok");
}
