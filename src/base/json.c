#include "base/json.h"

#include "base/utf8.h"

#include <math.h>
#include <stdio.h>

// ---------------------------------------------------------------------------
// Reader

typedef struct Parser {
    Arena *arena;
    Str text;
    usize pos;
    u32 depth;
    // First error only: later ones are consequences of it.
    const char *error;
    usize error_pos;
    // Items and members of the containers being parsed. Each container copies
    // its slice into the arena when it closes, so the arena holds no garbage
    // from growing arrays.
    Array(JsonValue *) items;
    Array(JsonMember) members;
    ByteBuf scratch;
} Parser;

static JsonValue *parse_value(Parser *p);

static JsonValue *fail_at(Parser *p, usize pos, const char *msg) {
    if (!p->error) {
        p->error = msg;
        p->error_pos = pos;
    }
    return NULL;
}

static JsonValue *fail(Parser *p, const char *msg) {
    return fail_at(p, p->pos, msg);
}

static bool at_end(const Parser *p) {
    return p->pos >= p->text.len;
}

static char peek(const Parser *p) {
    return at_end(p) ? '\0' : p->text.ptr[p->pos];
}

// Skips whitespace and comments. Returns false on an unterminated comment.
static bool skip_space(Parser *p) {
    const char *s = p->text.ptr;
    usize n = p->text.len;
    while (p->pos < n) {
        char c = s[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            p->pos++;
        } else if (c == '/' && p->pos + 1 < n && s[p->pos + 1] == '/') {
            while (p->pos < n && s[p->pos] != '\n') p->pos++;
        } else if (c == '/' && p->pos + 1 < n && s[p->pos + 1] == '*') {
            usize i = p->pos + 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) i++;
            if (i + 1 >= n) {
                fail(p, "unterminated comment");
                return false;
            }
            p->pos = i + 2;
        } else {
            break;
        }
    }
    return true;
}

static JsonValue *new_value(Parser *p, JsonType type) {
    JsonValue *v = arena_alloc(p->arena, JsonValue);
    v->type = type;
    return v;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Reads the four hex digits of a \uXXXX escape at s[i..]; -1 when malformed.
static i32 hex4(Str s, usize i) {
    if (i + 4 > s.len) return -1;
    i32 cp = 0;
    for (usize k = 0; k < 4; k++) {
        int h = hex_digit(s.ptr[i + k]);
        if (h < 0) return -1;
        cp = cp << 4 | h;
    }
    return cp;
}

// Parses a string token starting at the opening quote into an arena string.
static bool parse_string(Parser *p, Str *out) {
    const char *s = p->text.ptr;
    usize n = p->text.len;
    usize start = p->pos + 1, end = start;
    bool escapes = false;
    for (;; end++) {
        if (end >= n) return fail_at(p, p->pos, "unterminated string"), false;
        u8 c = (u8)s[end];
        if (c == '"') break;
        if (c < 0x20) return fail_at(p, end, "control character in string"), false;
        if (c == '\\') {
            escapes = true;
            end++; // whatever follows cannot close the string
        }
    }
    Str raw = {s + start, end - start};
    p->pos = end + 1;
    if (!escapes) {
        *out = str_dup(p->arena, raw);
        return true;
    }
    // Every escape is at least as long as the bytes it stands for.
    char *dst = arena_push(p->arena, raw.len + 1, 1);
    usize len = 0;
    for (usize i = 0; i < raw.len;) {
        char c = raw.ptr[i];
        if (c != '\\') {
            dst[len++] = c;
            i++;
            continue;
        }
        usize esc = start + i;
        char e = raw.ptr[i + 1]; // in range: the scan above skipped it
        i += 2;
        switch (e) {
        case '"':
            dst[len++] = '"';
            break;
        case '\\':
            dst[len++] = '\\';
            break;
        case '/':
            dst[len++] = '/';
            break;
        case 'b':
            dst[len++] = '\b';
            break;
        case 'f':
            dst[len++] = '\f';
            break;
        case 'n':
            dst[len++] = '\n';
            break;
        case 'r':
            dst[len++] = '\r';
            break;
        case 't':
            dst[len++] = '\t';
            break;
        case 'u': {
            i32 cp = hex4(raw, i);
            if (cp < 0) return fail_at(p, esc, "invalid \\u escape"), false;
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                // A high surrogate only counts with a low one right behind it.
                i32 lo = -1;
                if (i + 1 < raw.len && raw.ptr[i] == '\\' && raw.ptr[i + 1] == 'u')
                    lo = hex4(raw, i + 2);
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                } else {
                    cp = UTF8_REPLACEMENT;
                }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                cp = UTF8_REPLACEMENT;
            }
            len += utf8_encode((u32)cp, (u8 *)dst + len);
            break;
        }
        default:
            return fail_at(p, esc, "invalid escape"), false;
        }
    }
    ASSERT(len <= raw.len);
    dst[len] = 0;
    *out = (Str){dst, len};
    return true;
}

