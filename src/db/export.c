#include "db/export.h"

#include "base/arena.h"
#include "base/json.h"
#include "db/sql.h"

#include <string.h>

static const struct {
    const char *name, *extension, *alias;
} k_formats[DB_EXPORT_COUNT] = {
    [DB_EXPORT_CSV] = {"CSV", "csv", NULL},
    [DB_EXPORT_TSV] = {"TSV", "tsv", "tab"},
    [DB_EXPORT_JSON] = {"JSON", "json", NULL},
    [DB_EXPORT_SQL] = {"SQL INSERT", "sql", "insert"},
    [DB_EXPORT_MARKDOWN] = {"Markdown", "md", "markdown"},
    [DB_EXPORT_HTML] = {"HTML", "html", "htm"},
};

const char *db_export_name(DbExportFormat f) {
    return f < DB_EXPORT_COUNT ? k_formats[f].name : "";
}

const char *db_export_extension(DbExportFormat f) {
    return f < DB_EXPORT_COUNT ? k_formats[f].extension : "";
}

static bool same_word(Str a, const char *b) {
    if (!b || a.len != strlen(b)) return false;
    for (usize i = 0; i < a.len; i++) {
        char c = a.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        char d = b[i];
        if (d >= 'A' && d <= 'Z') d = (char)(d - 'A' + 'a');
        if (c != d) return false;
    }
    return true;
}

bool db_export_parse(Str word, DbExportFormat *out) {
    for (u32 f = 0; f < DB_EXPORT_COUNT; f++) {
        if (same_word(word, k_formats[f].extension) || same_word(word, k_formats[f].name) ||
            same_word(word, k_formats[f].alias)) {
            *out = (DbExportFormat)f;
            return true;
        }
    }
    return false;
}

bool db_type_number(u32 oid) {
    switch (oid) {
    case 20:
    case 21:
    case 23:
    case 26:
    case 700:
    case 701:
    case 790:
    case 1700:
        return true;
    default:
        return false;
    }
}

bool db_type_bool(u32 oid) {
    return oid == 16;
}

bool db_type_json(u32 oid) {
    return oid == 114 || oid == 3802;
}

bool db_json_number(Str v) {
    usize i = 0;
    if (i < v.len && v.ptr[i] == '-') i++;
    usize digits = 0;
    while (i < v.len && v.ptr[i] >= '0' && v.ptr[i] <= '9') i++, digits++;
    if (!digits || (digits > 1 && v.ptr[i - digits] == '0')) return false;
    if (i < v.len && v.ptr[i] == '.') {
        i++;
        usize frac = 0;
        while (i < v.len && v.ptr[i] >= '0' && v.ptr[i] <= '9') i++, frac++;
        if (!frac) return false;
    }
    if (i < v.len && (v.ptr[i] == 'e' || v.ptr[i] == 'E')) {
        i++;
        if (i < v.len && (v.ptr[i] == '+' || v.ptr[i] == '-')) i++;
        usize exp = 0;
        while (i < v.len && v.ptr[i] >= '0' && v.ptr[i] <= '9') i++, exp++;
        if (!exp) return false;
    }
    return i == v.len;
}

static void put(ByteBuf *b, Str s) {
    if (s.len) array_append(b, s.ptr, s.len);
}

static void put_c(ByteBuf *b, const char *s) {
    array_append(b, s, strlen(s));
}

static void csv_value(ByteBuf *b, Str v) {
    // An empty text is quoted, so that it reads back as itself and not as NULL.
    bool quote = v.len == 0;
    for (usize i = 0; i < v.len; i++)
        quote |= v.ptr[i] == ',' || v.ptr[i] == '"' || v.ptr[i] == '\n' || v.ptr[i] == '\r';
    if (!quote) {
        put(b, v);
        return;
    }
    array_push(b, '"');
    for (usize i = 0; i < v.len; i++) {
        if (v.ptr[i] == '"') array_push(b, '"');
        array_push(b, (u8)v.ptr[i]);
    }
    array_push(b, '"');
}

static void tsv_value(ByteBuf *b, Str v) {
    for (usize i = 0; i < v.len; i++) {
        switch (v.ptr[i]) {
        case '\t':
            put_c(b, "\\t");
            break;
        case '\n':
            put_c(b, "\\n");
            break;
        case '\r':
            put_c(b, "\\r");
            break;
        case '\\':
            put_c(b, "\\\\");
            break;
        default:
            array_push(b, (u8)v.ptr[i]);
        }
    }
}

static void json_string(ByteBuf *b, Str v) {
    JsonWriter w = json_writer(b);
    json_write_str(&w, v);
}

// A cell of a Markdown table: '|' escaped, line breaks as <br>.
static void markdown_value(ByteBuf *b, Str v) {
    for (usize i = 0; i < v.len; i++) {
        char c = v.ptr[i];
        if (c == '|')
            put_c(b, "\\|");
        else if (c == '\n')
            put_c(b, "<br>");
        else if (c != '\r')
            array_push(b, (u8)c);
    }
}

static void html_value(ByteBuf *b, Str v) {
    for (usize i = 0; i < v.len; i++) {
        switch (v.ptr[i]) {
        case '&':
            put_c(b, "&amp;");
            break;
        case '<':
            put_c(b, "&lt;");
            break;
        case '>':
            put_c(b, "&gt;");
            break;
        case '"':
            put_c(b, "&quot;");
            break;
        default:
            array_push(b, (u8)v.ptr[i]);
        }
    }
}

