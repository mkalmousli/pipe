// String views, UTF-8 conversion, and growing byte buffers.
#include <stdio.h>
#include "base.h"

#include <stdlib.h>

Str str(const char *c)
{
    return (Str){c, c ? strlen(c) : 0};
}

bool str_eq(Str a, Str b)
{
    return a.n == b.n && (!a.n || !memcmp(a.p, b.p, a.n));
}

bool str_starts(Str s, Str prefix)
{
    return prefix.n <= s.n && (!prefix.n || !memcmp(s.p, prefix.p, prefix.n));
}

bool str_ends(Str s, Str suffix)
{
    return suffix.n <= s.n &&
           (!suffix.n || !memcmp(s.p + (s.n - suffix.n), suffix.p, suffix.n));
}

i64 str_find(Str s, Str needle)
{
    if (!needle.n)
        return 0;
    if (needle.n > s.n)
        return -1;

    const char *p = s.p;
    const char *end = s.p + (s.n - needle.n + 1);
    while (p != end) {
        p = memchr(p, (unsigned char)needle.p[0], (size_t)(end - p));
        if (!p)
            break;
        if (!memcmp(p, needle.p, needle.n))
            return (i64)(p - s.p);
        ++p;
    }
    return -1;
}

static bool space(unsigned char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

Str str_trim(Str s)
{
    while (s.n && space((unsigned char)*s.p)) {
        ++s.p;
        --s.n;
    }
    while (s.n && space((unsigned char)s.p[s.n - 1]))
        --s.n;
    return s;
}

Str str_cut(Str *rest, char sep)
{
    Str part = *rest;
    const char *p = part.n ? memchr(part.p, (unsigned char)sep, part.n) : NULL;
    if (p) {
        part.n = (size_t)(p - part.p);
        *rest = (Str){p + 1, rest->n - part.n - 1};
    } else {
        *rest = (Str){part.n ? part.p + part.n : part.p, 0};
    }
    return part;
}

bool str_i64(Str s, i64 *out)
{
    if (!s.n)
        return false;
    bool neg = s.p[0] == '-';
    size_t i = neg || s.p[0] == '+';
    if (i == s.n)
        return false;

    u64 limit = (u64)INT64_MAX + neg;
    u64 value = 0;
    for (; i < s.n; ++i) {
        unsigned digit = (unsigned char)s.p[i] - (unsigned)'0';
        if (digit > 9 || value > (limit - digit) / 10)
            return false;
        value = value * 10 + digit;
    }
    if (neg)
        *out = value == limit ? INT64_MIN : -(i64)value;
    else
        *out = (i64)value;
    return true;
}

static size_t terminated_size(size_t n)
{
    return n == SIZE_MAX ? mul_size(n, 2) : n + 1;
}

char *str_c(Arena *a, Str s)
{
    char *p = arena_alloc(a, terminated_size(s.n));
    if (s.n)
        memcpy(p, s.p, s.n);
    return p;
}

Str str_dup(Arena *a, Str s)
{
    return (Str){str_c(a, s), s.n};
}

char *arena_fmt(Arena *a, const char *fmt, ...)
{
    char local[256];
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int n = vsnprintf(local, sizeof(local), fmt, ap);
    va_end(ap);
    char *result;
    if (n < 0)
        result = str_c(a, S(""));
    else if ((size_t)n < sizeof(local))
        result = str_c(a, (Str){local, (size_t)n});
    else {
        result = arena_alloc(a, (size_t)n + 1);
        if (vsnprintf(result, (size_t)n + 1, fmt, copy) != n)
            result[0] = '\0';
    }
    va_end(copy);
    return result;
}

static bool continuation(unsigned char c)
{
    return (c & 0xc0) == 0x80;
}

u32 utf8_next(const char **p, const char *end)
{
    const char *start = *p;
    if (start == end)
        return 0;
    unsigned char lead = (unsigned char)*start;
    *p = start + 1;
    if (lead < 0x80)
        return lead;

    unsigned n;
    u32 cp;
    if (lead >= 0xc2 && lead <= 0xdf) {
        n = 2;
        cp = lead & 0x1f;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        n = 3;
        cp = lead & 0x0f;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        n = 4;
        cp = lead & 0x07;
    } else {
        return 0xfffd;
    }
    if ((size_t)(end - start) < n)
        return 0xfffd;
    for (unsigned i = 1; i < n; ++i) {
        unsigned char byte = (unsigned char)start[i];
        if (!continuation(byte))
            return 0xfffd;
        cp = (cp << 6) | (byte & 0x3f);
    }
    if ((n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000) ||
        (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
        return 0xfffd;
    *p = start + n;
    return cp;
}

int utf8_put(char out[4], u32 cp)
{
    if ((cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff)
        cp = 0xfffd;
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    int n = cp < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; --i) {
        out[i] = (char)(0x80 | (cp & 0x3f));
        cp >>= 6;
    }
    out[0] = (char)((n == 3 ? 0xe0 : 0xf0) | cp);
    return n;
}

size_t scopy(char *dst, size_t cap, const char *src)
{
    if (!cap)
        return 0;
    size_t n = strnlen(src, cap);
    if (n == cap) {
        n = cap - 1;
        if (n && continuation((unsigned char)src[n])) {
            size_t start = n - 1;
            while (start && n - start < 3 && continuation((unsigned char)src[start]))
                --start;
            const char *p = src + start;
            const char *end = src + n + strnlen(src + n, 3);
            utf8_next(&p, end);
            if (p > src + n)
                n = start;
        }
    }
    memmove(dst, src, n);
    dst[n] = '\0';
    return n;
}

void buf_add(Buf *b, const void *p, size_t n)
{
    if (n >= SIZE_MAX - b->n)
        (void)mul_size(SIZE_MAX, 2);
    size_t need = b->n + n + 1;
    if (need > b->cap) {
        uintptr_t offset = (uintptr_t)p - (uintptr_t)b->p;
        bool inside = b->p && offset < b->cap;
        size_t growth = b->cap <= SIZE_MAX / 2 ? b->cap * 2 : SIZE_MAX;
        b->cap = MAX(need, MAX(growth, (size_t)64));
        b->p = xrealloc(b->p, b->cap);
        if (inside)
            p = b->p + offset;
    }
    if (n)
        memmove(b->p + b->n, p, n);
    b->n += n;
    b->p[b->n] = '\0';
}

void buf_str(Buf *b, const char *s)
{
    buf_add(b, s, strlen(s));
}

void buf_fmt(Buf *b, const char *fmt, ...)
{
    char local[256];
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int n = vsnprintf(local, sizeof(local), fmt, ap);
    va_end(ap);
    if (n >= 0 && (size_t)n < sizeof(local))
        buf_add(b, local, (size_t)n);
    else if (n >= 0) {
        char *p = xalloc((size_t)n + 1);
        if (vsnprintf(p, (size_t)n + 1, fmt, copy) == n)
            buf_add(b, p, (size_t)n);
        free(p);
    }
    va_end(copy);
}

void buf_json_str(Buf *b, Str s)
{
    static const char hex[] = "0123456789abcdef";
    Buf copy = {0};
    if (s.n && b->p && (uintptr_t)s.p - (uintptr_t)b->p < b->cap) {
        buf_add(&copy, s.p, s.n);
        s.p = copy.p;
    }
    buf_add(b, "\"", 1);
    if (s.n) {
        const char *p = s.p, *end = s.p + s.n;
        while (p != end) {
            const char *start = p;
            u32 cp = utf8_next(&p, end);
            if (cp < 0x20) {
                char escape[] = {'\\', 'u', '0', '0', hex[cp >> 4], hex[cp & 15]};
                buf_add(b, escape, sizeof(escape));
            } else if (cp == '\\' || cp == '"') {
                char escape[] = {'\\', (char)cp};
                buf_add(b, escape, sizeof(escape));
            } else if (cp == 0xfffd && p - start == 1) {
                buf_add(b, "\xef\xbf\xbd", 3);
            } else {
                buf_add(b, start, (size_t)(p - start));
            }
        }
    }
    buf_add(b, "\"", 1);
    buf_free(&copy);
}

void buf_free(Buf *b)
{
    free(b->p);
    *b = (Buf){0};
}
