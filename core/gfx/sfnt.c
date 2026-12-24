#include "font.h"

unsigned font_collection(FontSpan bytes)
{
    if (!font_has(bytes,0,12)) return 0;
    if (memcmp(bytes.p,"ttcf",4)) return 1;
    u32 n = font_u32(bytes.p+8);
    return n <= 64 && font_has(bytes,12,(size_t)n*4) ? n : 0;
}

static FontSpan table(FontSpan bytes, size_t at, const char id[4])
{
    unsigned n = font_u16(bytes.p+at+4);
    for (unsigned i = 0; i < n; i++) {
        const u8 *e = bytes.p+at+12+i*16;
        if (!memcmp(e,id,4)) return (FontSpan){bytes.p+font_u32(e+8),font_u32(e+12)};
    }
    return (FontSpan){0};
}

static bool format4(FontSpan map)
{
    if (!font_has(map,0,16) || (font_u16(map.p+6)&1)) return false;
    unsigned n = font_u16(map.p+6)/2;
    if (!n || !font_has(map,16,(size_t)n*8)) return false;
    unsigned previous = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned end = font_u16(map.p+14+2*i);
        unsigned start = font_u16(map.p+16+2*(n+i));
        size_t at = 16+2*(3*n+i);
        unsigned off = font_u16(map.p+at);
        if (start > end || (i && start <= previous) ||
            (off && !font_has(map,at+off,2*(end-start+1)))) return false;
        previous = end;
    }
    return true;
}

static bool format12(FontSpan map)
{
    if (!font_has(map,0,16)) return false;
    u32 n = font_u32(map.p+12), previous = 0;
    if ((map.n-16)/12 < n) return false;
    for (u32 i = 0; i < n; i++) {
        const u8 *p = map.p+16+12*i;
        u32 start = font_u32(p), end = font_u32(p+4), index = font_u32(p+8);
        if (start > end || end > 0x10ffff || (i && start <= previous) ||
            index > 65535 || end-start > 65535-index) return false;
        previous = end;
    }
    return true;
}

static FontSpan cmap(FontSpan t)
{
    FontSpan best = {0};
    if (!font_has(t,0,4)) return best;
    unsigned n = font_u16(t.p+2);
    if (!font_has(t,4,(size_t)n*8)) return best;
    for (unsigned i = 0; i < n; i++) {
        const u8 *entry = t.p+4+i*8;
        unsigned platform = font_u16(entry), encoding = font_u16(entry+2);
        if (platform != 0 && (platform != 3 || (encoding != 1 && encoding != 10))) continue;
        size_t offset = font_u32(entry+4);
        if (!font_has(t,offset,8)) continue;
        const u8 *p = t.p+offset;
        unsigned format = font_u16(p);
        if (format != 4 && format != 12) continue;
        size_t len = format == 4 ? font_u16(p+2) : font_u32(p+4);
        if (!font_has(t,offset,len)) continue;
        FontSpan choice = {p,len};
        if (format == 12 && format12(choice)) return choice;
        if (format == 4 && !best.p && format4(choice)) best = choice;
    }
    return best;
}

