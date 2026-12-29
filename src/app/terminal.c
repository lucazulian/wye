// Terminals, in a dock below the editors, and the tasks that run in them.
#include "app/app.h"

#include "base/utf8.h"
#include "device/flash.h"
#include "platform/os.h"
#include "platform/pty.h"
#include "platform/serial.h"
#include "term/keys.h"
#include "term/term.h"
#include "workspace/tasks.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define FEED_PER_FRAME KB(256)        // a flood of output must not freeze the window
#define MONITOR_RETRY_NS 250000000ull // how often a serial monitor looks for its port again

// A place in the output that stays put while more arrives: lines are counted
// from the oldest one kept.
typedef struct TermPlace {
    i64 line;
    u32 col;
} TermPlace;

typedef struct TermTexture {
    u64 serial;
    u32 texture;
    bool drawn;
} TermTexture;

struct TermView {
    f32 scroll_rest; // the part of a line the wheel has turned and not yet scrolled
    Term *term;
    Pty *pty;
    ByteBuf pending;
    usize fed;
    char *label; // the task it runs; NULL for a shell
    char title[64];
    char name[64]; // given by the person: wins over every other title
    char cwd[1024];
    bool ended;
    i32 scroll; // lines up from the end
    u32 last_scrollback;
    u64 generation;
    bool selecting, has_selection;
    TermPlace from, to;
    u32 held; // mouse button reported to the program, + 1
    u32 cols, rows;
    // Find: the query and options the find bar last gave, its matches as places, and the one
    // chosen (-1 for none). Matches are found again when the output changes.
    char find[256];
    u32 find_flags;
    TermPlace (*hits)[2]; // first and last cell of each match
    u32 hit_count;
    i32 hit;
    u64 hits_generation;
    u32 watch; // a test run waiting for the end of this one (tests.c), or 0
    u32 mark;  // what terminal_ended finds it by, or 0
    // The coverage report the task's command writes, read when it has ended; NULL for none.
    char *coverage;
    // What follows the task's command once it has ended with 0: a flash, a monitor (device.c).
    DeviceJob *after;
    // A serial monitor: no program, but a board's port, opened again whenever it is back.
    bool monitor;
    Serial *serial;
    char port[256];      // which port, as device_pick_port takes it; "" for the only one on USB
    char port_name[128]; // the one that is open, or was last
    u32 baud;
    u64 retry_ns;   // when to look for the port again
    bool on_hold;   // a flash has the port: it is not opened until that has ended
    u8 enter;       // SerialEnter: what Enter sends
    bool mid_line;  // the last byte shown was not the end of a line
    bool after_cr;  // the last byte the board sent was a carriage return
    char said[200]; // what was last said about the port, not to say it twice
    // The textures of the pictures the program showed, by their serial; those not drawn in a
    // frame are let go at its end.
    Array(TermTexture) textures;
};

// --- life -------------------------------------------------------------------------------

static void on_write(void *user, const u8 *data, usize len) {
    TermView *v = user;
    if (v->pty) pty_write(v->pty, data, len);
}

static void on_title(void *user, Str title) {
    TermView *v = user;
    if (v->monitor) return; // the tab is named after the port, whatever the board prints
    if (title.len) snprintf(v->title, sizeof v->title, "%.*s", (int)MIN(title.len, 40), title.ptr);
    while (*v->title && !utf8_valid(str_from_cstr(v->title))) v->title[strlen(v->title) - 1] = 0;
}

static void wake(void *user) {
    platform_wake();
}

void terminal_free(Tab *t) {
    TermView *v = t->term;
    if (!v) return;
    if (v->watch) tests_finished(t->od->app, true, v->watch, -1, S("")); // closed before it ended
    pty_free(v->pty);
    serial_close(v->serial);
    free(v->after);
    free(v->coverage);
    term_free(v->term);
    for (usize i = 0; i < v->textures.len; i++)
        gfx_texture_free(t->od->app->win->renderer, v->textures.items[i].texture);
    array_free(&v->textures);
    free(v->hits);
    array_free(&v->pending);
    free(v->label);
    free(v);
    t->term = NULL;
}

static void set_title(Tab *t, const char *title) {
    if (!strcmp(t->od->title, title)) return;
    free(t->od->title);
    t->od->title = strdup(title);
}

static const char *shell_path(void) {
    const char *shell = getenv("SHELL");
    return shell && *shell == '/' ? shell : "/bin/sh";
}

// A tab in the dock with a screen, and nothing writing to it yet.
static Tab *new_view(App *app, const char *title, const char *label, const char *cwd) {
    OpenDoc *od = app_add_virtual(app, doc_new(1), title);
    Tab *t = app_dock_tab(app, od);
    t->kind = TAB_TERMINAL;
    TermView *v = calloc(1, sizeof *v);
    ASSERT(v);
    t->term = v;
    v->cols = 80;
    v->rows = 24;
    v->label = label ? strdup(label) : NULL;
    snprintf(v->cwd, sizeof v->cwd, "%s", cwd ? cwd : "");
    v->term = term_new(v->cols, v->rows, app->settings.terminal_scrollback,
                       (TermCallbacks){.user = v, .write = on_write, .title = on_title});
    return t;
}

static Tab *start(App *app, const char *label, char *const argv[], const char *cwd,
                  char *const env[]) {
    const char *name = strrchr(argv[0], '/');
    Tab *t = new_view(app, label ? label : name ? name + 1 : argv[0], label, cwd);
    TermView *v = t->term;
    v->pty = pty_start(argv, cwd, env, v->cols, v->rows, wake, app);
    if (v->pty) os_child_named(pty_pid(v->pty), label ? label : "Terminal");
    if (!v->pty) {
        char text[256];
        int n = snprintf(text, sizeof text, "cannot start %s: %s\r\n", argv[0], strerror(errno));
        term_feed(v->term, (u8 *)text, (usize)n);
        v->ended = true;
    }
    app->win->focus = FOCUS_EDITOR;
    return t;
}

// The shells whose command lines the project's Python environment can be written into.
static bool posix_shell(const char *shell) {
    static const char *const k_names[] = {"sh", "bash", "zsh", "dash", "ksh"};
    const char *name = strrchr(shell, '/');
    name = name ? name + 1 : shell;
    for (usize i = 0; i < ARRAY_LEN(k_names); i++)
        if (!strcmp(name, k_names[i])) return true;
    return false;
}

// `env` (may be NULL) followed by `vars`, both ending with NULL, in arena.
static char **env_with(Arena *arena, char *const env[], char *const vars[]) {
    u32 n = 0, m = 0;
    while (env && env[n]) n++;
    while (vars[m]) m++;
    char **all = arena_alloc_n(arena, char *, n + m + 1);
    for (u32 i = 0; i < n; i++) all[i] = env[i];
    for (u32 i = 0; i < m; i++) all[n + i] = vars[i];
    all[n + m] = NULL;
    return all;
}

static Tab *new_shell(App *app, const char *cwd) {
    // In a remote project the shell is the far side's, in its folder.
    ArenaMark scratch = scratch_begin(NULL);
    char **remote;
    if (collab_remote_shell(app, scratch.arena, S(""), &remote)) {
        Tab *t = start(app, collab_remote_label(app), remote, NULL, NULL);
        scratch_end(scratch);
        return t;
    }
    const char *shell = shell_path();
    bool posix = posix_shell(shell);
    Str prefix;
    char *vars[3];
    Tab *t;
    if (python_activation(app, scratch.arena, posix, &prefix, vars) && posix) {
        // A login shell builds its PATH again from the system's files, which would put the
        // environment's folder behind the system's Python: the login shell sets the
        // environment up and then becomes the interactive one.
        Str line = str_fmt(scratch.arena, "%.*sexec %.*s -i", STR_ARG(prefix),
                           STR_ARG(tasks_quote(scratch.arena, str_from_cstr(shell))));
        char *argv[] = {(char *)shell, "-lc", str_cstr(scratch.arena, line), NULL};
        t = start(app, NULL, argv, cwd, NULL);
    } else {
        char *argv[] = {(char *)shell, "-l", NULL};
        t = start(app, NULL, argv, cwd, vars[0] ? vars : NULL);
    }
    scratch_end(scratch);
    return t;
}

