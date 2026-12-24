// Loopback HTTP tests. On POSIX, pass CA PEM, server chain PEM and server key PEM.
// Generate throwaway fixtures outside the repository. OpenSSL is used by the fixture server.
#include "../core/net/http.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET TestFd;
#define BAD_FD INVALID_SOCKET
#define close_fd closesocket
#define SET_ENV(name, value) assert(!_putenv_s(name, value))
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#include <openssl/ssl.h>
typedef int TestFd;
#define BAD_FD (-1)
#define close_fd close
#define SET_ENV(name, value) assert(!setenv(name, value, 1))
#endif

enum { BULK_BYTES = 64 * 1024 * 1024, CLIENTS = 16, MAX_PEERS = 128 };
typedef struct Server Server;
typedef struct Peer {
    Server *server;
    TestFd fd;
    pthread_t thread;
#ifndef _WIN32
    SSL *ssl;
#endif
} Peer;
struct Server {
    TestFd listener;
    unsigned port, other_port;
    pthread_t thread;
    Peer peers[MAX_PEERS];
    unsigned count;
    atomic_uint accepts, resumed;
    atomic_bool stopping, slow;
#ifndef _WIN32
    SSL_CTX *tls;
#endif
};

static unsigned tests;

static void send_bytes(Peer *peer, const void *buf, size_t n)
{
    const char *p = buf;
    while (n) {
#ifndef _WIN32
        int sent = peer->ssl ? SSL_write(peer->ssl, p, (int)n) :
#endif
#ifdef _WIN32
        int sent =
#endif
            send(peer->fd, p, (int)n, 0);
        if (sent <= 0) return;
        p += sent;
        n -= (size_t)sent;
    }
}

static void send_text(Peer *peer, const char *text)
{
    send_bytes(peer, text, strlen(text));
}

static bool respond(Peer *peer, const char *request)
{
    Server *s = peer->server;
    const char *target = strchr(request, ' ');
    assert(target && target[1]);
    target++;
    if (!strncmp(target, "http://", 7)) target = strchr(target + 7, '/');
    if (!target) return false;
#define PATH(p) (!strncmp(target, p " ", sizeof(p)))
    if (PATH("/short")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nab");
        return false;
    }
    if (PATH("/conflict")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nTransfer-Encoding: chunked\r\n\r\n");
    } else if (PATH("/overflow")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 9223372036854775808\r\n\r\n");
    } else if (PATH("/bare")) {
        send_text(peer, "HTTP/1.1 200\r\nContent-Length: 2\r\n\r\nok");
    } else if (PATH("/fold")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nX-Test: value\r\n continuation\r\n\r\n");
    } else if (PATH("/oversized")) {
        char b[4096];
        memset(b, 'a', sizeof(b));
        send_text(peer, "HTTP/1.1 200 OK\r\nX-Test: ");
        for (int i = 0; i < 9; i++) send_bytes(peer, b, sizeof(b));
    } else if (PATH("/chunk")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                        "3; name=\"a b\"\r\nabc\r\n2\r\nde\r\n0\r\nX-Trailer: ok\r\n\r\n");
    } else if (PATH("/brokenchunk")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                        "2\r\nab\rX0\r\n\r\n");
    } else if (PATH("/trailer")) {
        send_text(peer, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                        "0\r\nContent-Length: 8\r\n\r\n");
    } else if (PATH("/close")) {
        send_text(peer, "HTTP/1.0 200 OK\r\n\r\nab");
        return false;
    } else if (PATH("/range")) {
        assert(strstr(request, "\r\nRange: bytes=3-5\r\n"));
        send_text(peer, "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 3-5/10\r\n"
                        "Content-Length: 3\r\n\r\ndef");
    } else if (PATH("/mismatch")) {
        send_text(peer, "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 3-6/10\r\n"
                        "Content-Length: 3\r\n\r\ndef");
    } else if (PATH("/unsatisfied")) {
        send_text(peer, "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */10\r\n"
                        "Content-Length: 0\r\n\r\n");
    } else if (PATH("/empty")) {
        send_text(peer, "HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\nHTTP/1.1 204 No Content\r\n\r\n");
    } else if (PATH("/unmodified")) {
        send_text(peer, "HTTP/1.1 304 Not Modified\r\nContent-Length: 500\r\n\r\n");
    } else if (PATH("/slow") || PATH("/slowbody")) {
        if (PATH("/slowbody")) send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\na");
        atomic_store(&s->slow, true);
        for (int i = 0; i < 80 && !atomic_load(&s->stopping); i++) sleep_ns(5000000);
        return false;
    } else if (PATH("/stale") || PATH("/ticket")) {
        send_text(peer, PATH("/ticket") ?
                  "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 2\r\n\r\nok" :
                  "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        return false;
    } else if (PATH("/dir/redirect")) {
        send_text(peer, "HTTP/1.1 302 Found\r\nLocation: ../okay?x=%2F#ignore\r\nContent-Length: 0\r\n\r\n");
    } else if (PATH("/loop")) {
        send_text(peer, "HTTP/1.1 302 Found\r\nLocation: /loop\r\nContent-Length: 0\r\n\r\n");
    } else if (PATH("/cross") || PATH("/downgrade")) {
        char out[256];
        snprintf(out, sizeof(out), "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:%u/stripped\r\n"
                 "Content-Length: 0\r\n\r\n", s->other_port);
        send_text(peer, out);
    } else if (PATH("/stripped")) {
        assert(!strstr(request, "Authorization:") && !strstr(request, "Cookie:"));
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
    } else if (PATH("/agent")) {
        assert(strstr(request, "\r\nUser-Agent: fixture\r\n"));
        assert(strstr(request, "\r\nAccept-Encoding: identity\r\n"));
        assert(!strstr(request, "Mozilla") && !strstr(request, "gzip"));
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
    } else if (PATH("/bulk")) {
        char b[16384];
        memset(b, 'b', sizeof(b));
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 67108864\r\n\r\n");
        for (size_t i = 0; i < BULK_BYTES; i += sizeof(b)) send_bytes(peer, b, sizeof(b));
    } else if (PATH("/reject")) {
        assert(strncmp(request, "POST ", 5));
        send_text(peer, "HTTP/1.1 500 Error\r\nContent-Length: 0\r\n\r\n");
    } else {
        send_text(peer, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n"
                        "Content-Type: text/plain\r\nETag: \"test\"\r\n\r\n");
        if (strncmp(request, "HEAD ", 5)) send_text(peer, "ok");
    }
#undef PATH
    return true;
}

