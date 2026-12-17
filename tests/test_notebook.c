// Notebooks (text/notebook.h): reading nbformat 4, and the edits that change one in place.
#include "test.h"

#include "base/json.h"
#include "platform/os.h"
#include "text/buffer.h"
#include "text/notebook.h"

#include <string.h>

static Str sample(Arena *a) {
    Str text = S("");
    char path[1024];
    snprintf(path, sizeof path, "%s/notebooks/sample.ipynb", WYE_TEST_DATA_DIR);
    CHECK(os_read_file(a, path, &text));
    return text;
}

static Notebook parsed(Arena *a, Str text) {
    Notebook nb;
    Str error;
    bool ok = notebook_parse(a, text, &nb, &error);
    CHECK(ok);
    if (!ok) fprintf(stderr, "    %.*s\n", STR_ARG(error));
    return nb;
}

// The kinds and sources of the cells: "m:# Sums|c:1 + 2|..." with line breaks as "\".
static Str summary(Arena *a, const Notebook *nb) {
    Str out = S("");
    for (u32 i = 0; i < nb->count; i++) {
        char *src = str_cstr(a, nb->cells[i].source);
        for (char *p = src; *p; p++)
            if (*p == '\n') *p = '\\';
        out = str_fmt(a, "%.*s%s%c:%s", STR_ARG(out), i ? "|" : "", "cmr"[nb->cells[i].kind], src);
    }
    return out;
}

TEST(notebook_reads_a_notebook) {
    Arena *a = arena_new(0);
    Str text = sample(a);
    Notebook nb = parsed(a, text);
    CHECK_EQ(nb.count, 5);
    CHECK_EQ(nb.minor, 5);
    CHECK_STR(nb.language, S("python"));
    CHECK_STR(nb.kernel, S("python3"));
    CHECK_STR(nb.kernel_title, S("Python 3 (ipykernel)"));
    if (nb.count == 5) {
        CHECK_STR(summary(a, &nb),
                  S("m:# Sums\\\\A notebook for the tests.|c:print(\"hello\")\\1 + 2|"
                    "c:1 / 0|r:|c:s = \"tè 😀 \\\\ \\\"q\\\"\"\\"));
        CHECK_STR(nb.cells[1].id, S("load"));
        CHECK_EQ(nb.cells[0].execution_count, -1);
        CHECK_EQ(nb.cells[1].execution_count, 1);
        CHECK_EQ(nb.cells[4].execution_count, -1);
        CHECK_EQ(nb.cells[0].output_count, 0);
        // The places are those of the text.
        CHECK_EQ(text.ptr[nb.cells_start], '[');
        CHECK_EQ(text.ptr[nb.cells_end - 1], ']');
        const NbCell *c = &nb.cells[1];
        CHECK_EQ(text.ptr[c->start], '{');
        CHECK_EQ(text.ptr[c->end - 1], '}');
        CHECK_STR(str_sub(text, c->type_start, c->type_end), S("\"code\""));
        CHECK_STR(str_sub(text, c->count_start, c->count_end), S("1"));
        CHECK_EQ(text.ptr[c->source_start], '[');
        CHECK_EQ(text.ptr[c->outputs_start], '[');
        CHECK_STR(str_sub(text, nb.cells[2].source_start, nb.cells[2].source_end), S("\"1 / 0\""));
        CHECK_EQ(notebook_cell_at(&nb, 0), 0);
        CHECK_EQ(notebook_cell_at(&nb, c->start), 1);
        CHECK_EQ(notebook_cell_at(&nb, c->end), 1); // the comma after it
        CHECK_EQ(notebook_cell_at(&nb, (u32)text.len), 4);

        // Outputs: a stream, a value, an error, a picture with a form that is not shown.
        CHECK_EQ(c->output_count, 2);
        CHECK_EQ(c->outputs[0].kind, NB_OUT_STREAM);
        CHECK(!c->outputs[0].is_stderr);
        CHECK_STR(c->outputs[0].text, S("hello\n\x1b[31mred\x1b[0m plain\n"));
        CHECK_EQ(c->outputs[1].kind, NB_OUT_DATA);
        CHECK_STR(c->outputs[1].text, S("3"));
        CHECK_EQ(text.ptr[c->outputs[1].start], '{');
        CHECK_EQ(text.ptr[c->outputs[1].end - 1], '}');
        c = &nb.cells[2];
        CHECK_EQ(c->output_count, 3);
        CHECK_EQ(c->outputs[0].kind, NB_OUT_ERROR);
        CHECK_STR(c->outputs[0].ename, S("ZeroDivisionError"));
        CHECK_STR(c->outputs[0].evalue, S("division by zero"));
        CHECK_STR(c->outputs[0].text,
                  S("\x1b[0;31mZeroDivisionError\x1b[0m: division by zero\n  at line 1"));
        CHECK(str_starts_with(c->outputs[1].png, S("iVBOR")));
        CHECK(str_ends_with(c->outputs[1].png, S("ggg=="))); // without the line break
        CHECK_STR(c->outputs[1].unshown, S("text/html"));
        CHECK_STR(c->outputs[1].text, S("<Figure>"));
        CHECK_STR(c->outputs[2].markdown, S("**done**"));
        CHECK(str_starts_with(c->outputs[2].svg, S("<svg")));
        CHECK_STR(c->outputs[2].unshown, S(""));
    }
    arena_free(a);
}

TEST(notebook_reads_the_smallest_ones) {
    Arena *a = arena_new(0);
    Notebook nb = parsed(a, S("{\"nbformat\":4,\"cells\":[]}"));
    CHECK_EQ(nb.count, 0);
    CHECK_EQ(nb.minor, 0);
    CHECK_EQ(notebook_cell_at(&nb, 3), UINT32_MAX);
    nb = parsed(a,
                S(" {\"cells\":[{\"cell_type\":\"code\"},{\"cell_type\":\"new\",\"source\":\"x\"}],"
                  "\"nbformat\":4.0}\n"));
    CHECK_EQ(nb.count, 2);
    if (nb.count == 2) {
        // A cell without a source has none to edit; a kind not known is kept as raw.
        CHECK_EQ(nb.cells[0].source_end, 0);
        CHECK_EQ(nb.cells[0].outputs_end, 0);
        CHECK_EQ(nb.cells[1].kind, NB_RAW);
        CHECK_STR(nb.cells[1].source, S("x"));
    }
    // An output of a kind not known, and a stream on stderr.
    nb = parsed(a, S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"outputs\":["
                     "{\"output_type\":\"later\"},{\"output_type\":\"stream\",\"name\":\"stderr\","
                     "\"text\":\"e\"},{}]}]}"));
    if (nb.count == 1 && nb.cells[0].output_count == 3) {
        CHECK_EQ(nb.cells[0].outputs[0].kind, NB_OUT_OTHER);
        CHECK_STR(nb.cells[0].outputs[0].unshown, S("later"));
        CHECK(nb.cells[0].outputs[1].is_stderr);
        CHECK_STR(nb.cells[0].outputs[2].unshown, S("output"));
    } else {
        CHECK(false);
    }
    // Outputs and a count on a cell of prose are not read as such.
    nb = parsed(a, S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"markdown\",\"outputs\":7,"
                     "\"execution_count\":3}]}"));
    CHECK_EQ(nb.cells[0].execution_count, -1);
    CHECK_EQ(nb.cells[0].outputs_end, 0);
    arena_free(a);
}

TEST(notebook_refuses_what_is_not_one) {
    Arena *a = arena_new(0);
    static const struct {
        const char *text, *why;
    } cases[] = {
        {"", "the file is not JSON"},
        {"[]", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[]} x", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],}", "the file is not JSON"},
        {"{\"nbformat\":4,/* c */\"cells\":[]}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":01}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":\"\\x\"}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":\"\t\"}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":\"\\u12\"}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":tru}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":1.}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":1e}", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[]", "the file is not JSON"},
        {"{\"nbformat\":4,\"cells\":[],\"a\":\"\xff\"}", "the file is not UTF-8"},
        {"{\"cells\":[]}", "not a notebook of format 4"},
        {"{\"nbformat\":3,\"cells\":[]}", "not a notebook of format 4"},
        {"{\"nbformat\":\"4\",\"cells\":[]}", "not a notebook of format 4"},
        {"{\"nbformat\":4}", "the notebook has no list of cells"},
        {"{\"nbformat\":4,\"cells\":{}}", "the notebook has no list of cells"},
        {"{\"nbformat\":4,\"cells\":[1]}", "a cell is not an object"},
        {"{\"nbformat\":4,\"cells\":[{}]}", "a cell has no cell_type"},
        {"{\"nbformat\":4,\"cells\":[{\"cell_type\":1}]}", "a cell has no cell_type"},
        {"{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"source\":1}]}",
         "a cell's source is not text"},
        {"{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"source\":[\"a\",1]}]}",
         "a cell's source is not text"},
        {"{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"outputs\":{}}]}",
         "a cell's outputs are not a list of objects"},
        {"{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"outputs\":[1]}]}",
         "a cell's outputs are not a list of objects"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Notebook nb;
        Str error;
        CHECK(!notebook_parse(a, str_from_cstr(cases[i].text), &nb, &error));
        CHECK_STR(error, str_from_cstr(cases[i].why));
        CHECK_EQ(nb.count, 0);
    }
    // Nested deeper than any notebook: refused, not followed.
    ByteBuf deep = {0};
    array_append(&deep, (const u8 *)"{\"nbformat\":4,\"cells\":[],\"a\":", 30);
    for (u32 i = 0; i < 5000; i++) array_push(&deep, '[');
    for (u32 i = 0; i < 5000; i++) array_push(&deep, ']');
    array_push(&deep, '}');
    Notebook nb;
    CHECK(!notebook_parse(a, (Str){(char *)deep.items, deep.len}, &nb, NULL));
    array_free(&deep);
    // The last of two keys is the one read, as everywhere.
    CHECK(notebook_parse(a, S("{\"nbformat\":3,\"nbformat\":4,\"cells\":7,\"cells\":[]}"), &nb,
                         NULL));
    arena_free(a);
}

typedef bool Change(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user);

// Makes a change to the text and reads the notebook again.
static bool change(Arena *a, Str *text, Notebook *nb, Change *fn, void *user) {
    NbEdits edits = {0};
    bool made = fn(a, *text, nb, &edits, user);
    if (!made) CHECK_EQ(edits.len, 0);
    for (usize i = 1; i < edits.len; i++) CHECK(edits.items[i].end <= edits.items[i - 1].start);
    *text = notebook_apply(a, *text, edits.items, edits.len);
    array_free(&edits);
    *nb = parsed(a, *text);
    return made;
}

typedef struct Args {
    u32 cell;
    Str text;
    NbCellKind kind;
    i64 count;
} Args;

static bool do_source(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    Args *x = user;
    return notebook_set_source(a, text, nb, x->cell, x->text, out);
}
static bool do_insert(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    Args *x = user;
    return notebook_insert_cell(a, text, nb, x->cell, x->kind, 0x1234abcd, out);
}
static bool do_delete(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    return notebook_delete_cell(a, text, nb, ((Args *)user)->cell, out);
}
static bool do_swap(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    return notebook_swap_cells(a, text, nb, ((Args *)user)->cell, out);
}
static bool do_kind(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    Args *x = user;
    return notebook_set_kind(a, text, nb, x->cell, x->kind, out);
}
static bool do_clear(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    return notebook_clear_outputs(a, text, nb, ((Args *)user)->cell, out);
}
static bool do_count(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    Args *x = user;
    return notebook_set_count(a, text, nb, x->cell, x->count, out);
}
static bool do_output(Arena *a, Str text, const Notebook *nb, NbEdits *out, void *user) {
    Args *x = user;
    return notebook_append_output(a, text, nb, x->cell, x->text, out);
}

TEST(notebook_source_is_edited_in_place) {
    Arena *a = arena_new(0);
    Str text = sample(a), before = text;
    Notebook nb = parsed(a, text);
    // One more character in a line: one more byte in the file, where the line is.
    NbEdits edits = {0};
    CHECK(notebook_set_source(a, text, &nb, 1, S("print(\"hello!\")\n1 + 2"), &edits));
    CHECK_EQ(edits.len, 1);
    if (edits.len == 1) {
        CHECK_STR(edits.items[0].text, S("!"));
        CHECK_EQ(edits.items[0].end, edits.items[0].start);
    }
    array_free(&edits);
    Args x = {.cell = 1, .text = S("print(\"hello!\")\n1 + 2")};
    CHECK(change(a, &text, &nb, do_source, &x));
    CHECK_EQ(text.len, before.len + 1);
    CHECK_STR(nb.cells[1].source, x.text);
    // The same text again changes nothing.
    CHECK(!change(a, &text, &nb, do_source, &x));

    // Lines are one string each, written as the file writes them.
    x.text = S("a\n\nb = \"è\"\t\\\n");
    CHECK(change(a, &text, &nb, do_source, &x));
    CHECK_STR(nb.cells[1].source, x.text);
    CHECK_STR(str_sub(text, nb.cells[1].source_start, nb.cells[1].source_end),
              S("[\n    \"a\\n\",\n    \"\\n\",\n    \"b = \\\"è\\\"\\t\\\\\\n\"\n   ]"));
    // What the reader does not know about the cell is still there, and the other cells.
    CHECK(str_find(text, S("\"metadata\": {\"tags\": [\"keep\"], \"custom\": {\"n\": 1}}")) !=
          STR_NPOS);
    CHECK(str_find(text, S("\"future_key\": [1, 2, {\"a\": null}]")) != STR_NPOS);
    CHECK(str_find(text, S("\"custom_top\": true")) != STR_NPOS);
    CHECK_STR(summary(a, &nb), S("m:# Sums\\\\A notebook for the tests.|c:a\\\\b = \"è\"\t\\\\|"
                                 "c:1 / 0|r:|c:s = \"tè 😀 \\\\ \\\"q\\\"\"\\"));
    x.text = S("");
    CHECK(change(a, &text, &nb, do_source, &x));
    CHECK_STR(str_sub(text, nb.cells[1].source_start, nb.cells[1].source_end), S("[]"));
    // A source that is one string stays one.
    x = (Args){.cell = 2, .text = S("1 / 1\n2")};
    CHECK(change(a, &text, &nb, do_source, &x));
    CHECK_STR(str_sub(text, nb.cells[2].source_start, nb.cells[2].source_end), S("\"1 / 1\\n2\""));
    // An empty list gains its lines.
    x = (Args){.cell = 3, .text = S("r")};
    CHECK(change(a, &text, &nb, do_source, &x));
    CHECK_STR(nb.cells[3].source, S("r"));
    // Not a cell, not UTF-8, no source to write to.
    x = (Args){.cell = 9, .text = S("r")};
    CHECK(!change(a, &text, &nb, do_source, &x));
    x = (Args){.cell = 0, .text = S("\xff")};
    CHECK(!change(a, &text, &nb, do_source, &x));
    Str bare = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\"}]}");
    Notebook small = parsed(a, bare);
    x = (Args){.cell = 0, .text = S("x")};
    CHECK(!change(a, &bare, &small, do_source, &x));
    // Without line breaks in the file, none are added.
    bare = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"source\":[]}]}");
    small = parsed(a, bare);
    x = (Args){.cell = 0, .text = S("x\ny")};
    CHECK(change(a, &bare, &small, do_source, &x));
    CHECK_STR(
        bare,
        S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"source\":[\"x\\n\",\"y\"]}]}"));
    // A character of several bytes that changes is replaced whole.
    x = (Args){.cell = 0, .text = S("x\n\xc3\xa8")}; // è
    CHECK(change(a, &bare, &small, do_source, &x));
    x = (Args){.cell = 0, .text = S("x\n\xc3\xa9")}; // é: the same first byte
    NbEdits one = {0};
    CHECK(notebook_set_source(a, bare, &small, 0, x.text, &one));
    if (one.len == 1) CHECK_STR(one.items[0].text, S("\xc3\xa9"));
    array_free(&one);
    arena_free(a);
}

