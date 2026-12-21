// Runs of extension functions: commands and event handlers.
//
// What a run is, and what it may ask for, is ext/run.h's. Here it is given the project's
// documents as snapshots, stepped on the thread pool so that a slow module never holds the
// window, answered when it asks (a file opened, the list of files, a prompt, a picker, a
// confirmation: one question to the person at a time) and, when its function has returned,
// applied: edits, then selections, then saves, then documents shown.
//
// An event is a turn: the handlers the manifests name for it, one extension after the other
// in the order of their ids, each started when the one before has been applied. A save waits
// for the turn of "will-save" (OpenDoc.will_save), up to extension_save_timeout_ms.
#include "app/app.h"

#include "base/utf8.h"
#include "ext/registry.h"
#include "ext/run.h"
#include "net/http.h"
#include "platform/command.h"
#include "platform/os.h"
#include "workspace/project_search.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

enum { MAX_RUN_DOCS = 256 };
// What a program an extension runs gets: time, and the output kept.
enum { EXEC_TIMEOUT_MS = 10000, HTTP_TIMEOUT_MS = 10000 };
// How long the text must be left alone before "change" is fired.
#define CHANGE_PAUSE_NS (300ull * 1000000ull)

// A document a run was given, and what tells whether it is still the same one.
typedef struct RunDoc {
    u64 id;
    OpenDoc *od;
    Document *doc;
    bool loaded; // for this run: let go once it ends, unless it got a view or a change
} RunDoc;

// The handlers of one event, on their way.
typedef struct Turn {
    u64 token; // what OpenDoc.will_save holds while the save waits for this turn
    ExtEventKind kind;
    OpenDoc *od; // what the event is about; NULL for project-open
    Document *doc;
    u32 next_ext, next_event; // where the search for the next handler goes on
    u64 deadline_ns;          // will-save: when the save stops waiting
    u32 edits;                // will-save: the person's edits the handlers have seen
    bool again;               // will-save: text was typed that a handler did not see
    struct AppRun *run;       // the handler that is running
} Turn;

typedef struct AppRun {
    App *app;
    ExtRun *run; // NULL once cancelled and let go
    char id[64], name[64];
    char handler[80]; // "will-save strip_trailing" for an event's; empty for a command
    Turn *turn;       // the event's turn it is part of, which goes on when it ends
    bool dropped;     // what it asks to change is no longer wanted
    Array(RunDoc) docs;
    ExtStep step;
    atomic_bool stepped; // the worker is out of the run
    bool working;        // a step is on the pool, or its result on its way back
    bool cancelled;
    bool wants_person; // it has a question, and waits for its turn to ask it
    // What it waits for outside the editor: a program, or a request and what arrived of it.
    Command *command;
    HttpCall *call;
    ByteBuf body;
} AppRun;

typedef struct Output {
    char id[64];
    OpenDoc *od;
} Output;

// A handler that failed: said once, then kept for the panel.
typedef struct Failure {
    char id[64], handler[80], error[240];
} Failure;

struct ExtRuns {
    Array(AppRun *) runs;
    Array(Turn *) turns;
    u64 next_token;
    bool project_opened; // "project-open" was fired
    bool stopped;        // the workspace is closing: nothing more is started
    Array(Failure) failures;
    AppRun *asking; // the run whose question the person is looking at
    AppWindow *asked_in;
    u64 next_doc;
    Array(Output) outputs;
    // "extensions" of settings.json: an object per extension id.
    Arena *settings_arena;
    const JsonValue *settings;
};

// --- documents ------------------------------------------------------------------------

static bool doc_is_open(const App *app, const OpenDoc *od) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i] == od) return true;
    return false;
}

// A file's text, or an untitled one's: what a run may read and change.
static bool is_text(const OpenDoc *od) {
    return od->doc && !od->title && !od->multi && !od->hex && !od->load;
}

// How many text edits this replica made: what "change" follows, and a collaborator's edits
// do not move.
static u32 own_edits(const OpenDoc *od) {
    const Version *v = buf_edit_version(od->doc->buf);
    u32 replica = buf_replica(od->doc->buf);
    return replica < v->len ? v->values[replica] : 0;
}

static Str relative_path(const App *app, const OpenDoc *od) {
    Str path = str_from_cstr(od->path ? od->path : ""), root = str_from_cstr(app->root);
    if (!root.len || path.len <= root.len + 1 || !str_starts_with(path, root) ||
        path.ptr[root.len] != '/')
        return S("");
    return str_sub(path, root.len + 1, path.len);
}

// The document as the run gets it. Its selections are those of a tab that shows it, the
// primary one first; `only` (when not NULL) is the selection instead.
static ExtDocInput doc_input(AppRun *r, OpenDoc *od, Arena *arena, const ExtRange *only,
                             bool loaded) {
    App *app = r->app;
    ExtDocInput in = {.id = ++app->ext_runs->next_doc, .snap = buf_snapshot(od->doc->buf)};
    in.path = str_from_cstr(od->path ? od->path : "");
    in.relative = relative_path(app, od);
    const Language *lang = app_doc_language(app, od);
    in.language = lang ? language_name(lang) : S("");
    in.dirty = app_is_dirty(od);
    Tab *t = only ? NULL : app_doc_tab(app, od, true, false);
    u32 n = t ? editor_sel_count(t->ed) : 0, count = 0;
    ExtRange *ranges = arena_alloc_n(arena, ExtRange, n + 1);
    if (only) {
        ranges[count++] = *only;
    } else if (t) {
        SelRange primary = editor_primary(t->ed);
        ranges[count++] = (ExtRange){primary.start, primary.end};
        for (u32 i = 0; i < n; i++) {
            SelRange s = editor_sel(t->ed, i);
            if (s.start == primary.start && s.end == primary.end) continue;
            ranges[count++] = (ExtRange){s.start, s.end};
        }
    } else {
        ranges[count++] = (ExtRange){0, 0};
    }
    in.selections = ranges;
    in.selection_count = count;
    RunDoc rd = {in.id, od, od->doc, loaded};
    array_push(&r->docs, rd);
    return in;
}

