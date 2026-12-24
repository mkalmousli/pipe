// What plays after the open video, and the way back: Store.queue and Store.played.
#include <stdlib.h>

#include "ui.h"

void store_unqueue(Store *s, Str key)
{
    int i = items_find(&s->queue, key);
    if (i < 0)
        return;
    items_remove(&s->queue, i);
    store_changed(s);
}

void store_queue(Store *s, const Item *it, bool next)
{
    Item *copy = item_dup(it);
    store_unqueue(s, item_key(&copy->v));
    items_insert(&s->queue, next ? 0 : s->queue.n, copy);
    items_trim(&s->queue, STORE_QUEUE);
    store_changed(s);
}

void store_queue_move(Store *s, int from, int to)
{
    Items *l = &s->queue;
    if (from < 0 || from >= l->n || to < 0 || to >= l->n || from == to)
        return;
    Item *it = l->v[from];
    if (from < to)
        memmove(l->v + from, l->v + from + 1, (size_t)(to - from) * sizeof *l->v);
    else
        memmove(l->v + to + 1, l->v + to, (size_t)(from - to) * sizeof *l->v);
    l->v[to] = it;
    store_changed(s);
}

void store_queue_shuffle(Store *s, u64 seed)
{
    Items *l = &s->queue;
    for (int i = l->n - 1; i > 0; i--) {
        seed = seed * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        int k = (int)((seed >> 33) % (u64)(i + 1));
        Item *it = l->v[i];
        l->v[i] = l->v[k];
        l->v[k] = it;
    }
    store_changed(s);
}

void queue_left(Ui *ui, const Item *next)
{
    Items *l = &ui->store.played;
    const Item *it = ui->w.video;
    if (!it || str_eq(item_key(&it->v), item_key(&next->v)))
        return;
    Item *copy = item_dup(it);
    int i = items_find(l, item_key(&copy->v));
    if (i >= 0)
        items_remove(l, i);
    items_insert(l, 0, copy);
    items_trim(l, STORE_PLAYED);
    i = items_find(l, item_key(&next->v));   // it plays again: not behind us any more
    if (i >= 0)
        items_remove(l, i);
    store_changed(&ui->store);
}

void queue_open(Ui *ui, int i)
{
    Store *s = &ui->store;
    if (i < 0 || i >= s->queue.n)
        return;
    Item *it = item_dup(s->queue.v[i]);
    watch_open(ui, it);
    for (int k = 0; k < i; k++) {   // what was passed over can be reached by going back
        items_insert(&s->played, 0, item_dup(s->queue.v[0]));
        items_remove(&s->queue, 0);
    }
    store_changed(s);
    items_trim(&s->played, STORE_PLAYED);
    free(it);
}

void queue_back(Ui *ui, int i)
{
    Store *s = &ui->store;
    if (i < 0 || i >= s->played.n)
        return;
    Item *it = item_dup(s->played.v[i]), *was = ui->w.video ? item_dup(ui->w.video) : NULL;
    if (was)
        store_queue(s, was, true);
    for (int k = 0; k < i; k++)
        store_queue(s, s->played.v[k], true);
    for (int k = 0; k <= i; k++)
        items_remove(&s->played, 0);
    watch_open(ui, it);
    int at = was ? items_find(&s->played, item_key(&was->v)) : -1;
    if (at >= 0)
        items_remove(&s->played, at);
    free(was);
    free(it);
}

void watch_prev(Ui *ui)
{
    if (watch_position(ui) > 5000000 || !ui->store.played.n)
        watch_seek(ui, 0);
    else
        queue_back(ui, 0);
}

const Item *watch_next(const Ui *ui)
{
    const Store *s = &ui->store;
    const Items *l = &ui->w.related;
    if (s->queue.n)
        return s->queue.v[0];
    if (s->set.repeat == REPEAT_ALL && s->played.n)
        return s->played.v[s->played.n - 1];
    for (int i = 0; i < l->n; i++)
        if (!store_history(s, item_key(&l->v[i]->v)))
            return l->v[i];
    return l->n ? l->v[0] : NULL;
}

void watch_play_next(Ui *ui)
{
    Store *s = &ui->store;
    if (!s->queue.n && s->set.repeat == REPEAT_ALL && s->played.n) {   // from the beginning
        for (int i = 0; i < s->played.n; i++)
            store_queue(s, s->played.v[i], true);
        items_clear(&s->played);
    }
    const Item *it = watch_next(ui);
    if (!it)
        return;
    watch_open(ui, it);
    Page *p = page_watch(ui);
    if (p)
        scroll_to(&p->scroll, 0);
}

void queue_shuffle(Ui *ui)
{
    if (ui->store.queue.n < 2)
        return;
    store_queue_shuffle(&ui->store, ui->now);
    ui_toast(ui, T_SHUFFLED);
}

void queue_repeat(Ui *ui)
{
    static const TextId names[] = {T_REPEAT_OFF, T_REPEAT_ALL, T_REPEAT_ONE};
    int *r = &ui->store.set.repeat;
    *r = (*r + 1) % COUNT(names);
    store_changed(&ui->store);
    ui_toast(ui, names[*r]);
}