TEST(notebook_cells_added_removed_and_moved) {
    Arena *a = arena_new(0);
    Str text = sample(a);
    Notebook nb = parsed(a, text);
    Args x = {.cell = 0, .kind = NB_CODE};
    CHECK(change(a, &text, &nb, do_insert, &x));
    CHECK_EQ(nb.count, 6);
    CHECK_STR(summary(a, &nb),
              S("c:|m:# Sums\\\\A notebook for the tests.|c:print(\"hello\")\\1 + 2|"
                "c:1 / 0|r:|c:s = \"tè 😀 \\\\ \\\"q\\\"\"\\"));
    // Written as its neighbours are, with what a code cell must have and an id of its own.
    CHECK_STR(str_sub(text, nb.cells[0].start, nb.cells[0].end),
              S("{\n   \"cell_type\": \"code\",\n   \"execution_count\": null,\n"
                "   \"id\": \"1234abcd\",\n   \"metadata\": {},\n   \"outputs\": [],\n"
                "   \"source\": []\n  }"));
    CHECK(str_starts_with(str_sub(text, nb.cells[0].end, text.len),
                          S(",\n  {\n   \"cell_type\": \"markdown\"")));
    // After the last one; the same seed makes another id.
    x = (Args){.cell = 6, .kind = NB_MARKDOWN};
    CHECK(change(a, &text, &nb, do_insert, &x));
    CHECK_EQ(nb.count, 7);
    CHECK_EQ(nb.cells[6].kind, NB_MARKDOWN);
    CHECK(nb.cells[6].id.len == 8 && !str_eq(nb.cells[6].id, S("1234abcd")));
    CHECK(str_find(str_sub(text, nb.cells[6].start, nb.cells[6].end), S("outputs")) == STR_NPOS);
    CHECK(str_starts_with(str_sub(text, nb.cells[6].end, text.len), S("\n ],\n \"metadata\"")));
    x.cell = 8;
    CHECK(!change(a, &text, &nb, do_insert, &x));

    // Swapping: the two change places, and what is between them stays.
    x.cell = 1;
    CHECK(change(a, &text, &nb, do_swap, &x));
    CHECK_STR(summary(a, &nb),
              S("c:|c:print(\"hello\")\\1 + 2|m:# Sums\\\\A notebook for the tests.|"
                "c:1 / 0|r:|c:s = \"tè 😀 \\\\ \\\"q\\\"\"\\|m:"));
    CHECK_EQ(nb.cells[1].output_count, 2);
    x.cell = 6;
    CHECK(!change(a, &text, &nb, do_swap, &x));
    x.cell = UINT32_MAX;
    CHECK(!change(a, &text, &nb, do_swap, &x));

    // Removing the first, the last, one in the middle.
    x.cell = 0;
    CHECK(change(a, &text, &nb, do_delete, &x));
    x.cell = 5;
    CHECK(change(a, &text, &nb, do_delete, &x));
    x.cell = 2;
    CHECK(change(a, &text, &nb, do_delete, &x));
    CHECK_STR(summary(a, &nb), S("c:print(\"hello\")\\1 + 2|m:# Sums\\\\A notebook for the tests.|"
                                 "r:|c:s = \"tè 😀 \\\\ \\\"q\\\"\"\\"));
    x.cell = 4;
    CHECK(!change(a, &text, &nb, do_delete, &x));
    // Down to none, and up again from none.
    x.cell = 0;
    for (u32 i = 0; i < 4; i++) CHECK(change(a, &text, &nb, do_delete, &x));
    CHECK_EQ(nb.count, 0);
    CHECK(str_find(text, S("\"cells\": [],")) != STR_NPOS);
    CHECK(str_find(text, S("\"custom_top\": true")) != STR_NPOS);
    x = (Args){.cell = 0, .kind = NB_RAW};
    CHECK(change(a, &text, &nb, do_insert, &x));
    CHECK_EQ(nb.count, 1);
    CHECK(
        str_starts_with(text, S("{\n \"cells\": [\n  {\n   \"cell_type\": \"raw\",\n   \"id\":")));
    CHECK(str_find(text, S("\n  }\n ],\n \"metadata\"")) != STR_NPOS);

    // A file without line breaks stays without, and before 4.5 a cell has no id.
    Str bare = S("{\"nbformat\":4,\"nbformat_minor\":4,\"cells\":[]}");
    Notebook small = parsed(a, bare);
    x = (Args){.cell = 0, .kind = NB_CODE};
    CHECK(change(a, &bare, &small, do_insert, &x));
    CHECK(change(a, &bare, &small, do_insert, &x));
    x.cell = 2;
    CHECK(change(a, &bare, &small, do_insert, &x));
    CHECK_STR(bare, S("{\"nbformat\":4,\"nbformat_minor\":4,\"cells\":["
                      "{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},"
                      "\"outputs\":[],\"source\":[]},"
                      "{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},"
                      "\"outputs\":[],\"source\":[]},"
                      "{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},"
                      "\"outputs\":[],\"source\":[]}]}"));
    arena_free(a);
}

TEST(notebook_cell_changes_kind) {
    Arena *a = arena_new(0);
    Str text = sample(a);
    Notebook nb = parsed(a, text);
    // Code to prose: the outputs and the count go, the rest stays.
    Args x = {.cell = 1, .kind = NB_MARKDOWN};
    CHECK(change(a, &text, &nb, do_kind, &x));
    CHECK_EQ(nb.cells[1].kind, NB_MARKDOWN);
    CHECK_STR(str_sub(text, nb.cells[1].start, nb.cells[1].end),
              S("{\n   \"cell_type\": \"markdown\",\n   \"id\": \"load\",\n"
                "   \"metadata\": {\"tags\": [\"keep\"], \"custom\": {\"n\": 1}},\n"
                "   \"source\": [\n    \"print(\\\"hello\\\")\\n\",\n    \"1 + 2\"\n   ]\n  }"));
    CHECK(!change(a, &text, &nb, do_kind, &x)); // it is one already
    // And back: an empty list of outputs and no count.
    x.kind = NB_CODE;
    CHECK(change(a, &text, &nb, do_kind, &x));
    CHECK_EQ(nb.cells[1].kind, NB_CODE);
    CHECK_EQ(nb.cells[1].execution_count, -1);
    CHECK(nb.cells[1].outputs_end > nb.cells[1].outputs_start && !nb.cells[1].output_count);
    CHECK(str_ends_with(str_sub(text, nb.cells[1].start, nb.cells[1].end),
                        S("   ],\n   \"execution_count\": null,\n   \"outputs\": []\n  }")));
    // Prose to raw is only the name.
    x = (Args){.cell = 0, .kind = NB_RAW};
    usize len = text.len;
    CHECK(change(a, &text, &nb, do_kind, &x));
    CHECK_EQ(text.len, len - strlen("markdown") + strlen("raw"));
    // The last cell: what goes is in the middle and (future_key) not at the end.
    x = (Args){.cell = 4, .kind = NB_RAW};
    CHECK(change(a, &text, &nb, do_kind, &x));
    CHECK_STR(str_sub(text, nb.cells[4].start, nb.cells[4].end),
              S("{\n   \"attachments\": {},\n   \"cell_type\": \"raw\",\n   \"id\": \"last\",\n"
                "   \"metadata\": {},\n   \"source\": [\n    \"s = \\\"t\\u00e8 \\ud83d\\ude00 "
                "\\\\\\\\ \\\\\\\"q\\\\\\\"\\\"\\n\"\n   ],\n   \"future_key\": [1, 2, {\"a\": "
                "null}]\n  }"));
    // What goes is at the end, or at the start, or is all but the name.
    static const struct {
        const char *before, *after;
    } cases[] = {
        {"{\"cell_type\":\"code\",\"outputs\":[],\"execution_count\":2}",
         "{\"cell_type\":\"markdown\"}"},
        {"{\"execution_count\":2,\"outputs\":[],\"cell_type\":\"code\"}",
         "{\"cell_type\":\"markdown\"}"},
        {"{\"outputs\":[],\"source\":\"x\",\"execution_count\":2,\"cell_type\":\"code\","
         "\"outputs\":[]}",
         "{\"source\":\"x\",\"cell_type\":\"markdown\"}"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Str bare = str_fmt(a, "{\"nbformat\":4,\"cells\":[%s]}", cases[i].before);
        Notebook small = parsed(a, bare);
        x = (Args){.cell = 0, .kind = NB_MARKDOWN};
        CHECK(change(a, &bare, &small, do_kind, &x));
        CHECK_STR(bare, str_fmt(a, "{\"nbformat\":4,\"cells\":[%s]}", cases[i].after));
        // A code cell again, with what it lacks and nothing twice.
        x.kind = NB_CODE;
        CHECK(change(a, &bare, &small, do_kind, &x));
        CHECK(str_ends_with(
            bare, S("\"cell_type\":\"code\",\"execution_count\":null,\"outputs\":[]}]}")));
    }
    x.cell = 7;
    CHECK(!change(a, &text, &nb, do_kind, &x));
    arena_free(a);
}

TEST(notebook_outputs_cleared_and_added) {
    Arena *a = arena_new(0);
    Str text = sample(a);
    Notebook nb = parsed(a, text);
    Args x = {.cell = 1};
    CHECK(change(a, &text, &nb, do_clear, &x));
    CHECK_EQ(nb.cells[1].output_count, 0);
    CHECK_EQ(nb.cells[1].execution_count, -1);
    CHECK_STR(str_sub(text, nb.cells[1].outputs_start, nb.cells[1].outputs_end), S("[]"));
    CHECK_EQ(nb.cells[2].output_count, 3);
    CHECK(!change(a, &text, &nb, do_clear, &x)); // nothing left to clear
    x.cell = 0;
    CHECK(!change(a, &text, &nb, do_clear, &x)); // prose
    x.cell = 9;
    CHECK(!change(a, &text, &nb, do_clear, &x));
    // The count alone.
    x = (Args){.cell = 1, .count = 12};
    CHECK(change(a, &text, &nb, do_count, &x));
    CHECK_EQ(nb.cells[1].execution_count, 12);
    CHECK(!change(a, &text, &nb, do_count, &x));
    x.count = -1;
    CHECK(change(a, &text, &nb, do_count, &x));
    CHECK_STR(str_sub(text, nb.cells[1].count_start, nb.cells[1].count_end), S("null"));
    x.cell = 0;
    CHECK(!change(a, &text, &nb, do_count, &x));
    // An output into an empty list, then one after it.
    x = (Args){.cell = 1,
               .text = S(" {\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":\"a\\n\"}\n")};
    CHECK(change(a, &text, &nb, do_output, &x));
    x.text = S("{\"output_type\":\"stream\",\"name\":\"stderr\",\"text\":\"b\"}");
    CHECK(change(a, &text, &nb, do_output, &x));
    CHECK_EQ(nb.cells[1].output_count, 2);
    CHECK_STR(nb.cells[1].outputs[0].text, S("a\n"));
    CHECK(nb.cells[1].outputs[1].is_stderr);
    CHECK_STR(str_sub(text, nb.cells[1].outputs_start, nb.cells[1].outputs_end),
              S("[\n    {\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":\"a\\n\"},\n"
                "    {\"output_type\":\"stream\",\"name\":\"stderr\",\"text\":\"b\"}\n   ]"));
    // Only an object that is JSON goes into the file.
    static const char *const bad[] = {"", "[]", "{\"a\":1} x", "{\"a\":}", "{\"a\":\"\xff\"}", "7"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        x.text = str_from_cstr(bad[i]);
        CHECK(!change(a, &text, &nb, do_output, &x));
    }
    x = (Args){.cell = 0, .text = S("{}")};
    CHECK(!change(a, &text, &nb, do_output, &x));
    // All at once.
    x.cell = UINT32_MAX;
    CHECK(change(a, &text, &nb, do_clear, &x));
    for (u32 i = 0; i < nb.count; i++) {
        CHECK_EQ(nb.cells[i].output_count, 0);
        CHECK_EQ(nb.cells[i].execution_count, -1);
    }
    CHECK(!change(a, &text, &nb, do_clear, &x));
    CHECK(str_find(text, S("\"future_key\": [1, 2, {\"a\": null}]")) != STR_NPOS);
    arena_free(a);
}

TEST(notebook_places_in_a_source) {
    Arena *a = arena_new(0);
    //                                                                  the source starts at 51
    Str text = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"source\":[\"a\\n\", "
                 "\"\\u00e8\\ud83d\\ude00\", \"\", \"b\"]}]}");
    Notebook nb = parsed(a, text);
    const NbCell *c = &nb.cells[0];
    CHECK_STR(c->source, S("a\nè😀b"));
    u32 base = c->source_start;
    CHECK_EQ(text.ptr[base], '[');
    // source offset -> place: a, \n, è (2 bytes), 😀 (4), b, the end.
    static const struct {
        u32 source, text;
    } places[] = {{0, 2}, {1, 3}, {2, 9}, {4, 15}, {8, 35}, {9, 36}};
    for (usize i = 0; i < ARRAY_LEN(places); i++) {
        u32 at = 0, back = 99;
        CHECK(notebook_source_to_text(text, c, places[i].source, &at));
        CHECK_EQ(at - base, places[i].text);
        CHECK(notebook_text_to_source(text, c, at, &back));
        CHECK_EQ(back, places[i].source);
    }
    u32 at;
    // Inside a character, past the end.
    CHECK(!notebook_source_to_text(text, c, 3, &at));
    CHECK(!notebook_source_to_text(text, c, 5, &at));
    CHECK(!notebook_source_to_text(text, c, 10, &at));
    // The end of a line's string is the same place of the source as the start of the next.
    CHECK(notebook_text_to_source(text, c, base + 5, &at));
    CHECK_EQ(at, 2);
    // Inside an escape, on a quote that opens, between the strings, outside the source.
    CHECK(!notebook_text_to_source(text, c, base + 4, &at));
    CHECK(!notebook_text_to_source(text, c, base + 10, &at));
    CHECK(!notebook_text_to_source(text, c, base + 21, &at));
    CHECK(!notebook_text_to_source(text, c, base + 1, &at));
    CHECK(!notebook_text_to_source(text, c, base + 6, &at));
    CHECK(!notebook_text_to_source(text, c, base, &at));
    CHECK(!notebook_text_to_source(text, c, 3, &at));
    CHECK(!notebook_text_to_source(text, c, c->source_end, &at));
    // A surrogate alone is the replacement character, three bytes.
    text =
        S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"source\":\"\\ud83dx\\ude00\"}]}");
    nb = parsed(a, text);
    c = &nb.cells[0];
    CHECK_EQ(c->source.len, 7);
    CHECK(notebook_source_to_text(text, c, 3, &at));
    CHECK_EQ(text.ptr[at], 'x');
    CHECK(notebook_source_to_text(text, c, 7, &at));
    CHECK_EQ(text.ptr[at], '"');
    // No source, no places; an empty list has none either.
    text = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\"},{\"cell_type\":\"code\","
             "\"source\":[]}]}");
    nb = parsed(a, text);
    CHECK(!notebook_source_to_text(text, &nb.cells[0], 0, &at));
    CHECK(!notebook_source_to_text(text, &nb.cells[1], 0, &at));
    arena_free(a);
}

