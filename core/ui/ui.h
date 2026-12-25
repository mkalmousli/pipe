// The user interface. State is kept in Ui; every frame is drawn from it from scratch, and every element that
// can be clicked or focused registers itself while it is drawn (hit). Events are matched against what the last
// drawing registered, and elements learn about their click when they are drawn next.
// Everything here belongs to the main thread.
#ifndef UI_UI_H
#define UI_UI_H
#include "../media/player.h"
#include "../update/update.h"
#include "captions.h"
#include "focus.h"
#include "scroll.h"
#include "store.h"
#include "strings.h"
#include "theme.h"

typedef struct Ui Ui;
#define ui_text(id) text_in(ui->lang, id)
#define T(id) str(ui_text(id))

// ---- pages ----
typedef enum { PG_HOME, PG_TOPICS, PG_SEARCH, PG_LIST, PG_LIBRARY, PG_SETTINGS, PG_WATCH, PG_QUEUE, PG_KINDS } PageKind;
enum { MAX_PAGES = 24, PAGE_ROWS = 4, PAGE_ITEMS = 600 };
typedef struct Retry { u64 at, last; int n; } Retry;   // see retry_due
typedef struct Page {
    PageKind kind;
    int tab;                       // section; SEARCH: 1 songs
    char *query;                   // SEARCH: the words, LIST: the address; never NULL
    Item *about;                   // LIST: the channel or playlist itself, may be NULL
    Items items;
    u64 ticket;                    // running request, 0 none
    bool more, asked;
    bool live;                     // SEARCH on a TV: asked for while typing, not a finished search yet
    XError error;
    char message[200];
    Retry retry;
    Scroll scroll, rows[PAGE_ROWS];
    u64 focus;                     // restored when the viewer comes back
} Page;

// ---- home feed ----
enum { FEED_SOURCES = 11 };
enum { SRC_SITE, SRC_SUB };         // suggested by the site, or new in a subscription
typedef struct FeedSource {
    Str query;                     // in Feed.arena
    XKind kind;
    int role;                      // SRC_*
    Items items;                   // arrived, not mixed in yet
    u64 ticket;
    int offset;
    bool done, failed;
} FeedSource;
enum { NEXT_LETTERS = 6 };
typedef struct Suggest {           // see suggest.c
    char text[512];                // what `words` are for
    char seen[512], asked[512];
    char *words[10];
    int n;
    u64 at, ticket;
} Suggest;
typedef struct Feed {
    Arena arena;
    FeedSource src[FEED_SOURCES];
    int n;
    u64 since;
    bool started, fresh;           // fresh: the visible list came from these sources, not from the last run
    XError error;
} Feed;

