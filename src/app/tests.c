// What a ▶ in the gutter runs or debugs, and what a test run reports.
//
// A runnable whose query says what its run reports (run.results) runs as a watched terminal
// tab: its commands get a file of their own for {junit}, and when the shell ends, the reports
// (those files, or the text the terminal shows) are read with workspace/test_results. The last
// run is kept: the gutter colors its tests, its failures open as excerpts, and it can be run
// again, whole or only what failed.
#include "app/app.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/js_test.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

typedef Array(char *) CStrings;
typedef Array(ViewRun) ViewRuns;

struct Tests {
    u32 serial; // of the last run; 0 before any
    bool running;
    TestFormat format;
    char label[160];
    char cwd[1024];
    CStrings commands; // the last run's, {junit} not filled
    CStrings files;    // the files its runnables are in
    CStrings junit;    // the reports it writes
    CStrings coverage; // the coverage reports it writes, with Run with Coverage
    Arena *arena;      // the results and their strings
    TestResults results;
    u32 passed, failed, skipped;
};

static void strings_clear(CStrings *s) {
    for (usize i = 0; i < s->len; i++) free(s->items[i]);
    array_clear(s);
}

static void strings_add(CStrings *s, const char *v) {
    for (usize i = 0; i < s->len; i++)
        if (!strcmp(s->items[i], v)) return;
    char *copy = strdup(v);
    ASSERT(copy);
    array_push(s, copy);
}

// Reports never read (a run closed early, or replaced) are removed.
static void drop_reports(struct Tests *t) {
    for (usize i = 0; i < t->junit.len; i++) os_remove_file(t->junit.items[i]);
    strings_clear(&t->junit);
    for (usize i = 0; i < t->coverage.len; i++) os_remove_file(t->coverage.items[i]);
    strings_clear(&t->coverage);
}

static void clear_results(struct Tests *t) {
    array_clear(&t->results);
    if (t->arena) arena_free(t->arena);
    t->arena = arena_new(0);
    t->passed = t->failed = t->skipped = 0;
}

void tests_init(App *app) {
    struct Tests *t = calloc(1, sizeof *t);
    ASSERT(t);
    t->arena = arena_new(0);
    app->tests = t;
}

void tests_shutdown(App *app) {
    struct Tests *t = app->tests;
    if (!t) return;
    drop_reports(t);
    strings_clear(&t->commands);
    strings_clear(&t->files);
    array_free(&t->commands);
    array_free(&t->files);
    array_free(&t->junit);
    array_free(&t->coverage);
    array_free(&t->results);
    arena_free(t->arena);
    free(t);
    app->tests = NULL;
}

// --- marks --------------------------------------------------------------------------------

static bool in_run(const struct Tests *t, const char *path) {
    for (usize i = 0; i < t->files.len; i++)
        if (!strcmp(t->files.items[i], path)) return true;
    return false;
}

TestMark tests_mark(const OpenDoc *od, const ViewRun *run) {
    struct Tests *t = od->app ? od->app->tests : NULL;
    const char *path = od->path;
    if (!t || !run || !path || t->running || run->results != t->format || !in_run(t, path))
        return TEST_MARK_NONE;
    bool any = false, passed = false;
    Str name = str_from_cstr(run->name), parent = str_from_cstr(run->parent);
    for (usize i = 0; i < t->results.len; i++) {
        const TestResult *r = &t->results.items[i];
        if (!test_result_is(r, name, parent)) continue;
        if (r->status == TEST_FAILED) return TEST_MARK_FAILED;
        any = true;
        passed |= r->status == TEST_PASSED;
    }
    return !any ? TEST_MARK_NONE : passed ? TEST_MARK_PASSED : TEST_MARK_SKIPPED;
}

// --- running ------------------------------------------------------------------------------

// `text` with its first `key` replaced by `value`.
static Str replace_once(Arena *arena, Str text, Str key, Str value) {
    usize at = str_find(text, key);
    if (at == STR_NPOS) return text;
    return str_fmt(arena, "%.*s%.*s%.*s", (int)at, text.ptr, STR_ARG(value),
                   (int)(text.len - at - key.len), text.ptr + at + key.len);
}

