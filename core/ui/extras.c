// What makes watching smoother: parts to jump over, trying again by itself, and saying what is going on meanwhile.
#include <math.h>

#include "ui.h"

#define SEC_NS UINT64_C(1000000000)

static const int waits[RETRIES] = {3, 8, 20, 45};

bool retry_due(Ui *ui, Retry *r, XError e)
{
    if (e != XE_OFFLINE && e != XE_BROKEN)
        return false;
    if (ui->now - r->last > 120 * SEC_NS)
        r->n = 0;
    if (r->n >= COUNT(waits))
        return false;
    if (!r->at)
        r->at = ui->now + (u64)waits[r->n] * SEC_NS;
    if (ui->now < r->at) {
        ui_need(ui, MIN(r->at - ui->now, SEC_NS / 4));
        return false;
    }
    r->at = 0;
    r->last = ui->now;
    r->n++;
    return true;
}

float retry_left(const Ui *ui, const Retry *r)
{
    return r->at <= ui->now || r->n >= RETRIES ? 0 : fminf(1, (float)((double)(r->at - ui->now) / ((double)waits[r->n] * 1e9)));
}

void watch_extra_ask(Ui *ui)
{
    Watch *w = &ui->w;
    const Settings *s = &ui->store.set;
    if (w->extra_asked || !ui->x || (!s->skip && !s->votes))
        return;
    w->extra_asked = true;
    w->t_extra = extract_ask(ui->x, X_EXTRA, arena_fmt(&ui->frame, "%s%s\t%s", s->skip ? "s" : "", s->votes ? "d" : "", w->video->v.url.p), 0);
}

void watch_extra_take(Ui *ui, const XResult *r)
{
    Watch *w = &ui->w;
    w->n_skips = 0;
    for (int i = 0; i < r->n_skips && w->n_skips < MAX_SKIPS; i++)
        w->skips[w->n_skips++] = (Skip){r->skips[i].from_ms * 1000, r->skips[i].to_ms * 1000, r->skips[i].level, false};
    w->likes = r->error ? -1 : r->likes;
    w->dislikes = r->error ? -1 : r->dislikes;
}

// Each part is jumped over once: who goes back into it wants to see it.
void watch_skip(Ui *ui)
{
    Watch *w = &ui->w;
    if (!watch_playing(ui) || w->scrubbing || ui->now < w->seek_until || w->ps.live || w->ps.duration_us <= 0)
        return;
    i64 pos = w->ps.position_us;
    for (int i = 0; i < w->n_skips; i++) {
        Skip *s = &w->skips[i];
        if (s->done || s->level > ui->store.set.skip)
            continue;
        if (pos < s->from_us) {
            ui_need(ui, (u64)((double)(s->from_us - pos) * 1000 / fmaxf(w->rate, 0.25f)) + 1000000);
            continue;
        }
        if (pos >= s->to_us - 1000000)
            continue;
        s->done = true;
        watch_seek(ui, s->to_us);
        Str gone = str(arena_fmt(&ui->frame, "%d", (int)((s->to_us - pos) / 1000000)));
        scopy(ui->toast, sizeof ui->toast, fmt_fill(ui, T(T_SKIPPED), gone).p);
        ui->toast_until = ui->now + 3 * SEC_NS;
        return;
    }
}

// Remembers how long it takes until a video begins, so that the next one can tell.
void watch_loading(Ui *ui)
{
    Watch *w = &ui->w;
    if (w->begun || !w->opened_at)
        return;
    if (w->error || w->paused) {
        w->begun = true;
    } else if (w->player.ops && w->ps.status == PIPE_PLAYER_PLAYING) {
        w->begun = true;
        int ms = (int)MIN((ui->now - w->opened_at) / 1000000, UINT64_C(20000));
        Settings *s = &ui->store.set;
        s->load_ms = CLAMP((s->load_ms * 3 + ms) / 4, 300, 20000);
    }
}