// ---- video ----
enum { MAX_HEIGHTS = 12, MAX_TRACKS = 60 };
typedef struct Track { char *lang, *name, *url; bool automatic; } Track;
typedef struct Comment { char *author, *text, *published; i64 likes; float h; } Comment;
typedef struct Chapter { i64 at_us; char *title; } Chapter;
enum { MAX_CHAPTERS = 100 };
typedef struct Skip { i64 from_us, to_us; int level; bool done; } Skip;
enum { MAX_SKIPS = 60 };
typedef struct CaptionLoad CaptionLoad;
enum { PANEL_NONE, PANEL_NEXT, PANEL_COMMENTS, PANEL_CHAPTERS, PANEL_ABOUT, PANEL_KINDS };
typedef struct Watch {
    Item *video;                   // NULL: nothing is open
    PipePlayer player;             // ops NULL while opening
    PipePlayerState ps;            // read once per frame
    u64 t_resolve, t_related, t_comments, t_extra;
    bool extra_asked, begun;       // begun: the first picture was there
    u64 opened_at;
    Retry retry;
    Skip skips[MAX_SKIPS];
    int n_skips;
    i64 likes, dislikes;           // -1 unknown
    bool final;                    // durable links arrived
    u64 refreshed_at;
    i64 start_us;
    bool paused;                   // what the viewer wants
    char *description;
    int heights[MAX_HEIGHTS], n_heights;
    Track tracks[MAX_TRACKS];
    int n_tracks, track;           // track -1: off
    Chapter chapters[MAX_CHAPTERS];
    int n_chapters;
    Captions captions;
    CaptionLoad *loads;            // running downloads, newest first
    Items related;
    bool related_done, comments_done, comments_more, comments_asked;
    Comment *comments;
    int n_comments;
    float comments_w;              // width their heights were measured for
    XError error;
    char message[200];
    int max_height;                // chosen for this video, -1: from the settings
    float rate;
    // what is on screen
    bool immersive, description_open, scrubbing, next_cancelled;
    i64 scrub_us, seek_us;         // seek_us: shown until the player got there
    u64 seek_until, controls_until, next_at, kept_at;
    u64 flash_at, tap_at;
    int flash;                     // seconds jumped, 0 none
    float tap_x;
    Rect rect;                     // where the page put it last
    bool boost;                    // double speed while a finger rests on the picture
    bool fill;                     // whole screen: cut the edges off instead of black bars
    bool awake;                    // the screen saver is held off
    int panel;                     // PANEL_*, TV: what is beside the picture
} Watch;

// ---- input and drawing ----
enum { HIT_FOCUS = 1, HIT_GRAB = 2, HIT_LONG = 4, HIT_ENTRY = 8, HIT_BLOCK = 16, HIT_QUIET = 32, HIT_FIRST = 64, HIT_NO_RING = 128,
       HIT_ADJUST = 256 };         // left and right change its value: ui->in.adjust
enum { HOT = 1, HELD = 2, FOCUSED = 4, CLICKED = 8, MENU = 16 };
enum { GROUP_RAIL = 1, GROUP_HEADER, GROUP_CONTROLS, GROUP_PAGE = 16, GROUP_KEYS = 18, GROUP_SUGGEST };
typedef struct Hit { u64 id; Rect r, clip; u32 flags; int group, layer, area; } Hit;
typedef struct Area { Scroll *s; Rect view; bool horizontal; int parent, layer; } Area;
typedef struct Anim { u64 id; float value, target; u32 used; } Anim;
enum { PULL_FAR = 72 };             // units the first page is pulled down to look for new videos
enum { MAX_HITS = 1024, MAX_AREAS = 24, MAX_ANIMS = 256, MAX_PICTURES = 48 };

typedef struct Field {             // the search box
    char text[512];
    int len, cursor, anchor;       // bytes; the selection is between anchor and cursor
    bool active;
    float shift;                   // scrolled by this many pixels
    Rect box;                      // where the text was drawn
    float size;
} Field;

typedef enum { MENU_NONE, MENU_VIDEO, MENU_PLAYER, MENU_QUALITY, MENU_SPEED, MENU_CAPTIONS, MENU_CHAPTERS, MENU_SLEEP, MENU_LISTS, MENU_NEW_LIST,
               MENU_CHOICE, MENU_KINDS } MenuKind;
typedef struct Menu {
    MenuKind kind;
    Item *item;                    // MENU_VIDEO and the lists; owned
    char *names;                   // MENU_CHOICE: what there is, divided by \n; owned
    int now;
    u64 target;                    // the drop-down it belongs to
    int place;                     // CARD_*
    float x, y;                    // where it was asked for
    Scroll scroll;
    u64 back;                      // focus to return to
} Menu;