// --- serial monitors --------------------------------------------------------------------

// What the board sent, with a line feed alone made the end of a line: firmware often prints
// "\n" and nothing else, which a terminal would show as a staircase.
static void monitor_feed(TermView *v, const u8 *data, usize len) {
    for (usize i = 0; i < len; i++) {
        if (data[i] == '\n' && !v->after_cr) array_push(&v->pending, (u8)'\r');
        array_push(&v->pending, data[i]);
        v->after_cr = data[i] == '\r';
        v->mid_line = data[i] != '\n';
    }
}

// A line of the monitor's own, dimmed, apart from what the board prints.
static void monitor_say(TermView *v, const char *fmt, ...) WYE_PRINTF(2, 3);
static void monitor_say(TermView *v, const char *fmt, ...) {
    char text[sizeof v->said];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    while (*text && !utf8_valid(str_from_cstr(text))) text[strlen(text) - 1] = 0;
    if (!strcmp(text, v->said)) return;
    snprintf(v->said, sizeof v->said, "%s", text);
    char line[sizeof text + 32];
    int n =
        snprintf(line, sizeof line, "%s\x1b[2m[%s]\x1b[0m\r\n", v->mid_line ? "\r\n" : "", text);
    array_append(&v->pending, (const u8 *)line, (usize)n);
    v->mid_line = v->after_cr = false;
}

static void monitor_release(TermView *v) {
    serial_close(v->serial);
    v->serial = NULL;
}

// Opens the port when it is there. Until it is, the monitor says once what it waits for.
static void monitor_connect(App *app, TermView *v) {
    SerialPort *ports = malloc(SERIAL_MAX_PORTS * sizeof *ports);
    ASSERT(ports);
    u32 count = serial_list(device_ports_dir(), ports, SERIAL_MAX_PORTS);
    int at = device_pick_port(ports, count, v->port);
    if (at >= 0) {
        v->serial = serial_open(ports[at].path, v->baud, wake, app);
        if (v->serial) {
            snprintf(v->port_name, sizeof v->port_name, "%s", ports[at].name);
            monitor_say(v, "%s at %u baud", v->port_name, v->baud);
            snprintf(v->title, sizeof v->title, "Serial %.50s", v->port_name);
        } else {
            monitor_say(v, "cannot open %s: %s", ports[at].name, strerror(errno));
        }
    } else if (at == -2) {
        monitor_say(v, "several serial ports%s%s: choose one with Run > Serial Monitor",
                    v->port[0] ? " match " : "", v->port);
    } else if (v->port[0]) {
        monitor_say(v, "waiting for a serial port named %s", v->port);
    } else {
        monitor_say(v, "waiting for a board on a USB serial port");
    }
    free(ports);
}

static void monitor_tick(App *app, TermView *v) {
    if (v->serial) {
        ByteBuf raw = {0};
        bool open = serial_read(v->serial, &raw);
        monitor_feed(v, raw.items, raw.len);
        array_free(&raw);
        if (open) return;
        // Unplugged, or restarting: the same monitor shows it again when it is back.
        monitor_release(v);
        monitor_say(v, "%s is gone: waiting for it", v->port_name);
        snprintf(v->title, sizeof v->title, "Serial (waiting)");
        v->retry_ns = app->now_ns + MONITOR_RETRY_NS;
    } else if (!v->on_hold && app->now_ns >= v->retry_ns) {
        monitor_connect(app, v);
        v->retry_ns = app->now_ns + MONITOR_RETRY_NS;
    }
}

Tab *terminal_monitor(App *app, const char *port, u32 baud) {
    Pane *d = app->win->dock;
    if (!baud) baud = app->settings.serial_baud;
    for (usize i = 0; i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (!v || !v->monitor || strcmp(v->port, port) != 0) continue;
        // The one there is, at the speed now asked for.
        if (v->baud != baud) {
            v->baud = baud;
            monitor_release(v);
            v->retry_ns = 0;
        }
        app->win->dock_visible = true;
        app_activate(app, d, (u32)i);
        app->win->focus = FOCUS_EDITOR;
        app->dirty = true;
        return d->tabs.items[i];
    }
    Tab *t = new_view(app, "Serial (waiting)", NULL, NULL);
    TermView *v = t->term;
    v->monitor = true;
    v->enter = app->settings.serial_enter;
    v->baud = baud;
    snprintf(v->port, sizeof v->port, "%s", port);
    snprintf(v->title, sizeof v->title, "Serial (waiting)");
    app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
    return t;
}

void terminal_monitors_hold(App *app, bool hold) {
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (!v || !v->monitor || v->on_hold == hold) continue;
        v->on_hold = hold;
        v->retry_ns = 0;
        if (hold && v->serial) {
            monitor_release(v);
            monitor_say(v, "%s is left to the flash", v->port_name);
            snprintf(v->title, sizeof v->title, "Serial (waiting)");
        }
    }
    app->dirty = true;
}

bool terminal_monitor_waiting(App *app) {
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (v && v->monitor && !v->serial && !v->on_hold) return true;
    }
    return false;
}

Str terminal_monitor_state(App *app, Arena *arena) {
    Str out = S("");
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (!v || !v->monitor) continue;
        out = str_fmt(arena, "%.*smonitor: %s %s %u\n", STR_ARG(out),
                      v->serial    ? "open"
                      : v->on_hold ? "held"
                                   : "waiting",
                      v->serial    ? v->port_name
                      : v->port[0] ? v->port
                                   : "-",
                      v->baud);
    }
    return out;
}

void terminal_note(App *app, const char *label, const char *text) {
    Pane *d = app->win->dock;
    TermView *v = NULL;
    for (usize i = 0; d && i < d->tabs.len && !v; i++) {
        TermView *at = d->tabs.items[i]->term;
        if (at && !at->monitor && at->label && !strcmp(at->label, label)) v = at;
    }
    bool fresh = !v;
    if (fresh) {
        // No task ran under this name: a tab that holds only these lines.
        v = new_view(app, label, label, NULL)->term;
        v->ended = true;
        app->win->focus = FOCUS_EDITOR;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str line = str_fmt(scratch.arena, "%s\x1b[2m[%s]\x1b[0m", fresh ? "" : "\r\n", text);
    term_feed(v->term, (const u8 *)line.ptr, line.len);
    scratch_end(scratch);
    app->dirty = true;
}

usize terminal_memory(App *app) {
    usize n = 0;
    for (usize i = 0; app->win->dock && i < app->win->dock->tabs.len; i++) {
        TermView *v = app->win->dock->tabs.items[i]->term;
        if (v && v->term) n += sizeof *v + term_memory(v->term);
    }
    return n;
}

Tab *terminal_run(App *app, const char *label, Str command, const char *cwd, char *const env[]) {
    // Running a task again takes the place of its last run.
    Pane *d = app->win->dock;
    for (usize i = 0; i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (!v || !v->label || strcmp(v->label, label) != 0 || !v->ended) continue;
        app_close_tab(app, d, (u32)i, true);
        break;
    }
    ArenaMark scratch = scratch_begin(NULL);
    // In the project's Python environment: written before the command for a POSIX shell (the
    // far side's is taken for one), in the environment for another.
    char **probe;
    bool is_remote = collab_remote_shell(app, scratch.arena, S(""), &probe);
    bool posix = is_remote || posix_shell(shell_path());
    Str prefix;
    char *vars[3];
    python_activation(app, scratch.arena, posix, &prefix, vars);
    Str line = str_concat(scratch.arena, prefix, command);
    if (vars[0]) env = env_with(scratch.arena, env, vars);
    char *argv[] = {(char *)shell_path(), "-lc", str_cstr(scratch.arena, line), NULL};
    char **remote;
    Tab *t = collab_remote_shell(app, scratch.arena, line, &remote)
                 ? start(app, label, remote, NULL, env)
                 : start(app, label, argv, cwd, env);
    Str echo = str_fmt(scratch.arena, "\x1b[2m$ %.*s\x1b[0m\r\n", STR_ARG(command));
    term_feed(t->term->term, (const u8 *)echo.ptr, echo.len);
    scratch_end(scratch);
    return t;
}

Tab *terminal_labelled(App *app, const char *label) {
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (v && v->label && !v->ended && !strcmp(v->label, label)) return d->tabs.items[i];
    }
    return NULL;
}

