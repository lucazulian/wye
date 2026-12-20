#include "db/import.h"

#include "base/array.h"
#include "base/json.h"
#include "db/export.h"
#include "db/sql.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *db_import_name(DbImportFormat f) {
    static const char *const names[DB_IMPORT_FORMAT_COUNT] = {"CSV", "TSV", "JSON", "JSON lines"};
    return f < DB_IMPORT_FORMAT_COUNT ? names[f] : "";
}

static bool ends_with_nocase(Str s, const char *suffix) {
    usize n = strlen(suffix);
    if (s.len < n) return false;
    for (usize i = 0; i < n; i++) {
        char c = s.ptr[s.len - n + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != suffix[i]) return false;
    }
    return true;
}

DbImportFormat db_import_format_of(Str path) {
    if (ends_with_nocase(path, ".tsv") || ends_with_nocase(path, ".tab")) return DB_IMPORT_TSV;
    if (ends_with_nocase(path, ".jsonl") || ends_with_nocase(path, ".ndjson"))
        return DB_IMPORT_JSON_LINES;
    if (ends_with_nocase(path, ".json")) return DB_IMPORT_JSON;
    return DB_IMPORT_CSV;
}

// --- what the readers collect ----------------------------------------------------------------

// A cell as a reader finds it: its row, column, text and kind. JSON objects name their columns
// as they go, so rows are made whole only at the end.
typedef struct Cell {
    u32 row, col;
    Str text;
    bool null;
    u8 kind;
} Cell;

typedef struct Reader {
    Arena *arena;
    Str text;
    usize at;
    u32 line;
    Array(Cell) cells;
    Array(Str) names;
    Array(u32) lines;
    u32 rows;
    u32 max_rows; // stop after this many (0: no limit)
    char error[200];
} Reader;

static bool fail(Reader *r, const char *fmt, ...) WYE_PRINTF(2, 3);
static bool fail(Reader *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char what[160];
    vsnprintf(what, sizeof what, fmt, ap);
    va_end(ap);
    snprintf(r->error, sizeof r->error, "line %u: %s", r->line, what);
    return false;
}

// The text is the arena's already.
static void put_cell(Reader *r, u32 col, Str text, bool null, u8 kind) {
    Cell c = {r->rows, col, null ? S("") : text, null, kind};
    array_push(&r->cells, c);
}

static void free_reader(Reader *r) {
    array_free(&r->cells);
    array_free(&r->names);
    array_free(&r->lines);
}

// The rows made whole: cells a row has not got are NULL.
static void finish(Reader *r, DbImportData *out) {
    u32 cols = (u32)r->names.len;
    usize n = (usize)r->rows * cols;
    out->cols = cols;
    out->rows = r->rows;
    out->names = arena_alloc_n(r->arena, Str, cols ? cols : 1);
    for (u32 c = 0; c < cols; c++) out->names[c] = r->names.items[c];
    out->cells = arena_alloc_n(r->arena, Str, n ? n : 1);
    out->nulls = arena_alloc_n(r->arena, bool, n ? n : 1);
    out->kinds = arena_alloc_n(r->arena, u8, n ? n : 1);
    out->lines = arena_alloc_n(r->arena, u32, r->rows ? r->rows : 1);
    for (usize i = 0; i < n; i++) {
        out->cells[i] = S("");
        out->nulls[i] = true;
        out->kinds[i] = DB_CELL_TEXT;
    }
    for (usize i = 0; i < r->cells.len; i++) {
        const Cell *c = &r->cells.items[i];
        usize k = (usize)c->row * cols + c->col;
        out->cells[k] = c->text;
        out->nulls[k] = c->null;
        out->kinds[k] = c->kind;
    }
    for (u32 i = 0; i < r->rows; i++) out->lines[i] = r->lines.items[i];
}

static Str column_name(Arena *arena, u32 c) {
    return str_fmt(arena, "column%u", c + 1);
}

// --- CSV and TSV ---------------------------------------------------------------------------

// The fields of one record, before they are known to be a header or a row.
typedef struct Record {
    Array(Str) fields;
    Array(u8) quoted;
    u32 line;
} Record;

