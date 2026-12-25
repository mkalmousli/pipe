// What surrounds a page: the rail on wide windows and TVs, header and tab bar on phones, short notices.
#include <math.h>

#include "ui.h"

static const struct { PageKind kind; Icon icon; TextId name; } tabs[] = {
    {PG_HOME, IC_HOME, T_HOME}, {PG_TOPICS, IC_TOPICS, T_TOPICS}, {PG_SEARCH, IC_SEARCH, T_SEARCH}, {PG_LIBRARY, IC_LIBRARY, T_LIBRARY},
    {PG_SETTINGS, IC_SETTINGS, T_SETTINGS}};

static const int rail_order[COUNT(tabs)] = {2, 0, 1, 3, 4};   // search on top; in the bar of a phone it is in the middle

bool touch_ui(const Ui *ui)
{
    return ui->form == PIPE_FORM_TOUCH;
}

float bar_h(const Ui *ui)
{
    return ui->wide ? 0 : UX(60) + ui->in_b;
}

float rail_w(const Ui *ui)
{
    return ui->wide ? UX(ui->tv ? 92 : 84) + ui->in_l : 0;
}

static float header_h(const Ui *ui)
{
    if (ui->tv || (!ui->wide && page_top(ui)->kind == PG_WATCH))
        return ui->tv ? 0 : ui->in_t;
    return UX(ui->wide ? 72 : 60) + ui->in_t;
}

void shell_layout(Ui *ui)
{
    const Page *top = page_top(ui);
    bool lying = touch_ui(ui) && ui->H < UX(480) && ui->W > ui->H;   // a phone turned for watching
    ui->immersive = top->kind == PG_WATCH && (ui->tv || ui->w.immersive || lying);
    ui->pad = UX(ui->tv ? 32 : ui->wide ? 32 : 16);
    if (ui->immersive) {
        ui->view = (Rect){0, 0, ui->W, ui->H};
        ui->pad = UX(ui->tv ? 56 : 24);
        return;
    }
    float x = rail_w(ui), y = header_h(ui);
    ui->view = (Rect){x, y, ui->W - x - (ui->tv ? 0 : ui->in_r), ui->H - y - bar_h(ui)};
}

static void tab(Ui *ui, int i, Rect r)
{
    bool on = nav_root(ui) == tabs[i].kind;
    u32 st = hit(ui, id_at(ID("tab"), (u64)i), r, HIT_FOCUS | (on ? HIT_ENTRY : 0));
    const Theme *t = ui->t;
    float sel = anim(ui, id_at(ID("tab-on"), (u64)i), on ? 1 : 0, 180), up = anim(ui, id_at(ID("tab-up"), (u64)i),
                                                                                  st & (HOT | HELD) ? 1 : 0, 120);
    float cx = r.x + r.w / 2, th = text_h(ui, FONT_BOLD, TS_TINY), pw = UX(56), ph = UX(32);
    float y = r.y + (r.h - ph - th - UX(4)) / 2;
    Color c = mix_color(t->text2, t->accent_text, sel);
    bool big = !ui->wide && tabs[i].kind == PG_SEARCH;   // the middle of a phone's bar, always in the accent
    if (big) {
        float d = UX(48) * (1 - 0.06f * up);
        c = t->on_accent;
        y = r.y + (r.h - ph) / 2;
        gfx_rect(ui->g, (Rect){cx - d / 2, r.y + (r.h - d) / 2, d, d}, d / 2, mix_color(t->accent, t->text, 0.12f * sel));
        up = 0;
    }
    gfx_rect(ui->g, (Rect){cx - pw / 2, y, pw, ph}, ph / 2, with_alpha(t->accent, big ? 0 : 0.16f * sel));
    gfx_rect(ui->g, (Rect){cx - pw / 2, y, pw, ph}, ph / 2, with_alpha(t->hover, 0.6f * up * (1 - sel)));
    draw_icon(ui, tabs[i].icon, cx, y + ph / 2, UX(22), c);
    if (!big)
        draw_text_mid(ui, FONT_BOLD, TS_TINY, (Rect){r.x, y + ph + UX(4), r.w, th}, c, T(tabs[i].name));
    if (ui->tv && on && (st & CLICKED) && page_top(ui)->kind == tabs[i].kind) {
        ui->focus = 0;   // it is open already: into the page
        ui_need(ui, 0);
    } else if (st & CLICKED) {
        nav_tab(ui, tabs[i].kind);
    } else if (ui->tv && !on && (st & FOCUSED)) {   // resting on a tab opens it
        const u64 rest = UINT64_C(280000000);
        u64 since = ui->now - ui->focus_at;
        if (since >= rest) {
            nav_tab(ui, tabs[i].kind);
            ui->nav_stay = true;
        } else {
            ui_need(ui, rest - since);
        }
    }
}

static void rail(Ui *ui)
{
    float w = UX(ui->tv ? 84 : 84), x = ui->in_l + UX(ui->tv ? 8 : 0), y = ui->in_t + UX(ui->tv ? 32 : 20);
    draw_mark(ui, x + (w - UX(32)) / 2, y, UX(32));
    y += UX(ui->tv ? 64 : 56);
    ui->group = GROUP_RAIL;
    for (int i = 0; i < COUNT(tabs); i++, y += UX(72))
        tab(ui, rail_order[i], (Rect){x + UX(6), y, w - UX(12), UX(64)});
    ui->group = GROUP_PAGE;
}

