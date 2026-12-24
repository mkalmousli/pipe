// A phone in the hand: every gesture on the whole core with invented videos, how motion ends, what a touch in the
// middle of it does, and that nothing is drawn once everything rests. PICTURES=1 leaves pictures of the motion.
#define UI_SIZE W = 720, H = 1520
#include "ui_harness.h"

static void *c;
static Ui *ui(void) { return ui_of(c); }
static bool pictures;

static void picture(const char *name)
{
    if (!pictures)
        return;
    u8 *p = grab();
    char path[80];
    snprintf(path, sizeof path, "%s.ppm", name);
    dump(path, p);
    free(p);
}

// One frame of a screen, however long this machine takes for it: speeds must not depend on that.
static void beat(const PipeEvent *e, int n)
{
    now += 16666667;
    frame_at(c, e, n);
}

static void finger(int type, float x, float y)
{
    PipeEvent e = {.type = (u32)type, .touch = 1, .x = x, .y = y};
    beat(&e, 1);
}

// Moves from one place to the other in n frames; `let_go` ends it at that speed.
static void drag(float x0, float y0, float x1, float y1, int n, bool let_go)
{
    finger(PIPE_EV_POINTER_DOWN, x0, y0);
    for (int i = 1; i <= n; i++)
        finger(PIPE_EV_POINTER_MOVE, x0 + (x1 - x0) * (float)i / (float)n, y0 + (y1 - y0) * (float)i / (float)n);
    if (let_go)
        finger(PIPE_EV_POINTER_UP, x1, y1);
}

static void tap(float x, float y)
{
    finger(PIPE_EV_POINTER_DOWN, x, y);
    finger(PIPE_EV_POINTER_UP, x, y);
}

static void rested(const char *what)
{
    if (!motion_rests(ui()))
        fprintf(stderr, "%s: still moving: slide %g tab %g fold %g side %g sheet %g pull %g\n", what, (double)ui()->mo.slide.x,
                (double)ui()->mo.tab.x, (double)ui()->mo.fold.x, (double)ui()->mo.side.x, (double)ui()->mo.sheet.x, (double)ui()->mo.pull.x);
    assert(motion_rests(ui()));
}

static PageKind top_kind(void) { return page_top(ui())->kind; }

static void video(void)
{
    tap(360, 1000);
    settle(c, 60);
    assert(top_kind() == PG_WATCH && ui()->mo.from_card && ui()->mo.fold.x > 0);
    picture("open");
    settle(c, 1500);
    rested("opened");
    assert(ui()->mo.fold.x == 0 && watch_playing(ui()));
    picture("watch");

    drag(360, 200, 360, 340, 8, false);   // a little and back
    assert(ui()->mo.grip == GRIP_FOLD && ui()->mo.fold.x > 0.02f);
    finger(PIPE_EV_POINTER_MOVE, 360, 210);
    for (int i = 0; i < 8; i++) beat(NULL, 0);
    finger(PIPE_EV_POINTER_UP, 360, 210);
    settle(c, 700);
    assert(top_kind() == PG_WATCH && ui()->mo.fold.x == 0);

    drag(360, 200, 360, 900, 14, false);
    assert(ui()->mo.fold.x > 0.4f && ticks > 0);
    picture("folding");
    finger(PIPE_EV_POINTER_UP, 360, 900);
    settle(c, 900);
    rested("small");
    assert(top_kind() == PG_HOME && ui()->w.video && ui()->mo.fold.x == 1);
    picture("small");
    Rect small = mini_bar(ui());

    drag(300, small.y + 40, 300, small.y - 300, 4, true);   // a flick up opens it
    settle(c, 900);
    assert(top_kind() == PG_WATCH && ui()->mo.fold.x == 0);
    drag(360, 200, 360, 420, 3, true);                    // a flick down is as good as a long way
    for (int i = 0; i < 5; i++) beat(NULL, 0);
    assert(ui()->mo.fold.x > 0 && ui()->mo.fold.x < 1);   // caught on its way
    settle(c, 900);
    assert(top_kind() == PG_HOME);

    drag(300, small.y + 40, 240, small.y + 40, 6, true);    // sideways, not far enough
    settle(c, 700);
    assert(ui()->w.video && ui()->mo.side.x == 0);
    drag(300, small.y + 40, 20, small.y + 40, 4, true);
    settle(c, 900);
    assert(!ui()->w.video);
    rested("closed");
}

