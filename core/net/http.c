// Public HTTP lifecycle, request construction, redirect policy and pooling.
#include "net_internal.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

Http *http_new(const char *extra_ca_pem_path)
{
    if (!net_platform_init()) return NULL;
    Http *h = NEW(Http);
    pthread_mutex_init(&h->pool_lock, NULL);
#ifndef __ANDROID__
    const char *names[] = {"http_proxy", "https_proxy"};
    for (int i = 0; i < COUNT(names); i++) {
        const char *value = getenv(names[i]);
        if (value && *value) h->proxy[i] = xstrdup(value);
    }
    const char *exclude = getenv("no_proxy");
    if (!exclude) exclude = getenv("NO_PROXY");
    if (exclude) h->no_proxy = xstrdup(exclude);
#endif
    net_tls_init(h, extra_ca_pem_path);
    net_dns_start(h);
    return h;
}

void http_free(Http *h)
{
    if (!h) return;
    net_dns_stop(h);
    for (int i = 0; i < NET_POOL; i++) net_conn_free(h->pool[i]);
    for (int i = 0; i < NET_TICKETS; i++) mbedtls_ssl_session_free(&h->tickets[i].session);
    pthread_mutex_destroy(&h->pool_lock);
    net_tls_free(h);
    free(h->proxy[0]);
    free(h->proxy[1]);
    free(h->no_proxy);
    free(h);
    net_platform_free();
}

static bool managed_header(Str name)
{
    static const char *const names[] = {
        "Host", "Content-Length", "Transfer-Encoding", "Range", "Connection",
        "Proxy-Connection", "Proxy-Authorization", "Upgrade", "TE", "Trailer", "Expect"
    };
    for (int i = 0; i < COUNT(names); i++) if (net_eq(name, names[i])) return true;
    return false;
}

static bool make_request(Buf *out, const HttpRequest *rq, const NetUrl *url, bool forward,
                         bool credentials, bool entity)
{
    const char *method = rq->method;
    buf_fmt(out, "%s %s HTTP/1.1\r\nHost: %s\r\nAccept-Encoding: identity\r\n",
            method, forward ? url->full : url->target, url->authority);
    if (rq->range_from || rq->range_to) {
        buf_fmt(out, "Range: bytes=%" PRId64 "-", rq->range_from);
        if (rq->range_to >= 0) buf_fmt(out, "%" PRId64, rq->range_to);
        buf_str(out, "\r\n");
    }
    if (rq->body || !strcmp(method, "POST") || !strcmp(method, "PUT") || !strcmp(method, "PATCH"))
        buf_fmt(out, "Content-Length: %zu\r\n", rq->body_len);

    const char *it = rq->headers;
    bool agent = false;
    while (it && *it) {
        const char *end = strchr(it, '\r');
        if (!end || end[1] != '\n') return false;
        Str name, val, text = {it, (size_t)(end - it)};
        it = end + 2;
        if (!net_field(text, &name, &val) || managed_header(name)) return false;
        if (net_eq(name, "Accept-Encoding")) continue;
        if (!credentials && (net_eq(name, "Authorization") || net_eq(name, "Cookie"))) continue;
        if (!entity && (net_eq(name, "Content-Type") || net_eq(name, "Content-Encoding") ||
                        net_eq(name, "Content-Language") || net_eq(name, "Content-Location") ||
                        net_eq(name, "Digest") || net_eq(name, "Content-Digest"))) continue;
        if (net_eq(name, "User-Agent")) agent = true;
        buf_add(out, text.p, text.n + 2);
    }
    if (!agent) buf_str(out, "User-Agent: Mozilla/5.0\r\n");
    buf_str(out, "\r\n");
    return out->n <= NET_HEADER_MAX;
}

static NetKey connection_key(const NetUrl *url, const NetUrl *proxy)
{
    NetKey key = {.port = url->port, .tls = url->tls};
    memcpy(key.host, url->host, strlen(url->host) + 1);
    if (proxy->host[0]) {
        key.proxy_tls = proxy->tls;
        memcpy(key.proxy, proxy->authority, strlen(proxy->authority) + 1);
    }
    return key;
}

