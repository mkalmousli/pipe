// The entry of the core and its life: create, prepare, adopt, frame ..., handoff, retired, destroy.
#include <stdio.h>
#include <stdlib.h>

#include "../third_party/monocypher/monocypher-ed25519.h"
#include "ui/ui.h"
#include "update/meta.h"

#ifndef PIPE_BUILD
#define PIPE_BUILD 1ull
#endif
#ifndef PIPE_VERSION
#define PIPE_VERSION "dev"
#endif
#ifndef PIPE_FEED
#define PIPE_FEED ""
#endif
#define PICTURES_NS UINT64_C(1500000000)   // so long prepare() waits for pictures
#define FONTS_NS UINT64_C(8000000000)      // and for fonts; the old core draws meanwhile, boxes instead of letters are worse
#define FADE_NS UINT64_C(180000000)        // gfx fades fresh pictures in; the first frame must not show that

typedef struct Core {
    PipeHost *host;
    Ui *ui;
    Buf state;            // what snapshot and handoff point to
    u64 prepared_at, pictures_at;
    size_t fonts_at;      // how much of the state was looked through for letters that need another font
    bool images, adopted, given;
} Core;

const char *core_version(void) { return PIPE_VERSION; }

static void log_sink(void *ctx, int level, const char *line)
{
    PipeHost *host = ctx;
    host->log(host, level, line);
}

static void *core_create(PipeHost *host)
{
    log_to(log_sink, host);
    Core *c = NEW(Core);
    c->host = host;
    c->ui = ui_new(host);
    c->ui->g = gfx_new(host);
    Buf roots = {0};
    if (host->runtime_dir && host->runtime_dir[0])
        buf_fmt(&roots, "%s/cacert.pem", host->runtime_dir);
    c->ui->http = http_new(roots.p && file_exists(roots.p) ? roots.p : NULL);
    buf_free(&roots);
    store_open(&c->ui->store, host);
    return c;
}

static void start_services(Core *c)
{
    Ui *ui = c->ui;
    if (!ui->x)
        ui->x = extract_new(c->host, ui->http);
    if (!ui->up)
        ui->up = update_new(c->host, ui->http, PIPE_FEED, PIPE_BUILD);
}

static int core_prepare(void *core, const PipeHandoff *preview, uint64_t budget_ns)
{
    Core *c = core;
    Ui *ui = c->ui;
    u64 now = now_ns();
    if (!c->prepared_at)
        c->prepared_at = now;
    int r = gfx_prepare(ui->g, budget_ns);
    if (r != 1)
        return r;
    if (!c->images) {
        gfx_images_start(ui->g, ui->http);
        c->images = true;
    }
    if (!preview || !preview->state || !preview->state_len) {
        start_services(c);   // nobody else is running: do not lose time
        return store_loaded(&ui->store);
    }
    if (now_ns() - now > budget_ns / 2)
        return 0;
    Str state = {preview->state, preview->state_len};
    bool fonts = now - c->prepared_at >= FONTS_NS || gfx_fonts_ready(ui->g, state, &c->fonts_at);
    if (!c->pictures_at && now - c->prepared_at < PICTURES_NS) {
        Arena a = {0};
        Str urls[MAX_PICTURES];
        int n = state_pictures(&a, state, urls, COUNT(urls));
        bool ready = gfx_images_ready(ui->g, urls, n);
        arena_free(&a);
        if (!ready)
            return 0;
        c->pictures_at = now;
    }
    return fonts && (!c->pictures_at || now - c->pictures_at > FADE_NS);
}

static void core_adopt(void *core, const PipeHandoff *from)
{
    Core *c = core;
    if (from && from->state && from->state_len)
        state_adopt(c->ui, (Str){from->state, from->state_len});
    if (from && from->player.ops) {
        if (c->ui->w.video) {
            c->ui->w.player = from->player;
            c->ui->w.awake = true;   // whatever the old core asked for, the next frame puts it right
        } else {
            from->player.ops->close(from->player.self);
        }
    }
    start_services(c);
    c->adopted = true;
}

static uint64_t core_frame(void *core, const PipeFrame *f)
{
    return ui_frame(((Core *)core)->ui, f);
}

static void core_snapshot(void *core, PipeHandoff *out)
{
    Core *c = core;
    c->state.n = 0;
    state_json(&c->state, c->ui);
    out->state = c->state.p;
    out->state_len = c->state.n;
}

