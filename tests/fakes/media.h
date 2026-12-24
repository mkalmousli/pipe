// Help for the player tests: clips made with the system's ffmpeg, an HTTP server that can misbehave, and a
// picture code. Every picture carries its number: the left half counts 0-19, the right half the twenties.
#ifndef TEST_MEDIA_H
#define TEST_MEDIA_H
#include "../../core/media/player.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
enum { FPS = 25, CODE_STEP = 10, CODE_BASE = 30 };

typedef struct Site {
    int fd, port;
    Buf file[2];                     // /0 and /1
    // "/0?old": refuses everything from this byte on, also in the middle of an answer. -1: works.
    _Atomic i64 old_until;
    atomic_bool strict;              // refuse requests that only end behind that byte, too
    atomic_int refused, requests, delay_us;   // delay per 16 KB
    atomic_int open;
    atomic_bool stop;
    Thread thread;
} Site;
typedef struct Visit { Site *site; int fd; } Visit;

static inline bool send_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
        if (k <= 0) return false;
        p += k, n -= (size_t)k;
    }
    return true;
}

static inline void *serve_visit(void *arg)
{
    Visit v = *(Visit *)arg;
    Site *s = v.site;
    free(arg);
    char rq[4096];
    size_t n = 0;
    ssize_t k;
    while (n < sizeof rq - 1 && (k = recv(v.fd, rq + n, sizeof rq - 1 - n, 0)) > 0) {
        n += (size_t)k;
        rq[n] = 0;
        if (strstr(rq, "\r\n\r\n")) break;
    }
    rq[n] = 0;
    atomic_fetch_add(&s->requests, 1);
    const Buf *f = &s->file[strncmp(rq, "GET /1", 6) == 0];
    bool old = strstr(rq, "?old ") != NULL;
    i64 until = old ? atomic_load(&s->old_until) : -1, from = 0, to = (i64)f->n - 1;
    const char *range = strstr(rq, "bytes=");
    if (range) {
        char *end;
        from = strtoll(range + 6, &end, 10);
        if (*end == '-' && end[1] >= '0' && end[1] <= '9') to = MIN(to, strtoll(end + 1, NULL, 10));
    }
    char head[256];
    if (until >= 0 && (from >= until || (atomic_load(&s->strict) && to >= until))) {
        atomic_fetch_add(&s->refused, 1);
        snprintf(head, sizeof head, "HTTP/1.1 403 Forbidden\r\nContent-Length: 4\r\nConnection: close\r\n\r\ngone");
        send_all(v.fd, head, strlen(head));
    } else if (from > to) {
        snprintf(head, sizeof head, "HTTP/1.1 416 No\r\nContent-Range: bytes */%zu\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", f->n);
        send_all(v.fd, head, strlen(head));
    } else {
        snprintf(head, sizeof head, "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes %lld-%lld/%zu\r\nContent-Length: %lld\r\n"
                 "Connection: close\r\n\r\n", (long long)from, (long long)to, f->n, (long long)(to - from + 1));
        if (send_all(v.fd, head, strlen(head)))
            for (i64 at = from; at <= to && !atomic_load(&s->stop);) {
                until = old ? atomic_load(&s->old_until) : -1;
                if (until >= 0 && at >= until) break;      // cut off in the middle
                i64 part = MIN(to + 1 - at, 16384);
                if (until >= 0) part = MIN(part, until - at);
                if (!send_all(v.fd, f->p + at, (size_t)part)) break;
                at += part;
                if (atomic_load(&s->delay_us)) usleep((useconds_t)atomic_load(&s->delay_us));
            }
    }
    shutdown(v.fd, SHUT_WR);
    close(v.fd);
    atomic_fetch_sub(&s->open, 1);
    return NULL;
}

static inline void *serve(void *arg)
{
    Site *s = arg;
    pthread_attr_t detached;
    pthread_attr_init(&detached);
    pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
    for (int fd; (fd = accept(s->fd, NULL, NULL)) >= 0;) {
        struct timeval limit = {5, 0};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
        Visit *v = NEW(Visit);
        *v = (Visit){s, fd};
        pthread_t t;
        atomic_fetch_add(&s->open, 1);
        CHECK(!pthread_create(&t, &detached, serve_visit, v));
    }
    pthread_attr_destroy(&detached);
    return NULL;
}

static inline void site_start(Site *s)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof a;
    atomic_store(&s->old_until, -1);
    s->fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(s->fd >= 0 && !bind(s->fd, (struct sockaddr *)&a, sizeof a) && !listen(s->fd, 64));
    CHECK(!getsockname(s->fd, (struct sockaddr *)&a, &len));
    s->port = ntohs(a.sin_port);
    CHECK(thread_start(&s->thread, "site", serve, s));
}

static inline void site_stop(Site *s)
{
    atomic_store(&s->stop, true);
    shutdown(s->fd, SHUT_RDWR);
    thread_join(&s->thread);
    close(s->fd);
    while (atomic_load(&s->open)) usleep(1000);
    buf_free(&s->file[0]);
    buf_free(&s->file[1]);
}

// file[0]: H.264 with numbered pictures and B-frames, a keyframe every 2 s. file[1]: AAC, a short beep at every full second.
static inline void make_clips(Site *s, int seconds)
{
    char cmd[1200];
    snprintf(cmd, sizeof cmd, "ffmpeg -v error -y -f lavfi -i \"nullsrc=s=160x90:r=%d:d=%d,format=yuv420p,"
        "geq=lum='%d+%d*if(lt(X,80),mod(N,20),floor(N/20))':cb=128:cr=128\" -c:v libx264 -preset fast -crf 12 "
        "-x264-params keyint=50:min-keyint=50:scenecut=0:bframes=3 -movflags +frag_keyframe+delay_moov+default_base_moof "
        "v.mp4 && ffmpeg -v error -y -f lavfi -i \"aevalsrc='if(lt(mod(t,1),0.1),0.8*sin(2*PI*1000*t),0)':s=48000:d=%d\" "
        "-c:a aac -b:a 128k -movflags +frag_keyframe+delay_moov+default_base_moof -frag_duration 2000000 a.mp4",
        FPS, seconds, CODE_BASE, CODE_STEP, seconds);
    CHECK(system(cmd) == 0);
    CHECK(file_read("v.mp4", 1 << 28, &s->file[0]) && file_read("a.mp4", 1 << 28, &s->file[1]));
}

static inline int picture_number(int left, int right)
{
    int lo = (left - CODE_BASE + CODE_STEP / 2) / CODE_STEP, hi = (right - CODE_BASE + CODE_STEP / 2) / CODE_STEP;
    return lo < 0 || hi < 0 || lo > 19 || hi > 19 ? -1 : hi * 20 + lo;
}

typedef struct Links { char url[2][64]; PipeStream s[2]; } Links;
static inline void links_make(Links *l, const Site *site, const char *query)
{
    for (int i = 0; i < 2; i++) {
        snprintf(l->url[i], sizeof l->url[i], "http://127.0.0.1:%d/%d%s", site->port, i, query);
        l->s[i] = (PipeStream){.size = sizeof(PipeStream), .id = i ? "a" : "v", .url = l->url[i], .headers = "",
                               .vcodec = i ? "" : "avc1", .acodec = i ? "mp4a.40.2" : "", .height = i ? 0 : 90,
                               .fps = i ? 0 : FPS, .bitrate = 200000, .bytes = (i64)site->file[i].n};
    }
}
static inline void host_wake(PipeHost *h) { (void)h; }
#endif
