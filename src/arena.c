/* arena.c: a block arena. Each block is malloc'ed; tt_arena_free() frees all. */
#include "tagteam/util.h"

#include <stdalign.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define TT_ARENA_BLOCK 8192u
#define TT_ALIGN ((size_t)alignof(max_align_t))

struct tt_arena_block {
    tt_arena_block *next;
    size_t used;
    size_t cap;
    alignas(max_align_t) unsigned char data[];
};

static size_t align_up(size_t n) {
    return (n + TT_ALIGN - 1) & ~(TT_ALIGN - 1);
}

void *tt_arena_alloc(tt_arena *a, size_t n) {
    if (n == 0)
        n = 1;
    if (n > SIZE_MAX - TT_ALIGN - sizeof(tt_arena_block))
        return NULL;
    size_t need = align_up(n);
    tt_arena_block *b = a->head;
    if (b == NULL || b->cap - b->used < need) {
        size_t cap = need > TT_ARENA_BLOCK ? need : TT_ARENA_BLOCK;
        b = malloc(sizeof(tt_arena_block) + cap);
        if (b == NULL)
            return NULL;
        b->used = 0;
        b->cap = cap;
        /* A large block goes behind the head, so the head keeps its free space. */
        if (a->head != NULL && need > TT_ARENA_BLOCK) {
            b->next = a->head->next;
            a->head->next = b;
        } else {
            b->next = a->head;
            a->head = b;
        }
    }
    void *p = b->data + b->used;
    b->used += need;
    return p;
}

void *tt_arena_calloc(tt_arena *a, size_t count, size_t size) {
    if (size != 0 && count > SIZE_MAX / size)
        return NULL;
    void *p = tt_arena_alloc(a, count * size);
    if (p != NULL)
        memset(p, 0, count * size);
    return p;
}

char *tt_arena_strndup(tt_arena *a, const char *s, size_t n) {
    size_t len = strnlen(s, n);
    char *d = tt_arena_alloc(a, len + 1);
    if (d == NULL)
        return NULL;
    memcpy(d, s, len);
    d[len] = '\0';
    return d;
}

char *tt_arena_strdup(tt_arena *a, const char *s) {
    return tt_arena_strndup(a, s, strlen(s));
}

void tt_arena_free(tt_arena *a) {
    tt_arena_block *b = a->head;
    while (b != NULL) {
        tt_arena_block *next = b->next;
        free(b);
        b = next;
    }
    a->head = NULL;
}
