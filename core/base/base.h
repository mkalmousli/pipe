// Shared ground for host and core: types, memory, strings, JSON, files, threads. No platform headers leak out.
#ifndef PIPE_BASE_H
#define PIPE_BASE_H
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>  // MinGW: defines __MINGW_PRINTF_FORMAT
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t i32;
typedef int64_t i64;
#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#if defined __MINGW32__
#define PRINTF_LIKE(f, a) __attribute__((format(__MINGW_PRINTF_FORMAT, f, a)))
#else
#define PRINTF_LIKE(f, a) __attribute__((format(printf, f, a)))
#endif

// ---- memory ----
// Out of memory ends the program with a message: xalloc never returns NULL. Memory is zeroed.
void *xalloc(size_t n);
void *xrealloc(void *p, size_t n);  // the grown part is NOT zeroed
char *xstrdup(const char *s);
size_t mul_size(size_t a, size_t b);  // ends the program on overflow
#define NEW(T) ((T *)xalloc(sizeof(T)))
#define NEW_N(T, n) ((T *)xalloc(mul_size((size_t)(n), sizeof(T))))

// An arena owns everything allocated from it; there is no free for single objects. One thread at a time.
typedef struct Arena { struct ArenaBlock *head; size_t total; } Arena;
void *arena_alloc(Arena *a, size_t n);  // zeroed, 16-byte aligned
void arena_reset(Arena *a);             // drops the contents, keeps one block
void arena_free(Arena *a);

// ---- strings ----
// Str is a view: pointer and length, not necessarily 0-terminated, never owned.
typedef struct Str { const char *p; size_t n; } Str;
#define S(lit) ((Str){"" lit, sizeof(lit) - 1})
Str str(const char *c);                 // NULL gives an empty Str
bool str_eq(Str a, Str b);
bool str_starts(Str s, Str prefix);
bool str_ends(Str s, Str suffix);
i64 str_find(Str s, Str needle);        // offset or -1
Str str_trim(Str s);
Str str_cut(Str *rest, char sep);       // takes the part before sep off *rest
bool str_i64(Str s, i64 *out);          // whole string, no overflow
char *str_c(Arena *a, Str s);           // 0-terminated copy
Str str_dup(Arena *a, Str s);
char *arena_fmt(Arena *a, const char *fmt, ...) PRINTF_LIKE(2, 3);
size_t scopy(char *dst, size_t cap, const char *src);  // always terminates, cuts at a UTF-8 boundary
u32 utf8_next(const char **p, const char *end);        // invalid bytes give U+FFFD and advance by one
int utf8_put(char out[4], u32 cp);

// Growing byte buffer; .p is always 0-terminated once something was appended.
typedef struct Buf { char *p; size_t n, cap; } Buf;
void buf_add(Buf *b, const void *p, size_t n);
void buf_str(Buf *b, const char *s);
void buf_fmt(Buf *b, const char *fmt, ...) PRINTF_LIKE(2, 3);
void buf_json_str(Buf *b, Str s);       // quoted and escaped; invalid UTF-8 becomes U+FFFD
void buf_free(Buf *b);

// ---- JSON (reading; write with Buf) ----
// Every accessor accepts NULL and wrong types and then returns the default, so lookups can be chained.
typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JKind;
typedef struct J { JKind kind; bool b; double num; Str key, str; struct J *child, *next; int count; } J;
J *json_parse(Arena *a, Str text);      // NULL if invalid; depth limit 64; strict UTF-8 is not required
const J *json_get(const J *o, const char *key);
const J *json_at(const J *arr, int i);
Str json_str(const J *o, const char *key);              // empty if missing
double json_num(const J *o, const char *key, double def);
i64 json_int(const J *o, const char *key, i64 def);     // clamped, NaN gives def
bool json_bool(const J *o, const char *key, bool def);

// ---- files (UTF-8 paths on every platform) ----
bool file_read(const char *path, size_t max, Buf *out);           // false if missing or bigger than max
bool file_write_atomic(const char *path, const void *p, size_t n);  // temp file, fsync, rename
bool file_exists(const char *path);
i64 file_size(const char *path);         // -1 if missing
bool file_remove(const char *path);      // true if it is gone afterwards
bool file_rename(const char *from, const char *to);  // replaces an existing file
bool dir_make(const char *path);         // with parents
bool dir_remove(const char *path);       // recursive; refuses paths shorter than 8 characters; does not follow links
// Calls fn for each entry except . and ..; fn returns false to stop.
bool dir_list(const char *path, bool (*fn)(void *ctx, const char *name, bool is_dir), void *ctx);

// ---- time, threads, log ----
u64 now_ns(void);        // monotonic
i64 wall_s(void);        // unix time
void sleep_ns(u64 ns);
typedef struct Thread { pthread_t t; bool on; } Thread;
bool thread_start(Thread *t, const char *name, void *(*fn)(void *), void *arg);
void thread_join(Thread *t);             // does nothing if it is not running
bool cond_wait_ns(pthread_cond_t *c, pthread_mutex_t *m, u64 ns);  // false on timeout; init c with cond_init
void cond_init(pthread_cond_t *c);       // monotonic clock where the platform has it
bool random_bytes(void *p, size_t n);    // from the system
enum { L_DEBUG, L_INFO, L_WARN, L_ERROR };
void log_to(void (*sink)(void *ctx, int level, const char *line), void *ctx);  // default: stderr
void log_msg(int level, const char *fmt, ...) PRINTF_LIKE(2, 3);
#define LOGD(...) log_msg(L_DEBUG, __VA_ARGS__)
#define LOGI(...) log_msg(L_INFO, __VA_ARGS__)
#define LOGW(...) log_msg(L_WARN, __VA_ARGS__)
#define LOGE(...) log_msg(L_ERROR, __VA_ARGS__)
#endif
