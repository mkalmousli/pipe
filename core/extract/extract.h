// Finds videos and their streams. The knowledge about web sites is NOT in this program: it is upstream
// yt-dlp, run in a separate process (worker/worker.py, protocol in docs/WORKER.md) and updated from its
// own releases, without a new version of pipe.
#ifndef PIPE_EXTRACT_H
#define PIPE_EXTRACT_H
#include "../../abi/pipe_abi.h"
#include "../net/http.h"

typedef enum { X_SEARCH, X_LIST, X_RESOLVE, X_COMMENTS,
               X_RELATED,      // asked with "address TAB title"
               X_SUGGEST,      // asked with "language TAB text"
               X_EXTRA,        // asked with "what TAB address", s: parts to skip, d: votes
               X_SONGS,        // a search for music
               X_RADIO         // music that goes on from a song, asked with "address TAB title"
} XKind;
typedef enum { XE_NONE, XE_OFFLINE, XE_UNAVAILABLE, XE_LOGIN, XE_BROKEN, XE_CANCELLED } XError;
typedef struct XVideo {
    Str id, url, title, channel, channel_url, thumb, published;  // published: "2 days ago" or YYYY-MM-DD
    i64 duration_s, views;       // -1 unknown
    bool live, is_list;          // is_list: a channel or playlist, open with X_LIST
} XVideo;
typedef struct XComment { Str author, text, published; i64 likes; } XComment;
typedef struct XCaption { Str lang, name, url; bool automatic; } XCaption;
typedef struct XChapter { i64 at_s; Str title; } XChapter;
typedef struct XSkip { i64 from_ms, to_ms; int level; } XSkip;   // 1 sponsor, 2 other advertising, 3 no content
typedef struct XResult {         // everything points into `arena`
    u64 ticket;
    XKind kind;
    XError error;
    Str message;                 // for people, when error != XE_NONE
    bool final;                  // X_RESOLVE may answer twice: quick links first, then durable ones
    XVideo *items; int n_items; bool more;       // SEARCH, LIST; for LIST `video` describes the list
    XVideo video; Str description;               // RESOLVE
    PipeStream *streams; int n_streams;
    XCaption *captions; int n_captions;
    XChapter *chapters; int n_chapters;          // in order
    XComment *comments; int n_comments;
    XSkip *skips; int n_skips;   // EXTRA, in order
    i64 likes, dislikes;         // EXTRA, -1 unknown
    Str *words; int n_words;     // SUGGEST
    Arena arena;
} XResult;
typedef struct XStatus {
    char version[40];            // of yt-dlp in use
    i64 checked_at, updated_at;  // unix seconds, 0 never
    bool checking, ready;
    char problem[160];           // "" if all is well
} XStatus;

typedef struct Extract Extract;
Extract *extract_new(PipeHost *host, Http *http);  // returns at once; the worker starts in the background
void extract_free(Extract *x);                     // stops the worker, joins the threads
bool extract_idle(const Extract *x);
void extract_shutdown(Extract *x);                 // starts stopping, does not wait; then poll extract_stopped
bool extract_stopped(const Extract *x);
// Main thread. The ticket identifies the answer. offset counts items for SEARCH, LIST and COMMENTS.
u64 extract_ask(Extract *x, XKind kind, const char *query_or_url, int offset);
void extract_cancel(Extract *x, u64 ticket);
XResult *extract_poll(Extract *x);                 // next answer or NULL; free with xresult_free
void xresult_free(XResult *r);
XStatus extract_status(const Extract *x);
void extract_check_now(Extract *x);                // look for a newer yt-dlp
#endif
