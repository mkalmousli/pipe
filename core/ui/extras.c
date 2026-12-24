// What makes watching smoother: parts to jump over, trying again by itself, and saying what is going on meanwhile.
#include <math.h>

#include "ui.h"

#define SEC_NS UINT64_C(1000000000)

bool retry_due(Ui *ui, Retry *r, XError e)
{
    static const int waits[] = {3, 8, 20, 45};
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

Str retry_text(Ui *ui, const Retry *r)
{
    if (r->at <= ui->now)
        return S("");
    Str left = str(arena_fmt(&ui->frame, "%d", (int)((r->at - ui->now) / SEC_NS) + 1));
    return str(arena_fmt(&ui->frame, "%s  ·  %d / 4", fmt_fill(ui, T(T_RETRY_IN), left).p, r->n + 1));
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
    w->likes = r->likes;
    w->dislikes = r->dislikes;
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

void loading_note(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    bool waits = !w->error && (!w->player.ops || w->ps.status == PIPE_PLAYER_OPENING || w->ps.status == PIPE_PLAYER_BUFFERING);
    float v = anim(ui, ID("loading"), waits ? 1 : 0, 400);
    if (v < 0.5f || !waits)
        return;
    TextId stage = !w->player.ops ? T_STAGE_FIND : w->ps.status == PIPE_PLAYER_OPENING ? T_STAGE_OPEN : T_STAGE_BUFFER;
    Str s = T(stage);
    float part = 0;
    if (!w->begun && w->opened_at) {
        float gone = (float)((ui->now - w->opened_at) / 1000000), all = (float)ui->store.set.load_ms;
        part = gone < all ? 0.9f * gone / all : 1 - 0.1f * all / gone;   // slows down instead of lying
        if (gone < all)
            s = str(arena_fmt(&ui->frame, "%s  ·  %s", s.p, fmt_fill(ui, T(T_ABOUT_SECONDS),
                                                                     str(arena_fmt(&ui->frame, "%d", (int)((all - gone) / 1000) + 1))).p));
    } else if (w->player.ops) {
        i64 ahead = MAX(w->ps.buffered_us - w->ps.position_us, 0);
        part = fminf(1, (float)ahead / 3e6f);
        s = str(arena_fmt(&ui->frame, "%s  ·  %d %%", s.p, (int)(part * 100)));
    }
    float tw = text_w(ui, FONT_BOLD, TS_LABEL, s), bw = fmaxf(tw, UX(160)), x = r.x + (r.w - bw) / 2;
    float y = r.y + r.h / 2 + UX(touch_ui(ui) ? 44 : 10), a = (v - 0.5f) * 2;
    set_alpha(ui, a);
    gfx_rect(ui->g, (Rect){x - UX(16), y, bw + UX(32), UX(46)}, UX(12), 0x0a0c0dc0);
    draw_text_mid(ui, FONT_BOLD, TS_LABEL, (Rect){x, y + UX(6), bw, UX(22)}, 0xffffffff, s);
    gfx_rect(ui->g, (Rect){x, y + UX(34), bw, UX(4)}, UX(2), 0xffffff30);
    gfx_rect(ui->g, (Rect){x, y + UX(34), bw * part, UX(4)}, UX(2), ui->t->accent);
    set_alpha(ui, 1);
    ui_need(ui, SEC_NS / 15);
}

// The home page while its sources answer.
float sources_note(Ui *ui, float x, float y, float w)
{
    const Feed *f = &ui->feed;
    int here = 0;
    for (int i = 0; i < f->n; i++)
        here += !f->src[i].ticket;
    float v = anim(ui, ID("sources"), f->n && here < f->n ? 1 : 0, 300);
    if (v <= 0)
        return 0;
    float part = anim(ui, ID("sources-part"), (float)here / (float)MAX(f->n, 1), 300), th = text_h(ui, FONT_REGULAR, TS_SMALL);
    set_alpha(ui, v);
    draw_line(ui, FONT_REGULAR, TS_SMALL, x, y, w, ui->t->text2,
              fmt_fill(ui, T(T_SOURCES), str(arena_fmt(&ui->frame, "%d / %d", here, f->n))));
    float bw = fminf(w, UX(260));
    gfx_rect(ui->g, (Rect){x, y + th + UX(6), bw, UX(4)}, UX(2), ui->t->raised);
    gfx_rect(ui->g, (Rect){x, y + th + UX(6), bw * part, UX(4)}, UX(2), ui->t->accent);
    set_alpha(ui, 1);
    return (th + UX(26)) * v;
}
