// A table or a query result as a grid (TAB_GRID), in an editor pane or in the dock. A grid of
// kind GRID_PLAN shows a query plan instead of cells: plan_view.c draws it and answers its
// keys, and this file only hands them over.
//
// Rows arrive in pages (PgPage, each in its own arena) and are never copied: a row is found by
// its page. Only what is visible is drawn, so a grid of a hundred columns and ten thousand rows
// costs the same per frame as a small one. A table grid asks for its pages itself, on its
// source's connection: by primary key when the table has one (WHERE (key) > (last) ORDER BY
// key), by OFFSET otherwise, a page at a time as the person scrolls towards the end; nothing
// stays open on the server between pages. A result grid shows what a console ran; more rows
// come from the console's open portal.
//
// The cells of a table grid can be changed (Edit Cell, Set NULL), its rows deleted, and rows
// added at its end: the changes are kept in the grid, drawn over what was read, and sent as
// DELETE, UPDATE and INSERT statements once submitted, after the person has seen them, rows read
// being found by their primary key. Until then nothing reloads the rows, since a change is known
// by the position of its row, and no page is added below rows added.
#include "app/database.h"

#include "base/json.h"
#include "db/edit.h"
#include "db/export.h"
#include "db/import.h"
#include "db/sql.h"
#include "platform/os.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRID_PAGE 500
#define GRID_MAX_KEYS 32
#define GRID_MAX_IMPORT_COLUMNS DB_IMPORT_MAX_COLUMNS
// An import goes as INSERTs of at most this many rows or bytes each.
#define GRID_IMPORT_BATCH_ROWS 500
#define GRID_IMPORT_BATCH_BYTES MB(1)
#define GRID_CELL_BYTES 256     // drawn of a value; the value viewer shows all of it
#define GRID_MAX_SET_NULL 10000 // cells Set NULL changes at once

struct Grid {
    u64 id;
    GridKind kind;
    char source[64];
    SqlDialect dialect; // of the source
    // Table grids.
    char schema[128], table[128];
    char *keys[GRID_MAX_KEYS];
    u32 key_count;
    f64 estimate;
    bool counting, counted;
    u64 count;
    char count_error[160];
    char where[1024], order_by[1024]; // as applied
    Buffer *field_buf[2];
    Editor *field[2];
    int field_focus; // -1: the cells have the keyboard
    char field_error[200];
    bool want_load; // a page to ask for once the connection is there
    u64 key_node;   // the table's catalog node, while its columns (and its key) are on their way
    bool has_more;  // the last page was full: another may follow
    bool fetch_all;
    // An export waiting for the rest of the rows: where it goes, and how.
    char *export_path;
    DbExportFormat export_format;
    // The rows.
    Arena *col_arena;
    PgColumn *cols;
    u32 col_count;
    f32 *width; // points
    i32 key_col[GRID_MAX_KEYS];
    Array(PgPage *) pages;
    Array(u64) page_start;
    u64 rows;
    usize bytes, max_bytes;
    bool complete, truncated, suspended, loading;
    u64 request, console;
    u64 elapsed_ns;
    char tag[64];
    char error[512];
    // The view. A wheel notch moves the target and the view glides to it, as in the editor;
    // everything else moves both at once.
    f64 scroll_x, scroll_y;
    f64 target_x, target_y;
    f64 max_x, max_y; // as last drawn
    u64 cur_row, anchor_row;
    u32 cur_col, anchor_col;
    u8 sel_mode; // 0 cells, 1 rows, 2 columns
    RectF toolbar, cells, header, rownums;
    RectF refresh_button, count_button, fetch_button, export_button, field_rect[2];
    f32 row_h, rownum_w;
    int resizing; // column + 1
    f32 resize_x0, resize_w0;
    bool dragging;
    int sort_col; // column + 1, 0 for none
    bool sort_desc;
    // GRID_PLAN: the query plan shown in place of the cells; everything else is unused.
    PlanView *plan;
    // Changes to cells, not yet submitted, and the submission on its way.
    DbChangeSet changes;
    u64 edit_request;
    GridOwner owner; // whose rows these are, for a grid that is not a database's
    u64 edit_updated, edit_deleted, edit_inserted; // rows, from the command tags
    u32 edit_missed;                               // UPDATEs and DELETEs that found no row
    char edit_error[256];
    // A file being imported: the batches of its submission, each with its first row and the
    // lines of the file it spans, so that an error says where it is.
    u32 import_batches, import_done;
    u32 *import_starts, *import_first_line, *import_last_line;
    u64 import_began_ns;
    char import_file[256];
    bool import_after_load; // opened from the panel to import into: asks once it has columns
};

u64 grid_id(const Grid *g) {
    return g->id;
}
const char *grid_source(const Grid *g) {
    return g->source;
}
PlanView *grid_plan(Grid *g) {
    return g->plan;
}
bool grid_is_plan(const Tab *t) {
    return t->kind == TAB_GRID && t->grid && t->grid->plan;
}
bool grid_waiting(const Grid *g) {
    return g->loading || g->counting || (g->plan && plan_view_waiting(g->plan));
}
u64 grid_request(const Grid *g) {
    return g->request;
}
u64 grid_console(const Grid *g) {
    return g->console;
}

Grid *grid_find(App *app, u64 id) {
    Database *d = database_of(app);
    for (usize i = 0; d && i < d->grids.len; i++)
        if (d->grids.items[i]->id == id) return d->grids.items[i];
    return NULL;
}

Grid *grid_new(App *app, GridKind kind, const char *source) {
    Database *d = database_of(app);
    Grid *g = calloc(1, sizeof *g);
    ASSERT(g);
    g->id = d->next_id++;
    g->kind = kind;
    snprintf(g->source, sizeof g->source, "%s", source);
    g->field_focus = -1;
    g->max_bytes = MB(256);
    DbSource *s = database_source(app, str_from_cstr(source));
    if (s && s->cfg.max_result_bytes) g->max_bytes = s->cfg.max_result_bytes;
    if (s) g->dialect = s->cfg.driver;
    if (kind == GRID_PLAN) g->plan = plan_view_new(source);
    if (kind == GRID_TABLE)
        for (int i = 0; i < 2; i++) {
            g->field_buf[i] = buf_new(1, S(""));
            g->field[i] = editor_new(g->field_buf[i]);
        }
    array_push(&d->grids, g);
    return g;
}

static void drop_rows(Grid *g) {
    db_changes_clear(&g->changes); // they name rows by position
    for (usize i = 0; i < g->pages.len; i++) pg_page_free(g->pages.items[i]);
    array_clear(&g->pages);
    array_clear(&g->page_start);
    g->rows = 0;
    g->bytes = 0;
}

static void drop_columns(Grid *g) {
    if (g->col_arena) arena_free(g->col_arena);
    g->col_arena = NULL;
    g->cols = NULL;
    g->col_count = 0;
    g->resizing = 0; // a border being dragged was of a column that is gone
    free(g->width);
    g->width = NULL;
}

static void import_forget(Grid *g) {
    free(g->import_starts);
    free(g->import_first_line);
    free(g->import_last_line);
    g->import_starts = g->import_first_line = g->import_last_line = NULL;
    g->import_batches = g->import_done = 0;
}

void grid_free(App *app, Tab *t) {
    Grid *g = t->grid;
    if (!g) return;
    if (g->owner == GRID_OWNER_DATA) data_view_closed(app, g);
    if (g->owner == GRID_OWNER_SHEET) sheet_view_closed(app, g);
    Database *d = database_of(app);
    // A portal left open for this grid is closed now rather than in a minute.
    if (g->suspended && g->console) console_finish(app, g);
    for (usize i = 0; d && i < d->grids.len; i++)
        if (d->grids.items[i] == g) {
            array_remove(&d->grids, i);
            break;
        }
    drop_rows(g);
    drop_columns(g);
    array_free(&g->pages);
    array_free(&g->page_start);
    for (u32 i = 0; i < g->key_count; i++) free(g->keys[i]);
    free(g->export_path);
    import_forget(g);
    plan_view_free(g->plan);
    for (int i = 0; i < 2; i++) {
        editor_free(g->field[i]);
        buf_free(g->field_buf[i]);
    }
    free(g);
    t->grid = NULL;
}

static void set_keys(Grid *g, const char *const *keys, u32 key_count) {
    for (u32 i = 0; i < g->key_count; i++) free(g->keys[i]);
    g->key_count = MIN(key_count, GRID_MAX_KEYS);
    for (u32 i = 0; i < g->key_count; i++) g->keys[i] = strdup(keys[i]);
}

void grid_set_table(Grid *g, const char *schema, const char *table, const char *const *keys,
                    u32 key_count, f64 estimate) {
    snprintf(g->schema, sizeof g->schema, "%s", schema);
    snprintf(g->table, sizeof g->table, "%s", table);
    set_keys(g, keys, key_count);
    g->estimate = estimate;
}

void grid_wait_keys(Grid *g, u64 node) {
    g->key_node = node;
}

// --- rows --------------------------------------------------------------------------------

static const PgPage *page_of_row(const Grid *g, u64 row, u32 *index) {
    usize lo = 0, hi = g->page_start.len;
    while (hi - lo > 1) {
        usize mid = (lo + hi) / 2;
        if (g->page_start.items[mid] <= row)
            lo = mid;
        else
            hi = mid;
    }
    if (lo >= g->pages.len) return NULL;
    const PgPage *p = g->pages.items[lo];
    u64 at = row - g->page_start.items[lo];
    if (at >= p->rows) return NULL;
    *index = (u32)at;
    return p;
}

// False for SQL NULL (and outside the rows).
static bool cell(const Grid *g, u64 row, u32 col, Str *out) {
    u32 i;
    const PgPage *p = page_of_row(g, row, &i);
    if (!p || col >= p->cols) {
        *out = S("");
        return false;
    }
    usize k = (usize)i * p->cols + col;
    *out = p->cells[k];
    return !p->nulls[k];
}

// Rows as the grid shows them: those read, then those added.
static u64 shown_rows(const Grid *g) {
    return g->rows + g->changes.added;
}

// The row of the change set behind a row on screen.
static u64 row_id(const Grid *g, u64 row) {
    return row < g->rows ? row : DB_ROW_ADDED | (row - g->rows);
}

typedef enum CellState { CELL_NULL, CELL_VALUE, CELL_DEFAULT } CellState;

// A cell as the grid shows it, by its row on screen: changed, of a row added (DEFAULT until it
// is set), or as it was read.
static CellState shown_cell(const Grid *g, u64 row, u32 col, Str *v) {
    u64 id = row_id(g, row);
    const DbCellChange *c = db_changes_get(&g->changes, id, col);
    if (c) {
        *v = c->null ? S("") : (Str){c->value, c->len};
        return c->null ? CELL_NULL : CELL_VALUE;
    }
    if (id & DB_ROW_ADDED) {
        *v = S("");
        return CELL_DEFAULT;
    }
    return cell(g, row, col, v) ? CELL_VALUE : CELL_NULL;
}

static void export_tick(App *app, Grid *g);
static void export_ask(App *app, Grid *g);

// Rows are not loaded again while changes wait: they would land on other rows.
static bool changes_wait(App *app, const Grid *g) {
    if (!db_changes_any(&g->changes) && !g->edit_request) return false;
    app_set_status(app, g->edit_request ? "the changes are being submitted"
                                        : "submit or revert the changes to the cells first");
    return true;
}

// --- loading -----------------------------------------------------------------------------

static void request_page(App *app, Grid *g) {
    DbSource *s = database_source(app, str_from_cstr(g->source));
    if (!s) {
        snprintf(g->error, sizeof g->error, "the data source \"%s\" is no longer in the settings",
                 g->source);
        g->want_load = false;
        return;
    }
    if (s->link.state != LINK_READY && s->link.state != LINK_CONNECTING) {
        g->want_load = true;
        if (s->link.state != LINK_RESOLVING && s->link.state != LINK_ASKING &&
            !database_link_start(app, s, &s->link)) {
            snprintf(g->error, sizeof g->error, "%s", s->link.error);
            g->want_load = false;
        }
        return;
    }
    g->want_load = false;
    ArenaMark scratch = scratch_begin(NULL);
    // The values of the key in the last row, for the next page.
    Str after[GRID_MAX_KEYS];
    bool keyset = g->key_count && !g->order_by[0] && g->rows;
    for (u32 i = 0; keyset && i < g->key_count; i++) {
        if (g->key_col[i] < 0 || !cell(g, g->rows - 1, (u32)g->key_col[i], &after[i]))
            keyset = false;
    }
    TablePage page = {.schema = g->schema,
                      .table = g->table,
                      .where = str_from_cstr(g->where),
                      .order_by = str_from_cstr(g->order_by),
                      .key_columns = (const char *const *)g->keys,
                      .dialect = g->dialect,
                      .key_count = (g->rows && !keyset) ? 0 : g->key_count,
                      .after = keyset ? after : NULL,
                      .offset = keyset ? 0 : g->rows,
                      .limit = GRID_PAGE};
    PgQuery q;
    catalog_table_query(&page, scratch.arena, &q);
    g->request =
        database_link_run(app, &s->link, &q, (DbPending){.kind = WAIT_GRID, .grid = g->id});
    g->loading = g->request != 0;
    scratch_end(scratch);
    app->dirty = true;
}

void grid_reload(App *app, Grid *g) {
    if (g->kind != GRID_TABLE) return;
    if (g->loading) return; // the answer to the request on its way would mix with the new one
    if (changes_wait(app, g)) return;
    drop_rows(g);
    g->complete = g->truncated = g->has_more = false;
    g->error[0] = 0;
    g->counted = false;
    g->scroll_y = g->target_y = 0;
    g->cur_row = g->anchor_row = 0;
    request_page(app, g);
}

