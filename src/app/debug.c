// The debugger: breakpoints, stack, variables, watches, console.
//
// The protocol and everything that can be known without a window is in
// debug/dap.c. Here are the launch (which configuration, which adapter), the
// panel in the sidebar, the marks in the gutter, the jump to where the
// program stopped, and the console: a document in the dock whose last line
// is what the person types, evaluated with Enter.
#include "app/app.h"

#include "base/utf8.h"
#include "debug/dap.h"
#include "platform/os.h"
#include "workspace/tasks.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>

#define CONSOLE_TITLE "Debug Console"
#define CONSOLE_MAX MB(2) // bytes kept; the older half goes when it is reached

typedef enum RowKind {
    ROW_HEAD,
    ROW_NOTE,
    ROW_THREAD,
    ROW_FRAME,
    ROW_VAR,
    ROW_WATCH,
    ROW_BREAK,
    ROW_FUNC,    // a breakpoint on a function
    ROW_DATA,    // a breakpoint on data
    ROW_SESSION, // a debug session, when there are several
    ROW_INSTR,   // an instruction of the disassembly
} RowKind;

enum {
    SECTION_SESSIONS,
    SECTION_THREADS,
    SECTION_STACK,
    SECTION_VARIABLES,
    SECTION_DISASSEMBLY,
    SECTION_WATCHES,
    SECTION_BREAKPOINTS,
};

// What of a breakpoint is being edited.
typedef enum EditKind { EDIT_CONDITION, EDIT_HIT, EDIT_LOG } EditKind;

#define HISTORY_MAX 100 // expressions the console remembers

typedef struct Row {
    RowKind kind;
    u32 index;        // thread, frame, variable, watch; file of a breakpoint; section of a head
    u32 line;         // breakpoints: the row in the file
    const char *text; // heads and notes
} Row;

// A file whose breakpoints are anchors in its buffer.
typedef struct Attached {
    char *path;
    const Buffer *buf;
} Attached;

#define BUTTONS 6
static const struct {
    const char *label, *action;
} k_buttons[BUTTONS] = {
    {"Start", "debug-start"},    {"Pause", "debug-pause"},  {"Over", "debug-step-over"},
    {"Into", "debug-step-into"}, {"Out", "debug-step-out"}, {"Stop", "debug-stop"},
};

struct Debug {
    DapSession *dap;
    bool closing;
    Array(Attached) attached;
    u64 seen_place, seen_breaks;
    u32 seen_watches;
    DapState seen_state;
    // Where the program stands, for the mark in the text.
    char *stop_path;
    u32 stop_row;
    bool stop_top; // in the innermost frame
    // The configurations the picker shows, and the one in use.
    Arena *config_arena;
    DapConfigs configs;
    char last[256];
    bool chosen;  // by the person, in this run of the editor
    bool restart; // start `last` again once the run has ended
    bool console_open_line;
    // What was evaluated in the console, oldest first, and the one shown on its last line
    // (history.len for none).
    Array(char *) history;
    u32 history_at;
    // The breakpoint whose settings are being edited.
    char *edit_path;
    u32 edit_row;
    EditKind edit_kind;
    // The disassembly is asked for at every stop, not only for frames without a file.
    bool disasm;
    bool instruction_steps;
    // The panel.
    Array(Row) rows;
    u32 selected;
    bool reveal;
    f64 scroll;
    f32 row_h;
    RectF list, buttons[BUTTONS];
};

// The text view asks about every row it draws, and has no App to ask.

static Str shown_path(const App *app, const char *path) {
    Str p = str_from_cstr(path), root = str_from_cstr(app->root);
    if (str_starts_with(p, root) && p.len > root.len && p.ptr[root.len] == '/')
        return str_sub(p, root.len + 1, p.len);
    return p;
}

static Str base_name(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, slash, path.len);
}

// --- the console -------------------------------------------------------------------

static OpenDoc *console_find(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->title && !od->multi && !od->path && !strcmp(od->title, CONSOLE_TITLE)) return od;
    }
    return NULL;
}

bool debug_is_console(App *app, const OpenDoc *od) {
    return app->debug && od && od == console_find(app);
}

static Tab *console_tab(App *app, u32 *index) {
    OpenDoc *od = console_find(app);
    for (usize i = 0; od && i < app->win->dock->tabs.len; i++) {
        if (app->win->dock->tabs.items[i]->od != od) continue;
        if (index) *index = (u32)i;
        return app->win->dock->tabs.items[i];
    }
    return NULL;
}

// The console's document, made when there is none. With `focus` it is shown
// and gets the keyboard; otherwise whoever has it keeps it.
static OpenDoc *console_need(App *app, bool focus) {
    u32 index = 0;
    Tab *t = console_tab(app, &index);
    if (t && !focus) return t->od;
    if (t) {
        app->win->dock_visible = true;
        app_activate(app, app->win->dock, index);
        app->win->focus = FOCUS_EDITOR;
        return t->od;
    }
    Focus before = app->win->focus;
    bool in_dock = app->win->active_pane == app->win->dock;
    u32 active = app->win->dock->active;
    OpenDoc *od = app_add_virtual(app, doc_new(1), CONSOLE_TITLE);
    app_dock_tab(app, od);
    app->debug->console_open_line = false;
    if (focus) {
        app->win->focus = FOCUS_EDITOR;
    } else if (in_dock) {
        app_activate(app, app->win->dock, active); // the terminal in use stays in front
    } else {
        app_leave_dock(app);
        app->win->focus = before;
    }
    return od;
}

static u32 last_line_start(const Buffer *buf) {
    const Rope *text = buf_text(buf);
    return rope_line_start(text, rope_line_count(text) - 1);
}

// Inserts at `at` and takes along the cursors that were at or after it.
static void console_insert(App *app, OpenDoc *od, u32 at, Str text) {
    Buffer *buf = od->doc->buf;
    Pane *d = app->win->dock;
    u32 heads[16], n = 0;
    for (usize i = 0; i < d->tabs.len && n < ARRAY_LEN(heads); i++)
        if (d->tabs.items[i]->od == od) heads[n++] = sel_head(editor_primary(d->tabs.items[i]->ed));
    buf_edit(buf, at, at, text);
    n = 0;
    for (usize i = 0; i < d->tabs.len && n < ARRAY_LEN(heads); i++) {
        Tab *t = d->tabs.items[i];
        if (t->od != od) continue;
        u32 head = heads[n++];
        if (head >= at) editor_set_cursor(t->ed, head + (u32)text.len);
    }
    app->dirty = true;
}

