#include "base/jsonc_edit.h"

#include "base/array.h"
#include "base/json.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define NONE ((usize) - 1)

// A member of an object, as offsets into the text.
typedef struct Member {
    usize key_start, key_end; // the key's string, quotes included
    usize value_start, value_end;
    usize comma; // the comma after the value, or NONE
    Str key;     // unescaped
} Member;

typedef struct Object {
    usize open, close; // the braces
    Member *members;
    u32 count;
} Object;

// A change to the text: the bytes [start, end) replaced by `with`.
typedef struct Edit {
    usize start, end;
    Str with;
} Edit;

typedef Array(Edit) Edits;

static bool is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

static bool comment_at(Str t, usize i, char kind) {
    return i + 1 < t.len && t.ptr[i] == '/' && t.ptr[i + 1] == kind;
}

// Past blanks and comments, to the next character that means something, or the end.
static usize skip_blank(Str t, usize i) {
    while (i < t.len) {
        if (is_blank(t.ptr[i])) {
            i++;
        } else if (comment_at(t, i, '/')) {
            while (i < t.len && t.ptr[i] != '\n') i++;
        } else if (comment_at(t, i, '*')) {
            usize end = str_find(str_sub(t, i + 2, t.len), S("*/"));
            if (end == STR_NPOS) return t.len;
            i += 2 + end + 2;
        } else {
            break;
        }
    }
    return i;
}

// From the quote that opens a string to past the one that closes it.
static usize skip_string(Str t, usize i) {
    for (i++; i < t.len; i++) {
        if (t.ptr[i] == '\\')
            i++;
        else if (t.ptr[i] == '"')
            return i + 1;
    }
    return NONE;
}

// From the first character of a value to past its last.
static usize skip_value(Str t, usize i) {
    if (i >= t.len) return NONE;
    char c = t.ptr[i];
    if (c == '"') return skip_string(t, i);
    if (c == '{' || c == '[') {
        usize depth = 0;
        while (i < t.len) {
            c = t.ptr[i];
            if (c == '"') {
                i = skip_string(t, i);
                if (i == NONE) return NONE;
                continue;
            }
            if (comment_at(t, i, '/') || comment_at(t, i, '*')) {
                i = skip_blank(t, i);
                continue;
            }
            if (c == '{' || c == '[') {
                depth++;
            } else if (c == '}' || c == ']') {
                if (--depth == 0) return i + 1;
            }
            i++;
        }
        return NONE;
    }
    // A number, true, false or null.
    usize start = i;
    while (i < t.len &&
           (isalnum((u8)t.ptr[i]) || t.ptr[i] == '+' || t.ptr[i] == '-' || t.ptr[i] == '.'))
        i++;
    return i > start ? i : NONE;
}

// The members of the object whose brace is at `open`. The text has been parsed already, so a
// false here only guards against what json_parse and this reader disagree on.
static bool read_object(Str t, usize open, Arena *arena, Object *o) {
    Array(Member) members = {0};
    *o = (Object){.open = open};
    usize i = skip_blank(t, open + 1);
    bool ok = false;
    while (i < t.len && t.ptr[i] != '}') {
        Member m = {.key_start = i, .comma = NONE};
        if (t.ptr[i] != '"' || (m.key_end = skip_string(t, i)) == NONE) goto done;
        JsonValue *key = json_parse(arena, str_sub(t, i, m.key_end), NULL);
        if (!key || key->type != JSON_STRING) goto done;
        m.key = key->string;
        i = skip_blank(t, m.key_end);
        if (i >= t.len || t.ptr[i] != ':') goto done;
        m.value_start = skip_blank(t, i + 1);
        if ((m.value_end = skip_value(t, m.value_start)) == NONE) goto done;
        i = skip_blank(t, m.value_end);
        if (i < t.len && t.ptr[i] == ',') {
            m.comma = i;
            i = skip_blank(t, i + 1);
        } else if (i >= t.len || t.ptr[i] != '}') {
            goto done;
        }
        array_push(&members, m);
    }
    if (i >= t.len) goto done;
    o->close = i;
    o->count = (u32)members.len;
    o->members = arena_alloc_n(arena, Member, members.len + 1);
    if (members.len) memcpy(o->members, members.items, members.len * sizeof *members.items);
    ok = true;
done:
    array_free(&members);
    return ok;
}

