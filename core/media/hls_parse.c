#include "hls.h"

#include <stdio.h>

static const i64 US = 1000000;

static Str until(Str s, const char *stops)
{
    size_t n = 0;
    while (n < s.n && !strchr(stops, s.p[n]))
        n++;
    return (Str){s.p, n};
}

// RFC 3986 as far as playlists need it: absolute, //host, /path, ?query, relative with ./ and ../
char *hls_resolve(Arena *a, const char *base, Str ref)
{
    Str colon = until(ref, ":/?#");
    if (colon.n && colon.n < ref.n && ref.p[colon.n] == ':')
        return str_c(a, ref);
    Str b = until(str(base), "#");
    i64 scheme = str_find(b, S("://"));
    if (scheme < 0)
        return str_c(a, ref);
    size_t host_at = (size_t)scheme + 3;
    size_t root = host_at + until((Str){b.p + host_at, b.n - host_at}, "/?").n;
    if (str_starts(ref, S("//")))
        return arena_fmt(a, "%.*s:%.*s", (int)scheme, b.p, (int)ref.n, ref.p);
    if (str_starts(ref, S("/")))
        return arena_fmt(a, "%.*s%.*s", (int)root, b.p, (int)ref.n, ref.p);
    size_t path_end = root + until((Str){b.p + root, b.n - root}, "?").n;
    if (!ref.n || ref.p[0] == '?')
        return arena_fmt(a, "%.*s%.*s", (int)path_end, b.p, (int)ref.n, ref.p);
    size_t dir = path_end;
    while (dir > root && b.p[dir - 1] != '/')
        dir--;
    for (;;) {
        if (str_starts(ref, S("./"))) {
            ref.p += 2, ref.n -= 2;
        } else if (str_starts(ref, S("../"))) {
            ref.p += 3, ref.n -= 3;
            if (dir > root + 1)
                dir--;
            while (dir > root + 1 && b.p[dir - 1] != '/')
                dir--;
        } else {
            break;
        }
    }
    return arena_fmt(a, "%.*s%s%.*s", (int)dir, b.p, dir == root ? "/" : "", (int)ref.n, ref.p);
}

static bool next_line(Str *text, Str *line)
{
    while (text->n) {
        *line = str_trim(str_cut(text, '\n'));
        if (line->n)
            return true;
    }
    return false;
}

static bool tag(Str line, const char *name, Str *rest)
{
    Str n = str(name);
    if (!str_starts(line, n))
        return false;
    *rest = (Str){line.p + n.n, line.n - n.n};
    return true;
}

// The value of one attribute in "A=1,B="x,y",C=z", without quotes.
static Str attr(Str list, const char *name)
{
    Str want = str(name);
    while (list.n) {
        Str key = str_trim(until(list, "="));
        size_t used = MIN(until(list, "=").n + 1, list.n);
        list.p += used, list.n -= used;
        Str value;
        if (list.n && list.p[0] == '"') {
            list.p++, list.n--;
            value = until(list, "\"");
            used = MIN(value.n + 1, list.n);
            list.p += used, list.n -= used;
            used = MIN(until(list, ",").n + 1, list.n);
        } else {
            value = until(list, ",");
            used = MIN(value.n + 1, list.n);
        }
        list.p += used, list.n -= used;
        if (str_eq(key, want))
            return value;
    }
    return S("");
}

static i64 whole(Str s, i64 def)
{
    i64 v;
    return str_i64(until(s, "."), &v) && v >= 0 ? v : def;
}

// Decimal seconds without the locale's decimal point. At most a day per segment.
static i64 seconds_us(Str s)
{
    i64 us = 0, unit = US;
    bool fraction = false;
    s = str_trim(s);
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '.' && !fraction) {
            fraction = true;
            continue;
        }
        if (s.p[i] < '0' || s.p[i] > '9')
            break;
        if (fraction)
            us += (s.p[i] - '0') * (unit /= 10);
        else
            us = MIN(us * 10 + (s.p[i] - '0') * US, 86400 * US);
    }
    return us;
}

bool hls_is_playlist(Str t)
{
    if (str_starts(t, S("\xef\xbb\xbf")))
        t.p += 3, t.n -= 3;
    return str_starts(t, S("#EXTM3U"));
}

bool hls_is_master(Str t) { return hls_is_playlist(t) && str_find(t, S("#EXT-X-STREAM-INF:")) >= 0; }

static bool is_audio_codec(Str c)
{
    return str_starts(c, S("mp4a")) || str_starts(c, S("ac-3")) || str_starts(c, S("ec-3")) ||
           str_starts(c, S("opus")) || str_starts(c, S("Opus")) || str_starts(c, S("fLaC")) || str_starts(c, S("flac"));
}

