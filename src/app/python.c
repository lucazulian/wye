// The project's Python: which interpreter it uses (workspace/python_env.h), found again when
// the files that say it change, shown in the status bar for Python files and chosen from a
// list. Everything that runs Python asks here: the language server, the tests of the gutter,
// the debugger, terminals and tasks. Until the folder is trusted the answer is python3 from
// PATH, and the status bar names what waits.
#include "app/database.h"

#include "collab/remote.h"
#include "platform/process.h"
#include "workspace/python_env.h"
#include "workspace/python_packages.h"
#include "workspace/tasks.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The files whose change means detecting again, from the project's folder.
static const char *const k_watched[] = {".venv/pyvenv.cfg", "venv/pyvenv.cfg", "env/pyvenv.cfg",
                                        "pyproject.toml",   ".python-version", "environment.yml",
                                        "poetry.lock",      "uv.lock"};

#define OPTIONS_MAX 24

struct Python {
    PythonEnv env;
    u32 serial; // of the last detection started; the answers of older ones are dropped
    bool trust_asked;
    bool said_bad_setting;
    i64 stamps[ARRAY_LEN(k_watched)];
    PythonEnv options[OPTIONS_MAX]; // what the open picker lists, after "detect"
    u32 option_count;
    bool notice_asked; // whether to make an environment was asked in this window
    // The packages of the environment, as last read.
    Arena *packages_arena;
    PipPackages packages;
    u32 packages_serial;
    bool packages_loading;
    char packages_error[200];
    char pending[PIP_NAME_MAX + 1]; // the package a question is about
    // The console: what waits to be typed into it, oldest first, and how far it has got.
    Array(char *) queue;
    u32 console_asks;  // term_paste_asks when the last piece was sent
    bool console_sent; // a piece was sent to a console that pastes in brackets
    bool console_line; // the console reads line by line, and has shown its first prompt
    u64 console_enter; // when the Enter that runs a paste is due (real time), or 0
    u64 console_since; // when it was started
};

static u32 g_serial;

const PythonEnv *python_env(App *app) {
    static const PythonEnv none;
    return app->python ? &app->python->env : &none;
}

const char *python_path(App *app) {
    const PythonEnv *e = python_env(app);
    return e->python[0] ? e->python : "python3";
}

static bool trusted(App *app) {
    return !app->no_project && config_is_trusted(str_from_cstr(app->root));
}

// What detection goes by, in arena. An application test sees the same machine everywhere: no
// environment of the person's, no pyenv, and python3 where the system has it.
static void build_query(App *app, Arena *arena, PythonQuery *q) {
    bool test = app->opt.test != NULL;
    char chosen[PYTHON_PATH_CAP];
    const char *setting = python_choice_get(str_from_cstr(app->root), chosen, sizeof chosen)
                              ? chosen
                              : app->settings.python.interpreter;
    const char *virtual_env = getenv("VIRTUAL_ENV"), *home = getenv("HOME"),
               *pyenv = getenv("PYENV_ROOT");
#define KEEP(s) ((s) && *(s) ? str_cstr(arena, str_from_cstr(s)) : NULL)
    *q = (PythonQuery){
        .root = KEEP(app->root),
        .setting = KEEP(setting),
        .virtual_env = test ? NULL : KEEP(virtual_env),
        .home = test ? NULL : KEEP(home),
        .pyenv_root = test ? NULL : KEEP(pyenv),
        .path_python = test ? "/usr/bin/python3" : process_find(arena, "python3"),
        .poetry = test ? NULL : process_find(arena, "poetry"),
        .conda = test ? NULL : process_find(arena, "conda"),
        .trusted = trusted(app),
        .no_project = app->no_project,
    };
#undef KEEP
}

static void apply(App *app, const PythonEnv *env) {
    struct Python *p = app->python;
    if (env->bad_setting && !p->said_bad_setting)
        app_set_status(app, "python.interpreter: there is no Python at the path it names");
    p->said_bad_setting = env->bad_setting;
    if (python_env_same(&p->env, env)) return;
    p->env = *env;
    if (app->lsp) lsp_set_python(app->lsp, env->python);
    app->dirty = true;
}

typedef struct Detect {
    App *app;
    u32 serial;
    Arena *arena;
    PythonQuery q;
    char **remote; // a remote project: the command that asks the far side
    PythonEnv env;
    bool ok;
} Detect;

static void detect_done(void *arg) {
    Detect *d = arg;
    struct Python *p = d->app->python;
    if (p && p->serial == d->serial && d->ok) apply(d->app, &d->env);
    arena_free(d->arena);
    free(d);
}

