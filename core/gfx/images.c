#include "draw.h"
#include "image_io.h"
#include "../net/http.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { IMAGE_SLOTS=192, IMAGE_PENDING=24, IMAGE_MEMORY=48*1024*1024, FADE_MS=150 };
typedef enum { IMG_EMPTY, IMG_QUEUED, IMG_WORKING, IMG_DECODED, IMG_READY, IMG_FAILED } ImageState;
typedef struct Image {
    char *url;
    u64 key, used, ready_at;
    ImageState state;
    int wanted_w, wanted_h, width, height;
    u8 *pixels;
    GLuint texture;
} Image;

// Workers own requests until publication. The render thread owns URLs and GL names.
struct GfxImages {
    PipeHost *host;
    Http *http;
    Thread workers[2];
    pthread_mutex_t jobs, disk;
    pthread_cond_t available;
    Cancel cancel;
    atomic_uint running;
    atomic_uint decoded;
    char *dir;
    unsigned pending;
    int edge;
    u64 clock;
    size_t bytes;
    Image slots[IMAGE_SLOTS];
    bool fading;
};

static const u64 ms = 1000000;

static u64 hash_url(Str url, u64 seed, u64 prime)
{
    for (size_t i = 0; i < url.n; i++) seed = (seed ^ (u8)url.p[i])*prime;
    return seed;
}

static void disk_key(char key[33], u64 first, Str url)
{
    snprintf(key,33,"%016llx%016llx",(unsigned long long)first,
             (unsigned long long)hash_url(url,UINT64_C(0x9e3779b97f4a7c15),UINT64_C(0xc2b2ae3d27d4eb4f)));
}

char *gfx_image_path(const Gfx *g, Str url, Arena *a)
{
    if (!g->images || !g->images->dir || !url.n) return NULL;
    char key[33];
    disk_key(key,hash_url(url,UINT64_C(14695981039346656037),UINT64_C(1099511628211)),url);
    return arena_fmt(a,"%s/%s",g->images->dir,key);
}

static void load(GfxImages *b, Image *e)
{
    Str url = str(e->url);
    char key[33];
    disk_key(key,e->key,url);
    Buf body = {0};
    pthread_mutex_lock(&b->disk);
    if (!atomic_load(&b->cancel.stop)) gfx_disk_read(b->dir,key,&body);
    pthread_mutex_unlock(&b->disk);
    int w = 0, h = 0;
    u8 *pixels = NULL;
    if (!atomic_load(&b->cancel.stop))
        pixels = gfx_decode(&body,e->wanted_w,e->wanted_h,&w,&h,b->edge);
    buf_free(&body);
    if (!pixels && !atomic_load(&b->cancel.stop)) {
        HttpRequest req = {.url=e->url,.max_body=IMAGE_BODY_MAX,.cancel=&b->cancel};
        HttpResponse res = {0};
        if (http_fetch(b->http,&req,&res) == HTTP_OK && res.status == 200 &&
            !atomic_load(&b->cancel.stop)) {
            pixels = gfx_decode(&res.body,e->wanted_w,e->wanted_h,&w,&h,b->edge);
            if (pixels && b->dir) {
                pthread_mutex_lock(&b->disk);
                if (!atomic_load(&b->cancel.stop)) gfx_disk_write(b->dir,key,&res.body);
                pthread_mutex_unlock(&b->disk);
            }
        }
        buf_free(&res.body);
    }
    u64 finished = now_ns();
    pthread_mutex_lock(&b->jobs);
    e->pixels = pixels;
    e->width = w;
    e->height = h;
    e->ready_at = finished;
    e->state = pixels ? IMG_DECODED : IMG_FAILED;
    if (pixels) atomic_fetch_add(&b->decoded,1);
    else b->pending--;
    pthread_mutex_unlock(&b->jobs);
    if (b->host->wake) b->host->wake(b->host);
}

static void *worker(void *data)
{
    GfxImages *b = data;
    pthread_mutex_lock(&b->jobs);
    while (!atomic_load(&b->cancel.stop)) {
        Image *job = NULL;
        for (int i = 0; i < COUNT(b->slots); i++) {
            Image *e = &b->slots[i];
            if (e->state == IMG_QUEUED && (!job || e->used < job->used)) job = e;
        }
        if (!job) {
            pthread_cond_wait(&b->available,&b->jobs);
            continue;
        }
        job->state = IMG_WORKING;
        pthread_mutex_unlock(&b->jobs);
        load(b,job);
        pthread_mutex_lock(&b->jobs);
    }
    pthread_mutex_unlock(&b->jobs);
    atomic_fetch_sub(&b->running,1);
    return NULL;
}

