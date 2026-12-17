// The notebook view: a Jupyter notebook (.ipynb) shown as its cells instead of its JSON. The
// document is still the file's JSON text (text/notebook.h reads the cells out of it), so
// saving, undo and collaboration are the document's own. Each cell on screen has a small
// buffer of its unescaped text, shown by an editor view; what is typed there is written back
// to the JSON as the smallest edit that says it, and what changes in the JSON (an undo,
// another person) is shown in the cells again.
#include "app/app.h"
#include "base/utf8.h"

#include "base/base64.h"
#include "platform/window.h"
#include "text/notebook.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Lines of one output shown; the rest is said in a line.
#define OUTPUT_ROWS_MAX 200
// The largest picture decoded, in bytes of base64.
#define PICTURE_MAX (24u * 1024 * 1024)

typedef struct CellView {
    Buffer *buf; // the cell's text, unescaped; NULL until the cell is first shown
    Editor *ed;
    EditorView view;
    Syntax *syn;
    usize written;   // the edit count of buf that the file already says
    NbCellKind kind; // what the views were made for
    RectF box, text; // where the cell and its text were last drawn; h 0 when off screen
    f32 y, h;        // in the page, from its top
} CellView;

typedef struct Picture {
    u64 hash;
    u32 texture; // 0: could not be read
    int w, h;
} Picture;

struct NotebookView {
    Arena *arena; // of the last parse
    Str text;     // the file as last parsed, in arena
    Notebook nb;
    bool ok;
    char error[160];
    bool parsed;
    usize seen; // the document's edit count at the last parse
    Array(CellView) cells;
    u32 selected;
    Anchor selected_at; // inside the selected cell, so that it stays selected as the file changes
    bool has_anchor;
    bool editing;
    bool follow; // bring the selected cell on screen at the next frame
    u64 follow_revision;
    f64 scroll;
    f32 content_h;
    RectF area;
    Array(Picture) pictures;
    Tab *dragging;    // a drag started in a cell's text
    RectF status_box; // the kernel's state, above the cells
};

bool notebook_is_path(const char *path) {
    usize n = path ? strlen(path) : 0;
    return n > 6 && !strcmp(path + n - 6, ".ipynb");
}

bool notebook_is(const Tab *t) {
    return t && t->kind == TAB_NOTEBOOK;
}

static NotebookView *view_of(Tab *t) {
    if (!t->notebook) {
        t->notebook = calloc(1, sizeof *t->notebook);
        ASSERT(t->notebook);
        t->notebook->follow = true;
    }
    return t->notebook;
}

static void cell_free(CellView *c) {
    if (c->syn) syntax_free(c->syn);
    if (c->ed) {
        free(c->view.runs);
        free(c->view.bands);
        editor_free(c->ed);
    }
    if (c->buf) buf_free(c->buf);
    *c = (CellView){0};
}

void notebook_tab_free(App *app, Tab *t) {
    notebook_kernel_tab_closed(app, t);
    NotebookView *v = t->notebook;
    if (!v) return;
    for (usize i = 0; i < v->cells.len; i++) cell_free(&v->cells.items[i]);
    array_free(&v->cells);
    for (usize i = 0; i < v->pictures.len; i++)
        if (v->pictures.items[i].texture)
            gfx_texture_free(app->win->renderer, v->pictures.items[i].texture);
    array_free(&v->pictures);
    if (v->arena) arena_free(v->arena);
    free(v);
    t->notebook = NULL;
}

// --- the file and the cells ---------------------------------------------------------------

static Str buffer_text(Buffer *buf, Arena *arena) {
    return rope_to_str(buf_text(buf), arena);
}

// Makes a cell's text that of the file, when something other than its own editor changed it.
static void cell_follow(CellView *c, Str source) {
    if (!c->buf) return;
    ArenaMark scratch = scratch_begin(NULL);
    if (!str_eq(buffer_text(c->buf, scratch.arena), source)) {
        u32 at = sel_head(editor_primary(c->ed));
        editor_select_all(c->ed);
        editor_insert(c->ed, source);
        editor_set_cursor(c->ed, MIN(at, (u32)source.len));
    }
    c->written = buf_text_edit_count(c->buf);
    scratch_end(scratch);
}

// Reads the file again when it changed, and brings the cells' own texts up to date.
static void sync(App *app, Tab *t) {
    NotebookView *v = view_of(t);
    Buffer *buf = t->od->doc->buf;
    usize now = buf_text_edit_count(buf);
    if (v->parsed && v->seen == now) return;
    v->parsed = true;
    v->seen = now;
    if (v->arena) arena_free(v->arena);
    v->arena = arena_new(0);
    v->text = buffer_text(buf, v->arena);
    Str error;
    v->ok = notebook_parse(v->arena, v->text, &v->nb, &error);
    snprintf(v->error, sizeof v->error, "%.*s", STR_ARG(error));
    if (!v->ok) {
        v->editing = false;
        return;
    }
    // The same cells as before keep their views; anything else and they are made again.
    bool same = v->cells.len == v->nb.count;
    for (u32 i = 0; same && i < v->nb.count; i++)
        same = !v->cells.items[i].buf || v->cells.items[i].kind == v->nb.cells[i].kind;
    if (!same) {
        for (usize i = 0; i < v->cells.len; i++) cell_free(&v->cells.items[i]);
        array_clear(&v->cells);
        for (u32 i = 0; i < v->nb.count; i++) array_push(&v->cells, (CellView){0});
        v->editing = false;
    }
    for (u32 i = 0; i < v->nb.count; i++) cell_follow(&v->cells.items[i], v->nb.cells[i].source);
    // The selected cell is the one its anchor is in now.
    if (v->has_anchor && v->nb.count)
        v->selected = notebook_cell_at(&v->nb, buf_anchor_offset(buf, v->selected_at));
    v->selected = v->nb.count ? MIN(v->selected, v->nb.count - 1) : 0;
    app->dirty = true;
}

