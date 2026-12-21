#include "test.h"

#include "editor/editor.h"
#include "editor/html_tags.h"

static bool text_is(Editor *ed, const char *want) {
    ArenaMark scratch = scratch_begin(NULL);
    Str got = rope_to_str(buf_text(editor_buffer(ed)), scratch.arena);
    bool ok = str_eq(got, str_from_cstr(want));
    if (!ok) fprintf(stderr, "    text is \"%.*s\", expected \"%s\"\n", STR_ARG(got), want);
    scratch_end(scratch);
    return ok;
}

static bool sel_is(Editor *ed, u32 i, u32 start, u32 end) {
    if (i >= editor_sel_count(ed)) return false;
    SelRange r = editor_sel(ed, i);
    bool ok = r.start == start && r.end == end;
    if (!ok)
        fprintf(stderr, "    selection %u is [%u, %u), expected [%u, %u)\n", i, r.start, r.end,
                start, end);
    return ok;
}

#define CURSOR_AT(ed, off) (editor_sel_count(ed) == 1 && sel_is(ed, 0, off, off))

static Editor *make(const char *text_, Buffer **buf) {
    *buf = buf_new(1, str_from_cstr(text_));
    return editor_new(*buf);
}

static void type(Editor *ed, const char *s) {
    for (const char *p = s; *p; p++) editor_type(ed, (Str){p, 1});
}

TEST(editor_typing_and_undo_groups) {
    Buffer *b;
    Editor *ed = make("", &b);
    editor_set_time(ed, 1000);
    type(ed, "hello");
    editor_set_time(ed, 1200);
    type(ed, " world");
    CHECK(text_is(ed, "hello world") && CURSOR_AT(ed, 11));
    // A pause starts a new undo step.
    editor_set_time(ed, 5000);
    type(ed, "!");
    editor_undo(ed);
    CHECK(text_is(ed, "hello world") && CURSOR_AT(ed, 11));
    editor_undo(ed);
    CHECK(text_is(ed, "") && CURSOR_AT(ed, 0));
    editor_redo(ed);
    CHECK(text_is(ed, "hello world") && CURSOR_AT(ed, 11));
    // Moving the cursor also breaks the group.
    editor_set_time(ed, 9000);
    type(ed, "a");
    editor_move(ed, MOVE_LEFT, false);
    editor_move(ed, MOVE_RIGHT, false);
    type(ed, "b");
    editor_undo(ed);
    CHECK(text_is(ed, "hello worlda"));
    // Undo restores the selection that was replaced.
    editor_select(ed, 0, 5);
    editor_set_time(ed, 20000);
    type(ed, "X");
    CHECK(text_is(ed, "X worlda"));
    editor_undo(ed);
    CHECK(text_is(ed, "hello worlda") && sel_is(ed, 0, 0, 5));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_moves_by_grapheme_word_and_line) {
    Buffer *b;
    // "ae\u0301 " + family emoji + " foo_bar(baz)\n  indented\nlast"
    Editor *ed = make("ae\xCC\x81 \xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9 foo_bar(baz)\n"
                      "  indented\nlast",
                      &b);
    editor_move(ed, MOVE_RIGHT, false);
    CHECK(CURSOR_AT(ed, 1));
    editor_move(ed, MOVE_RIGHT, false); // e + combining accent is one step
    CHECK(CURSOR_AT(ed, 4));
    editor_move(ed, MOVE_RIGHT, false);
    editor_move(ed, MOVE_RIGHT, false); // the whole ZWJ sequence
    CHECK(CURSOR_AT(ed, 16));
    editor_move(ed, MOVE_LEFT, false);
    CHECK(CURSOR_AT(ed, 5));
    editor_set_cursor(ed, 17);
    editor_move(ed, MOVE_WORD_RIGHT, false);
    CHECK(CURSOR_AT(ed, 24)); // foo_bar
    editor_move(ed, MOVE_WORD_RIGHT, false);
    CHECK(CURSOR_AT(ed, 25)); // (
    editor_move(ed, MOVE_WORD_RIGHT, true);
    CHECK(sel_is(ed, 0, 25, 28)); // baz selected
    editor_move(ed, MOVE_WORD_LEFT, false);
    CHECK(CURSOR_AT(ed, 25));
    editor_move(ed, MOVE_LINE_END, false);
    CHECK(CURSOR_AT(ed, 29));
    editor_move(ed, MOVE_RIGHT, false); // wraps to the next line
    CHECK(CURSOR_AT(ed, 30));
    editor_move(ed, MOVE_LINE_END, false);
    editor_move(ed, MOVE_LINE_START, false); // first non-blank
    CHECK(CURSOR_AT(ed, 32));
    editor_move(ed, MOVE_LINE_START, false); // then column zero
    CHECK(CURSOR_AT(ed, 30));
    // Up and down keep the column they started from across a short line.
    editor_set_cursor(ed, 28);
    editor_move(ed, MOVE_DOWN, false);
    CHECK(CURSOR_AT(ed, 40)); // end of "  indented"
    editor_move(ed, MOVE_DOWN, false);
    CHECK(CURSOR_AT(ed, 45));
    editor_move(ed, MOVE_UP, false);
    editor_move(ed, MOVE_UP, false);
    CHECK(CURSOR_AT(ed, 28));
    editor_move(ed, MOVE_UP, false);
    CHECK(CURSOR_AT(ed, 0));
    editor_move(ed, MOVE_DOC_END, true);
    CHECK(sel_is(ed, 0, 0, 45));
    editor_move(ed, MOVE_LEFT, false); // collapses to the start
    CHECK(CURSOR_AT(ed, 0));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_multiple_cursors) {
    Buffer *b;
    Editor *ed = make("one\ntwo\nthree\n", &b);
    editor_add_cursor_vertical(ed, 1);
    editor_add_cursor_vertical(ed, 1);
    CHECK_EQ(editor_sel_count(ed), 3);
    type(ed, "- ");
    CHECK(text_is(ed, "- one\n- two\n- three\n"));
    CHECK(sel_is(ed, 0, 2, 2) && sel_is(ed, 1, 8, 8) && sel_is(ed, 2, 14, 14));
    editor_move(ed, MOVE_LINE_END, true);
    editor_delete(ed, MOVE_LEFT);
    CHECK(text_is(ed, "- \n- \n- \n"));
    editor_undo(ed);
    CHECK(text_is(ed, "- one\n- two\n- three\n"));
    CHECK_EQ(editor_sel_count(ed), 3);
    // Cursors that meet are merged.
    editor_move(ed, MOVE_DOC_START, false);
    CHECK(CURSOR_AT(ed, 0));
    // Select next occurrence: the word, then each further one.
    editor_set_cursor(ed, 3);
    editor_select_next_occurrence(ed);
    CHECK(sel_is(ed, 0, 2, 5));
    editor_insert(ed, S("- "));
    editor_select(ed, 0, 2);
    editor_select_next_occurrence(ed);
    editor_select_next_occurrence(ed);
    editor_select_next_occurrence(ed);
    CHECK_EQ(editor_sel_count(ed), 4);
    editor_select_next_occurrence(ed); // nothing left
    CHECK_EQ(editor_sel_count(ed), 4);
    editor_collapse(ed);
    CHECK_EQ(editor_sel_count(ed), 1);
    editor_free(ed);
    buf_free(b);
}

TEST(editor_brackets_and_indent) {
    Buffer *b;
    Editor *ed = make("", &b);
    type(ed, "fn(");
    CHECK(text_is(ed, "fn()") && CURSOR_AT(ed, 3));
    type(ed, ")"); // steps over the closer
    CHECK(text_is(ed, "fn()") && CURSOR_AT(ed, 4));
    type(ed, " {");
    CHECK(text_is(ed, "fn() {}"));
    editor_newline(ed); // between braces: open a block
    CHECK(text_is(ed, "fn() {\n    \n}") && CURSOR_AT(ed, 11));
    type(ed, "x[");
    editor_delete(ed, MOVE_LEFT); // an empty pair goes together
    CHECK(text_is(ed, "fn() {\n    x\n}"));
    editor_newline(ed); // keeps the indentation
    CHECK(text_is(ed, "fn() {\n    x\n    \n}"));
    editor_delete(ed, MOVE_LEFT); // back one indent stop
    CHECK(text_is(ed, "fn() {\n    x\n\n}"));
    // Quotes: paired after a space, not inside a word.
    editor_set_cursor(ed, 12);
    type(ed, " \"");
    CHECK(text_is(ed, "fn() {\n    x \"\"\n\n}"));
    type(ed, "don't");
    type(ed, "\"");
    CHECK(text_is(ed, "fn() {\n    x \"don't\"\n\n}"));
    // Typing an opener over a selection wraps it.
    editor_select(ed, 11, 12);
    type(ed, "(");
    CHECK(text_is(ed, "fn() {\n    (x) \"don't\"\n\n}") && sel_is(ed, 0, 12, 13));

    u32 open, close;
    editor_set_cursor(ed, 5);
    CHECK(editor_matching_bracket(ed, &open, &close) && open == 5 && close == 24);
    editor_jump_to_bracket(ed);
    CHECK(CURSOR_AT(ed, 24));
    editor_set_cursor(ed, 0);
    CHECK(!editor_matching_bracket(ed, &open, &close));

    // Tab indents the selected lines, shift-tab outdents them.
    editor_select(ed, 0, 12);
    editor_tab(ed);
    CHECK(text_is(ed, "    fn() {\n        (x) \"don't\"\n\n}"));
    editor_indent_lines(ed, true);
    editor_indent_lines(ed, true);
    CHECK(text_is(ed, "fn() {\n(x) \"don't\"\n\n}"));
    editor_set_cursor(ed, 2);
    editor_tab(ed); // to the next stop
    CHECK(text_is(ed, "fn  () {\n(x) \"don't\"\n\n}"));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_toggle_line_comment) {
    Buffer *b;
    Editor *ed = make("fn() {\n    a();\n\n        b();\n}\n", &b);
    // The block's lines, at its smallest indentation; the blank line is left alone.
    editor_select(ed, 7, 30);
    editor_toggle_line_comment(ed, S("//"));
    CHECK(text_is(ed, "fn() {\n    // a();\n\n    //     b();\n}\n"));
    // Every line commented: the markers go, with the space after them.
    editor_toggle_line_comment(ed, S("//"));
    CHECK(text_is(ed, "fn() {\n    a();\n\n        b();\n}\n"));
    // One undo step each.
    editor_toggle_line_comment(ed, S("//"));
    editor_undo(ed);
    CHECK(text_is(ed, "fn() {\n    a();\n\n        b();\n}\n"));
    // Mixed: some lines commented, some not, comments them all.
    editor_free(ed);
    buf_free(b);
    ed = make("# x\ny\n#z\n", &b);
    editor_select_all(ed);
    editor_toggle_line_comment(ed, S("#"));
    CHECK(text_is(ed, "# # x\n# y\n# #z\n"));
    editor_toggle_line_comment(ed, S("#"));
    CHECK(text_is(ed, "# x\ny\n#z\n"));
    // A selection ending at the start of a line leaves that line out.
    editor_select(ed, 0, 4);
    editor_toggle_line_comment(ed, S("--"));
    CHECK(text_is(ed, "-- # x\ny\n#z\n"));
    // A cursor comments its line, wherever it is on it; several cursors, each once.
    editor_set_cursor(ed, 7);
    editor_add_selection(ed, 8, 8); // the same line again
    editor_add_selection(ed, 10, 10);
    editor_toggle_line_comment(ed, S("--"));
    CHECK(text_is(ed, "-- # x\n-- y\n-- #z\n"));
    // A blank line alone gets a marker.
    editor_free(ed);
    buf_free(b);
    ed = make("  \n", &b);
    editor_set_cursor(ed, 0);
    editor_toggle_line_comment(ed, S("//"));
    CHECK(text_is(ed, "  // \n"));
    editor_toggle_line_comment(ed, S("//"));
    CHECK(text_is(ed, "  \n"));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_toggle_block_comment) {
    Buffer *b;
    Editor *ed = make("x = f(a, b);\n", &b);
    editor_select(ed, 6, 10);
    editor_toggle_block_comment(ed, S("/*"), S("*/"));
    CHECK(text_is(ed, "x = f(/* a, b */);\n"));
    editor_select(ed, 6, 16);
    editor_toggle_block_comment(ed, S("/*"), S("*/"));
    CHECK(text_is(ed, "x = f(a, b);\n"));
    // A cursor wraps its line's text, without the indentation.
    editor_free(ed);
    buf_free(b);
    ed = make("  let x = 1;  \n", &b);
    editor_set_cursor(ed, 4);
    editor_toggle_block_comment(ed, S("(*"), S("*)"));
    CHECK(text_is(ed, "  (* let x = 1; *)  \n"));
    editor_toggle_block_comment(ed, S("(*"), S("*)"));
    CHECK(text_is(ed, "  let x = 1;  \n"));
    // On a blank line, an empty comment with the cursor inside.
    editor_free(ed);
    buf_free(b);
    ed = make("\n", &b);
    editor_set_cursor(ed, 0);
    editor_toggle_block_comment(ed, S("<!--"), S("-->"));
    CHECK(text_is(ed, "<!--  -->\n") && CURSOR_AT(ed, 5));
    editor_free(ed);
    buf_free(b);
}

