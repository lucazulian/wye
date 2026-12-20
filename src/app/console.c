// SQL consoles. A console is a SQL file bound to a data source (and maybe a schema) with a
// connection of its own: the file of the source under <config>/consoles, opened from the
// Database panel, or any SQL file the person binds with "Choose Data Source". Cmd+Enter runs
// the statement under the cursor, or the selection; before anything is sent the tokenizer of
// db/sql.c says what each statement does, and the safety rules refuse or ask. Results open as
// grids in the dock, one per result, beside an Output tab that says what each statement did.
//
// Explain Plan and Explain Analyze send the statement inside an EXPLAIN (db/plan.c builds it)
// and show the answer as a plan (plan_view.c) in a tab of the dock, one per console, where the
// next plan is compared with it. ANALYZE runs the statement: one that writes is refused on a
// read-only source, and elsewhere asks first and runs in a transaction that is rolled back.
#include "app/database.h"

#include "db/plan.h"
#include "db/sql.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONSOLE_MAX_STATEMENTS 64
#define HISTORY_MAX 500

typedef struct ConsoleRun {
    u64 request;
    Anchor start;  // where the text that ran begins in the document
    char *sql;     // what ran
    bool multi;    // several statements, through the simple protocol
    u32 statement; // of the result being received
    u64 grid;      // the grid of that result, 0 before its columns
    u32 results;   // grids made so far
    SqlRange ranges[CONSOLE_MAX_STATEMENTS];
    u32 range_count;
    bool failed;
    // An EXPLAIN of `sql`: PLAN_* flags, what was sent, where the statement starts in it, and
    // the answer as it arrives.
    u8 plan;
    char *sent;
    u32 prefix;
    ByteBuf plan_json;
} ConsoleRun;

enum {
    PLAN_EXPLAIN = 1,  // the run is an EXPLAIN
    PLAN_ANALYZE = 2,  // with ANALYZE: the statement runs
    PLAN_ROLLBACK = 4, // inside BEGIN and ROLLBACK: the statement writes
};

struct Console {
    u64 id;
    OpenDoc *od;
    char source[64];
    char schema[64];
    bool schema_sent; // on this connection
    DbLink link;
    Array(ConsoleRun) runs;
    // What waits for the connection: the text, where it starts, and whether it is several.
    char *queued;
    Anchor queued_at;
    bool queued_multi;
    u8 queued_plan;
};

// What a confirmed run carries while the question is open.
struct ConsoleConfirm {
    u64 console;
    char *sql;
    Anchor at;
    bool multi;
    u8 plan;
};

static struct ConsoleConfirm *console_confirm_of(App *app) {
    if (!app->console_confirm) {
        app->console_confirm = calloc(1, sizeof *app->console_confirm);
        ASSERT(app->console_confirm);
    }
    return app->console_confirm;
}

u64 console_id(const Console *c) {
    return c->id;
}

DbLink *console_link(Console *c) {
    return &c->link;
}

DbSource *console_source(App *app, Console *c) {
    return database_source(app, str_from_cstr(c->source));
}

Console *console_find(App *app, u64 id) {
    Database *d = database_of(app);
    for (usize i = 0; d && i < d->consoles.len; i++)
        if (d->consoles.items[i]->id == id) return d->consoles.items[i];
    return NULL;
}

Console *console_bound(App *app, const OpenDoc *od) {
    Database *d = database_of(app);
    for (usize i = 0; d && i < d->consoles.len; i++)
        if (d->consoles.items[i]->od == od) return d->consoles.items[i];
    return NULL;
}

static Console *bind(App *app, OpenDoc *od, const char *source) {
    Database *d = database_of(app);
    Console *c = console_bound(app, od);
    if (c && strcmp(c->source, source)) {
        database_link_close(app, &c->link);
        c->schema[0] = 0;
    }
    if (!c) {
        c = calloc(1, sizeof *c);
        ASSERT(c);
        c->id = d->next_id++;
        c->od = od;
        array_push(&d->consoles, c);
    }
    snprintf(c->source, sizeof c->source, "%s", source);
    app->dirty = true;
    return c;
}

// The file of a source's console: <config>/consoles/<name>.sql.
static Str console_path(Arena *arena, const char *source) {
    return str_fmt(arena, "%.*s/consoles/%s.sql", STR_ARG(config_dir(arena)), source);
}

// A console file opened some other way (a restored session) is bound by its name.
Console *console_of(App *app, const OpenDoc *od) {
    Console *c = console_bound(app, od);
    if (c || !od->path || !database_of(app)) return c;
    const char *slash = strrchr(od->path, '/');
    usize len = strlen(od->path);
    if (!slash || len < 4 || strcmp(od->path + len - 4, ".sql")) return NULL;
    char name[64];
    snprintf(name, sizeof name, "%.*s", (int)MIN((usize)(od->path + len - 4 - slash - 1), 63),
             slash + 1);
    ArenaMark scratch = scratch_begin(NULL);
    bool ours = str_eq(console_path(scratch.arena, name), str_from_cstr(od->path));
    scratch_end(scratch);
    if (!ours || !database_source(app, str_from_cstr(name))) return NULL;
    return bind(app, (OpenDoc *)od, name);
}

Tab *console_open(App *app, DbSource *s, const char *schema) {
    ArenaMark scratch = scratch_begin(NULL);
    os_make_dir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/consoles",
                                                STR_ARG(config_dir(scratch.arena)))));
    char *path = str_cstr(scratch.arena, console_path(scratch.arena, s->cfg.name));
    // Kept: what was typed is there the next time.
    if (!os_file_info(path).exists) os_write_file(path, S(""));
    Tab *t = app_open_path(app, path);
    scratch_end(scratch);
    if (!t) {
        app_set_status(app, "cannot open the console of %s", s->cfg.name);
        return NULL;
    }
    Console *c = bind(app, t->od, s->cfg.name);
    if (schema && strcmp(c->schema, schema)) {
        snprintf(c->schema, sizeof c->schema, "%s", schema);
        c->schema_sent = false;
    }
    app->win->focus = FOCUS_EDITOR;
    return t;
}

