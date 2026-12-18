// jsonc_set and jsonc_find on arbitrary text and paths: they never crash, a change never leaves
// the text unparsable, a value set is the one a reader then finds at its path, a key removed is
// gone, and jsonc_find points at the key of what was set.
#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/jsonc_edit.h"

#include <string.h>

static const char *const KEYS[] = {"a", "b", "c", "k", "a\"b", "\xC3\xA9"};
static const char *const VALUES[] = {
    "", "1", "true", "null", "\"s\"", "\"}{//\"", "[1, \"x\"]", "{\"a\": {}}", "-2.5e3",
};

// Pieces of hand-written JSON with comments, so that most inputs parse.
static const char *const TOKENS[] = {
    "{",     "}",           "[",        "]",        ",",          ":",       "\"a\"",
    "\"b\"", "\"c\":",      "\"k\": ",  "1",        "true",       "null",    " ",
    "\n",    "\r\n",        "\t",       "    ",     "// c\n",     "/* d */", "/*\n*/",
    "\"}\"", "\"//\"",      "\"a\": {", "\"b\": [", "{\"c\": 1}", ",\n",     "\xEF\xBB\xBF",
    "x",     "\"\\u0061\"",
};

static bool same(const JsonValue *x, const JsonValue *y) {
    if (!x || !y || x->type != y->type) return false;
    switch (x->type) {
    case JSON_NULL:
        return true;
    case JSON_BOOL:
        return x->boolean == y->boolean;
    case JSON_NUMBER:
        return x->number == y->number;
    case JSON_STRING:
        return str_eq(x->string, y->string);
    case JSON_ARRAY:
        if (x->item_count != y->item_count) return false;
        for (u32 i = 0; i < x->item_count; i++)
            if (!same(x->items[i], y->items[i])) return false;
        return true;
    case JSON_OBJECT:
        if (x->member_count != y->member_count) return false;
        for (u32 i = 0; i < x->member_count; i++)
            if (!str_eq(x->members[i].key, y->members[i].key) ||
                !same(x->members[i].value, y->members[i].value))
                return false;
        return true;
    }
    return false;
}

// What a reader finds at the path: the last member of each name, as json_get does.
static const JsonValue *at(const JsonValue *v, const Str *path, u32 n) {
    for (u32 i = 0; i < n && v; i++) {
        if (v->type != JSON_OBJECT) return NULL;
        const JsonValue *found = NULL;
        for (u32 m = 0; m < v->member_count; m++)
            if (str_eq(v->members[m].key, path[i])) found = v->members[m].value;
        v = found;
    }
    return v;
}

static void check(Str text, const u8 *data, usize size) {
    Arena *arena = arena_new(0);
    Str path[4];
    u32 n = 1 + (size ? data[0] % 3 : 0);
    for (u32 i = 0; i < n; i++)
        path[i] = str_from_cstr(KEYS[(i + 1 < size ? data[i + 1] : i) % ARRAY_LEN(KEYS)]);
    Str value = str_from_cstr(VALUES[(size > 4 ? data[4] : 0) % ARRAY_LEN(VALUES)]);
    Str out = {0}, error = {0};
    JsonValue *before = json_parse(arena, text, NULL);
    if (jsonc_set(text, path, n, value, arena, &out, &error)) {
        JsonValue *after = json_parse(arena, out, NULL);
        // Removing from a text of blanks and comments leaves it as it was, with no object.
        if (!value.len && !before) {
            ASSERT(str_eq(out, text));
            arena_free(arena);
            return;
        }
        ASSERT(after && after->type == JSON_OBJECT);
        if (value.len)
            ASSERT(same(at(after, path, n), json_parse(arena, value, NULL)));
        else
            ASSERT(!at(after, path, n));
        // jsonc_find names the member just set, at the opening quote of its key.
        u32 key_at, depth;
        bool found = jsonc_find(out, path, n, &key_at, &depth);
        ASSERT(found == (value.len > 0));
        ASSERT(key_at < out.len && depth <= n);
        if (found) ASSERT(out.ptr[key_at] == '"' && depth == n);
    } else {
        // Refused only when there is no object to write into.
        ASSERT(error.len);
        ASSERT(!out.len);
        bool blocked = false;
        const JsonValue *v = before;
        for (u32 i = 0; v && i + 1 < n; i++) {
            v = at(v, path + i, 1);
            blocked = blocked || (v && v->type != JSON_OBJECT);
        }
        ASSERT(!before || before->type != JSON_OBJECT || blocked);
    }
    arena_free(arena);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    check((Str){(const char *)data, size}, data, size);
    ByteBuf text = {0};
    for (usize i = 5; i < size; i++) {
        const char *token = TOKENS[data[i] % ARRAY_LEN(TOKENS)];
        array_append(&text, (const u8 *)token, strlen(token));
    }
    check((Str){(const char *)text.items, text.len}, data, size);
    array_free(&text);
    return 0;
}