bool terminal_task_running(App *app) {
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (v && v->label && !v->ended) return true;
    }
    return false;
}

bool terminal_bracketed(const Tab *t, u32 *asks) {
    *asks = term_paste_asks(t->term->term);
    return term_bracketed_paste(t->term->term);
}

void terminal_mark(Tab *t, u32 mark) {
    if (t && t->term) t->term->mark = mark;
}

bool terminal_ended(App *app, u32 mark, int *code) {
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        TermView *v = d->tabs.items[i]->term;
        if (!v || v->mark != mark) continue;
        if (!v->ended) return false;
        *code = pty_exit_code(v->pty);
        return true;
    }
    *code = -1; // closed before it ended
    return true;
}

void terminal_watch(Tab *t, u32 serial) {
    if (t && t->term) t->term->watch = serial;
}

// --- find -------------------------------------------------------------------------------

static Str selected_text(const TermView *v, Arena *arena);

#define FIND_MAX 10000

static bool place_before(TermPlace a, TermPlace b) {
    return a.line < b.line || (a.line == b.line && a.col < b.col);
}

// Moves the view so the chosen match is on screen, in the middle when it was not.
static void show_hit(TermView *v) {
    if (v->hit < 0 || (u32)v->hit >= v->hit_count) return;
    i64 sb = term_scrollback_count(v->term), line = v->hits[v->hit][0].line;
    i64 top = sb - v->scroll;
    if (line >= top && line < top + v->rows) return;
    v->scroll = (i32)CLAMP(sb - (line - (i64)v->rows / 2), 0, sb);
}

// Finds v->find again. The match chosen stays the one at the same place, or the next one after
// it; with `jump`, the newest match is chosen and shown.
static bool find_again(TermView *v, bool jump, const char **error) {
    TermPlace kept =
        v->hit >= 0 && (u32)v->hit < v->hit_count ? v->hits[v->hit][0] : (TermPlace){-1, 0};
    v->hits_generation = term_generation(v->term);
    v->hit_count = 0;
    v->hit = -1;
    if (!v->find[0]) return true;
    TermMatches found = {0};
    bool ok = term_search(v->term, str_from_cstr(v->find), v->find_flags, FIND_MAX, &found, error);
    i64 sb = term_scrollback_count(v->term);
    v->hits = realloc(v->hits, MAX(found.len, 1) * sizeof *v->hits);
    ASSERT(v->hits);
    for (usize i = 0; i < found.len; i++) {
        TermMatch m = found.items[i];
        v->hits[i][0] = (TermPlace){sb + m.row, m.col};
        v->hits[i][1] = (TermPlace){sb + m.end_row, m.end_col};
    }
    v->hit_count = (u32)found.len;
    array_free(&found);
    if (!v->hit_count) return ok;
    if (jump || kept.line < 0) {
        v->hit = (i32)v->hit_count - 1;
    } else {
        v->hit = 0;
        while ((u32)v->hit + 1 < v->hit_count && place_before(v->hits[v->hit][0], kept)) v->hit++;
    }
    if (jump) show_hit(v);
    return ok;
}

void terminal_find(Tab *t, Str query, u32 flags, bool jump, const char **error) {
    TermView *v = t->term;
    if (error) *error = NULL;
    if (!v) return;
    snprintf(v->find, sizeof v->find, "%.*s", (int)MIN(query.len, sizeof v->find - 1), query.ptr);
    v->find_flags = flags;
    find_again(v, jump, error);
}

bool terminal_find_step(Tab *t, bool backward) {
    TermView *v = t->term;
    if (!v || !v->hit_count) return false;
    if (v->hit < 0)
        v->hit = backward ? (i32)v->hit_count - 1 : 0;
    else
        v->hit = (i32)((v->hit + (backward ? (i32)v->hit_count - 1 : 1)) % (i32)v->hit_count);
    show_hit(v);
    return true;
}

u32 terminal_find_count(const Tab *t) {
    return t->term ? t->term->hit_count : 0;
}

i32 terminal_find_current(const Tab *t) {
    return t->term ? t->term->hit : -1;
}

Str terminal_selected_text(const Tab *t, Arena *arena) {
    return t->term ? selected_text(t->term, arena) : S("");
}

void terminal_tick(App *app) {
    Pane *d = app->win->dock;
    for (usize i = 0; d && i < d->tabs.len; i++) {
        Tab *t = d->tabs.items[i];
        TermView *v = t->term;
        if (!v || v->ended) continue;
        if (v->monitor) monitor_tick(app, v);
        // A monitor is never over: its port goes and comes back.
        bool open = v->monitor || v->pending.len > v->fed || pty_read(v->pty, &v->pending);
        usize n = MIN(v->pending.len - v->fed, FEED_PER_FRAME);
        if (n) term_feed(v->term, v->pending.items + v->fed, n);
        v->fed += n;
        if (v->fed == v->pending.len) {
            array_clear(&v->pending);
            v->fed = 0;
        } else {
            app->dirty = true; // more in the next frame
        }
        // Someone reading further up is not moved by new lines.
        u32 sb = term_scrollback_count(v->term);
        if (v->scroll > 0 && sb > v->last_scrollback) v->scroll += (i32)(sb - v->last_scrollback);
        v->last_scrollback = sb;
        v->scroll = CLAMP(v->scroll, 0, (i32)sb);
        if (term_generation(v->term) != v->generation) {
            v->generation = term_generation(v->term);
            app->dirty = true;
        }
        // Not while a flood of output is still being fed: once it has all arrived.
        if (v->find[0] && v->hits_generation != term_generation(v->term) && !v->pending.len)
            find_again(v, false, NULL);
        if (v->name[0])
            set_title(t, v->name);
        else if (!v->label && v->title[0])
            set_title(t, v->title);
        if (open) continue;
        v->ended = true;
        app->dirty = true;
        int code = pty_exit_code(v->pty);
        if (v->label) python_task_ended(app, v->label, code);
        // What the task does next is for a command that worked.
        DeviceJob *after = code == 0 ? v->after : NULL;
        if (v->after && !after) free(v->after);
        v->after = NULL;
        if (!v->label && code == 0) { // "exit" closes the tab, as everywhere
            app_close_tab(app, d, (u32)i, true);
            return;
        }
        char text[96];
        int len = snprintf(text, sizeof text, "\r\n\x1b[%dm[%s %d]\x1b[0m", code ? 31 : 32,
                           "finished with code", code);
        term_feed(v->term, (u8 *)text, (usize)len);
        snprintf(text, sizeof text, "%s %s", code ? "x" : "ok", v->label ? v->label : t->od->title);
        set_title(t, text);
        if (v->label)
            app_set_status_as(app, ANNOUNCE_TASKS, "%s: %s (%d)", v->label,
                              code ? "failed" : "done", code);
        // The report is there even when tests failed: the code says nothing of it.
        if (v->coverage) {
            if (os_file_info(v->coverage).exists)
                coverage_load_file(app, v->coverage, true);
            else
                app_set_status(app, "%s wrote no coverage report at %s",
                               v->label ? v->label : "the task", v->coverage);
            free(v->coverage);
            v->coverage = NULL;
        }
        if (v->watch) {
            u32 serial = v->watch;
            v->watch = 0;
            ArenaMark scratch = scratch_begin(NULL);
            tests_finished(app, false, serial, code, terminal_screen_text(t, scratch.arena));
            scratch_end(scratch);
        }
        if (after) {
            // It may open a tab: nothing of this loop is used after it.
            device_run(app, after);
            free(after);
            return;
        }
    }
}

