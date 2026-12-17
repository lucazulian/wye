#include "workspace/python_data.h"

#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"

#include <string.h>

// Run with `v` (the value), `offset`, `limit`, `sort` and `desc` in its own namespace; leaves
// the JSON in `out`. It asks the types by name, so that nothing is imported that the program
// did not import itself.
static const char k_helper[] =
    "import json\n"
    "MAXC = %d\n"
    "MAXL = %d\n"
    "def cell(x):\n"
    "    if x is None:\n"
    "        return None\n"
    "    try:\n"
    "        if isinstance(x, float) and x != x:\n"
    "            return None\n"
    "        s = str(x)\n"
    "    except Exception as e:\n"
    "        s = \"<\" + type(e).__name__ + \">\"\n"
    "    return s if len(s) <= MAXL else s[:MAXL] + \"\\u2026\"\n"
    "def num(x):\n"
    "    return isinstance(x, (int, float)) and not isinstance(x, bool)\n"
    "def table(v):\n"
    "    t = type(v)\n"
    "    mod = getattr(t, \"__module__\", \"\") or \"\"\n"
    "    name = t.__name__\n"
    "    if mod.startswith(\"pandas\") and name == \"Series\":\n"
    "        v = v.to_frame()\n"
    "        name = \"DataFrame\"\n"
    "    if mod.startswith(\"pandas\") and name == \"DataFrame\":\n"
    "        if sort == 0:\n"
    "            v = v.sort_index(ascending=not desc, kind=\"stable\")\n"
    "        elif sort > 0:\n"
    "            v = v.sort_values(by=v.columns[sort - 1], ascending=not desc, kind=\"stable\")\n"
    "        part = v.iloc[offset:offset + limit, :MAXC - 1]\n"
    "        cols = [str(v.index.name or \"index\")] + [str(c) for c in part.columns]\n"
    "        kinds = [v.index.dtype.kind in \"iuf\"] + [d.kind in \"iuf\" for d in part.dtypes]\n"
    "        rows = [[i] + list(r) for i, r in zip(part.index.tolist(), part.values.tolist())]\n"
    "        return name, len(v), len(v.columns) + 1, cols, kinds, rows\n"
    "    if mod.startswith(\"polars\") and name == \"DataFrame\":\n"
    "        if sort >= 0:\n"
    "            v = v.sort(v.columns[sort], descending=desc, maintain_order=True)\n"
    "        part = v.slice(offset, limit).select(v.columns[:MAXC])\n"
    "        kinds = [d.is_numeric() for d in part.dtypes]\n"
    "        return name, v.height, v.width, list(part.columns), kinds, [list(r) for r in "
    "part.rows()]\n"
    "    if mod.startswith(\"numpy\") and name == \"ndarray\":\n"
    "        if v.ndim == 1:\n"
    "            v = v.reshape(-1, 1)\n"
    "        if v.ndim != 2:\n"
    "            raise TypeError(\"an array of %%d dimensions is not a table\" %% v.ndim)\n"
    "        if sort >= 0:\n"
    "            order = v[:, sort].argsort(kind=\"stable\")\n"
    "            v = v[order[::-1] if desc else order]\n"
    "        part = v[offset:offset + limit, :MAXC]\n"
    "        kinds = [v.dtype.kind in \"iuf\"] * part.shape[1]\n"
    "        return name, v.shape[0], v.shape[1], [str(i) for i in range(part.shape[1])], kinds, "
    "part.tolist()\n"
    "    if isinstance(v, (list, tuple)) and (len(v) == 0 or all(isinstance(r, dict) for r in "
    "v)):\n"
    "        cols = []\n"
    "        for r in v[:10000]:\n"
    "            for k in r:\n"
    "                if k not in cols:\n"
    "                    cols.append(k)\n"
    "        if sort >= 0:\n"
    "            key = cols[sort]\n"
    "            some = [r for r in v if r.get(key) is not None]\n"
    "            none = [r for r in v if r.get(key) is None]\n"
    "            v = sorted(some, key=lambda r: r[key], reverse=desc) + none\n"
    "        part = v[offset:offset + limit]\n"
    "        shown = cols[:MAXC]\n"
    "        kinds = [any(num(r.get(k)) for r in part) and all(r.get(k) is None or num(r.get(k)) "
    "for r in part) for k in shown]\n"
    "        return name, len(v), len(cols), [str(k) for k in shown], kinds, [[r.get(k) for k in "
    "shown] for r in part]\n"
    "    if isinstance(v, (list, tuple)) and all(isinstance(r, (list, tuple)) for r in v):\n"
    "        width = max(len(r) for r in v[:10000])\n"
    "        if sort >= 0:\n"
    "            some = [r for r in v if len(r) > sort and r[sort] is not None]\n"
    "            none = [r for r in v if not (len(r) > sort and r[sort] is not None)]\n"
    "            v = sorted(some, key=lambda r: r[sort], reverse=desc) + none\n"
    "        part = v[offset:offset + limit]\n"
    "        n = min(width, MAXC)\n"
    "        rows = [[r[i] if i < len(r) else None for i in range(n)] for r in part]\n"
    "        kinds = [any(num(r[i]) for r in rows) and all(r[i] is None or num(r[i]) for r in "
    "rows) for i in range(n)]\n"
    "        return name, len(v), width, [str(i) for i in range(n)], kinds, rows\n"
    "    raise TypeError(\"a value of type \" + name + \" is not a table\")\n"
    "try:\n"
    "    kind, total, width, cols, kinds, rows = table(v)\n"
    "    out = json.dumps({\"" PYDATA_MARK
    "\": 1, \"kind\": kind, \"rows\": int(total), \"width\": int(width),\n"
    "        \"columns\": [{\"name\": c, \"numeric\": bool(k)} for c, k in zip(cols, kinds)],\n"
    "        \"data\": [[cell(x) for x in r] for r in rows]})\n"
    "except Exception as e:\n"
    "    out = json.dumps({\"" PYDATA_MARK
    "\": 1, \"error\": type(e).__name__ + \": \" + str(e)})\n";

