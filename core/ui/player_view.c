// The picture: in its page, over the whole window, or small in the corner, and everything drawn on it except
// the controls.
#include <math.h>

#include "ui.h"

#define SURFACE ID("surface")

bool controls_up(const Ui *ui)
{
    const Page *p = page_top(ui);
    const Watch *w = &ui->w;
    return ui->now < w->controls_until || w->paused || (ui->tv && w->panel) || (touch_ui(ui) && ui->store.set.sound_only) || (w->scrubbing && ui->mo.grip != GRIP_SEEK) || (ui->tv && (p->scroll.pos > 1 || p->scroll.target > 1)) ||
           w->error || w->next_at || w->ps.status == PIPE_PLAYER_ENDED;
}

// `sign`: with a small ring while it loads; the large player has one of its own.
static void picture(Ui *ui, Rect r, float radius, bool sign)
{
    Watch *w = &ui->w;
    PipeTexture t = {.size = sizeof t};
    bool silent = ui->store.set.sound_only;   // no picture is wanted
    if (!silent && w->player.ops && w->player.ops->texture(w->player.self, ui->now, &t)) {
        float aspect = t.display_aspect > 0 ? t.display_aspect : 16.f / 9, tall = roundf(r.w / aspect);
        float fill = anim(ui, ID("fill"), w->fill && ui->immersive ? 1 : 0, 220);
        float fit = fminf(1, r.h / fmaxf(tall, 1)), over = fmaxf(r.w / fmaxf(r.h * aspect, 1), r.h / fmaxf(tall, 1));
        float scale = tall > r.h + 1 || tall < r.h - 1 ? fit + (fmaxf(over, 1) * fit - fit) * fill : 1;
        float fw = roundf(r.w * scale), fh = roundf(tall * scale);
        bool covers = fw >= r.w && fh >= r.h;
        if (!covers)   // bars; nothing is painted that the picture covers anyway
            gfx_rect(ui->g, r, radius, 0x000000ff);
        clip_push(ui, r);
        gfx_video(ui->g, (Rect){roundf(r.x + (r.w - fw) / 2), roundf(r.y + (r.h - fh) / 2), fw, fh}, radius, &t);
        clip_pop(ui);
    } else {
        draw_picture(ui, r, radius, w->video->v.thumb, 0x000000ff);
        gfx_rect(ui->g, r, radius, 0x00000060);
    }
    // Looks for a new picture four times as often as the video has one, not at every refresh of a 120 Hz screen.
    if (watch_playing(ui) && silent)
        ui_need(ui, UINT64_C(250000000));
    else if (watch_playing(ui))
        ui_need(ui, w->ps.fps > 0 ? UINT64_C(250000000) / (u64)w->ps.fps : 0);
    bool waiting = !w->error && (!w->player.ops || w->ps.status == PIPE_PLAYER_OPENING || w->ps.status == PIPE_PLAYER_BUFFERING);
    float v = anim(ui, ID("waiting"), waiting ? 1 : 0, 500);
    if (sign && v > 0.4f) {
        float before = ui->alpha;
        set_alpha(ui, before * (v - 0.4f) / 0.6f);
        waiting_ring(ui, r);
        set_alpha(ui, before);
    }
}

void player_picture(Ui *ui, Rect r, float radius) { picture(ui, r, radius, true); }

void captions_draw(Ui *ui, Rect r, float bottom)
{
    const Cue *cues[4];
    int n = ui->w.track < 0 ? 0 : captions_at(&ui->w.captions, watch_position(ui), cues, COUNT(cues));
    float size = CLAMP(r.h / ui->u * 0.042f, 13.f, 44.f), y = r.y + r.h - bottom;
    for (int i = n - 1; i >= 0; i--) {
        Str rest = cues[i]->text;
        Str lines[6];
        int count = 0;
        while (rest.n && count < COUNT(lines))
            lines[count++] = str_cut(&rest, '\n');
        for (int k = count - 1; k >= 0; k--) {
            float limit = r.w * 0.86f, one = text_w(ui, FONT_BOLD, size, lines[k]);
            float w = fminf(one, limit), x = r.x + (r.w - w) / 2;
            float h = one <= limit ? text_h(ui, FONT_BOLD, size)
                                   : draw_box(ui, FONT_BOLD, size, (Rect){x, 0, w, r.h}, 0, lines[k], 4, false);
            y -= h + UX(6);
            gfx_rect(ui->g, (Rect){x - UX(8), y - UX(1), w + UX(16), h + UX(4)}, UX(5), 0x000000b8);
            if (one <= limit)
                draw_text(ui, FONT_BOLD, size, x, y, 0xffffffff, lines[k]);
            else
                draw_box(ui, FONT_BOLD, size, (Rect){x, y, w, r.h}, 0xffffffff, lines[k], 4, true);
        }
    }
}