static void run_free(ConsoleRun *r) {
    free(r->sql);
    free(r->sent);
    array_free(&r->plan_json);
    r->sql = r->sent = NULL;
}

void console_free(App *app, Console *c) {
    Database *d = database_of(app);
    database_link_close(app, &c->link);
    for (usize i = 0; i < c->runs.len; i++) run_free(&c->runs.items[i]);
    array_free(&c->runs);
    free(c->queued);
    for (usize i = 0; i < d->consoles.len; i++)
        if (d->consoles.items[i] == c) {
            array_remove(&d->consoles, i);
            break;
        }
    free(c);
}

void console_shutdown(App *app) {
    struct ConsoleConfirm *cf = console_confirm_of(app);
    Database *d = database_of(app);
    if (!d) return;
    while (d->consoles.len) console_free(app, d->consoles.items[0]);
    array_free(&d->consoles);
    free(cf->sql);
    cf->sql = NULL;
}

bool console_is_sql(App *app, const OpenDoc *od) {
    const Language *l = od ? app_doc_language(app, od) : NULL;
    return l && str_eq(language_name(l), S("sql"));
}

// --- history -----------------------------------------------------------------------------

static void history_add(App *app, const char *source, const char *sql) {
    Database *d = database_of(app);
    // The same statement again moves to the end.
    for (u32 i = 0; i < d->history_len; i++) {
        if (strcmp(d->history[i].source, source) || strcmp(d->history[i].sql, sql)) continue;
        free(d->history[i].sql);
        memmove(&d->history[i], &d->history[i + 1], (d->history_len - i - 1) * sizeof *d->history);
        d->history_len--;
        break;
    }
    if (d->history_len == HISTORY_MAX) {
        free(d->history[0].sql);
        memmove(&d->history[0], &d->history[1], (HISTORY_MAX - 1) * sizeof *d->history);
        d->history_len--;
    }
    if (d->history_len == d->history_cap) {
        d->history_cap = d->history_cap ? d->history_cap * 2 : 32;
        d->history = realloc(d->history, d->history_cap * sizeof *d->history);
        ASSERT(d->history);
    }
    snprintf(d->history[d->history_len].source, sizeof d->history[0].source, "%s", source);
    d->history[d->history_len].sql = strdup(sql);
    d->history_len++;
}

// --- results -----------------------------------------------------------------------------

static ConsoleRun *run_of(Console *c, u64 request) {
    for (usize i = 0; i < c->runs.len; i++)
        if (c->runs.items[i].request == request) return &c->runs.items[i];
    return NULL;
}

// The first line of a statement, for the Output tab.
static void first_line(const char *sql, char *out, usize cap) {
    while (*sql == ' ' || *sql == '\n' || *sql == '\t' || *sql == '\r') sql++;
    usize n = strcspn(sql, "\n");
    snprintf(out, cap, "%.*s%s", (int)MIN(n, 80), sql, n > 80 || sql[n] ? " …" : "");
}

// A grid in the dock for a result: the last one of this console that is not pinned, or a new
// one. The keyboard stays in the console.
static Grid *result_grid(App *app, Console *c, ConsoleRun *run) {
    Pane *dock = app->win->dock;
    Tab *reuse = NULL;
    u32 seen = 0;
    for (usize i = 0; i < dock->tabs.len; i++) {
        Tab *t = dock->tabs.items[i];
        if (t->kind != TAB_GRID || !t->grid || t->pinned || grid_console(t->grid) != c->id ||
            grid_plan(t->grid))
            continue;
        if (seen++ == run->results) {
            reuse = t;
            break;
        }
    }
    run->results++;
    if (reuse) {
        // Shown in the dock, without taking the keyboard from the console.
        for (usize i = 0; i < dock->tabs.len; i++)
            if (dock->tabs.items[i] == reuse) dock->active = (u32)i;
        app->win->dock_visible = true;
        return reuse->grid;
    }
    char title[160];
    if (run->results > 1)
        snprintf(title, sizeof title, "Result %u · %s", run->results, c->source);
    else
        snprintf(title, sizeof title, "Result · %s", c->source);
    Pane *pane = app->win->active_pane;
    u32 active = pane->active;
    OpenDoc *od = app_add_virtual(app, doc_new(1), title);
    Tab *t = app_dock_tab(app, od);
    t->kind = TAB_GRID;
    t->grid = grid_new(app, GRID_RESULT, c->source);
    if (pane != dock) app_activate(app, pane, active);
    app->win->focus = FOCUS_EDITOR;
    return t->grid;
}

// Puts the cursor where the server says the error is.
static void mark_error(App *app, Console *c, ConsoleRun *run, u32 position) {
    if (!position || !run->sql) return;
    Tab *t = app_view_of(app, c->od);
    if (!t) return;
    u32 start = buf_anchor_offset(c->od->doc->buf, run->start);
    // The server counts in what was sent: an EXPLAIN has the statement after a prefix.
    u32 at = sql_position_offset(str_from_cstr(run->sent ? run->sent : run->sql), position);
    at = MIN(at >= run->prefix ? at - run->prefix : 0, (u32)strlen(run->sql));
    u32 len = buf_len(c->od->doc->buf);
    editor_set_cursor(t->ed, MIN(start + at, len));
    t->view.seen_revision = 0;
}

