// Validated TrueType and CFF faces, cmap lookup and worker-owned system font fallback.
#ifndef GFX_FONT_H
#define GFX_FONT_H
#include "draw.h"
#ifndef _WIN32
#pragma GCC visibility push(hidden)
#endif
#include "../../third_party/stb/stb_truetype.h"
#ifndef _WIN32
#pragma GCC visibility pop
#endif

enum { FONT_FILE_LIMIT=32*1024*1024, FONT_COVERAGE=544 };
typedef struct FontSpan { const u8 *p; size_t n; } FontSpan;
typedef struct FontFace {
    stbtt_fontinfo stb;
    FontSpan cmap, glyf, loca, cff, cblc, cbdt;
    bool outlines;        // of either kind; without them only coloured pictures
    u16 glyphs, em;
    u8 *checked;
} FontFace;
typedef struct FontFallback FontFallback;

static inline unsigned font_u16(const u8 *p) { return (unsigned)p[0]*256+p[1]; }
static inline u32 font_u32(const u8 *p) { return (u32)font_u16(p)*65536+font_u16(p+2); }
static inline int font_i16(const u8 *p) { return (int16_t)font_u16(p); }
static inline bool font_has(FontSpan s, size_t off, size_t n) { return off <= s.n && n <= s.n-off; }

unsigned font_collection(FontSpan bytes);
bool font_face(FontFace *f, FontSpan bytes, unsigned face);
int font_index(const FontFace *f, u32 cp);
void font_coverage(const FontFace *f, u8 map[FONT_COVERAGE]);
void font_check_outlines(FontFace *f);
bool font_glyph_ok(const FontFace *f, int glyph);
FontSpan font_emoji(const FontFace *f, int glyph, int want, int *ppem, int *advance);

// font_cff.c
typedef struct CffShape { stbtt_vertex *v; int n, cap; } CffShape;   // v is freed by the caller
bool font_cff_ok(FontSpan cff, unsigned glyphs);
bool font_cff_shape(FontSpan cff, int glyph, CffShape *out);         // false: damaged, nothing to free
// Draws a glyph of either kind. The first call gives the box in pixels, the second fills w x h bytes of coverage.
// Sizes are those of the bundled Inter: line height in pixels. Other fonts are matched by their em, since their line
// heights differ widely and would make Arabic tiny.
float font_scale(const FontFace *f, float px);
bool font_box(const FontFace *f, int glyph, float scale, float shift, int box[4]);
void font_draw(const FontFace *f, int glyph, float scale, float shift, const int box[4], u8 *out, int stride);

FontFallback *font_fallback_new(PipeHost *host);
const FontFace *font_fallback_get(FontFallback *b, u32 cp);
bool font_fallback_busy(FontFallback *b);        // still looking for a font for something that was asked for
void font_fallback_shutdown(FontFallback *b);
bool font_fallback_stopped(const FontFallback *b);
void font_fallback_free(FontFallback *b);
#endif
