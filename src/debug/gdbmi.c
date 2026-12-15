#include "debug/gdbmi.h"

#include <string.h>

typedef struct Reader {
    Arena *arena;
    Str s;
    usize pos;
    u32 values;
} Reader;

static bool more(const Reader *r) {
    return r->pos < r->s.len;
}

static char peek(const Reader *r) {
    return more(r) ? r->s.ptr[r->pos] : 0;
}

// A C string: the opening quote is next. Escapes are those gdb writes: the usual letters,
// and octal for bytes that are not printable.
static bool read_cstring(Reader *r, Str *out) {
    if (peek(r) != '"') return false;
    r->pos++;
    // Room for the string alone, not for the rest of the line: a record may hold very many.
    usize end = r->pos;
    while (end < r->s.len && r->s.ptr[end] != '"') end += r->s.ptr[end] == '\\' ? 2 : 1;
    if (end >= r->s.len) return false; // it is not closed
    char *text = arena_alloc_n(r->arena, char, end - r->pos + 1);
    usize n = 0;
    while (more(r)) {
        char c = r->s.ptr[r->pos++];
        if (c == '"') {
            *out = (Str){text, n};
            return true;
        }
        if (c != '\\') {
            text[n++] = c;
            continue;
        }
        if (!more(r)) return false;
        c = r->s.ptr[r->pos++];
        if (c >= '0' && c <= '7') {
            u32 v = (u32)(c - '0');
            for (int k = 0; k < 2 && peek(r) >= '0' && peek(r) <= '7'; k++)
                v = v * 8 + (u32)(r->s.ptr[r->pos++] - '0');
            text[n++] = (char)(u8)v;
            continue;
        }
        switch (c) {
        case 'n':
            c = '\n';
            break;
        case 't':
            c = '\t';
            break;
        case 'r':
            c = '\r';
            break;
        case 'a':
            c = '\a';
            break;
        case 'b':
            c = '\b';
            break;
        case 'f':
            c = '\f';
            break;
        case 'v':
            c = '\v';
            break;
        case 'e':
            c = 0x1b;
            break;
        default: // \" \\ and anything else stand for themselves
            break;
        }
        text[n++] = c;
    }
    return false;
}

static bool is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '_';
}

static bool read_value(Reader *r, MiValue *v, u32 depth);

// name=value
static bool read_result(Reader *r, MiValue *v, u32 depth) {
    usize start = r->pos;
    while (is_name_char(peek(r))) r->pos++;
    if (r->pos == start || peek(r) != '=') return false;
    Str name = str_sub(r->s, start, r->pos);
    r->pos++;
    if (!read_value(r, v, depth)) return false;
    v->name = name;
    return true;
}

// The items of a tuple or a list, up to the closing bracket. In a tuple every item is
// named; a list holds either values or results.
static bool read_items(Reader *r, MiValue *v, char close, u32 depth) {
    Array(MiValue *) items = {0};
    bool ok = true;
    if (peek(r) == close) {
        r->pos++;
    } else {
        for (;;) {
            if (++r->values > MI_MAX_VALUES) {
                ok = false;
                break;
            }
            MiValue *item = arena_alloc_n(r->arena, MiValue, 1);
            *item = (MiValue){0};
            char c = peek(r);
            bool value = c == '"' || c == '{' || c == '[';
            ok = value ? close == ']' && read_value(r, item, depth) : read_result(r, item, depth);
            if (!ok) break;
            array_push(&items, item);
            c = peek(r);
            r->pos++;
            if (c == close) break;
            if (c != ',') {
                ok = false;
                break;
            }
        }
    }
    if (ok) {
        v->count = (u32)items.len;
        v->items = arena_alloc_n(r->arena, MiValue *, items.len ? items.len : 1);
        if (items.len) memcpy(v->items, items.items, items.len * sizeof *items.items);
    }
    array_free(&items);
    return ok;
}

static bool read_value(Reader *r, MiValue *v, u32 depth) {
    if (depth > MI_MAX_DEPTH) return false;
    char c = peek(r);
    if (c == '"') {
        v->type = MI_STRING;
        return read_cstring(r, &v->string);
    }
    if (c != '{' && c != '[') return false;
    r->pos++;
    v->type = c == '{' ? MI_TUPLE : MI_LIST;
    return read_items(r, v, c == '{' ? '}' : ']', depth + 1);
}