static void select_cell(App *app, Tab *t, u32 cell) {
    NotebookView *v = view_of(t);
    if (!v->ok || !v->nb.count) return;
    v->selected = MIN(cell, v->nb.count - 1);
    v->selected_at = buf_anchor_at(t->od->doc->buf, v->nb.cells[v->selected].start + 1, BIAS_LEFT);
    v->has_anchor = true;
    v->follow = true;
    app->dirty = true;
}

// The views of a cell, made when it is first needed.
static CellView *cell_view(App *app, Tab *t, u32 cell) {
    NotebookView *v = view_of(t);
    CellView *c = &v->cells.items[cell];
    if (c->buf) return c;
    const NbCell *nc = &v->nb.cells[cell];
    c->kind = nc->kind;
    c->buf = buf_new(1, nc->source);
    c->ed = editor_new(c->buf);
    eview_init(app, &c->view, c->ed);
    c->view.plain = c->view.wrap = true;
    c->written = buf_text_edit_count(c->buf);
    Str language = nc->kind == NB_MARKDOWN ? S("markdown")
                   : nc->kind == NB_CODE   ? (v->nb.language.len ? v->nb.language : S("python"))
                                           : S("");
    const Language *lang = language.len ? registry_find(app->languages, language) : NULL;
    if (lang) {
        c->syn = syntax_new(c->buf, app->languages, lang, NULL);
        c->view.syntax = c->syn;
    }
    return c;
}

// Makes the edits to the file, as one step of its undo.
static bool apply(App *app, Tab *t, NbEdits *edits) {
    bool any = edits->len > 0;
    if (any) {
        ArenaMark scratch = scratch_begin(NULL);
        Replacement *list = arena_alloc_n(scratch.arena, Replacement, edits->len);
        // The editor takes them from the start of the text on.
        for (usize i = 0; i < edits->len; i++) {
            NbEdit e = edits->items[edits->len - 1 - i];
            list[i] = (Replacement){e.start, e.end, e.text};
        }
        editor_apply(t->ed, list, (u32)edits->len);
        scratch_end(scratch);
    }
    array_free(edits);
    if (any) sync(app, t);
    return any;
}

// What was typed in a cell goes to the file.
static void write_back(App *app, Tab *t) {
    NotebookView *v = view_of(t);
    for (u32 i = 0; v->ok && i < v->cells.len; i++) {
        CellView *c = &v->cells.items[i];
        if (!c->buf || c->written == buf_text_edit_count(c->buf)) continue;
        c->written = buf_text_edit_count(c->buf);
        ArenaMark scratch = scratch_begin(NULL);
        NbEdits edits = {0};
        notebook_set_source(scratch.arena, v->text, &v->nb, i, buffer_text(c->buf, scratch.arena),
                            &edits);
        apply(app, t, &edits);
        scratch_end(scratch);
    }
}

Editor *notebook_editor(App *app, bool *is_notebook) {
    Tab *t = app_active_tab(app);
    *is_notebook = notebook_is(t);
    if (!*is_notebook) return NULL;
    NotebookView *v = view_of(t);
    // A line the running code asks for is typed before anything else.
    Editor *input;
    if (notebook_kernel_asks(app, t, NULL, NULL, NULL, &input)) return input;
    if (!v->ok || !v->editing || v->selected >= v->cells.len) return NULL;
    return v->cells.items[v->selected].ed;
}

const char *notebook_context(App *app, const Tab *t) {
    if (!notebook_is(t)) return NULL;
    if (notebook_kernel_asks(app, (Tab *)t, NULL, NULL, NULL, NULL)) return "notebook-input";
    return t->notebook && t->notebook->editing ? "notebook-cell" : "notebook";
}

// --- drawing -------------------------------------------------------------------------------

// The sixteen colors of the theme, black to bright white, one after the other in Theme.
static Color ansi_color(int color, Color normal) {
    return color < 0 ? normal : (&g_theme.terminal_ansi_black)[color & 15];
}

static u64 hash_of(Str s) {
    u64 h = 1469598103934665603ull;
    for (usize i = 0; i < s.len; i++) h = (h ^ (u8)s.ptr[i]) * 1099511628211ull;
    return h ^ s.len;
}

// A picture of an output, decoded once: PNG everywhere, and what the system reads.
static const Picture *picture(App *app, NotebookView *v, Str data, bool base64) {
    u64 hash = hash_of(data) ^ (base64 ? 0 : 0x9e3779b97f4a7c15ull);
    for (usize i = 0; i < v->pictures.len; i++)
        if (v->pictures.items[i].hash == hash) return &v->pictures.items[i];
    Picture p = {.hash = hash};
    ArenaMark scratch = scratch_begin(NULL);
    Str bytes = data;
    if (data.len <= PICTURE_MAX && (!base64 || base64_decode(scratch.arena, data, &bytes))) {
        u8 *pixels = platform_decode_image(bytes, &p.w, &p.h);
        if (pixels && p.w > 0 && p.h > 0)
            p.texture = gfx_texture_new(app->win->renderer, pixels, p.w, p.h);
        free(pixels);
    }
    scratch_end(scratch);
    array_push(&v->pictures, p);
    return &array_last(&v->pictures);
}

