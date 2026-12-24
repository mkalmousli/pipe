#include "font.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

enum { FONT_REQUESTS=4096, FONT_WAYS=4, FONT_PENDING=256, FONT_CATALOG=2048, FONT_MEMORY=64*1024*1024 };
typedef struct Candidate {
    char *path;
    u8 map[FONT_COVERAGE];
    FontFace *faces;
    unsigned nfaces;
    Buf bytes;
    bool color, rejected;
    int score;
} Candidate;
typedef struct Choice {
    u32 cp;
    const FontFace *face;
    bool pending;
} Choice;

struct FontFallback {
    PipeHost *host;
    Thread thread;
    pthread_mutex_t lock;
    pthread_cond_t available;
    atomic_bool stop, running;
    Choice choice[FONT_REQUESTS];
    u32 queue[FONT_PENDING];
    unsigned first, count;
    bool working;
    Candidate **catalog;
    unsigned fonts;
    size_t bytes;
    char *cache;
};

typedef struct Scan {
    FontFallback *font;
    const char *path;
    int depth;
} Scan;

static bool cached_map(FontFallback *b, const char *path, Buf *map, Arena *a, char **key)
{
    if (!b->cache) return false;
    struct stat st;
    if (stat(path,&st) != 0 || (st.st_mode&S_IFMT) != S_IFREG ||
        st.st_size <= 0 || st.st_size > FONT_FILE_LIMIT) return false;
    u64 hash = UINT64_C(14695981039346656037);
    for (const char *p = path; *p; p++) hash = (hash^(u8)*p)*UINT64_C(1099511628211);
    *key = arena_fmt(a,"%s/%016llx-%llx-%llx",b->cache,(unsigned long long)hash,
                     (unsigned long long)st.st_size,(unsigned long long)st.st_mtime);
    return file_read(*key,FONT_COVERAGE+2,map) && map->n == FONT_COVERAGE+2 && map->p[0] == 2;
}

static void catalog(Scan *s, const char *path, const char *name)
{
    FontFallback *b = s->font;
    Buf map = {0};
    Arena a = {0};
    char *key = NULL;
    u8 coverage[FONT_COVERAGE+2] = {2};
    bool ok = cached_map(b,path,&map,&a,&key);
    if (ok) memcpy(coverage,map.p,sizeof coverage);
    else {
        Buf bytes = {0};
        if (file_read(path,FONT_FILE_LIMIT,&bytes)) {
            FontSpan span = {(const u8 *)bytes.p,bytes.n};
            unsigned n = font_collection(span);
            for (unsigned i = 0; i < n; i++) {
                FontFace face;
                if (!font_face(&face,span,i)) continue;
                coverage[1] |= face.cblc.n && face.cbdt.n;
                font_coverage(&face,coverage+2);
                ok = true;
            }
            if (ok && key) file_write_atomic(key,coverage,sizeof coverage);
        }
        buf_free(&bytes);
    }
    buf_free(&map);
    arena_free(&a);
    if (!ok) return;
    Candidate *c = NEW(Candidate);
    c->path = xstrdup(path);
    memcpy(c->map,coverage+2,sizeof c->map);
    c->color = coverage[1] != 0;
    c->score = (strstr(name,"Regular") || strstr(name,"DejaVuSans.") ||
                strstr(name,"wqy-zenhei") || strstr(name,"Arial")) ? 4 : 0;
    if (strstr(name,"Sans")) c->score += 2;   // like the bundled font; the others are for books and posters
    static const char *const special[] = {"Serif","Rashi","Kufi","Looped","Nastaliq","Condensed"};
    for (int i = 0; i < COUNT(special); i++)
        if (strstr(name,special[i])) c->score -= 3;
    if (strstr(name,"Italic") || strstr(name,"Bold") || strstr(name,"Mono")) c->score -= 2;
    b->catalog[b->fonts++] = c;
}

static bool scan(void *ctx, const char *name, bool directory)
{
    Scan *s = ctx;
    if (atomic_load(&s->font->stop) || s->font->fonts == FONT_CATALOG) return false;
    Str n = str(name);
    if (!directory && !str_ends(n,S(".ttf")) && !str_ends(n,S(".ttc")) &&
        !str_ends(n,S(".TTF")) && !str_ends(n,S(".TTC")) &&
        !str_ends(n,S(".otf")) && !str_ends(n,S(".otc"))) return true;
    Arena a = {0};
    const char *path = arena_fmt(&a,"%s/%s",s->path,name);
    if (directory && s->depth < 8) {
        Scan sub = {.font=s->font,.path=path,.depth=s->depth+1};
        dir_list(path,scan,&sub);
    } else if (!directory) catalog(s,path,name);
    arena_free(&a);
    return true;
}

