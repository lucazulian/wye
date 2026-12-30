// Reading what language servers send: every field is optional, and nothing
// in a reply is trusted to be of the right type or in range.
#include "language/language.h"
#include "language/lsp.h"
#include "language/lsp_internal.h"
#include "text/document.h"

#include <stdio.h>
#include <stdlib.h>

#define MAX_DEPTH 64

static const JsonValue *as_array(const JsonValue *v) {
    return v && v->type == JSON_ARRAY ? v : NULL;
}

static u32 to_u32(const JsonValue *v) {
    return (u32)CLAMP(json_int(v, 0), 0, INT32_MAX);
}

Str lsp_path_to_uri(Arena *arena, Str path) {
    char *out = arena_push(arena, path.len * 3 + 8, 1);
    usize n = 7;
    memcpy(out, "file://", 7);
    for (usize i = 0; i < path.len; i++) {
        u8 c = (u8)path.ptr[i];
        bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                     strchr("/-_.~", c ? c : ' ') != NULL;
        if (plain)
            out[n++] = (char)c;
        else
            n += (usize)snprintf(out + n, 4, "%%%02X", c);
    }
    return (Str){out, n};
}

static int hex(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

Str lsp_uri_to_path(Arena *arena, Str uri) {
    if (!str_starts_with(uri, S("file://"))) return (Str){0};
    uri = str_sub(uri, 7, uri.len);
    usize slash = str_find_char(uri, '/'); // skips a host name
    if (slash == STR_NPOS) return (Str){0};
    uri = str_sub(uri, slash, uri.len);
    char *out = arena_push(arena, uri.len + 1, 1);
    usize n = 0;
    for (usize i = 0; i < uri.len; i++) {
        int hi = uri.ptr[i] == '%' && i + 2 < uri.len ? hex(uri.ptr[i + 1]) : -1;
        int lo = hi >= 0 ? hex(uri.ptr[i + 2]) : -1;
        char c = uri.ptr[i];
        if (lo >= 0) {
            c = (char)(hi * 16 + lo);
            i += 2;
        }
        if (!c) return (Str){0};
        out[n++] = c;
    }
    out[n] = 0;
    return (Str){out, n};
}

u32 lsp_pos_offset(const Rope *text, LspPos pos) {
    if (pos.utf8)
        return rope_clip(text, rope_point_to_offset(text, (TextPoint){pos.row, pos.col}), false);
    return rope_point_utf16_to_offset(text, (TextPointUtf16){pos.row, pos.col});
}

bool lsp_parse_pos(const JsonValue *v, bool utf8, LspPos *out) {
    const JsonValue *line = json_get(v, "line"), *col = json_get(v, "character");
    if (!line || line->type != JSON_NUMBER || !col || col->type != JSON_NUMBER) return false;
    *out = (LspPos){to_u32(line), to_u32(col), utf8};
    return true;
}

static bool parse_range(const JsonValue *v, bool utf8, LspPos *start, LspPos *end) {
    return lsp_parse_pos(json_get(v, "start"), utf8, start) &&
           lsp_parse_pos(json_get(v, "end"), utf8, end);
}

// --- locations and symbols ----------------------------------------------------

u32 lsp_parse_locations(const LspDoc *doc, const JsonValue *v, Arena *arena, LspLocation **out) {
    u32 count = as_array(v) ? v->item_count : v ? 1 : 0, n = 0;
    *out = arena_alloc_n(arena, LspLocation, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *item = as_array(v) ? v->items[i] : v;
        const JsonValue *uri = json_get(item, "uri"), *range = json_get(item, "range");
        if (!uri) { // a LocationLink
            uri = json_get(item, "targetUri");
            range = json_get(item, "targetSelectionRange");
        }
        LspLocation loc = {.path = lsp_uri_to_path(arena, json_str(uri, S("")))};
        if (loc.path.len && parse_range(range, lsp_doc_utf8(doc), &loc.start, &loc.end))
            (*out)[n++] = loc;
    }
    return n;
}

typedef Array(LspSymbol) Symbols;

static void collect_symbols(const JsonValue *v, bool utf8, u32 depth, Symbols *out) {
    for (u32 i = 0; as_array(v) && depth < MAX_DEPTH && i < v->item_count; i++) {
        const JsonValue *it = v->items[i];
        LspSymbol sym = {.name = json_str(json_get(it, "name"), S("")),
                         .detail = json_str(json_get(it, "detail"), S("")),
                         .depth = depth};
        const JsonValue *range = json_get(it, "selectionRange");
        if (!range) range = json_path(it, "location.range"); // the older, flat form
        LspPos end;
        if (sym.name.len && parse_range(range, utf8, &sym.pos, &end)) array_push(out, sym);
        collect_symbols(json_get(it, "children"), utf8, depth + 1, out);
    }
}

u32 lsp_parse_symbols(const LspDoc *doc, const JsonValue *v, Arena *arena, LspSymbol **out) {
    Symbols list = {0};
    collect_symbols(v, lsp_doc_utf8(doc), 0, &list);
    u32 n = (u32)list.len;
    *out = arena_alloc_n(arena, LspSymbol, MAX(n, 1));
    if (n) memcpy(*out, list.items, n * sizeof(LspSymbol));
    array_free(&list);
    return n;
}

// --- text ---------------------------------------------------------------------

// Drops the ``` lines of Markdown code blocks; the rest reads well as it is.
static Str strip_fences(Str s, Arena *arena) {
    char *out = arena_push(arena, s.len + 1, 1);
    usize n = 0;
    while (s.len) {
        usize eol = str_find_char(s, '\n');
        Str line = str_sub(s, 0, eol == STR_NPOS ? s.len : eol + 1);
        s = str_sub(s, line.len, s.len);
        if (str_starts_with(str_trim(line), S("```"))) continue;
        memcpy(out + n, line.ptr, line.len);
        n += line.len;
    }
    return str_trim((Str){out, n});
}

Str lsp_parse_markup_rich(const JsonValue *v, Arena *arena, bool *markdown) {
    *markdown = false;
    if (!v) return S("");
    if (v->type == JSON_STRING) {
        *markdown = true; // a MarkedString
        return str_trim(v->string);
    }
    if (v->type == JSON_OBJECT) {
        Str s = str_trim(json_str(json_get(v, "value"), S("")));
        const JsonValue *language = json_get(v, "language");
        if (language) {
            // { language, value }: a piece of code.
            *markdown = true;
            return str_fmt(arena, "```%.*s\n%.*s\n```", STR_ARG(json_str(language, S(""))),
                           STR_ARG(s));
        }
        *markdown = !str_eq(json_str(json_get(v, "kind"), S("markdown")), S("plaintext"));
        return s;
    }
    Str out = S("");
    for (u32 i = 0; as_array(v) && i < v->item_count; i++) {
        if (v->items[i]->type == JSON_ARRAY) continue;
        bool md;
        Str part = lsp_parse_markup_rich(v->items[i], arena, &md);
        if (part.len && out.len) out = str_concat(arena, out, S("\n\n"));
        out = str_concat(arena, out, part);
        *markdown = true;
    }
    return out;
}

Str lsp_parse_markup(const JsonValue *v, Arena *arena) {
    if (!v) return S("");
    if (v->type == JSON_STRING) return strip_fences(v->string, arena);
    if (v->type == JSON_OBJECT) {
        const JsonValue *value = json_get(v, "value");
        Str s = json_str(value, S(""));
        return str_eq(json_str(json_get(v, "kind"), S("markdown")), S("plaintext"))
                   ? str_trim(s)
                   : strip_fences(s, arena);
    }
    Str out = S("");
    for (u32 i = 0; as_array(v) && i < v->item_count; i++) {
        if (v->items[i]->type == JSON_ARRAY) continue;
        Str part = lsp_parse_markup(v->items[i], arena);
        if (part.len && out.len) out = str_concat(arena, out, S("\n\n"));
        out = str_concat(arena, out, part);
    }
    return out;
}

bool lsp_parse_signature(const JsonValue *v, Arena *arena, LspSignature *out) {
    const JsonValue *list = as_array(json_get(v, "signatures"));
    if (!list || !list->item_count) return false;
    u32 index = MIN(to_u32(json_get(v, "activeSignature")), list->item_count - 1);
    const JsonValue *sig = list->items[index];
    *out = (LspSignature){.label = json_str(json_get(sig, "label"), S("")),
                          .documentation = lsp_parse_markup(json_get(sig, "documentation"), arena),
                          .index = index,
                          .count = list->item_count};
    const JsonValue *active = json_get(sig, "activeParameter");
    if (!active) active = json_get(v, "activeParameter");
    const JsonValue *param = json_at(json_get(sig, "parameters"), to_u32(active));
    const JsonValue *label = json_get(param, "label");
    if (label && label->type == JSON_STRING) {
        usize at = label->string.len ? str_find(out->label, label->string) : STR_NPOS;
        if (at != STR_NPOS) {
            out->param_start = (u32)at;
            out->param_end = (u32)(at + label->string.len);
        }
    } else if (as_array(label)) {
        // UTF-16 offsets into the signature's label.
        Rope rope = rope_from_str(out->label);
        u32 a = rope_point_utf16_to_offset(&rope, (TextPointUtf16){0, to_u32(json_at(label, 0))});
        u32 b = rope_point_utf16_to_offset(&rope, (TextPointUtf16){0, to_u32(json_at(label, 1))});
        rope_free(&rope);
        if (a < b) out->param_start = a, out->param_end = b;
    }
    return out->label.len > 0;
}

// --- edits --------------------------------------------------------------------

bool lsp_parse_text_edits(const JsonValue *v, bool utf8, Arena *arena, LspTextEdit **out,
                          u32 *count) {
    *count = 0;
    *out = arena_alloc_n(arena, LspTextEdit, as_array(v) ? MAX(v->item_count, 1) : 1);
    if (!as_array(v)) return false;
    for (u32 i = 0; i < v->item_count; i++) {
        const JsonValue *text = json_get(v->items[i], "newText");
        LspTextEdit e;
        if (!text || text->type != JSON_STRING ||
            !parse_range(json_get(v->items[i], "range"), utf8, &e.start, &e.end))
            return false;
        e.text = text_normalize_newlines(arena, text->string);
        (*out)[(*count)++] = e;
    }
    return true;
}

typedef struct SortedEdit {
    Replacement r;
    u32 order;
} SortedEdit;

static int edit_cmp(const void *a_, const void *b_) {
    const SortedEdit *a = a_, *b = b_;
    if (a->r.start != b->r.start) return a->r.start < b->r.start ? -1 : 1;
    // Insertions at a point come before a replacement that starts there, and
    // keep the order the server gave them.
    if (a->r.end != b->r.end) return a->r.end < b->r.end ? -1 : 1;
    return a->order < b->order ? -1 : 1;
}

bool lsp_resolve_edits(const Rope *text, const LspTextEdit *edits, u32 count, Arena *arena,
                       Replacement **out) {
    SortedEdit *sorted = malloc(MAX(count, 1) * sizeof *sorted);
    ASSERT(sorted);
    bool ok = true;
    for (u32 i = 0; i < count; i++) {
        Replacement r = {lsp_pos_offset(text, edits[i].start), lsp_pos_offset(text, edits[i].end),
                         edits[i].text};
        ok &= r.start <= r.end;
        sorted[i] = (SortedEdit){r, i};
    }
    qsort(sorted, count, sizeof *sorted, edit_cmp);
    *out = arena_alloc_n(arena, Replacement, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        if (i && sorted[i].r.start < sorted[i - 1].r.end) ok = false;
        (*out)[i] = sorted[i].r;
    }
    free(sorted);
    return ok;
}

// Edits for a file already listed are added to its entry.
static bool add_file_edits(LspWorkspaceEdit *we, Str uri, i64 version, const JsonValue *edits,
                           bool utf8, Arena *arena) {
    LspFileEdit f = {.path = lsp_uri_to_path(arena, uri), .version = version};
    if (!f.path.len || !lsp_parse_text_edits(edits, utf8, arena, &f.edits, &f.count)) return false;
    if (!f.count) return true;
    for (u32 i = 0; i < we->count; i++) {
        LspFileEdit *have = &we->files[i];
        if (!str_eq(have->path, f.path)) continue;
        LspTextEdit *all = arena_alloc_n(arena, LspTextEdit, have->count + f.count);
        memcpy(all, have->edits, have->count * sizeof *all);
        memcpy(all + have->count, f.edits, f.count * sizeof *all);
        have->edits = all;
        have->count += f.count;
        return true;
    }
    we->steps[we->step_count++] = (LspEditStep){false, we->count};
    we->files[we->count++] = f;
    return true;
}

// A CreateFile, RenameFile or DeleteFile; false when it is malformed or not about files.
static bool add_file_op(LspWorkspaceEdit *we, const JsonValue *d, Arena *arena) {
    Str kind = json_str(json_get(d, "kind"), S(""));
    const JsonValue *options = json_get(d, "options");
    LspFileOp op = {
        .overwrite = json_bool(json_get(options, "overwrite"), false),
        .ignore_if_exists = json_bool(json_get(options, "ignoreIfExists"), false),
        .recursive = json_bool(json_get(options, "recursive"), false),
        .ignore_if_missing = json_bool(json_get(options, "ignoreIfNotExists"), false),
    };
    if (str_eq(kind, S("create"))) {
        op.kind = LSP_OP_CREATE;
    } else if (str_eq(kind, S("rename"))) {
        op.kind = LSP_OP_RENAME;
        op.path = lsp_uri_to_path(arena, json_str(json_get(d, "oldUri"), S("")));
        op.to = lsp_uri_to_path(arena, json_str(json_get(d, "newUri"), S("")));
        if (!op.path.len || !op.to.len) return false;
    } else if (str_eq(kind, S("delete"))) {
        op.kind = LSP_OP_DELETE;
    } else {
        return false;
    }
    if (op.kind != LSP_OP_RENAME)
        op.path = lsp_uri_to_path(arena, json_str(json_get(d, "uri"), S("")));
    if (!op.path.len) return false;
    we->steps[we->step_count++] = (LspEditStep){true, we->op_count};
    we->ops[we->op_count++] = op;
    return true;
}

bool lsp_parse_workspace_edit(const JsonValue *v, bool utf8, Arena *arena, LspWorkspaceEdit *out) {
    *out = (LspWorkspaceEdit){0};
    if (!v || v->type != JSON_OBJECT) return false;
    const JsonValue *docs = as_array(json_get(v, "documentChanges"));
    const JsonValue *changes = json_get(v, "changes");
    if (docs) {
        u32 n = MAX(docs->item_count, 1);
        out->files = arena_alloc_n(arena, LspFileEdit, n);
        out->ops = arena_alloc_n(arena, LspFileOp, n);
        out->steps = arena_alloc_n(arena, LspEditStep, n);
        for (u32 i = 0; i < docs->item_count; i++) {
            const JsonValue *d = docs->items[i];
            bool ok = json_get(d, "kind")
                          ? add_file_op(out, d, arena)
                          : add_file_edits(out, json_str(json_path(d, "textDocument.uri"), S("")),
                                           json_int(json_path(d, "textDocument.version"), -1),
                                           json_get(d, "edits"), utf8, arena);
            if (!ok) return false;
        }
    } else if (changes && changes->type == JSON_OBJECT) {
        u32 n = MAX(changes->member_count, 1);
        out->files = arena_alloc_n(arena, LspFileEdit, n);
        out->steps = arena_alloc_n(arena, LspEditStep, n);
        for (u32 i = 0; i < changes->member_count; i++)
            if (!add_file_edits(out, changes->members[i].key, -1, changes->members[i].value, utf8,
                                arena))
                return false;
    }
    return true;
}

// --- the steps of a workspace edit, played before they are made ---------------

typedef enum PathEventKind { PATH_CREATED, PATH_REMOVED, PATH_MOVED } PathEventKind;
typedef struct PathEvent {
    PathEventKind kind;
    Str path, to; // to: where PATH_MOVED moved it
} PathEvent;

// Whether path is under folder (and not folder itself).
static bool path_under(Str path, Str folder) {
    return path.len > folder.len && str_starts_with(path, folder) && path.ptr[folder.len] == '/';
}

// What is at path after the events so far, and in *origin where its text is on disk now:
// the latest event that says wins, else the disk.
static LspPathState plan_lookup(const PathEvent *events, u32 count, LspDiskFn disk, void *user,
                                Arena *arena, Str path, Str *origin) {
    const LspPathState none = {0};
    for (u32 i = count; i-- > 0;) {
        const PathEvent *e = &events[i];
        if (e->kind == PATH_MOVED && (str_eq(path, e->to) || path_under(path, e->to))) {
            // It was at its old name before this.
            path = str_fmt(arena, "%.*s%.*s", STR_ARG(e->path),
                           STR_ARG(str_sub(path, e->to.len, path.len)));
        } else if (e->kind == PATH_MOVED) {
            if (str_eq(path, e->path) || path_under(path, e->path)) return none;
        } else if (path_under(path, e->path)) {
            return none; // inside a file just made, or a folder removed
        } else if (str_eq(path, e->path)) {
            *origin = (Str){0};
            return e->kind == PATH_CREATED ? (LspPathState){true, false} : none;
        }
    }
    *origin = path;
    return disk(user, path);
}

bool lsp_plan_workspace_edit(const LspWorkspaceEdit *we, LspDiskFn disk, void *user, Arena *arena,
                             LspEditPlan *out, Str *error) {
    out->skip = arena_alloc_n(arena, bool, MAX(we->step_count, 1));
    out->origin = arena_alloc_n(arena, Str, MAX(we->count, 1));
    // Each step adds two events at most.
    PathEvent *events = arena_alloc_n(arena, PathEvent, 2 * (usize)we->step_count + 1);
    u32 n = 0;
    for (u32 i = 0; i < we->step_count; i++) {
        LspEditStep step = we->steps[i];
        Str origin;
        if (!step.is_op) {
            const LspFileEdit *f = &we->files[step.index];
            LspPathState st = plan_lookup(events, n, disk, user, arena, f->path, &origin);
            if (!st.exists || st.is_dir) {
                *error = str_fmt(arena, "%.*s is not there to change", STR_ARG(f->path));
                return false;
            }
            out->origin[step.index] = origin;
            continue;
        }
        const LspFileOp *op = &we->ops[step.index];
        LspPathState at = plan_lookup(events, n, disk, user, arena, op->path, &origin);
        if (op->kind == LSP_OP_DELETE) {
            if (!at.exists) {
                out->skip[i] = op->ignore_if_missing;
                if (out->skip[i]) continue;
                *error = str_fmt(arena, "%.*s is not there to delete", STR_ARG(op->path));
                return false;
            }
            if (at.is_dir && !op->recursive) {
                *error = str_fmt(arena, "%.*s is a folder", STR_ARG(op->path));
                return false;
            }
            events[n++] = (PathEvent){PATH_REMOVED, op->path, {0}};
            continue;
        }
        Str target = op->kind == LSP_OP_RENAME ? op->to : op->path;
        if (op->kind == LSP_OP_RENAME) {
            if (!at.exists) {
                *error = str_fmt(arena, "%.*s is not there to rename", STR_ARG(op->path));
                return false;
            }
            if (str_eq(op->to, op->path) || path_under(op->to, op->path)) {
                *error = str_fmt(arena, "%.*s cannot move into itself", STR_ARG(op->path));
                return false;
            }
            at = plan_lookup(events, n, disk, user, arena, op->to, &origin);
        }
        if (at.exists && at.is_dir && op->kind == LSP_OP_CREATE && !op->ignore_if_exists) {
            *error = str_fmt(arena, "%.*s is a folder", STR_ARG(target));
            return false;
        }
        if (at.exists && (!op->overwrite || at.is_dir)) {
            out->skip[i] = op->ignore_if_exists;
            if (out->skip[i]) continue;
            *error = str_fmt(arena, "%.*s already exists", STR_ARG(target));
            return false;
        }
        if (at.exists) events[n++] = (PathEvent){PATH_REMOVED, target, {0}};
        events[n++] = op->kind == LSP_OP_RENAME ? (PathEvent){PATH_MOVED, op->path, op->to}
                                                : (PathEvent){PATH_CREATED, op->path, {0}};
    }
    return true;
}

// --- completion ---------------------------------------------------------------

u32 lsp_parse_completion(const LspReply *reply, Arena *arena, LspCompletionItem **out,
                         bool *incomplete) {
    const JsonValue *v = reply->result, *list = as_array(v) ? v : as_array(json_get(v, "items"));
    bool utf8 = lsp_doc_utf8(reply->doc);
    *incomplete = json_bool(json_get(v, "isIncomplete"), false);
    // Defaults shared by every item (protocol 3.17).
    const JsonValue *def = json_get(v, "itemDefaults");
    u32 n = 0, count = list ? list->item_count : 0;
    *out = arena_alloc_n(arena, LspCompletionItem, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *it = list->items[i];
        LspCompletionItem item = {
            .label = json_str(json_get(it, "label"), S("")), .raw = it, .doc = reply->doc};
        if (!item.label.len) continue;
        item.detail = json_str(json_get(it, "detail"), S(""));
        item.filter = json_str(json_get(it, "filterText"), item.label);
        item.sort = json_str(json_get(it, "sortText"), item.label);
        item.insert = json_str(json_get(it, "insertText"), str_trim(item.label));
        item.documentation =
            lsp_parse_markup_rich(json_get(it, "documentation"), arena, &item.doc_markdown);
        item.kind = to_u32(json_get(it, "kind"));
        const JsonValue *format = json_get(it, "insertTextFormat");
        item.snippet = json_int(format ? format : json_get(def, "insertTextFormat"), 1) == 2;
        item.deprecated = json_bool(json_get(it, "deprecated"), false);
        item.additional = as_array(json_get(it, "additionalTextEdits"));
        const JsonValue *edit = json_get(it, "textEdit");
        const JsonValue *range = json_get(edit, "range");
        if (!range) range = json_get(edit, "insert"); // an InsertReplaceEdit
        if (edit)
            item.insert = json_str(json_get(edit, "newText"), item.insert);
        else if (json_get(def, "editRange")) {
            range = json_path(def, "editRange.insert");
            if (!range) range = json_get(def, "editRange");
            item.insert = json_str(json_get(it, "textEditText"), item.insert);
        }
        LspPos a, b;
        if (parse_range(range, utf8, &a, &b)) {
            item.start = lsp_pos_offset(&reply->at.text, a);
            item.end = lsp_pos_offset(&reply->at.text, b);
            item.has_range = item.start <= item.end;
        }
        (*out)[n++] = item;
    }
    return n;
}

// --- inlay hints and semantic tokens --------------------------------------------

static int hint_cmp(const void *a_, const void *b_) {
    const LspHint *a = a_, *b = b_;
    return a->offset < b->offset ? -1 : a->offset > b->offset;
}

u32 lsp_parse_hints(const LspReply *reply, Arena *arena, LspHint **out) {
    const JsonValue *v = as_array(reply->result);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspHint, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *it = v->items[i], *label = json_get(it, "label");
        Str text = json_str(label, S(""));
        for (u32 k = 0; as_array(label) && k < label->item_count; k++)
            text = str_concat(arena, text, json_str(json_get(label->items[k], "value"), S("")));
        LspPos pos;
        if (!text.len || str_find_char(text, '\n') != STR_NPOS ||
            !lsp_parse_pos(json_get(it, "position"), lsp_doc_utf8(reply->doc), &pos))
            continue;
        if (json_bool(json_get(it, "paddingLeft"), false)) text = str_concat(arena, S(" "), text);
        if (json_bool(json_get(it, "paddingRight"), false)) text = str_concat(arena, text, S(" "));
        (*out)[n++] = (LspHint){lsp_pos_offset(&reply->at.text, pos), text};
    }
    qsort(*out, n, sizeof(LspHint), hint_cmp);
    return n;
}