static HttpError open_connection(NetReader *r, NetKey key, const NetUrl *url, const NetUrl *proxy)
{
    bool proxied = proxy->host[0];
    NetFd fd;
    HttpError e = net_connect(r->http, proxied ? proxy : url, r->wait, &fd);
    if (e) return e;
    NetConn *c = NEW(NetConn);
    c->fd = fd;
    c->key = key;
    mbedtls_ssl_init(&c->inner);
    mbedtls_ssl_init(&c->outer);
    r->conn = c;
    if (proxied && proxy->tls) {
        e = net_handshake(r->http, c, proxy, true, r->wait);
        if (e) return e;
    }
    if (proxied && url->tls) {
        char authority[264], request[640];
        bool v6 = strchr(url->host, ':') != NULL;
        snprintf(authority, sizeof(authority), "%s%s%s:%u",
                 v6 ? "[" : "", url->host, v6 ? "]" : "", url->port);
        int n = snprintf(request, sizeof(request),
                         "CONNECT %s HTTP/1.1\r\nHost: %s\r\n\r\n", authority, authority);
        e = net_send(c, r->wait, request, (size_t)n, &r->dead);
        if (e) return e;
        NetHeaders response;
        e = net_headers(r, &response);
        if (e) return e;
        if (response.status / 100 != 2 || r->pos != r->end || response.close) return HTTP_CONNECT;
        r->pos = r->end = 0;
        r->seen = r->dead = false;
    }
    return url->tls ? net_handshake(r->http, c, url, false, r->wait) : HTTP_OK;
}

static bool idempotent(const char *method)
{
    static const char *const methods[] = {"GET", "HEAD", "OPTIONS", "TRACE", "PUT", "DELETE"};
    for (int i = 0; i < COUNT(methods); i++) if (!strcmp(method, methods[i])) return true;
    return false;
}

static HttpError exchange(NetReader *r, const HttpRequest *rq, const Buf *request,
                          const NetUrl *url, const NetUrl *proxy, NetHeaders *headers,
                          bool *retry)
{
    NetKey key = connection_key(url, proxy);
    r->conn = net_pool_take(r->http, &key);
    bool reused = r->conn != NULL;
    for (;;) {
        HttpError e = net_check(r->wait);
        if (e) return e;
        if (!r->conn) {
            e = open_connection(r, key, url, proxy);
            if (e) return e;
        }
        e = net_send(r->conn, r->wait, request->p, request->n, &r->dead);
        if (!e) e = net_send(r->conn, r->wait, rq->body, rq->body_len, &r->dead);
        if (!e) e = net_headers(r, headers);
        if (!e || !reused || !*retry || !r->dead || r->seen ||
            e == HTTP_CANCELLED || e == HTTP_TIMEOUT || !idempotent(rq->method)) return e;
        net_conn_free(r->conn);
        r->conn = NULL;
        r->dead = false;
        *retry = false;
    }
}

