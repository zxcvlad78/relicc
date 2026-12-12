#include "arena.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static size_t align_up(size_t x, size_t align) {
    return (x + align - 1) & ~(align - 1);
}

void arena_init(Arena *a, size_t default_block_size) {
    a->head = NULL;
    a->default_block_size = default_block_size ? default_block_size : 4096;
}

static ArenaBlock *arena_new_block(size_t cap) {
    ArenaBlock *b = (ArenaBlock *)malloc(sizeof(ArenaBlock) + cap);
    if (!b) return NULL;
    b->next = NULL;
    b->used = 0;
    b->cap = cap;
    return b;
}

void *arena_alloc(Arena *a, size_t size, size_t align) {
    if (align == 0) align = sizeof(void *);
    if (!a->head) {
        size_t cap = a->default_block_size;
        if (cap < size + align) cap = size + align;
        a->head = arena_new_block(cap);
        if (!a->head) return NULL;
    }
    size_t start = align_up(a->head->used, align);
    if (start + size > a->head->cap) {
        size_t cap = a->default_block_size;
        if (cap < size + align) cap = size + align;
        ArenaBlock *b = arena_new_block(cap);
        if (!b) return NULL;
        b->next = a->head;
        a->head = b;
        start = 0;
    }
    void *ptr = a->head->data + start;
    a->head->used = start + size;
    memset(ptr, 0, size);
    return ptr;
}

char *arena_strdup(Arena *a, const char *s, size_t len) {
    char *p = (char *)arena_alloc(a, len + 1, 1);
    if (!p) return NULL;
    memcpy(p, s, len);
    p[len] = '\0';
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
