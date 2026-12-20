// refactor.c: Wye's own Python tools in the editor. Inspections (language/python_inspect.h) are
// problems beside the language server's, and their fixes are code actions; Extract Method,
// Change Signature and Move (language/python_refactor.h) ask in the picker and show their edits
// before they are made; postfix templates (language/python_postfix.h) come in completion, and
// live templates are snippets expanded with Tab, inserted by name or put around a selection.
#include "app/app.h"

#include "base/json.h"
#include "language/python_inspect.h"
#include "language/python_postfix.h"
#include "language/python_refactor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROJECT_TEXT_MAX (64u << 20) // bytes of Python read for one refactoring

// The inspections of one document, for the text of `edits` and the switches of `enabled`.
typedef struct Inspections {
    Arena *arena;
    PyFinding *found;
    Anchor *starts, *ends; // where each finding is now
    u32 count;
    usize edits; // the text edits the findings were made after
    u32 enabled;
    bool done;    // there are findings
    bool running; // a job inspects the text on the thread pool, which then owns this
    bool closed;  // the document was closed while it did
} Inspections;

// A multi-file change waiting for the person to look at it in the picker.
typedef struct PendingChange {
    Arena *arena;
    const char *what; // "Change Signature", "Move"
    PyChanges changes;
    Str *abs;  // per file of changes: its absolute path
    u64 *hash; // per file: the hash of the text the edits are for (0 for one created)
} PendingChange;

typedef struct Refactor {
    // Change Signature: the function, and the parameters being made.
    Arena *sig_arena;
    char *sig_path;
    Anchor sig_at;
    PySignature sig;
    Array(PyNewParam) params;
    u32 editing; // the parameter a question is about
    // Extract Method and Move: where they were asked.
    char *path;
    Anchor at, end;
    PendingChange pending;
} Refactor;

static Refactor *refactor_of(App *app) {
    if (!app->refactor) {
        app->refactor = calloc(1, sizeof *app->refactor);
        ASSERT(app->refactor);
    }
    return app->refactor;
}

static void pending_clear(PendingChange *p) {
    if (p->arena) arena_free(p->arena);
    *p = (PendingChange){0};
}

void refactor_shutdown(App *app) {
    Refactor *r = app->refactor;
    if (!r) return;
    if (r->sig_arena) arena_free(r->sig_arena);
    array_free(&r->params);
    free(r->sig_path);
    free(r->path);
    pending_clear(&r->pending);
    free(r);
    app->refactor = NULL;
}

void refactor_doc_free(OpenDoc *od) {
    Inspections *in = od->inspections;
    if (!in) return;
    od->inspections = NULL;
    if (in->arena) arena_free(in->arena);
    in->arena = NULL;
    if (in->running)
        in->closed = true; // the job frees it
    else
        free(in);
}

static bool is_python(App *app, const OpenDoc *od) {
    const Language *lang = od ? app_doc_language(app, od) : NULL;
    return lang && str_eq(language_name(lang), S("python"));
}

static Tab *python_tab(App *app, const char *what) {
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi || collab_is_remote(t->od) || !is_python(app, t->od)) {
        app_set_status(app, "%s works in a Python file", what);
        return NULL;
    }
    return t;
}

bool refactor_enabled(App *app, const char *action) {
    static const char *const python[] = {"extract-method", "change-signature", "move-definition",
                                         "code-actions"};
    static const char *const text[] = {"expand-template", "insert-template",
                                       "surround-with-template"};
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi || app->win->picker.open) return false;
    for (usize i = 0; i < ARRAY_LEN(python); i++)
        if (!strcmp(action, python[i])) return !collab_is_remote(t->od) && is_python(app, t->od);
    for (usize i = 0; i < ARRAY_LEN(text); i++)
        if (!strcmp(action, text[i])) return true;
    return false;
}

// --- inspections ------------------------------------------------------------------

static u32 enabled_inspections(const App *app, const OpenDoc *od) {
    const PythonSettings *p = &app->settings.python;
    bool on[PY_INSPECTION_COUNT] = {[PY_INSPECT_UNUSED_IMPORT] = p->inspect_unused_import,
                                    [PY_INSPECT_UNUSED_VARIABLE] = p->inspect_unused_variable,
                                    [PY_INSPECT_UNREACHABLE] = p->inspect_unreachable_code,
                                    [PY_INSPECT_REDECLARED] = p->inspect_redeclared,
                                    [PY_INSPECT_MUTABLE_DEFAULT] = p->inspect_mutable_default,
                                    [PY_INSPECT_NONE_COMPARISON] = p->inspect_none_comparison,
                                    [PY_INSPECT_SHADOWED_BUILTIN] = p->inspect_shadowed_builtin,
                                    [PY_INSPECT_UNDEFINED_NAME] = p->inspect_undefined_name};
    // A package's __init__.py imports what it re-exports.
    if (od->path && str_ends_with(str_from_cstr(od->path), S("/__init__.py")))
        on[PY_INSPECT_UNUSED_IMPORT] = false;
    u32 bits = 0;
    for (u32 i = 0; i < PY_INSPECTION_COUNT; i++) bits |= on[i] ? 1u << i : 0;
    return bits;
}

// Inspecting a large module takes long enough to be felt while typing: it is done on the thread
// pool, on a copy of the text.
typedef struct InspectJob {
    App *app;
    Inspections *in;
    Arena *arena;
    Str text;
    u32 enabled;
    usize edits;
    PyFinding *found;
    u32 count;
} InspectJob;

