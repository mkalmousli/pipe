#include "font.h"
#include <math.h>
#include <stdlib.h>

#define STBTT_malloc(n,u) ((void)(u),xalloc(n))
#define STBTT_free(p,u) ((void)(u),free(p))
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../third_party/stb/stb_truetype.h"

static size_t glyph_offset(const FontFace *f, unsigned g)
{
    return f->stb.indexToLocFormat ? font_u32(f->loca.p+4*g) : 2*font_u16(f->loca.p+2*g);
}

typedef struct Outline {
    unsigned cost, depth;
    int x, y;
} Outline;

enum { OUTLINE_VISITING=65535, OUTLINE_INVALID=65534, OUTLINE_LIMIT=16000 };

static unsigned flag_run(FontSpan s, size_t *at, unsigned *flags)
{
    if (!font_has(s,*at,1)) return 0;
    *flags = s.p[(*at)++];
    if (!(*flags&8)) return 1;
    return font_has(s,*at,1) ? 1u+s.p[(*at)++] : 0;
}

static unsigned coord_bytes(unsigned flags, unsigned axis)
{
    return flags&(2u<<axis) ? 1 : flags&(16u<<axis) ? 0 : 2;
}

static Outline simple(FontSpan s, unsigned contours)
{
    size_t pos = 10+2*contours;
    if (!font_has(s,pos,2)) return (Outline){0};
    unsigned total = 0;
    for (unsigned i = 0; i < contours; i++) {
        unsigned next = font_u16(s.p+10+2*i)+1;
        if (next <= total) return (Outline){0};
        total = next;
    }
    if (total > 8192) return (Outline){0};
    pos += 2+font_u16(s.p+pos);
    size_t start = pos, coords = 0;
    for (unsigned left = total; left;) {
        unsigned flags, repeat = flag_run(s,&pos,&flags);
        if (!repeat || repeat > left) return (Outline){0};
        left -= repeat;
        coords += repeat*(coord_bytes(flags,0)+coord_bytes(flags,1));
    }
    if (!font_has(s,pos,coords)) return (Outline){0};
    int bound[2] = {0,0};
    for (unsigned axis = 0; axis < 2; axis++) {
        size_t at = start;
        int value = 0;
        for (unsigned left = total; left;) {
            unsigned flags, repeat = flag_run(s,&at,&flags);
            left -= repeat;
            unsigned bytes = coord_bytes(flags,axis);
            for (unsigned i = 0; i < repeat; i++) {
                if (bytes == 1) value += flags&(16u<<axis) ? s.p[pos] : -(int)s.p[pos];
                if (bytes == 2) value += font_i16(s.p+pos);
                pos += bytes;
                if (value < -32767 || value > 32767) return (Outline){0};
                bound[axis] = MAX(bound[axis],abs(value));
            }
        }
    }
    return (Outline){total+2*contours+1,1,bound[0],bound[1]};
}

static Outline outline(const FontFace *f, unsigned glyph, unsigned depth, Outline *memo);

static Outline compound(const FontFace *f, FontSpan s, unsigned depth, Outline *memo)
{
    size_t at = 10;
    unsigned flags = 32, components = 0;
    Outline result = {.cost=1,.depth=1};
    while (flags&32) {
        if (!font_has(s,at,4) || ++components > 128) return (Outline){0};
        flags = font_u16(s.p+at);
        unsigned child = font_u16(s.p+at+2);
        unsigned scale = flags&8 ? 2 : flags&64 ? 4 : flags&128 ? 8 : 0;
        unsigned args = flags&1 ? 4 : 2;
        size_t record = 4+args+scale;
        if (!(flags&2) || !font_has(s,at,record)) return (Outline){0};
        Outline o = outline(f,child,depth+1,memo);
        if (!o.cost || result.cost+o.cost > OUTLINE_LIMIT || o.depth >= 16) return (Outline){0};
        const u8 *p = s.p+at+4;
        int dx = args == 4 ? font_i16(p) : (int8_t)p[0];
        int dy = args == 4 ? font_i16(p+2) : (int8_t)p[1];
        p += args;
        int a=16384,b=0,c=0,d=16384;
        if (scale == 2) a = d = font_i16(p);
        if (scale == 4) { a = font_i16(p); d = font_i16(p+2); }
        if (scale == 8) { a = font_i16(p); b = font_i16(p+2); c = font_i16(p+4); d = font_i16(p+6); }
        // Bound both endpoint and control-point casts in stb's compound transform.
        i64 x = (i64)abs(a)*o.x + (i64)abs(c)*o.y;
        i64 y = (i64)abs(b)*o.x + (i64)abs(d)*o.y;
        int offset_multiplier = (flags&0x800) && !(flags&0x1000) ? 3 : 1;
        x = (x+16383)/16384+offset_multiplier*abs(dx);
        y = (y+16383)/16384+offset_multiplier*abs(dy);
        if (x > 32767 || y > 32767) return (Outline){0};
        result.x = MAX(result.x,(int)x);
        result.y = MAX(result.y,(int)y);
        result.cost += o.cost;
        result.depth = MAX(result.depth,o.depth+1);
        at += record;
    }
    return result;
}