static u32 count_lines(Str text) {
    if (!text.len) return 0;
    u32 n = 1;
    for (usize i = 0; i + 1 < text.len; i++) n += text.ptr[i] == '\n';
    return n;
}

// What an output shows first: a picture, text that stands for one, or its text.
typedef struct Shown {
    const Picture *picture;
    Str note; // a dimmed line of Wye's own, or ""
    Str text;
    bool error;
} Shown;

static Shown shown_of(App *app, NotebookView *v, const NbOutput *o, Arena *arena) {
    Shown s = {.text = o->text, .error = o->kind == NB_OUT_ERROR || o->is_stderr};
    if (o->png.len)
        s.picture = picture(app, v, o->png, true);
    else if (o->jpeg.len)
        s.picture = picture(app, v, o->jpeg, true);
    else if (o->svg.len)
        s.picture = picture(app, v, o->svg, false);
    if (s.picture && !s.picture->texture) {
        s.picture = NULL;
        s.note = S("[a picture that cannot be shown here]");
    } else if (s.picture) {
        s.text = S("");
    } else if (o->markdown.len) {
        s.text = o->markdown;
    } else if (o->unshown.len) {
        s.note = str_fmt(arena, "[%.*s is not shown]", STR_ARG(o->unshown));
    }
    if (o->kind == NB_OUT_ERROR && !s.text.len)
        s.text = str_fmt(arena, "%.*s: %.*s", STR_ARG(o->ename), STR_ARG(o->evalue));
    return s;
}

static f32 picture_height(const App *app, const Picture *p, f32 room, f32 *w) {
    // A picture is as many points as it has pixels, and never wider than the cell.
    f32 pw = (f32)p->w * app->win->scale, ph = (f32)p->h * app->win->scale;
    f32 k = pw > room ? room / pw : 1;
    *w = roundf(pw * k);
    return roundf(ph * k);
}

static f32 output_height(App *app, NotebookView *v, const NbOutput *o, f32 room, f32 line_h) {
    ArenaMark scratch = scratch_begin(NULL);
    Shown s = shown_of(app, v, o, scratch.arena);
    f32 h = 0, w;
    if (s.picture) h += picture_height(app, s.picture, room, &w) + px(app, 4);
    if (s.note.len) h += line_h;
    u32 rows = count_lines(s.text);
    h += (f32)MIN(rows, OUTPUT_ROWS_MAX + 1) * line_h;
    scratch_end(scratch);
    return h;
}

static void draw_output(App *app, NotebookView *v, const NbOutput *o, RectF box, f32 line_h,
                        f32 ascent) {
    Renderer *r = app->win->renderer;
    ArenaMark scratch = scratch_begin(NULL);
    Shown s = shown_of(app, v, o, scratch.arena);
    f32 y = box.y;
    if (s.picture) {
        f32 w, h = picture_height(app, s.picture, box.w, &w);
        gfx_image(r, s.picture->texture, (RectF){box.x, y, w, h});
        y += h + px(app, 4);
    }
    if (s.note.len) {
        draw_text_styled(r, app->win->fonts, s.note, box.x, y + ascent, g_theme.dim, box.x,
                         box.x + box.w, FONT_ITALIC);
        y += line_h;
    }
    Color normal = s.error ? g_theme.bad : g_theme.text;
    NbAnsi state = {0};
    u32 row = 0;
    for (usize at = 0; at < s.text.len && row <= OUTPUT_ROWS_MAX; row++) {
        usize nl = str_find_char(str_sub(s.text, at, s.text.len), '\n');
        Str line = str_sub(s.text, at, nl == STR_NPOS ? s.text.len : at + nl);
        at = nl == STR_NPOS ? s.text.len : at + nl + 1;
        if (row == OUTPUT_ROWS_MAX) {
            line = str_fmt(scratch.arena, "… %u more lines", count_lines(s.text) - row);
            draw_text(r, app->win->fonts, line, box.x, y + ascent, g_theme.dim, box.x,
                      box.x + box.w);
            break;
        }
        // Lines out of sight still carry their colors on.
        bool visible = y + line_h >= v->area.y && y <= v->area.y + v->area.h;
        f32 x = box.x;
        usize pos = 0;
        Str run;
        int color;
        bool bold;
        while (nb_ansi_next(line, &pos, &state, &run, &color, &bold)) {
            if (!visible) continue;
            // A carriage return has no place in a line that is drawn once.
            while (run.len && run.ptr[run.len - 1] == '\r') run.len--;
            x = draw_text_styled(r, app->win->fonts, run, x, y + ascent, ansi_color(color, normal),
                                 box.x, box.x + box.w, bold ? FONT_BOLD : 0);
        }
        y += line_h;
    }
    scratch_end(scratch);
}

typedef struct Sizes {
    f32 pad, gap, prompt_w, line_h, ascent, left, width;
} Sizes;

static Sizes sizes_of(App *app, RectF area) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    Sizes z = {
        .pad = px(app, 8), .gap = px(app, 10), .line_h = m.line_height, .ascent = m.baseline};
    z.prompt_w = roundf(digit_width(app->win->fonts) * 7);
    z.left = area.x + px(app, 10) + z.prompt_w;
    z.width = MAX(area.w - z.prompt_w - px(app, 34), px(app, 80));
    return z;
}

// How tall a cell's text is: as its view last laid it out, or by its lines before that.
static f32 source_height(const NotebookView *v, u32 cell, f32 line_h) {
    const CellView *c = &v->cells.items[cell];
    u32 rows = c->buf && c->view.line_h > 0 ? dmap_row_count(editor_display(c->ed))
                                            : MAX(count_lines(v->nb.cells[cell].source), 1u);
    return (f32)MAX(rows, 1u) * line_h;
}

