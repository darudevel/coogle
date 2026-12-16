/* arena.h - simple bump allocator for libcoogle.
 * Everything allocated from an arena is zero-initialised and freed together
 * by arena_free(). Tools never need to free individual nodes. */
#ifndef COOGLE_ARENA_H
#define COOGLE_ARENA_H

#include <stddef.h>

typedef struct ArenaBlock ArenaBlock;

typedef struct Arena {
    ArenaBlock *head;
    size_t block_size;
} Arena;

/* Initialise an arena; block_size 0 selects a sensible default. */
void arena_init(Arena *a, size_t block_size);
/* Free every block owned by the arena and reset it. */
void arena_free(Arena *a);
/* Allocate n zeroed bytes (8-byte aligned). Aborts on out-of-memory. */
void *arena_alloc(Arena *a, size_t n);
void *arena_calloc(Arena *a, size_t count, size_t size);
char *arena_strdup(Arena *a, const char *s);
char *arena_strndup(Arena *a, const char *s, size_t n);
/* printf into arena memory. */
char *arena_printf(Arena *a, const char *fmt, ...);
/* Duplicate an arbitrary byte buffer and NUL-terminate it. */
char *arena_memdup0(Arena *a, const void *data, size_t n);

#endif