static void detect_work(void *arg) {
    Detect *d = arg;
    if (d->remote) {
        Str out;
        d->ok = python_run_process(NULL, d->remote, d->arena, &out) &&
                python_env_read(str_trim(out), &d->env);
    } else {
        d->q.run = python_run_process;
        python_env_detect(&d->q, &d->env);
        // The answer is never the project's own unless the folder is trusted: asking it for
        // its version runs nothing that waits for trust.
        if (d->env.python[0] && !d->env.version[0] && !d->app->opt.test)
            python_env_ask_version(&d->env, python_run_process, NULL);
        d->ok = true;
    }
    pool_post_main(d->app->pool, detect_done, d);
}

static void stamp(App *app, i64 *out) {
    char path[PYTHON_PATH_CAP + 64];
    for (usize i = 0; i < ARRAY_LEN(k_watched); i++) {
        snprintf(path, sizeof path, "%s/%s", app->root, k_watched[i]);
        FileInfo info = os_file_info(path);
        out[i] = info.exists ? info.mtime_ns + (i64)info.size : -1;
    }
}

void python_refresh(App *app) {
    struct Python *p = app->python;
    if (!p) return;
    Detect *d = calloc(1, sizeof *d);
    ASSERT(d);
    d->app = app;
    d->serial = p->serial = ++g_serial;
    d->arena = arena_new(0);
    build_query(app, d->arena, &d->q);
    if (!app->no_project) stamp(app, p->stamps);
    const RemoteTarget *target = collab_remote_target(app);
    if (target) {
        // The far side's files are not here to look at: wye-host answers there.
        const RemoteSettings *rs = &app->settings.remote;
        RemoteConfig rc = {.ssh = rs->ssh, .docker = rs->docker, .host_command = rs->host_command};
        d->remote = remote_python_argv(d->arena, target, &rc, d->q.trusted,
                                       d->q.setting ? d->q.setting : "");
    } else {
        // What the files alone say is known at once; poetry, conda and the version follow.
        PythonEnv now;
        python_env_detect(&d->q, &now);
        if (!now.version[0] && !strcmp(now.python, p->env.python))
            memcpy(now.version, p->env.version, sizeof now.version);
        apply(app, &now);
    }
    pool_submit_named(app->pool, "Python", detect_work, d);
}

void python_disk_changed(App *app) {
    struct Python *p = app->python;
    if (!p || app->no_project) return;
    i64 now[ARRAY_LEN(k_watched)];
    stamp(app, now);
    if (memcmp(now, p->stamps, sizeof now) != 0) python_refresh(app);
}

void python_init(App *app) {
    app->python = calloc(1, sizeof *app->python);
    ASSERT(app->python);
}

static void queue_clear(struct Python *p) {
    for (usize i = 0; i < p->queue.len; i++) free(p->queue.items[i]);
    array_clear(&p->queue);
}

void python_shutdown(App *app) {
    struct Python *p = app->python;
    if (p) {
        queue_clear(p);
        array_free(&p->queue);
        array_free(&p->packages);
        if (p->packages_arena) arena_free(p->packages_arena);
    }
    free(app->python);
    app->python = NULL;
}

// --- trust ----------------------------------------------------------------------------

static void trust_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) return;
    app_trust(app, str_from_cstr(app->root));
}

bool python_ask_trust(App *app) {
    const PythonEnv *e = python_env(app);
    if (!e->held[0] || app->no_project) return false;
    char title[200];
    snprintf(title, sizeof title,
             "This project brings its own Python (%s). Run it? Do you trust its authors?", e->held);
    // "Not now" comes first: an Enter meant for the editor must not say yes.
    static const char *const choices[] = {"Not now", "Trust this folder"};
    app_ask(app, title, choices, 2, trust_answer);
    return true;
}

static bool is_python_doc(App *app, const OpenDoc *od) {
    const Language *lang = od ? app_doc_language(app, od) : NULL;
    return lang && str_eq(language_name(lang), S("python"));
}

static void notice_tick(App *app);
static void pyconsole_tick(App *app);

void python_tick(App *app) {
    struct Python *p = app->python;
    if (!p) return;
    // Asked once, when a Python file is in front and the project's environment waits.
    Tab *t = app_text_tab(app);
    if (!p->trust_asked && p->env.held[0] && !app->win->picker.open && t &&
        is_python_doc(app, t->od)) {
        p->trust_asked = true;
        python_ask_trust(app);
    }
    notice_tick(app);
    pyconsole_tick(app);
}

// --- where it is used -------------------------------------------------------------------

bool python_status_text(App *app, const OpenDoc *od, char *out, usize cap) {
    out[0] = 0;
    if (!app->python || !is_python_doc(app, od)) return false;
    python_env_label(python_env(app), out, cap);
    return true;
}