// The tab of the dock that shows this console's plans: the one it has, unless pinned, or a new
// one. The keyboard stays in the console.
static Grid *plan_grid(App *app, Console *c) {
    Pane *dock = app->win->dock;
    for (usize i = 0; i < dock->tabs.len; i++) {
        Tab *t = dock->tabs.items[i];
        // Of this console while it is bound to this source: a plan is compared with the
        // one before it, which must be of the same database.
        if (t->kind != TAB_GRID || !t->grid || t->pinned || grid_console(t->grid) != c->id ||
            !grid_plan(t->grid) || strcmp(grid_source(t->grid), c->source))
            continue;
        dock->active = (u32)i;
        app->win->dock_visible = true;
        return t->grid;
    }
    char title[160];
    snprintf(title, sizeof title, "Plan · %s", c->source);
    Pane *pane = app->win->active_pane;
    u32 active = pane->active;
    OpenDoc *od = app_add_virtual(app, doc_new(1), title);
    Tab *t = app_dock_tab(app, od);
    t->kind = TAB_GRID;
    t->grid = grid_new(app, GRID_PLAN, c->source);
    if (pane != dock) app_activate(app, pane, active);
    app->win->focus = FOCUS_EDITOR;
    return t->grid;
}

static void error_output(App *app, Console *c, ConsoleRun *run, const PgEvent *e, Str msg) {
    char line[120];
    first_line(run->sql, line, sizeof line);
    database_output(app, "%s> %s%s  —  ERROR%s%.*s: %.*s%s%.*s", c->source,
                    !run->plan                 ? ""
                    : run->plan & PLAN_ANALYZE ? "EXPLAIN ANALYZE "
                                               : "EXPLAIN ",
                    line, e->has_notice && e->notice.code.len ? " " : "",
                    STR_ARG(e->has_notice ? e->notice.code : S("")), STR_ARG(msg),
                    e->has_notice && e->notice.hint.len ? " (hint: " : "",
                    STR_ARG(e->has_notice ? e->notice.hint : S("")));
    app_set_status(app, "%.*s", STR_ARG(msg));
    if (e->has_notice) mark_error(app, c, run, e->notice.position);
}

// The events of an EXPLAIN: its one row is the plan, which goes to the console's plan tab.
static void plan_event(App *app, Console *c, ConsoleRun *run, const PgEvent *e) {
    Grid *g = run->grid ? grid_find(app, run->grid) : NULL;
    PlanView *view = g ? grid_plan(g) : NULL;
    const char *what = run->plan & PLAN_ANALYZE ? "EXPLAIN ANALYZE" : "EXPLAIN";
    switch (e->kind) {
    case PG_EV_ROWS:
        // Inside BEGIN and ROLLBACK the EXPLAIN is the second statement: only its rows count.
        if ((run->plan & PLAN_ROLLBACK) && e->statement != 1) break;
        // FORMAT JSON answers one row of one column; more rows would be more of the text.
        for (u32 r = 0; e->page && e->page->cols && r < e->page->rows; r++) {
            Str cell = e->page->cells[(usize)r * e->page->cols];
            if (run->plan_json.len) array_push(&run->plan_json, '\n');
            array_append(&run->plan_json, cell.ptr, cell.len);
        }
        break;
    case PG_EV_COMPLETE: {
        // BEGIN and ROLLBACK complete too, without rows.
        if (!run->plan_json.len || run->failed) break;
        char line[120];
        first_line(run->sql, line, sizeof line);
        Str json = {(const char *)run->plan_json.items, run->plan_json.len};
        if (view && plan_view_set(view, json, run->sql)) {
            database_output(app, "%s> %s %s  —  plan · %.0f ms", c->source, what, line,
                            (f64)e->elapsed_ns / 1e6);
        } else {
            database_output(app, "%s> %s %s  —  the answer is not a plan", c->source, what, line);
            app_set_status(app, "the answer is not a plan");
        }
        array_clear(&run->plan_json);
        break;
    }
    case PG_EV_NOTICE:
        database_output(app, "%s> %.*s: %.*s", c->source, STR_ARG(e->notice.severity),
                        STR_ARG(e->notice.message));
        break;
    case PG_EV_ERROR: {
        run->failed = true;
        Str msg = e->has_notice && e->notice.message.len ? e->notice.message : e->text;
        if (view) plan_view_failed(view, msg);
        error_output(app, c, run, e, msg);
        break;
    }
    case PG_EV_DONE:
        if (view && plan_view_waiting(view)) plan_view_failed(view, S("no plan came"));
        // A statement that failed inside BEGIN left the transaction open and aborted.
        if (run->failed && (run->plan & PLAN_ROLLBACK) && c->link.conn) {
            PgQuery q = {.sql = S("ROLLBACK")};
            database_link_run(app, &c->link, &q, (DbPending){.kind = WAIT_QUIET});
        }
        run_free(run);
        array_remove(&c->runs, (usize)(run - c->runs.items));
        break;
    default:
        break;
    }
    app->dirty = true;
}