// Where every cell is in the page.
static void layout(App *app, Tab *t, NotebookView *v, RectF area) {
    Sizes z = sizes_of(app, area);
    f32 y = z.gap;
    u32 asking = UINT32_MAX;
    notebook_kernel_asks(app, t, &asking, NULL, NULL, NULL);
    for (u32 i = 0; i < v->nb.count; i++) {
        CellView *c = &v->cells.items[i];
        const NbCell *nc = &v->nb.cells[i];
        f32 h = source_height(v, i, z.line_h) + 2 * z.pad;
        for (u32 k = 0; k < nc->output_count; k++)
            h += output_height(app, v, &nc->outputs[k], z.width - 2 * z.pad, z.line_h) + z.pad;
        if (i == asking) h += z.line_h + z.pad;
        c->y = y;
        c->h = h;
        y += h + z.gap;
    }
    v->content_h = y;
}

static f64 max_scroll(const NotebookView *v) {
    return MAX((f64)v->content_h - (f64)v->area.h, 0);
}

void notebook_draw(App *app, Tab *t, RectF area, bool focused) {
    NotebookView *v = view_of(t);
    Renderer *r = app->win->renderer;
    write_back(app, t);
    sync(app, t);
    gfx_clip(r, &area);
    gfx_rect(r, area, g_theme.background);
    // Above the cells: the kernel and what it is doing.
    if (v->ok) {
        ArenaMark scratch = scratch_begin(NULL);
        FontMetrics um = fontset_metrics(app->win->ui_fonts);
        f32 h = roundf(um.line_height + px(app, 8));
        Str name = v->nb.kernel_title.len ? v->nb.kernel_title : S("Python");
        Str status = notebook_kernel_status(app, t, scratch.arena);
        bool ended = str_starts_with(status, S("ended"));
        f32 ty = area.y + px(app, 4) + um.baseline;
        f32 x = draw_text(r, app->win->ui_fonts, name, area.x + px(app, 12), ty, g_theme.dim,
                          area.x, area.x + area.w);
        Color color = ended ? g_theme.warn : str_eq(status, S("idle")) ? g_theme.good : g_theme.dim;
        f32 bh = roundf(um.line_height + px(app, 2));
        RectF badge = {roundf(x + px(app, 8)), roundf(area.y + (h - bh) * 0.5f),
                       MIN(ui_badge_width(app, status), area.x + area.w - x - px(app, 16)), bh};
        if (badge.w > 0)
            ui_badge(app, badge, status, color, !ended && !str_eq(status, S("not started")));
        v->status_box = badge;
        gfx_rect(r, (RectF){area.x, area.y + h - 1, area.w, 1}, g_theme.gutter_line);
        scratch_end(scratch);
        area.y += h;
        area.h -= h;
        gfx_clip(r, &area);
    }
    v->area = area;
    Sizes z = sizes_of(app, area);
    if (!v->ok) {
        ArenaMark scratch = scratch_begin(NULL);
        Str why = str_fmt(scratch.arena, "This file cannot be shown as a notebook: %s.", v->error);
        f32 y = area.y + px(app, 24) + z.ascent;
        draw_text(r, app->win->ui_fonts, why, area.x + px(app, 24), y, g_theme.text, area.x,
                  area.x + area.w);
        draw_text(r, app->win->ui_fonts,
                  S("Run > Notebook > Show Notebook as JSON shows its text."), area.x + px(app, 24),
                  y + fontset_metrics(app->win->ui_fonts).line_height * 1.5f, g_theme.dim, area.x,
                  area.x + area.w);
        scratch_end(scratch);
        gfx_clip(r, NULL);
        return;
    }
    layout(app, t, v, area);
    // The selected cell is brought on screen when it changes, and the cursor as it moves.
    if (v->selected < v->cells.len) {
        CellView *sel = &v->cells.items[v->selected];
        u64 revision = sel->ed ? editor_revision(sel->ed) : 0;
        f32 top = sel->y, bottom = sel->y + sel->h;
        if (v->editing && sel->ed && sel->view.line_h > 0) {
            DisplayMap *dm = editor_display(sel->ed);
            u32 row = dmap_offset_to_point(dm, sel_head(editor_primary(sel->ed)), BIAS_RIGHT).row;
            top = sel->y + z.pad + (f32)row * z.line_h;
            bottom = top + z.line_h;
            if (revision != v->follow_revision) v->follow = true;
        }
        v->follow_revision = revision;
        if (v->follow) {
            if (bottom - top > area.h || top < v->scroll + z.gap)
                v->scroll = top - z.gap;
            else if (bottom > v->scroll + area.h - z.gap)
                v->scroll = bottom - area.h + z.gap;
        }
        v->follow = false;
    }
    v->scroll = CLAMP(v->scroll, 0, max_scroll(v));
    f32 origin = area.y - (f32)round(v->scroll);
    bool resized = false;
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < v->nb.count; i++) {
        CellView *c = &v->cells.items[i];
        const NbCell *nc = &v->nb.cells[i];
        RectF box = {z.left, origin + c->y, z.width, c->h};
        c->box = c->text = (RectF){0};
        if (box.y + box.h < area.y || box.y > area.y + area.h) continue;
        c = cell_view(app, t, i);
        c->box = box;
        bool selected = i == v->selected;
        // The cell: a card for code, bare for prose; a bar beside the selected one.
        if (nc->kind != NB_MARKDOWN) ui_card(app, box, g_theme.panel, g_theme.panel_border);
        if (selected) {
            Color bar = v->editing && focused ? g_theme.good : g_theme.accent;
            gfx_rect(r, (RectF){area.x + px(app, 4), box.y, px(app, 3), box.h}, bar);
        }
        if (nc->kind == NB_CODE) {
            Str prompt = nc->execution_count >= 0
                             ? str_fmt(scratch.arena, "[%lld]:", (long long)nc->execution_count)
                             : S("[ ]:");
            Str state = notebook_cell_state(app, t, i);
            if (state.len) prompt = state;
            f32 w = text_width(app->win->fonts, prompt);
            draw_text(r, app->win->fonts, prompt, z.left - w - px(app, 6), box.y + z.pad + z.ascent,
                      g_theme.dim, area.x, z.left);
        }
        // Its text, in an editor view that shows only the part of it that is on screen.
        f32 rows_h = source_height(v, i, z.line_h);
        RectF text = {box.x + z.pad, box.y + z.pad, box.w - 2 * z.pad, rows_h};
        c->text = text;
        f32 top = MAX(text.y, area.y), bottom = MIN(text.y + text.h, area.y + area.h);
        if (bottom > top) {
            RectF part = {text.x, top, text.w, bottom - top};
            if (c->syn) syntax_update(c->syn);
            c->view.focused = selected && v->editing && focused;
            eview_update(&c->view, 1, fontset_metrics(app->win->fonts), part, app->win->scale,
                         app->now_ns);
            c->view.scroll_y = c->view.target_y = (f64)(top - text.y);
            eview_draw(&c->view, r, app->win->fonts, app->win->scale, app->now_ns);
            gfx_clip(r, &area);
            if (source_height(v, i, z.line_h) != rows_h) resized = true;
        }
        // The outputs start where the text of the cell does.
        f32 y = text.y + rows_h + z.pad;
        f32 out_x = c->view.text_x > text.x ? c->view.text_x : text.x;
        for (u32 k = 0; k < nc->output_count; k++) {
            f32 h = output_height(app, v, &nc->outputs[k], text.w, z.line_h);
            if (y + h >= area.y && y <= area.y + area.h)
                draw_output(app, v, &nc->outputs[k], (RectF){out_x, y, text.x + text.w - out_x, h},
                            z.line_h, z.ascent);
            y += h + z.pad;
        }
        // The line the cell's code asks for: the question, what was typed, and a cursor.
        u32 asking;
        Str question;
        bool password;
        Editor *input;
        if (notebook_kernel_asks(app, t, &asking, &question, &password, &input) && asking == i &&
            y + z.line_h >= area.y && y <= area.y + area.h) {
            Str typed = buffer_text(editor_buffer(input), scratch.arena);
            usize head = MIN((usize)sel_head(editor_primary(input)), typed.len);
            if (password) {
                // A dot for each character, so that what is typed is not read over a shoulder.
                usize n = utf8_count(typed), before = utf8_count(str_sub(typed, 0, head));
                char *dots = arena_push(scratch.arena, n * 2 + 1, 1);
                for (usize d = 0; d < n; d++) memcpy(dots + 2 * d, "\xc2\xb7", 2);
                typed = (Str){dots, n * 2};
                head = before * 2;
            }
            f32 base = y + z.ascent;
            f32 tx = draw_text(r, app->win->fonts, question, out_x, base, g_theme.accent, area.x,
                               area.x + area.w);
            f32 cx = draw_text(r, app->win->fonts, str_sub(typed, 0, head), tx, base, g_theme.text,
                               area.x, area.x + area.w);
            draw_text(r, app->win->fonts, str_sub(typed, head, typed.len), cx, base, g_theme.text,
                      area.x, area.x + area.w);
            if (focused) gfx_rect(r, (RectF){cx, y, MAX(px(app, 2), 1), z.line_h}, g_theme.cursor);
        }
    }
    scratch_end(scratch);
    if (!v->nb.count)
        draw_text(r, app->win->ui_fonts,
                  S("This notebook has no cells. Notebook > Add Cell Below adds one."),
                  area.x + px(app, 24), area.y + px(app, 24) + z.ascent, g_theme.dim, area.x,
                  area.x + area.w);
    gfx_clip(r, NULL);
    // A cell laid out for the first time may be taller than its lines said.
    if (resized) app->dirty = true;
}

