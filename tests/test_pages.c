// The pages for managing things: settings by topic, drop-downs, lists, sections of a video, any view on any device,
// and what makes watching smoother: parts that are jumped over, trying again by itself.
#include "ui_harness.h"

static void *c;
static Ui *ui(void) { return ui_of(c); }

static void picture(const char *name)
{
    if (!getenv("PICTURES")) return;
    Arena a = {0};
    u8 *p = grab();
    dump(arena_fmt(&a, "pages-%s.ppm", name), p);
    free(p);
    arena_free(&a);
}

static const Hit *find(u64 id)
{
    for (int i = 0; i < ui()->n_hits; i++)
        if (ui()->hits[i].id == id) return &ui()->hits[i];
    return NULL;
}

static void click_at(float x, float y)
{
    PipeEvent e[2] = {{.type = PIPE_EV_POINTER_DOWN, .x = x, .y = y}, {.type = PIPE_EV_POINTER_UP, .x = x, .y = y}};
    step(c, e, 2);
    settle(c, 250);
}

static void click(u64 id)
{
    const Hit *h = find(id);
    if (!h) fprintf(stderr, "not there: %llx\n", (unsigned long long)id);
    assert(h);
    click_at(h->r.x + h->r.w / 2, h->r.y + h->r.h / 2);
}

static void settings(void)
{
    nav_tab(ui(), PG_SETTINGS);
    settle(c, 400);
    picture("settings");
    static const char *const names[] = {"language", "playback", "look", "search", "privacy", "about"};
    for (int i = 0; i < COUNT(names); i++) {
        click(id_at(ID("topic-page"), (u64)i));
        assert(top(c)->tab == i + 1);
        picture(names[i]);
    }
    click(id_at(ID("topic-page"), 1));
    click(ID("set-skip"));   // a list opens, and its third line is taken
    assert(ui()->menu.kind == MENU_CHOICE);
    picture("dropdown");
    c = swap(c, "drop-down");
    key(c, PIPE_KEY_DOWN);   // after a mouse the first press only shows where one is
    key(c, PIPE_KEY_DOWN);
    key(c, PIPE_KEY_ENTER);
    settle(c, 300);
    assert(!ui()->menu.kind && ui()->store.set.skip == 3);
    click(id_at(ID("topic-page"), 3));
    click(ID("set-votes"));
    assert(!ui()->store.set.votes);
    click(ID("set-votes"));
    assert(ui()->store.set.votes);
}

// Any view on any device, and back with nothing but the arrows.
static void views(void)
{
    click(id_at(ID("topic-page"), 2));
    click(ID("set-view"));
    for (int i = 0; i < 4; i++) key(c, PIPE_KEY_DOWN);
    key(c, PIPE_KEY_ENTER);
    settle(c, 500);
    assert(ui()->store.set.view == 1 + PIPE_FORM_TV && ui()->tv);
    picture("tv-look");
    nav_tab(ui(), PG_HOME);
    settle(c, 700);
    picture("tv-home");
    nav_tab(ui(), PG_SEARCH);
    static const char *const langs[] = {"en", "ru", "ar"};
    for (int size = 0; size < 4; size++) {   // every key of every language fits
        for (int l = 0; l < COUNT(langs); l++) {
            ui()->store.set.size = size;
            scopy(ui()->store.set.language, sizeof ui()->store.set.language, langs[l]);
            settle(c, 120);
            int keys = 0;
            for (int i = 0; i < ui()->n_hits; i++) {
                const Hit *h = &ui()->hits[i];
                if (h->group != GROUP_KEYS) continue;
                keys++;
                assert(h->r.y >= 0 && h->r.y + h->r.h <= H + 0.5f && h->r.x >= 0 && h->r.x + h->r.w <= W);
            }
            assert(keys > 25);
        }
    }
    picture("tv-keys");
    ui()->store.set.language[0] = 0;
    ui()->store.set.size = 1;
    nav_tab(ui(), PG_SETTINGS);
    settle(c, 300);
    for (int i = 0; i < 6 && ui()->focus != id_at(ID("topic-page"), 2); i++) {   // resting on a topic shows its page
        if (focus_group(ui()) == GROUP_RAIL) key(c, PIPE_KEY_RIGHT);
        else key(c, PIPE_KEY_DOWN);
        settle(c, 100);
    }
    assert(top(c)->tab == 3);
    key(c, PIPE_KEY_RIGHT);
    assert(ui()->focus == ID("set-view"));
    key(c, PIPE_KEY_ENTER);
    settle(c, 200);
    assert(ui()->menu.kind == MENU_CHOICE);
    for (int i = 0; i < 3; i++) key(c, PIPE_KEY_UP);
    key(c, PIPE_KEY_ENTER);
    settle(c, 300);
    assert(!ui()->store.set.view && !ui()->tv);
}

