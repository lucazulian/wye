#include "test.h"

#include "base/arena.h"
#include "text/buffer.h"
#include "workspace/bookmarks.h"

// The places of the set as "path:line" words, lines from 1.
static Str places(const Bookmarks *b, Arena *a) {
    BookmarkPlaces all = {0};
    bookmarks_list(b, &all);
    Str out = S("");
    for (usize i = 0; i < all.len; i++)
        out = str_fmt(a, "%.*s%s%s:%u", STR_ARG(out), i ? " " : "", all.items[i].path,
                      all.items[i].row + 1);
    array_free(&all);
    return out;
}

TEST(bookmarks_toggle_list_and_step) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    CHECK(bookmarks_toggle(&b, "/p/b.c", NULL, 9));
    CHECK(bookmarks_toggle(&b, "/p/a.c", NULL, 4));
    CHECK(bookmarks_toggle(&b, "/p/a.c", NULL, 0));
    CHECK(bookmarks_has(&b, "/p/a.c", 4));
    CHECK(!bookmarks_has(&b, "/p/a.c", 5));
    CHECK_STR(places(&b, a), S("/p/a.c:1 /p/a.c:5 /p/b.c:10"));
    // The second toggle on a row removes it.
    CHECK(!bookmarks_toggle(&b, "/p/a.c", NULL, 4));
    CHECK_STR(places(&b, a), S("/p/a.c:1 /p/b.c:10"));
    CHECK(bookmarks_toggle(&b, "/p/a.c", NULL, 4));
    // Next and previous go by path, then row, and round the ends.
    BookmarkPlace p;
    CHECK(bookmarks_step(&b, "/p/a.c", 2, 1, &p));
    CHECK_STR(str_from_cstr(p.path), S("/p/a.c"));
    CHECK_EQ(p.row, 4);
    CHECK(bookmarks_step(&b, "/p/a.c", 4, 1, &p));
    CHECK_STR(str_from_cstr(p.path), S("/p/b.c"));
    CHECK_EQ(p.row, 9);
    CHECK(bookmarks_step(&b, "/p/b.c", 9, 1, &p));
    CHECK_EQ(p.row, 0);
    CHECK(bookmarks_step(&b, "/p/a.c", 4, -1, &p));
    CHECK_EQ(p.row, 0);
    CHECK(bookmarks_step(&b, "/p/a.c", 0, -1, &p));
    CHECK_STR(str_from_cstr(p.path), S("/p/b.c"));
    CHECK(bookmarks_step(&b, "/p/c.c", 0, -1, &p));
    CHECK_STR(str_from_cstr(p.path), S("/p/b.c"));
    // Clearing a file, then all.
    CHECK_EQ(bookmarks_clear(&b, "/p/a.c"), 2);
    CHECK_STR(places(&b, a), S("/p/b.c:10"));
    CHECK_EQ(bookmarks_clear(&b, NULL), 1);
    CHECK(!bookmarks_step(&b, "/p/a.c", 0, 1, &p));
    bookmarks_free(&b);
    arena_free(a);
}

TEST(bookmarks_follow_the_text_while_open) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    CHECK(bookmarks_toggle(&b, "/p/a.c", NULL, 2));
    Buffer *buf = buf_new(1, S("one\ntwo\nthree\nfour\n"));
    bookmarks_attach(&b, "/p/a.c", buf);
    // A line added above moves it down; Enter at the start of its line too.
    buf_edit(buf, 0, 0, S("zero\n"));
    CHECK(bookmarks_has(&b, "/p/a.c", 3));
    buf_edit(buf, 13, 13, S("\n")); // the start of "three"
    CHECK_STR(places(&b, a), S("/p/a.c:5"));
    // Typed at the start of its line, it stays on the line.
    buf_edit(buf, 14, 14, S("x"));
    CHECK(bookmarks_has(&b, "/p/a.c", 4));
    // Set while open, then the lines around two bookmarks deleted: one place, then one row.
    CHECK(bookmarks_toggle(&b, "/p/a.c", buf, 1));
    buf_edit(buf, 5, 15, S(""));
    CHECK_STR(places(&b, a), S("/p/a.c:2"));
    bookmarks_detach(&b, buf);
    CHECK_EQ(b.items.len, 1);
    CHECK_STR(places(&b, a), S("/p/a.c:2"));
    // Opened again in a shorter text: on its last line.
    Buffer *small = buf_new(1, S("only"));
    bookmarks_attach(&b, "/p/a.c", small);
    CHECK_STR(places(&b, a), S("/p/a.c:1"));
    bookmarks_refresh(&b);
    bookmarks_detach(&b, small);
    CHECK_EQ(b.items.items[0].row, 0);
    buf_free(small);
    buf_free(buf);
    bookmarks_free(&b);
    arena_free(a);
}

