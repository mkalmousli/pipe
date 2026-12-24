// Non-blocking, dual-stack connection racing and cancellable readiness waits.
#include "net_internal.h"
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <netinet/in.h>
#include <unistd.h>
#endif

void net_progress(NetWait *w)
{
    w->until = now_ns() + w->window;
}

HttpError net_check(const NetWait *w)
{
    if (w->cancel && atomic_load_explicit(&w->cancel->stop, memory_order_relaxed))
        return HTTP_CANCELLED;
    return now_ns() >= w->until ? HTTP_TIMEOUT : HTTP_OK;
}

int net_poll_ms(const NetWait *w)
{
    u64 now = now_ns();
    if (now >= w->until) return 0;
    return (int)MIN(NET_POLL_MS, (w->until - now + 999999) / 1000000);
}

int net_poll(NetPoll *fds, unsigned n, int ms)
{
#ifdef _WIN32
    int r = WSAPoll(fds, n, ms);
    return r < 0 && WSAGetLastError() == WSAEINTR ? 0 : r;
#else
    int r = poll(fds, n, ms);
    return r < 0 && errno == EINTR ? 0 : r;
#endif
}

bool net_platform_init(void)
{
#ifdef _WIN32
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
    return true;
#endif
}

void net_platform_free(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

void net_close(NetFd fd)
{
    if (fd == NET_BAD) return;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static NetFd nonblocking(const struct addrinfo *ai)
{
#ifdef SOCK_CLOEXEC
    NetFd fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);
#else
#ifdef _WIN32
    NetFd fd = WSASocketW(ai->ai_family, ai->ai_socktype, ai->ai_protocol,
                          NULL, 0, WSA_FLAG_NO_HANDLE_INHERIT);
#else
    NetFd fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
#endif
#endif
    if (fd == NET_BAD) return NET_BAD;
#ifdef _WIN32
    u_long mode = 1;
    if (ioctlsocket(fd, FIONBIO, &mode)) {
        net_close(fd);
        return NET_BAD;
    }
#elif !defined(SOCK_CLOEXEC)
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
        net_close(fd);
        return NET_BAD;
    }
#endif
#ifdef SO_NOSIGPIPE
    int on = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on))) {
        net_close(fd);
        return NET_BAD;
    }
#endif
    return fd;
}

static bool connecting(void)
{
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEINTR;
#else
    return errno == EINPROGRESS || errno == EINTR || errno == EAGAIN;
#endif
}

static bool connected(NetFd fd)
{
    int error = 0;
    socklen_t len = sizeof(error);
    return !getsockopt(fd, SOL_SOCKET, SO_ERROR, (char *)&error, &len) && !error;
}

static const struct addrinfo *family(const struct addrinfo *ai, int af)
{
    while (ai && ai->ai_family != af) ai = ai->ai_next;
    return ai;
}

HttpError net_connect(Http *h, const NetUrl *url, NetWait *w, NetFd *fd)
{
    struct addrinfo *list = NULL;
    HttpError error = net_resolve(h, url, w, &list);
    if (error) return error;
    net_progress(w);
    const struct addrinfo *next[2] = {family(list, AF_INET6), family(list, AF_INET)};
    int turn = list->ai_family == AF_INET;
    NetPoll pending[8];
    unsigned count = 0;
    u64 launch = 0;
    *fd = NET_BAD;

    while ((count || next[0] || next[1]) && !(error = net_check(w))) {
        u64 now = now_ns();
        if ((next[0] || next[1]) && (!count || now >= launch)) {
            if (count == COUNT(pending)) {
                net_close(pending[0].fd);
                memmove(pending, pending + 1, (--count) * sizeof(*pending));
            }
            if (!next[turn]) turn ^= 1;
            const struct addrinfo *ai = next[turn];
            next[turn] = family(ai->ai_next, ai->ai_family);
            turn ^= 1;
            NetFd candidate = nonblocking(ai);
            if (candidate == NET_BAD) continue;
            if (!connect(candidate, ai->ai_addr, (socklen_t)ai->ai_addrlen)) {
                *fd = candidate;
                break;
            }
            if (connecting()) {
                pending[count++] = (NetPoll){.fd = candidate, .events = POLLOUT};
                launch = now + 250000000;
            } else {
                net_close(candidate);
                launch = 0;
                continue;
            }
        }
        if (!count) continue;
        int n = net_poll(pending, count, net_poll_ms(w));
        if (n < 0) { error = HTTP_CONNECT; break; }
        if (!n) continue;
        for (unsigned i = 0; i < count;) {
            if (!pending[i].revents) { i++; continue; }
            if ((pending[i].revents & POLLOUT) && connected(pending[i].fd)) {
                *fd = pending[i].fd;
                pending[i].fd = NET_BAD;
                break;
            }
            net_close(pending[i].fd);
            count--;
            memmove(pending + i, pending + i + 1, (count - i) * sizeof(*pending));
            launch = 0;
        }
        if (*fd != NET_BAD) break;
    }
    for (unsigned i = 0; i < count; i++) net_close(pending[i].fd);
    freeaddrinfo(list);
    if (*fd == NET_BAD) return error ? error : HTTP_CONNECT;
    net_progress(w);
    return HTTP_OK;
}
