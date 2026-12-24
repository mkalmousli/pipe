// Focus, scrolling, captions, search box and the store, without a window.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "fakes/fake_extract.c"
#include "fakes/fake_http.c"
#include "fakes/fake_player.c"
#include "fakes/fake_update.c"
#include "../core/ui/ui.h"

static void focus_grid(void)
{
    FocusItem it[32];
    int n = 0;
    for (int i = 0; i < 4; i++)   // a rail on the left, the second tab is open
        it[n++] = (FocusItem){100 + (u64)i, {0, 50 + 80.f * (float)i, 60, 60}, 1, i == 1};
    for (int i = 0; i < 7; i++)   // a grid of three columns, the last line has one card
        it[n++] = (FocusItem){200 + (u64)i, {100 + 220.f * (float)(i % 3), 40 + 200.f * (float)(i / 3), 200, 180}, 2, false};
    assert(focus_move(it, n, 200, DIR_RIGHT) == 201);
    assert(focus_move(it, n, 202, DIR_RIGHT) == 0);
    assert(focus_move(it, n, 200, DIR_DOWN) == 203);
    assert(focus_move(it, n, 205, DIR_DOWN) == 206);   // to the only card of the short line
    assert(focus_move(it, n, 206, DIR_RIGHT) == 0);    // and never sideways into another line
    assert(focus_move(it, n, 206, DIR_UP) == 203);
    assert(focus_move(it, n, 203, DIR_LEFT) == 101);   // the open tab, not the nearest one
    assert(focus_move(it, n, 101, DIR_DOWN) == 102);
    assert(focus_move(it, n, 101, DIR_RIGHT) == 200);
    assert(focus_move(it, n, 999, DIR_UP) == 0);
    const FocusItem page[] = {{1, {54, 560, 130, 115}, 1, true}, {2, {266, 126, 410, 373}, 2, false}, {3, {266, 640, 90, 60}, 3, false}};
    assert(focus_move(page, 3, 2, DIR_DOWN) == 3);     // on down the page, not into the rail beside it
    for (int i = 4; i < n; i++) {   // every card can be reached from the first one
        u64 at = 200;
        for (int k = 0; k < (i - 4) / 3; k++) at = focus_move(it, n, at, DIR_DOWN);
        for (int k = 0; k < (i - 4) % 3; k++) at = focus_move(it, n, at, DIR_RIGHT);
        assert(at == it[i].id);
    }
}

static void scrolling(void)
{
    Scroll s = {0};
    scroll_extent(&s, 5000, 1000);
    assert(s.max == 4000);
    scroll_wheel(&s, 300);
    scroll_wheel(&s, 300);
    for (int i = 0; i < 200 && scroll_step(&s, 1.f / 60); i++) assert(s.pos >= 0 && s.pos <= 601);
    assert(s.pos == 600 && s.mode == SCROLL_REST);
    scroll_reveal(&s, 100, 300, 1000, 50);
    assert(s.target == 50);
    scroll_grab(&s);
    scroll_drag(&s, 200, 1000);
    scroll_release(&s, 9000);
    for (int i = 0; i < 2000 && scroll_step(&s, 1.f / 60); i++) assert(s.pos < 4400);
    assert(s.pos <= 4000 && s.pos > 3000 && s.mode == SCROLL_REST);
    scroll_extent(&s, 500, 1000);   // the content shrank
    for (int i = 0; i < 300 && scroll_step(&s, 0.01f); i++) {}
    assert(s.pos == 0);
}

static void captions(void)
{
    Captions c;
    assert(captions_parse(&c, S("WEBVTT\r\nKind: captions\r\n\r\nNOTE x --> y\r\n\r\n1\r\n00:01.000 --> 00:03.500 align:start\r\n"
                                "<c.red>Tom &amp; <00:00:02.000>Jerry</c>\r\nsecond\r\n\r\n01:00:00,5 --> 01:00:02.000\r\n&lt;b&gt;\r\n")));
    assert(c.n == 2 && c.cues[0].from_us == 1000000 && c.cues[0].to_us == 3500000);
    assert(str_eq(c.cues[0].text, S("Tom & Jerry\nsecond")) && str_eq(c.cues[1].text, S("<b>")));
    assert(c.cues[1].from_us == INT64_C(3600500000));
    const Cue *at[2];
    assert(captions_at(&c, 2000000, at, 2) == 1 && at[0] == &c.cues[0]);
    assert(captions_at(&c, 3500000, at, 2) == 0 && captions_at(&c, 0, at, 2) == 0);
    captions_free(&c);
    static const char *const bad[] = {"", "WEBVTT", "-->", "00:01.000 -->", "9999999999:00:00.000 --> 1:00.000\nx",
        "00:02.000 --> 00:01.000\nx", "00:01.000 --> 00:02.000\n<", "00:01.000 --> 00:02.000\n<<<<&", "00:01.000 --> 00:02.000"};
    for (int i = 0; i < COUNT(bad); i++) {
        captions_parse(&c, str(bad[i]));
        captions_free(&c);
    }
    static const char pool[] = "0123456789:.->  \n\r<>&;abWE\xc3\xa9\xff";
    u32 seed = 1;
    for (int round = 0; round < 3000; round++) {   // noise with and without a valid timing in front
        char text[400];
        size_t n = 0;
        if (round & 1) n = scopy(text, sizeof text, "00:01.000 --> 00:02.000\n");
        for (; n < sizeof text - 1; n++) text[n] = pool[((seed = seed * 1103515245 + 12345) >> 16) % (sizeof pool - 1)];
        captions_parse(&c, (Str){text, n});
        captions_free(&c);
    }
    Buf big = {0};
    buf_str(&big, "00:01.000 --> 00:02.000\n");
    for (int i = 0; i < 30000; i++) buf_str(&big, "endless ");
    assert(captions_parse(&c, (Str){big.p, big.n}) && c.cues[0].text.n <= 1000);
    captions_free(&c);
    buf_free(&big);
}

