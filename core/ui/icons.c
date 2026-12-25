// Icons, drawn on a 24 x 24 grid from strokes, so they are sharp at every size. gfx lines and triangles have
// hard edges; here they are laid over each other with growing opacity, which gives exact soft edges.
#include <math.h>

#include "ui.h"

enum { LAYERS = 5 };
typedef struct Pen { Ui *ui; float x, y, s, w; Color c; } Pen;   // origin, scale, stroke width

static void dot(const Pen *p, float x, float y, float r)
{
    float d = 2 * r * p->s;
    gfx_rect(p->ui->g, (Rect){p->x + (x - r) * p->s, p->y + (y - r) * p->s, d, d}, d / 2, p->c);
}

static void line(const Pen *p, float x0, float y0, float x1, float y1)
{
    float ax = p->x + x0 * p->s, ay = p->y + y0 * p->s, bx = p->x + x1 * p->s, by = p->y + y1 * p->s;
    float half = p->w * p->s / 2;
    if (fabsf(ax - bx) < 0.01f || fabsf(ay - by) < 0.01f) {
        gfx_rect(p->ui->g, (Rect){fminf(ax, bx) - half, fminf(ay, by) - half, fabsf(ax - bx) + 2 * half,
                                  fabsf(ay - by) + 2 * half}, half, p->c);
        return;
    }
    for (int k = 0; k < LAYERS; k++) {
        float h = half + 0.5f - ((float)k + 0.5f) / LAYERS;
        if (h > 0)
            gfx_line(p->ui->g, ax, ay, bx, by, 2 * h, with_alpha(p->c, 1.f / (float)(LAYERS - k)));
    }
    dot(p, x0, y0, p->w / 2);
    dot(p, x1, y1, p->w / 2);
}

static void solid(const Pen *p, float x0, float y0, float x1, float y1, float x2, float y2)
{
    float v[6] = {x0, y0, x1, y1, x2, y2};
    for (int i = 0; i < 6; i++)
        v[i] = (i & 1 ? p->y : p->x) + v[i] * p->s;
    float a = hypotf(v[2] - v[4], v[3] - v[5]), b = hypotf(v[0] - v[4], v[1] - v[5]), c = hypotf(v[0] - v[2], v[1] - v[3]);
    float sum = a + b + c, area = fabsf((v[2] - v[0]) * (v[5] - v[1]) - (v[4] - v[0]) * (v[3] - v[1])) / 2;
    if (sum <= 0 || area <= 0)
        return;
    float r = 2 * area / sum, cx = (a * v[0] + b * v[2] + c * v[4]) / sum, cy = (a * v[1] + b * v[3] + c * v[5]) / sum;
    for (int k = 0; k < LAYERS; k++) {
        float grow = (r + 0.5f - ((float)k + 0.5f) / LAYERS) / r;
        float t[6];
        for (int i = 0; i < 6; i++)
            t[i] = i & 1 ? cy + (v[i] - cy) * grow : cx + (v[i] - cx) * grow;
        gfx_triangle(p->ui->g, t, with_alpha(p->c, 1.f / (float)(LAYERS - k)));
    }
    Pen round = *p;
    round.w = 2.2f;
    line(&round, x0, y0, x1, y1);
    line(&round, x1, y1, x2, y2);
    line(&round, x2, y2, x0, y0);
}

static void box(const Pen *p, float x, float y, float w, float h, float r, bool filled)
{
    Rect q = {p->x + x * p->s, p->y + y * p->s, w * p->s, h * p->s};
    if (filled)
        gfx_rect(p->ui->g, q, r * p->s, p->c);
    else
        gfx_border(p->ui->g, q, r * p->s, p->w * p->s, p->c);
}

static void path(const Pen *p, const float *xy, int n)
{
    for (int i = 0; i + 1 < n; i++)
        line(p, xy[2 * i], xy[2 * i + 1], xy[2 * i + 2], xy[2 * i + 3]);
}
#define PATH(...) path(&p, (const float[]){__VA_ARGS__}, COUNT(((const float[]){__VA_ARGS__})) / 2)

