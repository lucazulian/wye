#include "text/notebook.h"

#include "base/json.h"
#include "base/utf8.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- where things are in the text ---------------------------------------------------------
//
// base/json gives values and not their places, so the places come from a scanner of strict
// JSON here, and the values from json_parse on the slices it finds.

// Deep enough for any notebook, and well inside what json_parse takes for a slice.
#define SCAN_MAX_DEPTH 100

// A text is placed with 32 bits, and an edit may make it longer.
#define MAX_TEXT (UINT32_MAX / 2)

typedef struct Scan {
    const char *p;
    u32 len, at, depth;
} Scan;

typedef struct Span {
    u32 start, end;
} Span;
typedef Array(Span) Spans;

typedef struct Member {
    Span key; // with its quotes
    Span value;
} Member;
typedef Array(Member) Members;

// Whether the scan is at the byte `c`: never at the end of the text.
static bool at_char(const Scan *s, char c) {
    return s->at < s->len && s->p[s->at] == c;
}

static void skip_ws(Scan *s) {
    while (at_char(s, ' ') || at_char(s, '\t') || at_char(s, '\r') || at_char(s, '\n')) s->at++;
}

static bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// How long the escape at the backslash s->at is, 0 for one that JSON does not have.
static u32 escape_len(const Scan *s) {
    u32 n = 0;
    if (s->at + 1 < s->len) {
        char e = s->p[s->at + 1];
        if (e == 'u') {
            u32 i = 2;
            while (i < 6 && s->at + i < s->len && is_hex(s->p[s->at + i])) i++;
            if (i == 6) n = i;
        } else if (e && strchr("\"\\/bfnrt", e)) {
            n = 2;
        }
    }
    return n;
}

static bool scan_string(Scan *s) {
    if (!at_char(s, '"')) return false;
    s->at++;
    for (u32 n = 1; n && s->at < s->len; s->at += n) {
        u8 c = (u8)s->p[s->at];
        if (c == '"') {
            s->at++;
            return true;
        }
        if (c < 0x20) return false;
        n = c == '\\' ? escape_len(s) : 1;
    }
    return false; // mutate: ignore (it stopped at a backslash or the end: no caller goes on)
}

static bool digits(Scan *s) {
    u32 from = s->at;
    while (s->at < s->len && s->p[s->at] >= '0' && s->p[s->at] <= '9') s->at++;
    return s->at > from;
}

static bool scan_number(Scan *s) {
    if (at_char(s, '-')) s->at++;
    if (at_char(s, '0')) {
        s->at++;
    } else if (!digits(s)) {
        return false;
    }
    if (at_char(s, '.')) {
        s->at++;
        if (!digits(s)) return false;
    }
    if (at_char(s, 'e') || at_char(s, 'E')) {
        s->at++;
        if (at_char(s, '+') || at_char(s, '-')) s->at++;
        if (!digits(s)) return false;
    }
    return true;
}

static bool scan_word(Scan *s, const char *word) {
    while (*word && at_char(s, *word)) {
        word++;
        s->at++;
    }
    return !*word;
}

static bool scan_object(Scan *s, Members *out);
static bool scan_array(Scan *s, Spans *out);

// One value, from the first byte that is not white space to just past its end.
static bool scan_value(Scan *s, Span *span) {
    skip_ws(s);
    u32 start = s->at;
    bool ok = at_char(s, '{')   ? scan_object(s, NULL)
              : at_char(s, '[') ? scan_array(s, NULL)
              : at_char(s, '"') ? scan_string(s)
              : at_char(s, 't') ? scan_word(s, "true")
              : at_char(s, 'f') ? scan_word(s, "false")
              : at_char(s, 'n') ? scan_word(s, "null")
                                : scan_number(s);
    *span = (Span){start, s->at};
    return ok;
}

// An object, when the scan is at its '{'. The members go to out (which may be NULL), in the
// order of the text.
static bool scan_object(Scan *s, Members *out) {
    if (!at_char(s, '{') || s->depth >= SCAN_MAX_DEPTH) return false;
    s->at++;
    s->depth++;
    skip_ws(s);
    for (bool more = !at_char(s, '}'); more;) {
        Member m;
        skip_ws(s);
        m.key.start = s->at;
        if (!scan_string(s)) return false;
        m.key.end = s->at;
        skip_ws(s);
        if (!at_char(s, ':')) return false;
        s->at++;
        if (!scan_value(s, &m.value)) return false;
        if (out) array_push(out, m);
        skip_ws(s);
        more = at_char(s, ',');
        if (more) s->at++;
    }
    if (!at_char(s, '}')) return false;
    s->at++;
    s->depth--;
    return true;
}

