// Taste: weights for channels and for the words of titles. A video seen to the end counts for its channel and its words,
// one that was left early counts against them, and what was hidden counts most.
#include "taste.h"

#include <math.h>

#include "ui.h"

enum { SLOTS = 1 << 14, MAX_USED = SLOTS * 3 / 4, TITLE_WORDS = 16 };
typedef struct Weight { u64 key; float w; } Weight;
struct Taste { Weight slot[SLOTS]; int used; };

static u64 mix_in(u64 h, u32 c) { return (h ^ c) * UINT64_C(0x100000001b3); }

static u64 text_key(Str s, u64 h)
{
    for (const char *p = s.p, *end = s.n ? s.p + s.n : p; p < end;)
        h = mix_in(h, fold(utf8_next(&p, end)));
    return h ? h : 1;
}

static u64 word_key(Str s) { return text_key(s, UINT64_C(0xcbf29ce484222325)); }

static u64 channel_key(const XVideo *v)
{
    Str s = v->channel.n ? v->channel : v->is_list ? v->title : v->channel_url;
    return s.n ? text_key(s, UINT64_C(0x9e3779b97f4a7c15)) : 0;
}

static Weight *find(const Taste *t, u64 key)
{
    u32 i = (u32)(key ^ key >> 29) & (SLOTS - 1);
    while (t->slot[i].key && t->slot[i].key != key)
        i = (i + 1) & (SLOTS - 1);
    return (Weight *)&t->slot[i];
}

static void add(Taste *t, u64 key, float w)
{
    Weight *s = find(t, key);
    if (!key || (!s->key && t->used >= MAX_USED))
        return;
    t->used += !s->key;
    s->key = key;
    s->w += w;
}

// Words that say nothing about a video, in the languages of this program.
static bool empty_word(Str w)
{
    static const char list[] =
        " the and for with you your this that from how what why who are was not all new official video full music audio "
        "live part episode best top der die das und mit von wie was ist ein eine auf den dem les des une pour dans avec sur "
        "est que los las del con por para una como mas com uma nao dos bir ile icin nasil bu ve как что это для или все "
        "его она من في على الى عن مع هذا كيف ما ";
    char low[40];
    size_t n = 0;
    low[n++] = ' ';
    int letters = 0;
    bool plain = true;
    for (const char *p = w.p, *end = w.p + w.n; p < end; letters++) {
        u32 c = fold(utf8_next(&p, end));
        plain &= c < 0x80;
        if (n + 6 > sizeof low)
            return false;
        n += (size_t)utf8_put(low + n, c);
    }
    low[n++] = ' ';
    if (letters < 2 || (plain && letters < 3))
        return true;
    return str_find(str(list), (Str){low, n}) >= 0;
}

// The words of a title, each once. Scripts without spaces give pairs of signs instead.
static int title_words(Str title, u64 out[TITLE_WORDS])
{
    int n = 0;
    Str word;
    while (n < TITLE_WORDS && word_next(&title, &word)) {
        const char *p = word.p, *end = p + word.n;
        u32 before = utf8_next(&p, end);
        if (before >= 0x2e80 && p < end) {
            while (p < end && n < TITLE_WORDS) {
                u32 c = utf8_next(&p, end);
                out[n++] = mix_in(mix_in(77, before), c);
                before = c;
            }
            continue;
        }
        if (empty_word(word))
            continue;
        u64 key = word_key(word);
        bool again = false;
        for (int i = 0; i < n; i++)
            again |= out[i] == key;
        if (!again)
            out[n++] = key;
    }
    return n;
}

static void learn(Taste *t, const XVideo *v, float channel, float words)
{
    u64 key[TITLE_WORDS];
    add(t, channel_key(v), channel);
    int n = words != 0 ? title_words(v->title, key) : 0;
    for (int i = 0; i < n; i++)
        add(t, key[i], words);
}

float taste_like(const Item *seen, i64 now)
{
    float s = (float)seen->pos_us / 1e6f, part = seen->v.duration_s > 0 ? fminf(1, s / (float)seen->v.duration_s) : 0.5f;
    float like = part < 0.1f ? -0.4f : part < 0.3f ? 0.1f : 0.3f + 0.7f * part;
    if (s > 300)   // five minutes of a long film are no rejection
        like = fmaxf(like, 0.5f);
    float days = (float)CLAMP(now - seen->at, 0, (i64)3650 * 86400) / 86400;
    return like * fmaxf(0.15f, exp2f(-days / 30));
}

Taste *taste_new(Arena *a, const Store *s, i64 now)
{
    Taste *t = arena_alloc(a, sizeof *t);
    for (int i = 0; i < s->history.n; i++) {
        float like = taste_like(s->history.v[i], now);
        learn(t, &s->history.v[i]->v, like, like);
    }
    for (int i = 0; i < MIN(s->saved.n, 150); i++)
        learn(t, &s->saved.v[i]->v, 0.6f, 0.6f);
    for (int i = 0; i < s->subs.n; i++)
        learn(t, &s->subs.v[i]->v, 1.2f, 0);
    for (int i = 0; i < s->hidden.n; i++)
        learn(t, &s->hidden.v[i]->v, -1.5f, s->hidden.v[i]->v.is_list ? 0 : -0.8f);
    return t;
}

float taste_channel(const Taste *t, const XVideo *v)
{
    u64 key = channel_key(v);
    return key ? 3 * tanhf(find(t, key)->w / 3) : 0;
}

float taste_words(const Taste *t, Str title)
{
    u64 key[TITLE_WORDS];
    int n = title_words(title, key);
    float sum = 0;
    for (int i = 0; i < n; i++)
        sum += tanhf(find(t, key[i])->w / 2);
    return n ? sum / sqrtf((float)n) : 0;
}

i64 published_days(Str s, i64 now)
{
    i64 n, y, m, d;
    if (s.n == 10 && s.p[4] == '-' && s.p[7] == '-') {
        if (!str_i64((Str){s.p, 4}, &y) || !str_i64((Str){s.p + 5, 2}, &m) || !str_i64((Str){s.p + 8, 2}, &d) || y < 1970 ||
            m < 1 || m > 12 || d < 1 || d > 31)
            return -1;
        return MAX(now / 86400 - day_number(y, m, d), 0);
    }
    Str rest = s, first = str_cut(&rest, ' ');
    if (!str_i64(first, &n) || n < 0 || n > 10000)
        return -1;
    static const struct { Str unit; int days; } units[] = {{S("minute"), 0}, {S("hour"), 0}, {S("day"), 1}, {S("week"), 7},
                                                          {S("month"), 30}, {S("year"), 365}};
    for (int i = 0; i < COUNT(units); i++)
        if (str_starts(rest, units[i].unit))
            return n * units[i].days;
    return -1;
}

float video_merit(const XVideo *v, i64 now)
{
    i64 days = published_days(v->published, now);
    float fresh = days < 0 ? 0.1f : 0.6f / (1 + (float)days / 10);
    float many = v->views < 0 ? 0.25f : 0.6f * fminf(1, log10f((float)v->views + 1) / 7);
    float brief = v->duration_s > 0 && v->duration_s < 60 ? 0.4f : 0;
    return fmaxf(0, fresh + many - brief);
}