// What the program and the adapter say goes above the line being typed. A
// piece that ends in the middle of a line is followed by a line break of
// ours, which the next piece goes in front of.
static void console_write(App *app, Str text) {
    struct Debug *d = app->debug;
    if (!d || d->closing || !text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    // Only what a text buffer can show: no control characters, valid UTF-8.
    text = utf8_sanitize(scratch.arena, text);
    char *clean = arena_alloc_n(scratch.arena, char, text.len + 2);
    usize len = 0;
    for (usize i = 0; i < text.len; i++) {
        u8 c = (u8)text.ptr[i];
        if (c >= 0x20 || c == '\n' || c == '\t') clean[len++] = (char)c;
    }
    if (len) {
        OpenDoc *od = console_need(app, false);
        Buffer *buf = od->doc->buf;
        if (buf_len(buf) > CONSOLE_MAX) {
            const Rope *rope = buf_text(buf);
            u32 cut = rope_line_start(rope, rope_line_count(rope) / 2);
            if (cut == 0) cut = buf_len(buf); // one endless line
            buf_edit(buf, 0, cut, S(""));
            d->console_open_line = false;
        }
        u32 at = last_line_start(buf);
        bool ends = clean[len - 1] == '\n';
        if (d->console_open_line && at > 0) {
            at--;
            if (ends) len--;
        } else if (!ends) {
            clean[len++] = '\n';
        }
        d->console_open_line = !ends;
        console_insert(app, od, at, (Str){clean, len});
    }
    scratch_end(scratch);
}

static void console_say(App *app, const char *fmt, ...) WYE_PRINTF(2, 3);
static void console_say(App *app, const char *fmt, ...) {
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    console_write(app, str_from_cstr(text));
}

static void on_evaluated(void *user, bool ok, Str result) {
    App *app = user;
    if (!app->debug || app->debug->closing) return;
    ArenaMark scratch = scratch_begin(NULL);
    console_write(app, str_fmt(scratch.arena, "%s%.*s\n", ok ? "" : "error: ", STR_ARG(result)));
    scratch_end(scratch);
}

void debug_evaluate(App *app, Str expr, DebugEvalFn fn, void *user) {
    struct Debug *d = app->debug;
    if (!d || !d->dap) {
        fn(user, false, S("nothing is being debugged"));
        return;
    }
    dap_evaluate_whole(d->dap, expr, fn, user);
}

static void rows_build(App *app);

static void history_add(struct Debug *d, Str expr) {
    bool repeated =
        d->history.len && str_eq(str_from_cstr(d->history.items[d->history.len - 1]), expr);
    if (!repeated) {
        if (d->history.len >= HISTORY_MAX) {
            free(d->history.items[0]);
            array_remove(&d->history, 0);
        }
        char *kept = malloc(expr.len + 1);
        ASSERT(kept);
        memcpy(kept, expr.ptr, expr.len);
        kept[expr.len] = 0;
        array_push(&d->history, kept);
    }
    d->history_at = (u32)d->history.len;
}

// The selected variable as an expression: its name after those of what it is a member of.
static Str selected_expression(App *app, Arena *arena) {
    struct Debug *d = app->debug;
    rows_build(app);
    if (!d->dap || d->selected >= d->rows.len || d->rows.items[d->selected].kind != ROW_VAR)
        return S("");
    u32 index = d->rows.items[d->selected].index;
    DapVar var = dap_var(d->dap, index);
    if (var.scope) return S("");
    Str path = str_dup(arena, str_from_cstr(var.name));
    u32 depth = var.depth;
    for (u32 i = index; i-- > 0 && depth > 0;) {
        DapVar up = dap_var(d->dap, i);
        if (up.depth >= depth) continue;
        depth = up.depth;
        if (up.scope) break;
        path = str_fmt(arena, "%s.%.*s", up.name, STR_ARG(path));
    }
    return path;
}

// Enter in the console: the line under the cursor is evaluated. From a line
// further up it is first copied to the end, so the history reads in order.
static void console_evaluate(App *app) {
    struct Debug *d = app->debug;
    Tab *t = app_active_tab(app);
    if (!t || !debug_is_console(app, t->od)) return;
    Buffer *buf = t->od->doc->buf;
    const Rope *rope = buf_text(buf);
    u32 row = rope_offset_to_point(rope, sel_head(editor_primary(t->ed))).row;
    ArenaMark scratch = scratch_begin(NULL);
    Str expr = str_trim(
        editor_text(t->ed, scratch.arena, rope_line_start(rope, row), rope_line_end(rope, row)));
    if (expr.len) {
        u32 last = last_line_start(buf);
        if (rope_line_start(rope, row) != last) buf_edit(buf, last, buf_len(buf), expr);
        buf_edit(buf, buf_len(buf), buf_len(buf), S("\n"));
        editor_set_cursor(t->ed, buf_len(buf));
        d->console_open_line = false;
        history_add(d, expr);
        dap_evaluate(d->dap, expr, on_evaluated, app);
    }
    scratch_end(scratch);
}

bool debug_history_applies(App *app) {
    Tab *t = app_active_tab(app);
    if (!app->debug || !t || !debug_is_console(app, t->od) || editor_sel_count(t->ed) != 1)
        return false;
    SelRange sel = editor_primary(t->ed);
    return sel.start == sel.end && sel.start >= last_line_start(t->od->doc->buf);
}

// Up and Down on the console's last line: what was evaluated before, as at a shell's prompt.
static void history_step(App *app, int delta) {
    struct Debug *d = app->debug;
    Tab *t = app_active_tab(app);
    if (!debug_history_applies(app) || !d->history.len) return;
    i64 at = (i64)d->history_at + delta;
    if (at < 0 || at > (i64)d->history.len) return;
    d->history_at = (u32)at;
    Buffer *buf = t->od->doc->buf;
    Str line = at < (i64)d->history.len ? str_from_cstr(d->history.items[at]) : S("");
    buf_edit(buf, last_line_start(buf), buf_len(buf), line);
    editor_set_cursor(t->ed, buf_len(buf));
    app->dirty = true;
}

// --- the host of the session -------------------------------------------------------

static void host_wake(void *user) {
    platform_wake();
}

static void host_output(void *user, const char *category, Str text) {
    UNUSED(category);
    console_write(user, text);
}

static bool host_terminal(void *user, const DapTerminal *t) {
    App *app = user;
    ArenaMark scratch = scratch_begin(NULL);
    Str line = S("");
    for (char **a = t->argv; *a; a++)
        line = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(line), line.len ? " " : "",
                       STR_ARG(tasks_quote(scratch.arena, str_from_cstr(*a))));
    terminal_run(app, *t->title ? t->title : "debug", line, *t->cwd ? t->cwd : app->root, t->env);
    scratch_end(scratch);
    return true;
}

// --- kept between runs of the editor -----------------------------------------------

static char *state_path(App *app, Arena *arena, bool make) {
    Str dir = str_fmt(arena, "%.*s/debug", STR_ARG(config_dir(arena)));
    if (make) {
        mkdir(str_cstr(arena, config_dir(arena)), 0755);
        mkdir(str_cstr(arena, dir), 0755);
    }
    return str_cstr(arena, str_fmt(arena, "%.*s/%016llx.json", STR_ARG(dir),
                                   (unsigned long long)str_hash(str_from_cstr(app->root))));
}

static void state_save(App *app) {
    struct Debug *d = app->debug;
    if (app->no_project) return;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    dap_save(d->dap, &out);
    wye_keep(app->wye, state_path(app, scratch.arena, true),
             (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    d->seen_breaks = dap_breaks_serial(d->dap);
    d->seen_watches = dap_watch_count(d->dap);
}

// Breakpoints of open files are anchors; a closed file leaves its rows.
static void attach_files(App *app) {
    struct Debug *d = app->debug;
    for (usize i = d->attached.len; i-- > 0;) {
        Attached *a = &d->attached.items[i];
        OpenDoc *od = app_find_doc(app, a->path);
        if (od && od->doc->buf == a->buf) continue;
        dap_breaks_detach(d->dap, a->path);
        free(a->path);
        array_remove(&d->attached, i);
    }
    for (u32 i = 0; i < dap_break_file_count(d->dap); i++) {
        const char *path = dap_break_file(d->dap, i);
        OpenDoc *od = app_find_doc(app, path);
        if (!od) continue;
        bool known = false;
        for (usize k = 0; k < d->attached.len; k++)
            known |= !strcmp(d->attached.items[k].path, path);
        if (known) continue;
        Attached a = {strdup(path), od->doc->buf};
        ASSERT(a.path);
        dap_breaks_attach(d->dap, path, od->doc->buf);
        array_push(&d->attached, a);
    }
}

void debug_doc_dropped(App *app, const OpenDoc *od) {
    struct Debug *d = app->debug;
    if (!d || d->closing) return;
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = d->attached.len; i-- > 0;) {
        Attached *a = &d->attached.items[i];
        if (a->buf != od->doc->buf) continue;
        // The rows as the text has them now, while it can still be asked.
        u32 *rows;
        dap_break_rows(d->dap, a->path, scratch.arena, &rows);
        dap_breaks_detach(d->dap, a->path);
        free(a->path);
        array_remove(&d->attached, i);
    }
    scratch_end(scratch);
}

// --- launching ---------------------------------------------------------------------

static const char *project_file(App *app, Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%s/.wye/debug.json", app->root));
}

static void load_configs(App *app) {
    struct Debug *d = app->debug;
    dap_configs_free(&d->configs);
    if (d->config_arena) arena_free(d->config_arena);
    Arena *a = d->config_arena = arena_new(0);
    const char *paths[] = {project_file(app, a),
                           str_cstr(a, str_fmt(a, "%.*s/debug.json", STR_ARG(config_dir(a))))};
    for (int i = 0; i < 2; i++) {
        Str json, error = {0};
        if (os_file_info(paths[i]).size < MB(4) && os_read_file(a, paths[i], &json) &&
            !dap_configs_load(&d->configs, json, i == 0, a, &error))
            app_set_status(app, "%s: %.*s", paths[i], STR_ARG(error));
    }
}

static void show_panel(App *app) {
    if (app->no_project) return;
    app_show_side(app, SIDE_DEBUG);
}

static void start_config(App *app, const DapConfig *given) {
    struct Debug *d = app->debug;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str error = {0};
    // debugpy runs in the project's interpreter unless the configuration names its own.
    DapConfig with_python = *given;
    const DapConfig *c = &with_python;
    const PythonEnv *env = python_env(app);
    bool project_python = dap_config_is_python(c) && !c->python.len && env->python[0];
    if (project_python) with_python.python = str_from_cstr(env->python);
    char **argv = dap_adapter_command(c, a, &error);
    if (argv && project_python && python_env_has_module(env, "debugpy") == 0) {
        // Said, and offered, rather than a run that fails with a traceback.
        python_offer_install(app, "debugpy", "to debug");
        scratch_end(scratch);
        return;
    }
    snprintf(d->last, sizeof d->last, "%.*s", (int)MIN(c->label.len, sizeof d->last - 1),
             c->label.ptr);
    d->chosen = true;
    if (!argv) {
        app_set_status(app, "%.*s", STR_ARG(error));
        scratch_end(scratch);
        return;
    }
    char *dir = str_cstr(a, config_dir(a));
    char *logs = str_cstr(a, str_fmt(a, "%s/logs", dir));
    mkdir(dir, 0755);
    mkdir(logs, 0755);
    DapLaunch launch = {.argv = argv,
                        .cwd = app->root,
                        .log_path = str_cstr(a, str_fmt(a, "%s/debug-adapter.log", logs)),
                        .adapter = str_cstr(a, c->adapter),
                        .name = d->last,
                        .attach = c->attach,
                        .arguments = dap_launch_arguments(c, app->root, a)};
    attach_files(app);
    console_need(app, false);
    console_say(app, "--- %s ---\n", d->last);
    if (dap_start(d->dap, &launch))
        show_panel(app);
    else
        app_set_status(app, "%s", dap_status(d->dap));
    scratch_end(scratch);
    app->dirty = true;
}

bool debug_start_json(App *app, Str json) {
    struct Debug *d = app->debug;
    if (!d || app->no_project) return false;
    Arena *a = arena_new(0);
    DapConfigs one = {0};
    Str error = {0};
    // One configuration, read as the files' lists are.
    Str list = str_fmt(a, "[%.*s]", STR_ARG(json));
    bool ok = dap_configs_load(&one, list, false, a, &error) && one.len;
    if (ok)
        start_config(app, &one.items[0]);
    else
        app_set_status(app, "cannot debug: %.*s",
                       STR_ARG(error.len ? error : S("no configuration")));
    dap_configs_free(&one);
    arena_free(a);
    return ok;
}

static const DapConfig *config_named(struct Debug *d, const char *label) {
    for (usize i = 0; i < d->configs.len; i++)
        if (str_eq(d->configs.items[i].label, str_from_cstr(label))) return &d->configs.items[i];
    return NULL;
}

static void config_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Debug *d = app->debug;
    if (item->ref < d->configs.len && item->label[0])
        start_config(app, &d->configs.items[item->ref]);
}