static int order(const void *av, const void *bv)
{
    const Candidate *a = *(Candidate *const *)av, *b = *(Candidate *const *)bv;
    return a->score == b->score ? strcmp(a->path,b->path) : b->score-a->score;
}

static void discover(FontFallback *b)
{
#ifdef _WIN32
    const char *dirs[] = {"C:/Windows/Fonts"};
#elif defined(__ANDROID__)
    const char *dirs[] = {"/system/fonts"};
#elif defined(__APPLE__)
    const char *dirs[] = {"/System/Library/Fonts","/Library/Fonts"};
#else
    const char *dirs[] = {"/usr/share/fonts","/usr/local/share/fonts"};
#endif
    b->catalog = NEW_N(Candidate *,FONT_CATALOG);
    if (b->cache) dir_make(b->cache);
    for (int i = 0; i < COUNT(dirs) && !atomic_load(&b->stop); i++) {
        Scan s = {.font=b,.path=dirs[i]};
        dir_list(s.path,scan,&s);
    }
#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(__APPLE__)
    const char *home = getenv("HOME");
    if (home && !atomic_load(&b->stop)) {
        Arena a = {0};
        Scan s = {.font=b,.path=arena_fmt(&a,"%s/.local/share/fonts",home)};
        dir_list(s.path,scan,&s);
        s.path = arena_fmt(&a,"%s/.fonts",home);
        dir_list(s.path,scan,&s);
        arena_free(&a);
    }
#endif
    qsort(b->catalog,b->fonts,sizeof *b->catalog,order);
}

static bool load_faces(FontFallback *b, Candidate *c)
{
    size_t max = MIN((size_t)FONT_FILE_LIMIT,FONT_MEMORY-b->bytes);
    if (!max || !file_read(c->path,max,&c->bytes)) return false;
    FontSpan bytes = {(const u8 *)c->bytes.p,c->bytes.n};
    unsigned n = font_collection(bytes);
    if (!n) {
        buf_free(&c->bytes);
        return false;
    }
    c->faces = NEW_N(FontFace,n);
    for (unsigned i = 0; i < n; i++)
        if (font_face(c->faces+c->nfaces,bytes,i)) c->nfaces++;
    if (c->nfaces) return true;
    buf_free(&c->bytes);
    free(c->faces);
    c->faces = NULL;
    return false;
}

static const FontFace *match(Candidate *c, u32 cp, bool color)
{
    for (unsigned i = 0; i < c->nfaces; i++) {
        FontFace *f = &c->faces[i];
        if (color ? !f->cbdt.n : !f->outlines) continue;
        int index = font_index(f,cp);
        if (!index) continue;
        if (color) {
            int ppem = 0, advance = 0;
            if (font_emoji(f,index,32,&ppem,&advance).p) {
                if (f->glyf.n && !f->checked) font_check_outlines(f);
                return f;
            }
        } else {
            if (!f->checked) font_check_outlines(f);
            if (font_glyph_ok(f,index)) return f;
        }
    }
    return NULL;
}

static const FontFace *find(FontFallback *b, u32 cp)
{
    bool emoji = cp >= 0x1f000 && cp <= 0x1faff;
    for (int pass = 0; pass <= (emoji ? 1 : 0); pass++) {
        bool color = emoji && pass == 0;
        for (unsigned i = 0; i < b->fonts && !atomic_load(&b->stop); i++) {
            Candidate *c = b->catalog[i];
            unsigned block = cp/256;
            if (c->rejected || (color && !c->color) || !(c->map[block/8]&(1u<<(block%8)))) continue;
            bool retained = c->bytes.p != NULL;
            if (!retained && !load_faces(b,c)) {
                c->rejected = true;
                continue;
            }
            const FontFace *face = match(c,cp,color);
            if (face) {
                if (!retained) b->bytes += c->bytes.n;
                return face;
            }
            if (!retained) {
                for (unsigned j = 0; j < c->nfaces; j++) free(c->faces[j].checked);
                free(c->faces);
                c->faces = NULL;
                c->nfaces = 0;
                buf_free(&c->bytes);
            }
        }
    }
    return NULL;
}

static unsigned key_for(u32 cp)
{
    return (cp*UINT32_C(2654435761)>>(32-10))*FONT_WAYS;
}