bool python_data_is_name(Str expr) {
    if (!expr.len || expr.len > 200) return false;
    bool start = true;
    for (usize i = 0; i < expr.len; i++) {
        char c = expr.ptr[i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        bool digit = c >= '0' && c <= '9';
        if (c == '.') {
            if (start) return false; // ".a", "a..b"
            start = true;
            continue;
        }
        if (!letter && !(digit && !start)) return false;
        start = false;
    }
    return !start; // "a."
}

Str python_data_expression(Arena *arena, Str expr, u64 offset, int sort, bool desc) {
    if (!python_data_is_name(expr)) return S("");
    Str helper = str_fmt(arena, k_helper, PYDATA_MAX_COLS, PYDATA_MAX_CELL);
    // The helper as a Python string in single quotes.
    ByteBuf b = {0};
    // Not mutated: one byte more is the terminator, where the text is cut anyway.
    for (usize i = 0; i < helper.len; i++) { // mutate: ignore
        char c = helper.ptr[i];
        if (c == '\n') {
            array_append(&b, (const u8 *)"\\n", 2);
        } else {
            if (c == '\\' || c == '\'') array_push(&b, '\\');
            array_push(&b, (u8)c);
        }
    }
    Str out = str_fmt(arena,
                      "(lambda ns: (exec('%.*s', ns), ns[\"out\"])[1])({\"v\": (%.*s), "
                      "\"offset\": %llu, \"limit\": %d, \"sort\": %d, \"desc\": %s})",
                      (int)b.len, (const char *)b.items, STR_ARG(expr), (unsigned long long)offset,
                      PYDATA_PAGE, sort < 0 ? -1 : sort, desc ? "True" : "False");
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return out;
}

Str python_data_code(Arena *arena, Str expr, u64 offset, int sort, bool desc) {
    Str e = python_data_expression(arena, expr, offset, sort, desc);
    if (!e.len) return S("");
    // A name that is not there fails before the helper runs: said in the same form.
    return str_fmt(arena,
                   "try:\n"
                   "    print(%.*s)\n"
                   "except Exception as _wye_e:\n"
                   "    print(__import__(\"json\").dumps({\"" PYDATA_MARK "\": 1, \"error\": "
                   "type(_wye_e).__name__ + \": \" + str(_wye_e)}))\n"
                   "    del _wye_e\n",
                   STR_ARG(e));
}

Str python_data_unquote(Arena *arena, Str shown) {
    shown = str_trim(shown);
    if (shown.len < 2) return shown;
    char q = shown.ptr[0];
    if ((q != '\'' && q != '"') || shown.ptr[shown.len - 1] != q) return shown;
    char *out = arena_push(arena, shown.len, 1);
    usize n = 0;
    for (usize i = 1; i + 1 < shown.len; i++) {
        char c = shown.ptr[i];
        if (c == '\\' && i + 2 < shown.len) {
            // What Python escapes in a string of ASCII: the quote, the backslash, and the
            // line breaks. Anything else stays as it is written, for JSON to read.
            char next = shown.ptr[i + 1];
            if (next == '\\' || next == '\'' || next == '"') {
                out[n++] = next;
                i++;
                continue;
            }
            if (next == 'n' || next == 't' || next == 'r') {
                out[n++] = next == 'n' ? '\n' : next == 't' ? '\t' : '\r';
                i++;
                continue;
            }
        }
        out[n++] = c;
    }
    return (Str){out, n};
}

// What a cell may hold: PYDATA_MAX_CELL characters of up to four bytes, and the "…".
#define CELL_BYTES (PYDATA_MAX_CELL * 4 + 3)

static Str cell_text(Arena *arena, Str s) {
    // A cell is one line: what would break it is shown as a space.
    // The JSON reader gives strings that are valid UTF-8.
    char *out = arena_push(arena, s.len, 1);
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        bool low = c < 0x20; // mutate: ignore (a space shown as a space is the same)
        out[i] = low || c == 0x7f ? ' ' : (char)c;
    }
    return (Str){out, s.len};
}