// A NUL byte is text like any other: lines that hold one are moved, copied and wrapped whole.
TEST(editor_lines_with_a_nul_byte_stay_whole) {
    Buffer *b = buf_new(1, S("ab\0cd\nxyz\n"));
    Editor *ed = editor_new(b);
    ArenaMark scratch = scratch_begin(NULL);
    editor_set_cursor(ed, 1);
    editor_move_lines(ed, true);
    CHECK_STR(rope_to_str(buf_text(b), scratch.arena), S("xyz\nab\0cd\n"));
    editor_duplicate_lines(ed, true);
    CHECK_STR(rope_to_str(buf_text(b), scratch.arena), S("xyz\nab\0cd\nab\0cd\n"));
    editor_select(ed, 4, 9); // the first "ab\0cd"
    editor_type(ed, S("("));
    CHECK_STR(rope_to_str(buf_text(b), scratch.arena), S("xyz\n(ab\0cd)\nab\0cd\n"));
    scratch_end(scratch);
    editor_free(ed);
    buf_free(b);
}

TEST(editor_move_lines) {
    Buffer *b;
    Editor *ed = make("a\nbb\nccc\nd\n", &b);
    editor_set_cursor(ed, 3); // "bb", column 1
    editor_move_lines(ed, true);
    CHECK(text_is(ed, "a\nccc\nbb\nd\n") && CURSOR_AT(ed, 7));
    editor_move_lines(ed, false);
    editor_move_lines(ed, false);
    CHECK(text_is(ed, "bb\na\nccc\nd\n") && CURSOR_AT(ed, 1));
    // At the top, nothing; nor past the last line, onto the empty one after the final newline.
    editor_move_lines(ed, false);
    CHECK(text_is(ed, "bb\na\nccc\nd\n"));
    editor_set_cursor(ed, 11);
    editor_move_lines(ed, true);
    CHECK(text_is(ed, "bb\na\nccc\nd\n"));
    // A selection over two lines moves them together, still selected; undo is one step.
    editor_select(ed, 3, 7); // "a\ncc"
    editor_move_lines(ed, true);
    CHECK(text_is(ed, "bb\nd\na\nccc\n") && sel_is(ed, 0, 5, 9));
    editor_undo(ed);
    CHECK(text_is(ed, "bb\na\nccc\nd\n"));
    // Two cursors on lines apart: each moves with its line.
    editor_set_cursor(ed, 0);
    editor_add_selection(ed, 5, 5);
    editor_move_lines(ed, true);
    CHECK(text_is(ed, "a\nbb\nd\nccc\n"));
    CHECK(sel_is(ed, 0, 2, 2) && sel_is(ed, 1, 7, 7));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_duplicate_and_delete_lines) {
    Buffer *b;
    Editor *ed = make("one\ntwo\nthree", &b);
    editor_set_cursor(ed, 5); // "two", column 1
    editor_duplicate_lines(ed, true);
    CHECK(text_is(ed, "one\ntwo\ntwo\nthree") && CURSOR_AT(ed, 9));
    editor_duplicate_lines(ed, false); // the cursor stays on the upper copy
    CHECK(text_is(ed, "one\ntwo\ntwo\ntwo\nthree") && CURSOR_AT(ed, 9));
    editor_undo(ed);
    editor_undo(ed);
    CHECK(text_is(ed, "one\ntwo\nthree"));
    // Two lines selected: copied as a block, the selection on the copy.
    editor_select(ed, 0, 6);
    editor_duplicate_lines(ed, true);
    CHECK(text_is(ed, "one\ntwo\none\ntwo\nthree") && sel_is(ed, 0, 8, 14));
    // Delete: the lines go, the cursor keeps its column on the line that follows.
    editor_set_cursor(ed, 10);
    editor_delete_lines(ed);
    CHECK(text_is(ed, "one\ntwo\ntwo\nthree") && CURSOR_AT(ed, 10));
    // The last line takes the line break before it.
    editor_set_cursor(ed, 14);
    editor_delete_lines(ed);
    CHECK(text_is(ed, "one\ntwo\ntwo") && CURSOR_AT(ed, 10));
    // Several cursors, on the same and on other lines.
    editor_set_cursor(ed, 0);
    editor_add_selection(ed, 1, 1);
    editor_add_selection(ed, 9, 9);
    editor_delete_lines(ed);
    CHECK(text_is(ed, "two"));
    editor_delete_lines(ed);
    CHECK(text_is(ed, "") && CURSOR_AT(ed, 0));
    editor_free(ed);
    buf_free(b);
}

// A closed fold counts as one line, and stays closed on the text it held.
TEST(editor_line_commands_keep_folds) {
    Buffer *b;
    Editor *ed = make("a\nf {\n  x\n}\nb\n", &b);
    DisplayMap *dm = editor_display(ed);
    CHECK(dmap_fold(dm, 1, 3));
    editor_set_cursor(ed, 0);
    editor_move_lines(ed, true); // over the whole fold, not into it
    CHECK(text_is(ed, "f {\n  x\n}\na\nb\n") && CURSOR_AT(ed, 10));
    CHECK(dmap_is_fold_start(dm, 0) && dmap_row_count(dm) == 4);
    editor_move_lines(ed, false);
    CHECK(text_is(ed, "a\nf {\n  x\n}\nb\n") && CURSOR_AT(ed, 0));
    CHECK(dmap_is_fold_start(dm, 1) && dmap_row_count(dm) == 4);
    // From its first line the fold moves whole, still closed.
    editor_set_cursor(ed, 2);
    editor_move_lines(ed, true);
    CHECK(text_is(ed, "a\nb\nf {\n  x\n}\n") && CURSOR_AT(ed, 4));
    CHECK(dmap_is_fold_start(dm, 2) && dmap_row_count(dm) == 4);
    editor_move_lines(ed, false);
    editor_move_lines(ed, false);
    CHECK(text_is(ed, "f {\n  x\n}\na\nb\n") && CURSOR_AT(ed, 0));
    CHECK(dmap_is_fold_start(dm, 0) && dmap_row_count(dm) == 4);
    // Duplicating copies the whole fold, closed as well.
    editor_duplicate_lines(ed, true);
    CHECK(text_is(ed, "f {\n  x\n}\nf {\n  x\n}\na\nb\n") && CURSOR_AT(ed, 10));
    CHECK(dmap_is_fold_start(dm, 0) && dmap_is_fold_start(dm, 3) && dmap_row_count(dm) == 5);
    // Deleting takes the whole fold.
    editor_delete_lines(ed);
    CHECK(text_is(ed, "f {\n  x\n}\na\nb\n") && CURSOR_AT(ed, 10));
    CHECK(dmap_is_fold_start(dm, 0) && dmap_row_count(dm) == 4);
    editor_set_cursor(ed, 0);
    editor_delete_lines(ed);
    CHECK(text_is(ed, "a\nb\n") && CURSOR_AT(ed, 0) && dmap_row_count(dm) == 3);
    editor_free(ed);
    buf_free(b);

    // A fold inside another: a line moving over them leaves both closed.
    ed = make("a\nf {\n g {\n  x\n }\n}\nb\n", &b);
    dm = editor_display(ed);
    CHECK(dmap_fold(dm, 2, 4) && dmap_fold(dm, 1, 5));
    editor_set_cursor(ed, 20); // "b"
    editor_move_lines(ed, false);
    CHECK(text_is(ed, "a\nb\nf {\n g {\n  x\n }\n}\n") && CURSOR_AT(ed, 2));
    ArenaMark scratch = scratch_begin(NULL);
    usize n;
    FoldRows *f = dmap_folds_in(dm, 0, 7, scratch.arena, &n);
    CHECK(n == 2 && dmap_is_fold_start(dm, 2) && dmap_row_count(dm) == 4);
    CHECK(n == 2 && f[0].first + f[1].first == 5); // rows 2 and 3
    scratch_end(scratch);
    editor_free(ed);
    buf_free(b);
}

