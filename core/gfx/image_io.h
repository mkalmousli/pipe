// Worker-only image decoding and disk cache. Callers own returned buffers.
#ifndef GFX_IMAGE_IO_H
#define GFX_IMAGE_IO_H
#include "../base/base.h"
enum { IMAGE_BODY_MAX=16*1024*1024, IMAGE_EDGE_MAX=1536 };
u8 *gfx_decode(const Buf *body, int wanted_w, int wanted_h, int *w, int *h, int max_edge);
void gfx_disk_read(const char *dir, const char *key, Buf *body);
void gfx_disk_write(const char *dir, const char *key, const Buf *body);
bool gfx_disk_trim(const char *dir, size_t incoming);
#endif
