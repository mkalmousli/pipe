// Outlines of CFF fonts ("OpenType with PostScript outlines"): Noto Sans CJK, the only font for Chinese, Japanese and
// Korean on Android and most Linux systems, is one. stb_truetype can read them but trusts the file; this reader checks
// every offset, and bounds the depth, the steps and the size of a glyph.
#include "font.h"
#include <math.h>
#include <stdlib.h>

enum { STACK = 64, DEPTH = 10, STEPS = 200000, MAX_VERTICES = 8000, MAX_COORDINATE = 32000 };

typedef struct Index { FontSpan offsets, data; u32 n; unsigned size; } Index;   // data.p[-1 + offset] is an entry
typedef struct Top { u32 charstrings, private_at, private_size, fdarray, fdselect; bool cid; } Top;
typedef struct Pen {
    CffShape *out;
    Index global, local;
    float stack[STACK];
    int sp, stems, steps;
    float x, y, first_x, first_y;
    bool open, failed;
} Pen;

static FontSpan part(FontSpan s, size_t at, size_t n)
{
    return font_has(s, at, n) ? (FontSpan){s.p + at, n} : (FontSpan){0};
}

static u32 number(const u8 *p, unsigned size)
{
    u32 v = 0;
    while (size--)
        v = v << 8 | *p++;
    return v;
}

// Reads the index at *at and moves behind it.
static bool read_index(FontSpan s, size_t *at, Index *out)
{
    *out = (Index){0};
    if (!font_has(s, *at, 2))
        return false;
    u32 n = font_u16(s.p + *at);
    if (!n) {
        *at += 2;
        return true;
    }
    if (!font_has(s, *at, 3))
        return false;
    unsigned size = s.p[*at + 2];
    size_t table = ((size_t)n + 1) * size;
    if (size < 1 || size > 4 || !font_has(s, *at + 3, table))
        return false;
    FontSpan offsets = {s.p + *at + 3, table};
    size_t data = *at + 3 + table, end = number(offsets.p + (size_t)n * size, size);
    if (end < 1 || !font_has(s, data, end - 1))
        return false;
    *out = (Index){offsets, {s.p + data, end - 1}, n, size};
    *at = data + end - 1;
    return true;
}

static bool entry(const Index *x, u32 i, FontSpan *out)
{
    if (i >= x->n)
        return false;
    size_t from = number(x->offsets.p + (size_t)i * x->size, x->size), to = number(x->offsets.p + ((size_t)i + 1) * x->size, x->size);
    if (from < 1 || to < from || to - 1 > x->data.n)
        return false;
    *out = (FontSpan){x->data.p + from - 1, to - from};
    return true;
}

// The last n whole-number operands of an operator in a DICT. Reals are skipped, nothing here needs one.
static bool dict(FontSpan s, int wanted, u32 *out, int n)
{
    i64 values[48];
    int have = 0;
    for (size_t i = 0; i < s.n;) {
        int b = s.p[i++];
        if (b <= 21) {
            if (b == 12) {
                if (i >= s.n)
                    return false;
                b = 0x100 | s.p[i++];
            }
            if (b == wanted) {
                if (have < n)
                    return false;
                for (int k = 0; k < n; k++) {
                    i64 v = values[have - n + k];
                    if (v < 0)
                        return false;
                    out[k] = (u32)v;
                }
                return true;
            }
            have = 0;
            continue;
        }
        i64 v = 0;
        if (b == 30) {
            while (i < s.n && (s.p[i] & 15) != 15)
                i++;
            i++;
        } else if (b == 28 || b == 29) {
            unsigned size = b == 28 ? 2 : 4;
            if (!font_has(s, i, size))
                return false;
            v = size == 2 ? (i64)font_i16(s.p + i) : (i64)(int32_t)font_u32(s.p + i);
            i += size;
        } else if (b >= 32 && b <= 246) {
            v = b - 139;
        } else if (b >= 247 && b <= 254) {
            if (i >= s.n)
                return false;
            v = b <= 250 ? (b - 247) * 256 + s.p[i] + 108 : -(b - 251) * 256 - s.p[i] - 108;
            i++;
        } else {
            return false;
        }
        if (have == COUNT(values))
            return false;
        values[have++] = v;
    }
    return false;
}

static bool open_font(FontSpan s, Top *top, Index *glyphs, Index *global)
{
    Index names, tops, strings;
    FontSpan d;
    if (!font_has(s, 0, 4) || s.p[0] != 1)
        return false;
    size_t at = s.p[2];
    if (!read_index(s, &at, &names) || !read_index(s, &at, &tops) || !read_index(s, &at, &strings) || !read_index(s, &at, global) ||
        !entry(&tops, 0, &d))
        return false;
    *top = (Top){0};
    u32 kind = 2, pair[2];
    if (dict(d, 0x106, &kind, 1) && kind != 2)
        return false;
    if (!dict(d, 17, &top->charstrings, 1))
        return false;
    if (dict(d, 18, pair, 2)) {
        top->private_size = pair[0];
        top->private_at = pair[1];
    }
    top->cid = dict(d, 0x124, &top->fdarray, 1) && dict(d, 0x125, &top->fdselect, 1);
    at = top->charstrings;
    return read_index(s, &at, glyphs) && glyphs->n;
}

