// The thread that keeps a player going: opens sources, seeks, stops the clock while data is missing, follows
// new links, changes the quality, and at the end takes everything apart.
#include "player_int.h"

#include <limits.h>
#include <stdlib.h>

static const u64 SEC = 1000000000;

static void set_error(Player *p, const char *text)
{
    if (!p->failed)
        LOGW("media: playback failed: %s", text);
    p->failed = true;
    scopy(p->error, sizeof p->error, text);
}

static Demux *open_demux(Player *p, int stream, bool video, bool audio, bool alone, i64 us)
{
    DemuxConfig c = {.http = p->http, .info = &p->streams.s[stream], .times = &p->times, .video = video, .audio = audio,
                     .alone = alone, .start_us = us, .gen = p->gen, .wake = player_wake, .ctx = p};
    return demux_open(&c);
}

static Video *open_video(Player *p, Demux *d, i64 us)
{
    VideoConfig c = {.demux = d, .start_us = us, .gen = p->gen, .allow_hardware = p->allow_hardware,
                     .wake = player_wake, .clock = player_clock, .ctx = p};
    return video_new(&c);
}

static void forget_next(Player *p)
{
    pthread_mutex_lock(&p->lock);
    Video *v = p->next;
    if (v && p->promoted)
        p->late_before += video_info(v).late;
    p->next = NULL;
    p->promoted = false;
    pthread_mutex_unlock(&p->lock);
    video_free(v);
    demux_unref(p->next_vd);
    demux_unref(p->next_ad);
    p->next_vd = p->next_ad = NULL;
}

static void close_all(Player *p)
{
    forget_next(p);
    pthread_mutex_lock(&p->lock);
    Video *v = p->video;
    if (v)
        p->late_before += video_info(v).late;
    p->video = NULL;
    pthread_mutex_unlock(&p->lock);
    video_free(v);
    demux_unref(p->vd);
    demux_unref(p->ad);
    p->vd = p->ad = NULL;
}

static void set_gate(Player *p, bool open)
{
    p->gate = open;
    atomic_store(&p->running, open);
    sound_run(p->sound, open);
}

// Opens the streams that suit best, from the beginning of everything.
static void open_streams(Player *p, i64 us)
{
    close_all(p);
    set_gate(p, false);
    int v = select_video(p->streams.s, p->streams.n, &p->limits), a = select_audio(p->streams.s, p->streams.n, v);
    if (v < 0 && a < 0) {
        set_error(p, "There is no stream this device can play");
        return;
    }
    p->failed = p->ended = p->stalled = false;
    p->gen++;
    // A live stream starts at its newest end. Whether it is one is known only later; for others -1 means 0.
    i64 from = us <= 0 && p->streams.s[v >= 0 ? v : a].hls ? -1 : us;
    Video *video = NULL;
    if (v >= 0) {
        p->vd = open_demux(p, v, true, a == v, a == v || a < 0, from);
        video = open_video(p, p->vd, from);
    }
    if (a >= 0)
        p->ad = a == v ? demux_ref(p->vd) : open_demux(p, a, false, true, v < 0, from);
    sound_source(p->sound, p->ad);
    sound_seek(p->sound, from, p->gen);
    pthread_mutex_lock(&p->lock);
    p->video = video;
    pthread_mutex_unlock(&p->lock);
    p->stepped_at = p->seek_started = now_ns();
    p->late_seen = p->decoded_seen = 0;
}

// Only the sound goes on. It does not notice, unless it came with the picture.
static void drop_video(Player *p)
{
    if (!p->vd && !p->next_vd)
        return;
    if (!p->ad || p->ad == p->vd) {
        open_streams(p, MAX(sound_clock(p->sound, now_ns()), 0));
        return;
    }
    forget_next(p);
    pthread_mutex_lock(&p->lock);
    Video *old = p->video;
    if (old)
        p->late_before += video_info(old).late;
    p->video = NULL;
    pthread_mutex_unlock(&p->lock);
    video_free(old);
    demux_unref(p->vd);
    p->vd = NULL;
}