static u8 token_style(Str type) {
    static const struct {
        const char *name;
        u8 style;
    } map[] = {{"namespace", SYN_type},      {"type", SYN_type},
               {"class", SYN_type},          {"enum", SYN_type},
               {"interface", SYN_type},      {"struct", SYN_type},
               {"typeParameter", SYN_type},  {"concept", SYN_type},
               {"parameter", SYN_variable},  {"variable", SYN_variable},
               {"property", SYN_property},   {"enumMember", SYN_constant},
               {"macro", SYN_constant},      {"function", SYN_function},
               {"method", SYN_function},     {"decorator", SYN_attribute},
               {"label", SYN_label},         {"builtinType", SYN_type},
               {"selfKeyword", SYN_keyword}, {"lifetime", SYN_label},
               {"typeAlias", SYN_type},      {"unresolvedReference", SYN_variable}};
    for (usize i = 0; i < ARRAY_LEN(map); i++)
        if (str_eq(type, str_from_cstr(map[i].name))) return map[i].style;
    // Keywords, strings, comments and the like: the grammar already knows,
    // and colors them in more detail (escapes in strings, for instance).
    return SYN_none;
}

void lsp_paint_tokens(const LspToken *tokens, u32 count, u32 start, u32 end, u8 *styles) {
    u32 lo = 0, hi = count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (tokens[mid].end <= start)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (; lo < count && tokens[lo].start < end; lo++) {
        u32 a = MAX(tokens[lo].start, start), b = MIN(tokens[lo].end, end);
        for (u32 i = a; i < b; i++)
            if (styles[i - start] != SYN_keyword) styles[i - start] = tokens[lo].style;
    }
}