Str python_fill(App *app, Arena *arena, Str text, PythonFill how) {
    Str key = S("{python}");
    Str value = str_from_cstr(python_path(app));
    if (how == PYTHON_FILL_SHELL) {
        value = tasks_quote(arena, value);
    } else if (how == PYTHON_FILL_LABEL) {
        value = S("python");
    } else {
        // The inside of a JSON string.
        ByteBuf b = {0};
        JsonWriter w = json_writer(&b);
        json_write_str(&w, value);
        value = str_dup(arena, (Str){(const char *)b.items + 1, b.len - 2});
        array_free(&b);
    }
    for (u32 guard = 0; guard < 16; guard++) {
        usize at = str_find(text, key);
        if (at == STR_NPOS) break;
        text = str_fmt(arena, "%.*s%.*s%.*s", (int)at, text.ptr, STR_ARG(value),
                       (int)(text.len - at - key.len), text.ptr + at + key.len);
    }
    return text;
}

bool python_activation(App *app, Arena *arena, bool posix, Str *prefix, char *vars[3]) {
    *prefix = S("");
    vars[0] = NULL;
    const PythonEnv *e = python_env(app);
    if (!app->python || !app->settings.python.activate_in_terminal) return false;
    if (posix) {
        *prefix = python_env_shell_prefix(e, arena);
        return prefix->len > 0;
    }
    u32 n = python_env_vars(e, getenv("PATH"), arena, vars);
    vars[n] = NULL;
    return n > 0;
}

// --- choosing ---------------------------------------------------------------------------

static void choose_answer(App *app, const PickItem *item, Str text) {
    struct Python *p = app->python;
    Str root = str_from_cstr(app->root);
    Str typed = str_trim(text);
    bool kept;
    if (item && item->ref == 0) {
        kept = python_choice_set(root, S(""));
        if (kept) app_set_status(app, "the Python interpreter is detected again");
    } else if (item && item->ref <= p->option_count) {
        const PythonEnv *e = &p->options[item->ref - 1];
        // An environment is chosen by its folder, so that a rebuilt one is still it.
        kept = python_choice_set(root, str_from_cstr(e->env[0] ? e->env : e->python));
    } else if (typed.len && typed.len < PYTHON_PATH_CAP && typed.ptr[0] != '-') {
        kept = python_choice_set(root, typed);
    } else {
        return;
    }
    if (!kept) app_set_status(app, "the choice cannot be kept: python.json: %s", strerror(errno));
    p->said_bad_setting = false;
    python_refresh(app);
}

static void choose(App *app) {
    struct Python *p = app->python;
    if (!p) return;
    ArenaMark scratch = scratch_begin(NULL);
    PythonQuery q;
    build_query(app, scratch.arena, &q);
    // The one in use first, even when poetry or conda found it.
    p->option_count = 0;
    if (p->env.python[0]) p->options[p->option_count++] = p->env;
    PythonEnv found[OPTIONS_MAX];
    u32 n = collab_remote_target(app) ? 0 : python_env_candidates(&q, found, OPTIONS_MAX);
    for (u32 i = 0; i < n && p->option_count < OPTIONS_MAX; i++) {
        bool listed = false;
        for (u32 k = 0; k < p->option_count; k++)
            listed |= !strcmp(p->options[k].python, found[i].python);
        if (!listed) p->options[p->option_count++] = found[i];
    }
    array_clear(&app->win->picker.all);
    PickItem detect = {.label = "Detect automatically",
                       .sub = "the setting, VIRTUAL_ENV, .venv, Poetry, conda, .python-version"};
    array_push(&app->win->picker.all, detect);
    for (u32 i = 0; i < p->option_count; i++) {
        const PythonEnv *e = &p->options[i];
        PickItem item = {.ref = i + 1};
        snprintf(item.label, sizeof item.label, "%s%s%s", e->name, e->version[0] ? " " : "",
                 e->version);
        snprintf(item.sub, sizeof item.sub, "%.*s", (int)sizeof item.sub - 1, e->python);
        if (i == 0 && p->env.python[0]) snprintf(item.detail, sizeof item.detail, "in use");
        array_push(&app->win->picker.all, item);
    }
    scratch_end(scratch);
    picker_open_list(app, "Python interpreter: one of these, or a path", choose_answer);
    app->win->picker.two_lines = true;
    app->win->picker.free_text = true;
    app->win->picker.preselect = p->env.python[0] ? 1 : 0;
    snprintf(app->win->picker.create_hint, sizeof app->win->picker.create_hint, "Use this path");
}

// --- environments and packages ------------------------------------------------------------

#define PACKAGES_TITLE "Python Packages"
#define TASK_PREFIX "Python: "

static bool has_uv(App *app, Arena *arena) {
    return !app->opt.test && process_find(arena, "uv") != NULL;
}

// python3 from PATH: what a new environment is made with.
static const char *base_python(App *app, Arena *arena) {
    return app->opt.test ? "/usr/bin/python3" : process_find(arena, "python3");
}

static void run_task(App *app, const char *what, Str command) {
    char label[96];
    snprintf(label, sizeof label, TASK_PREFIX "%s", what);
    terminal_run(app, label, command, app->root, NULL);
}

static void trust_then_answer(App *app, const PickItem *item, Str text) {
    trust_answer(app, item, text);
    if (item->ref) app_set_status(app, "trusted: run the command again");
}

