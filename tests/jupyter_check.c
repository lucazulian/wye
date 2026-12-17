// The Jupyter client against a real kernel: `jupyter_check PYTHON`, where PYTHON is an
// interpreter that has ipykernel. Starts `PYTHON -m ipykernel_launcher -f FILE` as the editor
// does and checks what the scripted kernel cannot show: that the hand-written ZMTP is what
// libzmq speaks, and that IPython answers as the client expects. `make jupyter` runs it.
#include "base/arena.h"
#include "net/jupyter.h"
#include "platform/os.h"
#include "platform/process.h"
#include "workspace/python_data.h"

#include <stdio.h>
#include <string.h>

static int g_failed;

#define EXPECT(cond, what)                                                                         \
    do {                                                                                           \
        if (cond) {                                                                                \
            printf("ok    %s\n", what);                                                            \
        } else {                                                                                   \
            printf("FAIL  %s\n", what);                                                            \
            g_failed++;                                                                            \
        }                                                                                          \
    } while (0)

typedef struct Seen {
    JupyterEvent events[64];
    u32 count;
    bool done;
} Seen;

static JupyterClient *g_client;
static Process *g_process;
static Arena *g_arena;

// Gathers what answers a request until `until` came (JUPYTER_REPLY: the reply and the
// kernel idle again), for at most `seconds`.
static Seen gather(const char *id, JupyterEventKind until, u32 seconds) {
    Seen seen = {0};
    bool reply = false, idle = false;
    for (u32 i = 0; i < seconds * 500; i++) {
        JupyterEvent ev;
        while (jupyter_poll(g_client, g_arena, &ev)) {
            if (!str_eq(ev.parent_id, str_from_cstr(id))) continue;
            if (seen.count < ARRAY_LEN(seen.events)) seen.events[seen.count++] = ev;
            reply |= ev.kind == JUPYTER_REPLY;
            idle |= ev.kind == JUPYTER_STATUS && str_eq(ev.state, S("idle"));
            if (until != JUPYTER_REPLY && ev.kind == until) {
                seen.done = true;
                return seen;
            }
        }
        if (reply && idle) {
            seen.done = true;
            return seen;
        }
        if (jupyter_failure(g_client)[0]) break;
        os_sleep_ms(2);
    }
    return seen;
}

static Seen run(const char *code, JupyterEventKind until, char id[JUPYTER_ID_LEN + 1]) {
    jupyter_send(g_client, JUPYTER_SHELL, "execute_request",
                 jupyter_execute_content(g_arena, str_from_cstr(code), false), id);
    return gather(id, until, 30);
}

static const JupyterEvent *find(const Seen *seen, JupyterEventKind kind) {
    for (u32 i = 0; i < seen->count; i++)
        if (seen->events[i].kind == kind) return &seen->events[i];
    static const JupyterEvent none = {.count = -1};
    return &none;
}

static Str printed(const Seen *seen, bool is_stderr) {
    Str all = S("");
    for (u32 i = 0; i < seen->count; i++)
        if (seen->events[i].kind == JUPYTER_STREAM && seen->events[i].is_stderr == is_stderr)
            all = str_concat(g_arena, all, seen->events[i].text);
    return all;
}

// Asks for a page of a value as the editor does, and reads the answer.
static bool table(const char *expr, u64 offset, int sort, bool desc, PyTable *t, Str *error) {
    char id[JUPYTER_ID_LEN + 1];
    Str code = python_data_code(g_arena, str_from_cstr(expr), offset, sort, desc);
    jupyter_send(g_client, JUPYTER_SHELL, "execute_request",
                 jupyter_execute_content(g_arena, code, true), id);
    Seen s = gather(id, JUPYTER_REPLY, 30);
    return python_data_parse(g_arena, printed(&s, false), t, error);
}

static Str cell(const PyTable *t, u32 row, u32 col) {
    if (row >= t->row_count || col >= t->col_count) return S("<none>");
    return t->cells[(usize)row * t->col_count + col];
}

static bool has(const char *module) {
    char id[JUPYTER_ID_LEN + 1];
    Seen s = run(str_cstr(g_arena, str_fmt(g_arena, "import %s", module)), JUPYTER_REPLY, id);
    if (!find(&s, JUPYTER_REPLY)->ok)
        printf("skip  %s is not installed: its tables are not checked\n", module);
    return find(&s, JUPYTER_REPLY)->ok;
}

