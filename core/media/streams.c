#include "hls.h"
#include "player_int.h"

#include <stdio.h>
#include <stdlib.h>

StreamList streams_copy(const PipeStream *s, int n)
{
    StreamList l = {NEW_N(StreamInfo, MAX(n, 1)), 0};
    // Elements may come from another core version with a longer PipeStream: step by their own size.
    for (int i = 0; i < n; i++, s = (const PipeStream *)(const void *)((const char *)s + s->size)) {
        if (s->size < sizeof(PipeStream))
            break;                        // these fields all exist since ABI 1
        if (!s->url || !s->url[0])
            continue;
        StreamInfo from = {.id = (char *)(uintptr_t)s->id, .url = (char *)(uintptr_t)s->url,
                           .headers = (char *)(uintptr_t)s->headers, .height = MAX(s->height, 0), .fps = MAX(s->fps, 0),
                           .bitrate = MAX(s->bitrate, 0), .bytes = s->bytes, .hls = s->hls != 0};
        StreamInfo *to = &l.s[l.n++];
        info_copy(to, &from);
        scopy(to->vcodec, sizeof to->vcodec, s->vcodec ? s->vcodec : "");
        scopy(to->acodec, sizeof to->acodec, s->acodec ? s->acodec : "");
    }
    return l;
}

void streams_free(StreamList *l)
{
    for (int i = 0; i < l->n; i++)
        info_free(&l->s[i]);
    free(l->s);
    *l = (StreamList){0};
}

int streams_find(const StreamList *l, const char *id)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->s[i].id, id))
            return i;
    return -1;
}

static void add(StreamList *l, const StreamInfo *from)
{
    l->s = xrealloc(l->s, mul_size((size_t)l->n + 1, sizeof *l->s));
    info_copy(&l->s[l->n++], from);
}

static void add_master(StreamList *l, const StreamInfo *origin, const HlsMaster *m, Arena *a)
{
    bool grouped = false;
    for (int i = 0; i < m->n_variants; i++) {
        const HlsVariant *v = &m->variants[i];
        bool found = false;
        for (int k = 0; k < m->n_audio && !found; k++)
            found = v->audio_group[0] && !strcmp(m->audio[k].group, v->audio_group);
        grouped |= found;
        StreamInfo s = {.url = v->url, .headers = origin->headers, .height = v->height, .fps = v->fps,
                        .bitrate = v->bitrate, .hls = true};
        s.id = arena_fmt(a, "%s/v%d-%d", origin->id, v->height, v->bitrate);
        s.audio_group = found ? arena_fmt(a, "%s/a-%s/", origin->id, v->audio_group) : NULL;
        memcpy(s.vcodec, v->vcodec, sizeof s.vcodec);
        if (!found)
            memcpy(s.acodec, v->acodec, sizeof s.acodec);
        else if (!s.vcodec[0])
            scopy(s.vcodec, sizeof s.vcodec, "unknown");
        add(l, &s);
    }
    for (int turn = 0; grouped && turn < 2; turn++)       // the default rendition first
        for (int k = 0; k < m->n_audio; k++) {
            if (m->audio[k].is_default == (turn == 1))
                continue;
            StreamInfo s = {.url = m->audio[k].url, .headers = origin->headers, .hls = true, .acodec = "unknown"};
            s.id = arena_fmt(a, "%s/a-%s/%s", origin->id, m->audio[k].group, m->audio[k].name);
            add(l, &s);
        }
}

void streams_expand(StreamList *l, Http *http, Cancel *cancel)
{
    StreamList out = {0};
    for (int i = 0; i < l->n; i++) {
        const StreamInfo *s = &l->s[i];
        bool done = false;
        if (s->hls && (!s->height || l->n == 1) && info_video(s)) {
            HttpRequest rq = {.url = s->url, .headers = s->headers, .max_body = 4 << 20, .cancel = cancel};
            HttpResponse r = {0};
            Arena a = {0};
            HlsMaster m;
            if (http_fetch(http, &rq, &r) == HTTP_OK && r.status == 200 &&
                hls_parse_master(&a, (Str){r.body.p, r.body.n}, r.final_url[0] ? r.final_url : s->url, &m)) {
                add_master(&out, s, &m, &a);
                done = true;
            }
            buf_free(&r.body);
            arena_free(&a);
        }
        if (!done)
            add(&out, s);
    }
    streams_free(l);
    *l = out;
}