// The same for an array at its '['.
static bool scan_array(Scan *s, Spans *out) {
    if (!at_char(s, '[') || s->depth >= SCAN_MAX_DEPTH) return false;
    s->at++;
    s->depth++;
    skip_ws(s);
    for (bool more = !at_char(s, ']'); more;) {
        Span item;
        if (!scan_value(s, &item)) return false;
        if (out) array_push(out, item);
        skip_ws(s);
        more = at_char(s, ',');
        if (more) s->at++;
    }
    if (!at_char(s, ']')) return false;
    s->at++;
    s->depth--;
    return true;
}

static Str slice(Str text, Span span) {
    return str_sub(text, span.start, span.end);
}

// Whether a member's key is `name`, written without escapes.
static bool key_is(Str text, Member m, const char *name) {
    Str key = str_sub(text, m.key.start + 1, m.key.end - 1);
    return str_eq(key, str_from_cstr(name));
}

// The members of the object at `at`. False when there is no well-formed object there.
static bool members_at(Str text, u32 at, Members *out) {
    Scan s = {.p = text.ptr, .len = (u32)text.len, .at = at};
    return scan_object(&s, out);
}

// The last member with a key, as json_get takes it; -1 when there is none.
static i64 member_named(Str text, const Members *ms, const char *name) {
    for (usize i = ms->len; i > 0; i--)
        if (key_is(text, ms->items[i - 1], name)) return (i64)i - 1;
    return -1;
}

// --- reading --------------------------------------------------------------------------------

// A text that the format writes as a string or as an array of strings, its lines.
static bool joined(Arena *arena, const JsonValue *v, Str *out) {
    *out = S("");
    if (v && v->type == JSON_STRING) {
        *out = v->string;
        return true;
    }
    if (!v || v->type != JSON_ARRAY) return false;
    ByteBuf b = {0};
    bool ok = true;
    for (u32 i = 0; i < v->item_count; i++) {
        Str piece = v->items[i]->string;
        ok &= v->items[i]->type == JSON_STRING;
        if (ok) array_append(&b, (const u8 *)piece.ptr, piece.len);
    }
    if (ok) *out = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return ok;
}

static Str joined_or_empty(Arena *arena, const JsonValue *v) {
    Str out;
    joined(arena, v, &out);
    return out;
}

// Base64 as files have it, in lines: without its white space.
static Str packed(Arena *arena, Str s) {
    char *out = arena_push(arena, s.len, 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++)
        if (!strchr(" \t\r\n", s.ptr[i]) || !s.ptr[i]) out[n++] = s.ptr[i];
    return (Str){out, n};
}

static void read_output(Arena *arena, const JsonValue *o, NbOutput *out) {
    Str type = json_str(json_get(o, "output_type"), S(""));
    if (str_eq(type, S("stream"))) {
        out->kind = NB_OUT_STREAM; // mutate: ignore (the kind that zeroed memory already is)
        out->is_stderr = str_eq(json_str(json_get(o, "name"), S("")), S("stderr"));
        out->text = joined_or_empty(arena, json_get(o, "text"));
    } else if (str_eq(type, S("display_data")) || str_eq(type, S("execute_result"))) {
        out->kind = NB_OUT_DATA;
        const JsonValue *data = json_get(o, "data");
        out->text = joined_or_empty(arena, json_get(data, "text/plain"));
        out->png = packed(arena, joined_or_empty(arena, json_get(data, "image/png")));
        out->jpeg = packed(arena, joined_or_empty(arena, json_get(data, "image/jpeg")));
        out->svg = joined_or_empty(arena, json_get(data, "image/svg+xml"));
        out->markdown = joined_or_empty(arena, json_get(data, "text/markdown"));
        static const char *const unshown[] = {"application/vnd.jupyter.widget-view+json",
                                              "text/html", "application/javascript", "text/latex"};
        for (usize i = 0; i < ARRAY_LEN(unshown) && !out->unshown.len; i++)
            if (json_get(data, unshown[i])) out->unshown = str_from_cstr(unshown[i]);
    } else if (str_eq(type, S("error"))) {
        out->kind = NB_OUT_ERROR;
        out->ename = json_str(json_get(o, "ename"), S(""));
        out->evalue = json_str(json_get(o, "evalue"), S(""));
        const JsonValue *tb = json_get(o, "traceback");
        ByteBuf lines = {0};
        for (u32 i = 0; tb && tb->type == JSON_ARRAY && i < tb->item_count; i++) {
            if (tb->items[i]->type != JSON_STRING) continue;
            if (lines.len) array_push(&lines, '\n');
            array_append(&lines, (const u8 *)tb->items[i]->string.ptr, tb->items[i]->string.len);
        }
        out->text = str_dup(arena, (Str){(char *)lines.items, lines.len});
        array_free(&lines); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    } else {
        out->kind = NB_OUT_OTHER;
        out->unshown = type.len ? type : S("output");
    }
}

