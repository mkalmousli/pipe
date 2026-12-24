// Tells the host what plays: for the notification, the lock screen and headphones, and to stay awake.
#include <stddef.h>
#include <stdlib.h>

#include "ui.h"

// Between two videos and while something loads as well, or a phone in a pocket would stop there.
static bool goes_on(const Ui *ui)
{
    const Watch *w = &ui->w;
    return w->video && !w->paused && (!w->error || w->retry.at) && (w->ps.status != PIPE_PLAYER_ENDED || w->next_at);
}

void now_update(Ui *ui)
{
    PipeHost *h = ui->host;
    Watch *w = &ui->w;
    bool on = goes_on(ui);
    if (w->video && on != w->awake) {
        w->awake = on;
        h->keep_awake(h, on);
    }
    if (h->size < offsetof(PipeHost, now_playing) + sizeof h->now_playing || !h->now_playing)
        return;
    Told *t = &ui->told;
    if (!w->video) {
        if (t->any)
            h->now_playing(h, NULL);
        *t = (Told){0};
        return;
    }
    const XVideo *v = &w->video->v;
    const Store *s = &ui->store;
    bool waits = !w->player.ops || w->ps.status == PIPE_PLAYER_OPENING || w->ps.status == PIPE_PLAYER_BUFFERING;
    u32 flags = (on ? PIPE_NOW_PLAYING : 0u) | (waits ? PIPE_NOW_WAITING : 0u) | (w->ps.live || v->live ? PIPE_NOW_LIVE : 0u) |
                (watch_next(ui) ? PIPE_NOW_NEXT : 0u) | (s->queue.n > 1 ? PIPE_NOW_SHUFFLE : 0u);
    i64 pos = watch_position(ui), all = w->ps.duration_us > 0 ? w->ps.duration_us : MAX(v->duration_s, 0) * 1000000;
    bool runs = (t->flags & PIPE_NOW_PLAYING) && !(t->flags & PIPE_NOW_WAITING);
    i64 thought = t->position_us + (runs ? (i64)((double)(ui->now - t->at) / 1000 * (double)t->rate) : 0);
    if (t->open == w->video && t->flags == flags && t->rate == w->rate && t->duration_us == all && llabs(pos - thought) < 1500000)
        return;
    *t = (Told){.any = true, .open = w->video, .flags = flags, .rate = w->rate, .duration_us = all, .position_us = pos, .at = ui->now};
    const char *picture = gfx_image_path(ui->g, v->thumb, &ui->frame);
    PipeNow now = {.size = sizeof now, .flags = flags, .title = v->title.n ? v->title.p : v->url.p, .artist = v->channel.n ? v->channel.p : "",
                   .picture = picture ? picture : "", .position_us = pos, .duration_us = all, .rate = w->rate};
    h->now_playing(h, &now);
}
