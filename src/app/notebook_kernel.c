// The kernels that run the cells of notebooks: one for each notebook, started when a cell is
// first run, with the project's interpreter (`python -m ipykernel_launcher -f FILE`), and
// talked to in Jupyter's protocol (net/jupyter.h). The cells to run wait in a queue and go to
// the kernel one at a time; what it sends back is written into the notebook's file through
// notebook_change, as edits like any other.
//
// Nothing is started for a project whose folder is not trusted: a notebook's code is the
// project's code.
#include "app/app.h"
#include "base/utf8.h"
#include "net/jupyter.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum KernelState {
    KERNEL_STARTING,
    KERNEL_IDLE,
    KERNEL_BUSY,
    KERNEL_ENDED,
} KernelState;

typedef struct Eval {
    char id[JUPYTER_ID_LEN + 1];
    NotebookEvalFn fn;
    u64 tag;
    ByteBuf printed;
    bool replied, idle;
} Eval;

typedef struct Kernel {
    OpenDoc *od; // the notebook
    Process *process;
    JupyterClient *client;
    char file[64], log[64]; // the connection file, and what the kernel says on stderr
    KernelState state;
    char why[200];        // how it ended
    bool info, published; // it has answered, and what it publishes arrives
    u64 asked_ns, started_ns;
    Array(Anchor) queue; // the cells waiting to run, each by a place inside it
    // The cell being run.
    bool running, replied, idle, ok;
    Anchor at;
    char id[JUPYTER_ID_LEN + 1]; // of the request; what answers it names it as its parent
    i64 count;
    ByteBuf printed; // text printed and not yet written into the file
    bool printed_stderr;
    // A line the code asks for.
    bool asks, password;
    char prompt[200];
    Buffer *input;
    Editor *input_ed;
    // Code run aside for the editor itself (notebook_kernel_evaluate).
    Array(struct Eval) evals;
} Kernel;

struct NotebookKernels {
    Array(Kernel *) list;
};

#define INFO_EVERY_NS (300ull * 1000000ull)
#define START_PATIENCE_NS (60ull * 1000000000ull)

static void wake(void *user) {
    platform_wake();
}

// The tab that shows a notebook as cells, in any pane.
static Tab *tab_of(Pane *p, const OpenDoc *od, const Tab *but) {
    if (!p) return NULL;
    if (p->split) {
        Tab *t = tab_of(p->a, od, but);
        return t ? t : tab_of(p->b, od, but);
    }
    for (usize i = 0; i < p->tabs.len; i++) {
        Tab *t = p->tabs.items[i];
        if (t != but && t->od == od && (but || notebook_is(t))) return t;
    }
    return NULL;
}

static Kernel *kernel_of(App *app, const Tab *t) {
    if (!app->kernels || !t) return NULL;
    for (usize i = 0; i < app->kernels->list.len; i++)
        if (app->kernels->list.items[i]->od == t->od) return app->kernels->list.items[i];
    return NULL;
}

static void input_free(Kernel *k) {
    if (k->input_ed) editor_free(k->input_ed);
    if (k->input) buf_free(k->input);
    k->input_ed = NULL;
    k->input = NULL;
    k->asks = false;
}

// Ends the process and the connections; the kernel stays, to say how it ended.
static void kernel_stop(App *app, Kernel *k) {
    // What was asked aside is answered, with nothing.
    while (k->evals.len) {
        Eval e = k->evals.items[0];
        array_remove(&k->evals, 0);
        array_free(&e.printed);
        e.fn(app, e.tag, false, S("the kernel has ended"));
    }
    if (k->client) {
        if (jupyter_connected(k->client)) {
            ArenaMark scratch = scratch_begin(NULL);
            jupyter_send(k->client, JUPYTER_CONTROL, "shutdown_request",
                         jupyter_shutdown_content(scratch.arena, false), NULL);
            scratch_end(scratch);
        }
        jupyter_client_free(k->client);
    }
    if (k->process) {
        process_terminate(k->process);
        process_stop(k->process, 200);
    }
    if (k->file[0]) os_remove_file(k->file);
    if (k->log[0]) os_remove_file(k->log);
    k->client = NULL;
    k->process = NULL;
    k->file[0] = k->log[0] = 0;
    array_clear(&k->queue);
    array_clear(&k->printed);
    k->running = false;
    input_free(k);
}

