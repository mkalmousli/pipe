// The open video: its links, its player, what is remembered about it. No drawing here.
#include <stdlib.h>

#include "ui.h"

#define SECOND ((i64)1000000)
#define SEC_NS UINT64_C(1000000000)

static bool can(const Watch *w) { return w->player.ops != NULL; }

int watch_limit(const Ui *ui)
{
    const Settings *s = &ui->store.set;
    if (s->sound_only || ui->hidden)   // nobody looks: saves data and the battery
        return -1;
    int h = ui->w.max_height > 0 ? ui->w.max_height : s->max_height;
    if (ui->w.max_height <= 0 && s->saver)
        h = h ? MIN(h, 480) : 480;
    return h;
}

float watch_loudness(const Ui *ui) { return ui->store.set.muted ? 0 : ui->store.set.volume; }

bool watch_shown(const Ui *ui) { return ui->w.video && page_top(ui)->kind == PG_WATCH; }

bool watch_playing(const Ui *ui)
{
    return can(&ui->w) && !ui->w.paused && (ui->w.ps.status == PIPE_PLAYER_PLAYING || ui->w.ps.status == PIPE_PLAYER_BUFFERING ||
                                           ui->w.ps.status == PIPE_PLAYER_OPENING);
}

i64 watch_position(const Ui *ui)
{
    const Watch *w = &ui->w;
    if (w->scrubbing)
        return w->scrub_us;
    if (ui->now < w->seek_until || !can(w))
        return w->seek_us;
    return w->ps.position_us;
}

static void free_comments(Watch *w)
{
    for (int i = 0; i < w->n_comments; i++) {
        free(w->comments[i].author);
        free(w->comments[i].text);
        free(w->comments[i].published);
    }
    free(w->comments);
    w->comments = NULL;
    w->n_comments = 0;
}

static void free_tracks(Watch *w)
{
    for (int i = 0; i < w->n_tracks; i++) {
        free(w->tracks[i].lang);
        free(w->tracks[i].name);
        free(w->tracks[i].url);
    }
    w->n_tracks = 0;
}

static void free_chapters(Watch *w)
{
    while (w->n_chapters)
        free(w->chapters[--w->n_chapters].title);
}

void watch_remember(Ui *ui)
{
    Watch *w = &ui->w;
    if (!w->video || !can(w) || w->ps.live || w->ps.position_us < SECOND)
        return;
    i64 pos = w->ps.status == PIPE_PLAYER_ENDED ? w->ps.duration_us : w->ps.position_us;
    if (w->video->v.duration_s <= 0 && w->ps.duration_us > 0)
        w->video->v.duration_s = w->ps.duration_us / SECOND;
    store_watched(&ui->store, w->video, pos);
    w->kept_at = ui->now;
}

void watch_close(Ui *ui)
{
    Watch *w = &ui->w;
    watch_remember(ui);
    if (can(w))
        w->player.ops->close(w->player.self);
    if (ui->x) {
        const u64 tickets[] = {w->t_resolve, w->t_related, w->t_comments, w->t_extra};
        for (int i = 0; i < COUNT(tickets); i++)
            if (tickets[i])
                extract_cancel(ui->x, tickets[i]);
    }
    caption_loads_cancel(ui);
    if (w->awake && !ui->given)
        ui->host->keep_awake(ui->host, 0);
    if (w->video && !ui->given)
        ui->host->set_title(ui->host, ui_text(T_APP));
    free(w->video);
    free(w->description);
    free_comments(w);
    free_tracks(w);
    free_chapters(w);
    items_clear(&w->related);
    captions_free(&w->captions);
    CaptionLoad *loads = w->loads;
    ui->told.open = NULL;
    ui_need(ui, 0);
    *w = (Watch){.loads = loads, .track = -1, .max_height = -1, .rate = 1, .likes = -1, .dislikes = -1};
}

void watch_open(Ui *ui, const Item *it)
{
    Item *video = item_dup(it);   // `it` may belong to what is closed next
    bool immersive = ui->w.immersive;
    float rate = ui->w.rate;
    int height = ui->w.max_height, panel = ui->w.panel;
    bool awake = ui->w.awake;
    ui->w.awake = false;          // between two videos the device stays awake
    queue_left(ui, video);
    watch_close(ui);
    Watch *w = &ui->w;
    w->awake = awake;
    w->panel = panel;
    w->video = video;
    w->opened_at = ui->now;
    store_unqueue(&ui->store, item_key(&video->v));
    w->rate = rate;
    w->max_height = height;
    w->immersive = immersive;
    const Item *seen = store_history(&ui->store, item_key(&video->v));
    i64 end = video->v.duration_s * SECOND, pos = seen ? seen->pos_us : 0;
    if (pos > 5 * SECOND && (end <= 0 || pos < end - end / 20))
        w->start_us = w->seek_us = pos;
    ui->host->set_title(ui->host, video->v.title.p);
    watch_controls(ui);
    ui_need(ui, 0);
}