static char csv_delimiter(Str text) {
    usize commas = 0, semicolons = 0;
    bool quoted = false;
    for (usize i = 0; i < text.len && (quoted || text.ptr[i] != '\n'); i++) {
        char c = text.ptr[i];
        if (c == '"') quoted = !quoted;
        if (!quoted) {
            commas += c == ',';
            semicolons += c == ';';
        }
    }
    return semicolons > commas ? ';' : ',';
}

// One CSV record from r->at. False at the end of the text (no record) or on a mistake (error
// set).
static bool csv_record(Reader *r, char delim, Record *rec) {
    array_clear(&rec->fields);
    array_clear(&rec->quoted);
    if (r->at >= r->text.len) return false;
    rec->line = r->line;
    ByteBuf field = {0};
    for (;;) {
        bool quoted = r->at < r->text.len && r->text.ptr[r->at] == '"';
        field.len = 0;
        if (quoted) {
            u32 opened = r->line;
            r->at++;
            for (;;) {
                if (r->at >= r->text.len) {
                    r->line = opened;
                    array_free(&field);
                    return fail(r, "a quoted field is not closed");
                }
                char c = r->text.ptr[r->at++];
                if (c == '\n') r->line++;
                if (c == '"') {
                    if (r->at < r->text.len && r->text.ptr[r->at] == '"') {
                        r->at++;
                        array_push(&field, '"');
                        continue;
                    }
                    break;
                }
                array_push(&field, (u8)c);
            }
            char next = r->at < r->text.len ? r->text.ptr[r->at] : '\n';
            if (next != delim && next != '\n' && next != '\r') {
                array_free(&field);
                return fail(r, "a quoted field goes on after its closing quote");
            }
        } else {
            while (r->at < r->text.len) {
                char c = r->text.ptr[r->at];
                if (c == delim || c == '\n' ||
                    (c == '\r' && (r->at + 1 >= r->text.len || r->text.ptr[r->at + 1] == '\n')))
                    break;
                array_push(&field, (u8)c);
                r->at++;
            }
        }
        if (rec->fields.len >= DB_IMPORT_MAX_COLUMNS) {
            array_free(&field);
            return fail(r, "more than %d fields", DB_IMPORT_MAX_COLUMNS);
        }
        array_push(&rec->fields, str_dup(r->arena, (Str){(const char *)field.items, field.len}));
        array_push(&rec->quoted, quoted);
        if (r->at < r->text.len && r->text.ptr[r->at] == delim) {
            r->at++;
            continue;
        }
        // The end of the record: "\r\n", "\n", or the end of the text.
        if (r->at < r->text.len && r->text.ptr[r->at] == '\r') r->at++;
        if (r->at < r->text.len && r->text.ptr[r->at] == '\n') r->at++;
        r->line++;
        break;
    }
    array_free(&field);
    return true;
}

// COPY's escapes, those Wye writes: \t \n \r \\; anything else after a backslash stays as it is.
static Str tsv_unescape(Arena *arena, Str s) {
    if (str_find_char(s, '\\') == STR_NPOS) return str_dup(arena, s);
    char *out = arena_push(arena, s.len + 1, 1);
    usize o = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == '\\' && i + 1 < s.len) {
            char e = s.ptr[i + 1];
            char v = e == 't' ? '\t' : e == 'n' ? '\n' : e == 'r' ? '\r' : e == '\\' ? '\\' : 0;
            if (v) {
                out[o++] = v;
                i++;
                continue;
            }
        }
        out[o++] = c;
    }
    return (Str){out, o};
}

static bool tsv_record(Reader *r, Record *rec) {
    array_clear(&rec->fields);
    array_clear(&rec->quoted);
    if (r->at >= r->text.len) return false;
    rec->line = r->line;
    usize end = r->at;
    while (end < r->text.len && r->text.ptr[end] != '\n') end++;
    Str line = {r->text.ptr + r->at, end - r->at};
    if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
    r->at = end < r->text.len ? end + 1 : end;
    r->line++;
    usize from = 0;
    for (usize i = 0; i <= line.len; i++) {
        if (i < line.len && line.ptr[i] != '\t') continue;
        if (rec->fields.len >= DB_IMPORT_MAX_COLUMNS)
            return fail(r, "more than %d fields", DB_IMPORT_MAX_COLUMNS);
        Str raw = {line.ptr + from, i - from};
        // \N alone is NULL, as COPY writes it.
        bool null = str_eq(raw, S("\\N"));
        array_push(&rec->fields, null ? S("") : tsv_unescape(r->arena, raw));
        array_push(&rec->quoted, (u8)(null ? 2 : 0));
        from = i + 1;
    }
    return true;
}

