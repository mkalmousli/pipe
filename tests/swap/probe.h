// What test cores write into <data>/probe while they run, for the harness and for a look from outside.
#ifndef SWAP_PROBE_H
#define SWAP_PROBE_H
#include <stdatomic.h>
#include <stdint.h>
#define PROBE_FRAMES 65536
#define TICK_NS 5000000ull   // the fake player "plays" one block every 5 ms, like an audio device callback
typedef struct Probe {
    _Atomic uint64_t ticks, last_tick, longest_gap, gaps_over_20ms;   // the sound
    _Atomic uint64_t frames;
    struct { uint64_t at, build, n; } frame[PROBE_FRAMES];   // a ring
} Probe;
#endif
