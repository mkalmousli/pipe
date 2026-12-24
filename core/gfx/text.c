#include "atlas.h"
#include "text_layout.h"
#include <math.h>
#include <stdlib.h>

typedef struct TextRun {
    Gfx *g;
    const FontFace *base, *arabic;
    float px, x, baseline, pen, anchor, previous, tight;   // tight: closer letters for headings, part of the size
    Color color;
    int size;
    bool draw;
} TextRun;

static int pixel_size(float px)
{
    return isfinite(px) && px > 0 ? (int)(CLAMP(px,1.f,256.f)*16+.5f) : 0;
}

static const FontFace *font(Gfx *g, FontId f)
{
    if (!g->fonts || g->stage != 5) return NULL;
    return &g->fonts->base[f == FONT_BOLD];
}

float gfx_text_height(Gfx *g, FontId f, float px)
{
    const FontFace *face = font(g,f);
    int size = pixel_size(px);
    if (!face || !size) return 0;
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&face->stb,&ascent,&descent,&gap);
    return ceilf((ascent-descent+MAX(gap,0))*font_scale(face,size/16.f));
}

static void character(TextRun *r, u32 cp)
{
    if (gfx_invisible(cp)) {
        if (cp == '\t') r->pen += r->px*1.25f;
        return;
    }
    const FontFace *face = r->base;
    int index = font_index(face,cp);
    if (!index && cp >= 0x600 && (index = font_index(r->arabic,cp)) != 0) {
        face = r->arabic;
    } else if (!index) {
        const FontFace *other = font_fallback_get(r->g->fonts->fallback,cp);
        if (other) { face = other; index = font_index(face,cp); }
        else index = font_index(face,0xfffd);
    }
    int advance, bearing;
    stbtt_GetGlyphHMetrics(&face->stb,index,&advance,&bearing);
    bool mark = cp >= 0x300 && gfx_mark(cp);
    float width = face->outlines ? advance*font_scale(face,r->px) : r->px;
    if (face == r->base) width += r->tight*r->px;
    if (r->draw && cp != ' ' && cp != 0xa0) {
        float origin = r->x + (mark ? r->anchor : r->pen);
        float at = floorf(origin+.125f);
        int phase = CLAMP((int)((origin-at)*4.f+.5f),0,3);
        if (!face->outlines) phase = 0;
        const Glyph *glyph = gfx_atlas_glyph(r->g,face,index,r->size,phase);
        if (glyph->page >= 0) {
            AtlasPage *p = &r->g->fonts->pages[glyph->page];
            float uv[] = {glyph->x/(float)ATLAS_EDGE,glyph->y/(float)ATLAS_EDGE,
                         (glyph->x+glyph->w)/(float)ATLAS_EDGE,(glyph->y+glyph->h)/(float)ATLAS_EDGE};
            if (mark) at += floorf((r->previous-glyph->w)*.5f)-glyph->dx;
            Rect dst = {at+glyph->dx,r->baseline+glyph->dy,glyph->w,glyph->h};
            Color c = glyph->color ? (0xffffff00 | (r->color&255)) : r->color;
            gfx_quad(r->g,dst,0,0,c,c,glyph->color ? DRAW_IMAGE : DRAW_GLYPH,p->texture,uv,1);
        }
    }
    if (!mark) {
        r->anchor = r->pen;
        r->previous = width;
        r->pen += width;
    }
}

static float text(Gfx *g, FontId f, float px, float x, float y, Color c, Str s, bool draw)
{
    const FontFace *face = font(g,f);
    int size = pixel_size(px);
    if (!face || !size || !s.p || !s.n || !isfinite(x) || !isfinite(y)) return 0;
    TextRun run = {.g=g,.base=face,.arabic=&g->fonts->arabic[f == FONT_BOLD],.tight=f == FONT_BOLD ? -.011f : 0,.px=size/16.f,.x=x,.color=c,.size=size,.draw=draw&&g->drawing};
    if (run.draw) {
        int ascent;
        stbtt_GetFontVMetrics(&face->stb,&ascent,NULL,NULL);
        run.baseline = roundf(y+ascent*font_scale(face,run.px));
    }
    const char *end = s.p+s.n, *p = s.p;
    // Keep the common ASCII path allocation-free and stream directly into the batch.
    while (p < end && (u8)*p < 128) p++;
    if (p == end) {
        for (p = s.p; p < end; p++) character(&run,(u8)*p);
        return run.pen;
    }
    u32 stack[192], *cp = s.n <= COUNT(stack) ? stack : NEW_N(u32,s.n);
    p = s.p;
    size_t n = 0;
    bool layout = false;
    while (p < end) {
        u32 code = utf8_next(&p,end);
        cp[n++] = code;
        layout |= gfx_needs_layout(code);
    }
    if (layout) n = gfx_visual_order(cp,n);
    for (size_t i = 0; i < n; i++) character(&run,cp[i]);
    if (cp != stack) free(cp);
    return run.pen;
}

float gfx_text_width(Gfx *g, FontId f, float px, Str s)
{
    return text(g,f,px,0,0,0,s,false);
}

