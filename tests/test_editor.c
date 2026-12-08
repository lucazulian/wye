#include "test.h"

#include "editor/editor.h"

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
    editor_set_cursor(ed, (u32)str_find(str_from_cstr(src), S("} not")));
    CHECK(!editor_matching_bracket(ed, &open, &close));
    syntax_free(syn);
    editor_free(ed);
    buf_free(b);
    registry_free(reg);
}