static bool next_record(Reader *r, DbImportFormat f, char delim, Record *rec) {
    return f == DB_IMPORT_TSV ? tsv_record(r, rec) : csv_record(r, delim, rec);
}

static bool read_delimited(Reader *r, const DbImportOptions *o) {
    char delim = o->format == DB_IMPORT_TSV ? '\t' : csv_delimiter(r->text);
    Record rec = {0};
    bool ok = true, first = true;
    u32 cols = 0;
    while (ok && (!r->max_rows || r->rows < r->max_rows)) {
        if (!next_record(r, o->format, delim, &rec)) {
            ok = !r->error[0];
            break;
        }
        u32 n = (u32)rec.fields.len;
        // A blank line is a row only in a file of one column, where it is one empty field.
        bool blank = n == 1 && !rec.fields.items[0].len && !rec.quoted.items[0];
        if (first) {
            cols = n;
            first = false;
            if (o->header) {
                for (u32 c = 0; c < n; c++) {
                    Str name = rec.fields.items[c];
                    array_push(&r->names, name.len ? name : column_name(r->arena, c));
                }
                continue;
            }
            for (u32 c = 0; c < n; c++) array_push(&r->names, column_name(r->arena, c));
        }
        if (blank && cols > 1) continue;
        if (n != cols) {
            r->line = rec.line;
            ok = fail(r, "%u field%s where the first row has %u", n, n == 1 ? "" : "s", cols);
            break;
        }
        for (u32 c = 0; c < n; c++) {
            u8 q = rec.quoted.items[c];
            Str v = rec.fields.items[c];
            bool null = q == 2 || (o->format == DB_IMPORT_CSV && o->empty_null && !q && !v.len);
            put_cell(r, c, v, null, DB_CELL_TEXT);
        }
        array_push(&r->lines, rec.line);
        r->rows++;
    }
    array_free(&rec.fields);
    array_free(&rec.quoted);
    return ok;
}

// --- JSON ----------------------------------------------------------------------------------

static void skip_space(Reader *r) {
    while (r->at < r->text.len) {
        char c = r->text.ptr[r->at];
        if (c == '\n') r->line++;
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return;
        r->at++;
    }
}

static bool peek(Reader *r, char c) {
    return r->at < r->text.len && r->text.ptr[r->at] == c;
}

// A string from r->at, unescaped by the JSON reader of base/json.
static bool json_string_at(Reader *r, Str *out) {
    usize start = r->at++;
    for (;;) {
        if (r->at >= r->text.len) return fail(r, "a string is not closed");
        u8 c = (u8)r->text.ptr[r->at++];
        if (c < 0x20) return fail(r, "a control character inside a string");
        if (c == '\\') {
            if (r->at >= r->text.len) return fail(r, "a string is not closed");
            r->at++;
            continue;
        }
        if (c == '"') break;
    }
    Str error = {0};
    JsonValue *v = json_parse(r->arena, (Str){r->text.ptr + start, r->at - start}, &error);
    if (!v || v->type != JSON_STRING) return fail(r, "a string has a bad escape");
    *out = v->string;
    return true;
}