// Installing runs code the project chooses (a setup.py, a build backend): only in a trusted
// folder. True when the folder is not trusted yet, after asking.
static bool waits_for_trust(App *app) {
    if (app->no_project) {
        app_set_status(app, "open a folder first");
        return true;
    }
    if (trusted(app)) return false;
    static const char *const choices[] = {"Not now", "Trust this folder"};
    app_ask(app, "Installing runs code this project chooses. Do you trust its authors?", choices, 2,
            trust_then_answer);
    return true;
}

static void create_env(App *app) {
    if (app->no_project) {
        app_set_status(app, "open a folder first");
        return;
    }
    const PythonEnv *e = python_env(app);
    if (e->source == PYTHON_FROM_FOLDER || e->held[0]) {
        app_set_status(app, "the project has an environment already: %s",
                       e->held[0] ? e->held : e->name);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str command = python_cmd_create_env(scratch.arena, base_python(app, scratch.arena),
                                        has_uv(app, scratch.arena));
    if (command.len)
        run_task(app, "create environment", command);
    else
        app_set_status(app, "there is no python3 to make an environment with");
    scratch_end(scratch);
}

static void install_deps(App *app) {
    if (waits_for_trust(app)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    const char *why;
    bool requirements =
        os_file_info(str_cstr(a, str_fmt(a, "%s/requirements.txt", app->root))).exists;
    Str command = python_cmd_install_deps(a, python_env(app)->python,
                                          python_manager_detect(app->root), requirements, &why);
    if (command.len)
        run_task(app, "install dependencies", command);
    else
        app_set_status(app, "%s", why);
    scratch_end(scratch);
}

// Whether packages go through uv: in a project uv manages, where uv is installed.
static bool through_uv(App *app, Arena *arena) {
    return python_manager_detect(app->root) == PYTHON_MANAGER_UV && has_uv(app, arena);
}

static void install(App *app, Str requirements) {
    ArenaMark scratch = scratch_begin(NULL);
    Str command = python_cmd_install(scratch.arena, python_env(app)->python,
                                     through_uv(app, scratch.arena), requirements);
    if (command.len) {
        Str name = str_trim(requirements);
        run_task(app,
                 str_cstr(scratch.arena,
                          str_fmt(scratch.arena, "install %.*s", (int)MIN(name.len, 60), name.ptr)),
                 command);
    } else if (!python_env(app)->python[0]) {
        app_set_status(app, "there is no Python to install with");
    } else {
        app_set_status(app, "not a package: a name, with extras and a version if you like "
                            "(requests[socks]>=2)");
    }
    scratch_end(scratch);
}

static void install_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    if (str_trim(text).len) install(app, text);
}

static void offer_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 1) install(app, str_from_cstr(app->python->pending));
}

void python_offer_install(App *app, const char *module, const char *what_for) {
    struct Python *p = app->python;
    if (!p) return;
    snprintf(p->pending, sizeof p->pending, "%s", module);
    char title[200], yes[80];
    snprintf(title, sizeof title, "%s is not installed in %s. Install it %s?", module, p->env.name,
             what_for);
    snprintf(yes, sizeof yes, "Install %s", module);
    const char *choices[] = {"Not now", yes};
    app_ask(app, title, choices, 2, offer_answer);
}

bool python_packages_tab(const Tab *t) {
    return t && t->kind == TAB_GRID && t->grid && grid_owner(t->grid) == GRID_OWNER_PACKAGES;
}

// The package of the cursor's row in the list, when the list is in front.
static bool selected_package(App *app, Arena *arena, Str *name) {
    Tab *t = app_active_tab(app);
    return python_packages_tab(t) && grid_cursor_cell(t->grid, 0, arena, name) &&
           pip_name_ok(*name);
}

static void upgrade(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name;
    if (selected_package(app, scratch.arena, &name) && !waits_for_trust(app)) {
        Str command = python_cmd_upgrade(scratch.arena, python_env(app)->python,
                                         through_uv(app, scratch.arena), name);
        run_task(app,
                 str_cstr(scratch.arena,
                          str_fmt(scratch.arena, "upgrade %.*s", (int)MIN(name.len, 60), name.ptr)),
                 command);
    }
    scratch_end(scratch);
}

static void uninstall_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 1) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str name = str_from_cstr(app->python->pending);
    Str command = python_cmd_uninstall(scratch.arena, python_env(app)->python,
                                       through_uv(app, scratch.arena), name);
    if (command.len)
        run_task(app,
                 str_cstr(scratch.arena, str_fmt(scratch.arena, "uninstall %.*s",
                                                 (int)MIN(name.len, 60), name.ptr)),
                 command);
    scratch_end(scratch);
}

