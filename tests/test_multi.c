#include "test.h"

#include "editor/editor.h"
#include "platform/os.h"
#include "text/multibuffer.h"
#include "workspace/project_search.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static Str all(Arena *a, const Buffer *b) {
    return rope_to_str(buf_text(b), a);
}

TEST(multibuffer_edits_reach_the_sources) {
    Arena *a = arena_new(0);
    Buffer *x = buf_new(1, S("a1\na2\na3\na4\na5\n")), *y = buf_new(1, S("b1\nb2\n"));
    MultiBuffer *m = multi_new();
    multi_add(m, x, "x", 1, 1, GAP_FILE, EXCERPT_TEXT);
    multi_add(m, x, "x", 3, 3, GAP_PART, EXCERPT_TEXT);
    multi_add(m, y, "y", 0, 1, GAP_FILE, EXCERPT_TEXT);
    Buffer *b = multi_buffer(m);
    CHECK_STR(all(a, b), S("\na2\n\na4\n\n\nb1\nb2"));
    // Typing at every line through one editor reaches both files.
    Editor *ed = editor_new(b);
    editor_find_set(ed, S("[ab]([24])"), FIND_REGEX, NULL);
    CHECK_EQ(editor_replace(ed, S("<$1$$>"), true), 3);
    CHECK_STR(all(a, x), S("a1\n<2$>\na3\n<4$>\na5\n"));
    CHECK_STR(all(a, y), S("b1\n<2$>\n"));
    CHECK(!multi_refused(m));
    // Headers, and text across them, cannot be changed.
    editor_select_all(ed);
    editor_insert(ed, S("gone"));
    CHECK(multi_refused(m));
    editor_set_cursor(ed, 1);
    editor_delete(ed, MOVE_LEFT);
    CHECK(multi_refused(m));
    CHECK_STR(all(a, b), S("\n<2$>\n\n<4$>\n\n\nb1\n<2$>"));
    // One step undoes the replacement everywhere.
    CHECK_EQ(multi_undo(m, false), 2);
    multi_sync(m, NULL);
    CHECK_STR(all(a, b), S("\na2\n\na4\n\n\nb1\nb2"));
    CHECK_EQ(multi_undo(m, true), 2);
    multi_sync(m, NULL);
    multi_check(m);
    // A change made in the file itself shows up, and lines can be added.
    buf_edit(x, 0, 0, S("new\n"));
    buf_edit(x, 7, 7, S("日\n"));
    multi_sync(m, NULL);
    multi_check(m);
    Excerpt ex;
    u32 off, back;
    CHECK(multi_to_source(m, buf_len(b), &ex, &off));
    CHECK(ex.source == y && off == buf_len(y) - 1);
    CHECK(multi_from_source(m, y, off, &back) && back == buf_len(b));
    multi_expand(m, 2, 10);
    multi_check(m);
    editor_free(ed);
    multi_free(m);
    buf_free(x);
    buf_free(y);
    arena_free(a);
}

TEST(document_reload_keeps_places) {
    Arena *a = arena_new(0);
    char *path = str_cstr(a, str_fmt(a, "/tmp/wye-reload-%d", (int)getpid()));
    test_temp_path(path);
    os_write_file(path, S("one\ntwo\nthree\nfour\n"));
    Document *d = doc_open(1, path);
    Anchor at = buf_anchor_at(d->buf, 9, BIAS_RIGHT); // "hree"
    static const char *const versions[] = {"zero\none\nTWO\nthree\nfour\nfive", "three\n", "",
                                           "a\r\nthree\r\n", "\n\n\nthree"};
    for (usize i = 0; i < ARRAY_LEN(versions); i++) {
        os_write_file(path, str_from_cstr(versions[i]));
        CHECK(doc_reload(d));
        CHECK_STR(all(a, d->buf), text_normalize_newlines(a, str_from_cstr(versions[i])));
        if (i == 0) CHECK_EQ(buf_anchor_offset(d->buf, at), 14);
    }
    buf_check(d->buf);
    doc_free(d);
    os_remove_file(path);
    arena_free(a);
}