// --- geometry ---------------------------------------------------------------------------

static void cell_size(App *app, f32 *w, f32 *h) {
    FontMetrics m = fontset_metrics(app->win->term_fonts);
    *w = m.space_width;
    *h = m.line_height;
}

void terminal_layout(App *app, Tab *t, RectF area) {
    TermView *v = t->term;
    f32 cw, ch;
    cell_size(app, &cw, &ch);
    t->view.area = area;
    u32 cols = (u32)CLAMP((area.w - px(app, 20)) / cw, 2, 1000);
    u32 rows = (u32)CLAMP((area.h - px(app, 8)) / ch, 1, 500);
    term_set_cell_size(v->term, (u32)roundf(cw), (u32)roundf(ch));
    if (cols == v->cols && rows == v->rows) return;
    // A new width lays the lines out again: places in the old layout mean nothing now.
    if (cols != v->cols) v->has_selection = v->selecting = false, v->scroll = 0;
    v->cols = cols;
    v->rows = rows;
    term_resize(v->term, cols, rows);
    v->last_scrollback = term_scrollback_count(v->term);
    if (v->pty && !v->ended) pty_resize(v->pty, cols, rows);
}

static f32 left_of(const App *app, const Tab *t) {
    return roundf(t->view.area.x + px(app, 10));
}
static f32 top_of(const App *app, const Tab *t) {
    return roundf(t->view.area.y + px(app, 4));
}

// The cell under a point, and its line counted from the oldest.
static TermPlace place_at(App *app, const Tab *t, f32 x, f32 y, u32 *row) {
    const TermView *v = t->term;
    f32 cw, ch;
    cell_size(app, &cw, &ch);
    i32 r = (i32)CLAMP(floorf((y - top_of(app, t)) / ch), 0, (f32)v->rows - 1);
    u32 c = (u32)CLAMP(floorf((x - left_of(app, t)) / cw), 0, (f32)v->cols - 1);
    if (row) *row = (u32)r;
    return (TermPlace){(i64)term_scrollback_count(v->term) - v->scroll + r, c};
}

static bool selection(const TermView *v, TermPlace *a, TermPlace *b) {
    if (!v->has_selection) return false;
    bool swap =
        v->to.line < v->from.line || (v->to.line == v->from.line && v->to.col < v->from.col);
    *a = swap ? v->to : v->from;
    *b = swap ? v->from : v->to;
    return true;
}

