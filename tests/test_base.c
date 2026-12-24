// Base unit tests and a deterministic, time-limited input mutation test.
#include <stdio.h>
#include "../core/base/base.h"

#include <assert.h>
#include <inttypes.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#define MS UINT64_C(1000000)

static void test_memory(void)
{
    char *p = xalloc(32);
    for (int i = 0; i < 32; ++i)
        assert(!p[i]);
    memcpy(p, "test", 5);
    p = xrealloc(p, 8192);
    assert(!strcmp(p, "test"));
    free(p);
    p = xstrdup("again");
    assert(!strcmp(p, "again") && mul_size(32, 4) == 128);
    free(p);

    Arena a = {0};
    for (size_t n = 0; n <= 8192; n = n ? n * 2 : 1) {
        char *data = arena_alloc(&a, n);
        assert((uintptr_t)data % 16 == 0);
        for (size_t i = 0; i < n; ++i)
            assert(!data[i]);
        memset(data, 0x55, n);
    }
    arena_reset(&a);
    assert(a.total && a.head);
    p = arena_alloc(&a, 8192);
    for (int i = 0; i < 8192; ++i)
        assert(!p[i]);
    assert(!strcmp(arena_fmt(&a, "%s:%d", "test", 123), "test:123"));
    assert(strlen(arena_fmt(&a, "%0400d", 3)) == 400);
    arena_free(&a);
    assert(!a.head && !a.total);
}

static void test_strings(void)
{
    assert(str_eq(str(NULL), S("")));
    assert(str_starts(S("abc\0b"), S("abc")) && str_ends(S("abc\0b"), S("\0b")));
    assert(str_find(S("aaab"), S("ab")) == 2 && str_find(S("a"), S("b")) == -1);
    assert(str_find(str(NULL), S("")) == 0);
    Str rest = str_trim(S(" \t\r\n first,second, \v"));
    assert(str_eq(str_cut(&rest, ','), S("first")));
    assert(str_eq(str_cut(&rest, ','), S("second")) && !rest.n);
    assert(str_eq(str_cut(&rest, ','), S("")));
    i64 n = 7;
    assert(!str_i64(S("9223372036854775808"), &n) && n == 7);
    assert(!str_i64(S("-9223372036854775809"), &n) && n == 7);
    assert(!str_i64(S("0\0"), &n) && !str_i64(S(" 0"), &n) && !str_i64(S("-"), &n));
    assert(str_i64(S("-9223372036854775808"), &n) && n == INT64_MIN);
    assert(str_i64(S("+9223372036854775807"), &n) && n == INT64_MAX);
    assert(str_i64(S("-0"), &n) && !n);

    char copy[8];
    const char *s = "x\xf0\x9f\x8c\x8dy";
    for (size_t cap = 2; cap <= 5; ++cap)
        assert(scopy(copy, cap, s) == 1 && !strcmp(copy, "x"));
    assert(scopy(copy, 6, s) == 5 && copy[5] == 0);
    assert(scopy(copy, sizeof(copy), s) == 6 && !strcmp(copy, s));
    assert(!scopy(NULL, 0, s));

    const char bad[] = "\xed\xa0\x80\xc0\x80\xf4\x90\x80\x80\xe1\x80";
    const char *at = bad, *end = bad + sizeof(bad) - 1;
    while (at != end) {
        const char *before = at;
        assert(utf8_next(&at, end) == 0xfffd && at == before + 1);
    }

    Buf b = {0};
    buf_add(&b, NULL, 0);
    assert(b.p && !b.p[0]);
    buf_fmt(&b, "%060d", 4);
    buf_add(&b, b.p, b.n);
    assert(b.n == 120 && !memcmp(b.p, b.p + 60, 60));
    buf_fmt(&b, "%0300d:%s", 4, b.p);
    assert(b.n == 541 && !memcmp(b.p, b.p + 421, 120));
    buf_free(&b);
    buf_str(&b, "\r\"\\");
    buf_json_str(&b, (Str){b.p, b.n});
    assert(str_eq((Str){b.p + 3, b.n - 3}, S("\"\\u000d\\\"\\\\\"")));
    buf_free(&b);
}

