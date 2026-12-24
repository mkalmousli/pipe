// Fatal allocation helpers and reusable arena blocks.
#include <stdio.h>
#include "base.h"

#include <stdlib.h>

struct ArenaBlock {
    struct ArenaBlock *next;
    size_t cap, used;
    unsigned char data[];
};

static _Noreturn void allocation_failed(void)
{
    fputs("pipe: allocation failed or size overflow\n", stderr);
    abort();
}

void *xalloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p)
        allocation_failed();
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q)
        allocation_failed();
    return q;
}

size_t mul_size(size_t a, size_t b)
{
    if (b && a > SIZE_MAX / b)
        allocation_failed();
    return a * b;
}

char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    return memcpy(xalloc(n), s, n);
}

static unsigned char *block_start(struct ArenaBlock *b)
{
    size_t padding = (16 - (uintptr_t)b->data % 16) % 16;
    return b->data + padding;
}

void *arena_alloc(Arena *a, size_t n)
{
    if (!n)
        n = 1;
    if (n > SIZE_MAX - 15)
        allocation_failed();
    size_t aligned = (n + 15) & ~(size_t)15;
    struct ArenaBlock *b = a->head;
    if (!b || aligned > b->cap - b->used) {
        size_t cap = MAX(aligned, (size_t)4096);
        if (cap > SIZE_MAX - sizeof(*b) - 15 || cap > SIZE_MAX - a->total)
            allocation_failed();
        b = xalloc(sizeof(*b) + 15 + cap);
        b->next = a->head;
        b->cap = cap;
        a->head = b;
        a->total += cap;
    }
    void *p = block_start(b) + b->used;
    b->used += aligned;
    memset(p, 0, n);
    return p;
}

static void free_blocks(struct ArenaBlock *b)
{
    while (b) {
        struct ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
}

void arena_reset(Arena *a)
{
    struct ArenaBlock *b = a->head;
    if (b) {
        free_blocks(b->next);
        b->next = NULL;
        b->used = 0;
        a->total = b->cap;
    }
}

void arena_free(Arena *a)
{
    free_blocks(a->head);
    *a = (Arena){0};
}
