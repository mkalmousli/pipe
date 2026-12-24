// The parts of the Android host that need no Android: keys, text, the event queue, unpacking the runtime.
// They are compiled on Linux too, for tests/test_android_logic.c.
#ifndef PIPE_HOST_ANDROID_LOGIC_H
#define PIPE_HOST_ANDROID_LOGIC_H
#include "../abi/pipe_abi.h"
#include "../core/base/base.h"

// ---- keys ----
// code: AKEYCODE_*. base: the character of the key without modifiers, 0 if it has none.
// Returns PIPE_KEY_* or lower-case ASCII; 0: not for pipe, let Android have it (volume, home, ...).
i32 droid_key(int code, u32 base);
u32 droid_mods(int meta, int repeat);     // AMETA_* and the repeat count to PIPE_MOD_*

// ---- text ----
// Java strings are UTF-16, and JNI's own "UTF" functions break emoji. Lone surrogates become U+FFFD.
void utf16_add(Buf *out, const u16 *s, size_t n);
u16 *utf16_from(Str s, size_t *n);        // free() it; never NULL
// The keyboard edits a whole line, the core only knows "delete before the caret" and "insert".
// Returns how many characters to delete from the end of `old`; `now` from *tail on is then inserted.
int ime_diff(Str old, Str now, size_t *tail);
// Shared text is often "Look at this: https://youtu.be/xyz". Copies the first http(s) link.
bool find_link(Str text, char *out, size_t cap);

// Physical pixels per design unit. A TV is seen from three metres: 960 x 540 units whatever its density.
float droid_scale(u32 form, float density, int w, int h);

// ---- events: filled by the UI thread, emptied by the render thread ----
typedef struct EventQueue {
    pthread_mutex_t lock;
    PipeEvent *v;             // .text is owned by the queue
    int n, cap;
    u32 down;                 // fingers that are on the screen, one bit each
    bool urgent;              // holds something that matters while nothing is visible: a key
} EventQueue;
void events_init(EventQueue *q);
void events_free(EventQueue *q);
void events_push(EventQueue *q, PipeEvent e);           // copies e.text
void events_lift(EventQueue *q);                        // a CANCEL for every finger still down
int events_take(EventQueue *q, PipeEvent **out);        // moves all out; give them to events_drop
void events_drop(PipeEvent *v, int n);
bool events_urgent(EventQueue *q);

// ---- runtime ----
// Unpacks a zip into the existing folder `dir`. Refuses the whole file if anything in it is odd: paths
// that leave the folder, links, duplicates, wrong sizes or checksums. May leave files behind on failure.
bool zip_unpack(const u8 *zip, size_t n, const char *dir, const atomic_bool *stop, char *err, size_t err_len);
bool stamp_ok(Str stamp);
// Makes <files>/runtime-<stamp>/ complete, or leaves it missing: unpacks beside it and renames. `.ready` inside
// is the sign that it can be used. Then deletes other versions. Blocks; call it from its own thread.
bool runtime_install(const u8 *zip, size_t n, const char *files, const char *stamp, const atomic_bool *stop,
                     char *err, size_t err_len);
#endif
