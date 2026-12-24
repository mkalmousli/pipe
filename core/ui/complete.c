// Guesses what the viewer is typing. Everything comes from this device: earlier searches, subscriptions, topics and the
// titles that are known here, among them the results of the search so far. Nothing is asked over the network.
#include <stdlib.h>

#include "ui.h"

enum { MAX_FOUND = 48, MAX_TYPED = 160 };
typedef struct Found { Str text; int score; } Found;
typedef struct Search {
    Ui *ui;
    Str typed;                       // as it is in the box, without leading spaces
    u32 all[MAX_TYPED], *last;       // folded; last: the word that is not finished, inside all
    int n_all, n_last;               // n_last 0: a new word begins
    Str head;                        // the text before the unfinished word
    u32 before[64];                  // the word before that one, folded
    int n_before;
    Found found[MAX_FOUND];
    int n;
} Search;

static u32 lower(u32 c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) || (c >= 0x391 && c <= 0x3a9) || (c >= 0x410 && c <= 0x42f))
        return c + 32;
    if (c >= 0x400 && c <= 0x40f)
        return c + 80;
    if (c == 0x130)
        return 'i';
    if (c == 0x178)
        return 0xff;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14a && c <= 0x177))
        return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17e))
        return c + (c & 1);
    return c;
}

u32 fold(u32 c)
{
    static const char latin[] = "aaaaaaaceeeeiiiidnoooooxouuuuyts" "aaaaaaaceeeeiiiidnooooo/ouuuuyty"
                                "aaaaaacccccccc" "dddd" "eeeeeeeeee" "gggggggg" "hhhh" "iiiiiiiiii" "ii" "jj" "kkk"
                                "llllllllll" "nnnnnnnnn" "oooooooo" "rrrrrr" "ssssssss" "tttttt" "uuuuuuuuuuuu"
                                "ww" "yyy" "zzzzzz" "s";
    _Static_assert(sizeof latin == 0x180 - 0xc0 + 1, "one letter for each of U+00C0 to U+017F");
    if (c >= 0xc0 && c < 0x180)
        return (u8)latin[c - 0xc0];
    c = lower(c);
    switch (c) {
    case 0x451: return 0x435;                                       // ё
    case 0x622: case 0x623: case 0x625: case 0x671: return 0x627;   // alef with a sign
    case 0x649: return 0x64a;
    case 0x629: return 0x647;
    default: return c;
    }
}

static bool in_word(u32 c)
{
    if (c < 0x80)
        return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
    return c >= 0xc0 && c != 0xd7 && c != 0xf7 && !(c >= 0x2000 && c <= 0x2bff) && !(c >= 0x3000 && c <= 0x303f) &&
           !(c >= 0xfe00 && c <= 0xfe0f) && c != 0xfffd && c < 0x1f000 && c != 0x60c && c != 0x61b && c != 0x61f;
}

static int fold_text(Str s, u32 *out, int max)
{
    int n = 0;
    for (const char *p = s.p, *end = s.n ? s.p + s.n : p; n < max && p < end;)
        out[n++] = fold(utf8_next(&p, end));
    return n;
}

// Does s begin with these letters? *more: how many bytes follow them.
static bool begins(Str s, const u32 *want, int n, size_t *more)
{
    if (!s.n)
        return false;
    const char *p = s.p, *end = s.p + s.n;
    for (int i = 0; i < n; i++)
        if (p >= end || fold(utf8_next(&p, end)) != want[i])
            return false;
    *more = (size_t)(end - p);
    return true;
}

bool word_next(Str *rest, Str *word)
{
    if (!rest->n)
        return false;
    const char *p = rest->p, *end = p + rest->n, *from = NULL;
    while (p < end) {
        const char *at = p;
        bool in = in_word(utf8_next(&p, end));
        if (in && !from)
            from = at;
        if (!in && from) {
            *word = (Str){from, (size_t)(at - from)};
            *rest = (Str){at, (size_t)(end - at)};
            return true;
        }
    }
    *rest = (Str){end, 0};
    if (from)
        *word = (Str){from, (size_t)(end - from)};
    return from != NULL;
}

static bool same(Str a, Str b)
{
    const char *p = a.p, *q = b.p, *pe = p + a.n, *qe = q + b.n;
    while (p < pe && q < qe)
        if (fold(utf8_next(&p, pe)) != fold(utf8_next(&q, qe)))
            return false;
    return p == pe && q == qe;
}

static void offer(Search *s, Str text, int score)
{
    text = str_trim(text);
    if (!text.n || text.n > 200 || same(text, str_trim(s->typed)))
        return;
    int lowest = 0;
    for (int i = 0; i < s->n; i++) {
        if (same(s->found[i].text, text)) {
            s->found[i].score += score / 2;   // met again
            return;
        }
        if (s->found[i].score < s->found[lowest].score)
            lowest = i;
    }
    if (s->n < MAX_FOUND)
        s->found[s->n++] = (Found){text, score};
    else if (s->found[lowest].score < score)
        s->found[lowest] = (Found){text, score};
}

