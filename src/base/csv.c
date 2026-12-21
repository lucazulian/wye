#include "base/csv.h"

#include <string.h>

char csv_delimiter(Str text) {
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

CsvReader csv_reader(Str text) {
    CsvReader r = {.text = text, .line = 1, .delim = csv_delimiter(text)};
    if (text.len >= 3 && !memcmp(text.ptr, "\xEF\xBB\xBF", 3)) r.at = 3;
    return r;
}

static bool stop(CsvReader *r, CsvError error, ByteBuf *field) {
    r->error = error;
    array_free(field); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return false;
}

bool csv_next(CsvReader *r, Arena *arena, CsvRecord *rec, u32 max_fields) {
    array_clear(&rec->fields);
    array_clear(&rec->quoted);
    if (r->error || r->at >= r->text.len) return false;
    rec->line = r->line;
    char delim = r->delim;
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
                    return stop(r, CSV_UNCLOSED, &field);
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
            if (next != delim && next != '\n' && next != '\r')
                return stop(r, CSV_AFTER_QUOTE, &field);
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
        if (rec->fields.len >= max_fields) return stop(r, CSV_TOO_MANY, &field);
        array_push(&rec->fields, str_dup(arena, (Str){(const char *)field.items, field.len}));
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
    array_free(&field); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return true;
}

void csv_record_free(CsvRecord *rec) {
    array_free(&rec->fields); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&rec->quoted); // mutate: ignore (the same)
}