static void uninstall(App *app) {
    struct Python *p = app->python;
    ArenaMark scratch = scratch_begin(NULL);
    Str name;
    if (selected_package(app, scratch.arena, &name) && !waits_for_trust(app)) {
        snprintf(p->pending, sizeof p->pending, "%.*s", STR_ARG(name));
        char title[320], yes[PIP_NAME_MAX + 16];
        snprintf(title, sizeof title, "Uninstall %s from %s?", p->pending, p->env.name);
        snprintf(yes, sizeof yes, "Uninstall %.60s", p->pending);
        // "Keep" comes first: an Enter meant for the list must not remove anything.
        const char *choices[] = {"Keep", yes};
        app_ask(app, title, choices, 2, uninstall_answer);
    }
    scratch_end(scratch);
}

// The list read in the background: pip takes its time, and asks the network for what is new.
typedef struct ListJob {
    App *app;
    u32 serial;
    char *command;
    char *out;
    usize len;
    bool ran;
} ListJob;

#define LIST_BYTES MB(4)

static void show_packages(App *app, Grid *g) {
    struct Python *p = app->python;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const Str names[4] = {
        {"Package", 7}, {"Version", 7}, {"Latest", 6}, {"Editable in", 11}};
    grid_data_begin(g, names, NULL, 4);
    if (p->packages_error[0]) {
        grid_data_error(g, p->packages_error);
    } else {
        Str *cells = arena_alloc_n(a, Str, MAX(p->packages.len, 1) * 4);
        for (usize i = 0; i < p->packages.len; i++) {
            const PipPackage *k = &p->packages.items[i];
            cells[i * 4] = k->name;
            cells[i * 4 + 1] = k->version;
            cells[i * 4 + 2] = k->latest;
            cells[i * 4 + 3] = k->location;
        }
        grid_data_rows(app, g, cells, NULL, (u32)p->packages.len);
        char tag[64];
        snprintf(tag, sizeof tag, "%zu packages, %u to upgrade", p->packages.len,
                 pip_outdated_count(&p->packages));
        grid_data_end(g, tag, false);
    }
    scratch_end(scratch);
    app->dirty = true;
}

static Grid *packages_grid(App *app) {
    for (usize i = 0; app->win->dock && i < app->win->dock->tabs.len; i++) {
        Tab *t = app->win->dock->tabs.items[i];
        if (t->kind == TAB_GRID && t->grid && grid_owner(t->grid) == GRID_OWNER_PACKAGES)
            return t->grid;
    }
    return NULL;
}

static void list_done(void *arg) {
    ListJob *j = arg;
    struct Python *p = j->app->python;
    if (p && p->packages_serial == j->serial) {
        p->packages_loading = false;
        array_clear(&p->packages);
        if (p->packages_arena) arena_free(p->packages_arena);
        p->packages_arena = arena_new(0);
        Str installed, outdated;
        pip_list_split((Str){j->out, j->len}, &installed, &outdated);
        p->packages_error[0] = 0;
        if (!j->ran || !pip_list_parse(installed, p->packages_arena, &p->packages)) {
            array_clear(&p->packages);
            snprintf(p->packages_error, sizeof p->packages_error,
                     "pip did not answer with a list of packages: is pip installed in %s?",
                     p->env.name);
        } else {
            // What is new is asked of the network: without an answer the list stands as it is.
            pip_list_outdated(outdated, p->packages_arena, &p->packages);
            pip_list_sort(&p->packages);
        }
        Grid *g = packages_grid(j->app);
        if (g) show_packages(j->app, g);
    }
    free(j->command);
    free(j->out);
    free(j);
}

static void list_work(void *arg) {
    ListJob *j = arg;
    char *argv[] = {"/bin/sh", "-c", j->command, NULL};
    char err[256];
    // The second list may fail (no network) after the first was printed: what was printed
    // counts, not the exit status.
    j->ran = process_capture(argv, j->out, LIST_BYTES, &j->len, err, sizeof err, 120000) >= 0 ||
             j->len > 0;
    pool_post_main(j->app->pool, list_done, j);
}

void python_packages_reload(App *app) {
    struct Python *p = app->python;
    if (!p) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str command = python_cmd_list(scratch.arena, p->env.python);
    if (!command.len) {
        snprintf(p->packages_error, sizeof p->packages_error, "there is no Python to ask");
        array_clear(&p->packages);
        Grid *g = packages_grid(app);
        if (g) show_packages(app, g);
    } else {
        ListJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->app = app;
        j->serial = p->packages_serial = ++g_serial;
        j->command = strdup(str_cstr(scratch.arena, command));
        j->out = malloc(LIST_BYTES);
        ASSERT(j->command && j->out);
        p->packages_loading = true;
        pool_submit_named(app->pool, "Python", list_work, j);
    }
    scratch_end(scratch);
}

