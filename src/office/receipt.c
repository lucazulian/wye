#include "office/receipt.h"
#include "office/office.h"

#include "base/array.h"
#include "base/utf8.h"

#include <string.h>

#define PROTOCOL_DIGITS 17
#define TEXT_COLUMN 160 // where the printed text starts, in characters
#define PIECE 80        // a mark and one line of the text
#define END_MARK 'F'

// The byte after count characters from at, or the end.
static usize skip_chars(Str s, usize at, usize count) {
    u32 cp;
    // At the end nothing is decoded, and the text is valid UTF-8, so no character runs past it.
    while (count-- && at < s.len) // mutate: ignore (<= decodes nothing more)
        at += utf8_decode((const u8 *)s.ptr + at, s.len - at, &cp, NULL); // mutate: ignore (+)
    return at;
}

static bool is_record(Str line) {
    if (line.len <= PROTOCOL_DIGITS) return false;
    for (usize i = 0; i < PROTOCOL_DIGITS; i++)
        if (line.ptr[i] < '0' || line.ptr[i] > '9') return false;
    return line.ptr[PROTOCOL_DIGITS] >= 'A' && line.ptr[PROTOCOL_DIGITS] <= 'Z';
}

static Str trim_end(Str s) {
    while (s.len && s.ptr[s.len - 1] == ' ') s.len--;
    return s;
}

typedef Array(Str) Lines;

// The lines a record prints, without the blank ones it starts and ends with.
static void record_lines(Str record, Lines *lines) {
    array_clear(lines);
    for (usize at = skip_chars(record, 0, TEXT_COLUMN); at < record.len;) {
        usize end = skip_chars(record, at, PIECE);
        if (record.ptr[at] == END_MARK) break;
        Str line = trim_end(str_sub(record, skip_chars(record, at, 1), end));
        if (line.len || lines->len) array_push(lines, line);
        at = end;
    }
    while (lines->len && !lines->items[lines->len - 1].len) lines->len--;
}

bool receipt_read(Arena *arena, Str text, Receipt *out, Str *error) {
    *out = (Receipt){.markdown = S("")};
    if (!utf8_valid(text)) text = utf8_sanitize(arena, text);
    Array(u8) md = {0}, body = {0};
    Array(u32) file_rows = {0}, markdown_rows = {0};
    Lines lines = {0};
    bool any_record = false;
    u32 md_row = 0;
    bool ok = true;
    usize at = 0;
    for (u32 row = 0; at < text.len; row++) { // mutate: ignore (<= reads one empty line more)
        usize nl = str_find_char(str_sub(text, at, text.len), '\n');
        usize end = nl == STR_NPOS ? text.len : at + nl;
        Str line = str_sub(text, at, end);
        at = end + 1;
        if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
        if (!trim_end(line).len) continue;
        if (!is_record(line)) {
            *error = str_fmt(arena,
                             "line %u is not a record of a receipt: it does not start with the 17 "
                             "digits of a protocol and a capital letter",
                             row + 1);
            ok = false;
            break;
        }
        any_record = true;
        record_lines(line, &lines);
        if (!lines.len) continue;
        array_clear(&body);
        for (usize i = 0; i < lines.len; i++) {
            array_append(&body, (const u8 *)lines.items[i].ptr, lines.items[i].len);
            array_push(&body, (u8)'\n');
        }
        Str fence = office_fence(arena, (Str){(const char *)body.items, body.len});
        if (md.len) {
            array_push(&md, (u8)'\n');
            md_row++;
        }
        array_push(&file_rows, row);
        array_push(&markdown_rows, md_row);
        array_append(&md, (const u8 *)fence.ptr, fence.len);
        array_push(&md, (u8)'\n');
        array_append(&md, body.items, body.len);
        array_append(&md, (const u8 *)fence.ptr, fence.len);
        array_push(&md, (u8)'\n');
        md_row += (u32)lines.len + 2;
    }
    if (ok && !any_record) {
        *error = S("there is no record in it");
        ok = false;
    }
    if (ok) {
        out->markdown = str_dup(arena, (Str){(const char *)md.items, md.len});
        out->blocks = (u32)file_rows.len;
        // At least one, so that the pointers are never null; with no block none is read.
        out->file_rows = arena_alloc_n(arena, u32, MAX(out->blocks, 1)); // mutate: ignore (as said)
        out->markdown_rows =
            arena_alloc_n(arena, u32, MAX(out->blocks, 1)); // mutate: ignore (as said)
        if (out->blocks) {
            memcpy(out->file_rows, file_rows.items, out->blocks * sizeof(u32));
            memcpy(out->markdown_rows, markdown_rows.items, out->blocks * sizeof(u32));
        }
    }
    // Not freeing them is a leak, which LeakSanitizer does not see on macOS.
    array_free(&md);            // mutate: ignore (a leak)
    array_free(&body);          // mutate: ignore (a leak)
    array_free(&file_rows);     // mutate: ignore (a leak)
    array_free(&markdown_rows); // mutate: ignore (a leak)
    array_free(&lines);         // mutate: ignore (a leak)
    return ok;
}

u32 receipt_file_row(const Receipt *r, u32 markdown_row) {
    u32 row = 0;
    for (u32 i = 0; i < r->blocks && r->markdown_rows[i] <= markdown_row; i++)
        row = r->file_rows[i];
    return row;
}