static void tab_bar(Ui *ui)
{
    float h = bar_h(ui), y = ui->H - h, w = (ui->W - ui->in_l - ui->in_r) / COUNT(tabs);
    gfx_rect(ui->g, (Rect){0, y, ui->W, h}, 0, ui->t->surface);
    hit(ui, ID("bar"), (Rect){0, y, ui->W, h}, HIT_BLOCK);
    ui->group = GROUP_RAIL;
    for (int i = 0; i < COUNT(tabs); i++)
        tab(ui, i, (Rect){ui->in_l + (float)i * w, y, w, UX(60)});
    ui->group = GROUP_PAGE;
}

static void header(Ui *ui)
{
    const Page *top = page_top(ui);
    float h = header_h(ui), cy = ui->in_t + (h - ui->in_t) / 2, x = rail_w(ui) + (ui->wide ? ui->pad : UX(8) + ui->in_l);
    float right = ui->W - ui->in_r - ui->pad;
    gfx_rect(ui->g, (Rect){0, 0, ui->W, h}, 0, ui->t->bg);
    if (top->scroll.pos > 1)
        gfx_rect(ui->g, (Rect){rail_w(ui), h - 1, ui->W, 1}, 0, ui->t->line);
    hit(ui, ID("header"), (Rect){0, 0, ui->W, h}, HIT_BLOCK);
    ui->group = GROUP_HEADER;
    bool back = ui->n_pages > 1 && (ui->wide || top->kind == PG_LIST || top->kind == PG_SEARCH || top->kind == PG_QUEUE || (top->kind == PG_SETTINGS && top->tab));
    if (back && icon_button(ui, ID("back"), x + UX(22), cy, 44, IC_BACK, ui->t->text, HIT_QUIET))
        nav_back(ui, false);
    if (ui->wide) {
        float w = fminf(UX(560), right - x - UX(120)), mid = (x + right) / 2;
        search_box(ui, (Rect){mid - w / 2, cy - UX(22), w, UX(44)});
        sound_button(ui, ID("sound-top"), right, cy, ui->t->text);
    } else if (top->kind == PG_SEARCH) {
        float from = back ? x + UX(48) : ui->pad;
        search_box(ui, (Rect){from, cy - UX(22), right - from - UX(44), UX(44)});
        sound_button(ui, ID("sound-top"), right + UX(10), cy, ui->t->text);
    } else {
        float from = back ? x + UX(52) : ui->pad;
        Str title = top->kind == PG_TOPICS     ? T(T_TOPICS)
                    : top->kind == PG_LIBRARY    ? T(T_LIBRARY)
                    : top->kind == PG_QUEUE    ? T(T_QUEUE)
                    : top->kind == PG_SETTINGS ? settings_title(ui, top)
                    : top->about               ? top->about->v.title
                                               : T(T_APP);
        if (top->kind == PG_HOME) {
            draw_mark(ui, from, cy - UX(13), UX(26));
            from += UX(36);
        }
        float th = text_h(ui, FONT_BOLD, TS_TITLE);
        draw_line(ui, FONT_BOLD, TS_TITLE, from, cy - th / 2, right - from - UX(52), ui->t->text, title);
        if (top->kind != PG_SETTINGS)
            sound_button(ui, ID("sound-top"), right + UX(10), cy, ui->t->text);
    }
    ui->group = GROUP_PAGE;
}

static void toast(Ui *ui)
{
    bool on = ui->now < ui->toast_until;
    float v = anim(ui, ID("toast"), on ? 1 : 0, 200);
    if (on)
        ui_need(ui, ui->toast_until - ui->now);
    if (v <= 0)
        return;
    Str s = str(ui->toast);
    float w = fminf(text_w(ui, FONT_BOLD, TS_LABEL, s) + UX(40), ui->W - UX(32)), h = UX(44);
    float y = ui->H - (ui->immersive ? UX(112) : bar_h(ui) + UX(24)) - h * v - (ui->w.video && !ui->immersive && !ui->wide ? UX(64) : 0);
    Rect r = {roundf((ui->W - w) / 2), roundf(y), w, h};
    set_alpha(ui, v);
    gfx_shadow(ui->g, r, h / 2, UX(16), ui->t->shadow);
    gfx_rect(ui->g, r, h / 2, ui->t->text);
    draw_text_mid(ui, FONT_BOLD, TS_LABEL, inset(r, UX(16), 0), ui->t->bg, s);
    set_alpha(ui, 1);
}

void shell_top(Ui *ui)
{
    if (ui->immersive || ui->tv)
        return;
    if (ui->wide || page_top(ui)->kind != PG_WATCH)
        header(ui);
    else if (ui->in_t > 0)
        gfx_rect(ui->g, (Rect){0, 0, ui->W, ui->in_t}, 0, 0x000000ff);
}

void shell_tabs(Ui *ui)
{
    if (ui->wide)
        rail(ui);
    else
        tab_bar(ui);
}

void shell_over(Ui *ui)
{
    toast(ui);
    menu_draw(ui);
}

void shell_draw(Ui *ui)
{
    shell_top(ui);
    if (!ui->immersive)
        shell_tabs(ui);
    player_mini(ui);
    shell_over(ui);
}