static JsonValue *parse_number(Parser *p) {
    const char *s = p->text.ptr;
    usize n = p->text.len, start = p->pos, i = start;
    if (i < n && s[i] == '-') i++;
    if (i >= n || !is_digit(s[i])) return fail_at(p, start, "invalid number");
    if (s[i] == '0') {
        i++;
        if (i < n && is_digit(s[i])) return fail_at(p, start, "invalid number");
    } else {
        while (i < n && is_digit(s[i])) i++;
    }
    if (i < n && s[i] == '.') {
        i++;
        if (i >= n || !is_digit(s[i])) return fail_at(p, start, "invalid number");
        while (i < n && is_digit(s[i])) i++;
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < n && (s[i] == '+' || s[i] == '-')) i++;
        if (i >= n || !is_digit(s[i])) return fail_at(p, start, "invalid number");
        while (i < n && is_digit(s[i])) i++;
    }
    // strtod needs a terminator, and the text has none.
    array_clear(&p->scratch);
    array_append(&p->scratch, (const u8 *)s + start, i - start);
    array_push(&p->scratch, 0);
    f64 number = strtod((const char *)p->scratch.items, NULL);
    // Infinity cannot be written back as a number, so refuse it here.
    if (!isfinite(number)) return fail_at(p, start, "number out of range");
    p->pos = i;
    JsonValue *v = new_value(p, JSON_NUMBER);
    v->number = number;
    return v;
}

static bool eat_word(Parser *p, const char *word) {
    usize len = strlen(word);
    if (p->text.len - p->pos < len || memcmp(p->text.ptr + p->pos, word, len) != 0) return false;
    p->pos += len;
    return true;
}

static JsonValue *parse_array(Parser *p) {
    usize base = p->items.len;
    p->pos++; // '['
    for (;;) {
        if (!skip_space(p)) return NULL;
        if (peek(p) == ']') break; // empty, or after a trailing comma
        JsonValue *item = parse_value(p);
        if (!item) return NULL;
        array_push(&p->items, item);
        if (!skip_space(p)) return NULL;
        if (peek(p) == ',') {
            p->pos++;
        } else if (peek(p) != ']') {
            return fail(p, "expected ',' or ']'");
        }
    }
    p->pos++;
    usize count = p->items.len - base;
    JsonValue *v = new_value(p, JSON_ARRAY);
    v->item_count = (u32)count;
    if (count) {
        v->items = arena_alloc_n(p->arena, JsonValue *, count);
        memcpy(v->items, p->items.items + base, count * sizeof *v->items);
    }
    p->items.len = base;
    return v;
}

