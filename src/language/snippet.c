#include "language/snippet.h"

#include "base/regex.h"
#include "base/rng.h"
#include "base/utf8.h"

#include <stdio.h>
#include <stdlib.h>

#define SNIPPET_MAX_DEPTH 16
#define SNIPPET_MAX_TEXT KB(64) // placeholders that repeat each other stop growing here

typedef Array(SnippetStop) Stops;

// A mirror while the snippet is parsed: where its "${" is in the source, and how many stops
// were complete then, which tell the stops around its place from those after it.
typedef struct PendingMirror {
    SnippetMirror m;
    usize src, stops_before;
} PendingMirror;
typedef Array(PendingMirror) Mirrors;

typedef struct Parser {
    Str s;
    usize pos;
    Str indent, unit;
    ByteBuf out;
    Stops stops;
    Array(usize) stop_src; // where each stop's "$" is in the source
    Mirrors mirrors;
    u32 depth;
    Arena *arena;
    const SnippetContext *ctx;
    Rng rng;
} Parser;

static int peek(const Parser *p, usize ahead) {
    return p->pos + ahead < p->s.len ? (u8)p->s.ptr[p->pos + ahead] : -1;
}

static bool is_digit(int c) {
    return c >= '0' && c <= '9';
}
static bool is_name(int c) {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c);
}

static void emit(Parser *p, char c) {
    if (c == '\r') return;
    if (c == '\t') {
        array_append(&p->out, (const u8 *)p->unit.ptr, p->unit.len);
        return;
    }
    array_push(&p->out, (u8)c);
    if (c == '\n') array_append(&p->out, (const u8 *)p->indent.ptr, p->indent.len);
}

// A variable's value goes in as it is, but its lines after the first start at the indentation
// of the snippet's.
static void emit_value(Parser *p, Str value) {
    for (usize i = 0; i < value.len && p->out.len < SNIPPET_MAX_TEXT; i++) {
        char c = value.ptr[i];
        if (c == '\r') continue;
        array_push(&p->out, (u8)c);
        if (c == '\n') array_append(&p->out, (const u8 *)p->indent.ptr, p->indent.len);
    }
}

static u32 number(Parser *p) {
    u32 n = 0;
    for (; is_digit(peek(p, 0)); p->pos++) n = MIN(n * 10 + (u32)(peek(p, 0) - '0'), 1000000u);
    return n;
}

// The text of the first placeholder of stop n that has some, or an empty Str.
static Str placeholder_of(const Parser *p, u32 n) {
    for (usize i = 0; n && i < p->stops.len; i++) {
        SnippetStop s = p->stops.items[i];
        if (s.number == n && s.end > s.start)
            return (Str){(const char *)p->out.items + s.start, s.end - s.start};
    }
    return (Str){0};
}

// "$1" after "${1:name}" shows the same placeholder.
static void repeat_placeholder(Parser *p, u32 n) {
    Str text = placeholder_of(p, n);
    if (!text.len || p->out.len + text.len > SNIPPET_MAX_TEXT) return;
    usize at = (usize)(text.ptr - (const char *)p->out.items);
    array_reserve(&p->out, p->out.len + text.len);
    memmove(p->out.items + p->out.len, p->out.items + at, text.len);
    p->out.len += text.len;
}

static void add_stop(Parser *p, u32 n, usize start, usize src) {
    SnippetStop stop = {n, (u32)start, (u32)p->out.len};
    array_push(&p->stops, stop);
    array_push(&p->stop_src, src);
}

static void drop_since(Parser *p, usize out, usize stops, usize mirrors) {
    p->out.len = out;
    p->stops.len = p->stop_src.len = stops;
    p->mirrors.len = mirrors;
}

static bool random_variable(Parser *p, Str name, Str *value);

static void parse_text(Parser *p, bool nested);

// Skips to just after the '}' that closes the current "${".
static void skip_to_close(Parser *p) {
    for (int c; (c = peek(p, 0)) >= 0; p->pos++) {
        if (c == '\\')
            p->pos++;
        else if (c == '}') {
            p->pos++;
            return;
        }
    }
    p->pos = MIN(p->pos, p->s.len);
}