TEST(transform_change_case) {
    Arena *a = arena_new(0);
    CHECK_STR(text_change_case(a, S("hello w\xc3\xb6rld"), CASE_UPPER), S("HELLO W\xc3\x96RLD"));
    CHECK_STR(text_change_case(a, S("\xc3\x80\xc3\x89x"), CASE_LOWER), S("\xc3\xa0\xc3\xa9x"));
    // A combining accent stays on its letter.
    CHECK_STR(text_change_case(a, S("e\xcc\x81t\xc3\xa9"), CASE_UPPER), S("E\xcc\x81T\xc3\x89"));
    CHECK_STR(text_change_case(a, S("hello wORLD don't stop_it"), CASE_TITLE),
              S("Hello World Don't Stop_It"));
    CHECK_STR(text_change_case(a, S("call(fooBar, HTTPServer, utf8Decode)"), CASE_SNAKE),
              S("call(foo_bar, http_server, utf8_decode)"));
    CHECK_STR(text_change_case(a, S("foo_bar-baz"), CASE_CAMEL), S("fooBarBaz"));
    CHECK_STR(text_change_case(a, S("_private_name"), CASE_CAMEL), S("_privateName"));
    CHECK_STR(text_change_case(a, S("FooBar_baz"), CASE_KEBAB), S("foo-bar-baz"));
    CHECK_STR(text_change_case(a, S("Hello World"), CASE_SNAKE), S("hello_world"));
    CHECK_STR(text_change_case(a, S("caff\xc3\xa8Latte"), CASE_SNAKE), S("caff\xc3\xa8_latte"));
    CHECK_STR(text_change_case(a, S("  a = b;"), CASE_CAMEL), S("  a = b;"));
    CHECK_STR(text_change_case(a, S(""), CASE_SNAKE), S(""));
    arena_free(a);
}

TEST(transform_order_lines) {
    Arena *a = arena_new(0);
    CHECK_STR(text_order_lines(a, S("b\na\nC\na"), LINES_SORT), S("C\na\na\nb"));
    CHECK_STR(text_order_lines(a, S("b\na\nC\na"), LINES_SORT_NOCASE), S("a\na\nb\nC"));
    CHECK_STR(text_order_lines(a, S("b\nB\nb"), LINES_SORT_NOCASE), S("B\nb\nb"));
    CHECK_STR(text_order_lines(a, S("1\n2\n3"), LINES_REVERSE), S("3\n2\n1"));
    CHECK_STR(text_order_lines(a, S("b\na\nb\na\nc"), LINES_UNIQUE), S("b\na\nc"));
    CHECK_STR(text_order_lines(a, S("x\n\nx\n"), LINES_UNIQUE), S("x\n"));
    arena_free(a);
}

TEST(editor_select_all_occurrences) {
    Buffer *b;
    Editor *ed = make("foo bar foo\nfoobar foo\n", &b);
    editor_set_cursor(ed, 1); // the word "foo", as a whole word: not inside "foobar"
    CHECK_EQ(editor_select_all_occurrences(ed), 3);
    CHECK(sel_is(ed, 0, 0, 3) && sel_is(ed, 1, 8, 11) && sel_is(ed, 2, 19, 22));
    CHECK(editor_primary(ed).start == 0);
    editor_select(ed, 12, 15); // selected text: anywhere
    CHECK_EQ(editor_select_all_occurrences(ed), 4);
    CHECK(editor_primary(ed).start == 12);
    CHECK(editor_find_set(ed, S("bar"), 0, NULL));
    CHECK_EQ(editor_find_select_all(ed), 2);
    CHECK(sel_is(ed, 0, 4, 7) && sel_is(ed, 1, 15, 18));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_column_selection) {
    Buffer *b;
    Editor *ed = make("abcdef\nab\nabcdef\n", &b);
    editor_select_columns(ed, (DisplayPoint){0, 1}, (DisplayPoint){2, 4});
    CHECK(editor_sel_count(ed) == 3 && sel_is(ed, 0, 1, 4) && sel_is(ed, 1, 8, 9) &&
          sel_is(ed, 2, 11, 14));
    // A row that ends before the left column is left out.
    editor_select_columns(ed, (DisplayPoint){0, 3}, (DisplayPoint){2, 5});
    CHECK(editor_sel_count(ed) == 2 && sel_is(ed, 0, 3, 5) && sel_is(ed, 1, 13, 15));
    // With no width, every row gets a cursor, at its end when it is short.
    editor_select_columns(ed, (DisplayPoint){0, 4}, (DisplayPoint){2, 4});
    CHECK(editor_sel_count(ed) == 3 && sel_is(ed, 1, 9, 9) && sel_is(ed, 2, 14, 14));
    // Right to left: the selections are reversed.
    editor_select_columns(ed, (DisplayPoint){0, 4}, (DisplayPoint){0, 2});
    CHECK(editor_sel_count(ed) == 1 && editor_sel(ed, 0).reversed && sel_is(ed, 0, 2, 4));
    // From the keyboard, a cursor grows into a column.
    editor_set_cursor(ed, 1);
    editor_extend_columns(ed, MOVE_DOWN);
    CHECK(editor_sel_count(ed) == 2 && sel_is(ed, 0, 1, 1) && sel_is(ed, 1, 8, 8));
    editor_extend_columns(ed, MOVE_RIGHT);
    CHECK(sel_is(ed, 0, 1, 2) && sel_is(ed, 1, 8, 9));
    editor_extend_columns(ed, MOVE_RIGHT); // past the end of "ab"
    editor_extend_columns(ed, MOVE_DOWN);
    CHECK(editor_sel_count(ed) == 3 && sel_is(ed, 0, 1, 3) && sel_is(ed, 1, 8, 9) &&
          sel_is(ed, 2, 11, 13));
    editor_extend_columns(ed, MOVE_LEFT);
    CHECK(sel_is(ed, 0, 1, 2) && sel_is(ed, 2, 11, 12));
    // Typing goes to every row.
    editor_type(ed, S("X"));
    CHECK(text_is(ed, "aXcdef\naX\naXcdef\n"));
    editor_free(ed);

    // A tab is one step, and the rectangle covers it.
    buf_free(b);
    ed = make("\tx\n\ty\n", &b);
    editor_set_cursor(ed, 0);
    editor_extend_columns(ed, MOVE_DOWN);
    editor_extend_columns(ed, MOVE_RIGHT);
    CHECK(editor_sel_count(ed) == 2 && sel_is(ed, 0, 0, 1) && sel_is(ed, 1, 3, 4));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_change_case_and_order_lines) {
    Buffer *b;
    Editor *ed = make("hello world\nfoo_bar\n", &b);
    editor_set_cursor(ed, 2); // the word at the cursor
    editor_change_case(ed, CASE_UPPER);
    CHECK(text_is(ed, "HELLO world\nfoo_bar\n") && CURSOR_AT(ed, 2));
    editor_select(ed, 12, 19);
    editor_change_case(ed, CASE_CAMEL);
    CHECK(text_is(ed, "HELLO world\nfooBar\n") && sel_is(ed, 0, 12, 18));
    // Two cursors in one word change it once; one undo step.
    editor_set_cursor(ed, 0);
    editor_add_selection(ed, 3, 3);
    editor_add_selection(ed, 8, 8);
    editor_change_case(ed, CASE_TITLE);
    CHECK(text_is(ed, "Hello World\nfooBar\n"));
    editor_undo(ed);
    CHECK(text_is(ed, "HELLO world\nfooBar\n"));
    editor_free(ed);
    buf_free(b);

    // A word whose bytes change length: the cursor stays on a character boundary.
    ed = make("\xc4\xb1\xc3\xa9", &b); // dotless i, e acute
    editor_set_cursor(ed, 2);
    editor_change_case(ed, CASE_UPPER);
    CHECK(text_is(ed, "I\xc3\x89") && CURSOR_AT(ed, 1));
    editor_free(ed);
    buf_free(b);

    ed = make("c\nb\na\nb\nz", &b);
    editor_select(ed, 0, 8); // ends at the start of "z": four lines
    editor_order_lines(ed, LINES_SORT);
    CHECK(text_is(ed, "a\nb\nb\nc\nz") && sel_is(ed, 0, 0, 7));
    editor_order_lines(ed, LINES_UNIQUE);
    CHECK(text_is(ed, "a\nb\nc\nz") && sel_is(ed, 0, 0, 5));
    editor_order_lines(ed, LINES_REVERSE);
    CHECK(text_is(ed, "c\nb\na\nz"));
    editor_undo(ed);
    CHECK(text_is(ed, "a\nb\nc\nz"));
    editor_set_cursor(ed, 0); // a single line: nothing
    editor_order_lines(ed, LINES_REVERSE);
    CHECK(text_is(ed, "a\nb\nc\nz"));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_trim_whitespace_and_final_newline) {
    Buffer *b;
    Editor *ed = make("a  \nb \t\nc  \n  \nx \r\ny", &b);
    CHECK(editor_trim_trailing_whitespace(ed, true, true)); // Markdown: two spaces stay
    CHECK(text_is(ed, "a  \nb\nc  \n\nx\r\ny"));
    CHECK(editor_trim_trailing_whitespace(ed, true, false));
    CHECK(text_is(ed, "a\nb\nc\n\nx\r\ny"));
    CHECK(!editor_trim_trailing_whitespace(ed, true, false));
    CHECK(editor_ensure_final_newline(ed));
    CHECK(text_is(ed, "a\nb\nc\n\nx\r\ny\n"));
    CHECK(!editor_ensure_final_newline(ed));
    editor_free(ed);
    buf_free(b);
    // Only the lines of the selection; the cursor at the end stays before the new line break.
    ed = make("a \nb \nc ", &b);
    editor_set_cursor(ed, 4);
    CHECK(editor_trim_trailing_whitespace(ed, false, false));
    CHECK(text_is(ed, "a \nb\nc "));
    editor_set_cursor(ed, 7);
    CHECK(editor_ensure_final_newline(ed) && CURSOR_AT(ed, 7));
    editor_free(ed);
    buf_free(b);
    ed = make("", &b);
    CHECK(!editor_ensure_final_newline(ed));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_join_and_insert_lines) {
    Buffer *b;
    Editor *ed = make("if (x) {   \n    call(a,\n        b);\n\n}\n", &b);
    editor_set_cursor(ed, 2);
    editor_join_lines(ed);
    // Trailing blanks and the next line's indentation become one space.
    CHECK(text_is(ed, "if (x) { call(a,\n        b);\n\n}\n") && CURSOR_AT(ed, 8));
    // A selection joins all its lines; next to a blank line no space is added.
    editor_select(ed, 0, 30); // to the start of "}": three lines
    editor_join_lines(ed);
    CHECK(text_is(ed, "if (x) { call(a, b);\n}\n"));
    editor_undo(ed);
    CHECK(text_is(ed, "if (x) { call(a,\n        b);\n\n}\n"));
    // On the last line, nothing to join.
    editor_set_cursor(ed, 33);
    editor_join_lines(ed);
    CHECK(text_is(ed, "if (x) { call(a,\n        b);\n\n}\n"));
    editor_free(ed);
    buf_free(b);
    // Insert a line below and above, with the line's indentation.
    ed = make("fn() {\n    a();\n}", &b);
    editor_set_cursor(ed, 10); // inside "a();"
    editor_insert_line(ed, false);
    CHECK(text_is(ed, "fn() {\n    a();\n    \n}") && CURSOR_AT(ed, 20));
    editor_set_cursor(ed, 10);
    editor_insert_line(ed, true);
    CHECK(text_is(ed, "fn() {\n    \n    a();\n    \n}") && CURSOR_AT(ed, 11));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_clipboard) {
    Arena *a = arena_new(0);
    Buffer *b;
    Editor *ed = make("alpha\nbeta\ngamma\n", &b);
    // No selection: the whole line.
    editor_set_cursor(ed, 7);
    CHECK_STR(editor_copy(ed, a, false), S("beta\n"));
    CHECK_STR(editor_copy(ed, a, true), S("beta\n"));
    CHECK(text_is(ed, "alpha\ngamma\n"));
    editor_set_cursor(ed, 0);
    editor_paste(ed, S("beta\n"));
    CHECK(text_is(ed, "beta\nalpha\ngamma\n"));
    // Several selections copy as lines and paste one per cursor.
    editor_select(ed, 0, 4);
    editor_add_selection(ed, 5, 10);
    Str two = editor_copy(ed, a, false);
    CHECK_STR(two, S("beta\nalpha"));
    editor_set_cursor(ed, 11);
    editor_add_selection(ed, 16, 16);
    editor_paste(ed, two);
    CHECK(text_is(ed, "beta\nalpha\nbetagammaalpha\n"));
    editor_undo(ed);
    CHECK(text_is(ed, "beta\nalpha\ngamma\n"));
    editor_free(ed);
    buf_free(b);
    arena_free(a);
}