void db_export_begin(DbExport *e, ByteBuf *out) {
    e->rows = 0;
    switch (e->format) {
    case DB_EXPORT_CSV:
        if (!e->header) break;
        for (u32 c = 0; c < e->col_count; c++) {
            if (c) array_push(out, ',');
            csv_value(out, e->cols[c].name);
        }
        array_push(out, '\n');
        break;
    case DB_EXPORT_TSV:
        for (u32 c = 0; c < e->col_count; c++) {
            if (c) array_push(out, '\t');
            tsv_value(out, e->cols[c].name);
        }
        array_push(out, '\n');
        break;
    case DB_EXPORT_JSON:
        put_c(out, "[");
        break;
    case DB_EXPORT_MARKDOWN:
        put_c(out, "|");
        for (u32 c = 0; c < e->col_count; c++) {
            array_push(out, ' ');
            markdown_value(out, e->cols[c].name);
            put_c(out, " |");
        }
        put_c(out, "\n|");
        for (u32 c = 0; c < e->col_count; c++)
            put_c(out, db_type_number(e->cols[c].type_oid) ? " ---: |" : " --- |");
        array_push(out, '\n');
        break;
    case DB_EXPORT_HTML:
        put_c(out, "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>");
        html_value(out, e->title);
        put_c(out, "</title>\n<style>\ntable { border-collapse: collapse; }\n"
                   "th, td { border: 1px solid #ccc; padding: 2px 6px; vertical-align: top; "
                   "white-space: pre-wrap; }\n"
                   "td.number { text-align: right; }\n</style>\n</head>\n<body>\n<table>\n"
                   "<thead>\n<tr>");
        for (u32 c = 0; c < e->col_count; c++) {
            put_c(out, "<th>");
            html_value(out, e->cols[c].name);
            put_c(out, "</th>");
        }
        put_c(out, "</tr>\n</thead>\n<tbody>\n");
        break;
    case DB_EXPORT_SQL:
    case DB_EXPORT_COUNT:
        break;
    }
}

void db_export_row(DbExport *e, ByteBuf *out, const Str *values, const bool *nulls) {
    ArenaMark scratch = scratch_begin(NULL);
    switch (e->format) {
    case DB_EXPORT_CSV:
        for (u32 c = 0; c < e->col_count; c++) {
            if (c) array_push(out, ',');
            if (!nulls[c]) csv_value(out, values[c]);
        }
        array_push(out, '\n');
        break;
    case DB_EXPORT_TSV:
        for (u32 c = 0; c < e->col_count; c++) {
            if (c) array_push(out, '\t');
            if (nulls[c])
                put_c(out, "\\N");
            else
                tsv_value(out, values[c]);
        }
        array_push(out, '\n');
        break;
    case DB_EXPORT_JSON:
        put_c(out, e->rows ? ",\n  {" : "\n  {");
        for (u32 c = 0; c < e->col_count; c++) {
            u32 type = e->cols[c].type_oid;
            if (c) put_c(out, ", ");
            json_string(out, e->cols[c].name);
            put_c(out, ": ");
            if (nulls[c])
                put_c(out, "null");
            else if (db_type_number(type) && db_json_number(values[c]))
                put(out, values[c]);
            else if (db_type_bool(type))
                put_c(out, values[c].len && values[c].ptr[0] == 't' ? "true" : "false");
            else
                json_string(out, values[c]);
        }
        array_push(out, '}');
        break;
    case DB_EXPORT_SQL:
        put_c(out, "INSERT INTO ");
        put(out, e->target.len ? e->target : S("result"));
        put_c(out, " (");
        for (u32 c = 0; c < e->col_count; c++) {
            if (c) put_c(out, ", ");
            put(out, sql_quote_ident(scratch.arena, e->dialect, e->cols[c].name));
        }
        put_c(out, ") VALUES (");
        for (u32 c = 0; c < e->col_count; c++) {
            if (c) put_c(out, ", ");
            if (nulls[c])
                put_c(out, "NULL");
            else if (db_type_number(e->cols[c].type_oid) && db_json_number(values[c]))
                put(out, values[c]);
            else
                put(out, sql_quote_literal(scratch.arena, e->dialect, values[c]));
        }
        put_c(out, ");\n");
        break;
    case DB_EXPORT_MARKDOWN:
        put_c(out, "|");
        for (u32 c = 0; c < e->col_count; c++) {
            array_push(out, ' ');
            if (!nulls[c]) markdown_value(out, values[c]);
            put_c(out, " |");
        }
        array_push(out, '\n');
        break;
    case DB_EXPORT_HTML:
        put_c(out, "<tr>");
        for (u32 c = 0; c < e->col_count; c++) {
            put_c(out, db_type_number(e->cols[c].type_oid) ? "<td class=\"number\">" : "<td>");
            if (!nulls[c]) html_value(out, values[c]);
            put_c(out, "</td>");
        }
        put_c(out, "</tr>\n");
        break;
    case DB_EXPORT_COUNT:
        break;
    }
    e->rows++;
    scratch_end(scratch);
}

void db_export_end(DbExport *e, ByteBuf *out) {
    switch (e->format) {
    case DB_EXPORT_JSON:
        put_c(out, e->rows ? "\n]\n" : "]\n");
        break;
    case DB_EXPORT_HTML:
        put_c(out, "</tbody>\n</table>\n</body>\n</html>\n");
        break;
    default:
        break;
    }
}