// No more than `max` bytes of a text, cut where a character ends.
static Str clip(Str s, usize max) {
    // Not mutated: a text of `max` bytes cut at `max` is itself.
    if (s.len <= max) return s; // mutate: ignore
    s.len = max;
    while (s.len && !utf8_is_boundary((u8)s.ptr[s.len])) s.len--;
    return s;
}

bool python_data_parse(Arena *arena, Str json, PyTable *out, Str *error) {
    *out = (PyTable){0};
    *error = S("");
    // The answer is the last line that is JSON: a program may print before it.
    json = str_trim(json);
    usize brace = STR_NPOS;
    for (usize i = 0; i < json.len; i++) // mutate: ignore (one byte more is never a brace kept)
        if (json.ptr[i] == '{' && (i == 0 || json.ptr[i - 1] == '\n')) brace = i;
    const JsonValue *v =
        brace == STR_NPOS ? NULL : json_parse(arena, str_sub(json, brace, json.len), NULL);
    if (!v || v->type != JSON_OBJECT || !json_get(v, PYDATA_MARK)) {
        *error = S("the answer is not a table");
        return false;
    }
    const JsonValue *why = json_get(v, "error");
    if (why) {
        *error = clip(cell_text(arena, json_str(why, S("it cannot be shown"))), 300);
        if (!error->len) *error = S("it cannot be shown");
        return false;
    }
    const JsonValue *columns = json_get(v, "columns"), *data = json_get(v, "data");
    const JsonValue *rows = json_get(v, "rows"), *width = json_get(v, "width");
    if (!columns || columns->type != JSON_ARRAY || !data || data->type != JSON_ARRAY || !rows ||
        rows->type != JSON_NUMBER || rows->number < 0 || rows->number > 1e15 ||
        columns->item_count > PYDATA_MAX_COLS || data->item_count > PYDATA_PAGE) {
        *error = S("the answer is not a table");
        return false;
    }
    u32 cols = columns->item_count, count = data->item_count;
    out->kind = cell_text(arena, json_str(json_get(v, "kind"), S("")));
    if (out->kind.len > 40) out->kind = S("");
    out->total = MAX((u64)rows->number, (u64)count);
    out->total_cols = cols;
    bool known = width && width->type == JSON_NUMBER && width->number < 1e9;
    if (known && width->number > cols) // mutate: ignore (as many as there are is the same)
        out->total_cols = (u32)width->number;
    out->col_count = cols;
    out->row_count = count;
    out->names = arena_alloc_n(arena, Str, cols);
    out->numeric = arena_alloc_n(arena, bool, cols);
    for (u32 i = 0; i < cols; i++) {
        const JsonValue *c = columns->items[i];
        out->names[i] = clip(cell_text(arena, json_str(json_get(c, "name"), S(""))), CELL_BYTES);
        out->numeric[i] = json_bool(json_get(c, "numeric"), false);
    }
    usize n = (usize)cols * count;
    out->cells = arena_alloc_n(arena, Str, n);
    out->nulls = arena_alloc_n(arena, bool, n);
    for (u32 r = 0; r < count; r++) {
        const JsonValue *row = data->items[r];
        if (row->type != JSON_ARRAY || row->item_count != cols) {
            *out = (PyTable){0};
            *error = S("the answer is not a table");
            return false;
        }
        for (u32 c = 0; c < cols; c++) {
            const JsonValue *x = row->items[c];
            usize at = (usize)r * cols + c;
            out->nulls[at] = x->type != JSON_STRING;
            out->cells[at] =
                x->type == JSON_STRING ? clip(cell_text(arena, x->string), CELL_BYTES) : S("");
        }
    }
    return true;
}
