// Code cells (language/cells.h): the marker lines, the cells between them, what a cell runs
// and how that is typed into an interpreter.
#include "test.h"

#include "language/cells.h"

#include <string.h>

// The cells of a text whose markers are found by reading it line by line, as "row[title]md
// offset body end" lines; a cell without a marker has row "-".
static Str cells_of(Arena *a, Str text, CodeCells *cells) {
    Rope rope = rope_from_str(text);
    Array(u32) markers = {0};
    for (u32 at = 0; at < text.len;) {
        Str title;
        bool md;
        usize nl = str_find_char(str_sub(text, at, text.len), '\n');
        Str line = str_sub(text, at, nl == STR_NPOS ? text.len : at + nl);
        if (cell_marker_parse(line, &title, &md)) array_push(&markers, at);
        if (nl == STR_NPOS) break;
        at += (u32)nl + 1;
    }
    cells_build(&rope, markers.items, markers.len, a, cells);
    Str out = S("");
    for (usize i = 0; i < cells->len; i++) {
        const CodeCell *c = &cells->items[i];
        char row[16];
        snprintf(row, sizeof row, "%u", c->row);
        out = str_fmt(a, "%.*s%s[%.*s]%s %u %u %u\n", STR_ARG(out), c->marked ? row : "-",
                      STR_ARG(c->title), c->markdown ? "md" : "", c->offset, c->body, c->end);
    }
    array_free(&markers);
    rope_free(&rope);
    return out;
}

TEST(cells_marker_lines) {
    Str title;
    bool md;
    CHECK(cell_marker_parse(S("# %%"), &title, &md));
    CHECK_STR(title, S(""));
    CHECK(!md);
    CHECK(cell_marker_parse(S("#%% Load the data  "), &title, &md));
    CHECK_STR(title, S("Load the data"));
    CHECK(!md);
    CHECK(cell_marker_parse(S("# %% [markdown] Notes"), &title, &md));
    CHECK_STR(title, S("Notes"));
    CHECK(md);
    CHECK(cell_marker_parse(S("# %%[md]"), &title, &md));
    CHECK_STR(title, S(""));
    CHECK(md);
    CHECK(cell_marker_parse(S("# %%%"), &title, &md));
    CHECK_STR(title, S("%"));
    // Not markers: another comment, two spaces, a marker further along, code.
    CHECK(!cell_marker_parse(S("# %"), &title, &md));
    CHECK(!cell_marker_parse(S("#  %%"), &title, &md));
    CHECK(!cell_marker_parse(S(" # %%"), &title, &md));
    CHECK(!cell_marker_parse(S("x = 1  # %%"), &title, &md));
    CHECK(!cell_marker_parse(S("%%"), &title, &md));
    CHECK(!cell_marker_parse(S(""), &title, &md));
    CHECK(!cell_marker_parse(S("#"), &title, &md));
    CHECK(!cell_marker_parse(S("x%%"), &title, &md));
    CHECK(!cell_marker_parse(S("x %%"), &title, &md));
    // Only the first tag is one; the next is the title.
    CHECK(cell_marker_parse(S("# %% [markdown] [md] x"), &title, &md));
    CHECK_STR(title, S("[md] x"));
    CHECK(md);
    CHECK(cell_marker_parse(S("# %% [md][markdown]"), &title, &md));
    CHECK_STR(title, S("[markdown]"));
    // A title is one line of a reasonable length: 120 bytes of it.
    char longer[400];
    memset(longer, 'x', sizeof longer);
    memcpy(longer, "# %% ", 5);
    CHECK(cell_marker_parse((Str){longer, sizeof longer}, &title, &md));
    CHECK_EQ(title.len, 120);
    CHECK(cell_marker_parse((Str){longer, 5 + 121}, &title, &md));
    CHECK_EQ(title.len, 120);
    CHECK(cell_marker_parse((Str){longer, 5 + 120}, &title, &md));
    CHECK_EQ(title.len, 120);
    CHECK(cell_marker_parse((Str){longer, 5 + 119}, &title, &md));
    CHECK_EQ(title.len, 119);
}

TEST(cells_marker_line_is_read_for_512_bytes) {
    Arena *a = arena_new(0);
    CodeCells cells = {0};
    // What a very long marker line says past its 512th byte is not its title; the cell still
    // starts on the next line.
    char line[600];
    memset(line, ' ', sizeof line);
    memcpy(line, "# %%", 4);
    line[511] = 'a';
    line[512] = 'b';
    memcpy(line + 513, "\nx\n# %% two\ny", 13);
    Str text = {line, 513 + 13};
    CHECK_STR(cells_of(a, text, &cells), S("0[a] 0 514 516\n"
                                           "2[two] 516 525 526\n"));
    array_clear(&cells);
    line[511] = ' ';
    CHECK_STR(cells_of(a, text, &cells), S("0[] 0 514 516\n"
                                           "2[two] 516 525 526\n"));
    array_free(&cells);
    arena_free(a);
}