// The document a command works on: the file of the tab in front, or, when that tab shows
// excerpts of several files, the file of the excerpt the primary cursor is in. `range` gets
// the primary selection in that file when it is not the tab's own.
static OpenDoc *active_doc(App *app, ExtRange *range, bool *mapped) {
    *mapped = false;
    Tab *t = app_text_tab(app);
    if (!t) return NULL;
    if (!t->od->multi) return is_text(t->od) ? t->od : NULL;
    SelRange primary = editor_primary(t->ed);
    Excerpt head, tail;
    u32 head_at, tail_at;
    if (!multi_to_source(t->od->multi, sel_head(primary), &head, &head_at)) return NULL;
    // A selection that reaches into another excerpt is a cursor at its head here.
    if (!multi_to_source(t->od->multi, sel_tail(primary), &tail, &tail_at) ||
        tail.source != head.source)
        tail_at = head_at;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!is_text(od) || od->doc->buf != head.source) continue;
        *range = (ExtRange){MIN(head_at, tail_at), MAX(head_at, tail_at)};
        *mapped = true;
        return od;
    }
    return NULL;
}

bool ext_runs_has_document(App *app) {
    ExtRange range;
    bool mapped;
    return active_doc(app, &range, &mapped) != NULL;
}

static OpenDoc *live_doc(const AppRun *r, u64 id) {
    for (usize i = 0; i < r->docs.len; i++) {
        const RunDoc *rd = &r->docs.items[i];
        if (rd->id != id) continue;
        bool same = doc_is_open(r->app, rd->od) && rd->od->doc == rd->doc && is_text(rd->od);
        return same ? rd->od : NULL;
    }
    return NULL;
}

// --- state ----------------------------------------------------------------------------

static char *state_path(App *app, const char *id, Arena *arena) {
    return str_cstr(
        arena, config_extension_state_path(arena, str_from_cstr(id), str_from_cstr(app->root)));
}

static void state_save(App *app, const char *id, const ExtStateEntry *changes, u32 count) {
    if (!count) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = state_path(app, id, scratch.arena);
    Str old = {0};
    os_read_file(scratch.arena, path, &old);
    Str text = ext_state_apply(scratch.arena, old, changes, count);
    // <config>/extension-state/<id>/: made on the first write.
    for (char *slash = strrchr(path, '/'), *p = path + 1; slash && p <= slash; p++) {
        if (*p != '/') continue;
        *p = 0;
        os_make_dir(path);
        *p = '/';
    }
    if (!os_write_file(path, text))
        app_set_status(app, "%s: its state cannot be written: %s", id, strerror(errno));
    scratch_end(scratch);
}

void ext_runs_forget(App *app, const char *id) {
    ArenaMark scratch = scratch_begin(NULL);
    char *path = state_path(app, id, scratch.arena);
    char *slash = strrchr(path, '/');
    if (slash) {
        *slash = 0;
        ext_registry_remove_tree(path);
    }
    scratch_end(scratch);
}

// --- what a run says ------------------------------------------------------------------

static OpenDoc *output_doc(App *app, const AppRun *r) {
    struct ExtRuns *x = app->ext_runs;
    for (usize i = 0; i < x->outputs.len; i++) {
        Output *o = &x->outputs.items[i];
        if (strcmp(o->id, r->id)) continue;
        if (doc_is_open(app, o->od)) return o->od;
        array_remove(&x->outputs, i);
        break;
    }
    char title[96];
    snprintf(title, sizeof title, "Output \xc2\xb7 %s", r->name);
    // The tab goes to the dock without taking the place the person is typing in.
    Pane *pane = app->win->active_pane;
    u32 active = pane->active;
    Focus focus = app->win->focus;
    Output o = {.od = app_add_virtual(app, doc_new(1), title)};
    snprintf(o.id, sizeof o.id, "%s", r->id);
    app_dock_tab(app, o.od);
    if (pane != app->win->dock) app_activate(app, pane, active);
    app->win->focus = focus;
    array_push(&x->outputs, o);
    return o.od;
}

static void hear(App *app, AppRun *r) {
    u32 count;
    const ExtTelling *told = ext_run_tellings(r->run, &count);
    for (u32 i = 0; i < count; i++) {
        Str text = told[i].text;
        if (told[i].kind == EXT_TELL_MESSAGE) {
            app_set_status(app, "%.*s", STR_ARG(text));
        } else if (told[i].kind == EXT_TELL_LOG) {
            fprintf(stderr, "wye: [%s] %.*s\n", r->id, STR_ARG(text));
        } else {
            OpenDoc *od = output_doc(app, r);
            u32 end = buf_len(od->doc->buf);
            app_edit_doc(app, od, &(Replacement){end, end, text}, 1);
        }
    }
    if (count) app->dirty = true;
}

// --- applying -------------------------------------------------------------------------

static char *project_path(App *app, Str relative, Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%s/%.*s", app->root, STR_ARG(relative)));
}