static void test_json(void)
{
    Arena a = {0};
    const char *old_locale = setlocale(LC_NUMERIC, NULL);
    char *saved = old_locale ? xstrdup(old_locale) : NULL;
    const char *comma = setlocale(LC_NUMERIC, "de_DE.UTF-8");
#ifdef _WIN32
    if (!comma)
        comma = setlocale(LC_NUMERIC, "German_Germany.1252");
#endif
    printf("Decimal locale test runs with %s\n", comma ? comma : "C (comma locale unavailable)");
    const J *root = json_parse(&a, S(" { \"k\": [true, null, false], \"num\": -1.5E+2,"
                                      "\"min\": -1e400, \"max\": 1e400, \"nz\": -0,"
                                      "\"s\": \"\\ud83c\\udf0d\\u0000x\", \"raw\": \"\xff\" } "));
    assert(root && root->count == 6 + 1);
    const J *arr = json_get(root, "k");
    assert(arr && arr->count == 3 && json_at(arr, 0)->b && json_at(arr, 1)->kind == J_NULL);
    assert(json_at(arr, 2)->kind == J_BOOL && !json_at(arr, 2)->b && !json_at(arr, 3));
    assert(json_num(root, "num", 0) == -150 && signbit(json_num(root, "nz", 1)));
    assert(json_int(root, "min", 0) == INT64_MIN && json_int(root, "max", 0) == INT64_MAX);
    assert(json_int(root, "k", 7) == 7 && json_bool(NULL, "k", true));
    assert(str_eq(json_str(root, "s"), S("\xf0\x9f\x8c\x8d\0x")));
    assert(str_eq(json_str(root, "raw"), S("\xff")));
    assert(root->child->str.n == 0 && !json_get(arr, "k") && !json_at(root, 0));
    if (saved) {
        assert(setlocale(LC_NUMERIC, saved));
        free(saved);
    }

    const char *invalid[] = {"", "true false", "true\v", "00", "01", "1.", ".1", "+1", "-",
        "2e", "2e+", "1,5", "NaN", "[,]", "[1,]", "{\"x\":1,}", "{\"x\" 1}", "{x:1}",
        "\"\\uD800\"", "\"\\uDC00\"", "\"\\uD800\\uD800\"", "\"\\u0\"", "\"\\z\"",
        "\"a\tb\"", "\"\\\"", "\"\\u002\\"};
    for (int i = 0; i < COUNT(invalid); ++i)
        assert(!json_parse(&a, str(invalid[i])));
    assert(!json_parse(&a, S("null\0")));
    assert(json_parse(&a, S("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\""))->str.n == 8);
    char deep[131];
    for (size_t n = 64; n <= 65; ++n) {
        memset(deep, '[', n);
        deep[n] = '0';
        memset(deep + n + 1, ']', n);
        assert((json_parse(&a, (Str){deep, 2 * n + 1}) != NULL) == (n == 64));
    }
    arena_free(&a);
}

typedef struct Listing {
    int files, dirs;
    bool stop;
} Listing;

static bool visit(void *ctx, const char *name, bool is_dir)
{
    Listing *list = ctx;
    assert(strcmp(name, ".") && strcmp(name, ".."));
    assert(str_eq(str(name), S("one")) || str_eq(str(name), S("f-\xc3\xb6")));
    if (is_dir)
        ++list->dirs;
    else
        ++list->files;
    return !list->stop;
}