TEST(editor_find_and_replace) {
    Buffer *b;
    Editor *ed = make("Foo foo food\nfoo_bar FOO\n", &b);
    CHECK(editor_find_set(ed, S("foo"), 0, NULL));
    CHECK_EQ(editor_find_count(ed), 5);
    CHECK(editor_find_set(ed, S("foo"), FIND_CASE, NULL));
    CHECK_EQ(editor_find_count(ed), 3);
    CHECK(editor_find_set(ed, S("foo"), FIND_WORD, NULL));
    CHECK_EQ(editor_find_count(ed), 3); // Foo, foo, FOO
    CHECK(editor_find_next(ed, false));
    CHECK(sel_is(ed, 0, 0, 3));
    CHECK_EQ(editor_find_current(ed), 0);
    CHECK(editor_find_next(ed, false) && sel_is(ed, 0, 4, 7));
    CHECK(editor_find_next(ed, false) && sel_is(ed, 0, 21, 24));
    CHECK(editor_find_next(ed, false) && sel_is(ed, 0, 0, 3)); // wraps
    CHECK(editor_find_next(ed, true) && sel_is(ed, 0, 21, 24));
    SelRange out[8];
    CHECK_EQ(editor_find_in_range(ed, 0, 12, out, 8), 2);

    // Regular expressions.
    const char *err = NULL;
    CHECK(!editor_find_set(ed, S("fo(o"), FIND_REGEX, &err));
    CHECK(err != NULL);
    CHECK(editor_find_set(ed, S("fo+\\w*"), FIND_REGEX | FIND_CASE, NULL));
    CHECK_EQ(editor_find_count(ed), 3); // foo, food, foo_bar

    // Replace one at a time, then the rest; results follow the edits.
    CHECK(editor_find_set(ed, S("foo"), FIND_CASE, NULL));
    editor_set_cursor(ed, 0);
    CHECK_EQ(editor_replace(ed, S("x"), false), 0); // first only selects
    CHECK_EQ(editor_replace(ed, S("x"), false), 1);
    CHECK(text_is(ed, "Foo x food\nfoo_bar FOO\n"));
    CHECK_EQ(editor_find_count(ed), 2);
    CHECK_EQ(editor_replace(ed, S("yy"), true), 2);
    CHECK(text_is(ed, "Foo x yyd\nyy_bar FOO\n"));
    editor_undo(ed); // one step for all
    CHECK(text_is(ed, "Foo x food\nfoo_bar FOO\n"));
    CHECK(editor_find_set(ed, S(""), 0, NULL));
    CHECK_EQ(editor_find_count(ed), 0);
    editor_free(ed);
    buf_free(b);
}

TEST(editor_word_line_selection_and_folds) {
    Buffer *b;
    Editor *ed = make("if x:\n    one two\n    three\nend\n", &b);
    editor_select_word_at(ed, 12, false);
    CHECK(sel_is(ed, 0, 10, 13));  // "one"
    editor_extend_by_word(ed, 16); // drag into "two"
    CHECK(sel_is(ed, 0, 10, 17));
    editor_extend_by_word(ed, 7); // drag back before the origin
    CHECK(sel_is(ed, 0, 6, 13));
    editor_select_line_at(ed, 12, false);
    CHECK(sel_is(ed, 0, 6, 18));
    editor_extend_by_line(ed, 20);
    CHECK(sel_is(ed, 0, 6, 28));
    editor_select_all(ed);
    CHECK(sel_is(ed, 0, 0, 32));

    editor_set_cursor(ed, 2);
    editor_toggle_fold(ed);
    DisplayMap *dm = editor_display(ed);
    CHECK_EQ(dmap_row_count(dm), 3);
    CHECK(dmap_is_fold_start(dm, 0));
    // Down skips the folded lines.
    editor_move(ed, MOVE_DOWN, false);
    CHECK(CURSOR_AT(ed, 30));
    // Putting the cursor inside folded text unfolds it.
    editor_set_cursor(ed, 12);
    CHECK_EQ(dmap_row_count(editor_display(ed)), 5);
    editor_set_cursor(ed, 0);
    editor_toggle_fold(ed);
    editor_toggle_fold(ed);
    CHECK_EQ(dmap_row_count(editor_display(ed)), 5);
    editor_free(ed);
    buf_free(b);
}

TEST(editor_follows_remote_edits) {
    Buffer *b;
    Editor *ed = make("hello world", &b);
    Buffer *peer = buf_new(2, S("hello world"));
    editor_set_publish_selections(ed, true);
    editor_select(ed, 6, 11);
    // The peer types before and inside the selection.
    buf_apply(b, buf_edit(peer, 0, 0, S(">> ")));
    buf_apply(b, buf_edit(peer, 11, 11, S("__")));
    CHECK(text_is(ed, ">> hello wo__rld"));
    CHECK(sel_is(ed, 0, 9, 16));
    // Text typed by the peer exactly at the cursor lands after it.
    editor_set_cursor(ed, 3);
    buf_apply(b, buf_edit(peer, 3, 3, S("X")));
    CHECK(CURSOR_AT(ed, 3));
    // The published selection is what the peer would draw.
    u32 count = 0;
    const Selection *mine = buf_selections(b, 1, &count);
    CHECK_EQ(count, 1);
    CHECK_EQ(buf_anchor_offset(b, mine[0].start), 3);
    // Local undo leaves the peer's text alone.
    editor_set_time(ed, 50000);
    type(ed, "me");
    editor_undo(ed);
    CHECK(text_is(ed, ">> Xhello wo__rld"));
    editor_free(ed);
    buf_free(b);
    buf_free(peer);
}

TEST(editor_uses_syntax) {
    LanguageRegistry *reg = registry_new(true);
    Buffer *b =
        buf_new(1, S("int main(void) {\n    int x = call(1,\n             2);\n    if (x) {\n"
                     "        go();\n    }\n    return x;\n}\n"));
    Editor *ed = editor_new(b);
    Syntax *syn = syntax_new(b, reg, registry_find(reg, S("c")), NULL);
    editor_set_syntax(ed, syn);
    // After a wrapped call the next line returns to the block's indentation,
    // which the text of the current line alone could not tell.
    editor_set_cursor(ed, rope_line_end(buf_text(b), 2));
    editor_newline(ed);
    type(ed, "y();");
    ArenaMark scratch = scratch_begin(NULL);
    Str line = rope_to_str(buf_text(b), scratch.arena);
    CHECK(str_find(line, S("             2);\n    y();\n")) != STR_NPOS);
    scratch_end(scratch);
    // Folding follows the syntax block: the if, up to the line before its brace.
    editor_set_cursor(ed, rope_line_start(buf_text(b), 4));
    editor_toggle_fold(ed);
    DisplayMap *dm = editor_display(ed);
    CHECK(dmap_is_fold_start(dm, 4) && dmap_is_hidden(dm, 5) && !dmap_is_hidden(dm, 6));
    editor_toggle_fold(ed);
    // Grow the selection by syntax node and come back the same way.
    u32 at = rope_line_start(buf_text(b), 5) + 8; // "go"
    editor_set_cursor(ed, at);
    editor_select_larger_node(ed);
    CHECK(sel_is(ed, 0, at, at + 2)); // go
    editor_select_larger_node(ed);
    CHECK(sel_is(ed, 0, at, at + 4)); // go()
    editor_select_larger_node(ed);
    CHECK(sel_is(ed, 0, at, at + 5)); // go();
    editor_select_smaller_node(ed);
    CHECK(sel_is(ed, 0, at, at + 4));
    editor_select_smaller_node(ed);
    editor_select_smaller_node(ed);
    CHECK(CURSOR_AT(ed, at));
    editor_select_smaller_node(ed); // nothing left to shrink to
    CHECK(CURSOR_AT(ed, at));
    // Moving the cursor forgets the way back.
    editor_select_larger_node(ed);
    editor_move(ed, MOVE_RIGHT, false);
    editor_select_smaller_node(ed);
    CHECK(CURSOR_AT(ed, at + 2));
    syntax_free(syn);
    editor_free(ed);
    buf_free(b);
    registry_free(reg);
}

