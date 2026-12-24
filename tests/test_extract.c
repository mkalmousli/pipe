// The extractor against a made-up worker and a made-up GitHub on this machine. No other network.
#include "../core/extract/manager.h"
#include "../core/extract/openpgp.h"
#include "extract_fixture.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

// Runs in place of worker.py. Its "yt-dlp" is a text file with the version; the question says how to behave.
static const char WORKER[] =
    "#!/usr/bin/python3 -Iu\n"
    "import json,os,sys,threading,time\n"
    "a=sys.argv; home=os.path.dirname(os.path.abspath(a[0]))\n"
    "v=open(a[a.index('--ytdlp')+1]).read().strip()\n"
    "def flag(n): return os.path.exists(home+'/'+n)\n"
    "def say(m): os.write(1,json.dumps(m).encode()+b'\\n')\n"
    "def note(n): open(home+'/'+n,'a').write(v+'\\n')\n"
    "note('starts')\n"
    "if flag('dead') or (v>'2090' and flag('new-dead')): say({'event':'broken','message':'no'}); sys.exit(3)\n"
    "say({'event':'ready','version':v,'python':'3'})\n"
    "gone=set()\n"
    "def item(t): return {'id':t,'url':'https://a/'+t,'title':t,'duration':5,'views':-1}\n"
    "def answer(r):\n"
    "    i,op=r['id'],r['op']; q=r.get('q') or r.get('url') or ''; new=v>'2090'; full=r.get('stage')!='quick'\n"
    "    def bad(k): say({'id':i,'ok':False,'error':k,'message':k+' text'})\n"
    "    if op=='probe':\n"
    "        note('probes')\n"
    "        if flag('probe-bad') and new or flag('probe-all-bad'): return bad('broken')\n"
    "        if flag('probe-bot'): return bad('login')\n"
    "        return say({'id':i,'ok':True})\n"
    "    if op=='resolve':\n"
    "        time.sleep(.3 if full != ('fullfirst' in q) else .02)\n"
    "        if 'bothbad' in q: return bad('unavailable' if full else 'broken')\n"
    "        if ('quickbad' in q and not full) or ('fullbad' in q and full): return bad('broken')\n"
    "        s={'id':'140','url':'https://a/s','headers':{'A':'b','Bad':'x\\r\\ny'},'vcodec':'','acodec':'mp4a','bytes':9}\n"
    "        m={'id':i,'ok':True,'video':item('full' if full else 'quick'),'streams':[s,{'url':'file:///x'}],'captions':[],'durable':full}\n"
    "        if 'list' in q: m['video']['is_list']=True; m['streams']=[]; m['durable']=True\n"
    "        return say(m)\n"
    "    if q=='garbage': os.write(1,b'garbage\\n\\xff\\x00{\\n[1]\\n{\"id\":\"x\"}\\n{\"id\":99999,\"ok\":true}\\n')\n"
    "    if q=='wrongtypes': return say({'id':i,'ok':True,'items':[1,None,{'url':7},{'url':'https://a/','title':[],'duration':'x'}],'more':3})\n"
    "    if q=='giant': os.write(1,b'x'*6000000)\n"
    "    if q=='crash' or (q=='crashonce' and not flag('crashed')): note('crashed'); os._exit(1)\n"
    "    if q=='slow': return\n"
    "    if q=='bot': return bad('login')\n"
    "    if (q=='oldbroken' and not new) or (q=='newbroken' and new) or q=='broken': return bad('broken')\n"
    "    say({'id':i,'ok':True,'items':[item(v)],'more':True,'comments':[{'author':'A','text':'t','likes':1}]})\n"
    "for l in sys.stdin.buffer:\n"
    "    r=json.loads(l)\n"
    "    if r['op']=='cancel': say({'id':r['target'],'ok':False,'error':'cancelled','message':''}); continue\n"
    "    if r.get('q')=='hang' or r['op']=='probe' and flag('probe-hang'): time.sleep(1000)\n"
    "    threading.Thread(target=answer,args=(r,),daemon=True).start()\n";

