// Scripted input and application tests (script.h): the commands of a script, turned into the
// events a person's keys and pointer would make, and the checks of a test.
#include "app/script.h"

#include "net/control.h"
#include "net/instance.h"

#include "base/arena.h"
#include "base/regex.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "platform/process.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// --- scripted input -------------------------------------------------------------
// A script is a text file with one command per line. Commands become the same
// Event values the window system produces, so the whole input path runs:
//
//   key cmd-shift-p        a key press (names as in the keymap)
//   text some words        committed text; \n and \t are understood
//   text-file PATH         the same, with the first line of a file (an invitation)
//   click X Y [N] [mods]   a press and release at X,Y (points), N clicks
//   click TARGET [mods]    the same at the centre of a target (see app_target), also
//                          double-click, triple-click, middle-click, rclick and hover
//   drag X1 Y1 X2 Y2       press, move, release; also drag TARGET to TARGET, drag TARGET by DX DY
//   rclick X Y             a press of the right button
//   move X Y               move the pointer
//   menu File > Save       choose an item of the menu bar
//   scroll X Y DY [DX]     scroll by DY points at X,Y; also scroll TARGET by DX DY
//   action NAME            run a named action directly
//   wait MS                let time pass (and frames draw); not in a test
//   advance MS             move the controlled clock of a test forward
//   settle                 draw frames until nothing is pending (after every command of a test)
//   nosettle               the next command of a test does not settle
//   expect QUERY VALUE     stop with status 1 unless the query has that value (app_query);
//                          expect-not, expect-match and expect-no-match (a regular
//                          expression, found or not in the value); a VALUE of <<
//                          takes the lines up to >>
//   expect-visible TARGET, expect-hidden TARGET
//   dump [PATH]            every query and its value, on stdout or to a file
//   disk-write PATH TEXT, disk-append PATH TEXT, disk-delete PATH, disk-mkdir PATH,
//   disk-rename FROM TO, disk-touch PATH
//                          change the project on disk, and tell the editor as its watcher would
//   hold-hot-exit on|off   unsaved texts to keep wait to be written; off writes those waiting,
//                          newest first, and finishes them oldest first
//   restart                shut the workspace down and start it again
//   wait-for TEXT          wait until the active file contains TEXT (20 s at most);
//                          \n is understood; a terminal's screen and scrollback count
//   wait-file PATH         wait until a file exists (120 s at most), while something outside
//                          drives the editor (make smoke-control)
//   wait-debug TEXT        wait until the debugger's state, as text, contains TEXT
//   debug-state PATH       write that text to a file
//   wait-db TEXT           wait until the Database panel, the active grid and the Output
//                          tab, as text, contain TEXT
//   db-state PATH          write that text to a file
//   keycast-state PATH     write the keystrokes overlay's bubbles and font to a file
//   wait-docker TEXT       wait until the Containers tab's state, as text, contains TEXT
//   docker-state PATH      write that text to a file
//   wait-podman TEXT       the same for the Podman tab
//   podman-state PATH      write that text to a file
//   wait-kube TEXT         wait until the Kubernetes tab's state, as text, contains TEXT
//   kube-state PATH        write that text to a file
//   wait-browser TEXT      the same for the agents' browsers and the Browser tab
//   browser-state PATH     write that text to a file
//   voice-audio PATH       a WAV file that stands for the microphone (voice input, recordings);
//                          a relative path is in the project
//   clipboard-image PATH   the bytes of a picture of the project put on the (private)
//                          clipboard, as if it had been copied
//   wait-voice TEXT        wait until voice input's state, as text, contains TEXT
//   wait-lsp TEXT          wait until what the language servers said of the active text (the
//                          queries "hover", "completion", "lens.lines", "swatches",
//                          "inline-completion", "linked-edit" and "status", each on a line
//                          after its name) contains TEXT
//   wait-tests TEXT        wait until the last test run's summary (the query "tests")
//                          contains TEXT
//   wait-coverage TEXT     wait until the coverage loaded (the queries "coverage.summary" and
//                          "coverage.reports", on two lines) contains TEXT
//   voice-state PATH       write that text to a file
//   wait-record TEXT       wait until screen recording's state, as text, contains TEXT
//   record-state PATH      write that text to a file: its state, and the last file written
//   shot PATH              save a screenshot (BMP) of the next frame
//   dump-syntax PATH       write the active file's language, how many colored
//                          spans its text has, and the theme's background
//   quit                   exit without asking
// Lines starting with # are comments.
//
// The process exits with 0 when the script ran to its `quit` and every expectation held,
// 1 when an expectation failed, 2 when the script is malformed (an unknown command or
// query, a block with no end, a test that ends without `quit`).

// What `settle` allows before it calls the application stuck: frames of an animation, each of
// which moves a test's clock on, and seconds of real time for anything else. Work is not
// given a number of frames: how many are drawn while a job runs says how fast the machine
// draws, not how long the job took.
#define SETTLE_FRAMES 3000
#define SETTLE_NS 20000000000ull
// How far one frame of an animation moves the controlled clock while a test settles.
#define TEST_FRAME_NS 16000000ull

void app_click_at(App *app, f32 x, f32 y, u32 button) {
    Event e = {.kind = EV_MOUSE_MOVE, .window = app->win->window, .x = x, .y = y};
    app_dispatch_event(app, &e);
    e.kind = EV_MOUSE_DOWN;
    e.button = button;
    e.clicks = 1;
    app_dispatch_event(app, &e);
    e.kind = EV_MOUSE_UP;
    app_dispatch_event(app, &e);
}

static void script_stop(App *app, Script *s, int status) {
    if (!s->exit_status) s->exit_status = status;
    s->active = false;
    app->quit = true;
}

// A malformed script: exit status 2.
void script_error(App *app, Script *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s:%u: ", s->file, s->line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    script_stop(app, s, 2);
}

// A failed check: exit status 1, with the whole state after it.
static void script_failed(App *app, Script *s, const char *fmt, ...) WYE_PRINTF(3, 4);
static void script_failed(App *app, Script *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s:%u: ", s->file, s->line);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    ArenaMark scratch = scratch_begin(NULL);
    Str dump = app_query_dump(app, scratch.arena);
    fprintf(stderr, "state:\n%.*s", STR_ARG(dump));
    scratch_end(scratch);
    script_stop(app, s, 1);
}

static u32 parse_mods(const char *s) {
    u32 mods = 0;
    if (strstr(s, "shift")) mods |= MOD_SHIFT;
    if (strstr(s, "alt")) mods |= MOD_ALT;
    if (strstr(s, "ctrl")) mods |= MOD_CTRL;
    if (strstr(s, "cmd")) mods |= MOD_SUPER;
    return mods;
}

