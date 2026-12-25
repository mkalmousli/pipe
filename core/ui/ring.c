// Rings: how far something is, how long until it happens, or only that it goes on.
#include <math.h>

#include "ui.h"

void ring(Ui *ui, float cx, float cy, float r, float width, float part, Color track, Color fill)
{
    gfx_arc(ui->g, cx, cy, r, width, 0, 1, track, track);
    if (part > 0.002f)
        gfx_arc(ui->g, cx, cy, r, width, 0, fminf(part, 1), fill, fill);
}

// A comet: it runs evenly while its tail grows and shrinks.
void ring_busy(Ui *ui, float cx, float cy, float r, float width, Color c)
{
    double s = (double)ui->now / 1e9;
    float head = (float)fmod(s * 0.85, 1), length = 0.42f + 0.22f * sinf((float)fmod(s * 2.6, 6.283185307));
    gfx_arc(ui->g, cx, cy, r, width, head + 1 - length, head + 1, with_alpha(c, 0), c);
    ui_need(ui, 0);
}

void ring_play(Ui *ui, float cx, float cy, float r, float part)
{
    gfx_rect(ui->g, (Rect){cx - r, cy - r, 2 * r, 2 * r}, r, 0x0a0c0dc0);
    ring(ui, cx, cy, r - UX(5), UX(3.5f), part, 0xffffff38, ui->t->accent);
    draw_icon(ui, IC_PLAY, cx, cy, r * 0.85f, 0xffffffff);
}

void waiting_ring(Ui *ui, Rect r)
{
    float d = fminf(r.h * 0.62f, UX(56)) / 2, cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    gfx_rect(ui->g, (Rect){cx - d, cy - d, 2 * d, 2 * d}, d, 0x0a0c0da0);
    ring_busy(ui, cx, cy, d * 0.66f, fmaxf(UX(2.5f), d * 0.13f), ui->t->accent);
}

bool retry_button(Ui *ui, float cx, float cy, const Retry *again)
{
    float left = again ? retry_left(ui, again) : 0, d = UX(56);
    Rect r = {roundf(cx - d / 2), roundf(cy - d / 2), d, d};
    u32 st = hit(ui, ID("retry"), r, HIT_FOCUS | HIT_FIRST);
    float up = anim(ui, ID("retry"), st & (HOT | HELD | FOCUSED) ? 1 : 0, 140);
    gfx_rect(ui->g, inset(r, -UX(2) * up, -UX(2) * up), d, mix_color(ui->t->accent, 0xffffffff, up * 0.18f));
    draw_icon(ui, IC_REFRESH, cx, cy, UX(26), ui->t->on_accent);
    if (left > 0) {
        ring(ui, cx, cy, UX(37), UX(3.5f), left, ui->t->raised, ui->t->accent);
        ui_need(ui, 50000000);
    }
    return st & CLICKED;
}

// One for each try that happens by itself: done, waited for, still to come.
void retry_dots(Ui *ui, float cx, float cy, const Retry *again)
{
    float gap = UX(14), x = cx - gap * (RETRIES - 1) / 2;
    for (int i = 0; i < RETRIES; i++, x += gap) {
        bool next = i == again->n && again->at > ui->now;
        float r = UX(next ? 4 : 3);
        gfx_rect(ui->g, (Rect){x - r, cy - r, 2 * r, 2 * r}, r, i < again->n ? ui->t->accent : next ? ui->t->text : ui->t->hover);
    }
}
