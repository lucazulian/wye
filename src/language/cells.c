#include "language/cells.h"

#include <stdlib.h>
#include <string.h>

static bool blank(Str s) {
    return str_trim(s).len == 0;
}

static Str slice(const Rope *rope, Arena *arena, u32 start, u32 end) {
    char *out = arena_push(arena, end - start, 1); // mutate: ignore (more room, the same bytes)
    u32 n = rope_read(rope, start, end, out);
    return (Str){out, n};
}

bool cell_marker_parse(Str line, Str *title, bool *markdown) {
    *title = S("");
    *markdown = false;
    if (!line.len || line.ptr[0] != '#') return false;
    Str rest = str_sub(line, 1, line.len);
    if (rest.len && rest.ptr[0] == ' ') rest = str_sub(rest, 1, rest.len);
    if (!str_starts_with(rest, S("%%"))) return false;
    rest = str_trim(str_sub(rest, 2, rest.len));
    static const char *const prose[] = {"[markdown]", "[md]"};
    for (usize i = 0; i < ARRAY_LEN(prose); i++) {
        Str tag = str_from_cstr(prose[i]);
        if (!str_starts_with(rest, tag)) continue;
        *markdown = true;
        rest = str_trim(str_sub(rest, tag.len, rest.len));
        break;
    }
    *title = str_sub(rest, 0, 120);
    return true;
}

static int u32_cmp(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y; // mutate: ignore (equal offsets sort the same in either order)
}

// The line that starts at offset, with its line break: cell_marker_parse trims it.
static Str line_at(const Rope *rope, u32 offset, Arena *arena, u32 *next) {
    // The line after the last one starts at the end of the text.
    *next = rope_line_start(rope, rope_offset_to_point(rope, offset).row + 1);
    // A marker says little: what is far along a very long line is not its title.
    return slice(rope, arena, offset, MIN(*next, offset + 512));
}