u32 lsp_parse_tokens(const LspReply *reply, Arena *arena, LspToken **out) {
    const JsonValue *data = as_array(json_get(reply->result, "data"));
    const JsonValue *types = as_array(
        json_path(lsp_doc_capabilities(reply->doc), "semanticTokensProvider.legend.tokenTypes"));
    bool utf8 = lsp_doc_utf8(reply->doc);
    u32 count = data ? data->item_count / 5 : 0, ntypes = types ? types->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspToken, MAX(count, 1));
    u8 *styles = arena_push_zero(arena, ntypes + 1, 1);
    for (u32 i = 0; i < ntypes; i++) styles[i] = token_style(json_str(types->items[i], S("")));
    const Rope *text = &reply->at.text;
    u32 rows = rope_line_count(text);
    u64 row = 0, col = 0;
    u32 line_start = 0, line_end = rope_line_end(text, 0);
    for (u32 i = 0; i < count; i++) {
        JsonValue **t = data->items + (usize)i * 5;
        u32 drow = to_u32(t[0]), len = to_u32(t[2]), type = to_u32(t[3]);
        if (drow) {
            row += drow;
            col = 0;
            if (row >= rows) break;
            line_start = rope_line_start(text, (u32)row);
            line_end = rope_line_end(text, (u32)row);
        }
        col += to_u32(t[1]);
        if (type >= ntypes || !styles[type] || col > INT32_MAX) continue;
        LspToken tok = {.style = styles[type]};
        if (utf8) {
            tok.start = (u32)MIN(line_start + col, line_end);
            tok.end = (u32)MIN(line_start + col + len, line_end);
        } else {
            tok.start = lsp_pos_offset(text, (LspPos){(u32)row, (u32)col, false});
            tok.end =
                lsp_pos_offset(text, (LspPos){(u32)row, (u32)MIN(col + len, INT32_MAX), false});
        }
        // In order and apart, so they can be searched.
        if (tok.end > tok.start && (!n || tok.start >= (*out)[n - 1].end)) (*out)[n++] = tok;
    }
    return n;
}

