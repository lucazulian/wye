#include "workspace/bookmarks.h"

#include "base/json.h"
#include "text/rope.h"

#include <stdlib.h>
#include <string.h>

// The row a bookmark is on now: its anchor's, while its file is open.
static u32 row_of(const Bookmark *m) {
    if (!m->buf) return m->row;
    const Rope *text = buf_text(m->buf);
    return rope_offset_to_point(text, buf_anchor_offset(m->buf, m->anchor)).row;
}

// The anchor at the start of a row; past the end, at the end, which is on the last row.
static Anchor anchor_at_row(const Buffer *buf, u32 row) {
    // Right bias: Enter at the start of the line pushes the bookmark down with its text.
    return buf_anchor_at(buf, rope_line_start(buf_text(buf), row), BIAS_RIGHT);
}

static void remove_at(Bookmarks *b, usize i) {
    free(b->items.items[i].path); // mutate: ignore (a leak: LeakSanitizer sees it on Linux)
    array_remove(&b->items, i);
}

void bookmarks_free(Bookmarks *b) {
    for (usize i = 0; i < b->items.len; i++) // mutate: ignore (leaks, as in remove_at)
        free(b->items.items[i].path);
    array_free(&b->items); // mutate: ignore (the same)
}

void bookmarks_attach(Bookmarks *b, const char *path, const Buffer *buf) {
    for (usize i = 0; i < b->items.len; i++) {
        Bookmark *m = &b->items.items[i];
        if (m->buf == buf || strcmp(m->path, path)) continue;
        m->buf = buf;
        m->anchor = anchor_at_row(buf, m->row);
    }
}

// Whether a bookmark before the i-th is on the same row of the same file.
static bool row_taken_before(const Bookmarks *b, usize i) {
    const Bookmark *m = &b->items.items[i];
    for (usize k = 0; k < i; k++)
        if (b->items.items[k].row == m->row && !strcmp(b->items.items[k].path, m->path))
            return true;
    return false;
}

// Two bookmarks on one row of a file: the later goes.
static void merge_rows(Bookmarks *b) {
    for (usize i = b->items.len; i-- > 0;) { // mutate: ignore (the first has no row before it)
        if (!row_taken_before(b, i)) continue;
        remove_at(b, i);
        b->serial++; // mutate: ignore (any change will do)
    }
}

void bookmarks_detach(Bookmarks *b, const Buffer *buf) {
    for (usize i = 0; i < b->items.len; i++) { // mutate: ignore (one past the end reads spare room)
        Bookmark *m = &b->items.items[i];
        if (m->buf != buf) continue;
        m->row = row_of(m);
        m->buf = NULL;
    }
    merge_rows(b);
}

void bookmarks_refresh(Bookmarks *b) {
    for (usize i = 0; i < b->items.len; i++) b->items.items[i].row = row_of(&b->items.items[i]);
}

bool bookmarks_has(const Bookmarks *b, const char *path, u32 row) {
    for (usize i = 0; i < b->items.len; i++)
        if (row_of(&b->items.items[i]) == row && !strcmp(b->items.items[i].path, path)) return true;
    return false;
}

bool bookmarks_toggle(Bookmarks *b, const char *path, const Buffer *buf, u32 row) {
    b->serial++; // mutate: ignore (any change will do)
    bool removed = false;
    for (usize i = b->items.len; i-- > 0;) {
        if (row_of(&b->items.items[i]) != row || strcmp(b->items.items[i].path, path)) continue;
        remove_at(b, i);
        removed = true;
    }
    if (removed || b->items.len >= BOOKMARKS_MAX) return false;
    Bookmark m = {.path = strdup(path), .row = row, .buf = buf};
    ASSERT(m.path);
    if (buf) m.anchor = anchor_at_row(buf, row);
    array_push(&b->items, m);
    return true;
}

u32 bookmarks_clear(Bookmarks *b, const char *path) {
    u32 gone = 0;
    for (usize i = b->items.len; i-- > 0;) {
        if (path && strcmp(b->items.items[i].path, path)) continue;
        remove_at(b, i);
        gone++;
    }
    if (gone) b->serial++; // mutate: ignore (any change will do)
    return gone;
}