// Every document the run changed is still there, and every file it creates still is not:
// otherwise nothing of it is applied.
static bool can_apply(AppRun *r, const ExtEffects *e, Arena *arena) {
    for (u32 i = 0; i < e->doc_count; i++) {
        const ExtDocEffects *d = &e->docs[i];
        if (d->id) {
            if (!live_doc(r, d->id)) return false;
            continue;
        }
        char *abs = project_path(r->app, d->path, arena);
        if (app_find_doc(r->app, abs) || os_file_info(abs).exists) return false;
    }
    return true;
}

static void select_ranges(Tab *t, const ExtRange *ranges, u32 count) {
    // The selection added last is the primary one: the first of the list.
    editor_select(t->ed, ranges[count - 1].start, ranges[count - 1].end);
    for (u32 i = count - 1; i-- > 0;) editor_add_selection(t->ed, ranges[i].start, ranges[i].end);
    t->view.seen_revision = 0; // the view follows the primary selection again
}

static void make_folders(char *path) {
    for (char *p = path + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        os_make_dir(path);
        *p = '/';
    }
}

static int by_show(const void *a, const void *b) {
    const ExtDocEffects *const *x = a, *const *y = b;
    return (*x)->show<(*y)->show ? -1 : (*x)->show>(*y)->show;
}

static void apply(AppRun *r) {
    App *app = r->app;
    const ExtEffects *e = ext_run_effects(r->run);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *arena = scratch.arena;
    if (!can_apply(r, e, arena)) {
        app_set_status(app, "%s: a file it worked on was closed or made meanwhile; nothing changed",
                       r->name);
        scratch_end(scratch);
        return;
    }
    OpenDoc **ods = arena_alloc_n(arena, OpenDoc *, e->doc_count + 1);
    const ExtRange **selected = arena_alloc_n(arena, const ExtRange *, e->doc_count + 1);
    // Edits: one undo step per document, carried to the text as it is now.
    for (u32 i = 0; i < e->doc_count; i++) {
        const ExtDocEffects *d = &e->docs[i];
        ods[i] =
            d->id ? live_doc(r, d->id) : app_new_file_doc(app, project_path(app, d->path, arena));
        if (!ods[i]) continue; // checked a moment ago: only a file that cannot be made
        const Replacement *edits = d->edits;
        u32 count = d->edit_count;
        ExtRange *ranges = arena_alloc_n(arena, ExtRange, d->selection_count + 1);
        if (d->selection_count) memcpy(ranges, d->selections, d->selection_count * sizeof *ranges);
        if (d->snap) {
            BufferSnapshot now = buf_snapshot(ods[i]->doc->buf);
            edits = ext_rebase(arena, d->snap, &now, d->edits, d->edit_count, &count);
            for (u32 k = 0; k < d->selection_count; k++)
                ranges[k] = ext_rebase_range(d->snap, &now, ranges[k]);
            snapshot_free(&now);
        }
        for (u32 k = 0; k < d->selection_count; k++)
            ranges[k] = ext_map_range(edits, count, ranges[k]);
        selected[i] = ranges;
        u32 joined_count;
        Replacement *joined = ext_join_edits(arena, edits, count, &joined_count);
        if (!joined_count) continue;
        u32 before = own_edits(ods[i]);
        app_edit_doc(app, ods[i], joined, joined_count);
        // A handler's edit is not the person's: it fires no "change", or two handlers
        // could keep each other running.
        if (r->handler[0] && ods[i]->ext_seen == before) ods[i]->ext_seen = own_edits(ods[i]);
        if (r->handler[0] && ods[i]->ext_typed == before) ods[i]->ext_typed = own_edits(ods[i]);
    }
    // Selections, in a tab: one that shows the document, or the one it is about to get. A
    // file made and neither saved nor shown gets a tab too, or its text would be nowhere.
    for (u32 i = 0; i < e->doc_count; i++) {
        const ExtDocEffects *d = &e->docs[i];
        if (!ods[i]) continue;
        bool unseen = !d->id && !d->save && !d->show;
        Tab *t =
            d->show || unseen ? app_view_of(app, ods[i]) : app_doc_tab(app, ods[i], true, false);
        if (t && d->selection_count) select_ranges(t, selected[i], d->selection_count);
    }
    for (u32 i = 0; i < e->doc_count; i++) {
        const ExtDocEffects *d = &e->docs[i];
        if (!ods[i] || !d->save) continue;
        if (!d->id) make_folders(ods[i]->path);
        if (!app_save_doc(app, ods[i]))
            app_set_status(app, "%s: cannot save %s", r->name, ods[i]->path);
    }
    // Shown in the order asked: the last one ends in front.
    const ExtDocEffects **shown = arena_alloc_n(arena, const ExtDocEffects *, e->doc_count + 1);
    u32 shown_count = 0;
    for (u32 i = 0; i < e->doc_count; i++)
        if (ods[i] && e->docs[i].show) shown[shown_count++] = &e->docs[i];
    qsort(shown, shown_count, sizeof *shown, by_show);
    for (u32 i = 0; i < shown_count; i++) {
        Tab *t = app_doc_tab(app, ods[shown[i] - e->docs], true, false);
        if (t) app_leave_dock(app), app_reveal_tab(app, t);
    }
    state_save(app, r->id, e->state, e->state_count);
    // Actions last, on what the run left: each was checked against the manifest.
    for (u32 i = 0; i < e->action_count; i++) {
        const char *name = str_cstr(arena, e->actions[i]);
        if (!app_run_action(app, name))
            fprintf(stderr, "wye: [%s] action %s: there is no such action\n", r->id, name);
    }
    scratch_end(scratch);
    app->dirty = true;
}

// --- one run --------------------------------------------------------------------------

static void turn_next(App *app, Turn *turn);
static OpenDoc *turn_doc(App *app, const Turn *turn);
static void failed(App *app, AppRun *r);