Str python_packages_text(App *app, Arena *arena) {
    struct Python *p = app->python;
    if (!p) return S("");
    if (p->packages_loading) return S("loading");
    if (p->packages_error[0]) return str_dup(arena, str_from_cstr(p->packages_error));
    Str out = S("");
    for (usize i = 0; i < p->packages.len; i++) {
        const PipPackage *k = &p->packages.items[i];
        out = str_fmt(arena, "%.*s%s%.*s %.*s%s%.*s", STR_ARG(out), i ? "; " : "", STR_ARG(k->name),
                      STR_ARG(k->version), k->latest.len ? " -> " : "", STR_ARG(k->latest));
    }
    return out;
}

void python_task_ended(App *app, const char *label, int code) {
    UNUSED(code);
    if (!app->python || strncmp(label, TASK_PREFIX, strlen(TASK_PREFIX)) != 0) return;
    // A new environment, or other packages in it.
    python_refresh(app);
    if (packages_grid(app)) python_packages_reload(app);
}

// A project that says what it depends on and has no environment: asked once, and never again
// for this project when the answer is so.
static void notice_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 1) create_env(app);
    if (item->ref == 2) {
        ArenaMark scratch = scratch_begin(NULL);
        if (!python_choice_set(str_fmt(scratch.arena, "%s\nnotice", app->root), S("off")))
            app_set_status(app, "the answer cannot be kept: python.json: %s", strerror(errno));
        scratch_end(scratch);
    }
}

static void notice_tick(App *app) {
    struct Python *p = app->python;
    Tab *t = app_text_tab(app);
    if (p->notice_asked || app->no_project || app->win->picker.open || !t ||
        !is_python_doc(app, t->od))
        return;
    const PythonEnv *e = &p->env;
    if (e->source != PYTHON_FROM_PATH || e->held[0] || collab_remote_target(app)) return;
    p->notice_asked = true;
    PythonManager m = python_manager_detect(app->root);
    if (m != PYTHON_MANAGER_PIP && m != PYTHON_MANAGER_UV) return;
    ArenaMark scratch = scratch_begin(NULL);
    char off[8];
    bool silenced =
        python_choice_get(str_fmt(scratch.arena, "%s\nnotice", app->root), off, sizeof off);
    scratch_end(scratch);
    if (silenced) return;
    static const char *const choices[] = {"Not now", "Create Environment",
                                          "Do not ask again for this project"};
    app_ask(app, "This project says what it depends on and has no Python environment. Create one?",
            choices, 3, notice_answer);
}

// --- cells and the console -----------------------------------------------------------------

#define CONSOLE_LABEL "Python Console"
// How long a console that shows no prompt of a known kind is waited for.
#define CONSOLE_PATIENCE_NS 3000000000ull
// How long after a paste its Enter is sent: the interpreter has read the paste by then, and
// takes the Enter for the key and not for a line of what was pasted.
#define CONSOLE_ENTER_NS 150000000ull

// The console's tab, started when there is none. The file being edited keeps the keyboard.
static Tab *pyconsole_open(App *app) {
    struct Python *p = app->python;
    Tab *t = terminal_labelled(app, CONSOLE_LABEL);
    Pane *pane = app->win->active_pane;
    u32 active = pane ? pane->active : 0;
    u8 focus = app->win->focus;
    if (!t) {
        ArenaMark scratch = scratch_begin(NULL);
        // IPython when the environment has it: its prompt takes a cell as one paste.
        bool ipython =
            !collab_remote_target(app) && python_env_has_module(python_env(app), "IPython") == 1;
        Str command =
            python_fill(app, scratch.arena, ipython ? S("{python} -m IPython") : S("{python}"),
                        PYTHON_FILL_SHELL);
        t = terminal_run(app, CONSOLE_LABEL, command, app->no_project ? NULL : app->root, NULL);
        scratch_end(scratch);
        p->console_sent = p->console_line = false;
        p->console_asks = 0;
        p->console_enter = 0;
        p->console_since = app->now_ns;
    }
    // Shown in the dock, without taking the place of the file.
    Pane *d = app->win->dock;
    for (usize i = 0; i < d->tabs.len; i++)
        if (d->tabs.items[i] == t) d->active = (u32)i;
    app->win->dock_visible = true;
    if (pane && pane != d) {
        app_activate(app, pane, active);
        app->win->focus = focus;
    }
    app->dirty = true;
    return t;
}

static void pyconsole_run(App *app, Str code) {
    struct Python *p = app->python;
    if (!code.len) return;
    pyconsole_open(app);
    char *copy = malloc(code.len + 1);
    ASSERT(copy);
    memcpy(copy, code.ptr, code.len);
    copy[code.len] = 0;
    array_push(&p->queue, copy);
}

// The last line of a screen that has something on it.
static Str last_line(Str screen) {
    while (screen.len && screen.ptr[screen.len - 1] && strchr(" \r\n", screen.ptr[screen.len - 1]))
        screen.len--;
    usize at = screen.len;
    while (at && screen.ptr[at - 1] != '\n') at--;
    return str_sub(screen, at, screen.len);
}