typedef struct Input {
    float x, y;                    // pointer; x < 0: not over the window
    bool down, touch, moved, scrolling, stopped;  // stopped: the finger only halted a fling
    float down_x, down_y, last_x, last_y;
    u64 down_at, press;
    Scroll *drag;                  // what the finger scrolls or stopped; checked against areas before use
    bool drag_x;
    float vx, vy;                  // of the finger, pixels per second
    u64 move_at;
    u64 clicked, menu;             // delivered to the element when it is drawn
    float click_x, click_y;
    bool keys;                     // the last input was a key: show the focus
    bool swallow_slash;
    u64 ok, ok_at;                 // OK is held on this element of a TV page: released early it is a click, else the menu
    u64 adjust;                    // delivered like clicked, with the direction -1 or 1
    int adjust_dir;
    int repeats;                   // of the arrow that is held
} Input;

// What a finger pushes, and what carries on by itself when it lets go. Only on touch screens. See motion.c.
typedef struct Spring { float x, v, to; } Spring;
typedef enum { GRIP_NONE, GRIP_SLIDE, GRIP_TAB, GRIP_FOLD, GRIP_SIDE, GRIP_SHEET, GRIP_SEEK, GRIP_PULL, GRIP_VOLUME } Grip;
typedef struct Motion {
    Spring slide;                  // the top page or `leaving`: 0 in its place, 1 beside the window
    Spring tab;                    // the content of a tab, in widths of the window
    Spring fold;                   // the open video: 0 its page, 1 the small player
    Spring side;                   // the small player, in widths
    Spring sheet;                  // a menu: 0 up, 1 below the edge
    Spring pull;                   // the picture, in heights of the window; negative: up
    Page *leaving;                 // not in the stack any more, but still to be seen; owned
    Rect hero;                     // the card's picture the video grows out of
    u32 hero_tick;                 // when it was tapped
    bool from_card;                // `hero` is where fold 1 is
    Grip grip;
    float x0, y0, base;            // finger and value when it took hold
    bool armed;                    // letting go now does it
    bool back;                     // the system's back gesture holds things
    bool inert;                    // what is drawn now cannot be hit
    bool flying;                   // the picture is drawn by motion.c, not by its page
    bool closing;                  // the menu is on its way down
    bool refreshing;               // the viewer pulled the first page down
    u32 waited;                    // last tick that showed placeholders for cards
    u64 born;                      // when cards took their place
    i64 second_us;                 // where seeking began
    float pinch;                   // distance of two fingers at the start, 0: one finger
    float px, py;                  // the second finger
} Motion;

typedef struct Told {              // to the host, see now.c
    bool any;
    const Item *open;              // only compared
    u32 flags;
    float rate;
    i64 position_us, duration_us;
    u64 at;
} Told;

typedef enum { NAV_NONE, NAV_BACK, NAV_TAB, NAV_PUSH } NavOp;
struct Ui {
    PipeHost *host;
    Gfx *g;
    Http *http;
    Extract *x;
    Update *up;
    Store store;
    const Theme *t;
    Arena frame;                   // emptied before every drawing

    // this frame
    float W, H, u, dt;             // pixels, pixels per unit, seconds
    float in_l, in_t, in_r, in_b;
    u32 form;
    bool tv, wide, immersive;
    bool mirror;                   // the language runs from right to left: x counts from the right edge
    bool plain;                    // but not on the player, see plain_begin
    int lang;                      // of all texts, see strings.h
    u64 now;
    u64 next;                      // ns until the next frame is wanted
    bool first;                    // nothing was drawn yet: motion starts at its end
    bool laid_out;                 // hits and areas belong to what is on screen
    u32 tick;
    Rect view;                     // where the page goes
    float pad;                     // left and right margin of a page
    float alpha, fade;             // fade: of the whole page while it comes in

    Hit hits[MAX_HITS];
    int n_hits;
    Area areas[MAX_AREAS];
    int n_areas, area;
    Rect clips[16];
    int n_clips, layer, top_layer, group;
    Anim anims[MAX_ANIMS];
    Str pictures[MAX_PICTURES];    // drawn in this frame, in `frame`
    int n_pictures;