// One part of "/regex/format/options}", up to the unescaped `end`, which it skips. Escapes are
// kept for the regex or the format to read, where "\/" is a slash. A slash inside "${...}" is
// text, so a format's "${1:/upcase}" stays whole. False when the source ends first.
static bool transform_part(Parser *p, char end, Str *out) {
    ByteBuf part = {0};
    bool closed = false, in_group = false; // in a format's "${1:/upcase}", a slash is text
    for (int c; (c = peek(p, 0)) >= 0;) {
        if (end == '/' && c == '$' && peek(p, 1) == '{') in_group = true;
        if (in_group && c == '}') in_group = false;
        if (c == end && !in_group) {
            p->pos++;
            closed = true;
            break;
        }
        // A backslash last, or before a NUL, is kept as it is either way.
        if (c == '\\' && peek(p, 1) >= 0) { // mutate: ignore (see above)
            array_push(&part, '\\');
            array_push(&part, (u8)peek(p, 1));
            p->pos += 2;
            continue;
        }
        array_push(&part, (u8)c);
        p->pos++;
    }
    *out = str_dup(p->arena, (Str){(const char *)part.items, part.len});
    array_free(&part); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return closed;
}

// At the '/' of "${NAME/regex/format/options}".
static bool parse_transform(Parser *p, Str *regex, Str *format, Str *options) {
    p->pos++;
    return transform_part(p, '/', regex) && transform_part(p, '/', format) &&
           transform_part(p, '}', options);
}

// At a '$'. False when it is just a dollar sign.
static bool parse_dollar(Parser *p) {
    usize begin = p->pos, start = p->out.len, stops = p->stops.len, mirrors = p->mirrors.len;
    bool brace = peek(p, 1) == '{';
    p->pos += brace ? 2 : 1;
    bool is_stop = is_digit(peek(p, 0));
    u32 n = 0;
    Str name = {0};
    if (is_stop) {
        n = number(p);
    } else if (is_name(peek(p, 0))) {
        usize from = p->pos;
        while (is_name(peek(p, 0))) p->pos++;
        name = str_sub(p->s, from, p->pos);
    } else {
        p->pos = begin;
        return false;
    }
    Str value = {0};
    bool has_value =
        !is_stop && p->ctx &&
        (random_variable(p, name, &value) || snippet_variable(p->ctx, name, p->arena, &value));
    if (brace) {
        int c = peek(p, 0);
        Str regex, format, options;
        if (c == ':') {
            p->pos++;
            parse_text(p, true);
            if (has_value && value.len) { // the default is only for a variable with no value
                drop_since(p, start, stops, mirrors);
                emit_value(p, value);
            }
            has_value = false;
        } else if (c == '|' && is_stop) {
            // A choice: the first option is the placeholder.
            for (p->pos++; (c = peek(p, 0)) >= 0 && c != ',' && c != '|'; p->pos++) {
                if (c == '\\' && peek(p, 1) >= 0) p->pos++;
                emit(p, p->s.ptr[p->pos]);
            }
            skip_to_close(p);
        } else if (c == '/' && parse_transform(p, &regex, &format, &options)) {
            if (is_stop) {
                PendingMirror m = {
                    {n, (u32)start, (u32)start, regex, format, options}, begin, p->stops.len};
                array_push(&p->mirrors, m);
                return true; // written once every placeholder is known
            }
            emit_value(p, snippet_transform(p->arena, value, regex, format, options));
            return true;
        } else if (c != '}') {
            p->pos = begin; // nothing was written yet
            return false;
        } else {
            p->pos++;
        }
    }
    if (has_value) emit_value(p, value);
    if (is_stop && p->out.len == start) repeat_placeholder(p, n);
    if (is_stop) add_stop(p, n, start, begin);
    return true;
}

static void parse_text(Parser *p, bool nested) {
    if (++p->depth > SNIPPET_MAX_DEPTH) {
        p->pos = p->s.len;
        p->depth--;
        return;
    }
    for (int c; (c = peek(p, 0)) >= 0;) {
        if (nested && c == '}') {
            p->pos++;
            break;
        }
        if (c == '\\' && (peek(p, 1) == '$' || peek(p, 1) == '}' || peek(p, 1) == '\\')) {
            emit(p, (char)peek(p, 1));
            p->pos += 2;
            continue;
        }
        if (c == '$' && parse_dollar(p)) continue;
        emit(p, (char)c);
        p->pos++;
    }
    p->depth--;
}