// The key names of the keymap, for synthetic key events.
static bool script_key(const char *keys, u32 *mods, u32 *key) {
    *mods = 0;
    const char *p = keys;
    for (;;) {
        const char *dash = strchr(p, '-');
        if (!dash || dash[1] == 0 || dash == p) break;
        usize n = (usize)(dash - p);
        if (n == 3 && !memcmp(p, "cmd", 3))
            *mods |= OS_CMD_MOD;
        else if (n == 4 && !memcmp(p, "ctrl", 4))
            *mods |= MOD_CTRL;
        else if (n == 3 && !memcmp(p, "alt", 3))
            *mods |= MOD_ALT;
        else if (n == 5 && !memcmp(p, "shift", 5))
            *mods |= MOD_SHIFT;
        else
            return false;
        p = dash + 1;
    }
    *key = key_from_name(str_from_cstr(p));
    return *key != KEY_UNKNOWN;
}

// A mouse event at a point in pixels.
static void script_mouse_px(App *app, EventKind kind, f32 x, f32 y, u32 button, u32 clicks,
                            u32 mods) {
    Event ev = {.kind = kind, .x = x, .y = y, .button = button, .clicks = clicks, .mods = mods};
    app_handle_event(app, &ev);
}

static void script_mouse(App *app, EventKind kind, f32 x, f32 y, u32 clicks, u32 mods) {
    script_mouse_px(app, kind, x * app->win->scale, y * app->win->scale, 1, clicks, mods);
}

// What the language servers said of the active text, for wait-lsp: a line per query.
static Str lsp_answers_text(App *app, Arena *arena) {
    static const char *const queries[] = {"hover",    "completion",        "lens.lines",
                                          "swatches", "inline-completion", "linked-edit",
                                          "status"};
    Str text = S("");
    for (usize i = 0; i < ARRAY_LEN(queries); i++) {
        Str value = S(""), error = S("");
        app_query(app, str_from_cstr(queries[i]), arena, &value, &error);
        text = str_fmt(arena, "%.*s%s %.*s\n", STR_ARG(text), queries[i], STR_ARG(value));
    }
    return text;
}

// The application has nothing left to do: no frame to draw, no animation, no work on the
// thread pool or waiting for the main thread, no scan, no change on disk not yet looked at, no
// turn of the agent under way.
static const char *app_pending(App *app, bool animating) {
    if (app->dirty) return "a frame to draw";
    if (animating) return "an animation";
    if (!pool_idle(app->pool)) return "work on the thread pool";
    if (large_loading(app)) return "a file loading";
    if (app->pfind.running) return "a search of the project";
    if (app->scanning || app->rescan_wanted) return "a scan of the project";
    if (atomic_load(&app->fs_changed) || atomic_load(&app->git_changed)) return "a change on disk";
    if (app->pending_project) return "a project to open";
    if (app->lsp && lsp_starting(app->lsp)) return "a language server starting";
    // Whether the project is a repository is known from the first git status: a test that asks
    // git something right away would otherwise race it.
    if (!app->no_project && !app->git.checked) return "a first look at git";
    // A turn of the agent ends by itself (a test talks to the scripted model); one that asks
    // waits for the test to answer.
    if (agent_activity(app) == AGENT_WORKING) return "an agent thread at work";
    if (agent_starting(app)) return "an external agent starting";
    if (agent_mcp_starting(app)) return "an MCP server starting";
    if (agent_changing(app)) return "an external agent changing a setting";
    if (http_client_busy(app)) return "an HTTP request on its way";
    if (coverage_busy(app)) return "a coverage report being read";
    if (inline_assist_busy(app)) return "the inline assistant asking the model";
    if (agent_context_busy(app)) return "a page being fetched for the agent";
    if (git_writing_message(app)) return "a commit message being written";
    if (hosting_busy(app)) return "the hosting service being asked";
    if (record_finishing(app)) return "a recording being written";
    if (agent_browser_busy(app)) return "an agent's browser at work";
    if (update_busy(app)) return "a check for updates on its way";
    if (containers_busy(app)) return "Docker being asked";
    if (kube_busy(app)) return "the Kubernetes cluster being listed";
    if (debug_awaiting(app)) return "the debug adapter being asked";
    return NULL;
}

// The same of every project that is open: the first thing any of them is still doing.
static const char *wye_pending(Wye *wye, bool *animating) {
    const char *pending = NULL;
    *animating = false;
    for (usize i = 0; i < wye->apps.len; i++) {
        App *app = wye->apps.items[i];
        *animating |= app->animating;
        if (!pending) pending = app_pending(app, app->animating);
    }
    return pending;
}

// Whether the script has to wait before its next command.
bool script_waits(App *app, Script *s, bool animating) {
    if (s->shot[0]) return true;
    if (s->wait_file[0]) {
        if (!os_file_info(s->wait_file).exists && os_now_ns() < s->expect_until_ns) return true;
        if (!os_file_info(s->wait_file).exists)
            fprintf(stderr, "script: %s never appeared\n", s->wait_file);
        s->wait_file[0] = 0;
    }
    if (s->settling) {
        const char *pending =
            s->settle_frames ? wye_pending(app->wye, &animating) : "a first frame";
        if (pending) {
            s->settle_frames++;
            if (animating) s->settle_animated++;
            if (s->settle_animated > SETTLE_FRAMES || os_now_ns() > s->settle_until_ns) {
                script_failed(app, s,
                              "the application never became idle: %s (for %.0f s; %u frames, "
                              "%u of an animation)",
                              pending, (f64)(os_now_ns() + SETTLE_NS - s->settle_until_ns) / 1e9,
                              s->settle_frames, s->settle_animated);
                return true;
            }
            // Animations run on the controlled clock: a frame of one moves it a frame on.
            if (s->test && animating) app->now_ns += TEST_FRAME_NS;
            return true;
        }
        s->settling = false;
    }
    if (s->expect[0]) {
        ArenaMark scratch = scratch_begin(NULL);
        Tab *t = app_active_tab(app);
        Str text = t ? rope_to_str(buf_text(t->od->doc->buf), scratch.arena) : S("");
        // A terminal's text is its screen, not its (empty) document.
        if (t && t->kind == TAB_TERMINAL) text = terminal_screen_text(t, scratch.arena);
        if (s->expect_debug) text = debug_state_text(app, scratch.arena);
        if (s->expect_db) text = database_state_text(app, scratch.arena);
        if (s->expect_docker) text = containers_state_text(app, CONTAINER_DOCKER, scratch.arena);
        if (s->expect_podman) text = containers_state_text(app, CONTAINER_PODMAN, scratch.arena);
        if (s->expect_kube) text = kube_state_text(app, scratch.arena);
        if (s->expect_browser) text = agent_browser_state(app, scratch.arena);
        if (s->expect_voice) text = voice_state_text(app, scratch.arena);
        if (s->expect_record) text = record_script_text(app, scratch.arena);
        if (s->expect_tests) text = tests_summary(app, scratch.arena);
        if (s->expect_lsp) text = lsp_answers_text(app, scratch.arena);
        if (s->expect_coverage)
            text = str_fmt(scratch.arena, "%.*s\n%.*s",
                           STR_ARG(coverage_query(app, S("coverage.summary"), scratch.arena)),
                           STR_ARG(coverage_query(app, S("coverage.reports"), scratch.arena)));
        if (s->expect_python) text = python_console_text(app, scratch.arena);
        if (s->expect_notebook) text = notebook_state(app, S("all"), scratch.arena);
        if (s->expect_data) text = data_view_text(app, scratch.arena);
        bool found = str_find(text, str_from_cstr(s->expect)) != STR_NPOS;
        scratch_end(scratch);
        if (!found && os_now_ns() < s->expect_until_ns) return true;
        if (!found && s->test) {
            script_failed(app, s, "\"%s\" never appeared", s->expect);
            return true;
        }
        if (!found) fprintf(stderr, "script: \"%s\" never appeared\n", s->expect);
        s->expect[0] = 0;
    }
    return app->now_ns < s->wait_until_ns;
}