void cells_build(const Rope *rope, const u32 *markers, usize count, Arena *arena, CodeCells *out) {
    if (!count) return;
    u32 *sorted = malloc(count * sizeof *sorted);
    ASSERT(sorted);
    memcpy(sorted, markers, count * sizeof *sorted);
    qsort(sorted, count, sizeof *sorted, u32_cmp);
    usize first = out->len;
    for (usize i = 0; i < count; i++) {
        u32 at = sorted[i];
        if (i && at == sorted[i - 1]) continue;
        // An offset past the end is on the last row, which starts before it.
        u32 row = rope_offset_to_point(rope, at).row;
        if (rope_line_start(rope, row) != at) continue;
        CodeCell cell = {.offset = at, .row = row, .end = rope_len(rope), .marked = true};
        Str title;
        if (!cell_marker_parse(line_at(rope, at, arena, &cell.body), &title, &cell.markdown))
            continue;
        cell.title = str_dup(arena, title);
        if (out->len > first) {
            array_last(out).end = at;
        } else if (!blank(slice(rope, arena, 0, at))) {
            // What is above the first marker runs too, unless there is nothing there.
            CodeCell before = {.end = at, .title = S("")};
            array_push(out, before);
        }
        array_push(out, cell);
    }
    free(sorted); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

u32 cells_find(const CodeCell *cells, usize count, u32 offset) {
    if (!count) return UINT32_MAX;
    u32 found = 0;
    while (found + 1 < count && cells[found + 1].offset <= offset) found++;
    return found;
}

Str cell_code(const Rope *rope, const CodeCell *cell, Arena *arena) {
    if (cell->markdown) return S("");
    if (cell->end <= cell->body) return S(""); // mutate: ignore (no bytes are blank just below)
    Str text = slice(rope, arena, cell->body, cell->end);
    // Whole blank lines go from both ends; the indentation of the first line stays.
    while (text.len) {
        usize nl = str_find_char(text, '\n');
        if (nl == STR_NPOS || !blank(str_sub(text, 0, nl))) break;
        text = str_sub(text, nl + 1, text.len);
    }
    while (text.len && blank(str_sub(text, text.len - 1, text.len))) text.len--;
    if (!text.len) return S("");
    // A cell indented as a whole (inside an `if`) is run as if it were not. The text ends with
    // what is not a space, so the last line has no line break and is where both loops end.
    usize common = SIZE_MAX;
    for (usize at = 0;;) {
        usize nl = str_find_char(str_sub(text, at, text.len), '\n');
        Str line = str_sub(text, at, nl == STR_NPOS ? text.len : at + nl);
        if (!blank(line)) {
            // A line that is not blank has something to stop at.
            usize indent = 0;
            while (line.ptr[indent] == ' ' || line.ptr[indent] == '\t') indent++;
            common = MIN(common, indent);
        }
        if (nl == STR_NPOS) break;
        at += nl + 1;
    }
    if (!common) return text;
    char *out = arena_push(arena, text.len, 1);
    usize n = 0;
    for (usize at = 0;;) {
        usize nl = str_find_char(str_sub(text, at, text.len), '\n');
        Str line = str_sub(text, at, nl == STR_NPOS ? text.len : at + nl);
        Str kept = blank(line) ? S("") : str_sub(line, common, line.len);
        if (kept.len) memcpy(out + n, kept.ptr, kept.len);
        n += kept.len;
        if (nl == STR_NPOS) break;
        out[n++] = '\n';
        at += nl + 1;
    }
    return (Str){out, n};
}

static bool starts_word(Str line, const char *word) {
    Str w = str_from_cstr(word);
    if (!str_starts_with(line, w)) return false;
    if (line.len == w.len) return true;
    u8 c = (u8)line.ptr[w.len];
    return !(c == '_' || c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
             (c >= 'A' && c <= 'Z'));
}

// A line at the left margin that goes on with the block above it rather than ending it.
static bool continues_block(Str line) {
    static const char *const words[] = {"else", "elif", "except", "finally"};
    for (usize i = 0; i < ARRAY_LEN(words); i++)
        if (starts_word(line, words[i])) return true;
    return line.len && memchr(")]}", line.ptr[0], 3);
}

// A line at the left margin after which the interpreter waits for more, even when the whole
// statement is on it (`for x in y: print(x)`).
static bool opens_block(Str line) {
    static const char *const words[] = {"if",   "for",    "while",  "def",   "class",
                                        "with", "try",    "async",  "match", "else",
                                        "elif", "except", "finally"};
    for (usize i = 0; i < ARRAY_LEN(words); i++)
        if (starts_word(line, words[i])) return true;
    return false;
}

static usize put(char *out, usize n, Str s) {
    memcpy(out + n, s.ptr, s.len);
    return n + s.len;
}

Str cell_paste(Arena *arena, Str code, bool bracketed) {
    // Every byte goes at most once. A paste gains its brackets and one Enter; typed, each line
    // gains its Enter and at most one that ends a block, and a line with its line break is
    // two bytes or more.
    Str start = S("\x1b[200~"), stop = S("\x1b[201~");
    char *out = arena_push(arena, code.len + code.len + start.len + stop.len, 1);
    usize n = 0;
    if (bracketed) {
        n = put(out, n, start);
        bool lines = false;
        for (usize i = 0; i < code.len; i++) {
            u8 c = (u8)code.ptr[i];
            if (c == '\n') {
                out[n++] = '\r';
                lines = true;
            } else if (c == '\t' || (c >= 0x20 && c != 0x7f)) {
                // An escape in the text could end the paste early and type commands.
                out[n++] = (char)c;
            }
        }
        // A block is only taken as finished after an empty line.
        if (lines) out[n++] = '\r';
        n = put(out, n, stop);
        return (Str){out, n};
    }
    bool in_block = false;
    for (usize at = 0; at < code.len;) {
        usize nl = str_find_char(str_sub(code, at, code.len), '\n');
        Str line = str_sub(code, at, nl == STR_NPOS ? code.len : at + nl);
        at = nl == STR_NPOS ? code.len : at + nl + 1;
        // Nothing of a line that is blank, or holds only what is not sent, is typed.
        bool visible = false;
        for (usize i = 0; i < line.len; i++)
            visible |= (u8)line.ptr[i] > 0x20 && line.ptr[i] != 0x7f;
        if (!visible) continue;
        bool indented = line.ptr[0] == ' ' || line.ptr[0] == '\t';
        // The interpreter ends a block at an empty line, and only there.
        if (in_block && !indented && !continues_block(line)) out[n++] = '\r';
        bool leading = true;
        for (usize i = 0; i < line.len; i++) {
            u8 c = (u8)line.ptr[i];
            if (c != ' ' && c != '\t') leading = false;
            // A tab inside a line asks the interpreter to complete the word.
            if (c == '\t' && !leading) c = ' ';
            if (c == '\t' || (c >= 0x20 && c != 0x7f)) out[n++] = (char)c;
        }
        out[n++] = '\r';
        in_block = indented || opens_block(line);
    }
    if (in_block) out[n++] = '\r';
    return (Str){out, n};
}