// --- what more the servers say ------------------------------------------------

// A range of the request's snapshot; false when it is malformed or backwards.
static bool snapshot_range(const LspReply *reply, const JsonValue *v, u32 *start, u32 *end) {
    LspPos a, b;
    if (!parse_range(v, lsp_doc_utf8(reply->doc), &a, &b)) return false;
    *start = lsp_pos_offset(&reply->at.text, a);
    *end = lsp_pos_offset(&reply->at.text, b);
    return *start <= *end;
}

static int range_cmp(const void *a_, const void *b_) {
    const LspRange *a = a_, *b = b_;
    return a->start != b->start ? (a->start < b->start ? -1 : 1)
                                : (a->end < b->end ? -1 : a->end > b->end);
}

u32 lsp_parse_highlights(const LspReply *reply, Arena *arena, LspRange **out) {
    const JsonValue *v = as_array(reply->result);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspRange, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        LspRange r = {.kind = (u8)CLAMP(json_int(json_get(v->items[i], "kind"), 0), 0, 3)};
        if (snapshot_range(reply, json_get(v->items[i], "range"), &r.start, &r.end) &&
            r.end > r.start)
            (*out)[n++] = r;
    }
    qsort(*out, n, sizeof(LspRange), range_cmp);
    return n;
}

u32 lsp_parse_selection_ranges(const LspReply *reply, Arena *arena, LspRange **out) {
    // One SelectionRange per position asked for: only one is.
    const JsonValue *v = as_array(reply->result) ? json_at(reply->result, 0) : NULL;
    *out = arena_alloc_n(arena, LspRange, MAX_DEPTH);
    u32 n = 0;
    for (; v && n < MAX_DEPTH; v = json_get(v, "parent")) {
        LspRange r = {0};
        if (!snapshot_range(reply, json_get(v, "range"), &r.start, &r.end)) break;
        // Each one holds the one before; a server that says otherwise is not followed further.
        if (n && (r.start > (*out)[n - 1].start || r.end < (*out)[n - 1].end)) break;
        if (n && r.start == (*out)[n - 1].start && r.end == (*out)[n - 1].end) continue;
        (*out)[n++] = r;
    }
    return n;
}