static bool fail(Arena *arena, Str *error, const char *why) {
    if (error) *error = str_dup(arena, str_from_cstr(why));
    return false;
}

static bool read_cell(Arena *arena, Str text, Span span, NbCell *cell, const char **why) {
    Members ms = {0};
    Spans outs = {0};
    bool ok = false;
    *cell = (NbCell){.start = span.start, .end = span.end, .execution_count = -1};
    *why = "a cell is not an object";
    if (!members_at(text, span.start, &ms)) goto done;

    *why = "a cell has no cell_type";
    i64 at = member_named(text, &ms, "cell_type");
    if (at < 0) goto done;
    JsonValue *type = json_parse(arena, slice(text, ms.items[at].value), NULL);
    if (!type || type->type != JSON_STRING) goto done;
    cell->type_start = ms.items[at].value.start;
    cell->type_end = ms.items[at].value.end;
    cell->kind = str_eq(type->string, S("code"))       ? NB_CODE
                 : str_eq(type->string, S("markdown")) ? NB_MARKDOWN
                                                       : NB_RAW;

    *why = "a cell's source is not text";
    at = member_named(text, &ms, "source");
    if (at >= 0) {
        JsonValue *source = json_parse(arena, slice(text, ms.items[at].value), NULL);
        if (!joined(arena, source, &cell->source)) goto done;
        cell->source_start = ms.items[at].value.start;
        cell->source_end = ms.items[at].value.end;
    }

    at = member_named(text, &ms, "id");
    if (at >= 0) {
        JsonValue *id = json_parse(arena, slice(text, ms.items[at].value), NULL);
        cell->id = json_str(id, S(""));
    }

    at = cell->kind == NB_CODE ? member_named(text, &ms, "execution_count") : -1;
    if (at >= 0) {
        JsonValue *count = json_parse(arena, slice(text, ms.items[at].value), NULL);
        cell->count_start = ms.items[at].value.start;
        cell->count_end = ms.items[at].value.end;
        if (count && count->type == JSON_NUMBER && count->number >= 0)
            cell->execution_count = json_int(count, cell->execution_count);
    }

    *why = "a cell's outputs are not a list of objects";
    at = cell->kind == NB_CODE ? member_named(text, &ms, "outputs") : -1;
    if (at >= 0) {
        Span value = ms.items[at].value;
        Scan s = {.p = text.ptr, .len = (u32)text.len, .at = value.start};
        if (!scan_array(&s, &outs)) goto done;
        *why = "a cell has too many outputs";
        if (outs.len > NB_MAX_OUTPUTS) goto done;
        cell->outputs_start = value.start;
        cell->outputs_end = value.end;
        cell->outputs = arena_push_zero(arena, outs.len * sizeof(NbOutput), _Alignof(NbOutput));
        *why = "a cell's outputs are not a list of objects";
        for (usize i = 0; i < outs.len; i++) {
            JsonValue *o = json_parse(arena, slice(text, outs.items[i]), NULL);
            if (!o || o->type != JSON_OBJECT) goto done;
            NbOutput *out = &cell->outputs[cell->output_count++];
            out->start = outs.items[i].start;
            out->end = outs.items[i].end;
            read_output(arena, o, out);
        }
    }
    ok = true;
done:
    array_free(&ms);   // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&outs); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return ok;
}

bool notebook_parse(Arena *arena, Str text, Notebook *out, Str *error) {
    *out = (Notebook){0};
    if (error) *error = S("");
    if (text.len >= MAX_TEXT) return fail(arena, error, "the file is too large");
    if (!utf8_valid(text)) return fail(arena, error, "the file is not UTF-8");
    Scan s = {.p = text.ptr, .len = (u32)text.len};
    Members root = {0};
    Spans cells = {0};
    const char *why = "the file is not JSON";
    bool ok = false;
    skip_ws(&s);
    if (!scan_object(&s, &root)) goto done;
    skip_ws(&s);
    if (s.at != s.len) goto done;

    why = "not a notebook of format 4";
    i64 at = member_named(text, &root, "nbformat");
    if (at < 0) goto done;
    JsonValue *format = json_parse(arena, slice(text, root.items[at].value), NULL);
    f64 version = json_num(format, 0); // mutate: ignore (what is not a number is not 4 either way)
    if (version != 4) goto done;
    at = member_named(text, &root, "nbformat_minor");
    if (at >= 0) {
        JsonValue *minor = json_parse(arena, slice(text, root.items[at].value), NULL);
        out->minor = (u32)CLAMP(json_int(minor, 0), 0, 1000);
    }

    at = member_named(text, &root, "metadata");
    if (at >= 0) {
        JsonValue *meta = json_parse(arena, slice(text, root.items[at].value), NULL);
        out->kernel = json_str(json_path(meta, "kernelspec.name"), S(""));
        out->kernel_title = json_str(json_path(meta, "kernelspec.display_name"), S(""));
        out->language = json_str(json_path(meta, "language_info.name"),
                                 json_str(json_path(meta, "kernelspec.language"), S("")));
    }

    why = "the notebook has no list of cells";
    at = member_named(text, &root, "cells");
    if (at < 0) goto done;
    Span list = root.items[at].value;
    Scan in = {.p = text.ptr, .len = (u32)text.len, .at = list.start};
    if (!scan_array(&in, &cells)) goto done;
    why = "the notebook has too many cells";
    if (cells.len > NB_MAX_CELLS) goto done;
    out->cells_start = list.start;
    out->cells_end = list.end;
    out->cells = arena_push_zero(arena, cells.len * sizeof(NbCell), _Alignof(NbCell));
    for (usize i = 0; i < cells.len; i++) {
        if (!read_cell(arena, text, cells.items[i], &out->cells[i], &why)) goto done;
        out->count++;
    }
    ok = true;
done:
    array_free(&root);  // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&cells); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    if (!ok) {
        *out = (Notebook){0};
        return fail(arena, error, why);
    }
    return true;
}