TEST(editor_brackets_ignore_strings_with_syntax) {
    LanguageRegistry *reg = registry_new(true);
    const char *src = "void f(void) {\n    puts(\"} not a brace {\");\n}\n";
    Buffer *b = buf_new(1, str_from_cstr(src));
    Editor *ed = editor_new(b);
    u32 open, close;
    u32 first = (u32)str_find(str_from_cstr(src), S("{"));
    u32 last = (u32)strlen(src) - 2;
    // Counting brackets in the text pairs the function's brace with the one
    // inside the string.
    editor_set_cursor(ed, first);
    CHECK(editor_matching_bracket(ed, &open, &close) && close != last);
    // With the syntax tree it finds the real one, and a brace inside the
    // string has no partner at all.
    Syntax *syn = syntax_new(b, reg, registry_find(reg, S("c")), NULL);
    editor_set_syntax(ed, syn);
    CHECK(editor_matching_bracket(ed, &open, &close) && open == first && close == last);
    editor_jump_to_bracket(ed);
    CHECK(CURSOR_AT(ed, last));
    // A brace inside the string has no partner: the quote before the cursor is what pairs.
    u32 brace = (u32)str_find(str_from_cstr(src), S("} not"));
    editor_set_cursor(ed, brace);
    CHECK(editor_matching_bracket(ed, &open, &close) && open == brace - 1 &&
          close == (u32)str_find(str_from_cstr(src), S("\");")));
    editor_set_cursor(ed, brace + 1);
    CHECK(!editor_matching_bracket(ed, &open, &close));
    syntax_free(syn);
    editor_free(ed);
    buf_free(b);
    registry_free(reg);
}

// The two ends of the pair at the cursor, or false.
static bool pair_at(Editor *ed, u32 cursor, u32 *open, u32 *close) {
    editor_set_cursor(ed, cursor);
    return editor_matching_bracket(ed, open, close);
}

TEST(editor_quotes_match_along_the_line) {
    Buffer *b;
    //                 0         1         2         3
    //                 0123456789012345678901234567890123456789
    Editor *ed = make("a = 'x' + \"y\\\"z\" + `w` + it's 'q\nn'", &b);
    u32 open, close;
    CHECK(pair_at(ed, 4, &open, &close) && open == 4 && close == 6);
    CHECK(pair_at(ed, 7, &open, &close) && open == 4 && close == 6); // the quote before
    // An escaped quote is not one.
    CHECK(pair_at(ed, 10, &open, &close) && open == 10 && close == 15);
    CHECK(pair_at(ed, 15, &open, &close) && open == 10 && close == 15);
    CHECK(!pair_at(ed, 13, &open, &close));
    CHECK(pair_at(ed, 19, &open, &close) && open == 19 && close == 21);
    // An apostrophe between letters is not a quote; a quote left alone on its line pairs with
    // nothing on the next one.
    CHECK(!pair_at(ed, 27, &open, &close));
    CHECK(!pair_at(ed, 30, &open, &close));
    CHECK(!pair_at(ed, 34, &open, &close));
    editor_jump_to_bracket(ed);
    CHECK(CURSOR_AT(ed, 34));
    CHECK(pair_at(ed, 4, &open, &close));
    editor_jump_to_bracket(ed);
    CHECK(CURSOR_AT(ed, 6));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_quotes_match_with_syntax) {
    LanguageRegistry *reg = registry_new(true);
    const char *src = "s = f'{a}' + \"\"\"it's\n\"\"\"  # don't 'x'\nt = ''\n";
    Buffer *b = buf_new(1, str_from_cstr(src));
    Editor *ed = editor_new(b);
    Syntax *syn = syntax_new(b, reg, registry_find(reg, S("python")), NULL);
    editor_set_syntax(ed, syn);
    Str text = str_from_cstr(src);
    u32 open, close, f = (u32)str_find(text, S("'{")), triple = (u32)str_find(text, S("\"\"\"i"));
    u32 end = (u32)str_find(text, S("\"\"\"  ")) + 2;
    CHECK(pair_at(ed, f, &open, &close) && open == f && close == f + 4);
    CHECK(pair_at(ed, f + 4, &open, &close) && open == f && close == f + 4);
    // A string of three quotes pairs its outer ones, and spans lines.
    CHECK(pair_at(ed, triple, &open, &close) && open == triple && close == end);
    CHECK(pair_at(ed, end, &open, &close) && open == triple && close == end);
    // An apostrophe inside the string, or quotes in a comment, are not quotes.
    CHECK(!pair_at(ed, triple + 5, &open, &close));
    CHECK(!pair_at(ed, (u32)str_find(text, S("'x'")), &open, &close));
    u32 empty = (u32)str_find(text, S("''\n"));
    CHECK(pair_at(ed, empty, &open, &close) && open == empty && close == empty + 1);
    syntax_free(syn);
    editor_free(ed);
    buf_free(b);
    registry_free(reg);
}

TEST(editor_backticks_match_with_syntax) {
    LanguageRegistry *reg = registry_new(true);
    const char *src = "let s = `a ${'b'}\nc`; // it's `x`\n";
    Buffer *b = buf_new(1, str_from_cstr(src));
    Editor *ed = editor_new(b);
    Syntax *syn = syntax_new(b, reg, registry_find(reg, S("javascript")), NULL);
    editor_set_syntax(ed, syn);
    Str text = str_from_cstr(src);
    u32 open, close, start = (u32)str_find(text, S("`a")), last = (u32)str_find(text, S("`;"));
    u32 inner = (u32)str_find(text, S("'b'"));
    CHECK(pair_at(ed, start, &open, &close) && open == start && close == last);
    CHECK(pair_at(ed, last, &open, &close) && open == start && close == last);
    CHECK(pair_at(ed, inner, &open, &close) && open == inner && close == inner + 2);
    CHECK(!pair_at(ed, (u32)str_find(text, S("`x")), &open, &close));
    syntax_free(syn);
    editor_free(ed);
    buf_free(b);
    registry_free(reg);
}

TEST(editor_typing_a_second_later_is_a_new_undo_step) {
    Buffer *b;
    Editor *ed = make("", &b);
    editor_set_time(ed, 1000);
    type(ed, "a");
    editor_set_time(ed, 1999);
    type(ed, "b");
    editor_set_time(ed, 2999);
    type(ed, "c");
    editor_undo(ed);
    CHECK(text_is(ed, "ab"));
    editor_undo(ed);
    CHECK(text_is(ed, ""));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_group_is_one_undo_step) {
    Buffer *b;
    Editor *ed = make("one\ntwo\n", &b);
    // A step from before the group stays its own.
    editor_set_time(ed, 1000);
    type(ed, "x");
    editor_set_time(ed, 1100);
    editor_group_begin(ed);
    type(ed, "y");
    editor_move(ed, MOVE_LINE_END, false);
    editor_insert(ed, S(";"));
    editor_move(ed, MOVE_DOWN, false);
    editor_delete(ed, MOVE_LEFT);
    editor_group_end(ed);
    CHECK(text_is(ed, "xyone;\ntw\n") && CURSOR_AT(ed, 9));
    // What is typed right after the group is not part of it.
    editor_set_time(ed, 1200);
    type(ed, "z");
    editor_undo(ed);
    CHECK(text_is(ed, "xyone;\ntw\n") && CURSOR_AT(ed, 9));
    editor_undo(ed);
    CHECK(text_is(ed, "xone\ntwo\n") && CURSOR_AT(ed, 1));
    editor_redo(ed);
    CHECK(text_is(ed, "xyone;\ntw\n") && CURSOR_AT(ed, 9));
    editor_undo(ed);
    editor_undo(ed);
    CHECK(text_is(ed, "one\ntwo\n") && CURSOR_AT(ed, 0));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_group_with_an_undo_inside) {
    Buffer *b;
    Editor *ed = make("", &b);
    editor_set_time(ed, 1000);
    editor_group_begin(ed);
    editor_insert(ed, S("a"));
    editor_insert(ed, S("b"));
    // The undo takes back the group so far; what follows is a step of the group again.
    editor_undo(ed);
    CHECK(text_is(ed, ""));
    editor_insert(ed, S("c"));
    editor_insert(ed, S("d"));
    editor_group_end(ed);
    CHECK(text_is(ed, "cd"));
    editor_undo(ed);
    CHECK(text_is(ed, ""));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_group_ends_where_it_ends) {
    Buffer *b;
    Editor *ed = make("", &b);
    editor_set_time(ed, 1000);
    editor_group_begin(ed);
    editor_insert(ed, S("a"));
    editor_group_end(ed);
    editor_insert(ed, S("b"));
    editor_insert(ed, S("c"));
    editor_undo(ed);
    CHECK(text_is(ed, "ab"));
    editor_undo(ed);
    CHECK(text_is(ed, "a"));
    // A group that begins after an edit does not take that edit in.
    editor_group_begin(ed);
    editor_insert(ed, S("d"));
    editor_insert(ed, S("e"));
    editor_group_end(ed);
    editor_undo(ed);
    CHECK(text_is(ed, "a"));
    // Typing right after a group that ended with typing starts a step.
    editor_group_begin(ed);
    type(ed, "f");
    editor_group_end(ed);
    type(ed, "g");
    editor_undo(ed);
    CHECK(text_is(ed, "af"));
    editor_free(ed);
    buf_free(b);
}

// The text is copied into a buffer of its exact size, so that a read past its end is seen.
static u32 count_hits_max(const char *query, u32 flags, const char *text, u32 max,
                          SearchHit *first) {
    Search *s = search_new(str_from_cstr(query), flags, NULL);
    usize len = strlen(text);
    char *exact = malloc(len ? len : 1);
    memcpy(exact, text, len);
    SearchHits hits = {0};
    if (s) search_all(s, (Str){exact, len}, max, &hits);
    u32 n = (u32)hits.len;
    if (first) *first = n ? hits.items[0] : (SearchHit){0, 0};
    array_free(&hits);
    search_free(s);
    free(exact);
    return n;
}