void gfx_images_start(Gfx *g, Http *http)
{
    if (g->images || !http) return;
    GfxImages *b = NEW(GfxImages);
    b->host = g->host;
    b->http = http;
    b->edge = g->max_texture ? MIN(g->max_texture,IMAGE_EDGE_MAX) : 512;
    atomic_init(&b->running,0);
    atomic_init(&b->decoded,0);
    atomic_init(&b->cancel.stop,false);
    if (pthread_mutex_init(&b->jobs,NULL) != 0) {
        free(b);
        return;
    }
    if (pthread_mutex_init(&b->disk,NULL) != 0) {
        pthread_mutex_destroy(&b->jobs);
        free(b);
        return;
    }
    cond_init(&b->available);
    if (g->host->cache_dir && g->host->cache_dir[0]) {
        Arena a = {0};
        b->dir = xstrdup(arena_fmt(&a,"%s/images",g->host->cache_dir));
        arena_free(&a);
    }
    for (int i = 0; i < COUNT(b->workers); i++) {
        atomic_fetch_add(&b->running,1);
        if (!thread_start(&b->workers[i],"gfx-image",worker,b)) atomic_fetch_sub(&b->running,1);
    }
    g->images = b;
}

static size_t image_bytes(const Image *e)
{
    return (size_t)e->width*e->height*4;
}

// Called with jobs held. Transfer the GL name out so driver work can run unlocked.
static GLuint remove_image(GfxImages *b, Image *e)
{
    GLuint id = e->texture;
    if (id) b->bytes -= image_bytes(e);
    free(e->url);
    *e = (Image){0};
    return id;
}

static Image *oldest(GfxImages *b, bool only_ready)
{
    Image *victim = NULL;
    for (int i = 0; i < COUNT(b->slots); i++) {
        Image *e = &b->slots[i];
        if (!only_ready && e->state == IMG_EMPTY) return e;
        if ((e->state == IMG_READY || (!only_ready && e->state == IMG_FAILED)) &&
            (!victim || e->used < victim->used)) victim = e;
    }
    return victim;
}

void gfx_images_pump(Gfx *g, unsigned limit)
{
    GfxImages *b = g->images;
    if (!b || atomic_load(&b->cancel.stop)) return;
    if (g->drawing) b->fading = false;
    while (limit-- && atomic_load(&b->decoded)) {
        Image *e = NULL;
        pthread_mutex_lock(&b->jobs);
        for (int i = 0; i < COUNT(b->slots); i++)
            if (b->slots[i].state == IMG_DECODED) { e = &b->slots[i]; break; }
        if (!e) {
            pthread_mutex_unlock(&b->jobs);
            break;
        }
        while (b->bytes + image_bytes(e) > IMAGE_MEMORY) {
            Image *victim = oldest(b,true);
            if (!victim) break;
            GLuint id = remove_image(b,victim);
            pthread_mutex_unlock(&b->jobs);
            gfx_texture_drop(g,id);
            pthread_mutex_lock(&b->jobs);
        }
        pthread_mutex_unlock(&b->jobs);
        GLuint id = gfx_texture(g,GL_RGBA,e->width,e->height,e->pixels);
        free(e->pixels);
        u64 uploaded = now_ns();
        pthread_mutex_lock(&b->jobs);
        e->pixels = NULL;
        e->texture = id;
        e->ready_at = uploaded;
        e->state = id ? IMG_READY : IMG_FAILED;
        if (id) b->bytes += image_bytes(e);
        b->pending--;
        atomic_fetch_sub(&b->decoded,1);
        pthread_mutex_unlock(&b->jobs);
    }
}