bool hls_parse_master(Arena *a, Str text, const char *base, HlsMaster *out)
{
    *out = (HlsMaster){0};
    if (!hls_is_master(text))
        return false;
    int lines = 1;
    for (size_t i = 0; i < text.n; i++)
        lines += text.p[i] == '\n';
    out->variants = arena_alloc(a, mul_size((size_t)lines, sizeof(HlsVariant)));
    out->audio = arena_alloc(a, mul_size((size_t)lines, sizeof(HlsAudio)));
    Str line, rest, info = {0};
    while (next_line(&text, &line)) {
        if (tag(line, "#EXT-X-STREAM-INF:", &rest)) {
            info = rest;
        } else if (tag(line, "#EXT-X-MEDIA:", &rest)) {
            Str uri = attr(rest, "URI");
            if (!str_eq(attr(rest, "TYPE"), S("AUDIO")) || !uri.n)
                continue;
            HlsAudio *u = &out->audio[out->n_audio++];
            u->url = hls_resolve(a, base, uri);
            u->group = str_c(a, attr(rest, "GROUP-ID"));
            u->name = str_c(a, attr(rest, "NAME"));
            u->is_default = str_eq(attr(rest, "DEFAULT"), S("YES"));
        } else if (line.p[0] != '#' && info.n) {
            HlsVariant *v = &out->variants[out->n_variants++];
            v->url = hls_resolve(a, base, line);
            v->audio_group = str_c(a, attr(info, "AUDIO"));
            v->bitrate = (int)MIN(whole(attr(info, "AVERAGE-BANDWIDTH"), whole(attr(info, "BANDWIDTH"), 0)), INT32_MAX);
            v->fps = (int)MIN(whole(attr(info, "FRAME-RATE"), 0), 1000);
            Str size = attr(info, "RESOLUTION");
            i64 x = str_find(size, S("x"));
            if (x >= 0)
                v->height = (int)MIN(whole((Str){size.p + x + 1, size.n - (size_t)x - 1}, 0), 100000);
            Str codecs = attr(info, "CODECS");
            while (codecs.n) {
                Str c = str_trim(str_cut(&codecs, ','));
                bool audio = is_audio_codec(c);
                snprintf(audio ? v->acodec : v->vcodec, sizeof v->vcodec, "%.*s", (int)c.n, c.p);
            }
            info.n = 0;
        }
    }
    return out->n_variants > 0;
}

static bool hex16(Str s, u8 out[16])
{
    if (s.n < 3 || s.p[0] != '0' || (s.p[1] | 32) != 'x' || s.n > 34)
        return false;
    memset(out, 0, 16);
    for (size_t i = 0; i < s.n - 2; i++) {     // right aligned
        char c = s.p[s.n - 1 - i];
        int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
        if (d < 0)
            return false;
        out[15 - i / 2] |= (u8)(d << (i % 2 * 4));
    }
    return true;
}

// "length[@offset]"; without an offset it follows the previous range of the same file.
static void byte_range(Str s, i64 follow, i64 *from, i64 *len)
{
    Str n = str_cut(&s, '@');
    *len = whole(str_trim(n), -1);
    *from = s.n ? whole(str_trim(s), 0) : follow;
    if (*len < 0 || *from > INT64_MAX / 2 || *len > INT64_MAX / 2)
        *from = 0, *len = -1;
}

bool hls_parse_list(Arena *a, Str text, const char *base, HlsList *out)
{
    *out = (HlsList){0};
    if (!hls_is_playlist(text) || hls_is_master(text))
        return false;
    int lines = 1;
    for (size_t i = 0; i < text.n; i++)
        lines += text.p[i] == '\n';
    out->seg = arena_alloc(a, mul_size((size_t)lines, sizeof(HlsSegment)));
    out->keys = arena_alloc(a, mul_size((size_t)lines, sizeof(HlsKey)));
    out->maps = arena_alloc(a, mul_size((size_t)lines, sizeof(HlsMap)));
    i64 seq = 0, disc = 0, dur = -1, from = 0, len = -1, follow = 0;
    int key = -1, map = -1;
    Str line, rest;
    while (next_line(&text, &line)) {
        if (tag(line, "#EXTINF:", &rest)) {
            dur = seconds_us(until(rest, ","));
        } else if (tag(line, "#EXT-X-TARGETDURATION:", &rest)) {
            out->target_us = seconds_us(rest);
        } else if (tag(line, "#EXT-X-MEDIA-SEQUENCE:", &rest)) {
            seq = MIN(whole(rest, 0), INT64_MAX / 2);
        } else if (tag(line, "#EXT-X-DISCONTINUITY-SEQUENCE:", &rest)) {
            disc = MIN(whole(rest, 0), INT64_MAX / 2);
        } else if (str_eq(line, S("#EXT-X-DISCONTINUITY"))) {
            disc++;
        } else if (tag(line, "#EXT-X-BYTERANGE:", &rest)) {
            byte_range(rest, follow, &from, &len);
        } else if (tag(line, "#EXT-X-MAP:", &rest)) {
            HlsMap *m = &out->maps[map = out->n_maps++];
            m->url = hls_resolve(a, base, attr(rest, "URI"));
            m->len = -1;
            m->key = key;
            Str r = attr(rest, "BYTERANGE");
            if (r.n)
                byte_range(r, 0, &m->from, &m->len);
        } else if (tag(line, "#EXT-X-KEY:", &rest)) {
            Str method = attr(rest, "METHOD");
            key = -1;
            if (!str_eq(method, S("NONE"))) {
                HlsKey *k = &out->keys[key = out->n_keys++];
                k->unsupported = !str_eq(method, S("AES-128"));
                k->url = hls_resolve(a, base, attr(rest, "URI"));
                k->has_iv = hex16(attr(rest, "IV"), k->iv);
            }
        } else if (str_eq(line, S("#EXT-X-ENDLIST"))) {
            out->ended = true;
        } else if (line.p[0] != '#' && dur >= 0) {
            HlsSegment *s = &out->seg[out->n_seg++];
            *s = (HlsSegment){.seq = seq++, .disc = disc, .start_us = out->total_us, .dur_us = dur, .from = from,
                              .len = len, .url = hls_resolve(a, base, line), .key = key, .map = map};
            out->total_us = MIN(out->total_us + dur, INT64_MAX / 4);
            follow = len >= 0 ? from + len : 0;
            dur = -1, from = 0, len = -1;
        }
    }
    return out->n_seg > 0 || out->target_us > 0;
}
