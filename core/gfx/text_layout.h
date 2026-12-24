// Basic visual ordering and joining. The caller owns the codepoint array.
#ifndef GFX_TEXT_LAYOUT_H
#define GFX_TEXT_LAYOUT_H
#include "../base/base.h"
bool gfx_mark(u32 cp);
bool gfx_invisible(u32 cp);
int gfx_direction(u32 cp);          // 1 left to right, -1 right to left, 2 a digit, 0 neither
bool gfx_needs_layout(u32 cp);
size_t gfx_visual_order(u32 *cp, size_t n);
#endif
