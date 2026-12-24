// Parse HTTP URLs and resolve redirect references without decoding escapes.
#include "net_internal.h"
#include <stdio.h>
#ifndef _WIN32
#include <arpa/inet.h>
#endif

static unsigned char lower(unsigned char c)
{
    return c >= 'A' && c <= 'Z' ? (unsigned char)(c + 'a' - 'A') : c;
}

bool net_eq(Str s, const char *text)
{
    if (s.n != strlen(text)) return false;
    for (size_t i = 0; i < s.n; i++)
        if (lower((unsigned char)s.p[i]) != lower((unsigned char)text[i])) return false;
    return true;
}

static bool digit(unsigned char c)
{
    return c >= '0' && c <= '9';
}

static bool alnum(unsigned char c)
{
    c = lower(c);
    return digit(c) || (c >= 'a' && c <= 'z');
}

static bool hex(unsigned char c)
{
    c = lower(c);
    return digit(c) || (c >= 'a' && c <= 'f');
}

bool net_decimal(Str s, i64 *number)
{
    i64 n = 0;
    if (!s.n) return false;
    for (size_t i = 0; i < s.n; i++) {
        unsigned char c = (unsigned char)s.p[i];
        if (!digit(c) || n > (INT64_MAX - (c - '0')) / 10) return false;
        n = n * 10 + (c - '0');
    }
    *number = n;
    return true;
}

bool net_word(Str s)
{
    if (!s.n) return false;
    for (size_t i = 0; i < s.n; i++) {
        unsigned char c = (unsigned char)s.p[i];
        if (!alnum(c) && !(c && strchr("!#$%&'*+-.^_`|~", c))) return false;
    }
    return true;
}

bool net_field(Str line, Str *name, Str *value)
{
    const char *colon = memchr(line.p, ':', line.n);
    if (!colon) return false;
    *name = (Str){line.p, (size_t)(colon - line.p)};
    if (!net_word(*name)) return false;
    const char *p = colon + 1;
    const char *end = line.p + line.n;
    for (const char *it = p; it < end; it++)
        if (((unsigned char)*it < 32 && *it != '\t') || *it == 127) return false;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t')) end--;
    *value = (Str){p, (size_t)(end - p)};
    return true;
}

static bool uri_chars(const char *p)
{
    bool fragment = false;
    for (; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '#') {
            if (fragment) return false;
            fragment = true;
        } else if (c == '%') {
            if (!hex((unsigned char)p[1]) || !hex((unsigned char)p[2])) return false;
            p += 2;
        } else if (!alnum(c) && !strchr("-._~:/?[]@!$&'()*+,;=", c)) {
            return false;
        }
    }
    return true;
}

static bool host_name(const char *p, const char *end)
{
    while (p < end) {
        const char *label = p;
        while (p < end && (alnum((unsigned char)*p) || *p == '-')) p++;
        if (p == label || p - label > 63 || *label == '-' || p[-1] == '-') return false;
        if (p < end && *p++ != '.') return false;
    }
    return true;
}

bool net_url(const char *text, NetUrl *u)
{
    if (!text || strnlen(text, NET_URL_MAX + 1) > NET_URL_MAX || !uri_chars(text)) return false;
    const char *scheme = strstr(text, "://");
    if (!scheme) return false;
    Str s = {text, (size_t)(scheme - text)};
    u->tls = net_eq(s, "https");
    if (!u->tls && !net_eq(s, "http")) return false;
    const char *authority = scheme + 3;
    const char *end = authority + strcspn(authority, "/?#");
    const char *host = authority, *host_end, *port;
    bool ipv6 = *host == '[';
    if (ipv6) {
        host++;
        host_end = memchr(host, ']', (size_t)(end - host));
        if (!host_end) return false;
        port = host_end + 1;
    } else {
        host_end = memchr(host, ':', (size_t)(end - host));
        if (!host_end) host_end = end;
        port = host_end;
    }
    size_t hn = (size_t)(host_end - host);
    if (!hn || hn >= sizeof(u->host)) return false;
    for (size_t i = 0; i < hn; i++) u->host[i] = (char)lower((unsigned char)host[i]);
    u->host[hn] = 0;
    if (ipv6) {
        struct in6_addr ip;
        if (inet_pton(AF_INET6, u->host, &ip) != 1) return false;
    } else if (!host_name(host, host_end)) {
        return false;
    }
    u->port = u->tls ? 443 : 80;
    if (port < end) {
        i64 n;
        if (*port++ != ':' || !net_decimal((Str){port, (size_t)(end - port)}, &n) ||
            n < 1 || n > 65535) return false;
        u->port = (unsigned)n;
    }
    size_t an = (size_t)(end - authority);
    if (an >= sizeof(u->authority)) return false;
    memcpy(u->authority, authority, an);
    u->authority[an] = 0;
    size_t tn = strcspn(end, "#");
    size_t prefix = *end == '/' ? 0 : 1;
    if (prefix) u->target[0] = '/';
    memcpy(u->target + prefix, end, tn);
    u->target[prefix + tn] = 0;
    int n = snprintf(u->full, sizeof(u->full), "%s://%s%s",
                     u->tls ? "https" : "http", u->authority, u->target);
    return n >= 0 && (size_t)n < sizeof(u->full);
}