static void run_free(AppRun *r) {
    App *app = r->app;
    struct ExtRuns *x = app->ext_runs;
    // What it loaded for itself and nobody looks at goes away with it, unless it was changed:
    // then it gets a tab, or the change would be nowhere to be seen.
    for (usize i = 0; i < r->docs.len; i++) {
        const RunDoc *rd = &r->docs.items[i];
        if (!rd->loaded || !doc_is_open(app, rd->od) || rd->od->doc != rd->doc) continue;
        if (rd->od->views || rd->od->refs) continue;
        if (app_is_dirty(rd->od))
            app_view_of(app, rd->od);
        else
            app_drop_doc(app, rd->od);
    }
    for (usize i = 0; i < x->runs.len; i++)
        if (x->runs.items[i] == r) array_remove(&x->runs, i);
    if (x->asking == r) x->asking = NULL;
    Turn *turn = r->turn;
    command_free(r->command);
    http_free(r->call);
    array_free(&r->body);
    ext_run_free(r->run);
    array_free(&r->docs);
    free(r);
    app->dirty = true;
    if (turn) turn_next(app, turn);
}

static void run_stepped(void *arg);

static void run_work(void *arg) {
    AppRun *r = arg;
    r->step = ext_run_step(r->run);
    atomic_store(&r->stepped, true);
    pool_post_main(r->app->pool, run_stepped, r);
}

static void run_go(AppRun *r) {
    r->working = true;
    atomic_store(&r->stepped, false);
    pool_submit_named(r->app->pool, "extension", run_work, r);
}

static void answer_open(AppRun *r, Str path) {
    App *app = r->app;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = project_path(app, path, scratch.arena);
    bool was_open = app_find_doc(app, abs) != NULL;
    OpenDoc *od = os_file_info(abs).exists || was_open ? app_load_doc(app, abs) : NULL;
    if (od && is_text(od) && r->docs.len < MAX_RUN_DOCS) {
        ExtDocInput in = doc_input(r, od, scratch.arena, NULL, !was_open);
        ext_run_answer(r->run, &(ExtAnswer){.doc = &in});
    } else {
        // A picture, a file still being read, a file that is not there.
        if (od && !was_open && !od->views && !od->refs) app_drop_doc(app, od);
        ext_run_answer(r->run, &(ExtAnswer){.cancelled = true});
    }
    scratch_end(scratch);
}

static void answer_create(AppRun *r, Str path) {
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = project_path(r->app, path, scratch.arena);
    bool exists = app_find_doc(r->app, abs) || os_file_info(abs).exists;
    ext_run_answer(r->run, &(ExtAnswer){.value = !exists});
    scratch_end(scratch);
}

// The project's files as the scan has them, those the glob takes.
static void answer_files(AppRun *r, Str glob) {
    const ProjectSnapshot *ps = r->app->project;
    ByteBuf list = {0};
    u32 listed = 0;
    for (u32 i = 0; ps && i < ps->count && listed < EXT_MAX_FILES; i++) {
        const ProjectEntry *entry = &ps->entries[i];
        // A folder added to the project is outside its folder: no path of the API names it.
        if (entry->is_dir || entry->mount || !psearch_wants(glob, entry->path)) continue;
        if (list.len + entry->path.len + 1 > EXT_MAX_ANSWER) break;
        if (listed++) array_push(&list, '\n');
        array_append(&list, (const u8 *)entry->path.ptr, entry->path.len);
    }
    ext_run_answer(r->run, &(ExtAnswer){.text = {(const char *)list.items, list.len}});
    array_free(&list);
}

static void wake(void *user) {
    UNUSED(user);
    platform_wake();
}

// A program of the manifest's "exec", confined as an agent's command is: it writes inside
// the project only, and reaches the network only when the manifest also names hosts.
static void start_exec(AppRun *r, const ExtRequest *q) {
    App *app = r->app;
    ArenaMark scratch = scratch_begin(NULL);
    const char *argv[EXT_MAX_ARGS + 1];
    u32 argc = 0;
    for (Str rest = q->text; argc < EXT_MAX_ARGS;) {
        usize end = str_find_char(rest, '\n');
        argv[argc++] = str_cstr(scratch.arena, end == STR_NPOS ? rest : str_sub(rest, 0, end));
        if (end == STR_NPOS) break;
        rest = str_sub(rest, end + 1, rest.len);
    }
    argv[argc] = NULL;
    const char *id;
    const Extension *ext = NULL;
    for (u32 i = 0; !ext && i < ext_installed_count(app); i++) {
        const Extension *each = ext_installed(app, i, &id);
        if (each && !strcmp(id, r->id)) ext = each;
    }
    CommandSpec spec = {.argv = argv,
                        .cwd = app->root,
                        .input = q->detail,
                        .confined = true,
                        .network = ext && ext->permissions.net_count > 0,
                        .timeout_ms = EXEC_TIMEOUT_MS};
    spec.writable[spec.writable_count++] = app->root;
    const char *why = NULL;
    r->command = command_start(&spec, wake, NULL, &why);
    scratch_end(scratch);
    if (r->command) return;
    fprintf(stderr, "wye: [%s] %s: %s\n", r->id, argv[0], why ? why : "it cannot be started");
    ext_run_answer(r->run, &(ExtAnswer){.cancelled = true});
    run_go(r);
}

static void start_http(AppRun *r, const ExtRequest *q) {
    usize space = str_find_char(q->text, ' ');
    ArenaMark scratch = scratch_begin(NULL);
    HttpRequest req = {.method = str_cstr(scratch.arena, str_sub(q->text, 0, space)),
                       .url = str_sub(q->text, space + 1, q->text.len),
                       .body = q->detail,
                       .body_limit = EXT_MAX_ANSWER,
                       .idle_timeout_ms = HTTP_TIMEOUT_MS};
    r->call = http_start(&req, wake, NULL);
    scratch_end(scratch);
}

