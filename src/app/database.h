// app/database: what database.c, grid.c, plan_view.c and console.c share, and nothing else
// includes.
//
// A data source (DbSource) has one connection of its own (its `link`), which the Database panel
// and the table grids use, and each console has another, so that a long statement in a console
// never holds up the panel. A link is a DbConn plus where its password stands: being read off
// the main thread, being asked of the person, or used and wiped. Requests on a link are
// remembered with what waits for their events (DbPending); events are handed out once per loop
// by database_tick.
//
// A password typed by the person is the one thing kept: in memory, for the source, until it is
// disconnected or the window closes, so that the next console does not ask again. Passwords
// read from 1Password, the environment or ~/.pgpass are read again for each connection and
// wiped once it is authenticated.
#ifndef WYE_APP_DATABASE_H
#define WYE_APP_DATABASE_H

#include "app/app.h"
#include "db/catalog.h"
#include "db/db.h"
#include "db/sources.h"
#include "platform/process.h"

typedef enum LinkState {
    LINK_IDLE,       // not connected (never, or no more)
    LINK_RESOLVING,  // the password is being read, off the main thread
    LINK_ASKING,     // the person is asked for it
    LINK_CONNECTING, // db_open was called
    LINK_READY,
    LINK_FAILED, // error says why; the next request tries again
} LinkState;

typedef enum WaitKind {
    WAIT_CATALOG, // rows that fill a node of the catalog
    WAIT_DDL,     // the definition of a view or a function
    WAIT_GRID,    // a page of a table grid
    WAIT_COUNT,   // the exact count of a table grid
    WAIT_CONSOLE, // a statement run from a console
    WAIT_QUIET,   // a session statement (SET search_path) whose result nobody shows
    WAIT_EDIT,    // the UPDATEs that submit a table grid's changed cells
} WaitKind;

typedef struct DbPending {
    u64 request;
    WaitKind kind;
    u64 serial; // WAIT_CATALOG, WAIT_DDL: the node
    CatQuery query;
    u64 grid;    // WAIT_GRID, WAIT_COUNT, WAIT_EDIT: the grid's id
    char *error; // what the server said, until DONE
} DbPending;

typedef struct SecretJob SecretJob;

typedef struct DbLink {
    DbConn *conn;
    LinkState state;
    char error[256];
    char version[64]; // the server's, once connected
    SecretJob *job;
    bool asked; // the server wanted a password that was not given: it is asked for
    Array(DbPending) pending;
} DbLink;

typedef struct DbSource {
    DataSource cfg;
    DbLink link;
    Catalog catalog;
    bool catalog_ready; // initialised for the current connection
    bool expanded;      // in the panel
    char *typed;        // a password the person typed, kept for the session; NUL-terminated
    usize typed_len;
    u64 ddl_wanted; // a table whose DDL is shown once its columns, keys and indexes are in
    // SSH: `ssh -N -L` to the host, shared by every link of the source.
    Process *tunnel;
    u16 tunnel_port;
} DbSource;

typedef struct Console Console;

typedef struct Database {
    u64 file_checked_ns; // when the project's file was last looked at
    Array(DbSource *) sources;
    Array(Console *) consoles;
    Array(Grid *) grids;
    u64 next_id;
    i64 project_mtime; // of .wye/data_sources.json, read again when it changes
    bool project_seen;
    char settings_error[256];
    // The panel.
    char filter[64];
    u32 selected;
    f64 scroll;
    // The selection is brought into view when it moves or the panel takes the keyboard, not
    // on every frame, or the wheel could not take it out of view.
    u32 revealed;
    bool was_focused;
    RectF list, toolbar, add_button, refresh_button;
    f32 row_h;
    struct DbRow *rows;
    u32 row_count, row_cap;
    // The Output tab: what each statement did.
    OpenDoc *output;
    // Statements run, per source, the latest last: the history picker.
    struct {
        char source[64];
        char *sql;
    } *history;
    u32 history_len, history_cap;
} Database;