// Starts the configuration used last, or asks which one. What a project
// brings is somebody else's command line: it runs once the person has seen
// and chosen it, as tasks do.
static void start(App *app, bool again) {
    struct Debug *d = app->debug;
    load_configs(app);
    if (!d->configs.len) {
        app_set_status(app, "no debug configurations: Run > Edit Debug Configurations");
        return;
    }
    const DapConfig *last = d->chosen ? config_named(d, d->last) : NULL;
    if (last && (again || d->configs.len == 1)) {
        start_config(app, last);
        return;
    }
    if (d->configs.len == 1 && !d->configs.items[0].project) {
        start_config(app, &d->configs.items[0]);
        return;
    }
    array_clear(&app->win->picker.all);
    for (int pass = 0; pass < 2; pass++) {
        for (usize i = 0; i < d->configs.len; i++) {
            const DapConfig *c = &d->configs.items[i];
            if ((c == last) != (pass == 0)) continue; // the one used last comes first
            PickItem item = {.ref = (u32)i};
            snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(c->label.len, 250),
                     c->label.ptr);
            Str program = json_str(json_get(c->raw, "program"), S(""));
            Str how = c->command.len ? c->command.items[0] : c->adapter;
            snprintf(item.detail, sizeof item.detail, "%.*s %.*s", (int)MIN(how.len, 20), how.ptr,
                     (int)MIN(program.len, 36), program.ptr);
            // Where gdb connects, and the server a configuration starts for it: a command
            // line like the adapter's, to be seen before it is chosen.
            const JsonValue *server = json_get(c->raw, "server");
            Str target = json_str(json_get(c->raw, "target"), S(""));
            Str runs = server && server->type == JSON_ARRAY ? json_str(json_at(server, 0), S(""))
                                                            : json_str(server, S(""));
            usize used = strlen(item.detail);
            if (runs.len)
                snprintf(item.detail, sizeof item.detail, "%.*s, server: %.*s",
                         (int)MIN(how.len, 12), how.ptr, (int)MIN(runs.len, 44), runs.ptr);
            else if (target.len)
                snprintf(item.detail + used, sizeof item.detail - used, " at %.*s",
                         (int)MIN(target.len, 40), target.ptr);
            while (*item.label && !utf8_valid(str_from_cstr(item.label)))
                item.label[strlen(item.label) - 1] = 0;
            while (*item.detail && !utf8_valid(str_from_cstr(item.detail)))
                item.detail[strlen(item.detail) - 1] = 0;
            array_push(&app->win->picker.all, item);
        }
    }
    picker_open_list(app, "Debug which configuration", config_answer);
}

static void edit_configs(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = str_fmt(scratch.arena, "%s/.wye", app->root);
    const char *path = project_file(app, scratch.arena);
    os_make_dir(str_cstr(scratch.arena, dir));
    bool made = files_make_starter(
        app, path,
        S("// Debug configurations of this project: Run > Start Debugging (F5).\n"
          "//\n"
          "//   adapter   \"lldb-dap\" (C, C++, Rust, Zig...), \"gdb\", \"debugpy\" (Python),\n"
          "//             or any other with \"command\": [\"path/to/adapter\", \"arguments\"]\n"
          "//             \"gdb-mi\" for a board behind a debug probe or an emulator: gdb\n"
          "//             connects to \"target\" (\"localhost:3333\"), after starting the gdb\n"
          "//             server named by \"server\"; see documentation/embedded.md\n"
          "//   request   \"launch\" (the default) or \"attach\" (then give \"pid\")\n"
          "//   program   what to debug; relative paths start at the project's folder,\n"
          "//             and so does \"cwd\"\n"
          "//\n"
          "// Members not listed here go to the adapter as they are.\n"
          "[\n"
          "    {\n"
          "        \"label\": \"program\",\n"
          "        \"adapter\": \"lldb-dap\",\n"
          "        \"program\": \"build/program\",\n"
          "        \"args\": [],\n"
          "        \"cwd\": \".\",\n"
          "        \"env\": {},\n"
          "        \"stopOnEntry\": false\n"
          "    }\n"
          "]\n"));
    if (made) {
        app_open_path(app, path);
        app->win->focus = FOCUS_EDITOR;
    }
    scratch_end(scratch);
}

// --- places ------------------------------------------------------------------------

// Shows a row of a file. With `keep`, whoever had the keyboard keeps it.
static void go_to(App *app, const char *path, u32 row, bool keep) {
    if (path[0] != '/' || !os_file_info(path).exists || os_file_info(path).is_dir) return;
    Focus focus = app->win->focus;
    bool in_dock = app->win->active_pane == app->win->dock;
    Tab *t = app_open_path(app, path);
    if (t && t->kind == TAB_TEXT) {
        const Rope *rope = buf_text(t->od->doc->buf);
        editor_set_cursor(t->ed, rope_line_start(rope, MIN(row, rope_line_count(rope) - 1)));
    }
    if (keep && in_dock && app->win->dock_visible)
        app_activate(app, app->win->dock, app->win->dock->active);
    if (keep && focus != FOCUS_PICKER) app->win->focus = focus;
    if (!keep) app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
}

// The file and row the cursor is in: of the file itself, also from excerpts.
static OpenDoc *cursor_place(App *app, u32 *row) {
    Tab *t = app_text_tab(app);
    if (!t || debug_is_console(app, t->od)) return NULL;
    u32 at;
    OpenDoc *od = multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at);
    if (!od || !od->path || od->multi) return NULL;
    *row = rope_offset_to_point(buf_text(od->doc->buf), at).row;
    return od;
}

static void toggle_at(App *app, OpenDoc *od, u32 row) {
    struct Debug *d = app->debug;
    dap_breaks_attach(d->dap, od->path, od->doc->buf);
    attach_files(app); // notes the buffer, to let go of it when the file closes
    bool now = dap_break_toggle(d->dap, od->path, row);
    // An attach of a file that had no entry yet is only known now.
    attach_files(app);
    app_set_status(app, now ? "breakpoint at line %u" : "breakpoint removed from line %u", row + 1);
    app->dirty = true;
}

// --- what a breakpoint does besides stopping ---------------------------------------

static const char *const k_edit_titles[] = {"Condition", "Hit Count", "Log Message"};
static const char *const k_edit_hints[] = {
    "Condition: stops only when this expression is true",
    "Hit count: stops at this hit, as 3 or >= 5 for most adapters",
    "Log message: logs this instead of stopping, {expression} replaced by its value",
};

static Str *edit_field(DapBreakSettings *b, EditKind kind) {
    return kind == EDIT_CONDITION ? &b->condition : kind == EDIT_HIT ? &b->hit : &b->log;
}