static void inspect_done(void *arg) {
    InspectJob *j = arg;
    App *app = j->app;
    Inspections *in = j->in;
    in->running = false;
    OpenDoc *od = NULL;
    for (usize i = 0; i < app->docs.len && !od && !in->closed; i++)
        if (app->docs.items[i]->inspections == in) od = app->docs.items[i];
    if (in->closed) free(in);
    // Findings for an older text are dropped; the next frame asks again.
    if (!od || buf_text_edit_count(od->doc->buf) != j->edits) {
        arena_free(j->arena);
        free(j);
        return;
    }
    if (in->arena) arena_free(in->arena);
    in->arena = j->arena;
    in->found = j->found;
    in->count = j->count;
    in->edits = j->edits;
    in->enabled = j->enabled;
    in->done = true;
    // Anchored, so that they move with the text until the next findings come.
    in->starts = arena_alloc_n(in->arena, Anchor, MAX(in->count, 1));
    in->ends = arena_alloc_n(in->arena, Anchor, MAX(in->count, 1));
    for (u32 i = 0; i < in->count; i++) {
        in->starts[i] = buf_anchor_at(od->doc->buf, in->found[i].start, BIAS_RIGHT);
        in->ends[i] = buf_anchor_at(od->doc->buf, in->found[i].end, BIAS_LEFT);
    }
    app->dirty = true;
    free(j);
}

static void inspect_work(void *arg) {
    InspectJob *j = arg;
    j->count = py_inspect(j->arena, j->text, j->enabled, &j->found);
    pool_post_main(j->app->pool, inspect_done, j);
}

// The latest findings for the document, anchored in its text; asked again on the thread pool
// when the text or the settings changed since. NULL when none are known for these settings.
static const Inspections *inspections(App *app, OpenDoc *od) {
    if (od->multi || od->review || od->compare || od->load || od->large || collab_is_remote(od) ||
        !is_python(app, od) || !app->pool)
        return NULL;
    if (!od->inspections) {
        od->inspections = calloc(1, sizeof *od->inspections);
        ASSERT(od->inspections);
    }
    Inspections *in = od->inspections;
    usize edits = buf_text_edit_count(od->doc->buf);
    u32 enabled = enabled_inspections(app, od);
    if (!enabled) return NULL;
    if (!in->running && !(in->done && in->edits == edits && in->enabled == enabled)) {
        InspectJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        *j = (InspectJob){app, in, arena_new(0), {0}, enabled, edits, NULL, 0};
        j->text = rope_to_str(buf_text(od->doc->buf), j->arena);
        in->running = true;
        pool_submit_named(app->pool, "Inspections", inspect_work, j);
    }
    return in->done && in->enabled == enabled ? in : NULL;
}

// The findings with fixes that apply to the text as it is now.
static const Inspections *current_inspections(App *app, OpenDoc *od) {
    const Inspections *in = inspections(app, od);
    return in && in->edits == buf_text_edit_count(od->doc->buf) ? in : NULL;
}

static int diagnostic_cmp(const void *a, const void *b) {
    const LspDiagnostic *x = a, *y = b;
    return (x->start > y->start) - (x->start < y->start);
}

u32 app_diagnostics(App *app, OpenDoc *od, const LspDoc *lsp, Arena *arena, LspDiagnostic **out) {
    LspDiagnostic *theirs = NULL;
    u32 n = lsp                          ? lsp_diagnostics(lsp, arena, &theirs)
            : od && collab_is_remote(od) ? collab_diagnostics(od, arena, &theirs)
                                         : 0;
    const Inspections *in = app && od ? inspections(app, od) : NULL;
    if (!in || !in->count) {
        *out = theirs;
        return n;
    }
    LspDiagnostic *all = arena_alloc_n(arena, LspDiagnostic, n + in->count);
    if (n) memcpy(all, theirs, n * sizeof *all);
    for (u32 i = 0; i < in->count; i++) {
        const PyFinding *f = &in->found[i];
        u32 start = buf_anchor_offset(od->doc->buf, in->starts[i]);
        u32 end = MAX(start, buf_anchor_offset(od->doc->buf, in->ends[i]));
        all[n + i] = (LspDiagnostic){
            start, end, (LspSeverity)f->severity,
            str_fmt(arena, "%.*s [wye %s]", STR_ARG(f->message), py_inspection_name(f->kind))};
    }
    qsort(all, n + in->count, sizeof *all, diagnostic_cmp);
    *out = all;
    return n + in->count;
}

Str refactor_problems_text(App *app, Arena *arena) {
    Tab *t = app_text_tab(app);
    if (!t) return S("");
    LspDiagnostic *d;
    u32 n = app_diagnostics(app, t->od, t->od->lsp, arena, &d);
    const Rope *rope = buf_text(t->od->doc->buf);
    Str out = S("");
    for (u32 i = 0; i < n; i++) {
        TextPoint p = rope_offset_to_point(rope, d[i].start);
        out = str_fmt(arena, "%.*s%s%u:%u %.*s", STR_ARG(out), i ? "; " : "", p.row + 1, p.col + 1,
                      STR_ARG(d[i].message));
    }
    return out;
}