// The picture comes back beside the sound that plays.
static void add_video(Player *p, int v)
{
    i64 us = sound_clock(p->sound, now_ns());
    if (us < 0)
        us = 0;
    if (select_audio(p->streams.s, p->streams.n, v) == v) {   // both in one file
        open_streams(p, us);
        return;
    }
    p->next_vd = open_demux(p, v, true, false, false, us);
    Video *video = open_video(p, p->next_vd, us);
    pthread_mutex_lock(&p->lock);
    p->next = video;
    p->promoted = false;
    pthread_mutex_unlock(&p->lock);
    p->stepped_at = now_ns();
}

// Replaces the picture source without touching the sound, unless both come from one stream.
static void change_video(Player *p)
{
    if ((!p->vd && !p->ad) || p->failed)
        return;
    int v = select_video(p->streams.s, p->streams.n, &p->limits);
    if (v < 0 && p->limits.max_height < 0) {
        drop_video(p);
        return;
    }
    if (!p->vd) {
        if (v >= 0 && !p->next_vd)
            add_video(p, v);
        return;
    }
    const StreamInfo *now = demux_stream(p->next_vd ? p->next_vd : p->vd);
    if (v < 0 || !strcmp(p->streams.s[v].id, now->id))
        return;
    i64 us = sound_clock(p->sound, now_ns());
    forget_next(p);
    if (us < 0 || !strcmp(p->streams.s[v].id, demux_stream(p->vd)->id))
        return;
    LOGI("media: %d -> %d lines, %s", now->height, p->streams.s[v].height, p->streams.s[v].vcodec);
    bool move_sound = !p->ad || p->ad == p->vd;
    int a = move_sound ? select_audio(p->streams.s, p->streams.n, v) : -1;
    p->next_vd = open_demux(p, v, true, a == v, move_sound && (a == v || a < 0), us);
    if (a >= 0)
        p->next_ad = a == v ? demux_ref(p->next_vd) : open_demux(p, a, false, true, false, us);
    Video *video = open_video(p, p->next_vd, us);
    pthread_mutex_lock(&p->lock);
    p->next = video;
    p->promoted = false;
    pthread_mutex_unlock(&p->lock);
    p->stepped_at = now_ns();
}

// After picture_promote() swapped the videos: the rest of the change.
static void finish_change(Player *p)
{
    Demux *old_vd = p->vd, *old_ad = p->ad;
    p->vd = p->next_vd;
    p->next_vd = NULL;
    if (p->next_ad) {
        p->ad = p->next_ad;
        p->next_ad = NULL;
        sound_source(p->sound, p->ad);
    } else {
        old_ad = NULL;
    }
    forget_next(p);
    demux_unref(old_vd);
    demux_unref(old_ad);
    p->late_seen = p->decoded_seen = 0;
    p->checked_at = now_ns();
}

static void seek(Player *p, i64 us)
{
    if (!p->vd && !p->ad)
        return;
    DemuxInfo d = demux_info(p->vd ? p->vd : p->ad);
    if (d.live)
        us = MAX(us, d.window_us);
    else if (d.duration_us > 0)
        us = MIN(us, d.duration_us);
    set_gate(p, false);
    p->gen++;
    p->ended = p->stalled = false;
    p->seek_started = now_ns();
    forget_next(p);                       // it would arrive in the middle of nowhere; chosen again when needed
    if (p->vd)
        demux_seek(p->vd, us, p->gen);
    if (p->ad && p->ad != p->vd)
        demux_seek(p->ad, us, p->gen);
    pthread_mutex_lock(&p->lock);
    Video *v = p->video;
    pthread_mutex_unlock(&p->lock);
    if (v)
        video_seek(v, us, p->gen);
    sound_seek(p->sound, us, p->gen);
}