// A value inside an object as the text of a cell: strings unescaped, numbers as written, nested
// objects and arrays as their JSON.
static bool json_value_at(Reader *r, Str *out, bool *null, u8 *kind) {
    *null = false;
    *kind = DB_CELL_TEXT;
    if (r->at >= r->text.len) return fail(r, "a value is missing");
    char c = r->text.ptr[r->at];
    if (c == '"') return json_string_at(r, out);
    static const char *const words[] = {"true", "false", "null"};
    for (int i = 0; i < 3; i++) {
        usize n = strlen(words[i]);
        if (r->at + n <= r->text.len && !memcmp(r->text.ptr + r->at, words[i], n)) {
            r->at += n;
            *out = i < 2 ? str_from_cstr(words[i]) : S("");
            *null = i == 2;
            *kind = i < 2 ? DB_CELL_BOOL : DB_CELL_TEXT;
            return true;
        }
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        usize start = r->at;
        while (r->at < r->text.len && strchr("+-.eE0123456789", r->text.ptr[r->at])) r->at++;
        *out = str_dup(r->arena, (Str){r->text.ptr + start, r->at - start});
        if (!db_json_number(*out)) return fail(r, "a number is malformed");
        *kind = DB_CELL_NUMBER;
        return true;
    }
    if (c != '{' && c != '[') return fail(r, "a value is malformed");
    // To its matching bracket, then checked whole by the JSON reader.
    usize start = r->at;
    u32 depth = 0, from_line = r->line;
    bool in_string = false;
    while (r->at < r->text.len) {
        char ch = r->text.ptr[r->at++];
        if (ch == '\n') r->line++;
        if (in_string) {
            if (ch == '\\')
                r->at++;
            else if (ch == '"')
                in_string = false;
            continue;
        }
        if (ch == '"') in_string = true;
        if (ch == '{' || ch == '[') {
            if (++depth > 256) return fail(r, "values are nested too deep");
        }
        if ((ch == '}' || ch == ']') && --depth == 0) break;
    }
    if (depth || r->at > r->text.len) {
        r->line = from_line;
        return fail(r, "an object or array is not closed");
    }
    *out = str_dup(r->arena, (Str){r->text.ptr + start, r->at - start});
    Str error = {0};
    if (!json_parse(r->arena, *out, &error)) {
        r->line = from_line;
        return fail(r, "a nested value is malformed");
    }
    return true;
}

static u32 column_of(Reader *r, Str key, u32 hint) {
    if (hint < r->names.len && str_eq(r->names.items[hint], key)) return hint;
    for (u32 c = 0; c < r->names.len; c++)
        if (str_eq(r->names.items[c], key)) return c;
    array_push(&r->names, key);
    return (u32)r->names.len - 1;
}

static bool json_object(Reader *r) {
    if (!peek(r, '{')) return fail(r, "a row is not an object");
    array_push(&r->lines, r->line);
    r->at++;
    skip_space(r);
    u32 col = 0;
    if (peek(r, '}')) {
        r->at++;
        r->rows++;
        return true;
    }
    for (;;) {
        skip_space(r);
        Str key, value;
        bool null;
        u8 kind;
        if (!peek(r, '"')) return fail(r, "a key is missing");
        if (!json_string_at(r, &key)) return false;
        skip_space(r);
        if (!peek(r, ':')) return fail(r, "':' is missing after a key");
        r->at++;
        skip_space(r);
        if (!json_value_at(r, &value, &null, &kind)) return false;
        col = column_of(r, key, col);
        if (r->names.len > DB_IMPORT_MAX_COLUMNS)
            return fail(r, "more than %d keys", DB_IMPORT_MAX_COLUMNS);
        // A key given twice: the last value counts, as in JavaScript.
        for (usize i = r->cells.len; i-- > 0 && r->cells.items[i].row == r->rows;)
            if (r->cells.items[i].col == col) array_remove(&r->cells, i);
        put_cell(r, col, value, null, kind);
        col++;
        skip_space(r);
        if (peek(r, ',')) {
            r->at++;
            continue;
        }
        if (peek(r, '}')) {
            r->at++;
            r->rows++;
            return true;
        }
        return fail(r, "',' or '}' is missing");
    }
}

static bool read_json(Reader *r) {
    skip_space(r);
    if (!peek(r, '[')) return fail(r, "the file is not a JSON array");
    r->at++;
    skip_space(r);
    if (peek(r, ']')) {
        r->at++;
    } else {
        for (;;) {
            if (r->rows == UINT32_MAX - 1) return fail(r, "too many rows");
            if (!json_object(r)) return false;
            if (r->max_rows && r->rows >= r->max_rows) return true;
            skip_space(r);
            if (peek(r, ',')) {
                r->at++;
                skip_space(r);
                continue;
            }
            if (peek(r, ']')) {
                r->at++;
                break;
            }
            return fail(r, "',' or ']' is missing");
        }
    }
    skip_space(r);
    if (r->at < r->text.len) return fail(r, "something follows the array");
    return true;
}