static int place_order(const void *x, const void *y) {
    const BookmarkPlace *a = x, *b = y;
    int c = strcmp(a->path, b->path);
    if (c) return c;
    return a->row < b->row ? -1 : a->row > b->row;
}

void bookmarks_list(const Bookmarks *b, BookmarkPlaces *out) {
    array_clear(out);
    for (usize i = 0; i < b->items.len; i++) {
        BookmarkPlace p = {b->items.items[i].path, row_of(&b->items.items[i])};
        array_push(out, p);
    }
    if (out->len > 1) // mutate: ignore (sorting one place changes nothing; none, qsort refuses)
        qsort(out->items, out->len, sizeof *out->items, place_order);
    // Lines deleted under two bookmarks leave both on one row: it is listed once.
    usize kept = 0;
    for (usize i = 0; i < out->len; i++)
        if (!kept || place_order(&out->items[kept - 1], &out->items[i]))
            out->items[kept++] = out->items[i];
    out->len = kept;
}

bool bookmarks_step(const Bookmarks *b, const char *path, u32 row, int step, BookmarkPlace *out) {
    BookmarkPlaces all = {0};
    bookmarks_list(b, &all);
    bool found = all.len > 0;
    if (found) {
        BookmarkPlace here = {path, row};
        // The first place after here (or the last before it), else round the end.
        usize at = 0;
        while (at < all.len && place_order(&all.items[at], &here) <= 0) at++;
        if (step > 0) { // mutate: ignore (step is 1 or -1)
            *out = all.items[at < all.len ? at : 0];
        } else {
            usize before = at;
            while (before > 0 && !place_order(&all.items[before - 1], &here)) before--;
            *out = all.items[before > 0 ? before - 1 : all.len - 1];
        }
    }
    array_free(&all); // mutate: ignore (a leak, as in remove_at)
    return found;
}

Str bookmarks_save(const Bookmarks *b, const char *root, Arena *arena) {
    BookmarkPlaces all = {0};
    bookmarks_list(b, &all);
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 2); // mutate: ignore (the file's indentation)
    json_begin_object(&w);
    json_key(&w, "bookmarks");
    json_begin_array(&w);
    // Paths inside the root are written from it (with no root, cutting "" changes nothing),
    // unless what is left would read back as another path: nothing, or one from "/".
    Str inside = root ? str_fmt(arena, "%s/", root) : S("");
    for (usize i = 0; i < all.len; i++) {
        Str path = str_from_cstr(all.items[i].path);
        Str rest = str_sub(path, MIN(inside.len, path.len), path.len);
        if (str_starts_with(path, inside) && rest.len && rest.ptr[0] != '/') path = rest;
        json_begin_object(&w);
        json_key(&w, "path");
        json_write_str(&w, path);
        json_key(&w, "line");
        json_write_int(&w, (i64)all.items[i].row + 1);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (a leak, as in remove_at)
    array_free(&all); // mutate: ignore (the same)
    return text;
}

bool bookmarks_load(Bookmarks *b, const char *root, Str json) {
    ArenaMark scratch = scratch_begin(NULL);
    JsonValue *list = json_get(json_parse(scratch.arena, json, NULL), "bookmarks");
    bool ok = list && list->type == JSON_ARRAY;
    for (u32 i = 0; ok && i < list->item_count && b->items.len < BOOKMARKS_MAX; i++) {
        Str path = json_str(json_get(list->items[i], "path"), S(""));
        i64 line = json_int(json_get(list->items[i], "line"), 0);
        if (!path.len || line < 1 || line > UINT32_MAX || memchr(path.ptr, 0, path.len)) continue;
        if (path.ptr[0] != '/')
            path = str_fmt(scratch.arena, "%s/%.*s", root ? root : "", STR_ARG(path));
        char *owned = strdup(str_cstr(scratch.arena, path));
        ASSERT(owned);
        if (bookmarks_has(b, owned, (u32)(line - 1))) {
            free(owned); // mutate: ignore (a leak, as in remove_at)
            continue;
        }
        Bookmark m = {.path = owned, .row = (u32)(line - 1)};
        array_push(&b->items, m);
    }
    b->serial++;          // mutate: ignore (any change will do)
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory, nothing else)
    return ok;
}