static Str ansi_runs(Arena *a, Str text) {
    Str out = S(""), run;
    usize at = 0;
    NbAnsi state = {0};
    int color;
    bool bold;
    while (nb_ansi_next(text, &at, &state, &run, &color, &bold))
        out = str_fmt(a, "%.*s[%d%s:%.*s]", STR_ARG(out), color, bold ? "b" : "", STR_ARG(run));
    return out;
}

TEST(notebook_terminal_colors) {
    Arena *a = arena_new(0);
    CHECK_STR(ansi_runs(a, S("plain")), S("[-1:plain]"));
    CHECK_STR(ansi_runs(a, S("")), S(""));
    CHECK_STR(ansi_runs(a, S("a\x1b[31mred\x1b[0m b")), S("[-1:a][1:red][-1: b]"));
    CHECK_STR(ansi_runs(a, S("\x1b[1;32mg\x1b[22mn\x1b[39md\x1b[mz")),
              S("[2b:g][2:n][-1:d][-1:z]"));
    CHECK_STR(ansi_runs(a, S("\x1b[0;31mE\x1b[0m: x")), S("[1:E][-1:: x]"));
    CHECK_STR(ansi_runs(a, S("\x1b[90ma\x1b[97mb\x1b[37mc\x1b[30md")), S("[8:a][15:b][7:c][0:d]"));
    // A color by number or by parts is not one of the sixteen: its numbers are passed, and
    // what follows them still counts.
    CHECK_STR(ansi_runs(a, S("\x1b[31m\x1b[38;5;1;1mx")), S("[1b:x]"));
    CHECK_STR(ansi_runs(a, S("\x1b[38;2;31;32;33;34my")), S("[4:y]"));
    CHECK_STR(ansi_runs(a, S("\x1b[48;5;31mz\x1b[1;0mw")), S("[-1:z][-1:w]"));
    // Other sequences, and broken ones, leave no trace.
    CHECK_STR(ansi_runs(a, S("a\x1b[2Kb\x1b[?25lc\x1b"
                             "Md\x1b")),
              S("[-1:a][-1:b][-1:c][-1:d]"));
    CHECK_STR(ansi_runs(a, S("a\x1b[31")), S("[-1:a]"));
    CHECK_STR(ansi_runs(a, S("a\x1b[")), S("[-1:a]"));
    CHECK_STR(ansi_runs(a, S("\x1b[99999999999999999999mq")), S("[-1:q]"));
    arena_free(a);
}

TEST(notebook_apply_skips_what_does_not_fit) {
    Arena *a = arena_new(0);
    NbEdit edits[] = {{9, 12, S("x")}, {4, 2, S("y")}, {3, 5, S("--")}, {0, 0, S(">")}};
    CHECK_STR(notebook_apply(a, S("abcdefg"), edits, ARRAY_LEN(edits)), S(">abc--fg"));
    CHECK_STR(notebook_apply(a, S("abc"), NULL, 0), S("abc"));
    NbEdit end[] = {{3, 3, S("d")}, {0, 3, S("")}};
    CHECK_STR(notebook_apply(a, S("abc"), end, 2), S("d"));
    arena_free(a);
}

// What a cell prints arrives in pieces: they are one output while the stream is the same.
TEST(notebook_stream_text_joins_the_last_output) {
    Arena *a = arena_new(0);
    Str text = S("{\"cells\":[{\"cell_type\":\"code\",\"execution_count\":1,\"outputs\":[],"
                 "\"source\":\"x\"},{\"cell_type\":\"markdown\",\"source\":\"m\"}],"
                 "\"nbformat\":4,\"nbformat_minor\":4}");
    Notebook nb;
    Str error;
    CHECK(notebook_parse(a, text, &nb, &error));
    struct {
        bool is_stderr;
        const char *more;
    } steps[] = {{false, "a"}, {false, "b\nc"}, {true, "oops\n"}, {true, "again"}, {false, "\n"}};
    for (u32 i = 0; i < ARRAY_LEN(steps); i++) {
        NbEdits edits = {0};
        CHECK(notebook_append_stream(a, text, &nb, 0, steps[i].is_stderr,
                                     str_from_cstr(steps[i].more), &edits));
        CHECK_EQ(edits.len, 1);
        text = notebook_apply(a, text, edits.items, edits.len);
        array_free(&edits);
        CHECK(notebook_parse(a, text, &nb, &error));
    }
    CHECK_EQ(nb.cells[0].output_count, 3);
    CHECK_STR(nb.cells[0].outputs[0].text, S("ab\nc"));
    CHECK(!nb.cells[0].outputs[0].is_stderr);
    CHECK_STR(nb.cells[0].outputs[1].text, S("oops\nagain"));
    CHECK(nb.cells[0].outputs[1].is_stderr);
    CHECK_STR(nb.cells[0].outputs[2].text, S("\n"));
    CHECK_EQ(nb.cells[0].outputs[0].kind, NB_OUT_STREAM);
    // In the file: a string a line.
    CHECK(str_find(text, S("{\"name\":\"stdout\",\"output_type\":\"stream\","
                           "\"text\":[\"ab\\n\",\"c\"]}")) != STR_NPOS);
    CHECK(str_find(text, S("\"name\":\"stderr\"")) != STR_NPOS);
    CHECK_EQ(nb.cells[0].execution_count, 1);

    // Nothing, text that is not UTF-8, a cell that is not code, a cell that is not there.
    NbEdits edits = {0};
    CHECK(!notebook_append_stream(a, text, &nb, 0, false, S(""), &edits));
    CHECK(!notebook_append_stream(a, text, &nb, 0, false, S("\xff"), &edits));
    CHECK(!notebook_append_stream(a, text, &nb, 1, false, S("x"), &edits));
    CHECK(!notebook_append_stream(a, text, &nb, 2, false, S("x"), &edits));
    CHECK_EQ(edits.len, 0);
    // An output holds no more than NB_MAX_STREAM bytes: exactly that many, and not one more.
    char *big = arena_push(a, NB_MAX_STREAM + 1, 1);
    memset(big, 'z', NB_MAX_STREAM + 1);
    CHECK(!notebook_append_stream(a, text, &nb, 0, false, (Str){big, NB_MAX_STREAM}, &edits));
    CHECK(notebook_append_stream(a, text, &nb, 0, false, (Str){big, NB_MAX_STREAM - 1}, &edits));
    array_free(&edits);
    CHECK(notebook_append_stream(a, text, &nb, 0, true, (Str){big, NB_MAX_STREAM}, &edits));
    array_free(&edits);
    CHECK(!notebook_append_stream(a, text, &nb, 0, true, (Str){big, NB_MAX_STREAM + 1}, &edits));
    arena_free(a);
}

// --- the text at its edges --------------------------------------------------------------------

// Copies in memory of exactly their size, so that a read one byte before or past a text, or
// one cell past a notebook's, is one the sanitizer reports.
typedef Array(void *) Blocks;
static Blocks g_blocks;

static Str exact(Str s) {
    usize size = MAX(s.len, 1);
    char *block = malloc(size);
    array_push(&g_blocks, block);
    char *at = block + size - s.len;
    if (s.len) memcpy(at, s.ptr, s.len);
    return (Str){at, s.len};
}

static void exact_cells(Notebook *nb) {
    usize size = nb->count * sizeof(NbCell);
    NbCell *cells = malloc(MAX(size, 1));
    array_push(&g_blocks, cells);
    if (size) memcpy(cells, nb->cells, size);
    nb->cells = cells;
}

static void exact_free(void) {
    for (usize i = 0; i < g_blocks.len; i++) free(g_blocks.items[i]);
    array_free(&g_blocks);
}

static bool reads(Arena *a, Str text) {
    Notebook nb;
    return notebook_parse(a, exact(text), &nb, NULL);
}

// The smallest notebook with one more member, "a", whose value is the JSON given.
static Str with_value(Arena *a, Str json) {
    return str_fmt(a, "{\"nbformat\":4,\"cells\":[],\"a\":%.*s}", STR_ARG(json));
}

static bool reads_value(Arena *a, const char *json) {
    return reads(a, with_value(a, str_from_cstr(json)));
}

// A notebook written with `unit` for each '@' of the template: one level of indentation.
static Str indented(Arena *a, const char *template, const char *unit) {
    Str out = S("");
    for (const char *p = template; *p; p++)
        out = *p == '@' ? str_fmt(a, "%.*s%s", STR_ARG(out), unit)
                        : str_fmt(a, "%.*s%c", STR_ARG(out), *p);
    return out;
}

// The text after the edits, which are freed.
static Str applied(Arena *a, Str text, NbEdits *edits) {
    for (usize i = 1; i < edits->len; i++) CHECK(edits->items[i].end <= edits->items[i - 1].start);
    Str out = notebook_apply(a, text, edits->items, edits->len);
    array_free(edits);
    return out;
}

TEST(notebook_scans_strings_as_json_has_them) {
    Arena *a = arena_new(0);
    static const char *const good[] = {
        "\"\"",          "\"a\"",        "\" \"",        "\"\x7f\"",
        "\"t\xc3\xa8\"", "\"\\\"\"",     "\"\\\\\"",     "\"\\/\"",
        "\"\\b\"",       "\"\\f\"",      "\"\\n\"",      "\"\\r\"",
        "\"\\t\"",       "\"x\\ny\"",    "\"\\u0000\"",  "\"\\u9999\"",
        "\"\\uaaaa\"",   "\"\\uffff\"",  "\"\\uAAAA\"",  "\"\\uFFFF\"",
        "\"\\u00e9e\"",  "\"\\u0041A\"", "\"\\ud800\"",  "\"\\ud83d\\ude00\"",
        "\"\\\\\\\\\"",  "\"\\\"\\\"\"", "\"a\\tb\\n\"", "\"{[,:]}\"",
    };
    for (usize i = 0; i < ARRAY_LEN(good); i++) {
        CHECK(reads_value(a, good[i]));
        if (!reads_value(a, good[i])) fprintf(stderr, "    %s\n", good[i]);
    }
    static const char *const bad[] = {
        "\"\\x\"",     "\"\\a\"",     "\"\\0\"",     "\"\\U0041\"", "\"\\'\"",     "\"\\ \"",
        "\"\\u000/\"", "\"\\u000:\"", "\"\\u000`\"", "\"\\u000g\"", "\"\\u000@\"", "\"\\u000G\"",
        "\"\\ug000\"", "\"\\u0g00\"", "\"\\u00g0\"", "\"\\u12\"",   "\"\\u\"",     "\"\\u123\"",
        "\"\x01\"",    "\"\x1f\"",    "\"a\nb\"",    "\"a\tb\"",    "\"abc",       "'a'",
        "\"a\\\"",     "\"\\",        "\"\\u00",     "a\"",         "\"a\"\"",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!reads_value(a, bad[i]));
        if (reads_value(a, bad[i])) fprintf(stderr, "    %s\n", bad[i]);
    }
    // A backslash before a byte that is zero is no escape.
    Str zero = S("{\"nbformat\":4,\"cells\":[],\"a\":\"\\\0\"}");
    CHECK_EQ(zero.len, 34);
    CHECK(!reads(a, zero));
    exact_free();
    arena_free(a);
}

TEST(notebook_scans_numbers_and_words_as_json_has_them) {
    Arena *a = arena_new(0);
    static const char *const good[] = {
        "0",          "-0",
        "7",          "-1",
        "1234567890", "0.5",
        "-0.25",      "10.01",
        "1e5",        "1E5",
        "1e+5",       "1e-5",
        "1E+5",       "1E-5",
        "0e0",        "-0.0e-0",
        "1.5e3",      "true",
        "false",      "null",
        " 1 ",        "\t-2.5E+10\r\n",
    };
    for (usize i = 0; i < ARRAY_LEN(good); i++) {
        CHECK(reads_value(a, good[i]));
        if (!reads_value(a, good[i])) fprintf(stderr, "    %s\n", good[i]);
    }
    static const char *const bad[] = {
        "",      "-",     "+1",   "01",   "-01",       "00",    ".5",   "1.",    "1.e5",
        "-.5",   "1e",    "1E",   "1e+",  "1e-",       "1e+-5", "1ee5", "1e5.5", "1.2.3",
        "--1",   "- 1",   "0x10", "1 2",  "1a",        "e5",    "+",    "tru",   "trux",
        "truee", "t",     "True", "fals", "falsy",     "f",     "nul",  "nulll", "n",
        "nil",   "tnull", "NaN",  "1,",   "truefalse",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!reads_value(a, bad[i]));
        if (reads_value(a, bad[i])) fprintf(stderr, "    %s\n", bad[i]);
    }
    exact_free();
    arena_free(a);
}