static void picture_gestures(void)
{
    tap(360, 1000);
    settle(c, 1800);
    i64 from = watch_position(ui());
    drag(200, 200, 500, 200, 10, false);
    assert(ui()->mo.grip == GRIP_SEEK && ui()->w.scrubbing && ui()->w.scrub_us > from + 5000000);
    picture("seeking");
    finger(PIPE_EV_POINTER_UP, 500, 200);
    assert(!ui()->w.scrubbing && watch_position(ui()) > from + 5000000);
    settle(c, 500);

    finger(PIPE_EV_POINTER_DOWN, 100, 130);   // beside the buttons, should they still be there
    settle(c, 700);
    assert(ui()->w.boost);
    picture("double-speed");
    finger(PIPE_EV_POINTER_UP, 100, 130);
    step(c, NULL, 0);
    assert(!ui()->w.boost && ui()->w.rate == 1);

    drag(360, 300, 360, 150, 5, true);
    settle(c, 700);
    assert(fullscreen && ui()->w.immersive);
    PipeEvent two[] = {{.type = PIPE_EV_POINTER_DOWN, .touch = 1, .x = 300, .y = 700}, {.type = PIPE_EV_POINTER_DOWN, .pointer = 1, .touch = 1, .x = 400, .y = 700},
                       {.type = PIPE_EV_POINTER_MOVE, .pointer = 1, .touch = 1, .x = 600, .y = 700}, {.type = PIPE_EV_POINTER_UP, .pointer = 1, .touch = 1, .x = 600, .y = 700},
                       {.type = PIPE_EV_POINTER_UP, .touch = 1, .x = 300, .y = 700}};
    step(c, two, COUNT(two));
    assert(ui()->w.fill);
    float loud = ui()->store.set.volume;
    drag(650, 500, 650, 800, 8, true);
    assert(ui()->store.set.volume < loud);
    drag(300, 500, 300, 900, 6, true);
    settle(c, 700);
    assert(!fullscreen && top_kind() == PG_WATCH);
    key(c, PIPE_KEY_BACK);
    settle(c, 700);
    assert(top_kind() == PG_HOME && ui()->w.video);
}

static void pages(void)
{
    // Tabs beside each other.
    drag(600, 1000, 200, 1000, 6, true);
    settle(c, 700);
    assert(top_kind() == PG_LIBRARY);
    picture("library");
    drag(600, 1000, 200, 1000, 6, true);
    settle(c, 700);
    assert(top_kind() == PG_SETTINGS);
    drag(600, 1000, 200, 1000, 6, true);                  // the last one: gives a little, stays
    settle(c, 700);
    assert(top_kind() == PG_SETTINGS);
    for (int i = 0; i < 2; i++) {
        drag(150, 1000, 620, 1000, 6, true);
        settle(c, 700);
    }
    assert(top_kind() == PG_HOME);

    // A pushed page goes away to the right, and can be stopped half way.
    PipeEvent link = {.type = PIPE_EV_TEXT, .text = "tidal"};
    nav_push(ui(), page_new(PG_SEARCH, "tidal"));
    step(c, NULL, 0), step(c, &link, 0);
    assert(ui()->mo.slide.x > 0);
    picture("pushing");
    settle(c, 1500);
    rested("pushed");
    assert(top_kind() == PG_SEARCH && page_top(ui())->items.n > 0);
    drag(100, 1000, 330, 1000, 8, false);
    assert(ui()->mo.grip == GRIP_SLIDE && ui()->mo.slide.x > 0.2f);
    picture("sliding");
    finger(PIPE_EV_POINTER_CANCEL, 330, 1000);
    settle(c, 700);
    assert(top_kind() == PG_SEARCH && ui()->mo.slide.x == 0);
    drag(100, 1000, 600, 1000, 8, true);
    settle(c, 700);
    rested("popped");
    assert(top_kind() == PG_HOME);

    // The system's back gesture shows where it leads and may be taken back.
    nav_push(ui(), page_new(PG_SEARCH, "tidal"));
    settle(c, 900);
    PipeEvent back = {.type = PIPE_EV_BACK_MOVE, .x = 0.8f}, off = {.type = PIPE_EV_BACK_CANCEL};
    step(c, &back, 1);
    assert(ui()->mo.slide.x > 0.1f);
    step(c, &off, 1);
    settle(c, 500);
    assert(ui()->mo.slide.x == 0 && top_kind() == PG_SEARCH);
    step(c, &back, 1);
    key(c, PIPE_KEY_BACK);
    settle(c, 700);
    assert(top_kind() == PG_HOME);
    rested("back");

    // Down from the top: new videos.
    drag(360, 500, 360, 1100, 10, false);
    picture("pulling");
    finger(PIPE_EV_POINTER_UP, 360, 1100);
    assert(ui()->mo.refreshing);
    settle(c, 2500);
    assert(!ui()->mo.refreshing && ui()->store.feed.n > 0);

    // A menu comes from below and goes back there.
    finger(PIPE_EV_POINTER_DOWN, 360, 1000);
    settle(c, 700);
    assert(ui()->menu.kind == MENU_VIDEO);
    finger(PIPE_EV_POINTER_UP, 360, 1000);
    settle(c, 500);
    assert(ui()->menu.kind == MENU_VIDEO && ui()->mo.sheet.x == 0);
    picture("menu");
    drag(360, 1300, 360, 1480, 4, true);
    settle(c, 700);
    assert(!ui()->menu.kind);
    rested("menu");
}

