#include "image_io.h"
#include <webp/decode.h>
#include <stdlib.h>

#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
// The private decoder never calls stb configuration setters.
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 4096
static void *decode_alloc(size_t n) { return n <= 64u*1024*1024 ? xalloc(n) : NULL; }
static void *decode_realloc(void *p, size_t n) { return n <= 64u*1024*1024 ? xrealloc(p,n) : NULL; }
#define STBI_MALLOC(n) decode_alloc(n)
#define STBI_REALLOC(p,n) decode_realloc(p,n)
#define STBI_FREE(p) free(p)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-but-set-variable"
#include "../../third_party/stb/stb_image.h"
#pragma clang diagnostic pop

static u8 *resize(const u8 *src, int sw, int sh, int w, int h)
{
    u8 *dst = NEW_N(u8,(size_t)w*h*4);
    for (int y = 0; y < h; y++) {
        int y1 = y*sh/h, y2 = (y+1)*sh/h;
        for (int x = 0; x < w; x++) {
            int x1 = x*sw/w, x2 = (x+1)*sw/w;
            u64 sum[3] = {0};
            unsigned alpha = 0;
            for (int sy = y1; sy < y2; sy++) {
                const u8 *p = src + ((size_t)sy*sw+x1)*4;
                for (int sx = x1; sx < x2; sx++, p += 4) {
                    alpha += p[3];
                    for (int i = 0; i < 3; i++) sum[i] += (unsigned)p[i]*p[3];
                }
            }
            u8 *p = dst + ((size_t)y*w+x)*4;
            if (alpha)
                for (int i = 0; i < 3; i++) p[i] = (u8)((sum[i]+alpha/2)/alpha);
            unsigned n = (unsigned)((x2-x1)*(y2-y1));
            p[3] = (u8)((alpha+n/2)/n);
        }
    }
    return dst;
}

// The size to keep: covers the wanted area, within max_edge, never enlarged.
static void target_size(int sw, int sh, int wanted_w, int wanted_h, int max_edge, int *w, int *h)
{
    if (wanted_w <= 0 || wanted_h <= 0) max_edge = MIN(max_edge,512);
    float scale = MIN(1.f,(float)max_edge/MAX(sw,sh));
    if (wanted_w > 0 && wanted_h > 0) {
        float target = MAX((float)wanted_w/sw,(float)wanted_h/sh);
        scale = MIN(scale,target);
    }
    *w = MAX(1,(int)(sw*scale+.5f));
    *h = MAX(1,(int)(sh*scale+.5f));
}

static bool size_ok(int w, int h)
{
    return w > 0 && h > 0 && w <= STBI_MAX_DIMENSIONS && h <= STBI_MAX_DIMENSIONS && (size_t)w*h <= 12*1024*1024;
}

// Servers send WebP under .jpg addresses too, so the content decides, not the name.
static bool is_webp(const Buf *b)
{
    return b->n >= 16 && !memcmp(b->p,"RIFF",4) && !memcmp(b->p+8,"WEBP",4);
}

static u8 *decode_webp(const Buf *body, int wanted_w, int wanted_h, int *w, int *h, int max_edge)
{
    WebPDecoderConfig c;
    const u8 *data = (const u8 *)body->p;
    if (!WebPInitDecoderConfig(&c) || WebPGetFeatures(data,body->n,&c.input) != VP8_STATUS_OK ||
        c.input.has_animation || !size_ok(c.input.width,c.input.height)) return NULL;
    target_size(c.input.width,c.input.height,wanted_w,wanted_h,max_edge,w,h);
    c.options.use_scaling = *w != c.input.width || *h != c.input.height;
    c.options.scaled_width = *w;
    c.options.scaled_height = *h;
    size_t size = (size_t)*w * *h * 4;
    u8 *pixels = xalloc(size);
    c.output.colorspace = MODE_RGBA;
    c.output.is_external_memory = 1;
    c.output.u.RGBA.rgba = pixels;
    c.output.u.RGBA.stride = *w * 4;
    c.output.u.RGBA.size = size;
    bool ok = WebPDecode(data,body->n,&c) == VP8_STATUS_OK;
    WebPFreeDecBuffer(&c.output);
    if (ok) return pixels;
    free(pixels);
    return NULL;
}

u8 *gfx_decode(const Buf *body, int wanted_w, int wanted_h, int *w, int *h, int max_edge)
{
    if (is_webp(body) && body->n <= IMAGE_BODY_MAX) return decode_webp(body,wanted_w,wanted_h,w,h,max_edge);
    int sw, sh, components;
    if (!body->n || body->n > IMAGE_BODY_MAX ||
        !stbi_info_from_memory((const u8 *)body->p,(int)body->n,&sw,&sh,&components) ||
        !size_ok(sw,sh)) return NULL;
    u8 *p = stbi_load_from_memory((const u8 *)body->p,(int)body->n,&sw,&sh,&components,4);
    if (!p) return NULL;
    target_size(sw,sh,wanted_w,wanted_h,max_edge,w,h);
    if (*w == sw && *h == sh) return p;
    u8 *smaller = resize(p,sw,sh,*w,*h);
    free(p);
    return smaller;
}
