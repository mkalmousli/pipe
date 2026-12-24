// Music in a pocket: the queue, what the notification can do, only the sound, and searching for songs.
#include "touch_harness.h"

static const Hit *find(u64 id)
{
    for (int i = 0; i < ui()->n_hits; i++)
        if (ui()->hits[i].id == id) return &ui()->hits[i];
    return NULL;
}

static void tap_on(u64 id)
{
    const Hit *h = find(id);
    assert(h);
    tap(h->r.x + h->r.w / 2, h->r.y + h->r.h / 2);
    settle(c, 200);
}

static void media(int key_)
{
    key(c, key_);
    settle(c, 200);
}

static bool plays(const char *title) { return !strcmp(ui()->w.video->v.title.p, title) && !strcmp(told.title, title); }

// The queue in a pocket: everything the notification can do, and the page where it is put in order.
static void queue(void)
{
    Store *s = &ui()->store;
    items_clear(&s->queue);
    items_clear(&s->played);
    s->set.repeat = REPEAT_OFF;
    char name[5][200];
    for (int i = 0; i < 5; i++) scopy(name[i], sizeof name[i], s->feed.v[i]->v.title.p);
    Item *first = item_dup(s->feed.v[0]);
    for (int i = 1; i < 5; i++) store_queue(s, s->feed.v[i], false);
    watch_open(ui(), first);
    free(first);
    settle(c, 900);
    assert(plays(name[0]) && awake && told.open && (told.flags & PIPE_NOW_PLAYING) && (told.flags & PIPE_NOW_SHUFFLE));
    int calls = told.calls;
    settle(c, 1000);
    assert(told.calls - calls <= 4);   // time alone is no news; the clock of the tests runs ahead of the made-up player
    media(PIPE_KEY_NEXT);
    assert(plays(name[1]) && s->queue.n == 3 && s->played.n == 1 && awake);
    media(PIPE_KEY_PREV);
    assert(plays(name[0]) && s->queue.n == 4 && !s->played.n);
    settle(c, 700);
    PipeEvent to = {.type = PIPE_EV_SEEK, .x = 61.5f};
    beat(&to, 1);
    settle(c, 100);
    assert(llabs(watch_position(ui()) - 61500000) < 2000000 && llabs(told.position_us - 61500000) < 2000000);
    media(PIPE_KEY_PREV);   // from the middle it goes to the beginning
    assert(plays(name[0]) && watch_position(ui()) < 3000000);
    media(PIPE_KEY_PAUSE);
    assert(!awake && !(told.flags & PIPE_NOW_PLAYING));
    media(PIPE_KEY_PLAY);

    nav_push(ui(), page_new(PG_QUEUE, ""));
    settle(c, 900);
    assert(top_kind() == PG_QUEUE);
    picture("queue-page");
    const Hit *grip = find(id_at(ID("queue-grip"), 0));   // the first one goes behind the third
    assert(grip);
    float x = grip->r.x + grip->r.w / 2, y = grip->r.y + grip->r.h / 2, step = find(id_at(ID("queue-grip"), 1))->r.y - grip->r.y;
    finger(PIPE_EV_POINTER_DOWN, x, y);
    for (int i = 1; i <= 10; i++) finger(PIPE_EV_POINTER_MOVE, x, y + step * 2.1f * (float)i / 10);
    settle(c, 200);
    picture("queue-moving");
    finger(PIPE_EV_POINTER_UP, x, y + step * 2.1f);
    settle(c, 200);
    assert(!ui()->grabbed && !strcmp(s->queue.v[2]->v.title.p, name[1]) && !strcmp(s->queue.v[0]->v.title.p, name[2]));
    tap_on(id_at(ID("queue-gone"), 0));
    assert(s->queue.n == 3 && !strcmp(s->queue.v[0]->v.title.p, name[3]));
    tap_on(id_at(ID("queue-row"), 1));   // passes over one
    assert(plays(name[1]) && s->queue.n == 1 && s->played.n == 2 && !strcmp(s->played.v[0]->v.title.p, name[3]) && top_kind() == PG_QUEUE);
    queue_back(ui(), 1);
    settle(c, 200);
    assert(plays(name[0]) && s->queue.n == 3 && !s->played.n && !strcmp(s->queue.v[0]->v.title.p, name[3]) &&
           !strcmp(s->queue.v[1]->v.title.p, name[1]));
    tap_on(ID("queue-repeat"));
    assert(s->set.repeat == REPEAT_ALL);
    for (int i = 0; i < 4; i++) media(PIPE_KEY_NEXT);
    assert(plays(name[0]) && s->queue.n == 2 && s->played.n == 1);   // all the way round
    s->set.repeat = REPEAT_OFF;

    PipeEvent away = {.type = PIPE_EV_SUSPEND}, here = {.type = PIPE_EV_RESUME};   // in the background it goes on by itself
    beat(&away, 1);
    settle(c, 700);
    char was[200];
    scopy(was, sizeof was, told.title);
    watch_seek(ui(), ui()->w.ps.duration_us);
    settle(c, 1500);
    assert(strcmp(was, told.title) && awake);
    beat(&here, 1);
    settle(c, 100);
    media(PIPE_KEY_CLOSE);
    assert(!ui()->w.video && !told.open && !awake);
    picture("queue-closed");
    items_clear(&s->queue);
    items_clear(&s->played);
    nav_tab(ui(), PG_HOME);
    settle(c, 900);
    watch_open(ui(), s->feed.v[0]);
    settle(c, 900);
}

