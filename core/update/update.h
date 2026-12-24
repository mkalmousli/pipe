// Keeps the core current: look, download, verify, hand to the host. The host swaps it in between two frames.
#ifndef PIPE_UPDATE_H
#define PIPE_UPDATE_H
#include "../../abi/pipe_abi.h"
#include "../net/http.h"

typedef enum { UP_OFF, UP_IDLE, UP_CHECKING, UP_DOWNLOADING, UP_HANDED_OVER, UP_FAILED } UpState;
typedef struct UpStatus { UpState state; u64 build; i64 checked_at; float progress; char version[32], problem[160]; } UpStatus;
typedef struct Update Update;
// feed: folder URL (https, or http for a machine at home: the signature is what is trusted). "" turns it off.
// It fetches <feed>/core-<platform>.meta. The hour between checks grows to six while nothing changes.
Update *update_new(PipeHost *host, Http *http, const char *feed, u64 running_build);
void update_free(Update *u);
void update_shutdown(Update *u);
bool update_stopped(const Update *u);
void update_check_now(Update *u);
UpStatus update_status(const Update *u);
#endif