static void use_links(Player *p, Demux *d)
{
    int i = d ? streams_find(&p->streams, demux_stream(d)->id) : -1;
    if (i >= 0)
        demux_set_url(d, &p->streams.s[i]);
}

static void take_wishes(Player *p, bool ready)
{
    u64 now = now_ns();
    pthread_mutex_lock(&p->lock);
    // While a seek is on its way to its first picture the next one waits a little: otherwise dragging the
    // position bar would show nothing at all until it stops. Only the newest target counts.
    bool do_seek = p->seek_wanted && (ready || now - p->seek_started > SEC / 4);
    i64 us = p->seek_us;
    if (do_seek)
        p->seek_wanted = false;
    StreamList fresh = p->fresh;
    bool do_fresh = p->fresh_wanted, higher = p->max_height != p->limits.max_height;
    p->fresh = (StreamList){0};
    p->fresh_wanted = false;
    p->limits.max_height = p->max_height;
    pthread_mutex_unlock(&p->lock);
    if (do_fresh && fresh.n) {
        streams_expand(&fresh, p->http, &p->cancel);
        streams_free(&p->streams);
        p->streams = fresh;
        if (p->failed) {
            open_streams(p, us > 0 && do_seek ? us : MAX(sound_clock(p->sound, now), 0));
        } else {
            use_links(p, p->vd);
            if (p->ad != p->vd)
                use_links(p, p->ad);
            if (p->ad && p->ad != p->vd && streams_find(&p->streams, demux_stream(p->ad)->id) < 0)
                open_streams(p, MAX(sound_clock(p->sound, now), 0));      // the sound is not offered any more
            use_links(p, p->next_vd);
            if (p->next_ad != p->next_vd)
                use_links(p, p->next_ad);
        }
    } else {
        streams_free(&fresh);
    }
    if (do_seek)
        seek(p, us);
    if (do_fresh || higher)
        change_video(p);
}

static bool enough(const Demux *d, Track t, i64 clock, i64 want)
{
    if (!d)
        return true;
    DemuxInfo i = demux_info((Demux *)(uintptr_t)d);
    return !i.has[t] || i.eof[t] || i.full || (i.end_us[t] != INT64_MIN && i.end_us[t] - clock >= want);
}

static void handle_failures(Player *p, const VideoInfo *v)
{
    Demux *all[] = {p->vd, p->ad == p->vd ? NULL : p->ad};
    for (int i = 0; i < 2 && !p->failed; i++) {
        DemuxInfo d = {0};
        if (all[i])
            d = demux_info(all[i]);
        if (!d.failed)
            continue;
        int s = streams_find(&p->streams, demux_stream(all[i])->id);
        if (d.is_hls_master && s >= 0 && !p->streams.s[s].hls) {      // a playlist nobody announced
            p->streams.s[s].hls = true;
            p->streams.s[s].height = 0;
            streams_expand(&p->streams, p->http, &p->cancel);
            open_streams(p, 0);
            return;
        }
        set_error(p, d.error);
    }
    if (p->next_vd && demux_info(p->next_vd).failed)
        forget_next(p);
    if (!v->failed || p->failed)
        return;
    // The decoder gave up: without the hardware first, then another codec.
    int kind = stream_kind(demux_stream(p->vd)->vcodec);
    if (p->allow_hardware && v->hardware)
        p->allow_hardware = false;
    else
        p->limits.kind_height[kind] = 0;
    open_streams(p, MAX(sound_clock(p->sound, now_ns()), 0));
}