    Input in;
    u64 focus, hot;                // hot: under the mouse
    u64 focus_at;                  // since when
    bool reveal;                   // scroll the focus into view when it is drawn
    Rect ring, ring_from;          // drawn position of the focus frame
    float ring_t;
    Motion mo;
    Page *pages[MAX_PAGES + 1];    // one more while a leaving page is drawn
    int n_pages;
    NavOp nav;                     // done after drawing
    PageKind nav_tab;
    bool nav_stay;                 // the focus stays in the rail
    Page *nav_page;
    Field field;
    // the letters of a TV
    int key_layer;                 // 0 letters, 1 second alphabet, 2 digits
    u64 key_last;                  // where the focus returns to
    u64 typed_at;                  // 0: nothing to look up
    bool to_results;               // the focus goes to the first result when it is there
    Menu menu;
    MenuKind menu_next;
    bool menu_close;
    u64 picked;                    // the drop-down something was chosen in, and what; it takes it when it is drawn
    int picked_at;
    char toast[120];
    u64 toast_until;
    bool clear_sure;               // "clear history" was pressed once
    Feed feed;
    struct { Items items; u64 at; bool more; } topics[UI_TOPICS];   // found a while ago, see screen_topics.c
    Suggest suggest;
    Retry feed_retry;
    Watch w;
    Told told;
    bool hidden;                   // nobody sees the window
    int grabbed;                   // row of the queue that is being moved, counted from 1
    float grab_y;                  // where in the row it was taken
    u64 sleep_at;                  // the sleep timer pauses then, 0: off
    bool sleep_end;                // it waits for the end of this video
    bool given;                    // another core has taken over: leave the window alone
};

const char *core_version(void);                // core.c

// ui.c
Ui *ui_new(PipeHost *host);
void ui_services(Ui *ui);                      // starts extractor and updater
u64 ui_frame(Ui *ui, const PipeFrame *f);
void ui_free(Ui *ui);
void ui_need(Ui *ui, u64 ns);                  // wants a frame in ns; 0: the next one
void ui_toast(Ui *ui, TextId id);
int ui_second_language(const Ui *ui);           // of the TV keyboard, -1: none
void ui_error_text(XError e, TextId *title, TextId *text);

// input.c
void input_event(Ui *ui, const PipeEvent *e);  // may ask for a new layout by clearing laid_out
void input_begin(Ui *ui);                      // before drawing
void input_end(Ui *ui);                        // after drawing: focus and long presses
u32 hit(Ui *ui, u64 id, Rect r, u32 flags);
float area_begin(Ui *ui, Scroll *s, Rect view, bool horizontal);  // returns the offset in whole pixels
void area_end(Ui *ui, float content);
void focus_set(Ui *ui, u64 id);
int focus_group(const Ui *ui);                 // 0: nothing has the focus

// motion.c
bool spring_step(Spring *s, float dt, float speed);   // true while it moves
void motion_step(Ui *ui);                      // once per drawing, before it
void motion_nav(Ui *ui, NavOp op, PageKind before, Page *gone);  // after the stack changed; takes `gone`
void motion_free(Ui *ui);
bool motion_rests(const Ui *ui);
void stage_draw(Ui *ui);                       // pages, video and what surrounds them on a touch screen
float rise(Ui *ui, int i);                     // card i of a list that just arrived: 0 to 1

// gesture.c
bool gesture_begin(Ui *ui, float dx, float dy);       // the finger went this way: does that mean something here?
void gesture_move(Ui *ui, float x, float y);
void gesture_end(Ui *ui, bool cancelled);
void gesture_hold(Ui *ui);                     // every frame: a finger that rests
void gesture_second(Ui *ui, const PipeEvent *e);
void gesture_back(Ui *ui, const PipeEvent *e);
void buzz(Ui *ui, int kind);                   // PIPE_HAPTIC_*
int tab_beside(const Ui *ui, int step);        // the tab a swipe leads to, -1: none

// keys.c
bool key_down(Ui *ui, const PipeEvent *e);

