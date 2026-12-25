// 2D drawing on OpenGL ES 2 / OpenGL 2.1: batched rounded rectangles, text, pictures, video. Main thread.
#ifndef PIPE_GFX_H
#define PIPE_GFX_H
#include "../../abi/pipe_abi.h"
#include "../base/base.h"

typedef struct Rect { float x, y, w, h; } Rect;   // physical pixels
typedef u32 Color;                                // 0xRRGGBBAA, not premultiplied
typedef enum { FONT_REGULAR, FONT_BOLD } FontId;
typedef struct Gfx Gfx;

Gfx *gfx_new(PipeHost *host);                     // no GL calls yet
int gfx_prepare(Gfx *g, u64 budget_ns);           // compiles shaders, loads fonts: 1 done, 0 more, -1 failed
void gfx_free(Gfx *g);                            // needs GL
// Sets every piece of GL state it depends on: another core may have drawn the frame before.
void gfx_begin(Gfx *g, int width, int height, Color clear);
void gfx_end(Gfx *g);
void gfx_clip(Gfx *g, Rect r);                    // nests, intersects
void gfx_unclip(Gfx *g);
// Everything drawn or clipped from now on is scaled, then moved. gfx_begin resets it to 1, 0, 0.
void gfx_transform(Gfx *g, float scale, float dx, float dy);
// For languages written from right to left: x counts from the right edge. Text and pictures stay readable, lines and
// triangles are flipped. gfx_begin turns it off. Returns what it was.
bool gfx_mirror(Gfx *g, bool on);
Rect gfx_mirrored(const Gfx *g, Rect r);          // the same place, for drawing with the other setting
void gfx_alpha(Gfx *g, float a);                  // multiplies everything until changed; 1 at begin

void gfx_rect(Gfx *g, Rect r, float radius, Color c);
void gfx_border(Gfx *g, Rect r, float radius, float width, Color c);
void gfx_gradient(Gfx *g, Rect r, float radius, Color top, Color bottom);
void gfx_shadow(Gfx *g, Rect r, float radius, float blur, Color c);
void gfx_line(Gfx *g, float x0, float y0, float x1, float y1, float width, Color c);
// Part of a ring with round ends. Angles in turns, clockwise from the top; the colour runs from `tail` to `head`.
void gfx_arc(Gfx *g, float cx, float cy, float radius, float width, float from, float to, Color tail, Color head);
void gfx_triangle(Gfx *g, const float xy[6], Color c);
void gfx_video(Gfx *g, Rect r, float radius, const PipeTexture *t);

// Text is UTF-8. Falls back to system fonts per character, so any script and emoji show something.
float gfx_text_width(Gfx *g, FontId f, float px, Str s);
float gfx_text_height(Gfx *g, FontId f, float px);
float gfx_text(Gfx *g, FontId f, float px, float x, float y, Color c, Str s);   // y: top of the line; returns the width
bool gfx_text_rtl(Str s);                         // its first letter is Arabic or Hebrew
// Wraps at words, at most max_lines, the last one ends in an ellipsis. Returns the height. draw=false measures.
float gfx_text_box(Gfx *g, FontId f, float px, Rect r, Color c, Str s, int max_lines, float line_gap, bool draw);

// Pictures are looked up by URL. Reading, downloading and decoding happen on other threads; upload is
// budgeted per frame. Memory use is bounded, least recently drawn go first. PNG, JPEG, WebP.
typedef struct Http Http;
void gfx_images_start(Gfx *g, Http *http);
// back is seen until the picture has faded in, and is not drawn afterwards. false: the picture is not there yet.
bool gfx_image(Gfx *g, Rect r, float radius, Str url, bool cover, Color back);
bool gfx_fonts_ready(Gfx *g, Str text, size_t *at);   // for prepare(): finds fonts for all of text; *at is its progress, first 0
bool gfx_images_ready(Gfx *g, const Str *urls, int n);              // for prepare(): starts loading them too
char *gfx_image_path(const Gfx *g, Str url, Arena *a);                 // where the file is kept once it was loaded, NULL: nowhere
void gfx_images_shutdown(Gfx *g);
bool gfx_images_stopped(const Gfx *g);
bool gfx_animating(const Gfx *g);                 // a picture is fading in or an upload is waiting
#endif