u32 notebook_cell_at(const Notebook *nb, u32 offset) {
    if (!nb->count) return UINT32_MAX;
    u32 found = 0;
    while (found + 1 < nb->count && nb->cells[found + 1].start <= offset) found++;
    return found;
}

// --- edits ----------------------------------------------------------------------------------

Str notebook_apply(Arena *arena, Str text, const NbEdit *edits, usize count) {
    ByteBuf b = {0};
    array_append(&b, (const u8 *)text.ptr, text.len);
    for (usize i = 0; i < count; i++) {
        NbEdit e = edits[i];
        if (e.start > e.end || e.end > b.len) continue;
        usize tail = b.len - e.end;
        usize len = e.start + e.text.len + tail;
        array_reserve(&b, len + 1);
        memmove(b.items + e.start + e.text.len, b.items + e.end, tail);
        if (e.text.len) memcpy(b.items + e.start, e.text.ptr, e.text.len);
        b.len = len;
    }
    Str out = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return out;
}

// From the end backwards.
static int edit_cmp(const void *a, const void *b) {
    const NbEdit *x = a, *y = b;
    bool later = x->start > y->start; // mutate: ignore (the edits of one change start apart)
    return later ? -1 : 1;
}

static void sort_edits(NbEdits *out, usize first) {
    if (out->len > first) qsort(out->items + first, out->len - first, sizeof(NbEdit), edit_cmp);
}

static void push(NbEdits *out, u32 start, u32 end, Str text) {
    NbEdit e = {start, end, text};
    array_push(out, e);
}

// The spaces and tabs the line of `offset` starts with, when nothing else is before it on
// the line: how a file written for people indents what is there. False for one written
// without line breaks. `offset` is inside the notebook's object, whose brace ends the walk
// back at the latest.
static bool own_line(Str text, u32 offset, Str *indent) {
    u32 at = offset;
    while (text.ptr[at - 1] == ' ' || text.ptr[at - 1] == '\t') at--;
    *indent = str_sub(text, at, offset);
    return text.ptr[at - 1] == '\n';
}

// How a cell is written: on lines of its own or not and, when it is, its indentation and
// one level more.
typedef struct Shape {
    bool lines;
    Str indent, inner;
} Shape;

static Shape shape_of(Arena *arena, Str text, const Notebook *nb, u32 cell) {
    Shape sh;
    sh.inner = S("");
    if (nb->count) {
        const NbCell *c = &nb->cells[MIN(cell, nb->count - 1)];
        sh.lines = own_line(text, c->start, &sh.indent);
        // One level more is how far in the cell's first key is.
        Scan s = {.p = text.ptr, .len = (u32)text.len, .at = c->start + 1};
        skip_ws(&s);
        Str inner;
        if (own_line(text, s.at, &inner) && inner.len > sh.indent.len) sh.inner = inner;
    } else {
        // An empty list: one level in from the line that opens it, whose blanks end at the
        // list's bracket at the latest.
        u32 at = nb->cells_start;
        while (at > 0 && text.ptr[at - 1] != '\n') at--;
        u32 end = at;
        while (text.ptr[end] == ' ' || text.ptr[end] == '\t') end++;
        sh.lines = str_find_char(text, '\n') != STR_NPOS;
        sh.indent = str_concat(arena, str_sub(text, at, end), S(" "));
    }
    if (!sh.inner.len) sh.inner = str_concat(arena, sh.indent, S(" "));
    return sh;
}