// database.c
Database *database_of(App *app);
DbSource *database_source(App *app, Str name);
// Starts connecting a link of a source when it is not connected or connecting. False when the
// source cannot be used (its settings have a mistake, or the folder is not trusted).
bool database_link_start(App *app, DbSource *s, DbLink *link);
void database_link_close(App *app, DbLink *link);
// Runs a query on a link that is ready or connecting; remembers who waits for it.
u64 database_link_run(App *app, DbLink *link, const PgQuery *q, DbPending pending);
// Dispatches the events of a link (the console's too).
void database_link_poll(App *app, DbSource *s, DbLink *link, Console *console);
// Whether the catalog of a node was asked for and its answer has not begun to arrive.
bool database_node_pending(DbSource *s, u64 serial);
// Opens a read-only kind of text tab: DDL, a cell's value.
Tab *database_show_text(App *app, const char *title, Str text, bool sql);
// Appends a line to the Output tab of the dock.
void database_output(App *app, const char *fmt, ...) WYE_PRINTF(2, 3);
// The colour of a source, and whether its tabs say PROD.
Color database_source_color(const DbSource *s, bool *production);

// plan_view.c: a query plan, in the tab of a grid of kind GRID_PLAN.
typedef struct PlanView PlanView;
PlanView *plan_view_new(const char *source);
void plan_view_free(PlanView *v);
// An EXPLAIN is on its way; then its answer (false, and the reason shown, when it is not a
// plan), or the server's error. The plan shown before becomes the baseline unless one is kept.
void plan_view_running(PlanView *v);
bool plan_view_set(PlanView *v, Str json, const char *sql);
void plan_view_failed(PlanView *v, Str message);
bool plan_view_waiting(const PlanView *v);
void plan_view_draw(App *app, Tab *t, PlanView *v, RectF area, bool focused);
void plan_view_mouse_down(App *app, PlanView *v, const Event *ev);
void plan_view_scroll(App *app, PlanView *v, const Event *ev);
bool plan_view_update(PlanView *v, f64 dt);
// A GRID_MOVE motion: up and down the rows, left and right to close and open a node.
void plan_view_move(PlanView *v, int motion);
void plan_view_copy(PlanView *v);
// The plan as text, the node selected and the server's JSON, in a tab.
void plan_view_open_text(App *app, PlanView *v);
void plan_view_toggle_compare(App *app, PlanView *v);
void plan_view_toggle_keep(App *app, PlanView *v);
bool plan_view_enabled(const PlanView *v, const char *action);
Str plan_view_state_text(PlanView *v, Arena *arena);

// grid.c
typedef enum GridKind { GRID_TABLE, GRID_RESULT, GRID_PLAN } GridKind;
Grid *grid_new(App *app, GridKind kind, const char *source);
// What a table grid shows: its schema and table, the primary key and the estimate, from the
// node of the catalog.
void grid_set_table(Grid *g, const char *schema, const char *table, const char *const *keys,
                    u32 key_count, f64 estimate);
// The first page waits until the columns of this catalog node, and so the key, are loaded.
void grid_wait_keys(Grid *g, u64 node);
// Opened from the panel to import a file into: asks for the file once its columns are known.
void grid_import_after_load(Grid *g);
u64 grid_id(const Grid *g);
// The plan a GRID_PLAN grid shows; NULL for the other kinds.
PlanView *grid_plan(Grid *g);
Grid *grid_find(App *app, u64 id);
const char *grid_source(const Grid *g);
// Loads the first page of a table grid (again).
void grid_reload(App *app, Grid *g);
// The events of a request, in order.
void grid_begin(Grid *g, u64 request, u64 console);
// The same for a plan: the EXPLAIN of a console is on its way.
void grid_plan_begin(Grid *g, u64 request, u64 console);
void grid_columns(Grid *g, const PgColumn *columns, u32 count);
void grid_rows(App *app, Grid *g, PgPage *page); // takes the page
void grid_suspended(Grid *g);
void grid_complete(Grid *g, Str tag, u64 rows, bool truncated, u64 elapsed_ns);
void grid_error(Grid *g, Str message);
void grid_done(App *app, Grid *g, WaitKind kind);
void grid_count(Grid *g, u64 count, Str error);
// The events of the UPDATEs that submit changed cells.
void grid_edit_event(App *app, Grid *g, const PgEvent *e);
// The connection under a grid is gone: what it waited for will not come.
void grid_lost(Grid *g, const char *why);
bool grid_waiting(const Grid *g); // a request of its own is on its way
u64 grid_request(const Grid *g);
u64 grid_console(const Grid *g);
// Once per loop: grids that wait for their connection ask again once it is there.
void grid_tick(App *app);