void console_event(App *app, Console *c, const PgEvent *e, DbPending *p) {
    UNUSED(p);
    ConsoleRun *run = run_of(c, e->request);
    if (!run) return;
    if (run->plan) {
        plan_event(app, c, run, e);
        return;
    }
    Grid *g = run->grid ? grid_find(app, run->grid) : NULL;
    switch (e->kind) {
    case PG_EV_COLUMNS:
        if (run->multi && e->statement != run->statement) run->statement = e->statement;
        g = result_grid(app, c, run);
        run->grid = grid_id(g);
        grid_begin(g, e->request, c->id);
        grid_columns(g, e->columns, e->column_count);
        break;
    case PG_EV_ROWS:
        if (g) {
            grid_rows(app, g, e->page);
            ((PgEvent *)e)->page = NULL;
        }
        break;
    case PG_EV_SUSPENDED:
        if (g) grid_suspended(g);
        break;
    case PG_EV_COMPLETE: {
        u32 k = run->multi ? MIN(e->statement, run->range_count ? run->range_count - 1 : 0) : 0;
        char line[120];
        if (run->multi && run->range_count) {
            char one[1024];
            const SqlRange *rg = &run->ranges[k];
            snprintf(one, sizeof one, "%.*s", (int)MIN(rg->end - rg->start, 1023),
                     run->sql + rg->start);
            first_line(one, line, sizeof line);
        } else {
            first_line(run->sql, line, sizeof line);
        }
        // The grid is done now: once run->grid is cleared, the run's end no longer finds it.
        if (g && grid_request(g) == e->request) {
            grid_complete(g, e->text, e->rows, e->truncated, e->elapsed_ns);
            grid_done(app, g, WAIT_CONSOLE);
        }
        database_output(app, "%s> %s  —  %.*s%s · %.0f ms", c->source, line, STR_ARG(e->text),
                        e->truncated ? " (rows left out)" : "", (f64)e->elapsed_ns / 1e6);
        run->grid = 0; // the next result of the run gets a grid of its own
        break;
    }
    case PG_EV_NOTICE:
        database_output(app, "%s> %.*s: %.*s", c->source, STR_ARG(e->notice.severity),
                        STR_ARG(e->notice.message));
        break;
    case PG_EV_ERROR: {
        run->failed = true;
        Str msg = e->has_notice && e->notice.message.len ? e->notice.message : e->text;
        if (g) grid_error(g, msg);
        error_output(app, c, run, e, msg);
        break;
    }
    case PG_EV_DONE:
        if (g) grid_done(app, g, WAIT_CONSOLE);
        history_add(app, c->source, run->sql);
        run_free(run);
        array_remove(&c->runs, (usize)(run - c->runs.items));
        break;
    default:
        break;
    }
    app->dirty = true;
}

void console_link_lost(App *app, Console *c, const char *why) {
    for (usize i = 0; i < c->runs.len; i++) {
        ConsoleRun *run = &c->runs.items[i];
        Grid *g = run->grid ? grid_find(app, run->grid) : NULL;
        if (g) grid_lost(g, why);
        run_free(run);
    }
    array_clear(&c->runs);
    // Grids still holding a portal of this connection hold nothing now.
    Database *d = database_of(app);
    for (usize i = 0; i < d->grids.len; i++)
        if (grid_console(d->grids.items[i]) == c->id && grid_waiting(d->grids.items[i]))
            grid_lost(d->grids.items[i], why);
    database_output(app, "%s> %s", c->source, why);
    c->schema_sent = false;
}

void console_source_gone(App *app, const char *source, const char *why) {
    Database *d = database_of(app);
    for (usize i = 0; d && i < d->consoles.len; i++) {
        Console *c = d->consoles.items[i];
        if (strcmp(c->source, source)) continue;
        if (c->link.conn || c->runs.len) console_link_lost(app, c, why);
        database_link_close(app, &c->link);
        free(c->queued);
        c->queued = NULL;
    }
}

void console_fetch(App *app, Grid *g) {
    Console *c = console_find(app, grid_console(g));
    if (c && c->link.conn) db_fetch(c->link.conn, grid_request(g));
}

void console_finish(App *app, Grid *g) {
    Console *c = console_find(app, grid_console(g));
    if (c && c->link.conn) db_finish(c->link.conn, grid_request(g));
}

// --- running -----------------------------------------------------------------------------

static SqlDialect dialect_of(App *app, Console *c) {
    DbSource *s = console_source(app, c);
    return s ? s->cfg.driver : SQL_POSTGRES;
}