static void more(App *app, Grid *g) {
    if (g->loading || g->counting) return;
    if (g->owner == GRID_OWNER_DATA) {
        if (g->has_more) data_view_more(app, g);
        return;
    }
    // A page would come between the rows read and those added.
    if (g->kind == GRID_TABLE && g->has_more && g->bytes < g->max_bytes && !g->changes.added)
        request_page(app, g);
    if (g->kind == GRID_RESULT && g->suspended) {
        g->loading = true;
        console_fetch(app, g);
    }
}

void grid_begin(Grid *g, u64 request, u64 console) {
    drop_rows(g);
    drop_columns(g);
    g->request = request;
    g->console = console;
    g->loading = true;
    g->complete = g->truncated = g->suspended = false;
    g->fetch_all = false;
    g->error[0] = 0;
    g->tag[0] = 0;
    g->scroll_x = g->scroll_y = g->target_x = g->target_y = 0;
    g->cur_row = g->anchor_row = 0;
    g->cur_col = g->anchor_col = 0;
}

void grid_plan_begin(Grid *g, u64 request, u64 console) {
    g->request = request;
    g->console = console;
    plan_view_running(g->plan);
}

void grid_columns(Grid *g, const PgColumn *columns, u32 count) {
    // Every page of a table brings its columns again: the first ones stay.
    if (g->cols && g->col_count == count) return;
    drop_columns(g);
    g->col_arena = arena_new(KB(4));
    g->cols = arena_alloc_n(g->col_arena, PgColumn, MAX(count, 1));
    g->col_count = count;
    for (u32 i = 0; i < count; i++) {
        g->cols[i] = columns[i];
        g->cols[i].name = str_dup(g->col_arena, columns[i].name);
    }
    g->width = calloc(MAX(count, 1), sizeof *g->width);
    ASSERT(g->width);
    for (u32 k = 0; k < GRID_MAX_KEYS; k++) g->key_col[k] = -1;
    for (u32 k = 0; k < g->key_count; k++)
        for (u32 i = 0; i < count; i++)
            if (str_eq(g->cols[i].name, str_from_cstr(g->keys[k]))) g->key_col[k] = (i32)i;
}

// Widths from the names and the first rows: a guess from the length of the text, cheap enough
// for a hundred columns, kept between 4 and 40 characters.
static void guess_widths(Grid *g, const PgPage *p) {
    for (u32 c = 0; c < g->col_count; c++) {
        if (g->width[c] > 0) continue;
        usize longest = g->cols[c].name.len + 3;
        for (u32 r = 0; r < MIN(p->rows, 100u); r++) {
            usize k = (usize)r * p->cols + c;
            if (c < p->cols && !p->nulls[k]) longest = MAX(longest, MIN(p->cells[k].len, 40));
        }
        g->width[c] = (f32)CLAMP(longest, 4, 40) * 7.5f + 12;
    }
}

void grid_rows(App *app, Grid *g, PgPage *page) {
    if (!page) return;
    if (!g->cols) { // rows without a description: the protocol forbids it
        pg_page_free(page);
        return;
    }
    if (!g->pages.len) guess_widths(g, page);
    array_push(&g->page_start, g->rows);
    array_push(&g->pages, page);
    g->rows += page->rows;
    g->bytes += page->bytes;
    app->dirty = true;
}

// --- rows that are not a database's ------------------------------------------------------

Tab *grid_data_tab(App *app, const char *title, GridOwner owner) {
    Pane *dock = app->win->dock;
    for (usize i = 0; i < dock->tabs.len; i++) {
        Tab *t = dock->tabs.items[i];
        if (t->kind != TAB_GRID || !t->grid || t->grid->owner != owner ||
            strcmp(t->od->title ? t->od->title : "", title) != 0)
            continue;
        dock->active = (u32)i;
        app->win->dock_visible = true;
        return t;
    }
    Pane *pane = app->win->active_pane;
    u32 active = pane->active;
    Focus focus = app->win->focus;
    OpenDoc *od = app_add_virtual(app, doc_new(1), title);
    Tab *t = app_dock_tab(app, od);
    t->kind = TAB_GRID;
    t->grid = grid_new(app, GRID_RESULT, "");
    t->grid->owner = owner;
    if (pane != dock) {
        app_activate(app, pane, active);
        app->win->focus = focus;
    }
    return t;
}

GridOwner grid_owner(const Grid *g) {
    return g->owner;
}

void grid_set_owner(Grid *g, GridOwner owner) {
    g->owner = owner;
}

void grid_data_begin(Grid *g, const Str *names, const bool *numeric, u32 cols) {
    f64 x = g->scroll_x, y = g->scroll_y;
    u64 row = g->cur_row;
    u32 col = g->cur_col;
    bool same = g->cols && g->col_count == cols;
    for (u32 i = 0; same && i < cols; i++) same = str_eq(g->cols[i].name, names[i]);
    grid_begin(g, 0, 0);
    if (!cols) return;
    PgColumn *columns = calloc(MAX(cols, 1), sizeof *columns);
    ASSERT(columns);
    for (u32 i = 0; i < cols; i++) {
        columns[i].name = names[i];
        columns[i].type_oid = numeric && numeric[i] ? 701 : 25; // float8, text
    }
    grid_columns(g, columns, cols);
    free(columns);
    // The same table read again keeps the place the person was at.
    if (same) {
        g->scroll_x = g->target_x = x;
        g->scroll_y = g->target_y = y;
        g->cur_row = g->anchor_row = row;
        g->cur_col = g->anchor_col = col;
    }
}

void grid_data_rows(App *app, Grid *g, const Str *cells, const bool *nulls, u32 rows) {
    if (!rows || !g->col_count) return;
    Arena *arena = arena_new(0);
    PgPage *page = arena_alloc_n(arena, PgPage, 1);
    usize n = (usize)rows * g->col_count;
    *page = (PgPage){.arena = arena, .rows = rows, .cols = g->col_count};
    page->cells = arena_alloc_n(arena, Str, n);
    page->nulls = arena_alloc_n(arena, bool, n);
    for (usize i = 0; i < n; i++) {
        page->nulls[i] = nulls && nulls[i];
        page->cells[i] = str_dup(arena, cells[i]);
        page->bytes += cells[i].len;
    }
    grid_rows(app, g, page);
}

void grid_data_end(Grid *g, const char *tag, bool more) {
    grid_complete(g, str_from_cstr(tag), g->rows, false, 0);
    g->has_more = more;
    g->complete = !more;
    g->loading = false;
    if (g->rows) {
        g->cur_row = MIN(g->cur_row, g->rows - 1);
        g->anchor_row = MIN(g->anchor_row, g->rows - 1);
    }
}

void grid_data_error(Grid *g, const char *message) {
    grid_error(g, str_from_cstr(message));
    g->loading = false;
}

bool grid_cursor_cell(const Grid *g, u32 col, Arena *arena, Str *out) {
    u32 at;
    const PgPage *p = g->rows ? page_of_row(g, g->cur_row, &at) : NULL;
    if (!p || col >= p->cols) return false;
    *out = str_dup(arena, p->cells[(usize)at * p->cols + col]);
    return true;
}

u64 grid_row_count(const Grid *g) {
    return g->rows;
}

bool grid_header_target(App *app, Str name, RectF *out) {
    // The grid in front: the active tab, or the dock's.
    Tab *t = app_active_tab(app);
    if (!t || t->kind != TAB_GRID)
        t = app->win->dock && app->win->dock->tabs.len
                ? app->win->dock->tabs.items[app->win->dock->active]
                : NULL;
    if (!t || t->kind != TAB_GRID || !t->grid || !t->grid->cols) return false;
    const Grid *g = t->grid;
    f64 x = 0;
    for (u32 c = 0; c < g->col_count; c++) {
        if (str_eq(g->cols[c].name, name)) {
            *out = (RectF){g->header.x + (f32)(x - g->scroll_x), g->header.y, px(app, g->width[c]),
                           g->header.h};
            return rect_contains(g->header, out->x + out->w * 0.5f, out->y + out->h * 0.5f);
        }
        x += px(app, g->width[c]);
    }
    return false;
}

bool grid_wants_all(const Grid *g) {
    return g->fetch_all;
}

void grid_set_sort(Grid *g, int column, bool desc) {
    g->sort_col = column > 0 && (u32)column <= g->col_count ? column : 0;
    g->sort_desc = desc;
}

int grid_sort(const Grid *g, bool *desc) {
    *desc = g->sort_desc;
    return g->sort_col;
}

void grid_suspended(Grid *g) {
    g->suspended = true;
    g->loading = false;
}

void grid_complete(Grid *g, Str tag, u64 rows, bool truncated, u64 elapsed_ns) {
    snprintf(g->tag, sizeof g->tag, "%.*s", (int)MIN(tag.len, 63), tag.ptr);
    g->elapsed_ns = elapsed_ns;
    g->suspended = false;
    if (truncated) g->truncated = true;
    if (g->kind == GRID_TABLE) {
        g->has_more = rows >= GRID_PAGE;
        if (g->bytes >= g->max_bytes && g->has_more) {
            g->truncated = true;
            g->has_more = false;
        }
        g->complete = !g->has_more;
    } else {
        g->complete = true;
    }
}

void grid_error(Grid *g, Str message) {
    snprintf(g->error, sizeof g->error, "%.*s", (int)MIN(message.len, sizeof g->error - 1),
             message.ptr);
    g->has_more = false;
}

static void import_start(App *app, Grid *g);

void grid_done(App *app, Grid *g, WaitKind kind) {
    UNUSED(kind);
    g->loading = false;
    if (g->import_after_load && g->cols) {
        g->import_after_load = false;
        import_start(app, g);
    }
    g->request = g->suspended ? g->request : 0;
    if (g->fetch_all && (g->has_more || g->suspended) && !g->error[0]) more(app, g);
    app->dirty = true;
}

void grid_count(Grid *g, u64 count, Str error) {
    g->counting = false;
    if (error.len) {
        snprintf(g->count_error, sizeof g->count_error, "%.*s", (int)MIN(error.len, 159),
                 error.ptr);
        return;
    }
    g->counted = true;
    g->count = count;
    g->count_error[0] = 0;
}

void grid_lost(Grid *g, const char *why) {
    // A submission cut off by a lost connection was rolled back by the server: the changes
    // are kept, to be submitted again.
    if (g->plan && plan_view_waiting(g->plan)) plan_view_failed(g->plan, str_from_cstr(why));
    if (g->edit_request) snprintf(g->edit_error, sizeof g->edit_error, "%s", why);
    g->edit_request = 0;
    g->loading = g->counting = g->suspended = false;
    g->has_more = false;
    g->request = 0;
    snprintf(g->error, sizeof g->error, "%s", why);
}

// Grids that wait for their connection ask again once it is there.
void grid_tick(App *app) {
    Database *d = database_of(app);
    for (usize i = 0; i < d->grids.len; i++) {
        Grid *g = d->grids.items[i];
        if (g->export_path) export_tick(app, g);
        if (g->key_node) {
            DbSource *s = database_source(app, str_from_cstr(g->source));
            CatNode *n = s && s->catalog_ready ? catalog_find(&s->catalog, g->key_node) : NULL;
            // Asked for counts as loading: the node says so only once its answer begins.
            bool waiting =
                n && !n->loaded && !n->error && s->link.state != LINK_FAILED &&
                (n->loading || database_node_pending(s, n->serial) || s->link.state != LINK_READY);
            if (waiting) continue;
            g->key_node = 0;
            if (n && n->loaded) {
                const char *keys[GRID_MAX_KEYS];
                u32 k = 0;
                for (usize c = 0; c < n->children.len && k < GRID_MAX_KEYS; c++)
                    if (n->children.items[c]->kind == CAT_COLUMN && n->children.items[c]->primary)
                        keys[k++] = n->children.items[c]->name;
                set_keys(g, keys, k);
            }
            grid_reload(app, g);
            continue;
        }
        if (!g->want_load) continue;
        DbSource *s = database_source(app, str_from_cstr(g->source));
        if (!s || s->link.state == LINK_FAILED) {
            g->want_load = false;
            snprintf(g->error, sizeof g->error, "%s", s ? s->link.error : "no such data source");
        } else if (s->link.state == LINK_READY || s->link.state == LINK_CONNECTING) {
            request_page(app, g);
        }
    }
}

// --- drawing -----------------------------------------------------------------------------

static f32 col_px(const App *app, const Grid *g, u32 c) {
    return px(app, g->width[c]);
}

// The first line of a value, at most GRID_CELL_BYTES of it, ending on a whole character.
static Str shown(Str v, bool *cut) {
    usize n = 0;
    while (n < v.len && n < GRID_CELL_BYTES && v.ptr[n] != '\n' && v.ptr[n] != '\r') n++;
    *cut = n < v.len;
    while (n > 0 && n < v.len && ((u8)v.ptr[n] & 0xC0) == 0x80) n--;
    return (Str){v.ptr, n};
}

static void sel_bounds(const Grid *g, u64 *r0, u64 *r1, u32 *c0, u32 *c1) {
    *r0 = MIN(g->cur_row, g->anchor_row);
    *r1 = MAX(g->cur_row, g->anchor_row);
    *c0 = MIN(g->cur_col, g->anchor_col);
    *c1 = MAX(g->cur_col, g->anchor_col);
    if (g->sel_mode == 1) {
        *c0 = 0;
        *c1 = g->col_count ? g->col_count - 1 : 0;
    }
    if (g->sel_mode == 2) {
        *r0 = 0;
        *r1 = shown_rows(g) ? shown_rows(g) - 1 : 0;
    }
}