static bool redirected(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static bool range_valid(const HttpRequest *rq, const NetHeaders *h)
{
    if (h->status != 206) return !h->has_range || (h->status == 416 && h->unsatisfied);
    if (!h->has_range || h->unsatisfied ||
        (h->length >= 0 && h->length != h->end - h->start + 1)) return false;
    bool requested = rq->range_from || rq->range_to;
    return !requested || (h->start == rq->range_from && (rq->range_to < 0 || h->end <= rq->range_to));
}

static void release(NetReader *r, bool reusable)
{
    if (reusable && r->pos == r->end && !r->dead) net_pool_put(r->http, r->conn);
    else net_conn_free(r->conn);
    r->conn = NULL;
}

static HttpError perform(Http *h, const HttpRequest *rq, HttpResponse *out,
                         bool (*fn)(void *, const u8 *, size_t), void *ctx, size_t max_body)
{
    if (!h || !rq || !fn) return HTTP_PROTOCOL;
    NetWait wait = {.cancel = rq->cancel, .window = (u64)(rq->timeout_ms ? rq->timeout_ms : 15000) * 1000000};
    net_progress(&wait);
    HttpError e = net_check(&wait);
    if (e) return e;
    HttpRequest req = *rq;
    if (!req.method) req.method = "GET";
    NetUrl url;
    if (!net_url(req.url, &url) || strnlen(req.method, 65) > 64 || !net_word(str(req.method)) ||
        !strcmp(req.method, "CONNECT") || (req.body_len && !req.body) ||
        req.range_from < 0 || (req.range_to >= 0 && req.range_to < req.range_from) ||
        (req.headers && strnlen(req.headers, NET_HEADER_MAX + 1) > NET_HEADER_MAX))
        return HTTP_PROTOCOL;
    bool credentials = true, entity = true, retry = true;
    for (int redirects = 0; ; redirects++) {
        NetUrl proxy;
        if (!net_proxy(h, &url, &proxy)) return HTTP_CONNECT;
        Buf request = {0};
        if (!make_request(&request, &req, &url, proxy.host[0] && !url.tls, credentials, entity)) {
            buf_free(&request);
            return HTTP_PROTOCOL;
        }
        NetReader reader = {.http = h, .wait = &wait};
        NetHeaders headers;
        e = exchange(&reader, &req, &request, &url, &proxy, &headers, &retry);
        buf_free(&request);
        if (e) {
            net_conn_free(reader.conn);
            return e;
        }
        bool head = !strcmp(req.method, "HEAD");
        bool no_body = head || headers.status == 204 || headers.status == 304;
        if (redirected(headers.status) && headers.location[0]) {
            release(&reader, headers.persistent && (no_body || (!headers.chunked && !headers.length)));
            NetUrl next;
            if (redirects == 8 || !net_redirect(&url, headers.location, &next)) return HTTP_PROTOCOL;
            if (!net_same_origin(&url, &next)) credentials = false;
            url = next;
            if (headers.status == 303 ||
                ((headers.status == 301 || headers.status == 302) && !strcmp(req.method, "POST"))) {
                req.method = head ? "HEAD" : "GET";
                req.body = NULL;
                req.body_len = 0;
                entity = false;
            }
            continue;
        }
        out->status = headers.status;
        out->content_length = headers.length;
        out->total = headers.total;
        memcpy(out->final_url, url.full, strlen(url.full) + 1);
        memcpy(out->content_type, headers.type, sizeof(out->content_type));
        memcpy(out->etag, headers.etag, sizeof(out->etag));
        if (!range_valid(&req, &headers)) {
            e = HTTP_PROTOCOL;
        } else if (max_body && !no_body &&
                   ((headers.length >= 0 && (u64)headers.length > max_body) ||
                    (headers.status == 206 && (u64)(headers.end - headers.start) + 1 > max_body))) {
            e = HTTP_TOO_BIG;
        } else {
            e = net_body(&reader, &headers, no_body, fn, ctx);
        }
        if (!e) e = net_check(&wait);
        release(&reader, !e && headers.persistent && (no_body || headers.chunked || headers.length >= 0));
        return e;
    }
}

HttpError http_stream(Http *h, const HttpRequest *rq, HttpResponse *out,
                      bool (*fn)(void *, const u8 *, size_t), void *ctx)
{
    *out = (HttpResponse){.content_length = -1, .total = -1};
    out->error = perform(h, rq, out, fn, ctx, 0);
    return out->error;
}

typedef struct Fetch {
    Buf *body;
    size_t max;
    bool too_big;
} Fetch;

static bool collect(void *ctx, const u8 *p, size_t n)
{
    Fetch *f = ctx;
    if (n > f->max - f->body->n) {
        f->too_big = true;
        return false;
    }
    buf_add(f->body, p, n);
    return true;
}

HttpError http_fetch(Http *h, const HttpRequest *rq, HttpResponse *out)
{
    Fetch f = {.body = &out->body, .max = rq && rq->max_body ? rq->max_body : 32 * 1024 * 1024};
    *out = (HttpResponse){.content_length = -1, .total = -1};
    HttpError e = out->error = perform(h, rq, out, collect, &f, f.max);
    if (f.too_big) out->error = e = HTTP_TOO_BIG;
    if (e) buf_free(&out->body);
    return e;
}

const char *http_error_text(HttpError e)
{
    static const char *const descriptions[] = {
        "OK", "Cancelled", "Timed out", "DNS resolution failed", "Connection failed",
        "TLS failed", "Invalid HTTP response or request", "Response body too large"
    };
    return (unsigned)e < COUNT(descriptions) ? descriptions[e] : "Unknown HTTP error";
}