static int font_dict_of(FontSpan s, u32 at, u32 glyph)
{
    if (!font_has(s, at, 5))
        return -1;
    if (s.p[at] == 0)
        return font_has(s, at + (size_t)1, (size_t)glyph + 1) ? s.p[at + 1 + (size_t)glyph] : -1;
    if (s.p[at] != 3)
        return -1;
    unsigned n = font_u16(s.p + at + 1), lo = 0, hi = n;
    FontSpan r = part(s, at + (size_t)3, (size_t)n * 3 + 2);
    if (!r.p || !n)
        return -1;
    while (hi - lo > 1) {
        unsigned mid = (lo + hi) / 2;
        *(font_u16(r.p + (size_t)mid * 3) <= glyph ? &lo : &hi) = mid;
    }
    return font_u16(r.p + (size_t)lo * 3) <= glyph && glyph < font_u16(r.p + (size_t)lo * 3 + 3) ? r.p[(size_t)lo * 3 + 2] : -1;
}

// The subroutines that belong to this glyph. Having none is fine.
static bool local_index(FontSpan s, const Top *top, u32 glyph, Index *out)
{
    u32 pair[2] = {top->private_size, top->private_at}, subrs;
    *out = (Index){0};
    if (top->cid) {
        Index dicts;
        FontSpan d;
        size_t at = top->fdarray;
        int i = font_dict_of(s, top->fdselect, glyph);
        if (i < 0 || !read_index(s, &at, &dicts) || !entry(&dicts, (u32)i, &d))
            return false;
        if (!dict(d, 18, pair, 2))
            return true;
    }
    FontSpan own = part(s, pair[1], pair[0]);
    if (!own.p || !dict(own, 19, &subrs, 1))
        return true;
    size_t at = (size_t)pair[1] + subrs;
    return read_index(s, &at, out);
}

static void vertex(Pen *p, int type, float x, float y, float cx, float cy, float cx1, float cy1)
{
    const float all[] = {x, y, cx, cy, cx1, cy1};
    for (int i = 0; i < COUNT(all); i++)
        if (!(fabsf(all[i]) <= MAX_COORDINATE))
            p->failed = true;
    CffShape *o = p->out;
    if (p->failed || o->n >= MAX_VERTICES) {
        p->failed = true;
        return;
    }
    if (o->n == o->cap) {
        o->cap = MAX(o->cap * 2, 64);
        o->v = xrealloc(o->v, (size_t)o->cap * sizeof *o->v);
    }
    o->v[o->n++] = (stbtt_vertex){.x = (short)x, .y = (short)y, .cx = (short)cx, .cy = (short)cy, .cx1 = (short)cx1, .cy1 = (short)cy1,
                                  .type = (unsigned char)type};
}

static void close_shape(Pen *p)
{
    if (p->open && (p->first_x != p->x || p->first_y != p->y))
        vertex(p, STBTT_vline, p->first_x, p->first_y, 0, 0, 0, 0);
}

static void move(Pen *p, float dx, float dy)
{
    close_shape(p);
    p->open = true;
    p->first_x = p->x += dx;
    p->first_y = p->y += dy;
    vertex(p, STBTT_vmove, p->x, p->y, 0, 0, 0, 0);
}

static void line(Pen *p, float dx, float dy)
{
    p->x += dx;
    p->y += dy;
    vertex(p, STBTT_vline, p->x, p->y, 0, 0, 0, 0);
}

static void curve(Pen *p, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3)
{
    float x1 = p->x + dx1, y1 = p->y + dy1, x2 = x1 + dx2, y2 = y1 + dy2;
    p->x = x2 + dx3;
    p->y = y2 + dy3;
    vertex(p, STBTT_vcubic, p->x, p->y, x1, y1, x2, y2);
}