static usize line_start(Str t, usize i) {
    while (i > 0 && t.ptr[i - 1] != '\n') i--;
    return i;
}

// The blanks that start the line `i` is on.
static Str indent_at(Str t, usize i) {
    usize start = line_start(t, i), end = start;
    while (end < t.len && is_space(t.ptr[end])) end++;
    return str_sub(t, start, end);
}

static bool first_on_line(Str t, usize i) {
    for (usize k = line_start(t, i); k < i; k++)
        if (!is_space(t.ptr[k])) return false;
    return true;
}

// Past `i`, over blanks and comments that end on the same line: where that line ends (its '\n',
// or the '\r' before it, or the end of the text), or NONE when something else follows on it.
static usize rest_of_line(Str t, usize i) {
    for (;;) {
        while (i < t.len && is_space(t.ptr[i])) i++;
        if (i >= t.len || t.ptr[i] == '\n') return i;
        if (t.ptr[i] == '\r' && i + 1 < t.len && t.ptr[i + 1] == '\n') return i;
        if (comment_at(t, i, '/')) {
            while (i < t.len && t.ptr[i] != '\n') i++;
            return i > 0 && i < t.len && t.ptr[i - 1] == '\r' ? i - 1 : i;
        }
        if (!comment_at(t, i, '*')) return NONE;
        usize end = str_find(str_sub(t, i + 2, t.len), S("*/"));
        if (end == STR_NPOS) return NONE;
        Str inside = str_sub(t, i + 2, i + 2 + end);
        if (str_find_char(inside, '\n') != STR_NPOS) return NONE;
        i += 2 + end + 2;
    }
}

// Past the line break at `eol`, as rest_of_line found it.
static usize past_line(Str t, usize eol) {
    if (eol >= t.len) return eol;
    return t.ptr[eol] == '\r' ? MIN(eol + 2, t.len) : eol + 1;
}

static Str quoted(Arena *arena, Str key) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, key);
    Str s = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

static Str indent_unit(Str indent) {
    return str_find_char(indent, '\t') != STR_NPOS ? S("\t") : S("    ");
}

// `"key": value` for the first key of the path, with an object made for each key after it.
// `indent` is that of the member's line; on one line nothing is broken.
static Str member_text(Arena *arena, const Str *path, u32 n, Str value, Str indent, Str nl,
                       bool one_line) {
    Str key = quoted(arena, path[0]);
    if (n == 1) return str_fmt(arena, "%.*s: %.*s", STR_ARG(key), STR_ARG(value));
    Str inner_indent = one_line ? S("") : str_concat(arena, indent, indent_unit(indent));
    Str inner = member_text(arena, path + 1, n - 1, value, inner_indent, nl, one_line);
    if (one_line) return str_fmt(arena, "%.*s: {%.*s}", STR_ARG(key), STR_ARG(inner));
    return str_fmt(arena, "%.*s: {%.*s%.*s%.*s%.*s%.*s}", STR_ARG(key), STR_ARG(nl),
                   STR_ARG(inner_indent), STR_ARG(inner), STR_ARG(nl), STR_ARG(indent));
}

static void add_edit(Edits *edits, usize start, usize end, Str with) {
    Edit e = {start, end, with};
    array_push(edits, e);
}

static bool spans_lines(Str t, usize from, usize to) {
    return memchr(t.ptr + from, '\n', to - from) != NULL;
}