bool mi_parse(Arena *arena, Str line, MiRecord *out) {
    *out = (MiRecord){.token = -1, .kind = MI_OTHER, .text = line};
    out->results.type = MI_TUPLE;
    // What a terminal would have turned into a line end.
    while (line.len && (line.ptr[line.len - 1] == '\r' || line.ptr[line.len - 1] == '\n'))
        line.len--;
    out->text = line;
    if (str_eq(str_trim(line), S("(gdb)"))) {
        out->kind = MI_PROMPT;
        return true;
    }
    Reader r = {.arena = arena, .s = line};
    i64 token = -1;
    while (peek(&r) >= '0' && peek(&r) <= '9' && r.pos < 18)
        token = (token < 0 ? 0 : token) * 10 + (peek(&r) - '0'), r.pos++;
    char c = peek(&r);
    MiKind kind;
    switch (c) {
    case '^':
        kind = MI_RESULT;
        break;
    case '*':
        kind = MI_EXEC;
        break;
    case '+':
        kind = MI_STATUS;
        break;
    case '=':
        kind = MI_NOTIFY;
        break;
    case '~':
        kind = MI_CONSOLE;
        break;
    case '@':
        kind = MI_TARGET;
        break;
    case '&':
        kind = MI_LOG;
        break;
    default:
        return true; // not a record: a line of the program's own
    }
    r.pos++;
    if (kind == MI_CONSOLE || kind == MI_TARGET || kind == MI_LOG) {
        // A stream record is a C string and nothing else; a program that prints a line
        // starting with one of these marks is not gdb speaking.
        Str text;
        if (token >= 0 || !read_cstring(&r, &text) || more(&r)) return true;
        out->kind = kind;
        out->text = text;
        return true;
    }
    usize start = r.pos;
    while (is_name_char(peek(&r))) r.pos++;
    if (r.pos == start) return kind == MI_RESULT ? false : true;
    out->klass = str_sub(line, start, r.pos);
    Array(MiValue *) items = {0};
    bool ok = true;
    while (ok && more(&r)) {
        ok = peek(&r) == ',' && ++r.values <= MI_MAX_VALUES;
        if (!ok) break;
        r.pos++;
        MiValue *item = arena_alloc_n(arena, MiValue, 1);
        *item = (MiValue){0};
        // "+download,{section=...}" has a tuple without a name.
        ok = peek(&r) == '{' ? read_value(&r, item, 0) : read_result(&r, item, 0);
        if (ok) array_push(&items, item);
    }
    if (ok) {
        out->kind = kind;
        out->token = token;
        out->results.count = (u32)items.len;
        out->results.items = arena_alloc_n(arena, MiValue *, items.len ? items.len : 1);
        if (items.len) memcpy(out->results.items, items.items, items.len * sizeof *items.items);
    }
    array_free(&items); // mutate: ignore, a leak no test can see
    return ok;
}

const MiValue *mi_get(const MiValue *v, const char *name) {
    if (!v || v->type == MI_STRING) return NULL;
    Str want = str_from_cstr(name);
    for (u32 i = 0; i < v->count; i++)
        if (str_eq(v->items[i]->name, want)) return v->items[i];
    return NULL;
}

Str mi_str(const MiValue *v, Str fallback) {
    return v && v->type == MI_STRING ? v->string : fallback;
}

Str mi_text(const MiValue *v, const char *name) {
    return mi_str(mi_get(v, name), S(""));
}

i64 mi_int(const MiValue *v, i64 fallback) {
    Str s = mi_str(v, S(""));
    if (!s.len || s.len > 20) return fallback;
    bool negative = s.ptr[0] == '-';
    usize i = negative ? 1 : 0;
    u32 base = 10;
    if (s.len > i + 2 && s.ptr[i] == '0' && (s.ptr[i + 1] == 'x' || s.ptr[i + 1] == 'X')) {
        base = 16;
        i += 2;
    }
    if (i >= s.len) return fallback;
    u64 n = 0;
    for (; i < s.len; i++) {
        char c = s.ptr[i];
        u32 d;
        if (c >= '0' && c <= '9')
            d = (u32)(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f')
            d = (u32)(c - 'a') + 10;
        else if (base == 16 && c >= 'A' && c <= 'F')
            d = (u32)(c - 'A') + 10;
        else
            return fallback;
        if (n > ((u64)INT64_MAX - d) / base) return fallback;
        n = n * base + d;
    }
    return negative ? -(i64)n : (i64)n;
}

void mi_quote(ByteBuf *out, Str s) {
    array_push(out, (u8)'"');
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == '"' || c == '\\') {
            array_push(out, (u8)'\\');
            array_push(out, (u8)c);
        } else if (c == '\n') {
            array_append(out, (const u8 *)"\\n", 2);
        } else if (c == '\r') {
            array_append(out, (const u8 *)"\\r", 2);
        } else if (c == '\t') {
            array_append(out, (const u8 *)"\\t", 2);
        } else if ((u8)c < 0x20 || c == 0x7f) {
            // Never a raw control character on the command's line: it would end it.
            char octal[5] = {'\\', (char)('0' + (((u8)c >> 6) & 7)),
                             (char)('0' + (((u8)c >> 3) & 7)), (char)('0' + ((u8)c & 7)), 0};
            array_append(out, (const u8 *)octal, 4);
        } else {
            array_push(out, (u8)c);
        }
    }
    array_push(out, (u8)'"');
}
