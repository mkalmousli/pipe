// A video, channel or playlist as the UI keeps it, and lists of them. Each item is one allocation; the
// list owns its items. Field lengths are bounded here, so nothing behind this needs to worry about size.
#ifndef UI_ITEM_H
#define UI_ITEM_H
#include "../extract/extract.h"

typedef struct Item {
    XVideo v;          // every Str is 0-terminated and lives behind the struct
    i64 pos_us;        // where the viewer stopped, 0 unknown
    i64 at;            // unix seconds: watched, saved or subscribed
} Item;
typedef struct Items { Item **v; int n, cap; } Items;

Item *item_new(const XVideo *v);
Item *item_dup(const Item *it);
Str item_key(const XVideo *v);               // the id, or the address if there is no id
void item_json(Buf *b, const Item *it);
Item *item_parse(const J *o);                // NULL if it has no address

void items_add(Items *l, Item *it);          // takes ownership
void items_insert(Items *l, int at, Item *it);
void items_remove(Items *l, int i);
void items_clear(Items *l);                  // frees everything, the list can be used again
void items_trim(Items *l, int max);          // drops from the end
int items_find(const Items *l, Str key);     // index or -1
void items_json(Buf *b, const Items *l, int max);
void items_parse(Items *l, const J *arr, int max);
#endif