static void body_arrived(void *user, Str bytes) {
    AppRun *r = user;
    array_append(&r->body, (const u8 *)bytes.ptr, bytes.len);
}

// The programs and requests the runs wait for: answered when they are over.
static void outside_tick(App *app) {
    struct ExtRuns *x = app->ext_runs;
    for (usize i = x->runs.len; i-- > 0;) {
        AppRun *r = x->runs.items[i];
        int status = 0;
        if (r->command && command_poll(r->command, &status)) {
            ArenaMark scratch = scratch_begin(NULL);
            ExtAnswer answer = {.value = status, .cancelled = status < 0};
            answer.text = command_output(r->command, scratch.arena, NULL);
            // What a program wrote need not be text: the module is given what is.
            answer.text.len = utf8_valid_prefix(answer.text);
            command_free(r->command);
            r->command = NULL;
            ext_run_answer(r->run, &answer);
            scratch_end(scratch);
            run_go(r);
        } else if (r->call && !http_poll(r->call, body_arrived, r)) {
            ExtAnswer answer = {.value = http_status(r->call)};
            answer.cancelled = http_error(r->call) != NULL || !answer.value;
            if (answer.cancelled)
                fprintf(stderr, "wye: [%s] request: %s\n", r->id,
                        http_error(r->call) ? http_error(r->call) : "no answer");
            answer.text = (Str){(const char *)r->body.items, r->body.len};
            ext_run_answer(r->run, &answer);
            http_free(r->call);
            r->call = NULL;
            array_clear(&r->body);
            run_go(r);
        }
    }
}

static void person_answered(App *app, const PickItem *item, Str text) {
    struct ExtRuns *x = app->ext_runs;
    AppRun *r = x->asking;
    if (!r) return;
    x->asking = NULL;
    ExtAsk kind = ext_run_request(r->run)->kind;
    ExtAnswer answer = {0};
    if (kind == EXT_ASK_PROMPT)
        answer.text = text;
    else if (!item)
        answer.cancelled = true;
    else
        answer.value = kind == EXT_ASK_CONFIRM ? item->ref == 0 : (i32)item->ref;
    ext_run_answer(r->run, &answer);
    run_go(r);
}

// Shows the run's question, with the field, the list or the two answers pickers have.
static void ask_person(App *app, AppRun *r) {
    struct ExtRuns *x = app->ext_runs;
    const ExtRequest *q = ext_run_request(r->run);
    ArenaMark scratch = scratch_begin(NULL);
    const char *title =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%s: %.*s", r->name, STR_ARG(q->text)));
    r->wants_person = false;
    x->asking = r;
    x->asked_in = app->win;
    if (q->kind == EXT_ASK_PROMPT) {
        picker_open(app, PICK_INPUT, title, person_answered);
        if (q->detail.len) editor_insert(app->win->picker.query, q->detail);
    } else if (q->kind == EXT_ASK_CONFIRM) {
        static const char *const answers[] = {"Yes", "No"};
        app_ask(app, title, answers, 2, person_answered);
    } else {
        picker_open_list(app, title, person_answered);
        array_clear(&app->win->picker.all);
        u32 index = 0;
        for (Str rest = q->detail, line; rest.len || !index;) {
            usize end = str_find_char(rest, '\n');
            line = end == STR_NPOS ? rest : str_sub(rest, 0, end);
            rest = end == STR_NPOS ? S("") : str_sub(rest, end + 1, rest.len);
            PickItem item = {.ref = index++};
            snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(line.len, 300), line.ptr);
            array_push(&app->win->picker.all, item);
        }
    }
    scratch_end(scratch);
    app->dirty = true;
}

static bool window_is_open(const App *app, const AppWindow *win) {
    for (usize i = 0; i < app->windows.len; i++)
        if (app->windows.items[i] == win) return true;
    return false;
}

// Back on the main thread after a step.
static void run_stepped(void *arg) {
    AppRun *r = arg;
    App *app = r->app;
    r->working = false;
    if (r->cancelled) {
        run_free(r);
        return;
    }
    hear(app, r);
    // A save that stopped waiting for its handler is written already: what the handler
    // changes now would only leave the file modified again.
    if (r->turn && r->turn->kind == EXT_ON_WILL_SAVE && !turn_doc(app, r->turn)) r->dropped = true;
    if (r->step == EXT_STEP_FAILED) failed(app, r);
    OpenDoc *saving = r->turn && r->turn->kind == EXT_ON_WILL_SAVE ? turn_doc(app, r->turn) : NULL;
    if (saving && own_edits(saving) != r->turn->edits) r->turn->again = true;
    if (r->step == EXT_STEP_DONE && !r->dropped) apply(r);
    if (saving) r->turn->edits = own_edits(saving); // the handler's own are not the person's
    if (r->step != EXT_STEP_ASKS) {
        run_free(r);
        return;
    }
    const ExtRequest *q = ext_run_request(r->run);
    switch (q->kind) {
    case EXT_ASK_OPEN:
        answer_open(r, q->text);
        break;
    case EXT_ASK_CREATE:
        answer_create(r, q->text);
        break;
    case EXT_ASK_FILES:
        answer_files(r, q->text);
        break;
    case EXT_ASK_PROMPT:
    case EXT_ASK_PICK:
    case EXT_ASK_CONFIRM:
        r->wants_person = true; // ext_runs_tick asks when it is its turn
        app->dirty = true;
        return;
    case EXT_ASK_EXEC:
        start_exec(r, q); // outside_tick answers
        return;
    case EXT_ASK_HTTP:
        start_http(r, q);
        return;
    }
    run_go(r);
}