// A fix as an LSP code action whose edit is in this file, for the code action list.
static Str fix_action(Arena *arena, const OpenDoc *od, const PyFix *fix) {
    const Rope *rope = buf_text(od->doc->buf);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "title");
    json_write_str(&w, fix->title);
    json_key(&w, "kind");
    json_write_str(&w, S("quickfix"));
    json_key(&w, "edit");
    json_begin_object(&w);
    json_key(&w, "changes");
    json_begin_object(&w);
    json_key(&w, str_cstr(arena, lsp_path_to_uri(arena, str_from_cstr(od->path))));
    json_begin_array(&w);
    for (u32 i = 0; i < fix->count; i++) {
        TextPoint a = rope_offset_to_point(rope, fix->edits[i].start);
        TextPoint z = rope_offset_to_point(rope, fix->edits[i].end);
        json_begin_object(&w);
        json_key(&w, "range");
        json_begin_object(&w);
        json_key(&w, "start");
        json_begin_object(&w);
        json_key(&w, "line");
        json_write_int(&w, a.row);
        json_key(&w, "character");
        json_write_int(&w, a.col);
        json_end_object(&w);
        json_key(&w, "end");
        json_begin_object(&w);
        json_key(&w, "line");
        json_write_int(&w, z.row);
        json_key(&w, "character");
        json_write_int(&w, z.col);
        json_end_object(&w);
        json_end_object(&w);
        json_key(&w, "newText");
        json_write_str(&w, fix->edits[i].text);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    json_end_object(&w);
    json_end_object(&w);
    Str s = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

u32 refactor_code_actions(App *app, Tab *t, u32 start, u32 end, Arena *arena, const JsonValue **out,
                          u32 cap) {
    if (!t->od->path) return 0;
    const Inspections *in = current_inspections(app, t->od);
    u32 n = 0;
    for (u32 i = 0; in && i < in->count && n < cap; i++) {
        const PyFinding *f = &in->found[i];
        if (f->end < start || f->start > end) continue;
        for (u32 k = 0; k < f->fix_count && n < cap; k++) {
            Str json = fix_action(arena, t->od, &f->fixes[k]);
            const JsonValue *v = json_parse(arena, json, NULL);
            if (v) out[n++] = v;
        }
    }
    return n;
}

// --- the project's Python files -------------------------------------------------------

typedef struct ProjectTexts {
    PyFileText *files;
    char **abs;
    u32 count;
} ProjectTexts;

static Str doc_or_disk(App *app, Arena *arena, const char *abs, bool *ok) {
    OpenDoc *od = app_find_doc(app, abs);
    *ok = true;
    if (od && !od->load) return rope_to_str(buf_text(od->doc->buf), arena);
    Str text;
    if (os_read_file(arena, abs, &text)) return text;
    *ok = false;
    return S("");
}

// Every .py file of the project, with its text as Wye has it (unsaved edits included).
static bool project_texts(App *app, Arena *arena, const char *must_have, ProjectTexts *out,
                          u32 *index) {
    *out = (ProjectTexts){0};
    *index = UINT32_MAX;
    const ProjectSnapshot *snap = app->project;
    u32 cap = snap ? MIN(snap->count, PY_PROJECT_FILES_MAX) : 0;
    out->files = arena_alloc_n(arena, PyFileText, cap + 1);
    out->abs = arena_alloc_n(arena, char *, cap + 1);
    usize total = 0;
    for (u32 i = 0; snap && i < snap->count && out->count < cap; i++) {
        const ProjectEntry *e = &snap->entries[i];
        if (e->is_dir || !str_ends_with(e->path, S(".py"))) continue;
        char *abs = str_cstr(arena, project_abs_path(snap, app->root, arena, e->path));
        bool ok;
        Str text = doc_or_disk(app, arena, abs, &ok);
        if (!ok) continue;
        total += text.len;
        if (total > PROJECT_TEXT_MAX) {
            app_set_status(app, "the project has more Python than one refactoring reads");
            return false;
        }
        if (!strcmp(abs, must_have)) *index = out->count;
        out->abs[out->count] = abs;
        out->files[out->count++] = (PyFileText){str_dup(arena, e->path), text};
    }
    // A file outside the project's scan (ignored, or not saved there yet) is still the one.
    if (*index == UINT32_MAX) {
        bool ok;
        Str text = doc_or_disk(app, arena, must_have, &ok);
        Str rel = project_rel_path(snap, app->root, arena, str_from_cstr(must_have));
        if (!ok) return false;
        *index = out->count;
        out->abs[out->count] = str_cstr(arena, str_from_cstr(must_have));
        out->files[out->count++] = (PyFileText){rel, text};
    }
    return true;
}

// --- reviewing a change before it is made ---------------------------------------------------

static LspPos pos_in(Str text, u32 offset) {
    LspPos p = {0, 0, true};
    for (u32 i = 0; i < offset && i < text.len; i++) {
        if (text.ptr[i] == '\n') {
            p.row++;
            p.col = 0;
        } else {
            p.col++;
        }
    }
    return p;
}

static void apply_pending(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    UNUSED(text);
    Refactor *r = refactor_of(app);
    PendingChange *p = &r->pending;
    if (!p->arena) return;
    ArenaMark scratch = scratch_begin(NULL);
    LspWorkspaceEdit we = {0};
    const PyChanges *c = &p->changes;
    we.files = arena_alloc_n(scratch.arena, LspFileEdit, c->count + 1);
    we.ops = arena_alloc_n(scratch.arena, LspFileOp, 1);
    we.steps = arena_alloc_n(scratch.arena, LspEditStep, c->count + 2);
    bool same = true;
    for (u32 i = 0; i < c->count; i++) {
        const PyFileChange *f = &c->files[i];
        Str now = S("");
        if (f->file != UINT32_MAX) {
            bool ok;
            now = doc_or_disk(app, scratch.arena, str_cstr(scratch.arena, p->abs[i]), &ok);
            same &= ok && str_hash(now) == p->hash[i];
        } else {
            we.ops[0] = (LspFileOp){.kind = LSP_OP_CREATE, .path = p->abs[i]};
            we.steps[we.step_count++] = (LspEditStep){true, 0};
            we.op_count = 1;
        }
        LspTextEdit *edits = arena_alloc_n(scratch.arena, LspTextEdit, f->count);
        for (u32 k = 0; k < f->count; k++)
            edits[k] = (LspTextEdit){pos_in(now, f->edits[k].start), pos_in(now, f->edits[k].end),
                                     f->edits[k].text};
        we.files[we.count] = (LspFileEdit){p->abs[i], -1, edits, f->count};
        we.steps[we.step_count++] = (LspEditStep){false, we.count++};
    }
    u32 places = 0;
    if (!same)
        app_set_status(app, "a file changed since the change was shown; nothing was changed");
    else if (assist_apply_edit(app, &we, &places))
        app_set_status(app, "%s: changed %u places in %u files; save all to write them", p->what,
                       places, c->count);
    scratch_end(scratch);
    pending_clear(p);
}

// The line an edit lands on once the file's edits are made, for the list of changes.
static Str line_after(Arena *arena, Str text, const PyFileChange *f, u32 k) {
    Str out = S("");
    u32 at = 0, where = 0;
    for (u32 i = 0; i < f->count; i++) {
        out = str_concat(arena, out, str_sub(text, at, f->edits[i].start));
        if (i == k) where = (u32)out.len;
        out = str_concat(arena, out, f->edits[i].text);
        at = f->edits[i].end;
    }
    out = str_concat(arena, out, str_sub(text, at, text.len));
    u32 a = where, z = where;
    while (a > 0 && out.ptr[a - 1] != '\n') a--;
    // An edit that only takes lines away shows the line that follows.
    while (z < out.len && out.ptr[z] != '\n') z++;
    return str_trim(str_sub(out, a, z));
}

// Shows the change's edits, file by file, and what it left alone; Enter makes them all.
static void review_change(App *app, const char *what, const ProjectTexts *pt, Arena *from,
                          const PyChanges *c) {
    Refactor *r = refactor_of(app);
    pending_clear(&r->pending);
    PendingChange *p = &r->pending;
    p->arena = arena_new(0);
    p->what = what;
    p->changes.count = c->count;
    p->changes.files = arena_alloc_n(p->arena, PyFileChange, c->count + 1);
    p->abs = arena_alloc_n(p->arena, Str, c->count + 1);
    p->hash = arena_alloc_n(p->arena, u64, c->count + 1);
    u32 edits = 0;
    for (u32 i = 0; i < c->count; i++) {
        PyFileChange f = c->files[i];
        Replacement *copy = arena_alloc_n(p->arena, Replacement, f.count + 1);
        for (u32 k = 0; k < f.count; k++)
            copy[k] =
                (Replacement){f.edits[k].start, f.edits[k].end, str_dup(p->arena, f.edits[k].text)};
        f.edits = copy;
        f.path = str_dup(p->arena, f.path);
        p->changes.files[i] = f;
        p->abs[i] = f.file == UINT32_MAX
                        ? project_abs_path(app->project, app->root, p->arena, f.path)
                        : str_dup(p->arena, str_from_cstr(pt->abs[f.file]));
        p->hash[i] = f.file == UINT32_MAX ? 0 : str_hash(pt->files[f.file].text);
        edits += f.count;
    }
    array_clear(&app->win->picker.all);
    PickItem head = {.ref = 0};
    snprintf(head.label, sizeof head.label, "Make the change: %u edit%s in %u file%s", edits,
             edits == 1 ? "" : "s", c->count, c->count == 1 ? "" : "s");
    array_push(&app->win->picker.all, head);
    for (u32 i = 0; i < c->count; i++) {
        const PyFileChange *f = &c->files[i];
        Str text = f->file == UINT32_MAX ? S("") : pt->files[f->file].text;
        for (u32 k = 0; k < f->count && app->win->picker.all.len < 500; k++) {
            PickItem item = {.ref = 1};
            Str line = f->file == UINT32_MAX ? S("(a new file)") : line_after(from, text, f, k);
            snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(line.len, 300), line.ptr);
            snprintf(item.detail, sizeof item.detail, "%.*s:%u", (int)MIN(f->path.len, 50),
                     f->path.ptr,
                     f->file == UINT32_MAX ? 1 : pos_in(text, f->edits[k].start).row + 1);
            array_push(&app->win->picker.all, item);
        }
    }
    for (u32 i = 0; i < c->problem_count && app->win->picker.all.len < 600; i++) {
        PickItem item = {.ref = 2};
        snprintf(item.label, sizeof item.label, "left as it is: %.*s",
                 (int)MIN(c->problems[i].len, 280), c->problems[i].ptr);
        array_push(&app->win->picker.all, item);
    }
    char title[160];
    snprintf(title, sizeof title, "%s: Enter makes every change listed, Escape none", what);
    picker_open_list(app, title, apply_pending);
}