static f32 button(App *app, f32 x, RectF bar, const char *label, RectF *out, bool on) {
    Str t = str_from_cstr(label);
    f32 inset = px(app, UI_INSET);
    *out = (RectF){x, bar.y + inset, ui_button_width(app, t, 0), bar.h - 2 * inset};
    ui_button(app, *out, t, UI_BUTTON_OUTLINE, 0);
    return x + out->w + px(app, UI_GAP);
}

static void draw_toolbar(App *app, Grid *g, RectF bar) {
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    gfx_rect(r, bar, g_theme.panel);
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - 1, bar.w, ui_hair(app)}, g_theme.gutter_line);
    f32 x = bar.x + px(app, 8);
    f32 baseline = bar.y + roundf((bar.h - m.line_height) * 0.5f) + m.baseline;
    char info[200];
    g->refresh_button = g->count_button = g->fetch_button = g->export_button = (RectF){0};
    g->field_rect[0] = g->field_rect[1] = (RectF){0};
    if (g->kind == GRID_TABLE) {
        x = button(app, x, bar, "Refresh", &g->refresh_button, true);
        char total[64];
        if (g->counted)
            snprintf(total, sizeof total, "%llu", (unsigned long long)g->count);
        else if (g->estimate >= 0)
            snprintf(total, sizeof total, "~%.0f", g->estimate);
        else
            snprintf(total, sizeof total, "?");
        char added[32] = "";
        if (g->changes.added) snprintf(added, sizeof added, " · %u new", g->changes.added);
        snprintf(info, sizeof info, "%s%llu of %s%s%s", g->rows ? "1–" : "",
                 (unsigned long long)g->rows, total, added, g->loading ? " …" : "");
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(info), x, baseline, g_theme.text, bar.x,
                      bar.x + bar.w) +
            px(app, 6);
        if (!g->counted)
            x = button(app, x, bar, g->counting ? "Counting…" : "Count", &g->count_button, true);
        if (g->has_more) x = button(app, x, bar, "Fetch all", &g->fetch_button, true);
        x = button(app, x, bar, g->export_path ? "Exporting…" : "Export…", &g->export_button, true);
        // The two fields share the rest.
        f32 rest = bar.x + bar.w - x - px(app, 8);
        f32 label_w = ceilf(text_width(app->win->ui_fonts, S("ORDER BY"))) + px(app, 6);
        f32 fw = MAX((rest - 2 * label_w - px(app, 10)) * 0.5f, px(app, 60));
        static const char *const labels[] = {"WHERE", "ORDER BY"};
        for (int i = 0; i < 2; i++) {
            draw_text(r, app->win->ui_fonts, str_from_cstr(labels[i]), x, baseline, g_theme.dim,
                      bar.x, bar.x + bar.w);
            x += label_w;
            g->field_rect[i] = (RectF){x, bar.y + px(app, 3), fw, bar.h - px(app, 6)};
            bool focused = g->field_focus == i && app->win->focus == FOCUS_EDITOR;
            field_draw(app, r, app->win->ui_fonts, g->field[i], g->field_rect[i], focused, S(""),
                       app->win->scale, app->now_ns);
            x += fw + px(app, 10);
        }
        return;
    }
    // A result: what ran and how long it took.
    if (g->error[0])
        snprintf(info, sizeof info, "%s", g->error);
    else
        snprintf(info, sizeof info, "%s%s%llu row%s%s", g->tag, g->tag[0] ? " · " : "",
                 (unsigned long long)g->rows, g->rows == 1 ? "" : "s",
                 g->suspended   ? " so far"
                 : g->truncated ? " (cut at the memory limit)"
                                : "");
    // A file read takes no time worth saying.
    if (!g->error[0] && g->owner != GRID_OWNER_SHEET && g->owner != GRID_OWNER_COVERAGE) {
        usize n = strlen(info);
        snprintf(info + n, sizeof info - n, " · %.0f ms", (f64)g->elapsed_ns / 1e6);
    }
    if (g->loading && !g->rows && !g->error[0]) snprintf(info, sizeof info, "running…");
    x = draw_text(r, app->win->ui_fonts, str_from_cstr(info), x, baseline,
                  g->error[0] ? g_theme.bad : g_theme.text, bar.x, bar.x + bar.w) +
        px(app, 8);
    if (g->suspended) x = button(app, x, bar, "Fetch all", &g->fetch_button, true);
    if (g->cols)
        button(app, x, bar, g->export_path ? "Exporting…" : "Export…", &g->export_button, true);
}

void grid_draw(App *app, Tab *t, RectF area, bool focused) {
    Grid *g = t->grid;
    if (!g) return;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 rh = m.line_height + px(app, 6);
    g->row_h = rh;
    gfx_rect(r, area, g_theme.background);
    // A stripe in the colour of the source.
    Color stripe;
    bool prod = false;
    if (database_tab_color(app, t, &stripe, &prod) && stripe.a > 0)
        gfx_rect(r, (RectF){area.x, area.y, area.w, MAX(2, px(app, 2))}, stripe);
    if (g->plan) {
        f32 stripe_h = MAX(2, px(app, 2));
        plan_view_draw(app, t, g->plan,
                       (RectF){area.x, area.y + stripe_h, area.w, MAX(area.h - stripe_h, 0)},
                       focused);
        return;
    }
    RectF bar = {area.x, area.y + MAX(2, px(app, 2)), area.w, rh + px(app, 4)};
    g->toolbar = bar;
    draw_toolbar(app, g, bar);
    if (g->kind == GRID_TABLE && (g->error[0] || g->field_error[0])) {
        RectF line = {area.x, bar.y + bar.h, area.w, rh};
        gfx_rect(r, line, color_alpha(g_theme.bad, 0.15f));
        draw_text(r, app->win->ui_fonts,
                  str_from_cstr(g->field_error[0] ? g->field_error : g->error), area.x + px(app, 8),
                  line.y + roundf((rh - m.line_height) * 0.5f) + m.baseline, g_theme.bad, area.x,
                  area.x + area.w);
        bar.h += rh;
    }
    f32 top = bar.y + bar.h;
    // The row numbers are as wide as the largest one.
    char last[24];
    int digits = snprintf(last, sizeof last, "%llu", (unsigned long long)MAX(shown_rows(g), 1));
    g->rownum_w = (f32)digits * digit_width(app->win->ui_fonts) * 1.2f + px(app, 14);
    g->header = (RectF){area.x + g->rownum_w, top, area.w - g->rownum_w, rh};
    g->rownums = (RectF){area.x, top + rh, g->rownum_w, MAX(area.y + area.h - top - rh, 0)};
    g->cells = (RectF){area.x + g->rownum_w, top + rh, area.w - g->rownum_w, g->rownums.h};
    if (!g->cols) {
        const char *what = g->error[0]                  ? NULL
                           : g->loading || g->want_load ? "Loading…"
                           : g->tag[0]                  ? g->tag
                                                        : "No rows.";
        if (what)
            draw_text(r, app->win->ui_fonts, str_from_cstr(what), area.x + px(app, 12),
                      top + px(app, 8) + m.baseline, g_theme.dim, area.x, area.x + area.w);
        return;
    }
    f64 total_w = 0;
    for (u32 c = 0; c < g->col_count; c++) total_w += col_px(app, g, c);
    g->max_x = MAX(total_w - g->cells.w, 0);
    g->max_y = MAX((f64)shown_rows(g) * rh - g->cells.h, 0);
    g->scroll_x = CLAMP(g->scroll_x, 0, g->max_x);
    g->scroll_y = CLAMP(g->scroll_y, 0, g->max_y);
    g->target_x = CLAMP(g->target_x, 0, g->max_x);
    g->target_y = CLAMP(g->target_y, 0, g->max_y);
    // Near the end of what is loaded, the next page is asked for.
    if ((f64)g->rows * rh - g->scroll_y < g->cells.h * 3) more(app, g);
    u64 first = (u64)(g->scroll_y / rh);
    u64 visible = (u64)(g->cells.h / rh) + 2;
    u64 r0, r1;
    u32 c0, c1;
    sel_bounds(g, &r0, &r1, &c0, &c1);
    Color sel =
        focused && g->field_focus < 0 ? g_theme.selection : color_alpha(g_theme.selection, 0.5f);
    // Columns, left to right, from the first one in view.
    u32 cfirst = 0;
    f64 cx = 0;
    while (cfirst < g->col_count && cx + col_px(app, g, cfirst) < g->scroll_x)
        cx += col_px(app, g, cfirst++);
    f32 pad = px(app, 6);
    gfx_clip(r, &g->cells);
    // A table for a screen reader: the rows in view, each cell named by its column.
    A11yTree *spoken = a11y_tree(app);
    A11yNode *table = a11y_group(app, S("table"), A11Y_TABLE, S("Table"), area);
    if (table) {
        table->count = (u32)MIN(shown_rows(g), (u64)UINT32_MAX);
        if (focused) table->state |= A11Y_FOCUSED;
    }
    for (u64 row = first; row < first + visible && row < shown_rows(g); row++) {
        f32 y = g->cells.y + (f32)((f64)row * rh - g->scroll_y);
        RectF line = {g->cells.x, y, g->cells.w, rh};
        if (spoken) {
            char name[32];
            snprintf(name, sizeof name, "Row %llu", (unsigned long long)row + 1);
            A11yNode *node = a11y_group(app, S(""), A11Y_ROW, str_from_cstr(name), line);
            node->row = (u32)row + 1;
            node->index = (u32)row + 1;
            node->count = (u32)MIN(shown_rows(g), (u64)UINT32_MAX);
        }
        bool added = row >= g->rows;
        bool deleted = !added && db_changes_is_deleted(&g->changes, row);
        if (row % 2) gfx_rect(r, line, color_alpha(g_theme.line_highlight, 0.5f));
        if (added) gfx_rect(r, line, color_alpha(g_theme.git_added, 0.18f));
        if (deleted) gfx_rect(r, line, color_alpha(g_theme.git_deleted, 0.22f));
        f64 x = cx;
        for (u32 c = cfirst; c < g->col_count; c++) {
            f32 w = col_px(app, g, c);
            f32 sx = g->cells.x + (f32)(x - g->scroll_x);
            if (sx > g->cells.x + g->cells.w) break;
            RectF box = {sx, y, w, rh};
            if (row >= r0 && row <= r1 && c >= c0 && c <= c1) gfx_rect(r, box, sel);
            Str v;
            CellState state = shown_cell(g, row, c, &v);
            if (spoken) {
                A11yNode *node = a11y_node(app, S(""), A11Y_CELL, g->cols[c].name, box);
                node->value = a11y_str(spoken, state == CELL_NULL    ? S("NULL")
                                               : state != CELL_VALUE ? S("DEFAULT")
                                                                     : shown(v, &(bool){false}));
                node->row = (u32)row + 1;
                node->column = c + 1;
                node->actions = A11Y_PRESS;
                if (row == g->cur_row && c == g->cur_col) node->state |= A11Y_SELECTED;
            }
            if (!added && db_changes_get(&g->changes, row, c))
                gfx_rect(r, box, color_alpha(g_theme.git_modified, 0.25f));
            f32 base = y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
            f32 right = sx + w - pad;
            if (state != CELL_VALUE) {
                draw_text(r, app->win->ui_fonts, state == CELL_NULL ? S("NULL") : S("DEFAULT"),
                          sx + pad, base, g_theme.dim, sx, right);
            } else {
                bool cut;
                Str s = shown(v, &cut);
                f32 tw = text_width(app->win->ui_fonts, s);
                bool fits = !cut && tw <= w - 2 * pad;
                f32 tx = db_type_number(g->cols[c].type_oid) && fits ? right - tw : sx + pad;
                Color color =
                    db_type_number(g->cols[c].type_oid) ? g_theme.syn_number : g_theme.text;
                draw_text(r, app->win->ui_fonts, s, tx, base, color, sx,
                          fits ? right + pad : right - px(app, 10));
                if (!fits)
                    draw_text(r, app->win->ui_fonts, S("\xe2\x80\xa6"), right - px(app, 9), base,
                              g_theme.dim, sx, sx + w);
            }
            gfx_rect(r, (RectF){sx + w - 1, y, ui_hair(app), rh}, g_theme.gutter_line);
            x += w;
        }
        // A row to be deleted is struck through.
        if (deleted)
            gfx_rect(r, (RectF){g->cells.x, y + rh * 0.5f, g->cells.w, MAX(1, px(app, 1))},
                     color_alpha(g_theme.git_deleted, 0.8f));
        a11y_group_end(app);
    }
    // The current cell.
    if (shown_rows(g) && g->cur_col < g->col_count && g->sel_mode == 0) {
        f64 x = 0;
        for (u32 c = 0; c < g->cur_col; c++) x += col_px(app, g, c);
        RectF box = {g->cells.x + (f32)(x - g->scroll_x),
                     g->cells.y + (f32)((f64)g->cur_row * rh - g->scroll_y),
                     col_px(app, g, g->cur_col), rh};
        gfx_rect_styled(r, box, color_alpha(g_theme.accent, 0), 0, MAX(1, px(app, 1.5f)),
                        focused && g->field_focus < 0 ? g_theme.accent : g_theme.dim);
    }
    gfx_clip(r, NULL);
    // The header stays at the top; the row numbers at the left.
    gfx_rect(r, (RectF){area.x, g->header.y, area.w, rh}, g_theme.panel);
    gfx_clip(r, &g->header);
    f64 x = cx;
    i32 hover_col = -1;
    f32 hover_x = 0;
    a11y_group(app, S("header"), A11Y_ROW, S("Columns"), g->header);
    for (u32 c = cfirst; c < g->col_count; c++) {
        f32 w = col_px(app, g, c);
        f32 sx = g->header.x + (f32)(x - g->scroll_x);
        if (sx > g->header.x + g->header.w) break;
        A11yNode *node =
            a11y_node(app, S(""), A11Y_CELL, g->cols[c].name, (RectF){sx, g->header.y, w, rh});
        if (node) {
            node->column = c + 1;
            node->actions = A11Y_PRESS;
        }
        f32 base = g->header.y + roundf((rh - m.line_height) * 0.5f) + m.baseline;
        bool key = false;
        for (u32 k = 0; k < g->key_count; k++) key |= g->key_col[k] == (i32)c;
        f32 right =
            sx + w - pad - (key ? px(app, 20) : 0) - (g->sort_col == (int)c + 1 ? px(app, 12) : 0);
        draw_text_styled(r, app->win->ui_fonts, g->cols[c].name, sx + pad, base, g_theme.text, sx,
                         right, FONT_BOLD);
        if (key)
            draw_text(r, app->win->ui_fonts, S("PK"), sx + w - pad - px(app, 18), base,
                      g_theme.warn, sx, sx + w);
        if (g->sort_col == (int)c + 1)
            draw_text(r, app->win->ui_fonts, g->sort_desc ? S("v") : S("^"),
                      sx + w - pad - px(app, 8) - (key ? px(app, 20) : 0), base, g_theme.dim, sx,
                      sx + w);
        gfx_rect(r, (RectF){sx + w - 1, g->header.y, ui_hair(app), rh}, g_theme.panel_border);
        if (rect_contains((RectF){sx, g->header.y, w, rh}, app->assist.mouse_x,
                          app->assist.mouse_y)) {
            hover_col = (i32)c;
            hover_x = sx;
        }
        x += w;
    }
    a11y_group_end(app);
    a11y_group_end(app);
    gfx_clip(r, NULL);
    gfx_rect(r, (RectF){area.x, g->header.y + rh - 1, area.w, ui_hair(app)}, g_theme.panel_border);
    gfx_rect(r, g->rownums, g_theme.panel);
    gfx_clip(r, &g->rownums);
    for (u64 row = first; row < first + visible && row < shown_rows(g); row++) {
        f32 y = g->cells.y + (f32)((f64)row * rh - g->scroll_y);
        char num[24];
        int n = snprintf(num, sizeof num, "%llu", (unsigned long long)row + 1);
        f32 w = text_width(app->win->ui_fonts, (Str){num, (usize)n});
        bool on = row >= r0 && row <= r1;
        Color color = row >= g->rows                            ? g_theme.git_added
                      : db_changes_is_deleted(&g->changes, row) ? g_theme.git_deleted
                      : on                                      ? g_theme.text
                                                                : g_theme.dim;
        draw_text(r, app->win->ui_fonts, (Str){num, (usize)n}, area.x + g->rownum_w - pad - w,
                  y + roundf((rh - m.line_height) * 0.5f) + m.baseline, color, area.x,
                  area.x + g->rownum_w);
    }
    gfx_clip(r, NULL);
    // Scrollbar thumbs, drawn as the editor draws its own.
    f32 thick = px(app, g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8);
    f32 alpha = app_scrollbar_alpha(app, t);
    Color thumb = color_alpha(g_theme.scrollbar, alpha);
    if (alpha > 0 && g->max_y > 0) {
        f32 len = MAX(px(app, 24), g->cells.h * g->cells.h / (f32)(g->max_y + g->cells.h));
        f32 at = g->cells.y + (g->cells.h - len) * (f32)(g->scroll_y / g->max_y);
        gfx_rect_styled(r, (RectF){g->cells.x + g->cells.w - thick - px(app, 3), at, thick, len},
                        thumb, thick * 0.5f, 0, thumb);
    }
    if (alpha > 0 && g->max_x > 0) {
        f32 len = MAX(px(app, 24), g->cells.w * g->cells.w / (f32)(g->max_x + g->cells.w));
        f32 at = g->cells.x + (g->cells.w - len) * (f32)(g->scroll_x / g->max_x);
        gfx_rect_styled(r, (RectF){at, g->cells.y + g->cells.h - thick - px(app, 3), len, thick},
                        thumb, thick * 0.5f, 0, thumb);
    }
    // Below the last row: how the result ended.
    f32 end_y = g->cells.y + (f32)((f64)shown_rows(g) * rh - g->scroll_y);
    if (end_y + rh < g->cells.y + g->cells.h) {
        const char *note =
            g->error[0] && g->kind == GRID_RESULT ? g->error
            : g->loading                          ? "Loading…"
            : g->truncated
                ? "The rest was left out: the result reached the memory limit (max_result_mb)."
                : NULL;
        if (note)
            draw_text(r, app->win->ui_fonts, str_from_cstr(note), g->cells.x + pad,
                      end_y + roundf((rh - m.line_height) * 0.5f) + m.baseline,
                      g->error[0] ? g_theme.bad : g_theme.dim, g->cells.x, g->cells.x + g->cells.w);
    }
    // The type of the column under the pointer.
    if (hover_col >= 0 && !app->win->picker.open && !app->win->ctx.open) {
        char tip[96];
        snprintf(tip, sizeof tip, "%.*s · type %u%s", STR_ARG(g->cols[hover_col].name),
                 g->cols[hover_col].type_oid,
                 db_type_number(g->cols[hover_col].type_oid) ? " (number)"
                 : db_type_json(g->cols[hover_col].type_oid) ? " (json)"
                 : db_type_bool(g->cols[hover_col].type_oid) ? " (boolean)"
                                                             : "");
        Str ts = str_from_cstr(tip);
        f32 w = ceilf(text_width(app->win->ui_fonts, ts)) + 2 * pad;
        RectF box = {MIN(hover_x, area.x + area.w - w), g->header.y + rh + px(app, 2), w, rh};
        Color fill = g_theme.popup;
        fill.a = 1;
        gfx_rect_styled(r, box, fill, px(app, UI_RADIUS), ui_hair(app), g_theme.popup_border);
        draw_text(r, app->win->ui_fonts, ts, box.x + pad,
                  box.y + roundf((rh - m.line_height) * 0.5f) + m.baseline, g_theme.text, box.x,
                  box.x + w);
    }
}