void script_settle(Script *s) {
    s->settling = true;
    s->settle_frames = s->settle_animated = 0;
    s->settle_until_ns = os_now_ns() + SETTLE_NS;
}

// What a person would see of the syntax, as something a test can compare.
static void script_dump_syntax(App *app, const char *path) {
    Tab *t = app_text_tab(app);
    FILE *f = fopen(path, "w");
    if (!f || !t) {
        fprintf(stderr, "script: cannot dump the syntax to \"%s\"\n", path);
        if (f) fclose(f);
        return;
    }
    const Language *lang = app_doc_language(app, t->od);
    u32 len = buf_len(t->od->doc->buf), spans = 0;
    u8 *styles = calloc(len + 1, 1);
    if (t->od->syntax && styles) {
        syntax_parse_now(t->od->syntax);
        syntax_highlight(t->od->syntax, 0, len, styles);
    }
    for (u32 i = 0; styles && i < len; i++)
        spans += styles[i] != SYN_none && (i == 0 || styles[i] != styles[i - 1]);
    free(styles);
    fprintf(f, "language %.*s\nspans %u\nbackground #%02x%02x%02x\n",
            STR_ARG(lang ? language_name(lang) : S("plain text")), spans,
            (int)lroundf(g_theme.background.r * 255), (int)lroundf(g_theme.background.g * 255),
            (int)lroundf(g_theme.background.b * 255));
    fclose(f);
}

// The next line of the script, without its line break; false at the end.
bool script_line(Script *s, Str *out) {
    if (!s->text[s->pos]) return false;
    char *line = s->text + s->pos;
    char *end = strchr(line, '\n');
    usize len = end ? (usize)(end - line) : strlen(line);
    s->pos += len + (end ? 1 : 0);
    s->line++;
    if (len && line[len - 1] == '\r') len--;
    *out = (Str){line, len};
    return true;
}

// The lines after a `<<`, up to a line that is `>>`; every line ends with a line break.
static bool script_block(Script *s, Arena *arena, Str *out) {
    u32 first = s->line;
    *out = S("");
    Str line;
    while (script_line(s, &line)) {
        if (str_eq(str_trim(line), S(">>"))) return true;
        *out = str_fmt(arena, "%.*s%.*s\n", STR_ARG(*out), STR_ARG(line));
    }
    s->line = first;
    return false;
}

// A value written on one line: \n, \r, \t and \\ are understood.
static Str unescape(Str v, Arena *arena) {
    char *o = arena_push(arena, v.len + 1, 1);
    usize n = 0;
    for (usize i = 0; i < v.len; i++) {
        if (v.ptr[i] == '\\' && i + 1 < v.len && strchr("nrt\\", v.ptr[i + 1])) {
            char c = v.ptr[++i];
            o[n++] = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : '\\';
        } else {
            o[n++] = v.ptr[i];
        }
    }
    return (Str){o, n};
}

// A value: the rest of the line, or a block when it is `<<`.
static bool script_value(App *app, Script *s, Str rest, Arena *arena, Str *out) {
    if (str_eq(str_trim(rest), S("<<"))) {
        if (script_block(s, arena, out)) return true;
        script_error(app, s, "a block opened with << has no >>");
        return false;
    }
    *out = unescape(rest, arena);
    return true;
}

// Text shown on one line: line breaks and tabs as \n and \t.
static Str shown(Str v, Arena *arena) {
    Str out = S("\"");
    for (usize i = 0; i < v.len; i++) {
        char c = v.ptr[i];
        Str piece = c == '\n' ? S("\\n") : c == '\t' ? S("\\t") : (Str){&v.ptr[i], 1};
        out = str_concat(arena, out, piece);
    }
    return str_concat(arena, out, S("\""));
}

// Splits off the first word of s.
static Str first_word(Str *s) {
    while (s->len && s->ptr[0] == ' ') *s = str_sub(*s, 1, s->len);
    usize end = 0;
    while (end < s->len && s->ptr[end] != ' ') end++;
    Str w = str_sub(*s, 0, end);
    *s = str_sub(*s, end, s->len);
    if (s->len && s->ptr[0] == ' ') *s = str_sub(*s, 1, s->len);
    return w;
}

// Queries that take one word after their name.
static bool query_takes_arg(Str name) {
    static const char *const k_with_arg[] = {
        "line",          "colors",        "picker.item",   "picker.sub", "picker.detail",
        "picker.group",  "tree.row",      "tree.size",     "tree.name",  "folded",
        "file",          "exists",        "setting",       "binding",    "theme.color",
        "lens",          "conflict.band", "conflict.note", "review.row", "git.blame",
        "review.thread", "file.hex",      "file.sha256",   "file.link",  "git.blame-age"};
    for (usize i = 0; i < ARRAY_LEN(k_with_arg); i++)
        if (str_eq(name, str_from_cstr(k_with_arg[i]))) return true;
    return false;
}

