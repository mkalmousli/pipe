#include "captions.h"

#include <stdlib.h>

enum { MAX_CUES = 60000, CUE_TEXT_MAX = 1000 };

static Str line_of(Str *rest)
{
    Str line = str_cut(rest, '\n');
    if (line.n && line.p[line.n - 1] == '\r')
        line.n--;
    return line;
}

static bool digits(Str *s, int *out, int *count)
{
    int value = 0, n = 0;
    while (s->n && *s->p >= '0' && *s->p <= '9') {
        if (n == 7)
            return false;
        value = value * 10 + (*s->p - '0');
        s->p++;
        s->n--;
        n++;
    }
    *out = value;
    *count = n;
    return n > 0;
}

static bool take(Str *s, char c)
{
    if (!s->n || *s->p != c)
        return false;
    s->p++;
    s->n--;
    return true;
}

// [hh:]mm:ss.mmm, also with a comma as in SubRip.
static bool timestamp(Str *s, i64 *us)
{
    int part[3] = {0}, n = 0, len = 0;
    do {
        if (n == 3 || !digits(s, &part[n++], &len))
            return false;
    } while (take(s, ':'));
    if (n < 2)
        return false;
    i64 seconds = n == 3 ? part[0] * (i64)3600 + part[1] * 60 + part[2] : part[0] * (i64)60 + part[1];
    int fraction = 0;
    if (take(s, '.') || take(s, ',')) {
        if (!digits(s, &fraction, &len))
            return false;
        for (; len < 6; len++)
            fraction *= 10;
        for (; len > 6; len--)
            fraction /= 10;
    }
    *us = seconds * 1000000 + fraction;
    return true;
}

static void skip_space(Str *s)
{
    while (s->n && (*s->p == ' ' || *s->p == '\t')) {
        s->p++;
        s->n--;
    }
}

static bool timing(Str line, i64 *from, i64 *to)
{
    skip_space(&line);
    if (!timestamp(&line, from))
        return false;
    skip_space(&line);
    if (!str_starts(line, S("-->")))
        return false;
    line.p += 3;
    line.n -= 3;
    skip_space(&line);
    return timestamp(&line, to) && *to > *from;
}

static size_t entity(Str s, char out[4], int *len)
{
    static const struct { const char *name, *value; } known[] = {
        {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"},
        {"&nbsp;", " "}, {"&lrm;", ""}, {"&rlm;", ""},
    };
    for (int i = 0; i < COUNT(known); i++)
        if (str_starts(s, str(known[i].name))) {
            *len = (int)strlen(known[i].value);
            memcpy(out, known[i].value, (size_t)*len);
            return strlen(known[i].name);
        }
    out[0] = '&';
    *len = 1;
    return 1;
}

// Drops tags and decodes entities. Text stays within CUE_TEXT_MAX.
static void append(char *out, size_t *n, Str line)
{
    size_t start = *n;
    while (line.n && *n + 4 < CUE_TEXT_MAX) {
        size_t used = 1;
        if (*line.p == '<') {
            const char *end = memchr(line.p, '>', line.n);
            used = end ? (size_t)(end - line.p) + 1 : line.n;
        } else if (*line.p == '&') {
            int len = 0;
            used = entity(line, out + *n, &len);
            *n += (size_t)len;
        } else {
            char ch = *line.p;
            if (ch == '\t')
                ch = ' ';
            if ((u8)ch >= 32 && (u8)ch != 127 && !(ch == ' ' && *n == start))
                out[(*n)++] = ch;
        }
        line.p += used;
        line.n -= used;
    }
    while (*n > start && out[*n - 1] == ' ')
        (*n)--;
}

static int by_start(const void *a, const void *b)
{
    const Cue *x = a, *y = b;
    if (x->from_us != y->from_us)
        return x->from_us < y->from_us ? -1 : 1;
    return x->text.p < y->text.p ? -1 : x->text.p > y->text.p;
}

bool captions_parse(Captions *c, Str vtt)
{
    *c = (Captions){0};
    if (vtt.n > CAPTIONS_MAX_BYTES || !vtt.n)
        return false;
    Cue *cues = NULL;
    int n = 0, cap = 0;
    while (vtt.n && n < MAX_CUES) {
        Cue cue;
        if (!timing(line_of(&vtt), &cue.from_us, &cue.to_us))
            continue;
        char text[CUE_TEXT_MAX];
        size_t len = 0;
        while (vtt.n) {
            Str line = line_of(&vtt);
            if (!line.n)
                break;
            size_t before = len;
            if (len && len + 8 < sizeof text)
                text[len++] = '\n';
            size_t from = len;
            append(text, &len, line);
            if (len == from)
                len = before;
        }
        if (!len)
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 256;
            cues = xrealloc(cues, mul_size((size_t)cap, sizeof *cues));
        }
        cue.text = str_dup(&c->arena, (Str){text, len});
        cues[n++] = cue;
    }
    if (n) {
        qsort(cues, (size_t)n, sizeof *cues, by_start);
        c->cues = arena_alloc(&c->arena, mul_size((size_t)n, sizeof *cues));
        memcpy(c->cues, cues, (size_t)n * sizeof *cues);
        c->n = n;
    }
    free(cues);
    return n > 0;
}

void captions_free(Captions *c)
{
    arena_free(&c->arena);
    *c = (Captions){0};
}

int captions_at(const Captions *c, i64 us, const Cue **out, int max)
{
    int lo = 0, hi = c->n;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (c->cues[mid].from_us <= us)
            lo = mid + 1;
        else
            hi = mid;
    }
    // Overlapping cues start close together, so a short look back finds them all.
    int n = 0;
    for (int i = lo - 1; i >= 0 && i >= lo - 32 && n < max; i--)
        if (c->cues[i].to_us > us)
            out[n++] = &c->cues[i];
    for (int i = 0; i < n / 2; i++) {
        const Cue *t = out[i];
        out[i] = out[n - 1 - i];
        out[n - 1 - i] = t;
    }
    return n;
}