static void tables(void) {
    char id[JUPYTER_ID_LEN + 1];
    PyTable t;
    Str error;
    run("records = [{'city': 'Rome', 'n': 3}, {'city': 'Oslo', 'n': 1, 'extra': None}, {'n': "
        "2.5}]\n"
        "pairs = [(i, 'r%d' % i) for i in range(450)]\n"
        "class Box:\n    pass\n"
        "box = Box()\nbox.items = records\nwords = 'not a table'",
        JUPYTER_REPLY, id);
    bool ok = table("records", 0, -1, false, &t, &error);
    EXPECT(ok && t.total == 3 && t.col_count == 3 && t.row_count == 3 && str_eq(t.kind, S("list")),
           "a list of records is a table");
    EXPECT(ok && str_eq(t.names[0], S("city")) && str_eq(t.names[1], S("n")) &&
               str_eq(t.names[2], S("extra")) && !t.numeric[0] && t.numeric[1],
           "its columns are the keys, and the numbers are told");
    EXPECT(ok && str_eq(cell(&t, 0, 0), S("Rome")) && str_eq(cell(&t, 2, 1), S("2.5")) &&
               t.nulls[2 * 3 + 0] && t.nulls[1 * 3 + 2],
           "a key that is missing or None is an empty cell");
    ok = table("records", 0, 1, true, &t, &error);
    EXPECT(ok && str_eq(cell(&t, 0, 1), S("3")) && str_eq(cell(&t, 2, 1), S("1")),
           "ordered by a column, descending");
    ok = table("box.items", 0, 0, false, &t, &error);
    EXPECT(ok && str_eq(cell(&t, 0, 0), S("Oslo")) && t.nulls[2 * 3],
           "a dotted name; None sorts last");
    ok = table("pairs", 400, -1, false, &t, &error);
    EXPECT(ok && t.total == 450 && t.row_count == 50 && str_eq(cell(&t, 0, 1), S("r400")),
           "a list of rows, a page at a time");
    ok = table("pairs", 0, -1, false, &t, &error);
    EXPECT(ok && t.row_count == PYDATA_PAGE, "a page is PYDATA_PAGE rows");
    EXPECT(!table("words", 0, -1, false, &t, &error) &&
               str_eq(error, S("TypeError: a value of type str is not a table")),
           "a value that is not a table says so");
    EXPECT(!table("no_such_name", 0, -1, false, &t, &error) &&
               str_starts_with(error, S("NameError: name 'no_such_name'")),
           "a name that is not there says so");
    Seen s = run("[n for n in dir() if 'wye' in n.lower()]", JUPYTER_REPLY, id);
    EXPECT(str_find(find(&s, JUPYTER_OUTPUT)->output, S("\"text/plain\":\"[]\"")) != STR_NPOS,
           "asking leaves no name behind");
    s = run("len(records)", JUPYTER_REPLY, id);
    i64 before = find(&s, JUPYTER_REPLY)->count;
    table("records", 0, -1, false, &t, &error);
    s = run("len(records)", JUPYTER_REPLY, id);
    EXPECT(find(&s, JUPYTER_REPLY)->count == before + 1, "and does not count as a cell");

    if (has("numpy")) {
        run("import numpy as np\ngrid = np.arange(12).reshape(4, 3) * 1.5\nline = np.array(['b', "
            "'a'])\n"
            "cube = np.zeros((2, 2, 2))",
            JUPYTER_REPLY, id);
        ok = table("grid", 0, -1, false, &t, &error);
        EXPECT(ok && str_eq(t.kind, S("ndarray")) && t.total == 4 && t.col_count == 3 &&
                   t.numeric[2] && str_eq(cell(&t, 1, 2), S("7.5")) && str_eq(t.names[2], S("2")),
               "a NumPy array of two dimensions");
        ok = table("grid", 0, 0, true, &t, &error);
        EXPECT(ok && str_eq(cell(&t, 0, 0), S("13.5")), "ordered by a column");
        ok = table("line", 0, 0, false, &t, &error);
        EXPECT(ok && t.col_count == 1 && !t.numeric[0] && str_eq(cell(&t, 0, 0), S("a")),
               "an array of one dimension is one column");
        EXPECT(!table("cube", 0, -1, false, &t, &error) &&
                   str_eq(error, S("TypeError: an array of 3 dimensions is not a table")),
               "an array of three is refused");
    }
    if (has("pandas")) {
        run("import pandas as pd\n"
            "df = pd.DataFrame({'city': ['Rome', 'Oslo', None], 'n': [3, 1, 2], 'x': [1.5, "
            "float('nan'), 0.25]})\n"
            "wide = pd.DataFrame([[i * j for j in range(300)] for i in range(2)])\n"
            "ser = pd.Series([5, 6], name='s')\n"
            "long = pd.DataFrame({'k': range(1000)})",
            JUPYTER_REPLY, id);
        ok = table("df", 0, -1, false, &t, &error);
        EXPECT(ok && str_eq(t.kind, S("DataFrame")) && t.total == 3 && t.col_count == 4 &&
                   str_eq(t.names[0], S("index")) && str_eq(t.names[1], S("city")) &&
                   t.numeric[0] && !t.numeric[1] && t.numeric[2] && t.numeric[3],
               "a pandas DataFrame, its index first");
        EXPECT(ok && str_eq(cell(&t, 0, 1), S("Rome")) && str_eq(cell(&t, 0, 3), S("1.5")) &&
                   t.nulls[2 * 4 + 1] && t.nulls[1 * 4 + 3],
               "None and NaN are empty cells");
        ok = table("df", 0, 2, false, &t, &error);
        EXPECT(ok && str_eq(cell(&t, 0, 1), S("Oslo")) && str_eq(cell(&t, 0, 0), S("1")),
               "ordered by a column, the index following its row");
        ok = table("df", 0, 0, true, &t, &error);
        EXPECT(ok && str_eq(cell(&t, 0, 0), S("2")), "ordered by the index");
        ok = table("wide", 0, -1, false, &t, &error);
        EXPECT(ok && t.col_count == PYDATA_MAX_COLS && t.total_cols == 301,
               "a table too wide shows its first columns and says how many it has");
        ok = table("ser", 0, -1, false, &t, &error);
        EXPECT(ok && t.col_count == 2 && str_eq(t.names[1], S("s")) &&
                   str_eq(cell(&t, 1, 1), S("6")),
               "a Series is a table of one column");
        ok = table("long", 800, -1, false, &t, &error);
        EXPECT(ok && t.total == 1000 && t.row_count == 200 && str_eq(cell(&t, 199, 1), S("999")),
               "the last page of a long one");
    }
    if (has("polars")) {
        run("import polars as pl\npdf = pl.DataFrame({'city': ['Rome', 'Oslo', None], 'n': [3, 1, "
            "2]})",
            JUPYTER_REPLY, id);
        ok = table("pdf", 0, -1, false, &t, &error);
        EXPECT(ok && str_eq(t.kind, S("DataFrame")) && t.total == 3 && t.col_count == 2 &&
                   !t.numeric[0] && t.numeric[1] && str_eq(cell(&t, 1, 0), S("Oslo")) && t.nulls[4],
               "a polars DataFrame");
        ok = table("pdf", 0, 1, true, &t, &error);
        EXPECT(ok && str_eq(cell(&t, 0, 1), S("3")) && str_eq(cell(&t, 2, 1), S("1")),
               "ordered by a column");
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: jupyter_check PYTHON\n");
        return 2;
    }
    g_arena = arena_new(0);
    JupyterConnection conn;
    char file[64] = "/tmp/wye-jupyter-check-XXXXXX", log[64] = "/tmp/wye-jupyter-log-XXXXXX";
    if (!jupyter_connection_new(&conn) || !os_temp_file(file) || !os_temp_file(log)) return 2;
    os_write_file(file, jupyter_connection_write(g_arena, &conn));
    char *kernel[] = {argv[1], "-m", "ipykernel_launcher", "-f", file, NULL};
    g_process = process_start(kernel, NULL, log, NULL, NULL);
    if (!g_process) {
        fprintf(stderr, "jupyter_check: %s cannot be started\n", argv[1]);
        return 2;
    }
    g_client = jupyter_client_new(&conn, NULL, NULL);

    // As the editor does: asked until it has answered and what it publishes arrives.
    bool info = false, published = false;
    Str banner = S(""), language = S("");
    for (u32 i = 0; i < 300 && !(info && published) && !jupyter_failure(g_client)[0]; i++) {
        if (i % 3 == 0) jupyter_send(g_client, JUPYTER_SHELL, "kernel_info_request", S("{}"), NULL);
        JupyterEvent ev;
        for (u32 n = 0; n < 50; n++) {
            while (jupyter_poll(g_client, g_arena, &ev)) {
                published |= ev.channel == JUPYTER_IOPUB;
                if (ev.kind == JUPYTER_INFO) {
                    info = true;
                    banner = ev.text;
                    language = ev.state;
                }
            }
            os_sleep_ms(2);
        }
    }
    EXPECT(info, "the kernel answers kernel_info over the hand-written ZMTP");
    EXPECT(published, "what it publishes arrives on the subscription");
    EXPECT(jupyter_connected(g_client), "the four channels shook hands");
    EXPECT(str_eq(language, S("python")), "it says its language is python");
    printf("      %.*s\n", (int)MIN(banner.len, str_find_char(banner, '\n')), banner.ptr);
    if (!info || !published) {
        Str said = S("");
        os_read_file(g_arena, log, &said);
        printf("the kernel said: %.*s\nthe client said: %s\n", STR_ARG(said),
               jupyter_failure(g_client));
        goto end;
    }

    char id[JUPYTER_ID_LEN + 1];
    Seen s = run("import sys\nx = 41\nprint('hi')\nprint('warn', file=sys.stderr)\nx + 1",
                 JUPYTER_REPLY, id);
    EXPECT(s.done && find(&s, JUPYTER_REPLY)->ok, "a cell runs and is answered");
    EXPECT(find(&s, JUPYTER_INPUT)->count >= 1, "the kernel gives the cell a count");
    EXPECT(str_eq(printed(&s, false), S("hi\n")), "what it prints arrives as stdout");
    EXPECT(str_eq(printed(&s, true), S("warn\n")), "and as stderr");
    EXPECT(str_find(find(&s, JUPYTER_OUTPUT)->output, S("\"text/plain\":\"42\"")) != STR_NPOS,
           "its value is an execute_result a notebook can keep");

    // A message larger than a short frame, both ways.
    Str big = str_fmt(g_arena, "s = '%s'\nprint(len(s) * 400)\nprint(s * 400)",
                      "0123456789012345678901234567890123456789012345678901234567890123456789"
                      "0123456789012345678901234567890123456789012345678901234567890123456789"
                      "0123456789012345678901234567890123456789012345678901234567890123456789"
                      "0123456789012345678901234567890123456789012345678901234567890123456789");
    s = run(str_cstr(g_arena, big), JUPYTER_REPLY, id);
    EXPECT(s.done && printed(&s, false).len == 7 + 280 * 400 + 1,
           "long frames are sent and received whole");

    s = run("1 / 0", JUPYTER_REPLY, id);
    EXPECT(s.done && !find(&s, JUPYTER_REPLY)->ok, "an error is answered as one");
    EXPECT(str_find(find(&s, JUPYTER_OUTPUT)->output, S("\"ename\":\"ZeroDivisionError\"")) !=
               STR_NPOS,
           "with its name and traceback");

    s = run("from IPython.display import display, Image, HTML\n"
            "import base64\n"
            "display(Image(data=base64.b64decode('"
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4"
            "2mP8z8DwHwAFBQIAX8jx0gAAAABJRU5ErkJggg=='), format='png'))\n"
            "HTML('<b>x</b>')",
            JUPYTER_REPLY, id);
    bool png = false, html = false;
    for (u32 i = 0; i < s.count; i++) {
        png |= str_find(s.events[i].output, S("\"image/png\":\"iVBOR")) != STR_NPOS;
        html |= str_find(s.events[i].output, S("\"text/html\":\"<b>x</b>\"")) != STR_NPOS;
    }
    EXPECT(png, "a picture arrives as image/png");
    EXPECT(html, "a value in HTML arrives as text/html");

    s = run("name = input('Who? ')\nprint('hello', name)", JUPYTER_ASKS, id);
    EXPECT(s.done && str_eq(find(&s, JUPYTER_ASKS)->text, S("Who? ")),
           "input() asks on the stdin channel");
    jupyter_send(g_client, JUPYTER_STDIN, "input_reply", jupyter_input_content(g_arena, S("Ada")),
                 NULL);
    s = gather(id, JUPYTER_REPLY, 30);
    EXPECT(s.done && str_eq(printed(&s, false), S("hello Ada\n")), "and takes the line it is sent");

    s = run("import time\nprint('sleeping')\ntime.sleep(60)", JUPYTER_STREAM, id);
    EXPECT(s.done, "a long cell starts");
    process_interrupt(g_process);
    s = gather(id, JUPYTER_REPLY, 30);
    EXPECT(s.done && str_find(find(&s, JUPYTER_OUTPUT)->output, S("KeyboardInterrupt")) != STR_NPOS,
           "an interrupt ends it with KeyboardInterrupt");
    s = run("x", JUPYTER_REPLY, id);
    EXPECT(str_find(find(&s, JUPYTER_OUTPUT)->output, S("\"text/plain\":\"41\"")) != STR_NPOS,
           "and the kernel goes on, with what it had");

    tables();

    jupyter_send(g_client, JUPYTER_CONTROL, "shutdown_request",
                 jupyter_shutdown_content(g_arena, false), id);
    s = gather(id, JUPYTER_DONE, 10);
    EXPECT(s.done, "asked to leave on the control channel, it answers");
end:
    jupyter_client_free(g_client);
    process_terminate(g_process);
    process_stop(g_process, 2000);
    os_remove_file(file);
    os_remove_file(log);
    arena_free(g_arena);
    printf(g_failed ? "%d failed\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