static Choice *choice_for(FontFallback *b, u32 cp)
{
    Choice *set = &b->choice[key_for(cp)];
    Choice *vacant = NULL;
    for (unsigned i = 0; i < FONT_WAYS; i++) {
        if (set[i].cp == cp) return &set[i];
        if (!set[i].cp) vacant = &set[i];
    }
    if (vacant) return vacant;
    for (unsigned i = 0; i < FONT_WAYS; i++) {
        Choice *c = &set[(cp+i)%FONT_WAYS];
        if (!c->pending) return c;
    }
    return NULL;
}

static void *run(void *arg)
{
    FontFallback *b = arg;
    discover(b);
    pthread_mutex_lock(&b->lock);
    while (!atomic_load(&b->stop)) {
        if (!b->count) {
            pthread_cond_wait(&b->available,&b->lock);
            continue;
        }
        u32 cp = b->queue[b->first];
        b->first = (b->first+1)%FONT_PENDING;
        b->count--;
        b->working = true;
        pthread_mutex_unlock(&b->lock);
        const FontFace *face = find(b,cp);
        pthread_mutex_lock(&b->lock);
        *choice_for(b,cp) = (Choice){.cp=cp,.face=face};
        b->working = false;
        pthread_mutex_unlock(&b->lock);
        if (b->host->wake && !atomic_load(&b->stop)) b->host->wake(b->host);
        pthread_mutex_lock(&b->lock);
    }
    pthread_mutex_unlock(&b->lock);
    atomic_store(&b->running,false);
    return NULL;
}

FontFallback *font_fallback_new(PipeHost *host)
{
    FontFallback *b = NEW(FontFallback);
    b->host = host;
    atomic_init(&b->stop,false);
    atomic_init(&b->running,false);
    if (pthread_mutex_init(&b->lock,NULL) != 0) {
        free(b);
        return NULL;
    }
    cond_init(&b->available);
    if (host->cache_dir && host->cache_dir[0]) {
        Arena a = {0};
        b->cache = xstrdup(arena_fmt(&a,"%s/font-coverage",host->cache_dir));
        arena_free(&a);
    }
    return b;
}

const FontFace *font_fallback_get(FontFallback *b, u32 cp)
{
    if (!b || !cp || cp > 0x10ffff || atomic_load(&b->stop)) return NULL;
    if (!b->thread.on) {
        atomic_store(&b->running,true);
        if (!thread_start(&b->thread,"gfx-fonts",run,b)) {
            atomic_store(&b->running,false);
            atomic_store(&b->stop,true);
            return NULL;
        }
    }
    pthread_mutex_lock(&b->lock);
    Choice *c = choice_for(b,cp);
    if (c && c->cp == cp) {
        const FontFace *face = c->face;
        pthread_mutex_unlock(&b->lock);
        return face;
    }
    if (c && b->count < FONT_PENDING) {
        b->queue[(b->first+b->count)%FONT_PENDING] = cp;
        b->count++;
        *c = (Choice){.cp=cp,.pending=true};
        pthread_cond_signal(&b->available);
    }
    pthread_mutex_unlock(&b->lock);
    return NULL;
}

bool font_fallback_busy(FontFallback *b)
{
    if (!b || !b->thread.on || atomic_load(&b->stop)) return false;
    pthread_mutex_lock(&b->lock);
    bool busy = b->count || b->working;
    pthread_mutex_unlock(&b->lock);
    return busy;
}

void font_fallback_shutdown(FontFallback *b)
{
    if (!b) return;
    pthread_mutex_lock(&b->lock);
    atomic_store(&b->stop,true);
    pthread_cond_signal(&b->available);
    pthread_mutex_unlock(&b->lock);
}

bool font_fallback_stopped(const FontFallback *b)
{
    return !b || !atomic_load(&b->running);
}

void font_fallback_free(FontFallback *b)
{
    if (!b) return;
    font_fallback_shutdown(b);
    thread_join(&b->thread);
    for (unsigned i = 0; i < b->fonts; i++) {
        Candidate *c = b->catalog[i];
        for (unsigned j = 0; j < c->nfaces; j++) free(c->faces[j].checked);
        free(c->faces);
        buf_free(&c->bytes);
        free(c->path);
        free(c);
    }
    free(b->catalog);
    free(b->cache);
    pthread_mutex_destroy(&b->lock);
    pthread_cond_destroy(&b->available);
    free(b);
}
