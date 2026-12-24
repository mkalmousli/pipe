#include "font.h"
#include <stdlib.h>

static FontSpan bitmap(const FontFace *f, const u8 *strike, unsigned glyph)
{
    FontSpan index = f->cblc, data = f->cbdt;
    size_t base = font_u32(strike), n = font_u32(strike+8);
    if (base > index.n || (index.n-base)/8 < n) return (FontSpan){0};
    for (size_t i = 0; i < n; i++) {
        const u8 *sub = index.p+base+i*8;
        unsigned first = font_u16(sub), last = font_u16(sub+2);
        if (glyph < first || glyph > last) continue;
        size_t rel = font_u32(sub+4);
        if (rel > index.n-base || !font_has(index,base+rel,8)) continue;
        size_t at = base+rel;
        unsigned format = font_u16(index.p+at), image = font_u16(index.p+at+2);
        unsigned step = format == 1 ? 4 : format == 3 ? 2 : 0;
        if (!step || (image != 17 && image != 18)) continue;
        size_t off = at+8+(glyph-first)*step, start = font_u32(index.p+at+4);
        if (!font_has(index,off,2*step) || start > data.n) continue;
        size_t a = step == 4 ? font_u32(index.p+off) : font_u16(index.p+off);
        size_t b = step == 4 ? font_u32(index.p+off+step) : font_u16(index.p+off+step);
        if (a >= b || b > data.n-start) continue;
        size_t metrics = image == 17 ? 5 : 8;
        if (b-a < metrics+4) continue;
        const u8 *p = data.p+start+a;
        u32 length = font_u32(p+metrics);
        if (length <= b-a-metrics-4) return (FontSpan){p,length+metrics+4};
    }
    return (FontSpan){0};
}

FontSpan font_emoji(const FontFace *f, int glyph, int want, int *ppem, int *advance)
{
    FontSpan best = {0};
    if (!font_has(f->cblc,0,8)) return best;
    size_t n = font_u32(f->cblc.p+4);
    if ((f->cblc.n-8)/48 < n || n > 128) return best;
    for (size_t i = 0; i < n; i++) {
        const u8 *strike = f->cblc.p+8+48*i;
        int px = strike[45];
        if (!px || (best.p && abs(px-want) >= abs(*ppem-want)) ||
            glyph < (int)font_u16(strike+40) || glyph > (int)font_u16(strike+42)) continue;
        FontSpan s = bitmap(f,strike,(unsigned)glyph);
        if (!s.p) continue;
        *ppem = px;
        *advance = s.p[4];
        // The small and big metrics share their first five fields.
        if (s.n >= 17 && !memcmp(s.p+9,"\x89PNG\r\n\x1a\n",8)) best = (FontSpan){s.p+9,s.n-9};
        else if (s.n >= 20 && !memcmp(s.p+12,"\x89PNG\r\n\x1a\n",8)) best = (FontSpan){s.p+12,s.n-12};
    }
    return best;
}