// nav.c
Page *page_new(PageKind kind, const char *query);
void page_free(Page *p);
Page *page_top(const Ui *ui);
Page *page_watch(const Ui *ui);                // NULL if it is not in the stack
void nav_apply(Ui *ui);
void nav_push(Ui *ui, Page *p);
void nav_tab(Ui *ui, PageKind kind);
void nav_back(Ui *ui, bool hardware);          // hardware: a back button, which leaves the program at the end
PageKind nav_root(const Ui *ui);
void open_item(Ui *ui, const Item *it);
void open_channel(Ui *ui, const XVideo *v);
void open_link(Ui *ui, Str link);
bool looks_like_link(Str s);
void page_query(Ui *ui, Page *p, const char *query);   // empties the page and asks for this
void search_kind(Ui *ui, Page *p, bool songs);  // the same words, other results
void do_search(Ui *ui, Str words);
void live_search(Ui *ui, Page *p, Str words);  // results while typing; stays on this page and in no history
void page_ask(Ui *ui, Page *p);                // first or next part of its list, if one is needed
void page_retry(Ui *ui, Page *p);
bool page_result(Ui *ui, XResult *r);

// anim.c
#define ID(name) id_of(name, sizeof name - 1)
u64 id_of(const char *s, size_t n);
u64 id_at(u64 base, u64 n);
float anim(Ui *ui, u64 id, float target, float ms);  // moves towards target; rests at 0 without being stored
void anim_set(Ui *ui, u64 id, float value);
float smooth(float t);

// draw.c
#define UX(v) (ui->u * (float)(v))
Rect inset(Rect r, float x, float y);
bool inside(Rect r, float x, float y);
Rect rect_and(Rect a, Rect b);
// The player looks the same in every language. Between these two, x counts from the left; r is turned into that.
void plain_begin(Ui *ui, Rect *r);
void plain_end(Ui *ui);
Rect as_laid_out(const Ui *ui, Rect r);        // from the numbers in use to those of hits and clips
void clip_push(Ui *ui, Rect r);
void clip_pop(Ui *ui);
bool visible(const Ui *ui, Rect r);
void set_alpha(Ui *ui, float a);
float draw_text(Ui *ui, FontId f, float size, float x, float y, Color c, Str s);     // size in units
void draw_text_right(Ui *ui, FontId f, float size, float right, float y, Color c, Str s);
void draw_text_mid(Ui *ui, FontId f, float size, Rect r, Color c, Str s);
float draw_line(Ui *ui, FontId f, float size, float x, float y, float w, Color c, Str s);  // cut with an ellipsis
float draw_box(Ui *ui, FontId f, float size, Rect r, Color c, Str s, int lines, bool draw);  // returns the height
float text_w(Ui *ui, FontId f, float size, Str s);
float text_h(Ui *ui, FontId f, float size);
void draw_picture(Ui *ui, Rect r, float radius, Str url, Color back);   // back: until it is there

// icons.c
typedef enum { IC_HOME, IC_SEARCH, IC_LIBRARY, IC_SETTINGS, IC_PLAY, IC_PAUSE, IC_NEXT, IC_VOLUME, IC_MUTED, IC_CAPTIONS,
               IC_TUNE, IC_FULL, IC_UNFULL, IC_BACK, IC_CLOSE, IC_CHECK, IC_PLUS, IC_SAVE, IC_SAVED, IC_MORE, IC_LINK,
               IC_CLOCK, IC_TRASH, IC_REFRESH, IC_RIGHT, IC_DOWN, IC_UP, IC_USER, IC_GLOBE, IC_ALERT, IC_FORWARD, IC_REWIND,
               IC_KEYBOARD, IC_BACKSPACE, IC_LEFT, IC_LIKE, IC_DISLIKE, IC_QUEUE,
               IC_COMMENT, IC_PREV, IC_SHUFFLE, IC_REPEAT, IC_REPEAT_ONE, IC_GRIP, IC_SOUND,
               IC_EYE, IC_TOPICS, IC_NEW, IC_TOPIC } Icon;   // IC_TOPIC + n: picture of topic n