TEST(notebook_scans_objects_and_lists_as_json_has_them) {
    Arena *a = arena_new(0);
    // White space is a space, a tab or a line break, anywhere between the parts.
    CHECK(reads(a, S("\t{\r\n\"nbformat\"\t:\r4 ,\n\"cells\" : [ ] , \"a\":{ } ,\"b\":[\t]\r\n,"
                     "\"c\" :[ 1 , { \"k\" : [ ] } ,\n[\n]\n]\r\n}\r\n \t")));
    CHECK(reads_value(a, "{ }"));
    CHECK(reads_value(a, "[ ]"));
    CHECK(reads_value(a, "{\"k\" : 1}"));
    CHECK(reads_value(a, "{\"k\":1 ,\"l\":2}"));
    CHECK(reads_value(a, "{\"k\":1, \"l\":2}"));
    CHECK(reads_value(a, "[1 ,2, 3]"));
    CHECK(!reads_value(a, "{\f}"));
    CHECK(!reads_value(a, "[\v]"));
    CHECK(!reads(a, S("\xc2\xa0{\"nbformat\":4,\"cells\":[]}")));
    static const char *const bad[] = {
        "",
        " ",
        "{",
        "x",
        "[\"nbformat\":4,\"cells\":[]}",
        "\"nbformat\":4,\"cells\":[]}",
        "{\"nbformat\":4,\"cells\":[]]",
        "{\"nbformat\":4 \"cells\":[]}",
        "{\"nbformat\":4,,\"cells\":[]}",
        "{,\"nbformat\":4,\"cells\":[]}",
        "{\"nbformat\":4,\"cells\":[],:1}",
        "{\"nbformat\":4,\"cells\":[],a\":1}",
        "{\"nbformat\":4,\"cells\":[],a:1}",
        "{\"nbformat\":4,\"cells\":[],1:1}",
        "{\"nbformat\":4,\"cells\":[],\"a\";1}",
        "{\"nbformat\":4,\"cells\":[],\"a\"}",
        "{\"nbformat\":4,\"cells\":[],\"a\":}",
        "{\"nbformat\":4,\"cells\":[],\"a\":-}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[\"x\n,\"y\"]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":{,\"b\":1}",
        "{\"nbformat\":4,\"cells\":[],\"a\":{\"x\",\"y\":1}",
        "{\"nbformat\":4,\"cells\":[],\"a\":{\"x\":,\"y\":1}",
        "{\"nbformat\":4,\"cells\":[],\"a\":{\"x\":1;}}",
        "{\"nbformat\":4,\"cells\":[],\"a\":{\"x\":1]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[{\"x\":1]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[{\"x\"]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[{\"x\":]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[{]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[,\"b\":1}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[1}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[1,]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[1;2]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[1 2]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[[1,}]}",
        "{\"nbformat\":4,\"cells\":[],\"a\":[}",
        "{\"nbformat\":4,\"cells\":[],\"a\":{]}",
        "{\"nbformat\":4,\"cells\":[]}}",
        "{\"nbformat\":4,\"cells\":[]},",
        "{\"nbformat\":4,\"cells\":[]}{}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        Notebook nb;
        Str error;
        CHECK(!notebook_parse(a, exact(str_from_cstr(bad[i])), &nb, &error));
        CHECK_STR(error, S("the file is not JSON"));
        if (error.len != 20) fprintf(stderr, "    %s\n", bad[i]);
    }
    exact_free();
    arena_free(a);
}

// Cut anywhere, a notebook is not one: and nothing past the cut is read.
TEST(notebook_refuses_a_text_cut_short) {
    Arena *a = arena_new(0);
    Str whole = S("{ \"nbformat\" : 4 , \"metadata\":{\"a\":[true,false,null,-1.5e+3,0.25E-2,10],"
                  "\"s\":\"x\\n\\u00e9\\ud83d\\ude00\\\\\\\"\"},\n\t\"cells\":[ {\"cell_type\":"
                  "\"code\",\"execution_count\":12,\"source\":[\"a\\n\",\"b\"],\"outputs\":[{"
                  "\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":\"t\"} , {} ]} ,\r\n"
                  "{\"cell_type\":\"markdown\",\"source\":\"m\"}] ,\"nbformat_minor\":5}");
    CHECK(reads(a, whole));
    for (usize n = 0; n < whole.len; n++) {
        ArenaMark mark = arena_mark(a);
        bool read = reads(a, str_sub(whole, 0, n));
        CHECK(!read);
        if (read) fprintf(stderr, "    cut at %zu\n", n);
        arena_reset_to(mark);
        exact_free();
    }
    // White space after it is the notebook still.
    CHECK(reads(a, str_concat(a, whole, S(" \n\t\r"))));
    exact_free();
    arena_free(a);
}

// "a": N lists or objects, each in the one before.
static Str nested(Arena *a, u32 depth, bool objects) {
    ByteBuf b = {0};
    Str open = objects ? S("{\"k\":") : S("[");
    for (u32 i = 0; i < depth; i++) array_append(&b, (const u8 *)open.ptr, open.len);
    if (objects) array_push(&b, '1');
    for (u32 i = 0; i < depth; i++) array_push(&b, objects ? '}' : ']');
    Str out = with_value(a, (Str){(char *)b.items, b.len});
    array_free(&b);
    return out;
}

TEST(notebook_nesting_has_a_depth) {
    Arena *a = arena_new(0);
    // A hundred levels with the notebook's own: that deep and no deeper.
    CHECK(reads(a, nested(a, 99, false)));
    CHECK(!reads(a, nested(a, 100, false)));
    CHECK(reads(a, nested(a, 99, true)));
    CHECK(!reads(a, nested(a, 100, true)));
    CHECK(reads(a, nested(a, 1, true)));
    // What is closed no longer counts: any number of things side by side.
    static const char *const things[] = {"[]", "{}", "[1]", "{\"k\":1}", "[[]]", "{\"k\":{}}"};
    for (usize k = 0; k < ARRAY_LEN(things); k++) {
        Str list = S("[");
        for (u32 i = 0; i < 150; i++)
            list = str_fmt(a, "%.*s%s%s", STR_ARG(list), i ? "," : "", things[k]);
        CHECK(reads(a, with_value(a, str_concat(a, list, S("]")))));
        Str object = S("{");
        for (u32 i = 0; i < 150; i++)
            object = str_fmt(a, "%.*s%s\"k\":%s", STR_ARG(object), i ? "," : "", things[k]);
        CHECK(reads(a, with_value(a, str_concat(a, object, S("}")))));
    }
    exact_free();
    arena_free(a);
}

// A notebook of `cells` raw cells and then one code cell with `outputs` empty outputs.
static Str crowded(Arena *a, u32 cells, u32 outputs) {
    ByteBuf b = {0};
    const char *open = "{\"nbformat\":4,\"cells\":[";
    array_append(&b, (const u8 *)open, strlen(open));
    for (u32 i = 0; i < cells; i++) array_append(&b, (const u8 *)"{\"cell_type\":\"raw\"},", 20);
    const char *code = "{\"cell_type\":\"code\",\"outputs\":[";
    array_append(&b, (const u8 *)code, strlen(code));
    for (u32 i = 0; i < outputs; i++) {
        Str one = i ? S(",{}") : S("{}");
        array_append(&b, (const u8 *)one.ptr, one.len);
    }
    array_append(&b, (const u8 *)"]}]}", 4);
    Str out = str_dup(a, (Str){(char *)b.items, b.len});
    array_free(&b);
    return out;
}

TEST(notebook_holds_so_many_cells_and_outputs) {
    Arena *a = arena_new(0);
    Notebook nb;
    Str error;
    NbEdits edits = {0};
    // Cells: exactly as many as may be, and then no room for one more.
    Str text = crowded(a, NB_MAX_CELLS - 1, 0);
    CHECK(notebook_parse(a, text, &nb, &error));
    CHECK_EQ(nb.count, NB_MAX_CELLS);
    CHECK(!notebook_insert_cell(a, text, &nb, 0, NB_RAW, 1, &edits));
    CHECK(!notebook_insert_cell(a, text, &nb, nb.count, NB_RAW, 1, &edits));
    CHECK_EQ(edits.len, 0);
    CHECK(!notebook_parse(a, crowded(a, NB_MAX_CELLS, 0), &nb, &error));
    CHECK_STR(error, S("the notebook has too many cells"));
    CHECK_EQ(nb.count, 0);
    text = crowded(a, NB_MAX_CELLS - 2, 0);
    CHECK(notebook_parse(a, text, &nb, &error));
    CHECK(notebook_insert_cell(a, text, &nb, nb.count, NB_RAW, 1, &edits));
    array_free(&edits);

    // Outputs of one cell.
    static const char *const output =
        "{\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":\"x\"}";
    text = crowded(a, 0, NB_MAX_OUTPUTS);
    CHECK(notebook_parse(a, text, &nb, &error));
    CHECK_EQ(nb.cells[0].output_count, NB_MAX_OUTPUTS);
    CHECK(!notebook_append_output(a, text, &nb, 0, str_from_cstr(output), &edits));
    CHECK(!notebook_append_stream(a, text, &nb, 0, false, S("x"), &edits));
    CHECK_EQ(edits.len, 0);
    CHECK(!notebook_parse(a, crowded(a, 0, NB_MAX_OUTPUTS + 1), &nb, &error));
    CHECK_STR(error, S("a cell has too many outputs"));
    text = crowded(a, 0, NB_MAX_OUTPUTS - 1);
    CHECK(notebook_parse(a, text, &nb, &error));
    CHECK_EQ(nb.cells[0].output_count, NB_MAX_OUTPUTS - 1);
    CHECK(notebook_append_output(a, text, &nb, 0, str_from_cstr(output), &edits));
    text = applied(a, text, &edits);
    CHECK(notebook_parse(a, text, &nb, &error));
    CHECK_EQ(nb.cells[0].output_count, NB_MAX_OUTPUTS);

    // A text of two gigabytes is refused before any of it is read, and so is an output.
    Str huge = {"{}", UINT32_MAX / 2};
    CHECK(!notebook_parse(a, huge, &nb, &error));
    CHECK_STR(error, S("the file is too large"));
    text = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"outputs\":[]}]}");
    nb = parsed(a, text);
    CHECK(!notebook_append_output(a, text, &nb, 0, huge, &edits));
    CHECK_EQ(edits.len, 0);
    arena_free(a);
}

TEST(notebook_reads_each_part_wherever_it_is) {
    Arena *a = arena_new(0);
    // Each part as the first thing of its cell, and counts that are and are not one.
    Str text = S("{\"cells\":["
                 "{\"source\":\"s\",\"cell_type\":\"code\"},"
                 "{\"id\":\"i1\",\"cell_type\":\"code\"},"
                 "{\"execution_count\":0,\"cell_type\":\"code\"},"
                 "{\"outputs\":[],\"cell_type\":\"code\"},"
                 "{\"cell_type\":\"code\",\"execution_count\":-3},"
                 "{\"cell_type\":\"code\",\"execution_count\":null},"
                 "{\"cell_type\":\"code\",\"execution_count\":\"5\"},"
                 "{\"execution_count\":3,\"outputs\":[],\"cell_type\":\"markdown\"},"
                 "{\"cell_type\":\"code\",\"execution_count\":12,\"id\":7},"
                 "{\"cell_type\":\"code\",\"source\":[]},"
                 "{\"cell_type\":\"code\",\"source\":[\"\",\"a\",\"\",\"b\\n\",\"\"]}"
                 "],\"nbformat\":4}");
    Notebook nb = parsed(a, text);
    CHECK_EQ(nb.count, 11);
    if (nb.count == 11) {
        const NbCell *c = nb.cells;
        CHECK_STR(c[0].source, S("s"));
        CHECK_STR(str_sub(text, c[0].source_start, c[0].source_end), S("\"s\""));
        CHECK_STR(c[1].id, S("i1"));
        CHECK_STR(c[0].id, S(""));
        CHECK_EQ(c[2].execution_count, 0);
        CHECK_STR(str_sub(text, c[2].count_start, c[2].count_end), S("0"));
        CHECK_STR(str_sub(text, c[3].outputs_start, c[3].outputs_end), S("[]"));
        CHECK_EQ(c[3].output_count, 0);
        CHECK_EQ(c[4].execution_count, -1);
        CHECK_STR(str_sub(text, c[4].count_start, c[4].count_end), S("-3"));
        CHECK_EQ(c[5].execution_count, -1);
        CHECK_STR(str_sub(text, c[5].count_start, c[5].count_end), S("null"));
        CHECK_EQ(c[6].execution_count, -1);
        CHECK_EQ(c[7].execution_count, -1);
        CHECK_EQ(c[7].count_start, 0);
        CHECK_EQ(c[7].count_end, 0);
        CHECK_EQ(c[7].outputs_start, 0);
        CHECK_EQ(c[7].outputs_end, 0);
        CHECK_EQ(c[8].execution_count, 12);
        CHECK_STR(c[8].id, S(""));
        CHECK_STR(c[9].source, S(""));
        CHECK_STR(str_sub(text, c[9].source_start, c[9].source_end), S("[]"));
        CHECK_STR(c[10].source, S("ab\n"));
        // A place is in the cell that starts at or before it.
        CHECK_EQ(notebook_cell_at(&nb, 0), 0);
        CHECK_EQ(notebook_cell_at(&nb, c[0].start), 0);
        CHECK_EQ(notebook_cell_at(&nb, c[1].start - 1), 0);
        CHECK_EQ(notebook_cell_at(&nb, c[1].start), 1);
        CHECK_EQ(notebook_cell_at(&nb, c[1].start + 1), 1);
        CHECK_EQ(notebook_cell_at(&nb, c[10].start - 1), 9);
        CHECK_EQ(notebook_cell_at(&nb, c[10].start), 10);
        CHECK_EQ(notebook_cell_at(&nb, UINT32_MAX), 10);
        exact_cells(&nb);
        CHECK_EQ(notebook_cell_at(&nb, UINT32_MAX), 10);
    }
    nb = parsed(a, S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\"}]}"));
    exact_cells(&nb);
    CHECK_EQ(notebook_cell_at(&nb, 0), 0);
    CHECK_EQ(notebook_cell_at(&nb, 1000), 0);

    // The format's number, and the minor one from 0 to 1000.
    static const struct {
        const char *minor;
        u32 want;
    } minors[] = {{"0", 0},       {"1", 1},       {"5", 5},     {"999", 999},
                  {"1000", 1000}, {"1001", 1000}, {"-3", 0},    {"\"5\"", 0},
                  {"null", 0},    {"2.7", 2},     {"1e9", 1000}};
    for (usize i = 0; i < ARRAY_LEN(minors); i++) {
        nb = parsed(
            a, str_fmt(a, "{\"nbformat_minor\":%s,\"nbformat\":4,\"cells\":[]}", minors[i].minor));
        CHECK_EQ(nb.minor, minors[i].want);
    }
    static const char *const formats[] = {"4.5",  "3.9", "5",     "-4", "true",
                                          "null", "[4]", "\"4\"", "0",  "1"};
    for (usize i = 0; i < ARRAY_LEN(formats); i++) {
        Str error;
        CHECK(!notebook_parse(a, str_fmt(a, "{\"nbformat\":%s,\"cells\":[]}", formats[i]), &nb,
                              &error));
        CHECK_STR(error, S("not a notebook of format 4"));
    }
    CHECK(reads(a, S("{\"nbformat\":4e0,\"cells\":[]}")));

    // What the notebook runs with: the language of the kernel when no other is given.
    nb = parsed(a, S("{\"metadata\":{\"kernelspec\":{\"name\":\"k\",\"display_name\":\"K\","
                     "\"language\":\"L\"}},\"nbformat\":4,\"cells\":[]}"));
    CHECK_STR(nb.kernel, S("k"));
    CHECK_STR(nb.kernel_title, S("K"));
    CHECK_STR(nb.language, S("L"));
    nb = parsed(a, S("{\"nbformat\":4,\"cells\":[],\"metadata\":{\"kernelspec\":{\"language\":"
                     "\"L\"},\"language_info\":{\"name\":\"N\"}}}"));
    CHECK_STR(nb.language, S("N"));
    CHECK_STR(nb.kernel, S(""));
    CHECK_STR(nb.kernel_title, S(""));
    nb = parsed(a, S("{\"nbformat\":4,\"cells\":[],\"metadata\":7}"));
    CHECK_STR(nb.language, S(""));
    exact_free();
    arena_free(a);
}

// A code cell whose outputs are the JSON given.
static Notebook with_outputs(Arena *a, const char *outputs) {
    return parsed(
        a, str_fmt(a, "{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\",\"outputs\":[%s]}]}",
                   outputs));
}