// Writes each mirror from the placeholder it follows, last first, so the offsets of the text
// before an insertion stay as they are; stops and mirrors after it move, and a stop that holds
// it grows.
static void write_mirrors(Parser *p) {
    for (usize k = p->mirrors.len; k-- > 0;) {
        PendingMirror *pm = &p->mirrors.items[k];
        SnippetMirror *m = &pm->m;
        Str value = snippet_transform(p->arena, placeholder_of(p, m->number), m->regex, m->format,
                                      m->options);
        if (!value.len || p->out.len + value.len > SNIPPET_MAX_TEXT) continue;
        u32 at = m->start, len = (u32)value.len;
        array_reserve(&p->out, p->out.len + len);
        memmove(p->out.items + at + len, p->out.items + at, p->out.len - at);
        memcpy(p->out.items + at, value.ptr, len);
        p->out.len += len;
        for (usize i = 0; i < p->stops.len; i++) {
            SnippetStop *s = &p->stops.items[i];
            // A stop complete before the mirror was parsed ends at its place at the latest; one
            // complete after it either holds it (it began before it) or comes after it.
            bool later = i >= pm->stops_before;
            // No stop begins at a mirror's '$', so `>=` would be the same.
            bool begins_after = p->stop_src.items[i] > pm->src; // mutate: ignore (see above)
            bool after = later && begins_after;
            if (s->start > at || (s->start == at && after)) {
                s->start += len;
                s->end += len;
            } else if (s->end > at || (s->end == at && later)) {
                s->end += len;
            }
        }
        m->end += len;
        for (usize i = k + 1; i < p->mirrors.len; i++) {
            p->mirrors.items[i].m.start += len;
            p->mirrors.items[i].m.end += len;
        }
    }
}

static int stop_cmp(const void *a_, const void *b_) {
    const SnippetStop *a = a_, *b = b_;
    u32 x = a->number ? a->number : UINT32_MAX, y = b->number ? b->number : UINT32_MAX;
    if (x != y) return x < y ? -1 : 1;
    return a->start < b->start ? -1 : a->start > b->start;
}

Snippet snippet_parse(Arena *arena, Str source, Str indent, Str unit, const SnippetContext *ctx) {
    Parser p = {.s = source, .indent = indent, .unit = unit, .arena = arena, .ctx = ctx};
    p.rng = rng_seed(ctx ? ctx->random : 0); // mutate: ignore (without ctx nothing is drawn)
    parse_text(&p, false);
    write_mirrors(&p);
    bool has_end = false;
    for (usize i = 0; i < p.stops.len; i++) has_end |= p.stops.items[i].number == 0;
    if (!has_end) add_stop(&p, 0, p.out.len, source.len);
    qsort(p.stops.items, p.stops.len, sizeof(SnippetStop), stop_cmp);
    Snippet sn = {.text = str_dup(arena, (Str){(const char *)p.out.items, p.out.len}),
                  .count = (u32)p.stops.len,
                  .mirror_count = (u32)p.mirrors.len};
    sn.stops = arena_alloc_n(arena, SnippetStop, p.stops.len);
    memcpy(sn.stops, p.stops.items, p.stops.len * sizeof(SnippetStop));
    // Room for one at least, so that a snippet with none still has an array.
    sn.mirrors = arena_alloc_n(arena, SnippetMirror, MAX(p.mirrors.len, 1)); // mutate: ignore
    for (usize i = 0; i < p.mirrors.len; i++) sn.mirrors[i] = p.mirrors.items[i].m;
    // Leaks below would not be seen by LeakSanitizer on macOS.
    array_free(&p.out);
    array_free(&p.stops);
    array_free(&p.stop_src); // mutate: ignore (see above)
    array_free(&p.mirrors);  // mutate: ignore (see above)
    return sn;
}

// --- variables -------------------------------------------------------------------------------

static Str base_name(Str path) {
    usize at = path.len;
    while (at > 0 && path.ptr[at - 1] != '/') at--;
    return str_sub(path, at, path.len);
}

static Str dir_name(Str path) {
    usize at = path.len;
    while (at > 0 && path.ptr[at - 1] != '/') at--;
    return str_sub(path, 0, at > 1 ? at - 1 : at);
}

// The quotient rounded down, for a positive b: before 1970 as after it.
static i64 floor_div(i64 a, i64 b) {
    return a / b - (a % b < 0);
}

// Days since 1970-01-01 to a date of the proleptic Gregorian calendar.
static void civil_from_days(i64 days, i64 *year, u32 *month, u32 *day) {
    days += 719468;
    i64 era = floor_div(days, 146097);
    u32 doe = (u32)(days - era * 146097);
    // Each divisor one lower gives the same years: the day it adds is never a year's first.
    u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; // mutate: ignore (see above)
    u32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u32 mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = (i64)yoe + era * 400 + (*month <= 2);
}

