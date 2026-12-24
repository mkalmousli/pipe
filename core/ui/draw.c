// Thin layer over gfx: sizes in units, positions on whole pixels, clips the hit test knows about.
#include <math.h>

#include "ui.h"

Rect inset(Rect r, float x, float y)
{
    return (Rect){r.x + x, r.y + y, fmaxf(0, r.w - 2 * x), fmaxf(0, r.h - 2 * y)};
}

bool inside(Rect r, float x, float y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

Rect rect_and(Rect a, Rect b)
{
    float x0 = fmaxf(a.x, b.x), y0 = fmaxf(a.y, b.y);
    float x1 = fminf(a.x + a.w, b.x + b.w), y1 = fminf(a.y + a.h, b.y + b.h);
    return (Rect){x0, y0, fmaxf(0, x1 - x0), fmaxf(0, y1 - y0)};
}

static Rect clip_now(const Ui *ui)
{
    return ui->n_clips ? ui->clips[ui->n_clips - 1] : (Rect){0, 0, ui->W, ui->H};
}

Rect as_laid_out(const Ui *ui, Rect r)
{
    if (ui->plain)
        r.x = ui->W - r.x - r.w;
    return r;
}

static void turn(Ui *ui, bool plain)
{
    ui->plain = plain;
    gfx_mirror(ui->g, !plain);
    ui->in.x = ui->W - ui->in.x;
    ui->in.click_x = ui->W - ui->in.click_x;
}

void plain_begin(Ui *ui, Rect *r)
{
    if (!ui->mirror)
        return;
    *r = gfx_mirrored(ui->g, *r);
    turn(ui, true);
}

void plain_end(Ui *ui)
{
    if (ui->plain)
        turn(ui, false);
}

void clip_push(Ui *ui, Rect r)
{
    Rect c = rect_and(clip_now(ui), as_laid_out(ui, r));
    if (ui->n_clips < COUNT(ui->clips)) {
        ui->clips[ui->n_clips++] = c;
        gfx_clip(ui->g, as_laid_out(ui, c));
    }
}

void clip_pop(Ui *ui)
{
    if (ui->n_clips) {
        ui->n_clips--;
        gfx_unclip(ui->g);
    }
}

bool visible(const Ui *ui, Rect r)
{
    Rect c = rect_and(clip_now(ui), as_laid_out(ui, r));
    return c.w > 0 && c.h > 0;
}

void set_alpha(Ui *ui, float a)
{
    ui->alpha = a;
    gfx_alpha(ui->g, a * ui->fade);
}

static float px(const Ui *ui, float size)
{
    return roundf(size * ui->u * 2) / 2;
}

float draw_text(Ui *ui, FontId f, float size, float x, float y, Color c, Str s)
{
    return gfx_text(ui->g, f, px(ui, size), roundf(x), roundf(y), c, s);
}

float text_w(Ui *ui, FontId f, float size, Str s)
{
    return gfx_text_width(ui->g, f, px(ui, size), s);
}

float text_h(Ui *ui, FontId f, float size)
{
    return gfx_text_height(ui->g, f, px(ui, size));
}

void draw_text_right(Ui *ui, FontId f, float size, float right, float y, Color c, Str s)
{
    draw_text(ui, f, size, right - text_w(ui, f, size, s), y, c, s);
}

float draw_line(Ui *ui, FontId f, float size, float x, float y, float w, Color c, Str s)
{
    if (w <= 0)
        return 0;
    float full = text_w(ui, f, size, s);
    if (full <= w)
        return draw_text(ui, f, size, x, y, c, s);
    gfx_text_box(ui->g, f, px(ui, size), (Rect){roundf(x), roundf(y), w, text_h(ui, f, size) * 2}, c, s, 1, 0, true);
    return w;
}

void draw_text_mid(Ui *ui, FontId f, float size, Rect r, Color c, Str s)
{
    float w = fminf(text_w(ui, f, size, s), r.w);
    draw_line(ui, f, size, r.x + (r.w - w) / 2, r.y + (r.h - text_h(ui, f, size)) / 2, r.w, c, s);
}

float draw_box(Ui *ui, FontId f, float size, Rect r, Color c, Str s, int lines, bool draw)
{
    r.x = roundf(r.x);
    r.y = roundf(r.y);
    return gfx_text_box(ui->g, f, px(ui, size), r, c, s, lines, roundf(size * ui->u * 0.12f), draw);
}

void draw_picture(Ui *ui, Rect r, float radius, Str url, Color back)
{
    if (!visible(ui, r))
        return;
    if (!url.n) {
        gfx_rect(ui->g, r, radius, back);
        return;
    }
    if (ui->n_pictures < MAX_PICTURES)
        ui->pictures[ui->n_pictures++] = url;
    gfx_image(ui->g, r, radius, url, true, back);
}
