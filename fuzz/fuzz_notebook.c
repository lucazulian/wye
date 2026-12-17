// Notebooks on arbitrary bytes: as the text of a file, and as the pieces of a notebook built
// around them, which is then changed by a run of edits. A text that parses has its parts
// where the reader says they are, every edit leaves a notebook that parses and says what the
// edit meant, and the places of a source map to the file and back.
#include "base/arena.h"
#include "base/json.h"
#include "base/utf8.h"
#include "text/notebook.h"

#include <string.h>

static void check(Str text, const Notebook *nb) {
    ASSERT(nb->count <= NB_MAX_CELLS);
    if (!nb->count && !nb->cells_end) return;
    ASSERT(nb->cells_start < nb->cells_end && nb->cells_end <= text.len);
    ASSERT(text.ptr[nb->cells_start] == '[' && text.ptr[nb->cells_end - 1] == ']');
    u32 last = nb->cells_start;
    for (u32 i = 0; i < nb->count; i++) {
        const NbCell *c = &nb->cells[i];
        ASSERT(c->start > last && c->start < c->end && c->end < nb->cells_end);
        ASSERT(text.ptr[c->start] == '{' && text.ptr[c->end - 1] == '}');
        ASSERT(c->type_start > c->start && c->type_end <= c->end);
        ASSERT(utf8_valid(c->source));
        ASSERT(notebook_cell_at(nb, c->start) == i && notebook_cell_at(nb, c->end - 1) == i);
        last = c->end;
        if (c->source_end) {
            ASSERT(c->source_start > c->start && c->source_end <= c->end);
            // Every character of the source has a place in the file, which is that
            // character's; the end has one unless the source is an empty list.
            u32 at = 0, back = 0;
            for (u32 o = 0; o <= c->source.len && o < 300; o++) {
                bool boundary = o == c->source.len || utf8_is_boundary((u8)c->source.ptr[o]);
                bool found = notebook_source_to_text(text, c, o, &at);
                if (!boundary) ASSERT(!found);
                if (boundary && c->source.len) ASSERT(found);
                if (!found) continue;
                ASSERT(at > c->source_start && at < c->source_end);
                ASSERT(notebook_text_to_source(text, c, at, &back) && back == o);
            }
            ASSERT(!notebook_source_to_text(text, c, (u32)c->source.len + 1, &at));
        }
        if (c->kind != NB_CODE) ASSERT(!c->output_count && !c->outputs_end && !c->count_end);
        ASSERT(c->output_count <= NB_MAX_OUTPUTS);
        for (u32 k = 0; k < c->output_count; k++) {
            const NbOutput *o = &c->outputs[k];
            ASSERT(o->start > c->outputs_start && o->end < c->outputs_end && o->start < o->end);
            usize pos = 0;
            NbAnsi state = {0};
            Str run;
            int color;
            bool bold;
            usize shown = 0;
            while (nb_ansi_next(o->text, &pos, &state, &run, &color, &bold)) {
                ASSERT(run.len && color >= -1 && color < 16);
                ASSERT(!memchr(run.ptr, 0x1b, run.len));
                shown += run.len;
            }
            ASSERT(shown <= o->text.len);
        }
    }
}

