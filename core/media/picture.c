// The GL side of a player: which picture belongs on the screen now.
#include "player_int.h"

bool picture_promote(Player *p, i64 us)
{
    if (!p->next || p->promoted || !video_covers(p->next, us))
        return false;
    Video *old = p->video;
    p->video = p->next;
    p->next = old;                       // the control thread ends it
    p->promoted = true;
    return true;
}

// When the picture drawn now will be seen. Frame times jitter, the display does not: count its steps.
static u64 presentation(Player *p, u64 now)
{
    u64 past = now - p->vsync_at;
    if (!p->vsync_at || now < p->vsync_at || past > 200000000) {
        p->vsync_at = now;
        p->vsync_ns = p->vsync_ns ? p->vsync_ns : 16666667;
        return now + p->vsync_ns;
    }
    if (past >= 4000000 && past < p->vsync_ns * 3 / 4)
        p->vsync_ns = past;              // 90 or 120 Hz: the first guess was too slow, and counting would run ahead
    u64 steps = (past + p->vsync_ns / 2) / p->vsync_ns;
    if (steps <= 1 && past > 3000000)
        p->vsync_ns = (p->vsync_ns * 31 + CLAMP(past, 4000000u, 50000000u)) / 32;
    u64 expected = p->vsync_at + steps * p->vsync_ns;
    p->vsync_at = (u64)((i64)expected + (i64)(now - expected) / 8);
    return p->vsync_at + p->vsync_ns;
}

int picture_take(Player *p, u64 now, PipeTexture *out)
{
    u64 seen = presentation(p, now);
    i64 us = sound_clock(p->sound, seen);
    VFrame f = {0};
    int skipped = 0;
    bool took = false, promoted = false;
    pthread_mutex_lock(&p->lock);
    p->texture_at = now_ns();
    i64 until = us;
    if (us >= 0 && atomic_load(&p->running))
        until += (i64)((float)(p->vsync_ns / 2000) * p->rate);     // the one whose time is nearest
    float rate = p->rate;
    promoted = picture_promote(p, until);
    if (p->video)
        took = video_take(p->video, until, &f, &skipped);
    if (promoted) {
        p->poked = true;
        pthread_cond_signal(&p->cond);
    }
    pthread_mutex_unlock(&p->lock);
    if (took) {
        // A display slower than the video cannot show every picture; that is no loss.
        if ((double)f.dur * 1000 / rate >= (double)p->vsync_ns * 0.9)
            atomic_fetch_add(&p->frames_skipped, (u64)skipped);
        vframe_drop(&p->before);
        p->before = p->shown;
        p->shown = f;
        atomic_fetch_add(&p->frames_shown, 1);
    }
    if (took || p->upload_again) {
        p->upload_again = false;
        if (!vframe_empty(&p->shown)) {
            p->have_picture = textures_show(p->textures, &p->shown, &p->picture);
            p->picture.serial++;
        }
    }
    if (!p->have_picture)
        return 0;
    // The caller may know a shorter or longer PipeTexture.
    u32 size = MIN(out->size, (u32)sizeof *out);
    p->picture.size = out->size;
    memcpy(out, &p->picture, size);
    return 1;
}

void picture_free(Player *p)
{
    textures_free(p->textures);
    p->textures = NULL;
    vframe_drop(&p->shown);
    vframe_drop(&p->before);
}
