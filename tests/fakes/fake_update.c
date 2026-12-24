// Stands in for core/update/update.c: an updater that has nothing to do.
#include <stdlib.h>

#include "../../core/update/update.h"

struct Update { int unused; };

Update *update_new(PipeHost *host, Http *http, const char *feed, u64 build)
{
    (void)host; (void)http; (void)feed; (void)build;
    return NEW(Update);
}
void update_free(Update *u) { free(u); }
void update_shutdown(Update *u) { (void)u; }
bool update_stopped(const Update *u) { (void)u; return true; }
void update_check_now(Update *u) { (void)u; }
UpStatus update_status(const Update *u) { (void)u; return (UpStatus){.state = UP_IDLE, .checked_at = wall_s() - 600}; }
