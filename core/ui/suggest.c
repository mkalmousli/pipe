// What other people search for, asked from the site while somebody types. Only one request is under way at a time; the
// answer belongs to the text it was asked for and stays useful while more letters follow.
#include <stdlib.h>

#include "ui.h"

#define PAUSE_NS UINT64_C(140000000)

static bool typing(const Ui *ui)
{
    return ui->store.set.suggest && page_top(ui)->kind == PG_SEARCH && (ui->field.active || ui->tv) && !ui->menu.kind;
}

void suggest_clear(Suggest *s)
{
    while (s->n)
        free(s->words[--s->n]);
    s->text[0] = 0;
}

void suggest_update(Ui *ui)
{
    Suggest *s = &ui->suggest;
    if (!ui->x || !typing(ui))
        return;
    if (strcmp(s->seen, ui->field.text)) {
        scopy(s->seen, sizeof s->seen, ui->field.text);
        s->at = ui->now + PAUSE_NS;
    }
    Str words = str_trim(str(s->seen));
    if (s->ticket || !words.n || looks_like_link(words) || !strcmp(s->text, s->seen))
        return;
    if (ui->now < s->at) {
        ui_need(ui, s->at - ui->now);
        return;
    }
    s->ticket = extract_ask(ui->x, X_SUGGEST, arena_fmt(&ui->frame, "%s\t%s", lang_code(ui->lang), str_c(&ui->frame, words)), 0);
    scopy(s->asked, sizeof s->asked, s->seen);
}

bool suggest_result(Ui *ui, const XResult *r)
{
    Suggest *s = &ui->suggest;
    if (!s->ticket || r->ticket != s->ticket)
        return false;
    s->ticket = 0;
    if (r->n_words || !strcmp(s->asked, s->seen))
        suggest_clear(s);
    for (int i = 0; i < r->n_words && s->n < COUNT(s->words); i++)
        s->words[s->n++] = xstrdup(str_c(&ui->frame, r->words[i]));
    scopy(s->text, sizeof s->text, s->asked);
    return true;
}

// The letters most likely to follow, the likeliest first.
int next_letters(Ui *ui, Str typed, const Str *offers, int n, Str out[NEXT_LETTERS])
{
    int found = 0;
    u32 have[NEXT_LETTERS];
    while (typed.n && typed.p[0] == ' ')
        typed = (Str){typed.p + 1, typed.n - 1};
    for (int i = 0; i < n && found < NEXT_LETTERS; i++) {
        const char *a = typed.p, *ae = a + typed.n, *b = offers[i].p, *be = b + offers[i].n;
        bool same = true;
        while (same && a < ae && b < be)
            same = fold(utf8_next(&a, ae)) == fold(utf8_next(&b, be));
        if (!same || a < ae || b >= be)
            continue;
        u32 c = fold(utf8_next(&b, be));
        for (int k = 0; k < found; k++)
            same &= have[k] != c;
        if (!same)
            continue;
        char one[4];
        int bytes = utf8_put(one, c);
        have[found] = c;
        out[found++] = str_dup(&ui->frame, (Str){one, (size_t)bytes});
    }
    return found;
}