// "10 s" on the side the viewer jumped to.
static void flash(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    u64 age = ui->now - w->flash_at;
    if (!w->flash || age > UINT64_C(700000000)) {
        w->flash = 0;
        return;
    }
    float a = 1 - smooth((float)age / 7e8f), cx = r.x + r.w * (w->flash < 0 ? 0.2f : 0.8f), cy = r.y + r.h / 2, d = UX(84);
    set_alpha(ui, a);
    gfx_rect(ui->g, (Rect){cx - d / 2, cy - d / 2, d, d}, d / 2, 0x00000090);
    draw_icon(ui, w->flash < 0 ? IC_REWIND : IC_FORWARD, cx, cy - UX(10), UX(28), 0xffffffff);
    Str s = str(arena_fmt(&ui->frame, "%d s", w->flash < 0 ? -w->flash : w->flash));
    draw_text_mid(ui, FONT_BOLD, TS_SMALL, (Rect){cx - d / 2, cy + UX(6), d, UX(24)}, 0xffffffff, s);
    set_alpha(ui, 1);
    ui_need(ui, 0);
}

// What the finger on the picture is doing right now, in big letters.
static void finger_note(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    bool seeks = ui->mo.grip == GRIP_SEEK;
    float v = anim(ui, ID("finger-note"), seeks || w->boost ? 1 : 0, 140), h = UX(seeks ? 56 : 36);
    if (v <= 0 || (!seeks && !w->boost))
        return;
    i64 by = (w->scrub_us - ui->mo.second_us) / 1000000;
    Str s = seeks ? fmt_time(ui, w->scrub_us / 1000000) : str(arena_fmt(&ui->frame, "%g×", (double)fmaxf(2, w->rate)));
    float size = seeks ? TS_DISPLAY : TS_LABEL, tw = text_w(ui, FONT_BOLD, size, s) + UX(32);
    Rect box = {roundf(r.x + (r.w - tw) / 2), roundf(r.y + (seeks ? (r.h - h) / 2 : UX(14) + (ui->immersive ? ui->in_t : 0))), tw, h};
    set_alpha(ui, v);
    gfx_rect(ui->g, box, UX(14), 0x0a0c0dd0);
    draw_text_mid(ui, FONT_BOLD, size, box, 0xffffffff, s);
    if (seeks)
        draw_text_mid(ui, FONT_BOLD, TS_LABEL, (Rect){box.x, box.y + h + UX(4), tw, UX(22)}, ui->t->accent,
                      str(arena_fmt(&ui->frame, "%s%lld s", by < 0 ? "" : "+", (long long)by)));
    set_alpha(ui, 1);
}

static void tapped(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    float x = ui->in.click_x;
    bool again = ui->now - w->tap_at < UINT64_C(320000000) && fabsf(x - w->tap_x) < UX(80);
    bool repeat = w->flash && ui->now - w->flash_at < UINT64_C(700000000);   // taps after a double tap go on jumping
    w->tap_at = again ? 0 : ui->now;
    w->tap_x = x;
    if (!ui->in.touch) {
        watch_pause(ui, !w->paused);
        if (again)
            watch_immersive(ui, !w->immersive);
        return;
    }
    float part = (x - r.x) / fmaxf(r.w, 1);
    if ((again || repeat) && (part < 0.36f || part > 0.64f)) {
        watch_jump(ui, part < 0.5f ? -10 : 10);
        w->controls_until = 0;
    } else if (w->controls_until > ui->now) {
        w->controls_until = 0;
    } else {
        watch_controls(ui);
    }
}