// A notebook around the bytes: each run of up to 16 of them is a cell's source.
static Str build(Arena *a, const u8 *data, usize size) {
    ByteBuf b = {0};
    u8 style = size ? data[0] : 0;
    JsonWriter w = style & 1 ? json_writer_pretty(&b, 1 + (style >> 6)) : json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "cells");
    json_begin_array(&w);
    for (usize at = 1; at < size; at += 17) {
        u8 how = data[at];
        Str piece = utf8_sanitize(a, (Str){(const char *)data + at + 1, MIN(size - at - 1, 16)});
        json_begin_object(&w);
        json_key(&w, "cell_type");
        json_write_str(&w, how % 3 == 0 ? S("code") : how % 3 == 1 ? S("markdown") : S("raw"));
        if (how % 3 == 0) {
            json_key(&w, "execution_count");
            if (how & 8)
                json_write_int(&w, how);
            else
                json_write_null(&w);
            json_key(&w, "outputs");
            json_begin_array(&w);
            if (how & 16) {
                json_begin_object(&w);
                json_key(&w, "output_type");
                json_write_str(&w, S("stream"));
                json_key(&w, "text");
                json_write_str(&w, piece);
                json_end_object(&w);
            }
            json_end_array(&w);
        }
        json_key(&w, "keep");
        json_write_int(&w, (i64)at);
        if (!(how & 32)) {
            json_key(&w, "source");
            if (how & 64) {
                json_write_str(&w, piece);
            } else {
                // Lines, as the format has them.
                json_begin_array(&w);
                for (usize k = 0; k < piece.len;) {
                    usize nl = str_find_char(str_sub(piece, k, piece.len), '\n');
                    usize end = nl == STR_NPOS ? piece.len : k + nl + 1;
                    json_write_str(&w, str_sub(piece, k, end));
                    k = end;
                }
                json_end_array(&w);
            }
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "nbformat");
    json_write_int(&w, 4);
    json_key(&w, "nbformat_minor");
    json_write_int(&w, style >> 1 & 7);
    json_end_object(&w);
    Str out = str_dup(a, (Str){(char *)b.items, b.len});
    array_free(&b);
    return out;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str text = {(const char *)data, size};
    Notebook nb;
    Str error;
    if (notebook_parse(a, text, &nb, &error)) {
        ASSERT(error.len == 0);
        check(text, &nb);
    } else {
        ASSERT(error.len > 0 && nb.count == 0);
        text = build(a, data, size);
        bool built = notebook_parse(a, text, &nb, &error);
        ASSERT(built);
        check(text, &nb);
    }

    // A run of changes, each said by two bytes: which, and to which cell.
    for (usize i = 0; i + 1 < size && i < 24; i += 2) {
        u8 op = data[i] % 9;
        u32 cell = nb.count ? data[i + 1] % (nb.count + 1) : data[i + 1] % 2;
        Str piece = utf8_sanitize(a, (Str){(const char *)data + i, MIN(size - i, 12)});
        NbCellKind kind = (NbCellKind)(data[i + 1] / 16 % 3);
        NbEdits edits = {0};
        Notebook was = nb;
        bool made = false;
        switch (op) {
        case 0:
            made = notebook_set_source(a, text, &nb, cell, piece, &edits);
            break;
        case 1:
            made = notebook_insert_cell(a, text, &nb, cell, kind, size * 2654435761u + i, &edits);
            break;
        case 2:
            made = notebook_delete_cell(a, text, &nb, cell, &edits);
            break;
        case 3:
            made = notebook_swap_cells(a, text, &nb, cell, &edits);
            break;
        case 4:
            made = notebook_set_kind(a, text, &nb, cell, kind, &edits);
            break;
        case 5:
            made =
                notebook_clear_outputs(a, text, &nb, data[i + 1] & 1 ? cell : UINT32_MAX, &edits);
            break;
        case 6:
            made = notebook_set_count(a, text, &nb, cell, (i64)data[i + 1] - 3, &edits);
            break;
        case 7:
            made = notebook_append_output(a, text, &nb, cell,
                                          S("{\"output_type\":\"stream\",\"text\":\"o\"}"), &edits);
            break;
        default:
            // Not JSON: never goes into the file.
            made = notebook_append_output(a, text, &nb, cell, piece, &edits) && piece.len == 0;
            ASSERT(!edits.len || piece.ptr[0] == '{');
            break;
        }
        ASSERT(made || !edits.len || op == 8);
        for (usize k = 0; k < edits.len; k++) {
            ASSERT(edits.items[k].start <= edits.items[k].end && edits.items[k].end <= text.len);
            if (k) ASSERT(edits.items[k].end <= edits.items[k - 1].start);
        }
        Str next = notebook_apply(a, text, edits.items, edits.len);
        bool any = edits.len > 0;
        array_free(&edits);
        bool again = notebook_parse(a, next, &nb, &error);
        ASSERT(again);
        check(next, &nb);
        if (any && op == 0) ASSERT(str_eq(nb.cells[cell].source, piece));
        if (any && op == 1) {
            ASSERT(nb.count == was.count + 1 && nb.cells[cell].kind == kind);
            ASSERT(!nb.cells[cell].source.len && nb.cells[cell].source_end);
            for (u32 k = 0; k < nb.count; k++)
                ASSERT(k == cell || nb.minor < 5 || !str_eq(nb.cells[k].id, nb.cells[cell].id));
        }
        if (any && op == 2) ASSERT(nb.count == was.count - 1);
        if (any && op == 3) {
            ASSERT(nb.count == was.count);
            ASSERT(str_eq(nb.cells[cell].source, was.cells[cell + 1].source));
            ASSERT(str_eq(nb.cells[cell + 1].source, was.cells[cell].source));
        }
        if (any && op == 4) {
            ASSERT(nb.cells[cell].kind == kind);
            ASSERT(str_eq(nb.cells[cell].source, was.cells[cell].source));
            if (kind == NB_CODE) ASSERT(nb.cells[cell].outputs_end && nb.cells[cell].count_end);
        }
        if (any && op == 5)
            for (u32 k = 0; k < nb.count; k++)
                if (k == cell || !(data[i + 1] & 1))
                    ASSERT(!nb.cells[k].output_count && nb.cells[k].execution_count == -1);
        if (any && op == 6) ASSERT(nb.cells[cell].execution_count == MAX((i64)data[i + 1] - 3, -1));
        if (any && op >= 7) ASSERT(nb.cells[cell].output_count == was.cells[cell].output_count + 1);
        // No change but a removal loses a cell, and none but the first two changes a source.
        if (op != 2) ASSERT(nb.count >= was.count);
        if (op > 3 && nb.count == was.count)
            for (u32 k = 0; k < nb.count; k++)
                ASSERT(str_eq(nb.cells[k].source, was.cells[k].source));
        text = next;
    }
    arena_free(a);
    return 0;
}
