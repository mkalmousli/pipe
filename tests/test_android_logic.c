// The parts of the Android host that run anywhere: keys, text, events, unpacking the runtime.
// Link with host/host_android_logic.c, host/host_android_unpack.c, core/base and -lz -ldl.
#include "../host/host_android_logic.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

static int checks;
#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static void keys(void)
{
    CHECK(droid_key(23, 0) == PIPE_KEY_ENTER && droid_key(96, 0) == PIPE_KEY_ENTER && droid_key(66, 0) == PIPE_KEY_ENTER);
    CHECK(droid_key(19, 0) == PIPE_KEY_UP && droid_key(20, 0) == PIPE_KEY_DOWN);
    CHECK(droid_key(21, 0) == PIPE_KEY_LEFT && droid_key(22, 0) == PIPE_KEY_RIGHT);
    CHECK(droid_key(4, 0) == PIPE_KEY_BACK && droid_key(97, 0) == PIPE_KEY_BACK);
    CHECK(droid_key(85, 0) == PIPE_KEY_PLAY_PAUSE && droid_key(126, 0) == PIPE_KEY_PLAY && droid_key(127, 0) == PIPE_KEY_PAUSE);
    CHECK(droid_key(87, 0) == PIPE_KEY_NEXT && droid_key(88, 0) == PIPE_KEY_PREV);
    CHECK(droid_key(89, 0) == PIPE_KEY_REWIND && droid_key(90, 0) == PIPE_KEY_FORWARD && droid_key(86, 0) == PIPE_KEY_STOP);
    CHECK(droid_key(67, 0) == PIPE_KEY_BACKSPACE && droid_key(112, 0) == PIPE_KEY_DELETE && droid_key(62, ' ') == PIPE_KEY_SPACE);
    CHECK(droid_key(29, 'a') == 'a' && droid_key(29, 'A') == 'a' && droid_key(76, '/') == '/' && droid_key(8, '1') == '1');
    CHECK(droid_key(24, 0) == 0 && droid_key(25, 0) == 0 && droid_key(3, 0) == 0 && droid_key(26, 0) == 0);   // volume, home, power
    CHECK(droid_key(29, 0xE4) == 0 && droid_key(-1, 0) == 0);
    CHECK(droid_mods(0x1001, 0) == (PIPE_MOD_SHIFT | PIPE_MOD_CTRL) && droid_mods(0x10002, 3) == (PIPE_MOD_META | PIPE_MOD_ALT | PIPE_MOD_REPEAT));
    CHECK(droid_scale(PIPE_FORM_TV, 1.33f, 1920, 1080) == 2.0f && droid_scale(PIPE_FORM_TV, 2, 3840, 2160) == 4.0f);
    CHECK(droid_scale(PIPE_FORM_TOUCH, 2.625f, 1080, 2400) == 2.625f && droid_scale(PIPE_FORM_TOUCH, 0, 0, 0) == 2.0f);
}

static void round_trip(const char *s)
{
    size_t n;
    u16 *w = utf16_from(str(s), &n);
    Buf b = {0};
    buf_add(&b, "", 0);
    utf16_add(&b, w, n);
    CHECK(!strcmp(b.p, s));
    buf_free(&b), free(w);
}

static int diff(const char *a, const char *b, const char **tail)
{
    size_t at;
    int gone = ime_diff(str(a), str(b), &at);
    *tail = b + at;
    return gone;
}