static void edit_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    struct Debug *d = app->debug;
    if (!d->edit_path) return;
    DapBreakSettings b = {0};
    dap_break_settings(d->dap, d->edit_path, d->edit_row, &b);
    // The settings point into the session, which dap_break_set replaces: copied first.
    ArenaMark scratch = scratch_begin(NULL);
    b.condition = str_dup(scratch.arena, b.condition);
    b.hit = str_dup(scratch.arena, b.hit);
    b.log = str_dup(scratch.arena, b.log);
    *edit_field(&b, d->edit_kind) = str_trim(text);
    if (dap_break_set(d->dap, d->edit_path, d->edit_row, &b))
        app_set_status(app, "breakpoint at line %u: %s %s", d->edit_row + 1,
                       k_edit_titles[d->edit_kind], str_trim(text).len ? "set" : "removed");
    else
        app_set_status(app, "too many breakpoints in this file");
    scratch_end(scratch);
    attach_files(app);
    app->dirty = true;
}

static void edit_ask(App *app, EditKind kind) {
    struct Debug *d = app->debug;
    d->edit_kind = kind;
    DapBreakSettings b = {0};
    dap_break_settings(d->dap, d->edit_path, d->edit_row, &b);
    Str now = *edit_field(&b, kind);
    picker_open(app, PICK_INPUT, k_edit_hints[kind], edit_answer);
    if (now.len) editor_insert(app->win->picker.query, now);
}

static void edit_kind_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item) edit_ask(app, (EditKind)item->ref);
}

// The settings of the breakpoint on a row: which one first, then its text. The row gets a
// breakpoint if it has none.
static void edit_break(App *app, const char *path, const Buffer *buf, u32 row, bool log) {
    struct Debug *d = app->debug;
    if (buf) dap_breaks_attach(d->dap, path, buf);
    attach_files(app);
    free(d->edit_path);
    d->edit_path = strdup(path);
    ASSERT(d->edit_path);
    d->edit_row = row;
    if (log) {
        edit_ask(app, EDIT_LOG);
        return;
    }
    DapBreakSettings b = {0};
    dap_break_settings(d->dap, path, row, &b);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < ARRAY_LEN(k_edit_titles); i++) {
        PickItem item = {.ref = i};
        Str now = *edit_field(&b, (EditKind)i);
        snprintf(item.label, sizeof item.label, "%s", k_edit_titles[i]);
        snprintf(item.detail, sizeof item.detail, "%.*s", (int)MIN(now.len, 60), now.ptr);
        array_push(&app->win->picker.all, item);
    }
    char title[64];
    snprintf(title, sizeof title, "Breakpoint at line %u", row + 1);
    picker_open_list(app, title, edit_kind_answer);
}

// The breakpoint to edit: the one selected in the panel, else the cursor's row.
static void edit_chosen(App *app, bool log) {
    struct Debug *d = app->debug;
    u32 row;
    OpenDoc *od;
    rows_build(app);
    if (app->win->focus == FOCUS_DEBUG && d->selected < d->rows.len &&
        d->rows.items[d->selected].kind == ROW_BREAK) {
        Row r = d->rows.items[d->selected];
        char *path = strdup(dap_break_file(d->dap, r.index));
        ASSERT(path);
        edit_break(app, path, NULL, r.line, log);
        free(path);
    } else if ((od = cursor_place(app, &row)) != NULL) {
        edit_break(app, od->path, od->doc->buf, row, log);
    } else {
        app_set_status(app, "breakpoints go in files");
    }
}

static void function_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    text = str_trim(text);
    if (!text.len) return;
    if (!dap_func_break_add(app->debug->dap, text, NULL))
        app_set_status(app, "there is already a breakpoint on %.*s", STR_ARG(text));
    app->dirty = true;
}

// --- answers about a variable ------------------------------------------------------

static void on_watched(void *user, bool ok, Str result) {
    App *app = user;
    if (!app->debug || app->debug->closing) return;
    if (ok)
        app_set_status(app, "the program stops when %.*s changes", STR_ARG(result));
    else
        app_set_status(app, "%.*s", STR_ARG(result));
    app->dirty = true;
}

static void on_value_set(void *user, bool ok, Str result) {
    App *app = user;
    if (!app->debug || app->debug->closing) return;
    app_set_status(app, ok ? "now %.*s" : "not changed: %.*s", STR_ARG(result));
    app->dirty = true;
}

// The variable selected in the panel, as an index into the session's rows.
static bool selected_var(App *app, u32 *index) {
    struct Debug *d = app->debug;
    rows_build(app);
    if (d->selected >= d->rows.len || d->rows.items[d->selected].kind != ROW_VAR) return false;
    *index = d->rows.items[d->selected].index;
    return !dap_var(d->dap, *index).scope;
}

static void value_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    u32 index;
    if (!str_trim(text).len || !selected_var(app, &index)) return;
    dap_var_set(app->debug->dap, index, str_trim(text), on_value_set, app);
}

bool debug_hover(App *app, const OpenDoc *od, Str expr, DebugEvalFn fn, void *user) {
    struct Debug *d = app->debug;
    if (!d || !od || !od->path || od->multi || !expr.len || dap_state(d->dap) != DAP_STOPPED)
        return false;
    dap_evaluate_hover(d->dap, expr, fn, user);
    return true;
}

bool debug_gutter_click(App *app, Tab *t, f32 x, f32 y) {
    EditorView *view = &t->view;
    // The blame column, at the gutter's right, opens a commit rather than setting a breakpoint.
    if (!app->debug || t->od->multi || !t->od->path || view->plain ||
        !rect_contains(view->area, x, y) || x >= view->area.x + view->gutter_w - view->blame_w)
        return false;
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(y - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap || drow >= dmap_row_count(editor_display(t->ed))) return false;
    u32 offset = dmap_point_to_offset(editor_display(t->ed), (DisplayPoint){drow, 0});
    toggle_at(app, t->od, rope_offset_to_point(buf_text(t->od->doc->buf), offset).row);
    return true;
}

u32 debug_row_marks(const OpenDoc *od, u32 row) {
    struct Debug *d = od && od->app ? od->app->debug : NULL;
    if (!d || !od->path || od->multi) return 0;
    u32 marks = 0;
    DapBreakSettings b;
    if (dap_break_settings(d->dap, od->path, row, &b)) {
        marks |=
            dap_break_verified(d->dap, od->path, row) == 0 ? DEBUG_MARK_PENDING : DEBUG_MARK_BREAK;
        if (b.log.len) marks |= DEBUG_MARK_LOG;
        if (b.condition.len || b.hit.len) marks |= DEBUG_MARK_COND;
    }
    if (d->stop_path && d->stop_row == row && !strcmp(d->stop_path, od->path))
        marks |= d->stop_top ? DEBUG_MARK_HERE : DEBUG_MARK_FRAME;
    return marks;
}

void debug_draw_marks(Renderer *r, u32 marks, RectF line, f32 gutter_w, f32 scale) {
    // Where the program stands: the whole row tinted, and a pointer in the gutter.
    if (marks & (DEBUG_MARK_HERE | DEBUG_MARK_FRAME)) {
        Color c = marks & DEBUG_MARK_HERE ? g_theme.warn : g_theme.good;
        gfx_rect(r, line, color_alpha(c, 0.16f));
        f32 h = roundf(line.h * 0.5f), w = roundf(4 * scale);
        f32 x = line.x + gutter_w - roundf(6 * scale), y = line.y + roundf((line.h - h) * 0.5f);
        // An arrow head made of bars that get shorter.
        for (int i = 0; i < 3; i++)
            gfx_rect(
                r,
                (RectF){x + (f32)i * w / 3, y + (f32)i * h / 6, ceilf(w / 3), h - (f32)i * h / 3},
                c);
    }
    if (marks & (DEBUG_MARK_BREAK | DEBUG_MARK_PENDING)) {
        f32 side = roundf(MIN(9 * scale, line.h - 4 * scale));
        RectF dot = {line.x + roundf(5 * scale), line.y + roundf((line.h - side) * 0.5f), side,
                     side};
        bool solid = (marks & DEBUG_MARK_BREAK) != 0;
        // One that logs is a square, as in other debuggers; one with a condition has a bar.
        f32 radius = marks & DEBUG_MARK_LOG ? roundf(side * 0.15f) : side * 0.5f;
        gfx_rect_styled(r, dot, solid ? g_theme.bad : color_alpha(g_theme.bad, 0), radius,
                        solid ? 0 : MAX(1, roundf(1.5f * scale)), g_theme.bad);
        if (marks & DEBUG_MARK_COND) {
            f32 bar = MAX(1, roundf(1.5f * scale)), inset = roundf(side * 0.25f);
            gfx_rect(
                r,
                (RectF){dot.x + inset, dot.y + roundf((side - bar) * 0.5f), side - 2 * inset, bar},
                solid ? g_theme.background : g_theme.bad);
        }
    }
}

bool debug_running(App *app) {
    if (!app->debug || !app->debug->dap) return false;
    DapState state = dap_state(app->debug->dap);
    return state == DAP_STARTING || state == DAP_RUNNING || state == DAP_STOPPED;
}

bool debug_awaiting(App *app) {
    return app->debug && app->debug->dap && dap_awaiting(app->debug->dap);
}

