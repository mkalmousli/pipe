// The controls on the picture.
#include <math.h>

#include "ui.h"

#define WHITE 0xffffffffu

static float part_of(i64 us, i64 all)
{
    return all > 0 ? CLAMP((float)((double)us / (double)all), 0.f, 1.f) : 0;
}

void scrub_bar(Ui *ui, float x, float cy, float w, Color ink)
{
    Watch *k = &ui->w;
    i64 all = k->ps.duration_us > 0 ? k->ps.duration_us : MAX(k->video->v.duration_s, 0) * 1000000;
    Rect r = {x, cy - UX(14), w, UX(28)};
    u32 st = hit(ui, ID("scrub"), r, HIT_FOCUS | HIT_GRAB | HIT_NO_RING);
    if (all <= 0)
        return;
    float at = CLAMP((ui->in.x - x) / w, 0.f, 1.f);
    i64 pointed = (i64)((double)at * (double)all);
    if (st & HELD) {
        k->scrubbing = true;
        k->scrub_us = pointed;
        watch_controls(ui);
    } else if (k->scrubbing && ui->mo.grip != GRIP_SEEK) {
        k->scrubbing = false;
        watch_seek(ui, k->scrub_us);
    }
    i64 pos = watch_position(ui);
    float up = anim(ui, ID("scrub"), st & (HOT | HELD | FOCUSED) ? 1 : 0, 120), h = UX(4 + 2 * up), y = roundf(cy - h / 2);
    float now = part_of(pos, all) * w, loaded = part_of(k->ps.buffered_us, all) * w;
    gfx_rect(ui->g, (Rect){x, y, w, h}, h / 2, with_alpha(ink, 0.25f));
    gfx_rect(ui->g, (Rect){x, y, fmaxf(loaded, now), h}, h / 2, with_alpha(ink, 0.38f));
    gfx_rect(ui->g, (Rect){x, y, now, h}, h / 2, ui->t->accent);
    for (int i = 1; i < k->n_chapters; i++)   // the first one begins with the video
        if (k->chapters[i].at_us < all)
            gfx_rect(ui->g, (Rect){x + part_of(k->chapters[i].at_us, all) * w - UX(1), y, UX(2), h}, 0, 0x000000b0);
    for (int i = 0; i < k->n_skips; i++) {
        float a = part_of(k->skips[i].from_us, all) * w, b = part_of(k->skips[i].to_us, all) * w;
        if (k->skips[i].level <= ui->store.set.skip)
            gfx_rect(ui->g, (Rect){x + a, y, fmaxf(b - a, UX(2)), h}, 0, 0x35d07fff);
    }
    float d = UX(12 + 5 * up);
    if (st & FOCUSED)
        gfx_rect(ui->g, (Rect){x + now - d, cy - d, 2 * d, 2 * d}, d, 0xffffff50);
    gfx_rect(ui->g, (Rect){x + now - d / 2, cy - d / 2, d, d}, d / 2, ui->t->accent);
    bool preview = st & (HOT | HELD);
    if (preview || (st & FOCUSED)) {
        Str s = fmt_time(ui, (preview ? pointed : pos) / 1000000);
        int in = watch_chapter(ui, preview ? pointed : pos);
        if (in >= 0)
            s = str(arena_fmt(&ui->frame, "%s  %s", s.p, k->chapters[in].title));
        float tw = fminf(text_w(ui, FONT_BOLD, TS_SMALL, s) + UX(16), w), px = preview ? x + at * w : x + now;
        Rect tip = {CLAMP(px - tw / 2, x, x + w - tw), cy - UX(46), tw, UX(28)};
        gfx_rect(ui->g, tip, UX(8), 0x0a0c0df0);
        draw_line(ui, FONT_BOLD, TS_SMALL, tip.x + UX(8), tip.y + (tip.h - text_h(ui, FONT_BOLD, TS_SMALL)) / 2, tw - UX(15), WHITE, s);
    }
}