static void arc(const Pen *p, float cx, float cy, float r, float from, float to)
{
    enum { STEPS = 10 };
    for (int i = 0; i < STEPS; i++) {
        float a = from + (to - from) * (float)i / STEPS, b = from + (to - from) * (float)(i + 1) / STEPS;
        line(p, cx + r * cosf(a), cy + r * sinf(a), cx + r * cosf(b), cy + r * sinf(b));
    }
}

static void speaker(const Pen *q)
{
    Pen p = *q;
    box(&p, 3, 9, 5, 6, 1, true);
    solid(&p, 5.5f, 12, 10.5f, 7, 10.5f, 17);
}

// In the order of the topics in strings.c.
static void topic_icon(const Pen *q, int n)
{
    Pen p = *q;
    switch (n) {
    case 0:   // music: a note
        dot(&p, 7.5f, 17.5f, 3);
        dot(&p, 17, 15.5f, 3);
        PATH(9.6f, 17.5f, 9.6f, 6, 19.1f, 4, 19.1f, 15.5f);
        break;
    case 1:   // science: a flask
        PATH(9.5f, 3.5f, 9.5f, 9.5f, 4.5f, 19, 6, 20.5f, 18, 20.5f, 19.5f, 19, 14.5f, 9.5f, 14.5f, 3.5f);
        line(&p, 8, 3.5f, 16, 3.5f);
        line(&p, 7.5f, 15, 16.5f, 15);
        break;
    case 2:   // technology: a chip
        box(&p, 6, 6, 12, 12, 2, false);
        box(&p, 9.8f, 9.8f, 4.4f, 4.4f, 1, true);
        for (int k = 0; k < 3; k++) {
            float at = 8.5f + 3.5f * (float)k;
            line(&p, at, 3, at, 5.5f), line(&p, at, 18.5f, at, 21), line(&p, 3, at, 5.5f, at), line(&p, 18.5f, at, 21, at);
        }
        break;
    case 3:   // nature: a leaf
        PATH(5, 19, 5.2f, 12, 8, 7.5f, 13, 5, 19.5f, 4.5f, 19, 11, 16.5f, 16, 12, 18.8f, 5, 19);
        line(&p, 4, 20, 13.5f, 10.5f);
        break;
    case 4:   // cooking: a pot
        PATH(5, 11, 5, 17, 7.5f, 19.5f, 16.5f, 19.5f, 19, 17, 19, 11);
        line(&p, 2.8f, 11, 21.2f, 11);
        PATH(9, 7.8f, 9.8f, 6, 9, 4.2f);
        PATH(14, 7.8f, 14.8f, 6, 14, 4.2f);
        break;
    case 5:   // history: an hourglass
        line(&p, 6, 3.5f, 18, 3.5f), line(&p, 6, 20.5f, 18, 20.5f);
        PATH(7.5f, 3.5f, 7.5f, 7, 12, 12, 16.5f, 7, 16.5f, 3.5f);
        PATH(7.5f, 20.5f, 7.5f, 17, 12, 12, 16.5f, 17, 16.5f, 20.5f);
        break;
    case 6:   // gaming: a controller
        box(&p, 2.5f, 7, 19, 10.5f, 5, false);
        line(&p, 6, 12.2f, 10, 12.2f), line(&p, 8, 10.2f, 8, 14.2f);
        dot(&p, 15, 13.6f, 1.2f), dot(&p, 17.6f, 11, 1.2f);
        break;
    case 7:   // news: a page
        box(&p, 4, 4, 16, 16, 2.5f, false);
        box(&p, 7, 7.2f, 4.6f, 4.6f, 0.8f, true);
        line(&p, 14.2f, 8, 17, 8), line(&p, 14.2f, 11, 17, 11), line(&p, 7.5f, 15, 17, 15), line(&p, 7.5f, 17.4f, 13, 17.4f);
        break;
    case 8:   // sport: a ball
        box(&p, 3.5f, 3.5f, 17, 17, 8.5f, false);
        PATH(12, 8, 15.8f, 10.8f, 14.4f, 15.2f, 9.6f, 15.2f, 8.2f, 10.8f, 12, 8);
        line(&p, 12, 8, 12, 4), line(&p, 15.8f, 10.8f, 19.8f, 9.4f), line(&p, 14.4f, 15.2f, 16.8f, 18.6f);
        line(&p, 9.6f, 15.2f, 7.2f, 18.6f), line(&p, 8.2f, 10.8f, 4.2f, 9.4f);
        break;
    case 9:   // making things: a hammer
        PATH(5, 6.5f, 14, 6.5f, 18.5f, 9.5f);
        PATH(5, 6.5f, 5, 10, 14, 10, 14, 6.5f);
        PATH(8, 10, 8, 20.5f, 11.3f, 20.5f, 11.3f, 10);
        break;
    case 10:   // travel: a compass
        box(&p, 3.5f, 3.5f, 17, 17, 8.5f, false);
        solid(&p, 16, 8, 13.4f, 13.4f, 10.6f, 10.6f);
        PATH(10.6f, 10.6f, 8, 16, 13.4f, 13.4f);
        break;
    case 11:   // comedy: a laugh
        box(&p, 3.5f, 3.5f, 17, 17, 8.5f, false);
        dot(&p, 9, 9.8f, 1.2f), dot(&p, 15, 9.8f, 1.2f);
        arc(&p, 12, 12.4f, 4.6f, 0.25f, 2.89f);
        line(&p, 7.6f, 13.6f, 16.4f, 13.6f);
        break;
    case 12:   // film: a clapper
        box(&p, 3.5f, 10, 17, 10.5f, 2, false);
        PATH(3.8f, 8.6f, 19.6f, 4.4f);
        line(&p, 8.2f, 10, 10, 7), line(&p, 13.6f, 10, 15.2f, 5.6f);
        break;
    default:   // space: a planet
        box(&p, 6.5f, 6.5f, 11, 11, 5.5f, false);
        PATH(6.7f, 14.2f, 3, 17.6f, 4.4f, 18.8f, 12, 15.2f, 19.4f, 8, 20.8f, 5.4f, 19, 5, 15.6f, 7);
        break;
    }
}