Color debug_icon_color(App *app, Color normal) {
    if (!app->debug) return normal;
    switch (dap_state(app->debug->dap)) {
    case DAP_STOPPED:
        return g_theme.warn;
    case DAP_OFF:
        return normal;
    default:
        return g_theme.good;
    }
}

// --- life cycle --------------------------------------------------------------------

void debug_init(App *app) {
    struct Debug *d = calloc(1, sizeof *d);
    ASSERT(d);
    app->debug = d;
    d->dap = dap_new((DapHost){
        .user = app, .wake = host_wake, .output = host_output, .run_in_terminal = host_terminal});
    if (!app->no_project) {
        ArenaMark scratch = scratch_begin(NULL);
        Str json;
        const char *path = state_path(app, scratch.arena, false);
        if (os_file_info(path).size < MB(4) && os_read_file(scratch.arena, path, &json))
            dap_load(d->dap, json);
        scratch_end(scratch);
    }
    d->seen_breaks = dap_breaks_serial(d->dap);
    d->seen_watches = dap_watch_count(d->dap);
}

void debug_shutdown(App *app) {
    struct Debug *d = app->debug;
    if (!d) return;
    // The documents are still there: the rows are taken from them once more.
    attach_files(app);
    dap_poll(d->dap);
    if (d->seen_breaks != dap_breaks_serial(d->dap) || d->seen_watches != dap_watch_count(d->dap))
        state_save(app);
    d->closing = true;
    dap_free(d->dap);
    for (usize i = 0; i < d->attached.len; i++) free(d->attached.items[i].path);
    array_free(&d->attached);
    array_free(&d->rows);
    for (usize i = 0; i < d->history.len; i++) free(d->history.items[i]);
    array_free(&d->history);
    free(d->edit_path);
    dap_configs_free(&d->configs);
    if (d->config_arena) arena_free(d->config_arena);
    free(d->stop_path);
    free(d);
    app->debug = NULL;
}

void debug_configure(App *app, const JsonValue *settings) {
    UNUSED(app);
    UNUSED(settings);
}

void debug_tick(App *app) {
    struct Debug *d = app->debug;
    if (!d) return;
    attach_files(app);
    if (dap_poll(d->dap)) app->dirty = true;
    DapSession *s = d->dap;
    DapState state = dap_state(s);
    if (state != d->seen_state) {
        d->seen_state = state;
        if (state == DAP_STOPPED || state == DAP_OFF) app_set_status(app, "%s", dap_status(s));
        app->dirty = true;
    }
    if (dap_place_serial(s) != d->seen_place) {
        d->seen_place = dap_place_serial(s);
        free(d->stop_path);
        d->stop_path = NULL;
        u32 current = dap_current_frame(s);
        if (state == DAP_STOPPED && current < dap_frame_count(s)) {
            DapFrame f = dap_frame(s, current);
            // Instructions are what there is to show of a frame without a file.
            if ((d->disasm || f.path[0] != '/') && dap_can_disassemble(s)) dap_disassemble(s);
            if (f.path[0] == '/') {
                d->stop_path = strdup(f.path);
                d->stop_row = f.row;
                d->stop_top = current == 0;
                go_to(app, f.path, f.row,
                      app->win->focus == FOCUS_DEBUG || app->win->active_pane == app->win->dock);
            }
        }
        app->dirty = true;
    }
    if (d->restart && state == DAP_OFF) {
        d->restart = false;
        start(app, true);
    }
    if (d->seen_breaks != dap_breaks_serial(s) || d->seen_watches != dap_watch_count(s))
        state_save(app);
}

// --- the panel ---------------------------------------------------------------------

static void rows_build(App *app) {
    struct Debug *d = app->debug;
    DapSession *s = d->dap;
    array_clear(&d->rows);
#define PUSH(...) array_push(&d->rows, ((Row){__VA_ARGS__}))
    if (dap_session_count(s) > 1) {
        PUSH(ROW_HEAD, SECTION_SESSIONS, 0, "SESSIONS");
        for (u32 i = 0; i < dap_session_count(s); i++) PUSH(ROW_SESSION, i, 0, NULL);
    }
    if (dap_state(s) == DAP_STOPPED) {
        if (dap_thread_count(s) > 1) {
            PUSH(ROW_HEAD, SECTION_THREADS, 0, "THREADS");
            for (u32 i = 0; i < dap_thread_count(s); i++) PUSH(ROW_THREAD, i, 0, NULL);
        }
        PUSH(ROW_HEAD, SECTION_STACK, 0, "CALL STACK");
        for (u32 i = 0; i < dap_frame_count(s); i++) PUSH(ROW_FRAME, i, 0, NULL);
        PUSH(ROW_HEAD, SECTION_VARIABLES, 0, "VARIABLES");
        for (u32 i = 0; i < dap_var_count(s); i++) PUSH(ROW_VAR, i, 0, NULL);
        if (dap_instruction_count(s)) {
            PUSH(ROW_HEAD, SECTION_DISASSEMBLY, 0,
                 d->instruction_steps ? "DISASSEMBLY (steps by instruction)" : "DISASSEMBLY");
            for (u32 i = 0; i < dap_instruction_count(s); i++) PUSH(ROW_INSTR, i, 0, NULL);
        }
    }
    PUSH(ROW_HEAD, SECTION_WATCHES, 0, "WATCHES");
    for (u32 i = 0; i < dap_watch_count(s); i++) PUSH(ROW_WATCH, i, 0, NULL);
    if (!dap_watch_count(s)) PUSH(ROW_NOTE, SECTION_WATCHES, 0, "none: click here to add one");
    PUSH(ROW_HEAD, SECTION_BREAKPOINTS, 0, "BREAKPOINTS");
    usize before = d->rows.len;
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < dap_break_file_count(s); i++) {
        u32 *rows;
        u32 n = dap_break_rows(s, dap_break_file(s, i), scratch.arena, &rows);
        for (u32 k = 0; k < n; k++) PUSH(ROW_BREAK, i, rows[k], NULL);
    }
    scratch_end(scratch);
    for (u32 i = 0; i < dap_func_break_count(s); i++) PUSH(ROW_FUNC, i, 0, NULL);
    for (u32 i = 0; i < dap_data_break_count(s); i++) PUSH(ROW_DATA, i, 0, NULL);
    if (d->rows.len == before)
        PUSH(ROW_NOTE, SECTION_BREAKPOINTS, 0, "none: click beside a line number");
#undef PUSH
    if (d->selected >= d->rows.len) d->selected = (u32)d->rows.len - 1;
}

static bool selectable(const Row *row) {
    return row->kind != ROW_HEAD && row->kind != ROW_NOTE;
}

static const char *button_label(App *app, int i) {
    return i == 0 && dap_state(app->debug->dap) == DAP_STOPPED ? "Continue" : k_buttons[i].label;
}

