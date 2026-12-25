// Stands in for core/media: a clock and a moving test picture, no sound. Counts as alive until it is closed.
#include <math.h>
#include <stdlib.h>

#include "../../core/media/player.h"

#ifndef GL_TEXTURE_2D
#define GL_TEXTURE_2D 0x0de1
#endif
enum { FAKE_W = 320, FAKE_H = 180 };
typedef struct FakePlayer {
    PipeHost *host;
    u64 at, opened;          // when `base` was true
    i64 base, duration;
    bool paused;
    float volume, rate;
    int height;
    unsigned texture;
    u64 serial;
    u8 pixels[FAKE_W * FAKE_H * 4];
} FakePlayer;
static atomic_int fake_players;
static int fake_status = -1;       // tests: say this instead, with so much in reserve
static i64 fake_ahead = 60000000;

static i64 fake_position(const FakePlayer *p)
{
    i64 us = p->base + (p->paused ? 0 : (i64)((double)(now_ns() - p->at) / 1000 * (double)p->rate));
    return p->duration > 0 ? MIN(us, p->duration) : us;
}

static void fake_rebase(FakePlayer *p, i64 us)
{
    p->base = us;
    p->at = now_ns();
}

static void fake_state(void *self, PipePlayerState *out)
{
    FakePlayer *p = self;
    i64 us = fake_position(p);
    bool opening = now_ns() - p->opened < 200000000;
    out->status = opening                                  ? PIPE_PLAYER_OPENING
                  : p->duration > 0 && us >= p->duration   ? PIPE_PLAYER_ENDED
                  : p->paused                              ? PIPE_PLAYER_PAUSED
                                                           : PIPE_PLAYER_PLAYING;
    if (fake_status >= 0)
        out->status = (u32)fake_status;
    out->position_us = us;
    out->duration_us = p->duration;
    out->buffered_us = p->duration > 0 ? MIN(us + fake_ahead, p->duration) : us;
    out->live = p->duration <= 0;
    out->height = p->height;
    out->fps = 24;
    out->volume = p->volume;
    out->rate = p->rate;
}

static void fake_pause(void *self, int on)
{
    FakePlayer *p = self;
    fake_rebase(p, fake_position(p));
    p->paused = on;
}
static void fake_seek(void *self, i64 us) { fake_rebase(self, us); }
static void fake_volume(void *self, float v) { ((FakePlayer *)self)->volume = v; }
static void fake_rate(void *self, float r)
{
    FakePlayer *p = self;
    fake_rebase(p, fake_position(p));
    p->rate = r;
}
static void fake_height(void *self, int32_t h) { ((FakePlayer *)self)->height = h < 0 ? 0 : h ? h : 1080; }
static void fake_refresh(void *self, const PipeStream *s, int32_t n) { (void)self; (void)s; (void)n; }

static void fake_paint(FakePlayer *p, i64 us)
{
    float t = (float)((double)us / 1e6);
    for (int y = 0; y < FAKE_H; y++)
        for (int x = 0; x < FAKE_W; x++) {
            u8 *q = p->pixels + (y * FAKE_W + x) * 4;
            float wave = 96 + 14 * sinf((float)x * 0.03f + t) + 6 * sinf((float)x * 0.09f - t * 1.7f);
            bool sea = (float)y > wave;
            float glow = expf(-hypotf((float)x - 210, (float)y - 52) / 30);
            q[0] = (u8)(sea ? 18 : 46 + glow * 200);
            q[1] = (u8)(sea ? 62 + (y - 90) / 3 : 72 + y / 2 + glow * 110);
            q[2] = (u8)(sea ? 78 + (y - 90) / 3 : 96 + y / 2);
            q[3] = 255;
        }
}

static void *fake_gl(FakePlayer *p, const char *name) { return p->host->gl_proc(p->host, name); }

static int fake_texture(void *self, u64 now, PipeTexture *out)
{
    (void)now;
    FakePlayer *p = self;
    if (now_ns() - p->opened < 200000000 || !p->height || fake_status == PIPE_PLAYER_OPENING)
        return 0;
    u64 serial = (u64)(fake_position(p) / 41667) + 1;
    if (!p->texture || serial != p->serial) {
        void (*gen)(int, unsigned *) = fake_gl(p, "glGenTextures");
        void (*bind)(unsigned, unsigned) = fake_gl(p, "glBindTexture");
        void (*param)(unsigned, unsigned, int) = fake_gl(p, "glTexParameteri");
        void (*image)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *) = fake_gl(p, "glTexImage2D");
        void (*get)(unsigned, int *) = fake_gl(p, "glGetIntegerv");
        int before = 0;
        get(0x8069, &before);   // the interface remembers what it bound: leave it as it was
        fake_paint(p, (i64)(serial - 1) * 41667);
        if (!p->texture)
            gen(1, &p->texture);
        bind(GL_TEXTURE_2D, p->texture);
        param(GL_TEXTURE_2D, 0x2801, 0x2601);
        param(GL_TEXTURE_2D, 0x2800, 0x2601);
        param(GL_TEXTURE_2D, 0x2802, 0x812f);
        param(GL_TEXTURE_2D, 0x2803, 0x812f);
        image(GL_TEXTURE_2D, 0, 0x1908, FAKE_W, FAKE_H, 0, 0x1908, 0x1401, p->pixels);
        bind(GL_TEXTURE_2D, (unsigned)before);
        p->serial = serial;
    }
    *out = (PipeTexture){.size = sizeof *out, .kind = PIPE_TEX_RGBA, .id = {p->texture}, .width = FAKE_W, .height = FAKE_H,
                         .display_aspect = 16.f / 9, .uv = {0, 0, 1, 1}, .serial = p->serial};
    return 1;
}

static void fake_gl_lost(void *self) { ((FakePlayer *)self)->texture = 0; }

static void fake_close(void *self)
{
    FakePlayer *p = self;
    if (p->texture)
        ((void (*)(int, const unsigned *))fake_gl(p, "glDeleteTextures"))(1, &p->texture);
    free(p);
    atomic_fetch_sub(&fake_players, 1);
}

bool player_open(const PlayerOpen *o, PipePlayer *out)
{
    static const PipePlayerOps ops = {.size = sizeof ops, .state = fake_state, .pause = fake_pause, .seek = fake_seek,
        .volume = fake_volume, .rate = fake_rate, .max_height = fake_height, .refresh = fake_refresh, .texture = fake_texture,
        .close = fake_close, .gl_lost = fake_gl_lost};
    FakePlayer *p = NEW(FakePlayer);
    p->host = o->host;
    p->opened = now_ns();
    p->duration = o->duration_us;
    p->paused = o->paused;
    p->volume = o->volume;
    p->rate = o->rate;
    fake_height(p, o->max_height);
    fake_rebase(p, o->start_us);
    atomic_fetch_add(&fake_players, 1);
    *out = (PipePlayer){.size = sizeof *out, .abi = PIPE_ABI, .self = p, .ops = &ops};
    return true;
}

int player_live_count(void) { return atomic_load(&fake_players); }
bool player_self_test(char *err, size_t n) { (void)err; (void)n; return true; }
