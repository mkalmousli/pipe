// What stays on this computer: settings, subscriptions, history, saved videos, searches, the last feed.
// All of it belongs to the main thread; reading and writing the file happens on the store's own thread.
#ifndef UI_STORE_H
#define UI_STORE_H
#include "../../abi/pipe_abi.h"
#include "item.h"

enum { STORE_HISTORY = 400, STORE_SAVED = 1000, STORE_SUBS = 500, STORE_SEARCHES = 30, STORE_FEED = 60, STORE_HIDDEN = 300, STORE_QUEUE = 100, STORE_PLAYED = 60, STORE_SHELF = 14 };
enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE };
typedef struct Settings {
    int max_height;            // 0 automatic
    bool light, captions, autoplay, saver, muted;
    bool suggest;              // what is typed goes to the site, which answers with suggestions
    int skip;                  // parts to jump over: 0 none .. 3 all levels of XSkip
    bool votes;
    int size;                  // 0..3, see ui_sizes
    int view;                  // 0 automatic, else 1 + PIPE_FORM_*
    int sort;                  // of the library
    int repeat;                // REPEAT_*
    bool sound_only;           // music in a pocket or a car: no picture is loaded
    int load_ms;               // how long a video usually takes to begin
    float volume;              // 0..1
    char caption_lang[24];     // the language chosen last
    char language[8];          // of the texts, "" that of the system
    char keyboard[8];          // second alphabet of the TV keyboard, "" automatic, "-" none
} Settings;
typedef struct Collection { char *name; Items items; } Collection;
enum { STORE_LISTS = 24, STORE_LIST_ITEMS = 500 };
typedef struct StoreFile StoreFile;
typedef struct Store {
    Settings set;
    Items subs, history, saved;   // newest first
    Items hidden;                 // not to be suggested; is_list: a whole channel
    Items queue;                  // plays before anything else, first one first
    Items played;                 // what came before the open video, newest first: the way back
    Items feed;                   // shown at once at the next start
    Items shelf_new, shelf_like;  // rows of the home page: from subscriptions, and like one video
    char *shelf_title;            // of that video, owned, or NULL
    Collection lists[STORE_LISTS];   // made by the viewer
    int n_lists;
    i64 feed_at;
    char *searches[STORE_SEARCHES];
    int n_searches;
    u32 topics;                   // bit per topic of the table in strings.h
    bool dirty;
    u64 dirty_at;
    StoreFile *file;
} Store;

void store_init(Store *s);                       // defaults
void store_open(Store *s, PipeHost *host);       // starts the thread and reading
bool store_loaded(Store *s);                     // takes over what was read; true once that is done or unnecessary
void store_adopt(Store *s, const J *o);          // state from another core wins over the file
void store_changed(Store *s);
u64 store_tick(Store *s, u64 now);               // saves when it is time; ns until it wants to be called again
void store_shutdown(Store *s, bool save);        // does not wait
bool store_stopped(const Store *s);
void store_free(Store *s);                       // waits for the last write
void store_json(Buf *b, const Store *s);         // one object
void store_parse(Store *s, const J *o);

void store_watched(Store *s, const Item *it, i64 pos_us);   // to the top of the history
const Item *store_history(const Store *s, Str key);
void store_hide(Store *s, const XVideo *v, bool channel);     // and takes it out of the feed
bool store_hidden(const Store *s, const XVideo *v);
void store_queue(Store *s, const Item *it, bool next);       // next: before the others
int store_list_new(Store *s, Str name);                      // its index; the one there is if the name is taken; -1 full
bool store_list_toggle(Store *s, int list, const Item *it); // true: now in it
void store_list_delete(Store *s, int list);
void store_lists_json(Buf *b, const Store *s);               // store_lists.c, for store.c
void store_lists_parse(Store *s, const J *o);
void store_queue_move(Store *s, int from, int to);
void store_queue_shuffle(Store *s, u64 seed);
void store_shelf_clear(Store *s);
void store_unqueue(Store *s, Str key);
bool store_toggle_saved(Store *s, const Item *it);          // true: now saved
bool store_toggle_sub(Store *s, const XVideo *v);           // by v->channel_url; true: now subscribed
bool store_has_sub(const Store *s, Str channel_url);
void store_searched(Store *s, Str text);
void store_search_remove(Store *s, int i);
void store_clear_history(Store *s);              // videos and searches
#endif