static void begin_shutdown(Core *c, bool save)
{
    Ui *ui = c->ui;
    c->given = ui->given = true;
    gfx_images_shutdown(ui->g);
    if (ui->x)
        extract_shutdown(ui->x);
    if (ui->up)
        update_shutdown(ui->up);
    caption_loads_cancel(ui);
    store_shutdown(&ui->store, save);
}

static void core_handoff(void *core, PipeHandoff *out)
{
    Core *c = core;
    if (c->adopted)
        core_snapshot(c, out);
    Watch *w = &c->ui->w;
    if (w->boost && w->player.ops)   // the next core does not know about the finger on the picture
        w->player.ops->rate(w->player.self, w->rate);
    out->player = w->player;
    c->ui->w.player = (PipePlayer){0};
    begin_shutdown(c, false);   // the next core has the lists now and writes them
}

static bool all_stopped(Core *c)
{
    Ui *ui = c->ui;
    return caption_loads_stopped(ui) && (gfx_images_stopped(ui->g) || !c->images) && (!ui->x || extract_stopped(ui->x)) &&
           (!ui->up || update_stopped(ui->up)) && store_stopped(&ui->store) && player_live_count() == 0;
}

static void free_parts(Core *c)
{
    Ui *ui = c->ui;
    if (!ui)
        return;
    if (ui->x)
        extract_free(ui->x);
    if (ui->up)
        update_free(ui->up);
    ui->x = NULL;
    ui->up = NULL;
    gfx_free(ui->g);
    Http *http = ui->http;
    ui_free(ui);
    http_free(http);
    c->ui = NULL;
}

static int core_retired(void *core)
{
    Core *c = core;
    if (!c->ui)
        return 1;
    if (!all_stopped(c))
        return 0;
    free_parts(c);
    return 1;
}

static void core_destroy(void *core)
{
    Core *c = core;
    if (c->ui) {
        if (!c->given) {
            watch_close(c->ui);
            begin_shutdown(c, true);
        }
        for (u64 end = now_ns() + UINT64_C(4000000000); !all_stopped(c) && now_ns() < end;)
            sleep_ns(2000000);
        if (all_stopped(c))
            free_parts(c);
        else   // the program is ending; memory in use by a stuck thread stays
            LOGW("a thread did not stop in time");
    }
    buf_free(&c->state);
    free(c);
    log_to(NULL, NULL);
}

// ---- self test: no window, no files, no network ----
static bool test_json(void)
{
    Arena a = {0};
    const J *o = json_parse(&a, S("{\"a\":[1,{\"b\":\"\\u00e9x\"}],\"n\":-2.5e1,\"t\":true}"));
    bool ok = o && str_eq(json_str(json_at(json_get(o, "a"), 1), "b"), S("\xc3\xa9x")) && json_num(o, "n", 0) == -25 &&
              json_bool(o, "t", false) && !json_parse(&a, S("{\"a\":"));
    arena_free(&a);
    return ok;
}

static bool test_meta(void)
{
    u8 seed[32] = {7}, secret[64], key[32];
    crypto_ed25519_key_pair(secret, key, seed);
    CoreMeta m = {.abi = PIPE_ABI, .build = 42, .size = 7, .version = "1", .platform = "test", .file = "core.so"}, back;
    Buf text = {0};
    char err[128];
    meta_write(&text, &m, secret);
    bool ok = meta_verify((Str){text.p, text.n}, key, &back, err, sizeof err) && back.build == 42;
    if (text.n > 30)
        text.p[20] ^= 1;
    ok = ok && !meta_verify((Str){text.p, text.n}, key, &back, err, sizeof err);
    buf_free(&text);
    return ok;
}

static int core_self_test(char *err, size_t err_len)
{
    const char *bad = !test_json() ? "the JSON reader is broken" : !test_meta() ? "the signature check is broken" : NULL;
    if (bad) {
        scopy(err, err_len, bad);
        return 1;
    }
    return player_self_test(err, err_len) ? 0 : 1;
}

PIPE_EXPORT const PipeCore *pipe_core_entry(uint32_t host_abi);
const PipeCore *pipe_core_entry(uint32_t host_abi)
{
    static const PipeCore core = {
        .size = sizeof core, .abi = PIPE_ABI, .build = PIPE_BUILD, .version = PIPE_VERSION, .self_test = core_self_test,
        .create = core_create, .prepare = core_prepare, .adopt = core_adopt, .frame = core_frame, .snapshot = core_snapshot,
        .handoff = core_handoff, .retired = core_retired, .destroy = core_destroy};
    return host_abi == PIPE_ABI ? &core : NULL;
}