bool font_face(FontFace *f, FontSpan bytes, unsigned face)
{
    if (bytes.n > FONT_FILE_LIMIT || face >= font_collection(bytes)) return false;
    size_t at = !memcmp(bytes.p,"ttcf",4) ? font_u32(bytes.p+12+face*4) : 0;
    if (!font_has(bytes,at,12)) return false;
    unsigned n = font_u16(bytes.p+at+4);
    if (!font_has(bytes,at+12,(size_t)n*16)) return false;
    for (unsigned i = 0; i < n; i++) {
        const u8 *p = bytes.p+at+12+i*16;
        if (!font_has(bytes,font_u32(p+8),font_u32(p+12))) return false;
    }
    FontSpan head = table(bytes,at,"head"), hhea = table(bytes,at,"hhea");
    FontSpan hmtx = table(bytes,at,"hmtx"), maxp = table(bytes,at,"maxp");
    FontSpan loca = table(bytes,at,"loca"), glyf = table(bytes,at,"glyf");
    FontSpan cblc = table(bytes,at,"CBLC"), cbdt = table(bytes,at,"CBDT");
    FontSpan cff = glyf.n ? (FontSpan){0} : table(bytes,at,"CFF ");
    if (head.n < 54 || hhea.n < 36 || maxp.n < 6) return false;
    unsigned glyphs = font_u16(maxp.p+4), metrics = font_u16(hhea.p+34);
    int ascent = font_i16(hhea.p+4), descent = font_i16(hhea.p+6);
    unsigned em = font_u16(head.p+18);
    int loc_type = font_i16(head.p+50);
    if (em < 16 || em > 16384 || !metrics || metrics > glyphs || hmtx.n < 4*metrics + 2*(glyphs-metrics) ||
        ascent-descent < 16 || loc_type < 0 || loc_type > 1) return false;
    if (cff.n && !font_cff_ok(cff,glyphs)) return false;
    if (!glyf.n && !cff.n && (!cblc.n || !cbdt.n)) return false;
    if (glyf.n && loca.n < (glyphs+1)*(loc_type ? 4u : 2u)) return false;
    FontSpan map = cmap(table(bytes,at,"cmap"));
    if (!map.p) return false;
    *f = (FontFace){.cmap=map,.glyf=glyf,.loca=loca,.cff=cff,.outlines=glyf.n || cff.n,.cblc=cblc,.cbdt=cbdt,.glyphs=glyphs,.em=em};
    // Supply only validated TrueType tables. This avoids stb's unbounded CFF parser.
    f->stb = (stbtt_fontinfo){
        .data=(u8 *)bytes.p,.fontstart=(int)at,.numGlyphs=glyphs,
        .head=(int)(head.p-bytes.p),.hhea=(int)(hhea.p-bytes.p),.hmtx=(int)(hmtx.p-bytes.p),
        .loca=loca.p ? (int)(loca.p-bytes.p) : 0,.glyf=glyf.p ? (int)(glyf.p-bytes.p) : 0,
        .indexToLocFormat=loc_type,.svg=-1
    };
    return true;
}

static void range(FontSpan map, unsigned i, u32 *first, u32 *last)
{
    if (font_u16(map.p) == 12) {
        *first = font_u32(map.p+16+12*i);
        *last = font_u32(map.p+20+12*i);
    } else {
        unsigned n = font_u16(map.p+6)/2;
        *first = font_u16(map.p+16+2*(n+i));
        *last = font_u16(map.p+14+2*i);
    }
}

static unsigned ranges(FontSpan map)
{
    return font_u16(map.p) == 12 ? font_u32(map.p+12) : font_u16(map.p+6)/2;
}

int font_index(const FontFace *f, u32 cp)
{
    FontSpan m = f->cmap;
    if (!m.p) return 0;
    unsigned n = ranges(m), lo = 0, hi = n;
    while (lo < hi) {
        unsigned at = lo+(hi-lo)/2;
        u32 first,last;
        range(m,at,&first,&last);
        if (cp < first) hi = at;
        else if (cp > last) lo = at+1;
        else {
            unsigned index;
            if (font_u16(m.p) == 12) index = font_u32(m.p+24+12*at)+cp-first;
            else {
                const u8 *p = m.p+16+2*(3*n+at);
                unsigned off = font_u16(p), delta = font_u16(p-2*n);
                index = off ? font_u16(p+off+2*(cp-first)) : cp;
                if (!off || index) index = (index+delta)&65535;
            }
            return index < f->glyphs ? (int)index : 0;
        }
    }
    return 0;
}

void font_coverage(const FontFace *f, u8 map[FONT_COVERAGE])
{
    unsigned n = ranges(f->cmap);
    for (unsigned i = 0; i < n; i++) {
        u32 first,last;
        range(f->cmap,i,&first,&last);
        for (u32 block = first/256; block <= last/256; block++) map[block/8] |= 1u<<(block%8);
    }
}