// Starts a function of an extension: a command, or (with `event`) the handler of an event
// about `about`, which may be NULL. NULL, and the reason in the status bar, when it cannot.
static AppRun *run_start(App *app, const Extension *ext, const char *id, Str function, Str title,
                         const ExtEvent *event, OpenDoc *about) {
    struct ExtRuns *x = app->ext_runs;
    AppRun *r = calloc(1, sizeof *r);
    ASSERT(r);
    r->app = app;
    snprintf(r->id, sizeof r->id, "%s", id);
    snprintf(r->name, sizeof r->name, "%.*s", STR_ARG(ext->name));
    if (event)
        snprintf(r->handler, sizeof r->handler, "%s %.*s", ext_event_name(event->on),
                 STR_ARG(function));
    ArenaMark scratch = scratch_begin(NULL);
    ExtRange range;
    bool mapped;
    OpenDoc *active = active_doc(app, &range, &mapped);
    ExtDocInput *docs = arena_alloc_n(scratch.arena, ExtDocInput, MAX_RUN_DOCS);
    ExtRunInput input = {.docs = docs,
                         .refuses = event ? ext_event_refuses(event->on) : 0,
                         .trusted = !app->no_project && app->root[0] &&
                                    config_is_trusted(str_from_cstr(app->root))};
    // The active document and the event's first, so that they are among them however many
    // are open.
    if (active) {
        docs[input.doc_count++] =
            doc_input(r, active, scratch.arena, mapped ? &range : NULL, false);
        input.active = 1;
    }
    if (about && about != active)
        docs[input.doc_count++] = doc_input(r, about, scratch.arena, NULL, false);
    if (about) input.event = input.doc_count;
    for (usize i = 0; i < app->docs.len && input.doc_count < MAX_RUN_DOCS; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od == active || od == about || !is_text(od)) continue;
        docs[input.doc_count++] = doc_input(r, od, scratch.arena, NULL, false);
    }
    Str state_text = {0};
    os_read_file(scratch.arena, state_path(app, id, scratch.arena), &state_text);
    input.state = ext_state_parse(scratch.arena, state_text, &input.state_count);
    input.settings = json_get(x->settings, id);
    char error[240];
    r->run = ext_run_new(ext, function, title, &input, NULL, error, sizeof error);
    scratch_end(scratch);
    if (!r->run) {
        app_set_status(app, "%s", error);
        array_free(&r->docs);
        free(r);
        return NULL;
    }
    array_push(&x->runs, r);
    run_go(r);
    return r;
}

void ext_runs_start(App *app, const Extension *ext, const char *id, Str function, Str title) {
    run_start(app, ext, id, function, title, NULL, NULL);
}

// --- events ---------------------------------------------------------------------------

// The document a turn is about, while it is still the one the event was fired for: for
// will-save, also while its save still waits for this turn.
static OpenDoc *turn_doc(App *app, const Turn *turn) {
    OpenDoc *od = turn->od;
    if (!od || !doc_is_open(app, od) || od->doc != turn->doc) return NULL;
    if (turn->kind == EXT_ON_WILL_SAVE && od->will_save != turn->token) return NULL;
    return od;
}

static void turn_forget(App *app, Turn *turn) {
    struct ExtRuns *x = app->ext_runs;
    for (usize i = 0; i < x->turns.len; i++)
        if (x->turns.items[i] == turn) array_remove(&x->turns, i);
    if (turn->run) turn->run->turn = NULL;
    free(turn);
}

static bool event_wants(App *app, const ExtEvent *event, ExtEventKind kind, OpenDoc *od) {
    if (event->on != kind) return false;
    if (!od) return true;
    const Language *lang = app_doc_language(app, od);
    return ext_event_matches(event, lang ? language_name(lang) : S(""), relative_path(app, od));
}

// The next handler of the turn, or its end: a save that waited for it goes on.
static void turn_next(App *app, Turn *turn) {
    struct ExtRuns *x = app->ext_runs;
    turn->run = NULL;
    OpenDoc *od = turn_doc(app, turn);
    bool alive = !x->stopped && (od || turn->kind == EXT_ON_PROJECT_OPEN);
    while (alive && turn->next_ext < ext_installed_count(app)) {
        const char *id;
        const Extension *ext = ext_installed(app, turn->next_ext, &id);
        if (!ext || turn->next_event >= ext->event_count) {
            turn->next_ext++;
            turn->next_event = 0;
            continue;
        }
        const ExtEvent *event = &ext->events[turn->next_event++];
        if (!event_wants(app, event, turn->kind, od)) continue;
        AppRun *r = run_start(app, ext, id, event->function, ext->name, event, od);
        if (!r) continue;
        r->turn = turn;
        turn->run = r;
        return;
    }
    bool held = turn->kind == EXT_ON_WILL_SAVE && od;
    // What was typed while the handlers ran is saved too, so they see it first. Someone who
    // keeps typing is stopped by the deadline.
    if (held && turn->again) {
        turn->again = false;
        turn->next_ext = turn->next_event = 0;
        turn_next(app, turn);
        return;
    }
    turn_forget(app, turn);
    if (!held) return;
    od->will_save = 0;
    app_save_handled(app, od);
}

static bool has_handler(App *app, ExtEventKind kind, OpenDoc *od) {
    for (u32 i = 0; i < ext_installed_count(app); i++) {
        const char *id;
        const Extension *ext = ext_installed(app, i, &id);
        for (u32 k = 0; ext && k < ext->event_count; k++)
            if (event_wants(app, &ext->events[k], kind, od)) return true;
    }
    return false;
}