static Str selected_text(const TermView *v, Arena *arena) {
    TermPlace a, b;
    if (!selection(v, &a, &b)) return S("");
    i32 sb = (i32)term_scrollback_count(v->term);
    ByteBuf out = {0};
    term_copy_text(v->term, (i32)a.line - sb, a.col, (i32)b.line - sb, b.col, &out);
    Str s = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

Str terminal_screen_text(const Tab *t, Arena *arena) {
    if (!t || !t->term) return S("");
    const Term *term = t->term->term;
    i32 sb = (i32)term_scrollback_count(term);
    i32 rows = (i32)term_rows(term);
    u32 cols = term_cols(term);
    ByteBuf out = {0};
    term_copy_text(term, -sb, 0, rows - 1, cols ? cols - 1 : 0, &out);
    Str s = str_dup(arena, (Str){(char *)out.items, out.len});
    array_free(&out);
    return s;
}

Str terminal_pictures_text(const Tab *t, Arena *arena) {
    if (!t || !t->term) return S("");
    const Term *term = t->term->term;
    Str out = S("");
    u16 seen[64];
    u32 n = 0;
    for (u32 row = 0; row < term_rows(term); row++) {
        const TermCell *cells = term_row(term, (i32)row);
        for (u32 c = 0; c < term_cols(term); c++) {
            TermImage im;
            u16 id = cells[c].image;
            bool known = false;
            for (u32 k = 0; k < n; k++) known |= seen[k] == id;
            if (!id || known || n == ARRAY_LEN(seen) || !term_image(term, id, &im)) continue;
            seen[n++] = id;
            out = str_fmt(arena, "%.*s%gx%g cells, %ux%u px, at %d:%d\n", STR_ARG(out),
                          (f64)im.cols, (f64)im.rows, im.width, im.height,
                          (i32)row - cells[c].image_row + 1, (i32)c - cells[c].image_col + 1);
        }
    }
    return str_fmt(arena, "%.*stextures %zu", STR_ARG(out), t->term->textures.len);
}

// --- drawing ------------------------------------------------------------------------------

// The sixteen colors of the theme, black to bright white, one after the other in Theme.
_Static_assert(THEME_terminal_ansi_bright_white - THEME_terminal_ansi_black == 15,
               "the terminal's colors are in order");
static Color ansi(u32 i) {
    return (&g_theme.terminal_ansi_black)[i & 15];
}

static Color term_color(TermColor c, Color normal) {
    if (c.kind == 0) return normal;
    if (c.kind == 2) return (Color){c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1};
    if (c.r < 16) return ansi(c.r);
    if (c.r >= 232) {
        f32 v = (f32)(8 + (c.r - 232) * 10) / 255;
        return (Color){v, v, v, 1};
    }
    u32 i = c.r - 16u, part[3] = {i / 36, i / 6 % 6, i % 6};
    f32 v[3];
    for (int k = 0; k < 3; k++) v[k] = part[k] ? (f32)(55 + part[k] * 40) / 255 : 0;
    return (Color){v[0], v[1], v[2], 1};
}

// Lines and blocks are drawn, not taken from the font: they must meet from
// one cell to the next. Arms: up, right, down, left; 1 light, 2 heavy.
static bool draw_shape(Renderer *r, u32 cp, f32 x, f32 y, f32 w, f32 h, Color c) {
    static const struct {
        u16 cp;
        u8 arm[4];
    } lines[] = {{0x2500, {0, 1, 0, 1}}, {0x2501, {0, 2, 0, 2}}, {0x2502, {1, 0, 1, 0}},
                 {0x2503, {2, 0, 2, 0}}, {0x250C, {0, 1, 1, 0}}, {0x250F, {0, 2, 2, 0}},
                 {0x2510, {0, 0, 1, 1}}, {0x2513, {0, 0, 2, 2}}, {0x2514, {1, 1, 0, 0}},
                 {0x2517, {2, 2, 0, 0}}, {0x2518, {1, 0, 0, 1}}, {0x251B, {2, 0, 0, 2}},
                 {0x251C, {1, 1, 1, 0}}, {0x2523, {2, 2, 2, 0}}, {0x2524, {1, 0, 1, 1}},
                 {0x252B, {2, 0, 2, 2}}, {0x252C, {0, 1, 1, 1}}, {0x2533, {0, 2, 2, 2}},
                 {0x2534, {1, 1, 0, 1}}, {0x253B, {2, 2, 0, 2}}, {0x253C, {1, 1, 1, 1}},
                 {0x254B, {2, 2, 2, 2}}, {0x2550, {0, 2, 0, 2}}, {0x2551, {2, 0, 2, 0}},
                 {0x2554, {0, 2, 2, 0}}, {0x2557, {0, 0, 2, 2}}, {0x255A, {2, 2, 0, 0}},
                 {0x255D, {2, 0, 0, 2}}, {0x2560, {2, 2, 2, 0}}, {0x2563, {2, 0, 2, 2}},
                 {0x2566, {0, 2, 2, 2}}, {0x2569, {2, 2, 0, 2}}, {0x256C, {2, 2, 2, 2}},
                 {0x256D, {0, 1, 1, 0}}, {0x256E, {0, 0, 1, 1}}, {0x256F, {1, 0, 0, 1}},
                 {0x2570, {1, 1, 0, 0}}, {0x2574, {0, 0, 0, 1}}, {0x2575, {1, 0, 0, 0}},
                 {0x2576, {0, 1, 0, 0}}, {0x2577, {0, 0, 1, 0}}};
    if (cp < 0x2500 || cp > 0x259F) return false;
    for (usize i = 0; i < ARRAY_LEN(lines); i++) {
        if (lines[i].cp != cp) continue;
        f32 thin = MAX(1, roundf(w / 9)), cx = roundf(x + w * 0.5f), cy = roundf(y + h * 0.5f);
        for (int a = 0; a < 4; a++) {
            f32 t = thin * lines[i].arm[a], o = floorf(t * 0.5f);
            if (t == 0) continue;
            if (a == 0) gfx_rect(r, (RectF){cx - o, y, t, cy - o + t - y}, c);
            if (a == 1) gfx_rect(r, (RectF){cx - o, cy - o, x + w - cx + o, t}, c);
            if (a == 2) gfx_rect(r, (RectF){cx - o, cy - o, t, y + h - cy + o}, c);
            if (a == 3) gfx_rect(r, (RectF){x, cy - o, cx - o + t - x, t}, c);
        }
        return true;
    }
    if (cp < 0x2580) return false;
    if (cp == 0x2580) {
        gfx_rect(r, (RectF){x, y, w, roundf(h / 2)}, c);
    } else if (cp <= 0x2588) {
        f32 part = roundf(h * (f32)(cp - 0x2580) / 8);
        gfx_rect(r, (RectF){x, y + h - part, w, part}, c);
    } else if (cp <= 0x258F) {
        gfx_rect(r, (RectF){x, y, roundf(w * (f32)(0x2590 - cp) / 8), h}, c);
    } else if (cp == 0x2590) {
        gfx_rect(r, (RectF){x + roundf(w / 2), y, w - roundf(w / 2), h}, c);
    } else if (cp <= 0x2593) {
        gfx_rect(r, (RectF){x, y, w, h}, color_alpha(c, 0.25f * (f32)(cp - 0x2590)));
    } else if (cp == 0x2594) {
        gfx_rect(r, (RectF){x, y, w, roundf(h / 8)}, c);
    } else if (cp == 0x2595) {
        gfx_rect(r, (RectF){x + w - roundf(w / 8), y, roundf(w / 8), h}, c);
    } else {
        // Quarters: upper left, upper right, lower left, lower right.
        static const u8 quarters[] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
        for (int q = 0; q < 4; q++)
            if (quarters[cp - 0x2596] >> q & 1)
                gfx_rect(r,
                         (RectF){x + (f32)(q % 2) * roundf(w / 2), y + (f32)(q / 2) * roundf(h / 2),
                                 q % 2 ? w - roundf(w / 2) : roundf(w / 2),
                                 q / 2 ? h - roundf(h / 2) : roundf(h / 2)},
                         c);
    }
    return true;
}

static void cell_colors(const TermCell *c, Color *fg, Color *bg, bool *filled) {
    Color f = term_color(c->fg, g_theme.terminal_foreground),
          b = term_color(c->bg, g_theme.terminal_background);
    // Bold has always meant the bright one of the first eight colors.
    if ((c->attrs & TERM_BOLD) && c->fg.kind == 1 && c->fg.r == 0) f = ansi(8);
    if (c->attrs & TERM_DIM) f = color_alpha(f, 0.6f);
    bool inverse = c->attrs & TERM_INVERSE;
    *fg = inverse ? b : f;
    *bg = inverse ? f : b;
    *filled = inverse || c->bg.kind != 0;
}

// The texture of a picture, made the first time it is drawn; 0 when the GPU refuses it.
static u32 picture_texture(App *app, TermView *v, const TermImage *im) {
    for (usize i = 0; i < v->textures.len; i++) {
        TermTexture *tt = &v->textures.items[i];
        if (tt->serial != im->serial) continue;
        tt->drawn = true;
        return tt->texture;
    }
    u32 texture = gfx_texture_new(app->win->renderer, im->rgba, (int)im->width, (int)im->height);
    array_push(&v->textures, ((TermTexture){im->serial, texture, true}));
    return texture;
}

// The pictures over a row: each run of cells showing one picture's row of tiles is the
// picture, drawn whole from where its top left tile would be, and cut to the run.
static void draw_pictures(App *app, TermView *v, const TermCell *cells, f32 left, f32 y, f32 cw,
                          f32 ch, RectF area) {
    Renderer *r = app->win->renderer;
    for (u32 c = 0; c < v->cols;) {
        const TermCell *cell = &cells[c];
        TermImage im;
        if (!cell->image || !term_image(v->term, cell->image, &im)) {
            c++;
            continue;
        }
        u32 n = c + 1;
        while (n < v->cols && cells[n].image == cell->image &&
               cells[n].image_row == cell->image_row &&
               cells[n].image_col == cells[n - 1].image_col + 1)
            n++;
        u32 texture = picture_texture(app, v, &im);
        f32 x0 = roundf(left + (f32)c * cw), x1 = roundf(left + (f32)n * cw);
        RectF run = {MAX(x0, area.x), MAX(y, area.y), 0, 0};
        run.w = MIN(x1, area.x + area.w) - run.x;
        run.h = MIN(y + ch, area.y + area.h) - run.y;
        if (texture && run.w > 0 && run.h > 0) {
            RectF whole = {left + ((f32)c - (f32)cell->image_col) * cw,
                           y - (f32)cell->image_row * ch, im.cols * cw, im.rows * ch};
            gfx_clip(r, &run);
            gfx_image(r, texture, whole);
            gfx_clip(r, &area);
        }
        c = n;
    }
}

void terminal_draw(App *app, Tab *t, bool focused) {
    TermView *v = t->term;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->term_fonts);
    f32 cw, ch, left = left_of(app, t), top = top_of(app, t);
    cell_size(app, &cw, &ch);
    RectF area = t->view.area;
    gfx_clip(r, &area);
    gfx_rect(r, area, g_theme.terminal_background);
    u32 ccol, crow;
    bool cursor_on;
    term_cursor(v->term, &ccol, &crow, &cursor_on);
    cursor_on &= !v->ended;
    TermPlace sa, sb;
    bool selected = selection(v, &sa, &sb);
    i64 first = (i64)term_scrollback_count(v->term) - v->scroll;
    // The shape the program asked for (DECSCUSR), else the one of the settings.
    u32 shape = term_cursor_shape(v->term);
    bool hollow = false;
    if (shape == 0) {
        static const u32 k_shapes[] = {2, 6, 4, 2}; // block, bar, underline, hollow
        u8 setting = app->settings.terminal_cursor;
        shape = k_shapes[setting < ARRAY_LEN(k_shapes) ? setting : 0];
        hollow = setting == TERM_CURSOR_HOLLOW;
    }
    u32 h0 = 0; // the first match not above the row being drawn
    for (u32 row = 0; row < v->rows; row++) {
        const TermCell *cells = term_row(v->term, (i32)row - v->scroll);
        if (!cells) continue;
        f32 y = top + (f32)row * ch;
        // Backgrounds, joined into runs so no seams show.
        for (u32 c = 0; c < v->cols;) {
            Color fg, bg, f2, b2;
            bool fill, fill2;
            cell_colors(&cells[c], &fg, &bg, &fill);
            u32 n = c + 1;
            for (; n < v->cols; n++) {
                cell_colors(&cells[n], &f2, &b2, &fill2);
                if (fill2 != fill || memcmp(&b2, &bg, sizeof bg) != 0) break;
            }
            f32 x0 = roundf(left + (f32)c * cw), x1 = roundf(left + (f32)n * cw);
            if (fill) gfx_rect(r, (RectF){x0, y, x1 - x0, ch}, bg);
            c = n;
        }
        draw_pictures(app, v, cells, left, y, cw, ch, area);
        i64 line = first + row;
        if (selected && line >= sa.line && line <= sb.line) {
            u32 a = line == sa.line ? sa.col : 0, b = line == sb.line ? sb.col + 1 : v->cols;
            gfx_rect(r, (RectF){roundf(left + (f32)a * cw), y, roundf((f32)(b - a) * cw), ch},
                     g_theme.selection);
        }
        // Matches of the find bar, the chosen one stronger.
        while (h0 < v->hit_count && v->hits[h0][1].line < line) h0++;
        for (u32 h = h0; h < v->hit_count && v->hits[h][0].line <= line; h++) {
            const TermPlace *hit = v->hits[h];
            u32 a = line == hit[0].line ? hit[0].col : 0;
            u32 b = line == hit[1].line ? MIN(hit[1].col + 1, v->cols) : v->cols;
            if (b > a)
                gfx_rect(r, (RectF){roundf(left + (f32)a * cw), y, roundf((f32)(b - a) * cw), ch},
                         (i32)h == v->hit ? g_theme.find_current : g_theme.find_match);
        }
        bool here = cursor_on && row == crow + (u32)v->scroll;
        bool block = here && focused && shape <= 2 && !hollow;
        if (block)
            gfx_rect(r, (RectF){roundf(left + (f32)ccol * cw), y, roundf(cw), ch}, g_theme.cursor);
        for (u32 c = 0; c < v->cols;) {
            const TermCell *cell = &cells[c];
            f32 x = roundf(left + (f32)c * cw), w = roundf(left + (f32)(c + 1) * cw) - x;
            u32 n = c + 1;
            Color fg, bg;
            bool fill;
            cell_colors(cell, &fg, &bg, &fill);
            if (block && c == ccol) fg = g_theme.terminal_background;
            char text[512];
            usize len = 0;
            if (cell->cp > ' ' && cell->cp < 127) {
                // Plain characters alike are drawn together.
                text[len++] = (char)cell->cp;
                for (; n < v->cols && len < sizeof text && !(block && (c == ccol || n == ccol));
                     n++) {
                    const TermCell *o = &cells[n];
                    if (o->cp < ' ' || o->cp >= 127 || o->combining[0] || o->attrs != cell->attrs ||
                        memcmp(&o->fg, &cell->fg, sizeof o->fg) ||
                        memcmp(&o->bg, &cell->bg, sizeof o->bg))
                        break;
                    text[len++] = (char)o->cp;
                }
            } else if (cell->cp > ' ' && !draw_shape(r, cell->cp, x, y, w, ch, fg)) {
                len = utf8_encode(cell->cp, (u8 *)text);
                for (int k = 0; k < 2 && cell->combining[k]; k++)
                    len += utf8_encode(cell->combining[k], (u8 *)text + len);
                if (cell->attrs & TERM_WIDE) n++;
            }
            u32 style = (cell->attrs & TERM_BOLD ? FONT_BOLD : 0) |
                        (cell->attrs & TERM_ITALIC ? FONT_ITALIC : 0);
            if (len)
                draw_text_styled(r, app->win->term_fonts, (Str){text, len}, x, y + m.baseline, fg,
                                 area.x, area.x + area.w, style);
            f32 run_w = roundf((f32)(n - c) * cw), thin = ui_hair(app);
            if (cell->attrs & TERM_UNDERLINE)
                gfx_rect(r, (RectF){x, y + m.baseline + px(app, 2), run_w, thin}, fg);
            if (cell->attrs & TERM_STRIKE)
                gfx_rect(r, (RectF){x, y + roundf(ch * 0.5f), run_w, thin}, fg);
            c = n;
        }
        if (here && !block) {
            RectF box = {roundf(left + (f32)ccol * cw), y, roundf(cw), ch};
            f32 thin = ui_hair(app);
            if (!focused || hollow)
                gfx_rect_styled(r, box, (Color){0, 0, 0, 0}, 0, thin, g_theme.cursor);
            else if (shape <= 4)
                gfx_rect(r, (RectF){box.x, box.y + box.h - 2 * thin, box.w, 2 * thin},
                         g_theme.cursor);
            else
                gfx_rect(r, (RectF){box.x, box.y, 2 * thin, box.h}, g_theme.cursor);
        }
    }
    u32 total = term_scrollback_count(v->term);
    f32 alpha = app_scrollbar_alpha(app, t);
    if (v->scroll > 0 && total && alpha > 0) {
        f32 thumb = MAX(px(app, 24), area.h * (f32)v->rows / (f32)(total + v->rows)),
            w = px(app, 8);
        f32 at = (area.h - thumb) * (1 - (f32)v->scroll / (f32)total);
        Color c = color_alpha(g_theme.scrollbar, alpha);
        gfx_rect_styled(r, (RectF){area.x + area.w - w - px(app, 3), area.y + at, w, thumb}, c,
                        w * 0.5f, 0, c);
    }
    if (focused && cursor_on) {
        t->view.cursor_x = left + (f32)ccol * cw;
        t->view.cursor_y = top + (f32)crow * ch;
    }
    gfx_clip(r, NULL);
    // Pictures no longer on the screen give their textures back.
    for (usize i = v->textures.len; i-- > 0;) {
        TermTexture *tt = &v->textures.items[i];
        if (!tt->drawn) {
            gfx_texture_free(r, tt->texture);
            array_remove(&v->textures, i);
        } else {
            tt->drawn = false;
        }
    }
}