static JsonValue *parse_object(Parser *p) {
    usize base = p->members.len;
    p->pos++; // '{'
    for (;;) {
        if (!skip_space(p)) return NULL;
        if (peek(p) == '}') break;
        if (peek(p) != '"') return fail(p, "expected string key");
        JsonMember member = {0};
        if (!parse_string(p, &member.key)) return NULL;
        if (!skip_space(p)) return NULL;
        if (peek(p) != ':') return fail(p, "expected ':'");
        p->pos++;
        if (!skip_space(p)) return NULL;
        member.value = parse_value(p);
        if (!member.value) return NULL;
        array_push(&p->members, member);
        if (!skip_space(p)) return NULL;
        if (peek(p) == ',') {
            p->pos++;
        } else if (peek(p) != '}') {
            return fail(p, "expected ',' or '}'");
        }
    }
    p->pos++;
    usize count = p->members.len - base;
    JsonValue *v = new_value(p, JSON_OBJECT);
    v->member_count = (u32)count;
    if (count) {
        v->members = arena_alloc_n(p->arena, JsonMember, count);
        memcpy(v->members, p->members.items + base, count * sizeof *v->members);
    }
    p->members.len = base;
    return v;
}

// Expects p->pos at the first character of a value (space already skipped).
static JsonValue *parse_value(Parser *p) {
    char c = peek(p);
    if (c == '{' || c == '[') {
        // The limit keeps this recursion, and every later walk over the
        // result, within a known stack budget whatever the input.
        if (p->depth >= JSON_MAX_DEPTH) return fail(p, "nesting too deep");
        p->depth++;
        JsonValue *v = c == '{' ? parse_object(p) : parse_array(p);
        p->depth--;
        return v;
    }
    if (c == '"') {
        Str string;
        if (!parse_string(p, &string)) return NULL;
        JsonValue *v = new_value(p, JSON_STRING);
        v->string = string;
        return v;
    }
    if (c == '-' || is_digit(c)) return parse_number(p);
    if (eat_word(p, "true") || eat_word(p, "false")) {
        JsonValue *v = new_value(p, JSON_BOOL);
        v->boolean = c == 't';
        return v;
    }
    if (eat_word(p, "null")) return new_value(p, JSON_NULL);
    return fail(p, "expected value");
}

static Str describe_error(Arena *arena, Str text, usize pos, const char *msg) {
    pos = MIN(pos, text.len);
    u32 line = 1, column = 1;
    for (usize i = 0; i < pos; i++) {
        if (text.ptr[i] == '\n') {
            line++;
            column = 1;
        } else if (utf8_is_boundary((u8)text.ptr[i])) {
            column++; // columns count code points, not bytes
        }
    }
    return str_fmt(arena, "line %u, column %u: %s", line, column, msg);
}

JsonValue *json_parse(Arena *arena, Str text, Str *error) {
    if (error) *error = (Str){0};
    // Counts are u32; no real document comes close.
    ASSERT(text.len < UINT32_MAX);
    Parser p = {.arena = arena, .text = text};
    ArenaMark mark = arena_mark(arena);
    JsonValue *root = NULL;
    // Validating once up front means strings can be copied without checks.
    usize valid = utf8_valid_prefix(text);
    if (valid < text.len) {
        fail_at(&p, valid, "invalid UTF-8");
    } else {
        if (str_starts_with(text, S("\xEF\xBB\xBF"))) p.pos = 3; // BOM from Windows editors
        if (skip_space(&p)) root = parse_value(&p);
        if (root && skip_space(&p) && !at_end(&p)) fail(&p, "unexpected data after value");
    }
    array_free(&p.items);
    array_free(&p.members);
    array_free(&p.scratch);
    if (p.error) {
        // Drop the partial tree before allocating the message.
        arena_reset_to(mark);
        if (error) *error = describe_error(arena, text, p.error_pos, p.error);
        return NULL;
    }
    ASSERT(root);
    return root;
}

// ---------------------------------------------------------------------------
// Lookups

static JsonValue *find_member(const JsonValue *v, Str key) {
    if (!v || v->type != JSON_OBJECT) return NULL;
    // Backwards, so a repeated key resolves to its last occurrence.
    for (u32 i = v->member_count; i-- > 0;) {
        if (str_eq(v->members[i].key, key)) return v->members[i].value;
    }
    return NULL;
}