// The schema chosen for the console, as the session's default: PostgreSQL's search_path and
// MySQL's current database. SQL Server and SQLite have no such setting; there the choice only
// narrows completion.
static void send_schema(App *app, Console *c) {
    if (!c->schema[0] || c->schema_sent || !c->link.conn) return;
    SqlDialect d = dialect_of(app, c);
    if (d == SQL_SQLSERVER || d == SQL_SQLITE) {
        c->schema_sent = true;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str q = sql_quote_ident(scratch.arena, d, str_from_cstr(c->schema));
    // MySQL's schemas are its databases.
    PgQuery query = {.sql = d == SQL_MYSQL
                                ? str_fmt(scratch.arena, "USE %.*s", STR_ARG(q))
                                : str_fmt(scratch.arena, "SET search_path TO %.*s", STR_ARG(q))};
    database_link_run(app, &c->link, &query, (DbPending){.kind = WAIT_QUIET});
    c->schema_sent = true;
    scratch_end(scratch);
}

// Sends the EXPLAIN of a statement; its answer goes to the console's plan tab.
static void send_plan(App *app, Console *c, const char *sql, Anchor at, u8 plan) {
    ArenaMark scratch = scratch_begin(NULL);
    Str built;
    const char *why = NULL;
    Str statement = str_from_cstr(sql);
    if (!plan_explain_sql(scratch.arena, statement, plan & PLAN_ANALYZE, plan & PLAN_ROLLBACK,
                          &built, &why)) {
        app_set_status(app, "%s", why);
        scratch_end(scratch);
        return;
    }
    send_schema(app, c);
    ConsoleRun run = {.start = at, .sql = strdup(sql), .plan = plan};
    run.sent = strdup(str_cstr(scratch.arena, built));
    // The statement is sent as it is, somewhere after the EXPLAIN.
    usize prefix = str_find(built, str_trim(statement));
    run.prefix = prefix == STR_NPOS ? 0 : (u32)prefix;
    run.multi = (plan & PLAN_ROLLBACK) != 0;
    PgQuery q = {.sql = built, .simple = run.multi};
    run.request = database_link_run(app, &c->link, &q, (DbPending){.kind = WAIT_CONSOLE});
    scratch_end(scratch);
    if (!run.request) {
        run_free(&run);
        return;
    }
    Grid *g = plan_grid(app, c);
    run.grid = grid_id(g);
    grid_plan_begin(g, run.request, c->id);
    array_push(&c->runs, run);
}

static void send(App *app, Console *c, const char *sql, Anchor at, bool multi, u8 plan) {
    if (plan) {
        send_plan(app, c, sql, at, plan);
        return;
    }
    send_schema(app, c);
    ConsoleRun run = {.start = at, .sql = strdup(sql), .multi = multi};
    if (multi)
        run.range_count = MIN(
            sql_split(dialect_of(app, c), str_from_cstr(sql), run.ranges, CONSOLE_MAX_STATEMENTS),
            CONSOLE_MAX_STATEMENTS);
    PgQuery q = {.sql = str_from_cstr(sql), .page_rows = multi ? 0 : 500, .simple = multi};
    run.request = database_link_run(app, &c->link, &q, (DbPending){.kind = WAIT_CONSOLE});
    if (!run.request) {
        run_free(&run);
        return;
    }
    array_push(&c->runs, run);
}

// Sends now, or once connected.
static void run_or_queue(App *app, Console *c, const char *sql, Anchor at, bool multi, u8 plan) {
    DbSource *s = console_source(app, c);
    if (!s) {
        app_set_status(app, "the data source \"%s\" is not in the settings", c->source);
        return;
    }
    if (c->link.state == LINK_READY || c->link.state == LINK_CONNECTING) {
        send(app, c, sql, at, multi, plan);
        return;
    }
    free(c->queued);
    c->queued = strdup(sql);
    c->queued_at = at;
    c->queued_multi = multi;
    c->queued_plan = plan;
    if (!database_link_start(app, s, &c->link)) {
        database_output(app, "%s> %s", c->source, c->link.error);
        free(c->queued);
        c->queued = NULL;
    }
}

static void confirm_answer(App *app, const PickItem *item, Str text) {
    struct ConsoleConfirm *cf = console_confirm_of(app);
    UNUSED(text);
    Console *c = console_find(app, cf->console);
    if (item->ref == 0 && c && cf->sql) {
        run_or_queue(app, c, cf->sql, cf->at, cf->multi, cf->plan);
    } else if (c) {
        char line[120];
        first_line(cf->sql ? cf->sql : "", line, sizeof line);
        database_output(app, "%s> %s  —  not run", c->source, line);
    }
    free(cf->sql);
    cf->sql = NULL;
}

// The safety rules: on a read-only source a statement that writes is refused; on a writable
// one DROP, TRUNCATE, ALTER and UPDATE or DELETE without WHERE ask first, and on a production
// source every write does.
static void run_text(App *app, Console *c, Str text, u32 start) {
    struct ConsoleConfirm *cf = console_confirm_of(app);
    DbSource *s = console_source(app, c);
    if (!s) return;
    SqlRange ranges[CONSOLE_MAX_STATEMENTS];
    u32 n = sql_split(s->cfg.driver, text, ranges, CONSOLE_MAX_STATEMENTS);
    if (!n) {
        app_set_status(app, "no statement here");
        return;
    }
    if (n > CONSOLE_MAX_STATEMENTS) {
        app_set_status(app, "more than %d statements at once: run them in parts",
                       CONSOLE_MAX_STATEMENTS);
        return;
    }
    char question[300] = "";
    for (u32 i = 0; i < n; i++) {
        Str one = str_sub(text, ranges[i].start, ranges[i].end);
        SqlInfo info = sql_classify(s->cfg.driver, one);
        if (info.kind != SQL_WRITE) continue;
        if (s->cfg.read_only) {
            char line[120];
            ArenaMark scratch = scratch_begin(NULL);
            first_line(str_cstr(scratch.arena, one), line, sizeof line);
            scratch_end(scratch);
            database_output(app,
                            "%s> %s  —  refused: %s is not a statement that only reads, and "
                            "the data source is read-only (\"read_only\": false in its "
                            "settings allows writing)",
                            c->source, line, info.verb[0] ? info.verb : "it");
            app_set_status(app,
                           "refused: \"%s\" is read-only (\"read_only\": false allows "
                           "writing)",
                           c->source);
            return;
        }
        if (!question[0] && info.dangerous)
            snprintf(question, sizeof question, "%s. Run it on \"%s\"%s?", info.why, c->source,
                     s->cfg.production ? " (production)" : "");
        else if (!question[0] && s->cfg.production)
            snprintf(question, sizeof question, "Run %s on the production data source \"%s\"?",
                     info.verb[0] ? info.verb : "a statement that writes", c->source);
    }
    // Every statement as it was typed, from the first to the last.
    Str sql = str_sub(text, ranges[0].start, ranges[n - 1].end);
    Anchor at = buf_anchor_at(c->od->doc->buf, start + ranges[0].start, BIAS_LEFT);
    ArenaMark scratch = scratch_begin(NULL);
    char *csql = str_cstr(scratch.arena, sql);
    if (question[0]) {
        free(cf->sql);
        cf->console = c->id;
        cf->sql = strdup(csql);
        cf->at = at;
        cf->multi = n > 1;
        cf->plan = 0;
        static const char *const choices[] = {"Run", "Cancel"};
        app_ask(app, question, choices, 2, confirm_answer);
    } else {
        run_or_queue(app, c, csql, at, n > 1, 0);
    }
    scratch_end(scratch);
}

// The plan of one statement. EXPLAIN alone runs nothing; with ANALYZE the statement runs, so
// one that writes is refused on a read-only source, and elsewhere asks first and is rolled
// back.
static void explain_text(App *app, Console *c, Str text, u32 start, bool analyze) {
    struct ConsoleConfirm *cf = console_confirm_of(app);
    DbSource *s = console_source(app, c);
    if (!s) return;
    if (s->cfg.driver != SQL_POSTGRES) {
        app_set_status(app, "query plans are shown for PostgreSQL sources only");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str built;
    const char *why = NULL;
    if (!plan_explain_sql(scratch.arena, text, analyze, false, &built, &why)) {
        app_set_status(app, "%s", why);
        scratch_end(scratch);
        return;
    }
    SqlRange range;
    sql_split(dialect_of(app, c), text, &range, 1);
    Str one = str_sub(text, range.start, range.end);
    char *csql = str_cstr(scratch.arena, one);
    Anchor at = buf_anchor_at(c->od->doc->buf, start + range.start, BIAS_LEFT);
    SqlInfo info = sql_classify(dialect_of(app, c), one);
    u8 plan = PLAN_EXPLAIN | (analyze ? PLAN_ANALYZE : 0);
    if (analyze && info.kind == SQL_WRITE) {
        char line[120];
        first_line(csql, line, sizeof line);
        if (s->cfg.read_only) {
            database_output(app,
                            "%s> EXPLAIN ANALYZE %s  —  refused: ANALYZE runs the statement, "
                            "%s is not one that only reads, and the data source is read-only "
                            "(Explain Plan shows its plan without running it)",
                            c->source, line, info.verb[0] ? info.verb : "it");
            app_set_status(app,
                           "refused: Explain Analyze would run %s on the read-only \"%s\"; "
                           "Explain Plan does not run it",
                           info.verb[0] ? info.verb : "the statement", c->source);
            scratch_end(scratch);
            return;
        }
        char question[300];
        snprintf(question, sizeof question,
                 "Explain Analyze runs this %s on \"%s\"%s, then rolls its changes back. Run "
                 "it?",
                 info.verb[0] ? info.verb : "statement", c->source,
                 s->cfg.production ? " (production)" : "");
        free(cf->sql);
        cf->console = c->id;
        cf->sql = strdup(csql);
        cf->at = at;
        cf->multi = false;
        cf->plan = plan | PLAN_ROLLBACK;
        static const char *const choices[] = {"Run", "Cancel"};
        app_ask(app, question, choices, 2, confirm_answer);
    } else {
        run_or_queue(app, c, csql, at, false, plan);
    }
    scratch_end(scratch);
}

// The text to run in a tab: the selection, or the statement under the cursor. `explain` is 0
// to run it, 1 for its plan, 2 for its plan with ANALYZE.
static void run_in(App *app, Tab *t, Console *c, int explain) {
    ArenaMark scratch = scratch_begin(NULL);
    // The console file of a source is saved as it is used, as a scratch pad would be; another
    // SQL file of the project is the person's to save.
    if (t->od->path && app_is_dirty(t->od) &&
        str_eq(console_path(scratch.arena, c->source), str_from_cstr(t->od->path)))
        app_save_now(app, t->od);
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    SelRange sel = editor_sel(t->ed, 0);
    SqlRange r = {sel.start, sel.end};
    if (sel.end <= sel.start &&
        !sql_statement_at(dialect_of(app, c), text, sel_head(editor_primary(t->ed)), &r))
        app_set_status(app, "no statement here");
    else if (explain)
        explain_text(app, c, str_sub(text, r.start, r.end), r.start, explain == 2);
    else
        run_text(app, c, str_sub(text, r.start, r.end), r.start);
    scratch_end(scratch);
}


static void source_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Database *d = database_of(app);
    Tab *t = app_text_tab(app);
    if (!t || item->ref >= d->sources.len) return;
    Console *c = bind(app, t->od, d->sources.items[item->ref]->cfg.name);
    if (app->win->asked.console_run) run_in(app, t, c, app->win->asked.console_explain);
    app->win->asked.console_run = false;
}

static void choose_source(App *app, bool run_after, int explain) {
    Database *d = database_of(app);
    if (!d->sources.len) {
        app_set_status(app, "no data sources: add one to \"data_sources\" in the settings");
        return;
    }
    Picker *p = &app->win->picker;
    picker_open_list(app, "Data source for this SQL", source_answer);
    array_clear(&p->all);
    for (usize i = 0; i < d->sources.len; i++) {
        const DataSource *cfg = &d->sources.items[i]->cfg;
        PickItem it = {.ref = (u32)i};
        snprintf(it.label, sizeof it.label, "%s", cfg->name);
        snprintf(it.detail, sizeof it.detail, "%s@%s%s", cfg->database, cfg->host,
                 cfg->production ? " PROD" : "");
        array_push(&p->all, it);
    }
    p->seen_edits = (usize)-1;
    app->win->asked.console_run = run_after;
    app->win->asked.console_explain = explain;
    app->win->asked.console = 0;
}

static void schema_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Tab *t = app_text_tab(app);
    Console *c = t ? console_bound(app, t->od) : NULL;
    if (!c) return;
    Str name = str_trim(text.len ? text : str_from_cstr(item->label));
    if (item->label[0] && !text.len) name = str_from_cstr(item->label);
    snprintf(c->schema, sizeof c->schema, "%.*s", (int)MIN(name.len, 63), name.ptr);
    c->schema_sent = false;
    if (c->link.state == LINK_READY) send_schema(app, c);
    app->dirty = true;
}

