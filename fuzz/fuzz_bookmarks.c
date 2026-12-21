// A project's bookmarks file, on arbitrary bytes or on a well-formed file whose paths and lines
// the bytes give: reading it never crashes, keeps at most BOOKMARKS_MAX distinct places, and
// what it read written back reads back the same.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "workspace/bookmarks.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str in = {(const char *)data, size};
    ByteBuf made = {0};
    if (size && data[0] & 1) {
        // Entries split at newlines: a byte for the line, the rest for the path.
        JsonWriter w = json_writer(&made);
        json_begin_object(&w);
        json_key(&w, "bookmarks");
        json_begin_array(&w);
        for (usize at = 1; at < size;) {
            usize end = at;
            while (end < size && data[end] != '\n') end++;
            json_begin_object(&w);
            json_key(&w, "path");
            json_write_str(&w, (Str){(const char *)data + at + (end > at), end - at - (end > at)});
            json_key(&w, "line");
            json_write_int(&w, end > at ? (i64)data[at] - 8 : 1);
            json_end_object(&w);
            at = end + 1;
        }
        json_end_array(&w);
        json_end_object(&w);
        in = (Str){(const char *)made.items, made.len};
    }
    Bookmarks b = {0};
    bookmarks_load(&b, "/project", in);
    ASSERT(b.items.len <= BOOKMARKS_MAX);
    BookmarkPlaces first = {0}, again = {0};
    bookmarks_list(&b, &first);
    for (usize i = 1; i < first.len; i++) {
        int order = strcmp(first.items[i - 1].path, first.items[i].path);
        ASSERT(order < 0 || (order == 0 && first.items[i - 1].row < first.items[i].row));
    }
    Bookmarks back = {0};
    ASSERT(bookmarks_load(&back, "/project", bookmarks_save(&b, "/project", a)));
    bookmarks_list(&back, &again);
    ASSERT(again.len == first.len);
    for (usize i = 0; i < first.len; i++) {
        ASSERT(!strcmp(again.items[i].path, first.items[i].path));
        ASSERT(again.items[i].row == first.items[i].row);
    }
    array_free(&first);
    array_free(&again);
    bookmarks_free(&b);
    bookmarks_free(&back);
    array_free(&made);
    arena_free(a);
    return 0;
}
