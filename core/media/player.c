// The operations of a player and the list of players whose threads still run.
#include "player_int.h"

#include <libavutil/log.h>
#include <math.h>
#include <stdlib.h>

// Main thread only. It is what allows this module to be unloaded, so it cannot belong to a core object.
static struct { Player *first; } registry;

void player_wake(void *ctx)
{
    Player *p = ctx;
    pthread_mutex_lock(&p->lock);
    p->poked = true;
    pthread_cond_signal(&p->cond);
    pthread_mutex_unlock(&p->lock);
}

i64 player_clock(void *ctx)
{
    Player *p = ctx;
    return atomic_load(&p->running) ? sound_clock(p->sound, now_ns()) : -1;
}

static void op_state(void *self, PipePlayerState *out)
{
    Player *p = self;
    i64 now = sound_clock(p->sound, now_ns());
    pthread_mutex_lock(&p->lock);
    PipePlayerState s = p->status;
    s.position_us = p->seeking ? MAX(p->seek_us, 0) : MAX(now, 0);
    s.volume = p->volume;
    s.rate = p->rate;
    pthread_mutex_unlock(&p->lock);
    if (s.duration_us > 0)
        s.position_us = MIN(s.position_us, s.duration_us);
    s.buffered_us = MAX(s.buffered_us, s.position_us);
    s.frames_shown = atomic_load(&p->frames_shown);
    s.frames_dropped += atomic_load(&p->frames_skipped);
    s.size = out->size;
    memcpy(out, &s, MIN(out->size, (u32)sizeof s));
}

// Every change of a wish: under the lock, then the control thread is told.
#define WISH(p, change) do { \
        pthread_mutex_lock(&(p)->lock); \
        change; \
        (p)->poked = true; \
        pthread_cond_signal(&(p)->cond); \
        pthread_mutex_unlock(&(p)->lock); \
    } while (0)

static void op_pause(void *self, int paused) { Player *p = self; WISH(p, p->paused = paused != 0); }

static void op_seek(void *self, i64 us)
{
    Player *p = self;
    WISH(p, (p->seek_us = MAX(us, 0), p->seek_wanted = p->seeking = true));
}

static void op_volume(void *self, float v)
{
    Player *p = self;
    v = isfinite(v) ? CLAMP(v, 0.0f, 1.0f) : 1;
    WISH(p, p->volume = v);
    sound_volume(p->sound, v);
}

static void op_rate(void *self, float r)
{
    Player *p = self;
    r = isfinite(r) ? CLAMP(r, 0.25f, 3.0f) : 1;
    WISH(p, p->rate = r);
    sound_rate(p->sound, r);
}

static void op_max_height(void *self, i32 h) { Player *p = self; WISH(p, p->max_height = MAX(h, -1)); }

static void op_refresh(void *self, const PipeStream *s, i32 n)
{
    Player *p = self;
    StreamList l = streams_copy(s, n), old;
    WISH(p, (old = p->fresh, p->fresh = l, p->fresh_wanted = true));
    streams_free(&old);
}

static int op_texture(void *self, u64 now, PipeTexture *out) { return picture_take(self, now, out); }

static void op_gl_lost(void *self)
{
    Player *p = self;
    textures_lost(p->textures);
    p->have_picture = false;
    p->upload_again = true;
}

static void op_close(void *self)
{
    Player *p = self;
    picture_free(p);
    atomic_store(&p->cancel.stop, true);
    atomic_store(&p->closing, true);
    player_wake(p);                       // from here on only the registry knows the player
}

static const PipePlayerOps OPS = {sizeof(PipePlayerOps), op_state, op_pause, op_seek, op_volume, op_rate,
                                  op_max_height, op_refresh, op_texture, op_close, op_gl_lost};

static void destroy(Player *p)
{
    streams_free(&p->streams);
    streams_free(&p->fresh);
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
    free(p);
}

bool player_open(const PlayerOpen *o, PipePlayer *out)
{
    StreamList l = streams_copy(o->streams, o->n_streams);
    if (!l.n) {
        streams_free(&l);
        return false;
    }
    av_log_set_level(AV_LOG_FATAL);       // this module's own copy of FFmpeg; damaged videos would flood stderr
    Player *p = NEW(Player);
    pthread_mutex_init(&p->lock, NULL);
    cond_init(&p->cond);
    p->host = o->host;
    p->http = o->http;
    p->streams = l;
    p->paused = o->paused;
    p->volume = CLAMP(o->volume, 0.0f, 1.0f);
    p->rate = o->rate > 0 ? CLAMP(o->rate, 0.25f, 3.0f) : 1;
    p->max_height = MAX(o->max_height, -1);
    p->screen_height = o->screen_height;
    p->duration = MAX(o->duration_us, 0);
    p->seek_us = MAX(o->start_us, 0);
    p->seeking = true;
    p->status = (PipePlayerState){.status = PIPE_PLAYER_OPENING, .duration_us = p->duration};
    p->sound = sound_new(p->volume, p->rate, player_wake, p);
    p->textures = textures_new(p->host);
    if (!thread_start(&p->control, "pipe-player", control_main, p)) {
        sound_free(p->sound);
        textures_free(p->textures);
        destroy(p);
        return false;
    }
    p->next_player = registry.first;
    registry.first = p;
    *out = (PipePlayer){sizeof *out, PIPE_ABI, p, &OPS};
    return true;
}

int player_live_count(void)
{
    int n = 0;
    for (Player **at = &registry.first; *at;) {
        Player *p = *at;
        if (!atomic_load(&p->done)) {
            n++;
            at = &p->next_player;
            continue;
        }
        thread_join(&p->control);
        *at = p->next_player;
        destroy(p);
    }
    return n;
}