// --- Extract Method ------------------------------------------------------------------------

static void extract_answer(App *app, const PickItem *item, Str name) {
    UNUSED(item);
    Refactor *r = refactor_of(app);
    Tab *t = app_text_tab(app);
    name = str_trim(name);
    if (!t || !t->od->path || !r->path || strcmp(t->od->path, r->path) || !name.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    const Buffer *buf = t->od->doc->buf;
    u32 s = buf_anchor_offset(buf, r->at), e = buf_anchor_offset(buf, r->end);
    Str text = rope_to_str(buf_text(buf), scratch.arena);
    Replacement *edits;
    u32 count;
    Str error;
    if (py_extract_method(scratch.arena, text, s, e, name, &edits, &count, &error)) {
        app_edit_doc(app, t->od, edits, count);
        app_set_status(app, "extracted %.*s", STR_ARG(name));
    } else {
        app_set_status(app, "cannot extract: %.*s", STR_ARG(error));
    }
    scratch_end(scratch);
}

void act_extract_method(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = python_tab(app, "Extract Method");
    if (!t) return;
    if (!t->od->path) {
        app_set_status(app, "save the file first");
        return;
    }
    SelRange sel = editor_primary(t->ed);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    Replacement *edits;
    u32 count;
    Str error;
    if (!py_extract_method(scratch.arena, text, sel.start, sel.end, S(""), &edits, &count,
                           &error)) {
        app_set_status(app, "cannot extract: %.*s", STR_ARG(error));
        scratch_end(scratch);
        return;
    }
    scratch_end(scratch);
    Refactor *r = refactor_of(app);
    free(r->path);
    r->path = strdup(t->od->path);
    r->at = buf_anchor_at(t->od->doc->buf, sel.start, BIAS_LEFT);
    r->end = buf_anchor_at(t->od->doc->buf, sel.end, BIAS_RIGHT);
    picker_open(app, PICK_INPUT, "Extract Method: the new function's name", extract_answer);
    array_clear(&app->win->picker.items);
    editor_insert(app->win->picker.query, S("extracted"));
    editor_select_all(app->win->picker.query);
}

// --- Change Signature ---------------------------------------------------------------------

enum { SIG_APPLY, SIG_RENAME, SIG_REMOVE, SIG_UP, SIG_DEFAULT, SIG_ADD };

static Str signature_text(Arena *arena, const Refactor *r) {
    Str out = str_fmt(arena, "%.*s(", STR_ARG(r->sig.name));
    bool any = r->sig.self_name.len;
    if (any) out = str_concat(arena, out, r->sig.self_name);
    for (usize i = 0; i < r->params.len; i++) {
        const PyNewParam *p = &r->params.items[i];
        PyParamKind kind = p->from >= 0 ? r->sig.params[p->from].kind : PY_PARAM_PLAIN;
        out = str_fmt(arena, "%.*s%s%s%.*s%s%.*s", STR_ARG(out), any ? ", " : "",
                      kind == PY_PARAM_ARGS     ? "*"
                      : kind == PY_PARAM_KWARGS ? "**"
                                                : "",
                      STR_ARG(p->name), p->default_value.len ? "=" : "", STR_ARG(p->default_value));
        any = true;
    }
    return str_concat(arena, out, S(")"));
}

static void signature_menu(App *app);

static Str keep(Refactor *r, Str s) {
    return str_dup(r->sig_arena, str_trim(s));
}

static void signature_input(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Refactor *r = refactor_of(app);
    text = str_trim(text);
    u32 what = r->editing >> 16, i = r->editing & 0xffff;
    if (what == SIG_ADD) {
        // name, or name=default; without a default the calls need a value, asked next.
        usize eq = str_find_char(text, '=');
        Str name = str_trim(str_sub(text, 0, eq)),
            def = eq < text.len ? str_sub(text, eq + 1, text.len) : S("");
        if (!name.len) return signature_menu(app);
        PyNewParam p = {keep(r, name), {0}, keep(r, def), -1, {0}};
        array_push(&r->params, p);
        if (!p.default_value.len) {
            r->editing = (SIG_DEFAULT << 16) | (u32)(r->params.len - 1) | 0x8000;
            char title[160];
            snprintf(title, sizeof title, "The value every call passes for %.*s", STR_ARG(p.name));
            picker_open(app, PICK_INPUT, title, signature_input);
            return;
        }
    } else if (i & 0x8000) {
        i &= 0x7fff;
        if (i < r->params.len) r->params.items[i].call_value = keep(r, text);
    } else if (i < r->params.len && what == SIG_RENAME && text.len) {
        r->params.items[i].name = keep(r, text);
    } else if (i < r->params.len && what == SIG_DEFAULT) {
        r->params.items[i].default_value = keep(r, text);
    }
    signature_menu(app);
}

static void ask_param(App *app, u32 what, u32 i, const char *title, Str start) {
    Refactor *r = refactor_of(app);
    r->editing = (what << 16) | i;
    picker_open(app, PICK_INPUT, title, signature_input);
    array_clear(&app->win->picker.items);
    editor_insert(app->win->picker.query, start);
    editor_select_all(app->win->picker.query);
}

static void apply_signature(App *app) {
    Refactor *r = refactor_of(app);
    OpenDoc *od = r->sig_path ? app_find_doc(app, r->sig_path) : NULL;
    if (!od) {
        app_set_status(app, "the file of the function is no longer open");
        return;
    }
    Arena *arena = arena_new(0);
    ProjectTexts pt;
    u32 index;
    PyChanges c;
    Str error;
    if (project_texts(app, arena, r->sig_path, &pt, &index)) {
        u32 at = buf_anchor_offset(od->doc->buf, r->sig_at);
        if (py_change_signature(arena, pt.files, pt.count, index, at, r->params.items,
                                (u32)r->params.len, &c, &error))
            review_change(app, "Change Signature", &pt, arena, &c);
        else
            app_set_status(app, "cannot change the signature: %.*s", STR_ARG(error));
    }
    arena_free(arena);
}

static void signature_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Refactor *r = refactor_of(app);
    u32 what = item->ref >> 16, i = item->ref & 0xffff;
    if (what != SIG_APPLY && what != SIG_ADD && i >= r->params.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    switch (what) {
    case SIG_APPLY:
        apply_signature(app);
        break;
    case SIG_RENAME:
        ask_param(app, SIG_RENAME, i, "Rename the parameter to", r->params.items[i].name);
        break;
    case SIG_REMOVE:
        array_remove(&r->params, i);
        signature_menu(app);
        break;
    case SIG_UP:
        if (i > 0) {
            PyNewParam tmp = r->params.items[i];
            r->params.items[i] = r->params.items[i - 1];
            r->params.items[i - 1] = tmp;
        }
        signature_menu(app);
        break;
    case SIG_DEFAULT:
        ask_param(
            app, SIG_DEFAULT, i,
            str_cstr(scratch.arena, str_fmt(scratch.arena, "Default value of %.*s (empty for none)",
                                            STR_ARG(r->params.items[i].name))),
            r->params.items[i].default_value);
        break;
    case SIG_ADD:
        ask_param(app, SIG_ADD, 0, "New parameter: name, or name=default", S(""));
        break;
    }
    scratch_end(scratch);
}

static void signature_menu(App *app) {
    Refactor *r = refactor_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    array_clear(&app->win->picker.all);
    PickItem apply = {.ref = SIG_APPLY << 16};
    Str sig = signature_text(scratch.arena, r);
    snprintf(apply.label, sizeof apply.label, "Review the change: %.*s", (int)MIN(sig.len, 280),
             sig.ptr);
    array_push(&app->win->picker.all, apply);
    for (usize i = 0; i < r->params.len; i++) {
        const PyNewParam *p = &r->params.items[i];
        static const struct {
            u32 what;
            const char *label;
        } k_items[] = {{SIG_RENAME, "Rename %.*s"},
                       {SIG_DEFAULT, "Default value of %.*s"},
                       {SIG_UP, "Move %.*s left"},
                       {SIG_REMOVE, "Remove %.*s"}};
        for (usize k = 0; k < ARRAY_LEN(k_items); k++) {
            if (k_items[k].what == SIG_UP && i == 0) continue;
            PickItem item = {.ref = (k_items[k].what << 16) | (u32)i};
            snprintf(item.label, sizeof item.label, k_items[k].label, (int)MIN(p->name.len, 200),
                     p->name.ptr);
            if (p->from < 0) snprintf(item.detail, sizeof item.detail, "new");
            array_push(&app->win->picker.all, item);
        }
    }
    PickItem add = {.ref = SIG_ADD << 16};
    snprintf(add.label, sizeof add.label, "Add a parameter…");
    array_push(&app->win->picker.all, add);
    picker_open_list(app, "Change Signature", signature_answer);
    scratch_end(scratch);
}

void act_change_signature(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = python_tab(app, "Change Signature");
    if (!t) return;
    if (!t->od->path) {
        app_set_status(app, "save the file first");
        return;
    }
    Refactor *r = refactor_of(app);
    if (r->sig_arena) arena_free(r->sig_arena);
    r->sig_arena = arena_new(0);
    u32 head = sel_head(editor_primary(t->ed));
    Str text = rope_to_str(buf_text(t->od->doc->buf), r->sig_arena);
    Str error;
    if (!py_signature_at(r->sig_arena, text, head, &r->sig, &error)) {
        app_set_status(app, "cannot change a signature here: %.*s", STR_ARG(error));
        return;
    }
    free(r->sig_path);
    r->sig_path = strdup(t->od->path);
    r->sig_at = buf_anchor_at(t->od->doc->buf, head, BIAS_LEFT);
    array_clear(&r->params);
    for (u32 i = 0; i < r->sig.count; i++) {
        const PyParam *p = &r->sig.params[i];
        PyNewParam np = {p->name, p->annotation, p->default_value, (i32)i, {0}};
        array_push(&r->params, np);
    }
    signature_menu(app);
}

// --- Move --------------------------------------------------------------------------------

static void move_answer(App *app, const PickItem *item, Str dest) {
    UNUSED(item);
    Refactor *r = refactor_of(app);
    OpenDoc *od = r->path ? app_find_doc(app, r->path) : NULL;
    dest = str_trim(dest);
    if (!od || !dest.len) return;
    Arena *arena = arena_new(0);
    ProjectTexts pt;
    u32 index;
    PyChanges c;
    Str error;
    if (project_texts(app, arena, r->path, &pt, &index)) {
        u32 at = buf_anchor_offset(od->doc->buf, r->at);
        if (py_move(arena, pt.files, pt.count, index, at, dest, &c, &error))
            review_change(app, "Move", &pt, arena, &c);
        else
            app_set_status(app, "cannot move: %.*s", STR_ARG(error));
    }
    arena_free(arena);
}

void act_move_definition(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = python_tab(app, "Move");
    if (!t) return;
    if (!t->od->path) {
        app_set_status(app, "save the file first");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    u32 head = sel_head(editor_primary(t->ed));
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    Str name, error;
    if (!py_movable_at(scratch.arena, text, head, &name, &error)) {
        app_set_status(app, "cannot move: %.*s", STR_ARG(error));
        scratch_end(scratch);
        return;
    }
    Refactor *r = refactor_of(app);
    free(r->path);
    r->path = strdup(t->od->path);
    r->at = buf_anchor_at(t->od->doc->buf, head, BIAS_LEFT);
    char title[160];
    snprintf(title, sizeof title, "Move %.*s to the module (a .py path in the project)",
             (int)MIN(name.len, 80), name.ptr);
    picker_open(app, PICK_INPUT, title, move_answer);
    array_clear(&app->win->picker.items);
    // Start from the file's own folder.
    Str rel = app_display_path(app, t->od, scratch.arena);
    usize slash = rel.len;
    while (slash > 0 && rel.ptr[slash - 1] != '/') slash--;
    editor_insert(app->win->picker.query, str_sub(rel, 0, slash));
    scratch_end(scratch);
}

// --- postfix and live templates --------------------------------------------------------------

u32 templates_context(App *app, Tab *t, Str text, u32 at) {
    if (!is_python(app, t->od)) return ~0u & ~(u32)SNIPPET_CONTEXT_SURROUND;
    u32 py = py_template_context(text, at);
    static const struct {
        u32 py, snippet;
    } k_map[] = {{PY_CONTEXT_STATEMENT, SNIPPET_CONTEXT_STATEMENT},
                 {PY_CONTEXT_EXPRESSION, SNIPPET_CONTEXT_EXPRESSION},
                 {PY_CONTEXT_CLASS, SNIPPET_CONTEXT_CLASS},
                 {PY_CONTEXT_TOPLEVEL, SNIPPET_CONTEXT_TOPLEVEL},
                 {PY_CONTEXT_COMMENT, SNIPPET_CONTEXT_COMMENT},
                 {PY_CONTEXT_STRING, SNIPPET_CONTEXT_STRING}};
    u32 bits = 0;
    for (usize i = 0; i < ARRAY_LEN(k_map); i++)
        if (py & k_map[i].py) bits |= k_map[i].snippet;
    return bits;
}

u32 templates_postfix(App *app, Tab *t, Str text, u32 at, Arena *arena, LspCompletionItem **out) {
    *out = NULL;
    if (!is_python(app, t->od)) return 0;
    PyPostfix *p;
    u32 n = py_postfix(arena, text, at, &p);
    if (!n) return 0;
    LspCompletionItem *items = arena_alloc_n(arena, LspCompletionItem, n);
    for (u32 i = 0; i < n; i++) {
        // Typing filters on what the template replaces: the expression, the dot and the key.
        Str expr_dot = str_fmt(arena, "%.*s.%.*s", STR_ARG(p[i].expression), STR_ARG(p[i].key));
        items[i] = (LspCompletionItem){.label = str_fmt(arena, ".%.*s", STR_ARG(p[i].key)),
                                       .detail = p[i].description,
                                       .filter = expr_dot,
                                       .sort = expr_dot,
                                       .insert = p[i].body,
                                       .documentation = p[i].description,
                                       .kind = 15,
                                       .snippet = true,
                                       .has_range = true,
                                       .start = p[i].start,
                                       .end = at};
    }
    *out = items;
    return n;
}

// The snippet whose prefix is exactly the word before the cursor, where it may be expanded.
static const UserSnippet *template_before(App *app, Tab *t, u32 *word) {
    SelRange sel = editor_primary(t->ed);
    if (sel.start != sel.end || t->od->multi || collab_is_remote(t->od)) return NULL;
    u32 head = sel.start;
    u32 start = editor_word_start(t->ed, head);
    if (start == head || head - start > 64) return NULL;
    const UserSnippets *set = assist_snippets(app);
    const Language *lang = app_doc_language(app, t->od);
    Str language = lang ? language_name(lang) : S("plaintext");
    ArenaMark scratch = scratch_begin(NULL);
    Str w = editor_text(t->ed, scratch.arena, start, head);
    const UserSnippet *found = NULL;
    u32 here = 0;
    bool asked = false;
    for (usize i = 0; i < set->items.len && !found; i++) {
        const UserSnippet *s = &set->items.items[i];
        if (!user_snippet_applies(s, language)) continue;
        for (u32 k = 0; k < s->prefix_count && !found; k++) {
            if (!str_eq(s->prefixes[k], w)) continue;
            if (!asked && s->context) {
                Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
                here = templates_context(app, t, text, start);
                asked = true;
            }
            if (user_snippet_in_context(s, asked ? here : 0)) found = s;
        }
    }
    scratch_end(scratch);
    *word = head - start;
    return found;
}

bool template_tab_applies(App *app) {
    if (!app->settings.snippets_tab || app->assist.menu.open) return false;
    Tab *t = app_text_tab(app);
    u32 word;
    return t && !editor_snippet_active(t->ed) && template_before(app, t, &word);
}

void act_expand_template(App *app, int from_tab, int b) {
    UNUSED(b);
    Tab *t = app_text_tab(app);
    u32 word;
    const UserSnippet *s = t ? template_before(app, t, &word) : NULL;
    if (!s) {
        if (!from_tab) app_set_status(app, "no template's abbreviation before the cursor");
        return;
    }
    assist_insert_snippet(app, t, word, s->body);
}

static void insert_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Tab *t = app_text_tab(app);
    const UserSnippets *set = assist_snippets(app);
    if (!t || item->ref >= set->items.len) return;
    assist_insert_snippet(app, t, 0, set->items.items[item->ref].body);
}

void act_insert_template(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi) return;
    const UserSnippets *set = assist_snippets(app);
    const Language *lang = app_doc_language(app, t->od);
    Str language = lang ? language_name(lang) : S("plaintext");
    ArenaMark scratch = scratch_begin(NULL);
    u32 head = sel_head(editor_primary(t->ed));
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    u32 here = templates_context(app, t, text, head);
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < set->items.len && i < 2000; i++) {
        const UserSnippet *s = &set->items.items[i];
        if (!user_snippet_applies(s, language) || !user_snippet_in_context(s, here)) continue;
        PickItem item = {.ref = (u32)i};
        Str d = s->description.len ? s->description : s->name;
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(s->prefixes[0].len, 100),
                 s->prefixes[0].ptr);
        snprintf(item.detail, sizeof item.detail, "%.*s", (int)MIN(d.len, 60), d.ptr);
        array_push(&app->win->picker.all, item);
    }
    scratch_end(scratch);
    if (!app->win->picker.all.len) {
        app_set_status(app, "no templates here");
        return;
    }
    picker_open_list(app, "Insert Template", insert_answer);
}

