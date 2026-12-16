#include "arena.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct ArenaBlock {
    ArenaBlock *next;
    size_t size;
    size_t used;
    /* payload follows, aligned to max_align_t */
    _Alignas(16) unsigned char data[];
};

#define ARENA_DEFAULT_BLOCK (64u * 1024u)
#define ARENA_ALIGN 16u

static size_t align_up(size_t n) {
    return (n + (ARENA_ALIGN - 1)) & ~(size_t)(ARENA_ALIGN - 1);
}

void arena_init(Arena *a, size_t block_size) {
    a->head = NULL;
    a->block_size = block_size ? block_size : ARENA_DEFAULT_BLOCK;
}

static ArenaBlock *arena_new_block(Arena *a, size_t min_size) {
    size_t sz = a->block_size;
    if (sz < min_size) sz = min_size;
    ArenaBlock *b = (ArenaBlock *)malloc(sizeof(ArenaBlock) + sz);
    if (!b) {
        fprintf(stderr, "coogle: out of memory (%zu bytes)\n", sz);
        abort();
    }
    b->next = a->head;
    b->size = sz;
    b->used = 0;
    memset(b->data, 0, sz);
    a->head = b;
    return b;
}

void *arena_alloc(Arena *a, size_t n) {
    if (n == 0) n = 1;
    size_t need = align_up(n);
    ArenaBlock *b = a->head;
    if (!b || b->used + need > b->size) {
        b = arena_new_block(a, need);
    }
    void *p = b->data + b->used;
    b->used += need;
    return p;
}

void *arena_calloc(Arena *a, size_t count, size_t size) {
    if (count != 0 && size > SIZE_MAX / count) {
        fprintf(stderr, "coogle: allocation overflow\n");
        abort();
    }
    return arena_alloc(a, count * size);
}

char *arena_strdup(Arena *a, const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)arena_alloc(a, n + 1);
    memcpy(p, s, n + 1);
    return p;
}

char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = (char *)arena_alloc(a, n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

char *arena_memdup0(Arena *a, const void *data, size_t n) {
    char *p = (char *)arena_alloc(a, n + 1);
    if (n) memcpy(p, data, n);
    p[n] = '\0';
    return p;
}

char *arena_printf(Arena *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return arena_strdup(a, "");
    }
    char *p = (char *)arena_alloc(a, (size_t)n + 1);
    vsnprintf(p, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return p;
}

void arena_free(Arena *a) {
    ArenaBlock *b = a->head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    a->head = NULL;
}
