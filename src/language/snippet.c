#include "language/snippet.h"

#include <stdlib.h>

#define SNIPPET_MAX_DEPTH 16

typedef Array(SnippetStop) Stops;

typedef struct Parser {
    Str s;
    usize pos;
    Str indent, unit;
    ByteBuf out;
    Stops stops;
    u32 depth;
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

static u32 number(Parser *p) {
    u32 n = 0;
    for (; is_digit(peek(p, 0)); p->pos++) n = MIN(n * 10 + (u32)(peek(p, 0) - '0'), 1000000u);
    return n;
}

// "$1" after "${1:name}" shows the same placeholder. The size limit keeps
// placeholders that repeat each other from growing without end.
static void repeat_placeholder(Parser *p, u32 n) {
    for (usize i = 0; n && i < p->stops.len; i++) {
        SnippetStop s = p->stops.items[i];
        if (s.number != n || s.end == s.start) continue;
        if (p->out.len + (s.end - s.start) > KB(64)) return;
        array_reserve(&p->out, p->out.len + (s.end - s.start));
        memcpy(p->out.items + p->out.len, p->out.items + s.start, s.end - s.start);
        p->out.len += s.end - s.start;
        return;
    }
}

static void add_stop(Parser *p, u32 n, usize start) {
    SnippetStop stop = {n, (u32)start, (u32)p->out.len};
    array_push(&p->stops, stop);
}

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

// At a '$'. False when it is just a dollar sign.
static bool parse_dollar(Parser *p) {
    usize begin = p->pos, start = p->out.len, stops = p->stops.len;
    bool brace = peek(p, 1) == '{';
    p->pos += brace ? 2 : 1;
    bool is_stop = is_digit(peek(p, 0));
    u32 n = 0;
    if (is_stop) {
        n = number(p);
    } else if (is_name(peek(p, 0))) {
        while (is_name(peek(p, 0))) p->pos++;
    } else {
        p->pos = begin;
        return false;
    }
    if (brace) {
        int c = peek(p, 0);
        if (c == ':') {
            p->pos++;
            parse_text(p, true);
        } else if (c == '|' && is_stop) {
            // A choice: the first option is the placeholder.
            for (p->pos++; (c = peek(p, 0)) >= 0 && c != ',' && c != '|'; p->pos++) {
                if (c == '\\' && peek(p, 1) >= 0) p->pos++;
                emit(p, p->s.ptr[p->pos]);
            }
            skip_to_close(p);
        } else if (c == '/') {
            skip_to_close(p); // transformations are not supported
        } else if (c != '}') {
            p->pos = begin;
            p->out.len = start;
            p->stops.len = stops;
            return false;
        } else {
            p->pos++;
        }
    }
    if (is_stop && p->out.len == start) repeat_placeholder(p, n);
    if (is_stop) add_stop(p, n, start);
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

static int stop_cmp(const void *a_, const void *b_) {
    const SnippetStop *a = a_, *b = b_;
    u32 x = a->number ? a->number : UINT32_MAX, y = b->number ? b->number : UINT32_MAX;
    if (x != y) return x < y ? -1 : 1;
    return a->start < b->start ? -1 : a->start > b->start;
}

Snippet snippet_parse(Arena *arena, Str source, Str indent, Str unit) {
    Parser p = {.s = source, .indent = indent, .unit = unit};
    parse_text(&p, false);
    bool has_end = false;
    for (usize i = 0; i < p.stops.len; i++) has_end |= p.stops.items[i].number == 0;
    if (!has_end) add_stop(&p, 0, p.out.len);
    qsort(p.stops.items, p.stops.len, sizeof(SnippetStop), stop_cmp);
    Snippet sn = {.text = str_dup(arena, (Str){(const char *)p.out.items, p.out.len}),
                  .count = (u32)p.stops.len};
    sn.stops = arena_alloc_n(arena, SnippetStop, p.stops.len);
    memcpy(sn.stops, p.stops.items, p.stops.len * sizeof(SnippetStop));
    array_free(&p.out);
    array_free(&p.stops);
    return sn;
}