static u32 count_hits(const char *query, u32 flags, const char *text, SearchHit *first) {
    return count_hits_max(query, flags, text, 1000, first);
}

// Find skips the empty matches of a pattern such as x*; a substitution keeps them, and moves
// past each by one whole character.
TEST(search_empty_matches_only_when_asked) {
    Search *s = search_new(S("x*"), FIND_REGEX, NULL);
    SearchHits hits = {0};
    search_all(s, S("a\xC3\xA9xx"), 100, &hits);
    CHECK_EQ(hits.len, 1);
    array_clear(&hits);
    search_all_with_empty(s, S("a\xC3\xA9xx"), 100, &hits);
    CHECK_EQ(hits.len, 4); // before a, before é, xx, and at the end
    if (hits.len == 4) {
        CHECK_EQ(hits.items[1].start, 1);
        CHECK_EQ(hits.items[2].start, 3);
        CHECK_EQ(hits.items[2].end, 5);
        CHECK_EQ(hits.items[3].start, 5);
    }
    array_clear(&hits);
    search_all_with_empty(s, S("abc"), 2, &hits);
    CHECK_EQ(hits.len, 2);
    search_free(s);
    s = search_new(S("b"), 0, NULL);
    array_clear(&hits);
    search_all_with_empty(s, S("abcb"), 100, &hits);
    CHECK_EQ(hits.len, 2);
    search_free(s);
    array_free(&hits);
}

TEST(search_ignoring_case_folds_every_script) {
    SearchHit h;
    CHECK_EQ(count_hits("hello", 0, "Hello HELLO hello", NULL), 3);
    CHECK_EQ(count_hits("hello", FIND_CASE, "Hello HELLO hello", NULL), 1);
    // é and É, a Greek word with its final sigma, Cyrillic, Georgian.
    CHECK_EQ(count_hits("\xC3\xA9t\xC3\xA9", 0, "\xC3\x89T\xC3\x89 \xC3\xA9t\xC3\xA9", &h), 2);
    CHECK_EQ(h.start, 0);
    CHECK_EQ(h.end, 5);
    CHECK_EQ(
        count_hits("\xCE\xBF\xCE\xB4\xCF\x8C\xCF\x82", 0, "\xCE\x9F\xCE\x94\xCF\x8C\xCE\xA3", NULL),
        1); // οδός, ΟΔόΣ
    CHECK_EQ(count_hits("\xD0\xBC\xD0\xB8\xD1\x80", 0, "\xD0\x9C\xD0\x98\xD0\xA0", NULL), 1);
    CHECK_EQ(count_hits("\xE1\x82\xA0", 0, "\xE2\xB4\x80", NULL), 1);
    // A match may be longer or shorter in bytes than the query: K is three bytes, k one.
    CHECK_EQ(count_hits("ok", 0, "O\xE2\x84\xAA!", &h), 1);
    CHECK_EQ(h.end, 4);
    CHECK_EQ(count_hits("O\xE2\x84\xAA", 0, "xok", &h), 1);
    CHECK_EQ(h.start, 1);
    CHECK_EQ(h.end, 3);
    CHECK_EQ(count_hits("\xC5\xBF", 0, "S s", NULL), 2); // long s
    // Matches do not overlap, and whole word still holds.
    CHECK_EQ(count_hits("aa", 0, "AAAA", NULL), 2);
    CHECK_EQ(count_hits("\xC3\xA9", FIND_WORD, "\xC3\x89 x\xC3\x89", NULL), 1);
    CHECK_EQ(count_hits("\xC3\xA9", FIND_CASE, "\xC3\x89", NULL), 0);
    // ß and İ have no simple folding: they match only themselves.
    CHECK_EQ(count_hits("\xC3\x9F", 0, "ss SS \xC3\x9F", NULL), 1);
    CHECK_EQ(count_hits("i", 0, "\xC4\xB0", NULL), 0);
}

TEST(search_stays_inside_its_text) {
    SearchHit h;
    // A query or a text cut in the middle of a character, a text that ends inside a match.
    CHECK_EQ(count_hits("x\xC3", 0, "x\xC3", NULL), 1);
    CHECK_EQ(count_hits("abc", 0, "ab", NULL), 0);
    CHECK_EQ(count_hits("a\xC3\xA9", 0, "A\xC3", NULL), 0);
    // With match case: at the very start and the very end, and no more than asked for.
    CHECK_EQ(count_hits("abc", FIND_CASE, "abcx", &h), 1);
    CHECK_EQ(h.start, 0);
    CHECK_EQ(count_hits("abc", FIND_CASE, "x abc", &h), 1);
    CHECK_EQ(h.start, 2);
    CHECK_EQ(count_hits("ab", FIND_CASE, "aab", &h), 1); // the last place it can start
    CHECK_EQ(h.start, 1);
    CHECK_EQ(count_hits_max("a", FIND_CASE, "a a a", 2, NULL), 2);
    CHECK_EQ(count_hits_max("a", 0, "A a A", 2, NULL), 2);
    CHECK_EQ(count_hits_max("a", FIND_REGEX, "A a A", 2, NULL), 2);
}

TEST(transform_swap_case) {
    Arena *a = arena_new(0);
    CHECK_STR(text_change_case(a, S("Hello wORLD 42_x"), CASE_SWAP), S("hELLO World 42_X"));
    CHECK_STR(text_change_case(a, S("\xc3\x80\xc3\xa9\xce\xa3\xcf\x83"), CASE_SWAP),
              S("\xc3\xa0\xc3\x89\xcf\x83\xce\xa3"));                        // Àé Σσ
    CHECK_STR(text_change_case(a, S("\xc3\x9f"), CASE_SWAP), S("\xc3\x9f")); // ß stays
    arena_free(a);
}

// The text is copied into a buffer of its exact size, so that a read past its end is seen.
static Str wrap(Arena *a, const char *s, u32 width, const char *comment, bool stars) {
    WrapOptions o = {width, 4, str_from_cstr(comment), stars};
    usize len = strlen(s);
    char *exact = malloc(len ? len : 1);
    memcpy(exact, s, len);
    Str out = text_wrap_paragraphs(a, (Str){exact, len}, o);
    free(exact);
    return out;
}

TEST(transform_wrap_paragraphs) {
    Arena *a = arena_new(0);
    CHECK_STR(wrap(a, "one two three four five", 10, "", false), S("one two\nthree four\nfive"));
    // Lines are joined again before they are filled; blank lines separate paragraphs.
    CHECK_STR(wrap(a, "one\ntwo three\n\nfour   five six", 9, "", false),
              S("one two\nthree\n\nfour five\nsix"));
    // A word longer than the width gets a line of its own.
    CHECK_STR(wrap(a, "a supercalifragilistic b", 5, "", false), S("a\nsupercalifragilistic\nb"));
    // The indentation and the comment markers stay on every line.
    CHECK_STR(wrap(a, "    // one two three four", 17, "//", false),
              S("    // one two\n    // three four"));
    CHECK_STR(wrap(a, "/// one two three", 12, "//", false), S("/// one two\n/// three"));
    CHECK_STR(wrap(a, "# a b c d e f", 7, "#", false), S("# a b c\n# d e f"));
    CHECK_STR(wrap(a, "/*\n * one two three\n */", 12, "//", true),
              S("/*\n * one two\n * three\n */"));
    CHECK_STR(wrap(a, "> quoted text here", 10, "", false), S("> quoted\n> text\n> here"));
    // A list item goes on under its text; each item is a paragraph of its own.
    CHECK_STR(wrap(a, "- one two three\n- four", 9, "", false), S("- one two\n  three\n- four"));
    CHECK_STR(wrap(a, "12. one two three", 10, "", false), S("12. one\n    two\n    three"));
    // The second line's prefix is the one for the lines after the first: a hanging indent.
    CHECK_STR(wrap(a, "Note: one two\n      three four", 14, "", false),
              S("Note: one two\n      three\n      four"));
    // Code and a comment after it are different paragraphs; a comment line with nothing after
    // its marker separates them too.
    CHECK_STR(wrap(a, "x = 1\n// a b\n//\n// c", 20, "//", false), S("x = 1\n// a b\n//\n// c"));
    // Tabs count to their stop; wide characters count two columns.
    CHECK_STR(wrap(a, "\tab cd", 7, "", false), S("\tab\n\tcd"));
    CHECK_STR(wrap(a, "\xe4\xb8\xad\xe6\x96\x87 \xe4\xb8\xad", 5, "", false),
              S("\xe4\xb8\xad\xe6\x96\x87\n\xe4\xb8\xad"));
    // Lines ending with CR keep it, the last of each paragraph too.
    CHECK_STR(wrap(a, "a b\r\nc\r", 3, "", false), S("a b\r\nc\r"));
    CHECK_STR(wrap(a, "a b c\r\n\r\nd\r\n", 3, "", false), S("a b\r\nc\r\n\r\nd\r\n"));
    CHECK_STR(wrap(a, "- a b\r\n- c\r\n", 3, "", false), S("- a\r\n  b\r\n- c\r\n"));
    CHECK_STR(wrap(a, "", 10, "", false), S(""));
    CHECK_STR(wrap(a, "  \n", 10, "", false), S("  \n"));
    // A marker of several different characters; a lone star is a line of the block comment.
    CHECK_STR(wrap(a, "rem aaa bbb", 7, "rem", false), S("rem aaa\nrem bbb"));
    CHECK_STR(wrap(a, " * aa bb\n *\n * cc", 80, "//", true), S(" * aa bb\n *\n * cc"));
    // Texts that end inside a prefix.
    CHECK_STR(wrap(a, "a b\n  ", 3, "", true), S("a b\n  "));
    CHECK_STR(wrap(a, "a b\n//", 3, "//", false), S("a b\n//"));
    CHECK_STR(wrap(a, "a b\n>", 3, "", false), S("a b\n>"));
    CHECK_STR(wrap(a, "a b\n *", 3, "", true), S("a b\n *"));
    CHECK_STR(wrap(a, "a b\n1", 3, "", false), S("a b\n1"));
    CHECK_STR(wrap(a, "\na b", 80, "", false), S("\na b"));
    // List markers: -, + and * (when stars are not comment decorations), numbers with . or ),
    // always followed by a blank; up to nine digits.
    CHECK_STR(wrap(a, "+ a b", 3, "", false), S("+ a\n  b"));
    CHECK_STR(wrap(a, "* a b", 3, "", false), S("* a\n  b"));
    CHECK_STR(wrap(a, "* a b", 3, "", true), S("* a\n* b"));
    CHECK_STR(wrap(a, "1) a b", 4, "", false), S("1) a\n   b"));
    CHECK_STR(wrap(a, "-x y", 2, "", false), S("-x\ny"));
    CHECK_STR(wrap(a, "1.x y", 3, "", false), S("1.x\ny"));
    CHECK_STR(wrap(a, "1. a\n2.", 80, "", false), S("1. a 2."));
    CHECK_STR(wrap(a, "123456789. a b", 13, "", false), S("123456789. a\n           b"));
    CHECK_STR(wrap(a, "1234567890. a b", 13, "", false), S("1234567890. a\nb"));
    // An item's next lines join it; a line with other decorations is another paragraph.
    CHECK_STR(wrap(a, "- a\n  b c", 5, "", false), S("- a b\n  c"));
    CHECK_STR(wrap(a, "// a\nb", 80, "//", false), S("// a\nb"));
    CHECK_STR(wrap(a, "> a\n>> b", 80, "", false), S("> a\n>> b"));
    // A tab goes to the next stop from where it is, at most 16 columns wide.
    CHECK_STR(wrap(a, " \tab cd", 9, "", false), S(" \tab cd"));
    CHECK_STR(wrap(a, " \tab cd", 8, "", false), S(" \tab\n \tcd"));
    WrapOptions wide = {18, 100, S(""), false};
    CHECK_STR(text_wrap_paragraphs(a, S("\ta b"), wide), S("\ta\n\tb"));
    wide.width = 19;
    CHECK_STR(text_wrap_paragraphs(a, S("\ta b"), wide), S("\ta b"));
    wide.tab_width = 0; // taken as 1
    CHECK_STR(text_wrap_paragraphs(a, S("\ta b"), wide), S("\ta b"));
    arena_free(a);
}

