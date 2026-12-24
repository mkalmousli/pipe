// WebP under any name: decoded sizes and colours, and damaged files must fail quietly (run under ASan and UBSan).
#include "../core/gfx/image_io.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

// 48x32, left half red, right half blue.
static const u8 lossy[] = {
    82, 73, 70, 70, 90, 0, 0, 0, 87, 69, 66, 80, 86, 80, 56, 32, 78, 0, 0, 0, 144, 4, 0, 157,
    1, 42, 48, 0, 32, 0, 62, 181, 74, 158, 73, 167, 36, 34, 161, 48, 8, 0, 224, 22, 137, 64, 25, 18,
    177, 191, 192, 63, 16, 52, 192, 126, 42, 254, 0, 0, 127, 81, 212, 134, 0, 0, 254, 234, 99, 134, 130, 237,
    46, 232, 172, 138, 164, 157, 111, 224, 83, 207, 159, 237, 183, 183, 146, 145, 113, 153, 182, 199, 31, 1, 42, 200,
    0, 0,
};
static const u8 lossless[] = {
    82, 73, 70, 70, 42, 0, 0, 0, 87, 69, 66, 80, 86, 80, 56, 76, 29, 0, 0, 0, 47, 47, 192, 7,
    0, 15, 48, 20, 87, 128, 63, 132, 254, 252, 71, 11, 196, 130, 201, 252, 165, 51, 232, 142, 232, 127, 84, 56,
    7, 0,
};

static void check(const u8 *file, size_t n, int want_w, int want_h, int w, int h)
{
    int gw = 0, gh = 0;
    u8 *p = gfx_decode(&(Buf){(char *)(uintptr_t)file, n, n}, want_w, want_h, &gw, &gh, 512);
    assert(p && gw == w && gh == h);
    const u8 *left = p + ((size_t)(h / 2) * w + w / 8) * 4, *right = p + ((size_t)(h / 2) * w + w * 7 / 8) * 4;
    assert(left[0] > 200 && left[2] < 60 && left[3] == 255 && right[0] < 60 && right[2] > 200);
    free(p);
}

static void damage(const u8 *file, size_t n)
{
    u32 r = 12345;
    int decoded = 0;
    for (int round = 0; round < 20000; round++) {
        size_t len = round < (int)n ? (size_t)round : n;   // first every truncation, then flipped bytes
        u8 *copy = xalloc(len + 1);                        // exact size, so ASan sees one byte too many
        copy = xrealloc(copy, len ? len : 1);
        memcpy(copy, file, len);
        for (int k = 0; round >= (int)n && k < 1 + round % 4; k++) {
            r = r * 1664525u + 1013904223u;
            copy[(r >> 8) % len] = (u8)(r >> 24);
        }
        int w, h;
        u8 *p = gfx_decode(&(Buf){(char *)copy, len, len}, round % 3 * 20, round % 3 * 14, &w, &h, 512);
        if (p) {
            assert(w > 0 && h > 0 && w <= 512 && h <= 512);
            decoded++;
        }
        free(p);
        free(copy);
    }
    printf("%d of 20000 damaged files still gave a picture\n", decoded);
}

int main(void)
{
    check(lossy, sizeof lossy, 48, 32, 48, 32);
    check(lossless, sizeof lossless, 48, 32, 48, 32);
    check(lossy, sizeof lossy, 24, 16, 24, 16);
    check(lossless, sizeof lossless, 12, 8, 12, 8);
    damage(lossy, sizeof lossy);
    damage(lossless, sizeof lossless);
    return 0;
}
