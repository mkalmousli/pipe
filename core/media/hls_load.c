// Transfers of the HLS loader thread: bytes into the fifo, decryption, resuming, waiting after failures.
#include "hls_int.h"

static const u64 LINKS_LIMIT = 60000 * MS, NETWORK_LIMIT = 60000 * MS;

// Waits while the reader is behind. False: this transfer is not wanted any more.
static bool push(Hls *h, const u8 *p, size_t n)
{
    pthread_mutex_lock(&h->lock);
    while (n) {
        u64 from = now_ns();
        while (h->fill == HLS_FIFO && !h->stop && h->job_gen == h->seek_gen)
            pthread_cond_wait(&h->work, &h->lock);
        h->job_waited += now_ns() - from;
        if (h->stop || h->job_gen != h->seek_gen)
            break;
        size_t at = (h->head + h->fill) % HLS_FIFO, part = MIN(n, MIN(HLS_FIFO - h->fill, HLS_FIFO - at));
        memcpy(h->fifo + at, p, part);
        h->fill += part;
        p += part;
        n -= part;
        pthread_cond_broadcast(&h->data);
    }
    pthread_mutex_unlock(&h->lock);
    return !n;
}

// CBC decryption of a stream cut at any byte. The last block stays in `held` because it carries the padding.
static bool push_encrypted(Hls *h, const u8 *p, size_t n)
{
    u8 plain[4096];
    while (n) {
        if (h->n_held == 16) {
            av_aes_crypt(h->aes, plain, h->held, 1, h->iv, 1);
            h->n_held = 0;
            if (!push(h, plain, 16))
                return false;
        }
        if (!h->n_held && n > 16) {
            size_t part = MIN((n - 1) / 16 * 16, sizeof plain);
            av_aes_crypt(h->aes, plain, p, (int)(part / 16), h->iv, 1);
            if (!push(h, plain, part))
                return false;
            p += part, n -= part;
            continue;
        }
        size_t part = MIN(n, (size_t)(16 - h->n_held));
        memcpy(h->held + h->n_held, p, part);
        h->n_held += (int)part;
        p += part, n -= part;
    }
    return true;
}

static bool push_padding(Hls *h)
{
    if (h->n_held != 16)
        return true;              // cut short; the demuxer copes
    u8 plain[16];
    av_aes_crypt(h->aes, plain, h->held, 1, h->iv, 1);
    h->n_held = 0;
    int pad = plain[15];
    return push(h, plain, pad >= 1 && pad <= 16 ? (size_t)(16 - pad) : 16);
}

static bool on_data(void *ctx, const u8 *p, size_t n)
{
    Hls *h = ctx;
    if (!h->job_checked) {
        h->job_checked = true;
        if (h->resp.status != 200 && h->resp.status != 206)
            return false;
        h->job_skip = h->job_ranged && h->resp.status == 200 ? h->job_skip : 0;
    }
    size_t drop = (size_t)MIN((i64)n, h->job_skip);
    h->job_skip -= (i64)drop;
    p += drop, n -= drop;
    h->job_done += (i64)n;
    h->job_bytes += (i64)n;
    return h->job_encrypted ? push_encrypted(h, p, n) : push(h, p, n);
}

// Ends early when a seek or a new link arrives.
static void pause_ms(Hls *h, u64 ms)
{
    pthread_mutex_lock(&h->lock);
    u32 gen = h->url_gen, seek = h->seek_gen;
    u64 until = now_ns() + ms * MS;
    for (u64 now; !h->stop && gen == h->url_gen && seek == h->seek_gen && (now = now_ns()) < until;)
        cond_wait_ns(&h->work, &h->lock, until - now);
    pthread_mutex_unlock(&h->lock);
}

void hls_give_up(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    h->gave_up = true;
    pthread_cond_broadcast(&h->data);
    while (!h->stop && h->gave_up)
        pthread_cond_wait(&h->work, &h->lock);
    pthread_mutex_unlock(&h->lock);
}