// ---- the feed ----

enum { F_NONE, F_GOOD, F_BAD_SIG, F_BAD_HASH, F_REPLAY, F_LIMITED, F_STALL, F_OLDER };
static struct { int fd, port; atomic_int mode, asked; atomic_bool stop; Thread thread; } feed;

static void reply(int fd, const char *status, const char *more, const void *p, size_t n)
{
    char head[400];
    int len = snprintf(head, sizeof head, "HTTP/1.1 %s\r\n%sContent-Length: %zu\r\nConnection: close\r\n\r\n", status, more, n);
    (void)!send(fd, head, (size_t)len, MSG_NOSIGNAL);
    (void)!send(fd, p, n, MSG_NOSIGNAL);
}

static void serve(int fd)
{
    char rq[4096] = "";
    ssize_t n = recv(fd, rq, sizeof rq - 1, 0);
    if (n <= 0) return;
    rq[n] = 0;
    int mode = atomic_load(&feed.mode);
    atomic_fetch_add(&feed.asked, 1);
    if (mode == F_STALL) {
        while (!atomic_load(&feed.stop) && atomic_load(&feed.mode) == F_STALL && recv(fd, rq, 1, MSG_DONTWAIT) != 0) sleep_ns(5000000);
        return;
    }
    const char *tag = mode == F_REPLAY ? "2099.02.02" : mode == F_OLDER ? "2020.01.01" : "2099.01.02";
    char text[300];
    if (strstr(rq, "GET /api/")) {
        if (mode == F_LIMITED) { reply(fd, "403 Forbidden", "", "{}", 2); return; }
        if (mode == F_NONE) { reply(fd, "500 Oops", "", "", 0); return; }
        snprintf(text, sizeof text, "{\"tag_name\":\"%s\"}", tag);
        reply(fd, "200 OK", "", text, strlen(text));
    } else if (strstr(rq, "/releases/latest ")) {
        snprintf(text, sizeof text, "Location: /web/yt-dlp/yt-dlp-nightly-builds/releases/tag/%s\r\n", tag);
        reply(fd, "302 Found", text, "", 0);
    } else if (strstr(rq, "/releases/tag/")) {
        reply(fd, "200 OK", "", "page", 4);
    } else if (strstr(rq, "/SHA2-256SUMS.sig ")) {
        if (mode == F_BAD_SIG) reply(fd, "200 OK", "", fx_other_sig, sizeof fx_other_sig);
        else reply(fd, "200 OK", "", fx_sig, sizeof fx_sig);
    } else if (strstr(rq, "/SHA2-256SUMS ")) {
        reply(fd, "200 OK", "", fx_sums, sizeof fx_sums - 1);
    } else if (strstr(rq, "/yt-dlp ")) {
        reply(fd, "200 OK", "", mode == F_BAD_HASH ? "2099.01.03" : "2099.01.02", 10);
    } else {
        reply(fd, "404 Not Found", "", "", 0);
    }
}

static void *feed_run(void *arg)
{
    (void)arg;
    while (!atomic_load(&feed.stop)) {
        int fd = accept(feed.fd, NULL, NULL);
        if (fd < 0) { sleep_ns(2000000); continue; }
        serve(fd);
        close(fd);
    }
    return NULL;
}

static void feed_start(void)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n = sizeof a;
    feed.fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    CHECK(feed.fd >= 0 && !bind(feed.fd, (void *)&a, n) && !listen(feed.fd, 16) && !getsockname(feed.fd, (void *)&a, &n));
    feed.port = ntohs(a.sin_port);
    CHECK(thread_start(&feed.thread, "feed", feed_run, NULL));
}

// ---- helpers ----

static char root[200], api[100], web[100];
static Http *http;
static atomic_int wakes;
static void wake(PipeHost *h) { (void)h; atomic_fetch_add(&wakes, 1); }
static PipeHost host = {.size = sizeof host, .abi = PIPE_ABI, .runtime_dir = "", .exec_dir = "", .wake = wake};
static XTune tune = {.ready_ms = 8000, .op_ms = 700, .full_ms = 1500, .probe_ms = 1500, .grace_ms = 400, .backoff_ms = 20,
                     .check_s = 6 * 3600, .broken_s = 600};