TEST(notebook_reads_each_kind_of_output) {
    Arena *a = arena_new(0);
    Notebook nb = with_outputs(
        a, "{\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":[\"a\\n\",\"b\"]},"
           "{\"output_type\":\"stream\",\"text\":7},"
           "{\"output_type\":\"execute_result\",\"data\":{\"text/plain\":[\"1\",\"2\"]}},"
           "{\"output_type\":\"display_data\",\"data\":{\"image/jpeg\":\"/9j/\\n 4AAQ\\r\\n\","
           "\"image/png\":[\"iVB\\n\",\"OR\\t\"],\"image/svg+xml\":[\"<svg\",\"/>\"],"
           "\"text/markdown\":\"**m**\"}},"
           "{\"output_type\":\"error\",\"ename\":\"E\",\"evalue\":\"v\",\"traceback\":"
           "[\"l1\",5,\"l2\",\"\",\"l4\"]},"
           "{\"output_type\":\"error\",\"traceback\":\"no\"},"
           "{\"output_type\":7}");
    const NbOutput *o = nb.cells[0].outputs;
    CHECK_EQ(nb.cells[0].output_count, 7);
    if (nb.cells[0].output_count == 7) {
        CHECK_EQ(o[0].kind, NB_OUT_STREAM);
        CHECK(!o[0].is_stderr);
        CHECK_STR(o[0].text, S("a\nb"));
        CHECK_EQ(o[1].kind, NB_OUT_STREAM);
        CHECK_STR(o[1].text, S(""));
        CHECK_EQ(o[2].kind, NB_OUT_DATA);
        CHECK_STR(o[2].text, S("12"));
        CHECK_STR(o[2].unshown, S(""));
        CHECK_STR(o[2].png, S(""));
        CHECK_STR(o[2].jpeg, S(""));
        CHECK_EQ(o[3].kind, NB_OUT_DATA);
        CHECK_STR(o[3].jpeg, S("/9j/4AAQ"));
        CHECK_STR(o[3].png, S("iVBOR"));
        CHECK_STR(o[3].svg, S("<svg/>"));
        CHECK_STR(o[3].markdown, S("**m**"));
        CHECK_STR(o[3].text, S(""));
        CHECK_EQ(o[4].kind, NB_OUT_ERROR);
        CHECK_STR(o[4].ename, S("E"));
        CHECK_STR(o[4].evalue, S("v"));
        CHECK_STR(o[4].text, S("l1\nl2\n\nl4"));
        CHECK_EQ(o[5].kind, NB_OUT_ERROR);
        CHECK_STR(o[5].text, S(""));
        CHECK_STR(o[5].ename, S(""));
        CHECK_EQ(o[6].kind, NB_OUT_OTHER);
        CHECK_STR(o[6].unshown, S("output"));
    }
    // A form that is not shown is named: the first of them, in this order.
    static const char *const forms[] = {"application/vnd.jupyter.widget-view+json", "text/html",
                                        "application/javascript", "text/latex"};
    for (usize i = 0; i < ARRAY_LEN(forms); i++) {
        nb = with_outputs(
            a, str_cstr(a, str_fmt(a, "{\"output_type\":\"display_data\",\"data\":{\"%s\":\"x\"}}",
                                   forms[i])));
        CHECK_STR(nb.cells[0].outputs[0].unshown, str_from_cstr(forms[i]));
        for (usize k = i + 1; k < ARRAY_LEN(forms); k++) {
            nb = with_outputs(
                a,
                str_cstr(
                    a, str_fmt(a, "{\"output_type\":\"display_data\",\"data\":{\"%s\":1,\"%s\":2}}",
                               forms[k], forms[i])));
            CHECK_STR(nb.cells[0].outputs[0].unshown, str_from_cstr(forms[i]));
        }
    }
    arena_free(a);
}

// One cell of code, written with one indentation or another.
static const char *const k_lined =
    "{\n@\"cells\": [\n@@{\n@@@\"cell_type\": \"code\",\n@@@\"execution_count\": 3,\n"
    "@@@\"metadata\": {},\n@@@\"outputs\": [],\n@@@\"source\": [\n@@@@\"a\\n\",\n@@@@\"b\"\n@@@]\n"
    "@@}\n@],\n@\"nbformat\": 4,\n@\"nbformat_minor\": 4\n}\n";
static const char *const k_output =
    "{\"output_type\":\"stream\",\"name\":\"stdout\",\"text\":\"x\"}";

TEST(notebook_edits_follow_the_indentation_of_the_file) {
    Arena *a = arena_new(0);
    static const char *const units[] = {" ", "  ", "\t", "    ", " \t"};
    for (usize u = 0; u < ARRAY_LEN(units); u++) {
        const char *unit = units[u];
        Str text = exact(indented(a, k_lined, unit));
        Notebook nb = parsed(a, text);
        exact_cells(&nb);
        NbEdits edits = {0};
        Str cell = indented(a,
                            "@@{\n@@@\"cell_type\": \"code\",\n@@@\"execution_count\": 3,\n"
                            "@@@\"metadata\": {},\n@@@\"outputs\": [],\n@@@\"source\": [\n"
                            "@@@@\"a\\n\",\n@@@@\"b\"\n@@@]\n@@}",
                            unit);
        CHECK(str_find(text, cell) != STR_NPOS);

        // A cell after the last, and one before the first.
        CHECK(notebook_insert_cell(a, text, &nb, 1, NB_MARKDOWN, 7, &edits));
        CHECK_EQ(edits.len, 1);
        Str want = indented(a,
                            "{\n@\"cells\": [\n%CELL%,\n@@{\n@@@\"cell_type\": \"markdown\",\n"
                            "@@@\"metadata\": {},\n@@@\"source\": []\n@@}\n@],\n"
                            "@\"nbformat\": 4,\n@\"nbformat_minor\": 4\n}\n",
                            unit);
        usize hole = str_find(want, S("%CELL%"));
        want = str_fmt(a, "%.*s%.*s%.*s", STR_ARG(str_sub(want, 0, hole)), STR_ARG(cell),
                       STR_ARG(str_sub(want, hole + 6, want.len)));
        CHECK_STR(applied(a, text, &edits), want);
        CHECK(notebook_insert_cell(a, text, &nb, 0, NB_CODE, 7, &edits));
        want = indented(a,
                        "{\n@\"cells\": [\n@@{\n@@@\"cell_type\": \"code\",\n"
                        "@@@\"execution_count\": null,\n@@@\"metadata\": {},\n"
                        "@@@\"outputs\": [],\n@@@\"source\": []\n@@},\n%CELL%\n@],\n"
                        "@\"nbformat\": 4,\n@\"nbformat_minor\": 4\n}\n",
                        unit);
        hole = str_find(want, S("%CELL%"));
        want = str_fmt(a, "%.*s%.*s%.*s", STR_ARG(str_sub(want, 0, hole)), STR_ARG(cell),
                       STR_ARG(str_sub(want, hole + 6, want.len)));
        CHECK_STR(applied(a, text, &edits), want);

        // A first output and a second.
        CHECK(notebook_append_output(a, text, &nb, 0, str_from_cstr(k_output), &edits));
        Str one = applied(a, text, &edits);
        CHECK(str_find(one, str_fmt(a, "%.*s%s%.*s",
                                    STR_ARG(indented(a, "\n@@@\"outputs\": [\n@@@@", unit)),
                                    k_output, STR_ARG(indented(a, "\n@@@],\n", unit)))) !=
              STR_NPOS);
        Notebook then = parsed(a, one);
        CHECK(
            notebook_append_output(a, one, &then, 0, S(" {\"output_type\":\"later\"}\n"), &edits));
        Str two = applied(a, one, &edits);
        CHECK(
            str_find(two, str_fmt(a, "%.*s%s%.*s",
                                  STR_ARG(indented(a, "\n@@@\"outputs\": [\n@@@@", unit)), k_output,
                                  STR_ARG(indented(a,
                                                   ",\n@@@@{\"output_type\":\"later\"}"
                                                   "\n@@@],\n",
                                                   unit)))) != STR_NPOS);
        CHECK_EQ(two.len, one.len + indented(a, ",\n@@@@{\"output_type\":\"later\"}", unit).len);

        // A source of three lines, and of none.
        CHECK(notebook_set_source(a, text, &nb, 0, S("x\ny\n\nz"), &edits));
        Str sourced = applied(a, text, &edits);
        CHECK(str_find(sourced, indented(a,
                                         "\n@@@\"source\": [\n@@@@\"x\\n\",\n@@@@\"y\\n\",\n"
                                         "@@@@\"\\n\",\n@@@@\"z\"\n@@@]\n@@}\n",
                                         unit)) != STR_NPOS);
        CHECK_STR(parsed(a, sourced).cells[0].source, S("x\ny\n\nz"));
        CHECK(notebook_set_source(a, text, &nb, 0, S("x\n"), &edits));
        sourced = applied(a, text, &edits);
        CHECK(str_find(sourced, indented(a, "\n@@@\"source\": [\n@@@@\"x\\n\"\n@@@]\n@@}\n",
                                         unit)) != STR_NPOS);
        CHECK(notebook_set_source(a, text, &nb, 0, S(""), &edits));
        sourced = applied(a, text, &edits);
        CHECK(str_find(sourced, indented(a, "\n@@@\"source\": []\n@@}\n", unit)) != STR_NPOS);

        // Prose, and code again: what a code cell has comes back after the rest.
        CHECK(notebook_set_kind(a, text, &nb, 0, NB_MARKDOWN, &edits));
        CHECK_EQ(edits.len, 3);
        Str prose = applied(a, text, &edits);
        CHECK(str_find(prose, indented(a,
                                       "\n@@{\n@@@\"cell_type\": \"markdown\",\n"
                                       "@@@\"metadata\": {},\n@@@\"source\": [\n@@@@\"a\\n\",\n"
                                       "@@@@\"b\"\n@@@]\n@@}\n@],\n",
                                       unit)) != STR_NPOS);
        then = parsed(a, prose);
        CHECK(notebook_set_kind(a, prose, &then, 0, NB_CODE, &edits));
        CHECK_EQ(edits.len, 2);
        Str code = applied(a, prose, &edits);
        CHECK(str_find(code, indented(a,
                                      "\n@@{\n@@@\"cell_type\": \"code\",\n"
                                      "@@@\"metadata\": {},\n@@@\"source\": [\n@@@@\"a\\n\",\n"
                                      "@@@@\"b\"\n@@@],\n@@@\"execution_count\": null,\n"
                                      "@@@\"outputs\": []\n@@}\n@],\n",
                                      unit)) != STR_NPOS);

        // A first cell in a list that has none: a level in from the line of the list.
        text = exact(indented(a, "{\n@\"cells\": [],\n@\"nbformat\": 4\n}", unit));
        nb = parsed(a, text);
        CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 7, &edits));
        CHECK_STR(applied(a, text, &edits),
                  indented(a,
                           "{\n@\"cells\": [\n@ {\n@  \"cell_type\": \"raw\",\n"
                           "@  \"metadata\": {},\n@  \"source\": []\n@ }\n@],\n"
                           "@\"nbformat\": 4\n}",
                           unit));
        exact_free();
    }
    arena_free(a);
}

TEST(notebook_edits_keep_a_file_without_lines_so) {
    Arena *a = arena_new(0);
    NbEdits edits = {0};
    Str text = exact(S("{\"cells\":[{\"cell_type\":\"code\",\"execution_count\":3,\"metadata\":{},"
                       "\"outputs\":[],\"source\":[\"a\\n\",\"b\"]}],\"nbformat\":4,"
                       "\"nbformat_minor\":4}"));
    Notebook nb = parsed(a, text);
    exact_cells(&nb);
    CHECK(notebook_insert_cell(a, text, &nb, 1, NB_MARKDOWN, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\":[{\"cell_type\":\"code\",\"execution_count\":3,\"metadata\":{},"
                "\"outputs\":[],\"source\":[\"a\\n\",\"b\"]},{\"cell_type\":\"markdown\","
                "\"metadata\":{},\"source\":[]}],\"nbformat\":4,\"nbformat_minor\":4}"));
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_CODE, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\":[{\"cell_type\":\"code\",\"execution_count\":null,\"metadata\":{},"
                "\"outputs\":[],\"source\":[]},{\"cell_type\":\"code\",\"execution_count\":3,"
                "\"metadata\":{},\"outputs\":[],\"source\":[\"a\\n\",\"b\"]}],\"nbformat\":4,"
                "\"nbformat_minor\":4}"));
    CHECK(notebook_append_output(a, text, &nb, 0, str_from_cstr(k_output), &edits));
    Str one = applied(a, text, &edits);
    CHECK(str_find(one, str_fmt(a, "\"outputs\":[%s],\"source\"", k_output)) != STR_NPOS);
    Notebook then = parsed(a, one);
    CHECK(notebook_append_output(a, one, &then, 0, S("{}"), &edits));
    CHECK(str_find(applied(a, one, &edits),
                   str_fmt(a, "\"outputs\":[%s,{}],\"source\"", k_output)) != STR_NPOS);
    CHECK(notebook_set_source(a, text, &nb, 0, S("x\ny\nz"), &edits));
    CHECK(str_find(applied(a, text, &edits), S("\"source\":[\"x\\n\",\"y\\n\",\"z\"]}]")) !=
          STR_NPOS);
    CHECK(notebook_set_kind(a, text, &nb, 0, NB_RAW, &edits));
    Str raw = applied(a, text, &edits);
    CHECK(
        str_find(raw, S("[{\"cell_type\":\"raw\",\"metadata\":{},\"source\":[\"a\\n\",\"b\"]}]")) !=
        STR_NPOS);
    then = parsed(a, raw);
    CHECK(notebook_set_kind(a, raw, &then, 0, NB_CODE, &edits));
    CHECK(str_find(applied(a, raw, &edits),
                   S("[{\"cell_type\":\"code\",\"metadata\":{},\"source\":[\"a\\n\",\"b\"],"
                     "\"execution_count\":null,\"outputs\":[]}]")) != STR_NPOS);

    // An empty list, in a file of one line and in one whose only line break ends it.
    text = exact(S("{\"cells\":[],\"nbformat\":4}"));
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 7, &edits));
    CHECK_STR(
        applied(a, text, &edits),
        S("{\"cells\":[{\"cell_type\":\"raw\",\"metadata\":{},\"source\":[]}],\"nbformat\":4}"));
    text = exact(S("{\"cells\":[],\"nbformat\":4}\n"));
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\":[\n {\n  \"cell_type\": \"raw\",\n  \"metadata\": {},\n"
                "  \"source\": []\n }\n],\"nbformat\":4}\n"));
    // The line of the list starts the file, after a space.
    text = exact(S(" {\"cells\": [],\n\"nbformat\": 4}"));
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S(" {\"cells\": [\n  {\n   \"cell_type\": \"raw\",\n   \"metadata\": {},\n"
                "   \"source\": []\n  }\n ],\n\"nbformat\": 4}"));
    text = exact(S("{\"nbformat\": 4,\n\t \"cells\": [  ]}"));
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\": 4,\n\t \"cells\": [\n\t  {\n\t   \"cell_type\": \"raw\",\n"
                "\t   \"metadata\": {},\n\t   \"source\": []\n\t  }\n\t ]}"));
    exact_free();
    arena_free(a);
}