// One switch turns the picture off for everything: what plays, what follows, and what is searched for.
static void only_sound(void)
{
    Store *s = &ui()->store;
    watch_open(ui(), s->feed.v[2]);
    settle(c, 900);
    assert(!s->set.sound_only && ui()->w.ps.height > 0 && watch_playing(ui()));
    nav_push(ui(), page_new(PG_WATCH, ""));
    settle(c, 900);
    if (!find(ID("sound-only-touch"))) tap(360, 200);   // the controls
    settle(c, 200);
    picture("controls");
    tap_on(ID("sound-only-touch"));
    settle(c, 600);
    assert(s->set.sound_only && ui()->w.ps.height == 0 && watch_playing(ui()) && awake);
    ui()->toast_until = 0;
    settle(c, 4000);
    assert(find(ID("sound-only-touch")));   // the way back stays in sight
    picture("only-sound");
    PipeEvent away = {.type = PIPE_EV_SUSPEND}, here = {.type = PIPE_EV_RESUME};
    beat(&away, 1);
    settle(c, 300);
    beat(&here, 1);
    settle(c, 300);
    assert(watch_playing(ui()) && ui()->w.ps.height == 0);
    watch_play_next(ui());
    settle(c, 900);
    assert(watch_playing(ui()) && ui()->w.ps.height == 0);
    nav_push(ui(), page_new(PG_QUEUE, ""));
    settle(c, 900);
    picture("only-sound-queue");

    do_search(ui(), S("soft rain"));
    settle(c, 1500);
    assert(top_kind() == PG_SEARCH && page_top(ui())->tab == 1 && page_top(ui())->items.n);
    picture("songs");
    tap_on(ID("sound-top"));
    settle(c, 600);
    assert(!s->set.sound_only && ui()->w.ps.height > 0 && watch_playing(ui()));

    PipeEvent off = {.type = PIPE_EV_SUSPEND};   // nobody looks: the picture is not loaded either
    beat(&off, 1);
    settle(c, 600);
    assert(ui()->w.ps.height == 0 && watch_playing(ui()));
    beat(&here, 1);
    settle(c, 600);
    assert(ui()->w.ps.height > 0 && watch_playing(ui()));
}

int main(void)
{
    begin();
    queue();
    only_sound();
    watch_close(ui());
    end();
    return 0;
}
