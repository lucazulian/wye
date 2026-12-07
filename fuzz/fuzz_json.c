// JSON on arbitrary bytes: parsing never crashes, and whatever parses survives
// a write -> parse round trip unchanged.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"

#include <math.h>

static bool same(const JsonValue *x, const JsonValue *y) {
    if (x->type != y->type) return false;
    switch (x->type) {
    case JSON_NULL:
        return true;
    case JSON_BOOL:
        return x->boolean == y->boolean;
    case JSON_NUMBER:
        return x->number == y->number && signbit(x->number) == signbit(y->number);
    case JSON_STRING:
        return str_eq(x->string, y->string);
    case JSON_ARRAY:
        if (x->item_count != y->item_count) return false;
        for (u32 i = 0; i < x->item_count; i++) {
            if (!same(x->items[i], y->items[i])) return false;
        }
        return true;
    case JSON_OBJECT:
        if (x->member_count != y->member_count) return false;
        for (u32 i = 0; i < x->member_count; i++) {
            if (!str_eq(x->members[i].key, y->members[i].key)) return false;
            if (!same(x->members[i].value, y->members[i].value)) return false;
        }
        return true;
    }
    return false;
}

// Strings are valid UTF-8 and nesting respects the limit.
static void check_value(const JsonValue *v, u32 depth) {
    ASSERT(depth <= JSON_MAX_DEPTH);
    if (v->type == JSON_NUMBER) ASSERT(isfinite(v->number));
    if (v->type == JSON_STRING) ASSERT(utf8_valid(v->string));
    if (v->type == JSON_ARRAY) {
        for (u32 i = 0; i < v->item_count; i++) check_value(v->items[i], depth + 1);
    }
    if (v->type == JSON_OBJECT) {
        for (u32 i = 0; i < v->member_count; i++) {
            ASSERT(utf8_valid(v->members[i].key));
            check_value(v->members[i].value, depth + 1);
        }
    }
}

static void write_value(const JsonValue *v, ByteBuf *out) {
    array_clear(out);
    JsonWriter w = json_writer(out);
    json_write_value(&w, v);
    ASSERT(w.depth == 0);
}

// Returns whether text parsed.
static bool check_text(Str text) {
    Arena *arena = arena_new(0);
    Str error = {0};
    JsonValue *first = json_parse(arena, text, &error);
    if (!first) {
        ASSERT(str_starts_with(error, S("line ")));
        arena_free(arena);
        return false;
    }
    ASSERT(error.len == 0);
    check_value(first, 0);
    ByteBuf out = {0}, again = {0};
    write_value(first, &out);
    Str written = {(const char *)out.items, out.len};
    ASSERT(utf8_valid(written));
    JsonValue *second = json_parse(arena, written, &error);
    ASSERT(second);
    ASSERT(same(first, second));
    // Compact output is a fixed point of parse -> write.
    write_value(second, &again);
    ASSERT(str_eq(written, (Str){(const char *)again.items, again.len}));
    array_free(&out);
    array_free(&again);
    arena_free(arena);
    return true;
}

// Random bytes almost never get past the first token, so the same input is
// also read as a sequence of JSON fragments.
static const char *const TOKENS[] = {
    "{",
    "}",
    "[",
    "]",
    ",",
    ":",
    "\"",
    "\"",
    "\"a\"",
    "\"k\":",
    "true",
    "false",
    "null",
    "0",
    "1",
    "-",
    "12",
    ".5",
    "e",
    "E+3",
    "e-400",
    "e999",
    " ",
    "\n",
    "//",
    "/*",
    "*/",
    "\\",
    "\\u",
    "\\n",
    "\\\"",
    "d83d",
    "DE00",
    "00e9",
    "0000",
    "x",
    "\xC3\xA9",
    "\xF0\x9F\x98\x80",
    "\xFF",
    "\t",
    "[[[[",
    "]]]]",
    "{\"a\":",
    "\"\\ud83d\\ude00\"",
    "-0",
    "1.5e10",
    "9007199254740993",
    "[],",
};

static void from_tokens(const u8 *data, usize size, ByteBuf *out) {
    for (usize i = 0; i < size; i++) {
        const char *token = TOKENS[data[i] % ARRAY_LEN(TOKENS)];
        array_append(out, (const u8 *)token, strlen(token));
    }
}

// Drives the writer with the input as commands. The result is valid JSON by
// construction, so it must parse.
static void from_writer(const u8 *data, usize size, ByteBuf *out) {
    enum { MAX_OPEN = 200 };
    bool in_object[MAX_OPEN + 1];
    u32 open = 0;
    JsonWriter w = json_writer(out);
    json_begin_array(&w);
    in_object[open++] = false;
    for (usize i = 0; i < size;) {
        u8 command = data[i++] % 12;
        if (command == 2) {
            if (open > 1) in_object[--open] ? json_end_object(&w) : json_end_array(&w);
            continue;
        }
        // Up to 8 payload bytes follow every command but "end".
        u8 payload[9] = {0};
        usize take = MIN((usize)8, size - i);
        take = take ? data[i] % (take + 1) : 0;
        memcpy(payload, data + i, take);
        i += take;
        if (in_object[open - 1]) {
            // json_key takes a C string: stop at the first zero byte.
            for (usize k = 0; k < take; k++) payload[k] = payload[k] ? payload[k] : 'k';
            json_key(&w, (const char *)payload);
        }
        f64 number;
        memcpy(&number, payload, sizeof number);
        switch (command) {
        case 0:
        case 1:
            if (open < MAX_OPEN) {
                command == 0 ? json_begin_object(&w) : json_begin_array(&w);
                in_object[open++] = command == 0;
            } else {
                json_write_null(&w);
            }
            break;
        case 3:
        case 4:
            json_write_str(&w, (Str){(const char *)payload, take});
            break;
        case 5:
            json_write_int(&w, (i64)(payload[0] * 0x0101010101010101ull) - payload[1]);
            break;
        case 6:
            json_write_num(&w, number);
            break; // any bit pattern, NaN included
        case 7:
            json_write_num(&w, ((f64)payload[0] - 128) / (f64)(payload[1] + 1));
            break;
        case 8:
            json_write_bool(&w, payload[0] & 1);
            break;
        case 9:
            json_write_null(&w);
            break;
        case 10:
            json_write_raw(&w, S("[1,{\"r\":null}]"));
            break;
        default:
            json_write_num(&w, (f64)(i8)payload[0]);
            break;
        }
    }
    while (open > 0) in_object[--open] ? json_end_object(&w) : json_end_array(&w);
    ASSERT(w.depth == 0);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    check_text((Str){(const char *)data, size});

    ByteBuf text = {0};
    from_tokens(data, size, &text);
    check_text((Str){(const char *)text.items, text.len});

    array_clear(&text);
    from_writer(data, size, &text);
    ASSERT(check_text((Str){(const char *)text.items, text.len}));
    array_free(&text);
    return 0;
}