// A runnable's command as a run keeps it: {jstest} becomes the runner of the file's package
// and the folder it runs from (workspace/js_test.h); `label` gets the runner's name and the
// file's instead.
// False, with the status bar saying why, when the file's package names no runner.
static bool command_for(App *app, const char *command, const char *path, Arena *arena, Str *out,
                        Str *label) {
    *out = str_from_cstr(command);
    if (label) *label = *out;
    if (str_find(*out, S("{jstest}")) == STR_NPOS) return true;
    Str dir;
    JsRunner runner = js_test_find(arena, path, app->root, &dir);
    if (!runner) {
        app_set_status(app, "no package.json above %s names jest or vitest", path);
        return false;
    }
    *out = replace_once(arena, *out, S("{jstest}"),
                        js_test_command(arena, runner, dir, str_from_cstr(path)));
    if (label) {
        const char *slash = strrchr(path, '/');
        Str shown = str_fmt(arena, "%s %s", runner == JS_RUNNER_VITEST ? "vitest" : "jest",
                            slash ? slash + 1 : path);
        *label = replace_once(arena, *label, S("{jstest}"), shown);
    }
    return true;
}

// A path for a report that does not exist yet: made, so no one else takes it, then emptied.
static bool report_path(char *out, usize cap) {
    const char *tmp = getenv("TMPDIR");
    snprintf(out, cap, "%s/wye-tests-XXXXXX", tmp && *tmp == '/' ? tmp : "/tmp");
    // A doubled slash from TMPDIR's own is harmless, but tidier without.
    for (char *p = strstr(out, "//"); p; p = strstr(out, "//")) memmove(p, p + 1, strlen(p));
    return os_temp_file(out);
}

// Starts the run the state describes: its commands one after the other in one terminal tab.
static void start(App *app) {
    struct Tests *t = app->tests;
    drop_reports(t);
    clear_results(t);
    ArenaMark scratch = scratch_begin(NULL);
    Str all = S("");
    for (usize i = 0; i < t->commands.len; i++) {
        // The interpreter is the one of now, also for a run asked again.
        Str cmd =
            python_fill(app, scratch.arena, str_from_cstr(t->commands.items[i]), PYTHON_FILL_SHELL);
        usize at = str_find(cmd, S("{junit}"));
        if (at != STR_NPOS) {
            char path[1024];
            if (!report_path(path, sizeof path)) {
                app_set_status(app, "cannot make a file for the test report: %s", strerror(errno));
                scratch_end(scratch);
                return;
            }
            strings_add(&t->junit, path);
            cmd = str_fmt(scratch.arena, "%.*s'%s'%.*s", (int)at, cmd.ptr, path,
                          (int)(cmd.len - at - 7), cmd.ptr + at + 7);
        }
        // The same for the report of the coverage tool, read when the run ends.
        at = str_find(cmd, S("{coverage}"));
        if (at != STR_NPOS) {
            char path[1024];
            if (!report_path(path, sizeof path)) {
                app_set_status(app, "cannot make a file for the coverage report: %s",
                               strerror(errno));
                scratch_end(scratch);
                return;
            }
            strings_add(&t->coverage, path);
            cmd = str_fmt(scratch.arena, "%.*s'%s'%.*s", (int)at, cmd.ptr, path,
                          (int)(cmd.len - at - 10), cmd.ptr + at + 10);
        }
        all = all.len ? str_fmt(scratch.arena, "%.*s; %.*s", STR_ARG(all), STR_ARG(cmd)) : cmd;
    }
    t->serial++;
    t->running = true;
    // The run shows in the dock, but the keyboard stays where the test was chosen.
    Pane *was = app->win->active_pane;
    u32 shown = was ? was->active : 0;
    Tab *tab = terminal_run(app, t->label, all, t->cwd, NULL);
    terminal_watch(tab, t->serial);
    if (was && was != app->win->dock) {
        app_activate(app, was, shown);
        app->win->focus = FOCUS_EDITOR;
    }
    app_set_status(app, "running tests: %s", t->label);
    scratch_end(scratch);
    app->dirty = true;
}

static void set_run(struct Tests *t, const char *label, const char *cwd, TestFormat format) {
    strings_clear(&t->commands);
    strings_clear(&t->files);
    snprintf(t->label, sizeof t->label, "%.150s", label);
    snprintf(t->cwd, sizeof t->cwd, "%s", cwd);
    t->format = format;
}

static void dir_of(const char *path, char *out, usize cap) {
    snprintf(out, cap, "%s", path);
    char *slash = strrchr(out, '/');
    if (slash && slash != out) *slash = 0;
}

