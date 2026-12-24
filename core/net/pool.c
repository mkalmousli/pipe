// Only idle connections live in the pool. Checked-out connections have one owner.
#include "net_internal.h"

bool net_key_equal(const NetKey *a, const NetKey *b)
{
    return a->tls == b->tls && a->port == b->port && a->proxy_tls == b->proxy_tls &&
           !strcmp(a->host, b->host) && !strcmp(a->proxy, b->proxy);
}

NetConn *net_pool_take(Http *h, const NetKey *key)
{
    NetConn *expired[NET_POOL];
    int count = 0, best = -1;
    pthread_mutex_lock(&h->pool_lock);
    u64 now = now_ns();
    for (int i = 0; i < NET_POOL; i++) {
        NetConn *c = h->pool[i];
        if (!c) continue;
        if (now - c->idle >= NET_IDLE_MS * 1000000ULL) {
            expired[count++] = c;
            h->pool[i] = NULL;
        } else if (net_key_equal(key, &c->key) && (best < 0 || c->idle > h->pool[best]->idle)) {
            best = i;
        }
    }
    NetConn *result = best < 0 ? NULL : h->pool[best];
    if (result) h->pool[best] = NULL;
    pthread_mutex_unlock(&h->pool_lock);
    for (int i = 0; i < count; i++) net_conn_free(expired[i]);
    return result;
}

void net_pool_put(Http *h, NetConn *c)
{
    int first_empty = -1, oldest = -1, origin_oldest = -1, count = 0;
    pthread_mutex_lock(&h->pool_lock);
    c->idle = now_ns();
    c->active = NULL;
    for (int i = 0; i < NET_POOL; i++) {
        NetConn *old = h->pool[i];
        if (!old) {
            if (first_empty < 0) first_empty = i;
            continue;
        }
        if (oldest < 0 || old->idle < h->pool[oldest]->idle) oldest = i;
        if (net_key_equal(&c->key, &old->key)) {
            count++;
            if (origin_oldest < 0 || old->idle < h->pool[origin_oldest]->idle) origin_oldest = i;
        }
    }
    int slot = count >= NET_PER_ORIGIN ? origin_oldest : first_empty >= 0 ? first_empty : oldest;
    NetConn *old = h->pool[slot];
    h->pool[slot] = c;
    pthread_mutex_unlock(&h->pool_lock);
    net_conn_free(old);
}