static Turn *turn_start(App *app, ExtEventKind kind, OpenDoc *od) {
    struct ExtRuns *x = app->ext_runs;
    if (!x || x->stopped || (od && !is_text(od)) || !has_handler(app, kind, od)) return NULL;
    Turn *turn = calloc(1, sizeof *turn);
    ASSERT(turn);
    turn->token = ++x->next_token;
    turn->kind = kind;
    turn->od = od;
    turn->doc = od ? od->doc : NULL;
    array_push(&x->turns, turn);
    return turn;
}

void ext_runs_event(App *app, int kind_, OpenDoc *od) {
    struct ExtRuns *x = app->ext_runs;
    ExtEventKind kind = (ExtEventKind)kind_;
    if (kind != EXT_ON_CLOSE) {
        Turn *turn = turn_start(app, kind, od);
        if (turn) turn_next(app, turn);
        return;
    }
    // The document is about to go: its handlers all start now, while it can be read. None
    // of them may edit, so none needs the one before.
    if (!x || x->stopped || !is_text(od)) return;
    for (u32 i = 0; i < ext_installed_count(app); i++) {
        const char *id;
        const Extension *ext = ext_installed(app, i, &id);
        for (u32 k = 0; ext && k < ext->event_count; k++) {
            const ExtEvent *event = &ext->events[k];
            if (event_wants(app, event, kind, od))
                run_start(app, ext, id, event->function, ext->name, event, od);
        }
    }
}

bool ext_runs_will_save(App *app, OpenDoc *od) {
    Turn *turn = turn_start(app, EXT_ON_WILL_SAVE, od);
    if (!turn) return false;
    turn->deadline_ns = app->now_ns + (u64)app->settings.extension_save_timeout_ms * 1000000ull;
    turn->edits = own_edits(od);
    od->will_save = turn->token;
    turn_next(app, turn);
    return true;
}

// A handler that fails says so once: the next time is one keystroke later.
static void failed(App *app, AppRun *r) {
    struct ExtRuns *x = app->ext_runs;
    const char *error = ext_run_error(r->run);
    if (!r->handler[0]) {
        app_set_status(app, "%s", error);
        return;
    }
    for (usize i = 0; i < x->failures.len; i++) {
        Failure *f = &x->failures.items[i];
        if (strcmp(f->id, r->id) || strcmp(f->handler, r->handler)) continue;
        snprintf(f->error, sizeof f->error, "%s", error);
        return;
    }
    Failure f = {0};
    snprintf(f.id, sizeof f.id, "%s", r->id);
    snprintf(f.handler, sizeof f.handler, "%s", r->handler);
    snprintf(f.error, sizeof f.error, "%s", error);
    array_push(&x->failures, f);
    // The save that did not wait for it has its own message.
    if (!r->dropped) app_set_status(app, "%s", error);
}

Str ext_runs_failures(App *app, const char *id, Arena *arena) {
    struct ExtRuns *x = app->ext_runs;
    Str out = S("");
    for (usize i = 0; x && i < x->failures.len; i++) {
        const Failure *f = &x->failures.items[i];
        if (id && strcmp(f->id, id)) continue;
        out = str_fmt(arena, "%.*s%s%s%s%s: %s", STR_ARG(out), out.len ? "\n" : "", id ? "" : f->id,
                      id ? "" : " ", f->handler, f->error);
    }
    return out;
}

// A save that waited long enough is written as the file is.
static void saves_tick(App *app) {
    struct ExtRuns *x = app->ext_runs;
    for (usize i = x->turns.len; i-- > 0;) {
        Turn *turn = x->turns.items[i];
        if (turn->kind != EXT_ON_WILL_SAVE || app->now_ns <= turn->deadline_ns) continue;
        OpenDoc *od = turn_doc(app, turn);
        char name[64];
        snprintf(name, sizeof name, "%s", turn->run ? turn->run->name : "an extension");
        if (turn->run) turn->run->dropped = true;
        turn_forget(app, turn);
        if (od && app_save_now(app, od))
            app_set_status(app, "saved; %s was skipped: its will-save handler took too long", name);
    }
}

// What the documents did since the last look: one shown for the first time, one the person
// changed and then left alone.
static void events_tick(App *app) {
    struct ExtRuns *x = app->ext_runs;
    if (x->stopped) return;
    if (!x->project_opened) {
        if (!app->project && app->root[0]) return; // the first scan is still on its way
        x->project_opened = true;
        ext_runs_event(app, EXT_ON_PROJECT_OPEN, NULL);
    }
    // The project's handlers first: a document is opened in a project that is ready.
    for (usize i = 0; i < x->turns.len; i++)
        if (x->turns.items[i]->kind == EXT_ON_PROJECT_OPEN) return;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!is_text(od)) continue;
        u32 edits = own_edits(od);
        if (!od->ext_opened) {
            if (!od->views) continue;
            od->ext_opened = true;
            od->ext_seen = od->ext_typed = edits;
            ext_runs_event(app, EXT_ON_OPEN, od);
            continue;
        }
        if (edits != od->ext_typed) {
            od->ext_typed = edits;
            od->ext_change_due_ns = app->now_ns + CHANGE_PAUSE_NS;
        }
        if (edits == od->ext_seen || app->now_ns < od->ext_change_due_ns) continue;
        // One at a time for a document: what is typed while its handlers run is the next.
        bool running = false;
        for (usize k = 0; k < x->turns.len; k++)
            running |= x->turns.items[k]->od == od && x->turns.items[k]->kind == EXT_ON_CHANGE;
        if (running) continue;
        od->ext_seen = edits;
        ext_runs_event(app, EXT_ON_CHANGE, od);
    }
}