static void choose_schema(App *app, Console *c) {
    DbSource *s = console_source(app, c);
    Picker *p = &app->win->picker;
    picker_open_list(app, "Schema (search_path) of this console", schema_answer);
    p->free_text = true;
    array_clear(&p->all);
    if (s && s->catalog_ready) {
        const CatNode *root = s->catalog.root;
        for (usize i = 0; i < root->children.len; i++) {
            const CatNode *db = root->children.items[i];
            if (!db->current) continue;
            for (usize k = 0; k < db->children.len; k++) {
                PickItem it = {.ref = (u32)k};
                snprintf(it.label, sizeof it.label, "%s", db->children.items[k]->name);
                array_push(&p->all, it);
            }
        }
    }
    p->seen_edits = (usize)-1;
}

static void history_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Database *d = database_of(app);
    Tab *t = app_text_tab(app);
    if (!t || item->ref >= d->history_len) return;
    // On a line of its own, at the end of the file.
    Buffer *b = t->od->doc->buf;
    u32 len = buf_len(b);
    char last = 0;
    if (len) rope_read(buf_text(b), len - 1, len, &last);
    ArenaMark scratch = scratch_begin(NULL);
    Str add = str_fmt(scratch.arena, "%s%s;\n", len && last != '\n' ? "\n" : "",
                      d->history[item->ref].sql);
    Replacement edit = {len, len, add};
    app_edit_doc(app, t->od, &edit, 1);
    editor_set_cursor(t->ed, len + (u32)add.len - 2);
    scratch_end(scratch);
}

