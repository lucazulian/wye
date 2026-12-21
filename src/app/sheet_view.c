// A spreadsheet or a CSV file as a table: a grid (TAB_GRID) of owner GRID_OWNER_SHEET in the
// file's own tab. An Excel workbook (.xlsx, .xls) or an OpenDocument spreadsheet (.ods) always
// opens so, one sheet at a time, its sheets in a bar below the grid; the file is read on the
// thread pool (office/sheet.h) and again when it changes on disk. A CSV file opens as text, and
// Preview (markdown-preview) turns its tab into the table and back; the table is read from the
// tab's text, and again when that text changes.
//
// Read-only: the grid selects, copies and exports; nothing is written to the file. Rows are
// numbered and columns named as a spreadsheet does, from A1, whatever cells are empty.
#include "app/app.h"
#include "app/database.h"
#include "office/office.h"
#include "office/sheet.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Of a sheet's cells, at most this many are kept, and shown as rows times columns.
#define SHEET_MAX_CELLS (4u << 20)
#define SHEET_MAX_COLUMNS 1024u
// How often an open workbook's file is looked at for a change.
#define SHEET_CHECK_NS 1000000000ull

typedef struct SheetView {
    u64 grid;
    bool csv;
    u32 serial; // of the last read asked for; older answers are dropped
    bool reading;
    u64 version;  // CSV: of the text read or being read
    i64 mtime_ns; // a workbook: of the file read or being read
    u64 size;
    u64 checked_ns;
    Arena *arena; // the book
    OfficeBook book;
    u32 active; // the sheet shown
    RectF bar;
    RectF *tabs; // book.count of them, as last drawn
} SheetView;

struct SheetViews {
    Array(SheetView) list;
};

typedef struct SheetJob {
    App *app;
    u64 grid;
    u32 serial;
    bool csv;
    char *path;
    Arena *arena; // the text read, then the book
    Str text;
    bool ok;
    OfficeBook book;
    Str error;
} SheetJob;

static bool has_extension(const char *path, const char *ext) {
    usize n = strlen(path), e = strlen(ext);
    if (n < e) return false;
    for (usize i = 0; i < e; i++) {
        char c = path[n - e + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != ext[i]) return false;
    }
    return true;
}

bool sheet_is_workbook(const char *path) {
    static const char *const kinds[] = {".xlsx", ".xlsm", ".xltx", ".xls", ".ods", ".ots"};
    for (usize i = 0; path && i < ARRAY_LEN(kinds); i++)
        if (has_extension(path, kinds[i])) return true;
    return false;
}

bool sheet_is_csv(const OpenDoc *od) {
    return od->doc && od->path && !od->multi && has_extension(od->path, ".csv");
}

static SheetView *view_of(App *app, const Grid *g) {
    if (!app->sheet_views || !g) return NULL;
    for (usize i = 0; i < app->sheet_views->list.len; i++)
        if (app->sheet_views->list.items[i].grid == grid_id(g))
            return &app->sheet_views->list.items[i];
    return NULL;
}

static bool has_grid(App *app, Tab *t, void *grid) {
    UNUSED(app);
    return t->grid == grid;
}

// The tab a grid is in; a CSV file's tab keeps its grid while it shows the text.
static Tab *tab_of(App *app, Grid *g) {
    return app_find_tab(app, true, has_grid, g);
}

static SheetView *view_of_tab(App *app, const Tab *t) {
    return t && t->kind == TAB_GRID && t->grid && grid_owner(t->grid) == GRID_OWNER_SHEET
               ? view_of(app, t->grid)
               : NULL;
}

bool sheet_view_tab(App *app, const Tab *t) {
    return view_of_tab(app, t) != NULL;
}

// --- the table ------------------------------------------------------------------------------

// Rows of a sheet shown: up to its last row, the setting, and what the cells can hold.
static u32 shown_rows(App *app, const OfficeSheet *s, u32 cols) {
    u32 last = 0;
    for (usize i = 0; i < s->count; i++) last = MAX(last, s->cells[i].row + 1);
    u32 max = MIN(app->settings.spreadsheet_max_rows, SHEET_MAX_CELLS / MAX(cols, 1u));
    return MIN(last, max);
}