static void field(void)
{
    Field f = {0};
    field_set(&f, S("a\nb\x01\xff"));
    assert(!strcmp(f.text, "a b\xef\xbf\xbd"));
    Buf b = {0};
    for (int i = 0; i < 400; i++) buf_str(&b, "ä");
    field_set(&f, (Str){b.p, b.n});
    assert(f.len == 510 && f.text[f.len] == 0);
    f.anchor = 0;
    field_insert(&f, S("x"));
    assert(!strcmp(f.text, "x") && f.cursor == 1);
    buf_free(&b);
    assert(looks_like_link(S("https://a.b/c")) && looks_like_link(S(" example.org/watch?v=1 ")));
    assert(!looks_like_link(S("what is 1.5/2 of it")) && !looks_like_link(S("night train")));
}

static atomic_int wakes;
static void wake(PipeHost *h) { (void)h; atomic_fetch_add(&wakes, 1); }

static void wait_loaded(Store *s) { while (!store_loaded(s)) sleep_ns(1000000); }

static void store(void)
{
    char dir[] = "store-XXXXXX";
    assert(mkdtemp(dir));
    PipeHost host = {.size = sizeof host, .data_dir = dir, .wake = wake};
    Store s;
    store_init(&s);
    store_open(&s, &host);
    wait_loaded(&s);
    XVideo v = {.id = S("one"), .url = S("https://x/1"), .title = S("Ä \"quoted\"\n"), .channel = S("C"), .channel_url = S("https://x/c"),
                .duration_s = 100, .views = -1};
    Item *it = item_new(&v);
    store_watched(&s, it, 5000000);
    store_watched(&s, it, 7000000);
    assert(s.history.n == 1 && s.history.v[0]->pos_us == 7000000);
    assert(store_toggle_saved(&s, it) && store_toggle_sub(&s, &it->v) && store_has_sub(&s, S("https://x/c")));
    store_searched(&s, S("b"));
    store_searched(&s, S("a"));
    store_searched(&s, S(" b "));
    assert(s.n_searches == 2 && !strcmp(s.searches[0], "b"));
    s.set.max_height = 720;
    s.topics = 5;
    Buf before = {0}, after = {0};
    store_json(&before, &s);
    store_shutdown(&s, true);
    store_free(&s);
    free(it);

    store_init(&s);
    store_open(&s, &host);
    wait_loaded(&s);
    store_json(&after, &s);
    assert(before.n == after.n && !memcmp(before.p, after.p, before.n));
    store_free(&s);

    char path[64], bad[64];
    snprintf(path, sizeof path, "%s/state.json", dir);
    snprintf(bad, sizeof bad, "%s/state.json.bad", dir);
    assert(file_write_atomic(path, before.p, before.n / 2));   // as after a full disk
    store_init(&s);
    store_open(&s, &host);
    wait_loaded(&s);
    assert(!s.history.n && s.set.autoplay && file_exists(bad) && !file_exists(path));
    store_free(&s);
    Arena a = {0};   // wrong types everywhere
    store_init(&s);
    store_parse(&s, json_parse(&a, S("{\"settings\":[1],\"history\":{\"url\":3},\"saved\":[1,null,{\"url\":\"\"}],\"searches\":[{}],"
                                     "\"topics\":\"x\",\"subscriptions\":[{\"url\":\"u\",\"duration\":-9e99,\"pos\":1e300}]}")));
    assert(!s.history.n && !s.saved.n && s.subs.n == 1 && s.set.volume == 1);
    store_free(&s);
    arena_free(&a);
    buf_free(&before);
    buf_free(&after);
    dir_remove(dir);
}

static int holes(const char *s)
{
    int n = 0;
    for (; (s = strstr(s, "{}")); s += 2) n++;
    return n;
}

static void languages(void)
{
    for (int lang = 0; lang < UI_LANGUAGES; lang++) {
        for (int id = 0; id < UI_STRING_COUNT; id++) {
            const char *en = text_in(0, (TextId)id), *s = text_in(lang, (TextId)id);
            assert(s && *s && !holes(en) == !holes(s));
            if (lang && strlen(en) > 24 && s == en) {
                fprintf(stderr, "%s has no text for \"%s\"\n", lang_code(lang), en);
                abort();
            }
        }
        for (int i = 0; i < UI_TOPICS; i++) assert(topic_name(lang, i).n && topic_query(lang, i).n);
        assert(lang_find(lang_code(lang)) == lang);
    }
    assert(lang_find("de-AT") == 1 && lang_find("de_DE.UTF-8") == 1 && lang_find("den") == -1 && lang_find("C") == -1 && lang_find(NULL) == -1);
    int ru = lang_find("ru"), ar = lang_find("ar"), fr = lang_find("fr");
    assert(lang_plural(ru, 1) == 0 && lang_plural(ru, 22) == 1 && lang_plural(ru, 12) == 2 && lang_plural(ru, 111) == 2 && lang_plural(ru, 101) == 0);
    assert(lang_plural(ar, 2) == 1 && lang_plural(ar, 7) == 2 && lang_plural(ar, 11) == 3 && lang_plural(fr, 0) == 0);
    assert(fold(0xc4) == 'a' && fold(0x17e) == 'z' && fold(0x130) == 'i' && fold(0x42f) == 0x44f && fold(0x401) == 0x435 && fold(0x131) == 'i');
}

int main(void)
{
    languages();
    focus_grid();
    scrolling();
    captions();
    field();
    store();
    puts("ok");
    return 0;
}
