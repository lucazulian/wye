#include "predict/history.h"

#include <stdlib.h>
#include <string.h>

typedef struct Closed {
    char *path, *before, *after;
    u32 row;
} Closed;

struct History {
    Closed closed[HISTORY_MAX]; // oldest first
    u32 count;
    // The burst being typed.
    bool open;
    char *path;
    Rope before, after;
    u32 first; // rows above this one are the same in both texts
    u32 tail;  // and so are this many rows at the end
    u32 last_row;
    u64 last_ms;
};

History *history_new(void) {
    History *h = calloc(1, sizeof *h);
    ASSERT(h);
    return h;
}

static void closed_free(Closed *c) {
    free(c->path);
    free(c->before);
    free(c->after);
    *c = (Closed){0};
}

static void open_drop(History *h) {
    if (!h->open) return;
    free(h->path);
    h->path = NULL;
    rope_free(&h->before);
    rope_free(&h->after);
    h->open = false;
}

void history_free(History *h) {
    if (!h) return;
    for (u32 i = 0; i < h->count; i++) closed_free(&h->closed[i]);
    open_drop(h);
    free(h);
}

// Rows [first, count - tail) of a text with some rows around them, as whole lines.
static Str region(const Rope *rope, u32 first, u32 tail, Arena *arena, u32 *row) {
    u32 lines = rope_line_count(rope);
    u32 from = first > HISTORY_CONTEXT_ROWS ? first - HISTORY_CONTEXT_ROWS : 0;
    u32 keep = tail > HISTORY_CONTEXT_ROWS ? tail - HISTORY_CONTEXT_ROWS : 0;
    u32 to = lines > keep ? lines - keep : 0; // one past the last row
    *row = from;
    if (from >= to) return S("");
    Rope part = rope_slice(rope, rope_line_start(rope, from), rope_line_end(rope, to - 1));
    Str text = rope_to_str(&part, arena);
    rope_free(&part);
    return text;
}

// The open burst as an edit; false when it changed nothing or is too long to be of use.
static bool open_edit(const History *h, Arena *arena, HistoryEdit *out) {
    if (!h->open) return false;
    u32 first = MIN(h->first, MIN(rope_line_count(&h->before), rope_line_count(&h->after)));
    u32 row_a, row_b;
    out->before = region(&h->before, first, h->tail, arena, &row_a);
    out->after = region(&h->after, first, h->tail, arena, &row_b);
    out->row = row_a;
    out->path = str_dup(arena, str_from_cstr(h->path));
    if (str_eq(out->before, out->after)) return false;
    return out->before.len <= HISTORY_MAX_BYTES && out->after.len <= HISTORY_MAX_BYTES;
}

void history_break(History *h) {
    if (!h->open) return;
    ArenaMark scratch = scratch_begin(NULL);
    HistoryEdit e;
    if (open_edit(h, scratch.arena, &e)) {
        if (h->count == HISTORY_MAX) {
            closed_free(&h->closed[0]);
            memmove(h->closed, h->closed + 1, (HISTORY_MAX - 1) * sizeof(Closed));
            h->count--;
        }
        Closed *c = &h->closed[h->count++];
        c->path = strdup(h->path);
        c->before = strndup(e.before.ptr ? e.before.ptr : "", e.before.len);
        c->after = strndup(e.after.ptr ? e.after.ptr : "", e.after.len);
        c->row = e.row;
        ASSERT(c->path && c->before && c->after);
    }
    scratch_end(scratch);
    open_drop(h);
}

void history_tick(History *h, u64 now_ms) {
    if (h->open && now_ms >= h->last_ms + HISTORY_IDLE_MS) history_break(h);
}

void history_forget(History *h, Str path) {
    if (h->open && str_eq(str_from_cstr(h->path), path)) open_drop(h);
}

void history_edit(History *h, Str path, const Rope *before, const Rope *after, u32 first_row,
                  u32 last_row, u64 now_ms) {
    u32 lines = rope_line_count(after);
    last_row = MAX(last_row, first_row);
    u32 tail = lines > last_row + 1 ? lines - last_row - 1 : 0;
    bool far = h->open && (first_row > h->last_row + HISTORY_FAR_ROWS ||
                           h->last_row > first_row + HISTORY_FAR_ROWS);
    if (h->open && (far || !str_eq(str_from_cstr(h->path), path) ||
                    now_ms >= h->last_ms + HISTORY_IDLE_MS))
        history_break(h);
    if (!h->open) {
        h->open = true;
        h->path = strndup(path.ptr ? path.ptr : "", path.len);
        ASSERT(h->path);
        h->before = rope_clone(before);
        h->after = rope_clone(after);
        h->first = first_row;
        h->tail = tail;
    } else {
        rope_free(&h->after);
        h->after = rope_clone(after);
        h->first = MIN(h->first, first_row);
        h->tail = MIN(h->tail, tail);
    }
    h->last_row = first_row;
    h->last_ms = now_ms;
}

u32 history_edits(const History *h, Arena *arena, HistoryEdit *out, u32 max) {
    u32 n = 0;
    HistoryEdit open;
    bool has_open = open_edit(h, arena, &open);
    u32 room = max > (has_open ? 1u : 0u) ? max - (has_open ? 1 : 0) : 0;
    u32 skip = h->count > room ? h->count - room : 0;
    for (u32 i = skip; i < h->count && n < max; i++) {
        const Closed *c = &h->closed[i];
        out[n++] = (HistoryEdit){str_dup(arena, str_from_cstr(c->path)),
                                 str_dup(arena, str_from_cstr(c->before)),
                                 str_dup(arena, str_from_cstr(c->after)), c->row};
    }
    if (has_open && n < max) out[n++] = open;
    return n;
}

const Rope *history_before(const History *h, Str path) {
    return h->open && str_eq(str_from_cstr(h->path), path) ? &h->before : NULL;
}