static bool date_variable(const SnippetContext *ctx, Str name, Arena *arena, Str *value) {
    static const char *const months[] = {"January",   "February", "March",    "April",
                                         "May",       "June",     "July",     "August",
                                         "September", "October",  "November", "December"};
    static const char *const days[] = {"Thursday", "Friday",  "Saturday", "Sunday",
                                       "Monday",   "Tuesday", "Wednesday"};
    i64 local = ctx->time + ctx->utc_offset;
    i64 day_number = floor_div(local, 86400);
    i64 secs = local - day_number * 86400, year;
    u32 month, day;
    civil_from_days(day_number, &year, &month, &day);
    const char *weekday = days[((day_number % 7) + 7) % 7];
    if (str_eq(name, S("CURRENT_YEAR")))
        *value = str_fmt(arena, "%lld", (long long)year);
    else if (str_eq(name, S("CURRENT_YEAR_SHORT")))
        *value = str_fmt(arena, "%02lld", (long long)(((year % 100) + 100) % 100));
    else if (str_eq(name, S("CURRENT_MONTH")))
        *value = str_fmt(arena, "%02u", month);
    else if (str_eq(name, S("CURRENT_MONTH_NAME")))
        *value = str_from_cstr(months[month - 1]);
    else if (str_eq(name, S("CURRENT_MONTH_NAME_SHORT")))
        *value = str_sub(str_from_cstr(months[month - 1]), 0, 3);
    else if (str_eq(name, S("CURRENT_DATE")))
        *value = str_fmt(arena, "%02u", day);
    else if (str_eq(name, S("CURRENT_DAY_NAME")))
        *value = str_from_cstr(weekday);
    else if (str_eq(name, S("CURRENT_DAY_NAME_SHORT")))
        *value = str_sub(str_from_cstr(weekday), 0, 3);
    else if (str_eq(name, S("CURRENT_HOUR")))
        *value = str_fmt(arena, "%02lld", (long long)(secs / 3600));
    else if (str_eq(name, S("CURRENT_MINUTE")))
        *value = str_fmt(arena, "%02lld", (long long)(secs / 60 % 60));
    else if (str_eq(name, S("CURRENT_SECOND")))
        *value = str_fmt(arena, "%02lld", (long long)(secs % 60));
    else if (str_eq(name, S("CURRENT_SECONDS_UNIX")))
        *value = str_fmt(arena, "%lld", (long long)ctx->time);
    else if (str_eq(name, S("CURRENT_TIMEZONE_OFFSET"))) {
        i32 off = abs(ctx->utc_offset);
        *value = str_fmt(arena, "%c%02d:%02d", ctx->utc_offset < 0 ? '-' : '+', off / 3600,
                         off / 60 % 60);
    } else
        return false;
    return true;
}

bool snippet_variable(const SnippetContext *ctx, Str name, Arena *arena, Str *value) {
    *value = (Str){0};
    if (str_eq(name, S("TM_SELECTED_TEXT")))
        *value = ctx->selected_text;
    else if (str_eq(name, S("TM_CURRENT_LINE")))
        *value = ctx->current_line;
    else if (str_eq(name, S("TM_CURRENT_WORD")))
        *value = ctx->current_word;
    else if (str_eq(name, S("TM_LINE_INDEX")))
        *value = str_fmt(arena, "%u", ctx->line_index);
    else if (str_eq(name, S("TM_LINE_NUMBER")))
        *value = str_fmt(arena, "%u", ctx->line_index + 1);
    else if (str_eq(name, S("CURSOR_INDEX")))
        *value = str_fmt(arena, "%u", ctx->cursor_index);
    else if (str_eq(name, S("CURSOR_NUMBER")))
        *value = str_fmt(arena, "%u", ctx->cursor_index + 1);
    else if (str_eq(name, S("TM_FILEPATH")))
        *value = ctx->file_path;
    else if (str_eq(name, S("TM_FILENAME")))
        *value = base_name(ctx->file_path);
    else if (str_eq(name, S("TM_FILENAME_BASE"))) {
        Str file = base_name(ctx->file_path);
        usize dot = file.len;
        // Stopping at 1 would be the same: a dot first is not an extension's.
        while (dot > 0 && file.ptr[dot - 1] != '.') dot--;   // mutate: ignore (see above)
        *value = dot > 1 ? str_sub(file, 0, dot - 1) : file; // ".bashrc" has no extension
    } else if (str_eq(name, S("TM_DIRECTORY")))
        *value = ctx->file_path.len ? dir_name(ctx->file_path) : (Str){0};
    else if (str_eq(name, S("RELATIVE_FILEPATH")))
        *value = ctx->relative_path;
    else if (str_eq(name, S("WORKSPACE_FOLDER")))
        *value = ctx->workspace_folder;
    else if (str_eq(name, S("WORKSPACE_NAME")))
        *value = base_name(ctx->workspace_folder);
    else if (str_eq(name, S("CLIPBOARD")))
        *value = ctx->clipboard;
    else if (str_eq(name, S("LINE_COMMENT")))
        *value = ctx->line_comment;
    else if (str_eq(name, S("BLOCK_COMMENT_START")))
        *value = ctx->block_comment_start;
    else if (str_eq(name, S("BLOCK_COMMENT_END")))
        *value = ctx->block_comment_end;
    else if (!date_variable(ctx, name, arena, value))
        return false;
    return true;
}