TEST(cells_between_markers) {
    Arena *a = arena_new(0);
    CodeCells cells = {0};
    //            0         10          22      30
    Str text = S("import os\n# %% first\nx = 1\n\n# %% [markdown]\n# words\n# %%\ny = 2");
    CHECK_STR(cells_of(a, text, &cells), S("-[] 0 0 10\n"
                                           "1[first] 10 21 28\n"
                                           "4[]md 28 44 52\n"
                                           "6[] 52 57 62\n"));
    // Where an offset is: in the cell that starts at or before it.
    CHECK_EQ(cells_find(cells.items, cells.len, 0), 0);
    CHECK_EQ(cells_find(cells.items, cells.len, 9), 0);
    CHECK_EQ(cells_find(cells.items, cells.len, 10), 1);
    CHECK_EQ(cells_find(cells.items, cells.len, 27), 1);
    CHECK_EQ(cells_find(cells.items, cells.len, 28), 2);
    CHECK_EQ(cells_find(cells.items, cells.len, 62), 3);
    CHECK_EQ(cells_find(cells.items, cells.len, 9999), 3);
    CHECK_EQ(cells_find(cells.items, 0, 3), UINT32_MAX);
    array_clear(&cells);

    // Nothing but blank lines above the first marker is not a cell, and an offset there is
    // in the first.
    CHECK_STR(cells_of(a, S("\n  \n# %% a\n1\n# %% b\n"), &cells), S("2[a] 4 11 13\n"
                                                                     "4[b] 13 20 20\n"));
    CHECK_EQ(cells_find(cells.items, cells.len, 0), 0);
    array_clear(&cells);
    // No markers, no cells.
    CHECK_STR(cells_of(a, S("x = 1\ny = 2\n"), &cells), S(""));
    CHECK_STR(cells_of(a, S(""), &cells), S(""));
    // A marker as the very first and as the very last line.
    CHECK_STR(cells_of(a, S("# %%"), &cells), S("0[] 0 4 4\n"));
    array_clear(&cells);
    CHECK_STR(cells_of(a, S("a\r\n# %% t\r\nb"), &cells), S("-[] 0 0 3\n1[t] 3 11 12\n"));
    array_free(&cells);
    arena_free(a);
}

TEST(cells_build_takes_only_marker_lines) {
    Arena *a = arena_new(0);
    Str text = S("# %% a\nx\n  # %% b\n# %% c\n");
    Rope rope = rope_from_str(text);
    CodeCells cells = {0};
    // Out of order, twice the same, the middle of a line, an indented marker, a plain line,
    // past the end: only the lines that are markers make cells.
    u32 markers[] = {18, 0, 0, 2, 11, 7, 9, 500, (u32)text.len};
    cells_build(&rope, markers, ARRAY_LEN(markers), a, &cells);
    CHECK_EQ(cells.len, 2);
    if (cells.len == 2) {
        CHECK_STR(cells.items[0].title, S("a"));
        CHECK_EQ(cells.items[0].end, 18);
        CHECK_STR(cells.items[1].title, S("c"));
        CHECK_EQ(cells.items[1].row, 3);
        CHECK_EQ(cells.items[1].end, text.len);
    }
    // Added after what the array held.
    cells_build(&rope, markers, 2, a, &cells);
    CHECK_EQ(cells.len, 4);
    // No offsets, nothing added.
    cells_build(&rope, NULL, 0, a, &cells);
    CHECK_EQ(cells.len, 4);
    array_free(&cells);
    rope_free(&rope);
    arena_free(a);
}