static bool read_json_lines(Reader *r) {
    while (r->at < r->text.len && (!r->max_rows || r->rows < r->max_rows)) {
        // Blank lines are skipped; each other line holds one object and nothing else.
        while (r->at < r->text.len && strchr(" \t\r", r->text.ptr[r->at])) r->at++;
        if (peek(r, '\n')) {
            r->at++;
            r->line++;
            continue;
        }
        if (r->at >= r->text.len) break;
        if (r->rows == UINT32_MAX - 1) return fail(r, "too many rows");
        if (!json_object(r)) return false;
        while (r->at < r->text.len && strchr(" \t\r", r->text.ptr[r->at])) r->at++;
        if (r->at < r->text.len && !peek(r, '\n')) return fail(r, "something follows the object");
    }
    return true;
}

bool db_import_read(Arena *arena, Str text, const DbImportOptions *o, DbImportData *out,
                    Str *error) {
    memset(out, 0, sizeof *out);
    *error = S("");
    if (text.len > DB_IMPORT_MAX_BYTES) {
        *error =
            str_fmt(arena, "the file is larger than %u MB", (unsigned)(DB_IMPORT_MAX_BYTES >> 20));
        return false;
    }
    Reader r = {.arena = arena, .text = text, .line = 1};
    if (text.len >= 3 && !memcmp(text.ptr, "\xEF\xBB\xBF", 3)) r.at = 3; // a byte order mark
    bool ok = o->format == DB_IMPORT_JSON         ? read_json(&r)
              : o->format == DB_IMPORT_JSON_LINES ? read_json_lines(&r)
                                                  : read_delimited(&r, o);
    if (ok && r.rows && !r.names.len) ok = fail(&r, "the objects name no column");
    if (ok)
        finish(&r, out);
    else
        *error = str_dup(arena, str_from_cstr(r.error));
    free_reader(&r);
    return ok;
}

// --- header and columns --------------------------------------------------------------------

static bool looks_numeric(Str s) {
    s = str_trim(s);
    if (!s.len) return false;
    usize i = s.ptr[0] == '-' || s.ptr[0] == '+';
    bool digit = false;
    for (; i < s.len; i++) {
        char c = s.ptr[i];
        if (c >= '0' && c <= '9')
            digit = true;
        else if (c != '.' && c != 'e' && c != 'E' && c != '-' && c != '+')
            return false;
    }
    return digit;
}

// Lower case, without spaces, '_' and '-': "User Name" and "user_name" are the same column.
static bool same_name(Str a, Str b) {
    usize i = 0, k = 0;
    for (;;) {
        while (i < a.len && strchr(" _-", a.ptr[i])) i++;
        while (k < b.len && strchr(" _-", b.ptr[k])) k++;
        if (i == a.len || k == b.len) return i == a.len && k == b.len;
        char x = a.ptr[i++], y = b.ptr[k++];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return false;
    }
}

bool db_import_guess_header(Arena *arena, Str text, DbImportFormat format, const Str *table_names,
                            u32 table_cols) {
    if (format == DB_IMPORT_JSON || format == DB_IMPORT_JSON_LINES) return true;
    ArenaMark scratch = scratch_begin(arena);
    Reader r = {.arena = scratch.arena, .text = text, .line = 1, .max_rows = 2};
    if (text.len >= 3 && !memcmp(text.ptr, "\xEF\xBB\xBF", 3)) r.at = 3;
    DbImportOptions o = {.format = format};
    bool header = false;
    if (read_delimited(&r, &o) && r.rows) {
        DbImportData d;
        finish(&r, &d);
        bool named = false, numbers_below = false, numbers_above = false;
        for (u32 c = 0; c < d.cols; c++) {
            Str first = d.cells[c];
            for (u32 t = 0; t < table_cols; t++) named |= same_name(first, table_names[t]);
            numbers_above |= looks_numeric(first);
            if (d.rows > 1)
                numbers_below |= looks_numeric(d.cells[d.cols + c]) && !looks_numeric(first);
        }
        header = named || (!numbers_above && numbers_below);
    }
    free_reader(&r);
    scratch_end(scratch);
    return header;
}