// Fingers that make no sense must not leave anything stuck.
// The queue, the chapters and the sleep timer of the video that is open.
static void evening(void)
{
    assert(top_kind() == PG_HOME);
    store_queue(&ui()->store, ui()->store.feed.v[5], false);
    watch_open(ui(), ui()->store.feed.v[0]);
    nav_push(ui(), page_new(PG_WATCH, ""));
    settle(c, 1500);
    assert(ui()->w.n_chapters == 4 && watch_chapter(ui(), 200000000) == 1);
    assert(watch_next(ui()) == ui()->store.queue.v[0]);
    picture("queue");
    menu_open(ui(), MENU_PLAYER);
    settle(c, 600);
    picture("player-menu");
    menu_open(ui(), MENU_CHAPTERS);
    settle(c, 600);
    picture("chapters");
    ui()->menu_close = true;
    settle(c, 700);
    watch_sleep(ui(), 15);
    settle(c, 100);
    assert(watch_playing(ui()));
    ui()->sleep_at = ui()->now + 200000000;
    settle(c, 500);
    assert(ui()->w.paused && !ui()->sleep_at);
    watch_play_next(ui());
    settle(c, 700);
    assert(!ui()->store.queue.n);
}

// Rows of their own for the subscriptions and for what goes with a video that was liked.
static void shelves(void)
{
    while (ui()->n_pages > 1) {
        nav_back(ui(), false);
        settle(c, 700);
    }
    watch_close(ui());
    Store *s = &ui()->store;
    Item *liked = item_dup(s->feed.v[1]);
    liked->v.duration_s = 100;
    store_watched(s, liked, 100000000);
    free(liked);
    store_toggle_sub(s, &s->feed.v[2]->v);
    feed_restart(ui());
    settle(c, 2500);
    assert(s->shelf_like.n >= 4 && s->shelf_title && s->shelf_new.n >= 4);
    for (int i = 0; i < s->feed.n; i++) {
        Str key = item_key(&s->feed.v[i]->v);
        assert(items_find(&s->shelf_like, key) < 0 && items_find(&s->shelf_new, key) < 0 && !store_history(s, key));
    }
    drop_live(ui());
    picture("shelves");
    nav_tab(ui(), PG_SEARCH);
    settle(c, 700);
    picture("search-empty");
    field_activate(ui(), true);
    field_set(&ui()->field, S("lofi"));
    settle(c, 900);
    assert(ui()->suggest.n == 4);
    picture("search-typing");
    field_set(&ui()->field, S(""));
    field_activate(ui(), false);
    nav_tab(ui(), PG_HOME);
    settle(c, 700);
}