// Reacts to a failed request: wait for new links, or wait a little. After too long the reader gets an error.
// `may_vanish`: a segment of a live stream, whose loss says nothing about the link.
void hls_failed(Hls *h, int status, HttpError e, u32 url_gen, bool may_vanish)
{
    if (e == HTTP_CANCELLED && !status)
        return;
    pthread_mutex_lock(&h->lock);
    bool refused = status == 401 || status == 403 || (!may_vanish && (status == 404 || status == 410));
    if (!h->trouble_since)
        h->trouble_since = now_ns();
    if (refused && url_gen == h->url_gen && !h->stop) {
        h->dead = true;
        while (!h->stop && h->dead && now_ns() - h->trouble_since < LINKS_LIMIT)
            cond_wait_ns(&h->work, &h->lock, 500 * MS);
        bool late = h->dead && !h->stop;
        pthread_mutex_unlock(&h->lock);
        if (late)
            hls_give_up(h);
        return;
    }
    u64 wait = MIN(250u << MIN(h->fails, 4), 4000u);
    h->fails++;
    bool late = now_ns() - h->trouble_since > NETWORK_LIMIT;
    pthread_mutex_unlock(&h->lock);
    LOGI("media: HLS request failed (%s, status %d)", http_error_text(e), status);
    if (late)
        hls_give_up(h);
    else
        pause_ms(h, wait);
}

void hls_fine(Hls *h)
{
    pthread_mutex_lock(&h->lock);
    h->fails = 0;
    h->trouble_since = 0;
    pthread_mutex_unlock(&h->lock);
}

static bool get_key(Hls *h, const HlsKey *k)
{
    if (h->key_url && !strcmp(h->key_url, k->url))
        return true;
    HttpRequest rq = {.url = k->url, .headers = h->job_headers, .max_body = 4096, .cancel = &h->cancel};
    HttpResponse resp = {0};
    HttpError e = http_fetch(h->http, &rq, &resp);
    bool good = e == HTTP_OK && resp.status == 200 && resp.body.n == 16;
    if (good) {
        memcpy(h->key, resp.body.p, 16);
        free(h->key_url);
        h->key_url = xstrdup(k->url);
    } else {
        hls_failed(h, resp.status, e, h->loaded_gen, false);
    }
    buf_free(&resp.body);
    return good;
}

// One file or byte range into the fifo, resumed where it broke off. False: given up, or a seek came.
bool hls_load_part(Hls *h, const char *url, i64 from, i64 len, const HlsKey *key, i64 seq)
{
    u32 gen = h->job_gen, url_gen = h->loaded_gen;
    if (!h->job_done && key) {
        if (key->unsupported) {
            LOGW("media: this HLS encryption is not supported");
            hls_give_up(h);
            return false;
        }
        if (!get_key(h, key))
            return false;
        memcpy(h->iv, key->iv, 16);
        if (!key->has_iv)
            for (int i = 0; i < 16; i++)
                h->iv[i] = i < 8 ? 0 : (u8)((u64)seq >> (8 * (15 - i)));
        if (!h->aes)
            h->aes = av_aes_alloc();
        if (!h->aes || av_aes_init(h->aes, h->key, 128, 1) < 0)
            return false;
        h->n_held = 0;
    }
    h->job_encrypted = key != NULL;
    if (len >= 0 && h->job_done >= len)
        return true;
    HttpRequest rq = {.url = url, .headers = h->job_headers, .cancel = &h->cancel};
    h->job_ranged = from + h->job_done > 0 || len >= 0;
    if (h->job_ranged) {
        rq.range_from = from + h->job_done;
        rq.range_to = len >= 0 ? from + len - 1 : -1;
    }
    h->job_skip = from + h->job_done;
    h->job_checked = false;
    h->job_bytes = 0;
    h->job_waited = 0;
    h->resp = (HttpResponse){0};
    u64 start = now_ns();
    HttpError e = http_stream(h->http, &rq, &h->resp, on_data, h);
    buf_free(&h->resp.body);
    int status = h->resp.status;
    bool good = status == 200 || status == 206;
    if (h->job_bytes > 65536) {
        u64 took = now_ns() - start;
        double busy = (double)(took > h->job_waited ? took - h->job_waited : 1);
        i64 sample = (i64)((double)h->job_bytes * 1e9 / MAX(busy, 1e5));
        pthread_mutex_lock(&h->lock);
        h->speed = h->speed ? (h->speed + sample) / 2 : sample;
        pthread_mutex_unlock(&h->lock);
    }
    if (h->job_bytes)
        hls_fine(h);
    if (e == HTTP_OK && good)
        return !h->job_encrypted || push_padding(h);
    pthread_mutex_lock(&h->lock);
    bool wanted = !h->stop && gen == h->seek_gen;
    pthread_mutex_unlock(&h->lock);
    if (wanted)
        hls_failed(h, good ? 0 : status, e, url_gen, !h->list.ended);
    return false;
}

