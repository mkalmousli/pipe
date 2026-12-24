// The CFF reader against stb_truetype, which is correct for intact fonts, and against damaged ones, where it has to
// fail quietly (run under ASan and UBSan). Uses the CFF fonts of this system.
#include "../core/gfx/font.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static const char *const files[] = {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc"};

static u64 seed = 88172645463325252u;
static u32 dice(u32 n)
{
    seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
    return (u32)(seed % n);
}

static bool same(const stbtt_vertex *a, const stbtt_vertex *b)
{
    bool cubic = a->type == STBTT_vcubic;
    return a->type == b->type && a->x == b->x && a->y == b->y &&
           (a->type == STBTT_vmove || a->type == STBTT_vline || (cubic && a->cx == b->cx && a->cy == b->cy && a->cx1 == b->cx1 && a->cy1 == b->cy1));
}

static void compare(const FontFace *f, FontSpan bytes, int offset)
{
    stbtt_fontinfo stb;
    assert(stbtt_InitFont(&stb, bytes.p, offset));
    int checked = 0, step = MAX(f->glyphs / 6000, 1);
    for (int g = 0; g < f->glyphs; g += step, checked++) {
        CffShape s;
        stbtt_vertex *v = NULL;
        bool ok = font_cff_shape(f->cff, g, &s);
        int n = stbtt_GetGlyphShape(&stb, g, &v);
        if (!ok || s.n != n)
            fprintf(stderr, "glyph %d: ok %d, %d points, stb has %d\n", g, ok, s.n, n);
        assert(ok && s.n == n);
        for (int i = 0; i < n; i++) assert(same(&s.v[i], &v[i]));
        free(s.v);
        free(v);
    }
    printf("%d glyphs are the same\n", checked);
}

// A copy of the table with a few bytes changed or its end cut off, mostly where the structure is.
static void damage(const FontFace *f)
{
    struct timespec from, now;
    clock_gettime(CLOCK_MONOTONIC, &from);
    int fine = 0, bad = 0;
    do {
        size_t n = dice(4) ? f->cff.n : 1 + dice((u32)f->cff.n);
        u8 *copy = xalloc(n);   // exactly as long, so that one byte too far is noticed
        memcpy(copy, f->cff.p, n);
        FontSpan cff = {copy, n};
        for (int round = 0; round < 40; round++) {
            size_t at = dice(3) ? dice(MIN((u32)n, 4000)) : dice((u32)n);
            u8 was = copy[at];
            copy[at] = (u8)dice(256);
            for (int i = 0; i < 6; i++) {
                CffShape s;
                bool ok = font_cff_ok(cff, f->glyphs) && font_cff_shape(cff, (int)dice(f->glyphs + 2u), &s);
                ok ? fine++ : bad++;
                if (ok) free(s.v);
            }
            if (dice(2)) copy[at] = was;
        }
        free(copy);
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while (now.tv_sec - from.tv_sec < 4);
    printf("damaged: %d still drawn, %d refused\n", fine, bad);
    assert(fine && bad);
}

int main(void)
{
    int fonts = 0;
    for (int i = 0; i < COUNT(files); i++) {
        Buf file = {0};
        if (access(files[i], R_OK) || !file_read(files[i], FONT_FILE_LIMIT, &file)) continue;
        FontSpan bytes = {(const u8 *)file.p, file.n};
        FontFace f;
        assert(font_face(&f, bytes, 0) && f.cff.n && f.outlines && font_index(&f, 0x6771));
        compare(&f, bytes, stbtt_GetFontOffsetForIndex(bytes.p, 0));
        damage(&f);
        buf_free(&file);
        fonts++;
    }
    puts(fonts ? "ok" : "no CFF font on this system, nothing tested");
    return 0;
}