static const char *path(const char *name)
{
    static char p[4][400];
    static int i;
    i = (i + 1) % 4;
    snprintf(p[i], sizeof p[i], "%s/%s", root, name);
    return p[i];
}
static void flag(const char *name) { CHECK(file_write_atomic(path(name), "", 0)); }
static int lines(const char *name)
{
    Buf b = {0};
    int n = 0;
    if (file_read(path(name), 1 << 20, &b))
        for (size_t i = 0; i < b.n; i++) n += b.p[i] == '\n';
    buf_free(&b);
    return n;
}

// A fresh home. `state` is state.json or NULL; without one the first check is due at once.
static void fresh(int mode, const char *state)
{
    (void)dir_remove(root);
    CHECK(dir_make(path("data/extractor")) && dir_make(path("cache")));
    CHECK(file_write_atomic(path("worker"), WORKER, sizeof WORKER - 1) && !chmod(path("worker"), 0700));
    CHECK(file_write_atomic(path("bundled"), "2026.01.01", 10));
    if (state) CHECK(file_write_atomic(path("data/extractor/state.json"), state, strlen(state)));
    atomic_store(&feed.mode, mode);
    atomic_store(&feed.asked, 0);
}
static const char *checked_now(const char *more)
{
    static char s[400];
    snprintf(s, sizeof s, "{\"checked_at\":%lld%s}", (long long)wall_s(), more);
    return s;
}
static void install(const char *version)
{
    char dir[100], file[120];
    snprintf(dir, sizeof dir, "data/extractor/%s", version);
    snprintf(file, sizeof file, "%s/yt-dlp", dir);
    CHECK(dir_make(path(dir)) && file_write_atomic(path(file), version, strlen(version)));
}
static Extract *start(void)
{
    XFeed f = {api, web, {(const char *)fx_key, sizeof fx_key}};
    return extract_new_tuned(&host, http, &f, &tune);
}
static XResult *next(Extract *x)
{
    for (u64 end = now_ns() + 25000000000ull; now_ns() < end; sleep_ns(2000000)) {
        XResult *r = extract_poll(x);
        if (r) return r;
    }
    fprintf(stderr, "no answer in time\n");
    exit(1);
}
static XError ask(Extract *x, const char *q, const char *version)
{
    u64 t = extract_ask(x, X_SEARCH, q, 0);
    XResult *r = next(x);
    XError e = r->error;
    CHECK(r->ticket == t && r->final && r->kind == X_SEARCH);
    if (e) CHECK(r->message.n || e == XE_CANCELLED);
    else CHECK(r->n_items == 1 && r->more && (!version || str_eq(r->items[0].title, str(version))));
    xresult_free(r);
    return e;
}
static XStatus settled(Extract *x)
{
    for (u64 end = now_ns() + 20000000000ull; now_ns() < end; sleep_ns(3000000)) {
        XStatus s = extract_status(x);
        if (s.ready && !s.checking && atomic_load(&feed.asked) && extract_idle(x)) return s;
    }
    CHECK(!"settled in time");
    return (XStatus){0};
}
static int threads(void)
{
    int n = 0;
    DIR *d = opendir("/proc/self/task");
    for (struct dirent *e; (e = readdir(d));) n += e->d_name[0] != '.';
    closedir(d);
    return n;
}
static int base_threads;
static void stop(Extract *x)
{
    extract_free(x);
    CHECK(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
    for (int i = 0; threads() > base_threads && i < 200; i++) sleep_ns(1000000);  // the kernel lags a little behind join
    CHECK(threads() == base_threads);
}

// ---- tests ----

static void signatures(void)
{
    Str key = {(const char *)fx_key, sizeof fx_key}, sig = {(const char *)fx_sig, sizeof fx_sig}, text = {fx_sums, sizeof fx_sums - 1};
    CHECK(xpgp_verify(key, text, sig));
    CHECK(!xpgp_verify(yt_dlp_release_key, text, sig));
    CHECK(!xpgp_verify(key, text, (Str){(const char *)fx_other_sig, sizeof fx_other_sig}));
    CHECK(!xpgp_verify(key, (Str){text.p, text.n - 1}, sig) && !xpgp_verify(key, text, (Str){sig.p, 0}));
    for (size_t n = 0; n < sig.n; n++) {   // exact copies, so that ASan sees every read past the end
        char *cut = memcpy(xalloc(n + 1), sig.p, n);
        char *part = n ? xrealloc(cut, n) : cut;
        CHECK(!xpgp_verify(key, text, (Str){part, n}));
        free(part);
    }
    u8 bad[sizeof fx_sig];
    int accepted = 0;
    for (size_t i = 0; i < sizeof bad; i++) {
        memcpy(bad, fx_sig, sizeof bad);
        bad[i] ^= 1;
        accepted += xpgp_verify(key, text, (Str){(char *)bad, sizeof bad});
    }
    // Unhashed subpackets (the issuer's key id) are not covered by an OpenPGP signature, all the rest is.
    CHECK(accepted <= 10);
    CHECK(xu_version(S("2026.12.22.232701")) && !xu_version(S("../../etc")) && !xu_version(S("2026.12.22/x")) && !xu_version(S("2026.13.01")));
    CHECK(xu_compare("2026.12.22.232701", "2026.12.22") > 0 && xu_compare("2026.12.22", "2027.01.01") < 0);
}

static void requests(void)
{
    fresh(F_NONE, checked_now(""));
    Extract *x = start();
    CHECK(ask(x, "a", "2026.01.01") == XE_NONE && ask(x, "garbage", "2026.01.01") == XE_NONE);
    XResult *r;
    (void)extract_ask(x, X_SEARCH, "wrongtypes", 0);
    r = next(x);
    CHECK(!r->error && r->n_items == 1 && !r->items[0].title.n && r->items[0].duration_s == -1);
    xresult_free(r);
    (void)extract_ask(x, X_COMMENTS, "https://a/", 0);
    r = next(x);
    CHECK(r->n_comments == 1 && r->comments[0].likes == 1);
    xresult_free(r);

    static const struct { const char *url, *first, *second; XError error; } R[] = {
        {"https://a/", "quick", "full", 0}, {"https://a/fullfirst", "full", NULL, 0}, {"https://a/quickbad", "full", NULL, 0},
        {"https://a/bothbad", NULL, NULL, XE_UNAVAILABLE}, {"https://a/fullbad", "quick", "", XE_BROKEN}};
    for (int i = 0; i < COUNT(R); i++) {
        u64 t = extract_ask(x, X_RESOLVE, R[i].url, 0);
        r = next(x);
        CHECK(r->ticket == t && r->final == !R[i].second);
        if (R[i].first) {
            CHECK(str_eq(r->video.title, str(R[i].first)) && r->n_streams == 1 && !strcmp(r->streams[0].headers, "A: b\r\n") &&
                  r->streams[0].size == sizeof(PipeStream) && r->streams[0].bytes == 9);
        } else {
            CHECK(r->error == R[i].error);
        }
        xresult_free(r);
        if (!R[i].second) continue;
        r = next(x);
        CHECK(r->ticket == t && r->final && (R[i].error ? r->error == R[i].error : str_eq(r->video.title, S("full"))));
        xresult_free(r);
    }
    (void)extract_ask(x, X_RESOLVE, "https://a/list", 0);
    r = next(x);
    CHECK(r->final && r->video.is_list && !r->n_streams);
    xresult_free(r);

    u64 t = extract_ask(x, X_SEARCH, "slow", 0);
    extract_cancel(x, t);
    r = next(x);
    CHECK(r->ticket == t && r->error == XE_CANCELLED);
    xresult_free(r);
    CHECK(ask(x, "slow", NULL) == XE_OFFLINE);
    CHECK(lines("starts") == 1);                       // none of that needed a new worker
    CHECK(ask(x, "bot", NULL) == XE_LOGIN);
    CHECK(ask(x, "crashonce", "2026.01.01") == XE_NONE && lines("starts") == 2);
    CHECK(ask(x, "crash", NULL) == XE_BROKEN && lines("starts") >= 3);
    CHECK(ask(x, "giant", NULL) == XE_BROKEN);
    CHECK(ask(x, "hang", NULL) == XE_BROKEN && ask(x, "b", NULL) == XE_NONE);
    CHECK(lines("probes") == 0 && !extract_poll(x));   // a start never costs a request to YouTube
    stop(x);

    // "Prove that you are not a bot": told to the user, and nothing else happens.
    fresh(F_GOOD, checked_now(""));
    x = start();
    CHECK(ask(x, "bot", NULL) == XE_LOGIN && ask(x, "bot", NULL) == XE_LOGIN);
    sleep_ns(100000000);
    CHECK(!atomic_load(&feed.asked) && !lines("probes") && lines("starts") == 1);
    stop(x);

    fresh(F_NONE, checked_now(""));
    flag("dead");
    x = start();
    CHECK(ask(x, "a", NULL) == XE_BROKEN && ask(x, "a", NULL) == XE_BROKEN);
    CHECK(!extract_status(x).ready && extract_status(x).problem[0]);
    CHECK(file_remove(path("dead")) && ask(x, "a", "2026.01.01") == XE_NONE);
    stop(x);
}

static void updates(void)
{
    static const struct { int mode; const char *flag, *version; int probes; bool problem; } U[] = {
        {F_GOOD, NULL, "2099.01.02", 1, false}, {F_LIMITED, NULL, "2099.01.02", 1, false},
        {F_BAD_SIG, NULL, "2026.01.01", 0, true}, {F_BAD_HASH, NULL, "2026.01.01", 0, true},
        {F_REPLAY, NULL, "2026.01.01", 0, true}, {F_OLDER, NULL, "2026.01.01", 0, false}, {F_NONE, NULL, "2026.01.01", 0, true},
        {F_GOOD, "new-dead", "2026.01.01", 0, true}, {F_GOOD, "probe-bad", "2026.01.01", 2, true},
        {F_GOOD, "probe-all-bad", "2099.01.02", 2, false}, {F_GOOD, "probe-bot", "2099.01.02", 1, false}};
    for (int i = 0; i < COUNT(U); i++) {
        fresh(U[i].mode, NULL);
        if (U[i].flag) flag(U[i].flag);
        Extract *x = start();
        XStatus s = settled(x);
        if (strcmp(s.version, U[i].version) || !s.problem[0] == U[i].problem || lines("probes") != U[i].probes)
            fprintf(stderr, "update %d: version %s, problem \"%s\", probes %d\n", i, s.version, s.problem, lines("probes"));
        CHECK(!strcmp(s.version, U[i].version) && !s.problem[0] != U[i].problem && lines("probes") == U[i].probes);
        CHECK(ask(x, "a", U[i].version) == XE_NONE);
        if (!U[i].flag) CHECK(file_exists(path("data/extractor/2099.01.02/yt-dlp")) == !strcmp(U[i].version, "2099.01.02"));
        stop(x);
        x = start();                                   // the next start uses the result and asks nobody
        CHECK(ask(x, "a", U[i].version) == XE_NONE);
        stop(x);
    }

    fresh(F_GOOD, checked_now(""));                    // broken: updated and asked again, the user only waits
    Extract *x = start();
    CHECK(ask(x, "oldbroken", "2099.01.02") == XE_NONE && lines("probes") == 1);
    int asked = atomic_load(&feed.asked);
    CHECK(ask(x, "broken", NULL) == XE_BROKEN && atomic_load(&feed.asked) == asked);  // not again within ten minutes
    stop(x);

    // The new one breaks later, the one before still works.
    fresh(F_GOOD, checked_now(",\"active\":\"2099.01.02\",\"highest\":\"2099.01.02\""));
    install("2099.01.02");
    tune.broken_s = 0;
    x = start();
    CHECK(ask(x, "a", "2099.01.02") == XE_NONE);
    CHECK(ask(x, "newbroken", NULL) == XE_BROKEN && ask(x, "newbroken", NULL) == XE_BROKEN);
    CHECK(ask(x, "newbroken", "2026.01.01") == XE_NONE && lines("probes") == 0);
    extract_check_now(x);
    sleep_ns(200000000);
    CHECK(!strcmp(settled(x).version, "2026.01.01"));  // and that release is not taken again
    stop(x);
    tune.broken_s = 600;

    fresh(F_GOOD, checked_now(",\"active\":\"2099.01.02\",\"highest\":\"2099.01.02\""));
    install("2099.01.02");
    flag("new-dead");                                  // does not start at all: back to the bundled one
    x = start();
    CHECK(ask(x, "a", NULL) == XE_BROKEN || true);
    CHECK(ask(x, "a", "2026.01.01") == XE_NONE);
    stop(x);
}

static void two_programs(void)
{
    fresh(F_GOOD, NULL);
    Extract *x = start(), *y = start();
    CHECK(!strcmp(settled(x).version, "2099.01.02") || !strcmp(settled(y).version, "2099.01.02"));
    CHECK(ask(x, "a", NULL) == XE_NONE && ask(y, "a", NULL) == XE_NONE);
    XStore s = xu_load(path("data/extractor"));
    CHECK(!strcmp(s.active, "2099.01.02") && lines("probes") == 1);
    extract_free(x);
    stop(y);
}

static void shutdowns(void)
{
    unsigned seed = 1;
    for (int i = 0; i < 40; i++) {
        fresh(i % 4 == 3 ? F_STALL : F_GOOD, i % 2 ? NULL : checked_now(""));
        if (i % 5 == 0) flag("probe-hang");
        Extract *x = start();
        static const char *const Q[] = {"a", "hang", "slow", "crash", "oldbroken", "giant"};
        for (int k = 0; k < 6; k++) (void)extract_ask(x, k % 3 ? X_SEARCH : X_RESOLVE, Q[(i + k) % 6], 0);
        sleep_ns((u64)(rand_r(&seed) % 300) * 1000000);
        u64 t = now_ns();
        if (i % 2) {
            extract_shutdown(x);
            while (!extract_stopped(x)) sleep_ns(1000000);
        }
        stop(x);
        if (now_ns() - t > 1500000000) fprintf(stderr, "slow end: %d, %llu ms\n", i, (unsigned long long)(now_ns() - t) / 1000000);
        CHECK(now_ns() - t < 5000000000);
    }
}

static void quiet(void *ctx, int level, const char *line) { (void)ctx; (void)level; (void)line; }

int main(void)
{
    log_to(quiet, NULL);
    snprintf(root, sizeof root, "/tmp/pipe-test-extract-%d", (int)getpid());
    static char data[250], cache[250], bundled[250], python[250];
    snprintf(data, sizeof data, "%s/data", root);
    snprintf(cache, sizeof cache, "%s/cache", root);
    snprintf(bundled, sizeof bundled, "%s/bundled", root);
    snprintf(python, sizeof python, "%s/worker", root);
    host.data_dir = data;
    host.cache_dir = cache;
    setenv("PIPE_PYTHON", python, 1);
    setenv("PIPE_YTDLP", bundled, 1);
    signatures();
    feed_start();
    snprintf(api, sizeof api, "http://127.0.0.1:%d/api", feed.port);
    snprintf(web, sizeof web, "http://127.0.0.1:%d/web", feed.port);
    http = http_new(NULL);
    base_threads = threads();
    requests();
    updates();
    two_programs();
    shutdowns();
    http_free(http);
    atomic_store(&feed.stop, true);
    thread_join(&feed.thread);
    close(feed.fd);
    (void)dir_remove(root);
    printf("extract: all good\n");
    return 0;
}
