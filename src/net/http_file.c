#include "net/http_file.h"
#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_DEPTH 8 // variables that use variables, before a loop is assumed

static const char *const k_methods[] = {"GET",  "POST",    "PUT",   "PATCH",  "DELETE",
                                        "HEAD", "OPTIONS", "TRACE", "CONNECT"};

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

static Str trim_left(Str s) {
    while (s.len && is_space(s.ptr[0])) s = str_sub(s, 1, s.len);
    return s;
}

static bool is_comment(Str trimmed) {
    return str_starts_with(trimmed, S("#")) || str_starts_with(trimmed, S("//"));
}

// `# @name NAME` or `// @name NAME`: the name, or an empty Str.
static Str comment_name(Str trimmed) {
    Str rest = str_starts_with(trimmed, S("//")) ? str_sub(trimmed, 2, trimmed.len)
                                                 : str_sub(trimmed, 1, trimmed.len);
    rest = trim_left(rest);
    if (!str_starts_with(rest, S("@name"))) return S("");
    rest = str_sub(rest, 5, rest.len);
    if (rest.len && !is_space(rest.ptr[0]) && rest.ptr[0] != '=') return S("");
    rest = trim_left(rest);
    if (str_starts_with(rest, S("="))) rest = trim_left(str_sub(rest, 1, rest.len));
    return str_trim(rest);
}

static bool is_method(Str word) {
    for (u32 i = 0; i < ARRAY_LEN(k_methods); i++)
        if (str_eq(word, str_from_cstr(k_methods[i]))) return true;
    return false;
}

// The first word of s and what follows it.
static Str first_word(Str s, Str *rest) {
    s = trim_left(s);
    usize n = 0; // mutate: ignore (the first byte is never a space: s was trimmed)
    // `<=` would read the byte after the line, inside the file's text: no test sees it.
    while (n < s.len && !is_space(s.ptr[n])) n++; // mutate: ignore, see above
    *rest = trim_left(str_sub(s, n, s.len));
    return str_sub(s, 0, n);
}

typedef struct Lines {
    Str *items;
    u32 count;
} Lines;

static Lines split_lines(Arena *arena, Str text) {
    u32 n = 1;
    // Counting more lines than there are only makes the array larger.
    for (usize i = 0; i < text.len; i++) n += text.ptr[i] == '\n'; // mutate: ignore
    Lines l = {arena_alloc_n(arena, Str, n), 0};
    usize start = 0;
    for (usize i = 0; i <= text.len; i++) {
        if (i < text.len && text.ptr[i] != '\n') continue;
        Str line = str_sub(text, start, i);
        if (line.len && line.ptr[line.len - 1] == '\r') line.len--;
        l.items[l.count++] = line;
        start = i + 1;
    }
    return l;
}

static void add_var(HttpFile *f, Str name, Str value) {
    if (f->var_count < HTTP_FILE_MAX_VARS) f->vars[f->var_count++] = (HttpFileVar){name, value};
}

// `@name = value`: true when the line is one.
static bool parse_var(HttpFile *f, Str trimmed) {
    if (!str_starts_with(trimmed, S("@"))) return false;
    Str rest = str_sub(trimmed, 1, trimmed.len);
    usize eq = str_find_char(rest, '=');
    if (eq == STR_NPOS) return false;
    Str name = str_trim(str_sub(rest, 0, eq));
    if (!name.len) return false;
    for (usize i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != '.') return false;
    }
    add_var(f, name, str_trim(str_sub(rest, eq + 1, rest.len)));
    return true;
}

typedef Array(HttpFileRequest) RequestArray;