u32 ext_runs_wait_ms(App *app, u32 ms) {
    struct ExtRuns *x = app->ext_runs;
    u64 next = 0;
    for (usize i = 0; x && i < x->turns.len; i++) {
        u64 due = x->turns.items[i]->deadline_ns;
        if (due && (!next || due < next)) next = due;
    }
    for (usize i = 0; x && i < app->docs.len; i++) {
        const OpenDoc *od = app->docs.items[i];
        if (!od->ext_opened || !is_text(od) || own_edits(od) == od->ext_seen) continue;
        if (!next || od->ext_change_due_ns < next) next = od->ext_change_due_ns;
    }
    if (!next) return ms;
    u64 left = next > app->now_ns ? (next - app->now_ns) / 1000000ull + 1 : 1;
    return (u32)MIN((u64)ms, left);
}

// --- all of them ----------------------------------------------------------------------

void ext_runs_cancel(App *app, const char *id) {
    struct ExtRuns *x = app->ext_runs;
    // With every extension going, no turn goes on: a save that waited is written as it is.
    for (usize i = id ? 0 : x->turns.len; i-- > 0;) {
        Turn *turn = x->turns.items[i];
        OpenDoc *od = turn->kind == EXT_ON_WILL_SAVE ? turn_doc(app, turn) : NULL;
        turn_forget(app, turn);
        if (od) app_save_now(app, od);
    }
    for (usize i = x->failures.len; i-- > 0;)
        if (!id || !strcmp(x->failures.items[i].id, id)) array_remove(&x->failures, i);
    for (usize i = x->runs.len; i-- > 0;) {
        AppRun *r = x->runs.items[i];
        if (r->cancelled || (id && strcmp(r->id, id))) continue;
        if (x->asking == r) {
            x->asking = NULL;
            if (window_is_open(app, x->asked_in) && x->asked_in->picker.open) {
                AppWindow *win = app->win;
                app->win = x->asked_in;
                picker_close(app);
                app->win = win;
            }
        }
        if (!r->working) {
            run_free(r);
            continue;
        }
        // Its step is on the pool. The module it runs is about to be freed: wait until the
        // worker is out of it (at most the fuel of one stretch), then let the run go. The
        // shell stays for run_stepped, which is on its way.
        r->cancelled = true;
        while (!atomic_load(&r->stepped)) os_sleep_ms(1);
        ext_run_free(r->run);
        r->run = NULL;
    }
}

void ext_runs_stop(App *app) {
    app->ext_runs->stopped = true;
    ext_runs_cancel(app, NULL);
}

void ext_runs_tick(App *app) {
    struct ExtRuns *x = app->ext_runs;
    saves_tick(app);
    outside_tick(app);
    events_tick(app);
    if (x->asking) {
        // The picker was closed without an answer, or its window was.
        bool open = window_is_open(app, x->asked_in) && x->asked_in->picker.open;
        if (open) return;
        AppRun *r = x->asking;
        x->asking = NULL;
        ext_run_answer(r->run, &(ExtAnswer){.cancelled = true});
        run_go(r);
        return;
    }
    if (app->win->picker.open) return; // the person is busy with another question
    for (usize i = 0; i < x->runs.len; i++) {
        if (!x->runs.items[i]->wants_person) continue;
        ask_person(app, x->runs.items[i]);
        return;
    }
}

bool ext_runs_busy(App *app) {
    struct ExtRuns *x = app->ext_runs;
    for (usize i = 0; x && i < x->runs.len; i++) {
        const AppRun *r = x->runs.items[i];
        // One that waits behind a question the person is looking at is not at work.
        if (r->working || r->command || r->call || (r->wants_person && !x->asking)) return true;
    }
    return false;
}

Str ext_runs_output(App *app, Arena *arena) {
    struct ExtRuns *x = app->ext_runs;
    Str out = S("");
    for (usize i = 0; i < x->outputs.len; i++) {
        const Output *o = &x->outputs.items[i];
        if (!doc_is_open(app, o->od)) continue;
        out = str_fmt(arena, "%.*s%s:\n%.*s", STR_ARG(out), o->od->title,
                      STR_ARG(rope_to_str(buf_text(o->od->doc->buf), arena)));
    }
    return out;
}

void ext_runs_configure(App *app, const JsonValue *settings) {
    struct ExtRuns *x = app->ext_runs;
    if (x->settings_arena) arena_free(x->settings_arena);
    x->settings_arena = arena_new(0);
    x->settings = NULL;
    const JsonValue *mine = json_get(settings, "extensions");
    if (!mine || mine->type != JSON_OBJECT) return;
    // A copy: the settings it was read from do not outlive this call.
    ByteBuf text = {0};
    JsonWriter w = json_writer(&text);
    json_write_value(&w, mine);
    x->settings =
        json_parse(x->settings_arena,
                   str_dup(x->settings_arena, (Str){(const char *)text.items, text.len}), NULL);
    array_free(&text);
}

void ext_runs_init(App *app) {
    app->ext_runs = calloc(1, sizeof *app->ext_runs);
    ASSERT(app->ext_runs);
}

void ext_runs_shutdown(App *app) {
    struct ExtRuns *x = app->ext_runs;
    if (!x) return;
    ext_runs_cancel(app, NULL);
    array_free(&x->runs);
    array_free(&x->turns);
    array_free(&x->failures);
    array_free(&x->outputs);
    if (x->settings_arena) arena_free(x->settings_arena);
    free(x);
    app->ext_runs = NULL;
}
