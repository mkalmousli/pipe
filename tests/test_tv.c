// A TV and its remote: every page by four arrows, OK and Back, typing with as few presses as possible, languages.
#include "ui_harness.h"

static int reach(void *c, int k, int times)
{
    int moved = 0;
    for (int i = 0; i < times; i++) {
        u64 before = ui_of(c)->focus;
        key(c, k);
        moved += ui_of(c)->focus != before;
        settle(c, 60);
    }
    return moved;
}

// Somebody who has used it before: two topics are chosen, so Home is full.
static void settle_in(void *c)
{
    Ui *ui = ui_of(c);
    ui->store.topics = 3;
    feed_restart(ui);
    settle(c, 900);
    drop_live(ui);
    ui->focus = 0;
    settle(c, 50);
}

static void around(void)
{
    form = PIPE_FORM_TV;
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 200);
    settle_in(c);
    assert(ui_of(c)->focus);
    assert(reach(c, PIPE_KEY_DOWN, 1) == 1 || top(c)->scroll.max == 0);
    assert(reach(c, PIPE_KEY_DOWN, 4) >= 3);
    settle(c, 500);
    assert(top(c)->scroll.pos > 100);   // the page follows the focus
    const Hit *f = NULL;
    for (int i = 0; i < ui_of(c)->n_hits; i++)
        if (ui_of(c)->hits[i].id == ui_of(c)->focus) f = &ui_of(c)->hits[i];
    assert(f && f->r.y >= 0 && f->r.y + f->r.h <= H);
    c = swap_but(c, "remote on home", (Rect){178, 0, 274, 76});   // the row above has a video that is in the grid too
    key(c, PIPE_KEY_ENTER);
    settle(c, 6500);   // the controls go away
    assert(top(c)->kind == PG_WATCH && !controls_up(ui_of(c)));
    i64 at = watch_position(ui_of(c));
    key(c, PIPE_KEY_RIGHT);
    assert(watch_position(ui_of(c)) >= at + 9000000 && controls_up(ui_of(c)));
    reach(c, PIPE_KEY_DOWN, 3);
    settle(c, 600);
    assert(top(c)->scroll.pos > H * 0.5f);
    key(c, PIPE_KEY_BACK);
    settle(c, 600);
    assert(top(c)->kind == PG_WATCH && top(c)->scroll.pos == 0);
    key(c, PIPE_KEY_DOWN);   // pressed without waiting for the page to come to rest
    key(c, PIPE_KEY_DOWN);
    for (int i = 0; i < 6; i++) {
        key(c, PIPE_KEY_DOWN);
        assert(focus_group(ui_of(c)) >= GROUP_PAGE);
    }
    for (int i = 0; i < 9 && ui_of(c)->focus != ID("play"); i++) key(c, PIPE_KEY_UP);
    assert(ui_of(c)->focus == ID("play"));
    settle(c, 600);
    assert(top(c)->scroll.pos == 0);
    for (int i = 0; i < 3 && top(c)->kind == PG_WATCH; i++) key(c, PIPE_KEY_BACK);
    assert(top(c)->kind == PG_HOME);
    reach(c, PIPE_KEY_LEFT, 6);
    Ui *ui = ui_of(c);
    assert(ui->focus == id_at(ID("tab"), 0));
    static const PageKind pages[] = {PG_TOPICS, PG_LIBRARY, PG_SETTINGS};
    for (int i = 0; i < COUNT(pages); i++) {
        reach(c, PIPE_KEY_DOWN, 1);
        key(c, PIPE_KEY_ENTER);
        settle(c, 300);
        assert(top(c)->kind == pages[i]);
        for (int k = 0; k < 3 && focus_group(ui) != GROUP_RAIL; k++) { key(c, PIPE_KEY_BACK); settle(c, 300); }
        assert(ui->focus == id_at(ID("tab"), i ? (u64)i + 2 : 1));
    }
    reach(c, PIPE_KEY_UP, 4);   // search is on top
    key(c, PIPE_KEY_ENTER);
    settle(c, 300);
    assert(top(c)->kind == PG_SEARCH);
    for (int i = 0; i < 9 && !quits; i++) key(c, PIPE_KEY_BACK), settle(c, 400);
    assert(quits == 1);
    quits = 0;
    core->destroy(c);
    stop_old();
}


static void hold(void *c, int k, int ms)
{
    PipeEvent down = {.type = PIPE_EV_KEY_DOWN, .key = k}, up = {.type = PIPE_EV_KEY_UP, .key = k};
    step(c, &down, 1);
    settle(c, ms);
    step(c, &up, 1);
}

static bool on_screen(Ui *ui, u64 id)
{
    for (int i = 0; i < ui->n_hits; i++)
        if (ui->hits[i].id == id) return true;
    return false;
}