// The selection as whole lines, without the indentation they share; lines after the first get
// `depth` levels more, for the line of the template the text goes on.
static Str surround_text(Arena *arena, Str lines, Str unit, u32 depth) {
    usize common = SIZE_MAX;
    for (usize at = 0; at < lines.len;) {
        usize eol = at;
        while (eol < lines.len && lines.ptr[eol] != '\n') eol++;
        usize lead = at;
        while (lead < eol && (lines.ptr[lead] == ' ' || lines.ptr[lead] == '\t')) lead++;
        if (lead < eol) common = MIN(common, lead - at);
        at = eol + 1;
    }
    if (common == SIZE_MAX) common = 0;
    ByteBuf b = {0};
    bool first = true;
    for (usize at = 0; at <= lines.len;) {
        usize eol = at;
        while (eol < lines.len && lines.ptr[eol] != '\n') eol++;
        Str line = str_sub(lines, at, eol);
        if (!first) array_push(&b, '\n');
        if (str_trim(line).len) {
            for (u32 d = 0; !first && d < depth; d++)
                array_append(&b, (const u8 *)unit.ptr, unit.len);
            Str rest = str_sub(line, MIN(common, line.len), line.len);
            for (usize i = 0; i < rest.len; i++) {
                char c = rest.ptr[i];
                if (c == '$' || c == '}' || c == '\\') array_push(&b, '\\');
                array_push(&b, (u8)c);
            }
        }
        first = false;
        if (eol >= lines.len) break;
        at = eol + 1;
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

static void surround_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Tab *t = app_text_tab(app);
    const UserSnippets *set = assist_snippets(app);
    if (!t || item->ref >= set->items.len) return;
    Str body = set->items.items[item->ref].body;
    const Rope *rope = buf_text(t->od->doc->buf);
    SelRange sel = editor_primary(t->ed);
    u32 first = rope_offset_to_point(rope, sel.start).row;
    u32 end = sel.end;
    // A selection that ends at the start of a line leaves that line out.
    if (end > sel.start && rope_offset_to_point(rope, end).col == 0) end--;
    u32 last = rope_offset_to_point(rope, end).row;
    u32 from = rope_line_start(rope, first), to = rope_line_end(rope, last);
    ArenaMark scratch = scratch_begin(NULL);
    Str lines = rope_to_str(rope, scratch.arena);
    lines = str_sub(lines, from, to);
    u32 lead = 0;
    while (lead < lines.len && (lines.ptr[lead] == ' ' || lines.ptr[lead] == '\t')) lead++;
    // The levels the text goes in by: the tabs that start the template's line that holds it.
    usize at = str_find(body, S("TM_SELECTED_TEXT"));
    u32 depth = 0;
    usize line = at;
    while (line > 0 && body.ptr[line - 1] != '\n') line--;
    while (line + depth < body.len && body.ptr[line + depth] == '\t') depth++;
    Str unit = S("    ");
    {
        Str indent = editor_text(t->ed, scratch.arena, from, from + lead);
        unit = indent.len && indent.ptr[0] == '\t' ? S("\t") : unit;
    }
    Str selected = surround_text(scratch.arena, lines, unit, depth);
    Str filled = S("");
    for (Str rest = body; rest.len;) {
        usize hit = str_find(rest, S("$TM_SELECTED_TEXT"));
        usize braced = str_find(rest, S("${TM_SELECTED_TEXT}"));
        usize cut = MIN(hit, braced);
        if (cut >= rest.len) {
            filled = str_concat(scratch.arena, filled, rest);
            break;
        }
        usize len = cut == braced ? S("${TM_SELECTED_TEXT}").len : S("$TM_SELECTED_TEXT").len;
        filled = str_concat(scratch.arena, filled, str_sub(rest, 0, cut));
        filled = str_concat(scratch.arena, filled, selected);
        rest = str_sub(rest, cut + len, rest.len);
    }
    editor_select(t->ed, to, from + lead);
    assist_insert_snippet(app, t, 0, filled);
    scratch_end(scratch);
}

void act_surround_with_template(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi) return;
    const UserSnippets *set = assist_snippets(app);
    const Language *lang = app_doc_language(app, t->od);
    Str language = lang ? language_name(lang) : S("plaintext");
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < set->items.len && i < 2000; i++) {
        const UserSnippet *s = &set->items.items[i];
        bool around = (s->context & SNIPPET_CONTEXT_SURROUND) ||
                      str_find(s->body, S("TM_SELECTED_TEXT")) < s->body.len;
        if (!user_snippet_applies(s, language) || !around) continue;
        PickItem item = {.ref = (u32)i};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(s->name.len, 200), s->name.ptr);
        snprintf(item.detail, sizeof item.detail, "%.*s", (int)MIN(s->prefixes[0].len, 60),
                 s->prefixes[0].ptr);
        array_push(&app->win->picker.all, item);
    }
    if (!app->win->picker.all.len) {
        app_set_status(app, "no templates go around a selection in this language");
        return;
    }
    picker_open_list(app, "Surround With", surround_answer);
}
