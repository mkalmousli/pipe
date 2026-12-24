// WebVTT: a tolerant reader for text from the network, and the search for what to show now.
#ifndef UI_CAPTIONS_H
#define UI_CAPTIONS_H
#include "../base/base.h"

typedef struct Cue { i64 from_us, to_us; Str text; } Cue;  // text: plain, lines separated by \n
typedef struct Captions { Arena arena; Cue *cues; int n; } Captions;

enum { CAPTIONS_MAX_BYTES = 8 << 20 };
bool captions_parse(Captions *c, Str vtt);     // false if it holds no cue; c is overwritten
void captions_free(Captions *c);
// The cues shown at this moment, oldest first; writes at most max of them.
int captions_at(const Captions *c, i64 us, const Cue **out, int max);
#endif