// --- input --------------------------------------------------------------------------------

static void send(TermView *v, const char *data, usize len) {
    if (v->monitor && v->serial && len) {
        // Enter is a carriage return here; a board is sent what the settings say it reads.
        static const char *const enter[] = {"\r", "\n", "\r\n"};
        const char *end = enter[v->enter < ARRAY_LEN(enter) ? v->enter : 0];
        ByteBuf out = {0};
        for (usize i = 0; i < len; i++) {
            if (data[i] == '\r')
                array_append(&out, (const u8 *)end, strlen(end));
            else
                array_push(&out, (u8)data[i]);
        }
        v->scroll = 0;
        v->has_selection = false;
        serial_write(v->serial, out.items, out.len);
        array_free(&out);
        return;
    }
    if (!v->pty || v->ended || !len) return;
    v->scroll = 0;
    v->has_selection = false;
    pty_write(v->pty, data, len);
}

void terminal_text(Tab *t, Str text) {
    send(t->term, text.ptr, text.len);
}

bool terminal_key(Tab *t, u32 mods, u32 key) {
    char out[TERM_KEY_MAX];
    u32 n =
        term_encode_key(key, mods, term_app_cursor_keys(t->term->term), !os_alt_types_text(), out);
    send(t->term, out, n);
    return n > 0;
}

static void paste(TermView *v, Str s) {
    ByteBuf b = {0};
    bool bracketed = term_bracketed_paste(v->term);
    if (bracketed) array_append(&b, (const u8 *)"\x1b[200~", 6);
    for (usize i = 0; i < s.len; i++) {
        // An escape in the text could end the paste early and type commands.
        if (s.ptr[i] == 0x1b) continue;
        array_push(&b, (u8)(s.ptr[i] == '\n' ? '\r' : s.ptr[i]));
    }
    if (bracketed) array_append(&b, (const u8 *)"\x1b[201~", 6);
    send(v, (char *)b.items, b.len);
    array_free(&b);
}

// Word under the pointer, as the shell would print a path or an address.
static Str word_at(const TermView *v, TermPlace p, Arena *arena, u32 *from, u32 *to) {
    const TermCell *cells = term_row(v->term, (i32)(p.line - (i64)term_scrollback_count(v->term)));
    *from = *to = p.col;
    if (!cells) return S("");
#define WORD(c)                                                                                    \
    (cells[c].cp > ' ' && cells[c].cp < 127 && !strchr("\"'`()[]{}<>|,;", (int)cells[c].cp))
    if (!WORD(p.col)) return S("");
    while (*from > 0 && WORD(*from - 1)) (*from)--;
    while (*to + 1 < v->cols && WORD(*to + 1)) (*to)++;
#undef WORD
    char *s = arena_push(arena, *to - *from + 2, 1);
    for (u32 i = *from; i <= *to; i++) s[i - *from] = (char)cells[i].cp;
    return (Str){s, *to - *from + 1};
}