TEST(bookmarks_saved_and_read_back) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    bookmarks_toggle(&b, "/p/src/a.c", NULL, 3);
    bookmarks_toggle(&b, "/elsewhere/b.c", NULL, 0);
    Str json = bookmarks_save(&b, "/p", a);
    CHECK(str_find(json, S("\"path\": \"src/a.c\"")) != STR_NPOS);
    CHECK(str_find(json, S("\"line\": 4")) != STR_NPOS);
    CHECK(str_find(json, S("/elsewhere/b.c")) != STR_NPOS);
    Bookmarks c = {0};
    CHECK(bookmarks_load(&c, "/q", json));
    CHECK_STR(places(&c, a), S("/elsewhere/b.c:1 /q/src/a.c:4"));
    // Read twice, nothing doubles; what is malformed is left out.
    CHECK(bookmarks_load(&c, "/q", json));
    CHECK_EQ(c.items.len, 2);
    CHECK(bookmarks_load(&c, "/q",
                         S("{\"bookmarks\": [{\"path\": \"x.c\", \"line\": 0}, {\"line\": 3}, "
                           "{\"path\": \"y.c\", \"line\": \"2\"}, 7, {\"path\": \"z.c\", "
                           "\"line\": 2}]}")));
    CHECK_STR(places(&c, a), S("/elsewhere/b.c:1 /q/src/a.c:4 /q/z.c:2"));
    CHECK(!bookmarks_load(&c, "/q", S("[]")));
    CHECK(!bookmarks_load(&c, "/q", S("not json")));
    bookmarks_free(&b);
    bookmarks_free(&c);
    arena_free(a);
}

TEST(bookmarks_serial_changes_with_the_set) {
    Bookmarks b = {0};
    u64 s = b.serial;
    bookmarks_toggle(&b, "/p/a.c", NULL, 1);
    CHECK(b.serial != s);
    s = b.serial;
    CHECK_EQ(bookmarks_clear(&b, "/p/other.c"), 0);
    CHECK_EQ(b.serial, s);
    CHECK_EQ(bookmarks_clear(&b, NULL), 1);
    CHECK(b.serial != s);
    s = b.serial;
    CHECK(bookmarks_load(&b, "/p", S("{\"bookmarks\": []}")));
    CHECK(b.serial != s);
    // A detach that merges two bookmarks into one row changes it too.
    Buffer *buf = buf_new(1, S("a\nb\nc\n"));
    bookmarks_toggle(&b, "/p/a.c", buf, 1);
    bookmarks_toggle(&b, "/p/a.c", buf, 2);
    buf_edit(buf, 2, 4, S(""));
    s = b.serial;
    bookmarks_detach(&b, buf);
    CHECK_EQ(b.items.len, 1);
    CHECK(b.serial != s);
    buf_free(buf);
    bookmarks_free(&b);
}

TEST(bookmarks_attach_and_detach_one_file) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    bookmarks_toggle(&b, "/p/a.c", NULL, 1);
    bookmarks_toggle(&b, "/p/b.c", NULL, 1);
    Buffer *buf = buf_new(1, S("x\ny\nz\n"));
    bookmarks_attach(&b, "/p/a.c", buf);
    buf_edit(buf, 0, 0, S("new\n"));
    CHECK_STR(places(&b, a), S("/p/a.c:3 /p/b.c:2"));
    // Brought up to date, then the file read again into another buffer: the row last seen.
    bookmarks_refresh(&b);
    Buffer *again = buf_new(1, S("new\nx\ny\nz\n"));
    bookmarks_attach(&b, "/p/a.c", again);
    buf_edit(buf, 0, 0, S("more\nmore\n"));
    CHECK_STR(places(&b, a), S("/p/a.c:3 /p/b.c:2"));
    // Closed, it no longer follows the text.
    bookmarks_detach(&b, again);
    buf_edit(again, 0, 0, S("top\n"));
    CHECK_STR(places(&b, a), S("/p/a.c:3 /p/b.c:2"));
    // Distinct rows, and one row in two files, are kept by a detach.
    Buffer *third = buf_new(1, S("x\ny\nz\n"));
    bookmarks_attach(&b, "/p/a.c", third);
    bookmarks_toggle(&b, "/p/a.c", third, 1);
    bookmarks_detach(&b, third);
    CHECK_STR(places(&b, a), S("/p/a.c:2 /p/a.c:3 /p/b.c:2"));
    CHECK_EQ(b.items.len, 3);
    buf_free(third);
    buf_free(again);
    buf_free(buf);
    bookmarks_free(&b);
    arena_free(a);
}