static u32 shown_cols(const OfficeSheet *s) {
    u32 last = 0;
    for (usize i = 0; i < s->count; i++) last = MAX(last, s->cells[i].col + 1);
    return MIN(last, SHEET_MAX_COLUMNS);
}

// The active sheet into the grid: columns named A, B, C..., a row for each row of the sheet.
static void show(App *app, SheetView *v) {
    Grid *g = grid_find(app, v->grid);
    if (!g || !v->book.count) return;
    v->active = MIN(v->active, v->book.count - 1);
    const OfficeSheet *s = &v->book.sheets[v->active];
    ArenaMark scratch = scratch_begin(NULL);
    u32 cols = shown_cols(s), rows = shown_rows(app, s, cols);
    if (s->absent.len || !rows) {
        grid_data_begin(g, NULL, NULL, 0);
        grid_data_end(g, s->absent.len ? str_cstr(scratch.arena, s->absent) : "empty", false);
        scratch_end(scratch);
        return;
    }
    Str *names = arena_alloc_n(scratch.arena, Str, cols);
    for (u32 c = 0; c < cols; c++) names[c] = office_column_name(scratch.arena, c);
    Str *cells = arena_alloc_n(scratch.arena, Str, (usize)rows * cols);
    for (usize i = 0; i < (usize)rows * cols; i++) cells[i] = S("");
    u32 last_col = 0;
    for (usize i = 0; i < s->count; i++) {
        const OfficeCell *c = &s->cells[i];
        last_col = MAX(last_col, c->col);
        if (c->row < rows && c->col < cols) cells[(usize)c->row * cols + c->col] = c->text;
    }
    grid_data_begin(g, names, NULL, cols);
    grid_data_rows(app, g, cells, NULL, rows);
    // What is not shown, in the toolbar.
    char tag[64] = "";
    bool rows_cut = s->max_row + 1 > rows, cols_cut = last_col + 1 > cols;
    if (rows_cut && cols_cut)
        snprintf(tag, sizeof tag, "rows after %u and columns after %.*s left out", rows,
                 STR_ARG(names[cols - 1]));
    else if (rows_cut)
        snprintf(tag, sizeof tag, "rows after %u of %u left out", rows, s->max_row + 1);
    else if (cols_cut)
        snprintf(tag, sizeof tag, "columns after %.*s left out", STR_ARG(names[cols - 1]));
    grid_data_end(g, tag, false);
    scratch_end(scratch);
    app->dirty = true;
}

// --- reading --------------------------------------------------------------------------------

static void read_done(void *arg) {
    SheetJob *job = arg;
    App *app = job->app;
    SheetView *v = view_of(app, grid_find(app, job->grid));
    if (v && v->serial == job->serial) {
        v->reading = false;
        Grid *g = grid_find(app, v->grid);
        if (!job->ok) {
            grid_data_error(g, str_cstr(job->arena, job->error));
        } else {
            if (v->arena) arena_free(v->arena);
            v->arena = job->arena;
            v->book = job->book;
            job->arena = NULL;
            free(v->tabs);
            v->tabs = calloc(MAX(v->book.count, 1), sizeof *v->tabs);
            ASSERT(v->tabs);
            show(app, v);
        }
        app->dirty = true;
    }
    if (job->arena) arena_free(job->arena);
    free(job->path);
    free(job);
}

static void read_work(void *arg) {
    SheetJob *job = arg;
    if (job->csv) {
        job->ok = office_csv(job->arena, job->text, SHEET_MAX_CELLS, &job->book, &job->error);
    } else {
        Str bytes;
        FileInfo info = os_file_info(job->path);
        if (info.size > OFFICE_FILE_MAX) {
            job->error =
                str_fmt(job->arena, "the file is larger than %u MB", (u32)(OFFICE_FILE_MAX >> 20));
        } else if (!os_read_file(job->arena, job->path, &bytes)) {
            job->error = S("the file cannot be read");
        } else {
            job->ok = office_book(job->arena, bytes, SHEET_MAX_CELLS, &job->book, &job->error);
        }
    }
    pool_post_main(job->app->pool, read_done, job);
}

