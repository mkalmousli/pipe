// Colours, type sizes and spacing. Sizes are design units on an 8-unit grid; ui->u turns them into pixels.
#ifndef UI_THEME_H
#define UI_THEME_H
#include "../gfx/gfx.h"

typedef struct Theme {
    Color bg, surface, raised, hover, line;    // page, panels, buttons on them, pointed at, separators
    Color text, text2, text3;                  // headings and body, supporting, quiet
    Color accent, on_accent, accent_text;      // filled with accent; text on it; accent-coloured text on bg
    Color danger, skeleton, shadow;
} Theme;

static const Theme theme_dark = {
    .bg = 0x0f0f11ff, .surface = 0x19191cff, .raised = 0x26262bff, .hover = 0x34343aff, .line = 0x2b2b30ff,
    .text = 0xf2f4f1ff, .text2 = 0xb2b2b8ff, .text3 = 0x88888fff,
    .accent = 0xe32d46ff, .on_accent = 0xffffffff, .accent_text = 0xff6b7cff,
    .danger = 0xffb05cff, .skeleton = 0x1f1f23ff, .shadow = 0x000000b0,
};
static const Theme theme_light = {
    .bg = 0xf8f7f7ff, .surface = 0xffffffff, .raised = 0xebe9eaff, .hover = 0xdfdcddff, .line = 0xe2dfe0ff,
    .text = 0x1b1e1fff, .text2 = 0x555d60ff, .text3 = 0x6f777aff,
    .accent = 0xd6243cff, .on_accent = 0xffffffff, .accent_text = 0xb5152cff,
    .danger = 0x9a4d00ff, .skeleton = 0xe9e7e8ff, .shadow = 0x3020241f,
};

// Type scale.
#define TS_DISPLAY 32
#define TS_TITLE 22
#define TS_HEAD 18
#define TS_BODY 15
#define TS_LABEL 14
#define TS_SMALL 13
#define TS_TINY 12
#define RADIUS_CARD 12

static inline Color with_alpha(Color c, float a)
{
    return (c & 0xffffff00u) | (Color)((float)(c & 255) * CLAMP(a, 0.f, 1.f) + 0.5f);
}

static inline Color mix_color(Color a, Color b, float t)
{
    Color out = 0;
    for (int s = 0; s < 32; s += 8) {
        float x = (float)((a >> s) & 255), y = (float)((b >> s) & 255);
        out |= (Color)(x + (y - x) * CLAMP(t, 0.f, 1.f) + 0.5f) << s;
    }
    return out;
}
#endif
