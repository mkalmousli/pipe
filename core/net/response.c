// Parse HTTP/1.x framing and stream only the bytes that belong to this response.
#include "net_internal.h"

static HttpError line(NetReader *r, char *out, size_t cap, size_t *budget, Str *text)
{
    size_t used = 0;
    for (;;) {
        HttpError e = net_check(r->wait);
        if (e) return e;
        if (r->pos == r->end) {
            e = net_fill(r);
            if (e) return e;
            if (!r->end) return HTTP_PROTOCOL;
        }
        const char *p = r->data + r->pos;
        const char *lf = memchr(p, '\n', r->end - r->pos);
        size_t n = lf ? (size_t)(lf - p) + 1 : r->end - r->pos;
        if (n > cap - used || n > *budget) return HTTP_PROTOCOL;
        memcpy(out + used, p, n);
        used += n;
        r->pos += n;
        *budget -= n;
        if (lf) {
            if (used < 2 || out[used - 2] != '\r') return HTTP_PROTOCOL;
            *text = (Str){out, used - 2};
            return HTTP_OK;
        }
    }
}

static bool status_line(Str text, NetHeaders *h)
{
    // Real servers leave out the space after the number when there is no reason phrase.
    if (text.n < 12 || memcmp(text.p, "HTTP/1.", 7) ||
        (text.p[7] != '0' && text.p[7] != '1') || text.p[8] != ' ' || (text.n > 12 && text.p[12] != ' '))
        return false;
    i64 status;
    if (!net_decimal((Str){text.p + 9, 3}, &status) || status < 100 || status > 599) return false;
    for (size_t i = 13; i < text.n; i++) {
        unsigned char c = (unsigned char)text.p[i];
        if ((c < 32 && c != '\t') || c == 127) return false;
    }
    h->persistent = text.p[7] == '1';
    h->status = (int)status;
    return true;
}

static Str trim_ows(Str s)
{
    while (s.n && (s.p[0] == ' ' || s.p[0] == '\t')) { s.p++; s.n--; }
    while (s.n && (s.p[s.n - 1] == ' ' || s.p[s.n - 1] == '\t')) s.n--;
    return s;
}

static bool connection(Str value, NetHeaders *h)
{
    while (value.n) {
        Str item = trim_ows(str_cut(&value, ','));
        if (!item.n) continue;
        if (!net_word(item)) return false;
        if (net_eq(item, "close")) h->close = true;
        if (net_eq(item, "keep-alive")) h->keep = true;
    }
    return true;
}

static bool content_range(Str value, NetHeaders *h)
{
    if (h->has_range || !net_eq(str_cut(&value, ' '), "bytes")) return false;
    Str interval = str_cut(&value, '/');
    if (net_eq(interval, "*")) {
        if (!net_decimal(value, &h->total)) return false;
        h->unsatisfied = true;
    } else {
        Str start = str_cut(&interval, '-');
        if (!net_decimal(start, &h->start) || !net_decimal(interval, &h->end) ||
            h->end < h->start || h->end - h->start == INT64_MAX) return false;
        if (!net_eq(value, "*") && (!net_decimal(value, &h->total) || h->total <= h->end))
            return false;
    }
    h->has_range = true;
    return true;
}

static void field_copy(char *dest, size_t cap, Str val)
{
    size_t n = MIN(cap - 1, val.n);
    memcpy(dest, val.p, n);
    dest[n] = 0;
}

static bool header(Str name, Str value, NetHeaders *h)
{
    if (net_eq(name, "Content-Length")) {
        i64 n;
        if (!net_decimal(value, &n) || (h->length >= 0 && h->length != n)) return false;
        h->length = n;
    } else if (net_eq(name, "Transfer-Encoding")) {
        if (h->chunked || !net_eq(value, "chunked")) return false;
        h->chunked = true;
    } else if (net_eq(name, "Connection")) {
        return connection(value, h);
    } else if (net_eq(name, "Content-Encoding")) {
        if (!net_eq(value, "identity")) h->encoded = true;
    } else if (net_eq(name, "Content-Range")) {
        return content_range(value, h);
    } else if (net_eq(name, "Content-Type")) {
        field_copy(h->type, sizeof(h->type), value);
    } else if (net_eq(name, "ETag")) {
        field_copy(h->etag, sizeof(h->etag), value);
    } else if (net_eq(name, "Location")) {
        if (h->location[0] || !value.n || value.n >= sizeof(h->location)) return false;
        field_copy(h->location, sizeof(h->location), value);
    }
    return true;
}

HttpError net_headers(NetReader *r, NetHeaders *h)
{
    char scratch[NET_HEADER_MAX];
    size_t budget = sizeof(scratch);
    for (int i = 0; i < 16; i++) {
        *h = (NetHeaders){.length = -1, .total = -1};
        Str text;
        HttpError e = line(r, scratch, sizeof(scratch), &budget, &text);
        if (e) return e;
        if (!status_line(text, h)) return HTTP_PROTOCOL;
        for (;;) {
            e = line(r, scratch, sizeof(scratch), &budget, &text);
            if (e) return e;
            if (!text.n) break;
            Str name, value;
            if (!net_field(text, &name, &value) || !header(name, value, h)) return HTTP_PROTOCOL;
        }
        if (h->chunked && (h->length >= 0 || !h->persistent)) return HTTP_PROTOCOL;
        if (h->status >= 200) {
            if (h->status == 204 && (h->chunked || h->length > 0)) return HTTP_PROTOCOL;
            h->persistent = (h->persistent || h->keep) && !h->close;
            return HTTP_OK;
        }
        if (h->status == 101 || h->chunked || h->length >= 0) return HTTP_PROTOCOL;
    }
    return HTTP_PROTOCOL;
}