// Reads the table again: the file of a workbook, the text of a CSV file's tab.
static void read(App *app, SheetView *v, const Tab *t) {
    Grid *g = grid_find(app, v->grid);
    if (!g) return;
    SheetJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    *job = (SheetJob){.app = app, .grid = v->grid, .serial = ++v->serial, .csv = v->csv};
    job->arena = arena_new(0);
    if (v->csv) {
        Buffer *buf = t->od->doc->buf;
        v->version = (u64)buf_text_edit_count(buf);
        job->text = rope_to_str(buf_text(buf), job->arena);
    } else {
        FileInfo info = os_file_info(t->od->path);
        v->mtime_ns = info.mtime_ns;
        v->size = info.size;
        job->path = strdup(t->od->path);
        ASSERT(job->path);
    }
    v->reading = true;
    if (!v->book.count) grid_data_begin(g, NULL, NULL, 0); // "Loading…" until it is read
    pool_submit_named(app->pool, "Spreadsheets", read_work, job);
}

// --- the tab --------------------------------------------------------------------------------

void sheet_view_attach(App *app, Tab *t) {
    t->kind = TAB_GRID;
    if (view_of_tab(app, t)) return;
    if (!app->sheet_views) {
        app->sheet_views = calloc(1, sizeof *app->sheet_views);
        ASSERT(app->sheet_views);
    }
    t->grid = grid_new(app, GRID_RESULT, "");
    grid_set_owner(t->grid, GRID_OWNER_SHEET);
    array_push(&app->sheet_views->list, (SheetView){.grid = grid_id(t->grid)});
    SheetView *v = &app->sheet_views->list.items[app->sheet_views->list.len - 1];
    v->csv = sheet_is_csv(t->od);
    read(app, v, t);
}

void sheet_view_toggle(App *app, Tab *t) {
    if (t->kind == TAB_GRID) {
        t->kind = TAB_TEXT;
        t->view.seen_revision = editor_revision(t->ed); // the cursor stays where it was
    } else {
        sheet_view_attach(app, t);
        SheetView *v = view_of_tab(app, t);
        if (v && !v->reading && v->version != (u64)buf_text_edit_count(t->od->doc->buf))
            read(app, v, t);
    }
    app->dirty = true;
}

void sheet_view_reload(App *app, Grid *g) {
    SheetView *v = view_of(app, g);
    Tab *t = v ? tab_of(app, g) : NULL;
    if (t) read(app, v, t);
}

void sheet_view_closed(App *app, Grid *g) {
    SheetView *v = view_of(app, g);
    if (!v) return;
    if (v->arena) arena_free(v->arena);
    free(v->tabs);
    array_remove(&app->sheet_views->list, (usize)(v - app->sheet_views->list.items));
}

void sheet_view_shutdown(App *app) {
    if (!app->sheet_views) return;
    for (usize i = 0; i < app->sheet_views->list.len; i++) {
        SheetView *v = &app->sheet_views->list.items[i];
        if (v->arena) arena_free(v->arena);
        free(v->tabs);
    }
    array_free(&app->sheet_views->list);
    free(app->sheet_views);
    app->sheet_views = NULL;
}

// A workbook changed on disk, or a CSV file's text: read again.
void sheet_view_tick(App *app) {
    if (!app->sheet_views) return;
    for (usize i = 0; i < app->sheet_views->list.len; i++) {
        SheetView *v = &app->sheet_views->list.items[i];
        if (v->reading || (!v->csv && app->now_ns - v->checked_ns < SHEET_CHECK_NS)) continue;
        Grid *g = grid_find(app, v->grid);
        Tab *t = g ? tab_of(app, g) : NULL;
        if (!t) continue;
        if (v->csv) {
            if (t->kind == TAB_GRID && v->version != (u64)buf_text_edit_count(t->od->doc->buf))
                read(app, v, t);
            continue;
        }
        v->checked_ns = app->now_ns;
        FileInfo info = os_file_info(t->od->path);
        if (info.exists && (info.mtime_ns != v->mtime_ns || info.size != v->size)) read(app, v, t);
    }
}

void sheet_view_select(App *app, Grid *g, u32 sheet) {
    SheetView *v = view_of(app, g);
    if (!v || sheet >= v->book.count || sheet == v->active) return;
    v->active = sheet;
    show(app, v);
}