static void script_expect(App *app, Script *s, const char *cmd, Str rest) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str name = first_word(&rest);
    // "window N QUERY": the query as another window answers it.
    Str window = S("");
    if (str_eq(name, S("window"))) {
        Str n = first_word(&rest);
        window = str_fmt(a, "window %.*s ", STR_ARG(n));
        name = first_word(&rest);
    }
    Str query = name;
    if (query_takes_arg(name)) {
        Str arg = first_word(&rest);
        query = str_fmt(a, "%.*s %.*s", STR_ARG(name), STR_ARG(arg));
    } else if (str_eq(name, S("git")) && rest.len && rest.ptr[0] == '"') {
        // git "log -1 --format=%s": the words up to the closing quote.
        usize close = str_find_char(str_sub(rest, 1, rest.len), '"');
        if (close != STR_NPOS) {
            query = str_fmt(a, "git %.*s", (int)close, rest.ptr + 1);
            rest = str_trim(str_sub(rest, close + 2, rest.len));
        }
    }
    query = str_concat(a, window, query);
    Str want, got, error = {0};
    if (!name.len) {
        script_error(app, s, "%s: which query?", cmd);
    } else if (!script_value(app, s, rest, a, &want)) {
        // reported
    } else if (!app_query(app, query, a, &got, &error)) {
        if (str_starts_with(error, S("unknown query")))
            script_error(app, s, "%.*s", STR_ARG(error));
        else
            script_failed(app, s, "%s %.*s: %.*s", cmd, STR_ARG(query), STR_ARG(error));
    } else if (!strcmp(cmd, "expect-match") || !strcmp(cmd, "expect-no-match")) {
        const char *why = NULL;
        Regex *re = regex_compile(want, 0, &why);
        if (!re) {
            script_error(app, s, "%s: bad regular expression: %s", cmd, why ? why : "?");
        } else {
            RegexMatch m[1];
            bool wanted = !strcmp(cmd, "expect-match");
            if (regex_search(re, got, 0, m, 1) != wanted)
                script_failed(app, s, "%s %.*s\n  pattern:  %.*s\n  actual:   %.*s", cmd,
                              STR_ARG(query), STR_ARG(want), STR_ARG(shown(got, a)));
            regex_free(re);
        }
    } else {
        bool equal = str_eq(want, got);
        bool negate = !strcmp(cmd, "expect-not");
        if (equal == negate)
            script_failed(app, s, "%s %.*s\n  expected: %s%.*s\n  actual:   %.*s", cmd,
                          STR_ARG(query), negate ? "anything but " : "", STR_ARG(shown(want, a)),
                          STR_ARG(shown(got, a)));
    }
    scratch_end(scratch);
}

// Takes the modifier words at the end of a mouse command.
static u32 trailing_mods(Str *spec) {
    u32 mods = 0;
    for (;;) {
        Str t = str_trim(*spec);
        usize sp = t.len;
        while (sp > 0 && t.ptr[sp - 1] != ' ') sp--;
        Str word = str_sub(t, sp, t.len);
        u32 m = str_eq(word, S("shift"))  ? MOD_SHIFT
                : str_eq(word, S("alt"))  ? MOD_ALT
                : str_eq(word, S("ctrl")) ? MOD_CTRL
                : str_eq(word, S("cmd"))  ? OS_CMD_MOD
                                          : 0;
        if (!m || sp == 0) {
            *spec = t;
            return mods;
        }
        mods |= m;
        *spec = str_sub(t, 0, sp);
    }
}

// Splits "A word B" at the keyword, outside quotes.
static bool split_at(Str s, const char *word, Str *a, Str *b) {
    usize n = strlen(word);
    bool quoted = false;
    for (usize i = 0; i + n + 2 <= s.len; i++) {
        if (s.ptr[i] == '"') quoted = !quoted;
        if (quoted || s.ptr[i] != ' ' || memcmp(s.ptr + i + 1, word, n) || s.ptr[i + 1 + n] != ' ')
            continue;
        *a = str_sub(s, 0, i);
        *b = str_sub(s, i + n + 2, s.len);
        return true;
    }
    return false;
}

static bool script_target(App *app, Script *s, Str spec, f32 *x, f32 *y) {
    ArenaMark scratch = scratch_begin(NULL);
    Str error;
    bool ok = app_target(app, spec, x, y, scratch.arena, &error);
    if (!ok) script_failed(app, s, "%.*s", STR_ARG(error));
    scratch_end(scratch);
    return ok;
}

static bool starts_with_number(Str s) {
    s = str_trim(s);
    return s.len && (isdigit((u8)s.ptr[0]) || (s.ptr[0] == '-' && s.len > 1));
}

// click, double-click, triple-click, middle-click, rclick and hover on a target.
static void script_click_target(App *app, Script *s, const char *cmd, Str spec) {
    u32 mods = trailing_mods(&spec);
    f32 x, y;
    if (!script_target(app, s, spec, &x, &y)) return;
    if (!strcmp(cmd, "hover")) {
        script_mouse_px(app, EV_MOUSE_MOVE, x, y, 0, 0, mods);
        return;
    }
    u32 button = !strcmp(cmd, "middle-click") ? 2 : !strcmp(cmd, "rclick") ? 3 : 1;
    u32 clicks = !strcmp(cmd, "double-click") ? 2 : !strcmp(cmd, "triple-click") ? 3 : 1;
    script_mouse_px(app, EV_MOUSE_MOVE, x, y, 0, 0, 0);
    // A double click is two clicks, the second counted as such, as the system sends them.
    for (u32 n = 1; n <= clicks; n++) {
        script_mouse_px(app, EV_MOUSE_DOWN, x, y, button, n, mods);
        script_mouse_px(app, EV_MOUSE_UP, x, y, button, n, mods);
    }
}

static void script_drag_target(App *app, Script *s, Str spec) {
    u32 mods = trailing_mods(&spec);
    Str from, to;
    f32 x1, y1, x2, y2;
    if (split_at(spec, "to", &from, &to)) {
        if (!script_target(app, s, from, &x1, &y1) || !script_target(app, s, to, &x2, &y2)) return;
    } else if (split_at(spec, "by", &from, &to)) {
        f32 dx = 0, dy = 0;
        char buf[64];
        snprintf(buf, sizeof buf, "%.*s", STR_ARG(to));
        if (sscanf(buf, "%f %f", &dx, &dy) != 2) {
            script_error(app, s, "drag: write \"drag TARGET by DX DY\"");
            return;
        }
        if (!script_target(app, s, from, &x1, &y1)) return;
        x2 = x1 + dx * app->win->scale, y2 = y1 + dy * app->win->scale;
    } else {
        script_error(app, s, "drag: write \"drag TARGET to TARGET\" or \"drag TARGET by DX DY\"");
        return;
    }
    script_mouse_px(app, EV_MOUSE_MOVE, x1, y1, 0, 0, 0);
    script_mouse_px(app, EV_MOUSE_DOWN, x1, y1, 1, 1, mods);
    for (int i = 1; i <= 4; i++)
        script_mouse_px(app, EV_MOUSE_MOVE, x1 + (x2 - x1) * (f32)i / 4,
                        y1 + (y2 - y1) * (f32)i / 4, 1, 1, mods);
    script_mouse_px(app, EV_MOUSE_UP, x2, y2, 1, 1, mods);
}

