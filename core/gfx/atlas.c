#include "atlas.h"
#include "image_io.h"
#include <stdlib.h>

extern const u8 asset_inter_regular[], asset_inter_semibold[];
extern const u8 asset_arabic_regular[], asset_arabic_semibold[];
extern const u32 asset_arabic_regular_len, asset_arabic_semibold_len;
extern const u32 asset_inter_regular_len, asset_inter_semibold_len;

bool gfx_fonts_init(Gfx *g)
{
    GfxFonts *b = NEW(GfxFonts);
    g->fonts = b;
    if (!font_face(&b->base[0],(FontSpan){asset_inter_regular,asset_inter_regular_len},0) ||
        !font_face(&b->base[1],(FontSpan){asset_inter_semibold,asset_inter_semibold_len},0) ||
        !font_face(&b->arabic[0],(FontSpan){asset_arabic_regular,asset_arabic_regular_len},0) ||
        !font_face(&b->arabic[1],(FontSpan){asset_arabic_semibold,asset_arabic_semibold_len},0)) return false;
    b->fallback = font_fallback_new(g->host);
    return true;
}

void gfx_fonts_shutdown(Gfx *g)
{
    if (g->fonts) font_fallback_shutdown(g->fonts->fallback);
}

bool gfx_fonts_stopped(const Gfx *g)
{
    return !g->fonts || font_fallback_stopped(g->fonts->fallback);
}

void gfx_fonts_free(Gfx *g, bool gl)
{
    GfxFonts *b = g->fonts;
    if (!b) return;
    font_fallback_free(b->fallback);
    if (gl)
        for (int i = 0; i < ATLAS_PAGES; i++)
            if (b->pages[i].texture) g->gl.DeleteTextures(1,&b->pages[i].texture);
    free(b);
}

static bool placement(const AtlasPage *p, int w, int h, int *x, int *y)
{
    *x = p->x;
    *y = p->y;
    if (*x+w > ATLAS_EDGE) {
        *x = 0;
        *y += p->row;
    }
    return *y+h <= ATLAS_EDGE;
}

static bool store(Gfx *g, Glyph *glyph, u8 *pixels)
{
    GfxFonts *b = g->fonts;
    int w = glyph->w+2, h = glyph->h+2, x = 0, y = 0, page = -1;
    int victim = 0;
    if (w > ATLAS_EDGE || h > ATLAS_EDGE) return false;
    for (int i = 0; i < ATLAS_PAGES; i++) {
        AtlasPage *p = &b->pages[i];
        if (p->texture && p->color == glyph->color && placement(p,w,h,&x,&y)) {
            page = i;
            break;
        }
        if (p->used < b->pages[victim].used) victim = i;
    }
    GLenum format = glyph->color ? GL_RGBA : GL_ALPHA;
    if (page < 0) {
        page = victim;
        AtlasPage *p = &b->pages[page];
        gfx_texture_drop(g,p->texture);
        *p = (AtlasPage){.generation=p->generation+1,.color=glyph->color};
        p->texture = gfx_texture(g,format,ATLAS_EDGE,ATLAS_EDGE,NULL);
        if (!p->texture) return false;
        x = y = 0;
    }
    AtlasPage *p = &b->pages[page];
    if (!gfx_texture_write(g,p->texture,format,x,y,w,h,pixels)) return false;
    if (y != p->y) p->row = 0;
    p->x = x+w;
    p->y = y;
    p->row = MAX(p->row,h);
    p->used = ++b->clock;
    glyph->x = x+1;
    glyph->y = y+1;
    glyph->page = page;
    glyph->generation = p->generation;
    return true;
}

static u8 *raster(Glyph *glyph)
{
    const FontFace *face = glyph->face;
    float px = glyph->size/16.f;
    if (!face->outlines) {
        int ppem = 0, adv = 0, w,h;
        FontSpan png = font_emoji(face,glyph->index,(int)px,&ppem,&adv);
        if (!png.p) return NULL;
        Buf buf = {.p=(char *)png.p,.n=png.n};
        int size = MAX((int)px,1);
        u8 *raw = gfx_decode(&buf,size,size,&w,&h,ATLAS_EDGE-2);
        if (!raw) return NULL;
        u8 *pixels = NEW_N(u8,(size_t)(w+2)*(h+2)*4);
        for (int y = -1; y <= h; y++) {
            for (int x = -1; x <= w; x++) {
                const u8 *src = raw+((size_t)CLAMP(y,0,h-1)*w+CLAMP(x,0,w-1))*4;
                u8 *dst = pixels+((size_t)(y+1)*(w+2)+x+1)*4;
                memcpy(dst,src,4);
                if (y < 0 || y == h || x < 0 || x == w) dst[3] = 0;
            }
        }
        free(raw);
        glyph->w = w;
        glyph->h = h;
        glyph->dy = -(int)(px*.83f);
        glyph->color = true;
        return pixels;
    }
    float scale = font_scale(face,px);
    float phase = glyph->phase*.25f;
    int box[4];
    if (!font_box(face,glyph->index,scale,phase,box)) return NULL;
    int w = box[2]-box[0], h = box[3]-box[1];
    if (w <= 0 || h <= 0 || w > ATLAS_EDGE-2 || h > ATLAS_EDGE-2) return NULL;
    glyph->w = w;
    glyph->h = h;
    glyph->dx = box[0];
    glyph->dy = box[1];
    u8 *pixels = NEW_N(u8,(size_t)(w+2)*(h+2));
    font_draw(face,glyph->index,scale,phase,box,pixels+w+3,w+2);
    return pixels;
}

const Glyph *gfx_atlas_glyph(Gfx *g, const FontFace *face, int index, int size, int phase)
{
    GfxFonts *b = g->fonts;
    uintptr_t hash = ((uintptr_t)face>>4) + (unsigned)index*UINT32_C(374761393) +
                     (unsigned)size*UINT32_C(668265263) + (unsigned)phase*UINT32_C(3266489917);
    hash ^= hash >> 13;
    Glyph *set = b->glyphs[hash&(GLYPH_SETS-1)];
    Glyph *slot = &set[(hash>>16)&(GLYPH_WAYS-1)];
    for (int i = 0; i < GLYPH_WAYS; i++) {
        Glyph *s = &set[i];
        if (!s->face || (s->page >= 0 && b->pages[s->page].generation != s->generation)) {
            slot = s;
            continue;
        }
        if (s->face == face && s->index == index && s->size == size && s->phase == phase) {
            if (s->page >= 0) b->pages[s->page].used = ++b->clock;
            return s;
        }
    }
    *slot = (Glyph){.face=face,.index=index,.size=size,.phase=phase,.page=-1};
    u8 *pixels = raster(slot);
    if (pixels) {
        if (!store(g,slot,pixels)) slot->face = NULL;
        free(pixels);
    }
    return slot;
}
