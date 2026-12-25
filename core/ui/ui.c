// The frame: answers from other threads, input, drawing, and when to come back.
#include <stddef.h>
#include <math.h>
#include <stdlib.h>

#include "ui.h"

Ui *ui_new(PipeHost *host)
{
    Ui *ui = NEW(Ui);
    ui->host = host;
    ui->t = &theme_dark;
    ui->first = true;
    ui->alpha = ui->fade = 1;
    ui->u = 1;
    ui->in.x = ui->in.y = -1;
    ui->w = (Watch){.track = -1, .max_height = -1, .rate = 1};
    ui->pages[ui->n_pages++] = page_new(PG_HOME, "");
    // One block, big enough for every frame: from then on drawing does not allocate.
    arena_alloc(&ui->frame, 768 << 10);
    arena_reset(&ui->frame);
    store_init(&ui->store);
    return ui;
}

void ui_free(Ui *ui)
{
    menu_end(ui);
    watch_close(ui);
    feed_clear(ui);
    topics_free(ui);
    suggest_clear(&ui->suggest);
    page_free(ui->nav_page);
    motion_free(ui);
    while (ui->n_pages)
        page_free(ui->pages[--ui->n_pages]);
    store_free(&ui->store);
    arena_free(&ui->frame);
    free(ui);
}

void ui_need(Ui *ui, u64 ns)
{
    ui->next = MIN(ui->next, ns);
}

static int system_language(const Ui *ui)
{
    const PipeHost *h = ui->host;
    bool known = h->size >= offsetof(PipeHost, language) + sizeof h->language;   // an older host ends before it
    int lang = known ? lang_find(h->language) : 0;
    return MAX(lang, 0);
}

static void choose_language(Ui *ui)
{
    const char *set = ui->store.set.language;
    int lang = set[0] ? lang_find(set) : -1;
    ui->lang = lang >= 0 ? lang : system_language(ui);
    ui->mirror = !strcmp(lang_code(ui->lang), "ar");
}

int ui_second_language(const Ui *ui)
{
    const char *set = ui->store.set.keyboard;
    int lang = set[0] == '-' ? -1 : set[0] ? lang_find(set) : ui->lang ? 0 : system_language(ui);
    return lang == ui->lang ? -1 : lang;
}

void ui_toast(Ui *ui, TextId id)
{
    scopy(ui->toast, sizeof ui->toast, ui_text(id));
    ui->toast_until = ui->now + UINT64_C(2600000000);
    ui_need(ui, 0);
}

void ui_error_text(XError e, TextId *title, TextId *text)
{
    static const TextId table[][2] = {
        [XE_NONE] = {T_ERR_BROKEN, T_ERR_BROKEN_TEXT}, [XE_OFFLINE] = {T_ERR_OFFLINE, T_ERR_OFFLINE_TEXT},
        [XE_UNAVAILABLE] = {T_ERR_UNAVAILABLE, T_ERR_UNAVAILABLE_TEXT}, [XE_LOGIN] = {T_ERR_LOGIN, T_ERR_LOGIN_TEXT},
        [XE_BROKEN] = {T_ERR_BROKEN, T_ERR_BROKEN_TEXT}, [XE_CANCELLED] = {T_ERR_BROKEN, T_ERR_BROKEN_TEXT}};
    int i = (unsigned)e < COUNT(table) ? (int)e : XE_BROKEN;
    *title = table[i][0];
    *text = table[i][1];
}

static void take_answers(Ui *ui)
{
    for (XResult *r; ui->x && (r = extract_poll(ui->x));) {
        if (!page_result(ui, r) && !feed_result(ui, r) && !suggest_result(ui, r))
            watch_result(ui, r);
        xresult_free(r);
    }
}

void (*const page_draw[PG_KINDS])(Ui *, Page *) = {
    [PG_HOME] = home_page, [PG_TOPICS] = topics_page, [PG_SEARCH] = search_page, [PG_LIST] = list_page,
    [PG_LIBRARY] = library_page, [PG_SETTINGS] = settings_page, [PG_WATCH] = watch_page, [PG_QUEUE] = queue_page};

static void draw(Ui *ui)
{
    arena_reset(&ui->frame);
    ui->tick++;
    ui->n_pictures = 0;
    ui->t = ui->store.set.light ? &theme_light : &theme_dark;
    choose_language(ui);
    motion_step(ui);
    input_begin(ui);
    shell_layout(ui);
    gfx_begin(ui->g, (int)ui->W, (int)ui->H, ui->t->bg);
    gfx_mirror(ui->g, ui->mirror);
    set_alpha(ui, 1);
    if (touch_ui(ui)) {
        stage_draw(ui);
    } else {
        Page *p = page_top(ui);
        ui->fade = 1 - smooth(anim(ui, ID("page"), 0, 200));
        set_alpha(ui, 1);
        page_draw[p->kind](ui, p);
        ui->fade = 1;
        set_alpha(ui, 1);
        shell_draw(ui);
    }
    input_end(ui);
    gfx_end(ui->g);
    ui->first = false;
    ui->dt = 0;   // a second drawing in the same frame does not move anything
    nav_apply(ui);
}

static void measure(Ui *ui, const PipeFrame *f)
{
    float u = f->scale > 0.1f && f->scale < 16 ? f->scale : 1;
    static const float sizes[] = {0.92f, 1.06f, 1.2f, 1.36f}, tv_sizes[] = {0.92f, 1, 1.08f, 1.16f};
    const Settings *set = &ui->store.set;
    ui->form = set->view ? (u32)set->view - 1 : f->form;
    if (ui->form == PIPE_FORM_TV && f->width < f->height)   // a phone held upright has no place for it
        ui->form = f->form == PIPE_FORM_TV ? PIPE_FORM_TV : PIPE_FORM_TOUCH;
    ui->tv = ui->form == PIPE_FORM_TV;
    if (ui->tv)   // seen from three metres: the size of the screen decides, not its pixels
        u = fminf((float)f->height / 540, (float)f->width / 860);
    u *= (ui->tv ? tv_sizes : sizes)[CLAMP(set->size, 0, 3)];
    u64 passed = f->now_ns > ui->now ? f->now_ns - ui->now : 0;
    ui->dt = passed > UINT64_C(50000000) ? 1.f / 60 : (float)passed / 1e9f;
    ui->now = f->now_ns;
    ui->W = (float)f->width;
    ui->H = (float)f->height;
    ui->u = u;
    ui->in_l = f->inset_l;
    ui->in_t = f->inset_t;
    ui->in_r = f->inset_r;
    ui->in_b = f->inset_b;
    ui->wide = ui->tv || ui->W / u >= 700;
}

u64 ui_frame(Ui *ui, const PipeFrame *f)
{
    if (f->width <= 0 || f->height <= 0)
        return UINT64_MAX;
    ui->next = UINT64_MAX;
    measure(ui, f);
    store_loaded(&ui->store);
    take_answers(ui);
    for (int i = 0; i < f->n_events; i++) {
        if (!ui->laid_out)
            draw(ui);
        input_event(ui, &f->events[i]);
    }
    feed_update(ui);
    suggest_update(ui);
    watch_update(ui);
    draw(ui);
    now_update(ui);
    ui_need(ui, store_tick(&ui->store, ui->now));
    if (gfx_animating(ui->g) || !ui->laid_out || ui->ring_t > 0)
        ui_need(ui, 0);
    return ui->next;
}
