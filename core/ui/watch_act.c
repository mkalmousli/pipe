// What the viewer does with the open video.
#include <math.h>

#include "ui.h"

#define SECOND ((i64)1000000)
#define SEC_NS UINT64_C(1000000000)

static bool can(const Watch *w) { return w->player.ops != NULL; }

void watch_controls(Ui *ui)
{
    ui->w.controls_until = ui->now + (ui->tv ? 5 : 3) * SEC_NS;
}

void watch_pause(Ui *ui, bool paused)
{
    Watch *w = &ui->w;
    if (!paused && w->ps.status == PIPE_PLAYER_ENDED)
        watch_seek(ui, 0);
    w->paused = paused;
    if (can(w))
        w->player.ops->pause(w->player.self, paused);
    if (paused)
        watch_remember(ui);
    ui_need(ui, 0);
}

void watch_seek(Ui *ui, i64 us)
{
    Watch *w = &ui->w;
    if (w->ps.live && w->ps.duration_us <= 0)
        return;
    us = MAX(us, 0);
    if (w->ps.duration_us > 0)
        us = MIN(us, MAX(w->ps.duration_us - SECOND / 2, 0));
    w->seek_us = w->start_us = us;
    w->seek_until = ui->now + SEC_NS * 3 / 2;
    w->next_cancelled = false;
    w->next_at = 0;
    if (can(w))
        w->player.ops->seek(w->player.self, us);
    ui_need(ui, 0);
}

void watch_jump(Ui *ui, int seconds)
{
    Watch *w = &ui->w;
    bool again = w->flash && (w->flash < 0) == (seconds < 0) && ui->now - w->flash_at < SEC_NS * 7 / 10;
    w->flash = again ? w->flash + seconds : seconds;
    w->flash_at = ui->now;
    watch_seek(ui, watch_position(ui) + seconds * SECOND);
}

void watch_volume(Ui *ui, float v)
{
    Settings *s = &ui->store.set;
    s->volume = CLAMP(v, 0.f, 1.f);
    s->muted = false;
    store_changed(&ui->store);
    if (can(&ui->w))
        ui->w.player.ops->volume(ui->w.player.self, s->volume);
    scopy(ui->toast, sizeof ui->toast, arena_fmt(&ui->frame, "%s %d %%", ui_text(T_VOLUME), (int)lroundf(s->volume * 100)));
    ui->toast_until = ui->now + SEC_NS;
}

void watch_mute(Ui *ui, bool on)
{
    ui->store.set.muted = on;
    store_changed(&ui->store);
    if (can(&ui->w))
        ui->w.player.ops->volume(ui->w.player.self, watch_loudness(ui));
}

void watch_rate(Ui *ui, float r)
{
    ui->w.rate = r;
    if (can(&ui->w))
        ui->w.player.ops->rate(ui->w.player.self, r);
    scopy(ui->toast, sizeof ui->toast, arena_fmt(&ui->frame, "%s %g×", ui_text(T_SPEED), (double)r));
    ui->toast_until = ui->now + SEC_NS;
}

void watch_sleep(Ui *ui, int minutes)
{
    ui->sleep_end = minutes < 0;
    ui->sleep_at = minutes > 0 ? ui->now + (u64)minutes * 60 * SEC_NS : 0;
    if (can(&ui->w))   // it may have been getting quieter already
        ui->w.player.ops->volume(ui->w.player.self, watch_loudness(ui));
}

// The last twenty seconds get quieter, then the video pauses where it is.
void watch_sleep_update(Ui *ui)
{
    const u64 fading = 20 * SEC_NS;
    Watch *w = &ui->w;
    if (!ui->sleep_at || !can(w))
        return;
    if (ui->now >= ui->sleep_at) {
        ui->sleep_at = 0;
        watch_pause(ui, true);
        w->player.ops->volume(w->player.self, watch_loudness(ui));
        ui_toast(ui, T_SLEPT);
        return;
    }
    u64 left = ui->sleep_at - ui->now;
    if (left > fading) {
        ui_need(ui, left - fading);
        return;
    }
    w->player.ops->volume(w->player.self, watch_loudness(ui) * (float)left / (float)fading);
    ui_need(ui, SEC_NS / 10);
}

int watch_chapter(const Ui *ui, i64 us)
{
    int at = -1;
    for (int i = 0; i < ui->w.n_chapters && ui->w.chapters[i].at_us <= us; i++)
        at = i;
    return at;
}

void watch_sound_only(Ui *ui, bool on)
{
    ui->store.set.sound_only = on;
    store_changed(&ui->store);
    watch_quality(ui, ui->w.max_height);
    ui_toast(ui, on ? T_SOUND_ON : T_SOUND_OFF);
    buzz(ui, PIPE_HAPTIC_TICK);
}

void watch_quality(Ui *ui, int height)
{
    ui->w.max_height = height;
    if (can(&ui->w))
        ui->w.player.ops->max_height(ui->w.player.self, watch_limit(ui));
}

void watch_immersive(Ui *ui, bool on)
{
    if (ui->tv || ui->w.immersive == on)
        return;
    ui->w.immersive = on;
    ui->host->set_fullscreen(ui->host, on);
    Page *p = page_watch(ui);
    if (on && p)
        scroll_to(&p->scroll, 0);
    ui->laid_out = false;
}

// -1 turns captions off, -2 picks the best track: the language chosen last, then English, then any.
void watch_track(Ui *ui, int track)
{
    Watch *w = &ui->w;
    Settings *s = &ui->store.set;
    if (track == -2) {
        int best = -1, score = -1;
        for (int i = 0; i < w->n_tracks; i++) {
            const Track *t = &w->tracks[i];
            int points = (s->caption_lang[0] && !strcmp(t->lang, s->caption_lang) ? 4 : 0) +
                         (!strncmp(t->lang, "en", 2) ? 2 : 0) + !t->automatic;
            if (points > score) {
                score = points;
                best = i;
            }
        }
        track = best;
        if (best < 0 && can(w)) {
            scopy(ui->toast, sizeof ui->toast, ui_text(T_NO_CAPTIONS));
            ui->toast_until = ui->now + 2 * SEC_NS;
        }
    } else if (track >= 0 && track < w->n_tracks) {
        scopy(s->caption_lang, sizeof s->caption_lang, w->tracks[track].lang);
        store_changed(&ui->store);
    }
    w->track = track < w->n_tracks ? track : -1;
    captions_free(&w->captions);
    caption_loads_cancel(ui);
    if (w->track >= 0)
        caption_load_start(ui, &w->tracks[w->track]);
    ui_need(ui, 0);
}