static void lists(void)
{
    Store *s = &ui()->store;
    Item *a = s->feed.v[0], *b = s->feed.v[1];
    int fav = store_list_new(s, S("Favourites"));
    assert(fav == 0 && store_list_new(s, S("Favourites")) == 0);
    assert(store_list_toggle(s, fav, a) && store_list_toggle(s, fav, b));
    int more = store_list_new(s, S("Watch later"));
    assert(more == 1 && store_list_toggle(s, more, a) && !store_list_toggle(s, more, a) && !s->lists[more].items.n);
    Buf json = {0};
    store_json(&json, s);
    Arena m = {0};
    Store again;
    store_init(&again);
    store_parse(&again, json_parse(&m, (Str){json.p, json.n}));
    assert(again.n_lists == 2 && again.lists[0].items.n == 2 && !strcmp(again.lists[1].name, "Watch later"));
    store_free(&again);
    store_init(&again);
    store_parse(&again, json_parse(&m, S("{\"lists\":[1,{\"name\":3},{\"name\":\"\"},{\"name\":\"x\",\"items\":7},{\"items\":[]}]}")));
    assert(again.n_lists <= 1);
    store_free(&again);
    arena_free(&m);
    buf_free(&json);

    nav_tab(ui(), PG_LIBRARY);
    settle(c, 400);
    click(id_at(ID("library-list"), 0));
    assert(top(c)->tab == 3);
    picture("library");
    c = swap(c, "own list");
    click(ID("library-sort"));
    key(c, PIPE_KEY_DOWN);
    key(c, PIPE_KEY_DOWN);
    key(c, PIPE_KEY_ENTER);
    settle(c, 300);
    assert(ui()->store.set.sort == 1);
    click(ID("list-delete"));
    assert(ui()->store.n_lists == 2);   // it asks first
    click(ID("list-delete"));
    assert(ui()->store.n_lists == 1 && !strcmp(ui()->store.lists[0].name, "Watch later"));
}

// On a TV everything about a video is beside it while it plays, and what comes next is below it.
static void beside(void)
{
    static const char *const names[] = {NULL, "tv-next", "tv-comments", "tv-chapters", "tv-about"};
    ui()->store.set.view = 1 + PIPE_FORM_TV;
    settle(c, 400);
    key(c, PIPE_KEY_UP);   // the controls show
    settle(c, 300);
    assert(find(ID("panel-comments")));
    focus_set(ui(), ID("panel-comments"));
    key(c, PIPE_KEY_ENTER);
    settle(c, 700);
    assert(ui()->w.panel == PANEL_COMMENTS && watch_playing(ui()));
    for (int i = PANEL_NEXT; i < PANEL_KINDS; i++) {
        if (i == PANEL_CHAPTERS && !ui()->w.n_chapters)
            continue;
        focus_set(ui(), id_at(ID("panel-tab"), (u64)i));
        key(c, PIPE_KEY_ENTER);
        settle(c, 600);
        assert(ui()->w.panel == i && watch_playing(ui()));
        picture(names[i]);
    }
    fake_status = PIPE_PLAYER_BUFFERING, fake_ahead = 1200000;
    settle(c, 900);
    picture("tv-loads-beside");
    fake_status = PIPE_PLAYER_OPENING;
    ui()->w.begun = false, ui()->w.opened_at = ui()->now, ui()->store.set.load_ms = 3000;
    tv_panel(ui(), PANEL_NONE);
    settle(c, 1000);
    picture("tv-loads");
    fake_status = -1, fake_ahead = 60000000;
    tv_panel(ui(), PANEL_ABOUT);
    settle(c, 700);
    watch_pause(ui(), true);
    settle(c, 600);
    c = swap_but(c, "beside the picture", tv_panel_rect(ui()));
    assert(ui()->w.panel == PANEL_ABOUT);
    watch_pause(ui(), false);
    key(c, PIPE_KEY_BACK);
    settle(c, 600);
    assert(!ui()->w.panel && top(c)->kind == PG_WATCH && watch_playing(ui()));
    for (int i = 0; i < 6 && top(c)->scroll.pos < 100; i++) key(c, PIPE_KEY_DOWN), settle(c, 200);
    settle(c, 500);
    assert(top(c)->scroll.pos > 100 && watch_playing(ui()));
    picture("tv-below");
}