static int hex_value(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void ows(Str *s)
{
    while (s->n && (*s->p == ' ' || *s->p == '\t')) { s->p++; s->n--; }
}

static bool take(Str *s, char ch)
{
    if (!s->n || *s->p != ch) return false;
    s->p++;
    s->n--;
    return true;
}

static bool token(Str *s)
{
    const char *start = s->p;
    while (s->n && net_word((Str){s->p, 1})) { s->p++; s->n--; }
    return s->p != start;
}

static bool quoted(Str *s)
{
    while (s->n) {
        if (take(s, '"')) return true;
        if (take(s, '\\') && !s->n) break;
        unsigned char c = (unsigned char)*s->p++;
        s->n--;
        if ((c < 32 && c != '\t') || c == 127) return false;
    }
    return false;
}

static bool extensions(Str s)
{
    while (s.n) {
        ows(&s);
        if (!take(&s, ';')) return false;
        ows(&s);
        if (!token(&s)) return false;
        Str tail = s;
        ows(&tail);
        if (!take(&tail, '=')) continue;
        s = tail;
        ows(&s);
        if (take(&s, '"') ? !quoted(&s) : !token(&s)) return false;
    }
    return true;
}

static bool chunk_size(Str s, u64 *size)
{
    u64 n = 0;
    const char *start = s.p;
    while (s.n) {
        int d = hex_value((unsigned char)*s.p);
        if (d < 0) break;
        if (n > (UINT64_MAX - (unsigned)d) / 16) return false;
        n = n * 16 + (unsigned)d;
        s.p++;
        s.n--;
    }
    *size = n;
    return s.p != start && extensions(s);
}

static HttpError trailers(NetReader *r, char *scratch, size_t cap)
{
    size_t budget = NET_HEADER_MAX;
    for (;;) {
        Str text, name, value;
        HttpError e = line(r, scratch, cap, &budget, &text);
        if (e || !text.n) return e;
        if (!net_field(text, &name, &value) || net_eq(name, "Content-Length") ||
            net_eq(name, "Transfer-Encoding") || net_eq(name, "Content-Range") ||
            net_eq(name, "Content-Encoding") || net_eq(name, "Host") ||
            net_eq(name, "Connection") || net_eq(name, "Trailer")) return HTTP_PROTOCOL;
    }
}

static HttpError transfer(NetReader *r, u64 n, bool until_close, bool bounded,
                          u64 *left, bool (*fn)(void *, const u8 *, size_t), void *ctx)
{
    while (n || until_close) {
        HttpError e = net_check(r->wait);
        if (e) return e;
        if (r->pos == r->end) {
            e = net_fill(r);
            if (e) return e;
            if (!r->end) return until_close ? HTTP_OK : HTTP_PROTOCOL;
        }
        size_t avail = r->end - r->pos;
        size_t emit = until_close ? avail : (size_t)MIN((u64)avail, n);
        if (bounded && emit > *left) return HTTP_PROTOCOL;
        if (!fn(ctx, (const u8 *)r->data + r->pos, emit)) return HTTP_CANCELLED;
        r->pos += emit;
        if (bounded) *left -= emit;
        if (!until_close) n -= emit;
        net_progress(r->wait);
    }
    return HTTP_OK;
}

HttpError net_body(NetReader *r, const NetHeaders *h, bool no_body,
                   bool (*fn)(void *, const u8 *, size_t), void *ctx)
{
    if (no_body) return HTTP_OK;
    if (h->encoded) return HTTP_PROTOCOL;
    bool partial = h->status == 206;
    u64 left = partial ? (u64)(h->end - h->start) + 1 : 0;
    if (!h->chunked) {
        bool until_close = h->length < 0;
        u64 n = until_close ? 0 : (u64)h->length;
        HttpError e = transfer(r, n, until_close, partial, &left, fn, ctx);
        return e ? e : left ? HTTP_PROTOCOL : HTTP_OK;
    }

    char scratch[NET_HEADER_MAX];
    for (;;) {
        Str text;
        size_t budget = 8192;
        HttpError e = line(r, scratch, sizeof(scratch), &budget, &text);
        if (e) return e;
        u64 n;
        if (!chunk_size(text, &n) || (partial && n > left)) return HTTP_PROTOCOL;
        if (!n) return left ? HTTP_PROTOCOL : trailers(r, scratch, sizeof(scratch));
        e = transfer(r, n, false, partial, &left, fn, ctx);
        if (e) return e;
        budget = 2;
        e = line(r, scratch, sizeof(scratch), &budget, &text);
        if (e || text.n) return e ? e : HTTP_PROTOCOL;
    }
}