TEST(notebook_edits_take_the_shape_of_the_cell_beside) {
    Arena *a = arena_new(0);
    NbEdits edits = {0};
    // The first cell on lines of its own, the second after it on its line.
    Str text = exact(S("{\"cells\": [\n  {\n    \"cell_type\": \"raw\"\n  }, {\"cell_type\": "
                       "\"raw\"}],\n\"nbformat\": 4}"));
    Notebook nb = parsed(a, text);
    exact_cells(&nb);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_MARKDOWN, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\": [\n  {\n    \"cell_type\": \"markdown\",\n    \"metadata\": {},\n"
                "    \"source\": []\n  },\n  {\n    \"cell_type\": \"raw\"\n  }, {\"cell_type\": "
                "\"raw\"}],\n\"nbformat\": 4}"));
    CHECK(notebook_insert_cell(a, text, &nb, 1, NB_MARKDOWN, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\": [\n  {\n    \"cell_type\": \"raw\"\n  }, {\"cell_type\":\"markdown\","
                "\"metadata\":{},\"source\":[]},{\"cell_type\": \"raw\"}],\n\"nbformat\": 4}"));
    CHECK(notebook_insert_cell(a, text, &nb, 2, NB_MARKDOWN, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\": [\n  {\n    \"cell_type\": \"raw\"\n  }, {\"cell_type\": \"raw\"},"
                "{\"cell_type\":\"markdown\",\"metadata\":{},\"source\":[]}],\n\"nbformat\": 4}"));
    CHECK(!notebook_insert_cell(a, text, &nb, 3, NB_MARKDOWN, 7, &edits));
    CHECK_EQ(edits.len, 0);

    // Keys no deeper than their cell, or on the line of its brace: one space more is a level.
    text = exact(S("{\"cells\": [\n  {\n  \"cell_type\": \"raw\"\n  }\n], \"nbformat\": 4}"));
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 1, NB_MARKDOWN, 7, &edits));
    CHECK_STR(
        applied(a, text, &edits),
        S("{\"cells\": [\n  {\n  \"cell_type\": \"raw\"\n  },\n  {\n   \"cell_type\": "
          "\"markdown\",\n   \"metadata\": {},\n   \"source\": []\n  }\n], \"nbformat\": 4}"));
    text = exact(S("{\"cells\": [\n\t{\"cell_type\": \"code\",\n\t    \"outputs\": [], \"source\": "
                   "[]}\n], \"nbformat\": 4}"));
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 7, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\": [\n\t{\n\t \"cell_type\": \"raw\",\n\t \"metadata\": {},\n"
                "\t \"source\": []\n\t},\n\t{\"cell_type\": \"code\",\n\t    \"outputs\": [], "
                "\"source\": []}\n], \"nbformat\": 4}"));
    CHECK(notebook_append_output(a, text, &nb, 0, S("{}"), &edits));
    CHECK(str_find(applied(a, text, &edits), S("\"outputs\": [\n\t  {}\n\t ], \"source\"")) !=
          STR_NPOS);
    CHECK(notebook_set_source(a, text, &nb, 0, S("q"), &edits));
    CHECK(str_find(applied(a, text, &edits), S("\"source\": [\n\t  \"q\"\n\t ]}\n]")) != STR_NPOS);
    exact_free();
    arena_free(a);
}

TEST(notebook_new_cells_have_ids_of_their_own) {
    Arena *a = arena_new(0);
    NbEdits edits = {0};
    // From format 4.5 on a cell has an id, eight digits made from the seed.
    Str text = exact(S("{\"cells\":[{\"cell_type\":\"raw\",\"id\":\"00000003\"},{\"cell_type\":"
                       "\"raw\",\"id\":\"0000002a\"},{\"cell_type\":\"raw\",\"id\":\"1699d45c\"}],"
                       "\"nbformat\":4,\"nbformat_minor\":5}"));
    Notebook nb = parsed(a, text);
    exact_cells(&nb);
    static const struct {
        u64 seed;
        const char *id;
    } cases[] = {
        {0x2b, "0000002b"},
        {0x0000000300000001ull, "00000002"},
        {0x100000000ull, "00000001"},
        {0xffffffff00000000ull, "ffffffff"},
        {0x2a, "fffb0dc9"}, // taken, and so is the one after it: the third
        {3, "c1dca6d0"},    // taken: the one after it
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        CHECK(notebook_insert_cell(a, text, &nb, 3, NB_MARKDOWN, cases[i].seed, &edits));
        Notebook then = parsed(a, applied(a, text, &edits));
        CHECK_EQ(then.count, 4);
        if (then.count == 4) CHECK_STR(then.cells[3].id, str_from_cstr(cases[i].id));
    }
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_CODE, 0x2b, &edits));
    CHECK(str_starts_with(str_sub(applied(a, text, &edits), nb.cells_start, text.len),
                          S("[{\"cell_type\":\"code\",\"execution_count\":null,\"id\":\"0000002b\","
                            "\"metadata\":{},\"outputs\":[],\"source\":[]},{")));
    // Before it, none.
    text = S("{\"cells\":[],\"nbformat\":4,\"nbformat_minor\":4}");
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 0x2b, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\":[{\"cell_type\":\"raw\",\"metadata\":{},\"source\":[]}],\"nbformat\":4,"
                "\"nbformat_minor\":4}"));
    text = S("{\"cells\":[],\"nbformat\":4,\"nbformat_minor\":6}");
    nb = parsed(a, text);
    CHECK(notebook_insert_cell(a, text, &nb, 0, NB_RAW, 0x2b, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"cells\":[{\"cell_type\":\"raw\",\"id\":\"0000002b\",\"metadata\":{},"
                "\"source\":[]}],\"nbformat\":4,\"nbformat_minor\":6}"));
    exact_free();
    arena_free(a);
}