void draw_icon(Ui *ui, Icon ic, float cx, float cy, float size, Color c);   // pixels
void draw_mark(Ui *ui, float x, float y, float h);  // the program's sign

// ring.c: circles that say how far something is
void ring(Ui *ui, float cx, float cy, float r, float width, float part, Color track, Color fill);
void ring_busy(Ui *ui, float cx, float cy, float r, float width, Color c);   // goes round, asks for frames
void ring_play(Ui *ui, float cx, float cy, float r, float part);             // a countdown to what plays next
void waiting_ring(Ui *ui, Rect r);                    // small, on a picture that is not there yet
bool retry_button(Ui *ui, float cx, float cy, const Retry *again);           // with the time until it happens by itself
void retry_dots(Ui *ui, float cx, float cy, const Retry *again);

// notes.c: what is going on, as pictures
void loading_note(Ui *ui, Rect r);
float sources_note(Ui *ui, float x, float y, float w);   // returns the height
void toast_draw(Ui *ui, Rect limits, float v);        // at the lower edge of limits; v: 0 gone, 1 there
float meta_line(Ui *ui, float size, float x, float y, float w, Color c, const XVideo *v);   // views and age; returns the width
bool has_meta(Ui *ui, const XVideo *v);
void votes_bar(Ui *ui, Rect r, i64 likes, i64 dislikes);

// widgets.c
typedef enum { BTN_PLAIN, BTN_FILLED, BTN_QUIET, BTN_ON } BtnStyle;
float button_w(Ui *ui, int icon, Str label);
bool button(Ui *ui, u64 id, Rect r, int icon, Str label, BtnStyle style, u32 flags);   // icon -1: none
bool icon_button(Ui *ui, u64 id, float cx, float cy, float size, Icon ic, Color c, u32 flags);  // size: of the target, units
bool chip(Ui *ui, u64 id, float *x, float y, Str label, bool on, bool draw);
bool toggle_row(Ui *ui, u64 id, Rect r, TextId title, TextId text, bool on);
void draw_toggle(Ui *ui, u64 id, float x, float cy, bool on);
void skeleton(Ui *ui, Rect r, float radius);
void avatar(Ui *ui, float cx, float cy, float r, Str name);
bool message(Ui *ui, Rect r, Icon ic, Str title, Str text, bool retry);
bool failure(Ui *ui, Rect r, XError e, const char *detail, Retry *again);   // true: try again, by click or by itself
int dropdown(Ui *ui, u64 id, float *x, float y, const Str *names, int n, int now);   // what was chosen, or -1
int dropdown_picked(Ui *ui, u64 id);
Str settings_title(const Ui *ui, const Page *p);
void menu_choice(Ui *ui, u64 target, const Str *names, int n, int now, Rect at);
void search_box(Ui *ui, Rect r);
float heading(Ui *ui, float x, float y, Str s);   // returns the height

// field.c
void field_set(Field *f, Str s);
void field_insert(Field *f, Str s);
bool field_key(Ui *ui, const PipeEvent *e);
void field_draw(Ui *ui, Rect r, float size);
void field_activate(Ui *ui, bool on);

// cards.c
int grid_columns(const Ui *ui, float w);
// A grid of cards below y. Draws only what is visible. more: draws placeholders at the end. Returns the height;
// *reached is set when the end comes near.
float cards_grid(Ui *ui, u64 id, const Items *l, float x, float y, float w, int place, bool more, bool *reached);
void card_picture(Ui *ui, Rect r, const Item *it, float radius);  // with its length and how far it was watched
float cards_row(Ui *ui, u64 id, const Items *l, Scroll *s, float y, int place);
float placeholder_grid(Ui *ui, float x, float y, float w, int rows);
float card_h(Ui *ui, float w);
float card_list(Ui *ui, u64 id, Rect r, const Item *it, int place, bool draw);  // picture left, text right
enum { CARD_HISTORY = 1, CARD_FEED, CARD_QUEUE, CARD_PLACES };   // where a card is, for its menu