// --- mouse --------------------------------------------------------------------------------

static i64 cell_at(NotebookView *v, f32 x, f32 y) {
    UNUSED(x);
    for (usize i = 0; i < v->cells.len; i++) {
        RectF b = v->cells.items[i].box;
        if (b.h > 0 && y >= b.y && y < b.y + b.h) return (i64)i;
    }
    return -1;
}

void notebook_mouse_down(App *app, Tab *t, const Event *ev) {
    NotebookView *v = view_of(t);
    if (!v->ok || ev->button != 1) return;
    i64 at = cell_at(v, ev->x, ev->y);
    if (at < 0) {
        v->editing = false;
        app->dirty = true;
        return;
    }
    select_cell(app, t, (u32)at);
    v->follow = false; // it is under the pointer: the page stays
    CellView *c = &v->cells.items[at];
    v->editing = c->ed && rect_contains(c->text, ev->x, ev->y);
    if (v->editing) {
        eview_mouse_down(&c->view, ev->x, ev->y, ev->clicks, (ev->mods & MOD_SHIFT) != 0, false);
        v->follow_revision = editor_revision(c->ed);
        v->dragging = t;
    }
    app->dirty = true;
}

void notebook_mouse_drag(App *app, Tab *t, f32 x, f32 y) {
    NotebookView *v = t->notebook;
    if (!v || v->dragging != t || !v->editing || v->selected >= v->cells.len) return;
    CellView *c = &v->cells.items[v->selected];
    if (c->ed) eview_mouse_drag(&c->view, x, y);
    v->follow_revision = c->ed ? editor_revision(c->ed) : 0;
    app->dirty = true;
}

