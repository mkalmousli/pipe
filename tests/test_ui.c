// The whole core with invented videos on an offscreen surface: input, a swap in the middle of everything, and
// what a frame costs. Fakes replace the network, the extractor and the player.
#include "ui_harness.h"

static void desktop(void)
{
    form = PIPE_FORM_DESKTOP;
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 200);
    c = swap(c, "first start");
    key(c, '/');
    type(c, "/");
    type(c, "tidal pwer");
    for (int i = 0; i < 3; i++) key(c, PIPE_KEY_LEFT);
    type(c, "o");
    assert(!strcmp(ui_of(c)->field.text, "tidal power") && ui_of(c)->field.cursor == 8);
    settle(c, 400);
    c = swap(c, "typing");
    assert(ui_of(c)->field.active && ui_of(c)->field.cursor == 8);
    key(c, PIPE_KEY_ENTER);
    settle(c, 900);
    assert(top(c)->kind == PG_SEARCH && top(c)->items.n == 24);
    PipeEvent wheel = {.type = PIPE_EV_WHEEL, .x = 600, .y = 400, .dy = 900};
    step(c, &wheel, 1);
    settle(c, 1200);
    assert(top(c)->scroll.pos == 900 && top(c)->items.n > 24);
    c = swap(c, "results");
    assert(top(c)->scroll.pos == 900);
    PipeEvent click[2] = {{.type = PIPE_EV_POINTER_DOWN, .x = 300, .y = 300}, {.type = PIPE_EV_POINTER_UP, .x = 300, .y = 300}};
    step(c, click, 2);
    settle(c, 1600);
    assert(top(c)->kind == PG_WATCH && watch_playing(ui_of(c)) && ui_of(c)->w.n_comments == 10);
    key(c, 'k');
    key(c, 'c');
    settle(c, 1500);
    assert(ui_of(c)->w.paused && ui_of(c)->w.captions.n == 2000);
    c = swap_but(c, "paused video with captions", (Rect){880, 80, 170, 640});
    assert(ui_of(c)->w.player.ops && ui_of(c)->w.paused);
    key(c, 'l');
    assert(watch_position(ui_of(c)) > 9000000);
    key(c, 'f');
    settle(c, 900);
    assert(fullscreen);
    c = swap(c, "whole screen");
    key(c, PIPE_KEY_ESCAPE);
    assert(!fullscreen && top(c)->kind == PG_WATCH);
    key(c, PIPE_KEY_ESCAPE);
    settle(c, 700);
    assert(top(c)->kind == PG_SEARCH && top(c)->scroll.pos == 900 && ui_of(c)->w.video);
    c = swap(c, "small player");
    PipeEvent link = {.type = PIPE_EV_OPEN_URL, .text = "https://video.invalid/watch/9"};
    step(c, &link, 1);
    settle(c, 2200);
    assert(top(c)->kind == PG_WATCH && str_eq(ui_of(c)->w.video->v.id, S("fake09")));
    // The program ends while a video plays: the place is remembered.
    core->destroy(c);
    stop_old();
    c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 700);
    assert(ui_of(c)->store.history.n == 2 && ui_of(c)->store.n_searches == 1);
    core->destroy(c);
    assert(player_live_count() == 0);
}

static double cpu_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static void rest_and_cost(void)
{
    form = PIPE_FORM_DESKTOP;
    void *c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 3500);
    now = MAX(now + 16666667, now_ns());
    u64 wait = frame_at(c, NULL, 0);
    assert(wait > UINT64_C(1000000000));   // nothing moves: no frames
    double t = cpu_ms();
    for (int i = 0; i < 200; i++) step(c, NULL, 0);
    printf("home: %.2f ms of CPU per frame including the software GL's share on this thread\n", (cpu_ms() - t) / 200);
    core->destroy(c);
}

int main(void)
{
    char data[] = "ui-data-XXXXXX", cache[] = "ui-cache-XXXXXX";
    assert(mkdtemp(data) && mkdtemp(cache));
    Arena a = {0};
    char here[1024];
    assert(getcwd(here, sizeof here));
    host.data_dir = arena_fmt(&a, "%s/%s", here, data);
    host.cache_dir = arena_fmt(&a, "%s/%s", here, cache);
    open_gl();
    core = pipe_core_entry(PIPE_ABI);
    char err[200] = "";
    assert(core && !pipe_core_entry(PIPE_ABI + 1) && core->self_test(err, sizeof err) == 0);
    desktop();
    rest_and_cost();
    // A state that is damaged or from another planet must not hurt.
    static const char *const odd[] = {"", "{", "[]", ("{\"pages\":[{\"kind\":\"future\"},{\"kind\":\"list\"}],\"menu\":{\"kind\":3},"
        "\"watch\":{\"video\":7},\"field\":{\"text\":\"\xc3\xa4\",\"cursor\":1},\"motion\":[[],[1,2]],\"pointer\":[null,2]}")};
    for (int i = 0; i < COUNT(odd); i++) {
        PipeHandoff h = {.size = sizeof h, .state = odd[i], .state_len = strlen(odd[i])};
        void *c = start(&h);
        core->adopt(c, &h);
        settle(c, 100);
        core->destroy(c);
    }
    dir_remove(host.data_dir);
    dir_remove(host.cache_dir);
    arena_free(&a);
    puts("ok");
    return 0;
}