static void history_pick(App *app, Console *c) {
    Database *d = database_of(app);
    Picker *p = &app->win->picker;
    picker_open_list(app, "Statements run on this data source", history_answer);
    array_clear(&p->all);
    for (u32 i = d->history_len; i-- > 0;) {
        if (strcmp(d->history[i].source, c->source)) continue;
        PickItem it = {.ref = i};
        char line[300];
        first_line(d->history[i].sql, line, sizeof line);
        snprintf(it.label, sizeof it.label, "%s", line);
        array_push(&p->all, it);
    }
    p->seen_edits = (usize)-1;
}

bool console_enabled(App *app, const char *action) {
    Tab *t = app_active_tab(app);
    if (!strcmp(action, "db-stop")) {
        if (t && t->kind == TAB_GRID) return grid_waiting(t->grid);
        Console *c = t && t->kind == TAB_TEXT ? console_bound(app, t->od) : NULL;
        return c && c->runs.len;
    }
    if (!t || t->kind != TAB_TEXT || !console_is_sql(app, t->od)) return false;
    if (!strcmp(action, "db-choose-schema") || !strcmp(action, "db-history"))
        return console_of(app, t->od) != NULL;
    // Plans are read from PostgreSQL's EXPLAIN only. A console without a source yet asks for
    // one first.
    if (!strncmp(action, "db-explain", 10)) {
        Console *c = console_of(app, t->od);
        return !c || dialect_of(app, c) == SQL_POSTGRES;
    }
    return true;
}

void act_console(App *app, int what, int b) {
    Tab *t = app_active_tab(app);
    app->dirty = true;
    if (what == CONSOLE_STOP) {
        if (t && t->kind == TAB_GRID && t->grid) {
            Console *c = console_find(app, grid_console(t->grid));
            DbSource *s = database_source(app, str_from_cstr(grid_source(t->grid)));
            DbLink *link = c ? &c->link : s ? &s->link : NULL;
            if (link && link->conn) db_cancel(link->conn);
            return;
        }
        Console *c = t && t->kind == TAB_TEXT ? console_bound(app, t->od) : NULL;
        if (c && c->link.conn && c->runs.len) {
            db_cancel(c->link.conn);
            app_set_status(app, "asked the server to stop");
        }
        return;
    }
    if (!t || t->kind != TAB_TEXT) return;
    if (!console_is_sql(app, t->od) && what != CONSOLE_SOURCE) {
        app_set_status(app, "not a SQL file");
        return;
    }
    Console *c = console_of(app, t->od);
    switch (what) {
    case CONSOLE_RUN:
    case CONSOLE_EXPLAIN: {
        int explain = what == CONSOLE_EXPLAIN ? 1 + (b != 0) : 0;
        if (!c)
            choose_source(app, true, explain);
        else
            run_in(app, t, c, explain);
        break;
    }
    case CONSOLE_SOURCE:
        choose_source(app, false, 0);
        break;
    case CONSOLE_SCHEMA:
        if (c) choose_schema(app, c);
        break;
    case CONSOLE_HISTORY:
        if (c) history_pick(app, c);
        break;
    default:
        break;
    }
}

void console_tick(App *app) {
    Database *d = database_of(app);
    for (usize i = 0; d && i < d->consoles.len; i++) {
        Console *c = d->consoles.items[i];
        DbSource *s = console_source(app, c);
        if (!s) continue;
        database_link_poll(app, s, &c->link, c);
        if (c->queued && (c->link.state == LINK_READY || c->link.state == LINK_CONNECTING)) {
            send(app, c, c->queued, c->queued_at, c->queued_multi, c->queued_plan);
            free(c->queued);
            c->queued = NULL;
        } else if (c->queued && c->link.state == LINK_FAILED) {
            database_output(app, "%s> %s", c->source, c->link.error);
            free(c->queued);
            c->queued = NULL;
        }
    }
}

bool console_status_text(App *app, char *out, usize cap) {
    Tab *t = app_text_tab(app);
    if (!t || !console_is_sql(app, t->od)) return false;
    Console *c = console_of(app, t->od);
    if (!c) {
        snprintf(out, cap, "no data source");
        return true;
    }
    // A result whose portal waits for "more" is not running.
    bool running = false;
    for (usize i = 0; i < c->runs.len && !running; i++) {
        Grid *g = c->runs.items[i].grid ? grid_find(app, c->runs.items[i].grid) : NULL;
        running = !g || grid_waiting(g);
    }
    const char *state = running                        ? " · running"
                        : c->runs.len                  ? " · more rows"
                        : c->link.state == LINK_FAILED ? " · failed"
                        : c->link.state == LINK_CONNECTING || c->link.state == LINK_RESOLVING
                            ? " · connecting"
                            : "";
    snprintf(out, cap, "%s%s%s%s", c->source, c->schema[0] ? " · " : "", c->schema, state);
    return true;
}

