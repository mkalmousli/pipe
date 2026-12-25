// A phone in the hand for the tests: a core with invented videos, one finger, and frames as a screen shows them.
#pragma once
#define UI_SIZE W = 720, H = 1520
#include "ui_harness.h"

static Arena names;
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

__attribute__((unused)) static void tap(float x, float y)
{
    finger(PIPE_EV_POINTER_DOWN, x, y);
    finger(PIPE_EV_POINTER_UP, x, y);
}

__attribute__((unused)) static PageKind top_kind(void) { return page_top(ui())->kind; }

static const Hit *find(u64 id)
{
    for (int i = 0; i < ui()->n_hits; i++)
        if (ui()->hits[i].id == id) return &ui()->hits[i];
    return NULL;
}

__attribute__((unused)) static void tap_on(u64 id)
{
    const Hit *h = find(id);
    assert(h);
    tap(h->r.x + h->r.w / 2, h->r.y + h->r.h / 2);
    settle(c, 200);
}

static void begin(void)
{
    char data[] = "ui-data-XXXXXX", cache[] = "ui-cache-XXXXXX";
    assert(mkdtemp(data) && mkdtemp(cache));
    char here[1024];
    assert(getcwd(here, sizeof here));
    host.data_dir = arena_fmt(&names, "%s/%s", here, data);
    host.cache_dir = arena_fmt(&names, "%s/%s", here, cache);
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
}

static void end(void)
{
    core->destroy(c);
    stop_old();
    dir_remove(host.data_dir);
    dir_remove(host.cache_dir);
    arena_free(&names);
    puts("ok");
}