// hvcurveto and vhcurveto: curves that start level and upright in turn.
static void turning(Pen *p, bool level)
{
    const float *s = p->stack;
    for (int i = 0; i + 4 <= p->sp; i += 4, level = !level) {
        float last = p->sp - i == 5 ? s[i + 4] : 0;
        if (level)
            curve(p, s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
        else
            curve(p, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
    }
}

static bool flex(Pen *p, int op)
{
    const float *s = p->stack;
    static const int need[] = {7, 13, 9, 11};   // hflex, flex, hflex1, flex1
    if (p->sp < need[op - 34])
        return false;
    if (op == 34) {
        curve(p, s[0], 0, s[1], s[2], s[3], 0);
        curve(p, s[4], 0, s[5], -s[2], s[6], 0);
    } else if (op == 35) {
        curve(p, s[0], s[1], s[2], s[3], s[4], s[5]);
        curve(p, s[6], s[7], s[8], s[9], s[10], s[11]);
    } else if (op == 36) {
        curve(p, s[0], s[1], s[2], s[3], s[4], 0);
        curve(p, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
    } else {
        float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
        bool level = fabsf(dx) > fabsf(dy);
        curve(p, s[0], s[1], s[2], s[3], s[4], s[5]);
        curve(p, s[6], s[7], s[8], s[9], level ? s[10] : -dx, level ? -dy : s[10]);
    }
    return true;
}

static bool draw(Pen *p, int op)
{
    const float *s = p->stack;
    int n = p->sp, i = 0;
    switch (op) {
    case 21: if (n < 2) return false; move(p, s[n - 2], s[n - 1]); break;
    case 22: if (n < 1) return false; move(p, s[n - 1], 0); break;
    case 4: if (n < 1) return false; move(p, 0, s[n - 1]); break;
    case 5: for (; i + 2 <= n; i += 2) line(p, s[i], s[i + 1]); break;
    case 6:
    case 7:
        for (; i < n; i++)
            (op == 6) == !(i & 1) ? line(p, s[i], 0) : line(p, 0, s[i]);
        break;
    case 8:
    case 24:
        for (; i + 6 <= n; i += 6)
            curve(p, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
        if (op == 24 && i + 2 <= n)
            line(p, s[i], s[i + 1]);
        break;
    case 25:
        for (; i + 8 <= n; i += 2)
            line(p, s[i], s[i + 1]);
        if (i + 6 > n)
            return false;
        curve(p, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
        break;
    case 26:
    case 27: {
        float side = n & 1 ? s[i++] : 0;
        for (; i + 4 <= n; i += 4, side = 0)
            op == 27 ? curve(p, s[i], side, s[i + 1], s[i + 2], s[i + 3], 0) : curve(p, side, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
        break;
    }
    case 30: turning(p, false); break;
    case 31: turning(p, true); break;
    default: return false;
    }
    return !p->failed;
}

static bool push(Pen *p, float v)
{
    if (p->sp == STACK)
        return false;
    p->stack[p->sp++] = v;
    return true;
}

enum { RUN_FAILED, RUN_RETURN, RUN_END };

static int run(Pen *p, FontSpan code, int depth)
{
    for (size_t i = 0; i < code.n;) {
        if (++p->steps > STEPS)
            return RUN_FAILED;
        int b = code.p[i++];
        if (b >= 32 || b == 28) {
            float v;
            size_t more = b == 28 ? 2 : b == 255 ? 4 : b >= 247 ? 1 : 0;
            if (!font_has(code, i, more))
                return RUN_FAILED;
            if (b == 28)
                v = (float)font_i16(code.p + i);
            else if (b == 255)
                v = (float)(int32_t)font_u32(code.p + i) / 65536;
            else if (b >= 251)
                v = (float)(-(b - 251) * 256 - code.p[i] - 108);
            else
                v = b >= 247 ? (float)((b - 247) * 256 + code.p[i] + 108) : (float)(b - 139);
            i += more;
            if (!push(p, v))
                return RUN_FAILED;
            continue;
        }
        if (b == 1 || b == 3 || b == 18 || b == 23 || b == 19 || b == 20) {   // hints: only their number matters
            p->stems += p->sp / 2;
            p->sp = 0;
            if (b == 19 || b == 20) {
                size_t mask = ((size_t)p->stems + 7) / 8;
                if (!font_has(code, i, mask))
                    return RUN_FAILED;
                i += mask;
            }
        } else if (b == 10 || b == 29) {
            const Index *x = b == 10 ? &p->local : &p->global;
            if (p->sp < 1 || depth >= DEPTH)
                return RUN_FAILED;
            int at = (int)p->stack[--p->sp] + (x->n < 1240 ? 107 : x->n < 33900 ? 1131 : 32768);
            FontSpan sub;
            if (at < 0 || !entry(x, (u32)at, &sub))
                return RUN_FAILED;
            int r = run(p, sub, depth + 1);
            if (r != RUN_RETURN)
                return r;
        } else if (b == 11) {
            return RUN_RETURN;
        } else if (b == 14) {
            close_shape(p);
            return p->failed ? RUN_FAILED : RUN_END;
        } else if (b == 12) {
            if (i >= code.n)
                return RUN_FAILED;
            int op = code.p[i++];
            if (op < 34 || op > 37 || !flex(p, op) || p->failed)
                return RUN_FAILED;
            p->sp = 0;
        } else {
            if (!draw(p, b))
                return RUN_FAILED;
            p->sp = 0;
        }
    }
    return depth ? RUN_RETURN : RUN_FAILED;
}

bool font_cff_ok(FontSpan cff, unsigned glyphs)
{
    Top top;
    Index all, global;
    return open_font(cff, &top, &all, &global) && all.n >= glyphs;
}

bool font_cff_shape(FontSpan cff, int glyph, CffShape *out)
{
    *out = (CffShape){0};
    Top top;
    Index all;
    FontSpan code;
    Pen p = {.out = out};
    if (glyph < 0 || !open_font(cff, &top, &all, &p.global) || !entry(&all, (u32)glyph, &code) ||
        !local_index(cff, &top, (u32)glyph, &p.local) || run(&p, code, 0) != RUN_END) {
        free(out->v);
        *out = (CffShape){0};
        return false;
    }
    return true;
}