static void insert_member(Str t, const Object *o, const Str *path, u32 n, Str value, Str nl,
                          Arena *arena, Edits *edits) {
    if (o->count) {
        const Member *last = &o->members[o->count - 1];
        bool comma = last->comma != NONE;
        usize after = comma ? last->comma + 1 : last->value_end;
        if (!spans_lines(t, o->open, o->close)) {
            Str m = member_text(arena, path, n, value, S(""), nl, true);
            add_edit(edits, after, after,
                     str_fmt(arena, "%s%.*s%s", comma ? " " : ", ", STR_ARG(m), comma ? "," : ""));
            return;
        }
        Str indent = first_on_line(t, last->key_start)
                         ? indent_at(t, last->key_start)
                         : str_concat(arena, indent_at(t, o->open), S("    "));
        Str m = member_text(arena, path, n, value, indent, nl, false);
        // After the comments that end the last member's line, which are its own.
        usize eol = rest_of_line(t, after);
        usize at = eol != NONE ? eol : after;
        // Without a comma the last member gets one, in the same edit when it is at the same place.
        bool joined = !comma && at == last->value_end;
        if (!comma && !joined) add_edit(edits, last->value_end, last->value_end, S(","));
        add_edit(edits, at, at,
                 str_fmt(arena, "%s%.*s%.*s%.*s%s", joined ? "," : "", STR_ARG(nl), STR_ARG(indent),
                         STR_ARG(m), comma ? "," : ""));
        return;
    }
    Str outer = indent_at(t, o->open);
    Str inner = str_concat(arena, outer, indent_unit(outer));
    Str m = member_text(arena, path, n, value, inner, nl, false);
    if (first_on_line(t, o->close) && line_start(t, o->close) > o->open) {
        // The closing brace has a line of its own: the member goes on a line before it.
        usize at = line_start(t, o->close);
        add_edit(edits, at, at,
                 str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(inner), STR_ARG(m), STR_ARG(nl)));
        return;
    }
    Str between = str_sub(t, o->open + 1, o->close);
    bool blank = true;
    for (usize i = 0; i < between.len; i++) blank = blank && is_blank(between.ptr[i]);
    Str with = str_fmt(arena, "%.*s%.*s%.*s%.*s%.*s", STR_ARG(nl), STR_ARG(inner), STR_ARG(m),
                       STR_ARG(nl), STR_ARG(outer));
    if (blank)
        add_edit(edits, o->open + 1, o->close, with);
    else
        add_edit(edits, o->close, o->close, with);
}

static void remove_member(Str t, const Object *o, u32 j, Edits *edits) {
    const Member *m = &o->members[j];
    const Member *before = j ? &o->members[j - 1] : NULL;
    usize end = m->comma != NONE ? m->comma + 1 : m->value_end;
    usize eol = rest_of_line(t, end);
    if (first_on_line(t, m->key_start) && eol != NONE) {
        // Its lines go whole, with the comments that end them.
        add_edit(edits, line_start(t, m->key_start), past_line(t, eol), S(""));
        // The last member had no comma: the one before it loses its own.
        if (m->comma == NONE && before && before->comma != NONE)
            add_edit(edits, before->comma, before->comma + 1, S(""));
    } else if (m->comma != NONE && j + 1 == o->count && before && before->comma != NONE) {
        // The last one, on a line with the brace: the comma that ends the list stays.
        add_edit(edits, before->comma + 1, m->comma + 1, S(""));
    } else if (m->comma != NONE) {
        usize stop = m->comma + 1;
        while (stop < t.len && is_blank(t.ptr[stop])) stop++;
        add_edit(edits, m->key_start, stop, S(""));
    } else if (before && before->comma != NONE) {
        add_edit(edits, before->comma, m->value_end, S(""));
    } else {
        add_edit(edits, m->key_start, m->value_end, S(""));
    }
}

static int edit_order(const void *a, const void *b) {
    const Edit *x = a, *y = b;
    return x->start < y->start ? -1 : x->start > y->start;
}

