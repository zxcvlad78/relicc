#ifndef RELIC_ARENA_H
#define RELIC_ARENA_H

#include <stddef.h>

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t used;
    size_t cap;
    unsigned char data[];
} ArenaBlock;

typedef struct {
    ArenaBlock *head;
    size_t default_block_size;
} Arena;

void arena_init(Arena *a, size_t default_block_size);
void *arena_alloc(Arena *a, size_t size, size_t align);
char *arena_strdup(Arena *a, const char *s, size_t len);
void arena_free(Arena *a);

#endif