// A separator and the start of the next line: ",\n" and the indentation, or a comma.
static Str comma(Arena *arena, bool lines, Str indent) {
    return lines ? str_fmt(arena, ",\n%.*s", STR_ARG(indent)) : S(",");
}

static bool id_taken(const Notebook *nb, Str id) {
    for (u32 i = 0; i < nb->count; i++)
        if (str_eq(nb->cells[i].id, id)) return true;
    return false;
}

static Str new_cell(Arena *arena, const Notebook *nb, Shape sh, NbCellKind kind, u64 seed) {
    static const char *const names[] = {"code", "markdown", "raw"};
    Str nl = sh.lines ? str_fmt(arena, "\n%.*s", STR_ARG(sh.inner)) : S("");
    const char *gap = sh.lines ? " " : "";
    ByteBuf b = {0};
#define ADD(s) array_append(&b, (const u8 *)(s).ptr, (s).len)
    Str piece = str_fmt(arena, "{%.*s\"cell_type\":%s\"%s\"", STR_ARG(nl), gap, names[kind]);
    ADD(piece);
    if (kind == NB_CODE) {
        piece = str_fmt(arena, ",%.*s\"execution_count\":%snull", STR_ARG(nl), gap);
        ADD(piece);
    }
    if (nb->minor >= 5) {
        // An id no other cell has: the format asks for that from 4.5 on.
        Str id;
        do {
            id = str_fmt(arena, "%08x", (u32)(seed ^ (seed >> 32)));
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        } while (id_taken(nb, id));
        piece = str_fmt(arena, ",%.*s\"id\":%s\"%.*s\"", STR_ARG(nl), gap, STR_ARG(id));
        ADD(piece);
    }
    piece = str_fmt(arena, ",%.*s\"metadata\":%s{}", STR_ARG(nl), gap);
    ADD(piece);
    if (kind == NB_CODE) {
        piece = str_fmt(arena, ",%.*s\"outputs\":%s[]", STR_ARG(nl), gap);
        ADD(piece);
    }
    piece = str_fmt(arena, ",%.*s\"source\":%s[]", STR_ARG(nl), gap);
    ADD(piece);
    if (sh.lines) {
        piece = str_fmt(arena, "\n%.*s", STR_ARG(sh.indent));
        ADD(piece);
    }
    array_push(&b, '}');
#undef ADD
    Str out = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return out;
}

bool notebook_insert_cell(Arena *arena, Str text, const Notebook *nb, u32 at, NbCellKind kind,
                          u64 seed, NbEdits *out) {
    if (at > nb->count || nb->count >= NB_MAX_CELLS || nb->cells_end <= nb->cells_start)
        return false;
    Shape sh = shape_of(arena, text, nb, at);
    Str cell = new_cell(arena, nb, sh, kind, seed);
    if (!nb->count) {
        // The list's own line closes it, one level out.
        Str outer = sh.indent.len ? str_sub(sh.indent, 0, sh.indent.len - 1) : S("");
        Str all = sh.lines ? str_fmt(arena, "\n%.*s%.*s\n%.*s", STR_ARG(sh.indent), STR_ARG(cell),
                                     STR_ARG(outer))
                           : cell;
        push(out, nb->cells_start + 1, nb->cells_end - 1, all);
    } else if (at < nb->count) {
        u32 where = nb->cells[at].start;
        push(out, where, where, str_concat(arena, cell, comma(arena, sh.lines, sh.indent)));
    } else {
        u32 where = nb->cells[at - 1].end;
        push(out, where, where, str_concat(arena, comma(arena, sh.lines, sh.indent), cell));
    }
    return true;
}

bool notebook_delete_cell(Arena *arena, Str text, const Notebook *nb, u32 cell, NbEdits *out) {
    UNUSED(arena);
    UNUSED(text);
    if (cell >= nb->count) return false;
    if (nb->count == 1)
        push(out, nb->cells_start + 1, nb->cells_end - 1, S(""));
    else if (cell + 1 < nb->count)
        push(out, nb->cells[cell].start, nb->cells[cell + 1].start, S(""));
    else
        push(out, nb->cells[cell - 1].end, nb->cells[cell].end, S(""));
    return true;
}

bool notebook_swap_cells(Arena *arena, Str text, const Notebook *nb, u32 cell, NbEdits *out) {
    if ((u64)cell + 1 >= nb->count) return false;
    const NbCell *a = &nb->cells[cell], *b = &nb->cells[cell + 1];
    Str swapped =
        str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(str_sub(text, b->start, b->end)),
                STR_ARG(str_sub(text, a->end, b->start)), STR_ARG(str_sub(text, a->start, a->end)));
    push(out, a->start, b->end, swapped);
    return true;
}