static void text(void)
{
    round_trip(""), round_trip("abc"), round_trip("Käse 日本 😀👍🏽");
    const u16 lone[] = {'a', 0xD83D, 'b', 0xDE00, 0xD83D};
    Buf b = {0};
    utf16_add(&b, lone, 5);
    CHECK(!strcmp(b.p, "a\xEF\xBF\xBD" "b\xEF\xBF\xBD\xEF\xBF\xBD"));
    buf_free(&b);
    const char *t;
    CHECK(diff("", "h", &t) == 0 && !strcmp(t, "h"));
    CHECK(diff("hel", "hell", &t) == 0 && !strcmp(t, "l"));
    CHECK(diff("teh ", "the ", &t) == 3 && !strcmp(t, "he "));
    CHECK(diff("abc", "", &t) == 3 && !*t);
    CHECK(diff("に", "日", &t) == 1 && !strcmp(t, "日"));             // share a first byte
    CHECK(diff("a😀", "a😁", &t) == 1 && !strcmp(t, "😁"));
    CHECK(diff("é", "è", &t) == 1 && !strcmp(t, "è") && diff("x", "x", &t) == 0 && !*t);
    char out[64];
    CHECK(find_link(str("Look: https://youtu.be/x_1?t=3."), out, sizeof out) && !strcmp(out, "https://youtu.be/x_1?t=3"));
    CHECK(find_link(str("(HTTPS://a.b/c)"), out, sizeof out) && !strcmp(out, "HTTPS://a.b/c"));
    CHECK(find_link(str("http://a.b/c_(d) x"), out, sizeof out) && !strcmp(out, "http://a.b/c_(d)"));
    CHECK(!find_link(str("nothing"), out, sizeof out) && !find_link(str("https://"), out, sizeof out) && !find_link(str(""), out, sizeof out));
    CHECK(!find_link(str("intent://x#Intent;end file:///etc/passwd"), out, sizeof out) && !find_link(str("https://a.b/cdef"), out, 10));
}

static void *pusher(void *q)
{
    for (int i = 0; i < 20000; i++) {
        events_push(q, (PipeEvent){.type = PIPE_EV_KEY_DOWN, .key = i, .text = i % 7 ? NULL : "x"});
        events_push(q, (PipeEvent){.type = PIPE_EV_KEY_UP, .key = i});
    }
    return NULL;
}

static void events(void)
{
    EventQueue q;
    PipeEvent *v;
    events_init(&q);
    char temp[] = "text";
    events_push(&q, (PipeEvent){.type = PIPE_EV_TEXT, .text = temp});
    temp[0] = 'X';
    CHECK(!events_urgent(&q));
    events_push(&q, (PipeEvent){.type = PIPE_EV_POINTER_DOWN, .pointer = 1});
    for (int i = 0; i < 9; i++)
        for (int p = 0; p < 2; p++) events_push(&q, (PipeEvent){.type = PIPE_EV_POINTER_MOVE, .pointer = p, .x = (float)i});
    events_lift(&q);
    events_lift(&q);
    int n = events_take(&q, &v);
    CHECK(n == 5 && !strcmp(v[0].text, "text") && v[2].x == 8 && v[3].x == 8);
    CHECK(v[4].type == PIPE_EV_POINTER_CANCEL && v[4].pointer == 1);
    events_drop(v, n);
    CHECK(events_take(&q, &v) == 0);
    events_drop(v, 0);
    for (int i = 0; i < 5000; i++) events_push(&q, (PipeEvent){.type = PIPE_EV_KEY_DOWN});
    events_push(&q, (PipeEvent){.type = PIPE_EV_KEY_UP});    // full, but the end of something is never lost
    CHECK(events_urgent(&q));
    n = events_take(&q, &v);
    CHECK(n == 2049 && v[n - 1].type == PIPE_EV_KEY_UP && !events_urgent(&q));
    events_drop(v, n);
    Thread t = {0};
    CHECK(thread_start(&t, "push", pusher, &q));
    int ups = 0;
    while (ups < 20000) {
        n = events_take(&q, &v);
        for (int i = 0; i < n; i++) ups += v[i].type == PIPE_EV_KEY_UP;
        events_drop(v, n);
    }
    thread_join(&t);
    events_free(&q);
}

