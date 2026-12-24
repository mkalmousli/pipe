// Opens a video and returns it as a PipePlayer (see abi/pipe_abi.h for how it is driven).
#ifndef PIPE_PLAYER_H
#define PIPE_PLAYER_H
#include "../../abi/pipe_abi.h"
#include "../net/http.h"

typedef struct PlayerOpen {
    PipeHost *host;             // for wake(), gl_proc and Android handles
    Http *http;                 // must outlive every player of this core
    const PipeStream *streams;  // copied
    int n_streams;
    i64 start_us, duration_us;  // duration 0: find out
    int max_height;             // 0: automatic, from the screen height and what the machine can decode; -1: only the sound
    int screen_height;
    float volume, rate;
    bool paused;
} PlayerOpen;
bool player_open(const PlayerOpen *o, PipePlayer *out);
int player_live_count(void);    // players of this module whose threads still run; 0 allows unloading
// Decodes a tiny built-in clip without GL or audio device; part of the core's self test.
bool player_self_test(char *err, size_t err_len);
#endif