static void *peer_main(void *arg)
{
    Peer *p = arg;
#ifndef _WIN32
    if (p->server->tls) {
        p->ssl = SSL_new(p->server->tls);
        assert(p->ssl && SSL_set_fd(p->ssl, p->fd));
        if (SSL_accept(p->ssl) != 1) goto done;
        if (SSL_session_reused(p->ssl)) atomic_fetch_add(&p->server->resumed, 1);
    }
#endif
    char request[8192];
    size_t have = 0;
    while (have < sizeof(request) - 1) {
#ifndef _WIN32
        int n = p->ssl ? SSL_read(p->ssl, request + have, (int)(sizeof(request) - have - 1)) :
#endif
#ifdef _WIN32
        int n =
#endif
            recv(p->fd, request + have, (int)(sizeof(request) - have - 1), 0);
        if (n <= 0) break;
        have += (size_t)n;
        request[have] = 0;
        char *end = strstr(request, "\r\n\r\n");
        if (!end) continue;
        if (!respond(p, request)) break;
        have = 0;
    }
#ifndef _WIN32
    if (p->ssl) SSL_shutdown(p->ssl);
done:
    SSL_free(p->ssl);
#endif
    close_fd(p->fd);
    return NULL;
}

static void *server_main(void *arg)
{
    Server *s = arg;
    while (!atomic_load(&s->stopping)) {
        TestFd fd = accept(s->listener, NULL, NULL);
        if (fd == BAD_FD) break;
        if (atomic_load(&s->stopping)) { close_fd(fd); break; }
        assert(s->count < MAX_PEERS);
        Peer *p = &s->peers[s->count++];
        p->server = s;
        p->fd = fd;
        atomic_fetch_add(&s->accepts, 1);
        assert(!pthread_create(&p->thread, NULL, peer_main, p));
    }
    for (unsigned i = 0; i < s->count; i++) assert(!pthread_join(s->peers[i].thread, NULL));
    return NULL;
}

