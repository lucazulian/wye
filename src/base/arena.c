#include "base/arena.h"

#include <stdio.h>
#include <stdlib.h>

#ifdef WYE_ASAN
#include <sanitizer/asan_interface.h>
#define POISON(p, n) ASAN_POISON_MEMORY_REGION((p), (n))
#define UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION((p), (n))
#else
#define POISON(p, n) ((void)(p), (void)(n))
#define UNPOISON(p, n) ((void)(p), (void)(n))
#endif

static char g_panic_message[512];

const char *wye_panic_message(void) {
    return g_panic_message;
}

void wye_panic(const char *file, int line, const char *msg) {
    snprintf(g_panic_message, sizeof g_panic_message, "%s:%d: %s", file, line, msg);
    fprintf(stderr, "%s:%d: assertion failed: %s\n", file, line, msg);
    fflush(stderr);
    abort();
}

struct ArenaBlock {
    ArenaBlock *prev;
    usize cap;  // usable bytes after the header
    usize used; // bytes handed out
};

struct Arena {
    ArenaBlock *cur;
    usize block_size;
};

#define BLOCK_HEADER ALIGN_UP(sizeof(ArenaBlock), 16)
#define DEFAULT_BLOCK KB(64)

static u8 *block_data(ArenaBlock *b) {
    return (u8 *)b + BLOCK_HEADER;
}

static ArenaBlock *block_new(usize cap, ArenaBlock *prev) {
    ArenaBlock *b = malloc(BLOCK_HEADER + cap);
    ASSERT(b != NULL);
    b->prev = prev;
    b->cap = cap;
    b->used = 0;
    POISON(block_data(b), cap);
    return b;
}

static void block_free(ArenaBlock *b) {
    UNPOISON(block_data(b), b->cap);
    free(b);
}

Arena *arena_new(usize block_size) {
    if (block_size == 0) block_size = DEFAULT_BLOCK;
    ArenaBlock *b = block_new(MAX(block_size, sizeof(Arena) + 64), NULL);
    UNPOISON(block_data(b), sizeof(Arena));
    Arena *a = (Arena *)block_data(b);
    b->used = ALIGN_UP(sizeof(Arena), 16);
    a->cur = b;
    a->block_size = block_size;
    return a;
}

void arena_free(Arena *arena) {
    if (!arena) return;
    ArenaBlock *b = arena->cur;
    while (b) {
        ArenaBlock *prev = b->prev;
        block_free(b);
        b = prev;
    }
}

void *arena_push(Arena *arena, usize size, usize align) {
    ASSERT(align != 0 && (align & (align - 1)) == 0 && align <= 16);
    ArenaBlock *b = arena->cur;
    usize start = ALIGN_UP(b->used, align);
    if (start + size > b->cap) {
        usize cap = MAX(arena->block_size, size);
        b = block_new(cap, b);
        arena->cur = b;
        start = 0;
    }
    b->used = start + size;
    void *p = block_data(b) + start;
    UNPOISON(p, size);
    return p;
}

void *arena_push_zero(Arena *arena, usize size, usize align) {
    void *p = arena_push(arena, size, align);
    memset(p, 0, size);
    return p;
}

ArenaMark arena_mark(Arena *arena) {
    return (ArenaMark){arena, arena->cur, arena->cur->used};
}

void arena_reset_to(ArenaMark mark) {
    Arena *a = mark.arena;
    while (a->cur != mark.block) {
        ArenaBlock *prev = a->cur->prev;
        ASSERT(prev != NULL);
        block_free(a->cur);
        a->cur = prev;
    }
    ASSERT(mark.used <= a->cur->used);
    POISON(block_data(a->cur) + mark.used, a->cur->cap - mark.used);
    a->cur->used = mark.used;
}

void arena_clear(Arena *arena) {
    ArenaBlock *first = arena->cur;
    while (first->prev) first = first->prev;
    arena_reset_to((ArenaMark){arena, first, ALIGN_UP(sizeof(Arena), 16)});
}

usize arena_used(const Arena *arena) {
    usize total = 0;
    for (ArenaBlock *b = arena->cur; b; b = b->prev) total += b->used;
    return total - ALIGN_UP(sizeof(Arena), 16);
}

static _Thread_local Arena *t_scratch[2];

ArenaMark scratch_begin(Arena *conflict) {
    for (usize i = 0; i < ARRAY_LEN(t_scratch); i++) {
        if (!t_scratch[i]) t_scratch[i] = arena_new(0);
        if (t_scratch[i] != conflict) return arena_mark(t_scratch[i]);
    }
    ASSERT(!"no scratch arena available");
    return (ArenaMark){0};
}

void scratch_release(void) {
    for (usize i = 0; i < ARRAY_LEN(t_scratch); i++) {
        arena_free(t_scratch[i]);
        t_scratch[i] = NULL;
    }
}