TEST(editor_pairs_quotes_and_backticks) {
    Buffer *b;
    Editor *ed = make("", &b);
    type(ed, "'");
    CHECK(text_is(ed, "''") && CURSOR_AT(ed, 1));
    type(ed, "a'"); // steps over the closer
    CHECK(text_is(ed, "'a'") && CURSOR_AT(ed, 3));
    type(ed, " don't");
    CHECK(text_is(ed, "'a' don't")); // an apostrophe after a letter is not paired
    // Backticks pair only where they are asked for.
    type(ed, " `");
    CHECK(text_is(ed, "'a' don't `"));
    editor_set_pairs(ed, S("([{\"'`"));
    type(ed, " `");
    CHECK(text_is(ed, "'a' don't ` ``"));
    editor_delete(ed, MOVE_LEFT); // an empty pair goes together
    CHECK(text_is(ed, "'a' don't ` "));
    editor_select(ed, 0, 3);
    type(ed, "`"); // wraps a selection
    CHECK(text_is(ed, "`'a'` don't ` ") && sel_is(ed, 0, 1, 4));
    // With no pairs, typing writes only what is typed, and a closer is not stepped over.
    editor_set_pairs(ed, S(""));
    editor_set_cursor(ed, 0);
    type(ed, "(\")");
    CHECK(text_is(ed, "(\")`'a'` don't ` "));
    editor_set_cursor(ed, 1);
    type(ed, "\"");
    CHECK(text_is(ed, "(\"\")`'a'` don't ` "));
    // Unknown openers are ignored.
    editor_set_pairs(ed, S("<(x"));
    editor_move(ed, MOVE_DOC_END, false);
    type(ed, "<(");
    CHECK(text_is(ed, "(\"\")`'a'` don't ` <()"));
    editor_free(ed);
    buf_free(b);

    // The openers given replace the previous ones, the first one counts, and one given twice
    // or not an opener at all is left out.
    ed = make("", &b);
    editor_set_pairs(ed, S("("));
    editor_set_pairs(ed, S("'"));
    type(ed, "(");
    CHECK(text_is(ed, "("));
    type(ed, " '");
    CHECK(text_is(ed, "( ''"));
    editor_set_pairs(ed, S("x[[x"));
    editor_move(ed, MOVE_DOC_END, false);
    type(ed, "x[");
    CHECK(text_is(ed, "( ''x[]"));
    editor_free(ed);
    buf_free(b);

    // Enter after anything but an opener, at the end of the text, adds one line only.
    ed = make("x", &b);
    editor_set_cursor(ed, 1);
    editor_newline(ed);
    CHECK(text_is(ed, "x\n"));
    editor_free(ed);
    buf_free(b);

    // Enter between quotes does not open a block: only brackets do.
    ed = make("x = \"\"", &b);
    editor_set_cursor(ed, 5);
    editor_newline(ed);
    CHECK(text_is(ed, "x = \"\n\""));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_expand_to_line) {
    Buffer *b;
    Editor *ed = make("one\ntwo\nthree", &b);
    editor_set_cursor(ed, 5);
    editor_expand_to_line(ed);
    CHECK(sel_is(ed, 0, 4, 8));
    editor_expand_to_line(ed); // whole lines already: one more
    CHECK(sel_is(ed, 0, 4, 13));
    editor_expand_to_line(ed); // the last line has no break: nothing more
    CHECK(sel_is(ed, 0, 4, 13));
    // A selection over parts of two lines takes both whole; each cursor its own line.
    editor_select(ed, 1, 5);
    editor_expand_to_line(ed);
    CHECK(sel_is(ed, 0, 0, 8));
    editor_set_cursor(ed, 0);
    editor_add_selection(ed, 9, 9);
    editor_expand_to_line(ed);
    CHECK(editor_sel_count(ed) == 2 && sel_is(ed, 0, 0, 4) && sel_is(ed, 1, 8, 13));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_expand_to_brackets) {
    Buffer *b;
    //               0123456789012345678901
    Editor *ed = make("f(a, [b, c], {d})", &b);
    editor_set_cursor(ed, 7);
    CHECK(editor_expand_to_brackets(ed));
    CHECK(sel_is(ed, 0, 6, 10)); // inside [ ]
    CHECK(editor_expand_to_brackets(ed));
    CHECK(sel_is(ed, 0, 5, 11)); // the brackets too
    CHECK(editor_expand_to_brackets(ed));
    CHECK(sel_is(ed, 0, 2, 16)); // inside ( )
    CHECK(editor_expand_to_brackets(ed));
    CHECK(sel_is(ed, 0, 1, 17));
    CHECK(!editor_expand_to_brackets(ed)); // nothing around
    CHECK(sel_is(ed, 0, 1, 17));
    // Brackets of another kind in between must balance; ((x)) grows by one pair at a time.
    editor_free(ed);
    buf_free(b);
    ed = make("((x))", &b);
    editor_set_cursor(ed, 2);
    editor_expand_to_brackets(ed);
    CHECK(sel_is(ed, 0, 2, 3));
    editor_expand_to_brackets(ed);
    CHECK(sel_is(ed, 0, 1, 4));
    editor_expand_to_brackets(ed);
    CHECK(sel_is(ed, 0, 0, 5));
    editor_free(ed);
    buf_free(b);
    ed = make("(a ] b)", &b);
    editor_set_cursor(ed, 5);
    CHECK(!editor_expand_to_brackets(ed));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_expand_to_brackets_skips_strings_with_syntax) {
    LanguageRegistry *reg = registry_new(true);
    const char *src = "f(\"(\", x);";
    Buffer *b = buf_new(1, str_from_cstr(src));
    Editor *ed = editor_new(b);
    Syntax *syn = syntax_new(b, reg, registry_find(reg, S("c")), NULL);
    editor_set_syntax(ed, syn);
    editor_set_cursor(ed, 7); // at x
    CHECK(editor_expand_to_brackets(ed));
    CHECK(sel_is(ed, 0, 2, 8));
    syntax_free(syn);
    editor_free(ed);
    buf_free(b);
    registry_free(reg);
}

TEST(editor_expand_to_indentation) {
    Buffer *b;
    Editor *ed = make("def f():\n    a = 1\n\n    if a:\n        b\n    c\nend\n", &b);
    editor_set_cursor(ed, 15); // in "a = 1"
    CHECK(editor_expand_to_indentation(ed));
    CHECK(sel_is(ed, 0, 9, 46)); // from "    a = 1" to "    c", the blank line between too
    CHECK(editor_expand_to_indentation(ed)); // then the level around: every line
    CHECK(sel_is(ed, 0, 0, 50));
    editor_set_cursor(ed, 39); // in "b": only its line
    CHECK(editor_expand_to_indentation(ed));
    CHECK(sel_is(ed, 0, 30, 40));
    editor_set_cursor(ed, 19); // a blank line has no indentation to go by
    CHECK(!editor_expand_to_indentation(ed));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_expand_to_tag) {
    Buffer *b;
    const char *src = "<div><p>one <b>two</b></p><br></div>";
    Editor *ed = make(src, &b);
    u32 two = (u32)str_find(str_from_cstr(src), S("two"));
    editor_set_cursor(ed, two + 1);
    CHECK(editor_expand_to_tag(ed, false, false));
    CHECK(sel_is(ed, 0, two, two + 3)); // inside <b>
    CHECK(editor_expand_to_tag(ed, false, false));
    CHECK(sel_is(ed, 0, two - 3, two + 7)); // <b>two</b>
    CHECK(editor_expand_to_tag(ed, false, false));
    CHECK(sel_is(ed, 0, 8, two + 7)); // inside <p>
    CHECK(editor_expand_to_tag(ed, false, false));
    CHECK(sel_is(ed, 0, 5, two + 11)); // <p>...</p>
    CHECK(editor_expand_to_tag(ed, false, false));
    CHECK(sel_is(ed, 0, 5, (u32)strlen(src) - 6)); // inside <div>; <br> is void
    CHECK(editor_expand_to_tag(ed, false, false));
    CHECK(sel_is(ed, 0, 0, (u32)strlen(src)));
    CHECK(!editor_expand_to_tag(ed, false, false));
    editor_free(ed);
    buf_free(b);
}