void notebook_mouse_up(App *app, Tab *t) {
    NotebookView *v = t->notebook;
    if (!v || v->dragging != t) return;
    v->dragging = NULL;
    if (v->selected < v->cells.len && v->cells.items[v->selected].ed)
        eview_mouse_up(&v->cells.items[v->selected].view);
    app->dirty = true;
}

void notebook_scroll(App *app, Tab *t, const Event *ev) {
    NotebookView *v = view_of(t);
    v->scroll = CLAMP(v->scroll + (f64)ev->scroll_y, 0, max_scroll(v));
    app->dirty = true;
}

// --- actions ------------------------------------------------------------------------------

static Tab *notebook_tab(App *app) {
    Tab *t = app_active_tab(app);
    return notebook_is(t) ? t : NULL;
}

bool notebook_enabled(App *app, const char *action) {
    Tab *t = app_active_tab(app);
    if (!strcmp(action, "notebook-run-all-cells") || strstr(action, "-kernel") ||
        !strcmp(action, "notebook-submit-input") || !strcmp(action, "notebook-view-as-table"))
        return notebook_is(t) && view_of(t)->ok && notebook_kernel_enabled(app, action);
    if (!strcmp(action, "notebook-toggle-raw"))
        return t && t->od && notebook_is_path(t->od->path) &&
               (t->kind == TAB_NOTEBOOK || t->kind == TAB_TEXT);
    if (!notebook_is(t)) return false;
    NotebookView *v = view_of(t);
    if (!v->ok) return false;
    if (!strcmp(action, "notebook-add-cell-above") || !strcmp(action, "notebook-add-cell-below") ||
        !strcmp(action, "notebook-clear-all-outputs"))
        return true;
    return v->nb.count > 0;
}

void notebook_toggle_raw(App *app, Tab *t) {
    if (!t || !t->od || !notebook_is_path(t->od->path)) return;
    if (t->kind == TAB_NOTEBOOK) {
        write_back(app, t);
        t->notebook->editing = false;
        t->kind = TAB_TEXT;
    } else if (t->kind == TAB_TEXT) {
        t->kind = TAB_NOTEBOOK;
        view_of(t)->follow = true;
    }
    app->dirty = true;
}

void act_notebook(App *app, int what, int b) {
    UNUSED(b);
    if (what == NOTEBOOK_TOGGLE_RAW) {
        notebook_toggle_raw(app, app_active_tab(app));
        return;
    }
    Tab *t = notebook_tab(app);
    if (!t) return;
    NotebookView *v = view_of(t);
    write_back(app, t);
    sync(app, t);
    if (!v->ok) return;
    u32 cell = v->selected, count = v->nb.count;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    NbEdits edits = {0};
    switch (what) {
    case NOTEBOOK_SELECT_PREVIOUS:
        v->editing = false;
        if (cell > 0) select_cell(app, t, cell - 1);
        break;
    case NOTEBOOK_SELECT_NEXT:
        v->editing = false;
        if (cell + 1 < count) select_cell(app, t, cell + 1);
        break;
    case NOTEBOOK_EDIT_CELL:
        if (count) {
            cell_view(app, t, cell);
            v->editing = v->follow = true;
        }
        break;
    case NOTEBOOK_LEAVE_CELL:
        v->editing = false;
        break;
    case NOTEBOOK_ADD_ABOVE:
    case NOTEBOOK_ADD_BELOW: {
        u32 at = !count ? 0 : what == NOTEBOOK_ADD_ABOVE ? cell : cell + 1;
        notebook_insert_cell(a, v->text, &v->nb, at, NB_CODE, os_now_ns() ^ (u64)(usize)t, &edits);
        if (apply(app, t, &edits)) {
            select_cell(app, t, at);
            cell_view(app, t, v->selected);
            v->editing = true;
        }
        break;
    }
    case NOTEBOOK_DELETE:
        notebook_delete_cell(a, v->text, &v->nb, cell, &edits);
        if (apply(app, t, &edits))
            select_cell(app, t, MIN(cell, v->nb.count ? v->nb.count - 1 : 0));
        break;
    case NOTEBOOK_MOVE_UP:
    case NOTEBOOK_MOVE_DOWN: {
        u32 first = what == NOTEBOOK_MOVE_UP ? cell - 1 : cell;
        if (what == NOTEBOOK_MOVE_UP && !cell) break;
        notebook_swap_cells(a, v->text, &v->nb, first, &edits);
        if (apply(app, t, &edits))
            select_cell(app, t, what == NOTEBOOK_MOVE_UP ? cell - 1 : cell + 1);
        break;
    }
    case NOTEBOOK_TO_CODE:
    case NOTEBOOK_TO_MARKDOWN:
        notebook_set_kind(a, v->text, &v->nb, cell,
                          what == NOTEBOOK_TO_CODE ? NB_CODE : NB_MARKDOWN, &edits);
        if (apply(app, t, &edits)) select_cell(app, t, cell);
        break;
    case NOTEBOOK_CLEAR_OUTPUTS:
    case NOTEBOOK_CLEAR_ALL:
        notebook_clear_outputs(a, v->text, &v->nb, what == NOTEBOOK_CLEAR_ALL ? UINT32_MAX : cell,
                               &edits);
        apply(app, t, &edits);
        break;
    case NOTEBOOK_RUN:
    case NOTEBOOK_RUN_ADVANCE:
        if (!count) break;
        notebook_run_cell(app, t, cell);
        if (what == NOTEBOOK_RUN_ADVANCE) {
            v->editing = false;
            if (cell + 1 < v->nb.count) {
                select_cell(app, t, cell + 1);
            } else if (notebook_insert_cell(a, v->text, &v->nb, v->nb.count, NB_CODE,
                                            os_now_ns() ^ (u64)(usize)t, &edits) &&
                       apply(app, t, &edits)) {
                // Past the last cell there is a new one to go on in.
                select_cell(app, t, v->nb.count - 1);
                cell_view(app, t, v->selected);
                v->editing = true;
            }
        }
        break;
    default:
        break;
    }
    array_free(&edits);
    scratch_end(scratch);
    app->dirty = true;
}