// Whether a member is one that only a code cell has.
static bool code_only(Str text, Member m) {
    return key_is(text, m, "outputs") || key_is(text, m, "execution_count");
}

bool notebook_set_kind(Arena *arena, Str text, const Notebook *nb, u32 cell, NbCellKind kind,
                       NbEdits *out) {
    if (cell >= nb->count || nb->cells[cell].kind == kind) return false;
    const NbCell *c = &nb->cells[cell];
    static const char *const names[] = {"\"code\"", "\"markdown\"", "\"raw\""};
    Members ms = {0};
    members_at(text, c->start, &ms);
    usize first = out->len;
    push(out, c->type_start, c->type_end, str_from_cstr(names[kind]));
    if (kind == NB_CODE) {
        // What a code cell must have, after the last thing the cell has now.
        Shape sh = shape_of(arena, text, nb, cell);
        Str sep = comma(arena, sh.lines, sh.inner);
        const char *gap = sh.lines ? " " : "";
        Str more = S("");
        if (member_named(text, &ms, "execution_count") < 0)
            more = str_fmt(arena, "%.*s\"execution_count\":%snull", STR_ARG(sep), gap);
        if (member_named(text, &ms, "outputs") < 0)
            more = str_fmt(arena, "%.*s%.*s\"outputs\":%s[]", STR_ARG(more), STR_ARG(sep), gap);
        if (more.len && ms.len) {
            u32 where = array_last(&ms).value.end;
            push(out, where, where, more);
        }
    } else if (c->kind == NB_CODE) {
        // What only a code cell has goes: each run of such members with the comma that
        // joined it to what stays.
        for (usize i = 0, next; i < ms.len; i = next) {
            next = i + 1;
            if (!code_only(text, ms.items[i])) continue;
            while (next < ms.len && code_only(text, ms.items[next])) next++;
            if (next < ms.len)
                push(out, ms.items[i].key.start, ms.items[next].key.start, S(""));
            else if (i > 0) // mutate: ignore (cell_type is before a run that ends the cell)
                push(out, ms.items[i - 1].value.end, ms.items[next - 1].value.end, S(""));
        }
    }
    array_free(&ms); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    sort_edits(out, first);
    return true;
}

static bool clear_cell(Str text, const NbCell *c, NbEdits *out) {
    if (c->kind != NB_CODE) return false;
    bool any = false;
    if (c->outputs_end > c->outputs_start &&
        !str_eq(str_sub(text, c->outputs_start, c->outputs_end), S("[]"))) {
        push(out, c->outputs_start, c->outputs_end, S("[]"));
        any = true;
    }
    if (c->count_end > c->count_start &&
        !str_eq(str_sub(text, c->count_start, c->count_end), S("null"))) {
        push(out, c->count_start, c->count_end, S("null"));
        any = true;
    }
    return any;
}

bool notebook_clear_outputs(Arena *arena, Str text, const Notebook *nb, u32 cell, NbEdits *out) {
    UNUSED(arena);
    usize first = out->len;
    bool any = false;
    if (cell == UINT32_MAX) {
        for (u32 i = 0; i < nb->count; i++) any |= clear_cell(text, &nb->cells[i], out);
    } else if (cell < nb->count) {
        any = clear_cell(text, &nb->cells[cell], out);
    }
    sort_edits(out, first);
    return any;
}

bool notebook_set_count(Arena *arena, Str text, const Notebook *nb, u32 cell, i64 count,
                        NbEdits *out) {
    if (cell >= nb->count) return false;
    const NbCell *c = &nb->cells[cell];
    if (c->kind != NB_CODE || c->count_end <= c->count_start) return false;
    Str value = count < 0 ? S("null") : str_fmt(arena, "%lld", (long long)count);
    if (str_eq(str_sub(text, c->count_start, c->count_end), value)) return false;
    push(out, c->count_start, c->count_end, value);
    return true;
}

bool notebook_append_output(Arena *arena, Str text, const Notebook *nb, u32 cell, Str output,
                            NbEdits *out) {
    if (cell >= nb->count || output.len >= MAX_TEXT) return false;
    const NbCell *c = &nb->cells[cell];
    if (c->kind != NB_CODE || c->outputs_end <= c->outputs_start ||
        c->output_count >= NB_MAX_OUTPUTS)
        return false;
    // Only an object that reads as JSON, and as text the file can hold, goes in.
    output = str_trim(output);
    Scan s = {.p = output.ptr, .len = (u32)output.len};
    if (!utf8_valid(output) || !scan_object(&s, NULL) || s.at != s.len) return false;
    Shape sh = shape_of(arena, text, nb, cell);
    Str deeper = sh.lines ? str_fmt(arena, "%.*s%.*s", STR_ARG(sh.inner),
                                    STR_ARG(str_sub(sh.inner, sh.indent.len, sh.inner.len)))
                          : S("");
    if (!c->output_count) {
        Str all = sh.lines ? str_fmt(arena, "\n%.*s%.*s\n%.*s", STR_ARG(deeper), STR_ARG(output),
                                     STR_ARG(sh.inner))
                           : output;
        push(out, c->outputs_start + 1, c->outputs_end - 1, all);
    } else {
        u32 where = c->outputs[c->output_count - 1].end;
        push(out, where, where, str_concat(arena, comma(arena, sh.lines, deeper), output));
    }
    return true;
}