TEST(cells_build_adds_after_what_the_array_holds) {
    Arena *a = arena_new(0);
    Str text = S("x\n# %% a\n1\n# %% b\n");
    Rope rope = rope_from_str(text);
    CodeCells cells = {0};
    u32 markers[] = {2, 11};
    // Twice into one array: the second time the cells of the first stay as they were, and
    // what is above the first marker comes before the marker's cell again.
    cells_build(&rope, markers, 2, a, &cells);
    cells_build(&rope, markers, 2, a, &cells);
    CHECK_EQ(cells.len, 6);
    for (usize i = 0; i + 2 < cells.len; i += 3) {
        CHECK(!cells.items[i].marked);
        CHECK_STR(cells.items[i].title, S(""));
        CHECK_EQ(cells.items[i].offset, 0);
        CHECK_EQ(cells.items[i].end, 2);
        CHECK(cells.items[i + 1].marked);
        CHECK_STR(cells.items[i + 1].title, S("a"));
        CHECK_EQ(cells.items[i + 1].offset, 2);
        CHECK_EQ(cells.items[i + 1].end, 11);
        CHECK_STR(cells.items[i + 2].title, S("b"));
        CHECK_EQ(cells.items[i + 2].offset, 11);
        CHECK_EQ(cells.items[i + 2].end, text.len);
    }
    array_free(&cells);
    rope_free(&rope);
    arena_free(a);
}

TEST(cells_find_in_one_and_in_two) {
    // Arrays with no room after them: nothing past the last cell is looked at.
    CodeCell one[1] = {{.offset = 4, .end = 9}};
    CHECK_EQ(cells_find(one, 1, 0), 0);
    CHECK_EQ(cells_find(one, 1, 4), 0);
    CHECK_EQ(cells_find(one, 1, 99), 0);
    CodeCell two[2] = {{.offset = 0, .end = 10}, {.offset = 10, .end = 20}};
    CHECK_EQ(cells_find(two, 2, 0), 0);
    CHECK_EQ(cells_find(two, 2, 9), 0);
    CHECK_EQ(cells_find(two, 2, 10), 1);
    CHECK_EQ(cells_find(two, 2, 99), 1);
}

static Str code_of(Arena *a, Str text, u32 cell) {
    CodeCells cells = {0};
    cells_of(a, text, &cells);
    Rope rope = rope_from_str(text);
    Str code = cell < cells.len ? cell_code(&rope, &cells.items[cell], a) : S("<none>");
    rope_free(&rope);
    array_free(&cells);
    return code;
}

TEST(cells_code_of_a_cell) {
    Arena *a = arena_new(0);
    Str text = S("import os\n\n# %% one\n\n\nx = 1\n\nif x:\n    y = 2\n\n\n# %% [markdown]\n"
                 "# words\n# %%\n   \n# %%\n    a = 1\n\n    if a:\n        b = 2\n# %%\nlast");
    CHECK_STR(code_of(a, text, 0), S("import os"));
    CHECK_STR(code_of(a, text, 1), S("x = 1\n\nif x:\n    y = 2"));
    CHECK_STR(code_of(a, text, 2), S("")); // prose
    CHECK_STR(code_of(a, text, 3), S("")); // only spaces
    // Indented as a whole: the common part goes, and a blank line is left empty.
    CHECK_STR(code_of(a, text, 4), S("a = 1\n\nif a:\n    b = 2"));
    CHECK_STR(code_of(a, text, 5), S("last"));
    // Indentation that is not common to every line stays.
    CHECK_STR(code_of(a, S("# %%\n  a\n b\n"), 0), S(" a\nb"));
    CHECK_STR(code_of(a, S("# %%\nif x:\n    y\n"), 0), S("if x:\n    y"));
    CHECK_STR(code_of(a, S("# %%"), 0), S(""));
    // A first line of one character is a line like any other.
    CHECK_STR(code_of(a, S("# %%\nx\ny"), 0), S("x\ny"));
    // The least indented line may be in the middle.
    CHECK_STR(code_of(a, S("# %%\n    a\n  b\n    c"), 0), S("  a\nb\n  c"));
    CHECK_STR(code_of(a, S("# %%\n\ta\n\t\tb"), 0), S("a\n\tb"));
    // Spaces, tabs and line breaks of either kind go from the end.
    CHECK_STR(code_of(a, S("# %%\n  x\t \r\n\r\n \n"), 0), S("x"));
    CHECK_STR(code_of(a, S("# %%\r\n  a\r\n\r\n  b\r\n"), 0), S("a\r\n\nb"));
    CHECK_STR(code_of(a, S("# %%\n\n \t\r\n"), 0), S(""));
    arena_free(a);
}

