// app/app_data: part of app.h, which includes it at its end: the functions of the HTTP client, data
// sources and their grids and consoles, containers, Kubernetes, project statistics.
// Include app/app.h, not this file.
#ifndef WYE_APP_APP_DATA_H
#define WYE_APP_APP_DATA_H

#include "app/app.h"

// http_client.c: request files (.http, .rest) sent from the editor.
bool http_client_is_request_file(const OpenDoc *od);
// A request is on its way (tests wait for it to end).
bool http_client_busy(App *app);
void http_client_tick(App *app);
void http_client_shutdown(App *app);
bool http_client_enabled(App *app, const char *action);
// For application tests: "idle" or "sending <request>"; the Response tab's text, "" without one.
Str http_client_state(App *app, Arena *arena);
Str http_client_response(App *app, Arena *arena);
enum {
    HTTP_SEND,        // the request under the cursor
    HTTP_CANCEL,      // the one on its way
    HTTP_ENVIRONMENT, // which environment of http-client.env.json the variables come from
};
void act_http(App *app, int what, int b);

// database.c: data sources, the Database panel, connections and passwords.
void database_init(App *app);
void database_shutdown(App *app);
// The person's settings ("data_sources"), and the project's .wye/data_sources.json once the
// folder is trusted.
void database_configure(App *app, const JsonValue *settings);
void database_tick(App *app);
void database_panel_draw(App *app, RectF area);
void database_panel_click(App *app, const Event *ev);
void database_panel_scroll(App *app, f64 dy);
void database_panel_context(App *app, const Event *ev);
// Typed text goes into the panel's filter while it has the keyboard.
void database_type(App *app, Str text);
bool database_enabled(App *app, const char *action);
// The colour of the data source of a grid or a console, and whether it is a production one.
bool database_tab_color(App *app, const Tab *t, Color *color, bool *production);
// The panel, the active grid and the Output tab, as text (scripted tests).
Str database_state_text(App *app, Arena *arena);
void database_doc_dropped(App *app, OpenDoc *od);
enum {
    DB_PANEL,
    DB_UP,
    DB_DOWN,
    DB_EXPAND,
    DB_COLLAPSE,
    DB_ACTIVATE,
    DB_ERASE,
    DB_ESCAPE,
    DB_CONNECT,
    DB_DISCONNECT,
    DB_REFRESH,
    DB_NEW_CONSOLE,
    DB_OPEN_TABLE,
    DB_SHOW_DDL,
    DB_IMPORT,
    DB_COPY_NAME,
    DB_COPY_QUALIFIED,
    DB_PROPERTIES,
    DB_ADD_SOURCE,
    DB_OUTPUT,
};
void act_database(App *app, int what, int b);

// grid.c: a table or a query result as a grid (TAB_GRID).
void grid_free(App *app, Tab *t);
void grid_draw(App *app, Tab *t, RectF area, bool focused);
void grid_mouse_down(App *app, Tab *t, const Event *ev);
void grid_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void grid_mouse_up(App *app, Tab *t);
void grid_scroll(App *app, Tab *t, const Event *ev);
// Moves the view towards where the wheel sent it; true while it is still on its way.
bool grid_update(Tab *t, f64 dt);
// The WHERE or ORDER BY field of a table grid while it has the keyboard, or NULL.
Editor *grid_field(Tab *t);
bool grid_enabled(App *app, const char *action);
// Whether the tab is a grid that shows a query plan.
bool grid_is_plan(const Tab *t);
Str grid_state_text(App *app, Tab *t, Arena *arena);
enum {
    GRID_MOVE, // a: GridMotion, b: extend the selection
    GRID_COPY, // b: GridFormat
    GRID_SELECT_ALL,
    GRID_VIEW_VALUE,
    GRID_REFRESH,
    GRID_COUNT_ROWS,
    GRID_FETCH_ALL,
    GRID_FILTER, // b: 0 WHERE, 1 ORDER BY
    GRID_APPLY,  // the field's text
    GRID_LEAVE,  // the field, back to the cells
    GRID_NEXT_FIELD,
    GRID_EXPORT, // asks for a format and a file
    GRID_EDIT_CELL,
    GRID_SET_NULL,     // the selected cells
    GRID_REVERT,       // the changes under the selection, or all of them
    GRID_SUBMIT,       // shows the UPDATEs, then asks
    GRID_PLAN_COMPARE, // a plan: next to its baseline, or alone
    GRID_PLAN_KEEP,    // a plan: it is the baseline of the plans that follow, or no more
    GRID_ADD_ROW,      // b: 1 a copy of the current row
    GRID_DELETE_ROWS,  // the selected rows
    GRID_IMPORT,       // asks for a file and imports it into the table
};
void act_grid(App *app, int what, int b);
// "grid-export:FORMAT:PATH": the active grid's rows to PATH (relative to the project) in FORMAT
// (csv, tsv, json, sql, md, html), without questions; an existing file is not replaced.
bool grid_export_to(App *app, const char *spec);
// grid-import:PATH: the file at PATH imported into the active table grid, once confirmed.
bool grid_import_from(App *app, const char *path);