void draw_icon(Ui *ui, Icon ic, float cx, float cy, float size, Color c)
{
    bool points = ic == IC_BACK || ic == IC_LEFT || ic == IC_RIGHT || ic == IC_BACKSPACE;   // the others are not turned
    if (ui->mirror && !ui->plain && !points) {
        Rect at = gfx_mirrored(ui->g, (Rect){cx, cy, 0, 0});
        gfx_mirror(ui->g, false);
        ui->plain = true;
        draw_icon(ui, ic, at.x, cy, size, c);
        ui->plain = false;
        gfx_mirror(ui->g, true);
        return;
    }
    float s = size / 24;
    Pen p = {ui, cx - size / 2, cy - size / 2, s, fmaxf(1.9f, 1.2f / fmaxf(s, 0.01f)), c};
    if (ic >= IC_TOPIC) {
        topic_icon(&p, (int)ic - (int)IC_TOPIC);
        return;
    }
    switch (ic) {
    case IC_HOME:
        PATH(3.5f, 11, 12, 4, 20.5f, 11);
        PATH(6, 9.5f, 6, 19.5f, 18, 19.5f, 18, 9.5f);
        break;
    case IC_SEARCH:
        box(&p, 3.5f, 3.5f, 13.5f, 13.5f, 7, false);
        line(&p, 15.2f, 15.2f, 20.2f, 20.2f);
        break;
    case IC_LIBRARY:
        line(&p, 5, 5, 5, 19);
        line(&p, 9.5f, 5, 9.5f, 19);
        line(&p, 14, 5.4f, 18.8f, 18.6f);
        break;
    case IC_SETTINGS:
        line(&p, 4, 7.5f, 20, 7.5f);
        line(&p, 4, 16.5f, 20, 16.5f);
        dot(&p, 15, 7.5f, 3.2f);
        dot(&p, 9, 16.5f, 3.2f);
        break;
    case IC_TUNE:
        line(&p, 4, 6, 20, 6);
        line(&p, 4, 12, 20, 12);
        line(&p, 4, 18, 20, 18);
        dot(&p, 15.5f, 6, 2.6f);
        dot(&p, 8, 12, 2.6f);
        dot(&p, 13.5f, 18, 2.6f);
        break;
    case IC_PLAY: solid(&p, 8, 5.5f, 8, 18.5f, 18.5f, 12); break;
    case IC_PAUSE:
        box(&p, 6.5f, 5, 4, 14, 1.4f, true);
        box(&p, 13.5f, 5, 4, 14, 1.4f, true);
        break;
    case IC_NEXT:
        solid(&p, 6, 6.5f, 6, 17.5f, 15, 12);
        line(&p, 18.2f, 6, 18.2f, 18);
        break;
    case IC_VOLUME:
        speaker(&p);
        arc(&p, 11.5f, 12, 4.2f, -0.85f, 0.85f);
        arc(&p, 11.5f, 12, 8, -0.85f, 0.85f);
        break;
    case IC_MUTED:
        speaker(&p);
        line(&p, 15, 9.5f, 20, 14.5f);
        line(&p, 20, 9.5f, 15, 14.5f);
        break;
    case IC_CAPTIONS:
        box(&p, 3, 5, 18, 14, 3, false);
        line(&p, 7, 11.5f, 11, 11.5f);
        line(&p, 14, 11.5f, 17, 11.5f);
        line(&p, 7, 15, 9, 15);
        line(&p, 12, 15, 17, 15);
        break;
    case IC_FULL:
        PATH(4.5f, 9, 4.5f, 4.5f, 9, 4.5f);
        PATH(15, 4.5f, 19.5f, 4.5f, 19.5f, 9);
        PATH(19.5f, 15, 19.5f, 19.5f, 15, 19.5f);
        PATH(9, 19.5f, 4.5f, 19.5f, 4.5f, 15);
        break;
    case IC_UNFULL:
        PATH(4.5f, 9, 9, 9, 9, 4.5f);
        PATH(15, 4.5f, 15, 9, 19.5f, 9);
        PATH(19.5f, 15, 15, 15, 15, 19.5f);
        PATH(9, 19.5f, 9, 15, 4.5f, 15);
        break;
    case IC_BACK:
        PATH(11, 5.5f, 4.5f, 12, 11, 18.5f);
        line(&p, 4.5f, 12, 19.5f, 12);
        break;
    case IC_CLOSE:
        line(&p, 6, 6, 18, 18);
        line(&p, 18, 6, 6, 18);
        break;
    case IC_CHECK: PATH(5, 12.5f, 10, 17.5f, 19.5f, 7); break;
    case IC_PLUS:
        line(&p, 12, 5, 12, 19);
        line(&p, 5, 12, 19, 12);
        break;
    case IC_SAVE: PATH(6.5f, 4.5f, 17.5f, 4.5f, 17.5f, 19.5f, 12, 15, 6.5f, 19.5f, 6.5f, 4.5f); break;
    case IC_SAVED:
        box(&p, 5.6f, 3.6f, 12.8f, 11.5f, 1, true);
        solid(&p, 6.7f, 12, 11.8f, 14, 6.7f, 18.4f);
        solid(&p, 17.3f, 12, 12.2f, 14, 17.3f, 18.4f);
        break;
    case IC_MORE:
        dot(&p, 12, 5.5f, 1.7f);
        dot(&p, 12, 12, 1.7f);
        dot(&p, 12, 18.5f, 1.7f);
        break;
    case IC_LINK:
        box(&p, 2.5f, 8, 11, 8, 4, false);
        box(&p, 10.5f, 8, 11, 8, 4, false);
        break;
    case IC_CLOCK:
        box(&p, 3.5f, 3.5f, 17, 17, 8.5f, false);
        PATH(12, 7.5f, 12, 12.3f, 15.2f, 14.2f);
        break;
    case IC_TRASH:
        line(&p, 4.5f, 7, 19.5f, 7);
        PATH(9.5f, 6.5f, 9.5f, 4.2f, 14.5f, 4.2f, 14.5f, 6.5f);
        PATH(6.5f, 7.5f, 7.4f, 19.8f, 16.6f, 19.8f, 17.5f, 7.5f);
        break;
    case IC_REFRESH:
        gfx_arc(p.ui->g, p.x + 12 * p.s, p.y + 12 * p.s, 7.6f * p.s, p.w * p.s, 0.31f, 1.186f, p.c, p.c);
        PATH(19.6f, 4.2f, 19.6f, 9, 14.8f, 9);
        break;
    case IC_LEFT: PATH(14.5f, 6, 8.5f, 12, 14.5f, 18); break;
    case IC_RIGHT: PATH(9.5f, 6, 15.5f, 12, 9.5f, 18); break;
    case IC_DOWN: PATH(6, 9.5f, 12, 15.5f, 18, 9.5f); break;
    case IC_UP: PATH(6, 14.5f, 12, 8.5f, 18, 14.5f); break;
    case IC_LIKE:
        PATH(7.5f, 10.5f, 11.5f, 3.5f, 13.5f, 5, 13, 9.5f, 19.5f, 9.5f, 18, 19.5f, 7.5f, 19.5f, 7.5f, 10.5f, 3.5f, 10.5f, 3.5f, 19.5f, 7.5f, 19.5f);
        break;
    case IC_DISLIKE:
        PATH(7.5f, 13.5f, 11.5f, 20.5f, 13.5f, 19, 13, 14.5f, 19.5f, 14.5f, 18, 4.5f, 7.5f, 4.5f, 7.5f, 13.5f, 3.5f, 13.5f, 3.5f, 4.5f, 7.5f, 4.5f);
        break;
    case IC_QUEUE:
        line(&p, 4, 6, 20, 6);
        line(&p, 4, 12, 13, 12);
        line(&p, 4, 18, 11, 18);
        solid(&p, 16, 13, 16, 20, 21.5f, 16.5f);
        break;
    case IC_COMMENT: PATH(4, 5, 20, 5, 20, 16, 12, 16, 8, 20, 8, 16, 4, 16, 4, 5); break;
    case IC_PREV:
        solid(&p, 18, 6.5f, 18, 17.5f, 9, 12);
        line(&p, 5.8f, 6, 5.8f, 18);
        break;
    case IC_SHUFFLE:
        PATH(4, 7, 8, 7, 16, 17, 20, 17);
        PATH(4, 17, 8, 17, 10, 14.5f);
        PATH(14, 9.5f, 16, 7, 20, 7);
        PATH(17.6f, 4.6f, 20, 7, 17.6f, 9.4f);
        PATH(17.6f, 14.6f, 20, 17, 17.6f, 19.4f);
        break;
    case IC_REPEAT:
    case IC_REPEAT_ONE:
        PATH(4.5f, 11, 4.5f, 7, 19, 7);
        PATH(16.4f, 4.4f, 19, 7, 16.4f, 9.6f);
        PATH(19.5f, 13, 19.5f, 17, 5, 17);
        PATH(7.6f, 14.4f, 5, 17, 7.6f, 19.6f);
        if (ic == IC_REPEAT_ONE)
            line(&p, 12, 10.2f, 12, 13.8f);
        break;
    case IC_SOUND:   // headphones
        arc(&p, 12, 12.5f, 7.8f, -3.14f, 0);
        line(&p, 4.2f, 12.5f, 4.2f, 17);
        line(&p, 19.8f, 12.5f, 19.8f, 17);
        box(&p, 3.6f, 13.6f, 4, 6.4f, 1.6f, true);
        box(&p, 16.4f, 13.6f, 4, 6.4f, 1.6f, true);
        break;
    case IC_EYE:
        arc(&p, 12, 18.3f, 11.6f, -2.5f, -0.64f);
        arc(&p, 12, 5.7f, 11.6f, 0.64f, 2.5f);
        dot(&p, 12, 12, 2.9f);
        break;
    case IC_TOPICS:
        box(&p, 4, 4, 6.6f, 6.6f, 1.8f, false);
        box(&p, 13.4f, 4, 6.6f, 6.6f, 3.3f, false);
        box(&p, 4, 13.4f, 6.6f, 6.6f, 3.3f, false);
        box(&p, 13.4f, 13.4f, 6.6f, 6.6f, 1.8f, false);
        break;
    case IC_NEW:   // a bell
        PATH(5, 17, 6.8f, 14.6f, 6.8f, 10.4f, 8.6f, 6.8f, 12, 5.4f, 15.4f, 6.8f, 17.2f, 10.4f, 17.2f, 14.6f, 19, 17, 5, 17);
        line(&p, 10.4f, 20, 13.6f, 20);
        break;
    case IC_TOPIC:
        break;
    case IC_GRIP:
        line(&p, 5, 9.5f, 19, 9.5f);
        line(&p, 5, 14.5f, 19, 14.5f);
        break;
    case IC_USER:
        box(&p, 8, 3.5f, 8, 8, 4, false);
        arc(&p, 12, 21, 7.2f, -2.95f, -0.19f);
        break;
    case IC_GLOBE:
        box(&p, 3.5f, 3.5f, 17, 17, 8.5f, false);
        box(&p, 8.3f, 3.5f, 7.4f, 17, 3.7f, false);
        line(&p, 4, 12, 20, 12);
        break;
    case IC_ALERT:
        box(&p, 3.5f, 3.5f, 17, 17, 8.5f, false);
        line(&p, 12, 7.8f, 12, 12.8f);
        dot(&p, 12, 16.2f, 1.2f);
        break;
    case IC_FORWARD:
        solid(&p, 4.5f, 7.5f, 4.5f, 16.5f, 11, 12);
        solid(&p, 13, 7.5f, 13, 16.5f, 19.5f, 12);
        break;
    case IC_REWIND:
        solid(&p, 19.5f, 7.5f, 19.5f, 16.5f, 13, 12);
        solid(&p, 11, 7.5f, 11, 16.5f, 4.5f, 12);
        break;
    case IC_KEYBOARD:
        box(&p, 2.5f, 6, 19, 12, 2.5f, false);
        for (int i = 0; i < 4; i++)
            dot(&p, 6.7f + 3.5f * (float)i, 10, 1);
        line(&p, 8, 14.3f, 16, 14.3f);
        break;
    case IC_BACKSPACE:
        PATH(8.5f, 5.5f, 20.5f, 5.5f, 20.5f, 18.5f, 8.5f, 18.5f, 3, 12, 8.5f, 5.5f);
        line(&p, 11.5f, 9.5f, 16.5f, 14.5f);
        line(&p, 16.5f, 9.5f, 11.5f, 14.5f);
        break;
    }
}

// One pipe, bent into a play triangle: in at the bottom left, round two corners, out again below. The same lines as
// in assets/pipe.svg and android/res/drawable/ic_mark.xml.
void draw_mark(Ui *ui, float x, float y, float h)
{
    static const float at[][2] = {{43, 62}, {43, 42.5f}, {43.4f, 39.6f}, {45.2f, 38.1f}, {47.2f, 38.2f}, {49, 39}, {70, 51},
                                  {71.9f, 52.4f}, {72.5f, 54}, {71.9f, 55.6f}, {70, 57}, {43, 72.5f}};
    if (ui->mirror && !ui->plain) {   // a sign is not turned
        Rect to = gfx_mirrored(ui->g, (Rect){x, y, h, h});
        gfx_mirror(ui->g, false);
        ui->plain = true;
        draw_mark(ui, to.x, y, h);
        ui->plain = false;
        gfx_mirror(ui->g, true);
        return;
    }
    float s = h / 44;
    Pen p = {ui, x - 35.5f * s, y - 32 * s, s, 8.6f, 0xf0354eff};
    for (int i = 0; i + 1 < COUNT(at); i++)
        line(&p, at[i][0], at[i][1], at[i + 1][0], at[i + 1][1]);
}
