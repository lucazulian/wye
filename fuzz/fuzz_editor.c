// Random editor commands: selections must stay ordered, disjoint and on
// character boundaries, the display map must stay in step with the text, and
// undoing everything must give back the original document.
#include "editor/editor.h"

static const char *k_text[] = {"a",
                               " ",
                               "\n",
                               "(",
                               ")",
                               "{",
                               "}",
                               "\"",
                               "\t",
                               "\xC3\xA9",
                               "\xE6\x97\xA5",
                               "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9",
                               "e\xCC\x81",
                               "word",
                               "foo",
                               "x = [1, 2]"};
static const char *k_base =
    "fn main() {\n    let x = foo(1, 2);\n\tif x {\n        bar(\"s\");\n    }\n}\n\n"
    "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC foo foo foo\n";

static void check(Editor *ed) {
    const Rope *rope = buf_text(editor_buffer(ed));
    u32 len = rope_len(rope);
    u32 prev_end = 0;
    for (u32 i = 0; i < editor_sel_count(ed); i++) {
        SelRange r = editor_sel(ed, i);
        ASSERT(r.start <= r.end && r.end <= len);
        ASSERT(rope_clip(rope, r.start, false) == r.start);
        ASSERT(rope_clip(rope, r.end, false) == r.end);
        if (i > 0) ASSERT(r.start >= prev_end);
        prev_end = r.end;
    }
    ASSERT(editor_sel_count(ed) >= 1);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Buffer *buf = buf_new(1, str_from_cstr(k_base));
    Editor *ed = editor_new(buf);
    Arena *arena = arena_new(0);
    u64 now = 0;
    for (usize i = 0; i + 1 < size; i += 2) {
        u32 op = data[i] % 41, arg = data[i + 1];
        u32 len = buf_len(buf);
        now += (arg & 1) ? 100 : 3000;
        editor_set_time(ed, now);
        switch (op) {
        case 0:
        case 1:
        case 2:
        case 3:
            editor_type(ed, str_from_cstr(k_text[arg % ARRAY_LEN(k_text)]));
            break;
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 9:
            editor_move(ed, (Motion)(arg % 12), (arg & 16) != 0);
            break;
        case 10:
            editor_delete(ed, MOVE_LEFT);
            break;
        case 11:
            editor_delete(ed, (Motion)(arg % 12));
            break;
        case 12:
            editor_newline(ed);
            break;
        case 13:
            editor_tab(ed);
            break;
        case 14:
            editor_indent_lines(ed, arg & 1);
            break;
        case 15:
            editor_undo(ed);
            break;
        case 16:
            editor_redo(ed);
            break;
        case 17:
            editor_set_cursor(ed, arg * (len + 1) / 256);
            break;
        case 18:
            editor_add_selection(ed, arg * (len + 1) / 256, (arg ^ 0x5A) * (len + 1) / 256);
            break;
        case 19:
            editor_add_cursor_vertical(ed, (arg & 1) ? 1 : -1);
            break;
        case 20:
            editor_select_next_occurrence(ed);
            break;
        case 21:
            editor_select_word_at(ed, arg * (len + 1) / 256, arg & 1);
            break;
        case 22:
            editor_select_line_at(ed, arg * (len + 1) / 256, arg & 1);
            break;
        case 23:
            editor_paste(ed, editor_copy(ed, arena, arg & 1));
            break;
        case 24:
            editor_toggle_fold(ed);
            break;
        case 25:
            dmap_set_wrap_width(editor_display(ed), (arg & 1) ? 8 + arg % 40 : 0);
            break;
        case 26: {
            static const char *queries[] = {"foo", "x", "\\w+", "(", "o+", ""};
            editor_find_set(ed, str_from_cstr(queries[arg % 6]), arg >> 4, NULL);
            break;
        }
        case 27:
            editor_find_next(ed, arg & 1);
            break;
        case 28:
            editor_replace(ed, str_from_cstr(k_text[arg % ARRAY_LEN(k_text)]), arg & 1);
            break;
        case 29:
            editor_collapse(ed);
            break;
        case 30:
            editor_jump_to_bracket(ed);
            break;
        case 31:
            editor_extend_to(ed, arg * (len + 1) / 256);
            break;
        case 32:
            editor_select_all(ed);
            break;
        case 33:
            editor_select_all_occurrences(ed);
            break;
        case 34:
            editor_find_select_all(ed);
            break;
        case 35:
            editor_select_columns(ed, (DisplayPoint){arg % 7, arg % 13},
                                  (DisplayPoint){(arg >> 3) % 9, (arg >> 2) % 17});
            break;
        case 36:
            editor_extend_columns(ed, (Motion)(arg % 4)); // left, right, up, down
            break;
        case 37:
            editor_change_case(ed, (TextCase)(arg % 6));
            break;
        case 38:
            editor_order_lines(ed, (LineOrder)(arg % 4));
            break;
        case 39:
            if (arg & 1)
                editor_trim_trailing_whitespace(ed, arg & 2, arg & 4);
            else
                editor_ensure_final_newline(ed);
            break;
        default:
            editor_insert(ed, str_from_cstr(k_text[arg % ARRAY_LEN(k_text)]));
            break;
        }
        check(ed);
        if ((i & 30) == 0) dmap_check(editor_display(ed));
    }
    dmap_check(editor_display(ed));
    buf_check(buf);
    while (buf_can_undo(buf)) editor_undo(ed);
    ArenaMark scratch = scratch_begin(arena);
    ASSERT(str_eq(rope_to_str(buf_text(buf), scratch.arena), str_from_cstr(k_base)));
    scratch_end(scratch);
    check(ed);
    dmap_check(editor_display(ed));
    arena_free(arena);
    editor_free(ed);
    buf_free(buf);
    return 0;
}