void watch_retry(Ui *ui)
{
    Watch *w = &ui->w;
    if (can(w)) {
        w->start_us = w->seek_us = w->ps.position_us;
        w->player.ops->close(w->player.self);
        w->player = (PipePlayer){0};
        w->ps = (PipePlayerState){0};
    }
    w->error = XE_NONE;
    w->message[0] = 0;
    w->final = false;
    ui_need(ui, 0);
}

static void take_details(Ui *ui, const XResult *r)
{
    Watch *w = &ui->w;
    const XVideo *old = &w->video->v;
    XVideo v = r->video;
    if (!v.id.n) v.id = old->id;
    if (!v.url.n) v.url = old->url;
    if (!v.title.n) v.title = old->title;
    if (!v.channel.n) v.channel = old->channel;
    if (!v.channel_url.n) v.channel_url = old->channel_url;
    if (!v.thumb.n || old->thumb.n) v.thumb = old->thumb.n ? old->thumb : v.thumb;
    if (!v.published.n) v.published = old->published;
    if (v.duration_s <= 0) v.duration_s = old->duration_s;
    if (v.views < 0) v.views = old->views;
    Item *it = item_new(&v);
    free(w->video);
    w->video = it;
    ui->host->set_title(ui->host, it->v.title.p);
    if (r->description.n || !w->description) {
        free(w->description);
        w->description = xstrdup(str_c(&ui->frame, (Str){r->description.p, MIN(r->description.n, (size_t)20000)}));
    }
    w->n_heights = 0;
    for (int h = 4320; h > 0 && w->n_heights < MAX_HEIGHTS;) {   // descending, each once
        int best = 0;
        for (int i = 0; i < r->n_streams; i++)
            if (r->streams[i].height < h && r->streams[i].height > best)
                best = r->streams[i].height;
        if (best)
            w->heights[w->n_heights++] = best;
        h = best;
    }
    for (int i = w->n_chapters ? r->n_chapters : 0; i < r->n_chapters && w->n_chapters < MAX_CHAPTERS; i++)
        w->chapters[w->n_chapters++] = (Chapter){r->chapters[i].at_s * SECOND, xstrdup(str_c(&ui->frame, r->chapters[i].title))};
    if (w->n_tracks || !r->n_captions)
        return;
    for (int i = 0; i < r->n_captions && w->n_tracks < MAX_TRACKS; i++) {
        const XCaption *c = &r->captions[i];
        if (!c->url.n)
            continue;
        Str name = c->name.n ? c->name : c->lang;
        w->tracks[w->n_tracks++] = (Track){xstrdup(str_c(&ui->frame, c->lang)), xstrdup(str_c(&ui->frame, name)),
                                           xstrdup(str_c(&ui->frame, c->url)), c->automatic};
    }
    if (ui->store.set.captions && w->track < 0)
        watch_track(ui, -2);
}

static void take_streams(Ui *ui, const XResult *r)
{
    Watch *w = &ui->w;
    if (can(w) && w->ps.status != PIPE_PLAYER_ERROR) {
        w->player.ops->refresh(w->player.self, r->streams, r->n_streams);
        return;
    }
    if (can(w)) {
        w->start_us = w->ps.position_us;
        w->player.ops->close(w->player.self);
        w->player = (PipePlayer){0};
    }
    PlayerOpen o = {.host = ui->host, .http = ui->http, .streams = r->streams, .n_streams = r->n_streams,
                    .start_us = w->start_us, .duration_us = MAX(w->video->v.duration_s, 0) * SECOND, .max_height = watch_limit(ui),
                    .screen_height = (int)ui->H, .volume = watch_loudness(ui), .rate = w->rate, .paused = w->paused};
    w->seek_us = w->start_us;
    if (!r->n_streams || !player_open(&o, &w->player)) {
        w->player = (PipePlayer){0};
        if (r->final) {
            w->error = XE_UNAVAILABLE;
            scopy(w->message, sizeof w->message, ui_text(T_ERR_NO_STREAM));
        }
        return;
    }
    w->kept_at = ui->now;
}

static void take_comments(Ui *ui, const XResult *r)
{
    Watch *w = &ui->w;
    enum { MAX_COMMENTS = 1000 };
    w->comments_done = true;
    int n = MIN(r->n_comments, MAX_COMMENTS - w->n_comments);
    if (r->error || n <= 0) {
        w->comments_more = false;
        return;
    }
    w->comments = xrealloc(w->comments, mul_size((size_t)(w->n_comments + n), sizeof *w->comments));
    for (int i = 0; i < n; i++) {
        const XComment *c = &r->comments[i];
        w->comments[w->n_comments++] = (Comment){xstrdup(str_c(&ui->frame, c->author)),
            xstrdup(str_c(&ui->frame, (Str){c->text.p, MIN(c->text.n, (size_t)4000)})), xstrdup(str_c(&ui->frame, c->published)),
            c->likes, 0};
    }
    w->comments_more = r->more;
}