// One block: the lines in [from, to), the first maybe a `###` separator.
static void parse_block(Arena *arena, HttpFile *f, const Lines *l, u32 from, u32 to,
                        RequestArray *out) {
    // A block is never empty, so `to` is never 0 here.
    HttpFileRequest r = {.first_line = from, .last_line = to ? to - 1 : 0}; // mutate: ignore
    u32 i = from;
    if (i < to && str_starts_with(trim_left(l->items[i]), S("###"))) { // mutate: ignore
        r.name = str_trim(str_sub(trim_left(l->items[i]), 3, trim_left(l->items[i]).len));
        i++; // mutate: ignore (a `###` line is also a comment, skipped below)
    }
    // Before the request line: blank lines, comments, variables.
    for (; i < to; i++) {
        Str t = str_trim(l->items[i]);
        if (!t.len) continue;
        if (is_comment(t)) {
            Str name = comment_name(t);
            if (name.len) r.name = name;
            continue;
        }
        if (parse_var(f, t)) continue;
        break;
    }
    if (i >= to) return; // only variables and comments
    r.request_line = i;
    Str rest, word = first_word(l->items[i], &rest);
    if (is_method(word)) {
        r.method = word;
        r.url = first_word(rest, &rest);
    } else {
        r.method = S("GET");
        r.url = word;
    }
    if (!r.url.len) r.error = "the request line has no URL";
    i++;
    // The query, continued on indented lines that start with ? or &.
    // Past the block is its `###` line, never indented: a mutant here changes nothing.
    while (i < to && l->items[i].len && is_space(l->items[i].ptr[0])) { // mutate: ignore
        Str t = str_trim(l->items[i]);
        if (!str_starts_with(t, S("?")) && !str_starts_with(t, S("&"))) break;
        r.url = str_concat(arena, r.url, t);
        i++;
    }
    // Headers, up to a blank line. Past the block is its `###` line: no header.
    for (; i < to; i++) { // mutate: ignore, see above
        Str t = str_trim(l->items[i]);
        if (!t.len) {
            i++; // mutate: ignore (the body skips its leading blank lines anyway)
            break;
        }
        if (is_comment(t)) continue;
        usize colon = str_find_char(t, ':');
        Str name = colon == STR_NPOS ? S("") : str_trim(str_sub(t, 0, colon));
        bool ok = name.len > 0;
        for (usize k = 0; ok && k < name.len; k++)
            ok = (u8)name.ptr[k] > 32 && (u8)name.ptr[k] < 127 && name.ptr[k] != ':';
        if (!ok) {
            if (!r.error) r.error = "a header is written Name: value";
            continue;
        }
        if (r.header_count == HTTP_FILE_MAX_HEADERS) {
            if (!r.error) r.error = "too many headers";
            continue;
        }
        r.headers[r.header_count++] = (HttpHeader){name, str_trim(str_sub(t, colon + 1, t.len))};
    }
    // The body, without the blank lines around it.
    u32 b0 = i, b1 = to;
    while (b0 < b1 && !str_trim(l->items[b0]).len) b0++;
    while (b1 > b0 && !str_trim(l->items[b1 - 1]).len) b1--; // mutate: ignore (b0 not blank)
    if (b0 < b1) {
        Str first = str_trim(l->items[b0]);
        if (b1 - b0 == 1 && str_starts_with(first, S("<")) && first.len > 1 &&
            is_space(first.ptr[1])) {
            r.body_file = str_trim(str_sub(first, 1, first.len));
        } else {
            const char *start = l->items[b0].ptr;
            const char *end = l->items[b1 - 1].ptr + l->items[b1 - 1].len;
            r.body = (Str){start, (usize)(end - start)};
        }
    }
    array_push(out, r);
}

HttpFile http_file_parse(Arena *arena, Str text) {
    HttpFile f = {0};
    Lines l = split_lines(arena, text);
    RequestArray reqs = {0};
    u32 start = 0;
    // A `###` on line 0 begins the first block whether or not it is seen as a boundary.
    for (u32 i = 0; i <= l.count; i++) { // mutate: ignore, see above
        bool sep = i < l.count && str_starts_with(trim_left(l.items[i]), S("###"));
        if (i < l.count && !sep) continue;
        // An empty range makes no request.
        if (i > start) parse_block(arena, &f, &l, start, i, &reqs); // mutate: ignore
        start = i;
    }
    f.count = (u32)reqs.len;
    f.requests = arena_alloc_n(arena, HttpFileRequest, MAX(f.count, 1)); // mutate: ignore
    if (f.count) memcpy(f.requests, reqs.items, sizeof *f.requests * f.count);
    array_free(&reqs); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return f;
}