void debug_panel_draw(App *app, RectF area) {
    struct Debug *d = app->debug;
    DapSession *s = d->dap;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 pad = px(app, UI_PANEL_PAD), rh = m.line_height + px(app, 4);
    f32 right = area.x + area.w;

    // The controls, in two rows of three, then what the run is doing.
    f32 bh = m.line_height + px(app, 8), gap = px(app, 4);
    f32 bw = floorf((area.w - 2 * pad - 2 * gap) / 3);
    for (int i = 0; i < BUTTONS; i++) {
        RectF b = {area.x + pad + (f32)(i % 3) * (bw + gap),
                   area.y + px(app, 4) + (f32)(i / 3) * (bh + gap), bw, bh};
        d->buttons[i] = b;
        bool on = debug_enabled(app, k_buttons[i].action);
        ui_button(app, b, str_from_cstr(button_label(app, i)), UI_BUTTON_OUTLINE,
                  on ? 0 : UI_DISABLED);
    }
    f32 y = d->buttons[BUTTONS - 1].y + bh + px(app, 6);
    DapState state = dap_state(s);
    draw_text(r, app->win->ui_fonts, str_from_cstr(dap_status(s)), area.x + pad,
              ui_text_base(app->win->ui_fonts, y, m.line_height),
              state == DAP_STOPPED ? g_theme.warn
              : state == DAP_OFF   ? g_theme.dim
                                   : g_theme.good,
              area.x, right - px(app, 4));
    y += rh + px(app, 2);

    rows_build(app);
    d->list = (RectF){area.x, y, area.w, MAX(area.y + area.h - y, 0)};
    d->row_h = rh;
    f64 max = MAX((f64)d->rows.len * rh - d->list.h, 0);
    if (d->reveal) {
        f64 at = (f64)d->selected * rh;
        if (at < d->scroll) d->scroll = at;
        if (at + rh > d->scroll + d->list.h) d->scroll = at + rh - d->list.h;
        d->reveal = false;
    }
    d->scroll = CLAMP(d->scroll, 0, max);
    gfx_clip(r, &d->list);
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < d->rows.len; i++) {
        const Row *row = &d->rows.items[i];
        f32 ry = d->list.y + (f32)i * rh - (f32)floor(d->scroll);
        if (ry + rh < d->list.y || ry > d->list.y + d->list.h) continue;
        f32 base = ry + px(app, 2) + m.baseline, x = area.x + pad;
        if (i == d->selected && app->win->focus == FOCUS_DEBUG && selectable(row))
            gfx_rect(r, (RectF){area.x, ry, area.w, rh}, g_theme.selection);
        switch (row->kind) {
        case ROW_HEAD:
            gfx_rect(r, (RectF){area.x, ry, area.w, ui_hair(app)}, g_theme.panel_border);
            x = draw_text(r, app->win->ui_fonts, str_from_cstr(row->text), x,
                          ui_text_base(app->win->ui_fonts, ry, rh), g_theme.inlay, area.x, right);
            if (row->index == SECTION_WATCHES)
                draw_text(r, app->win->fonts, S("+"), right - pad - m.space_width, base,
                          g_theme.dim, area.x, right);
            break;
        case ROW_NOTE:
            draw_text(r, app->win->ui_fonts, str_from_cstr(row->text), x + m.space_width,
                      ui_text_base(app->win->ui_fonts, ry, rh), g_theme.dim, area.x, right - pad);
            break;
        case ROW_THREAD: {
            DapThread t = dap_thread(s, row->index);
            bool current = t.id == dap_current_thread(s);
            Str label =
                str_fmt(scratch.arena, "%s #%lld %s", current ? ">" : " ", (long long)t.id, t.name);
            draw_text(r, app->win->fonts, label, x, base, current ? g_theme.text : g_theme.dim,
                      area.x, right);
            break;
        }
        case ROW_FRAME: {
            DapFrame f = dap_frame(s, row->index);
            bool current = row->index == dap_current_frame(s), file = f.path[0] != 0;
            x = draw_text(r, app->win->fonts, current ? S("> ") : S("  "), x, base, g_theme.warn,
                          area.x, right);
            x = draw_text(r, app->win->fonts, str_from_cstr(f.name[0] ? f.name : "?"), x, base,
                          !file     ? g_theme.dim
                          : current ? g_theme.text
                                    : g_theme.syn_function,
                          area.x, right);
            if (file)
                draw_text(r, app->win->fonts,
                          str_fmt(scratch.arena, "  %.*s:%u",
                                  STR_ARG(base_name(str_from_cstr(f.path))), f.row + 1),
                          x, base, g_theme.dim, area.x, right);
            break;
        }
        case ROW_VAR: {
            DapVar v = dap_var(s, row->index);
            x += (f32)v.depth * m.space_width * 2;
            draw_text(r, app->win->fonts,
                      !v.parent    ? S(" ")
                      : v.expanded ? S("v")
                                   : S(">"),
                      x, base, g_theme.dim, area.x, right);
            x += m.space_width * 2;
            x = draw_text(r, app->win->fonts, str_from_cstr(v.name), x, base,
                          v.scope ? g_theme.text : g_theme.syn_property, area.x, right);
            if (!v.scope && v.value[0]) {
                x = draw_text(r, app->win->fonts, S(" = "), x, base, g_theme.dim, area.x, right);
                // The first line of a value is what fits in a row.
                Str value = str_from_cstr(v.value);
                usize nl = str_find_char(value, '\n');
                if (nl != STR_NPOS) value.len = nl;
                draw_text(r, app->win->fonts, value, x, base, g_theme.text, area.x, right);
            }
            break;
        }
        case ROW_WATCH: {
            DapWatch w = dap_watch(s, row->index);
            x = draw_text(r, app->win->fonts, str_from_cstr(w.expr), x + m.space_width * 2, base,
                          g_theme.syn_property, area.x, right);
            x = draw_text(r, app->win->fonts, S(" = "), x, base, g_theme.dim, area.x, right);
            Str value = str_from_cstr(w.value[0] ? w.value : "not available");
            usize nl = str_find_char(value, '\n');
            if (nl != STR_NPOS) value.len = nl;
            draw_text(r, app->win->fonts, value, x, base,
                      w.failed     ? g_theme.bad
                      : w.value[0] ? g_theme.text
                                   : g_theme.dim,
                      area.x, right);
            break;
        }
        case ROW_BREAK: {
            const char *path = dap_break_file(s, row->index);
            int verified = dap_break_verified(s, path, row->line);
            debug_draw_marks(r, verified == 0 ? DEBUG_MARK_PENDING : DEBUG_MARK_BREAK,
                             (RectF){x - px(app, 5), ry, area.w, rh}, 0, app->win->scale);
            Str shown = shown_path(app, path);
            x = draw_text(r, app->win->fonts, base_name(shown), x + m.space_width * 2, base,
                          g_theme.text, area.x, right);
            x = draw_text(r, app->win->fonts, str_fmt(scratch.arena, ":%u", row->line + 1), x, base,
                          g_theme.text, area.x, right);
            DapBreakSettings b;
            Str what = S("");
            if (dap_break_settings(s, path, row->line, &b))
                what = b.log.len         ? str_fmt(scratch.arena, "log %.*s", STR_ARG(b.log))
                       : b.condition.len ? str_fmt(scratch.arena, "if %.*s", STR_ARG(b.condition))
                       : b.hit.len       ? str_fmt(scratch.arena, "hit %.*s", STR_ARG(b.hit))
                                         : S("");
            if (what.len)
                x = draw_text(r, app->win->fonts, what, x + m.space_width, base, g_theme.syn_string,
                              area.x, right - px(app, 4));
            draw_text(r, app->win->fonts, str_sub(shown, 0, shown.len - base_name(shown).len),
                      x + m.space_width, base, g_theme.dim, area.x, right - px(app, 4));
            break;
        }
        case ROW_FUNC: {
            DapFuncBreak fb = dap_func_break(s, row->index);
            debug_draw_marks(r, fb.verified == 0 ? DEBUG_MARK_PENDING : DEBUG_MARK_BREAK,
                             (RectF){x - px(app, 5), ry, area.w, rh}, 0, app->win->scale);
            x = draw_text(r, app->win->fonts, str_fmt(scratch.arena, "%s()", fb.name),
                          x + m.space_width * 2, base, g_theme.syn_function, area.x, right);
            if (fb.condition[0])
                draw_text(r, app->win->fonts, str_fmt(scratch.arena, " if %s", fb.condition), x,
                          base, g_theme.syn_string, area.x, right - px(app, 4));
            break;
        }
        case ROW_DATA: {
            DapDataBreak db = dap_data_break(s, row->index);
            debug_draw_marks(r, db.verified == 0 ? DEBUG_MARK_PENDING : DEBUG_MARK_BREAK,
                             (RectF){x - px(app, 5), ry, area.w, rh}, 0, app->win->scale);
            x = draw_text(r, app->win->fonts, str_from_cstr(db.description), x + m.space_width * 2,
                          base, g_theme.syn_property, area.x, right);
            draw_text(r, app->win->fonts, S(" when written"), x, base, g_theme.dim, area.x,
                      right - px(app, 4));
            break;
        }
        case ROW_SESSION: {
            bool current = row->index == dap_session_focus(s);
            DapState st = dap_session_state(s, row->index);
            x = draw_text(r, app->win->fonts, current ? S("> ") : S("  "), x, base, g_theme.warn,
                          area.x, right);
            x = draw_text(r, app->win->fonts, str_from_cstr(dap_session_name(s, row->index)), x,
                          base, current ? g_theme.text : g_theme.dim, area.x, right);
            draw_text(r, app->win->fonts,
                      st == DAP_STOPPED   ? S("  stopped")
                      : st == DAP_RUNNING ? S("  running")
                                          : S(""),
                      x, base, g_theme.dim, area.x, right - px(app, 4));
            break;
        }
        case ROW_INSTR: {
            DapInstruction in = dap_instruction(s, row->index);
            if (in.current)
                gfx_rect(r, (RectF){area.x, ry, area.w, rh}, color_alpha(g_theme.warn, 0.16f));
            x = draw_text(r, app->win->fonts, in.current ? S("> ") : S("  "), x, base, g_theme.warn,
                          area.x, right);
            x = draw_text(r, app->win->fonts, str_fmt(scratch.arena, "%s  ", in.address), x, base,
                          g_theme.dim, area.x, right);
            x = draw_text(r, app->win->fonts, str_from_cstr(in.text), x, base,
                          in.current ? g_theme.text : g_theme.syn_keyword, area.x, right);
            if (in.symbol[0])
                draw_text(r, app->win->fonts, str_fmt(scratch.arena, "  <%s>", in.symbol), x, base,
                          g_theme.dim, area.x, right - px(app, 4));
            break;
        }
        }
    }
    scratch_end(scratch);
    scrollbar_draw(app, d, d->list, d->scroll, max, 0, 0);
    gfx_clip(r, NULL);
}

static void watch_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    if (str_trim(text).len && !dap_watch_add(app->debug->dap, text))
        app_set_status(app, "that cannot be watched");
}