// format.c (results live in ui->frame)
Str fmt_time(Ui *ui, i64 seconds);
Str fmt_fill(Ui *ui, Str pattern, Str value);  // replaces "{}"
Str fmt_count(Ui *ui, i64 n);
Str fmt_counted(Ui *ui, TextId id, i64 n);     // in the form that goes with the number
i64 day_number(i64 y, i64 m, i64 d);           // days since 1970-01-01
Str fmt_age(Ui *ui, i64 unix_s);
Str fmt_published(Ui *ui, Str s);

// menu.c
void menu_video(Ui *ui, const Item *it, int place, float x, float y);
void menu_open(Ui *ui, MenuKind kind);
void menu_draw(Ui *ui);
void menu_end(Ui *ui);

// feed.c
// extras.c
bool retry_due(Ui *ui, Retry *r, XError e);    // true once each time it is time to try again
enum { RETRIES = 4 };
float retry_left(const Ui *ui, const Retry *r);          // of the wait before the next try, 1 to 0
void watch_extra_ask(Ui *ui);
void watch_extra_take(Ui *ui, const XResult *r);
void watch_skip(Ui *ui);
void watch_loading(Ui *ui);
void suggest_update(Ui *ui);                    // suggest.c
bool suggest_result(Ui *ui, const XResult *r);
void suggest_clear(Suggest *s);
int next_letters(Ui *ui, Str typed, const Str *offers, int n, Str out[NEXT_LETTERS]);
void feed_update(Ui *ui);
void feed_more(Ui *ui);
void feed_restart(Ui *ui);
bool feed_result(Ui *ui, XResult *r);
bool feed_busy(const Ui *ui);
void feed_clear(Ui *ui);