static void volume(Ui *ui, float *x, float cy)
{
    const Settings *s = &ui->store.set;
    if (icon_button(ui, ID("mute"), *x + UX(20), cy, 40, s->muted || s->volume <= 0 ? IC_MUTED : IC_VOLUME, WHITE, 0))
        watch_mute(ui, !s->muted);
    float w = UX(72), x0 = *x + UX(48), h = UX(4), v = s->muted ? 0 : s->volume;
    u32 st = hit(ui, ID("volume"), (Rect){x0 - UX(6), cy - UX(14), w + UX(12), UX(28)}, HIT_GRAB);
    if (st & HELD) {
        float want = CLAMP((ui->in.x - x0) / w, 0.f, 1.f);
        if (want != v)
            watch_volume(ui, want);
        ui->toast_until = 0;
        watch_controls(ui);
    }
    gfx_rect(ui->g, (Rect){x0, cy - h / 2, w, h}, h / 2, 0xffffff50);
    gfx_rect(ui->g, (Rect){x0, cy - h / 2, w * v, h}, h / 2, WHITE);
    float d = UX(12);
    gfx_rect(ui->g, (Rect){x0 + w * v - d / 2, cy - d / 2, d, d}, d / 2, WHITE);
    *x = x0 + w + UX(16);
}

static void clock_text(Ui *ui, float x, float cy)
{
    const Watch *w = &ui->w;
    float y = cy - text_h(ui, FONT_BOLD, TS_SMALL) / 2;
    if (w->ps.live) {
        float d = UX(8);
        gfx_rect(ui->g, (Rect){x, cy - d / 2, d, d}, d / 2, ui->t->accent);
        draw_text(ui, FONT_BOLD, TS_SMALL, x + UX(14), y, WHITE, T(T_LIVE));
        return;
    }
    i64 all = w->ps.duration_us > 0 ? w->ps.duration_us : MAX(w->video->v.duration_s, 0) * 1000000;
    x += draw_text(ui, FONT_BOLD, TS_SMALL, x, y, WHITE, fmt_time(ui, watch_position(ui) / 1000000));
    draw_text(ui, FONT_REGULAR, TS_SMALL, x, y, 0xffffffb0, str(arena_fmt(&ui->frame, "  /  %s", fmt_time(ui, all / 1000000).p)));
}

// Fingers need big targets in the middle; a mouse and a remote have a row below.
static void middle(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2, d = UX(64), gap = fminf(UX(84), r.w * 0.225f);
    gfx_rect(ui->g, (Rect){cx - d / 2, cy - d / 2, d, d}, d / 2, 0x00000070);
    if (icon_button(ui, ID("play"), cx, cy, 64, w->paused || w->ps.status == PIPE_PLAYER_ENDED ? IC_PLAY : IC_PAUSE, WHITE,
                    HIT_ENTRY)) {
        watch_pause(ui, !(w->paused || w->ps.status == PIPE_PLAYER_ENDED));
        watch_controls(ui);
    }
    float side = fminf(gap * 1.8f, r.w / 2 - UX(24));
    if (icon_button(ui, ID("touch-prev"), cx - side, cy, 48, IC_PREV, WHITE, 0))
        watch_prev(ui);
    if (watch_next(ui) && icon_button(ui, ID("touch-next"), cx + side, cy, 48, IC_NEXT, WHITE, 0)) {
        watch_play_next(ui);
        return;
    }
    if (w->ps.live)
        return;
    if (icon_button(ui, ID("minus"), cx - gap, cy, 52, IC_REWIND, WHITE, 0))
        watch_jump(ui, -10);
    if (icon_button(ui, ID("plus"), cx + gap, cy, 52, IC_FORWARD, WHITE, 0))
        watch_jump(ui, 10);
}