// --- completion --------------------------------------------------------------------------

static bool is_ident(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
           ch == '_' || (u8)ch >= 0x80;
}

// An identifier as it can be typed: as it is when it is plain lower case, quoted otherwise.
static Str typed_ident(Arena *arena, SqlDialect d, const char *name) {
    bool plain = name[0] && !(name[0] >= '0' && name[0] <= '9');
    for (const char *p = name; *p && plain; p++)
        plain = (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_';
    return plain ? str_dup(arena, str_from_cstr(name))
                 : sql_quote_ident(arena, d, str_from_cstr(name));
}

bool console_complete(App *app, Tab *t, Arena *arena, LspCompletionItem **items, u32 *count) {
    Console *c = t ? console_of(app, t->od) : NULL;
    DbSource *s = c ? console_source(app, c) : NULL;
    if (!s) return false;
    Catalog *cat = &s->catalog;
    if (!s->catalog_ready || !cat->columns_loaded) {
        // Asked for once per connection, on the source's own; the menu shows on a later key.
        if (s->link.state == LINK_IDLE) {
            database_link_start(app, s, &s->link);
        } else if (s->catalog_ready && !cat->columns_loading && !cat->columns_failed) {
            ArenaMark scratch = scratch_begin(arena);
            PgQuery q;
            catalog_query(cat, cat->root, CQ_COMPLETION, scratch.arena, &q);
            database_link_run(app, &s->link, &q,
                              (DbPending){.kind = WAIT_CATALOG,
                                          .serial = cat->root->serial,
                                          .query = CQ_COMPLETION});
            cat->columns_loading = true;
            scratch_end(scratch);
        }
        *items = NULL;
        *count = 0;
        return true;
    }
    // The word before the cursor, and what stands before a '.' in front of it.
    ArenaMark scratch = scratch_begin(arena);
    u32 head = sel_head(editor_primary(t->ed));
    u32 from = head > 512 ? head - 512 : 0;
    char buf[520];
    u32 n = (u32)rope_read(buf_text(t->od->doc->buf), from, head, buf);
    u32 w = n;
    while (w > 0 && is_ident(buf[w - 1])) w--;
    char qual[128] = "";
    if (w > 0 && buf[w - 1] == '.') {
        u32 q = w - 1;
        while (q > 0 && is_ident(buf[q - 1])) q--;
        snprintf(qual, sizeof qual, "%.*s", (int)MIN(w - 1 - q, 127), buf + q);
    }
    u32 word_start = from + w;
    // The statement around the cursor names the tables whose columns come first.
    Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    SqlRange stmt = {0, 0};
    sql_statement_at(s->cfg.driver, text, head, &stmt);
    Str statement = str_sub(text, stmt.start, MAX(stmt.end, head));
    Array(LspCompletionItem) out = {0};
    const char *last_schema = "", *last_table = "";
    for (usize i = 0; i < cat->columns.len && out.len < 5000; i++) {
        const CatColumnInfo *ci = &cat->columns.items[i];
        bool new_table = strcmp(ci->table, last_table) || strcmp(ci->schema, last_schema);
        if (qual[0]) {
            // schema. -> its tables; table. -> its columns.
            if (!strcmp(qual, ci->schema) && new_table)
                array_push(&out, ((LspCompletionItem){
                                     .label = typed_ident(arena, s->cfg.driver, ci->table),
                                     .detail = str_dup(arena, S("table")),
                                     .kind = 7}));
            if (!strcmp(qual, ci->table))
                array_push(&out, ((LspCompletionItem){
                                     .label = typed_ident(arena, s->cfg.driver, ci->column),
                                     .detail = str_dup(arena, str_from_cstr(ci->type)),
                                     .kind = 5}));
        } else {
            if (new_table) {
                Str detail = str_fmt(arena, "table in %s", ci->schema);
                array_push(&out, ((LspCompletionItem){
                                     .label = typed_ident(arena, s->cfg.driver, ci->table),
                                     .detail = detail,
                                     .kind = 7}));
            }
            if (str_find(statement, str_from_cstr(ci->table)) != STR_NPOS) {
                Str detail = str_fmt(arena, "%s · %s", ci->table, ci->type);
                array_push(&out, ((LspCompletionItem){
                                     .label = typed_ident(arena, s->cfg.driver, ci->column),
                                     .detail = detail,
                                     .kind = 5}));
            }
        }
        last_schema = ci->schema;
        last_table = ci->table;
    }
    if (!qual[0]) {
        const char *seen = "";
        for (usize i = 0; i < cat->columns.len; i++) {
            if (!strcmp(cat->columns.items[i].schema, seen)) continue;
            seen = cat->columns.items[i].schema;
            array_push(&out, ((LspCompletionItem){.label = typed_ident(arena, s->cfg.driver, seen),
                                                  .detail = str_dup(arena, S("schema")),
                                                  .kind = 9}));
        }
    }
    LspCompletionItem *result = arena_alloc_n(arena, LspCompletionItem, MAX(out.len, 1));
    for (usize i = 0; i < out.len; i++) {
        result[i] = out.items[i];
        result[i].filter = result[i].label;
        result[i].sort = result[i].label;
        result[i].insert = result[i].label;
        result[i].has_range = true;
        result[i].start = word_start;
        result[i].end = head;
    }
    *items = result;
    *count = (u32)out.len;
    array_free(&out);
    scratch_end(scratch);
    return true;
}