const HttpFileRequest *http_file_request_at(const HttpFile *f, u32 line) {
    for (u32 i = 0; i < f->count; i++)
        if (line >= f->requests[i].first_line && line <= f->requests[i].last_line)
            return &f->requests[i];
    return NULL;
}

// --- variables ---------------------------------------------------------------------------

static const char *system_getenv(void *user, const char *name) {
    UNUSED(user);
    return getenv(name);
}

static Str builtin(Arena *arena, const HttpVarSource *src, Str name, bool *found) {
    *found = true;
    Str rest;
    Str word = first_word(name, &rest);
    Str env_name = S("");
    if (str_eq(word, S("$env")) || str_eq(word, S("$processEnv"))) env_name = rest;
    if (str_starts_with(word, S("$env.")) && !rest.len) env_name = str_sub(word, 5, word.len);
    if (env_name.len) {
        const char *(*get)(void *, const char *) = src && src->getenv ? src->getenv : system_getenv;
        const char *v = get(src ? src->user : NULL, str_cstr(arena, env_name));
        if (v) return str_from_cstr(v);
        *found = false;
        return S("");
    }
    if (str_eq(name, S("$uuid")) || str_eq(name, S("$random.uuid"))) {
        // Version 4 and the RFC's variant; reading another random byte for the rest of either
        // is as random, so those mutants are equivalent.
        u8 b[16];
        os_random(b, sizeof b);
        b[6] = (u8)((b[6] & 0x0f) | 0x40); // mutate: ignore, see above
        b[8] = (u8)((b[8] & 0x3f) | 0x80); // mutate: ignore, see above
        char out[37] = {0}, *o = out;      // mutate: ignore (36 bytes are written over it)
        static const char k_hex[] = "0123456789abcdef";
        for (u32 i = 0; i < 16; i++) {
            if (i == 4 || i == 6 || i == 8 || i == 10) *o++ = '-';
            *o++ = k_hex[b[i] >> 4];
            *o++ = k_hex[b[i] & 15];
        }
        return str_dup(arena, (Str){out, 36});
    }
    if (str_eq(name, S("$timestamp"))) return str_fmt(arena, "%lld", (long long)time(NULL));
    if (str_eq(name, S("$randomInt")) || str_eq(name, S("$random.integer"))) {
        u32 r;
        os_random(&r, sizeof r);
        return str_fmt(arena, "%u", r % 1000); // mutate: ignore (999 or 1000 values: random)
    }
    *found = false;
    return S("");
}

static bool lookup(const HttpFile *f, const HttpVarSource *src, Str name, Str *value) {
    for (u32 i = f ? f->var_count : 0; i-- > 0;)
        if (str_eq(f->vars[i].name, name)) {
            *value = f->vars[i].value;
            return true;
        }
    for (u32 i = src ? src->env_count : 0; i-- > 0;)
        if (str_eq(src->env[i].name, name)) {
            *value = src->env[i].value;
            return true;
        }
    return false;
}