TEST(bookmarks_list_and_step_edges) {
    Bookmarks b = {0};
    bookmarks_toggle(&b, "/p/a.c", NULL, 4);
    bookmarks_toggle(&b, "/p/a.c", NULL, 8);
    // The list replaces what the array held.
    BookmarkPlaces all = {0};
    BookmarkPlace stale = {"/z.c", 3};
    array_push(&all, stale);
    bookmarks_list(&b, &all);
    CHECK_EQ(all.len, 2);
    CHECK_STR(str_from_cstr(all.items[0].path), S("/p/a.c"));
    array_free(&all);
    BookmarkPlace p;
    CHECK(bookmarks_step(&b, "/p/a.c", 0, 1, &p));
    CHECK_EQ(p.row, 4);
    CHECK(bookmarks_step(&b, "/p/a.c", 6, 1, &p));
    CHECK_EQ(p.row, 8);
    CHECK(bookmarks_step(&b, "/p/a.c", 6, -1, &p));
    CHECK_EQ(p.row, 4);
    CHECK(bookmarks_step(&b, "/p/a.c", 9, -1, &p));
    CHECK_EQ(p.row, 8);
    CHECK(bookmarks_step(&b, "/p/a.c", 9, 1, &p));
    CHECK_EQ(p.row, 4);
    bookmarks_free(&b);
}

TEST(bookmarks_limit_and_load_edges) {
    Bookmarks b = {0};
    for (u32 i = 0; i < BOOKMARKS_MAX; i++) CHECK(bookmarks_toggle(&b, "/p/a.c", NULL, i));
    CHECK(!bookmarks_toggle(&b, "/p/a.c", NULL, BOOKMARKS_MAX));
    CHECK_EQ(b.items.len, BOOKMARKS_MAX);
    CHECK(bookmarks_load(&b, "/p", S("{\"bookmarks\": [{\"path\": \"b.c\", \"line\": 1}]}")));
    CHECK_EQ(b.items.len, BOOKMARKS_MAX);
    bookmarks_free(&b);

    Bookmarks c = {0};
    CHECK(bookmarks_load(&c, "/p",
                         S("{\"bookmarks\": [{\"path\": \"\", \"line\": 1}, "
                           "{\"path\": \"n\\u0000.c\", \"line\": 1}, "
                           "{\"path\": \"big.c\", \"line\": 4294967296}, "
                           "{\"path\": \"max.c\", \"line\": 4294967295}]}")));
    CHECK_EQ(c.items.len, 1);
    CHECK(bookmarks_has(&c, "/p/max.c", UINT32_MAX - 1));
    bookmarks_free(&c);
}

TEST(bookmarks_saved_without_a_root_keep_their_paths) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    bookmarks_toggle(&b, "/p/a.c", NULL, 0);
    bookmarks_toggle(&b, "/pp/b.c", NULL, 0);
    Str json = bookmarks_save(&b, NULL, a);
    CHECK(str_find(json, S("\"/p/a.c\"")) != STR_NPOS);
    json = bookmarks_save(&b, "/p", a);
    CHECK(str_find(json, S("\"a.c\"")) != STR_NPOS);
    CHECK(str_find(json, S("\"/pp/b.c\"")) != STR_NPOS);
    Bookmarks c = {0};
    CHECK(bookmarks_load(&c, NULL, S("{\"bookmarks\": [{\"path\": \"r.c\", \"line\": 2}]}")));
    CHECK(bookmarks_has(&c, "/r.c", 1));
    bookmarks_free(&b);
    bookmarks_free(&c);
    arena_free(a);
}

TEST(bookmarks_paths_that_cannot_be_written_from_the_root_stay_whole) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    // Cut from "/p", these would read back as "/a.c" and as nothing.
    bookmarks_toggle(&b, "/p//a.c", NULL, 0);
    bookmarks_toggle(&b, "/p/", NULL, 1);
    Str json = bookmarks_save(&b, "/p", a);
    CHECK(str_find(json, S("\"/p//a.c\"")) != STR_NPOS);
    CHECK(str_find(json, S("\"/p/\"")) != STR_NPOS);
    Bookmarks back = {0};
    CHECK(bookmarks_load(&back, "/p", json));
    CHECK_EQ(back.items.len, 2);
    CHECK(bookmarks_has(&back, "/p//a.c", 0));
    CHECK(bookmarks_has(&back, "/p/", 1));
    bookmarks_free(&b);
    bookmarks_free(&back);
    arena_free(a);
}

TEST(bookmarks_every_one_of_a_file_follows_it) {
    Arena *a = arena_new(0);
    Bookmarks b = {0};
    for (u32 row = 1; row <= 3; row++) bookmarks_toggle(&b, "/p/a.c", NULL, row);
    Buffer *buf = buf_new(1, S("a\nb\nc\nd\ne\n"));
    bookmarks_attach(&b, "/p/a.c", buf);
    buf_edit(buf, 0, 0, S("top\n"));
    bookmarks_refresh(&b);
    CHECK_EQ(b.items.items[0].row, 2);
    CHECK_EQ(b.items.items[1].row, 3);
    CHECK_EQ(b.items.items[2].row, 4);
    // The line of the second deleted: it and the third become one.
    buf_edit(buf, 8, 10, S(""));
    bookmarks_detach(&b, buf);
    CHECK_STR(places(&b, a), S("/p/a.c:3 /p/a.c:4"));
    CHECK_EQ(b.items.len, 2);
    buf_free(buf);
    bookmarks_free(&b);
    arena_free(a);
}