static void row_activate(App *app, u32 index) {
    struct Debug *d = app->debug;
    if (index >= d->rows.len) return;
    Row row = d->rows.items[index];
    switch (row.kind) {
    case ROW_THREAD:
        dap_select_thread(d->dap, dap_thread(d->dap, row.index).id);
        break;
    case ROW_FRAME:
        dap_select_frame(d->dap, row.index);
        break;
    case ROW_VAR:
        dap_var_toggle(d->dap, row.index);
        break;
    case ROW_BREAK:
        go_to(app, dap_break_file(d->dap, row.index), row.line, true);
        break;
    case ROW_SESSION:
        dap_session_select(d->dap, row.index);
        break;
    case ROW_HEAD:
    case ROW_NOTE:
        if (row.index == SECTION_WATCHES)
            picker_open(app, PICK_INPUT, "Watch expression", watch_answer);
        break;
    default:
        break;
    }
    app->dirty = true;
}

static void row_remove(App *app, u32 index) {
    struct Debug *d = app->debug;
    if (index >= d->rows.len) return;
    Row row = d->rows.items[index];
    if (row.kind == ROW_WATCH) dap_watch_remove(d->dap, row.index);
    if (row.kind == ROW_FUNC) dap_func_break_remove(d->dap, row.index);
    if (row.kind == ROW_DATA) dap_data_break_remove(d->dap, row.index);
    if (row.kind == ROW_BREAK) {
        // By its path, which the removal may free.
        char *path = strdup(dap_break_file(d->dap, row.index));
        ASSERT(path);
        dap_break_toggle(d->dap, path, row.line);
        free(path);
    }
    app->dirty = true;
}

static i64 row_at(App *app, f32 x, f32 y) {
    struct Debug *d = app->debug;
    if (!rect_contains(d->list, x, y) || d->row_h <= 0) return -1;
    u32 row = (u32)(((f64)(y - d->list.y) + d->scroll) / d->row_h);
    return row < d->rows.len ? (i64)row : -1;
}

void debug_panel_click(App *app, const Event *ev) {
    struct Debug *d = app->debug;
    if (ev->button != 1) return;
    for (int i = 0; i < BUTTONS; i++) {
        if (!rect_contains(d->buttons[i], ev->x, ev->y)) continue;
        if (debug_enabled(app, k_buttons[i].action)) app_run_action(app, k_buttons[i].action);
        return;
    }
    i64 row = row_at(app, ev->x, ev->y);
    if (row < 0) return;
    if (selectable(&d->rows.items[row])) d->selected = (u32)row;
    row_activate(app, (u32)row);
}

void debug_panel_scroll(App *app, f64 dy) {
    app->debug->scroll += dy;
}

void debug_panel_context(App *app, const Event *ev) {
    struct Debug *d = app->debug;
    i64 row = row_at(app, ev->x, ev->y);
    app->win->focus = FOCUS_DEBUG;
    if (row >= 0 && selectable(&d->rows.items[row])) d->selected = (u32)row;
    RowKind kind = row >= 0 ? d->rows.items[row].kind : ROW_NOTE;
    if (kind == ROW_VAR && !dap_var(d->dap, d->rows.items[row].index).scope) {
        static const MenuRowDef var_rows[] = {
            {"Set Value…", "debug-set-value"},
            {"Break When Value Changes", "debug-break-on-value-change"},
            {"View as Table", "debug-view-as-table"},
            {"-", NULL},
            {"Add Watch…", "debug-add-watch"},
            {"Debug Console", "debug-console"},
        };
        menus_open_rows(app, ev->x, ev->y, var_rows, ARRAY_LEN(var_rows));
        return;
    }
    static const MenuRowDef break_rows[] = {
        {"Edit Breakpoint…", "debug-edit-breakpoint"},
        {"Remove", "debug-panel-remove"},
        {"-", NULL},
    };
    static const MenuRowDef rows[] = {
        {"Remove", "debug-panel-remove"},
        {"-", NULL},
        {"Add Watch…", "debug-add-watch"},
        {"Add Function Breakpoint…", "debug-add-function-breakpoint"},
        {"Clear All Breakpoints", "debug-clear-breakpoints"},
        {"-", NULL},
        {"Show Disassembly", "debug-disassembly"},
        {"Debug Console", "debug-console"},
        {"Edit Debug Configurations", "debug-edit-configurations"},
    };
    MenuRowDef shown[ARRAY_LEN(break_rows) + ARRAY_LEN(rows)];
    u32 n = 0;
    if (kind == ROW_BREAK)
        for (u32 i = 0; i < ARRAY_LEN(break_rows); i++) shown[n++] = break_rows[i];
    bool removable = kind == ROW_WATCH || kind == ROW_FUNC || kind == ROW_DATA;
    for (u32 i = removable ? 0 : 2; i < ARRAY_LEN(rows); i++) shown[n++] = rows[i];
    menus_open_rows(app, ev->x, ev->y, shown, n);
}

Editor *debug_editor(App *app) {
    UNUSED(app);
    return NULL; // the panel has no text field: what is typed goes to the console's tab
}

static void move_selection(App *app, int delta) {
    struct Debug *d = app->debug;
    rows_build(app);
    for (i64 i = (i64)d->selected + delta; i >= 0 && i < (i64)d->rows.len; i += delta) {
        if (!selectable(&d->rows.items[i])) continue;
        d->selected = (u32)i;
        break;
    }
    if (d->selected < d->rows.len && !selectable(&d->rows.items[d->selected]))
        for (u32 i = 0; i < d->rows.len; i++)
            if (selectable(&d->rows.items[i])) {
                d->selected = i;
                break;
            }
    d->reveal = true;
}

// Right opens a row of the variables, Left closes it or goes to its parent.
static void fold_selection(App *app, bool open) {
    struct Debug *d = app->debug;
    rows_build(app);
    if (d->selected >= d->rows.len || d->rows.items[d->selected].kind != ROW_VAR) return;
    u32 index = d->rows.items[d->selected].index;
    DapVar v = dap_var(d->dap, index);
    if (v.parent && v.expanded != open) {
        dap_var_toggle(d->dap, index);
    } else if (!open && v.depth > 0) {
        for (u32 i = d->selected; i-- > 0;) {
            const Row *row = &d->rows.items[i];
            if (row->kind != ROW_VAR || dap_var(d->dap, row->index).depth >= v.depth) continue;
            d->selected = i;
            break;
        }
    }
    d->reveal = true;
}

bool debug_enabled(App *app, const char *action) {
    struct Debug *d = app->debug;
    if (!d) return false;
    DapState state = dap_state(d->dap);
    u32 row;
    if (!strcmp(action, "debug-start")) return state == DAP_OFF || state == DAP_STOPPED;
    if (!strcmp(action, "debug-continue") || !strncmp(action, "debug-step-", 11))
        return state == DAP_STOPPED;
    if (!strcmp(action, "debug-pause")) return state == DAP_RUNNING;
    if (!strcmp(action, "debug-stop")) return state != DAP_OFF;
    if (!strcmp(action, "debug-restart")) return state != DAP_OFF || d->chosen;
    if (!strcmp(action, "debug-run-to-cursor"))
        return state == DAP_STOPPED && cursor_place(app, &row) != NULL;
    if (!strcmp(action, "debug-toggle-breakpoint")) return cursor_place(app, &row) != NULL;
    if (!strcmp(action, "debug-clear-breakpoints"))
        return dap_break_file_count(d->dap) > 0 || dap_func_break_count(d->dap) > 0;
    if (!strcmp(action, "debug-edit-breakpoint") || !strcmp(action, "debug-add-logpoint"))
        return cursor_place(app, &row) != NULL ||
               (app->win->focus == FOCUS_DEBUG && d->selected < d->rows.len &&
                d->rows.items[d->selected].kind == ROW_BREAK);
    if (!strcmp(action, "debug-set-value"))
        return dap_can_set_variable(d->dap) && selected_var(app, &row);
    if (!strcmp(action, "debug-break-on-value-change"))
        return dap_can_data_break(d->dap) && selected_var(app, &row);
    if (!strcmp(action, "debug-edit-configurations") || !strcmp(action, "debugger-panel"))
        return !app->no_project;
    return true;
}

