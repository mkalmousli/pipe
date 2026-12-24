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
    .bg = 0x0d1012ff, .surface = 0x161a1dff, .raised = 0x22282cff, .hover = 0x2e363bff, .line = 0x272d31ff,
    .text = 0xf2f4f1ff, .text2 = 0xaab3b5ff, .text3 = 0x7f898cff,
    .accent = 0xffbe4dff, .on_accent = 0x241700ff, .accent_text = 0xffc866ff,
    .danger = 0xff8f7aff, .skeleton = 0x1b2023ff, .shadow = 0x000000b0,
};
static const Theme theme_light = {
    .bg = 0xf7f5f0ff, .surface = 0xffffffff, .raised = 0xe9e5dcff, .hover = 0xddd8ccff, .line = 0xdfdad0ff,
    .text = 0x1b1e1fff, .text2 = 0x555d60ff, .text3 = 0x6f777aff,
    .accent = 0xffb732ff, .on_accent = 0x241700ff, .accent_text = 0x8a5200ff,
    .danger = 0xb3341fff, .skeleton = 0xe8e4dbff, .shadow = 0x3a30201f,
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