static Image *lookup(Gfx *g, Str url, int w, int h)
{
    GfxImages *b = g->images;
    if (!b || !atomic_load(&b->running) || atomic_load(&b->cancel.stop) || !url.p ||
        url.n > 16384 || (!str_starts(url,S("https://")) && !str_starts(url,S("http://")))) return NULL;
    u64 key = hash_url(url,UINT64_C(14695981039346656037),UINT64_C(1099511628211));
    pthread_mutex_lock(&b->jobs);
    for (int i = 0; i < COUNT(b->slots); i++) {
        Image *e = &b->slots[i];
        if (e->key != key || !e->url || !str_eq(str(e->url),url)) continue;
        e->used = ++b->clock;
        if (e->state == IMG_FAILED && b->pending < IMAGE_PENDING && now_ns()-e->ready_at > 30000*ms) {
            e->state = IMG_QUEUED;
            b->pending++;
            pthread_cond_signal(&b->available);
        }
        if (e->state == IMG_QUEUED) {
            e->wanted_w = MAX(w,e->wanted_w);
            e->wanted_h = MAX(h,e->wanted_h);
        }
        Image *ready = e->state == IMG_READY ? e : NULL;
        pthread_mutex_unlock(&b->jobs);
        return ready;
    }
    Image *e = b->pending < IMAGE_PENDING ? oldest(b,false) : NULL;
    if (!e || memchr(url.p,0,url.n)) {
        pthread_mutex_unlock(&b->jobs);
        return NULL;
    }
    GLuint old = remove_image(b,e);
    e->url = xalloc(url.n+1);
    memcpy(e->url,url.p,url.n);
    e->key = key;
    e->used = ++b->clock;
    e->wanted_w = w;
    e->wanted_h = h;
    e->state = IMG_QUEUED;
    b->pending++;
    pthread_cond_signal(&b->available);
    pthread_mutex_unlock(&b->jobs);
    gfx_texture_drop(g,old);
    return NULL;
}

bool gfx_image(Gfx *g, Rect r, float radius, Str url, bool cover, Color back)
{
    if (!(r.w > 0 && r.h > 0) || !isfinite(r.w) || !isfinite(r.h)) return false;
    int w = (int)ceilf(MIN(r.w,(float)IMAGE_EDGE_MAX));
    int h = (int)ceilf(MIN(r.h,(float)IMAGE_EDGE_MAX));
    Image *e = lookup(g,url,w,h);
    float fade = e ? MIN(1.f,(float)(now_ns()-e->ready_at)/(FADE_MS*ms)) : 0;
    if (fade < 1 || !cover) gfx_rect(g,r,radius,back);
    if (!e) return false;
    float uv[] = {0,0,1,1};
    float sx = r.w/e->width, sy = r.h/e->height;
    if (cover) {
        float scale = MAX(sx,sy);
        uv[0] = (1.f-sx/scale)*.5f;
        uv[1] = (1.f-sy/scale)*.5f;
        uv[2] = 1.f-uv[0];
        uv[3] = 1.f-uv[1];
    } else {
        float scale = MIN(sx,sy);
        float iw = e->width*scale, ih = e->height*scale;
        r = (Rect){r.x+(r.w-iw)*.5f,r.y+(r.h-ih)*.5f,iw,ih};
    }
    if (fade < 1) g->images->fading = true;
    gfx_quad(g,r,radius,0,0xffffffff,0xffffffff,DRAW_IMAGE,e->texture,uv,fade);
    return true;
}

bool gfx_images_ready(Gfx *g, const Str *urls, int n)
{
    bool ready = true;
    if (g->stage == 5) gfx_images_pump(g,2);
    for (int i = 0; i < n; i++)
        if (!lookup(g,urls[i],0,0)) ready = false;
    return ready;
}

void gfx_images_shutdown(Gfx *g)
{
    gfx_fonts_shutdown(g);
    GfxImages *b = g->images;
    if (!b) return;
    pthread_mutex_lock(&b->jobs);
    atomic_store(&b->cancel.stop,true);
    pthread_cond_broadcast(&b->available);
    pthread_mutex_unlock(&b->jobs);
}

bool gfx_images_stopped(const Gfx *g)
{
    return gfx_fonts_stopped(g) && (!g->images || !atomic_load(&g->images->running));
}

bool gfx_animating(const Gfx *g)
{
    return g->images && (g->images->fading || atomic_load(&g->images->decoded));
}

void gfx_images_free(Gfx *g, bool gl)
{
    GfxImages *b = g->images;
    if (!b) return;
    for (int i = 0; i < COUNT(b->workers); i++) thread_join(&b->workers[i]);
    for (int i = 0; i < COUNT(b->slots); i++) {
        Image *e = &b->slots[i];
        if (gl && e->texture) g->gl.DeleteTextures(1,&e->texture);
        free(e->url);
        free(e->pixels);
    }
    pthread_cond_destroy(&b->available);
    pthread_mutex_destroy(&b->disk);
    pthread_mutex_destroy(&b->jobs);
    free(b->dir);
    free(b);
}