// watch.c: opening, links, history. watch_view.c: the page. player_view.c: picture and controls.
void watch_open(Ui *ui, const Item *it);
void watch_close(Ui *ui);
void watch_update(Ui *ui);
bool watch_result(Ui *ui, XResult *r);
void watch_retry(Ui *ui);
int watch_limit(const Ui *ui);                 // highest picture height that is wanted, 0: automatic
float watch_loudness(const Ui *ui);
// queue.c
const Item *watch_next(const Ui *ui);
void watch_play_next(Ui *ui);
void watch_prev(Ui *ui);                       // to the beginning first, then to the video before
void queue_left(Ui *ui, const Item *next);     // the open video goes into Store.played because `next` opens
void queue_open(Ui *ui, int i);                // plays that one of the queue; those before it count as played
void queue_back(Ui *ui, int i);                // plays that one of Store.played; all after it wait again
void queue_shuffle(Ui *ui);
void queue_repeat(Ui *ui);                     // off, all, one
void now_update(Ui *ui);                       // now.c, after everything else in a frame
void watch_remember(Ui *ui);
void watch_comments(Ui *ui);
void watch_related(Ui *ui);
bool watch_playing(const Ui *ui);
bool watch_shown(const Ui *ui);                // its page is on top
i64 watch_position(const Ui *ui);
void watch_pause(Ui *ui, bool paused);
void watch_seek(Ui *ui, i64 us);
void watch_jump(Ui *ui, int seconds);
void watch_volume(Ui *ui, float v);
void watch_mute(Ui *ui, bool on);
void watch_rate(Ui *ui, float r);
void watch_sleep(Ui *ui, int minutes);         // 0 off, -1 at the end of this video
void watch_sleep_update(Ui *ui);
int watch_chapter(const Ui *ui, i64 us);       // which one that is in, -1: none
void watch_sound_only(Ui *ui, bool on);         // no picture, from now on for every video
bool sound_button(Ui *ui, u64 id, float right, float cy, Color ink);  // the switch for that, 44 units wide
void watch_quality(Ui *ui, int height);        // -1: from the settings
void watch_immersive(Ui *ui, bool on);
void watch_controls(Ui *ui);                   // shows them for a while
void watch_track(Ui *ui, int track);
bool caption_loads_stopped(Ui *ui);
void caption_loads_cancel(Ui *ui);
void caption_loads_update(Ui *ui);             // captions_load.c
void caption_load_start(Ui *ui, const Track *t);
void watch_page(Ui *ui, Page *p);
void player_draw(Ui *ui, Rect r);              // where the page puts it
void player_mini(Ui *ui);
void player_picture(Ui *ui, Rect r, float radius);
void mini_info(Ui *ui, Rect all, Rect pic, float alpha);   // title and buttons of the small player
Rect mini_bar(const Ui *ui);                   // all of it
Rect mini_rect(const Ui *ui);
bool controls_up(const Ui *ui);
void captions_draw(Ui *ui, Rect r, float bottom);
void controls_draw(Ui *ui, Rect r, float alpha);     // player_controls.c
void scrub_bar(Ui *ui, float x, float cy, float w, Color ink);
// screen_watch.c: parts of a video's page. They draw at x, y in a width and return their height.
float watch_actions(Ui *ui, float x, float y, float w);
float watch_about(Ui *ui, float x, float y, float w);
float watch_remarks(Ui *ui, float x, float y, float w, bool titled);
float watch_related_list(Ui *ui, float x, float y, float w);
void tv_watch(Ui *ui, Page *p);                      // screen_tv.c
void tv_panel(Ui *ui, int panel);                    // opens it, or closes it if it is open
bool tv_menu_beside(const Ui *ui);                   // the menu is one of the player and takes the place of the panel
Rect tv_panel_rect(const Ui *ui);
void queue_page(Ui *ui, Page *p);                    // screen_queue.c
bool touch_ui(const Ui *ui);
float bar_h(const Ui *ui);                     // the tab bar of a phone, with its inset

// screens
void home_page(Ui *ui, Page *p);
void topics_page(Ui *ui, Page *p);                   // screen_topics.c
void topics_keep(Ui *ui, const Page *p);             // remembers what was found, for coming back
void topics_free(Ui *ui);
void search_page(Ui *ui, Page *p);
void list_page(Ui *ui, Page *p);
void library_page(Ui *ui, Page *p);
void settings_page(Ui *ui, Page *p);
void shell_layout(Ui *ui);
void shell_draw(Ui *ui);                       // rail, header, bar, toast
void shell_top(Ui *ui);                        // only the header
void shell_tabs(Ui *ui);                       // only rail or bar
void shell_over(Ui *ui);                       // menu and toast
float rail_w(const Ui *ui);
extern void (*const page_draw[PG_KINDS])(Ui *, Page *);

// tv_keyboard.c
float tv_keyboard(Ui *ui, float x, float y, const Str *offers, int n_offers);  // offer: taken when OK is held. Returns the width
bool tv_key(Ui *ui, const PipeEvent *e);       // keys that mean something else while the letters are up

// complete.c: what the viewer may be typing, from searches, subscriptions and the titles known here. Best first;
// each is the whole text of the box. Results live in ui->frame.
enum { MAX_OFFERS = 6 };
int complete(Ui *ui, Str typed, const Items *results, Str out[MAX_OFFERS]);
bool word_next(Str *rest, Str *word);           // takes the next word off a text
u32 fold(u32 cp);                              // lower case without accents, for comparing

// state_json.c
void state_json(Buf *b, Ui *ui);
void state_adopt(Ui *ui, Str json);
int state_pictures(Arena *a, Str json, Str *out, int max);
#endif