static void server_start(Server *s)
{
    s->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(s->listener != BAD_FD);
    assert(!bind(s->listener, (struct sockaddr *)&local, sizeof(local)));
    assert(!listen(s->listener, 64));
    socklen_t len = sizeof(local);
    assert(!getsockname(s->listener, (struct sockaddr *)&local, &len));
    s->port = ntohs(local.sin_port);
    assert(!pthread_create(&s->thread, NULL, server_main, s));
}

static void server_stop(Server *s)
{
    atomic_store(&s->stopping, true);
    TestFd wake = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_port = htons(s->port),
                                .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(wake != BAD_FD && !connect(wake, (struct sockaddr *)&local, sizeof(local)));
    close_fd(wake);
    assert(!pthread_join(s->thread, NULL));
    close_fd(s->listener);
}

static HttpError get(Http *h, unsigned port, const char *address, const char *path,
                     HttpRequest req, HttpResponse *res)
{
    char url[256];
    snprintf(url, sizeof(url), "%s:%u%s", address, port, path);
    req.url = url;
    return http_fetch(h, &req, res);
}

static HttpResponse expect(Http *h, Server *s, const char *base, const char *path,
                           HttpRequest req, HttpError error, int status, const char *body)
{
    HttpResponse res;
    HttpError actual = get(h, s->port, base, path, req, &res);
    if (error != actual || (status && status != res.status))
        fprintf(stderr, "%s: expected %d/%d, got %d/%d\n", path, error, status, actual, res.status);
    assert(error == actual && res.error == error && (!status || res.status == status));
    assert(!body || (res.body.n == strlen(body) && (!res.body.n || !strcmp(res.body.p, body))));
    buf_free(&res.body);
    tests++;
    return res;
}

typedef struct Client {
    Http *http;
    Server *server;
    const char *base, *path;
    Cancel *cancel;
    HttpError error;
} Client;

static void *client(void *arg)
{
    Client *c = arg;
    HttpResponse res;
    c->error = get(c->http, c->server->port, c->base, c->path,
                   (HttpRequest){.cancel = c->cancel}, &res);
    if (!c->error) assert(res.status == 200 && res.body.n == 2);
    buf_free(&res.body);
    return NULL;
}

static void parallel(Http *h, Server *s, const char *base)
{
    pthread_t threads[CLIENTS];
    Client clients[CLIENTS];
    for (int i = 0; i < CLIENTS; i++) {
        clients[i] = (Client){.http = h, .server = s, .base = base, .path = "/ticket"};
        assert(!pthread_create(&threads[i], NULL, client, &clients[i]));
    }
    for (int i = 0; i < CLIENTS; i++) {
        assert(!pthread_join(threads[i], NULL) && !clients[i].error);
        tests++;
    }
}

static void cancel_request(Http *h, Server *s, const char *base, const char *path)
{
    atomic_store(&s->slow, false);
    Cancel cancel = {0};
    Client c = {.http = h, .server = s, .base = base, .path = path, .cancel = &cancel};
    pthread_t t;
    assert(!pthread_create(&t, NULL, client, &c));
    u64 limit = now_ns() + 2000000000;
    while (!atomic_load(&s->slow) && now_ns() < limit) sleep_ns(1000000);
    assert(atomic_load(&s->slow));
    u64 start = now_ns();
    atomic_store(&cancel.stop, true);
    assert(!pthread_join(t, NULL) && c.error == HTTP_CANCELLED);
    double ms = (now_ns() - start) / 1e6;
    printf("Cancel %s %.2f ms\n", path, ms);
    assert(ms < 100);
    tests++;
}

#ifdef PIPE_TEST_WRAP_DNS
static atomic_bool resolver_entered, resolver_release;

int __real_getaddrinfo(const char *, const char *, const struct addrinfo *, struct addrinfo **);
int __wrap_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                       struct addrinfo **result)
{
    if (!strcmp(node, "resolver.test")) {
        atomic_store(&resolver_entered, true);
        while (!atomic_load(&resolver_release)) sleep_ns(1000000);
        return EAI_NONAME;
    }
    return __real_getaddrinfo(node, service, hints, result);
}