// ---- zips, made by hand so that they can be wrong in every way ----
typedef struct Zip { Buf body, table; int n; } Zip;
static void le(Buf *b, u32 v, int bytes) { for (int i = 0; i < bytes; i++) { char c = i < 4 ? (char)(v >> 8 * i) : 0; buf_add(b, &c, 1); } }
static void zip_add(Zip *z, Str name, const char *data, bool deflated, u32 mode)
{
    size_t size = strlen(data), packed = size;
    u8 out[4096];
    if (deflated) {
        z_stream s = {.next_in = (Bytef *)(uintptr_t)data, .avail_in = (uInt)size, .next_out = out, .avail_out = sizeof out};
        CHECK(deflateInit2(&s, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK && deflate(&s, Z_FINISH) == Z_STREAM_END);
        packed = s.total_out;
        deflateEnd(&s);
    }
    u32 crc = (u32)crc32(0, (const Bytef *)data, (uInt)size), at = (u32)z->body.n, how = deflated ? 8 : 0;
    le(&z->body, 0x04034b50, 4), le(&z->body, 20, 2), le(&z->body, 0, 2), le(&z->body, how, 2), le(&z->body, 0, 4);
    le(&z->body, crc, 4), le(&z->body, (u32)packed, 4), le(&z->body, (u32)size, 4), le(&z->body, (u32)name.n, 2), le(&z->body, 0, 2);
    buf_add(&z->body, name.p, name.n), buf_add(&z->body, deflated ? (const void *)out : data, packed);
    le(&z->table, 0x02014b50, 4), le(&z->table, 0x0314, 2), le(&z->table, 20, 2), le(&z->table, 0, 2), le(&z->table, how, 2);
    le(&z->table, 0, 4), le(&z->table, crc, 4), le(&z->table, (u32)packed, 4), le(&z->table, (u32)size, 4);
    le(&z->table, (u32)name.n, 2), le(&z->table, 0, 8), le(&z->table, mode << 16, 4), le(&z->table, at, 4);
    buf_add(&z->table, name.p, name.n);
    z->n++;
}
static Buf zip_end(Zip *z)
{
    u32 at = (u32)z->body.n, size = (u32)z->table.n;
    buf_add(&z->body, z->table.p, z->table.n);
    le(&z->body, 0x06054b50, 4), le(&z->body, 0, 4), le(&z->body, (u32)z->n, 2), le(&z->body, (u32)z->n, 2);
    le(&z->body, size, 4), le(&z->body, at, 4), le(&z->body, 0, 2);
    buf_free(&z->table);
    return z->body;
}

static char root[] = "/tmp/pipe-android-XXXXXX";
static atomic_bool go_on;
static bool unpack(Buf b, const char *dir, char *err)
{
    char path[256];
    snprintf(path, sizeof path, "%s/%s", root, dir);
    dir_remove(path);
    CHECK(dir_make(path));
    // An exact copy, so that the sanitizer sees every read past the end.
    u8 *copy = malloc(b.n ? b.n : 1);
    if (b.n) memcpy(copy, b.p, b.n);
    bool ok = zip_unpack(copy, b.n, path, &go_on, err, 128);
    free(copy);
    return ok;
}
static bool refused(Str name, u32 mode)
{
    Zip z = {0};
    char err[128] = "";
    zip_add(&z, name, mode >> 12 == 4 ? "" : "evil", false, mode);
    Buf b = zip_end(&z);
    bool ok = unpack(b, "bad", err);
    buf_free(&b);
    return !ok && *err;
}

static void zips(void)
{
    char err[128] = "", path[256], big[3000];
    memset(big, 'z', sizeof big - 1), big[sizeof big - 1] = 0;
    Zip z = {0};
    zip_add(&z, S("worker.py"), "print(1)\n", false, 0100644);
    zip_add(&z, S("lib/"), "", false, 040755);
    zip_add(&z, S("lib/python3.14/a..b.py"), big, true, 0);
    zip_add(&z, S("lib/empty"), "", true, 0100644);
    Buf good = zip_end(&z);
    CHECK(unpack(good, "good", err));
    snprintf(path, sizeof path, "%s/good/lib/python3.14/a..b.py", root);
    Buf got = {0};
    CHECK(file_read(path, 10000, &got) && !strcmp(got.p, big));
    snprintf(path, sizeof path, "%s/good/lib/empty", root);
    CHECK(file_size(path) == 0);
    buf_free(&got);

    CHECK(refused(S("../evil"), 0100644) && refused(S("a/../../evil"), 0100644) && refused(S("/etc/evil"), 0100644));
    CHECK(refused(S("a//b"), 0100644) && refused(S("./a"), 0100644) && refused(S(".."), 0100644) && refused(S("a/.."), 0100644));
    CHECK(refused(S("..\\evil"), 0100644) && refused(S("c:evil"), 0100644) && refused(S("a\0b"), 0100644) && refused(S(""), 0100644));
    CHECK(refused(S("/"), 040755) && refused(S("../"), 040755) && refused(S("a\nb"), 0100644) && refused(S(".ready"), 0100644));
    CHECK(refused(S("link"), 0120777) && refused(S("pipe"), 010644) && refused(S("dir"), 040755));
    snprintf(path, sizeof path, "%s/evil", root);
    CHECK(!file_exists(path));
    z = (Zip){0};
    zip_add(&z, S("same"), "1", false, 0), zip_add(&z, S("same"), "2", false, 0);
    Buf twice = zip_end(&z);
    CHECK(!unpack(twice, "bad", err));
    buf_free(&twice);
    z = (Zip){0};
    zip_add(&z, S("a"), "1", false, 0), zip_add(&z, S("a/b"), "2", false, 0);   // a file used as a folder
    twice = zip_end(&z);
    CHECK(!unpack(twice, "bad", err));
    buf_free(&twice);

    // Cut anywhere: always refused. Any byte changed: never a crash, never a file outside.
    for (size_t n = 0; n < good.n; n += n < 200 ? 1 : 3) CHECK(!unpack((Buf){good.p, n, 0}, "bad", err));
    int survived = 0;
    for (size_t i = 0; i < good.n; i++)
        for (int k = 0; k < 3; k++) {
            char old = good.p[i];
            good.p[i] = (char)(k == 0 ? 0xFF : k == 1 ? old ^ 1 : 0);
            survived += unpack(good, "bad", err);
            good.p[i] = old;
        }
    printf("changed bytes: %d of %zu variants still unpack (unused fields, times, letters of names)\n", survived, good.n * 3);

    // The whole installation.
    char files[128], ready[256];
    snprintf(files, sizeof files, "%s/files", root);
    snprintf(path, sizeof path, "%s/runtime-old/lib", files);
    CHECK(dir_make(path));
    snprintf(path, sizeof path, "%s/runtime-v2.tmp/half", files);
    CHECK(dir_make(path));
    snprintf(path, sizeof path, "%s/data", files);
    CHECK(dir_make(path));
    const u8 *p = (const u8 *)good.p;
    snprintf(ready, sizeof ready, "%s/runtime-v2/.ready", files);
    CHECK(!runtime_install(p, good.n / 2, files, "v2", &go_on, err, sizeof err) && !file_exists(ready));
    snprintf(path, sizeof path, "%s/runtime-old", files);
    CHECK(file_exists(path) || access(path, F_OK) == 0);      // the old one goes only when the new one works
    atomic_store(&go_on, true);
    CHECK(!runtime_install(p, good.n, files, "v2", &go_on, err, sizeof err) && !strcmp(err, "stopped"));
    atomic_store(&go_on, false);
    CHECK(runtime_install(p, good.n, files, "v2", &go_on, err, sizeof err) && file_exists(ready));
    CHECK(access(path, F_OK));
    snprintf(path, sizeof path, "%s/runtime-v2.tmp", files);
    CHECK(access(path, F_OK));
    snprintf(path, sizeof path, "%s/data", files);
    CHECK(!access(path, F_OK));
    CHECK(runtime_install(NULL, 0, files, "v2", &go_on, err, sizeof err));     // complete: the zip is not even read
    CHECK(runtime_install(p, good.n, files, "v3", &go_on, err, sizeof err) && !file_exists(ready));
    CHECK(!runtime_install(p, good.n, files, "../x", &go_on, err, sizeof err));
    CHECK(!stamp_ok(S("")) && !stamp_ok(S("a/b")) && !stamp_ok(S("v2.tmp")) && stamp_ok(S("0123abcd-1.2_x")));
    buf_free(&good);
}

int main(int argc, char **argv)
{
    CHECK(mkdtemp(root));
    if (argc == 2) {   // a real runtime.zip
        Buf b = {0};
        char err[128] = "";
        CHECK(file_read(argv[1], (size_t)1 << 29, &b));
        u64 t = now_ns();
        bool ok = runtime_install((const u8 *)b.p, b.n, root, "real", &go_on, err, sizeof err);
        printf("%s %s, %.0f ms\n", ok ? "unpacked" : "refused:", err, (double)(now_ns() - t) / 1e6);
        buf_free(&b), dir_remove(root);
        return !ok;
    }
    keys(), text(), events(), zips();
    CHECK(dir_remove(root));
    printf("android logic: %d checks passed\n", checks);
}