// Undo and redo of the file itself, when no cell is being typed in.
bool notebook_undo(App *app, bool redo) {
    Tab *t = notebook_tab(app);
    if (!t || view_of(t)->editing) return false;
    if (redo)
        editor_redo(t->ed);
    else
        editor_undo(t->ed);
    sync(app, t);
    app->dirty = true;
    return true;
}

// --- what the other parts ask ---------------------------------------------------------------

bool notebook_cell(App *app, Tab *t, u32 cell, Str *source, Arena *arena) {
    if (!notebook_is(t)) return false;
    NotebookView *v = view_of(t);
    write_back(app, t);
    sync(app, t);
    if (!v->ok || cell >= v->nb.count || v->nb.cells[cell].kind != NB_CODE) return false;
    *source = str_dup(arena, v->nb.cells[cell].source);
    return true;
}

bool notebook_change(App *app, Tab *t, u32 cell, NotebookChange what, Str output, i64 count) {
    if (!notebook_is(t)) return false;
    NotebookView *v = view_of(t);
    write_back(app, t);
    sync(app, t);
    if (!v->ok || cell >= v->nb.count) return false;
    ArenaMark scratch = scratch_begin(NULL);
    NbEdits edits = {0};
    if (what == NOTEBOOK_CHANGE_CLEAR)
        notebook_clear_outputs(scratch.arena, v->text, &v->nb, cell, &edits);
    else if (what == NOTEBOOK_CHANGE_COUNT)
        notebook_set_count(scratch.arena, v->text, &v->nb, cell, count, &edits);
    else if (what == NOTEBOOK_CHANGE_OUTPUT)
        notebook_append_output(scratch.arena, v->text, &v->nb, cell, output, &edits);
    else
        notebook_append_stream(scratch.arena, v->text, &v->nb, cell, what == NOTEBOOK_CHANGE_STDERR,
                               output, &edits);
    bool made = apply(app, t, &edits);
    scratch_end(scratch);
    return made;
}

Str notebook_name_at_cursor(App *app, Arena *arena) {
    Tab *t = notebook_tab(app);
    if (!t) return S("");
    NotebookView *v = view_of(t);
    if (!v->ok || !v->editing || v->selected >= v->cells.len || !v->cells.items[v->selected].ed)
        return S("");
    Editor *ed = v->cells.items[v->selected].ed;
    Str text = buffer_text(editor_buffer(ed), arena);
    SelRange s = editor_primary(ed);
    usize from = MIN((usize)s.start, text.len), to = MIN((usize)s.end, text.len);
    if (from == to) {
        // The dotted name around the cursor.
        while (from > 0 &&
               (text.ptr[from - 1] == '.' || text.ptr[from - 1] == '_' ||
                (text.ptr[from - 1] >= '0' && text.ptr[from - 1] <= '9') ||
                ((text.ptr[from - 1] | 0x20) >= 'a' && (text.ptr[from - 1] | 0x20) <= 'z')))
            from--;
        while (to < text.len &&
               (text.ptr[to] == '_' || (text.ptr[to] >= '0' && text.ptr[to] <= '9') ||
                ((text.ptr[to] | 0x20) >= 'a' && (text.ptr[to] | 0x20) <= 'z')))
            to++;
    }
    return str_sub(text, from, to);
}

u32 notebook_cell_count(App *app, Tab *t) {
    if (!notebook_is(t)) return 0;
    sync(app, t);
    return view_of(t)->ok ? view_of(t)->nb.count : 0;
}

u32 notebook_cell_of(App *app, Tab *t, Anchor at) {
    if (!notebook_is(t)) return UINT32_MAX;
    NotebookView *v = view_of(t);
    sync(app, t);
    if (!v->ok) return UINT32_MAX;
    return notebook_cell_at(&v->nb, buf_anchor_offset(t->od->doc->buf, at));
}

bool notebook_cell_anchor(App *app, Tab *t, u32 cell, Anchor *at) {
    if (!notebook_is(t)) return false;
    NotebookView *v = view_of(t);
    sync(app, t);
    if (!v->ok || cell >= v->nb.count) return false;
    *at = buf_anchor_at(t->od->doc->buf, v->nb.cells[cell].start + 1, BIAS_LEFT);
    return true;
}

Str notebook_kernel_name(App *app, Tab *t, Arena *arena) {
    if (!notebook_is(t)) return S("");
    sync(app, t);
    return str_dup(arena, view_of(t)->nb.kernel);
}

// --- tests --------------------------------------------------------------------------------

static Str one_line(Arena *arena, Str s) {
    char *out = str_cstr(arena, s);
    for (char *p = out; *p; p++)
        if (*p == '\n') *p = '|';
    return str_from_cstr(out);
}