// "src/a.c:12:3" opens the file there; an address opens in the browser.
static bool follow(App *app, Tab *t, Str word) {
    ArenaMark scratch = scratch_begin(NULL);
    bool done = true;
    while (word.len && strchr(".:", word.ptr[word.len - 1])) word.len--;
    if (str_starts_with(word, S("http://")) || str_starts_with(word, S("https://"))) {
        window_open_url(app->win->window, str_cstr(scratch.arena, word));
    } else {
        u32 at[2] = {0, 0};
        usize colon = str_find_char(word, ':');
        Str path = str_sub(word, 0, MIN(colon, word.len));
        if (colon != STR_NPOS)
            sscanf(str_cstr(scratch.arena, str_sub(word, colon + 1, word.len)), "%u:%u", &at[0],
                   &at[1]);
        Str full = path.len && path.ptr[0] == '/'
                       ? path
                       : str_fmt(scratch.arena, "%s/%.*s", t->term->cwd, STR_ARG(path));
        char *z = str_cstr(scratch.arena, full);
        FileInfo info = os_file_info(z);
        done = path.len && info.exists && !info.is_dir;
        Tab *opened = done ? app_open_path(app, z) : NULL;
        if (opened && at[0]) {
            const Rope *rope = buf_text(opened->od->doc->buf);
            editor_set_cursor(opened->ed, rope_point_to_offset(
                                              rope, (TextPoint){at[0] - 1, at[1] ? at[1] - 1 : 0}));
        }
    }
    scratch_end(scratch);
    return done;
}

static bool report_mouse(App *app, Tab *t, const Event *ev, u32 button, bool press) {
    TermView *v = t->term;
    if (!term_mouse_mode(v->term) || v->ended || v->scroll || (ev->mods & MOD_SHIFT)) return false;
    u32 row;
    TermPlace p = place_at(app, t, ev->x, ev->y, &row);
    char out[32];
    u32 n = term_encode_mouse(button, press, 0, p.col, row, term_mouse_sgr(v->term), out);
    if (n && v->pty) pty_write(v->pty, out, n);
    return true;
}

void terminal_mouse(App *app, Tab *t, const Event *ev) {
    TermView *v = t->term;
    if (ev->kind == EV_SCROLL) {
        f32 cw, ch;
        cell_size(app, &cw, &ch);
        v->scroll_rest += ev->scroll_y / ch;
        i32 lines = (i32)v->scroll_rest;
        v->scroll_rest -= (f32)lines;
        for (i32 i = 0; i < abs(lines) && i < 20; i++) {
            if (report_mouse(app, t, ev, lines < 0 ? 64 : 65, true)) continue;
            // Full-screen programs without mouse support get arrow keys.
            if (term_alt_screen(v->term))
                terminal_key(t, 0, lines < 0 ? KEY_UP : KEY_DOWN);
            else
                v->scroll =
                    CLAMP(v->scroll - (lines > 0 ? 1 : -1), 0, (i32)term_scrollback_count(v->term));
        }
        return;
    }
    if (ev->kind == EV_MOUSE_DOWN) {
        TermPlace p = place_at(app, t, ev->x, ev->y, NULL);
        ArenaMark scratch = scratch_begin(NULL);
        u32 a, b;
        Str word = word_at(v, p, scratch.arena, &a, &b);
        bool link = ev->mods & (MOD_SUPER | MOD_CTRL);
        if (link && word.len && follow(app, t, word)) {
            scratch_end(scratch);
            return;
        }
        scratch_end(scratch);
        u32 button = ev->button == 1 ? 0 : ev->button == 2 ? 1 : 2;
        if (report_mouse(app, t, ev, button, true)) {
            v->held = button + 1;
            return;
        }
        v->selecting = true;
        v->from = v->to = p;
        v->has_selection = ev->clicks > 1;
        if (ev->clicks == 2) v->from.col = a, v->to.col = b;
        if (ev->clicks == 3) v->from.col = 0, v->to.col = v->cols - 1;
    } else if (ev->kind == EV_MOUSE_MOVE) {
        if (v->held && term_mouse_mode(v->term) >= 1002)
            report_mouse(app, t, ev, v->held - 1 + 32, true);
        if (!v->selecting) return;
        if (ev->y < t->view.area.y)
            v->scroll = MIN(v->scroll + 1, (i32)term_scrollback_count(v->term));
        if (ev->y > t->view.area.y + t->view.area.h) v->scroll = MAX(v->scroll - 1, 0);
        v->to = place_at(app, t, ev->x, ev->y, NULL);
        v->has_selection |= v->to.col != v->from.col || v->to.line != v->from.line;
    } else if (ev->kind == EV_MOUSE_UP) {
        if (v->held) report_mouse(app, t, ev, v->held - 1, false);
        v->held = 0;
        v->selecting = false;
    }
}

// --- actions --------------------------------------------------------------------------------

static void load_tasks(App *app, Arena *arena, Tasks *tasks) {
    const char *paths[] = {
        str_cstr(arena, str_fmt(arena, "%s/.wye/tasks.json", app->root)),
        str_cstr(arena, str_fmt(arena, "%.*s/tasks.json", STR_ARG(config_dir(arena))))};
    for (int i = 0; i < 2; i++) {
        Str json, error = {0};
        if (os_read_file(arena, paths[i], &json) && !tasks_load(tasks, json, i == 0, arena, &error))
            app_set_status(app, "%s: %.*s", paths[i], STR_ARG(error));
    }
}

// What is being edited, for the commands that want to know.
static char **task_env(App *app, Arena *arena, const Task *task) {
    char **env = arena_alloc_n(arena, char *, (task ? task->env.len : 0) + 8);
    u32 n = 0;
    env[n++] = str_cstr(arena, str_fmt(arena, "WYE_ROOT=%s", app->root));
    Tab *t = app->win->last_pane && app->win->last_pane->tabs.len
                 ? app->win->last_pane->tabs.items[app->win->last_pane->active]
                 : NULL;
    if (app_text_tab(app)) t = app_text_tab(app);
    if (t && t->kind == TAB_TEXT) {
        u32 at;
        OpenDoc *od = multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at);
        if (od && od->path) {
            TextPoint p = rope_offset_to_point(buf_text(od->doc->buf), at);
            env[n++] = str_cstr(arena, str_fmt(arena, "WYE_FILE=%s", od->path));
            env[n++] = str_cstr(arena, str_fmt(arena, "WYE_ROW=%u", p.row + 1));
            env[n++] = str_cstr(arena, str_fmt(arena, "WYE_COLUMN=%u", p.col + 1));
        }
        SelRange s = editor_primary(t->ed);
        env[n++] = str_cstr(arena, str_fmt(arena, "WYE_SELECTED_TEXT=%.*s",
                                           STR_ARG(editor_text(t->ed, arena, s.start,
                                                               MIN(s.end, s.start + 4096)))));
    }
    for (usize i = 0; task && i < task->env.len; i++)
        env[n++] = str_cstr(arena, task->env.items[i]);
    return env;
}