TEST(cells_paste_bracketed) {
    Arena *a = arena_new(0);
    // One line: the paste, and no Enter with it.
    CHECK_STR(cell_paste(a, S("x = 1"), true), S("\x1b[200~x = 1\x1b[201~"));
    // Several: an empty line ends them, so that a block is taken as finished.
    CHECK_STR(cell_paste(a, S("for i in r:\n\tprint(i)\n\nx"), true),
              S("\x1b[200~for i in r:\r\tprint(i)\r\rx\r\x1b[201~"));
    // An escape could end the paste and type; no control character goes.
    CHECK_STR(cell_paste(a,
                         S("a\x1b[201~\x03\x04"
                           "b\x7f\r"),
                         true),
              S("\x1b[200~a[201~b\x1b[201~"));
    CHECK_STR(cell_paste(a, S("s = 'è'"), true), S("\x1b[200~s = 'è'\x1b[201~"));
    // The last control character does not go, the space after it in the table does.
    CHECK_STR(cell_paste(a, S("a\x1f b"), true), S("\x1b[200~a b\x1b[201~"));
    // Nothing, and nothing but a line break.
    CHECK_STR(cell_paste(a, S(""), true), S("\x1b[200~\x1b[201~"));
    CHECK_STR(cell_paste(a, S("\n"), true), S("\x1b[200~\r\r\x1b[201~"));
    // Code that is part of a longer text: what follows it is not pasted.
    CHECK_STR(cell_paste(a, str_sub(S("x = 1yy"), 0, 5), true), S("\x1b[200~x = 1\x1b[201~"));
    arena_free(a);
}

TEST(cells_paste_knows_where_a_word_ends) {
    Arena *a = arena_new(0);
    // `else` followed by what can be part of a name is a name, and ends the block above.
    const u8 name[] = {'_', '0', '9', 'a', 'z', 'A', 'Z', 0x80, 0xff};
    for (usize i = 0; i < ARRAY_LEN(name); i++) {
        Str code = str_fmt(a, "if a:\n    b\nelse%c = 1", name[i]);
        CHECK_STR(cell_paste(a, code, false), str_fmt(a, "if a:\r    b\r\relse%c = 1\r", name[i]));
    }
    // Followed by anything else it is the keyword, which goes on with the block and opens one.
    const u8 other[] = {' ', '/', ':', '@', '[', '`', '{', '~'};
    for (usize i = 0; i < ARRAY_LEN(other); i++) {
        Str code = str_fmt(a, "if a:\n    b\nelse%c = 1", other[i]);
        CHECK_STR(cell_paste(a, code, false), str_fmt(a, "if a:\r    b\relse%c = 1\r\r", other[i]));
    }
    CHECK_STR(cell_paste(a, S("if a:\n    b\nelse\x7f = 1"), false),
              S("if a:\r    b\relse = 1\r\r"));
    // The word alone on its line, at the end of the text.
    CHECK_STR(cell_paste(a, S("if a:\n    b\nelse"), false), S("if a:\r    b\relse\r\r"));
    CHECK_STR(cell_paste(a, S("x\nmatch"), false), S("x\rmatch\r\r"));
    CHECK_STR(cell_paste(a, str_sub(S("x\nmatched"), 0, 7), false), S("x\rmatch\r\r"));
    arena_free(a);
}

TEST(cells_paste_every_word_that_opens_or_goes_on) {
    Arena *a = arena_new(0);
    // Each of these on one line makes the interpreter wait for an empty line.
    static const char *const opens[] = {"if",   "for",    "while",  "def",   "class",
                                        "with", "try",    "async",  "match", "else",
                                        "elif", "except", "finally"};
    for (usize i = 0; i < ARRAY_LEN(opens); i++) {
        Str code = str_fmt(a, "%s x: y\nz", opens[i]);
        CHECK_STR(cell_paste(a, code, false), str_fmt(a, "%s x: y\r\rz\r", opens[i]));
    }
    // Each of these at the left margin goes on with the block above: no empty line before.
    static const char *const goes_on[] = {"else", "elif", "except", "finally", ")", "]", "}"};
    for (usize i = 0; i < ARRAY_LEN(goes_on); i++) {
        Str code = str_fmt(a, "x\n    y\n%s", goes_on[i]);
        CHECK(
            str_starts_with(cell_paste(a, code, false), str_fmt(a, "x\r    y\r%s\r", goes_on[i])));
    }
    CHECK_STR(cell_paste(a, S("x = [\n    1,\n]\ny"), false), S("x = [\r    1,\r]\ry\r"));
    CHECK_STR(cell_paste(a, S("x = {\n    1,\n}\ny"), false), S("x = {\r    1,\r}\ry\r"));
    // Any other first character ends the block, a zero byte among them.
    CHECK_STR(cell_paste(a, S("if a:\n    b\n(c)"), false), S("if a:\r    b\r\r(c)\r"));
    CHECK_STR(cell_paste(a, S("if a:\n    b\n\0x"), false), S("if a:\r    b\r\rx\r"));
    arena_free(a);
}

