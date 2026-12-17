// A Python value shown as a table: a DataFrame, an array or a list of records of a notebook's
// kernel or of the program stopped in the debugger, read a page at a time
// (workspace/python_data.h) into a grid in the dock. Read-only: the grid shows, orders (the
// program does the ordering, so the whole table is ordered and not only the rows that were
// read) and copies; it changes nothing in the program.
#include "app/app.h"
#include "app/database.h"
#include "workspace/python_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct DataView {
    u32 id;
    u64 grid;
    bool from_debugger;
    OpenDoc *od; // the notebook whose kernel has the value
    char expr[201];
    u64 loaded; // rows in the grid
    int sort;   // column, or -1
    bool desc;
    bool waiting;
    u32 serial; // of the last request; older answers are dropped
} DataView;

struct DataViews {
    Array(DataView) list;
    u32 next;
};

#define DATA_VIEW_MAX_ROWS 100000

static void request(App *app, DataView *v);

static DataView *view_of_grid(App *app, const Grid *g) {
    if (!app->data_views) return NULL;
    for (usize i = 0; i < app->data_views->list.len; i++)
        if (app->data_views->list.items[i].grid == grid_id(g))
            return &app->data_views->list.items[i];
    return NULL;
}

static void answered(App *app, u64 tag, bool ok, Str text) {
    if (!app->data_views) return;
    DataView *v = NULL;
    for (usize i = 0; i < app->data_views->list.len; i++)
        if (app->data_views->list.items[i].id == (u32)(tag >> 32))
            v = &app->data_views->list.items[i];
    if (!v || v->serial != (u32)tag) return;
    v->waiting = false;
    Grid *g = grid_find(app, v->grid);
    if (!g) return;
    ArenaMark scratch = scratch_begin(NULL);
    PyTable t;
    Str error = text;
    if (ok && v->from_debugger) text = python_data_unquote(scratch.arena, text);
    if (!ok || !python_data_parse(scratch.arena, text, &t, &error)) {
        grid_data_error(g, str_cstr(scratch.arena,
                                    str_fmt(scratch.arena, "%s: %.*s", v->expr, STR_ARG(error))));
    } else {
        if (v->loaded == 0) {
            grid_data_begin(g, t.names, t.numeric, t.col_count);
            grid_set_sort(g, v->sort + 1, v->desc);
        }
        grid_data_rows(app, g, t.cells, t.nulls, t.row_count);
        v->loaded += t.row_count;
        char tag_text[64];
        if (t.total_cols > t.col_count)
            snprintf(tag_text, sizeof tag_text, "%.*s · %llu rows · %u of %u columns",
                     STR_ARG(t.kind), (unsigned long long)t.total, t.col_count, t.total_cols);
        else
            snprintf(tag_text, sizeof tag_text, "%.*s · %llu rows", STR_ARG(t.kind),
                     (unsigned long long)t.total);
        bool more = t.row_count > 0 && v->loaded < t.total;
        bool sorted_desc;
        int sorted = grid_sort(g, &sorted_desc);
        grid_data_end(g, tag_text, more);
        if (sorted != v->sort + 1 || sorted_desc != v->desc) grid_set_sort(g, v->sort + 1, v->desc);
        // Fetch all: page after page, up to what a grid is good for.
        if (more && grid_wants_all(g) && v->loaded < DATA_VIEW_MAX_ROWS) request(app, v);
    }
    scratch_end(scratch);
    app->dirty = true;
}

typedef struct DebugAsk {
    App *app;
    u64 tag;
} DebugAsk;

static void debug_answered(void *user, bool ok, Str result) {
    DebugAsk *ask = user;
    answered(ask->app, ask->tag, ok, result);
    free(ask);
}