bool watch_result(Ui *ui, XResult *r)
{
    Watch *w = &ui->w;
    if (!w->video || !r->ticket)
        return false;
    if (r->ticket == w->t_related) {
        w->t_related = 0;
        w->related_done = true;
        for (int i = 0; i < r->n_items; i++)
            if (r->items[i].url.n && !r->items[i].is_list && !str_eq(item_key(&r->items[i]), item_key(&w->video->v)) &&
                items_find(&w->related, item_key(&r->items[i])) < 0 && !store_hidden(&ui->store, &r->items[i]))
                items_add(&w->related, item_new(&r->items[i]));
        return true;
    }
    if (r->ticket == w->t_extra) {
        w->t_extra = 0;
        watch_extra_take(ui, r);
        return true;
    }
    if (r->ticket == w->t_comments) {
        w->t_comments = 0;
        take_comments(ui, r);
        return true;
    }
    if (r->ticket != w->t_resolve)
        return false;
    if (r->error || r->final) {
        w->t_resolve = 0;
        w->final = true;
    }
    if (r->error) {
        if (!can(w) || w->ps.status == PIPE_PLAYER_ERROR) {
            w->error = r->error;
            scopy(w->message, sizeof w->message, str_c(&ui->frame, r->message));
        }
        return true;
    }
    if (r->video.is_list) {   // the link was a channel or playlist
        Item *list = item_dup(w->video);
        list->v.is_list = true;
        watch_close(ui);
        Page *p = page_watch(ui);
        if (p) {
            p->kind = PG_LIST;
            free(p->query);
            p->query = xstrdup(list->v.url.p);
            free(p->about);
            p->about = list;
        } else {
            free(list);
        }
        return true;
    }
    take_details(ui, r);
    take_streams(ui, r);
    return true;
}

void watch_related(Ui *ui)
{
    Watch *w = &ui->w;
    if (!ui->x || w->related_done || w->t_related || !w->video || looks_like_link(w->video->v.title) || !w->video->v.title.n)
        return;
    w->t_related = extract_ask(ui->x, ui->store.set.sound_only ? X_RADIO : X_RELATED, arena_fmt(&ui->frame, "%s\t%s", w->video->v.url.p, w->video->v.title.p), 0);
}

void watch_comments(Ui *ui)
{
    Watch *w = &ui->w;
    if (!ui->x || w->t_comments || !w->video || (w->comments_done && !w->comments_more))
        return;
    w->comments_asked = true;
    w->t_comments = extract_ask(ui->x, X_COMMENTS, w->video->v.url.p, w->n_comments);
}

static void ended(Ui *ui)
{
    Watch *w = &ui->w;
    if (ui->sleep_end) {
        ui->sleep_end = false;
        w->next_cancelled = true;
    }
    if (ui->store.set.repeat == REPEAT_ONE && !w->next_cancelled) {
        watch_pause(ui, false);   // begins again
        return;
    }
    bool listed = ui->store.queue.n || (ui->store.set.repeat == REPEAT_ALL && ui->store.played.n);
    if (!w->next_at && !w->next_cancelled && (ui->store.set.autoplay || listed) && watch_next(ui)) {
        w->next_at = ui->now + (listed || ui->hidden ? 0 : 6 * SEC_NS);   // nobody asks about what was put in a queue
        watch_remember(ui);
    }
    if (!w->next_at)
        return;
    if (ui->now >= w->next_at)
        watch_play_next(ui);
    else
        ui_need(ui, 0);
}

void watch_update(Ui *ui)
{
    Watch *w = &ui->w;
    caption_loads_update(ui);
    if (!w->video)
        return;
    if (ui->x && !w->t_resolve && !w->error && !w->final)
        w->t_resolve = extract_ask(ui->x, X_RESOLVE, w->video->v.url.p, 0);
    watch_related(ui);
    watch_extra_ask(ui);
    if (w->error && !watch_shown(ui) && retry_due(ui, &w->retry, w->error))   // else the page does it
        watch_retry(ui);
    if (!can(w))
        return;
    w->ps = (PipePlayerState){.size = sizeof w->ps};
    w->player.ops->state(w->player.self, &w->ps);
    PipePlayerState *s = &w->ps;
    watch_sleep_update(ui);
    watch_loading(ui);
    watch_skip(ui);
    s->error[sizeof s->error - 1] = 0;
    if (ui->now < w->seek_until) {
        if (llabs(s->position_us - w->seek_us) < SECOND && s->status != PIPE_PLAYER_BUFFERING)
            w->seek_until = 0;
        else
            ui_need(ui, 50000000);
    }
    if (s->needs_refresh && !w->t_resolve && ui->x && (!w->refreshed_at || ui->now - w->refreshed_at > 8 * SEC_NS)) {
        w->refreshed_at = ui->now;
        w->t_resolve = extract_ask(ui->x, X_RESOLVE, w->video->v.url.p, 0);
    }
    if (s->status == PIPE_PLAYER_ERROR && !w->t_resolve && !w->error) {
        w->error = XE_BROKEN;
        scopy(w->message, sizeof w->message, s->error[0] ? s->error : ui_text(T_ERR_PLAYBACK));
    }
    if (watch_playing(ui) && ui->now - w->kept_at > 15 * SEC_NS)
        watch_remember(ui);
    if (s->status == PIPE_PLAYER_ENDED)
        ended(ui);
    else
        w->next_at = 0;
}