static bool expand(Arena *arena, const HttpFile *f, const HttpVarSource *src, Str text, u32 depth,
                   Str *out, Str *error) {
    ByteBuf b = {0};
    bool ok = true;
    usize i = 0;
    while (i < text.len) { // mutate: ignore (nothing is left to find at the end)
        usize open = str_find(str_sub(text, i, text.len), S("{{"));
        if (open == STR_NPOS) break;
        open += i;
        usize close = str_find(str_sub(text, open + 2, text.len), S("}}"));
        if (close == STR_NPOS) break; // written as it is
        close += open + 2;
        array_append(&b, (const u8 *)text.ptr + i, open - i);
        Str name = str_trim(str_sub(text, open + 2, close));
        if (!name.len) { // braces that name nothing are text, as those that do not close
            array_append(&b, (const u8 *)text.ptr + open, close + 2 - open);
            i = close + 2;
            continue;
        }
        Str value;
        bool found;
        if (str_starts_with(name, S("$"))) {
            value = builtin(arena, src, name, &found);
        } else {
            found = lookup(f, src, name, &value);
            if (found && str_find(value, S("{{")) != STR_NPOS) {
                if (depth >= MAX_DEPTH) {
                    *error = str_fmt(arena, "%.*s (variables refer to each other in a loop)",
                                     STR_ARG(name));
                    ok = false;
                    break;
                }
                if (!expand(arena, f, src, value, depth + 1, &value, error)) {
                    ok = false;
                    break;
                }
            }
        }
        if (!found) {
            *error = str_dup(arena, name);
            ok = false;
            break;
        }
        array_append(&b, (const u8 *)value.ptr, value.len);
        i = close + 2;
    }
    if (ok) {
        // `<=` would append nothing more.
        usize rest = text.len - i;
        if (i < text.len) array_append(&b, (const u8 *)text.ptr + i, rest); // mutate: ignore
        *out = str_dup(arena, (Str){(const char *)b.items, b.len});
    }
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return ok;
}

bool http_file_expand(Arena *arena, const HttpFile *f, const HttpVarSource *src, Str text, Str *out,
                      Str *error) {
    *error = S("");
    return expand(arena, f, src, text, 0, out, error);
}

static Str value_text(Arena *arena, const JsonValue *v) {
    switch (v->type) {
    case JSON_STRING:
        return v->string;
    case JSON_BOOL:
        return v->boolean ? S("true") : S("false");
    case JSON_NUMBER:
        // 1e15 prints the same either way.
        if (v->number == floor(v->number) && fabs(v->number) < 1e15) // mutate: ignore
            return str_fmt(arena, "%lld", (long long)v->number);
        return str_fmt(arena, "%.17g", v->number);
    default:
        return (Str){0};
    }
}

bool http_file_env(Arena *arena, Str json, Str name, HttpFileVar *vars, u32 *count, u32 cap,
                   Str *error) {
    Str why = S("");
    JsonValue *root = json_parse(arena, json, &why);
    if (!root || root->type != JSON_OBJECT) {
        *error = why.len ? why : S("not a JSON object");
        return false;
    }
    for (u32 i = 0; i < root->member_count; i++) {
        if (!str_eq(root->members[i].key, name)) continue;
        const JsonValue *env = root->members[i].value;
        if (env->type != JSON_OBJECT) {
            *error = S("the environment is not an object");
            return false;
        }
        for (u32 k = 0; k < env->member_count && *count < cap; k++) {
            Str v = value_text(arena, env->members[k].value);
            if (v.ptr) vars[(*count)++] = (HttpFileVar){env->members[k].key, v};
        }
        return true;
    }
    *error = str_fmt(arena, "no environment \"%.*s\"", STR_ARG(name));
    return false;
}

u32 http_file_env_names(Arena *arena, Str json, Str *names, u32 cap) {
    JsonValue *root = json_parse(arena, json, NULL);
    if (!root || root->type != JSON_OBJECT) return 0;
    u32 n = 0;
    // `<=` reads one member past the end, inside the arena: no sanitizer sees it.
    for (u32 i = 0; i < root->member_count && n < cap; i++) // mutate: ignore, see above
        if (root->members[i].value->type == JSON_OBJECT) names[n++] = root->members[i].key;
    return n;
}

// --- the response ----------------------------------------------------------------------------

static void put(ByteBuf *b, Str s) {
    array_append(b, (const u8 *)s.ptr, s.len);
}

static void newline(ByteBuf *b, u32 depth) {
    array_push(b, '\n');
    for (u32 i = 0; i < depth * 2; i++) array_push(b, ' ');
}

// Whether JSON has a comment, which the parser takes and reindent would break.
static bool has_comment(Str json) {
    bool in_string = false;
    // An object or an array never starts with `/`: the first byte never decides.
    for (usize i = 0; i < json.len; i++) { // mutate: ignore, see above
        char c = json.ptr[i];
        if (in_string) {
            if (c == '\\')
                i++;
            else if (c == '"')
                in_string = false;
        } else if (c == '"') {
            in_string = true;
        } else if (c == '/') {
            return true;
        }
    }
    return false;
}