// `row` is the row chosen in the list, or negative: the label was typed, or is run again.
static void run_task(App *app, Str label, int row, bool typed) {
    ArenaMark scratch = scratch_begin(NULL);
    Tasks tasks = {0};
    load_tasks(app, scratch.arena, &tasks);
    // The row that was chosen, when the files still say what the list showed.
    const Task *task = row >= 0 && (usize)row < tasks.len && str_eq(tasks.items[row].label, label)
                           ? &tasks.items[row]
                           : tasks_find(&tasks, label, typed);
    app->last_task_typed = typed;
    Str cwd = task ? task->cwd : S("");
    if (!cwd.len)
        cwd = str_from_cstr(app->root);
    else if (cwd.ptr[0] != '/')
        cwd = str_fmt(scratch.arena, "%s/%.*s", app->root, STR_ARG(cwd));
    snprintf(app->last_task, sizeof app->last_task, "%.*s", (int)MIN(label.len, 250), label.ptr);
    // What the task does with a board, after its command or instead of one.
    DeviceJob *job = NULL;
    if (task && (task->flash.len || task->monitor)) {
        job = calloc(1, sizeof *job);
        ASSERT(job);
        snprintf(job->label, sizeof job->label, "%.*s", (int)MIN(label.len, 250), label.ptr);
        Str file = task->flash;
        if (file.len && file.ptr[0] != '/')
            file = str_fmt(scratch.arena, "%s/%.*s", app->root, STR_ARG(file));
        if (file.len >= sizeof job->flash) file.len = 0; // no path is that long
        snprintf(job->flash, sizeof job->flash, "%.*s", STR_ARG(file));
        snprintf(job->port, sizeof job->port, "%.*s", STR_ARG(task->flash_port));
        snprintf(job->volume, sizeof job->volume, "%.*s", STR_ARG(task->flash_volume));
        job->monitor = task->monitor;
        snprintf(job->monitor_port, sizeof job->monitor_port, "%.*s", STR_ARG(task->monitor_port));
        job->monitor_baud = task->monitor_baud;
    }
    // What is not the name of a task is a command typed there and then.
    if (label.len && (!task || task->command.len)) {
        Tab *t = terminal_run(app, str_cstr(scratch.arena, label), task ? task->command : label,
                              str_cstr(scratch.arena, cwd), task_env(app, scratch.arena, task));
        if (t->term->ended) {
            free(job); // the command could not even start
        } else {
            t->term->after = job;
            if (task && task->coverage.len) {
                Str report = task->coverage.ptr[0] == '/'
                                 ? task->coverage
                                 : str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(cwd),
                                           STR_ARG(task->coverage));
                free(t->term->coverage);
                t->term->coverage = strdup(str_cstr(scratch.arena, report));
                ASSERT(t->term->coverage);
            }
        }
    } else if (job) {
        device_run(app, job);
        free(job);
    }
    tasks_free(&tasks);
    scratch_end(scratch);
}

static void task_answer(App *app, const PickItem *item, Str text) {
    if (item->label[0])
        run_task(app, str_from_cstr(item->label), (int)item->ref, false);
    else
        run_task(app, str_trim(text), -1, true);
}

static void pick_task(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Tasks tasks = {0};
    load_tasks(app, scratch.arena, &tasks);
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < tasks.len; i++) {
        PickItem item = {.ref = (u32)i};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(tasks.items[i].label.len, 250),
                 tasks.items[i].label.ptr);
        // The command is shown: a project's tasks are somebody else's code.
        // And what it writes to a board, which is no less theirs.
        const Task *task = &tasks.items[i];
        Str c = task->command;
        if (task->flash.len)
            c = str_fmt(scratch.arena, "%.*s%sflash %.*s", STR_ARG(c), c.len ? " + " : "",
                        STR_ARG(task->flash));
        if (task->monitor)
            c = str_fmt(scratch.arena, "%.*s%smonitor", STR_ARG(c), c.len ? " + " : "");
        snprintf(item.detail, sizeof item.detail, "%.*s%s", (int)MIN(c.len, 50), c.ptr,
                 c.len > 50 ? "..." : "");
        while (*item.detail && !utf8_valid(str_from_cstr(item.detail)))
            item.detail[strlen(item.detail) - 1] = 0;
        array_push(&app->win->picker.all, item);
    }
    tasks_free(&tasks);
    scratch_end(scratch);
    picker_open_list(app, "Run a task, or type a command", task_answer);
    app->win->picker.free_text = true;
}

// A name for the terminal shown; empty gives back the one its program sets.
static void renamed(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Pane *d = app->win->dock;
    Tab *t = d && d->tabs.len ? d->tabs.items[MIN(d->active, (u32)d->tabs.len - 1)] : NULL;
    if (!t || t->kind != TAB_TERMINAL) return;
    TermView *v = t->term;
    text = str_trim(text);
    snprintf(v->name, sizeof v->name, "%.*s", (int)MIN(text.len, sizeof v->name - 1), text.ptr);
    while (v->name[0] && !utf8_valid(str_from_cstr(v->name))) v->name[strlen(v->name) - 1] = 0;
    if (v->name[0])
        set_title(t, v->name);
    else if (v->title[0])
        set_title(t, v->title);
    app->dirty = true;
}

void act_terminal(App *app, int what, int b) {
    UNUSED(b);
    Tab *t = app_active_tab(app);
    TermView *v = t && t->kind == TAB_TERMINAL ? t->term : NULL;
    Pane *d = app->win->dock;
    ArenaMark scratch = scratch_begin(NULL);
    switch (what) {
    case TERMINAL_TOGGLE:
        // Shows it, then moves there, then puts it away.
        if (app->win->dock_visible && app->win->active_pane == d) {
            app_leave_dock(app);
            app->win->dock_visible = false;
        } else if (d->tabs.len) {
            app->win->dock_visible = true;
            app_activate(app, d, d->active);
            app->win->focus = FOCUS_EDITOR;
        } else {
            new_shell(app, app->root);
        }
        break;
    case TERMINAL_NEW:
        new_shell(app, app->root);
        break;
    case TERMINAL_HERE: {
        Str abs;
        bool is_dir, is_root;
        if (!files_target(app, scratch.arena, &abs, &is_dir, &is_root))
            abs = str_from_cstr(app->root), is_dir = true;
        while (!is_dir && abs.len && abs.ptr[abs.len - 1] != '/') abs.len--;
        new_shell(app, str_cstr(scratch.arena, abs));
        break;
    }
    case TERMINAL_COPY:
        if (v && v->has_selection) clipboard_set(selected_text(v, scratch.arena));
        break;
    case TERMINAL_PASTE:
        if (v) paste(v, clipboard_get(scratch.arena));
        break;
    case TERMINAL_CLEAR:
        if (v) {
            // The scrollback goes.
            term_feed(v->term, (const u8 *)"\x1b[3J\x1b[2J\x1b[H", 11);
            v->scroll = 0;
            v->last_scrollback = 0;
            // A shell is asked to draw its prompt again; a board is asked nothing.
            if (!v->monitor && !term_alt_screen(v->term)) send(v, "\x0c", 1);
        }
        break;
    case TERMINAL_RENAME:
        if (d->tabs.len &&
            d->tabs.items[MIN(d->active, (u32)d->tabs.len - 1)]->kind == TAB_TERMINAL) {
            Tab *shown = d->tabs.items[MIN(d->active, (u32)d->tabs.len - 1)];
            picker_open(app, PICK_INPUT, "Rename terminal (empty: the name its program sets)",
                        renamed);
            editor_insert(app->win->picker.query, str_from_cstr(shown->od->title));
        }
        break;
    case TERMINAL_PAGE_UP:
    case TERMINAL_PAGE_DOWN:
        if (v)
            v->scroll = CLAMP(v->scroll + (what == TERMINAL_PAGE_UP ? 1 : -1) * (i32)v->rows, 0,
                              (i32)term_scrollback_count(v->term));
        break;
    case TASK_SPAWN:
        pick_task(app);
        break;
    case TASK_AGAIN:
        if (app->last_task[0])
            run_task(app, str_from_cstr(app->last_task), -1, app->last_task_typed);
        else
            pick_task(app);
        break;
    case TASK_EDIT: {
        Str dir = str_fmt(scratch.arena, "%s/.wye", app->root);
        char *path =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/tasks.json", STR_ARG(dir)));
        os_make_dir(str_cstr(scratch.arena, dir));
        if (files_make_starter(app, path,
                               S("// Tasks of this project: Run > Spawn Task.\n[\n"
                                 "    { \"label\": \"build\", \"command\": \"make\" }\n]\n")))
            app_open_path(app, path);
        break;
    }
    default:
        break;
    }
    scratch_end(scratch);
    app->dirty = true;
}

bool terminal_has_selection(const Tab *t) {
    return t->term && t->term->has_selection;
}