static int lens_cmp(const void *a_, const void *b_) {
    const LspLens *a = a_, *b = b_;
    return a->offset < b->offset ? -1 : a->offset > b->offset;
}

// A Command: its title and name, empty when it is not one.
static void read_command(const JsonValue *c, Str *title, Str *command, const JsonValue **args) {
    *title = json_str(json_get(c, "title"), S(""));
    *command = json_str(json_get(c, "command"), S(""));
    const JsonValue *a = json_get(c, "arguments");
    *args = as_array(a);
}

u32 lsp_parse_lenses(const LspReply *reply, Arena *arena, LspLens **out) {
    const JsonValue *v = as_array(reply->result);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspLens, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *it = v->items[i];
        u32 start, end;
        if (!snapshot_range(reply, json_get(it, "range"), &start, &end)) continue;
        LspLens l = {.offset = start, .raw = it};
        read_command(json_get(it, "command"), &l.title, &l.command, &l.arguments);
        if (str_find_char(l.title, '\n') != STR_NPOS) continue;
        (*out)[n++] = l;
    }
    qsort(*out, n, sizeof(LspLens), lens_cmp);
    return n;
}

u32 lsp_parse_links(const LspReply *reply, Arena *arena, LspLink **out) {
    const JsonValue *v = as_array(reply->result);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspLink, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *it = v->items[i];
        LspLink l = {.target = json_str(json_get(it, "target"), S("")),
                     .tooltip = json_str(json_get(it, "tooltip"), S("")),
                     .raw = it};
        if (!snapshot_range(reply, json_get(it, "range"), &l.start, &l.end) || l.end == l.start)
            continue;
        (*out)[n++] = l;
    }
    return n;
}