// console.c: SQL consoles and statements run from SQL files.
enum {
    CONSOLE_RUN,
    CONSOLE_STOP,
    CONSOLE_HISTORY,
    CONSOLE_SOURCE,
    CONSOLE_SCHEMA,
    CONSOLE_EXPLAIN, // b: 1 with ANALYZE, which runs the statement
};
void act_console(App *app, int what, int b);
bool console_enabled(App *app, const char *action);
// Whether a document is SQL, where Cmd+Enter runs a statement.
bool console_is_sql(App *app, const OpenDoc *od);
// The status bar's segment for the active console ("dev · public"), or false.
bool console_status_text(App *app, char *out, usize cap);
// Completion from the catalog of the console's source. False when the document is not bound
// to a data source; otherwise the items, in the arena, none while the catalog is being read.
bool console_complete(App *app, Tab *t, Arena *arena, LspCompletionItem **items, u32 *count);
// Called once per loop (database_tick does).
void console_tick(App *app);
void console_shutdown(App *app);

// containers.c: the containers of the machine as a graph, Docker's in the Containers tab and
// Podman's in the Podman tab. Nothing talks to an engine before its tab opens, and everything
// stops when it closes.
void containers_init(App *app);
void containers_shutdown(App *app);
void containers_tick(App *app);
// `ms`, or less when the engine has something due sooner, or a card is flashing.
u32 containers_wait_ms(App *app, u32 ms);
// While Docker's first answers, a list, an inspect or stats are on their way: a test settles
// after them.
bool containers_busy(App *app);
// Its font sets share the atlas of app->win->fonts: freed before those.
// A tab of either kind is going away.
void containers_tab_free(App *app, Tab *t);
// TAB_CONTAINERS and TAB_CONTAINER alike.
void containers_draw(App *app, Tab *t, RectF area, bool focused);
void containers_mouse_down(App *app, Tab *t, const Event *ev);
void containers_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void containers_mouse_up(App *app, Tab *t, f32 x, f32 y);
void containers_scroll(App *app, Tab *t, const Event *ev);
// True while something moves (a card's flash): the loop keeps drawing.
bool containers_update(App *app, Tab *t);
void containers_context(App *app, Tab *t, const Event *ev);
// Typed text, while the graph has the keyboard: the filter. True when taken.
bool containers_type(App *app, Str text);
bool containers_enabled(App *app, const char *action);
// The engine of a tab of either kind; CONTAINER_ENGINES when it is not one.
ContainerEngine containers_tab_engine(App *app, Tab *t);
// The status bar's segment, "31/34 containers" ("3/4 Podman"), once the engine's tab has been
// opened.
bool containers_status_text(App *app, ContainerEngine engine, char *out, usize cap);
// Boxes, cards, links, the selection and the detail, as text (scripted tests). Never an
// environment value.
Str containers_state_text(App *app, ContainerEngine engine, Arena *arena);
// "container-select:NAME": selects a container by name in the tab actions are about
// (containers_current) and brings it into view.
bool containers_select_named(App *app, const char *name);
// --bench with --bench-containers: a generated scene of 200 containers, and a step per frame
// that pans and zooms between the overview and zoom 1.
void containers_bench_start(App *app);
void containers_bench_step(App *app, u64 frame);
enum {
    CONTAINERS_SHOW, // b: ContainerEngine
    CONTAINERS_FIT,
    CONTAINERS_ZOOM_IN,
    CONTAINERS_ZOOM_OUT,
    CONTAINERS_LOCK,
    CONTAINERS_RESET_LAYOUT,
    CONTAINERS_CHOOSE_PROJECTS,
    CONTAINERS_REFRESH,
    CONTAINERS_MOVE, // b: 0 left, 1 right, 2 up, 3 down
    CONTAINERS_OPEN, // the detail, then the logs
    CONTAINERS_ERASE,
    CONTAINERS_ESCAPE,
    CONTAINERS_CONTEXT_MENU,
    CONTAINER_START,
    CONTAINER_STOP,
    CONTAINER_RESTART,
    CONTAINER_RECREATE,
    CONTAINER_REBUILD,
    CONTAINER_LOGS,
    CONTAINER_SHELL,
    CONTAINER_OPEN_PORT,
    CONTAINER_OPEN_COMPOSE_FILE,
    CONTAINER_COPY_NAME,
    CONTAINER_COPY_ID,
    CONTAINER_REMOVE,
    COMPOSE_UP,
    COMPOSE_RESTART,
    COMPOSE_PULL,
    COMPOSE_DOWN,
    CONTAINERS_FIT_PROJECT,
    CONTAINER_DETAIL_VIEW, // b: 0 Info, 1 Stats, 2 Env, 3 Config
};
void act_containers(App *app, int what, int b);