// RANDOM, RANDOM_HEX and UUID differ at each use in one snippet.
static bool random_variable(Parser *p, Str name, Str *value) {
    if (str_eq(name, S("RANDOM"))) {
        *value = str_fmt(p->arena, "%06u", (u32)(rng_next(&p->rng) % 1000000));
    } else if (str_eq(name, S("RANDOM_HEX"))) {
        *value = str_fmt(p->arena, "%06x", (u32)(rng_next(&p->rng) & 0xFFFFFF));
    } else if (str_eq(name, S("UUID"))) {
        u64 hi = rng_next(&p->rng), lo = rng_next(&p->rng);
        hi = (hi & ~0xF000ull) | 0x4000ull;                        // version 4
        lo = (lo & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull; // the variant of RFC 9562
        *value = str_fmt(p->arena, "%08x-%04x-%04x-%04x-%012llx", (u32)(hi >> 32),
                         (u32)(hi >> 16) & 0xFFFF, (u32)hi & 0xFFFF, (u32)(lo >> 48),
                         (unsigned long long)(lo & 0xFFFFFFFFFFFFull));
    } else {
        return false;
    }
    return true;
}

// --- transformations -------------------------------------------------------------------------

typedef enum CaseChange { CHANGE_NONE, CHANGE_UP, CHANGE_DOWN, CHANGE_CAPITAL } CaseChange;

static void put_case(ByteBuf *out, Str s, CaseChange change) {
    bool first = true;
    for (usize i = 0; i < s.len;) {
        u32 cp;
        i += utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, NULL);
        if (change == CHANGE_UP || (change == CHANGE_CAPITAL && first)) cp = unicode_to_upper(cp);
        if (change == CHANGE_DOWN) cp = unicode_to_lower(cp);
        first = false;
        u8 bytes[4];
        array_append(out, bytes, utf8_encode(cp, bytes));
    }
}