static void watching(void)
{
    ui()->store.set.skip = 1;
    watch_open(ui(), ui()->store.feed.v[0]);
    nav_push(ui(), page_new(PG_WATCH, ""));
    step(c, NULL, 0);
    settle(c, 120);
    picture("loading");
    settle(c, 1500);
    Watch *w = &ui()->w;
    assert(watch_playing(ui()) && w->n_skips == 2 && w->likes == 48211 && w->dislikes == 913);
    picture("watch");
    watch_seek(ui(), 199500000);
    for (int i = 0; i < 200 && !w->skips[0].done; i++) settle(c, 20);
    assert(watch_position(ui()) >= 230000000 && w->skips[0].done && ui()->toast_until > now);
    settle(c, 100);
    picture("skipped");
    click(ID("save-to"));
    assert(ui()->menu.kind == MENU_LISTS);
    picture("lists");
    click(id_at(ID("entry"), 100 * MENU_LISTS));
    assert(!ui()->menu.kind && ui()->store.lists[0].items.n == 1);
    watch_pause(ui(), true);
    ui()->toast_until = 0;
    settle(c, 600);
    c = swap_but(c, "after a jump", (Rect){860, 0, 420, 720});
    w = &ui()->w;
    assert(w->skips[0].done && !w->skips[1].done && w->likes == 48211);
    watch_pause(ui(), false);
    watch_seek(ui(), 205000000);   // going back into it shows it
    settle(c, 900);
    assert(watch_position(ui()) < 225000000);   // it ends at 230 s
    watch_seek(ui(), 299500000);   // an intro is only skipped when wanted
    settle(c, 1500);
    assert(watch_position(ui()) < 315000000);

    beside();
    ui()->store.set.view = 0;
    settle(c, 200);
    watch_close(ui());
}

static void again(void)
{
    Retry r = {0};
    ui()->now = 1000000000;
    assert(!retry_due(ui(), &r, XE_UNAVAILABLE) && !r.at);   // that will not change by asking again
    int tries = 0;
    for (int s = 0; s < 100; s++, ui()->now += 1000000000)
        tries += retry_due(ui(), &r, XE_OFFLINE);
    assert(tries == 4);
    ui()->now = now;
}

int main(void)
{
    Arena a = {0};
    host.data_dir = arena_fmt(&a, "/tmp/pipe-pages-%d", (int)getpid());
    host.cache_dir = arena_fmt(&a, "/tmp/pipe-pages-%d-cache", (int)getpid());
    assert(dir_make(host.data_dir) && dir_make(host.cache_dir));
    open_gl();
    core = pipe_core_entry(PIPE_ABI);
    assert(core);
    c = start(NULL);
    core->adopt(c, NULL);
    settle(c, 200);
    ui()->store.topics = 3;
    feed_restart(ui());
    settle(c, 900);
    drop_live(ui());
    settings();
    views();
    lists();
    watching();
    again();
    core->destroy(c);
    stop_old();
    dir_remove(host.data_dir);
    dir_remove(host.cache_dir);
    arena_free(&a);
    puts("ok");
    return 0;
}