// Every few seconds: does the machine keep up, does the network?
static void watch_quality(Player *p, const VideoInfo *v, i64 ahead)
{
    u64 now = now_ns();
    if (now - p->checked_at < 4 * SEC || !p->vd)
        return;
    pthread_mutex_lock(&p->lock);
    bool visible = now - p->texture_at < SEC;
    pthread_mutex_unlock(&p->lock);
    u64 late = v->late - MIN(v->late, p->late_seen), all = v->decoded - MIN(v->decoded, p->decoded_seen);
    bool steady = p->gate && visible && now - p->stable_since > 4 * SEC;
    p->checked_at = now;
    p->late_seen = v->late;
    p->decoded_seen = v->decoded;
    if (!steady || p->next_vd)
        return;
    const StreamInfo *s = demux_stream(p->vd);
    i64 bits = demux_info(p->vd).speed * 8;
    if (late * 8 > all && all > 20 && s->height > 360) {
        LOGI("media: this machine is too slow for %d lines of %s", s->height, s->vcodec);
        p->limits.kind_height[stream_kind(s->vcodec)] = s->height - 1;
        change_video(p);
    } else if (p->stalls && bits && ahead < 8000000 && bits < (i64)s->bitrate * 11 / 10) {
        p->limits.bitrate = bits * 8 / 10;
        p->stalls = 0;
        change_video(p);
    } else if (p->limits.bitrate && now - p->stepped_at > 30 * SEC && ahead > 15000000 &&
               bits * 7 / 10 > p->limits.bitrate * 3 / 2) {
        p->limits.bitrate = bits * 7 / 10;
        p->stepped_at = now;
        change_video(p);
    }
}

static i64 buffered_until(Player *p, i64 duration)
{
    i64 until = INT64_MAX;
    Demux *d[TRACKS] = {p->vd, p->ad};
    for (int t = 0; t < TRACKS; t++) {
        DemuxInfo i = {0};
        if (d[t])
            i = demux_info(d[t]);
        if (!i.has[t])
            continue;
        i64 end = i.eof[t] && duration > 0 ? duration : i.end_us[t];
        until = MIN(until, end);
    }
    return until == INT64_MAX ? 0 : MAX(until, 0);
}

static void publish(Player *p, const VideoInfo *v, const SoundInfo *s, bool ready, i64 buffered, i64 duration)
{
    Demux *main = p->vd ? p->vd : p->ad;
    bool refresh = false, live = main && demux_info(main).live;
    Demux *all[] = {p->vd, p->ad, p->next_vd};
    for (int i = 0; i < 3; i++)
        refresh |= all[i] && demux_info(all[i]).needs_refresh;
    pthread_mutex_lock(&p->lock);
    PipePlayerState old = p->status, *o = &p->status;
    o->status = p->failed ? PIPE_PLAYER_ERROR : p->ended ? PIPE_PLAYER_ENDED : !p->opened ? PIPE_PLAYER_OPENING :
                !ready || p->stalled ? PIPE_PLAYER_BUFFERING : p->paused ? PIPE_PLAYER_PAUSED : PIPE_PLAYER_PLAYING;
    o->duration_us = live ? 0 : duration;
    o->buffered_us = buffered;
    o->live = live;
    o->needs_refresh = refresh;
    o->height = v->height;
    o->fps = v->fps;
    o->hardware = v->hardware;
    o->frames_dropped = p->late_before + v->late;
    o->audio_underruns = s->underruns;
    scopy(o->video_codec, sizeof o->video_codec, v->codec);
    scopy(o->audio_codec, sizeof o->audio_codec, s->codec);
    scopy(o->error, sizeof o->error, p->failed ? p->error : "");
    if (ready && !p->seek_wanted)
        p->seeking = false;
    bool tell = old.status != o->status || old.needs_refresh != o->needs_refresh || old.height != o->height;
    pthread_mutex_unlock(&p->lock);
    if ((tell || (ready && !p->gate)) && !atomic_load(&p->closing))
        p->host->wake(p->host);
}