// Presses of arrows from one key to another, by the rules the program itself uses.
static int distance(Ui *ui, u64 from, u64 to, bool ring)
{
    FocusItem it[80];
    int n = 0, seen[80], steps[80] = {0}, head = 0, tail = 0;
    for (int i = 0; i < ui->n_hits && n < COUNT(it); i++)
        if (ui->hits[i].group == GROUP_KEYS)
            it[n++] = (FocusItem){ui->hits[i].id, ui->hits[i].r, GROUP_KEYS, false};
    bool known[80] = {0};
    for (int i = 0; i < n; i++)
        if (it[i].id == from) seen[tail++] = i, known[i] = true;
    while (head < tail) {
        int at = seen[head++];
        if (it[at].id == to) return steps[at];
        for (Dir d = DIR_UP; d <= DIR_RIGHT; d++) {
            u64 next = ring ? focus_ring(it, n, it[at].id, d) : focus_move(it, n, it[at].id, d);
            for (int i = 0; i < n; i++)
                if (next && it[i].id == next && !known[i]) known[i] = true, steps[i] = steps[at] + 1, seen[tail++] = i;
        }
    }
    assert(!"every key can be reached");
    return -1;
}

static u64 key_of(char ch)
{
    return ch == ' ' ? ID("key-space") : id_at(ID("letter"), (u64)(ch - 'a'));
}

static const char *const wishes[] = {"bread without kneading", "sharpening knives", "learning the cello", "night train",
                                     "timber frame cabin", "tidal power station", "deep field", "kyoto in the rain"};

// What it takes to write the wishes: every letter by hand, as a ring, and with the suggestions.
static void presses(void *c)
{
    Ui *ui = ui_of(c);
    int letters = 0, flat = 0, ring = 0, helped = 0;
    for (int w = 0; w < COUNT(wishes); w++) {
        u64 a = key_of('a'), b = a;
        for (const char *p = wishes[w]; *p; p++, letters++) {
            flat += distance(ui, a, key_of(*p), false) + 1;
            ring += distance(ui, a, key_of(*p), true) + 1;
            a = key_of(*p);
        }
        char text[200] = "";
        size_t n = 0, all = strlen(wishes[w]);
        bool guessed = false;   // the focus is on the row of guesses
        while (n < all) {
            Str offers[MAX_OFFERS];
            int k = complete(ui, str(text), NULL, offers);
            if (k && offers[0].n > n && offers[0].n <= all && !strncasecmp(offers[0].p, wishes[w], offers[0].n)) {
                scopy(text, sizeof text - 1, str_c(&ui->frame, offers[0]));   // OK held
                strcat(text, " ");
                helped++;
            } else {
                Str next[NEXT_LETTERS];
                int m = next_letters(ui, str(text), offers, k, next), at = 0;
                while (at < m && next[at].p[0] != wishes[w][n]) at++;
                int direct = (guessed ? distance(ui, key_of('a'), key_of(wishes[w][n]), true) + 1 : distance(ui, b, key_of(wishes[w][n]), true)) + 1;
                int row = at == m ? 99 : guessed ? at + 1 : distance(ui, b, key_of((char)('a' + at)), true) + 2;
                helped += MIN(direct, row);
                guessed = row < direct;
                b = key_of(wishes[w][n]);
                snprintf(text + n, sizeof text - n, "%c", wishes[w][n]);
            }
            n = strlen(text);
        }
    }
    double per = 1.0 / letters;
    printf("presses per letter: %.2f walking, %.2f as a ring, %.2f with suggestions\n", flat * per, ring * per, helped * per);
    assert(ring < flat && helped < ring * 0.6);
}

static void write_on_tv(void *c, const char *s)
{
    Ui *ui = ui_of(c);
    for (; *s; s++) {
        focus_set(ui, key_of(*s));
        key(c, PIPE_KEY_ENTER);
    }
}

static void typing(void)
{
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 700);
    Ui *ui = ui_of(c);
    key(c, PIPE_KEY_SEARCH);
    settle(c, 200);
    assert(top(c)->kind == PG_SEARCH && ui->focus == key_of('a'));
    presses(c);
    key(c, PIPE_KEY_LEFT);
    assert(ui->focus == key_of('f'));
    key(c, PIPE_KEY_RIGHT);   // nothing is beside the letters yet but what was searched before
    focus_set(ui, key_of('a'));
    key(c, PIPE_KEY_UP);
    assert(focus_group(ui) == GROUP_KEYS && ui->focus != key_of('a'));
    write_on_tv(c, "bre");
    assert(!strcmp(ui->field.text, "bre") && !top(c)->query[0]);
    hold(c, PIPE_KEY_ENTER, 600);
    assert(!strcmp(ui->field.text, "bread "));
    settle(c, 1500);   // results come by themselves and are not remembered as a search
    assert(!strcmp(top(c)->query, "bread") && top(c)->live && top(c)->items.n && focus_group(ui) == GROUP_KEYS);
    int before = ui->store.n_searches, pages = ui->n_pages;
    c = swap_but(c, "while typing", (Rect){600, 120, 680, 600});   // thumbnails that were seen larger before
    ui = ui_of(c);
    assert(top(c)->live && !strcmp(ui->field.text, "bread "));
    key(c, PIPE_KEY_REWIND);
    assert(!strcmp(ui->field.text, "bread"));
    focus_set(ui, ID("key-search"));
    key(c, PIPE_KEY_ENTER);
    settle(c, 400);
    assert(!top(c)->live && ui->n_pages == pages && ui->store.n_searches == before + 1);
    assert(ui->focus == id_at(ID("results"), 0));
    hold(c, PIPE_KEY_ENTER, 600);
    assert(ui->menu.kind == MENU_VIDEO);
    key(c, PIPE_KEY_BACK);
    settle(c, 100);
    assert(!ui->menu.kind && top(c)->kind == PG_SEARCH);
    key(c, PIPE_KEY_BACK);
    assert(focus_group(ui) == GROUP_KEYS);
    PipeEvent letter = {.type = PIPE_EV_TEXT, .text = "x"};   // somebody has a real keyboard
    step(c, &letter, 1);
    assert(!strcmp(ui->field.text, "breadx"));
    core->destroy(c);
    stop_old();
}