static void test_files(void)
{
    char root[96];
    u64 suffix;
    assert(random_bytes(&suffix, sizeof(suffix)));
    snprintf(root, sizeof(root), "./base-test-%016" PRIx64, suffix);

    Arena a = {0};
    char *tree = arena_fmt(&a, "%s/tree", root);
    char *nested = arena_fmt(&a, "%s/one/two/three/", tree);
    char *file = arena_fmt(&a, "%s/f-\xc3\xb6", tree);
    char *next = arena_fmt(&a, "%s/next", tree);
    char *outside = arena_fmt(&a, "%s/outside", root);
    char *keep = arena_fmt(&a, "%s/keep", outside);
    assert(dir_make(nested) && dir_make(nested) && dir_make(outside));
    assert(file_write_atomic(keep, NULL, 0) && file_size(keep) == 0);
    Buf b = {0};
    assert(file_read(keep, 0, &b) && b.p && !b.n && !*b.p);
    assert(file_write_atomic(file, "abcd", 4) && file_size(file) == 4);
    assert(file_write_atomic(file, "a\0c", 3) && file_size(file) == 3);
    assert(file_write_atomic(next, "abcd", 4) && file_rename(next, file));
    assert(!file_exists(next) && file_size(next) == -1 && file_remove(next));
    assert(file_read(file, 4, &b) && str_eq((Str){b.p, b.n}, S("abcd")));
    assert(!file_read(file, 3, &b) && b.n == 4 && !strcmp(b.p, "abcd"));
    assert(!dir_make(file) && !file_remove(tree));

    Listing list = {0};
    assert(dir_list(tree, visit, &list) && list.files == 1 && list.dirs == 1);
    Listing stop = {.stop = true};
    assert(dir_list(tree, visit, &stop) && stop.files + stop.dirs == 1);
    assert(!dir_remove("/////././") && !dir_remove("short"));
    char *nested_file = arena_fmt(&a, "%s/f", nested);
    assert(file_write_atomic(nested_file, "test", 4));
#ifndef _WIN32
    char *link = arena_fmt(&a, "%s/link", tree);
    assert(symlink("../outside", link) == 0);
    char *through = arena_fmt(&a, "%s/link/keep", tree);
    assert(!dir_remove(through));
    char *top_link = arena_fmt(&a, "%s/top-link", root);
    assert(symlink("outside", top_link) == 0 && dir_remove(top_link));
#endif
    assert(dir_remove(tree) && !file_exists(tree) && file_exists(keep));
    assert(dir_remove(root) && !file_exists(root) && dir_remove(root));
    buf_free(&b);
    arena_free(&a);
}

typedef struct LogCtx {
    atomic_int hits;
    char tag;
} LogCtx;

static void record(void *arg, int level, const char *line, char tag)
{
    LogCtx *ctx = arg;
    assert(ctx->tag == tag && level == L_INFO);
    assert(str_starts(str(line), S("line ")));
    atomic_fetch_add_explicit(&ctx->hits, 1, memory_order_relaxed);
}

static void sink_a(void *arg, int level, const char *line)
{
    record(arg, level, line, 'a');
}

static void sink_b(void *arg, int level, const char *line)
{
    record(arg, level, line, 'b');
}

static void *logger(void *arg)
{
    int n = *(const int *)arg;
    for (int i = 0; i < n; ++i)
        LOGI("line %0600d", i);
    return NULL;
}

typedef struct Signal {
    pthread_mutex_t mutex;
    pthread_cond_t cv;
    bool ready;
} Signal;

static void *signaler(void *arg)
{
    Signal *sig = arg;
#if defined(__linux__) && !defined(__ANDROID__)
    char name[16];
    assert(!pthread_getname_np(pthread_self(), name, sizeof(name)));
    assert(!strcmp(name, "base-signaler"));
#endif
    assert(!pthread_mutex_lock(&sig->mutex));
    sig->ready = true;
    assert(!pthread_cond_signal(&sig->cv));
    assert(!pthread_mutex_unlock(&sig->mutex));
    return NULL;
}

static void test_threads(void)
{
    Signal sig = {.mutex = PTHREAD_MUTEX_INITIALIZER};
    cond_init(&sig.cv);
    Thread thread = {0};
    thread_join(&thread);
    assert(!pthread_mutex_lock(&sig.mutex));
    assert(thread_start(&thread, "base-signaler", signaler, &sig));
    assert(!thread_start(&thread, "duplicate", signaler, &sig));
    while (!sig.ready)
        assert(cond_wait_ns(&sig.cv, &sig.mutex, 5000 * MS));
    u64 start = now_ns();
    assert(!cond_wait_ns(&sig.cv, &sig.mutex, 15 * MS));
    assert(now_ns() - start >= 14 * MS);
    assert(!pthread_mutex_unlock(&sig.mutex));
    thread_join(&thread);
    assert(!pthread_cond_destroy(&sig.cv) && !pthread_mutex_destroy(&sig.mutex));
    start = now_ns();
    sleep_ns(3 * MS);
    assert(now_ns() - start >= 2 * MS && wall_s() > 0);
    assert(random_bytes(NULL, 0));

    LogCtx a = {.tag = 'a'}, b = {.tag = 'b'};
    log_to(sink_a, &a);
    Thread loggers[4] = {0};
    int count = 4000;
    for (int i = 0; i < COUNT(loggers); ++i)
        assert(thread_start(&loggers[i], "base-logger", logger, &count));
    for (int i = 0; i < count; ++i)
        log_to(i % 2 ? sink_a : sink_b, i % 2 ? &a : &b);
    for (int i = 0; i < COUNT(loggers); ++i)
        thread_join(&loggers[i]);
    log_to(NULL, NULL);
    assert(atomic_load(&a.hits) + atomic_load(&b.hits) == count * COUNT(loggers));
    printf("Thread test delivered %d log messages across %d writers\n",
           count * COUNT(loggers), COUNT(loggers));
}

