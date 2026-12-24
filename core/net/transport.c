// Wrap socket readiness and verified TLS, including TLS inside a CONNECT tunnel.
#include "net_internal.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <mbedtls/gcm.h>
#include <mbedtls/net_sockets.h>
#include <psa/crypto.h>

static int tls_random(void *ctx, unsigned char *p, size_t n)
{
    (void)ctx;
    return random_bytes(p, n) ? 0 : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *ctx,
                                            uint8_t *p, size_t n, size_t *written)
{
    (void)ctx;
    *written = 0;
    if (!random_bytes(p, n)) return PSA_ERROR_INSUFFICIENT_ENTROPY;
    *written = n;
    return PSA_SUCCESS;
}

void net_tls_init(Http *h, const char *extra)
{
    static const uint16_t groups[] = {
        MBEDTLS_SSL_IANA_TLS_GROUP_X25519, MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
        MBEDTLS_SSL_IANA_TLS_GROUP_SECP384R1, 0
    };
    static const int suites[] = {
        MBEDTLS_TLS1_3_AES_128_GCM_SHA256, MBEDTLS_TLS1_3_AES_256_GCM_SHA384,
        MBEDTLS_TLS1_3_CHACHA20_POLY1305_SHA256,
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
        MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256, 0
    };
    mbedtls_x509_crt_init(&h->roots);
    mbedtls_ssl_config_init(&h->tls);
    net_roots(&h->roots);
    if (extra) {
        // A bundle may hold a few certificates of a kind we do not support (r > 0): the others still count.
        // A missing or unreadable file leaves the system's roots, which is no less safe.
        int r = mbedtls_x509_crt_parse_file(&h->roots, extra);
        if (r) LOGW(r > 0 ? "%d extra root certificates skipped" : "extra root certificates not loaded (%d)", r);
    }
    if (!h->roots.raw.p || psa_crypto_init() != PSA_SUCCESS) return;
    h->psa_ready = true;
    if (mbedtls_ssl_config_defaults(&h->tls, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT)) return;
    mbedtls_ssl_conf_authmode(&h->tls, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&h->tls, &h->roots, NULL);
    mbedtls_ssl_conf_rng(&h->tls, tls_random, NULL);
    mbedtls_ssl_conf_min_tls_version(&h->tls, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&h->tls, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_groups(&h->tls, groups);
    mbedtls_ssl_conf_ciphersuites(&h->tls, suites);
    mbedtls_ssl_conf_session_tickets(&h->tls, MBEDTLS_SSL_SESSION_TICKETS_ENABLED);
    mbedtls_ssl_conf_tls13_enable_signal_new_session_tickets(
        &h->tls, MBEDTLS_SSL_TLS1_3_SIGNAL_NEW_SESSION_TICKETS_ENABLED);
    // Resolve the vendor's CPU feature cache before any worker uses AES-GCM.
    mbedtls_gcm_context gcm;
    const unsigned char probe[16] = {0};
    mbedtls_gcm_init(&gcm);
    h->tls_ready = !mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, probe, 128);
    mbedtls_gcm_free(&gcm);
}

void net_tls_free(Http *h)
{
    mbedtls_ssl_config_free(&h->tls);
    mbedtls_x509_crt_free(&h->roots);
    // The core links a private mbedTLS instance and owns one Http.
    if (h->psa_ready) mbedtls_psa_crypto_free();
}

static int socket_error(bool writing)
{
#ifdef _WIN32
    int e = WSAGetLastError();
    if (e == WSAEWOULDBLOCK || e == WSAEINTR)
#else
    int e = errno;
    if (e == EAGAIN || e == EWOULDBLOCK || e == EINTR)
#endif
        return writing ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_WANT_READ;
    return MBEDTLS_ERR_NET_CONN_RESET;
}