static void write_string(ByteBuf *b, Str s) {
    JsonWriter w = json_writer(b);
    json_write_str(&w, s);
}

bool notebook_append_stream(Arena *arena, Str text, const Notebook *nb, u32 cell, bool is_stderr,
                            Str more, NbEdits *out) {
    if (cell >= nb->count || !more.len || !utf8_valid(more)) return false;
    const NbCell *c = &nb->cells[cell];
    if (c->kind != NB_CODE) return false;
    const NbOutput *last = c->output_count ? &c->outputs[c->output_count - 1] : NULL;
    bool joins = last && last->kind == NB_OUT_STREAM && last->is_stderr == is_stderr;
    Str all = joins ? str_concat(arena, last->text, more) : more;
    if (all.len > NB_MAX_STREAM) return false;
    // One string a line, as the format writes what was printed.
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "name");
    json_write_str(&w, is_stderr ? S("stderr") : S("stdout"));
    json_key(&w, "output_type");
    json_write_str(&w, S("stream"));
    json_key(&w, "text");
    json_begin_array(&w);
    for (usize at = 0; at < all.len;) {
        usize nl = str_find_char(str_sub(all, at, all.len), '\n');
        usize end = nl == STR_NPOS ? all.len : at + nl + 1;
        json_write_str(&w, str_sub(all, at, end));
        at = end;
    }
    json_end_array(&w);
    json_end_object(&w);
    Str object = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    if (!joins) return notebook_append_output(arena, text, nb, cell, object, out);
    push(out, last->start, last->end, object);
    return true;
}

bool notebook_set_source(Arena *arena, Str text, const Notebook *nb, u32 cell, Str source,
                         NbEdits *out) {
    if (cell >= nb->count) return false;
    const NbCell *c = &nb->cells[cell];
    if (c->source_end <= c->source_start || str_eq(c->source, source) || !utf8_valid(source))
        return false;
    ByteBuf b = {0};
    if (text.ptr[c->source_start] == '"') {
        write_string(&b, source);
    } else if (!source.len) {
        array_append(&b, (const u8 *)"[]", 2);
    } else {
        // One string a line, each with its line break but the last.
        Shape sh = shape_of(arena, text, nb, cell);
        Str deeper = sh.lines ? str_fmt(arena, "\n%.*s%.*s", STR_ARG(sh.inner),
                                        STR_ARG(str_sub(sh.inner, sh.indent.len, sh.inner.len)))
                              : S("");
        array_push(&b, '[');
        for (usize at = 0; at < source.len;) {
            usize nl = str_find_char(str_sub(source, at, source.len), '\n');
            usize end = nl == STR_NPOS ? source.len : at + nl + 1;
            if (at) array_push(&b, ',');
            array_append(&b, (const u8 *)deeper.ptr, deeper.len);
            write_string(&b, str_sub(source, at, end));
            at = end;
        }
        if (sh.lines) {
            array_push(&b, '\n');
            array_append(&b, (const u8 *)sh.inner.ptr, sh.inner.len);
        }
        array_push(&b, ']');
    }
    Str now = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    Str was = str_sub(text, c->source_start, c->source_end);
    // Only what differs is replaced: what two people type in one cell then lands in two
    // places of the file. The two are different values of JSON, so neither is the start of
    // the other, and both open and close with the same quote or bracket: the walks back to
    // the start of a character stop there.
    usize limit = MIN(was.len, now.len);
    usize head = 0, tail = 0; // mutate: ignore (the first and the last bytes are the same in both)
    for (;;) {
        if (head >= limit) break; // mutate: ignore (two values of JSON differ before one ends)
        if (was.ptr[head] != now.ptr[head]) break;
        head++;
    }
    while (!utf8_is_boundary((u8)was.ptr[head])) head--;
    while (tail < limit - head && was.ptr[was.len - 1 - tail] == now.ptr[now.len - 1 - tail])
        tail++;
    while (!utf8_is_boundary((u8)was.ptr[was.len - tail])) tail--;
    push(out, c->source_start + (u32)head, c->source_end - (u32)tail,
         str_sub(now, head, now.len - tail));
    return true;
}