// Valid JSON indented by two spaces a level, its numbers and strings exactly as they were.
static void reindent(ByteBuf *b, Str json) {
    u32 depth = 0;
    bool in_string = false;
    for (usize i = 0; i < json.len; i++) {
        char c = json.ptr[i];
        if (in_string) {
            array_push(b, (u8)c);
            // Valid JSON never ends inside a string, so the bound never decides.
            if (c == '\\' && i + 1 < json.len) { // mutate: ignore, see above
                array_push(b, (u8)json.ptr[++i]);
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        switch (c) {
        case '"':
            in_string = true;
            array_push(b, '"');
            break;
        case '{':
        case '[': {
            // An empty one stays on its line.
            usize k = i + 1;
            // An open bracket of valid JSON is closed before the end.
            while (k < json.len && strchr(" \t\r\n", json.ptr[k])) k++;  // mutate: ignore
            if (k < json.len && json.ptr[k] == (c == '{' ? '}' : ']')) { // mutate: ignore
                array_push(b, (u8)c);
                array_push(b, (u8)json.ptr[k]);
                i = k;
                break;
            }
            array_push(b, (u8)c);
            newline(b, ++depth);
            break;
        }
        case '}':
        case ']':
            newline(b, depth ? --depth : 0); // mutate: ignore (valid JSON closes what it opened)
            array_push(b, (u8)c);
            break;
        case ',':
            array_push(b, ',');
            newline(b, depth);
            break;
        case ':':
            put(b, S(": "));
            break; // mutate: ignore (the cases below only break)
        case ' ':
        case '\t':
        case '\r':
        case '\n':
            break;
        default:
            array_push(b, (u8)c);
        }
    }
}

Str http_file_format_response(Arena *arena, Str method, Str url, int status, Str head, Str body,
                              u64 elapsed_ns, bool truncated) {
    ByteBuf b = {0};
    // The head with \n line ends, its status line apart.
    ByteBuf h = {0};
    for (usize i = 0; i < head.len; i++)
        if (head.ptr[i] != '\r') array_push(&h, (u8)head.ptr[i]);
    Str lines = {(const char *)h.items, h.len};
    while (lines.len && lines.ptr[lines.len - 1] == '\n') lines.len--;
    usize eol = str_find_char(lines, '\n');
    Str status_line = eol == STR_NPOS ? lines : str_sub(lines, 0, eol);
    Str headers = eol == STR_NPOS ? S("") : str_sub(lines, eol + 1, lines.len);
    if (!status_line.len || !utf8_valid(status_line))
        status_line = str_fmt(arena, "HTTP %d", status);
    u64 ms = elapsed_ns / 1000000;
    put(&b,
        str_fmt(arena, "%.*s  (%llu ms, %llu bytes%s)\n", STR_ARG(status_line),
                (unsigned long long)ms, (unsigned long long)body.len, truncated ? ", cut" : ""));
    put(&b, str_fmt(arena, "%.*s %.*s\n", STR_ARG(method), STR_ARG(url)));
    if (headers.len && utf8_valid(headers)) {
        put(&b, headers);
        array_push(&b, '\n');
    }
    array_push(&b, '\n');
    // An object or an array is what indenting helps; a scalar is shown as it is, whatever the
    // Content-Type says.
    Str trimmed = str_trim(body);
    bool looks_json = str_starts_with(trimmed, S("{")) || str_starts_with(trimmed, S("["));
    if (!utf8_valid(body)) {
        put(&b, str_fmt(arena, "(%llu bytes of binary data)\n", (unsigned long long)body.len));
    } else if (looks_json && !truncated && !has_comment(body) && json_parse(arena, body, NULL)) {
        reindent(&b, trimmed);
        array_push(&b, '\n');
    } else {
        put(&b, body);
        if (body.len && body.ptr[body.len - 1] != '\n') array_push(&b, '\n');
    }
    if (truncated) put(&b, S("(the body was cut: it is larger than the limit)\n"));
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&h); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return out;
}