TEST(notebook_edits_at_the_first_and_the_last_cell) {
    Arena *a = arena_new(0);
    NbEdits edits = {0};
    Str text = exact(S("{\"nbformat\":4,\"cells\":[ {\"cell_type\":\"raw\",\"source\":\"a\"} , "
                       "{\"cell_type\":\"raw\",\"source\":\"b\"} ,\n{\"cell_type\":\"raw\","
                       "\"source\":\"c\"} ]}"));
    Notebook nb = parsed(a, text);
    exact_cells(&nb);
    // Out of the list: the cell, and the comma that joined it to one that stays.
    CHECK(notebook_delete_cell(a, text, &nb, 0, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[ {\"cell_type\":\"raw\",\"source\":\"b\"} ,\n"
                "{\"cell_type\":\"raw\",\"source\":\"c\"} ]}"));
    CHECK(notebook_delete_cell(a, text, &nb, 1, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[ {\"cell_type\":\"raw\",\"source\":\"a\"} , "
                "{\"cell_type\":\"raw\",\"source\":\"c\"} ]}"));
    CHECK(notebook_delete_cell(a, text, &nb, 2, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[ {\"cell_type\":\"raw\",\"source\":\"a\"} , "
                "{\"cell_type\":\"raw\",\"source\":\"b\"} ]}"));
    CHECK(!notebook_delete_cell(a, text, &nb, 3, &edits));
    CHECK(!notebook_delete_cell(a, text, &nb, UINT32_MAX, &edits));
    // Places changed: each cell as it was written, and what was between them.
    CHECK(notebook_swap_cells(a, text, &nb, 0, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[ {\"cell_type\":\"raw\",\"source\":\"b\"} , "
                "{\"cell_type\":\"raw\",\"source\":\"a\"} ,\n{\"cell_type\":\"raw\","
                "\"source\":\"c\"} ]}"));
    CHECK(notebook_swap_cells(a, text, &nb, 1, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[ {\"cell_type\":\"raw\",\"source\":\"a\"} , "
                "{\"cell_type\":\"raw\",\"source\":\"c\"} ,\n{\"cell_type\":\"raw\","
                "\"source\":\"b\"} ]}"));
    CHECK(!notebook_swap_cells(a, text, &nb, 2, &edits));
    CHECK(!notebook_swap_cells(a, text, &nb, 3, &edits));
    CHECK(!notebook_swap_cells(a, text, &nb, UINT32_MAX, &edits));
    // No such cell for the others either.
    CHECK(!notebook_set_source(a, text, &nb, 3, S("x"), &edits));
    CHECK(!notebook_set_kind(a, text, &nb, 3, NB_CODE, &edits));
    CHECK(!notebook_clear_outputs(a, text, &nb, 3, &edits));
    CHECK(!notebook_set_count(a, text, &nb, 3, 1, &edits));
    CHECK(!notebook_append_output(a, text, &nb, 3, S("{}"), &edits));
    CHECK(!notebook_append_stream(a, text, &nb, 3, false, S("x"), &edits));
    CHECK_EQ(edits.len, 0);

    // The only cell goes with all that is in the list, and two change places.
    text = exact(S("{\"nbformat\":4,\"cells\":[\n {\"cell_type\":\"raw\"}\n]}"));
    nb = parsed(a, text);
    exact_cells(&nb);
    CHECK(!notebook_swap_cells(a, text, &nb, 0, &edits));
    CHECK(notebook_delete_cell(a, text, &nb, 0, &edits));
    CHECK_STR(applied(a, text, &edits), S("{\"nbformat\":4,\"cells\":[]}"));
    text =
        exact(S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\"},{\"cell_type\":\"code\"}]}"));
    nb = parsed(a, text);
    exact_cells(&nb);
    CHECK(notebook_swap_cells(a, text, &nb, 0, &edits));
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"code\"},{\"cell_type\":\"raw\"}]}"));
    CHECK(!notebook_swap_cells(a, text, &nb, 1, &edits));

    // A text that did not read has no cells and no list to put one in.
    Notebook none;
    CHECK(!notebook_parse(a, S("{\"nbformat\":4}"), &none, NULL));
    CHECK(!notebook_insert_cell(a, S("{\"nbformat\":4}"), &none, 0, NB_CODE, 1, &edits));
    CHECK(!notebook_delete_cell(a, S("{\"nbformat\":4}"), &none, 0, &edits));
    CHECK(!notebook_clear_outputs(a, S("{\"nbformat\":4}"), &none, UINT32_MAX, &edits));
    CHECK_EQ(edits.len, 0);
    array_free(&edits);
    exact_free();
    arena_free(a);
}

TEST(notebook_counts_and_outputs_at_their_edges) {
    Arena *a = arena_new(0);
    NbEdits edits = {0};
    // 0: outputs and a count; 1: a count alone; 2: outputs alone; 3: neither; 4: prose that
    // has both; 5: nothing to clear.
    Str text = exact(S("{\"nbformat\":4,\"cells\":["
                       "{\"cell_type\":\"code\",\"outputs\":[{}],\"execution_count\":5},"
                       "{\"cell_type\":\"code\",\"execution_count\":6},"
                       "{\"cell_type\":\"code\",\"outputs\":[{},{}]},"
                       "{\"cell_type\":\"code\"},"
                       "{\"cell_type\":\"markdown\",\"outputs\":[{}],\"execution_count\":7},"
                       "{\"cell_type\":\"code\",\"outputs\":[],\"execution_count\":null}]}"));
    Notebook nb = parsed(a, text);
    exact_cells(&nb);
    static const char *const cleared[] = {
        "{\"cell_type\":\"code\",\"outputs\":[],\"execution_count\":null}",
        "{\"cell_type\":\"code\",\"execution_count\":null}",
        "{\"cell_type\":\"code\",\"outputs\":[]}",
    };
    for (u32 i = 0; i < 3; i++) {
        CHECK(notebook_clear_outputs(a, text, &nb, i, &edits));
        CHECK_EQ(edits.len, i ? 1 : 2);
        Str now = applied(a, text, &edits);
        Notebook then = parsed(a, now);
        CHECK_STR(str_sub(now, then.cells[i].start, then.cells[i].end), str_from_cstr(cleared[i]));
        CHECK_EQ(now.len, text.len - (i == 2 ? 5 : i ? -3 : -1));
    }
    for (u32 i = 3; i < 7; i++) CHECK(!notebook_clear_outputs(a, text, &nb, i, &edits));
    CHECK_EQ(edits.len, 0);
    CHECK(notebook_clear_outputs(a, text, &nb, UINT32_MAX, &edits));
    CHECK_EQ(edits.len, 4);
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":["
                "{\"cell_type\":\"code\",\"outputs\":[],\"execution_count\":null},"
                "{\"cell_type\":\"code\",\"execution_count\":null},"
                "{\"cell_type\":\"code\",\"outputs\":[]},"
                "{\"cell_type\":\"code\"},"
                "{\"cell_type\":\"markdown\",\"outputs\":[{}],\"execution_count\":7},"
                "{\"cell_type\":\"code\",\"outputs\":[],\"execution_count\":null}]}"));

    // A count: a number from 0 up, null below.
    static const struct {
        u32 cell;
        i64 count;
        const char *want;
    } counts[] = {
        {0, 0, "0"},
        {0, 1, "1"},
        {0, 6, "6"},
        {0, -1, "null"},
        {0, -7, "null"},
        {0, 5, NULL},
        {1, 12345678901234, "12345678901234"},
        {2, 1, NULL},
        {3, 1, NULL},
        {4, 1, NULL},
        {5, -1, NULL},
        {5, 0, "0"},
        {6, 1, NULL},
    };
    for (usize i = 0; i < ARRAY_LEN(counts); i++) {
        bool made = notebook_set_count(a, text, &nb, counts[i].cell, counts[i].count, &edits);
        CHECK_EQ(made, counts[i].want != NULL);
        CHECK_EQ(edits.len, made ? 1 : 0);
        if (!made || !counts[i].want) continue;
        Str now = applied(a, text, &edits);
        Notebook then = parsed(a, now);
        const NbCell *c = &then.cells[counts[i].cell];
        CHECK_STR(str_sub(now, c->count_start, c->count_end), str_from_cstr(counts[i].want));
        CHECK_EQ(c->execution_count, MAX(counts[i].count, -1));
        CHECK_EQ(c->output_count, nb.cells[counts[i].cell].output_count);
    }

    // An output: only an object, all of it, in a code cell that has a list for them.
    CHECK(!notebook_append_output(a, text, &nb, 1, S("{}"), &edits));
    CHECK(!notebook_append_output(a, text, &nb, 3, S("{}"), &edits));
    CHECK(!notebook_append_output(a, text, &nb, 4, S("{}"), &edits));
    CHECK(!notebook_append_output(a, text, &nb, 6, S("{}"), &edits));
    static const char *const refused[] = {
        "", " ", "[]", "1", "{", "{} x", "{}{}", "x{}", "{\"a\":\"\xff\"}", "{\"a\":01}", "\"{}\""};
    for (usize i = 0; i < ARRAY_LEN(refused); i++)
        CHECK(!notebook_append_output(a, text, &nb, 0, exact(str_from_cstr(refused[i])), &edits));
    CHECK(!notebook_append_output(a, text, &nb, 0, (Str){0}, &edits));
    CHECK_EQ(edits.len, 0);
    CHECK(notebook_append_output(a, text, &nb, 0, exact(S("\n {\"a\": [1]}\t")), &edits));
    CHECK(str_find(applied(a, text, &edits), S("\"outputs\":[{},{\"a\": [1]}],")) != STR_NPOS);
    CHECK(notebook_append_output(a, text, &nb, 5, exact(S("{}")), &edits));
    CHECK(
        str_ends_with(applied(a, text, &edits), S("\"outputs\":[{}],\"execution_count\":null}]}")));
    CHECK(notebook_append_stream(a, text, &nb, 5, true, S("e"), &edits));
    CHECK(str_ends_with(applied(a, text, &edits),
                        S("\"outputs\":[{\"name\":\"stderr\",\"output_type\":\"stream\","
                          "\"text\":[\"e\"]}],\"execution_count\":null}]}")));
    CHECK(!notebook_append_stream(a, text, &nb, 6, true, S("e"), &edits));
    CHECK(!notebook_append_stream(a, text, &nb, 3, true, S("e"), &edits));
    CHECK_EQ(edits.len, 0);

    // Edits are added after those that are there, which stay as they are.
    NbEdit kept = {7, 7, S("kept")};
    array_push(&edits, kept);
    CHECK(notebook_clear_outputs(a, text, &nb, UINT32_MAX, &edits));
    CHECK_EQ(edits.len, 5);
    CHECK_STR(edits.items[0].text, S("kept"));
    for (usize i = 2; i < edits.len; i++) CHECK(edits.items[i].end <= edits.items[i - 1].start);
    CHECK(!notebook_clear_outputs(a, text, &nb, 5, &edits));
    CHECK_EQ(edits.len, 5);
    array_free(&edits);
    exact_free();
    arena_free(a);
}

TEST(notebook_kind_changes_keep_the_other_members) {
    Arena *a = arena_new(0);
    NbEdits edits = {0};
    // Each cell with what makes it code at a different place: prose loses exactly that.
    static const struct {
        const char *code, *prose;
    } cases[] = {
        {"{\"cell_type\":\"code\",\"execution_count\":1,\"outputs\":[]}",
         "{\"cell_type\":\"raw\"}"},
        {"{\"execution_count\":1,\"outputs\":[],\"cell_type\":\"code\"}",
         "{\"cell_type\":\"raw\"}"},
        {"{\"outputs\":[],\"cell_type\":\"code\",\"execution_count\":1}",
         "{\"cell_type\":\"raw\"}"},
        {"{\"cell_type\":\"code\"}", "{\"cell_type\":\"raw\"}"},
        {"{\"a\":1,\"outputs\":[],\"b\":2,\"execution_count\":1,\"cell_type\":\"code\",\"c\":3}",
         "{\"a\":1,\"b\":2,\"cell_type\":\"raw\",\"c\":3}"},
        {"{\"a\":1 , \"outputs\":[] , \"execution_count\":1 , \"cell_type\":\"code\" ,\"c\":3 , "
         "\"outputs\":[] }",
         "{\"a\":1 , \"cell_type\":\"raw\" ,\"c\":3 }"},
        {"{\"cell_type\":\"code\",\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5,\"outputs\":[],"
         "\"execution_count\":1}",
         "{\"cell_type\":\"raw\",\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5}"},
        {"{\"cell_type\":\"code\",\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5,\"f\":6,"
         "\"execution_count\":1}",
         "{\"cell_type\":\"raw\",\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5,\"f\":6}"},
        {"{\"cell_type\":\"code\",\"outputs\":[],\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5,\"f\":6}",
         "{\"cell_type\":\"raw\",\"a\":1,\"b\":2,\"c\":3,\"d\":4,\"e\":5,\"f\":6}"},
        {"{\"cell_type\":\"code\",\"outputs_\":[],\"execution_coun\":1,\"Outputs\":2}",
         "{\"cell_type\":\"raw\",\"outputs_\":[],\"execution_coun\":1,\"Outputs\":2}"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Str text = exact(str_fmt(a, "{\"nbformat\":4,\"cells\":[%s]}", cases[i].code));
        Notebook nb = parsed(a, text);
        CHECK(!notebook_set_kind(a, text, &nb, 0, NB_CODE, &edits));
        CHECK(notebook_set_kind(a, text, &nb, 0, NB_RAW, &edits));
        CHECK_STR(applied(a, text, &edits),
                  str_fmt(a, "{\"nbformat\":4,\"cells\":[%s]}", cases[i].prose));
    }
    // Code gains what it has not: after the last member, and nothing twice.
    static const struct {
        const char *prose, *code;
        u32 edits;
    } back[] = {
        {"{\"cell_type\":\"raw\"}",
         "{\"cell_type\":\"code\",\"execution_count\":null,\"outputs\":[]}", 2},
        {"{\"execution_count\":2,\"cell_type\":\"markdown\"}",
         "{\"execution_count\":2,\"cell_type\":\"code\",\"outputs\":[]}", 2},
        {"{\"outputs\":[],\"cell_type\":\"markdown\"}",
         "{\"outputs\":[],\"cell_type\":\"code\",\"execution_count\":null}", 2},
        {"{\"outputs\":[],\"cell_type\":\"markdown\",\"execution_count\":2}",
         "{\"outputs\":[],\"cell_type\":\"code\",\"execution_count\":2}", 1},
        {"{\"cell_type\":\"markdown\",\"source\":\"s\" }",
         "{\"cell_type\":\"code\",\"source\":\"s\",\"execution_count\":null,\"outputs\":[] }", 2},
    };
    for (usize i = 0; i < ARRAY_LEN(back); i++) {
        Str text = exact(str_fmt(a, "{\"nbformat\":4,\"cells\":[%s]}", back[i].prose));
        Notebook nb = parsed(a, text);
        // After an edit that was there already.
        NbEdit kept = {1, 1, S("kept")};
        array_push(&edits, kept);
        CHECK(notebook_set_kind(a, text, &nb, 0, NB_CODE, &edits));
        CHECK_EQ(edits.len, back[i].edits + 1);
        CHECK_STR(edits.items[0].text, S("kept"));
        CHECK_STR(notebook_apply(a, text, edits.items + 1, edits.len - 1),
                  str_fmt(a, "{\"nbformat\":4,\"cells\":[%s]}", back[i].code));
        array_free(&edits);
    }
    // Prose to prose: the name alone.
    Str text = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\",\"outputs\":1}]}");
    Notebook nb = parsed(a, text);
    CHECK(notebook_set_kind(a, text, &nb, 0, NB_MARKDOWN, &edits));
    CHECK_EQ(edits.len, 1);
    CHECK_STR(applied(a, text, &edits),
              S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"markdown\",\"outputs\":1}]}"));
    exact_free();
    arena_free(a);
}

TEST(notebook_source_edit_starts_and_ends_at_characters) {
    Arena *a = arena_new(0);
    static const struct {
        const char *was, *source, *text;
        u32 head, tail; // bytes of the old value kept at each side
    } cases[] = {
        {"\"t\xc3\xa9\"", "t\xc3\xaa", "\xc3\xaa", 2, 1}, // the last byte differs
        {"\"\xc3\xa9t\"", "\xc4\xa9t", "\xc4\xa9", 1, 2}, // the first byte differs
        {"\"\xe2\x82\xac\"", "\xe2\x82\xad", "\xe2\x82\xad", 1, 1},
        {"\"\xe2\x82\xac\"", "\xe2\x83\xac", "\xe2\x83\xac", 1, 1},
        {"\"\xf0\x9f\x98\x80\"", "\xf0\x9f\x99\x80", "\xf0\x9f\x99\x80", 1, 1},
        {"\"aa\"", "aaa", "a", 3, 1},
        {"\"aaa\"", "aa", "", 3, 1},
        {"\"ab\"", "", "", 1, 1},
        {"\"\"", "x", "x", 1, 1},
        {"\"a\\nb\"", "a\tb", "t", 3, 2},
        {"[\"a\\n\",\"b\"]", "a\nc", "c", 8, 2},
        {"[\"a\"]", "", "", 1, 1},
        {"[]", "a", "\"a\"", 1, 1},
        {"[  ]", "a", "\"a\"", 1, 1},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Str was = str_from_cstr(cases[i].was);
        Str text = exact(str_fmt(
            a, "{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\",\"source\":%s}]}", cases[i].was));
        Notebook nb = parsed(a, text);
        const NbCell *c = &nb.cells[0];
        NbEdits edits = {0};
        CHECK(!notebook_set_source(a, text, &nb, 0, c->source, &edits));
        CHECK(!notebook_set_source(a, text, &nb, 0, S("\xc3"), &edits));
        CHECK_EQ(edits.len, 0);
        CHECK(notebook_set_source(a, text, &nb, 0, str_from_cstr(cases[i].source), &edits));
        CHECK_EQ(edits.len, 1);
        if (edits.len == 1) {
            CHECK_EQ(edits.items[0].start, c->source_start + cases[i].head);
            CHECK_EQ(edits.items[0].end, c->source_start + was.len - cases[i].tail);
            CHECK_STR(edits.items[0].text, str_from_cstr(cases[i].text));
        }
        nb = parsed(a, applied(a, text, &edits));
        CHECK_STR(nb.cells[0].source, str_from_cstr(cases[i].source));
    }
    // A cell that has no source has none to set.
    Str text = S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\"}]}");
    Notebook nb = parsed(a, text);
    NbEdits edits = {0};
    CHECK(!notebook_set_source(a, text, &nb, 0, S("x"), &edits));
    CHECK_EQ(edits.len, 0);
    exact_free();
    arena_free(a);
}

TEST(notebook_apply_on_nothing) {
    Arena *a = arena_new(0);
    NbEdit none = {0, 0, S("")};
    CHECK_STR(notebook_apply(a, exact(S("")), &none, 1), S(""));
    CHECK_STR(notebook_apply(a, (Str){0}, &none, 1), S(""));
    CHECK_STR(notebook_apply(a, (Str){0}, NULL, 0), S(""));
    NbEdit some = {0, 0, S("x")};
    CHECK_STR(notebook_apply(a, (Str){0}, &some, 1), S("x"));
    NbEdit all = {0, 3, S("")};
    CHECK_STR(notebook_apply(a, exact(S("abc")), &all, 1), S(""));
    NbEdit past = {0, 4, S("z")}, at_end = {3, 3, S("z")}, back = {2, 1, S("z")};
    CHECK_STR(notebook_apply(a, exact(S("abc")), &past, 1), S("abc"));
    CHECK_STR(notebook_apply(a, exact(S("abc")), &at_end, 1), S("abcz"));
    CHECK_STR(notebook_apply(a, exact(S("abc")), &back, 1), S("abc"));
    exact_free();
    arena_free(a);
}

// The source "<written>z" of the only cell: `decoded` bytes and then the z. With `half`,
// the written text is two characters, the second after `half` bytes of the source.
static void place(Arena *a, const char *written, u32 decoded, int half) {
    Str text = exact(str_fmt(
        a, "{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\",\"source\":\"%sz\"}]}", written));
    Notebook nb = parsed(a, text);
    if (nb.count != 1) return;
    const NbCell *c = &nb.cells[0];
    u32 len = (u32)strlen(written), first = c->source_start + 1, got = 0;
    CHECK_EQ(c->source.len, decoded + 1);
    CHECK(notebook_source_to_text(text, c, 0, &got));
    CHECK_EQ(got, first);
    CHECK(notebook_source_to_text(text, c, decoded, &got));
    CHECK_EQ(got, first + len);
    CHECK(notebook_source_to_text(text, c, decoded + 1, &got));
    CHECK_EQ(got, first + len + 1);
    CHECK(!notebook_source_to_text(text, c, decoded + 2, &got));
    CHECK(notebook_text_to_source(text, c, first + len, &got));
    CHECK_EQ(got, decoded);
    CHECK(notebook_text_to_source(text, c, first + len + 1, &got));
    CHECK_EQ(got, decoded + 1);
    CHECK(!notebook_text_to_source(text, c, first - 1, &got));
    CHECK(!notebook_text_to_source(text, c, first + len + 2, &got));
    for (u32 i = 1; i < len; i++) {
        bool found = notebook_text_to_source(text, c, first + i, &got);
        CHECK_EQ(found, half >= 0 && i == 6);
        if (found) CHECK_EQ(got, (u32)half);
    }
    for (u32 i = 1; i < decoded; i++) {
        bool found = notebook_source_to_text(text, c, i, &got);
        CHECK_EQ(found, half >= 0 && i == (u32)half);
        if (found) CHECK_EQ(got, first + 6);
    }
    if (c->source.len != decoded + 1) fprintf(stderr, "    %s\n", written);
}

TEST(notebook_places_of_every_escape) {
    Arena *a = arena_new(0);
    static const struct {
        const char *written;
        u32 decoded;
        int half;
    } cases[] = {
        {"a", 1, -1},
        {"\x7f", 1, -1},
        {"\xc2\x80", 2, -1},
        {"\xc3\xa9", 2, -1},
        {"\xdf\xbf", 2, -1},
        {"\xe0\xa0\x80", 3, -1},
        {"\xe2\x82\xac", 3, -1},
        {"\xef\xbf\xbf", 3, -1},
        {"\xf0\x90\x80\x80", 4, -1},
        {"\xf0\x9f\x98\x80", 4, -1},
        {"\\\"", 1, -1},
        {"\\\\", 1, -1},
        {"\\/", 1, -1},
        {"\\b", 1, -1},
        {"\\f", 1, -1},
        {"\\n", 1, -1},
        {"\\r", 1, -1},
        {"\\t", 1, -1},
        {"\\u0000", 1, -1},
        {"\\u0039", 1, -1},
        {"\\u0041", 1, -1},
        {"\\u007f", 1, -1},
        {"\\u007F", 1, -1},
        {"\\u0080", 2, -1},
        {"\\u00e9", 2, -1},
        {"\\u00E9", 2, -1},
        {"\\u07ff", 2, -1},
        {"\\u0800", 3, -1},
        {"\\u0999", 3, -1},
        {"\\uabcd", 3, -1},
        {"\\uABCD", 3, -1},
        {"\\uaAfF", 3, -1},
        {"\\ud7ff", 3, -1},
        {"\\ue000", 3, -1},
        {"\\uffff", 3, -1},
        // Two halves of one character.
        {"\\ud83d\\ude00", 4, -1},
        {"\\ud800\\udc00", 4, -1},
        {"\\ud800\\udfff", 4, -1},
        {"\\udbff\\udc00", 4, -1},
        {"\\udbff\\udfff", 4, -1},
        {"\\uD83D\\uDE00", 4, -1},
        // A half alone, or two that are not a pair: each the character that replaces it.
        {"\\ud800", 3, -1},
        {"\\udbff", 3, -1},
        {"\\udc00", 3, -1},
        {"\\udfff", 3, -1},
        {"\\ud800\\udbff", 6, 3},
        {"\\ud800\\ue000", 6, 3},
        {"\\ud800\\ud7ff", 6, 3},
        {"\\udc00\\udc00", 6, 3},
        {"\\udfff\\udfff", 6, 3},
        {"\\ud7ff\\udc00", 6, 3},
        {"\\ue000\\udc00", 6, 3},
        {"\\ud800\\u0041", 4, 3},
        {"\\u0041\\udc00", 4, 1},
        {"\\u00e9\\u00e9", 4, 2},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++)
        place(a, cases[i].written, cases[i].decoded, cases[i].half);
    // A half and then something that is no escape with a number.
    Str text = exact(S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\",\"source\":[\"\\ud800\\n"
                       "\",\"\\ud800n\",\"\\ud800\"]}]}"));
    Notebook nb = parsed(a, text);
    const NbCell *c = &nb.cells[0];
    u32 got = 0;
    CHECK_EQ(c->source.len, 11);
    CHECK(notebook_source_to_text(text, c, 11, &got));
    CHECK_EQ(got, c->source_end - 2);
    CHECK(notebook_text_to_source(text, c, c->source_start + 8, &got));
    CHECK_EQ(got, 3);
    exact_free();
    arena_free(a);
}

TEST(notebook_places_between_the_lines_of_a_source) {
    Arena *a = arena_new(0);
    // Long enough for a place of the source to be the number of a place of the file.
    Str text = exact(S("{\"nbformat\":4,\"cells\":[{\"cell_type\":\"raw\",\"source\":[ \"0123456789"
                       "0123456789012345678901234567890123456789012345678901234567890123456789\\n\""
                       " , \"\" ,\"b\\n\", \"c\"\n]}]}"));
    Notebook nb = parsed(a, text);
    const NbCell *c = &nb.cells[0];
    u32 start = c->source_start, got = 0;
    CHECK_EQ(c->source.len, 84);
    CHECK_EQ(text.ptr[start + 2], '"');
    // Every place of the source is one of the file: the end of a line is the start of the
    // next, and of the last the place of its closing quote.
    for (u32 i = 0; i <= 84; i++) {
        CHECK(notebook_source_to_text(text, c, i, &got));
        u32 want = i < 80    ? start + 3 + i
                   : i == 80 ? start + 83
                   : i == 81 ? start + 94
                   : i == 82 ? start + 95
                   : i == 83 ? start + 101
                             : start + 102;
        CHECK_EQ(got, want);
    }
    CHECK(!notebook_source_to_text(text, c, 85, &got));
    CHECK_EQ(text.ptr[start + 94], 'b');
    CHECK_EQ(text.ptr[start + 101], 'c');
    // And back: only inside the strings.
    static const struct {
        u32 at;
        int want;
    } back[] = {
        {0, -1},   {1, -1},   {2, -1},   {3, 0},    {4, 1},    {82, 79},  {83, 80},   {84, -1},
        {85, 81},  {86, -1},  {87, -1},  {88, -1},  {89, -1},  {90, 81},  {91, -1},   {92, -1},
        {93, -1},  {94, 81},  {95, 82},  {96, -1},  {97, 83},  {98, -1},  {99, -1},   {100, -1},
        {101, 83}, {102, 84}, {103, -1}, {104, -1}, {105, -1}, {106, -1}, {4000, -1},
    };
    for (usize i = 0; i < ARRAY_LEN(back); i++) {
        bool found = notebook_text_to_source(text, c, start + back[i].at, &got);
        CHECK_EQ(found, back[i].want >= 0);
        if (found) CHECK_EQ(got, (u32)back[i].want);
        if (found != (back[i].want >= 0)) fprintf(stderr, "    at %u\n", back[i].at);
    }
    // A source that is all of a text, and one that is said to end past it.
    Str alone = exact(S("\"ab\""));
    NbCell whole = {.source_start = 0, .source_end = 4};
    CHECK(notebook_source_to_text(alone, &whole, 0, &got));
    CHECK_EQ(got, 1);
    CHECK(notebook_source_to_text(alone, &whole, 2, &got));
    CHECK_EQ(got, 3);
    CHECK(!notebook_source_to_text(alone, &whole, 3, &got));
    CHECK(notebook_text_to_source(alone, &whole, 3, &got));
    CHECK_EQ(got, 2);
    CHECK(!notebook_text_to_source(alone, &whole, 0, &got));
    CHECK(!notebook_text_to_source(alone, &whole, 4, &got));
    NbCell past = {.source_start = 0, .source_end = 5};
    CHECK(!notebook_source_to_text(alone, &past, 0, &got));
    CHECK(!notebook_text_to_source(alone, &past, 1, &got));
    NbCell none = {0};
    CHECK(!notebook_source_to_text(alone, &none, 0, &got));
    CHECK(!notebook_text_to_source(alone, &none, 0, &got));
    exact_free();
    arena_free(a);
}

static Str runs_of(Arena *a, Str text) {
    Str out = ansi_runs(a, exact(text));
    exact_free();
    return out;
}

TEST(notebook_terminal_colors_at_their_edges) {
    Arena *a = arena_new(0);
    // The sixteen colors, and the numbers beside them, which are none.
    for (u32 n = 0; n < 110; n++) {
        int want = n >= 30 && n <= 37   ? (int)n - 30
                   : n >= 90 && n <= 97 ? (int)n - 82
                   : n == 0 || n == 39  ? -1
                                        : 3;
        bool bold = n != 0 && n != 22;
        CHECK_STR(runs_of(a, str_fmt(a, "\x1b[1;33m\x1b[%umX", n)),
                  str_fmt(a, "[%d%s:X]", want, bold ? "b" : ""));
        CHECK_STR(runs_of(a, str_fmt(a, "\x1b[33m\x1b[%umX", n)),
                  str_fmt(a, "[%d%s:X]", want, n == 1 ? "b" : ""));
    }
    CHECK_STR(runs_of(a, S("\x1b[1mX")), S("[-1b:X]"));
    CHECK_STR(runs_of(a, S("\x1b[1;31m\x1b[mX")), S("[-1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[001;0031mX")), S("[1b:X]"));
    CHECK_STR(runs_of(a, S("\x1b[1;31;22;39mX\x1b[31;1;0mY")), S("[-1:X][-1:Y]"));
    // A number left out is 0, wherever it is.
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[;1mX")), S("[-1b:X]"));
    CHECK_STR(runs_of(a, S("\x1b[1m\x1b[31;mX")), S("[-1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[1m\x1b[;31mX")), S("[1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[1;;31mX")), S("[1:X]"));
    // A color by number takes one number more, a color by parts three: what follows counts.
    static const struct {
        const char *codes, *want;
    } cases[] = {
        {"38;5;1", "[-1:X]"},
        {"38;5;9;1", "[-1b:X]"},
        {"38;5;1;31", "[1:X]"},
        {"38;5", "[-1:X]"},
        {"38", "[-1:X]"},
        {"38;2;9;9;1", "[-1:X]"},
        {"38;2;1;1;1", "[-1:X]"},
        {"38;2;9;9;9;1", "[-1b:X]"},
        {"38;2;1;1;1;31", "[1:X]"},
        {"38;7;1", "[-1b:X]"},
        {"38;1;1", "[-1b:X]"},
        {"38;3;1", "[-1b:X]"},
        {"38;4;1", "[-1b:X]"},
        {"38;6;1", "[-1b:X]"},
        {"38;0;1", "[-1b:X]"},
        {"48;5;1", "[-1:X]"},
        {"48;5;9;1", "[-1b:X]"},
        {"48;2;1;1;1", "[-1:X]"},
        {"48;2;9;9;9;1", "[-1b:X]"},
        {"47;5;1", "[-1b:X]"},
        {"49;5;1", "[-1b:X]"},
        {"37;5;1", "[7b:X]"},
        {"39;5;1", "[-1b:X]"},
        {"38;5;38;1", "[-1b:X]"},
        {"38;2;38;5;1;1", "[-1b:X]"},
        {"38;38;5;1", "[-1b:X]"},
        {"31;38;5;0", "[1:X]"},
        {"31;38;2;0;0;0", "[1:X]"},
        {"31;38;5;0;1", "[1b:X]"},
        {"38:5:1", "[-1:X]"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        CHECK_STR(runs_of(a, str_fmt(a, "\x1b[%smX", cases[i].codes)),
                  str_from_cstr(cases[i].want));
        if (!str_eq(runs_of(a, str_fmt(a, "\x1b[%smX", cases[i].codes)),
                    str_from_cstr(cases[i].want)))
            fprintf(stderr, "    %s\n", cases[i].codes);
    }
    // Where a sequence ends: at the first byte that is not of its numbers.
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[\x1fmX")), S("[1:mX]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[@mX")), S("[1:mX]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[AmX")), S("[1:mX]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[ mX")), S("[-1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[?mX")), S("[-1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[1 mX")), S("[-1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[1KX")), S("[1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[1\x7fmX")), S("[1:mX]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[1\xc3\xa9X")), S("[1:\xa9X]"));
    // One that is not of this kind is the escape and one byte; one cut short shows nothing.
    CHECK_STR(runs_of(a, S("\x1b"
                           "cX")),
              S("[-1:X]"));
    CHECK_STR(runs_of(a, S("a\x1b\x1b[31mX")), S("[-1:a][-1:[31mX]"));
    CHECK_STR(runs_of(a, S("\x1b")), S(""));
    CHECK_STR(runs_of(a, S("a\x1b")), S("[-1:a]"));
    CHECK_STR(runs_of(a, S("a\x1b[")), S("[-1:a]"));
    CHECK_STR(runs_of(a, S("a\x1b[3")), S("[-1:a]"));
    CHECK_STR(runs_of(a, S("a\x1b[31;")), S("[-1:a]"));
    CHECK_STR(runs_of(a, S("\x1b[31ma\x1b[1")), S("[1:a]"));
    CHECK_STR(runs_of(a, S("a\x1b[mb\x1b[m")), S("[-1:a][-1:b]"));
    CHECK_STR(runs_of(a, S("\x1b[31m")), S(""));
    // A number too long to be one is none.
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[4294967327mX")), S("[1:X]"));
    CHECK_STR(runs_of(a, S("\x1b[31m\x1b[100000000000000000000000000001mX")), S("[1:X]"));
    // The run starts where the caller says, and the color is carried in the state.
    Str text = exact(S("ab\x1b[32mcd"));
    usize at = 1;
    NbAnsi state = {.color = 5, .bold = true};
    Str run;
    int color;
    bool bold;
    CHECK(nb_ansi_next(text, &at, &state, &run, &color, &bold));
    CHECK_STR(run, S("b"));
    CHECK_EQ(color, 4);
    CHECK(bold);
    CHECK_EQ(at, 2);
    CHECK(nb_ansi_next(text, &at, &state, &run, &color, &bold));
    CHECK_STR(run, S("cd"));
    CHECK_EQ(color, 2);
    CHECK(bold);
    CHECK_EQ(at, text.len);
    CHECK(!nb_ansi_next(text, &at, &state, &run, &color, &bold));
    CHECK_EQ(at, text.len);
    exact_free();
    arena_free(a);
}

// One peer's change to a notebook, made as the edits of its own buffer.
static void peer_edits(Buffer *buf, const NbEdits *edits) {
    for (usize i = 0; i < edits->len; i++)
        buf_edit(buf, edits->items[i].start, edits->items[i].end, edits->items[i].text);
}

static void peer_receives(Buffer *to, const Buffer *from, usize first, usize end) {
    for (usize i = first; i < end; i++) CHECK_EQ(buf_apply(to, buf_op(from, i)), APPLY_OK);
}

// Two people change a notebook at the same moment, each in a buffer of their own: one types
// in a cell while the other types in another, adds an output and a cell. Both end with the
// same file, it is still a notebook, and nobody's change is lost.
TEST(notebook_two_peers_edit_at_once) {
    Arena *a = arena_new(0);
    Str text = sample(a);
    Notebook nb = parsed(a, text);
    Buffer *one = buf_new(1, text);
    Buffer *two = buf_new(2, text);

    NbEdits first = {0}, second = {0};
    CHECK(notebook_set_source(a, text, &nb, 1, S("print(\"hello, peer\")\n1 + 2"), &first));
    peer_edits(one, &first);

    // The edits of one change go from the end of the text backwards, and so do these three
    // changes: the place of one is not moved by the one made before it.
    CHECK(notebook_insert_cell(a, text, &nb, nb.count, NB_MARKDOWN, 7, &second));
    CHECK(notebook_append_stream(a, text, &nb, 4, false, S("from two\n"), &second));
    CHECK(notebook_set_source(a, text, &nb, 2, S("1 / 1"), &second));
    peer_edits(two, &second);

    usize ones = buf_op_count(one), twos = buf_op_count(two);
    peer_receives(two, one, 0, ones);
    peer_receives(one, two, 0, twos);
    buf_check(one);
    buf_check(two);

    Str got = rope_to_str(buf_text(one), a);
    CHECK_STR(got, rope_to_str(buf_text(two), a));
    Notebook both;
    Str error = S("");
    CHECK(notebook_parse(a, got, &both, &error));
    CHECK_EQ(both.count, nb.count + 1);
    if (both.count == nb.count + 1) {
        CHECK_STR(both.cells[1].source, S("print(\"hello, peer\")\n1 + 2"));
        CHECK_STR(both.cells[2].source, S("1 / 1"));
        CHECK_EQ(both.cells[4].output_count, nb.cells[4].output_count + 1);
        CHECK_EQ(both.cells[5].kind, NB_MARKDOWN);
        // What neither touched is as it was.
        CHECK_STR(both.cells[0].source, nb.cells[0].source);
        CHECK_EQ(both.cells[1].output_count, nb.cells[1].output_count);
    }

    // Two lines of one cell, one each.
    Str base = got;
    Notebook nb2 = parsed(a, base);
    NbEdits top = {0}, bottom = {0};
    CHECK(notebook_set_source(a, base, &nb2, 1, S("print(\"hello, you\")\n1 + 2"), &top));
    CHECK(notebook_set_source(a, base, &nb2, 1, S("print(\"hello, peer\")\n1 + 3"), &bottom));
    peer_edits(one, &top);
    peer_edits(two, &bottom);
    usize ones2 = buf_op_count(one), twos2 = buf_op_count(two);
    peer_receives(two, one, ones + twos, ones2);
    peer_receives(one, two, ones + twos, twos2);
    got = rope_to_str(buf_text(one), a);
    CHECK_STR(got, rope_to_str(buf_text(two), a));
    CHECK(notebook_parse(a, got, &both, &error));
    if (both.count > 1) CHECK_STR(both.cells[1].source, S("print(\"hello, you\")\n1 + 3"));

    array_free(&first);
    array_free(&second);
    array_free(&top);
    array_free(&bottom);
    buf_free(one);
    buf_free(two);
    arena_free(a);
}

// Each adds a cell at the end at the same moment: both cells are there afterwards.
TEST(notebook_two_peers_add_a_cell_at_one_place) {
    Arena *a = arena_new(0);
    Str text = sample(a);
    Notebook nb = parsed(a, text);
    Buffer *one = buf_new(1, text);
    Buffer *two = buf_new(2, text);
    NbEdits x = {0}, y = {0};
    CHECK(notebook_insert_cell(a, text, &nb, nb.count, NB_CODE, 1, &x));
    CHECK(notebook_insert_cell(a, text, &nb, nb.count, NB_MARKDOWN, 2, &y));
    peer_edits(one, &x);
    peer_edits(two, &y);
    usize ones = buf_op_count(one), twos = buf_op_count(two);
    peer_receives(two, one, 0, ones);
    peer_receives(one, two, 0, twos);
    Str got = rope_to_str(buf_text(one), a);
    CHECK_STR(got, rope_to_str(buf_text(two), a));
    Notebook both;
    Str error = S("");
    CHECK(notebook_parse(a, got, &both, &error));
    CHECK_EQ(both.count, nb.count + 2);
    array_free(&x);
    array_free(&y);
    buf_free(one);
    buf_free(two);
    arena_free(a);
}