void tests_run(App *app, const char *path, const ViewRun *run, bool coverage) {
    struct Tests *t = app->tests;
    if (coverage && (!t || !run->coverage[0])) {
        app_set_status(app, "%s has no command that measures coverage",
                       run->name[0] ? run->name : "this line");
        return;
    }
    char dir[1024];
    dir_of(path, dir, sizeof dir);
    // What a person reads says "python"; what runs is the project's interpreter.
    ArenaMark scratch = scratch_begin(NULL);
    Str command, label;
    if (!command_for(app, coverage ? run->coverage : run->command, path, scratch.arena, &command,
                     &label)) {
        scratch_end(scratch);
        return;
    }
    char shown[sizeof run->command];
    Str readable = python_fill(app, scratch.arena, label, PYTHON_FILL_LABEL);
    snprintf(shown, sizeof shown, "%.*s", (int)MIN(readable.len, sizeof shown - 1), readable.ptr);
    char mark[160];
    snprintf(mark, sizeof mark, "Test run: %.140s", run->name[0] ? run->name : shown);
    localhist_label(app, mark);
    // What reports nothing runs as it always did, in a tab named by its command.
    if (!t || (run->results == TEST_FORMAT_NONE && !coverage)) {
        char tab_label[160];
        snprintf(tab_label, sizeof tab_label, "%.150s", shown);
        terminal_run(app, tab_label, python_fill(app, scratch.arena, command, PYTHON_FILL_SHELL),
                     dir, NULL);
        scratch_end(scratch);
        return;
    }
    set_run(t, shown, dir, (TestFormat)run->results);
    strings_add(&t->commands, str_cstr(scratch.arena, command));
    strings_add(&t->files, path);
    scratch_end(scratch);
    start(app);
}