TEST(project_search_finds_in_order) {
    Arena *a = arena_new(0);
    char *root = str_cstr(a, str_fmt(a, "/tmp/wye-psearch-%d", (int)getpid()));
    test_temp_path(root);
    mkdir(root, 0755);
    mkdir(str_cstr(a, str_fmt(a, "%s/sub", root)), 0755);
    for (int i = 0; i < 60; i++)
        os_write_file(str_cstr(a, str_fmt(a, "%s/%sf%02d.txt", root, i % 2 ? "sub/" : "", i)),
                      str_fmt(a, "line\nneedle %d\r\nNeedle", i));
    os_write_file(str_cstr(a, str_fmt(a, "%s/bin", root)), (Str){"needle\0", 7});
    os_write_file(str_cstr(a, str_fmt(a, "%s/latin", root)), S("needle \xE9"));
    ThreadPool *pool = pool_new(4);
    ProjectSnapshot *snap = project_scan(root);
    OpenText open = {S("sub/f01.txt"), rope_from_str(S("unsaved needle"))};
    ProjectSearch *ps = psearch_start(pool, snap, search_new(S("needle"), 0, NULL),
                                      S("*.txt !f03.txt"), &open, 1, ENCODING_FALLBACK_DEFAULT);
    u32 files = 0, hits = 0;
    Str last = S("");
    while (!psearch_done(ps)) {
        FileHits f;
        if (!psearch_next(ps, &f)) {
            os_sleep_ms(1);
            continue;
        }
        files++;
        hits += (u32)f.hits.len;
        if (files == 1) CHECK(f.doc == NULL && f.hits.items[0].start == 8); // the open one
        CHECK(str_find(f.path, S("f03")) == STR_NPOS);
        bool folder = str_find(f.path, S("/sub/")) != STR_NPOS;
        CHECK(files == 1 || folder != (str_find(last, S("/sub/")) != STR_NPOS) ||
              str_cmp(last, f.path) < 0);
        last = str_dup(a, f.path);
        doc_free(f.doc);
        array_free(&f.hits);
    }
    CHECK_EQ(files, 59);
    CHECK_EQ(hits, 58 * 2 + 1);
    psearch_free(ps);
    // Given up right away.
    psearch_free(psearch_start(pool, snap, search_new(S("line"), 0, NULL), S(""), NULL, 0,
                               ENCODING_FALLBACK_DEFAULT));
    pool_free(pool);
    rope_free(&open.text);
    project_snapshot_free(snap);
    CHECK(psearch_wants(S("src/**/*.c, !src/old"), S("src/a/b.c")));
    CHECK(!psearch_wants(S("src/**/*.c, !src/old"), S("src/old/b.c")));
    CHECK(psearch_wants(S("!*.md"), S("a.c")) && !psearch_wants(S("!*.md"), S("docs/a.md")));
    CHECK(psearch_wants(S("src"), S("src/x/y")) && !psearch_wants(S("src"), S("test/y")));
    CHECK_EQ(system(str_cstr(a, str_fmt(a, "rm -r '%s'", root))), 0);
    arena_free(a);
}

TEST(multibuffer_space_rows_hold_no_text) {
    Arena *a = arena_new(0);
    Buffer *x = buf_new(1, S("a1\na2\na3\n"));
    MultiBuffer *m = multi_new();
    multi_add_space(m, x, "x", 2, GAP_JOINED);
    multi_add(m, x, "x", 0, 0, GAP_JOINED, EXCERPT_TEXT);
    multi_add_space(m, x, "x", 3, GAP_JOINED);
    multi_add(m, x, "x", 2, 2, GAP_JOINED, EXCERPT_ADDED);
    Buffer *b = multi_buffer(m);
    CHECK_STR(all(a, b), S("\n\na1\n\n\n\na3"));
    Excerpt ex;
    u32 off, back;
    // The blank rows stand for nothing, and cannot be typed into.
    CHECK(!multi_to_source(m, 0, &ex, &off));
    CHECK(!multi_to_source(m, 5, &ex, &off));
    CHECK(multi_to_source(m, 2, &ex, &off) && off == 0);
    CHECK(multi_from_source(m, x, 0, &back) && back == 2);
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 6);
    editor_insert(ed, S("no"));
    CHECK(multi_refused(m));
    CHECK_STR(all(a, b), S("\n\na1\n\n\n\na3"));
    // Text around them follows its file.
    buf_edit(x, 0, 0, S("z"));
    multi_sync(m, NULL);
    multi_check(m);
    CHECK_STR(all(a, b), S("\n\nza1\n\n\n\na3"));
    multi_expand(m, 2, 5);
    multi_check(m);
    editor_free(ed);
    multi_free(m);
    buf_free(x);
    arena_free(a);
}

TEST(multibuffer_old_side_and_protected_sources) {
    Arena *a = arena_new(0);
    Buffer *old = buf_new(1, S("o1\no2\no3\n")), *rev = buf_new(1, S("r1\nr2\n"));
    MultiBuffer *m = multi_new();
    // Removed lines that are still a range of the old text: offsets map into it.
    multi_add(m, old, "old", 1, 2, GAP_JOINED, EXCERPT_DELETED);
    multi_add(m, rev, "rev", 0, 1, GAP_JOINED, EXCERPT_ADDED);
    multi_protect(m, rev);
    Buffer *b = multi_buffer(m);
    CHECK_STR(all(a, b), S("o2\no3\nr1\nr2"));
    Excerpt ex;
    u32 off;
    CHECK(multi_to_source(m, 4, &ex, &off) && ex.source == old && ex.source_text && off == 7);
    CHECK(ex.kind == EXCERPT_DELETED);
    // Neither the removed lines nor a protected revision take an edit.
    Editor *ed = editor_new(b);
    editor_set_cursor(ed, 1);
    editor_insert(ed, S("x"));
    CHECK(multi_refused(m));
    editor_set_cursor(ed, 7);
    editor_insert(ed, S("x"));
    CHECK(multi_refused(m));
    CHECK_STR(all(a, rev), S("r1\nr2\n"));
    CHECK_STR(all(a, b), S("o2\no3\nr1\nr2"));
    multi_check(m);
    editor_free(ed);
    multi_free(m);
    buf_free(old);
    buf_free(rev);
    arena_free(a);
}