static void next_card(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    const Item *it = watch_next(ui);
    if (!w->next_at || !it)
        return;
    gfx_rect(ui->g, r, 0, 0x000000a8);
    float all = fminf(r.w - UX(32), UX(600)), pw = roundf(fminf(all * 0.42f, (r.h - UX(90)) * 16 / 9)), ph = roundf(pw * 9 / 16);
    float x = r.x + (r.w - all) / 2, y = r.y + (r.h - ph - UX(60)) / 2, tx = x + pw + UX(16), tw = all - pw - UX(16);
    float part = CLAMP((float)((double)(w->next_at - MIN(ui->now, w->next_at)) / 6e9), 0.f, 1.f);
    card_picture(ui, (Rect){x, y, pw, ph}, it, UX(RADIUS_CARD));
    ring_play(ui, x + pw / 2, y + ph / 2, fminf(UX(34), ph * 0.36f), part);
    float size = ph > UX(110) ? TS_TITLE : TS_BODY, sh = text_h(ui, FONT_REGULAR, TS_SMALL);
    float th = draw_box(ui, FONT_BOLD, size, (Rect){tx, 0, tw, ph}, 0, it->v.title, 2, false), ty = y + (ph - th - sh - UX(4)) / 2;
    draw_box(ui, FONT_BOLD, size, (Rect){tx, ty, tw, ph}, 0xffffffff, it->v.title, 2, true);
    draw_line(ui, FONT_REGULAR, TS_SMALL, tx, ty + th + UX(4), tw, 0xffffffb0, it->v.channel);
    float a = button_w(ui, IC_PLAY, T(T_PLAY_NOW)), b = button_w(ui, -1, T(T_CANCEL)), bx = r.x + (r.w - a - b - UX(12)) / 2;
    y += ph + UX(16);
    if (button(ui, ID("next-now"), (Rect){bx, y, a, UX(44)}, IC_PLAY, T(T_PLAY_NOW), BTN_FILLED, HIT_FIRST))
        watch_play_next(ui);
    else if (button(ui, ID("next-cancel"), (Rect){bx + a + UX(12), y, b, UX(44)}, -1, T(T_CANCEL), BTN_PLAIN, 0)) {
        w->next_at = 0;
        w->next_cancelled = true;
    }
}

static void surface(Ui *ui, Rect r)
{
    Watch *w = &ui->w;
    bool over = ui->now < w->controls_until;
    if (over)
        ui_need(ui, w->controls_until - ui->now);
    plain_begin(ui, &r);
    clip_push(ui, r);
    u32 st = hit(ui, SURFACE, r, HIT_NO_RING);
    picture(ui, r, 0, false);
    float v = anim(ui, ID("controls"), controls_up(ui) && !w->next_at && !w->error ? 1 : 0, 160);
    captions_draw(ui, r, UX(16) + UX(ui->tv ? 120 : 76) * v);
    loading_note(ui, r);
    flash(ui, r);
    finger_note(ui, r);
    if (st & CLICKED)
        tapped(ui, r);
    if (w->error) {
        gfx_rect(ui->g, r, 0, 0x000000c8);
        const Theme *before = ui->t;
        ui->t = &theme_dark;
        if (failure(ui, inset(r, UX(16), UX(8)), w->error, w->message, &w->retry))
            watch_retry(ui);
        ui->t = before;
        ui->group = GROUP_CONTROLS;
        if (!ui->tv && icon_button(ui, ID("leave"), r.x + UX(28), r.y + UX(28), 44, IC_BACK, 0xffffffff, 0))
            nav_back(ui, false);
        ui->group = GROUP_PAGE;
    } else if (w->next_at) {
        next_card(ui, r);
    } else if (v > 0 || controls_up(ui)) {   // registered from the first frame on, or the focus would go elsewhere
        bool away = ui->tv && w->panel && focus_group(ui) >= GROUP_PAGE;   // reading: only the picture
        v *= 1 - anim(ui, ID("controls-away"), away ? 1 : 0, 160);
        controls_draw(ui, r, v * CLAMP(1 - page_top(ui)->scroll.pos / UX(80), ui->tv ? 0.f : 1.f, 1.f));
    }
    clip_pop(ui);
    plain_end(ui);
}

void player_draw(Ui *ui, Rect r)
{
    ui->w.rect = r;
    if (ui->mo.flying)
        return;
    if (touch_ui(ui)) {
        float p = ui->mo.pull.x, scale = p > 0 ? 1 - 0.4f * p : 1 - 0.8f * p;
        if (p != 0)
            r = (Rect){roundf(r.x + r.w * (1 - scale) / 2), roundf(r.y + (p > 0 ? p * r.h * 1.2f : r.h * (1 - scale) / 2)),
                       roundf(r.w * scale), roundf(r.h * scale)};
        surface(ui, r);
        return;
    }
    if (anim(ui, ID("mini"), 0, 220) <= 0) {
        surface(ui, r);
        return;
    }
    // The picture is on its way here. Its place takes the focus already, or the text below would get it.
    gfx_rect(ui->g, r, 0, 0x000000ff);
    ui->group = GROUP_CONTROLS;
    hit(ui, ID("play"), r, HIT_FOCUS | HIT_FIRST | HIT_NO_RING);
    ui->group = GROUP_PAGE;
}

Rect mini_rect(const Ui *ui)
{
    if (!ui->wide) {
        float h = UX(56);
        float x = touch_ui(ui) ? UX(8) + UX(6) + ui->in_l : UX(4), low = touch_ui(ui) ? UX(12) : UX(4);
        return (Rect){x, ui->H - bar_h(ui) - h - low, roundf(h * 16 / 9), h};
    }
    float w = UX(ui->tv ? 300 : 340), h = roundf(w * 9 / 16);
    return (Rect){roundf(ui->W - ui->in_r - w - UX(ui->tv ? 40 : 24)), roundf(ui->H - ui->in_b - h - UX(ui->tv ? 32 : 24) - UX(52)), w, h};
}