static f32 channel(const JsonValue *color, const char *key) {
    const JsonValue *v = json_get(color, key);
    f64 n = v && v->type == JSON_NUMBER ? v->number : 0;
    return n >= 0 && n <= 1 ? (f32)n : n > 1 ? 1 : 0; // a NaN is 0
}

static int color_cmp(const void *a, const void *b) {
    const LspColor *x = a, *y = b;
    return (x->start > y->start) -
           (x->start < y->start); // mutate: ignore (equal starts: one is dropped)
}

u32 lsp_parse_colors(const LspReply *reply, Arena *arena, LspColor **out) {
    const JsonValue *v = as_array(reply->result);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspColor, MAX(count, 1)); // mutate: ignore (room, unused)
    for (u32 i = 0; i < count; i++) {
        const JsonValue *color = json_get(v->items[i], "color");
        LspColor c = {.red = channel(color, "red"),
                      .green = channel(color, "green"),
                      .blue = channel(color, "blue"),
                      .alpha = channel(color, "alpha")};
        if (color && snapshot_range(reply, json_get(v->items[i], "range"), &c.start, &c.end) &&
            c.end > c.start)
            (*out)[n++] = c;
    }
    qsort(*out, n, sizeof(LspColor), color_cmp);
    u32 kept = 0;
    for (u32 i = 0; i < n; i++)
        if (!kept || (*out)[i].start >= (*out)[kept - 1].end) (*out)[kept++] = (*out)[i];
    return kept;
}

