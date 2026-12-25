// What a phone shows while something goes on: the rings of a video that loads, waits or could not be opened, the
// countdown to the next one, and the short notices. Every sign has to come, leave, and let the screen rest.
#include "touch_harness.h"

static Item *made(const char *url)
{
    XVideo v = {.id = S("x"), .url = str(url), .title = S("A film that takes its time"), .channel = S("Slow Kitchen"),
                .thumb = S("https://video.invalid/thumb/7.png"), .duration_s = 600, .views = 1200, .published = S("3 days ago")};
    return item_new(&v);
}

static bool there(u64 id)
{
    for (int i = 0; i < ui()->n_hits; i++)
        if (ui()->hits[i].id == id) return true;
    return false;
}

// The worker answers when it can: wait for what is meant, not for a time.
#define AWAIT(what)                              \
    do {                                         \
        for (int i_ = 0; i_ < 200 && !(what); i_++) \
            settle(c, 50);                       \
        assert(what);                            \
    } while (0)

static void loads(bool light)
{
    ui()->store.set.light = light;
    Item *it = made("https://video.invalid/watch/7");
    fake_status = PIPE_PLAYER_OPENING;
    ui()->store.set.load_ms = 4000;
    watch_open(ui(), it);
    nav_push(ui(), page_new(PG_WATCH, ""));
    settle(c, 900);
    assert(!ui()->w.begun);
    ui()->w.controls_until = 0;
    settle(c, 500);
    picture(light ? "load-open-light" : "load-open");
    watch_controls(ui());
    settle(c, 300);
    picture(light ? "load-controls-light" : "load-controls");
    fake_status = -1;
    AWAIT(ui()->w.begun);
    fake_status = PIPE_PLAYER_BUFFERING;
    fake_ahead = 1800000;
    ui()->w.controls_until = 0;
    settle(c, 900);
    picture(light ? "load-buffer-light" : "load-buffer");
    nav_back(ui(), false);
    settle(c, 900);
    picture(light ? "load-mini-light" : "load-mini");
    fake_status = -1;
    fake_ahead = 60000000;
    watch_close(ui());
    settle(c, 700);
    free(it);
}

static void fails(void)
{
    Item *it = made("https://video.invalid/broken/7");
    watch_open(ui(), it);
    nav_push(ui(), page_new(PG_WATCH, ""));
    AWAIT(ui()->w.error && ui()->w.retry.at && there(ID("retry")));
    float left = retry_left(ui(), &ui()->w.retry);
    assert(left > 0 && left <= 1);
    picture("fail-first");
    AWAIT(ui()->w.retry.n >= 1);   // it did so by itself
    settle(c, 1200);
    picture("fail-second");
    watch_close(ui());
    settle(c, 500);
    free(it);
    do_search(ui(), S("offline"));
    settle(c, 1200);
    picture("fail-page");
    nav_back(ui(), false);
    settle(c, 900);
}

static void follows(void)
{
    Item *it = made("https://video.invalid/watch/7");
    ui()->store.set.autoplay = true;
    watch_open(ui(), it);
    nav_push(ui(), page_new(PG_WATCH, ""));
    settle(c, 1200);
    fake_status = PIPE_PLAYER_ENDED;
    AWAIT(ui()->w.next_at && there(ID("next-now")));
    picture("next");
    ui()->w.next_cancelled = true, ui()->w.next_at = 0;
    fake_status = -1;
    watch_close(ui());
    settle(c, 500);
    free(it);
}

static void notices(void)
{
    nav_tab(ui(), PG_HOME);
    settle(c, 900);
    static const TextId some[] = {T_NOW_SAVED, T_QUEUED, T_COPIED, T_SOUND_ON};
    static const char *const files[] = {"toast-saved", "toast-queued", "toast-copied", "toast-sound"};
    for (int i = 0; i < COUNT(some); i++) {
        ui_toast(ui(), some[i]);
        settle(c, 300);
        picture(files[i]);
    }
    watch_volume(ui(), 0.6f);
    settle(c, 60);
    picture("toast-volume");
    Str skipped = fmt_fill(ui(), str(text_in(ui()->lang, T_SKIPPED)), S("30"));
    scopy(ui()->toast, sizeof ui()->toast, skipped.p);
    ui()->toast_until = ui()->now + 3000000000;
    settle(c, 300);
    picture("toast-skipped");
    ui()->toast_until = 0;
    settle(c, 1500);
    now += 16666667;
    assert(frame_at(c, NULL, 0) > UINT64_C(100000000));   // nothing moves any more
}

// How red the pixel is that lies this far from the middle in the direction of `turn`.
static int red(const u8 *p, float turn, float away)
{
    int x = (int)(360 + sinf(turn * 6.2831853f) * away), y = (int)(400 - cosf(turn * 6.2831853f) * away);
    return p[((H - 1 - y) * W + x) * 4];
}

static void arcs(void)
{
    Gfx *g = ui()->g;
    for (int mirrored = 0; mirrored < 2; mirrored++) {
        gfx_begin(g, W, H, 0x000000ff);
        gfx_mirror(g, mirrored);
        gfx_arc(g, 360, 400, 100, 12, 0, 0.25f, 0xff0000ff, 0xff0000ff);
        gfx_arc(g, 360, 400, 200, 12, 0, 1, 0xff000080, 0xff000080);
        gfx_arc(g, 360, 400, 0, 12, 0, 1, 0xff0000ff, 0xff0000ff);     // nothing to draw
        gfx_arc(g, 360, 400, 50, 12, 0.5f, 0.5f, 0xff0000ff, 0xff0000ff);
        gfx_end(g);
        u8 *p = grab();
        float in = mirrored ? 0.875f : 0.125f;
        assert(red(p, in, 100) == 255 && !red(p, 1 - in, 100) && !red(p, 0.5f, 100));
        assert(!red(p, in, 90) && !red(p, in, 110) && !red(p, 0.5f, 50));
        // Half covering once everywhere: no seam where the pieces or the ends of a whole ring meet.
        for (int i = 0; i < 720; i++) {
            int v = red(p, (float)i / 720, 200);
            assert(v >= 126 && v <= 130);
        }
        free(p);
    }
}

int main(void)
{
    begin();
    arcs();
    loads(false);
    loads(true);
    ui()->store.set.light = false;
    fails();
    follows();
    notices();
    end();
    return 0;
}