bool sheet_view_enabled(App *app, const char *action) {
    SheetView *v = view_of_tab(app, app_active_tab(app));
    if (!v) return false;
    if (!strcmp(action, "sheet-next")) return v->active + 1 < v->book.count;
    if (!strcmp(action, "sheet-previous")) return v->active > 0;
    return false;
}

void act_sheet(App *app, int step, int b) {
    UNUSED(b);
    Tab *t = app_active_tab(app);
    SheetView *v = view_of_tab(app, t);
    if (!v || !v->book.count) return;
    i64 to = (i64)v->active + step;
    if (to >= 0 && to < (i64)v->book.count) sheet_view_select(app, t->grid, (u32)to);
}

// --- drawing and the mouse ------------------------------------------------------------------

static Str tab_label(Arena *arena, const OfficeSheet *s, u32 i) {
    Str name = s->name.len ? s->name : str_fmt(arena, "Sheet %u", i + 1);
    return s->hidden ? str_fmt(arena, "%.*s (hidden)", STR_ARG(name)) : name;
}

void sheet_view_draw(App *app, Tab *t, RectF area, bool focused) {
    SheetView *v = view_of_tab(app, t);
    if (!v || v->csv) {
        grid_draw(app, t, area, focused);
        return;
    }
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 bar_h = m.line_height + px(app, 6) + 2 * px(app, UI_INSET);
    RectF table = {area.x, area.y, area.w, MAX(area.h - bar_h, 0)};
    grid_draw(app, t, table, focused);
    v->bar = (RectF){area.x, table.y + table.h, area.w, area.h - table.h};
    gfx_rect(r, v->bar, g_theme.panel);
    gfx_rect(r, (RectF){v->bar.x, v->bar.y, v->bar.w, ui_hair(app)}, g_theme.gutter_line);
    ArenaMark scratch = scratch_begin(NULL);
    f32 x = v->bar.x + px(app, UI_INSET);
    gfx_clip(r, &v->bar);
    for (u32 i = 0; i < v->book.count; i++) {
        Str label = tab_label(scratch.arena, &v->book.sheets[i], i);
        u32 state = i == v->active ? UI_ON : 0;
        RectF box = {x, v->bar.y + px(app, UI_INSET), ui_button_width(app, label, state),
                     v->bar.h - 2 * px(app, UI_INSET)};
        v->tabs[i] = box;
        ui_button(app, box, label, UI_BUTTON_FLAT, state);
        x += box.w + px(app, UI_GAP);
    }
    gfx_clip(r, NULL);
    scratch_end(scratch);
}

bool sheet_view_mouse_down(App *app, Tab *t, const Event *ev) {
    SheetView *v = view_of_tab(app, t);
    if (!v || v->csv || !rect_contains(v->bar, ev->x, ev->y)) return false;
    for (u32 i = 0; i < v->book.count; i++)
        if (rect_contains(v->tabs[i], ev->x, ev->y)) sheet_view_select(app, t->grid, i);
    return true;
}

bool sheet_view_target(App *app, Str name, RectF *out) {
    SheetView *v = view_of_tab(app, app_active_tab(app));
    for (u32 i = 0; v && i < v->book.count; i++)
        if (str_eq(v->book.sheets[i].name, name)) {
            *out = v->tabs[i];
            return out->w > 0;
        }
    return false;
}

Str sheet_view_text(App *app, Arena *arena) {
    Tab *t = app_active_tab(app);
    SheetView *v = view_of_tab(app, t);
    if (!v) return S("closed\n");
    Str out = v->reading ? S("reading\n") : S("");
    for (u32 i = 0; !v->csv && i < v->book.count; i++) {
        const OfficeSheet *s = &v->book.sheets[i];
        out = str_fmt(arena, "%.*ssheet %.*s%s%s%.*s%s\n", STR_ARG(out),
                      STR_ARG(tab_label(arena, s, i)), i == v->active ? " active" : "",
                      s->absent.len ? " (" : "", STR_ARG(s->absent), s->absent.len ? ")" : "");
    }
    return str_concat(arena, out, grid_state_text(app, t, arena));
}
