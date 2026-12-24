// Download and authenticate candidates. The manager owns the store and commits after probing.
#ifndef PIPE_EXTRACT_UPDATER_H
#define PIPE_EXTRACT_UPDATER_H
#include "extract.h"
#include "process.h"

enum { XVERSION = 40 };
typedef char XVersion[XVERSION];
typedef struct XFeed {
    const char *api, *web;        // bases without a trailing slash
    Str key;                     // binary primary-key packet
} XFeed;
extern const XFeed x_public_feed;

typedef struct XStore {
    XVersion active, previous, highest, rejected;
    i64 checked, updated, broken_check, rejected_until;  // INT64_MAX: only something newer than `rejected`
} XStore;
typedef struct XDownload {
    Http *http;
    Cancel *cancel;
    const XFeed *feed;
    const char *root;
    XVersion floor, candidate;
    const char *problem;         // static message, or NULL
} XDownload;

bool xu_version(Str v);
int xu_compare(const char *a, const char *b);
char *xu_path(Arena *a, const char *root, const char *version);
bool xu_lease(XLock *lock, const char *root, const char *version, bool shared);
bool xu_lock(XLock *lock, const char *root);
XStore xu_load(const char *root);
bool xu_save(const char *root, const XStore *s);
void xu_prune(const char *root, const XStore *s, const char *candidate);
void *xu_download(void *arg);
#endif