void act_debug(App *app, int what, int b) {
    UNUSED(b);
    struct Debug *d = app->debug;
    if (!d) return;
    DapSession *s = d->dap;
    DapState state = dap_state(s);
    u32 row = 0;
    OpenDoc *od;
    switch (what) {
    case DEBUG_PANEL:
        app_toggle_side(app, SIDE_DEBUG, FOCUS_DEBUG);
        break;
    case DEBUG_START:
        // One key for both: start, and go on from a stop.
        if (state == DAP_STOPPED)
            dap_continue(s);
        else if (state == DAP_OFF)
            start(app, false);
        else
            app_set_status(app, "the debugger is %s", dap_status(s));
        break;
    case DEBUG_CONTINUE:
        dap_continue(s);
        break;
    case DEBUG_PAUSE:
        dap_pause(s);
        break;
    case DEBUG_STOP:
        d->restart = false;
        dap_stop(s);
        break;
    case DEBUG_RESTART:
        if (state == DAP_OFF) {
            start(app, true);
        } else {
            d->restart = true;
            dap_stop(s);
        }
        break;
    case DEBUG_STEP_OVER:
        dap_step_over(s);
        break;
    case DEBUG_STEP_IN:
        dap_step_in(s);
        break;
    case DEBUG_STEP_OUT:
        dap_step_out(s);
        break;
    case DEBUG_TOGGLE_BREAKPOINT:
        if ((od = cursor_place(app, &row)) != NULL)
            toggle_at(app, od, row);
        else
            app_set_status(app, "breakpoints go in files");
        break;
    case DEBUG_CLEAR_BREAKPOINTS:
        dap_breaks_clear(s);
        for (u32 i = dap_func_break_count(s); i-- > 0;) dap_func_break_remove(s, i);
        for (u32 i = dap_data_break_count(s); i-- > 0;) dap_data_break_remove(s, i);
        break;
    case DEBUG_RUN_TO_CURSOR:
        if (state != DAP_STOPPED)
            app_set_status(app, "the program is not stopped");
        else if ((od = cursor_place(app, &row)) != NULL)
            dap_run_to(s, od->path, row);
        break;
    case DEBUG_ADD_WATCH:
        picker_open(app, PICK_INPUT, "Watch expression", watch_answer);
        break;
    case DEBUG_VIEW_AS_TABLE: {
        ArenaMark scratch = scratch_begin(NULL);
        Str expr = selected_expression(app, scratch.arena);
        if (expr.len)
            data_view_open(app, true, NULL, expr);
        else
            app_set_status(app, "Select a variable in the debugger's panel first");
        scratch_end(scratch);
        break;
    }
    case DEBUG_CONSOLE:
        console_need(app, true);
        break;
    case DEBUG_EDIT_CONFIGURATIONS:
        edit_configs(app);
        break;
    case DEBUG_PANEL_UP:
        move_selection(app, -1);
        break;
    case DEBUG_PANEL_DOWN:
        move_selection(app, 1);
        break;
    case DEBUG_PANEL_EXPAND:
        fold_selection(app, true);
        break;
    case DEBUG_PANEL_COLLAPSE:
        fold_selection(app, false);
        break;
    case DEBUG_PANEL_ACTIVATE:
        rows_build(app);
        row_activate(app, d->selected);
        break;
    case DEBUG_PANEL_REMOVE:
        rows_build(app);
        row_remove(app, d->selected);
        break;
    case DEBUG_EVALUATE:
        console_evaluate(app);
        break;
    case DEBUG_HISTORY_PREVIOUS:
        history_step(app, -1);
        break;
    case DEBUG_HISTORY_NEXT:
        history_step(app, 1);
        break;
    case DEBUG_EDIT_BREAKPOINT:
        edit_chosen(app, false);
        break;
    case DEBUG_ADD_LOGPOINT:
        edit_chosen(app, true);
        break;
    case DEBUG_ADD_FUNCTION_BREAKPOINT:
        picker_open(app, PICK_INPUT, "Function to break on", function_answer);
        break;
    case DEBUG_BREAK_ON_VALUE_CHANGE:
        if (selected_var(app, &row))
            dap_data_break_add(s, row, on_watched, app);
        else
            app_set_status(app, "Select a variable in the debugger's panel first");
        break;
    case DEBUG_SET_VALUE:
        if (!selected_var(app, &row)) {
            app_set_status(app, "Select a variable in the debugger's panel first");
        } else if (!dap_can_set_variable(s)) {
            app_set_status(app, "the debug adapter cannot change variables");
        } else {
            DapVar v = dap_var(s, row);
            char title[160];
            snprintf(title, sizeof title, "New value of %s", v.name);
            picker_open(app, PICK_INPUT, title, value_answer);
            editor_insert(app->win->picker.query, str_from_cstr(v.value));
        }
        break;
    case DEBUG_DISASSEMBLY:
        d->disasm = !d->disasm;
        if (!d->disasm)
            app_set_status(app, "instructions only for frames without a file");
        else if (!dap_disassemble(s))
            app_set_status(app, state == DAP_STOPPED ? "the debug adapter shows no instructions"
                                                     : "instructions are shown at the next stop");
        break;
    case DEBUG_INSTRUCTION_STEPS:
        d->instruction_steps = !d->instruction_steps;
        dap_step_by_instruction(s, d->instruction_steps);
        app_set_status(app, d->instruction_steps ? "steps go one instruction at a time"
                                                 : "steps go one line at a time");
        break;
    default:
        break;
    }
    app->dirty = true;
}

// --- for scripted tests ------------------------------------------------------------

Str debug_state_text(App *app, Arena *arena) {
    struct Debug *d = app->debug;
    if (!d) return S("");
    DapSession *s = d->dap;
    Str out = str_fmt(arena, "state: %s\n", dap_status(s));
    for (u32 i = 0; i < dap_thread_count(s); i++) {
        DapThread t = dap_thread(s, i);
        out = str_fmt(arena, "%.*sthread:%s%lld %s\n", STR_ARG(out),
                      t.id == dap_current_thread(s) ? " * " : "   ", (long long)t.id, t.name);
    }
    for (u32 i = 0; i < dap_frame_count(s); i++) {
        DapFrame f = dap_frame(s, i);
        out = str_fmt(arena, "%.*sframe:%s%s %.*s:%u\n", STR_ARG(out),
                      i == dap_current_frame(s) ? " * " : "   ", f.name,
                      STR_ARG(shown_path(app, f.path)), f.row + 1);
    }
    for (u32 i = 0; i < dap_var_count(s); i++) {
        DapVar v = dap_var(s, i);
        out = str_fmt(arena, "%.*svar: %*s%s%s%s\n", STR_ARG(out), (int)v.depth * 2, "", v.name,
                      v.scope ? "" : " = ", v.value);
    }
    for (u32 i = 0; i < dap_watch_count(s); i++) {
        DapWatch w = dap_watch(s, i);
        out = str_fmt(arena, "%.*swatch: %s = %s%s\n", STR_ARG(out), w.expr,
                      w.failed ? "error: " : "", w.value);
    }
    for (u32 i = 0; i < dap_break_file_count(s); i++) {
        u32 *rows;
        const char *path = dap_break_file(s, i);
        u32 n = dap_break_rows(s, path, arena, &rows);
        for (u32 k = 0; k < n; k++) {
            int verified = dap_break_verified(s, path, rows[k]);
            DapBreakSettings b = {0};
            dap_break_settings(s, path, rows[k], &b);
            out = str_fmt(arena, "%.*sbreak: %.*s:%u%s%s%.*s%s%.*s%s%.*s\n", STR_ARG(out),
                          STR_ARG(shown_path(app, path)), rows[k] + 1,
                          verified == 1   ? " placed"
                          : verified == 0 ? " not placed"
                                          : "",
                          b.condition.len ? " if " : "", STR_ARG(b.condition),
                          b.hit.len ? " hit " : "", STR_ARG(b.hit), b.log.len ? " log " : "",
                          STR_ARG(b.log));
        }
    }
    for (u32 i = 0; i < dap_func_break_count(s); i++) {
        DapFuncBreak fb = dap_func_break(s, i);
        out = str_fmt(arena, "%.*sfunction: %s%s\n", STR_ARG(out), fb.name,
                      fb.verified == 1   ? " placed"
                      : fb.verified == 0 ? " not placed"
                                         : "");
    }
    for (u32 i = 0; i < dap_data_break_count(s); i++) {
        DapDataBreak db = dap_data_break(s, i);
        out = str_fmt(arena, "%.*sdata: %s%s\n", STR_ARG(out), db.description,
                      db.verified == 1   ? " placed"
                      : db.verified == 0 ? " not placed"
                                         : "");
    }
    if (dap_session_count(s) > 1)
        for (u32 i = 0; i < dap_session_count(s); i++)
            out = str_fmt(arena, "%.*ssession:%s%s\n", STR_ARG(out),
                          i == dap_session_focus(s) ? " * " : "   ", dap_session_name(s, i));
    for (u32 i = 0; i < dap_instruction_count(s); i++) {
        DapInstruction in = dap_instruction(s, i);
        if (!in.current) continue;
        out = str_fmt(arena, "%.*sinstruction: %s %s (%u shown)\n", STR_ARG(out), in.address,
                      in.text, dap_instruction_count(s));
    }
    if (d->stop_path)
        out = str_fmt(arena, "%.*smark: %.*s:%u\n", STR_ARG(out),
                      STR_ARG(shown_path(app, d->stop_path)), d->stop_row + 1);
    OpenDoc *console = console_find(app);
    if (console)
        out = str_fmt(arena, "%.*sconsole:\n%.*s", STR_ARG(out),
                      STR_ARG(rope_to_str(buf_text(console->doc->buf), arena)));
    return out;
}