void tests_debug(App *app, const char *path, const ViewRun *run) {
    UNUSED(path);
    if (!run->debug[0]) {
        app_set_status(app, "%s cannot be debugged from here: Run > Edit Debug Configurations",
                       run->name);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    debug_start_json(app,
                     python_fill(app, scratch.arena, str_from_cstr(run->debug), PYTHON_FILL_JSON));
    scratch_end(scratch);
}

// --- results ------------------------------------------------------------------------------

Str tests_summary(App *app, Arena *arena) {
    struct Tests *t = app->tests;
    if (!t || !t->serial) return S("none");
    if (t->running) return S("running");
    return str_fmt(arena, "%u passed, %u failed, %u skipped", t->passed, t->failed, t->skipped);
}

// Every runnable of a file of the run, as its document's syntax tree has them now.
static void file_runs(App *app, const char *path, Arena *arena, ViewRuns *out) {
    OpenDoc *od = app_find_doc(app, path);
    if (!od || !od->syntax) return;
    syntax_parse_now(od->syntax);
    Runnables found = {0};
    syntax_runnables(od->syntax, arena, &found);
    for (usize i = 0; i < found.len; i++) {
        ViewRun v;
        eview_fill_run(&found.items[i], path, &v);
        array_push(out, v);
    }
    array_free(&found);
}

// Where a result's test is: the place its runner names when that file exists, else its
// runnable's row. False when neither is known.
static bool locate(App *app, const TestResult *r, Arena *arena, Str *path, u32 *row) {
    struct Tests *t = app->tests;
    if (r->file.len && r->line) {
        Str bases[2] = {str_from_cstr(t->cwd), str_from_cstr(app->root)};
        for (int i = 0; i < 2; i++) {
            Str p = r->file.ptr[0] == '/'
                        ? r->file
                        : str_fmt(arena, "%.*s/%.*s", STR_ARG(bases[i]), STR_ARG(r->file));
            if (os_file_info(str_cstr(arena, p)).exists) {
                *path = p;
                *row = r->line - 1;
                return true;
            }
        }
    }
    for (usize f = 0; f < t->files.len; f++) {
        ViewRuns runs = {0};
        file_runs(app, t->files.items[f], arena, &runs);
        bool found = false;
        for (usize i = 0; i < runs.len && !found; i++) {
            if (!test_result_is_exactly(r, str_from_cstr(runs.items[i].name),
                                        str_from_cstr(runs.items[i].parent)))
                continue;
            *path = str_from_cstr(t->files.items[f]);
            *row = runs.items[i].row;
            found = true;
        }
        array_free(&runs);
        if (found) return true;
    }
    return false;
}

// The failures of the last run as excerpts of their files, each with its message.
static u32 show_failures(App *app) {
    struct Tests *t = app->tests;
    ArenaMark scratch = scratch_begin(NULL);
    Array(MultiPlace) places = {0};
    for (usize i = 0; i < t->results.len && places.len < 500; i++) {
        const TestResult *r = &t->results.items[i];
        Str path;
        u32 row;
        if (r->status != TEST_FAILED || !locate(app, r, scratch.arena, &path, &row)) continue;
        Str first = r->message;
        usize nl = str_find_char(first, '\n');
        if (nl != STR_NPOS) first.len = nl;
        MultiPlace p = {path,
                        {row, 0, true},
                        {row, 0, true},
                        str_fmt(scratch.arena, "%.*s: %.*s", STR_ARG(r->name),
                                STR_ARG(first.len ? first : S("failed")))};
        array_push(&places, p);
    }
    u32 files =
        places.len ? multi_show_places(app, "Test Failures", places.items, (u32)places.len) : 0;
    array_free(&places);
    scratch_end(scratch);
    return files;
}

void tests_finished(App *app, bool closed, u32 serial, int code, Str output) {
    struct Tests *t = app->tests;
    if (!t || serial != t->serial || !t->running) return;
    t->running = false;
    if (closed) { // the tab was closed before the run ended
        drop_reports(t);
        return;
    }
    // The coverage reports are read in the background, and removed once read. One report
    // stands for the run: of several commands, the last one's.
    for (usize i = 0; i < t->coverage.len; i++) {
        if (i + 1 == t->coverage.len && os_file_info(t->coverage.items[i]).size > 0)
            coverage_load_run(app, t->coverage.items[i]);
        else
            os_remove_file(t->coverage.items[i]);
    }
    strings_clear(&t->coverage);
    if (test_format_in_file(t->format)) {
        for (usize i = 0; i < t->junit.len; i++) {
            Str report;
            const char *path = t->junit.items[i];
            if (os_file_info(path).size < MB(64) && os_read_file(t->arena, path, &report))
                test_results_read(t->format, report, t->arena, &t->results);
        }
    } else {
        test_results_read(t->format, str_dup(t->arena, output), t->arena, &t->results);
    }
    drop_reports(t);
    for (usize i = 0; i < t->results.len; i++) {
        TestStatus s = t->results.items[i].status;
        t->passed += s == TEST_PASSED;
        t->failed += s == TEST_FAILED;
        t->skipped += s == TEST_SKIPPED;
    }
    if (!t->results.len)
        app_set_status_as(app, ANNOUNCE_TASKS, "tests: no results (exit code %d)", code);
    else
        app_set_status_as(app, ANNOUNCE_TASKS, "tests: %u passed, %u failed, %u skipped", t->passed,
                          t->failed, t->skipped);
    if (t->failed) show_failures(app);
    app->dirty = true;
}

// --- actions ------------------------------------------------------------------------------

static const ViewRun *run_here(App *app, Tab **tab_out) {
    Tab *tab = app_text_tab(app);
    if (!tab || !tab->od->path || tab->od->multi) return NULL;
    u32 row = rope_offset_to_point(buf_text(tab->od->doc->buf), editor_primary(tab->ed).start).row;
    *tab_out = tab;
    return eview_run_on_row(&tab->view, row);
}

// The runnables of the last run's files that stand for one of its failed tests.
static void failed_again(App *app) {
    struct Tests *t = app->tests;
    if (!t->failed) {
        app_set_status(app, "no test failed in the last run");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    CStrings commands = {0};
    for (usize f = 0; f < t->files.len; f++) {
        ViewRuns runs = {0};
        file_runs(app, t->files.items[f], scratch.arena, &runs);
        for (usize i = 0; i < runs.len; i++) {
            const ViewRun *v = &runs.items[i];
            if (v->results != t->format) continue;
            for (usize k = 0; k < t->results.len; k++) {
                const TestResult *r = &t->results.items[k];
                Str command;
                if (r->status == TEST_FAILED &&
                    test_result_is_exactly(r, str_from_cstr(v->name), str_from_cstr(v->parent))) {
                    if (command_for(app, v->command, t->files.items[f], scratch.arena, &command,
                                    NULL))
                        strings_add(&commands, str_cstr(scratch.arena, command));
                    break;
                }
            }
        }
        array_free(&runs);
    }
    if (!commands.len) {
        app_set_status(app, "the failed tests are not in the open files any more");
    } else {
        strings_clear(&t->commands);
        for (usize i = 0; i < commands.len; i++) strings_add(&t->commands, commands.items[i]);
        snprintf(t->label, sizeof t->label, "failed tests (%u)", (u32)commands.len);
        start(app);
    }
    strings_clear(&commands);
    array_free(&commands);
    scratch_end(scratch);
}

static void result_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Tests *t = app->tests;
    if (!t || item->ref >= t->results.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str path;
    u32 row;
    if (locate(app, &t->results.items[item->ref], scratch.arena, &path, &row)) {
        Tab *tab = app_open_path(app, str_cstr(scratch.arena, path));
        if (tab) {
            assist_push_place(app);
            editor_set_cursor(tab->ed, rope_line_start(buf_text(tab->od->doc->buf), row));
            app->win->focus = FOCUS_EDITOR;
        }
    } else {
        app_set_status(app, "where %.*s is was not said",
                       STR_ARG(t->results.items[item->ref].name));
    }
    scratch_end(scratch);
}

// Every result of the last run, failures first, in a list that jumps to the chosen test.
static void show_results(App *app) {
    struct Tests *t = app->tests;
    if (!t->results.len) {
        app_set_status(app, t->running ? "the tests are still running" : "no test results");
        return;
    }
    array_clear(&app->win->picker.all);
    static const TestStatus order[3] = {TEST_FAILED, TEST_PASSED, TEST_SKIPPED};
    static const char *const marks[3] = {"\xe2\x9c\x97", "\xe2\x9c\x93", "-"}; // ✗ ✓
    for (int pass = 0; pass < 3; pass++) {
        for (usize i = 0; i < t->results.len; i++) {
            const TestResult *r = &t->results.items[i];
            if (r->status != order[pass]) continue;
            PickItem item = {.ref = (u32)i};
            snprintf(item.label, sizeof item.label, "%s %.*s", marks[pass],
                     (int)MIN(r->name.len, 300), r->name.ptr);
            Str first = r->message;
            usize nl = str_find_char(first, '\n');
            if (nl != STR_NPOS) first.len = nl;
            if (first.len)
                snprintf(item.detail, sizeof item.detail, "%.*s", (int)MIN(first.len, 60),
                         first.ptr);
            else if (r->seconds >= 0)
                snprintf(item.detail, sizeof item.detail, "%.2f s", r->seconds);
            // Cuts may have split a character.
            while (*item.detail && !utf8_valid(str_from_cstr(item.detail)))
                item.detail[strlen(item.detail) - 1] = 0;
            while (*item.label && !utf8_valid(str_from_cstr(item.label)))
                item.label[strlen(item.label) - 1] = 0;
            array_push(&app->win->picker.all, item);
        }
    }
    picker_open_list(app, "Test results", result_chosen);
}

bool tests_enabled(App *app, const char *action) {
    struct Tests *t = app->tests;
    if (!t) return false;
    if (!strcmp(action, "test-run-again")) return t->commands.len > 0 && !t->running;
    if (!strcmp(action, "test-run-failed")) return t->failed > 0 && !t->running;
    if (!strcmp(action, "test-results") || !strcmp(action, "test-show-failures"))
        return t->results.len > 0;
    Tab *tab;
    const ViewRun *run = run_here(app, &tab);
    if (!strcmp(action, "run-at-cursor")) return run != NULL;
    if (!strcmp(action, "run-at-cursor-with-coverage")) return run && run->coverage[0];
    if (!strcmp(action, "debug-at-cursor")) return run && run->debug[0];
    return true;
}

void act_tests(App *app, int what, int b) {
    UNUSED(b);
    struct Tests *t = app->tests;
    if (!t) return;
    Tab *tab = NULL;
    const ViewRun *run = NULL;
    switch (what) {
    case TESTS_RUN_HERE:
    case TESTS_COVERAGE_HERE:
    case TESTS_DEBUG_HERE:
        run = run_here(app, &tab);
        if (!run) {
            app_set_status(app, "nothing to run on this line");
        } else {
            ViewRun copy = *run; // the view may refresh its list while this runs
            if (what != TESTS_DEBUG_HERE)
                tests_run(app, tab->od->path, &copy, what == TESTS_COVERAGE_HERE);
            else
                tests_debug(app, tab->od->path, &copy);
        }
        break;
    case TESTS_AGAIN:
        if (!t->commands.len)
            app_set_status(app, "no tests were run yet");
        else
            start(app);
        break;
    case TESTS_FAILED_AGAIN:
        failed_again(app);
        break;
    case TESTS_RESULTS:
        show_results(app);
        break;
    case TESTS_FAILURES:
        if (!show_failures(app)) app_set_status(app, "no failure to show");
        break;
    default:
        break;
    }
    app->dirty = true;
}