static void request(App *app, DataView *v) {
    Grid *g = grid_find(app, v->grid);
    if (!g) return;
    v->serial++;
    v->waiting = true;
    u64 tag = (u64)v->id << 32 | v->serial;
    ArenaMark scratch = scratch_begin(NULL);
    Str expr = str_from_cstr(v->expr);
    if (v->from_debugger) {
        DebugAsk *ask = malloc(sizeof *ask);
        ASSERT(ask);
        *ask = (DebugAsk){app, tag};
        debug_evaluate(app,
                       python_data_expression(scratch.arena, expr, v->loaded, v->sort, v->desc),
                       debug_answered, ask);
    } else if (!notebook_kernel_evaluate(
                   app, v->od, python_data_code(scratch.arena, expr, v->loaded, v->sort, v->desc),
                   answered, tag)) {
        answered(app, tag, false, S("the notebook has no kernel running: run a cell first"));
    }
    scratch_end(scratch);
}

void data_view_open(App *app, bool from_debugger, OpenDoc *od, Str expr) {
    expr = str_trim(expr);
    if (!python_data_is_name(expr)) {
        app_set_status(app, "Only a name can be viewed as a table, such as df or self.frame");
        return;
    }
    if (!app->data_views) {
        app->data_views = calloc(1, sizeof *app->data_views);
        ASSERT(app->data_views);
    }
    char title[240];
    snprintf(title, sizeof title, "Data: %.*s", STR_ARG(expr));
    Tab *t = grid_data_tab(app, title, GRID_OWNER_DATA);
    DataView *v = view_of_grid(app, t->grid);
    if (!v) {
        array_push(&app->data_views->list, (DataView){0});
        v = &app->data_views->list.items[app->data_views->list.len - 1];
        v->id = ++app->data_views->next;
        v->grid = grid_id(t->grid);
        v->sort = -1;
    }
    v->from_debugger = from_debugger;
    v->od = od;
    snprintf(v->expr, sizeof v->expr, "%.*s", STR_ARG(expr));
    v->loaded = 0;
    request(app, v);
    app->dirty = true;
}

void data_view_more(App *app, Grid *g) {
    DataView *v = view_of_grid(app, g);
    if (v && !v->waiting) request(app, v);
}

void data_view_reload(App *app, Grid *g) {
    DataView *v = view_of_grid(app, g);
    if (!v) return;
    // The order the header shows is the order asked for.
    bool desc;
    int col = grid_sort(g, &desc);
    v->sort = col - 1;
    v->desc = desc;
    v->loaded = 0;
    request(app, v);
}

void data_view_closed(App *app, Grid *g) {
    DataView *v = view_of_grid(app, g);
    if (!v) return;
    usize at = (usize)(v - app->data_views->list.items);
    array_remove(&app->data_views->list, at);
}

void data_view_shutdown(App *app) {
    if (!app->data_views) return;
    array_free(&app->data_views->list);
    free(app->data_views);
    app->data_views = NULL;
}

Str data_view_text(App *app, Arena *arena) {
    Tab *t = app_active_tab(app);
    if (!t || t->kind != TAB_GRID || !t->grid || grid_owner(t->grid) != GRID_OWNER_DATA) t = NULL;
    // The dock's, when the keyboard is elsewhere.
    for (usize i = 0; !t && app->win->dock && i < app->win->dock->tabs.len; i++) {
        Tab *d = app->win->dock->tabs.items[i];
        if (d->kind == TAB_GRID && d->grid && grid_owner(d->grid) == GRID_OWNER_DATA &&
            i == app->win->dock->active)
            t = d;
    }
    if (!t) return S("");
    // What a test waits for after a click on a header: the order asked for, and its rows read.
    const DataView *v = view_of_grid(app, t->grid);
    Str order = S("");
    if (v && v->sort >= 0)
        order = str_fmt(arena, "order: column %d %s, %s\n", v->sort + 1,
                        v->desc ? "descending" : "ascending", v->waiting ? "waiting" : "read");
    else if (v)
        order = str_fmt(arena, "order: as it is, %s\n", v->waiting ? "waiting" : "read");
    return str_concat(arena, order, grid_state_text(app, t, arena));
}