Str notebook_state(App *app, Str what, Arena *arena) {
    Tab *t = notebook_tab(app);
    if (!t) {
        Tab *raw = app_active_tab(app);
        bool is = raw && raw->od && notebook_is_path(raw->od->path) && raw->kind == TAB_TEXT;
        return str_eq(what, S("mode")) ? (is ? S("json") : S("none")) : S("");
    }
    NotebookView *v = view_of(t);
    write_back(app, t);
    sync(app, t);
    if (str_eq(what, S("mode"))) {
        if (v->ok && notebook_kernel_asks(app, t, NULL, NULL, NULL, NULL)) return S("input");
        return !v->ok ? S("error") : v->editing ? S("edit") : S("command");
    }
    if (str_eq(what, S("kernel"))) return notebook_kernel_status(app, t, arena);
    if (str_eq(what, S("input"))) {
        // The question the running code asks and what was typed for it: "Who? |Ada".
        Str question;
        Editor *input;
        if (!notebook_kernel_asks(app, t, NULL, &question, NULL, &input)) return S("");
        return str_fmt(arena, "%.*s|%.*s", STR_ARG(question),
                       STR_ARG(buffer_text(editor_buffer(input), arena)));
    }
    if (str_eq(what, S("all"))) {
        // Everything a script waits on, a line each.
        return str_fmt(arena, "kernel: %.*s\ncells: %.*s\noutputs: %.*s\ninput: %.*s\n",
                       STR_ARG(notebook_state(app, S("kernel"), arena)),
                       STR_ARG(notebook_state(app, S("cells"), arena)),
                       STR_ARG(notebook_state(app, S("outputs"), arena)),
                       STR_ARG(notebook_state(app, S("input"), arena)));
    }
    if (str_eq(what, S("error"))) return str_dup(arena, str_from_cstr(v->error));
    if (!v->ok) return S("");
    if (str_eq(what, S("selected")))
        return v->nb.count ? str_fmt(arena, "%u", v->selected + 1) : S("0");
    if (str_eq(what, S("cells"))) {
        // "markdown: # Sums|…; code[1]: print("hello")|1 + 2; …", lines joined by "|".
        Str all = S("");
        for (u32 i = 0; i < v->nb.count; i++) {
            const NbCell *c = &v->nb.cells[i];
            static const char *const kinds[] = {"code", "markdown", "raw"};
            Str count = c->kind != NB_CODE ? S("")
                        : c->execution_count >= 0
                            ? str_fmt(arena, "[%lld]", (long long)c->execution_count)
                            : S("[ ]");
            if (c->kind == NB_CODE && notebook_cell_state(app, t, i).len) count = S("[*]");
            all = str_fmt(arena, "%.*s%s%s%.*s: %.*s", STR_ARG(all), i ? "; " : "", kinds[c->kind],
                          STR_ARG(count), STR_ARG(one_line(arena, c->source)));
        }
        return all;
    }
    if (str_eq(what, S("outputs")) && v->selected < v->nb.count) {
        // Of the selected cell: "stream: hello|; result: 3; error: ZeroDivisionError: …".
        const NbCell *c = &v->nb.cells[v->selected];
        Str all = S("");
        for (u32 k = 0; k < c->output_count; k++) {
            const NbOutput *o = &c->outputs[k];
            Shown s = shown_of(app, v, o, arena);
            Str kind = o->kind == NB_OUT_STREAM  ? (o->is_stderr ? S("stderr") : S("stream"))
                       : o->kind == NB_OUT_ERROR ? S("error")
                       : o->kind == NB_OUT_DATA  ? S("result")
                                                 : S("other");
            Str body =
                s.picture ? str_fmt(arena, "picture %dx%d", s.picture->w, s.picture->h) : S("");
            if (o->kind == NB_OUT_ERROR)
                body = str_fmt(arena, "%.*s: %.*s", STR_ARG(o->ename), STR_ARG(o->evalue));
            else if (!s.picture) {
                // As it reads: without the colors a terminal would give it.
                usize pos = 0;
                NbAnsi state = {0};
                Str run;
                int color;
                bool bold;
                while (nb_ansi_next(s.text, &pos, &state, &run, &color, &bold))
                    body = str_concat(arena, body, run);
            }
            all =
                str_fmt(arena, "%.*s%s%.*s: %.*s%s%.*s", STR_ARG(all), k ? "; " : "", STR_ARG(kind),
                        STR_ARG(one_line(arena, body)), s.note.len ? " " : "", STR_ARG(s.note));
        }
        return all;
    }
    if (str_eq(what, S("text")) && v->selected < v->nb.count)
        return str_dup(arena, v->nb.cells[v->selected].source);
    return S("");
}

bool notebook_target(App *app, Str what, Str arg, RectF *out) {
    Tab *t = notebook_tab(app);
    if (!t || (!str_eq(what, S("cell")) && !str_eq(what, S("cell-prompt")))) return false;
    NotebookView *v = view_of(t);
    u32 n = 0;
    for (usize i = 0; i < arg.len; i++) {
        if (arg.ptr[i] < '0' || arg.ptr[i] > '9' || n > 100000) return false;
        n = n * 10 + (u32)(arg.ptr[i] - '0');
    }
    if (!n || n > v->cells.len) return false;
    const CellView *c = &v->cells.items[n - 1];
    if (c->box.h <= 0) return false;
    *out = c->text;
    // Beside the text, where a click selects the cell and types nothing.
    if (str_eq(what, S("cell-prompt")))
        *out = (RectF){c->box.x - px(app, 30), c->box.y, px(app, 20), MIN(c->box.h, px(app, 24))};
    else
        out->h = MIN(out->h, fontset_metrics(app->win->fonts).line_height);
    return true;
}
