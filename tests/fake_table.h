// What the scripted kernel and the scripted debug adapter answer when they are asked for a
// table (workspace/python_data.h): neither runs Python, so they read the request's last
// part, `{"v": (NAME), "offset": N, "limit": N, "sort": N, "desc": True})`, and write the
// page of a table of their own: row i is its number, "row i" and (i * 7) % 10.
#ifndef WYE_FAKE_TABLE_H
#define WYE_FAKE_TABLE_H

#include "base/arena.h"
#include "base/str.h"
#include "workspace/python_data.h"

#include <stdlib.h>
#include <string.h>

typedef struct FakeTableAsk {
    Str name;
    u32 offset, limit;
    int sort;
    bool desc;
} FakeTableAsk;

static i64 fake_table_number(Str code, const char *key) {
    usize at = str_find(code, str_from_cstr(key));
    if (at == STR_NPOS) return 0;
    return atoll(code.ptr + at + strlen(key));
}

// False when the code is not a request for a table.
static bool fake_table_ask(Str code, FakeTableAsk *out) {
    usize v = STR_NPOS;
    for (usize at = 0; at + 7 <= code.len; at++)
        if (!memcmp(code.ptr + at, "\"v\": (", 6)) v = at + 6;
    if (str_find(code, S(PYDATA_MARK)) == STR_NPOS || v == STR_NPOS) return false;
    usize end = v;
    while (end < code.len && code.ptr[end] != ')') end++;
    Str rest = str_sub(code, end, code.len);
    out->name = str_sub(code, v, end);
    out->offset = (u32)fake_table_number(rest, "\"offset\": ");
    out->limit = (u32)fake_table_number(rest, "\"limit\": ");
    out->sort = (int)fake_table_number(rest, "\"sort\": ");
    out->desc = str_find(rest, S("\"desc\": True")) != STR_NPOS;
    return true;
}

static i64 fake_table_key(u32 row, int col) {
    return col == 2 ? (row * 7) % 10 : row;
}

// A page of the table of `rows` rows, as the JSON the helper prints.
static Str fake_table_page(Arena *a, const FakeTableAsk *ask, u32 rows) {
    u32 *order = arena_alloc_n(a, u32, MAX(rows, 1));
    for (u32 i = 0; i < rows; i++) order[i] = i;
    // A stable insertion sort: the table is small.
    for (u32 i = 1; ask->sort >= 0 && i < rows; i++) {
        u32 r = order[i];
        u32 k = i;
        while (k > 0) {
            i64 a_key = fake_table_key(order[k - 1], ask->sort),
                b_key = fake_table_key(r, ask->sort);
            if (ask->desc ? a_key >= b_key : a_key <= b_key) break;
            order[k] = order[k - 1];
            k--;
        }
        order[k] = r;
    }
    Str out =
        str_fmt(a,
                "{\"" PYDATA_MARK "\": 1, \"kind\": \"DataFrame\", \"rows\": %u, \"width\": 3, "
                "\"columns\": [{\"name\": \"index\", \"numeric\": true}, {\"name\": \"name\", "
                "\"numeric\": false}, {\"name\": \"value\", \"numeric\": true}], \"data\": [",
                rows);
    for (u32 i = ask->offset; i < rows && i < ask->offset + ask->limit; i++) {
        u32 r = order[i];
        // One cell in seven of the last column is empty, as a NaN would be.
        Str value = r % 7 == 6 ? S("null") : str_fmt(a, "\"%u\"", (r * 7) % 10);
        out = str_fmt(a, "%.*s%s[\"%u\", \"row %u\", %.*s]", STR_ARG(out),
                      i > ask->offset ? ", " : "", r, r, STR_ARG(value));
    }
    return str_concat(a, out, S("]}"));
}

static Str fake_table_error(Arena *a, const char *why, Str name) {
    return str_fmt(a, "{\"" PYDATA_MARK "\": 1, \"error\": \"%s%.*s\"}", why, STR_ARG(name));
}

#endif