// --- input -------------------------------------------------------------------------------

Editor *grid_field(Tab *t) {
    if (!t || t->kind != TAB_GRID || !t->grid || t->grid->field_focus < 0) return NULL;
    return t->grid->field[t->grid->field_focus];
}

static void keep_in_view(Grid *g, const App *app) {
    f64 y = (f64)g->cur_row * g->row_h;
    if (y < g->scroll_y) g->scroll_y = y;
    if (y + g->row_h > g->scroll_y + g->cells.h) g->scroll_y = y + g->row_h - g->cells.h;
    g->target_y = g->scroll_y;
    if (!g->width) return;
    f64 x = 0;
    for (u32 c = 0; c < g->cur_col && c < g->col_count; c++) x += px(app, g->width[c]);
    f64 w = g->cur_col < g->col_count ? px(app, g->width[g->cur_col]) : 0;
    if (x < g->scroll_x) g->scroll_x = x;
    if (x + w > g->scroll_x + g->cells.w) g->scroll_x = x + w - g->cells.w;
    g->target_x = g->scroll_x;
}

static bool hit_cell(const App *app, const Grid *g, f32 x, f32 y, u64 *row, u32 *col) {
    if (!g->cols || !g->col_count || g->row_h <= 0) return false;
    f64 fx = (f64)(x - g->cells.x) + g->scroll_x;
    f64 acc = 0;
    u32 c = 0;
    while (c < g->col_count && acc + px(app, g->width[c]) <= fx) acc += px(app, g->width[c++]);
    if (c >= g->col_count) c = g->col_count - 1;
    *col = c;
    f64 fy = (f64)(y - g->cells.y) + g->scroll_y;
    u64 r = fy < 0 ? 0 : (u64)(fy / g->row_h);
    *row = shown_rows(g) ? MIN(r, shown_rows(g) - 1) : 0;
    return true;
}

// The border of a column under x in the header: the column + 1, or 0.
static int border_at(const App *app, const Grid *g, f32 x) {
    f64 acc = -g->scroll_x;
    for (u32 c = 0; c < g->col_count; c++) {
        acc += px(app, g->width[c]);
        if (fabs((f64)(x - g->header.x) - acc) <= px(app, 4)) return (int)c + 1;
    }
    return 0;
}