static bool ascii_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// The runs of ASCII letters and digits, each with its first letter capital (the first run's
// small for camel case), joined.
static void put_joined(ByteBuf *out, Str s, bool camel) {
    bool any = false;
    for (usize i = 0; i < s.len;) {
        if (!ascii_alnum(s.ptr[i])) {
            i++;
            continue;
        }
        usize j = i;
        while (j < s.len && ascii_alnum(s.ptr[j])) j++;
        char c = s.ptr[i];
        if (camel && !any && c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if ((!camel || any) && c >= 'a' && c <= 'z') c = (char)(c - 32);
        array_push(out, (u8)c);
        array_append(out, (const u8 *)s.ptr + i + 1, j - i - 1);
        any = true;
        i = j;
    }
    if (!any) array_append(out, (const u8 *)s.ptr, s.len); // nothing to join: as it is
}

// Literal text of a format, up to an unescaped character of `stops` (which is not consumed).
static void put_literal(ByteBuf *out, Str f, usize *i, const char *stops) {
    while (*i < f.len && !strchr(stops, f.ptr[*i])) {
        if (f.ptr[*i] == '\\' && *i + 1 < f.len) (*i)++;
        if (out) array_push(out, (u8)f.ptr[*i]);
        (*i)++;
    }
}

static void apply_format(ByteBuf *out, Str f, Str value, const RegexMatch *g, u32 groups) {
    for (usize i = 0; i < f.len;) {
        char c = f.ptr[i];
        if (c == '\\' && i + 1 < f.len) {
            array_push(out, (u8)f.ptr[i + 1]);
            i += 2;
            continue;
        }
        if (c != '$' || i + 1 >= f.len || (!is_digit(f.ptr[i + 1]) && f.ptr[i + 1] != '{')) {
            array_push(out, (u8)c);
            i++;
            continue;
        }
        bool brace = f.ptr[i + 1] == '{';
        usize j = i + (brace ? 2 : 1);
        if (j >= f.len || !is_digit(f.ptr[j])) {
            array_push(out, (u8)c);
            i++;
            continue;
        }
        u32 n = 0;
        // Any number from 10 is a group past the last, however it is kept from growing.
        for (; j < f.len && is_digit(f.ptr[j]); j++)
            n = MIN(n * 10 + (u32)(f.ptr[j] - '0'), 1000u); // mutate: ignore (see above)
        Str group = {0};
        if (n < groups && g[n].start != (usize)-1) group = str_sub(value, g[n].start, g[n].end);
        if (!brace) {
            array_append(out, (const u8 *)group.ptr, group.len);
            i = j;
            continue;
        }
        if (j < f.len && f.ptr[j] == '}') {
            array_append(out, (const u8 *)group.ptr, group.len);
            i = j + 1;
            continue;
        }
        if (j >= f.len || f.ptr[j] != ':') { // not a format after all
            array_push(out, (u8)c);
            i++;
            continue;
        }
        j++;
        char kind = 0; // mutate: ignore (at the end, 1 is no kind either: the group as it is)
        if (j < f.len) kind = f.ptr[j];
        if (kind == '/') {
            usize end = j;
            while (end < f.len && f.ptr[end] != '}') end++;
            Str how = str_sub(f, j + 1, end);
            if (str_eq(how, S("upcase")))
                put_case(out, group, CHANGE_UP);
            else if (str_eq(how, S("downcase")))
                put_case(out, group, CHANGE_DOWN);
            else if (str_eq(how, S("capitalize")))
                put_case(out, group, CHANGE_CAPITAL);
            else if (str_eq(how, S("camelcase")))
                put_joined(out, group, true);
            else if (str_eq(how, S("pascalcase")))
                put_joined(out, group, false);
            else
                array_append(out, (const u8 *)group.ptr, group.len);
            i = MIN(end + 1, f.len);
            continue;
        }
        // ${1:+if}, ${1:?if:else}, ${1:-else} and ${1:else}.
        bool has = group.len > 0;
        if (kind == '+' || kind == '?') {
            j++;
            put_literal(has ? out : NULL, f, &j, kind == '?' ? ":}" : "}");
            if (j < f.len && f.ptr[j] == ':') { // only after '?' does the literal stop at ':'
                j++;
                put_literal(has ? NULL : out, f, &j, "}");
            }
        } else {
            if (kind == '-') j++;
            if (has) array_append(out, (const u8 *)group.ptr, group.len);
            put_literal(has ? NULL : out, f, &j, "}");
        }
        i = MIN(j + 1, f.len);
    }
}

Str snippet_transform(Arena *arena, Str value, Str regex, Str format, Str options) {
    bool global = str_find_char(options, 'g') != STR_NPOS;
    u32 flags = str_find_char(options, 'i') != STR_NPOS ? REGEX_ICASE : 0;
    Regex *re = regex_compile(regex, flags, NULL);
    if (!re) return str_dup(arena, value);
    ByteBuf out = {0};
    RegexMatch g[10];
    u32 groups = MIN(regex_group_count(re) + 1, 10u);
    usize last = 0;
    for (usize from = 0; from <= value.len && regex_search(re, value, from, g, 10);) {
        array_append(&out, (const u8 *)value.ptr + last, g[0].start - last);
        apply_format(&out, format, value, g, groups);
        last = g[0].end;
        if (!global || out.len > SNIPPET_MAX_TEXT) break; // mutate: ignore (a byte past it)
        // Always forward, by a whole code point after an empty match.
        from = g[0].end > g[0].start ? g[0].end : g[0].end + 1;
        while (from < value.len && !utf8_is_boundary((u8)value.ptr[from])) from++;
    }
    array_append(&out, (const u8 *)value.ptr + last, value.len - last);
    regex_free(re); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return result;
}