static int socket_send(void *ctx, const unsigned char *p, size_t n)
{
    NetConn *c = ctx;
    if (net_check(c->active)) return MBEDTLS_ERR_SSL_TIMEOUT;
#ifdef _WIN32
    int r = send(c->fd, (const char *)p, (int)MIN(n, INT_MAX), 0);
#else
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    int r = (int)send(c->fd, p, MIN(n, INT_MAX), flags);
#endif
    if (r > 0) net_progress(c->active);
    return r < 0 ? socket_error(true) : r;
}

static int socket_recv(void *ctx, unsigned char *p, size_t n)
{
    NetConn *c = ctx;
    if (net_check(c->active)) return MBEDTLS_ERR_SSL_TIMEOUT;
#ifdef _WIN32
    int r = recv(c->fd, (char *)p, (int)MIN(n, INT_MAX), 0);
#else
    int r = (int)recv(c->fd, p, MIN(n, INT_MAX), 0);
#endif
    if (r > 0) net_progress(c->active);
    return r < 0 ? socket_error(false) : r;
}

static int tunnel_send(void *ctx, const unsigned char *p, size_t n)
{
    NetConn *c = ctx;
    int r = mbedtls_ssl_write(&c->outer, p, n);
    if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return MBEDTLS_ERR_NET_CONN_RESET;
    return r;
}

