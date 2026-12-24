// Glyph atlas and font ownership. Atlas pages are GL-thread-only.
#ifndef GFX_ATLAS_H
#define GFX_ATLAS_H
#include "font.h"

enum { ATLAS_EDGE=512, ATLAS_PAGES=6, GLYPH_SETS=8192, GLYPH_WAYS=4 };
typedef struct AtlasPage {
    GLuint texture;
    u64 generation, used;
    int x,y,row;
    bool color;
} AtlasPage;
typedef struct Glyph {
    const FontFace *face;
    u64 generation;
    int index, size, phase, page;
    int x,y,w,h,dx,dy;
    bool color;
} Glyph;

struct GfxFonts {
    FontFace base[2], arabic[2];   // regular and bold
    FontFallback *fallback;
    AtlasPage pages[ATLAS_PAGES];
    Glyph glyphs[GLYPH_SETS][GLYPH_WAYS];
    u64 clock;
};

const Glyph *gfx_atlas_glyph(Gfx *g, const FontFace *face, int index, int size, int phase);
#endif