static void blocked_dns(Http *h, Server *s)
{
    Cancel cancel = {0};
    Client c = {.http = h, .server = s, .base = "http://resolver.test", .path = "/", .cancel = &cancel};
    pthread_t t;
    assert(!pthread_create(&t, NULL, client, &c));
    u64 limit = now_ns() + 2000000000;
    while (!atomic_load(&resolver_entered) && now_ns() < limit) sleep_ns(1000000);
    assert(atomic_load(&resolver_entered));
    u64 start = now_ns();
    atomic_store(&cancel.stop, true);
    assert(!pthread_join(t, NULL) && c.error == HTTP_CANCELLED);
    double ms = (now_ns() - start) / 1e6;
    printf("Cancel DNS %.2f ms\n", ms);
    assert(ms < 100);
    atomic_store(&resolver_release, true);
    tests++;
}
#endif

static bool count_bytes(void *ctx, const u8 *p, size_t n)
{
    assert(n && p[0] == 'b' && p[n - 1] == 'b');
    *(size_t *)ctx += n;
    return true;
}

int main(int argc, char **argv)
{
#ifndef _WIN32
    assert(argc == 4);
    signal(SIGPIPE, SIG_IGN);
#else
    (void)argc;
    (void)argv;
    WSADATA data;
    assert(!WSAStartup(MAKEWORD(2, 2), &data));
#endif
    SET_ENV("http_proxy", "");
    SET_ENV("https_proxy", "");
    SET_ENV("no_proxy", "");
    Server plain = {0}, other = {0};
    server_start(&other);
    plain.other_port = other.port;
    server_start(&plain);
    Http *h = http_new(NULL);
    assert(h);
    const char *base = "http://127.0.0.1";
    HttpRequest req = {0};
    expect(h, &plain, base, "/", req, HTTP_OK, 200, "ok");
    expect(h, &plain, base, "/", (HttpRequest){.method = "HEAD"}, HTTP_OK, 200, "");
    assert(atomic_load(&plain.accepts) == 1);
    expect(h, &plain, base, "/stale", req, HTTP_OK, 200, "ok");
    expect(h, &plain, base, "/", req, HTTP_OK, 200, "ok");
    assert(atomic_load(&plain.accepts) == 2);
    expect(h, &plain, base, "/stale", req, HTTP_OK, 200, "ok");
    HttpResponse stale;
    HttpError dropped = get(h, plain.port, base, "/reject", (HttpRequest){.method = "POST"}, &stale);
    assert(dropped == HTTP_PROTOCOL || dropped == HTTP_CONNECT);
    buf_free(&stale.body);
    tests++;
    assert(atomic_load(&plain.accepts) == 2);
    const char *bad[] = {"/short", "/conflict", "/overflow", "/fold", "/oversized",
                         "/brokenchunk", "/trailer", "/mismatch", "/loop"};
    for (int i = 0; i < COUNT(bad); i++) expect(h, &plain, base, bad[i], req, HTTP_PROTOCOL, 0, NULL);
    expect(h, &plain, base, "/chunk", req, HTTP_OK, 200, "abcde");
    expect(h, &plain, base, "/bare", req, HTTP_OK, 200, "ok");
    expect(h, &plain, base, "/close", req, HTTP_OK, 200, "ab");
    expect(h, &plain, base, "/empty", req, HTTP_OK, 204, "");
    expect(h, &plain, base, "/unmodified", req, HTTP_OK, 304, "");
    expect(h, &plain, base, "/chunk", (HttpRequest){.max_body = 3}, HTTP_TOO_BIG, 200, NULL);
    req = (HttpRequest){.range_from = 3, .range_to = 5};
    assert(expect(h, &plain, base, "/range", req, HTTP_OK, 206, "def").total == 10);
    expect(h, &plain, base, "/range-ignored", req, HTTP_OK, 200, "ok");
    assert(expect(h, &plain, base, "/unsatisfied", req, HTTP_OK, 416, "").total == 10);
    HttpResponse redirect = expect(h, &plain, base, "/dir/redirect", (HttpRequest){0}, HTTP_OK, 200, "ok");
    assert(strstr(redirect.final_url, "/okay?x=%2F") && !strchr(redirect.final_url, '#'));
    expect(h, &plain, base, "/cross", (HttpRequest){.headers = "Authorization: local\r\nCookie: local\r\n"},
           HTTP_OK, 200, "ok");
    expect(h, &plain, base, "/agent", (HttpRequest){.headers = "User-Agent: fixture\r\nAccept-Encoding: gzip\r\n"},
           HTTP_OK, 200, "ok");
    expect(h, &plain, base, "/", (HttpRequest){.headers = "X-Test: bad\nvalue\r\n"}, HTTP_PROTOCOL, 0, NULL);
    expect(h, &plain, "http://user@127.0.0.1", "/", (HttpRequest){0}, HTTP_PROTOCOL, 0, NULL);
    expect(h, &plain, base, "/%0Z", (HttpRequest){0}, HTTP_PROTOCOL, 0, NULL);
    expect(h, &plain, base, "/slow", (HttpRequest){.timeout_ms = 35}, HTTP_TIMEOUT, 0, NULL);
    cancel_request(h, &plain, base, "/slow");
    cancel_request(h, &plain, base, "/slowbody");
#ifdef PIPE_TEST_WRAP_DNS
    blocked_dns(h, &plain);
#endif
#ifndef _WIN32
    Server tls = {.other_port = plain.port};
    tls.tls = SSL_CTX_new(TLS_server_method());
    assert(tls.tls && SSL_CTX_set_min_proto_version(tls.tls, TLS1_3_VERSION));
    assert(SSL_CTX_use_certificate_chain_file(tls.tls, argv[2]) == 1);
    assert(SSL_CTX_use_PrivateKey_file(tls.tls, argv[3], SSL_FILETYPE_PEM) == 1);
    server_start(&tls);
    const char *secure = "https://localhost";
    expect(h, &tls, secure, "/", (HttpRequest){0}, HTTP_TLS, 0, NULL);
    http_free(h);
    h = http_new(argv[1]);
    expect(h, &tls, "https://127.0.0.1", "/", (HttpRequest){0}, HTTP_TLS, 0, NULL);
    expect(h, &tls, secure, "/ticket", (HttpRequest){0}, HTTP_OK, 200, "ok");
    expect(h, &tls, secure, "/ticket", (HttpRequest){0}, HTTP_OK, 200, "ok");
    assert(atomic_load(&tls.resumed) >= 1);
    expect(h, &tls, secure, "/downgrade", (HttpRequest){0}, HTTP_PROTOCOL, 0, NULL);
    cancel_request(h, &tls, secure, "/slowbody");
    parallel(h, &tls, secure);
#else
    parallel(h, &plain, base);
#endif
    Server *bench = &plain;
#ifndef _WIN32
    bench = &tls;
    base = secure;
#endif
    char url[256];
    snprintf(url, sizeof(url), "%s:%u/bulk", base, bench->port);
    size_t bytes = 0;
    u64 start = now_ns();
    HttpResponse result;
    assert(!http_stream(h, &(HttpRequest){.url = url}, &result, count_bytes, &bytes));
    assert(bytes == BULK_BYTES);
    printf("Stream %zu bytes at %.1f MB/s\n", bytes, bytes * 1000.0 / (now_ns() - start));
    tests++;
    http_free(h);
#ifndef _WIN32
    server_stop(&tls);
    SSL_CTX_free(tls.tls);
    Server tls12 = {0};
    tls12.tls = SSL_CTX_new(TLS_server_method());
    assert(tls12.tls && SSL_CTX_set_max_proto_version(tls12.tls, TLS1_2_VERSION));
    assert(SSL_CTX_use_certificate_chain_file(tls12.tls, argv[2]) == 1);
    assert(SSL_CTX_use_PrivateKey_file(tls12.tls, argv[3], SSL_FILETYPE_PEM) == 1);
    server_start(&tls12);
    h = http_new(argv[1]);
    expect(h, &tls12, secure, "/ticket", (HttpRequest){0}, HTTP_OK, 200, "ok");
    expect(h, &tls12, secure, "/ticket", (HttpRequest){0}, HTTP_OK, 200, "ok");
    assert(atomic_load(&tls12.resumed) >= 1);
    http_free(h);
    server_stop(&tls12);
    SSL_CTX_free(tls12.tls);
#endif
    server_stop(&plain);
    server_stop(&other);
#ifdef _WIN32
    WSACleanup();
#endif
    printf("%u HTTP cases passed\n", tests);
    return 0;
}