static int tunnel_recv(void *ctx, unsigned char *p, size_t n)
{
    NetConn *c = ctx;
    int r;
    do {
        if (net_check(c->active)) return MBEDTLS_ERR_SSL_TIMEOUT;
        r = mbedtls_ssl_read(&c->outer, p, n);
    } while (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET);
    if (!r || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return MBEDTLS_ERR_NET_CONN_RESET;
    return r;
}

static bool wants_io(int r)
{
    return r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static HttpError wait_io(NetConn *c, NetWait *w, int want)
{
    NetPoll p = {.fd = c->fd, .events = want == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT};
    HttpError error;
    while (!(error = net_check(w))) {
        int n = net_poll(&p, 1, net_poll_ms(w));
        if (n < 0) return HTTP_CONNECT;
        if (n > 0) return HTTP_OK;
    }
    return error;
}

static void save_ticket(Http *h, const NetConn *c, const mbedtls_ssl_context *ssl)
{
    if (ssl != &c->inner) return;
    mbedtls_ssl_session session;
    mbedtls_ssl_session_init(&session);
    if (!mbedtls_ssl_get_session(ssl, &session)) {
        u64 now = now_ns();
        pthread_mutex_lock(&h->pool_lock);
        int slot = 0;
        for (int i = 0; i < NET_TICKETS; i++) {
            if (h->tickets[i].expires && net_key_equal(&c->key, &h->tickets[i].key)) {
                slot = i;
                break;
            }
            if (h->tickets[i].expires < h->tickets[slot].expires) slot = i;
        }
        NetTicket old = h->tickets[slot];
        h->tickets[slot] = (NetTicket){c->key, session, now + 600000000000ULL};
        pthread_mutex_unlock(&h->pool_lock);
        session = old.session;
    }
    mbedtls_ssl_session_free(&session);
}

static void load_ticket(Http *h, const NetConn *c, mbedtls_ssl_context *ssl)
{
    mbedtls_ssl_session session;
    mbedtls_ssl_session_init(&session);
    u64 now = now_ns();
    bool found = false;
    pthread_mutex_lock(&h->pool_lock);
    for (int i = 0; i < NET_TICKETS; i++) {
        NetTicket *t = &h->tickets[i];
        if (t->expires > now && net_key_equal(&c->key, &t->key)) {
            session = t->session;
            found = true;
            memset(t, 0, sizeof(*t));
            break;
        }
    }
    pthread_mutex_unlock(&h->pool_lock);
    if (found)
        mbedtls_ssl_set_session(ssl, &session);
    mbedtls_ssl_session_free(&session);
}

HttpError net_handshake(Http *h, NetConn *c, const NetUrl *url, bool proxy, NetWait *w)
{
    if (!h->tls_ready) return HTTP_TLS;
    mbedtls_ssl_context *ssl = proxy ? &c->outer : &c->inner;
    if (mbedtls_ssl_setup(ssl, &h->tls) || mbedtls_ssl_set_hostname(ssl, url->host)) return HTTP_TLS;
    bool tunnel = !proxy && c->outer_tls;
    mbedtls_ssl_set_bio(ssl, c, tunnel ? tunnel_send : socket_send,
                        tunnel ? tunnel_recv : socket_recv, NULL);
    if (!proxy) load_ticket(h, c, ssl);
    c->active = w;
    HttpError error;
    while (!(error = net_check(w))) {
        int r = mbedtls_ssl_handshake(ssl);
        if (!r) {
            if (mbedtls_ssl_get_verify_result(ssl)) return HTTP_TLS;
            if (proxy) c->outer_tls = true;
            else c->inner_tls = true;
            if (!proxy && mbedtls_ssl_get_version_number(ssl) == MBEDTLS_SSL_VERSION_TLS1_2)
                save_ticket(h, c, ssl);
            net_progress(w);
            return HTTP_OK;
        }
        if (!wants_io(r)) {
            error = net_check(w);
            return error ? error : HTTP_TLS;
        }
        error = wait_io(c, w, r);
        if (error) return error;
    }
    return error;
}

static mbedtls_ssl_context *top_layer(NetConn *c)
{
    if (c->inner_tls) return &c->inner;
    if (c->outer_tls) return &c->outer;
    return NULL;
}

HttpError net_send(NetConn *c, NetWait *w, const void *buf, size_t n, bool *dead)
{
    const unsigned char *p = buf;
    mbedtls_ssl_context *ssl = top_layer(c);
    c->active = w;
    while (n) {
        HttpError error = net_check(w);
        if (error) return error;
        size_t len = MIN(n, NET_BLOCK);
        int r = ssl ? mbedtls_ssl_write(ssl, p, len) : socket_send(c, p, len);
        if (r > 0) {
            p += r;
            n -= (size_t)r;
            net_progress(w);
        } else if (wants_io(r)) {
            error = wait_io(c, w, r);
            if (error) return error;
        } else {
            *dead = !r || r == MBEDTLS_ERR_NET_CONN_RESET || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
            error = net_check(w);
            return error ? error : (*dead || !ssl ? HTTP_CONNECT : HTTP_TLS);
        }
    }
    return HTTP_OK;
}

HttpError net_fill(NetReader *r)
{
    NetConn *c = r->conn;
    mbedtls_ssl_context *ssl = top_layer(c);
    c->active = r->wait;
    r->pos = r->end = 0;
    for (;;) {
        HttpError error = net_check(r->wait);
        if (error) return error;
        int n = ssl ? mbedtls_ssl_read(ssl, (u8 *)r->data, sizeof(r->data))
                    : socket_recv(c, (u8 *)r->data, sizeof(r->data));
        if (n > 0) {
            r->end = (size_t)n;
            r->seen = true;
            net_progress(r->wait);
            return HTTP_OK;
        }
        if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
            save_ticket(r->http, c, ssl);
        } else if (wants_io(n)) {
            error = wait_io(c, r->wait, n);
            if (error) return error;
        } else {
            r->dead = !n || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || n == MBEDTLS_ERR_NET_CONN_RESET;
            if ((!ssl && !n) || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return HTTP_OK;
            error = net_check(r->wait);
            if (error) return error;
            if (ssl && !n) return HTTP_PROTOCOL;
            return r->dead || !ssl ? HTTP_CONNECT : HTTP_TLS;
        }
    }
}

void net_conn_free(NetConn *c)
{
    if (!c) return;
    net_close(c->fd);
    mbedtls_ssl_free(&c->inner);
    mbedtls_ssl_free(&c->outer);
    free(c);
}