// Rows that are not a database's, shown in a grid of kind GRID_RESULT: a list of packages, a
// table of data. The grid copies what it is given.
typedef enum GridOwner {
    GRID_OWNER_DATABASE, // a console's result
    GRID_OWNER_PACKAGES, // python.c: the packages of the environment
    GRID_OWNER_DATA,     // data_view.c: a DataFrame or an array, a page at a time
    GRID_OWNER_SHEET,    // sheet_view.c: a spreadsheet or a CSV file, in the file's tab
    GRID_OWNER_COVERAGE, // coverage.c: the Coverage tab, a row per file
} GridOwner;
// The dock's tab of this owner with this title, made when there is none. The keyboard stays
// where it is.
Tab *grid_data_tab(App *app, const char *title, GridOwner owner);
GridOwner grid_owner(const Grid *g);
void grid_set_owner(Grid *g, GridOwner owner);
// Starts the rows again with these columns; numeric[i] says a column holds numbers. With no
// columns, the grid shows the tag grid_data_end gives it, or "Loading…" until then.
void grid_data_begin(Grid *g, const Str *names, const bool *numeric, u32 cols);
// Appends rows: rows * cols cells, row by row; nulls may be NULL.
void grid_data_rows(App *app, Grid *g, const Str *cells, const bool *nulls, u32 rows);
// No more rows are on their way; `more` says that others can be asked for.
void grid_data_end(Grid *g, const char *tag, bool more);
void grid_data_error(Grid *g, const char *message);
// The row of the cursor and a cell of it (in arena); false when there are no rows.
bool grid_cursor_cell(const Grid *g, u32 col, Arena *arena, Str *out);
u64 grid_row_count(const Grid *g);
// Where the header of a column of the grid in front is, for a script's `grid-column NAME`.
bool grid_header_target(App *app, Str name, RectF *out);
// Whether every row was asked for (Fetch all), rather than a page as the person scrolls.
bool grid_wants_all(const Grid *g);
// Shows a header as the one the rows are ordered by: column + 1, or 0 for none.
void grid_set_sort(Grid *g, int column, bool desc);
// The header clicked last: column + 1 (0 for none) and its direction.
int grid_sort(const Grid *g, bool *desc);

// console.c
// The console of a source: its file under the configuration folder, opened (made when there is
// none), bound to the source and, when given, to a schema.
Tab *console_open(App *app, DbSource *s, const char *schema);
Console *console_find(App *app, u64 id);
Console *console_of(App *app, const OpenDoc *od);
// The console of a document if it is bound already; never binds.
Console *console_bound(App *app, const OpenDoc *od);
DbLink *console_link(Console *c);
DbSource *console_source(App *app, Console *c);
u64 console_id(const Console *c);
void console_event(App *app, Console *c, const PgEvent *e, DbPending *p);
void console_link_lost(App *app, Console *c, const char *why);
// The source of that name was changed or removed: its consoles are disconnected.
void console_source_gone(App *app, const char *source, const char *why);
void console_free(App *app, Console *c);
// Fetches more rows of the result a grid shows, on the console's connection.
void console_fetch(App *app, Grid *g);
void console_finish(App *app, Grid *g);

#endif