void db_import_map(const DbImportData *data, bool by_name, const Str *table_names, u32 table_cols,
                   i32 *map) {
    for (u32 t = 0; t < table_cols; t++) {
        map[t] = -1;
        if (!by_name) {
            if (t < data->cols) map[t] = (i32)t;
            continue;
        }
        for (u32 c = 0; c < data->cols && map[t] < 0; c++)
            if (str_eq(data->names[c], table_names[t])) map[t] = (i32)c;
        for (u32 c = 0; c < data->cols && map[t] < 0; c++)
            if (same_name(data->names[c], table_names[t])) map[t] = (i32)c;
    }
}

// --- statements ----------------------------------------------------------------------------

static void put(ByteBuf *b, Str s) {
    if (s.len) array_append(b, s.ptr, s.len);
}

static void put_value(ByteBuf *b, Arena *arena, SqlDialect d, Str v, bool null, u8 kind) {
    if (null)
        put(b, S("NULL"));
    else if (kind == DB_CELL_NUMBER)
        put(b, v);
    else if (kind == DB_CELL_BOOL && d == SQL_SQLSERVER) // a bit column takes 1 and 0
        put(b, v.len && v.ptr[0] == 't' ? S("1") : S("0"));
    else if (kind == DB_CELL_BOOL)
        put(b, v.len && v.ptr[0] == 't' ? S("TRUE") : S("FALSE"));
    else
        put(b, sql_quote_literal(arena, d, v));
}

Str db_import_batches(Arena *arena, const DbTable *t, const DbImportData *data, const i32 *map,
                      u32 batch_rows, usize batch_bytes, u32 **starts, u32 *count) {
    ArenaMark scratch = scratch_begin(arena);
    Str target = sql_qualified(scratch.arena, t->dialect, t->schema, t->table);
    Str cols = S("");
    for (u32 c = 0; c < t->col_count; c++) {
        if (map[c] < 0 || (u32)map[c] >= data->cols) continue;
        cols = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(cols), cols.len ? ", " : "",
                       STR_ARG(sql_quote_ident(scratch.arena, t->dialect, t->names[c])));
    }
    Array(u32) at = {0};
    ByteBuf b = {0};
    batch_rows = MAX(batch_rows, 1);
    usize statement_start = 0;
    for (u32 row = 0; row < data->rows; row++) {
        bool new_statement = !cols.len || row == 0 || (row - at.items[at.len - 1]) >= batch_rows ||
                             b.len - statement_start >= batch_bytes;
        if (new_statement) {
            if (row) put(&b, cols.len ? S(";\n") : S(""));
            statement_start = b.len;
            array_push(&at, row);
            put(&b, S("INSERT INTO "));
            put(&b, target);
            if (!cols.len) {
                array_push(&b, ' ');
                put(&b, db_insert_defaults(t->dialect));
                put(&b, S(";\n"));
                continue;
            }
            put(&b, S(" ("));
            put(&b, cols);
            put(&b, S(") VALUES\n  ("));
        } else {
            put(&b, S(",\n  ("));
        }
        bool first = true;
        for (u32 c = 0; c < t->col_count; c++) {
            if (map[c] < 0 || (u32)map[c] >= data->cols) continue;
            usize k = (usize)row * data->cols + (u32)map[c];
            if (!first) put(&b, S(", "));
            ArenaMark cell = scratch_begin(arena);
            put_value(&b, cell.arena, t->dialect, data->cells[k], data->nulls[k], data->kinds[k]);
            scratch_end(cell);
            first = false;
        }
        array_push(&b, ')');
    }
    if (data->rows && cols.len) put(&b, S(";\n"));
    *count = (u32)at.len;
    *starts = malloc(sizeof(u32) * (at.len + 1));
    ASSERT(*starts);
    for (usize i = 0; i < at.len; i++) (*starts)[i] = at.items[i];
    (*starts)[at.len] = data->rows;
    array_free(&at);
    scratch_end(scratch);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}