static void kernel_free(App *app, Kernel *k) {
    kernel_stop(app, k);
    array_free(&k->evals);
    array_free(&k->queue);
    array_free(&k->printed);
    for (usize i = 0; i < app->kernels->list.len; i++)
        if (app->kernels->list.items[i] == k) array_remove(&app->kernels->list, i);
    free(k);
}

static void kernel_ended(App *app, Kernel *k, const char *why) {
    // What the interpreter said as it left tells more than that it left.
    ArenaMark scratch = scratch_begin(NULL);
    Str said = S("");
    if (k->log[0]) os_read_file(scratch.arena, k->log, &said);
    bool no_module = str_find(said, S("No module named ipykernel")) != STR_NPOS;
    kernel_stop(app, k);
    k->state = KERNEL_ENDED;
    if (no_module)
        snprintf(k->why, sizeof k->why, "ipykernel is not installed in %s", python_env(app)->name);
    else
        snprintf(k->why, sizeof k->why, "%s", why);
    scratch_end(scratch);
    app_set_status(app, "The kernel ended: %s", k->why);
    if (no_module) python_offer_install(app, "ipykernel", "to run notebooks");
    app->dirty = true;
}

static void trust_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) return;
    app_trust(app, str_from_cstr(app->root));
}

static bool kernel_start(App *app, Kernel *k) {
    kernel_stop(app, k);
    k->state = KERNEL_STARTING;
    k->why[0] = 0;
    k->info = k->published = false;
    k->started_ns = os_now_ns();
    k->asked_ns = 0;
    JupyterConnection conn;
    snprintf(k->file, sizeof k->file, "/tmp/wye-kernel-XXXXXX");
    snprintf(k->log, sizeof k->log, "/tmp/wye-kernel-log-XXXXXX");
    if (!jupyter_connection_new(&conn) || !os_temp_file(k->file) || !os_temp_file(k->log)) {
        kernel_ended(app, k, "no port or temporary file could be had");
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    // Without the file the kernel would start and never hear where to listen.
    if (!os_write_file(k->file, jupyter_connection_write(scratch.arena, &conn))) {
        scratch_end(scratch);
        kernel_ended(app, k, "the connection file could not be written");
        return false;
    }
    // In the notebook's folder, where its code expects to find the files beside it.
    char *cwd = NULL;
    if (k->od->path) {
        cwd = str_cstr(scratch.arena, str_from_cstr(k->od->path));
        char *slash = strrchr(cwd, '/');
        if (slash && slash != cwd)
            *slash = 0;
        else
            cwd = NULL;
    }
    char *python = str_cstr(scratch.arena, str_from_cstr(python_path(app)));
    char *argv[] = {python, "-m", "ipykernel_launcher", "-f", k->file, NULL};
    k->process = process_start(argv, cwd, k->log, wake, app);
    if (k->process) k->client = jupyter_client_new(&conn, wake, app);
    scratch_end(scratch);
    if (!k->process) {
        kernel_ended(app, k, "the interpreter could not be started");
        return false;
    }
    app->dirty = true;
    return true;
}

// The notebook's kernel, started when there is none or it has ended. NULL when the folder is
// not trusted (it is then asked) or the kernel cannot be started.
static Kernel *kernel_for(App *app, Tab *t) {
    if (!notebook_is(t) || !t->od) return NULL;
    // A remote project's interpreter is on another machine; a kernel started here would run
    // the notebook against this one's files.
    if (collab_remote_target(app)) {
        app_set_status(app, "Notebooks of a remote project are not run yet");
        return NULL;
    }
    if (!app->no_project && !config_is_trusted(str_from_cstr(app->root))) {
        // "Not now" comes first: an Enter meant for the notebook must not say yes.
        static const char *const choices[] = {"Not now", "Trust this folder"};
        app_ask(app, "Running a cell runs this project's code. Do you trust its authors?", choices,
                2, trust_answer);
        return NULL;
    }
    if (!app->kernels) {
        app->kernels = calloc(1, sizeof *app->kernels);
        ASSERT(app->kernels);
    }
    Kernel *k = kernel_of(app, t);
    if (!k) {
        k = calloc(1, sizeof *k);
        ASSERT(k);
        k->od = t->od;
        k->state = KERNEL_ENDED;
        array_push(&app->kernels->list, k);
    }
    if (k->state == KERNEL_ENDED && !kernel_start(app, k)) return NULL;
    return k;
}

// What was printed since the last time goes into the file as one edit.
static void flush_printed(App *app, Kernel *k, Tab *t) {
    if (!k->printed.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = utf8_sanitize(scratch.arena, (Str){(char *)k->printed.items, k->printed.len});
    u32 cell = notebook_cell_of(app, t, k->at);
    if (cell != UINT32_MAX)
        notebook_change(app, t, cell,
                        k->printed_stderr ? NOTEBOOK_CHANGE_STDERR : NOTEBOOK_CHANGE_STDOUT, text,
                        0);
    scratch_end(scratch);
    array_clear(&k->printed);
}

static void print(App *app, Kernel *k, Tab *t, bool is_stderr, Str text) {
    if (k->printed.len && k->printed_stderr != is_stderr) flush_printed(app, k, t);
    k->printed_stderr = is_stderr;
    array_append(&k->printed, (const u8 *)text.ptr, text.len);
}

static void on_event(App *app, Kernel *k, Tab *t, const JupyterEvent *ev) {
    if (ev->channel == JUPYTER_IOPUB) k->published = true;
    if (ev->kind == JUPYTER_INFO) {
        k->info = true;
        return;
    }
    if (ev->kind == JUPYTER_STATUS && k->state != KERNEL_STARTING) {
        if (str_eq(ev->state, S("busy"))) k->state = KERNEL_BUSY;
        if (str_eq(ev->state, S("idle")) && !k->running) k->state = KERNEL_IDLE;
    }
    for (usize i = 0; i < k->evals.len; i++) {
        Eval *e = &k->evals.items[i];
        if (!str_eq(ev->parent_id, str_from_cstr(e->id))) continue;
        if (ev->kind == JUPYTER_STREAM && !ev->is_stderr && e->printed.len < 64 * 1024 * 1024)
            array_append(&e->printed, (const u8 *)ev->text.ptr, ev->text.len);
        e->replied |= ev->kind == JUPYTER_REPLY;
        e->idle |= ev->kind == JUPYTER_STATUS && str_eq(ev->state, S("idle"));
        if (e->replied && e->idle) {
            Eval done = *e;
            array_remove(&k->evals, i);
            done.fn(app, done.tag, true, (Str){(char *)done.printed.items, done.printed.len});
            array_free(&done.printed);
        }
        return;
    }
    if (!k->running || !str_eq(ev->parent_id, str_from_cstr(k->id))) return;
    u32 cell = notebook_cell_of(app, t, k->at);
    switch (ev->kind) {
    case JUPYTER_STATUS:
        if (str_eq(ev->state, S("idle"))) k->idle = true;
        break;
    case JUPYTER_INPUT:
    case JUPYTER_REPLY:
        if (ev->kind == JUPYTER_REPLY) {
            k->replied = true;
            k->ok = ev->ok;
        }
        if (ev->count >= 0 && ev->count != k->count && cell != UINT32_MAX) {
            flush_printed(app, k, t);
            k->count = ev->count;
            notebook_change(app, t, cell, NOTEBOOK_CHANGE_COUNT, S(""), k->count);
        }
        break;
    case JUPYTER_STREAM:
        print(app, k, t, ev->is_stderr, ev->text);
        break;
    case JUPYTER_OUTPUT:
        flush_printed(app, k, t);
        if (cell != UINT32_MAX)
            notebook_change(app, t, cell, NOTEBOOK_CHANGE_OUTPUT, ev->output, 0);
        break;
    case JUPYTER_CLEAR:
        array_clear(&k->printed);
        if (cell != UINT32_MAX) {
            notebook_change(app, t, cell, NOTEBOOK_CHANGE_CLEAR, S(""), 0);
            if (k->count >= 0)
                notebook_change(app, t, cell, NOTEBOOK_CHANGE_COUNT, S(""), k->count);
        }
        break;
    case JUPYTER_ASKS:
        flush_printed(app, k, t);
        input_free(k);
        k->asks = true;
        k->password = ev->password;
        snprintf(k->prompt, sizeof k->prompt, "%.*s", STR_ARG(ev->text));
        k->input = buf_new(1, S(""));
        k->input_ed = editor_new(k->input);
        break;
    default:
        break;
    }
    app->dirty = true;
}

// Sends the next cell that has something to run.
static void run_next(App *app, Kernel *k, Tab *t) {
    while (k->queue.len && !k->running) {
        Anchor at = k->queue.items[0];
        array_remove(&k->queue, 0);
        ArenaMark scratch = scratch_begin(NULL);
        u32 cell = notebook_cell_of(app, t, at);
        Str source;
        if (cell != UINT32_MAX && notebook_cell(app, t, cell, &source, scratch.arena)) {
            notebook_change(app, t, cell, NOTEBOOK_CHANGE_CLEAR, S(""), 0);
            if (str_trim(source).len) {
                jupyter_send(k->client, JUPYTER_SHELL, "execute_request",
                             jupyter_execute_content(scratch.arena, source, false), k->id);
                k->running = true;
                k->replied = k->idle = false;
                k->ok = true;
                k->count = -1;
                k->at = at;
                k->state = KERNEL_BUSY;
            }
        }
        scratch_end(scratch);
    }
    app->dirty = true;
}

static void kernel_tick(App *app, Kernel *k) {
    if (k->state == KERNEL_ENDED || !k->client) return;
    // Shown as JSON, nothing is written into it: what the kernel sends waits.
    Tab *t = tab_of(app->win->root_pane, k->od, NULL);
    if (!t) return;
    ByteBuf said = {0};
    bool alive = channel_receive(process_channel(k->process), &said);
    array_free(&said);
    ArenaMark scratch = scratch_begin(NULL);
    JupyterEvent ev;
    for (u32 n = 0; n < 256 && jupyter_poll(k->client, scratch.arena, &ev); n++)
        on_event(app, k, t, &ev);
    flush_printed(app, k, t);
    scratch_end(scratch);
    if (!alive) {
        kernel_ended(app, k,
                     k->state == KERNEL_STARTING ? "it could not be started" : "it has left");
        return;
    }
    if (jupyter_failure(k->client)[0]) {
        char why[100];
        snprintf(why, sizeof why, "%s", jupyter_failure(k->client));
        kernel_ended(app, k, why);
        return;
    }
    u64 now = os_now_ns();
    if (k->state == KERNEL_STARTING) {
        // It is there once it has answered and something it published has arrived: a kernel
        // listens a moment before it publishes, and what it publishes before is lost. So is
        // what it asks on a channel that is not connected yet: a cell is not run before all are.
        if (k->info && k->published && jupyter_connected(k->client)) {
            k->state = KERNEL_IDLE;
        } else if (now - k->started_ns > START_PATIENCE_NS) {
            kernel_ended(app, k, "it did not answer");
            return;
        } else if (now - k->asked_ns >= INFO_EVERY_NS) {
            k->asked_ns = now;
            k->info = false;
            jupyter_send(k->client, JUPYTER_SHELL, "kernel_info_request", S("{}"), NULL);
        }
        app->dirty = true; // no one wakes the window for a connection to try again
    }
    if (k->running && k->replied && k->idle) {
        k->running = false;
        k->state = KERNEL_IDLE;
        input_free(k);
        // An error stops what was to run after it.
        if (!k->ok) array_clear(&k->queue);
        app->dirty = true;
    }
    if (k->state != KERNEL_STARTING && !k->running && k->queue.len) run_next(app, k, t);
}

void notebook_kernel_tick(App *app) {
    if (!app->kernels) return;
    for (usize i = 0; i < app->kernels->list.len; i++)
        kernel_tick(app, app->kernels->list.items[i]);
}

void notebook_kernel_shutdown(App *app) {
    if (!app->kernels) return;
    while (app->kernels->list.len) kernel_free(app, app->kernels->list.items[0]);
    array_free(&app->kernels->list);
    free(app->kernels);
    app->kernels = NULL;
}

void notebook_kernel_tab_closed(App *app, Tab *t) {
    Kernel *k = kernel_of(app, t);
    // The kernel lives as long as a tab shows its notebook.
    if (k && !tab_of(app->win->root_pane, t->od, t)) kernel_free(app, k);
}

static void queue_cell(App *app, Kernel *k, Tab *t, u32 cell) {
    Anchor at;
    Str source;
    ArenaMark scratch = scratch_begin(NULL);
    bool code = notebook_cell(app, t, cell, &source, scratch.arena);
    scratch_end(scratch);
    if (!code || !notebook_cell_anchor(app, t, cell, &at)) return;
    // A cell that already waits is not run twice.
    if (k->running && notebook_cell_of(app, t, k->at) == cell) return;
    for (usize i = 0; i < k->queue.len; i++)
        if (notebook_cell_of(app, t, k->queue.items[i]) == cell) return;
    array_push(&k->queue, at);
    app->dirty = true;
}

void notebook_run_cell(App *app, Tab *t, u32 cell) {
    Kernel *k = kernel_for(app, t);
    if (k) queue_cell(app, k, t, cell);
}

static void run_all(App *app, Tab *t) {
    Kernel *k = kernel_for(app, t);
    if (!k) return;
    u32 count = notebook_cell_count(app, t);
    for (u32 i = 0; i < count; i++) queue_cell(app, k, t, i);
}

Str notebook_cell_state(App *app, Tab *t, u32 cell) {
    Kernel *k = kernel_of(app, t);
    if (!k) return S("");
    if (k->running && notebook_cell_of(app, t, k->at) == cell) return S("[*]:");
    for (usize i = 0; i < k->queue.len; i++)
        if (notebook_cell_of(app, t, k->queue.items[i]) == cell) return S("[*]:");
    return S("");
}

Str notebook_kernel_status(App *app, Tab *t, Arena *arena) {
    Kernel *k = kernel_of(app, t);
    if (!k) return S("not started");
    switch (k->state) {
    case KERNEL_STARTING:
        return S("starting");
    case KERNEL_IDLE:
        return S("idle");
    case KERNEL_BUSY:
        return k->asks ? S("waiting for input") : S("busy");
    default:
        return str_fmt(arena, "ended: %s", k->why);
    }
}

bool notebook_kernel_asks(App *app, Tab *t, u32 *cell, Str *prompt, bool *password, Editor **ed) {
    Kernel *k = kernel_of(app, t);
    if (!k || !k->asks || !k->running) return false;
    if (cell) *cell = notebook_cell_of(app, t, k->at);
    if (prompt) *prompt = str_from_cstr(k->prompt);
    if (password) *password = k->password;
    if (ed) *ed = k->input_ed;
    return true;
}

// The line typed for the code that asked: sent to it, and shown as Jupyter shows it, after
// the question, among what the cell printed.
static void submit_input(App *app, Tab *t) {
    Kernel *k = kernel_of(app, t);
    if (!k || !k->asks || !k->client) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = rope_to_str(buf_text(k->input), scratch.arena);
    usize nl = str_find_char(typed, '\n');
    if (nl != STR_NPOS) typed = str_sub(typed, 0, nl);
    jupyter_send(k->client, JUPYTER_STDIN, "input_reply",
                 jupyter_input_content(scratch.arena, typed), NULL);
    Str shown =
        k->password ? S("\xc2\xb7\xc2\xb7\xc2\xb7\xc2\xb7\xc2\xb7\xc2\xb7\xc2\xb7\xc2\xb7") : typed;
    print(app, k, t, false, str_fmt(scratch.arena, "%s%.*s\n", k->prompt, STR_ARG(shown)));
    flush_printed(app, k, t);
    scratch_end(scratch);
    input_free(k);
    app->dirty = true;
}

bool notebook_kernel_evaluate(App *app, const OpenDoc *od, Str code, NotebookEvalFn fn, u64 tag) {
    Kernel *k = NULL;
    for (usize i = 0; app->kernels && i < app->kernels->list.len; i++)
        if (app->kernels->list.items[i]->od == od) k = app->kernels->list.items[i];
    if (!k || !k->client || (k->state != KERNEL_IDLE && k->state != KERNEL_BUSY)) return false;
    Eval e = {.fn = fn, .tag = tag};
    ArenaMark scratch = scratch_begin(NULL);
    jupyter_send(k->client, JUPYTER_SHELL, "execute_request",
                 jupyter_execute_content(scratch.arena, code, true), e.id);
    scratch_end(scratch);
    array_push(&k->evals, e);
    return true;
}

static void table_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Tab *t = app_active_tab(app);
    if (notebook_is(t) && str_trim(text).len) data_view_open(app, false, t->od, text);
}

bool notebook_kernel_enabled(App *app, const char *action) {
    Tab *t = app_active_tab(app);
    if (!notebook_is(t)) return false;
    Kernel *k = kernel_of(app, t);
    if (!strcmp(action, "notebook-interrupt-kernel"))
        return k && k->process && (k->running || k->state == KERNEL_BUSY);
    if (!strcmp(action, "notebook-shut-down-kernel")) return k && k->state != KERNEL_ENDED;
    if (!strcmp(action, "notebook-submit-input")) return k && k->asks;
    if (!strcmp(action, "notebook-view-as-table"))
        return k && (k->state == KERNEL_IDLE || k->state == KERNEL_BUSY);
    return notebook_cell_count(app, t) > 0 || !strcmp(action, "notebook-restart-kernel");
}

void act_notebook_kernel(App *app, int what, int b) {
    UNUSED(b);
    Tab *t = app_active_tab(app);
    if (!notebook_is(t)) return;
    Kernel *k = kernel_of(app, t);
    switch (what) {
    case NOTEBOOK_KERNEL_RUN_ALL:
        run_all(app, t);
        break;
    case NOTEBOOK_KERNEL_INTERRUPT:
        // As Ctrl-C at a terminal: the kernel raises KeyboardInterrupt in the cell.
        if (k && k->process) {
            process_interrupt(k->process);
            array_clear(&k->queue);
        }
        break;
    case NOTEBOOK_KERNEL_RESTART:
    case NOTEBOOK_KERNEL_RESTART_RUN_ALL:
        if (k) {
            kernel_stop(app, k);
            k->state = KERNEL_ENDED;
            snprintf(k->why, sizeof k->why, "restarting");
        }
        if (what == NOTEBOOK_KERNEL_RESTART_RUN_ALL)
            run_all(app, t);
        else
            kernel_for(app, t);
        break;
    case NOTEBOOK_KERNEL_SHUT_DOWN:
        if (k) {
            kernel_stop(app, k);
            k->state = KERNEL_ENDED;
            snprintf(k->why, sizeof k->why, "shut down");
        }
        break;
    case NOTEBOOK_KERNEL_SUBMIT_INPUT:
        submit_input(app, t);
        break;
    case NOTEBOOK_KERNEL_VIEW_AS_TABLE: {
        if (!k || (k->state != KERNEL_IDLE && k->state != KERNEL_BUSY)) {
            app_set_status(app, "Run a cell first: the notebook has no kernel to ask");
            break;
        }
        // The name the cursor is on, or one that is asked for.
        ArenaMark scratch = scratch_begin(NULL);
        Str name = notebook_name_at_cursor(app, scratch.arena);
        if (name.len)
            data_view_open(app, false, t->od, name);
        else
            picker_open(app, PICK_INPUT, "Name of a DataFrame, an array or a list to view",
                        table_answer);
        scratch_end(scratch);
        break;
    }
    default:
        break;
    }
    app->dirty = true;
}