static Str apply(Str t, Edits *edits, Arena *arena) {
    qsort(edits->items, edits->len, sizeof *edits->items, edit_order);
    ByteBuf b = {0};
    usize at = 0;
    for (usize i = 0; i < edits->len; i++) {
        const Edit *e = &edits->items[i];
        array_append(&b, (const u8 *)t.ptr + at, e->start - at);
        array_append(&b, (const u8 *)e->with.ptr, e->with.len);
        at = e->end;
    }
    array_append(&b, (const u8 *)t.ptr + at, t.len - at);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

// The last member named `key`, which is the one a reader keeps, or -1.
static i64 find_last(const Object *o, Str key) {
    for (u32 i = o->count; i-- > 0;)
        if (str_eq(o->members[i].key, key)) return i;
    return -1;
}

typedef enum Step { STEP_FAILED, STEP_UNCHANGED, STEP_CHANGED } Step;

// One change: the member set, made, or one copy of it removed.
static Step step(Str t, usize open, const Str *path, u32 n, Str value, Arena *scratch, Edits *edits,
                 Str *error) {
    bool removing = value.len == 0;
    Str nl = str_find(t, S("\r\n")) != STR_NPOS ? S("\r\n") : S("\n");
    for (u32 d = 0; d < n; d++) {
        Object o;
        if (!read_object(t, open, scratch, &o)) {
            *error = S("the file could not be read");
            return STEP_FAILED;
        }
        i64 found = find_last(&o, path[d]);
        if (found < 0) {
            if (removing) return STEP_UNCHANGED;
            insert_member(t, &o, path + d, n - d, value, nl, scratch, edits);
            return STEP_CHANGED;
        }
        const Member *m = &o.members[found];
        if (d + 1 == n) {
            if (removing)
                remove_member(t, &o, (u32)found, edits);
            else
                add_edit(edits, m->value_start, m->value_end, value);
            return STEP_CHANGED;
        }
        if (t.ptr[m->value_start] != '{') {
            if (removing) return STEP_UNCHANGED;
            *error = str_fmt(scratch, "\"%.*s\" is not an object", STR_ARG(path[d]));
            return STEP_FAILED;
        }
        open = m->value_start;
    }
    return STEP_UNCHANGED;
}

bool jsonc_set(Str text, const Str *path, u32 path_len, Str value, Arena *arena, Str *out,
               Str *error) {
    if (!path_len) {
        *error = S("no key given");
        return false;
    }
    ArenaMark scratch = scratch_begin(arena);
    bool removing = value.len == 0;
    usize start = str_starts_with(text, S("\xEF\xBB\xBF")) ? 3 : 0;
    usize first = skip_blank(text, start);
    if (first >= text.len) {
        // Blanks and comments: the object comes after them, unless a comment is left open.
        Str perr = {0};
        if (!json_parse(scratch.arena, str_concat(scratch.arena, text, S("\n{}")), &perr)) {
            *error = str_dup(arena, perr);
            scratch_end(scratch);
            return false;
        }
        if (removing) {
            *out = text;
        } else {
            Str m = member_text(scratch.arena, path, path_len, value, S("    "), S("\n"), false);
            bool newline = !text.len || text.ptr[text.len - 1] == '\n';
            // Concatenated, not formatted: %.*s would stop at a NUL byte inside a comment.
            Str object =
                str_fmt(scratch.arena, "%s{\n    %.*s\n}\n", newline ? "" : "\n", STR_ARG(m));
            *out = str_concat(arena, text, object);
        }
        scratch_end(scratch);
        return true;
    }
    Str current = text;
    for (;;) {
        Str perr = {0};
        JsonValue *root = json_parse(scratch.arena, current, &perr);
        if (!root || root->type != JSON_OBJECT) {
            *error = root ? S("the file is not a JSON object") : str_dup(arena, perr);
            scratch_end(scratch);
            return false;
        }
        Edits edits = {0};
        Str why = {0};
        Step done = step(current, skip_blank(current, start), path, path_len, value, scratch.arena,
                         &edits, &why);
        if (done == STEP_FAILED) {
            *error = str_dup(arena, why);
            array_free(&edits);
            scratch_end(scratch);
            return false;
        }
        if (done == STEP_CHANGED) current = apply(current, &edits, scratch.arena);
        array_free(&edits);
        // A key written twice is removed every time it is written.
        if (!removing || done == STEP_UNCHANGED) break;
    }
    *out = str_dup(arena, current);
    scratch_end(scratch);
    return true;
}

bool jsonc_find(Str text, const Str *path, u32 path_len, u32 *key_at, u32 *depth) {
    *key_at = 0;
    *depth = 0;
    ArenaMark scratch = scratch_begin(NULL);
    usize start = str_starts_with(text, S("\xEF\xBB\xBF")) ? 3 : 0;
    usize open = skip_blank(text, start);
    const JsonValue *root = json_parse(scratch.arena, text, NULL);
    bool found = false;
    if (root && root->type == JSON_OBJECT && text.len <= UINT32_MAX) {
        *key_at = (u32)open;
        for (u32 d = 0; d < path_len; d++) {
            Object o;
            if (!read_object(text, open, scratch.arena, &o)) break;
            i64 at = find_last(&o, path[d]);
            if (at < 0) break;
            const Member *m = &o.members[at];
            *key_at = (u32)m->key_start;
            *depth = d + 1;
            if (d + 1 == path_len) {
                found = true;
                break;
            }
            if (text.ptr[m->value_start] != '{') break;
            open = m->value_start;
        }
    }
    scratch_end(scratch);
    return found;
}