// One look at everything. Returns whether the picture and sound of the last seek have arrived.
static bool step(Player *p, bool was_ready)
{
    take_wishes(p, was_ready);
    pthread_mutex_lock(&p->lock);
    bool promoted = p->promoted, paused = p->paused;
    if (!promoted && p->next && now_ns() - p->texture_at > SEC / 2)      // nobody draws: change here
        promoted = picture_promote(p, sound_clock(p->sound, now_ns()));
    Video *video = p->video;
    pthread_mutex_unlock(&p->lock);
    if (promoted)
        finish_change(p);
    VideoInfo v = {.ready = true, .ended = true, .end_us = INT64_MIN};
    if (video)
        v = video_info(video);
    handle_failures(p, &v);
    pthread_mutex_lock(&p->lock);
    video = p->video;
    pthread_mutex_unlock(&p->lock);
    if (video)
        v = video_info(video);
    SoundInfo s = sound_info(p->sound);
    if (s.failed)
        set_error(p, "Not enough resources to play");
    if (s.reseek && was_ready)
        seek(p, MAX(sound_clock(p->sound, now_ns()), 0));
    if (video && s.silent_end && v.first_us != INT64_MIN)
        sound_set_start(p->sound, v.first_us);

    i64 clock = sound_clock(p->sound, now_ns()), duration = p->duration;
    if (p->vd || p->ad) {
        i64 told = MAX(p->vd ? demux_info(p->vd).duration_us : 0, p->ad ? demux_info(p->ad).duration_us : 0);
        duration = told > 0 ? told : duration;
    }
    bool ready = !p->failed && (v.ready || v.ended) && s.ready && (p->vd || p->ad);
    p->opened |= ready;
    // Out of data: stand still until there is enough to go on for a while, more after every time.
    bool dry = s.starving || (v.starving && v.ready && clock > v.end_us);
    if (p->gate && dry && !p->stalled) {
        p->stalled = true;
        p->stalls++;
    }
    if (p->stalled) {
        i64 want = 1000000 * MIN(MAX(p->stalls, 1), 4);
        p->stalled = !(enough(p->vd, TRACK_VIDEO, clock, want) && enough(p->ad, TRACK_AUDIO, clock, want) && !v.starving);
    }
    if (ready && s.silent_end && v.ended && clock >= MAX(v.end_us, 0) && (p->gate || p->ended))
        p->ended = true;
    bool go = ready && !paused && !p->stalled && !p->ended;
    if (go && !p->gate)
        p->stable_since = now_ns();
    set_gate(p, go);
    i64 buffered = buffered_until(p, duration);
    watch_quality(p, &v, buffered - clock);
    publish(p, &v, &s, ready, buffered, duration);
    return ready;
}

void *control_main(void *arg)
{
    Player *p = arg;
    pthread_mutex_init(&p->times.lock, NULL);
    for (int i = 0; i < KINDS; i++)
        p->limits.kind_height[i] = INT_MAX;
    pthread_mutex_lock(&p->lock);
    p->limits.max_height = p->max_height;
    p->limits.screen_height = p->screen_height;
    pthread_mutex_unlock(&p->lock);
    p->allow_hardware = true;
    streams_expand(&p->streams, p->http, &p->cancel);
    if (!atomic_load(&p->closing))
        open_streams(p, p->seek_us);
    bool ready = false;
    while (!atomic_load(&p->closing)) {
        ready = step(p, ready);
        pthread_mutex_lock(&p->lock);
        if (!p->poked)
            cond_wait_ns(&p->cond, &p->lock, 50000000);
        p->poked = false;
        pthread_mutex_unlock(&p->lock);
    }
    // First everybody is told, then everybody is waited for, so the waiting times do not add up.
    sound_stop(p->sound);
    Demux *all[] = {p->vd, p->ad, p->next_vd, p->next_ad};
    for (int i = 0; i < COUNT(all); i++)
        if (all[i])
            demux_stop(all[i]);
    close_all(p);
    sound_free(p->sound);
    pthread_mutex_destroy(&p->times.lock);
    atomic_store(&p->done, true);
    return NULL;
}