static void script_scroll_target(App *app, Script *s, Str spec) {
    Str where, by;
    f32 dx = 0, dy = 0, x, y;
    char buf[64];
    if (!split_at(spec, "by", &where, &by)) {
        script_error(app, s, "scroll: write \"scroll TARGET by DX DY\"");
        return;
    }
    snprintf(buf, sizeof buf, "%.*s", STR_ARG(by));
    if (sscanf(buf, "%f %f", &dx, &dy) != 2) {
        script_error(app, s, "scroll: write \"scroll TARGET by DX DY\"");
        return;
    }
    if (!script_target(app, s, where, &x, &y)) return;
    Event ev = {.kind = EV_SCROLL,
                .x = x,
                .y = y,
                .scroll_x = dx * app->win->scale,
                .scroll_y = dy * app->win->scale,
                .scroll_precise = true};
    app_handle_event(app, &ev);
}

// disk-*: the project changed outside the editor. The editor hears of it as from its watcher.
static void script_disk(App *app, Script *s, const char *cmd, Str rest) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str rel = first_word(&rest);
    char *path = str_cstr(a, str_fmt(a, "%s/%.*s", app->root, STR_ARG(rel)));
    char *moved_to = NULL;
    bool ok = rel.len > 0;
    if (!ok) {
        script_error(app, s, "%s: which path?", cmd);
    } else if (!strcmp(cmd, "disk-write") || !strcmp(cmd, "disk-append")) {
        Str text, before = S("");
        if (!script_value(app, s, rest, a, &text)) {
            ok = false;
        } else {
            if (cmd[5] == 'a' && !os_read_file(a, path, &before)) before = S("");
            ok = os_write_file(path, str_concat(a, before, text));
        }
    } else if (!strcmp(cmd, "disk-delete")) {
        ok = remove(path) == 0;
    } else if (!strcmp(cmd, "disk-mkdir")) {
        ok = os_make_dir(path);
    } else if (!strcmp(cmd, "disk-rename")) {
        Str to = first_word(&rest);
        moved_to = str_cstr(a, to);
        ok =
            to.len && rename(path, str_cstr(a, str_fmt(a, "%s/%.*s", app->root, STR_ARG(to)))) == 0;
    } else if (!strcmp(cmd, "disk-touch")) {
        // Written again as it is: a new modification time, the same text.
        Str text;
        ok = os_read_file(a, path, &text) && os_write_file(path, text);
    }
    if (!ok && s->active) script_failed(app, s, "%s %.*s: %s", cmd, STR_ARG(rel), strerror(errno));
    // The language servers hear of the paths too, as from the watcher of the project's folder.
    if (ok)
        lspx_paths_changed(app, (const char *const[]){str_cstr(a, rel), moved_to},
                           moved_to ? 2 : 1);
    atomic_store(&app->fs_changed, true);
    scratch_end(scratch);
}

// The absolute path `to` as a path from the folder `from`: up to what the two share, then down.
static Str path_from(Arena *arena, Str from, Str to) {
    usize shared = 0;
    for (usize i = 0; i < from.len && i < to.len && from.ptr[i] == to.ptr[i]; i++)
        if (from.ptr[i] == '/') shared = i + 1;
    Str out = S("");
    for (usize i = shared; i <= from.len; i++)
        if (i == from.len || from.ptr[i] == '/') out = str_concat(arena, out, S("../"));
    return str_concat(arena, out, str_sub(to, shared, to.len));
}