static u32 next_random(u32 *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void mutate(u32 *rng, char *bytes, size_t *n, size_t cap)
{
    size_t i = next_random(rng) % (*n + 1);
    unsigned op = next_random(rng) % 3;
    if (op == 0 && i < *n) {
        memmove(bytes + i, bytes + i + 1, *n - i - 1);
        --*n;
    } else if (op == 1 && *n < cap) {
        memmove(bytes + i + 1, bytes + i, *n - i);
        bytes[i] = (char)next_random(rng);
        ++*n;
    } else if (i < *n) {
        bytes[i] = (char)next_random(rng);
    }
}

static void fuzz(u64 seconds)
{
    static const char *seeds[] = {"{}", "null", "-1.234567890123e+123", "\"\\ud83c\\udf0d\"",
        "{\"x\":[true, false, null, 123, \"\\n\", {}]}", "[[[[[[[]]]]]]]",
        "x\xf0\x9f\x8c\x8d\xc3\xb6\xed\xa0\x80", "-9223372036854775808"};
    u32 rng = 0x3e536bca;
    u64 start = now_ns(), cases = 0;
    Arena a = {0};
    do {
        for (int iter = 0; iter < 256; ++iter) {
            char bytes[128];
            Str seed = str(seeds[next_random(&rng) % COUNT(seeds)]);
            size_t n = seed.n;
            memcpy(bytes, seed.p, n);
            unsigned edits = next_random(&rng) % 20;
            for (unsigned i = 0; i < edits; ++i)
                mutate(&rng, bytes, &n, sizeof(bytes));
            Str input = {bytes, n};
            json_parse(&a, input);
            Str trimmed = str_trim(input), rest = trimmed;
            Str left = str_cut(&rest, (char)next_random(&rng));
            assert(str_starts(trimmed, left) && str_ends(trimmed, rest));
            assert(str_find(trimmed, left) == 0);
            i64 value;
            if (str_i64(input, &value)) {
                char decimal[32];
                snprintf(decimal, sizeof(decimal), "%" PRId64, value);
                i64 check;
                assert(str_i64(str(decimal), &check) && check == value);
            }

            Buf quoted = {0}, normalized = {0};
            const char *at = bytes, *end = bytes + n;
            while (at != end) {
                const char *before = at;
                char code[4];
                u32 cp = utf8_next(&at, end);
                assert(at > before && at <= end && at - before <= 4);
                int len = utf8_put(code, cp);
                const char *encoded = code;
                assert(utf8_next(&encoded, code + len) == cp && encoded == code + len);
                buf_add(&normalized, code, (size_t)len);
            }
            buf_json_str(&quoted, input);
            const J *root = json_parse(&a, (Str){quoted.p, quoted.n});
            assert(root && root->kind == J_STR && str_eq(root->str, (Str){normalized.p, normalized.n}));
            buf_free(&normalized);
            buf_free(&quoted);
            arena_reset(&a);
        }
        cases += 256;
    } while (now_ns() - start < seconds * UINT64_C(1000000000));
    arena_free(&a);
    printf("Mutation fuzz ran %" PRIu64 " cases in %.3f s\n",
           cases, (double)(now_ns() - start) / 1e9);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--threads")) {
        test_threads();
    } else if (argc == 2 && !strcmp(argv[1], "--fuzz")) {
        fuzz(20);
    } else {
        assert(argc == 1);
        test_memory();
        test_strings();
        test_json();
        test_files();
        test_threads();
        puts("Base unit tests passed (5 groups)");
    }
    return 0;
}
