// Private HTTP interfaces. Http owns trust, resolver workers, idle sockets and tickets.
#ifndef PIPE_NET_INTERNAL_H
#define PIPE_NET_INTERNAL_H
#include "http.h"

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET NetFd;
typedef WSAPOLLFD NetPoll;
#define NET_BAD INVALID_SOCKET
#else
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
typedef int NetFd;
typedef struct pollfd NetPoll;
#define NET_BAD (-1)
#endif

#include <mbedtls/ssl.h>

enum { NET_URL_MAX = 2047, NET_HEADER_MAX = 32 * 1024, NET_BLOCK = 16 * 1024,
       NET_DNS_WORKERS = 4, NET_DNS_QUEUE = 64, NET_POOL = 16, NET_PER_ORIGIN = 4,
       NET_TICKETS = 16, NET_IDLE_MS = 30000, NET_POLL_MS = 25 };

typedef struct NetUrl {
    char host[254], authority[262], target[NET_URL_MAX + 1], full[NET_URL_MAX + 1];
    unsigned port;
    bool tls;
} NetUrl;

typedef struct NetWait {
    const Cancel *cancel;
    u64 window, until;
} NetWait;

typedef struct NetKey {
    char host[254], proxy[262];
    unsigned port;
    bool tls, proxy_tls;
} NetKey;

typedef struct NetConn {
    NetFd fd;
    NetKey key;
    u64 idle;
    NetWait *active;
    mbedtls_ssl_context inner, outer;
    bool inner_tls, outer_tls;
} NetConn;

typedef struct NetTicket {
    NetKey key;
    mbedtls_ssl_session session;
    u64 expires;
} NetTicket;

typedef struct NetDnsJob NetDnsJob;

struct Http {
    mbedtls_x509_crt roots;
    mbedtls_ssl_config tls;
    bool tls_ready, psa_ready;
    pthread_mutex_t pool_lock;
    NetConn *pool[NET_POOL];
    NetTicket tickets[NET_TICKETS];
    char *proxy[2], *no_proxy;
    pthread_mutex_t dns_lock;
    pthread_cond_t dns_work, dns_done;
    pthread_t workers[NET_DNS_WORKERS];
    unsigned worker_count, queued;
    bool stopping;
    NetDnsJob *head, *tail;
};

// A reader borrows the connection and owns body scratch storage for one exchange.
typedef struct NetReader {
    Http *http;
    NetConn *conn;
    NetWait *wait;
    size_t pos, end;
    bool seen, dead;
    char data[NET_BLOCK];
} NetReader;

typedef struct NetHeaders {
    int status;
    bool persistent, chunked, close, keep, encoded, has_range, unsatisfied;
    i64 length, start, end, total;
    char type[96], etag[96], location[NET_URL_MAX + 1];
} NetHeaders;

bool net_url(const char *text, NetUrl *url);
bool net_redirect(const NetUrl *base, const char *location, NetUrl *url);
bool net_same_origin(const NetUrl *a, const NetUrl *b);
bool net_proxy(const Http *h, const NetUrl *url, NetUrl *proxy);
bool net_field(Str line, Str *name, Str *value);
bool net_word(Str word);
bool net_eq(Str s, const char *text);
bool net_decimal(Str s, i64 *number);

void net_progress(NetWait *w);
HttpError net_check(const NetWait *w);
int net_poll_ms(const NetWait *w);
int net_poll(NetPoll *fds, unsigned n, int ms);
void net_close(NetFd fd);
bool net_platform_init(void);
void net_platform_free(void);
void net_roots(mbedtls_x509_crt *roots);
void net_dns_start(Http *h);
void net_dns_stop(Http *h);
// On success, the caller owns the addrinfo list/socket.
HttpError net_resolve(Http *h, const NetUrl *url, NetWait *w, struct addrinfo **out);
HttpError net_connect(Http *h, const NetUrl *url, NetWait *w, NetFd *fd);

void net_tls_init(Http *h, const char *extra);
void net_tls_free(Http *h);
HttpError net_handshake(Http *h, NetConn *c, const NetUrl *url, bool proxy, NetWait *w);
HttpError net_send(NetConn *c, NetWait *w, const void *buf, size_t n, bool *dead);
HttpError net_fill(NetReader *r);
void net_conn_free(NetConn *c);
NetConn *net_pool_take(Http *h, const NetKey *key);
void net_pool_put(Http *h, NetConn *c);
bool net_key_equal(const NetKey *a, const NetKey *b);

HttpError net_headers(NetReader *r, NetHeaders *headers);
HttpError net_body(NetReader *r, const NetHeaders *headers, bool no_body,
                   bool (*fn)(void *, const u8 *, size_t), void *ctx);
#endif