// A name as a whole: the text may match at its start or at one of its words.
static void whole(Search *s, Str name, int score)
{
    size_t more;
    if (begins(name, s->all, s->n_all, &more)) {
        offer(s, name, score);
        return;
    }
    Str rest = name, word;
    while (s->n_all >= 2 && word_next(&rest, &word)) {
        Str from = {word.p, (size_t)(name.p + name.n - word.p)};
        if (begins(from, s->all, s->n_all, &more)) {
            offer(s, name, score * 2 / 3);
            return;
        }
    }
}

static Str with_word(Search *s, Str word)
{
    char *out = arena_alloc(&s->ui->frame, s->head.n + word.n * 2 + 1), *to = out + s->head.n;
    memcpy(out, s->head.p, s->head.n);
    for (const char *p = word.p, *end = p + word.n; p < end;) {
        char one[4];
        int n = utf8_put(one, lower(utf8_next(&p, end)));
        if (to + n > out + s->head.n + word.n * 2)
            break;
        memcpy(to, one, (size_t)n);
        to += n;
    }
    return (Str){out, (size_t)(to - out)};
}

// Single words of a title: the one that is being typed, and the one that usually follows the last.
static void words(Search *s, Str title, int score)
{
    Str rest = title, word;
    size_t more;
    bool follows = false;
    while (word_next(&rest, &word)) {
        bool fits = s->n_last ? begins(word, s->last, s->n_last, &more) && more >= 2 : follows && word.n >= 2;
        if (fits && word.n <= 40)
            offer(s, with_word(s, word), follows ? score * 4 : score);
        follows = s->n_before && begins(word, s->before, s->n_before, &more) && !more;
    }
}

static void titles(Search *s, const Items *l, int score, bool channels)
{
    for (int i = 0; l && i < l->n; i++) {
        words(s, l->v[i]->v.title, score);
        if (channels && s->n_all >= 2)
            whole(s, l->v[i]->v.channel, 300);
    }
}

static void split(Search *s)
{
    Str rest = s->typed, word, last = {0}, before = {0};
    while (word_next(&rest, &word)) {
        before = last;
        last = word;
    }
    const char *end = s->typed.p + s->typed.n;
    bool open = last.n && last.p + last.n == end;
    if (!open)
        before = last;
    s->head = open ? (Str){s->typed.p, (size_t)(last.p - s->typed.p)} : s->typed;
    s->n_all = fold_text(s->typed, s->all, MAX_TYPED);
    s->n_last = 0;
    if (open)
        for (const char *p = last.p; p < end; s->n_last++)
            utf8_next(&p, end);
    s->n_last = MIN(s->n_last, s->n_all);
    s->last = s->all + s->n_all - s->n_last;
    s->n_before = fold_text(before, s->before, COUNT(s->before));
}

static int better(const void *a, const void *b)
{
    const Found *x = a, *y = b;
    return x->score != y->score ? (x->score < y->score) - (x->score > y->score) : (x->text.n > y->text.n) - (x->text.n < y->text.n);
}

int complete(Ui *ui, Str typed, const Items *results, Str out[MAX_OFFERS])
{
    while (typed.n && typed.p[0] == ' ')
        typed = (Str){typed.p + 1, typed.n - 1};
    if (!typed.n || typed.n >= MAX_TYPED)
        return 0;
    Search *s = arena_alloc(&ui->frame, sizeof *s);
    *s = (Search){.ui = ui, .typed = typed};
    split(s);
    const Store *st = &ui->store;
    for (int i = 0; i < st->n_searches; i++)
        whole(s, str(st->searches[i]), 1000 - 5 * i);
    const Suggest *said = &ui->suggest;
    bool exact = str_eq(str_trim(str(said->text)), str_trim(typed));   // then even one that is spelled differently
    for (int i = 0; i < said->n; i++) {
        size_t more;
        Str w = str(said->words[i]);
        if (begins(w, s->all, s->n_all, &more))
            offer(s, w, 900 - 10 * i);
        else if (exact)
            offer(s, w, 600 - 10 * i);
    }
    for (int i = 0; s->n_all >= 2 && i < st->subs.n; i++)
        whole(s, st->subs.v[i]->v.title, 500);
    for (int i = 0; i < UI_TOPICS; i++)
        whole(s, topic_name(ui->lang, i), 100);
    if (!exact || said->n < 3) {   // real phrases are better than words put together
        titles(s, results, 16, false);
        titles(s, &st->history, 10, true);
        titles(s, &st->saved, 10, true);
        titles(s, &st->feed, 6, false);
    }
    qsort(s->found, (size_t)s->n, sizeof *s->found, better);
    int n = MIN(s->n, MAX_OFFERS);
    for (int i = 0; i < n; i++)
        out[i] = s->found[i].text;
    return n;
}