JsonValue *json_get(const JsonValue *v, const char *key) {
    return find_member(v, str_from_cstr(key));
}

JsonValue *json_at(const JsonValue *v, u32 index) {
    if (!v || v->type != JSON_ARRAY || index >= v->item_count) return NULL;
    return v->items[index];
}

Str json_str(const JsonValue *v, Str fallback) {
    return v && v->type == JSON_STRING ? v->string : fallback;
}

f64 json_num(const JsonValue *v, f64 fallback) {
    return v && v->type == JSON_NUMBER ? v->number : fallback;
}

i64 json_int(const JsonValue *v, i64 fallback) {
    if (!v || v->type != JSON_NUMBER) return fallback;
    // Converting an out-of-range double is undefined, so saturate first.
    if (v->number >= 9223372036854775808.0) return INT64_MAX;
    if (v->number <= -9223372036854775808.0) return INT64_MIN;
    if (isnan(v->number)) return fallback;
    return (i64)v->number;
}

bool json_bool(const JsonValue *v, bool fallback) {
    return v && v->type == JSON_BOOL ? v->boolean : fallback;
}

JsonValue *json_path(const JsonValue *v, const char *dotted) {
    Str path = str_from_cstr(dotted);
    JsonValue *cur = (JsonValue *)v;
    while (cur) {
        usize dot = str_find_char(path, '.');
        if (dot == STR_NPOS) return find_member(cur, path);
        cur = find_member(cur, str_sub(path, 0, dot));
        path = str_sub(path, dot + 1, path.len);
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// Writer

static void put(JsonWriter *w, const char *bytes, usize len) {
    array_append(w->out, (const u8 *)bytes, len);
}

static void put_cstr(JsonWriter *w, const char *cstr) {
    put(w, cstr, strlen(cstr));
}

// A new line indented to `depth`, when the writer is pretty.
static void new_line(JsonWriter *w, u32 depth) {
    if (!w->indent) return;
    put(w, "\n", 1);
    for (u32 i = 0; i < depth * w->indent; i++) put(w, " ", 1);
}

// Emits the separator a value needs at the current position.
static void before_value(JsonWriter *w) {
    if (w->after_key) {
        w->after_key = false; // the key already wrote the comma
    } else {
        if (w->need_comma) put(w, ",", 1);
        if (w->depth) new_line(w, w->depth);
    }
    w->need_comma = true;
}

static void put_string(JsonWriter *w, Str s) {
    static const char hex[] = "0123456789abcdef";
    put(w, "\"", 1);
    usize run = 0; // start of the bytes not yet copied
    for (usize i = 0; i < s.len;) {
        u8 c = (u8)s.ptr[i];
        const char *esc = NULL;
        char buf[8];
        usize step = 1;
        if (c == '"') {
            esc = "\\\"";
        } else if (c == '\\') {
            esc = "\\\\";
        } else if (c == '\n') {
            esc = "\\n";
        } else if (c == '\r') {
            esc = "\\r";
        } else if (c == '\t') {
            esc = "\\t";
        } else if (c < 0x20) {
            memcpy(buf, "\\u00", 4);
            buf[4] = hex[c >> 4];
            buf[5] = hex[c & 15];
            buf[6] = 0;
            esc = buf;
        } else if (c >= 0x80) {
            u32 cp;
            bool valid;
            step = utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, &valid);
            if (!valid) esc = "\xEF\xBF\xBD"; // the output must be valid UTF-8
        }
        if (esc) {
            if (i > run) put(w, s.ptr + run, i - run);
            put_cstr(w, esc);
            run = i + step;
        }
        i += step;
    }
    if (s.len > run) put(w, s.ptr + run, s.len - run);
    put(w, "\"", 1);
}

JsonWriter json_writer(ByteBuf *out) {
    return (JsonWriter){.out = out};
}

JsonWriter json_writer_pretty(ByteBuf *out, u32 indent) {
    return (JsonWriter){.out = out, .indent = indent};
}

static void begin(JsonWriter *w, const char *open) {
    before_value(w);
    put(w, open, 1);
    w->depth++;
    w->need_comma = false;
}

static void end(JsonWriter *w, const char *close) {
    ASSERT(w->depth > 0 && !w->after_key);
    w->depth--;
    if (w->need_comma) new_line(w, w->depth); // an empty one closes on its line
    put(w, close, 1);
    w->need_comma = true;
}

void json_begin_object(JsonWriter *w) {
    begin(w, "{");
}

void json_end_object(JsonWriter *w) {
    end(w, "}");
}

void json_begin_array(JsonWriter *w) {
    begin(w, "[");
}

void json_end_array(JsonWriter *w) {
    end(w, "]");
}

static void write_key(JsonWriter *w, Str key) {
    ASSERT(w->depth > 0 && !w->after_key);
    if (w->need_comma) put(w, ",", 1);
    new_line(w, w->depth);
    put_string(w, key);
    put(w, ":", 1);
    if (w->indent) put(w, " ", 1);
    w->after_key = true;
}

void json_key(JsonWriter *w, const char *key) {
    write_key(w, str_from_cstr(key));
}

void json_write_str(JsonWriter *w, Str s) {
    before_value(w);
    put_string(w, s);
}

void json_write_int(JsonWriter *w, i64 n) {
    char buf[32];
    int len = snprintf(buf, sizeof buf, "%lld", (long long)n);
    before_value(w);
    put(w, buf, (usize)len);
}

void json_write_num(JsonWriter *w, f64 n) {
    before_value(w);
    if (!isfinite(n)) {
        put_cstr(w, "null"); // JSON has no spelling for these
        return;
    }
    char buf[40];
    int len;
    if (n == 0) {
        // Keep the sign so a round trip gives back the same bits.
        len = snprintf(buf, sizeof buf, "%s", signbit(n) ? "-0" : "0");
    } else if (fabs(n) < 1e15 && n == (f64)(i64)n) {
        len = snprintf(buf, sizeof buf, "%lld", (long long)n);
    } else {
        // Shortest form that reads back exactly: 0.1 rather than
        // 0.10000000000000001. 17 significant digits always suffice.
        for (int digits = 15;; digits++) {
            len = snprintf(buf, sizeof buf, "%.*g", digits, n);
            if (digits == 17 || strtod(buf, NULL) == n) break;
        }
    }
    put(w, buf, (usize)len);
}

void json_write_bool(JsonWriter *w, bool b) {
    before_value(w);
    put_cstr(w, b ? "true" : "false");
}

void json_write_null(JsonWriter *w) {
    before_value(w);
    put_cstr(w, "null");
}

void json_write_raw(JsonWriter *w, Str json) {
    before_value(w);
    if (json.len) put(w, json.ptr, json.len);
}

// Recursion is bounded by JSON_MAX_DEPTH for anything json_parse produced.
void json_write_value(JsonWriter *w, const JsonValue *v) {
    if (!v) {
        json_write_null(w);
        return;
    }
    switch (v->type) {
    case JSON_NULL:
        json_write_null(w);
        break;
    case JSON_BOOL:
        json_write_bool(w, v->boolean);
        break;
    case JSON_NUMBER:
        json_write_num(w, v->number);
        break;
    case JSON_STRING:
        json_write_str(w, v->string);
        break;
    case JSON_ARRAY:
        json_begin_array(w);
        for (u32 i = 0; i < v->item_count; i++) json_write_value(w, v->items[i]);
        json_end_array(w);
        break;
    case JSON_OBJECT:
        json_begin_object(w);
        for (u32 i = 0; i < v->member_count; i++) {
            write_key(w, v->members[i].key);
            json_write_value(w, v->members[i].value);
        }
        json_end_object(w);
        break;
    }
}