// Measuring asks for the fonts exactly as drawing does, with letters already joined and in order.
bool gfx_fonts_ready(Gfx *g, Str all, size_t *at)
{
    enum { AT_ONCE = 4000, RUN = 60 };
    const char *p = all.p + MIN(*at, all.n), *end = all.p + all.n;
    for (int n = 0; p < end && n < AT_ONCE && !font_fallback_busy(g->fonts->fallback);) {
        const char *from = NULL, *to = p;
        for (int run = 0; p < end && run < RUN && n < AT_ONCE; n++) {   // ours covers everything below U+0250
            u32 cp = utf8_next(&p, end);
            if (cp >= 0x250) {
                from = from ? from : to;
                run++;
            } else if (from) {
                break;
            }
            to = p;
        }
        if (from)
            gfx_text_width(g, FONT_REGULAR, 16, (Str){from, (size_t)(to - from)});
        *at = (size_t)(p - all.p);
    }
    return p == end && !font_fallback_busy(g->fonts->fallback);
}

float gfx_text(Gfx *g, FontId f, float px, float x, float y, Color c, Str s)
{
    if (!g->mirror) return text(g,f,px,x,y,c,s,true);
    Rect r = gfx_mirrored(g,(Rect){x,y,text(g,f,px,0,0,0,s,false),0});
    g->mirror = false;
    float w = text(g,f,px,r.x,y,c,s,true);
    g->mirror = true;
    return w;
}

bool gfx_text_rtl(Str s)
{
    for (const char *p = s.p, *end = s.n ? s.p+s.n : p; p < end;) {
        int dir = gfx_direction(utf8_next(&p,end));
        if (dir == 1 || dir == -1) return dir < 0;
    }
    return false;
}

static bool space(u32 cp)
{
    return cp == ' ' || cp == '\t' || cp == 0x3000 || (cp >= 0x2000 && cp <= 0x200a);
}

static bool newline(char c) { return c == '\r' || c == '\n'; }

static bool ideograph(u32 cp)
{
    return (cp >= 0x2e80 && cp <= 0x9fff) || (cp >= 0x20000 && cp <= 0x323af);
}

static const char *skip_spaces(const char *p, const char *end)
{
    while (p < end) {
        const char *next = p;
        if (!space(utf8_next(&next,end))) break;
        p = next;
    }
    return p;
}

static const char *word_end(const char *p, const char *end)
{
    while (p < end && !newline(*p)) {
        const char *next = p;
        u32 cp = utf8_next(&next,end);
        if (space(cp)) break;
        p = next;
        if (ideograph(cp) || cp == '-') break;
    }
    return p;
}

static const char *fit(Gfx *g, FontId f, float px, const char *p, const char *end, float width)
{
    float used = 0;
    while (p < end) {
        const char *next = p;
        utf8_next(&next,end);
        while (next < end) {
            const char *mark = next;
            if (!gfx_mark(utf8_next(&mark,end))) break;
            next = mark;
        }
        used += gfx_text_width(g,f,px,(Str){p,(size_t)(next-p)});
        if (used > width) break;
        p = next;
    }
    return p;
}

float gfx_text_box(Gfx *g, FontId f, float px, Rect r, Color c, Str s,
                   int max_lines, float line_gap, bool draw)
{
    if (!s.p || !s.n || !(r.w > 0 && r.h > 0) || max_lines <= 0) return 0;
    float h = gfx_text_height(g,f,px);
    if (!h || r.h < h) return 0;
    float step = MAX(1.f,h+line_gap);
    int lines = 0;
    const char *p = s.p, *end = s.p+s.n;
    while (p < end && lines < max_lines && lines*step+h <= r.h) {
        p = skip_spaces(p,end);
        if (p == end) break;
        const char *start = p, *last = p;
        float width = 0;
        while (p < end && !newline(*p)) {
            const char *word = skip_spaces(p,end);
            if (word == end || newline(*word)) { p = word; break; }
            const char *next = word_end(word,end);
            float extra = gfx_text_width(g,f,px,(Str){p,(size_t)(next-p)});
            if (width+extra > r.w) {
                if (last == start) {
                    last = fit(g,f,px,start,next,r.w);
                    if (last == start) utf8_next(&last,end);
                    p = last;
                }
                break;
            }
            width += extra;
            p = last = next;
        }
        if (p < end && newline(*p)) {
            char first = *p++;
            if (first == '\r' && p < end && *p == '\n') p++;
        }
        bool more = skip_spaces(p,end) < end;
        bool ellipsis = more && (lines+1 == max_lines || (lines+1)*step+h > r.h);
        if (draw) {
            float y = r.y+lines*step;
            if (ellipsis) {
                Str dots = S("…");
                float avail = r.w-gfx_text_width(g,f,px,dots);
                if (avail >= 0) {
                    last = fit(g,f,px,start,last,avail);
                    Buf line = {0};
                    buf_add(&line,start,(size_t)(last-start));
                    buf_add(&line,dots.p,dots.n);
                    gfx_text(g,f,px,r.x,y,c,(Str){line.p,line.n});
                    buf_free(&line);
                }
            } else gfx_text(g,f,px,r.x,y,c,(Str){start,(size_t)(last-start)});
        }
        lines++;
        if (ellipsis) break;
    }
    return lines ? (lines-1)*step+h : 0;
}
