// base/arena: bump allocator made of chained blocks.
//
// Lifetimes are grouped: everything pushed on an arena is released together,
// either by resetting to a mark or by freeing the arena.
#ifndef WYE_ARENA_H
#define WYE_ARENA_H

#include "base/base.h"

typedef struct Arena Arena;
typedef struct ArenaBlock ArenaBlock;

typedef struct ArenaMark {
    Arena *arena;
    ArenaBlock *block;
    usize used;
} ArenaMark;

// block_size == 0 selects the default (64 KiB). Larger requests get their own block.
Arena *arena_new(usize block_size);
void arena_free(Arena *arena);

// Memory is not initialised; arena_push_zero clears it.
void *arena_push(Arena *arena, usize size, usize align);
void *arena_push_zero(Arena *arena, usize size, usize align);

#define arena_alloc(arena, T) ((T *)arena_push_zero((arena), sizeof(T), _Alignof(T)))
#define arena_alloc_n(arena, T, n) ((T *)arena_push_zero((arena), sizeof(T) * (n), _Alignof(T)))

ArenaMark arena_mark(Arena *arena);
void arena_reset_to(ArenaMark mark);
void arena_clear(Arena *arena);

// Bytes currently handed out (for tests and diagnostics).
usize arena_used(const Arena *arena);

// Per-thread scratch arenas for temporary allocations. Pass the arena the
// caller is going to return results in (or NULL) so the two never alias.
ArenaMark scratch_begin(Arena *conflict);
#define scratch_end(mark) arena_reset_to(mark)
// Frees the calling thread's scratch arenas (call before a thread exits).
void scratch_release(void);

#endif