// kube.c: a Kubernetes cluster as a graph, read only, through `kubectl proxy`. Nothing talks
// to the cluster before the tab opens, and everything stops when it closes.
void kube_shutdown(App *app);
void kube_tick(App *app);
// `ms`, or less when the engine has something due sooner.
u32 kube_wait_ms(App *app, u32 ms);
// While kubectl starts and the first lists come: a test settles after them.
bool kube_busy(App *app);
// A tab of either kind is going away.
void kube_tab_free(App *app, Tab *t);
// TAB_KUBE and TAB_KUBE_OBJECT alike.
void kube_draw(App *app, Tab *t, RectF area, bool focused);
void kube_mouse_down(App *app, Tab *t, const Event *ev);
void kube_mouse_drag(App *app, Tab *t, f32 x, f32 y);
void kube_mouse_up(App *app, Tab *t, f32 x, f32 y);
void kube_scroll(App *app, Tab *t, const Event *ev);
void kube_context(App *app, Tab *t, const Event *ev);
// Typed text, while the graph has the keyboard: the filter, or + - 0. True when taken.
bool kube_type(App *app, Str text);
bool kube_enabled(App *app, const char *action);
// The engine, boxes, cards, links, the selection and the detail, as text (scripted tests).
Str kube_state_text(App *app, Arena *arena);
// "kube-select:NAME": a card by "Kind/namespace/name", "namespace/name" or name.
bool kube_select_named(App *app, const char *name);
// "kube-context:NAME": follows another context of kubectl's configuration.
bool kube_use_context(App *app, const char *name);
enum {
    KUBE_SHOW,
    KUBE_FIT, // the selected card's namespace, else everything
    KUBE_ZOOM_IN,
    KUBE_ZOOM_OUT,
    KUBE_REFRESH,
    KUBE_CHOOSE_CONTEXT,
    KUBE_OPEN,
    KUBE_VIEW_INFO,
    KUBE_VIEW_PODS,
    KUBE_VIEW_EVENTS,
    KUBE_LOGS,
    KUBE_DESCRIBE,
    KUBE_YAML,
    KUBE_COPY_NAME,
    KUBE_LEFT,
    KUBE_RIGHT,
    KUBE_UP,
    KUBE_DOWN,
    KUBE_ESCAPE,
    KUBE_BACKSPACE,
};
void act_kube(App *app, int what, int b);

// stats_view.c: the Statistics tab, what the files of the project or of one of its folders are
// made of, counted on the thread pool (workspace/code_stats.h).
enum {
    STATS_SHOW_PROJECT,
    STATS_SHOW_FOLDER, // the file tree's selection, or the active file's folder
    STATS_REFRESH,
    STATS_IGNORED, // count what .gitignore hides too, or not
    STATS_UP,      // the folder above
    STATS_SCROLL,  // b: ±1 a line, ±2 a page, ±3 to an end
};
void act_stats(App *app, int what, int b);
bool stats_enabled(App *app, const char *action);
bool stats_is(const Tab *t);
void stats_draw(App *app, Tab *t, RectF area);
void stats_mouse_down(App *app, Tab *t, const Event *ev);
void stats_mouse_up(App *app, Tab *t, f32 x, f32 y);
void stats_mouse_move(App *app, f32 x, f32 y);
void stats_scroll(App *app, Tab *t, const Event *ev);
void stats_tab_free(App *app, Tab *t);
void stats_shutdown(App *app);
// For tests: what the tab shows, as text, and where a part of it is ("folder 1", "file 2",
// "crumb 0", "refresh", "ignored", "more").
Str stats_state(App *app, Arena *arena);
bool stats_target(App *app, Str what, Str arg, RectF *out);

#endif