// Types what waits into the console, a piece at a time for a console that says when it is
// reading again (it asks for bracketed paste at every prompt), and all of it for one that
// reads line by line, whose terminal keeps what it has not read yet.
static void pyconsole_tick(App *app) {
    struct Python *p = app->python;
    if (!p->queue.len && !p->console_enter) return;
    Tab *t = terminal_labelled(app, CONSOLE_LABEL);
    if (!t) {
        queue_clear(p); // closed, or the interpreter has ended
        p->console_enter = 0;
        return;
    }
    if (p->console_enter) {
        // Nothing else is typed between a paste and its Enter.
        app->dirty = true;
        if (os_now_ns() < p->console_enter) return;
        p->console_enter = 0;
        terminal_text(t, S(CELL_PASTE_ENTER));
        return;
    }
    u32 asks;
    bool bracketed = terminal_bracketed(t, &asks);
    ArenaMark scratch = scratch_begin(NULL);
    if (asks && !p->console_line) {
        // Reading again once it has asked since the last piece.
        if (bracketed && (!p->console_sent || asks != p->console_asks)) {
            char *code = p->queue.items[0];
            array_remove(&p->queue, 0);
            terminal_text(t, cell_paste(scratch.arena, str_from_cstr(code), true));
            free(code);
            p->console_sent = true;
            p->console_asks = asks;
            p->console_enter = os_now_ns() + CONSOLE_ENTER_NS;
        }
    } else {
        if (!p->console_line) {
            Str line = last_line(terminal_screen_text(t, scratch.arena));
            p->console_line =
                str_eq(line, S(">>>")) || app->now_ns - p->console_since > CONSOLE_PATIENCE_NS;
        }
        while (p->console_line && p->queue.len) {
            char *code = p->queue.items[0];
            array_remove(&p->queue, 0);
            terminal_text(t, cell_paste(scratch.arena, str_from_cstr(code), false));
            free(code);
        }
    }
    scratch_end(scratch);
    if (p->queue.len) app->dirty = true;
}

static Tab *python_tab(App *app) {
    Tab *t = app_text_tab(app);
    return t && t->od && !t->od->multi && is_python_doc(app, t->od) ? t : NULL;
}

bool python_has_cells(App *app, const Tab *t) {
    if (!t || t->kind != TAB_TEXT || !is_python_doc(app, t->od)) return false;
    const CodeCells *cells = cells_of(t->od);
    return cells && cells->len;
}

// The cells of a file as its text is now.
static const CodeCells *cells_now(Tab *t) {
    syntax_parse_now(t->od->syntax);
    return cells_of(t->od);
}

static void move_to(App *app, Tab *t, u32 offset) {
    editor_set_cursor(t->ed, offset);
    t->view.seen_revision = 0;
    app->dirty = true;
}