Rect mini_bar(const Ui *ui)
{
    Rect to = mini_rect(ui);
    if (ui->wide)
        return (Rect){to.x, to.y, to.w, to.h + UX(52)};
    if (!touch_ui(ui))
        return (Rect){0, to.y - UX(4), ui->W, to.h + UX(8)};
    return (Rect){UX(8) + ui->in_l, to.y - UX(6), ui->W - UX(16) - ui->in_l - ui->in_r, to.h + UX(12)};
}

static void mini_text(Ui *ui, Rect all, Rect to, u32 st)
{
    Watch *w = &ui->w;
    bool more = !ui->wide && ui->store.queue.n && page_top(ui)->kind != PG_QUEUE;   // room for one more button
    float size = 40, cy = ui->wide ? to.y + to.h + UX(26) : to.y + to.h / 2, x1 = all.x + all.w - UX(26);
    float tx = ui->wide ? to.x + UX(16) : to.x + to.w + UX(12), tw = x1 - UX(more ? 108 : 68) - tx;
    float th = text_h(ui, FONT_BOLD, TS_SMALL), sh = text_h(ui, FONT_REGULAR, TS_TINY);
    draw_line(ui, FONT_BOLD, TS_SMALL, tx, cy - (th + sh) / 2, tw, ui->t->text, w->video->v.title);
    draw_line(ui, FONT_REGULAR, TS_TINY, tx, cy - (th + sh) / 2 + th, tw, ui->t->text2, w->video->v.channel);
    if (icon_button(ui, ID("mini-play"), x1 - UX(42), cy, size, w->paused ? IC_PLAY : IC_PAUSE, ui->t->text, 0))
        watch_pause(ui, !w->paused);
    if (more && icon_button(ui, ID("mini-queue"), x1 - UX(84), cy, size, IC_QUEUE, ui->t->text, 0))
        nav_push(ui, page_new(PG_QUEUE, ""));
    if (icon_button(ui, ID("mini-close"), x1, cy, size, IC_CLOSE, ui->t->text2, 0)) {
        watch_close(ui);
        if (page_watch(ui))
            nav_tab(ui, nav_root(ui));
    } else if (st & CLICKED) {
        open_item(ui, w->video);
    }
}

void mini_info(Ui *ui, Rect all, Rect pic, float alpha)
{
    set_alpha(ui, alpha);
    int group = ui->group;
    ui->group = GROUP_PAGE + 5;
    u32 st = watch_shown(ui) ? 0 : hit(ui, ID("mini"), all, HIT_FOCUS);
    mini_text(ui, all, pic, st);
    ui->group = group;
    set_alpha(ui, 1);
}

void player_mini(Ui *ui)
{
    Watch *w = &ui->w;
    if (!w->video)
        return;
    bool shown = watch_shown(ui) || (ui->nav == NAV_PUSH && ui->nav_page && ui->nav_page->kind == PG_WATCH);
    float v = anim(ui, ID("mini"), shown ? 0 : 1, 220);
    if (v <= 0)
        return;
    Rect to = mini_rect(ui), a = w->rect.w > 0 ? w->rect : to;
    float t = smooth(v);
    Rect r = {a.x + (to.x - a.x) * t, a.y + (to.y - a.y) * t, a.w + (to.w - a.w) * t, a.h + (to.h - a.h) * t};
    Rect all = mini_bar(ui);
    if (!shown) {
        set_alpha(ui, t);
        gfx_shadow(ui->g, all, ui->wide ? UX(14) : 0, UX(24), ui->t->shadow);
        gfx_rect(ui->g, all, ui->wide ? UX(14) : 0, ui->t->surface);
        ui->group = GROUP_PAGE + 5;
        u32 st = hit(ui, ID("mini"), all, HIT_FOCUS);
        mini_text(ui, all, to, st);
        set_alpha(ui, 1);
        ui->group = GROUP_PAGE;
        if (!w->video)
            return;
    }
    player_picture(ui, r, UX(ui->wide ? 10 : 6) * t);
    if (!shown && w->ps.duration_us > 0) {
        float part = CLAMP((float)((double)watch_position(ui) / (double)w->ps.duration_us), 0.f, 1.f), h = UX(3);
        Rect line = ui->wide ? (Rect){to.x, to.y + to.h - h, to.w, h} : (Rect){0, all.y, all.w, UX(2)};
        gfx_rect(ui->g, line, 0, with_alpha(ui->t->text3, 0.4f * t));
        line.w *= part;
        gfx_rect(ui->g, line, 0, with_alpha(ui->t->accent, t));
    }
}