static void apply_filter(App *app, Grid *g) {
    if (changes_wait(app, g)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str where = str_trim(rope_to_str(buf_text(g->field_buf[0]), scratch.arena));
    Str order = str_trim(rope_to_str(buf_text(g->field_buf[1]), scratch.arena));
    const char *why = NULL;
    g->field_error[0] = 0;
    if (where.len && !sql_fragment_ok(g->dialect, where, &why))
        snprintf(g->field_error, sizeof g->field_error, "WHERE: %s", why);
    else if (order.len && !sql_fragment_ok(g->dialect, order, &why))
        snprintf(g->field_error, sizeof g->field_error, "ORDER BY: %s", why);
    if (!g->field_error[0]) {
        snprintf(g->where, sizeof g->where, "%.*s", (int)MIN(where.len, 1023), where.ptr);
        snprintf(g->order_by, sizeof g->order_by, "%.*s", (int)MIN(order.len, 1023), order.ptr);
        if (!order.len) g->sort_col = 0;
        grid_reload(app, g);
    }
    scratch_end(scratch);
}

static void sort_by(App *app, Grid *g, u32 c) {
    if (g->owner == GRID_OWNER_COVERAGE) {
        // The tab orders its own rows: ascending, descending, then by path again.
        if (g->sort_col == (int)c + 1 && g->sort_desc)
            grid_set_sort(g, 0, false);
        else
            grid_set_sort(g, (int)c + 1, g->sort_col == (int)c + 1);
        coverage_grid_sorted(app, g);
        return;
    }
    if (g->owner == GRID_OWNER_DATA) {
        // The program orders its own table: ascending, descending, then as it was.
        if (g->sort_col == (int)c + 1 && g->sort_desc)
            grid_set_sort(g, 0, false);
        else
            grid_set_sort(g, (int)c + 1, g->sort_col == (int)c + 1);
        // Another order is another table: from its top.
        g->scroll_y = g->target_y = 0;
        g->cur_row = g->anchor_row = 0;
        data_view_reload(app, g);
        return;
    }
    if (g->kind != GRID_TABLE || changes_wait(app, g)) return;
    if (g->sort_col == (int)c + 1 && !g->sort_desc) {
        g->sort_desc = true;
    } else if (g->sort_col == (int)c + 1) {
        g->sort_col = 0;
    } else {
        g->sort_col = (int)c + 1;
        g->sort_desc = false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = g->sort_col
                   ? str_fmt(scratch.arena, "%.*s%s",
                             STR_ARG(sql_quote_ident(scratch.arena, g->dialect, g->cols[c].name)),
                             g->sort_desc ? " DESC" : "")
                   : S("");
    editor_select_all(g->field[1]);
    editor_insert(g->field[1], text);
    scratch_end(scratch);
    apply_filter(app, g);
}

static void count_rows(App *app, Grid *g) {
    if (g->kind != GRID_TABLE || g->counting) return;
    DbSource *s = database_source(app, str_from_cstr(g->source));
    if (!s || (s->link.state != LINK_READY && s->link.state != LINK_CONNECTING)) return;
    ArenaMark scratch = scratch_begin(NULL);
    PgQuery q;
    catalog_count_query(g->dialect, g->schema, g->table, str_from_cstr(g->where), scratch.arena,
                        &q);
    g->counting =
        database_link_run(app, &s->link, &q, (DbPending){.kind = WAIT_COUNT, .grid = g->id}) != 0;
    scratch_end(scratch);
}

static void fetch_all(App *app, Grid *g) {
    if (g->kind == GRID_TABLE && g->changes.added) {
        app_set_status(app, "submit or revert the rows added first");
        return;
    }
    g->fetch_all = true;
    more(app, g);
}

void grid_mouse_down(App *app, Tab *t, const Event *ev) {
    Grid *g = t->grid;
    if (!g) return;
    app->dirty = true;
    if (g->plan) {
        plan_view_mouse_down(app, g->plan, ev);
        return;
    }
    f32 x = ev->x, y = ev->y;
    if (rect_contains(g->toolbar, x, y)) {
        g->field_focus = -1;
        if (rect_contains(g->refresh_button, x, y))
            grid_reload(app, g);
        else if (rect_contains(g->count_button, x, y))
            count_rows(app, g);
        else if (rect_contains(g->fetch_button, x, y))
            fetch_all(app, g);
        else if (rect_contains(g->export_button, x, y))
            export_ask(app, g);
        for (int i = 0; i < 2; i++)
            if (g->field[i] && rect_contains(g->field_rect[i], x, y)) g->field_focus = i;
        return;
    }
    g->field_focus = -1;
    if (!g->cols) return;
    bool extend = (ev->mods & MOD_SHIFT) != 0;
    if (rect_contains(g->header, x, y)) {
        int border = border_at(app, g, x);
        if (border) {
            g->resizing = border;
            g->resize_x0 = x;
            g->resize_w0 = g->width[border - 1];
            return;
        }
        u64 row;
        u32 col;
        hit_cell(app, g, x, g->cells.y, &row, &col);
        if ((g->kind == GRID_TABLE || g->owner == GRID_OWNER_DATA ||
             g->owner == GRID_OWNER_COVERAGE) &&
            !extend) {
            sort_by(app, g, col);
            return;
        }
        g->sel_mode = 2;
        g->cur_col = col;
        if (!extend) g->anchor_col = col;
        return;
    }
    u64 row;
    u32 col;
    if (!hit_cell(app, g, MAX(x, g->cells.x), y, &row, &col) || !shown_rows(g)) return;
    if (rect_contains(g->rownums, x, y)) {
        g->sel_mode = 1;
        g->cur_row = row;
        if (!extend) g->anchor_row = row;
        g->dragging = true;
        return;
    }
    g->sel_mode = 0;
    g->cur_row = row;
    g->cur_col = col;
    if (!extend) {
        g->anchor_row = row;
        g->anchor_col = col;
    }
    g->dragging = true;
    if (ev->clicks >= 2) act_grid(app, GRID_VIEW_VALUE, 0);
}

void grid_mouse_drag(App *app, Tab *t, f32 x, f32 y) {
    Grid *g = t->grid;
    if (!g) return;
    if (g->resizing) {
        f32 w = g->resize_w0 + (x - g->resize_x0) / MAX(app->win->scale, 1);
        g->width[g->resizing - 1] = CLAMP(w, 24, 1200);
        app->dirty = true;
        return;
    }
    if (!g->dragging) return;
    u64 row;
    u32 col;
    if (hit_cell(app, g, x, y, &row, &col)) {
        g->cur_row = row;
        if (g->sel_mode == 0) g->cur_col = col;
        keep_in_view(g, app);
        app->dirty = true;
    }
}

void grid_mouse_up(App *app, Tab *t) {
    UNUSED(app);
    if (!t->grid) return;
    t->grid->resizing = 0;
    t->grid->dragging = false;
}

void grid_scroll(App *app, Tab *t, const Event *ev) {
    Grid *g = t->grid;
    if (!g) return;
    if (g->plan) {
        plan_view_scroll(app, g->plan, ev);
        app->dirty = true;
        return;
    }
    bool sideways = (ev->mods & MOD_SHIFT) != 0;
    // Clamped now, not only when drawn: a gesture that went past an end would otherwise have
    // to be undone before the view moved back.
    g->target_x = CLAMP(g->target_x + (sideways ? ev->scroll_y : ev->scroll_x), 0, g->max_x);
    g->target_y = CLAMP(g->target_y + (sideways ? 0 : ev->scroll_y), 0, g->max_y);
    // A trackpad already moves smoothly; a wheel notch glides there in grid_update.
    if (ev->scroll_precise) {
        g->scroll_x = g->target_x;
        g->scroll_y = g->target_y;
    }
    app->dirty = true;
}

bool grid_update(Tab *t, f64 dt) {
    Grid *g = t->grid;
    if (!g) return false;
    if (g->plan) return plan_view_update(g->plan, dt);
    f64 dx = g->target_x - g->scroll_x, dy = g->target_y - g->scroll_y;
    if (fabs(dx) <= 0.5 && fabs(dy) <= 0.5) {
        g->scroll_x = g->target_x;
        g->scroll_y = g->target_y;
        return false;
    }
    // The editor's ease-out, independent of the frame rate.
    f64 k = 1.0 - exp(-dt * 24.0);
    g->scroll_x += dx * k;
    g->scroll_y += dy * k;
    return true;
}

// --- copying -----------------------------------------------------------------------------

static void put(ByteBuf *b, Str s) {
    array_append(b, s.ptr, s.len);
}

static void put_c(ByteBuf *b, const char *s) {
    array_append(b, s, strlen(s));
}

static void json_string(ByteBuf *b, Str v) {
    JsonWriter w = json_writer(b);
    json_write_str(&w, v);
}

// The selection in a format: TSV (values only, as a spreadsheet pastes them), or CSV (with a
// header), JSON (an array of objects) or INSERT statements, written as an export writes them.
static void copy_selection(App *app, Grid *g, int format) {
    if (!g->cols || !g->col_count || !shown_rows(g)) return;
    u64 r0, r1;
    u32 c0, c1;
    sel_bounds(g, &r0, &r1, &c0, &c1);
    r1 = MIN(r1, shown_rows(g) - 1);
    c1 = MIN(c1, g->col_count - 1);
    ByteBuf b = {0};
    ArenaMark scratch = scratch_begin(NULL);
    u32 n = c1 - c0 + 1;
    Str *values = arena_push(scratch.arena, sizeof(Str) * n, _Alignof(Str));
    bool *nulls = arena_push(scratch.arena, n, 1);
    static const DbExportFormat formats[] = {DB_EXPORT_TSV, DB_EXPORT_CSV, DB_EXPORT_JSON,
                                             DB_EXPORT_SQL};
    DbExport e = {.format = formats[format],
                  .cols = g->cols + c0,
                  .col_count = n,
                  .header = true,
                  .dialect = g->dialect,
                  .target = g->kind == GRID_TABLE
                                ? sql_qualified(scratch.arena, g->dialect, str_from_cstr(g->schema),
                                                str_from_cstr(g->table))
                                : S("result")};
    if (format) db_export_begin(&e, &b);
    for (u64 row = r0; row <= r1; row++) {
        for (u32 c = 0; c < n; c++) nulls[c] = shown_cell(g, row, c0 + c, &values[c]) != CELL_VALUE;
        if (format) {
            db_export_row(&e, &b, values, nulls);
            continue;
        }
        for (u32 c = 0; c < n; c++) {
            if (c) array_push(&b, '\t');
            if (!nulls[c]) put(&b, values[c]);
        }
        array_push(&b, '\n');
    }
    if (format) db_export_end(&e, &b);
    clipboard_set((Str){(const char *)b.items, b.len});
    static const char *const names[] = {"TSV", "CSV", "JSON", "INSERT statements"};
    app_set_status(app, "copied %llu row%s as %s", (unsigned long long)(r1 - r0 + 1),
                   r1 == r0 ? "" : "s", names[format]);
    array_free(&b);
    scratch_end(scratch);
}

// --- exporting ---------------------------------------------------------------------------

static Grid *active_grid(App *app);

// Every row the grid holds, to the file, a megabyte at a time through a file beside it that
// takes the name once it is whole.
static void export_write(App *app, Grid *g) {
    char *path = g->export_path;
    g->export_path = NULL;
    ArenaMark scratch = scratch_begin(NULL);
    char *part = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s.part", path));
    FILE *f = fopen(part, "wb");
    if (!f) {
        app_set_status(app, "cannot write %s: %s", part, strerror(errno));
        free(path);
        scratch_end(scratch);
        return;
    }
    Str name = g->kind == GRID_TABLE ? str_from_cstr(g->table) : S("result");
    DbExport e = {.format = g->export_format,
                  .cols = g->cols,
                  .col_count = g->col_count,
                  .header = true,
                  .dialect = g->dialect,
                  .target = g->kind == GRID_TABLE
                                ? sql_qualified(scratch.arena, g->dialect, str_from_cstr(g->schema),
                                                str_from_cstr(g->table))
                                : S("result"),
                  .title = name};
    Str *values = arena_push(scratch.arena, sizeof(Str) * MAX(g->col_count, 1), _Alignof(Str));
    bool *nulls = arena_push(scratch.arena, MAX(g->col_count, 1), 1);
    ByteBuf out = {0};
    bool ok = true;
    db_export_begin(&e, &out);
    for (usize p = 0; p < g->pages.len && ok; p++) {
        const PgPage *page = g->pages.items[p];
        for (u32 r = 0; r < page->rows && ok; r++) {
            usize k = (usize)r * page->cols;
            if (page->cols == g->col_count) {
                db_export_row(&e, &out, page->cells + k, page->nulls + k);
            } else { // not from this server, but a short row must not be read past its end
                for (u32 c = 0; c < g->col_count; c++) {
                    nulls[c] = c >= page->cols || page->nulls[k + c];
                    values[c] = c < page->cols ? page->cells[k + c] : S("");
                }
                db_export_row(&e, &out, values, nulls);
            }
            if (out.len >= MB(1)) {
                ok = fwrite(out.items, 1, out.len, f) == out.len;
                out.len = 0;
            }
        }
    }
    db_export_end(&e, &out);
    if (ok && out.len) ok = fwrite(out.items, 1, out.len, f) == out.len;
    int saved = errno;
    ok = (fclose(f) == 0) && ok;
    if (ok && rename(part, path) != 0) ok = false, saved = errno;
    array_free(&out);
    if (!ok) {
        remove(part);
        app_set_status(app, "cannot write %s: %s", path, strerror(saved));
    } else {
        app_set_status(app, "exported %llu row%s as %s to %s%s", (unsigned long long)e.rows,
                       e.rows == 1 ? "" : "s", db_export_name(e.format), path,
                       g->truncated ? "; the result itself had rows left out" : "");
    }
    free(path);
    scratch_end(scratch);
}

// Whether every row the grid will get is there.
static bool export_ready(const Grid *g) {
    bool more_rows = g->kind == GRID_TABLE ? g->has_more : g->suspended;
    return g->cols && !g->loading && !g->key_node && !g->want_load && !more_rows;
}

static void export_tick(App *app, Grid *g) {
    if (g->error[0]) {
        app_set_status(app, "not exported: %s", g->error);
        free(g->export_path);
        g->export_path = NULL;
    } else if (export_ready(g)) {
        export_write(app, g);
    } else if (!g->loading && !g->counting) {
        more(app, g);
    }
}

static void export_start(App *app, Grid *g, DbExportFormat format, const char *path) {
    if (!g->cols) {
        app_set_status(app, "nothing to export: the statement returned no rows");
        return;
    }
    // The rest of the rows would come between those read and those added.
    if (g->changes.added) {
        app_set_status(app, "submit or revert the rows added first");
        return;
    }
    free(g->export_path);
    g->export_path = strdup(path);
    ASSERT(g->export_path);
    g->export_format = format;
    // The rest of the rows first, as Fetch All would; the file is written once they are in.
    g->fetch_all = true;
    if (!export_ready(g)) app_set_status(app, "exporting: fetching the rest of the rows…");
    export_tick(app, g);
}

struct GridExport {
    u64 grid;
    DbExportFormat format;
    char *path;
};

static struct GridExport *grid_export_of(App *app) {
    if (!app->grid_export) {
        app->grid_export = calloc(1, sizeof *app->grid_export);
        ASSERT(app->grid_export);
    }
    return app->grid_export;
}

static Grid *export_grid(App *app) {
    struct GridExport *ex = grid_export_of(app);
    Grid *g = ex->grid ? grid_find(app, ex->grid) : NULL;
    if (!g) app_set_status(app, "the grid was closed");
    return g;
}

static void replace_answer(App *app, const PickItem *item, Str text) {
    struct GridExport *ex = grid_export_of(app);
    UNUSED(text);
    Grid *g = item->ref == 0 ? export_grid(app) : NULL;
    if (g) export_start(app, g, ex->format, ex->path);
    free(ex->path);
    ex->path = NULL;
}

static void path_answer(App *app, const PickItem *item, Str text) {
    struct GridExport *ex = grid_export_of(app);
    UNUSED(item);
    text = str_trim(text);
    Grid *g = text.len ? export_grid(app) : NULL;
    if (!g) return;
    ArenaMark scratch = scratch_begin(NULL);
    free(ex->path);
    ex->path = app_absolute_path(app, str_cstr(scratch.arena, text));
    scratch_end(scratch);
    if (os_file_info(ex->path).exists) {
        char question[600];
        snprintf(question, sizeof question, "%s exists. Replace it?", ex->path);
        static const char *const choices[] = {"Replace", "Cancel"};
        app_ask(app, question, choices, 2, replace_answer);
        return;
    }
    export_start(app, g, ex->format, ex->path);
    free(ex->path);
    ex->path = NULL;
}

static void format_answer(App *app, const PickItem *item, Str text) {
    struct GridExport *ex = grid_export_of(app);
    UNUSED(text);
    Grid *g = export_grid(app);
    if (!g || item->ref >= DB_EXPORT_COUNT) return;
    ex->format = (DbExportFormat)item->ref;
    picker_open(app, PICK_INPUT, "Export to (a path, relative to the project)", path_answer);
    ArenaMark scratch = scratch_begin(NULL);
    Str name = g->kind == GRID_TABLE ? str_from_cstr(g->table) : S("result");
    editor_insert(app->win->picker.query, str_fmt(scratch.arena, "%.*s.%s", STR_ARG(name),
                                                  db_export_extension(ex->format)));
    scratch_end(scratch);
}

static void export_ask(App *app, Grid *g) {
    struct GridExport *ex = grid_export_of(app);
    if (!g->cols) {
        app_set_status(app, "nothing to export: the statement returned no rows");
        return;
    }
    static const char *const details[DB_EXPORT_COUNT] = {
        [DB_EXPORT_CSV] = ".csv, a header line; spreadsheets read it",
        [DB_EXPORT_TSV] = ".tsv, tab-separated as COPY writes text",
        [DB_EXPORT_JSON] = ".json, an array of objects",
        [DB_EXPORT_SQL] = ".sql, one INSERT statement a row",
        [DB_EXPORT_MARKDOWN] = ".md, a table",
        [DB_EXPORT_HTML] = ".html, a page with a table",
    };
    ex->grid = g->id;
    Picker *p = &app->win->picker;
    picker_open_list(app, "Export the rows as", format_answer);
    array_clear(&p->all);
    for (u32 i = 0; i < DB_EXPORT_COUNT; i++) {
        PickItem it = {.ref = i};
        snprintf(it.label, sizeof it.label, "%s", db_export_name((DbExportFormat)i));
        snprintf(it.detail, sizeof it.detail, "%s", details[i]);
        array_push(&p->all, it);
    }
    p->seen_edits = (usize)-1;
}

bool grid_export_to(App *app, const char *spec) {
    Grid *g = active_grid(app);
    const char *colon = strchr(spec, ':');
    DbExportFormat format;
    if (!g || !colon || !colon[1] ||
        !db_export_parse((Str){spec, (usize)(colon - spec)}, &format)) {
        app_set_status(app, "grid-export:FORMAT:PATH needs a grid, a format (csv, tsv, json, "
                            "sql, md, html) and a path");
        return false;
    }
    char *path = app_absolute_path(app, colon + 1);
    // Without a question, nothing is replaced.
    if (os_file_info(path).exists)
        app_set_status(app, "not exported: %s exists", path);
    else
        export_start(app, g, format, path);
    free(path);
    return true;
}

// JSON laid out for reading.
static void pretty(ByteBuf *b, const JsonValue *v, int depth) {
    char pad[128];
    int n = MIN(depth * 2 + 2, 126);
    memset(pad, ' ', (usize)n);
    pad[n] = 0;
    switch (v->type) {
    case JSON_OBJECT:
        put_c(b, "{");
        for (u32 i = 0; i < v->member_count; i++) {
            put_c(b, i ? ",\n" : "\n");
            put_c(b, pad);
            json_string(b, v->members[i].key);
            put_c(b, ": ");
            pretty(b, v->members[i].value, depth + 1);
        }
        if (v->member_count) {
            put_c(b, "\n");
            pad[n - 2] = 0;
            put_c(b, pad);
        }
        put_c(b, "}");
        break;
    case JSON_ARRAY:
        put_c(b, "[");
        for (u32 i = 0; i < v->item_count; i++) {
            put_c(b, i ? ",\n" : "\n");
            put_c(b, pad);
            pretty(b, v->items[i], depth + 1);
        }
        if (v->item_count) {
            put_c(b, "\n");
            pad[n - 2] = 0;
            put_c(b, pad);
        }
        put_c(b, "]");
        break;
    default: {
        JsonWriter w = json_writer(b);
        json_write_value(&w, v);
    }
    }
}

static void view_value(App *app, Grid *g) {
    Str v;
    if (!g->cols || !shown_rows(g) || g->cur_col >= g->col_count) return;
    bool null = shown_cell(g, g->cur_row, g->cur_col, &v) != CELL_VALUE;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = null ? S("NULL") : v;
    bool looks_json = v.len && (v.ptr[0] == '{' || v.ptr[0] == '[');
    if (!null && (db_type_json(g->cols[g->cur_col].type_oid) || looks_json)) {
        const JsonValue *j = json_parse(scratch.arena, v, NULL);
        if (j) {
            ByteBuf b = {0};
            pretty(&b, j, 0);
            text = str_dup(scratch.arena, (Str){(const char *)b.items, b.len});
            array_free(&b);
        }
    }
    char title[200];
    snprintf(title, sizeof title, "%.*s, row %llu", (int)MIN(g->cols[g->cur_col].name.len, 100),
             g->cols[g->cur_col].name.ptr, (unsigned long long)g->cur_row + 1);
    for (char *p = title; *p; p++)
        if (*p == '/') *p = '_';
    database_show_text(app, title, text, false);
    scratch_end(scratch);
}

// --- changing cells ------------------------------------------------------------------------

// What a question about a grid's cells is about while it is open.
struct GridEdit {
    u64 grid;
    u64 row; // the change set's id of the row
    u32 col;
    char *sql; // the statements waiting for "Submit"
    // The file whose import waits for an answer, and how it is read.
    char import_path[1024];
    DbImportOptions import_options;
};

static struct GridEdit *grid_edit_of(App *app) {
    if (!app->grid_edit) {
        app->grid_edit = calloc(1, sizeof *app->grid_edit);
        ASSERT(app->grid_edit);
    }
    return app->grid_edit;
}

static Grid *active_grid(App *app) {
    Tab *t = app_active_tab(app);
    return t && t->kind == TAB_GRID ? t->grid : NULL;
}

// Why nothing of this grid can be changed, or NULL.
static const char *not_writable(App *app, const Grid *g, DbSource **source) {
    if (g->kind != GRID_TABLE) return "only the cells of a table can be changed, not a result's";
    DbSource *s = database_source(app, str_from_cstr(g->source));
    if (!s) return "the data source is no longer in the settings";
    if (s->cfg.read_only)
        return "the data source is read-only: \"read_only\": false in its settings allows changes";
    if (g->edit_request) return "the changes are being submitted";
    if (!g->cols) return "the table's columns are not loaded yet";
    if (source) *source = s;
    return NULL;
}

// Why the rows read cannot be told apart on the server, or NULL.
static const char *no_key(const Grid *g) {
    if (!g->key_count) return "the table has no primary key: its rows cannot be told apart";
    for (u32 k = 0; k < g->key_count; k++)
        if (g->key_col[k] < 0) return "a column of the primary key is not in the grid";
    return NULL;
}

// Why the cells of a row on screen cannot be changed, or NULL: rows added need no key.
static const char *not_editable(App *app, const Grid *g, u64 row) {
    const char *why = not_writable(app, g, NULL);
    if (why) return why;
    if (row >= g->rows) return NULL;
    if (db_changes_is_deleted(&g->changes, row))
        return "the row is marked for deletion: Revert Changes takes it back";
    return no_key(g);
}

static bool row_exists(const Grid *g, u64 id) {
    return (id & DB_ROW_ADDED) ? (id & ~DB_ROW_ADDED) < g->changes.added : id < g->rows;
}

static void set_cell(Grid *g, u64 id, u32 col, Str value, bool null) {
    Str original = S("");
    bool original_null = (id & DB_ROW_ADDED) || !cell(g, id, col, &original);
    db_changes_set(&g->changes, id, col, value, null, original, original_null);
}

// "2 changed rows", "1 deleted row, 2 changed rows and 1 new row".
static void describe_changes(const Grid *g, char *out, usize cap) {
    u32 counts[3] = {(u32)g->changes.deleted.len, db_changes_rows(&g->changes), g->changes.added};
    static const char *const words[3] = {"deleted", "changed", "new"};
    u32 parts = 0, total = 0;
    for (int i = 0; i < 3; i++) parts += counts[i] > 0;
    out[0] = 0;
    usize len = 0;
    for (int i = 0; i < 3; i++) {
        if (!counts[i]) continue;
        total++;
        const char *sep = total == 1 ? "" : total == parts ? " and " : ", ";
        len += (usize)snprintf(out + len, len < cap ? cap - len : 0, "%s%u %s row%s", sep,
                               counts[i], words[i], counts[i] == 1 ? "" : "s");
        if (len >= cap) return;
    }
}

static void changes_status(App *app, const Grid *g) {
    char what[160];
    describe_changes(g, what, sizeof what);
    app_set_status(app, "%s: Cmd+Enter submits them", what[0] ? what : "no changes");
    app->dirty = true;
}

static void edit_answer(App *app, const PickItem *item, Str text) {
    struct GridEdit *ed = grid_edit_of(app);
    UNUSED(item);
    Grid *g = grid_find(app, ed->grid);
    if (!g || !row_exists(g, ed->row) || ed->col >= g->col_count) return;
    u64 shown = (ed->row & DB_ROW_ADDED) ? g->rows + (ed->row & ~DB_ROW_ADDED) : ed->row;
    if (not_editable(app, g, shown)) return;
    set_cell(g, ed->row, ed->col, text, false);
    changes_status(app, g);
}

static void edit_cell(App *app, Grid *g) {
    struct GridEdit *ed = grid_edit_of(app);
    const char *why = shown_rows(g) ? not_editable(app, g, g->cur_row) : NULL;
    if (why || !shown_rows(g) || g->cur_col >= g->col_count) {
        app_set_status(app, "%s", why ? why : "no cell to change");
        return;
    }
    Str v;
    bool present = shown_cell(g, g->cur_row, g->cur_col, &v) == CELL_VALUE;
    if (present && (str_find_char(v, '\n') != STR_NPOS || str_find_char(v, '\r') != STR_NPOS)) {
        app_set_status(app, "a value of several lines: change it with UPDATE in a console");
        return;
    }
    ed->grid = g->id;
    ed->row = row_id(g, g->cur_row);
    ed->col = g->cur_col;
    char title[160];
    snprintf(title, sizeof title, "%.*s, row %llu (Enter sets it; Set NULL for NULL)",
             (int)MIN(g->cols[g->cur_col].name.len, 60), g->cols[g->cur_col].name.ptr,
             (unsigned long long)g->cur_row + 1);
    picker_open(app, PICK_INPUT, title, edit_answer);
    if (present) editor_insert(app->win->picker.query, v);
}

static void set_null(App *app, Grid *g) {
    const char *why = not_writable(app, g, NULL);
    if (why || !shown_rows(g)) {
        app_set_status(app, "%s", why ? why : "no cell to change");
        return;
    }
    u64 r0, r1;
    u32 c0, c1;
    sel_bounds(g, &r0, &r1, &c0, &c1);
    r1 = MIN(r1, shown_rows(g) - 1);
    if ((r1 - r0 + 1) * (u64)(c1 - c0 + 1) > GRID_MAX_SET_NULL) {
        app_set_status(app, "too many cells at once: select fewer than %u", GRID_MAX_SET_NULL);
        return;
    }
    for (u64 row = r0; row <= r1; row++) {
        why = not_editable(app, g, row);
        if (why) {
            app_set_status(app, "%s", why);
            return;
        }
    }
    for (u64 row = r0; row <= r1; row++)
        for (u32 c = c0; c <= c1; c++) set_cell(g, row_id(g, row), c, S(""), true);
    changes_status(app, g);
}

static void keep_cursor_in_rows(Grid *g) {
    u64 last = shown_rows(g) ? shown_rows(g) - 1 : 0;
    g->cur_row = MIN(g->cur_row, last);
    g->anchor_row = MIN(g->anchor_row, last);
}

// A row at the end, after those read; its cells take their defaults until they are set.
static void add_row(App *app, Grid *g, bool duplicate) {
    const char *why = not_writable(app, g, NULL);
    if (!why && duplicate && !shown_rows(g)) why = "no row to duplicate";
    if (why) {
        app_set_status(app, "%s", why);
        return;
    }
    u64 from = g->cur_row;
    u64 id = db_changes_add_row(&g->changes);
    // A copy of the current row as it is shown, but for its key, which must be new.
    for (u32 c = 0; duplicate && c < g->col_count; c++) {
        bool key = false;
        for (u32 k = 0; k < g->key_count; k++) key |= g->key_col[k] == (i32)c;
        Str v;
        CellState state = key ? CELL_DEFAULT : shown_cell(g, from, c, &v);
        if (state != CELL_DEFAULT) set_cell(g, id, c, v, state == CELL_NULL);
    }
    g->sel_mode = 0;
    g->cur_row = g->anchor_row = shown_rows(g) - 1;
    g->cur_col = g->anchor_col = 0;
    keep_in_view(g, app);
    changes_status(app, g);
}

// The selected rows: those read are marked, those added taken away.
static void delete_rows(App *app, Grid *g) {
    const char *why = not_writable(app, g, NULL);
    if (!why && !shown_rows(g)) why = "no row to delete";
    u64 r0, r1;
    u32 c0, c1;
    sel_bounds(g, &r0, &r1, &c0, &c1);
    r1 = shown_rows(g) ? MIN(r1, shown_rows(g) - 1) : 0;
    if (!why && r0 < g->rows) why = no_key(g);
    if (why) {
        app_set_status(app, "%s", why);
        return;
    }
    // From the last, so that taking a row added away does not move those still to come.
    for (u64 row = r1 + 1; row-- > r0;) db_changes_delete_row(&g->changes, row_id(g, row));
    keep_cursor_in_rows(g);
    changes_status(app, g);
}

static void revert(App *app, Grid *g) {
    if (!db_changes_any(&g->changes)) {
        app_set_status(app, "no changes to revert");
        return;
    }
    u64 r0, r1;
    u32 c0, c1;
    sel_bounds(g, &r0, &r1, &c0, &c1);
    u32 n = 0;
    // Rows added under the selection go, deleted ones come back, changed cells are as read.
    for (u64 row = MIN(r1, shown_rows(g) - 1) + 1; row-- > r0;) {
        u64 id = row_id(g, row);
        if (id & DB_ROW_ADDED) {
            db_changes_delete_row(&g->changes, id);
            n++;
            continue;
        }
        n += db_changes_undelete(&g->changes, id);
        for (u32 c = c0; c <= c1; c++) n += db_changes_revert(&g->changes, id, c);
    }
    // Nothing changed under the selection: everything goes.
    if (!n) {
        n = (u32)(g->changes.items.len + g->changes.deleted.len + g->changes.added);
        db_changes_clear(&g->changes);
    }
    keep_cursor_in_rows(g);
    app_set_status(app, "%u change%s reverted", n, n == 1 ? "" : "s");
}

static bool original_of(void *user, u64 row, u32 col, Str *value) {
    return cell(user, row, col, value);
}

static void submit_answer(App *app, const PickItem *item, Str text) {
    struct GridEdit *ed = grid_edit_of(app);
    UNUSED(text);
    Grid *g = grid_find(app, ed->grid);
    char *sql = ed->sql;
    ed->sql = NULL;
    DbSource *s = NULL;
    if (item->ref != 0 || !g || !sql || not_writable(app, g, &s)) {
        if (item->ref != 0) app_set_status(app, "not submitted: the changes are kept");
        free(sql);
        return;
    }
    if (s->link.state != LINK_READY && s->link.state != LINK_CONNECTING &&
        !database_link_start(app, s, &s->link)) {
        app_set_status(app, "%s", s->link.error);
        free(sql);
        return;
    }
    PgQuery q = {.sql = str_from_cstr(sql), .simple = true, .atomic = true};
    g->edit_updated = g->edit_deleted = g->edit_inserted = 0;
    g->edit_missed = 0;
    g->edit_error[0] = 0;
    g->edit_request =
        database_link_run(app, &s->link, &q, (DbPending){.kind = WAIT_EDIT, .grid = g->id});
    if (!g->edit_request) {
        app_set_status(app, "not submitted: %s is not connected yet; the changes are kept",
                       s->cfg.name);
        free(sql);
        return;
    }
    char what[160];
    describe_changes(g, what, sizeof what);
    database_output(app, "%s> %s.%s: %s", s->cfg.name, g->schema, g->table, what);
    free(sql);
}

static void submit(App *app, Grid *g) {
    struct GridEdit *ed = grid_edit_of(app);
    DbSource *s = NULL;
    const char *why = not_writable(app, g, &s);
    if (why || !db_changes_any(&g->changes)) {
        app_set_status(app, "%s", why ? why : "no changes to submit");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str *names = arena_alloc_n(scratch.arena, Str, g->col_count);
    for (u32 c = 0; c < g->col_count; c++) names[c] = g->cols[c].name;
    u32 keys[GRID_MAX_KEYS];
    u32 key_count = no_key(g) ? 0 : g->key_count;
    for (u32 k = 0; k < key_count; k++) keys[k] = (u32)g->key_col[k];
    DbTable table = {
        g->dialect, str_from_cstr(g->schema), str_from_cstr(g->table), names, g->col_count, keys,
        key_count};
    Str sql, error;
    if (!db_changes_sql(scratch.arena, &g->changes, &table, original_of, g, &sql, &error)) {
        app_set_status(app, "%.*s", STR_ARG(error));
        scratch_end(scratch);
        return;
    }
    // What will run is shown first, in a tab of its own.
    char title[300];
    snprintf(title, sizeof title, "Changes to %s.%s", g->schema, g->table);
    database_show_text(app, title, sql, true);
    free(ed->sql);
    ed->sql = strndup(sql.ptr, sql.len);
    ed->grid = g->id;
    char what[160], question[400];
    describe_changes(g, what, sizeof what);
    snprintf(question, sizeof question, "Submit %s of %s to %s%s?", what, g->table, s->cfg.name,
             s->cfg.production ? " (PRODUCTION)" : "");
    static const char *const choices[] = {"Submit", "Cancel"};
    app_ask(app, question, choices, 2, submit_answer);
    scratch_end(scratch);
}

// --- import ------------------------------------------------------------------------------

// What a file holds, read as the options say, and which table column each file column fills.
typedef struct ImportPlan {
    DbImportData data;
    i32 map[GRID_MAX_IMPORT_COLUMNS];
    u32 mapped;
    Str *names; // the table's columns
} ImportPlan;

static const char *import_refused(App *app, Grid *g, DbSource **s) {
    const char *why = not_writable(app, g, s);
    if (why) return why;
    if (db_changes_any(&g->changes)) return "submit or revert the changes first";
    if (g->col_count > GRID_MAX_IMPORT_COLUMNS) return "the table has too many columns to import";
    return NULL;
}

static bool import_read(App *app, Grid *g, Arena *arena, const char *path, const DbImportOptions *o,
                        ImportPlan *plan) {
    FileInfo info = os_file_info(path);
    if (!info.exists || info.is_dir) {
        app_set_status(app, "not imported: %s is not a file", path);
        return false;
    }
    if (info.size > DB_IMPORT_MAX_BYTES) {
        app_set_status(app, "not imported: %s is larger than %u MB", path,
                       (unsigned)(DB_IMPORT_MAX_BYTES / MB(1)));
        return false;
    }
    Str text, error;
    if (!os_read_file(arena, path, &text)) {
        app_set_status(app, "not imported: %s cannot be read", path);
        return false;
    }
    if (!db_import_read(arena, text, o, &plan->data, &error)) {
        app_set_status(app, "not imported: %.*s", STR_ARG(error));
        return false;
    }
    plan->names = arena_alloc_n(arena, Str, g->col_count ? g->col_count : 1);
    for (u32 c = 0; c < g->col_count; c++) plan->names[c] = g->cols[c].name;
    bool by_name = o->header || o->format == DB_IMPORT_JSON || o->format == DB_IMPORT_JSON_LINES;
    db_import_map(&plan->data, by_name, plan->names, g->col_count, plan->map);
    plan->mapped = 0;
    for (u32 c = 0; c < g->col_count; c++) plan->mapped += plan->map[c] >= 0;
    if (!plan->mapped && plan->data.rows) {
        app_set_status(app, "not imported: no column of the file is a column of %s", g->table);
        return false;
    }
    return true;
}

// Which file column goes where, what is left out, and the first rows, in a tab.
static void import_preview(App *app, Grid *g, const char *path, const DbImportOptions *o,
                           const ImportPlan *plan) {
    ArenaMark scratch = scratch_begin(NULL);
    const DbImportData *d = &plan->data;
    ByteBuf b = {0};
    Str line = str_fmt(
        scratch.arena, "Import %s into %s.%s\n%s, %s, %s\n%u rows\n\n", path, g->schema, g->table,
        db_import_name(o->format), o->header ? "the first row names the columns" : "no header row",
        o->empty_null ? "empty fields are NULL" : "empty fields are empty text", d->rows);
    array_append(&b, (const u8 *)line.ptr, line.len);
    for (u32 c = 0; c < g->col_count; c++) {
        line = plan->map[c] >= 0
                   ? str_fmt(scratch.arena, "  %.*s  <-  %.*s\n", STR_ARG(plan->names[c]),
                             STR_ARG(d->names[plan->map[c]]))
                   : str_fmt(scratch.arena, "  %.*s  <-  (not in the file: its default)\n",
                             STR_ARG(plan->names[c]));
        array_append(&b, (const u8 *)line.ptr, line.len);
    }
    for (u32 f = 0; f < d->cols; f++) {
        bool used = false;
        for (u32 c = 0; c < g->col_count; c++) used |= plan->map[c] == (i32)f;
        if (used) continue;
        line =
            str_fmt(scratch.arena, "  (skipped)  <-  %.*s: no such column\n", STR_ARG(d->names[f]));
        array_append(&b, (const u8 *)line.ptr, line.len);
    }
    if (d->rows) array_append(&b, (const u8 *)"\nFirst rows:\n", 13);
    for (u32 r = 0; r < MIN(d->rows, 5u); r++) {
        for (u32 f = 0; f < d->cols; f++) {
            usize k = (usize)r * d->cols + f;
            Str v = d->nulls[k] ? S("NULL") : d->cells[k];
            line = str_fmt(scratch.arena, "%s%.*s", f ? " | " : "  ", (int)MIN(v.len, 40), v.ptr);
            array_append(&b, (const u8 *)line.ptr, line.len);
        }
        array_push(&b, '\n');
    }
    char title[300];
    snprintf(title, sizeof title, "Import into %s.%s", g->schema, g->table);
    database_show_text(app, title, (Str){(const char *)b.items, b.len}, false);
    array_free(&b);
    scratch_end(scratch);
}

static void import_answer(App *app, const PickItem *item, Str text);

// Reads the file, shows what it will do, and asks.
static void import_ask(App *app, Grid *g) {
    struct GridEdit *ed = grid_edit_of(app);
    DbSource *s = NULL;
    const char *why = import_refused(app, g, &s);
    if (why) {
        app_set_status(app, "not imported: %s", why);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    ImportPlan plan;
    if (!import_read(app, g, scratch.arena, ed->import_path, &ed->import_options, &plan)) {
        scratch_end(scratch);
        return;
    }
    import_preview(app, g, ed->import_path, &ed->import_options, &plan);
    ed->grid = g->id;
    char question[600], header[80], empty[80];
    snprintf(question, sizeof question, "Import %u rows into %s on %s%s?", plan.data.rows, g->table,
             s->cfg.name, s->cfg.production ? " (PRODUCTION)" : "");
    snprintf(header, sizeof header, "%s",
             ed->import_options.header ? "Read the First Row as Data"
                                       : "Read the First Row as Column Names");
    snprintf(empty, sizeof empty, "%s",
             ed->import_options.empty_null ? "Read Empty Fields as Text"
                                           : "Read Empty Fields as NULL");
    const char *choices[] = {"Import", header, empty, "Cancel"};
    // JSON names its columns in every object: the first row is never a header.
    bool json = ed->import_options.format >= DB_IMPORT_JSON;
    if (json) choices[1] = "Cancel";
    app_ask(app, question, choices, json ? 2 : 4, import_answer);
    scratch_end(scratch);
}

static void import_run(App *app, Grid *g) {
    struct GridEdit *ed = grid_edit_of(app);
    DbSource *s = NULL;
    const char *why = import_refused(app, g, &s);
    if (why) {
        app_set_status(app, "not imported: %s", why);
        return;
    }
    if (s->link.state != LINK_READY && s->link.state != LINK_CONNECTING &&
        !database_link_start(app, s, &s->link)) {
        app_set_status(app, "%s", s->link.error);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    ImportPlan plan;
    if (!import_read(app, g, scratch.arena, ed->import_path, &ed->import_options, &plan)) {
        scratch_end(scratch);
        return;
    }
    if (!plan.data.rows) {
        app_set_status(app, "nothing to import: the file has no rows");
        scratch_end(scratch);
        return;
    }
    DbTable table = {g->dialect,
                     str_from_cstr(g->schema),
                     str_from_cstr(g->table),
                     plan.names,
                     g->col_count,
                     NULL,
                     0};
    import_forget(g);
    u32 *starts = NULL, count = 0;
    Str sql = db_import_batches(scratch.arena, &table, &plan.data, plan.map, GRID_IMPORT_BATCH_ROWS,
                                GRID_IMPORT_BATCH_BYTES, &starts, &count);
    PgQuery q = {.sql = sql, .simple = true, .atomic = true};
    g->edit_updated = g->edit_deleted = g->edit_inserted = 0;
    g->edit_missed = 0;
    g->edit_error[0] = 0;
    g->edit_request =
        database_link_run(app, &s->link, &q, (DbPending){.kind = WAIT_EDIT, .grid = g->id});
    if (!g->edit_request) {
        app_set_status(app, "not imported: %s is not connected yet", s->cfg.name);
        free(starts);
        scratch_end(scratch);
        return;
    }
    g->import_starts = starts;
    g->import_batches = count;
    g->import_first_line = malloc(count * sizeof(u32));
    g->import_last_line = malloc(count * sizeof(u32));
    ASSERT(g->import_first_line && g->import_last_line);
    for (u32 b = 0; b < count; b++) {
        g->import_first_line[b] = plan.data.lines[starts[b]];
        g->import_last_line[b] = plan.data.lines[starts[b + 1] - 1];
    }
    g->import_began_ns = os_now_ns();
    const char *slash = strrchr(ed->import_path, '/');
    snprintf(g->import_file, sizeof g->import_file, "%s", slash ? slash + 1 : ed->import_path);
    database_output(app, "%s> %s.%s: importing %u rows from %s in %u batch%s", s->cfg.name,
                    g->schema, g->table, plan.data.rows, g->import_file, count,
                    count == 1 ? "" : "es");
    app_set_status(app, "importing %u rows into %s", plan.data.rows, g->table);
    scratch_end(scratch);
}

static void import_answer(App *app, const PickItem *item, Str text) {
    struct GridEdit *ed = grid_edit_of(app);
    UNUSED(text);
    Grid *g = grid_find(app, ed->grid);
    if (!g) return;
    bool json = ed->import_options.format >= DB_IMPORT_JSON;
    if (item->ref == 0) {
        import_run(app, g);
    } else if (item->ref == 1 && !json) {
        ed->import_options.header = !ed->import_options.header;
        import_ask(app, g);
    } else if (item->ref == 2 && !json) {
        ed->import_options.empty_null = !ed->import_options.empty_null;
        import_ask(app, g);
    } else {
        app_set_status(app, "not imported");
    }
}

// The file at path, its format told by its name and its header guessed from the table.
static void import_file(App *app, Grid *g, const char *path) {
    struct GridEdit *ed = grid_edit_of(app);
    snprintf(ed->import_path, sizeof ed->import_path, "%s", path);
    DbImportOptions o = {.format = db_import_format_of(str_from_cstr(path)), .empty_null = true};
    if (o.format < DB_IMPORT_JSON && g->cols) {
        ArenaMark scratch = scratch_begin(NULL);
        Str text;
        Str *names = arena_alloc_n(scratch.arena, Str, g->col_count ? g->col_count : 1);
        for (u32 c = 0; c < g->col_count; c++) names[c] = g->cols[c].name;
        if (os_file_info(path).size <= DB_IMPORT_MAX_BYTES &&
            os_read_file(scratch.arena, path, &text))
            o.header = db_import_guess_header(scratch.arena, text, o.format, names, g->col_count);
        scratch_end(scratch);
    }
    ed->import_options = o;
    import_ask(app, g);
}

static void import_path_answer(App *app, const PickItem *item, Str text) {
    struct GridEdit *ed = grid_edit_of(app);
    UNUSED(item);
    text = str_trim(text);
    Grid *g = text.len ? grid_find(app, ed->grid) : NULL;
    if (!g) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = app_absolute_path(app, str_cstr(scratch.arena, text));
    scratch_end(scratch);
    import_file(app, g, path);
    free(path);
}

static void import_start(App *app, Grid *g) {
    const char *why = import_refused(app, g, NULL);
    if (why) {
        app_set_status(app, "not imported: %s", why);
        return;
    }
    grid_edit_of(app)->grid = g->id;
    picker_open(app, PICK_INPUT,
                "Import from (a CSV, TSV, JSON or JSON lines file, relative to "
                "the project)",
                import_path_answer);
}

bool grid_import_from(App *app, const char *path) {
    Grid *g = active_grid(app);
    if (!g || !*path) {
        app_set_status(app, "grid-import:PATH needs a table grid and a path");
        return false;
    }
    char *full = app_absolute_path(app, path);
    import_file(app, g, full);
    free(full);
    return true;
}

void grid_import_after_load(Grid *g) {
    g->import_after_load = true;
}

// The submission's progress, a batch at a time, in the Output tab.
static void import_progress(App *app, Grid *g) {
    g->import_done++;
    u32 step = MAX(1u, g->import_batches / 10);
    if (g->import_batches < 2 || g->import_done == g->import_batches || g->import_done % step)
        return;
    database_output(app, "%s> %s.%s: %u of %u batches", g->source, g->schema, g->table,
                    g->import_done, g->import_batches);
}

static void import_failed(Grid *g) {
    u32 b = MIN(g->import_done, g->import_batches - 1);
    char why[256];
    snprintf(why, sizeof why, "%s", g->edit_error);
    snprintf(g->edit_error, sizeof g->edit_error,
             "batch %u of %u (rows %u to %u, lines %u to %u of %s) failed: %s", b + 1,
             g->import_batches, g->import_starts[b] + 1, g->import_starts[b + 1],
             g->import_first_line[b], g->import_last_line[b], g->import_file, why);
}

static void import_finished(App *app, Grid *g) {
    if (g->edit_error[0]) {
        database_output(app, "%s> %s.%s: ERROR: %s; nothing was imported", g->source, g->schema,
                        g->table, g->edit_error);
        app_set_status(app, "not imported: %s", g->edit_error);
    } else {
        f64 seconds = (f64)(os_now_ns() - g->import_began_ns) / 1e9;
        database_output(app, "%s> %s.%s: %llu rows imported from %s in %.1f s", g->source,
                        g->schema, g->table, (unsigned long long)g->edit_inserted, g->import_file,
                        seconds);
        app_set_status(app, "%llu rows imported", (unsigned long long)g->edit_inserted);
        grid_reload(app, g);
    }
    import_forget(g);
}

// "2 rows updated", "1 row deleted, 2 rows updated, 1 row inserted".
static void describe_done(const Grid *g, char *out, usize cap) {
    const u64 counts[3] = {g->edit_deleted, g->edit_updated, g->edit_inserted};
    static const char *const words[3] = {"deleted", "updated", "inserted"};
    usize len = 0;
    out[0] = 0;
    for (int i = 0; i < 3; i++) {
        // Updates are said even when there are none, as they always were.
        if (!counts[i] && !(i == 1 && !g->edit_deleted && !g->edit_inserted)) continue;
        len += (usize)snprintf(out + len, len < cap ? cap - len : 0, "%s%llu row%s %s",
                               len ? ", " : "", (unsigned long long)counts[i],
                               counts[i] == 1 ? "" : "s", words[i]);
        if (len >= cap) return;
    }
}

// The events of a submission.
void grid_edit_event(App *app, Grid *g, const PgEvent *e) {
    switch (e->kind) {
    case PG_EV_COMPLETE: {
        // "DELETE n", "UPDATE n", "INSERT 0 n"
        char tag[64];
        snprintf(tag, sizeof tag, "%.*s", (int)MIN(e->text.len, 63), e->text.ptr);
        const char *sp = strrchr(tag, ' ');
        u64 n = sp ? strtoull(sp + 1, NULL, 10) : 0;
        if (!strncmp(tag, "INSERT", 6)) {
            g->edit_inserted += n;
            if (g->import_batches) import_progress(app, g);
        } else if (!strncmp(tag, "DELETE", 6)) {
            g->edit_deleted += n;
            g->edit_missed += n == 0;
        } else if (!strncmp(tag, "UPDATE", 6)) {
            g->edit_updated += n;
            g->edit_missed += n == 0;
        }
        break;
    }
    case PG_EV_ERROR: {
        Str msg = e->has_notice && e->notice.message.len ? e->notice.message : e->text;
        snprintf(g->edit_error, sizeof g->edit_error, "%.*s", (int)MIN(msg.len, 255), msg.ptr);
        if (g->import_batches) import_failed(g);
        break;
    }
    case PG_EV_DONE: {
        g->edit_request = 0;
        if (g->import_batches) {
            import_finished(app, g);
            break;
        }
        if (g->edit_error[0]) {
            // Nothing was changed: the statements ran as one transaction.
            database_output(app, "%s> ERROR: %s; nothing was changed", g->source, g->edit_error);
            app_set_status(app, "not submitted: %s", g->edit_error);
            break;
        }
        char done[160], missed[100] = "";
        describe_done(g, done, sizeof done);
        if (g->edit_missed == 1)
            snprintf(missed, sizeof missed,
                     "; a row was not found: it was changed or removed meanwhile");
        else if (g->edit_missed)
            snprintf(missed, sizeof missed,
                     "; %u rows were not found: they were changed or removed meanwhile",
                     g->edit_missed);
        database_output(app, "%s> %s%s", g->source, done, missed);
        app_set_status(app, "%s", done);
        db_changes_clear(&g->changes);
        keep_cursor_in_rows(g);
        grid_reload(app, g);
        break;
    }
    default:
        break;
    }
    app->dirty = true;
}

bool grid_enabled(App *app, const char *action) {
    Grid *g = active_grid(app);
    if (!g) return false;
    if (g->plan) return plan_view_enabled(g->plan, action);
    if (!strncmp(action, "db-plan-", 8)) return false;
    if (!strcmp(action, "grid-count-rows") || !strcmp(action, "grid-filter") ||
        !strcmp(action, "grid-order-by"))
        return g->kind == GRID_TABLE;
    if (!strcmp(action, "grid-refresh"))
        return g->kind == GRID_TABLE || g->owner != GRID_OWNER_DATABASE;
    if (!strcmp(action, "grid-fetch-all")) return g->has_more || g->suspended;
    if (!strcmp(action, "grid-export")) return g->cols != NULL;
    if (!strcmp(action, "grid-edit-cell") || !strcmp(action, "grid-set-null"))
        return shown_rows(g) > 0 && !not_editable(app, g, g->cur_row);
    if (!strcmp(action, "grid-add-row")) return !not_writable(app, g, NULL);
    if (!strcmp(action, "grid-import")) return !import_refused(app, g, NULL);
    if (!strcmp(action, "grid-duplicate-row") || !strcmp(action, "grid-delete-rows"))
        return shown_rows(g) > 0 && !not_writable(app, g, NULL);
    if (!strcmp(action, "grid-submit-changes") || !strcmp(action, "grid-revert-changes"))
        return db_changes_any(&g->changes);
    return shown_rows(g) > 0;
}

void act_grid(App *app, int what, int b) {
    Grid *g = active_grid(app);
    if (!g) return;
    app->dirty = true;
    if (g->plan) {
        // A plan has rows but no cells: it moves, is copied and opened, and nothing else.
        if (what == GRID_MOVE) plan_view_move(g->plan, b & 0xff);
        if (what == GRID_COPY && b == 0) plan_view_copy(g->plan);
        if (what == GRID_VIEW_VALUE) plan_view_open_text(app, g->plan);
        if (what == GRID_PLAN_COMPARE) plan_view_toggle_compare(app, g->plan);
        if (what == GRID_PLAN_KEEP) plan_view_toggle_keep(app, g->plan);
        return;
    }
    switch (what) {
    case GRID_MOVE: {
        u64 rows = shown_rows(g);
        if (!rows || !g->col_count) break;
        int motion = b & 0xff;
        bool extend = (b >> 8) & 1;
        u64 page = (u64)MAX(g->cells.h / MAX(g->row_h, 1), 1);
        if (!extend && g->sel_mode) g->sel_mode = 0;
        switch (motion) {
        case 0:
            if (g->cur_row > 0) g->cur_row--;
            break;
        case 1:
            if (g->cur_row + 1 < rows) g->cur_row++;
            break;
        case 2:
            if (g->cur_col > 0) g->cur_col--;
            break;
        case 3:
            if (g->cur_col + 1 < g->col_count) g->cur_col++;
            break;
        case 4:
            g->cur_row = g->cur_row > page ? g->cur_row - page : 0;
            break;
        case 5:
            g->cur_row = MIN(g->cur_row + page, rows - 1);
            break;
        case 6:
            g->cur_row = 0;
            break;
        case 7:
            g->cur_row = rows - 1;
            break;
        case 8:
            g->cur_col = 0;
            break;
        case 9:
            g->cur_col = g->col_count - 1;
            break;
        }
        if (!extend) {
            g->anchor_row = g->cur_row;
            g->anchor_col = g->cur_col;
        }
        keep_in_view(g, app);
        break;
    }
    case GRID_COPY:
        copy_selection(app, g, b);
        break;
    case GRID_SELECT_ALL:
        g->sel_mode = 0;
        g->anchor_row = 0;
        g->anchor_col = 0;
        g->cur_row = shown_rows(g) ? shown_rows(g) - 1 : 0;
        g->cur_col = g->col_count ? g->col_count - 1 : 0;
        break;
    case GRID_VIEW_VALUE:
        // A row of the Coverage tab opens its file.
        if (g->owner == GRID_OWNER_COVERAGE)
            coverage_grid_open(app, g);
        else
            view_value(app, g);
        break;
    case GRID_REFRESH:
        if (g->kind == GRID_TABLE) grid_reload(app, g);
        if (g->owner == GRID_OWNER_PACKAGES) python_packages_reload(app);
        if (g->owner == GRID_OWNER_DATA) data_view_reload(app, g);
        if (g->owner == GRID_OWNER_SHEET) sheet_view_reload(app, g);
        if (g->owner == GRID_OWNER_COVERAGE) coverage_grid_reload(app);
        break;
    case GRID_COUNT_ROWS:
        count_rows(app, g);
        break;
    case GRID_FETCH_ALL:
        fetch_all(app, g);
        break;
    case GRID_EXPORT:
        export_ask(app, g);
        break;
    case GRID_FILTER:
        if (g->kind == GRID_TABLE) {
            g->field_focus = b ? 1 : 0;
            editor_select_all(g->field[g->field_focus]);
            app->win->focus = FOCUS_EDITOR;
        }
        break;
    case GRID_APPLY:
        if (g->kind == GRID_TABLE) apply_filter(app, g);
        break;
    case GRID_LEAVE:
        g->field_focus = -1;
        break;
    case GRID_NEXT_FIELD:
        if (g->kind == GRID_TABLE) g->field_focus = g->field_focus == 0 ? 1 : 0;
        break;
    case GRID_EDIT_CELL:
        edit_cell(app, g);
        break;
    case GRID_SET_NULL:
        set_null(app, g);
        break;
    case GRID_REVERT:
        revert(app, g);
        break;
    case GRID_SUBMIT:
        submit(app, g);
        break;
    case GRID_ADD_ROW:
        add_row(app, g, b != 0);
        break;
    case GRID_DELETE_ROWS:
        delete_rows(app, g);
        break;
    case GRID_IMPORT:
        import_start(app, g);
        break;
    default:
        break;
    }
}

// --- state for scripts -------------------------------------------------------------------

Str grid_state_text(App *app, Tab *t, Arena *arena) {
    UNUSED(app);
    Grid *g = t->grid;
    if (!g) return S("");
    if (g->plan) return plan_view_state_text(g->plan, arena);
    ByteBuf b = {0};
    char head[1200];
    snprintf(head, sizeof head, "grid %s%s%s rows=%llu%s%s%s%s%s\n", g->schema,
             g->schema[0] ? "." : "", g->kind == GRID_TABLE ? g->table : "result",
             (unsigned long long)g->rows, g->complete ? " complete" : "",
             g->suspended ? " suspended" : "", g->counted ? " counted" : "",
             g->tag[0] ? " tag=" : "", g->tag);
    put_c(&b, head);
    // The first row shown, as last drawn.
    snprintf(head, sizeof head, "view row=%llu\n",
             (unsigned long long)(g->row_h > 0 ? g->scroll_y / g->row_h : 0));
    put_c(&b, head);
    if (g->counted) {
        snprintf(head, sizeof head, "count=%llu\n", (unsigned long long)g->count);
        put_c(&b, head);
    }
    if (g->error[0] || g->field_error[0]) {
        snprintf(head, sizeof head, "error: %s\n", g->field_error[0] ? g->field_error : g->error);
        put_c(&b, head);
    }
    if (g->changes.items.len) {
        snprintf(head, sizeof head, "changes=%u rows=%u\n", (u32)g->changes.items.len,
                 db_changes_rows(&g->changes));
        put_c(&b, head);
    }
    if (g->changes.added || g->changes.deleted.len) {
        snprintf(head, sizeof head, "added=%u deleted=%u\n", g->changes.added,
                 (u32)g->changes.deleted.len);
        put_c(&b, head);
    }
    for (u32 c = 0; c < g->col_count; c++) {
        if (c) array_push(&b, '\t');
        put(&b, g->cols[c].name);
    }
    if (g->col_count) array_push(&b, '\n');
    // Rows added are said with "+ ", rows to be deleted with "- ".
    for (u64 row = 0; row < MIN(shown_rows(g), 20u); row++) {
        if (row >= g->rows) put_c(&b, "+ ");
        if (row < g->rows && db_changes_is_deleted(&g->changes, row)) put_c(&b, "- ");
        for (u32 c = 0; c < g->col_count; c++) {
            Str v;
            if (c) array_push(&b, '\t');
            CellState state = shown_cell(g, row, c, &v);
            if (state == CELL_VALUE)
                put(&b, v);
            else
                put_c(&b, state == CELL_NULL ? "NULL" : "DEFAULT");
        }
        array_push(&b, '\n');
    }
    if (g->rows > 20) {
        Str v;
        snprintf(head, sizeof head, "... last row:");
        put_c(&b, head);
        for (u32 c = 0; c < g->col_count; c++) {
            array_push(&b, c ? '\t' : ' ');
            if (cell(g, g->rows - 1, c, &v))
                put(&b, v);
            else
                put_c(&b, "NULL");
        }
        array_push(&b, '\n');
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}