// Suggestions of the site: guesses above the letters, and results for what is probably meant.
static void guessing(void)
{
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 700);
    Ui *ui = ui_of(c);
    key(c, PIPE_KEY_SEARCH);
    settle(c, 200);
    write_on_tv(c, "lof");
    settle(c, 600);
    assert(ui->suggest.n == 4 && on_screen(ui, id_at(ID("likely"), 0)));
    focus_set(ui, id_at(ID("letter"), 0));
    key(c, PIPE_KEY_UP);
    assert(ui->focus == id_at(ID("likely"), 0));
    key(c, PIPE_KEY_ENTER);
    assert(!strcmp(ui->field.text, "lofi") && ui->focus == id_at(ID("likely"), 0));
    key(c, PIPE_KEY_ENTER);   // a space
    key(c, PIPE_KEY_ENTER);
    assert(!strcmp(ui->field.text, "lofi h"));
    settle(c, 1500);
    assert(top(c)->live && !strcmp(top(c)->query, "lofi hip hop") && top(c)->items.n);
    if (getenv("PICTURES")) {
        u8 *p = grab();
        dump("tv-search.ppm", p);
        free(p);
    }
    c = swap_but(c, "guessing", (Rect){600, 120, 680, 600});
    core->destroy(c);
    stop_old();
}

static void adjusting(void)
{
    host.language = "de_AT.UTF-8";
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 500);
    Ui *ui = ui_of(c);
    assert(!strcmp(ui_text(T_SETTINGS), "Einstellungen") && ui_second_language(ui) == 0);
    for (int i = 0; i < 4 && focus_group(ui) != GROUP_RAIL; i++) key(c, PIPE_KEY_BACK), settle(c, 200);
    reach(c, PIPE_KEY_DOWN, 3);
    settle(c, 500);   // resting on a tab opens it, the focus stays
    assert(top(c)->kind == PG_SETTINGS && focus_group(ui) == GROUP_RAIL);
    key(c, PIPE_KEY_RIGHT);
    assert(ui->focus == id_at(ID("topic-page"), 0));
    key(c, PIPE_KEY_RIGHT);
    assert(ui->focus == ID("set-language"));
    key(c, PIPE_KEY_RIGHT);
    assert(!strcmp(ui->store.set.language, "en") && !strcmp(ui_text(T_SETTINGS), "Settings"));
    for (int i = 0; i < 6; i++) key(c, PIPE_KEY_RIGHT);
    assert(!strcmp(ui->store.set.language, "ru"));
    key(c, PIPE_KEY_SEARCH);
    settle(c, 300);
    assert(on_screen(ui, ID("key-language")));
    key(c, PIPE_KEY_ENTER);
    assert(!strcmp(ui->field.text, "а"));   // Cyrillic
    focus_set(ui, ID("key-language"));
    key(c, PIPE_KEY_ENTER);
    settle(c, 50);
    focus_set(ui, id_at(ID("letter"), 101));
    key(c, PIPE_KEY_ENTER);
    assert(!strcmp(ui->field.text, "аb"));
    scopy(ui->store.set.language, sizeof ui->store.set.language, "ar");
    field_set(&ui->field, S(""));
    ui->key_layer = 0;
    settle(c, 300);
    focus_set(ui, id_at(ID("letter"), 0));
    key(c, PIPE_KEY_LEFT);   // the second letter is on the left of the first
    assert(ui->focus == id_at(ID("letter"), 1));
    if (getenv("PICTURES")) {
        u8 *p = grab();
        dump("ar-tv.ppm", p);
        free(p);
    }
    host.language = NULL;
    core->destroy(c);
    stop_old();
}

int main(void)
{
    Arena a = {0};
    host.data_dir = arena_fmt(&a, "/tmp/pipe-tv-%d", (int)getpid());
    host.cache_dir = arena_fmt(&a, "/tmp/pipe-tv-%d-cache", (int)getpid());
    assert(dir_make(host.data_dir) && dir_make(host.cache_dir));
    open_gl();
    core = pipe_core_entry(PIPE_ABI);
    assert(core);
    around();
    typing();
    guessing();
    adjusting();
    dir_remove(host.data_dir);
    dir_remove(host.cache_dir);
    arena_free(&a);
    puts("ok");
    return 0;
}