u32 lsp_parse_linked_ranges(const LspReply *reply, Arena *arena, LspRange **out) {
    const JsonValue *v = as_array(json_get(reply->result, "ranges"));
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspRange, MAX(count, 1)); // mutate: ignore (room, unused)
    for (u32 i = 0; i < count; i++) {
        LspRange r = {0};
        if (!snapshot_range(reply, v->items[i], &r.start, &r.end) || r.end < r.start) return 0;
        (*out)[n++] = r;
    }
    qsort(*out, n, sizeof(LspRange), range_cmp);
    for (u32 i = 1; i < n; i++) {
        const LspRange *a = &(*out)[i - 1], *b = &(*out)[i];
        if (b->start < a->end || b->start == a->start || b->end - b->start != a->end - a->start)
            return 0;
    }
    return n < 2 ? 0 : n;
}

u32 lsp_parse_inline_completions(const LspReply *reply, Arena *arena, LspInlineCompletion **out) {
    // A list of items, or an object that holds one.
    const JsonValue *v = as_array(reply->result);
    if (!v) v = as_array(json_get(reply->result, "items"));
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspInlineCompletion, MAX(count, 1)); // mutate: ignore (the same)
    for (u32 i = 0; i < count; i++) {
        const JsonValue *text = json_get(v->items[i], "insertText");
        // A snippet comes as {"kind": "snippet", "value": "..."}.
        if (text && text->type == JSON_OBJECT) text = json_get(text, "value");
        LspInlineCompletion c = {.text = json_str(text, S(""))};
        if (!c.text.len) continue;
        const JsonValue *range = json_get(v->items[i], "range");
        c.has_range = range && snapshot_range(reply, range, &c.start, &c.end) && c.end >= c.start;
        if (range && !c.has_range) continue;
        (*out)[n++] = c;
    }
    return n;
}

u32 lsp_parse_folds(const JsonValue *v, Arena *arena, LspFold **out) {
    v = as_array(v);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspFold, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *s = json_get(v->items[i], "startLine"),
                        *e = json_get(v->items[i], "endLine");
        if (!s || s->type != JSON_NUMBER || !e || e->type != JSON_NUMBER) continue;
        LspFold f = {to_u32(s), to_u32(e)};
        if (f.end_row > f.start_row) (*out)[n++] = f;
    }
    return n;
}

