// Stands in for core/net: thumbnails are painted here, caption files are invented.
#include <math.h>
#include <stdlib.h>

#include "../../core/net/http.h"

struct Http { int unused; };

Http *http_new(const char *pem) { (void)pem; return NEW(Http); }
void http_free(Http *h) { free(h); }
const char *http_error_text(HttpError e) { return e ? "failed" : "ok"; }

static void fake_be32(u8 *p, u32 v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (u8)(v >> (24 - 8 * i));
}

static void fake_chunk(Buf *b, const char *kind, const u8 *data, size_t n)
{
    u8 head[4];
    u32 crc = 0xffffffffu;
    fake_be32(head, (u32)n);
    buf_add(b, head, 4);
    size_t from = b->n;
    buf_add(b, kind, 4);
    buf_add(b, data, n);
    for (size_t i = from; i < b->n; i++) {
        crc ^= (u8)b->p[i];
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
    }
    fake_be32(head, ~crc);
    buf_add(b, head, 4);
}

// A PNG with an uncompressed zlib stream. Hills under a low sun, in colours that depend on the number.
static void fake_picture(Buf *out, int n)
{
    enum { W = 320, H = 180, ROW = W * 3 + 1 };
    u8 *raw = xalloc(ROW * H);
    float hue = (float)(n * 137 % 360) / 57.3f, sun = 40 + (float)(n * 53 % 240);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float fx = (float)x, fy = (float)y, light = 0.35f + 0.5f * fy / H;
            float glow = expf(-hypotf(fx - sun, fy - 62) / 34);
            float a = 96 + 22 * sinf(fx * 0.021f + (float)n) + 8 * sinf(fx * 0.07f), b = a + 34 + 14 * sinf(fx * 0.03f + 2);
            if (fy > a) light = 0.32f, glow *= 0.25f;
            if (fy > b) light = 0.16f, glow = 0;
            for (int c = 0; c < 3; c++) {
                float v = light * (0.62f + 0.38f * cosf(hue + 2.1f * (float)c)) + glow * (0.9f - 0.2f * (float)c);
                raw[y * ROW + 1 + x * 3 + c] = (u8)(CLAMP(v, 0.f, 1.f) * 255);
            }
        }
    Buf z = {0};
    buf_add(&z, "\x78\x01", 2);
    u32 s1 = 1, s2 = 0;
    for (size_t at = 0, all = ROW * H; at < all;) {
        size_t part = MIN(all - at, (size_t)65535);
        u8 head[5] = {at + part == all, (u8)part, (u8)(part >> 8), (u8)~part, (u8)(~part >> 8)};
        buf_add(&z, head, 5);
        buf_add(&z, raw + at, part);
        at += part;
    }
    for (int i = 0; i < ROW * H; i++) {
        s1 = (s1 + raw[i]) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    u8 sum[4], head[13] = {0};
    fake_be32(sum, s2 << 16 | s1);
    buf_add(&z, sum, 4);
    fake_be32(head, W);
    fake_be32(head + 4, H);
    head[8] = 8;
    head[9] = 2;
    buf_add(out, "\x89PNG\r\n\x1a\n", 8);
    fake_chunk(out, "IHDR", head, 13);
    fake_chunk(out, "IDAT", (u8 *)z.p, z.n);
    fake_chunk(out, "IEND", head, 0);
    buf_free(&z);
    free(raw);
}

HttpError http_fetch(Http *h, const HttpRequest *rq, HttpResponse *out)
{
    (void)h;
    *out = (HttpResponse){.status = 404, .content_length = -1, .total = -1};
    const char *thumb = strstr(rq->url, "/thumb/");
    if (thumb) {
        fake_picture(&out->body, atoi(thumb + 7));
        out->status = 200;
    } else if (strstr(rq->url, ".vtt")) {
        buf_str(&out->body, "WEBVTT\n\n");
        for (int i = 0; i < 2000; i++)
            buf_fmt(&out->body, "%02d:%02d.000 --> %02d:%02d.800\n<c>Line %d:</c> and here the water\npresses in from both sides.\n\n",
                    i * 3 / 60, i * 3 % 60, (i * 3 + 2) / 60, (i * 3 + 2) % 60, i + 1);
        out->status = 200;
    }
    return HTTP_OK;
}

HttpError http_stream(Http *h, const HttpRequest *rq, HttpResponse *out, bool (*fn)(void *, const u8 *, size_t), void *ctx)
{
    HttpError e = http_fetch(h, rq, out);
    bool all = !out->body.n || fn(ctx, (u8 *)out->body.p, out->body.n);
    buf_free(&out->body);
    return e ? e : all ? HTTP_OK : HTTP_CANCELLED;
}
