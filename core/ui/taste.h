// What the viewer likes, learned from the history on this device. Nothing of it is stored or sent anywhere: it is
// worked out again whenever the home page is mixed.
#ifndef UI_TASTE_H
#define UI_TASTE_H
#include "store.h"

typedef struct Taste Taste;
Taste *taste_new(Arena *a, const Store *s, i64 now);      // lives in the arena
float taste_channel(const Taste *t, const XVideo *v);     // about -3..3, 0 unknown
float taste_words(const Taste *t, Str title);             // about -2..2, 0 unknown
float taste_like(const Item *seen, i64 now);              // one video of the history: -0.4 left early .. 1 seen to the end
float video_merit(const XVideo *v, i64 now);              // without any taste: new and seen by many, 0..1.2
i64 published_days(Str published, i64 now);               // age in days, -1 unknown
#endif
