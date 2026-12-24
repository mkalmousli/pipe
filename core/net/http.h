// HTTP/1.1 over mbedTLS with pooled keep-alive connections. Blocking: call it from worker threads only.
#ifndef PIPE_HTTP_H
#define PIPE_HTTP_H
#include "../base/base.h"

// Set `stop` from any thread to abort within ~100 ms, whatever the call is waiting for.
typedef struct Cancel { atomic_bool stop; } Cancel;

typedef struct HttpRequest {
    const char *method;         // NULL: GET
    const char *url;            // http or https
    const char *headers;        // extra "Name: value\r\n" lines or NULL. CR/LF inside a value is rejected.
    const void *body;
    size_t body_len;
    i64 range_from, range_to;   // inclusive; range_to < 0: to the end; both 0: no Range header
    u32 timeout_ms;             // without any progress; 0: 15000
    size_t max_body;            // http_fetch only; 0: 32 MB
    Cancel *cancel;             // may be NULL
} HttpRequest;
typedef enum { HTTP_OK, HTTP_CANCELLED, HTTP_TIMEOUT, HTTP_DNS, HTTP_CONNECT, HTTP_TLS, HTTP_PROTOCOL, HTTP_TOO_BIG } HttpError;
typedef struct HttpResponse {
    HttpError error;
    int status;                 // the final one, after redirects (max 8; https never falls back to http)
    i64 content_length;         // -1 unknown
    i64 total;                  // full size from Content-Range, -1 unknown
    char content_type[96], etag[96], final_url[2048];
    Buf body;                   // http_fetch only; free with buf_free
} HttpResponse;

typedef struct Http Http;       // thread-safe, one per core
Http *http_new(const char *extra_ca_pem_path);  // system roots plus this file; NULL is fine
void http_free(Http *h);        // no request may be running
HttpError http_fetch(Http *h, const HttpRequest *rq, HttpResponse *out);
// Streaming: `fn` gets the body piece by piece and returns false to stop early (then HTTP_CANCELLED).
HttpError http_stream(Http *h, const HttpRequest *rq, HttpResponse *out, bool (*fn)(void *ctx, const u8 *p, size_t n), void *ctx);
const char *http_error_text(HttpError e);
#endif