// --- places in a source ---------------------------------------------------------------------

static u32 hex4(const char *p) {
    u32 v = 0;
    for (u32 i = 0; i < 4; i++) {
        char c = p[i];
        v = v * 16 + (u32)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    }
    return v;
}

// One character of a string's inside at text.ptr[at] (not the closing quote): how many bytes
// it is in the text and how many unescaped, as json_parse decodes it. The string is one that
// was read: its escapes are whole, and it closes.
static void one_char(Str text, u32 at, u32 *in_text, u32 *in_source) {
    const char *p = text.ptr + at;
    if (p[0] != '\\') {
        u32 n = 1;
        while (!utf8_is_boundary((u8)p[n])) n++;
        *in_text = *in_source = n;
    } else if (p[1] != 'u') {
        *in_text = 2;
        *in_source = 1;
    } else {
        // Two halves that make one character are four bytes; a half alone is the three of
        // the character that replaces it, as any other from U+0800 on.
        u32 cp = hex4(p + 2);
        bool pair = cp >= 0xD800 && cp <= 0xDBFF && p[6] == '\\' && p[7] == 'u' &&
                    hex4(p + 8) >= 0xDC00 && hex4(p + 8) <= 0xDFFF;
        *in_text = pair ? 12 : 6;
        *in_source = pair ? 4 : cp < 0x80 ? 1 : cp < 0x800 ? 2 : 3;
    }
}

// Walks the characters of a source's strings. With to_text, finds the last place of the text
// whose unescaped offset is `want`; without, the unescaped offset of the place `want`, which
// is one only inside a string and at the start of a character.
static bool walk(Str text, const NbCell *c, bool to_text, u32 want, u32 *got) {
    if (c->source_end > text.len) return false;
    u32 at = c->source_start, source = 0;
    bool found = false, inside = false;
    while (at < c->source_end) {
        bool quote = text.ptr[at] == '"';
        u32 in_text = 1, in_source = 0;
        if (inside) {
            if (to_text ? source == want : at == want) {
                *got = to_text ? at : source;
                found = true;
            }
            if (!quote) one_char(text, at, &in_text, &in_source);
        }
        if (quote) inside = !inside;
        at += in_text;
        source += in_source;
    }
    return found;
}

bool notebook_source_to_text(Str text, const NbCell *cell, u32 source_offset, u32 *offset) {
    return walk(text, cell, true, source_offset, offset);
}

bool notebook_text_to_source(Str text, const NbCell *cell, u32 offset, u32 *source_offset) {
    return walk(text, cell, false, offset, source_offset);
}

// --- terminal colors ------------------------------------------------------------------------

bool nb_ansi_next(Str text, usize *at, NbAnsi *state, Str *run, int *color, bool *bold) {
    while (*at < text.len) {
        if (text.ptr[*at] != 0x1b) {
            usize start = *at;
            while (*at < text.len && text.ptr[*at] != 0x1b) (*at)++;
            *run = str_sub(text, start, *at);
            *color = (int)state->color - 1;
            *bold = state->bold;
            return true;
        }
        // An escape sequence: the ones that set colors are read, the others only passed.
        usize i = *at + 1;
        if (i >= text.len || text.ptr[i] != '[') {
            *at = MIN(i + 1, text.len);
            continue;
        }
        i++;
        usize params = i;
        while (i < text.len && (u8)text.ptr[i] >= 0x20 && (u8)text.ptr[i] < 0x40) i++;
        if (i >= text.len) {
            *at = text.len;
            break;
        }
        if (text.ptr[i] == 'm') {
            u32 n = 0, skip = 0;
            for (usize k = params; k <= i; k++) {
                char ch = text.ptr[k];
                if (ch >= '0' && ch <= '9') {
                    n = n * 10 + (u32)(ch - '0');
                    n = MIN(n, 100000u); // mutate: ignore (it only keeps n from wrapping)
                    continue;
                }
                // The numbers after 38 and 48 (a color by number or by its parts) are theirs.
                // A number left out is 0.
                if (skip) {
                    if (skip == 100)
                        skip = n == 5 ? 1 : n == 2 ? 3 : 0;
                    else
                        skip--;
                } else if (n == 0) {
                    *state = (NbAnsi){0};
                } else if (n == 1) {
                    state->bold = true;
                } else if (n == 22) {
                    state->bold = false;
                } else if (n >= 30 && n <= 37) {
                    state->color = (i8)(n - 30 + 1);
                } else if (n >= 90 && n <= 97) {
                    state->color = (i8)(n - 90 + 8 + 1);
                } else if (n == 39) {
                    state->color = 0;
                } else if (n == 38 || n == 48) {
                    skip = 100;
                }
                n = 0;
            }
        }
        *at = i + 1;
    }
    return false;
}
