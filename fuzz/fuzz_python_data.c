// The answer of a program asked for a table, on arbitrary bytes: as it is, and as the cells
// of an answer built around them. What is read is rectangular, within the limits of a page,
// and every text in it is one line of valid UTF-8. What a debugger shows in quotes is undone
// without reading past it.
#include "base/arena.h"
#include "base/json.h"
#include "base/utf8.h"
#include "workspace/python_data.h"

#include <string.h>

static void one_line(Str s) {
    ASSERT(utf8_valid(s));
    for (usize i = 0; i < s.len; i++) ASSERT((u8)s.ptr[i] >= 0x20 && s.ptr[i] != 0x7f);
}

static void check(const PyTable *t) {
    ASSERT(t->col_count <= PYDATA_MAX_COLS && t->row_count <= PYDATA_PAGE);
    ASSERT(t->total >= t->row_count && t->total_cols >= t->col_count);
    one_line(t->kind);
    for (u32 c = 0; c < t->col_count; c++) one_line(t->names[c]);
    for (usize i = 0; i < (usize)t->col_count * t->row_count; i++) {
        one_line(t->cells[i]);
        ASSERT(t->cells[i].len <= PYDATA_MAX_CELL * 4 + 3);
        if (t->nulls[i]) ASSERT(t->cells[i].len == 0);
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str all = {(const char *)data, size};
    PyTable t;
    Str error;
    if (python_data_parse(a, all, &t, &error)) {
        ASSERT(error.len == 0);
        check(&t);
    } else {
        ASSERT(error.len > 0 && error.len <= 300 && t.col_count == 0 && t.row_count == 0);
        one_line(error);
    }
    Str plain = python_data_unquote(a, all);
    ASSERT(plain.len <= size);
    ASSERT(python_data_is_name(all) == (python_data_expression(a, all, size, -1, false).len > 0));

    // An answer with the bytes as its cells: `cols` columns, a cell every few bytes.
    u32 cols = size ? 1 + data[0] % 5 : 1;
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, PYDATA_MARK);
    json_write_int(&w, 1);
    json_key(&w, "kind");
    json_write_str(&w, utf8_sanitize(a, str_sub(all, 0, MIN(size, 6))));
    json_key(&w, "rows");
    json_write_int(&w, (i64)size);
    json_key(&w, "columns");
    json_begin_array(&w);
    for (u32 c = 0; c < cols; c++) {
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, utf8_sanitize(a, str_sub(all, c, MIN(size, c + 9))));
        json_key(&w, "numeric");
        json_write_bool(&w, c & 1);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "data");
    json_begin_array(&w);
    u32 rows = 0, nulls = 0;
    for (usize at = 1; at + cols * 4 <= size && rows < PYDATA_PAGE; at += cols * 4, rows++) {
        json_begin_array(&w);
        for (u32 c = 0; c < cols; c++) {
            const u8 *p = data + at + c * 4;
            if (p[0] % 7 == 0) {
                json_write_null(&w);
                nulls++;
            } else {
                json_write_str(&w, utf8_sanitize(a, (Str){(const char *)p, 4}));
            }
        }
        json_end_array(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    bool built = python_data_parse(a, (Str){(char *)b.items, b.len}, &t, &error);
    ASSERT(built && t.col_count == cols && t.row_count == rows);
    check(&t);
    u32 seen = 0;
    for (usize i = 0; i < (usize)cols * rows; i++) seen += t.nulls[i];
    ASSERT(seen == nulls);
    // Shown by a debugger: in quotes, with its backslashes and quotes escaped.
    ByteBuf q = {0};
    array_push(&q, '\'');
    for (usize i = 0; i < b.len; i++) {
        if (b.items[i] == '\\' || b.items[i] == '\'') array_push(&q, '\\');
        array_push(&q, b.items[i]);
    }
    array_push(&q, '\'');
    Str back = python_data_unquote(a, (Str){(char *)q.items, q.len});
    ASSERT(str_eq(back, (Str){(char *)b.items, b.len}));
    array_free(&q);
    array_free(&b);
    arena_free(a);
    return 0;
}