// Runs the next command. Returns false when the script is finished.
bool script_step(App *app, Script *s) {
    for (;;) {
        Str whole;
        if (!script_line(s, &whole)) return false;
        char buf[1024];
        snprintf(buf, sizeof buf, "%.*s", (int)MIN(whole.len, sizeof buf - 1), whole.ptr);
        // The scripted model's address, which only the run knows, in a command too (an address
        // typed for the agent to fetch).
        const char *model_url = s->test ? getenv("WYE_TEST_MODEL") : NULL;
        for (char *at; model_url && (at = strstr(buf, "@MODEL@")) != NULL;) {
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 7);
            snprintf(at, sizeof buf - (usize)(at - buf), "%s%s", model_url, rest);
        }
        // And its port alone, to name it as a site: "localhost:@MODELPORT@".
        const char *model_port = model_url ? strrchr(model_url, ':') : NULL;
        for (char *at; model_port && (at = strstr(buf, "@MODELPORT@")) != NULL;) {
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 11);
            snprintf(at, sizeof buf - (usize)(at - buf), "%s%s", model_port + 1, rest);
        }
        // The folder of the test's project, which is a copy only the run knows the place of.
        for (char *at; s->test && app->wye->opt.path && (at = strstr(buf, "@PROJECT@")) != NULL;) {
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 9);
            snprintf(at, sizeof buf - (usize)(at - buf), "%s%s", app->wye->opt.path, rest);
        }
        // The folder of the project's unsaved texts (hot exit), as a path from the project,
        // which is what the disk-* commands take.
        for (char *at; s->test && (at = strstr(buf, "@UNSAVED@")) != NULL;) {
            ArenaMark scratch = scratch_begin(NULL);
            char rest[sizeof buf];
            snprintf(rest, sizeof rest, "%s", at + 9);
            snprintf(at, sizeof buf - (usize)(at - buf), "%.*s%s",
                     STR_ARG(path_from(scratch.arena, str_from_cstr(app->root),
                                       hot_exit_folder(app, scratch.arena))),
                     rest);
            scratch_end(scratch);
        }
        char *cmd = buf;
        while (*cmd == ' ') cmd++;
        if (!*cmd || *cmd == '#') continue;
        char *arg = strchr(cmd, ' ');
        if (arg)
            *arg++ = 0;
        else
            arg = cmd + strlen(cmd);
        // "window N": the commands that follow are for window N, as if the person had brought
        // it to the front; "window N COMMAND" is that and the command.
        if (!strcmp(cmd, "window")) {
            char *end;
            unsigned long n = strtoul(arg, &end, 10);
            App *to;
            AppWindow *w = end != arg ? wye_window_at(app->wye, (u32)n, &to) : NULL;
            if (!w) {
                script_error(app, s, "there is no window \"%s\"", arg);
                return true;
            }
            wye_focus_window(app->wye, to, w);
            app = to;
            while (*end == ' ') end++;
            if (!*end) {
                if (s->test) script_settle(s);
                return true;
            }
            cmd = end;
            arg = strchr(cmd, ' ');
            if (arg)
                *arg++ = 0;
            else
                arg = cmd + strlen(cmd);
        }
        Str rest = str_from_cstr(arg);
        bool settles = s->test && !s->no_settle;
        s->no_settle = false;

        if (!strcmp(cmd, "key")) {
            // "key cmd-shift-7 /": the second word is the character the key makes with Shift
            // on the keyboard being imitated.
            Event ev = {.kind = EV_KEY_DOWN};
            char *made = strchr(arg, ' ');
            if (made) {
                *made++ = 0;
                if (strlen(made) == 1) ev.key_char = (u8)made[0];
            }
            if (script_key(arg, &ev.mods, &ev.key))
                app_handle_event(app, &ev);
            else
                script_error(app, s, "bad key \"%s\"", arg);
        } else if (!strcmp(cmd, "release")) {
            // Every modifier let go: a key press leaves them held until this.
            Event ev = {.kind = EV_KEY_UP, .key = KEY_UNKNOWN};
            app_handle_event(app, &ev);
        } else if (!strcmp(cmd, "text") || !strcmp(cmd, "text-file")) {
            Event ev = {.kind = EV_TEXT};
            char line_of_file[sizeof ev.text] = "";
            if (cmd[4]) {
                FILE *f = fopen(arg, "r");
                if (f && fgets(line_of_file, sizeof line_of_file, f))
                    line_of_file[strcspn(line_of_file, "\n")] = 0;
                else
                    fprintf(stderr, "script: cannot read %s\n", arg);
                if (f) fclose(f);
                arg = line_of_file;
            }
            usize o = 0;
            for (const char *p = arg; *p && o + 1 < sizeof ev.text; p++) {
                if (p[0] == '\\' && p[1] == 'n')
                    ev.text[o++] = '\n', p++;
                else if (p[0] == '\\' && p[1] == 't')
                    ev.text[o++] = '\t', p++;
                else
                    ev.text[o++] = *p;
            }
            // One event per character, as a keyboard would send them.
            Str all = {ev.text, o};
            for (usize i = 0; i < all.len;) {
                usize next = i + 1;
                while (next < all.len && !utf8_is_boundary((u8)all.ptr[next])) next++;
                Event one = {.kind = EV_TEXT};
                memcpy(one.text, all.ptr + i, next - i);
                if (one.text[0] == '\n') {
                    Event enter = {.kind = EV_KEY_DOWN, .key = KEY_ENTER};
                    app_handle_event(app, &enter);
                } else if (one.text[0] == '\t') {
                    Event tab = {.kind = EV_KEY_DOWN, .key = KEY_TAB};
                    app_handle_event(app, &tab);
                } else {
                    app_handle_event(app, &one);
                }
                i = next;
            }
        } else if (!strcmp(cmd, "click") && starts_with_number(rest)) {
            f32 x = 0, y = 0;
            int n = 1;
            char mods[64] = "";
            sscanf(arg, "%f %f %d %63s", &x, &y, &n, mods);
            script_mouse(app, EV_MOUSE_DOWN, x, y, (u32)MAX(n, 1), parse_mods(mods));
            script_mouse(app, EV_MOUSE_UP, x, y, (u32)MAX(n, 1), 0);
        } else if (!strcmp(cmd, "drag") && starts_with_number(rest)) {
            f32 x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            char mods[64] = "";
            sscanf(arg, "%f %f %f %f %63s", &x1, &y1, &x2, &y2, mods);
            script_mouse(app, EV_MOUSE_DOWN, x1, y1, 1, parse_mods(mods));
            for (int i = 1; i <= 4; i++)
                script_mouse(app, EV_MOUSE_MOVE, x1 + (x2 - x1) * (f32)i / 4,
                             y1 + (y2 - y1) * (f32)i / 4, 1, 0);
            script_mouse(app, EV_MOUSE_UP, x2, y2, 1, parse_mods(mods));
        } else if (!strcmp(cmd, "rclick") && starts_with_number(rest)) {
            f32 x = 0, y = 0;
            sscanf(arg, "%f %f", &x, &y);
            Event ev = {.kind = EV_MOUSE_DOWN,
                        .x = x * app->win->scale,
                        .y = y * app->win->scale,
                        .button = 3};
            app_handle_event(app, &ev);
            ev.kind = EV_MOUSE_UP;
            app_handle_event(app, &ev);
        } else if (!strcmp(cmd, "move") && starts_with_number(rest)) {
            f32 x = 0, y = 0;
            sscanf(arg, "%f %f", &x, &y);
            script_mouse(app, EV_MOUSE_MOVE, x, y, 0, 0);
        } else if (!strcmp(cmd, "scroll") && starts_with_number(rest)) {
            f32 x = 0, y = 0, dy = 0, dx = 0; // sideways when a fourth number is given
            sscanf(arg, "%f %f %f %f", &x, &y, &dy, &dx);
            Event ev = {.kind = EV_SCROLL,
                        .x = x * app->win->scale,
                        .y = y * app->win->scale,
                        .scroll_x = dx * app->win->scale,
                        .scroll_y = dy * app->win->scale,
                        .scroll_precise = true};
            app_handle_event(app, &ev);
        } else if (!strcmp(cmd, "click") || !strcmp(cmd, "double-click") ||
                   !strcmp(cmd, "triple-click") || !strcmp(cmd, "middle-click") ||
                   !strcmp(cmd, "rclick") || !strcmp(cmd, "hover")) {
            script_click_target(app, s, cmd, rest);
        } else if (!strcmp(cmd, "drag")) {
            script_drag_target(app, s, rest);
        } else if (!strcmp(cmd, "scroll")) {
            script_scroll_target(app, s, rest);
        } else if (!strcmp(cmd, "menu")) {
            menus_click(app, arg);
        } else if (!strcmp(cmd, "tray")) {
            if (!tray_choose(app, arg))
                script_error(app, s, "the menu bar icon has no item \"%s\"", arg);
        } else if (!strcmp(cmd, "action")) {
            if (!app_action_exists(arg) && !strchr(arg, ':'))
                script_error(app, s, "unknown action \"%s\"", arg);
            else
                app_run_action(app, arg);
        } else if (!strcmp(cmd, "wait")) {
            u32 number;
            if (s->test)
                script_error(app, s, "a test does not wait for real time: use advance or settle");
            else if (!str_to_u32(str_from_cstr(arg), &number))
                script_error(app, s, "wait: give milliseconds");
            else
                s->wait_until_ns = app->now_ns + (u64)number * 1000000ull;
        } else if (!strcmp(cmd, "advance")) {
            char *end;
            long ms = strtol(arg, &end, 10);
            if (!s->test)
                script_error(app, s, "advance: only a test (--test) has a controlled clock");
            else if (end == arg || *end || ms < 0)
                script_error(app, s, "advance: give milliseconds");
            else
                app->now_ns += (u64)ms * 1000000ull;
        } else if (!strcmp(cmd, "settle")) {
            settles = true;
        } else if (!strcmp(cmd, "nosettle")) {
            s->no_settle = true;
            settles = false;
        } else if (!strcmp(cmd, "expect") || !strcmp(cmd, "expect-not") ||
                   !strcmp(cmd, "expect-match") || !strcmp(cmd, "expect-no-match")) {
            script_expect(app, s, cmd, rest);
        } else if (!strcmp(cmd, "expect-visible") || !strcmp(cmd, "expect-hidden")) {
            ArenaMark scratch = scratch_begin(NULL);
            f32 x, y;
            Str error;
            bool seen = app_target(app, rest, &x, &y, scratch.arena, &error);
            if (seen && !strcmp(cmd, "expect-hidden"))
                script_failed(app, s, "%s %s: it is on screen", cmd, arg);
            else if (!seen && !strcmp(cmd, "expect-visible"))
                script_failed(app, s, "%s: %.*s", cmd, STR_ARG(error));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "dump")) {
            ArenaMark scratch = scratch_begin(NULL);
            Str dump = app_query_dump(app, scratch.arena);
            if (*arg)
                os_write_file(arg, dump);
            else
                printf("%.*s", STR_ARG(dump));
            scratch_end(scratch);
        } else if (!strncmp(cmd, "disk-", 5) &&
                   (!strcmp(cmd + 5, "write") || !strcmp(cmd + 5, "append") ||
                    !strcmp(cmd + 5, "delete") || !strcmp(cmd + 5, "mkdir") ||
                    !strcmp(cmd + 5, "rename") || !strcmp(cmd + 5, "touch"))) {
            // A block's lines come from the script itself, past this line.
            script_disk(app, s, cmd, str_from_cstr(arg));
        } else if (!strcmp(cmd, "clipboard-image")) {
            ArenaMark scratch = scratch_begin(NULL);
            Str bytes;
            char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", app->root, arg));
            if (*arg && os_read_file(scratch.arena, path, &bytes))
                clipboard_set_private_image(bytes);
            else
                script_error(app, s, "clipboard-image: cannot read %s", arg);
            scratch_end(scratch);
        } else if (!strcmp(cmd, "hold-loads")) {
            // Files read on the thread pool wait to start, so a test sees them loading.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "hold-loads: give on or off");
            else
                app->loads_held = !strcmp(arg, "on");
        } else if (!strcmp(cmd, "hold-hot-exit")) {
            // The unsaved texts to keep wait to be written, so a test decides the order in
            // which the writes under way end.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "hold-hot-exit: give on or off");
            else
                hot_exit_hold(app, !strcmp(arg, "on"));
        } else if (!strcmp(cmd, "window-focus")) {
            // The window gains or loses the keyboard, as switching to another program does.
            if (strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0)
                script_error(app, s, "window-focus: give on or off");
            else
                app->win->test_window_focus = !strcmp(arg, "on") ? 1 : 2;
        } else if (!strcmp(cmd, "restart")) {
            app_restart_workspace(app);
        } else if (!strcmp(cmd, "restart-all")) {
            // Every project ends and the windows come back from the session, as after
            // leaving Wye: the projects there were are gone, this one included.
            Wye *wye = app->wye;
            wye_restart(wye);
            app = wye->front;
            if (!app) return false;
        } else if (!strcmp(cmd, "wait-file")) {
            if (s->test) {
                script_error(app, s, "a test does not wait for real time: use advance or settle");
            } else {
                snprintf(s->wait_file, sizeof s->wait_file, "%s", arg);
                s->expect_until_ns = os_now_ns() + 120000000000ull;
            }
        } else if (!strcmp(cmd, "wait-for") || !strcmp(cmd, "wait-debug") ||
                   !strcmp(cmd, "wait-db") || !strcmp(cmd, "wait-docker") ||
                   !strcmp(cmd, "wait-podman") || !strcmp(cmd, "wait-kube") ||
                   !strcmp(cmd, "wait-voice") || !strcmp(cmd, "wait-tests") ||
                   !strcmp(cmd, "wait-lsp") || !strcmp(cmd, "wait-python") ||
                   !strcmp(cmd, "wait-notebook") || !strcmp(cmd, "wait-data") ||
                   !strcmp(cmd, "wait-record") || !strcmp(cmd, "wait-coverage") ||
                   !strcmp(cmd, "wait-browser")) {
            snprintf(s->expect, sizeof s->expect, "%s", arg);
            s->expect_debug = !strcmp(cmd, "wait-debug");
            s->expect_db = !strcmp(cmd, "wait-db");
            s->expect_docker = !strcmp(cmd, "wait-docker");
            s->expect_podman = !strcmp(cmd, "wait-podman");
            s->expect_kube = !strcmp(cmd, "wait-kube");
            s->expect_browser = !strcmp(cmd, "wait-browser");
            s->expect_voice = !strcmp(cmd, "wait-voice");
            s->expect_record = !strcmp(cmd, "wait-record");
            s->expect_tests = !strcmp(cmd, "wait-tests");
            s->expect_lsp = !strcmp(cmd, "wait-lsp");
            s->expect_coverage = !strcmp(cmd, "wait-coverage");
            s->expect_python = !strcmp(cmd, "wait-python");
            s->expect_notebook = !strcmp(cmd, "wait-notebook");
            s->expect_data = !strcmp(cmd, "wait-data");
            // "\n" is a line break here too, as in `text`.
            for (char *p = s->expect; (p = strstr(p, "\\n")) != NULL; p++) {
                *p = '\n';
                memmove(p + 1, p + 2, strlen(p + 2) + 1);
            }
            s->expect_until_ns = os_now_ns() + 20000000000ull;
        } else if (!strcmp(cmd, "debug-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, debug_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "db-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, database_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "docker-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, containers_state_text(app, CONTAINER_DOCKER, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "podman-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, containers_state_text(app, CONTAINER_PODMAN, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "kube-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, kube_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "browser-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, agent_browser_state(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "keycast-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, keycast_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "voice-audio")) {
            // The microphone's, for voice input and recordings; a relative path is the project's.
            ArenaMark scratch = scratch_begin(NULL);
            voice_set_script_audio(
                app, arg[0] == '/' ? arg
                                   : str_cstr(scratch.arena,
                                              str_fmt(scratch.arena, "%s/%s", app->root, arg)));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "record-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, record_script_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "voice-state")) {
            ArenaMark scratch = scratch_begin(NULL);
            os_write_file(arg, voice_state_text(app, scratch.arena));
            scratch_end(scratch);
        } else if (!strcmp(cmd, "dump-syntax")) {
            script_dump_syntax(app, arg);
        } else if (!strcmp(cmd, "tray-shot")) {
            if (!tray_shot(app->wye, arg))
                script_error(app, s, "the menu bar icon was not drawn into \"%s\"", arg);
        } else if (!strcmp(cmd, "shot")) {
            snprintf(s->shot, sizeof s->shot, "%s", arg);
        } else if (!strcmp(cmd, "quit")) {
            app->quit = true;
            s->active = false;
            settles = false;
        } else {
            script_error(app, s, "unknown command \"%s\"", cmd);
        }
        if (settles && s->active) script_settle(s);
        app->dirty = true;
        return true;
    }
}

// --- application tests ------------------------------------------------------------
// `wye --test FILE PROJECT` runs a test: a header that sets the stage, a line `---`, then
// the commands of a script. The header (documentation/testing.md):
//
//   project NAME           the fixture tests/app/fixtures/NAME, copied by the runner
//   tags WORD...           for the runner: slow, visual, macos, needs-emoji-font...
//   exits N                for the runner: the exit status that passes (tests of the harness)
//   settings JSON | <<     written as settings.json of WYE_CONFIG_DIR before starting
//   keymap JSON | <<       likewise keymap.json
//   open PATH              a file of the project opened before the first command
//   window W H             the window's size in points (1200 800 when not given)
//   watcher                the real file watchers run (a test otherwise has none)
//   git                    for the runner: the project is made a git repository
//   github                 for the runner: a scripted hosting service of the test's own, whose
//                          address is in WYE_TEST_GITHUB; "@GITHUB@" in settings is that address
//   gitlab, bitbucket      the same, a scripted GitLab or Bitbucket Cloud
//   signed-out             for the runner: a repository whose "origin" is on the hosting
//                          service, with no token to ask it anything
//   repo FOLDER FIX BRANCH for the runner: the fixture FIX made a repository on BRANCH beside
//                          the project, at "@PROJECT@/../FOLDER"
//   browser NAME           for the runner: WYE_FAKE_BROWSER_SCENARIO names
//                          tests/data/browser/NAME.json, the pages tests/fake_browser plays
//                          ("@BIN@/fake_browser" as "ai": {"browser": {"program": …}})
//   model                  the agent talks to the scripted model whose address the runner
//                          puts in WYE_TEST_MODEL; "@MODEL@" in settings is that address,
//                          "@MODELPORT@" its port
// "@BIN@" in settings is the folder of the scripted stand-ins (fake_acp...), which the runner
// puts in WYE_TEST_BIN.

// Reads the header; false (after saying why) when it is malformed.
bool script_test_header(Script *s, Options *opt, TestSetup *setup) {
    setup->width = 1200, setup->height = 800;
    const char *config = getenv("WYE_CONFIG_DIR");
    if (!config || !*config) {
        fprintf(stderr, "%s: a test needs WYE_CONFIG_DIR, a throwaway folder\n", s->file);
        return false;
    }
    os_make_dir(config);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    bool ok = true, ended = false, model = false, settings = false;
    const char *model_url = getenv("WYE_TEST_MODEL");
    Str line;
    while (ok && !ended && script_line(s, &line)) {
        Str rest = str_trim(line);
        if (!rest.len || rest.ptr[0] == '#') continue;
        Str word = first_word(&rest);
        if (str_eq(word, S("---"))) {
            ended = true;
        } else if (str_eq(word, S("project")) || str_eq(word, S("tags")) ||
                   str_eq(word, S("exits")) || str_eq(word, S("git")) || str_eq(word, S("stash")) ||
                   str_eq(word, S("history")) || str_eq(word, S("github")) ||
                   str_eq(word, S("gitlab")) || str_eq(word, S("bitbucket")) ||
                   str_eq(word, S("signed-out")) || str_eq(word, S("repo")) ||
                   str_eq(word, S("kube")) || str_eq(word, S("docker")) ||
                   str_eq(word, S("podman")) || str_eq(word, S("browser")) ||
                   str_eq(word, S("lsp"))) {
            // the runner's
        } else if (str_eq(word, S("model"))) {
            if (!model_url || !*model_url) {
                fprintf(stderr,
                        "%s:%u: \"model\" needs WYE_TEST_MODEL, the address of "
                        "tests/fake_model (wye_app_test starts it)\n",
                        s->file, s->line);
                ok = false;
            }
            model = true;
        } else if (str_eq(word, S("settings")) || str_eq(word, S("keymap"))) {
            Str json = rest;
            if (str_eq(str_trim(rest), S("<<")) && !script_block(s, a, &json)) {
                fprintf(stderr, "%s:%u: a block opened with << has no >>\n", s->file, s->line);
                ok = false;
            }
            const char *name = str_eq(word, S("settings")) ? "settings.json" : "keymap.json";
            settings |= str_eq(word, S("settings"));
            // The scripted model's address, which only the run knows.
            for (usize at; model_url && (at = str_find(json, S("@MODEL@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, model_url,
                               (int)(json.len - at - 7), json.ptr + at + 7);
            const char *model_port = model_url ? strrchr(model_url, ':') : NULL;
            for (usize at; model_port && (at = str_find(json, S("@MODELPORT@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, model_port + 1,
                               (int)(json.len - at - 11), json.ptr + at + 11);
            const char *github = getenv("WYE_TEST_GITHUB");
            for (usize at; github && (at = str_find(json, S("@GITHUB@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, github, (int)(json.len - at - 8),
                               json.ptr + at + 8);
            // Where the stand-ins were built, which only the run knows too.
            const char *bin = getenv("WYE_TEST_BIN");
            for (usize at; bin && (at = str_find(json, S("@BIN@"))) != STR_NPOS;)
                json = str_fmt(a, "%.*s%s%.*s", (int)at, json.ptr, bin, (int)(json.len - at - 5),
                               json.ptr + at + 5);
            if (ok && !os_write_file(str_cstr(a, str_fmt(a, "%s/%s", config, name)), json)) {
                fprintf(stderr, "%s:%u: cannot write %s\n", s->file, s->line, name);
                ok = false;
            }
        } else if (str_eq(word, S("open")) && rest.len && setup->open_count < 8) {
            snprintf(setup->open[setup->open_count++], sizeof setup->open[0], "%.*s",
                     STR_ARG(rest));
        } else if (str_eq(word, S("window"))) {
            char buf[64];
            snprintf(buf, sizeof buf, "%.*s", STR_ARG(rest));
            if (sscanf(buf, "%d %d", &setup->width, &setup->height) != 2 || setup->width < 200 ||
                setup->height < 150) {
                fprintf(stderr, "%s:%u: write \"window WIDTH HEIGHT\"\n", s->file, s->line);
                ok = false;
            }
        } else if (str_eq(word, S("watcher"))) {
            opt->watch = true;
        } else {
            fprintf(stderr, "%s:%u: unknown header line \"%.*s\"\n", s->file, s->line,
                    STR_ARG(word));
            ok = false;
        }
    }
    if (ok && !ended) {
        fprintf(stderr, "%s: the header must end with a line \"---\"\n", s->file);
        ok = false;
    }
    if (ok && model) {
        // Not a key: the scripted model checks that one is sent, never what it is.
        setenv("ANTHROPIC_API_KEY", "test-key", 1);
        Str json = str_fmt(a, "{ \"ai\": { \"base_url\": \"%s\" } }\n", model_url);
        if (!settings &&
            !os_write_file(str_cstr(a, str_fmt(a, "%s/settings.json", config)), json)) {
            fprintf(stderr, "%s: cannot write settings.json\n", s->file);
            ok = false;
        }
    }
    scratch_end(scratch);
    return ok;
}
