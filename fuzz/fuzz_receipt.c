// Receipts of the Agenzia delle Entrate (office/receipt.h) on arbitrary bytes: receipt_read
// never crashes, says why when it fails, and what it gives is valid UTF-8 whose blocks are in
// the order of the file and start on the lines it says. With the first byte odd, each line of
// the rest is given a protocol and a type, so that the bytes reach the text of the records.
#include "office/receipt.h"
#include "base/array.h"
#include "base/utf8.h"

#include <string.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

static u32 line_count(Str s) {
    u32 n = 0;
    for (usize i = 0; i < s.len; i++) n += s.ptr[i] == '\n';
    return n;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (!size) return 0;
    Arena *a = arena_new(0);
    Str rest = {(const char *)data + 1, size - 1};
    Array(u8) records = {0};
    if (data[0] & 1) {
        for (usize at = 0; at <= rest.len;) {
            usize nl = str_find_char(str_sub(rest, at, rest.len), '\n');
            usize end = nl == STR_NPOS ? rest.len : at + nl;
            array_append(&records, (const u8 *)"26011523410211165", 17);
            array_push(&records, (u8)('A' + (end - at) % 26));
            array_append(&records, (const u8 *)rest.ptr + at, end - at);
            array_push(&records, (u8)'\n');
            at = end + 1;
        }
    }
    Str text = data[0] & 1 ? (Str){(const char *)records.items, records.len} : rest;
    Receipt r;
    Str error = S("");
    if (!receipt_read(a, text, &r, &error)) {
        ASSERT(error.len);
    } else {
        ASSERT(utf8_valid(r.markdown));
        u32 lines = line_count(r.markdown);
        for (u32 i = 0; i < r.blocks; i++) {
            ASSERT(r.markdown_rows[i] < lines);
            ASSERT(!i || r.file_rows[i] > r.file_rows[i - 1]);
            ASSERT(!i || r.markdown_rows[i] > r.markdown_rows[i - 1]);
            ASSERT(receipt_file_row(&r, r.markdown_rows[i]) == r.file_rows[i]);
        }
    }
    array_free(&records);
    arena_free(a);
    return 0;
}