static Outline outline(const FontFace *f, unsigned glyph, unsigned depth, Outline *memo)
{
    if (glyph >= f->glyphs || depth >= 16) return (Outline){0};
    if (memo[glyph].cost)
        return memo[glyph].cost >= OUTLINE_INVALID ? (Outline){0} : memo[glyph];
    size_t start = glyph_offset(f,glyph), end = glyph_offset(f,glyph+1);
    memo[glyph].cost = OUTLINE_VISITING;
    Outline result = {0};
    if (start <= end && end <= f->glyf.n) {
        FontSpan s = {f->glyf.p+start,end-start};
        if (!s.n) result = (Outline){.cost=1,.depth=1};
        else if (s.n >= 10) {
            int contours = font_i16(s.p);
            if (!contours) result = (Outline){.cost=1,.depth=1};
            else if (contours > 0) result = simple(s,(unsigned)contours);
            else result = compound(f,s,depth,memo);
        }
    }
    if (result.cost > OUTLINE_LIMIT) result = (Outline){0};
    memo[glyph] = result.cost ? result : (Outline){.cost=OUTLINE_INVALID};
    return result;
}

void font_check_outlines(FontFace *f)
{
    if (!f->glyf.n) return;
    Outline *memo = NEW_N(Outline,f->glyphs);
    f->checked = NEW_N(u8,f->glyphs);
    for (unsigned i = 0; i < f->glyphs; i++) f->checked[i] = outline(f,i,0,memo).cost != 0;
    free(memo);
}

bool font_glyph_ok(const FontFace *f, int glyph)
{
    return glyph >= 0 && glyph < f->glyphs && (!f->checked || f->checked[glyph]);
}

float font_scale(const FontFace *f, float px)
{
    return px*(2048.f/(1984+494))/f->em;
}

bool font_box(const FontFace *f, int glyph, float scale, float shift, int box[4])
{
    if (!font_glyph_ok(f,glyph)) return false;
    if (!f->cff.n) {
        stbtt_GetGlyphBitmapBoxSubpixel(&f->stb,glyph,scale,scale,shift,0,&box[0],&box[1],&box[2],&box[3]);
        return true;
    }
    CffShape s;
    if (!font_cff_shape(f->cff,glyph,&s)) return false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (int i = 0; i < s.n; i++) {   // a curve stays inside its control points
        const stbtt_vertex *v = &s.v[i];
        bool cubic = v->type == STBTT_vcubic;
        int xs[] = {v->x,cubic ? v->cx : v->x,cubic ? v->cx1 : v->x}, ys[] = {v->y,cubic ? v->cy : v->y,cubic ? v->cy1 : v->y};
        for (int k = 0; k < 3; k++) {
            bool first = !i && !k;
            x0 = first ? xs[k] : MIN(x0,xs[k]);
            x1 = first ? xs[k] : MAX(x1,xs[k]);
            y0 = first ? ys[k] : MIN(y0,ys[k]);
            y1 = first ? ys[k] : MAX(y1,ys[k]);
        }
    }
    free(s.v);
    box[0] = (int)floorf(x0*scale+shift);
    box[1] = (int)floorf(-y1*scale);
    box[2] = (int)ceilf(x1*scale+shift);
    box[3] = (int)ceilf(-y0*scale);
    return true;
}

void font_draw(const FontFace *f, int glyph, float scale, float shift, const int box[4], u8 *out, int stride)
{
    int w = box[2]-box[0], h = box[3]-box[1];
    if (!f->cff.n) {
        stbtt_MakeGlyphBitmapSubpixel(&f->stb,out,w,h,stride,scale,scale,shift,0,glyph);
        return;
    }
    CffShape s;
    if (!font_cff_shape(f->cff,glyph,&s)) return;
    stbtt__bitmap map = {.w=w,.h=h,.stride=stride,.pixels=out};
    if (s.n) stbtt_Rasterize(&map,0.35f,s.v,s.n,scale,scale,shift,0,box[0],box[1],1,NULL);
    free(s.v);
}