// Process path segments only. An encoded dot and the query are opaque.
static void remove_dots(char *path)
{
    const char *src = path;
    char *dst = path;
    while (*src && *src != '?') {
        size_t n = 1 + strcspn(src + 1, "/?");
        bool last = !src[n] || src[n] == '?';
        if (n == 3 && !memcmp(src, "/..", 3)) {
            while (dst > path && *--dst != '/') {}
            if (last) *dst++ = '/';
        } else if (n == 2 && !memcmp(src, "/.", 2)) {
            if (last) *dst++ = '/';
        } else {
            memmove(dst, src, n);
            dst += n;
        }
        src += n;
    }
    memmove(dst, src, strlen(src) + 1);
}

bool net_redirect(const NetUrl *base, const char *loc, NetUrl *url)
{
    char full[NET_URL_MAX + 1];
    const char *scheme = base->tls ? "https" : "http";
    int n;
    if (loc[strcspn(loc, ":/?#")] == ':') {
        n = snprintf(full, sizeof(full), "%s", loc);
    } else if (loc[0] == '/' && loc[1] == '/') {
        n = snprintf(full, sizeof(full), "%s:%s", scheme, loc);
    } else {
        size_t len = strcspn(base->target, "?");
        if (*loc == '#' || !*loc) len = strlen(base->target);
        else if (*loc == '/') len = 0;
        else if (*loc != '?') while (len && base->target[len - 1] != '/') len--;
        n = snprintf(full, sizeof(full), "%s://%s%.*s%s", scheme, base->authority,
                     (int)len, base->target, loc);
    }
    if (n < 0 || (size_t)n >= sizeof(full) || !net_url(full, url)) return false;
    if (base->tls && !url->tls) return false;
    remove_dots(url->target);
    n = snprintf(url->full, sizeof(url->full), "%s://%s%s",
                 url->tls ? "https" : "http", url->authority, url->target);
    return n >= 0 && (size_t)n < sizeof(url->full);
}

bool net_same_origin(const NetUrl *a, const NetUrl *b)
{
    return a->tls == b->tls && a->port == b->port && !strcmp(a->host, b->host);
}

static bool bypass(const char *list, const NetUrl *url)
{
    if (!list) return false;
    size_t hn = strlen(url->host);
    while (*list) {
        list += strspn(list, " \t,");
        size_t n = strcspn(list, ", \t");
        Str domain = {list, n};
        list += n;
        if (net_eq(domain, "*")) return true;
        const char *colon = memchr(domain.p, ':', domain.n);
        if (colon && !memchr(colon + 1, ':', domain.n - (size_t)(colon + 1 - domain.p))) {
            i64 port;
            size_t dn = (size_t)(colon - domain.p);
            if (!net_decimal((Str){colon + 1, domain.n - dn - 1}, &port) ||
                port != url->port) continue;
            domain.n = dn;
        }
        if (domain.n && domain.p[0] == '.') { domain.p++; domain.n--; }
        if (domain.n && domain.n <= hn &&
            (domain.n == hn || url->host[hn - domain.n - 1] == '.') &&
            net_eq(domain, url->host + hn - domain.n)) return true;
    }
    return false;
}

bool net_proxy(const Http *h, const NetUrl *url, NetUrl *proxy)
{
    const char *value = h->proxy[url->tls];
    proxy->host[0] = 0;
    if (!value || bypass(h->no_proxy, url)) return true;
    return net_url(value, proxy) && !strcmp(proxy->target, "/");
}