void controls_draw(Ui *ui, Rect r, float alpha)
{
    Watch *w = &ui->w;
    bool touch = touch_ui(ui);
    bool small = ui->tv && r.w < ui->W * 0.9f;   // a panel is beside it
    float edge = small ? UX(18) : ui->immersive ? UX(ui->tv ? 56 : 24) : UX(touch ? 14 : 20), x = r.x + edge, right = r.x + r.w - edge;
    float low = r.y + r.h - UX(ui->tv && !small ? 36 : 6) - (ui->immersive ? ui->in_b : 0);
    set_alpha(ui, alpha);
    if (touch)
        gfx_rect(ui->g, r, 0, 0x00000058);
    float shade = fminf(r.h * 0.5f, UX(ui->tv ? 240 : 150));
    gfx_gradient(ui->g, (Rect){r.x, r.y + r.h - shade, r.w, shade}, 0, 0x00000000, 0x000000d0);
    if (ui->immersive || touch || !ui->wide)
        gfx_gradient(ui->g, (Rect){r.x, r.y, r.w, fminf(r.h * 0.4f, UX(110))}, 0, 0x000000b0, 0x00000000);
    ui->group = GROUP_CONTROLS;
    float ty = r.y + UX(ui->tv && !small ? 48 : 28) + (ui->immersive ? ui->in_t : 0);
    float tx = x;
    if (!ui->tv && (ui->immersive || !ui->wide)) {
        if (icon_button(ui, ID("leave"), x + UX(10), ty, 44, IC_BACK, WHITE, 0)) {
            if (w->immersive)
                watch_immersive(ui, false);
            else
                nav_back(ui, false);
        }
        tx += UX(44);
    }
    if (ui->immersive && !small)
        draw_line(ui, FONT_BOLD, ui->tv ? TS_TITLE : TS_HEAD, tx, ty - text_h(ui, FONT_BOLD, ui->tv ? TS_TITLE : TS_HEAD) / 2, right - tx,
                  WHITE, w->video->v.title);
    float cy = low - UX(24), cx = x;
    if (touch) {
        middle(ui, r);
        clock_text(ui, x, cy - UX(8));
        cy -= UX(8);
        if (!w->ps.live)
            scrub_bar(ui, x, low - UX(8), right - x, WHITE);
    } else {
        if (!w->ps.live)
            scrub_bar(ui, x, cy - UX(32), right - x, WHITE);
        if (icon_button(ui, ID("play"), cx + UX(16), cy, 44, w->paused || w->ps.status == PIPE_PLAYER_ENDED ? IC_PLAY : IC_PAUSE, WHITE,
                        HIT_ENTRY | HIT_FIRST)) {
            watch_pause(ui, !(w->paused || w->ps.status == PIPE_PLAYER_ENDED));
            watch_controls(ui);
        }
        cx += UX(44);
        if (watch_next(ui) && icon_button(ui, ID("next"), cx + UX(16), cy, 44, IC_NEXT, WHITE, 0))
            watch_play_next(ui);
        cx += UX(48);
        if (!ui->tv)
            volume(ui, &cx, cy);
        clock_text(ui, cx, cy);
    }
    float bx = right - UX(16);
    if (!ui->tv) {
        if (icon_button(ui, ID("full"), bx, cy, 44, w->immersive ? IC_UNFULL : IC_FULL, WHITE, 0))
            watch_immersive(ui, !w->immersive);
        bx -= UX(46);
    }
    if (icon_button(ui, ID("tune"), bx, cy, 44, IC_TUNE, WHITE, 0))
        menu_open(ui, MENU_PLAYER);
    bx -= UX(46);
    if (w->n_tracks) {
        if (icon_button(ui, ID("captions"), bx, cy, 44, IC_CAPTIONS, w->track >= 0 ? ui->t->accent : WHITE, 0))
            watch_track(ui, w->track >= 0 ? -1 : -2);
        bx -= UX(46);
    }
    if (ui->tv) {
        if (icon_button(ui, ID("panel-comments"), bx, cy, 44, IC_COMMENT, w->panel == PANEL_COMMENTS ? ui->t->accent : WHITE, 0))
            tv_panel(ui, PANEL_COMMENTS);
        bx -= UX(46);
    }
    if (icon_button(ui, ID("panel-next"), bx, cy, 44, IC_QUEUE, w->panel == PANEL_NEXT ? ui->t->accent : WHITE, 0)) {
        if (ui->tv)
            tv_panel(ui, PANEL_NEXT);
        else if (watch_shown(ui))
            nav_push(ui, page_new(PG_QUEUE, ""));
    }
    if (touch) {   // always at the same corner of the picture
        float by = ty;
        bool on = ui->store.set.sound_only;
        sound_button(ui, ID("sound-only-touch"), right + UX(6), by, WHITE);
        if (on)
            draw_text_right(ui, FONT_BOLD, TS_LABEL, right - UX(44), by - text_h(ui, FONT_BOLD, TS_LABEL) / 2, WHITE, T(T_SOUND_ONLY));
    } else {
        sound_button(ui, ID("sound-only-row"), bx - UX(24), cy, WHITE);
    }
    ui->group = GROUP_PAGE;
    set_alpha(ui, 1);
}