// Arabic runs from right to left, but time in a video does not.
static void arabic(void)
{
    while (ui()->n_pages > 1) {
        nav_back(ui(), false);
        settle(c, 700);
    }
    scopy(ui()->store.set.language, sizeof ui()->store.set.language, "ar");
    settle(c, 500);
    assert(ui()->mirror);
    picture("ar-home");
    tap(720 - 90, 1450);   // the first tab is on the right
    settle(c, 500);
    assert(top_kind() == PG_HOME);
    tap(90, 1450);
    settle(c, 700);
    assert(top_kind() == PG_SETTINGS);
    picture("ar-settings");
    tap(720 - 90, 1450);
    settle(c, 700);
    watch_open(ui(), ui()->store.feed.v[0]);
    nav_push(ui(), page_new(PG_WATCH, ""));
    settle(c, 1500);
    if (ui()->w.paused) watch_pause(ui(), false);
    watch_seek(ui(), 60000000);
    settle(c, 3300);
    i64 from = watch_position(ui());
    drag(200, 130, 500, 130, 10, false);   // to the right is still onwards
    assert(ui()->w.scrub_us > from + 5000000);
    finger(PIPE_EV_POINTER_UP, 500, 130);
    settle(c, 300);
    watch_controls(ui());
    settle(c, 400);
    picture("ar-watch");
    const Hit *full = NULL;
    for (int i = 0; i < ui()->n_hits; i++)
        if (ui()->hits[i].id == ID("full")) full = &ui()->hits[i];
    assert(full && full->r.x < 200);   // counted from the right: the button is at the right edge
    tap(720 - full->r.x - full->r.w / 2, full->r.y + full->r.h / 2);
    settle(c, 700);
    assert(ui()->w.immersive);
    watch_immersive(ui(), false);
    ui()->store.set.language[0] = 0;
    settle(c, 700);
    assert(!ui()->mirror);
}

static void nonsense(void)
{
    u32 seed = 7;
    for (int i = 0; i < 1500; i++) {
        seed = seed * 1664525u + 1013904223u;
        static const u32 kinds[] = {PIPE_EV_POINTER_DOWN, PIPE_EV_POINTER_MOVE, PIPE_EV_POINTER_MOVE, PIPE_EV_POINTER_MOVE, PIPE_EV_POINTER_UP,
                                    PIPE_EV_POINTER_CANCEL, PIPE_EV_BACK_MOVE, PIPE_EV_BACK_CANCEL, PIPE_EV_KEY_DOWN};
        PipeEvent e = {.type = kinds[(seed >> 8) % COUNT(kinds)], .touch = 1, .pointer = (seed >> 16) % 11 == 0, .key = PIPE_KEY_BACK,
                       .x = (float)((seed >> 5) % (u32)W), .y = (float)((seed >> 13) % (u32)H)};
        step(c, &e, 1);
    }
    PipeEvent end[] = {{.type = PIPE_EV_POINTER_CANCEL, .touch = 1}, {.type = PIPE_EV_BACK_CANCEL}};
    step(c, end, 2);
    settle(c, 1500);
    rested("nonsense");
}

static void rest(void)
{
    watch_close(ui());
    settle(c, 3000);
    now = MAX(now + 16666667, now_ns());
    u64 wait = frame_at(c, NULL, 0);
    fprintf(stderr, "next frame in %.1f s\n", (double)wait / 1e9);
    assert(wait > UINT64_C(200000000));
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
    pictures = getenv("PICTURES") != NULL;
    form = PIPE_FORM_TOUCH;
    ui_scale = 2;
    open_gl();
    core = pipe_core_entry(PIPE_ABI);
    c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 300);
    ui()->store.topics = 5;
    feed_restart(ui());
    settle(c, 2500);
    drop_live(ui());
    settle(c, 100);
    assert(ui()->store.feed.n > 0);
    picture("home");
    video();
    picture_gestures();
    pages();
    while (ui()->n_pages > 1) {
        nav_back(ui(), false);
        settle(c, 700);
    }
    evening();
    shelves();
    arabic();
    watch_pause(ui(), true);
    settle(c, 600);
    c = swap_but(c, "phone", (Rect){0, 870, 720, 530});   // thumbnails that were seen larger before
    nonsense();
    rest();
    core->destroy(c);
    stop_old();
    dir_remove(host.data_dir);
    dir_remove(host.cache_dir);
    arena_free(&a);
    puts("ok");
    return 0;
}