bool lsp_parse_prepare_rename(const LspReply *reply, Arena *arena, LspPrepared *out) {
    UNUSED(arena);
    memset(out, 0, sizeof *out);
    const JsonValue *v = reply->result;
    if (!v || reply->error.len) return false;
    if (json_bool(json_get(v, "defaultBehavior"), false)) {
        out->default_behavior = true;
        return true;
    }
    // A Range, or { range, placeholder }.
    const JsonValue *range = json_get(v, "range") ? json_get(v, "range") : v;
    if (!snapshot_range(reply, range, &out->start, &out->end)) return false;
    out->placeholder = json_str(json_get(v, "placeholder"), S(""));
    if (str_find_char(out->placeholder, '\n') != STR_NPOS) out->placeholder = S("");
    return true;
}

u32 lsp_parse_hierarchy(const LspDoc *doc, const JsonValue *v, const char *key, Arena *arena,
                        LspHierarchyItem **out) {
    v = as_array(v);
    u32 count = v ? v->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, LspHierarchyItem, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        const JsonValue *it = key ? json_get(v->items[i], key) : v->items[i];
        LspHierarchyItem h = {.name = json_str(json_get(it, "name"), S("")),
                              .detail = json_str(json_get(it, "detail"), S("")),
                              .path = lsp_uri_to_path(arena, json_str(json_get(it, "uri"), S(""))),
                              .raw = it};
        LspPos end;
        if (!h.name.len || !h.path.len ||
            !parse_range(json_get(it, "selectionRange"), lsp_doc_utf8(doc), &h.start, &end))
            continue;
        (*out)[n++] = h;
    }
    return n;
}

// --- glob patterns -------------------------------------------------------------

// The end of a {...} or [...] that starts at i, or STR_NPOS.
static usize closing(Str g, usize i, char close) {
    for (usize k = i + 1; k < g.len; k++)
        if (g.ptr[k] == close) return k;
    return STR_NPOS;
}

// budget: calls left; patterns from a server must not take long whatever they are.
static bool glob_at(Str g, usize gi, Str p, usize pi, u32 *budget) {
    if (!*budget) return false;
    --*budget;
    while (gi < g.len) {
        char c = g.ptr[gi];
        if (c == '*' && gi + 1 < g.len && g.ptr[gi + 1] == '*') {
            // "**/" matches no folder or any number of them; a plain "**" anything.
            usize rest = gi + 2;
            bool slash = rest < g.len && g.ptr[rest] == '/';
            if (slash && glob_at(g, rest + 1, p, pi, budget)) return true;
            for (usize k = pi; k <= p.len; k++) {
                if (!slash && glob_at(g, rest, p, k, budget)) return true;
                if (slash && k < p.len && p.ptr[k] == '/' && glob_at(g, rest + 1, p, k + 1, budget))
                    return true;
            }
            return false;
        }
        if (c == '*') {
            for (usize k = pi; k <= p.len; k++) {
                if (glob_at(g, gi + 1, p, k, budget)) return true;
                if (k < p.len && p.ptr[k] == '/') break;
            }
            return false;
        }
        if (c == '{') {
            usize end = closing(g, gi, '}');
            if (end == STR_NPOS) return false;
            Str rest = str_sub(g, end + 1, g.len);
            for (usize a = gi + 1; a <= end;) {
                usize b = a;
                while (b < end && g.ptr[b] != ',') b++;
                // The alternative, then what follows the braces.
                ArenaMark scratch = scratch_begin(NULL);
                Str one =
                    str_fmt(scratch.arena, "%.*s%.*s", (int)(b - a), g.ptr + a, STR_ARG(rest));
                bool hit = glob_at(one, 0, p, pi, budget);
                scratch_end(scratch);
                if (hit) return true;
                a = b + 1;
            }
            return false;
        }
        if (pi >= p.len) return false;
        if (c == '[') {
            usize end = closing(g, gi, ']');
            if (end == STR_NPOS) return false;
            bool negate = gi + 1 < end && (g.ptr[gi + 1] == '!' || g.ptr[gi + 1] == '^');
            bool in = false;
            for (usize k = gi + 1 + negate; k < end; k++) {
                if (k + 2 < end && g.ptr[k + 1] == '-') {
                    in |= p.ptr[pi] >= g.ptr[k] && p.ptr[pi] <= g.ptr[k + 2];
                    k += 2;
                } else {
                    in |= p.ptr[pi] == g.ptr[k];
                }
            }
            if (in == negate || p.ptr[pi] == '/') return false;
            gi = end + 1;
            pi++;
            continue;
        }
        if (c == '?' ? p.ptr[pi] == '/' : c != p.ptr[pi]) return false;
        gi++;
        pi++;
    }
    return pi == p.len;
}

bool lsp_glob_match(Str glob, Str path) {
    u32 budget = 20000;
    return glob_at(glob, 0, path, 0, &budget);
}