TEST(html_enclosing_element) {
    HtmlElement el;
    Str s = S("<a><b/>x<!-- </a> --></a>");
    CHECK(html_enclosing_element(s, 7, 7, false, true, &el));
    CHECK_EQ(el.open_start, 0);
    CHECK_EQ(el.open_end, 3);
    CHECK_EQ(el.close_start, 21);
    CHECK_EQ(el.close_end, 25);
    CHECK(!html_enclosing_element(s, 0, 25, false, true, &el));
    // HTML: <li> left open is closed by its list; names ignore case.
    s = S("<UL><li>one<li>two</ul>");
    CHECK(html_enclosing_element(s, 16, 16, false, false, &el));
    CHECK_EQ(el.open_start, 0);
    CHECK_EQ(el.close_end, (u32)s.len);
    // JSX fragments.
    s = S("<>x</>");
    CHECK(html_enclosing_element(s, 2, 3, true, false, &el));
    CHECK_EQ(el.open_end, 2);
    CHECK_EQ(el.close_start, 3);
    CHECK(!html_enclosing_element(S("<a>"), 3, 3, false, false, &el));
    CHECK(!html_enclosing_element(S("x"), 2, 1, false, false, &el));
    CHECK(!html_enclosing_element(S("<a>x</a>"), 1, 9, false, false, &el)); // past the end
    // <br> is void in HTML, an element like another in JSX.
    s = S("<br>x</br>");
    CHECK(!html_enclosing_element(s, 4, 4, false, false, &el));
    CHECK(html_enclosing_element(s, 4, 4, true, false, &el));
    // A closing tag with no opening one is passed over; an element before the selection, or
    // equal to it, is not around it.
    s = S("<i>y</i><a>x</b></a>");
    CHECK(html_enclosing_element(s, 11, 11, false, false, &el));
    CHECK_EQ(el.open_start, 8);
    s = S("<a><a>x</a></a>");
    CHECK(html_enclosing_element(s, 3, 11, false, false, &el)); // the inner one, whole
    CHECK_EQ(el.open_start, 0);
    CHECK_EQ(el.close_end, 15);
    // A selection that starts or ends with the element's tags is inside it.
    s = S("<b>x</b>");
    CHECK(html_enclosing_element(s, 0, 3, false, false, &el));
    CHECK(html_enclosing_element(s, 4, 8, false, false, &el));
    // Tags farther than half a megabyte from the selection are not looked at.
    ArenaMark scratch = scratch_begin(NULL);
    Str far = str_fmt(scratch.arena, "<a>%*s</a>", 600 * 1024, "");
    CHECK(!html_enclosing_element(far, 4, 4, false, false, &el));
    CHECK(!html_enclosing_element(far, (u32)far.len - 5, (u32)far.len - 5, false, false, &el));
    scratch_end(scratch);
}

TEST(editor_skip_occurrence) {
    Buffer *b;
    Editor *ed = make("foo foo foo foo", &b);
    editor_set_cursor(ed, 1);
    editor_skip_occurrence(ed); // a cursor: selects the word first
    CHECK(editor_sel_count(ed) == 1 && sel_is(ed, 0, 0, 3));
    editor_skip_occurrence(ed); // skips it for the next one
    CHECK(editor_sel_count(ed) == 1 && sel_is(ed, 0, 4, 7));
    editor_select_next_occurrence(ed);
    CHECK(editor_sel_count(ed) == 2);
    editor_skip_occurrence(ed); // the last added goes, the next one comes
    CHECK(editor_sel_count(ed) == 2 && sel_is(ed, 0, 4, 7) && sel_is(ed, 1, 12, 15));
    CHECK(sel_is(ed, 0, 4, 7) && editor_primary(ed).start == 12);
    editor_skip_occurrence(ed); // wraps around to the first
    CHECK(editor_sel_count(ed) == 2 && sel_is(ed, 0, 0, 3) && sel_is(ed, 1, 4, 7));
    CHECK(editor_primary(ed).start == 0);
    editor_free(ed);
    buf_free(b);
    // With no other occurrence nothing changes.
    ed = make("foo bar", &b);
    editor_select(ed, 0, 3);
    editor_skip_occurrence(ed);
    CHECK(editor_sel_count(ed) == 1 && sel_is(ed, 0, 0, 3));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_soft_undo) {
    Buffer *b;
    Editor *ed = make("hello world", &b);
    editor_set_time(ed, 1000);
    editor_set_cursor(ed, 5);
    type(ed, "!");
    editor_move(ed, MOVE_DOC_END, false);
    editor_select(ed, 0, 2);
    CHECK(text_is(ed, "hello! world") && sel_is(ed, 0, 0, 2));
    editor_soft_undo(ed); // the selection
    CHECK(CURSOR_AT(ed, 12) && text_is(ed, "hello! world"));
    editor_soft_undo(ed); // the move
    CHECK(CURSOR_AT(ed, 6) && text_is(ed, "hello! world"));
    editor_soft_undo(ed); // the typing
    CHECK(CURSOR_AT(ed, 5) && text_is(ed, "hello world"));
    editor_soft_undo(ed); // the cursor placed
    CHECK(CURSOR_AT(ed, 0));
    editor_soft_redo(ed);
    CHECK(CURSOR_AT(ed, 5));
    editor_soft_redo(ed);
    CHECK(CURSOR_AT(ed, 6) && text_is(ed, "hello! world"));
    editor_soft_redo(ed);
    CHECK(CURSOR_AT(ed, 12));
    // A new move forgets what soft redo had left.
    editor_move(ed, MOVE_LEFT, false);
    editor_soft_redo(ed); // nothing soft: a redo, of which there is none
    CHECK(CURSOR_AT(ed, 11) && text_is(ed, "hello! world"));
    editor_soft_undo(ed);
    CHECK(CURSOR_AT(ed, 12));
    // An undo that is not soft forgets the soft steps; soft undo is then an undo.
    editor_undo(ed);
    CHECK(text_is(ed, "hello world"));
    editor_redo(ed);
    editor_soft_undo(ed);
    CHECK(text_is(ed, "hello world"));
    // A closer stepped over is a move, not an edit.
    editor_free(ed);
    buf_free(b);
    ed = make("()", &b);
    editor_set_cursor(ed, 1);
    type(ed, ")");
    CHECK(CURSOR_AT(ed, 2));
    editor_soft_undo(ed);
    CHECK(CURSOR_AT(ed, 1) && text_is(ed, "()"));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_transpose) {
    Buffer *b;
    Editor *ed = make("abc\nxy", &b);
    editor_set_cursor(ed, 1);
    CHECK(editor_transpose(ed));
    CHECK(text_is(ed, "bac\nxy") && CURSOR_AT(ed, 2));
    editor_set_cursor(ed, 3); // at the end of a line: the two before
    editor_transpose(ed);
    CHECK(text_is(ed, "bca\nxy") && CURSOR_AT(ed, 3));
    editor_set_cursor(ed, 4); // at the start of a line: nothing
    editor_transpose(ed);
    CHECK(text_is(ed, "bca\nxy") && CURSOR_AT(ed, 4));
    editor_undo(ed);
    CHECK(text_is(ed, "bac\nxy"));
    editor_free(ed);
    buf_free(b);
    // Graphemes, not bytes: e + combining accent moves as one.
    ed = make("e\xcc\x81x", &b);
    editor_set_cursor(ed, 3);
    editor_transpose(ed);
    CHECK(text_is(ed, "xe\xcc\x81") && CURSOR_AT(ed, 4));
    editor_free(ed);
    buf_free(b);
    // Selections rotate their texts.
    ed = make("one two three", &b);
    editor_select(ed, 0, 3);
    editor_add_selection(ed, 4, 7);
    editor_add_selection(ed, 8, 13);
    CHECK(editor_transpose(ed));
    CHECK(text_is(ed, "three one two"));
    CHECK(sel_is(ed, 0, 0, 5) && sel_is(ed, 1, 6, 9) && sel_is(ed, 2, 10, 13));
    // One selection, or a cursor among selections: nothing.
    editor_select(ed, 0, 5);
    CHECK(!editor_transpose(ed));
    editor_add_selection(ed, 7, 7);
    CHECK(!editor_transpose(ed));
    CHECK(text_is(ed, "three one two"));
    editor_free(ed);
    buf_free(b);
}

TEST(editor_wrap_paragraphs) {
    Buffer *b;
    Editor *ed = make("one two three\nfour\n\nfive six seven", &b);
    WrapOptions o = {9, 4, S("//"), true};
    editor_set_cursor(ed, 2);
    editor_wrap_paragraphs(ed, o);
    CHECK(text_is(ed, "one two\nthree\nfour\n\nfive six seven"));
    CHECK(CURSOR_AT(ed, 18)); // at the end of the paragraph
    editor_undo(ed);
    CHECK(text_is(ed, "one two three\nfour\n\nfive six seven"));
    // Two cursors, two paragraphs, one undo step; a cursor on a blank line wraps nothing.
    editor_set_cursor(ed, 0);
    editor_add_selection(ed, 22, 22);
    editor_add_selection(ed, 19, 19);
    editor_wrap_paragraphs(ed, o);
    CHECK(text_is(ed, "one two\nthree\nfour\n\nfive six\nseven"));
    editor_undo(ed);
    CHECK(text_is(ed, "one two three\nfour\n\nfive six seven"));
    // A selection wraps its lines only.
    editor_select(ed, 20, 25);
    o.width = 4;
    editor_wrap_paragraphs(ed, o);
    CHECK(text_is(ed, "one two three\nfour\n\nfive\nsix\nseven"));
    editor_free(ed);
    buf_free(b);
}

TEST(html_enclosing_element_passes_over_stray_closing_tags) {
    HtmlElement el;
    // "</c>" closes nothing: the element around "x" ends at "</a>", and inside two, at "</b>".
    CHECK(html_enclosing_element(S("<a>x</c></a>"), 3, 3, false, false, &el));
    CHECK_EQ(el.open_start, 0);
    CHECK_EQ(el.close_start, 8);
    CHECK(html_enclosing_element(S("<a><b>x</c></b></a>"), 6, 6, false, false, &el));
    CHECK_EQ(el.open_start, 3);
    CHECK_EQ(el.close_start, 11);
    // A range given backwards is no range, even inside an element.
    CHECK(!html_enclosing_element(S("<a>xy</a>"), 5, 4, false, false, &el));
}