// Runs the selection when there is one, else the cell the cursor is in, else (a file
// without cells) the line it is on. With advance the cursor then goes to what comes next.
static void run_cell(App *app, bool advance) {
    Tab *t = python_tab(app);
    if (!t) {
        app_set_status(app, "Cells are run in a Python file");
        return;
    }
    const Rope *rope = buf_text(t->od->doc->buf);
    const CodeCells *cells = cells_now(t);
    SelRange sel = editor_primary(t->ed);
    CodeCell piece = {0};
    u32 next = UINT32_MAX;
    if (sel.end > sel.start) {
        piece.body = sel.start;
        piece.end = sel.end;
    } else if (cells && cells->len) {
        u32 at = cells_find(cells->items, cells->len, sel_head(sel));
        piece = cells->items[at];
        next = at + 1 < cells->len ? cells->items[at + 1].body : rope_len(rope);
    } else {
        u32 row = rope_offset_to_point(rope, sel_head(sel)).row;
        piece.body = rope_line_start(rope, row);
        piece.end = rope_line_end(rope, row);
        next = row + 1 < rope_line_count(rope) ? rope_line_start(rope, row + 1) : piece.end;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str code = cell_code(rope, &piece, scratch.arena);
    if (code.len)
        pyconsole_run(app, code);
    else
        app_set_status(app, piece.markdown ? "A Markdown cell is not run" : "Nothing to run here");
    scratch_end(scratch);
    if (advance && next != UINT32_MAX) move_to(app, t, next);
}

static void run_all_cells(App *app) {
    Tab *t = python_tab(app);
    if (!t) {
        app_set_status(app, "Cells are run in a Python file");
        return;
    }
    const Rope *rope = buf_text(t->od->doc->buf);
    const CodeCells *cells = cells_now(t);
    ArenaMark scratch = scratch_begin(NULL);
    u32 ran = 0;
    for (usize i = 0; cells && i < cells->len; i++) {
        Str code = cell_code(rope, &cells->items[i], scratch.arena);
        if (!code.len) continue;
        pyconsole_run(app, code);
        ran++;
    }
    // A file without cells is one.
    if (!cells || !cells->len) {
        CodeCell whole = {.end = rope_len(rope)};
        Str code = cell_code(rope, &whole, scratch.arena);
        if (code.len) pyconsole_run(app, code);
        ran += code.len > 0;
    }
    scratch_end(scratch);
    if (!ran) app_set_status(app, "Nothing to run here");
}

void python_run_cell_at(App *app, Tab *t, u32 row) {
    if (!app->python || !t || t->kind != TAB_TEXT) return;
    const Rope *rope = buf_text(t->od->doc->buf);
    const CodeCells *cells = cells_now(t);
    for (usize i = 0; cells && i < cells->len; i++) {
        const CodeCell *c = &cells->items[i];
        if (!c->marked || c->row != row) continue;
        ArenaMark scratch = scratch_begin(NULL);
        Str code = cell_code(rope, c, scratch.arena);
        if (code.len)
            pyconsole_run(app, code);
        else
            app_set_status(app, c->markdown ? "A Markdown cell is not run" : "Nothing to run here");
        scratch_end(scratch);
        return;
    }
}

static void restart_console(App *app) {
    struct Python *p = app->python;
    queue_clear(p);
    p->console_enter = 0;
    Pane *d = app->win->dock;
    Tab *t = terminal_labelled(app, CONSOLE_LABEL);
    for (usize i = 0; t && i < d->tabs.len; i++) {
        if (d->tabs.items[i] != t) continue;
        Pane *pane = app->win->active_pane;
        u32 active = pane ? pane->active : 0;
        app_close_tab(app, d, (u32)i, true);
        if (pane && pane != d) app_activate(app, pane, active);
        break;
    }
    pyconsole_open(app);
}

Str python_console_text(App *app, Arena *arena) {
    Tab *t = app->python ? terminal_labelled(app, CONSOLE_LABEL) : NULL;
    return t ? terminal_screen_text(t, arena) : S("");
}

Str python_cells_text(App *app, Arena *arena) {
    Tab *t = python_tab(app);
    const CodeCells *cells = t ? cells_of(t->od) : NULL;
    Str all = S("");
    for (usize i = 0; cells && i < cells->len; i++) {
        const CodeCell *c = &cells->items[i];
        all = str_fmt(arena, "%.*s%s%u%s%s%.*s", STR_ARG(all), all.len ? "; " : "",
                      c->marked ? c->row + 1 : 0, c->markdown ? " [markdown]" : "",
                      c->title.len ? " " : "", STR_ARG(c->title));
    }
    return all;
}

bool python_enabled(App *app, const char *action) {
    if (!app->python) return false;
    if (!strcmp(action, "python-run-cell") || !strcmp(action, "python-run-cell-and-advance") ||
        !strcmp(action, "python-run-all-cells"))
        return python_tab(app) != NULL;
    if (!strcmp(action, "python-upgrade-package") || !strcmp(action, "python-uninstall-package")) {
        ArenaMark scratch = scratch_begin(NULL);
        Str name;
        bool ok = selected_package(app, scratch.arena, &name);
        scratch_end(scratch);
        return ok;
    }
    if (!strcmp(action, "python-create-environment") ||
        !strcmp(action, "python-install-dependencies"))
        return !app->no_project;
    return true;
}

void act_python(App *app, int what, int b) {
    UNUSED(b);
    if (what == PYTHON_CHOOSE) {
        choose(app);
    } else if (what == PYTHON_REFRESH && app->python) {
        app->python->said_bad_setting = false;
        python_refresh(app);
        char label[160];
        python_env_label(python_env(app), label, sizeof label);
        app_set_status(app, "Python: %s", label);
    } else if (what == PYTHON_CREATE_ENV) {
        create_env(app);
    } else if (what == PYTHON_INSTALL_DEPS) {
        install_deps(app);
    } else if (what == PYTHON_INSTALL_PACKAGE) {
        if (!waits_for_trust(app))
            picker_open(app, PICK_INPUT, "Package to install: a name, or name==version",
                        install_answer);
    } else if (what == PYTHON_SHOW_PACKAGES && app->python) {
        Tab *t = grid_data_tab(app, PACKAGES_TITLE, GRID_OWNER_PACKAGES);
        app->win->dock_visible = true;
        show_packages(app, t->grid);
        python_packages_reload(app);
    } else if (what == PYTHON_RUN_CELL && app->python) {
        run_cell(app, false);
    } else if (what == PYTHON_RUN_CELL_ADVANCE && app->python) {
        run_cell(app, true);
    } else if (what == PYTHON_RUN_ALL_CELLS && app->python) {
        run_all_cells(app);
    } else if (what == PYTHON_RESTART_CONSOLE && app->python) {
        restart_console(app);
    } else if (what == PYTHON_UPGRADE_PACKAGE) {
        upgrade(app);
    } else if (what == PYTHON_UNINSTALL_PACKAGE) {
        uninstall(app);
    }
}