TEST(cells_paste_has_room_for_every_enter) {
    Arena *a = arena_new(0);
    // Many short blocks: the Enters added are a good part of what is typed.
    ByteBuf code = {0}, want = {0};
    for (int i = 0; i < 200; i++) {
        array_append(&code, "if\nx\n x\ny\n", 10);
        array_append(&want, "if\r\rx\r x\r\ry\r", 12);
    }
    CHECK_STR(cell_paste(a, (Str){(char *)code.items, code.len}, false),
              ((Str){(char *)want.items, want.len}));
    array_free(&code);
    array_free(&want);
    arena_free(a);
}

TEST(cells_paste_line_by_line) {
    Arena *a = arena_new(0);
    CHECK_STR(cell_paste(a, S("x = 1"), false), S("x = 1\r"));
    CHECK_STR(cell_paste(a, S(""), false), S(""));
    CHECK_STR(cell_paste(a, S("\n  \n"), false), S(""));
    // A blank line inside a block would end it: it does not go. One goes after the block.
    CHECK_STR(cell_paste(a, S("def f():\n    a = 1\n\n    return a\nprint(f())"), false),
              S("def f():\r    a = 1\r    return a\r\rprint(f())\r"));
    // A block at the end is ended too.
    CHECK_STR(cell_paste(a, S("if x:\n    y = 1"), false), S("if x:\r    y = 1\r\r"));
    // else, except and a closing bracket go on with what is above them.
    CHECK_STR(cell_paste(a, S("try:\n    a()\nexcept E:\n    b()\nfinally:\n    c()\nz"), false),
              S("try:\r    a()\rexcept E:\r    b()\rfinally:\r    c()\r\rz\r"));
    CHECK_STR(cell_paste(a, S("if a:\n    b\nelif c:\n    d\nelse:\n    e"), false),
              S("if a:\r    b\relif c:\r    d\relse:\r    e\r\r"));
    CHECK_STR(cell_paste(a, S("x = f(\n    1,\n)\ny = 2"), false), S("x = f(\r    1,\r)\ry = 2\r"));
    // A name that only starts like one of those words ends the block.
    CHECK_STR(cell_paste(a, S("if a:\n    b\nelsewhere = 1"), false),
              S("if a:\r    b\r\relsewhere = 1\r"));
    CHECK_STR(cell_paste(a, S("if a:\n    b\nelse_ = 1"), false), S("if a:\r    b\r\relse_ = 1\r"));
    // A whole statement on one line still waits for an empty one.
    CHECK_STR(cell_paste(a, S("for i in r: print(i)\nx"), false), S("for i in r: print(i)\r\rx\r"));
    CHECK_STR(cell_paste(a, S("@dec\ndef f(): pass"), false), S("@dec\rdef f(): pass\r\r"));
    CHECK_STR(cell_paste(a, S("format = 1\nx"), false), S("format = 1\rx\r"));
    // Tabs indent; inside a line a tab would ask for a completion.
    CHECK_STR(cell_paste(a, S("if a:\n\tb = '\t'"), false), S("if a:\r\tb = ' '\r\r"));
    CHECK_STR(cell_paste(a,
                         S("a\x1b\x03"
                           "b"),
                         false),
              S("ab\r"));
    // A line of nothing that is sent is no line: no Enter of its own.
    CHECK_STR(cell_paste(a, S("\x03"), false), S(""));
    CHECK_STR(cell_paste(a, S("a\n\x1b\x7f\nb"), false), S("a\rb\r"));
    CHECK_STR(cell_paste(a, S("a\n \x1f \nb"), false), S("a\rb\r"));
    // The last control character does not go; the first character that shows makes a line.
    CHECK_STR(cell_paste(a, S("a\x1f b"), false), S("a b\r"));
    CHECK_STR(cell_paste(a, S("a\n!\nb"), false), S("a\r!\rb\r"));
    CHECK_STR(cell_paste(a, S("x\n"), false), S("x\r"));
    // A tab after a space still indents.
    CHECK_STR(cell_paste(a, S("if a:\n \tb\t= 1"), false), S("if a:\r \tb = 1\r\r"));
    // Code that is part of a longer text: what follows it is neither typed nor makes a line.
    CHECK_STR(cell_paste(a, str_sub(S("x = 1yy"), 0, 5), false), S("x = 1\r"));
    CHECK_STR(cell_paste(a, str_sub(S("a\n  yy"), 0, 4), false), S("a\r"));
    arena_free(a);
}
