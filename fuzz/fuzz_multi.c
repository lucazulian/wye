// A multibuffer over two sources, edited from both sides: after a sync it
// shows exactly the text of its excerpts, and undo reverts what it did.
#include "base/arena.h"
#include "editor/editor.h"
#include "text/multibuffer.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Buffer *src[2] = {buf_new(1, S("one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\nnine\n")),
                      buf_new(1, S("日本\nalpha 🙂\nbeta\n\ngamma\ndelta"))};
    MultiBuffer *m = multi_new();
    multi_add(m, src[0], NULL, 1, 2, GAP_FILE, EXCERPT_TEXT);
    multi_add(m, src[0], NULL, 4, 4, GAP_PART, EXCERPT_TEXT);
    multi_add_deleted(m, src[0], NULL, 5, S("gone\nlines"), GAP_JOINED);
    multi_add(m, src[0], NULL, 5, 7, GAP_JOINED, EXCERPT_ADDED);
    multi_add_space(m, src[0], NULL, 3, GAP_JOINED);
    multi_add(m, src[1], NULL, 0, 1, GAP_FILE, EXCERPT_TEXT);
    multi_add(m, src[1], NULL, 4, 9, GAP_PART, EXCERPT_TEXT);
    Editor *ed = editor_new(multi_buffer(m));
    static const char *words[] = {"x", "", "\n", "日", "two words", "a\nb\n", "🙂"};
    for (usize i = 0; i + 3 < size && i < 400; i += 4) {
        Str text = str_from_cstr(words[data[i + 3] % ARRAY_LEN(words)]);
        Buffer *b = src[data[i] >> 7];
        u32 len = buf_len(multi_buffer(m)), at = len ? data[i + 1] % (len + 1) : 0;
        switch (data[i] % 12) {
        case 0:
        case 1: {
            u32 n = buf_len(b), s = data[i + 1] % (n + 1);
            buf_edit(b, s, MIN(n, s + data[i + 2] % 12), text);
            break;
        }
        case 2:
            multi_undo(m, data[i + 1] & 1);
            break;
        case 3:
            buf_undo(b);
            break;
        case 4:
            multi_expand(m, at, data[i + 2] % 4);
            break;
        case 5:
            editor_add_selection(ed, at, at);
            break;
        case 6:
            editor_newline(ed);
            break;
        case 7:
            editor_delete(ed, data[i + 2] & 1 ? MOVE_LEFT : MOVE_WORD_RIGHT);
            break;
        case 8:
            editor_indent_lines(ed, data[i + 2] & 1);
            break;
        default:
            editor_select(ed, at, MIN(len, at + data[i + 2] % 9));
            editor_insert(ed, text);
            break;
        }
        if (data[i + 2] % 3 == 0) {
            multi_sync(m, NULL);
            multi_check(m);
        }
    }
    multi_sync(m, NULL);
    multi_check(m);
    dmap_check(editor_display(ed));
    buf_check(multi_buffer(m));
    editor_free(ed);
    multi_free(m);
    buf_free(src[0]);
    buf_free(src[1]);
    return 0;
}
