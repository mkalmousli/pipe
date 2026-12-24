// The lists a viewer makes: favourites, watch later, whatever they are called.
#include <stdlib.h>

#include "store.h"

int store_list_new(Store *s, Str name)
{
    name = str_trim(name);
    name.n = MIN(name.n, (size_t)80);
    for (int i = 0; i < s->n_lists; i++)
        if (str_eq(str(s->lists[i].name), name))
            return i;
    if (!name.n || s->n_lists == STORE_LISTS)
        return -1;
    Arena a = {0};
    s->lists[s->n_lists] = (Collection){.name = xstrdup(str_c(&a, name))};
    arena_free(&a);
    store_changed(s);
    return s->n_lists++;
}

bool store_list_toggle(Store *s, int list, const Item *it)
{
    if (list < 0 || list >= s->n_lists)
        return false;
    Items *l = &s->lists[list].items;
    int at = items_find(l, item_key(&it->v));
    store_changed(s);
    if (at >= 0) {
        items_remove(l, at);
        return false;
    }
    Item *copy = item_dup(it);
    copy->at = wall_s();
    items_insert(l, 0, copy);
    items_trim(l, STORE_LIST_ITEMS);
    return true;
}

void store_list_delete(Store *s, int list)
{
    if (list < 0 || list >= s->n_lists)
        return;
    items_clear(&s->lists[list].items);
    free(s->lists[list].name);
    s->n_lists--;
    memmove(s->lists + list, s->lists + list + 1, (size_t)(s->n_lists - list) * sizeof *s->lists);
    s->lists[s->n_lists] = (Collection){0};
    store_changed(s);
}

void store_lists_json(Buf *b, const Store *s)
{
    buf_str(b, ",\"lists\":[");
    for (int i = 0; i < s->n_lists; i++) {
        buf_str(b, i ? ",{\"name\":" : "{\"name\":");
        buf_json_str(b, str(s->lists[i].name));
        buf_str(b, ",\"items\":");
        items_json(b, &s->lists[i].items, STORE_LIST_ITEMS);
        buf_str(b, "}");
    }
    buf_str(b, "]");
}

void store_lists_parse(Store *s, const J *o)
{
    const J *list = json_get(o, "lists");
    for (const J *e = list && list->kind == J_ARR ? list->child : NULL; e; e = e->next) {
        int before = s->n_lists, i = store_list_new(s, json_str(e, "name"));
        if (i >= before)
            items_parse(&s->lists[i].items, json_get(e, "items"), STORE_LIST_ITEMS);
    }
}
