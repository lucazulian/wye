// base/json: JSON reader and writer, for hand-written config files (settings,
// keymaps, themes) and for JSON-RPC (LSP, DAP, MCP).
#ifndef WYE_JSON_H
#define WYE_JSON_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// Arrays and objects may nest this deep; anything deeper is a parse error, so
// recursion over a parsed value is always bounded.
#define JSON_MAX_DEPTH 256

typedef enum JsonType {
    JSON_NULL,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} JsonType;

typedef struct JsonValue JsonValue;

typedef struct JsonMember {
    Str key;
    JsonValue *value;
} JsonMember;

struct JsonValue {
    JsonType type;
    bool boolean;
    f64 number;
    Str string;        // unescaped, valid UTF-8, arena-owned
    JsonValue **items; // arrays
    u32 item_count;
    JsonMember *members; // objects, in source order
    u32 member_count;
};

// Parses text into values allocated in arena. Returns NULL on error and sets
// *error (may be NULL) to an arena string like "line 3, column 7: expected ':'"
// (columns count code points). On success *error is left empty.
//
// Strict JSON, plus relaxations for hand-written config files: // and /* */
// comments, trailing commas and a leading byte order mark. Nesting deeper than
// JSON_MAX_DEPTH is an error, and so are invalid UTF-8 and numbers too large
// for a double. \uXXXX escapes including surrogate pairs are decoded; lone
// surrogates become U+FFFD.
JsonValue *json_parse(Arena *arena, Str text, Str *error);

// Lookups return NULL / the fallback when the value is missing or of another
// type. `v` may be NULL, so lookups chain without checks.
// Object member; when a key is repeated the last one wins.
JsonValue *json_get(const JsonValue *v, const char *key);
// Array item.
JsonValue *json_at(const JsonValue *v, u32 index);
Str json_str(const JsonValue *v, Str fallback);
f64 json_num(const JsonValue *v, f64 fallback);
// Truncates toward zero and saturates at the i64 range.
i64 json_int(const JsonValue *v, i64 fallback);
bool json_bool(const JsonValue *v, bool fallback);
// Path lookup through nested objects:
//   json_path(v, "capabilities.textDocumentSync.change")
JsonValue *json_path(const JsonValue *v, const char *dotted);

// Writer: appends JSON to a ByteBuf. It tracks where it is itself, so
// commas and colons are emitted automatically.
typedef struct JsonWriter {
    ByteBuf *out;
    u32 depth;
    u32 indent;      // spaces per level, each member on its own line; 0 for compact JSON
    bool need_comma; // a value was written at this level
    bool after_key;  // the next value belongs to the key just written
} JsonWriter;

// Compact JSON, for protocols and files only programs read.
JsonWriter json_writer(ByteBuf *out);
// JSON for people: each member and item on a line of its own, `indent` spaces per level.
JsonWriter json_writer_pretty(ByteBuf *out, u32 indent);
void json_begin_object(JsonWriter *w);
void json_end_object(JsonWriter *w);
void json_begin_array(JsonWriter *w);
void json_end_array(JsonWriter *w);
void json_key(JsonWriter *w, const char *key);
// Escapes ", \ and control characters; invalid UTF-8 bytes become U+FFFD.
void json_write_str(JsonWriter *w, Str s);
void json_write_int(JsonWriter *w, i64 n);
// Integers print without a fraction; NaN and infinities print as null.
void json_write_num(JsonWriter *w, f64 n);
void json_write_bool(JsonWriter *w, bool b);
void json_write_null(JsonWriter *w);
// Already-encoded JSON, copied as is.
void json_write_raw(JsonWriter *w, Str json);
// Serialises a parsed value (for round trips and forwarding); NULL writes null.
void json_write_value(JsonWriter *w, const JsonValue *v);

#endif
