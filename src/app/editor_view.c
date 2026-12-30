// The editable text view: draws what the display map lays out and turns
// mouse input into editor commands.
#include "app/app.h"

#include "ai/follow.h"
#include "base/css_color.h"
#include "workspace/js_test.h"
#include "display/indent_guides.h"
#include "display/minimap.h"
#include "editor/modal.h"
#include "workspace/spell.h"

#include "base/utf8.h"

#include "base/arena.h"
#include "base/array.h"

#include <math.h>
#include <stdio.h>

#define CURSOR_BLINK_NS 530000000ull
#define WIDE_SCAN_MAX MB(16) // past this, the widest line is not looked for in the whole text

// Words of the shell pass as they are; anything else is quoted.
static void shell_word(char *out, usize cap, Str s) {
    bool plain = s.len > 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        plain &= (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '.' || c == '_' || c == '-' || c == '/' || c == '+' || c == '@' || c == ':';
    }
    usize n = 0;
    if (!plain && n + 1 < cap) out[n++] = '\'';
    for (usize i = 0; i < s.len && n + 5 < cap; i++) {
        if (!plain && s.ptr[i] == '\'') {
            memcpy(out + n, "'\\''", 4);
            n += 4;
        } else {
            out[n++] = s.ptr[i];
        }
    }
    if (!plain && n + 1 < cap) out[n++] = '\'';
    out[n] = 0;
}

// A value inside a JSON string: quotes, backslashes and control characters escaped.
static void json_word(char *out, usize cap, Str s) {
    usize n = 0;
    for (usize i = 0; i < s.len && n + 7 < cap; i++) {
        u8 c = (u8)s.ptr[i];
        if (c == '"' || c == '\\')
            out[n++] = '\\', out[n++] = (char)c;
        else if (c < 0x20)
            n += (usize)snprintf(out + n, cap - n, "\\u%04x", c);
        else
            out[n++] = (char)c;
    }
    out[n] = 0;
}

// Fills a template's {name}, {parent}, {file}, {path}, {dir} and {name_re} (the name with its
// regular expression metacharacters escaped), each made a shell word or a JSON string's inside.
// {junit} and {jstest} are left for the run, which gives every run a file of its own.
static void fill(char *out, usize cap, Str tmpl, const char *const values[6], bool json) {
    static const char *const keys[6] = {"{name}", "{parent}", "{file}",
                                        "{path}", "{dir}",    "{name_re}"};
    usize n = 0;
    for (usize k = 0; k < tmpl.len && n + 1 < cap;) {
        Str rest = str_sub(tmpl, k, tmpl.len);
        int key = -1;
        for (int i = 0; i < 6 && key < 0; i++)
            if (str_starts_with(rest, str_from_cstr(keys[i]))) key = i;
        if (key < 0) {
            out[n++] = tmpl.ptr[k++];
            continue;
        }
        char word[1200];
        if (json)
            json_word(word, sizeof word, str_from_cstr(values[key]));
        else
            shell_word(word, sizeof word, str_from_cstr(values[key]));
        n += (usize)snprintf(out + n, cap - n, "%s", word);
        n = MIN(n, cap - 1);
        k += strlen(keys[key]);
    }
    out[n] = 0;
}

void eview_fill_run(const Runnable *f, const char *path, ViewRun *v) {
    memset(v, 0, sizeof *v);
    const char *slash = strrchr(path, '/');
    char dir[1024];
    snprintf(dir, sizeof dir, "%.*s", slash ? (int)(slash - path) : 0, path);
    char name[96], parent[96];
    snprintf(name, sizeof name, "%.*s", (int)MIN(f->name.len, 95), f->name.ptr);
    snprintf(parent, sizeof parent, "%.*s", (int)MIN(f->parent.len, 95), f->parent.ptr);
    ArenaMark scratch = scratch_begin(NULL);
    const char *name_re = str_cstr(scratch.arena, js_test_regex_escape(scratch.arena, f->name));
    const char *values[6] = {name, parent, slash ? slash + 1 : path, path, dir, name_re};
    v->row = f->row;
    memcpy(v->name, name, sizeof name);
    memcpy(v->parent, parent, sizeof parent);
    v->results = (u8)test_format_named(f->results);
    fill(v->command, sizeof v->command, f->command, values, false);
    if (f->debug.len) fill(v->debug, sizeof v->debug, f->debug, values, true);
    if (f->coverage.len) fill(v->coverage, sizeof v->coverage, f->coverage, values, false);
    scratch_end(scratch);
    // The file make reads anyway needs no -f.
    static const char *const usual[] = {"make -f GNUmakefile ", "make -f makefile ",
                                        "make -f Makefile "};
    for (usize u = 0; u < ARRAY_LEN(usual); u++)
        if (!strncmp(v->command, usual[u], strlen(usual[u])))
            memmove(v->command + 5, v->command + strlen(usual[u]),
                    strlen(v->command + strlen(usual[u])) + 1);
}

// Brings view->runs up to date with the syntax tree.
static void refresh_runs(EditorView *view) {
    Syntax *syn = view->syntax;
    if (!syn || view->plain || !view->od || !view->od->path || view->od->multi) {
        view->run_count = 0;
        return;
    }
    u64 gen = syntax_generation(syn);
    if (view->run_syntax == syn && view->run_gen == gen) return;
    view->run_syntax = syn;
    view->run_gen = gen;
    ArenaMark scratch = scratch_begin(NULL);
    Runnables found = {0};
    syntax_runnables(syn, scratch.arena, &found);
    view->runs = realloc(view->runs, MAX(found.len, 1) * sizeof *view->runs);
    ASSERT(view->runs);
    for (usize i = 0; i < found.len; i++)
        eview_fill_run(&found.items[i], view->od->path, &view->runs[i]);
    view->run_count = (u32)found.len;
    array_free(&found);
    scratch_end(scratch);
}

static const ViewRun *run_of_row(const EditorView *view, u32 row) {
    u32 lo = 0, hi = view->run_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (view->runs[mid].row < row)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < view->run_count && view->runs[lo].row == row ? &view->runs[lo] : NULL;
}

// The ▶: where it is drawn on a line box, and where it can be clicked.
static RectF run_button(RectF line, f32 scale) {
    f32 side = roundf(MIN(14 * scale, line.h));
    return (RectF){line.x + roundf(5 * scale), line.y + roundf((line.h - side) * 0.5f), side, side};
}

const ViewRun *eview_run_on_row(EditorView *view, u32 row) {
    // Hidden from the gutter by the settings, a runnable still runs from the menus.
    refresh_runs(view);
    return run_of_row(view, row);
}

const ViewRun *eview_run_at(const EditorView *view, f32 x, f32 y, f32 scale) {
    if (!view->run_count || !g_look.gutter_runnables || !rect_contains(view->area, x, y) ||
        x >= view->area.x + view->gutter_w)
        return NULL;
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(y - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap || drow >= dmap_row_count(editor_display(view->ed))) return NULL;
    u32 offset = dmap_point_to_offset(editor_display(view->ed), (DisplayPoint){drow, 0});
    u32 row = rope_offset_to_point(buf_text(editor_buffer(view->ed)), offset).row;
    const ViewRun *run = run_of_row(view, row);
    // The button and a little around it.
    if (!run || x > view->area.x + roundf(24 * scale)) return NULL;
    return run;
}

// The cell whose marker is on a buffer row, or NULL.
static const CodeCell *cell_of_row(const EditorView *view, u32 row) {
    const CodeCells *cells = view->od && !view->plain ? cells_of(view->od) : NULL;
    u32 lo = 0, hi = cells ? (u32)cells->len : 0;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (cells->items[mid].row < row)
            lo = mid + 1;
        else
            hi = mid;
    }
    // What is above the first marker has row 0 and no marker.
    for (; cells && lo < cells->len && cells->items[lo].row == row; lo++)
        if (cells->items[lo].marked) return &cells->items[lo];
    return NULL;
}

bool eview_cell_at(const EditorView *view, f32 x, f32 y, f32 scale, u32 *row) {
    if (!g_look.gutter_runnables || !rect_contains(view->area, x, y) ||
        x > view->area.x + roundf(24 * scale))
        return false;
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(y - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap || drow >= dmap_row_count(editor_display(view->ed))) return false;
    u32 offset = dmap_point_to_offset(editor_display(view->ed), (DisplayPoint){drow, 0});
    *row = rope_offset_to_point(buf_text(editor_buffer(view->ed)), offset).row;
    return cell_of_row(view, *row) != NULL;
}

void eview_init(App *app, EditorView *view, Editor *ed) {
    memset(view, 0, sizeof *view);
    view->app = app;
    view->ed = ed;
    view->focused = true;
    view->scrollbar_alpha = 1;
    view->seen_revision = editor_revision(ed);
}

bool eview_place_on_screen(Tab *t, u32 offset, f32 *x, f32 *y) {
    DisplayPoint p = dmap_offset_to_point(editor_display(t->ed), offset, BIAS_RIGHT);
    *x = roundf((f32)(t->view.text_x + p.col * (f64)t->view.cell_w - t->view.scroll_x));
    *y = roundf((f32)(t->view.area.y + eview_row_y(&t->view, p.row) - t->view.scroll_y));
    return *y >= t->view.area.y - t->view.line_h && *y < t->view.area.y + t->view.area.h;
}

void eview_scroll_by(EditorView *view, f64 dx, f64 dy, bool smooth) {
    view->target_x += dx;
    view->target_y += dy;
    if (!smooth) {
        view->scroll_x = view->target_x;
        view->scroll_y = view->target_y;
    }
}

// The bands above display rows before `row`, and above `row` itself too when `inclusive`.
static u32 bands_before(const EditorView *view, u32 row, bool inclusive) {
    u32 lo = 0, hi = view->band_count;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        if (view->bands[mid].row < row || (inclusive && view->bands[mid].row == row))
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

// Rows drawn above a display row that are not text: ghost rows, the gap of an opened change,
// and the bands of conflicts, in that order. A row's text comes after all those above it.
static u32 rows_above(const EditorView *view, u32 row) {
    return (row >= view->ghost_at ? view->ghost_rows : 0) +
           (row >= view->gap_at ? view->gap_rows : 0) + bands_before(view, row, true);
}

f64 eview_ghost_y(const EditorView *view) {
    u32 gap = view->ghost_at > view->gap_at ? view->gap_rows : 0;
    return (f64)(view->ghost_at + gap + bands_before(view, view->ghost_at, false)) * view->line_h;
}

f64 eview_row_y(const EditorView *view, u32 row) {
    return (f64)(row + rows_above(view, row)) * view->line_h;
}

// Where an opened change's gap starts: above the bands of its row.
static f64 gap_y(const EditorView *view) {
    u32 ghost = view->gap_at >= view->ghost_at ? view->ghost_rows : 0;
    return (f64)(view->gap_at + ghost + bands_before(view, view->gap_at, false)) * view->line_h;
}

u32 eview_row_at(const EditorView *view, f64 y, bool *in_gap) {
    u32 shown = y <= 0 || view->line_h <= 0 ? 0 : (u32)(y / view->line_h);
    // The first row whose text is at or below `shown`; the rows drawn are increasing in it.
    u32 lo = 0, hi = shown;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        if (mid + rows_above(view, mid) < shown)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (in_gap) *in_gap = lo + rows_above(view, lo) != shown;
    return lo;
}

// Text that fits in the view has nowhere to go. Longer text scrolls, until its
// last line is at the top ("one_page"), at the bottom ("off"), or the vertical scroll margin
// past the bottom.
f64 eview_max_scroll(EditorView *view) {
    u32 rows = dmap_row_count(editor_display(view->ed)) + view->ghost_rows + view->gap_rows +
               view->band_count;
    if (rows == 0 || (f64)rows * view->line_h <= view->area.h) return 0;
    f64 bottom = (f64)rows * view->line_h - view->area.h;
    switch (g_look.scroll_beyond_last_line) {
    case SCROLL_BEYOND_OFF:
        return bottom;
    case SCROLL_BEYOND_MARGIN:
        return MIN(bottom + (f64)g_look.vertical_scroll_margin * view->line_h,
                   (f64)(rows - 1) * view->line_h);
    default:
        return (f64)(rows - 1) * view->line_h;
    }
}

// Cells of the widest line, for lines that do not wrap. The whole text is
// read, so the answer is kept until the text changes.
static u32 widest_cols(EditorView *view) {
    const Buffer *buf = editor_buffer(view->ed);
    usize key = buf_text_edit_count(buf) + 1;
    u32 tab = MAX(view->tab_width, 1);
    if (view->wide_key == key && view->wide_ed == view->ed && view->wide_tab == tab)
        return view->wide_cols;
    if (buf_len(buf) > WIDE_SCAN_MAX) {
        // Reading the whole text would take longer than a frame, after every edit: the widest
        // is the widest line seen on screen so far, which grows as the text is scrolled.
        if (view->wide_ed != view->ed || view->wide_tab != tab) view->wide_cols = 0;
        DisplayMap *dm = editor_display(view->ed);
        ArenaMark scratch = scratch_begin(NULL);
        u32 first = eview_row_at(view, view->scroll_y, NULL);
        u32 last = first + (u32)(view->area.h / MAX(view->line_h, 1)) + 2;
        for (u32 row = first; row < last; row++) {
            DisplayRow r;
            if (!dmap_row(dm, row, scratch.arena, &r)) break;
            view->wide_cols = MAX(view->wide_cols, r.width);
        }
        scratch_end(scratch);
        view->wide_ed = view->ed;
        view->wide_tab = tab;
        view->wide_key = 0; // looked at again on the next frame: it is cheap
        return view->wide_cols;
    }
    // The line that is longest counting a tab at its widest; its exact width
    // is then the display map's to say.
    const Rope *rope = buf_text(buf);
    RopeIter it;
    rope_iter_init(&it, rope, 0, rope_len(rope));
    Str chunk;
    u32 row = 0, len = 0, best = 0, best_row = 0;
    while (rope_iter_next(&it, &chunk)) {
        for (usize i = 0; i < chunk.len; i++) {
            char c = chunk.ptr[i];
            if (c == '\n') {
                if (len > best) best = len, best_row = row;
                row++;
                len = 0;
            } else {
                len += c == '\t' ? tab : 1;
            }
        }
    }
    if (len > best) best = len, best_row = row;
    ArenaMark scratch = scratch_begin(NULL);
    DisplayMap *dm = editor_display(view->ed);
    DisplayRow r;
    u32 cols = MIN(best, DMAP_MAX_LINE);
    if (!dmap_is_hidden(dm, best_row) &&
        dmap_row(dm, dmap_buffer_row_to_display(dm, best_row), scratch.arena, &r))
        cols = r.width;
    scratch_end(scratch);
    view->wide_key = key;
    view->wide_ed = view->ed;
    view->wide_tab = tab;
    view->wide_cols = cols;
    return cols;
}

static f64 clampd(f64 v, f64 lo, f64 hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static u32 digits_of(u32 n) {
    u32 d = 1;
    while (n >= 10) n /= 10, d++;
    return d;
}

// Scrolls just enough to bring the primary cursor into view.
static void reveal_cursor(EditorView *view) {
    DisplayMap *dm = editor_display(view->ed);
    DisplayPoint p = dmap_offset_to_point(dm, sel_head(editor_primary(view->ed)), BIAS_RIGHT);
    f64 lh = view->line_h;
    f64 margin = MIN((f64)g_look.vertical_scroll_margin * lh, floor(view->area.h / lh / 3) * lh);
    f64 y = eview_row_y(view, p.row);
    if (y < view->target_y + margin) view->target_y = y - margin;
    if (y + lh > view->target_y + view->area.h - margin)
        view->target_y = y + lh - view->area.h + margin;
    f64 x = (f64)p.col * view->cell_w;
    f64 visible = view->area.x + view->area.w - view->minimap.w - view->text_x - 3 * view->cell_w;
    f64 side = (f64)g_look.horizontal_scroll_margin * view->cell_w;
    if (x < view->target_x) view->target_x = x - side;
    if (x > view->target_x + visible) view->target_x = x - visible + side;
}

static u32 peek_row(const EditorView *view) {
    const Buffer *buf = editor_buffer(view->ed);
    return rope_offset_to_point(buf_text(buf), buf_anchor_offset(buf, view->peek_at)).row;
}

// The gap for an opened change: a line of buttons and the lines it replaced.
static void update_peek(EditorView *view) {
    GitPeek p;
    if (view->peek && !git_peek(view->od, peek_row(view), &p)) view->peek = false;
    if (!view->peek) {
        view->gap_at = view->gap_rows = 0;
        return;
    }
    u32 offset = buf_anchor_offset(editor_buffer(view->ed), view->peek_at);
    view->gap_at = dmap_offset_to_point(editor_display(view->ed), offset, BIAS_RIGHT).row;
    if (!p.waiting || !view->gap_rows) view->gap_rows = 1 + p.hunk.old_count;
    if (!view->peek_reveal) return;
    // Bring it into view, whole when it is short.
    view->peek_reveal = false;
    f64 y = gap_y(view);
    f64 h = MIN((f64)(view->gap_rows + p.hunk.count + 1) * view->line_h, view->area.h * 0.6);
    if (y + h > view->target_y + view->area.h) view->target_y = y + h - view->area.h;
    if (y < view->target_y) view->target_y = y - view->line_h;
}

// The display row the ghost rows are above.
static void update_ghost(EditorView *view) {
    view->ghost_at = 0;
    if (!view->ghost_rows) return;
    u32 offset = MIN(view->ghost_offset, rope_len(buf_text(editor_buffer(view->ed))));
    u32 row = dmap_offset_to_point(editor_display(view->ed), offset, BIAS_LEFT).row;
    view->ghost_at = view->ghost_above ? row : row + 1;
}

static void push_band(EditorView *view, u32 line, u32 conflict) {
    DisplayMap *dm = editor_display(view->ed);
    if (dmap_is_hidden(dm, line)) return;
    if (view->band_count == view->band_cap) {
        view->band_cap = MAX(view->band_cap * 2, 8);
        view->bands = realloc(view->bands, view->band_cap * sizeof *view->bands);
        ASSERT(view->bands);
    }
    view->bands[view->band_count++] =
        (ViewBand){dmap_buffer_row_to_display(dm, line), conflict, line};
}

// A band above the first line of each conflict that shows, and above each line that has code
// lenses, in display rows. Only for a file's own view: excerpts, the review and fields have
// none.
static void update_bands(EditorView *view) {
    view->band_count = 0;
    if (!view->od || view->od->multi || view->hooks || view->plain) return;
    u32 nconflicts = 0, nlenses = 0;
    const ConflictRegion *c = conflicts_of(view->od, &nconflicts);
    const u32 *lens = lspx_lens_lines(view->od, &nlenses);
    const Rope *rope = buf_text(editor_buffer(view->ed));
    // Both are in the order of the text; a line with both has its lenses above the conflict's
    // buttons.
    for (u32 i = 0, k = 0; i < nconflicts || k < nlenses;) {
        u32 line = i < nconflicts ? rope_offset_to_point(rope, c[i].whole.start).row : 0;
        if (k < nlenses && (i == nconflicts || lens[k] <= line))
            push_band(view, lens[k++], BAND_LENS);
        else
            push_band(view, line, i++);
    }
}

// The height in the text of the band at `index`: those of one row are one above the other.
static f64 band_y(const EditorView *view, u32 index) {
    u32 row = view->bands[index].row;
    u32 below = bands_before(view, row, true) - index;
    return eview_row_y(view, row) - (f64)below * view->line_h;
}

bool eview_lens_band_at(const EditorView *view, f32 y, u32 *line) {
    f64 at = (f64)(y - view->area.y) + view->scroll_y;
    for (u32 i = 0; i < view->band_count; i++) {
        if (view->bands[i].conflict != BAND_LENS) continue;
        f64 top = band_y(view, i);
        if (at < top || at >= top + view->line_h) continue;
        *line = view->bands[i].line;
        return true;
    }
    return false;
}

bool eview_lens_band_place(const EditorView *view, u32 line, f32 *x, f32 *y) {
    for (u32 i = 0; i < view->band_count; i++) {
        if (view->bands[i].conflict != BAND_LENS || view->bands[i].line != line) continue;
        *x = view->text_x + 2 * view->cell_w;
        *y = view->area.y + (f32)(band_y(view, i) - view->scroll_y + view->line_h * 0.5);
        return true;
    }
    return false;
}

// The code lenses of a line, in the band above it, from where the line's text starts.
static void draw_lens_band(const EditorView *view, Renderer *r, FontSet *fonts, const ViewBand *b,
                           f32 y, f32 baseline, f32 clip_l, f32 clip_r) {
    const char *lens = lspx_lens(view->od, b->line);
    if (!lens) return;
    const Rope *rope = buf_text(editor_buffer(view->ed));
    u32 start = rope_line_start(rope, b->line), end = rope_line_end(rope, b->line), at = start;
    char c;
    while (at < end && rope_read(rope, at, at + 1, &c) == 1 && (c == ' ' || c == '\t')) at++;
    u32 col = dmap_offset_to_point(editor_display(view->ed), at, BIAS_LEFT).col;
    f32 x = view->text_x - (f32)floor(view->scroll_x) + (f32)col * view->cell_w;
    draw_text(r, fonts, str_from_cstr(lens), x, y + baseline, g_theme.dim, clip_l, clip_r);
}

// The room left before a color of a stylesheet, as an inlay: two cells, where its square is
// drawn.
#define SWATCH_TEXT "  "
#define SWATCH_MAX 4096                           // colors of one file that get a square
#define SWATCH_MAX_BYTES MB(2)                    // a longer stylesheet gets none
#define BRACKETS_ON_SCREEN 2048                   // brackets colored by depth in one frame
#define MINIMAP_COLUMNS 90                        // of the text, shown in the minimap
#define MINIMAP_LINE_BYTES (MINIMAP_COLUMNS * 16) // of a line, read for those columns
#define MINIMAP_MAX_STYLED MB(1) // a minimap over more text than this is in one color
#define MINIMAP_MIN_WIDTH 6      // a view narrower than this many minimaps has none
#define DRAG_MINIMAP 5           // EditorView.drag while the pointer drags in the minimap

// Whether a language is a stylesheet, where colors are written as values.
static bool is_stylesheet(const Language *lang) {
    if (!lang) return false;
    Str name = language_name(lang);
    return str_eq(name, S("css")) || str_eq(name, S("scss")) || str_eq(name, S("less"));
}

// Leaves two cells before each color of a stylesheet, for its square: as inlays of their own,
// found again when the text changes. In a file of another language the colors are those its
// language server finds. Taken away when the setting says no, or nothing finds colors.
static void update_swatches(EditorView *view) {
    Buffer *buf = editor_buffer(view->ed);
    bool can = g_look.color_swatches && !view->plain && view->od && !view->od->multi &&
               view->od->doc->buf == buf && buf_len(buf) <= SWATCH_MAX_BYTES;
    bool own = can && view->syntax && is_stylesheet(syntax_language(view->syntax));
    usize version = 0;
    u32 found = can && !own ? MIN(lspx_colors(view->od, &version), SWATCH_MAX) : 0;
    bool want = own || found;
    usize edits = buf_text_edit_count(buf);
    if (want == view->swatches &&
        (!want || (edits == view->swatch_edits && version == view->swatch_version)))
        return;
    view->swatches = want;
    view->swatch_server = found > 0;
    view->swatch_edits = edits;
    view->swatch_version = version;
    DisplayMap *dm = editor_display(view->ed);
    view->swatch_count = 0;
    if (!want) {
        dmap_set_inlays_of(dm, DMAP_INLAYS_SWATCH, NULL, 0);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    u32 n = found;
    InlaySpec *inlays = arena_alloc_n(scratch.arena, InlaySpec, SWATCH_MAX);
    for (u32 i = 0; i < found; i++)
        inlays[i] = (InlaySpec){lspx_color_offset(view->od, i), S(SWATCH_TEXT)};
    if (own) {
        Str text = rope_to_str(buf_text(buf), scratch.arena);
        CssColor *colors = arena_alloc_n(scratch.arena, CssColor, SWATCH_MAX);
        n = css_colors_find(text, colors, SWATCH_MAX);
        for (u32 i = 0; i < n; i++) inlays[i] = (InlaySpec){colors[i].start, S(SWATCH_TEXT)};
    }
    dmap_set_inlays_of(dm, DMAP_INLAYS_SWATCH, inlays, n);
    view->swatch_count = n;
    scratch_end(scratch);
}

f32 eview_minimap_cell(f32 scale) {
    return MAX(1, roundf(scale));
}

bool eview_update(EditorView *view, f64 dt, FontMetrics m, RectF area, f32 scale, u64 now_ns) {
    Editor *ed = view->ed;
    const Rope *rope = buf_text(editor_buffer(ed));
    view->area = area;
    view->line_h = m.line_height;
    view->cell_w = m.space_width;
    f32 pad = roundf(10 * scale);
    u32 lines = rope_line_count(rope);
    if (view->od)
        for (usize i = 0; i < view->od->sources.len; i++)
            lines = MAX(lines, rope_line_count(buf_text(view->od->sources.items[i]->doc->buf)));
    view->gutter_w =
        roundf((f32)MAX(digits_of(lines), g_look.min_line_number_digits) * m.space_width + 2 * pad +
               m.space_width);
    if (!g_look.line_numbers) view->gutter_w = roundf(pad * 1.6f); // room for the change marks
    if (view->plain) view->gutter_w = 0;
    view->blame_w = 0;
    if (g_look.blame_gutter && g_look.line_numbers && !view->plain && view->od &&
        git_blame_shown(view->od)) {
        view->blame_w = roundf((f32)(GIT_BLAME_COLUMNS + 2) * m.space_width);
        view->gutter_w += view->blame_w;
    }
    view->text_x = area.x + view->gutter_w + pad;
    // The minimap: a strip left of the scroll bar, one point a column and two a row, in a view
    // of a file wide enough to spare it.
    f32 map_w = roundf(MINIMAP_COLUMNS * scale), bar_w = roundf(14 * scale);
    bool has_map = g_look.minimap && view->minimap_fonts && !view->plain &&
                   !(view->od && view->od->multi) && area.w >= MINIMAP_MIN_WIDTH * map_w;
    view->minimap =
        has_map ? (RectF){area.x + area.w - bar_w - map_w, area.y, map_w, area.h} : (RectF){0};
    view->minimap_line = roundf(2 * scale);

    f32 text_w = area.x + area.w - view->text_x - roundf(14 * scale) - view->minimap.w;
    u32 cols = text_w > 0 ? (u32)(text_w / view->cell_w) : 8;
    dmap_set_wrap_width(editor_display(ed), view->wrap ? cols : 0);
    editor_set_page_rows(ed, (u32)MAX(1, area.h / view->line_h - 2));

    // Dragging past the top or bottom edge keeps scrolling and selecting.
    bool moving = false;
    if (view->drag && view->drag != DRAG_MINIMAP) {
        f32 over = view->drag_y < area.y            ? view->drag_y - area.y
                   : view->drag_y > area.y + area.h ? view->drag_y - (area.y + area.h)
                                                    : 0;
        if (over != 0) {
            eview_scroll_by(view, 0, (f64)over * dt * 20, false);
            eview_mouse_drag(view, view->drag_x, view->drag_y);
            moving = true;
        }
    }

    update_swatches(view);
    update_ghost(view);
    update_bands(view);
    update_peek(view);
    if (editor_revision(ed) != view->seen_revision) {
        view->seen_revision = editor_revision(ed);
        view->blink_epoch_ns = now_ns;
        if (!view->drag) reveal_cursor(view);
    }

    f64 max_y = eview_max_scroll(view);
    // Sideways only as far as the longest line needs, and the cursor: an
    // inlay can put it past the end of what was measured.
    f64 max_x = 0;
    if (!view->wrap) {
        DisplayMap *dm = editor_display(ed);
        u32 wide = widest_cols(view);
        wide = MAX(wide, dmap_offset_to_point(dm, sel_head(editor_primary(ed)), BIAS_RIGHT).col);
        f64 room = (f64)(area.x + area.w - view->minimap.w - view->text_x);
        max_x = MAX(0, (f64)(wide + 8) * view->cell_w - room);
    }
    view->target_y = clampd(view->target_y, 0, max_y);
    view->target_x = clampd(view->target_x, 0, max_x);
    view->scroll_y = clampd(view->scroll_y, 0, max_y);
    view->scroll_x = clampd(view->scroll_x, 0, max_x);
    view->max_x = max_x;
    // Exponential ease-out, independent of the frame rate.
    f64 k = 1.0 - exp(-dt * 24.0);
    f64 dx = view->target_x - view->scroll_x, dy = view->target_y - view->scroll_y;
    if (fabs(dx) > 0.5 || fabs(dy) > 0.5) {
        view->scroll_x += dx * k;
        view->scroll_y += dy * k;
        moving = true;
    } else {
        view->scroll_x = view->target_x;
        view->scroll_y = view->target_y;
    }
    return moving;
}

// --- drawing ------------------------------------------------------------------

// Column of a buffer offset on a row (the row's width when it is past the end).
static u32 col_of(const DisplayRow *row, u32 offset) {
    for (u32 i = 0; i < row->count; i++)
        if (row->clusters[i].offset >= offset) return row->clusters[i].col;
    return row->width;
}

// Columns covered on a row by the buffer range [start, end). A range that
// continues past the end of the line also covers the cell of its newline.
static bool row_span(const DisplayRow *row, u32 start, u32 end, u32 *c0, u32 *c1) {
    u32 row_end = row->end + (row->line_end ? 1 : 0);
    if (end <= row->start || start >= row_end) return false;
    *c0 = start <= row->start ? 0 : col_of(row, start);
    *c1 = end > row->end ? row->width + (row->line_end ? 1 : 0) : col_of(row, end);
    return *c1 > *c0;
}

typedef struct RowGeometry {
    f32 x0; // x of column 0
    f32 y;  // top of the row
    f32 baseline;
    f32 cell_w, line_h;
    f32 clip_l, clip_r;
} RowGeometry;

static f32 col_x(const RowGeometry *g, u32 col) {
    return roundf(g->x0 + (f32)col * g->cell_w);
}

static void fill_span(Renderer *r, const RowGeometry *g, u32 c0, u32 c1, Color color) {
    f32 x0 = MAX(col_x(g, c0), g->clip_l), x1 = MIN(col_x(g, c1), g->clip_r);
    if (x1 > x0) gfx_rect(r, (RectF){x0, g->y, x1 - x0, g->line_h}, color);
}

// Syntax styles for a range of the buffer, one per byte.
typedef struct Styles {
    const u8 *bytes;
    u32 start, end;
} Styles;

static u8 style_at(const Styles *st, u32 offset) {
    return st && offset >= st->start && offset < st->end ? st->bytes[offset - st->start] : 0;
}

// Draws the clusters of a row on the cell grid. Runs of plain ASCII in one
// style are shaped and drawn together; everything else goes cluster by
// cluster so wide characters and fallback fonts stay aligned to their cells.
// What paints parts of a row beside its syntax: brackets by depth, squares of color.
typedef struct RowPaint {
    const SyntaxBracket *brackets; // in the order of the text; NULL for none
    u32 bracket_count;
    const Rope *swatch_text;   // the text the colors are read from; NULL: no squares
    const OpenDoc *swatch_doc; // the document whose language server says the colors, or NULL
    f32 scale;
} RowPaint;

// The color of a bracket by its depth, when the cluster is one the syntax tree knows.
static bool bracket_color(const RowPaint *p, const DisplayCluster *c, Color *out) {
    if (!p || !p->bracket_count || c->kind != CLUSTER_TEXT || c->text.len != 1 ||
        !strchr("()[]{}", c->text.ptr[0]))
        return false;
    u32 lo = 0, hi = p->bracket_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (p->brackets[mid].offset < c->offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == p->bracket_count || p->brackets[lo].offset != c->offset) return false;
    *out = theme_remote(p->brackets[lo].depth);
    return true;
}

// The square of a color, in the two cells left before where it is written.
static void draw_swatch(Renderer *r, const RowPaint *p, const DisplayCluster *c,
                        const RowGeometry *g) {
    Color fill;
    if (p->swatch_doc) {
        if (!lspx_color_at(p->swatch_doc, c->offset, &fill)) return;
    } else {
        char text[48];
        u32 len = rope_len(p->swatch_text);
        u32 n =
            rope_read(p->swatch_text, MIN(c->offset, len), MIN(c->offset + sizeof text, len), text);
        CssColor color;
        if (!css_color_parse((Str){text, n}, &color)) return;
        fill = (Color){color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f};
    }
    f32 side = roundf(MIN(g->cell_w * 1.5f, g->line_h * 0.62f));
    RectF box = {col_x(g, c->col) + roundf((2 * g->cell_w - side) * 0.5f),
                 g->y + roundf((g->line_h - side) * 0.5f), side, side};
    if (box.x < g->clip_l || box.x + side > g->clip_r) return;
    gfx_rect_styled(r, box, fill, roundf(UI_RADIUS_MARK * p->scale), MAX(1, roundf(p->scale)),
                    g_theme.gutter_line);
}

static void draw_row_text(Renderer *r, FontSet *fonts, const DisplayRow *row, const RowGeometry *g,
                          const Styles *styles, const RowPaint *paint) {
    u32 i = 0;
    while (i < row->count) {
        const DisplayCluster *c = &row->clusters[i];
        f32 x = col_x(g, c->col);
        if (x > g->clip_r) break;
        if (c->kind == CLUSTER_TAB) {
            i++;
            continue;
        }
        // The two blank cells left before a color: its square goes over the pair.
        if (c->kind == CLUSTER_INLAY && paint && paint->swatch_text && str_eq(c->text, S(" ")) &&
            i + 1 < row->count && row->clusters[i + 1].kind == CLUSTER_INLAY &&
            row->clusters[i + 1].offset == c->offset && str_eq(row->clusters[i + 1].text, S(" ")) &&
            !(i > 0 && row->clusters[i - 1].kind == CLUSTER_INLAY &&
              row->clusters[i - 1].offset == c->offset)) {
            draw_swatch(r, paint, c, g);
            i += 2;
            continue;
        }
        u32 j = i + 1;
        u8 style = c->kind == CLUSTER_TEXT ? style_at(styles, c->offset) : 0;
        Color by_depth, other;
        bool bracket = bracket_color(paint, c, &by_depth);
        if (c->kind == CLUSTER_TEXT && c->text.len == 1 && !bracket) {
            while (j < row->count && row->clusters[j].kind == CLUSTER_TEXT &&
                   row->clusters[j].text.len == 1 &&
                   row->clusters[j].text.ptr == c->text.ptr + (j - i) &&
                   style_at(styles, row->clusters[j].offset) == style &&
                   !bracket_color(paint, &row->clusters[j], &other))
                j++;
        }
        Str run = {c->text.ptr, c->kind == CLUSTER_TEXT && c->text.len == 1 ? j - i : c->text.len};
        Color color = c->kind == CLUSTER_INLAY ? g_theme.inlay
                      : bracket                ? by_depth
                                               : theme_syntax(style);
        if (col_x(g, row->clusters[j - 1].col + row->clusters[j - 1].width) >= g->clip_l)
            draw_text_styled(r, fonts, run, x, g->baseline, color, g->clip_l - 64, g->clip_r,
                             theme_font_style(style));
        i = j;
    }
}

static bool is_blank(const DisplayCluster *c) {
    return c->kind == CLUSTER_TAB ||
           (c->kind == CLUSTER_TEXT && c->text.len == 1 && c->text.ptr[0] == ' ');
}

static bool in_ranges(const SelRange *ranges, u32 n, u32 offset) {
    for (u32 i = 0; i < n; i++)
        if (offset >= ranges[i].start && offset < ranges[i].end) return true;
    return false;
}

// Marks for the blank characters of a row, as g_look.show_whitespace asks: a
// dot for a space, an arrow for a tab, ¬ where a line ends. `sels` are the
// selections, for WHITESPACE_SELECTION; `text_len` keeps the last line, which
// has no newline, from getting a mark.
static void draw_whitespace(Renderer *r, FontSet *fonts, const DisplayRow *row,
                            const RowGeometry *g, const SelRange *sels, u32 nsels, u32 text_len) {
    u8 mode = g_look.show_whitespace;
    Color color = g_theme.whitespace;
    // What lies before the first character of a line leads, after the last trails.
    i32 first = -1, last = -1;
    for (u32 i = 0; i < row->count; i++) {
        if (row->clusters[i].kind == CLUSTER_INLAY || is_blank(&row->clusters[i])) continue;
        if (first < 0) first = (i32)i;
        last = (i32)i;
    }
    for (u32 i = 0; i < row->count; i++) {
        const DisplayCluster *c = &row->clusters[i];
        if (!is_blank(c)) continue;
        f32 x = col_x(g, c->col);
        if (x > g->clip_r) break;
        if (x + g->cell_w * c->width < g->clip_l) continue;
        bool tab = c->kind == CLUSTER_TAB, show = true;
        bool trailing = row->line_end && (i32)i > last;
        if (mode == WHITESPACE_SELECTION) {
            show = in_ranges(sels, nsels, c->offset);
        } else if (mode == WHITESPACE_TRAILING) {
            show = trailing;
        } else if (mode == WHITESPACE_BOUNDARY) {
            bool leading = row->segment == 0 && (first < 0 || (i32)i < first);
            bool run = (i > 0 && is_blank(&row->clusters[i - 1])) ||
                       (i + 1 < row->count && is_blank(&row->clusters[i + 1]));
            show = tab || leading || trailing || run;
        }
        if (show)
            draw_text(r, fonts, tab ? S("→") : S("·"), x, g->baseline, color, g->clip_l, g->clip_r);
    }
    if (row->line_end && row->end < text_len &&
        (mode == WHITESPACE_ALL ||
         (mode == WHITESPACE_SELECTION && in_ranges(sels, nsels, row->end))))
        draw_text(r, fonts, S("¬"), col_x(g, row->width), g->baseline, color, g->clip_l, g->clip_r);
}

typedef struct Span {
    u32 start, end;
    Color color;
} Span;

typedef struct Caret {
    u32 offset;
    Color color;
} Caret;

typedef Array(Span) Spans;
typedef Array(Caret) Carets;

static Color severity_color(LspSeverity s) {
    return s == LSP_ERROR     ? g_theme.diagnostic_error
           : s == LSP_WARNING ? g_theme.diagnostic_warning
           : s == LSP_INFO    ? g_theme.diagnostic_info
                              : g_theme.diagnostic_hint;
}

// Paints the language server's colors over the grammar's, keywords excepted.
static void paint_tokens(const EditorView *view, u32 start, u32 end, u8 *styles) {
    lsp_paint_tokens(view->tokens, view->token_count, start, end, styles);
}

// The document and line a row of the view shows: its own, or for excerpts the
// one they come from. False on a header.
static bool row_source(const EditorView *view, const DisplayRow *row, OpenDoc **od, u32 *line,
                       ExcerptKind *kind) {
    *od = view->od;
    *line = row->buffer_row;
    *kind = EXCERPT_TEXT;
    if (!view->od || !view->od->multi) return true;
    Excerpt ex;
    u32 at;
    if (!multi_to_source(view->od->multi, row->start, &ex, &at)) return false;
    *od = ex.owner;
    *kind = ex.kind;
    *line = rope_offset_to_point(buf_text(ex.source), at).row;
    return true;
}

// The left edge of the blame column: a bar beside every row, the rows a line wraps to
// included, colored by how long ago its line was written.
static void draw_blame_age(const EditorView *view, Renderer *r, const DisplayRow *row, f32 y,
                           f32 height, f32 scale) {
    const Color colors[] = {g_theme.blame_day, g_theme.blame_week, g_theme.blame_month,
                            g_theme.blame_year, g_theme.blame_older};
    GitAge age;
    if (!git_blame_age(view->od, row->buffer_row, &age)) return;
    f32 x = view->area.x + view->gutter_w - view->blame_w;
    gfx_rect(r, (RectF){x, y, roundf(3 * scale), height}, colors[age]);
}

// Colors and diagnostics of excerpts come from the documents they show.
static void excerpt_styles(EditorView *view, u32 start, u32 end, u8 *bytes, Arena *arena,
                           LspDiagnostic **diags, u32 *ndiags) {
    const MultiBuffer *m = view->od->multi;
    Array(LspDiagnostic) all = {0};
    memset(bytes, 0, end - start);
    i32 first = multi_excerpt_at(m, start);
    for (u32 i = first < 0 ? 0 : (u32)first; i < multi_count(m); i++) {
        Excerpt ex = multi_excerpt(m, i);
        if (ex.start >= end) break;
        OpenDoc *od = ex.owner;
        u32 a = MAX(ex.start, start), b = MIN(ex.end, end);
        if ((ex.kind == EXCERPT_DELETED && !ex.source_text) || ex.kind == EXCERPT_SPACE || a >= b)
            continue;
        u32 from = ex.source_start + (a - ex.start), to = MIN(from + (b - a), buf_len(ex.source));
        if (!od->syntax) {
            od->want_syntax = true;
        } else if (to > from) {
            syntax_highlight(od->syntax, from, to, bytes + (a - start));
            EditorView src = {.tokens = od->tokens, .token_count = od->token_count};
            paint_tokens(&src, from, to, bytes + (a - start));
        }
        LspDiagnostic *d;
        u32 n = app_diagnostics(view->app, od, od->lsp, arena, &d);
        for (u32 k = 0; k < n; k++) {
            if (d[k].start < ex.source_start || d[k].start > ex.source_start + (ex.end - ex.start))
                continue;
            d[k].end = MIN(d[k].end - ex.source_start + ex.start, ex.end);
            d[k].start = d[k].start - ex.source_start + ex.start;
            array_push(&all, d[k]);
        }
    }
    *ndiags = (u32)all.len;
    *diags = arena_alloc_n(arena, LspDiagnostic, all.len + 1);
    if (all.len) memcpy(*diags, all.items, all.len * sizeof(LspDiagnostic));
    array_free(&all);
}

static void draw_header(EditorView *view, Renderer *r, FontSet *fonts, const DisplayRow *row, f32 y,
                        f32 scale) {
    const MultiBuffer *m = view->od->multi;
    FontMetrics fm = fontset_metrics(fonts);
    if (!multi_count(m)) return;
    Excerpt ex = multi_excerpt(m, (u32)MAX(multi_excerpt_at(m, row->start), 0));
    RectF area = view->area;
    if (row->start + 1 != ex.start) return; // the blank line above
    OpenDoc *od = ex.owner;
    if (ex.gap == GAP_PART) {
        gfx_rect(r,
                 (RectF){area.x, y + roundf(fm.line_height * 0.5f), area.w, MAX(1, roundf(scale))},
                 g_theme.panel_border);
        return;
    }
    gfx_rect(r, (RectF){area.x, y, area.w, fm.line_height}, g_theme.panel);
    // Relative to the project when the file is in it; a file elsewhere (a definition in a
    // system header) may be shorter than the project's own path, and is named whole.
    const char *shown = od->path ? od->path : "";
    u32 skip = view->path_skip;
    if (skip && strlen(shown) > skip && shown[skip - 1] == '/') shown += skip;
    f32 x = draw_text(r, fonts, str_from_cstr(shown), area.x + roundf(10 * scale), y + fm.baseline,
                      g_theme.text, area.x, area.x + area.w);
    if (doc_is_dirty(od->doc))
        draw_text(r, fonts, S("  *"), x, y + fm.baseline, g_theme.warn, area.x, area.x + area.w);
}

// An opened change, in the gap above its lines: buttons, then the lines that
// were there before.
static void draw_peek(EditorView *view, Renderer *r, FontSet *fonts, const GitPeek *p,
                      const RowGeometry *g, f32 y) {
    App *app = view->app;
    // The buttons in the interface's font: they are controls, not a line of the file.
    FontSet *ui = app->win->ui_fonts;
    FontMetrics m = fontset_metrics(fonts);
    RectF area = view->area;
    // The buttons stop where the minimap begins.
    f32 lh = m.line_height, right = view->minimap.w > 0 ? view->minimap.x : area.x + area.w;
    // The editor's own background with a hairline above, what changed
    // at the left in red and green, the buttons at the right.
    f32 one = ui_hair(app);
    gfx_rect(r, (RectF){area.x, y, area.w, lh}, g_theme.background);
    gfx_rect(r, (RectF){area.x, y, area.w, one}, g_theme.panel_border);
    char removed[16], added[16];
    snprintf(removed, sizeof removed, "-%u", p->hunk.old_count);
    snprintf(added, sizeof added, "+%u", p->hunk.count);
    f32 base = ui_text_base(ui, y, lh);
    f32 x =
        draw_text(r, ui, str_from_cstr(removed), view->text_x, base, g_theme.bad, area.x, right);
    x = draw_text(r, ui, str_from_cstr(added), x + px(app, UI_GAP), base, g_theme.good, area.x,
                  right);
    f32 bh = lh - px(app, 4), by = y + roundf((lh - bh) * 0.5f), pad = px(app, UI_GAP);
    if (p->hunk.staged) {
        RectF badge = {x + px(app, UI_PAD), by, ui_badge_width(app, S("staged")), bh};
        ui_badge(app, badge, S("staged"), g_theme.good, true);
    }
    // Right to left: close, revert, stage. None has a frame: each is lit under the pointer.
    f32 bx = right - px(app, UI_CARD_PAD);
    view->peek_buttons[2] = (RectF){bx - bh, y, bh, lh};
    bx -= bh;
    {
        RectF c = view->peek_buttons[2];
        bool hot = rect_contains(c, view->pointer_x, view->pointer_y);
        if (hot)
            gfx_rect_styled(r, (RectF){c.x, by, c.w, bh}, g_theme.line_highlight,
                            px(app, UI_RADIUS), 0, g_theme.line_highlight);
        // The cross, drawn: the same at every size, whatever the font.
        Color ink = hot ? g_theme.text : g_theme.dim;
        f32 cx = roundf(c.x + c.w * 0.5f), cy = roundf(c.y + c.h * 0.5f), d = px(app, 4);
        for (i32 i = -4; i <= 4; i++) {
            f32 o = d * (f32)i / 4.0f;
            gfx_rect(r, (RectF){roundf(cx + o), roundf(cy + o), one, one}, ink);
            gfx_rect(r, (RectF){roundf(cx + o), roundf(cy - o), one, one}, ink);
        }
    }
    // Apart from the two choices: closing does nothing to the change.
    gfx_rect(r, (RectF){bx - pad - one, by, one, bh}, g_theme.panel_border);
    bx -= 2 * pad + one;
    // Each choice after a square in the color of the lines it keeps, as above a conflict: the
    // new ones for staging, the ones that were there for reverting.
    Str labels[2] = {p->hunk.staged ? S("Unstage") : S("Stage"), S("Revert")};
    Color marks[2] = {g_theme.good, g_theme.bad};
    f32 square = px(app, 8);
    for (int i = 1; i >= 0; i--) {
        f32 w = pad + square + pad + ceilf(text_width(ui, labels[i])) + pad;
        RectF b = {bx - w, by, w, bh};
        view->peek_buttons[i] = (RectF){b.x, y, b.w, lh};
        if (rect_contains(view->peek_buttons[i], view->pointer_x, view->pointer_y))
            gfx_rect_styled(r, b, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                            g_theme.line_highlight);
        RectF mark = {b.x + pad, by + roundf((bh - square) * 0.5f), square, square};
        gfx_rect_styled(r, mark, marks[i], px(app, UI_RADIUS_MARK), 0, marks[i]);
        draw_text(r, ui, labels[i], mark.x + square + pad, base, g_theme.text, area.x, right);
        bx -= w + px(app, 2);
    }
    gfx_rect(r, (RectF){area.x, y + lh, area.w, lh * (f32)(view->gap_rows - 1)},
             color_alpha(g_theme.bad, 0.14f));
    Str rest = p->old;
    for (u32 i = 1; i < view->gap_rows && rest.len; i++) {
        usize n = MIN(str_find_char(rest, '\n'), rest.len);
        Str line = str_sub(rest, 0, n);
        rest = str_sub(rest, MIN(n + 1, rest.len), rest.len);
        f32 top = y + (f32)i * lh;
        if (top + lh < area.y) continue;
        if (top > area.y + area.h) break;
        // Tabs become spaces; very long lines are cut.
        ByteBuf out = {0};
        u32 col = 0, tab = MAX(view->tab_width, 1);
        for (usize k = 0; k < line.len && out.len < 2000; k++) {
            u8 c = (u8)line.ptr[k];
            u32 spaces = c == '\t' ? tab - col % tab : 0;
            for (u32 j = 0; j < spaces; j++) array_push(&out, ' ');
            if (!spaces) array_push(&out, c);
            col += spaces ? spaces : (c & 0xC0) != 0x80;
        }
        while (out.len && !utf8_valid((Str){(char *)out.items, out.len})) out.len--;
        draw_text(r, fonts, (Str){(char *)out.items, out.len}, g->x0, top + m.baseline,
                  g_theme.text, g->clip_l, g->clip_r);
        array_free(&out);
    }
}

#define STICKY_MAX 5

// The headers of the outline items around the first row not covered by them: as many sticky
// lines as there are such items (at most STICKY_MAX), worked out again until that settles.
static u32 sticky_items(EditorView *view, const Outline *o, const DisplayRow *drows, u32 nrows,
                        u32 first, f64 scroll, f32 line_h, u32 *out) {
    const Rope *rope = buf_text(editor_buffer(view->ed));
    u32 shown = 0;
    for (int pass = 0; pass < STICKY_MAX + 1; pass++) {
        u32 k = 0;
        while (k < nrows && eview_row_y(view, first + k) - scroll < (f64)shown * line_h) k++;
        if (k >= nrows) break;
        u32 probe = drows[k].buffer_row;
        u32 around[32], n = 0;
        u32 c = outline_enclosing(o->items, o->len, rope_line_start(rope, probe), around, 32);
        // Only headers that have scrolled away; the outermost first.
        for (u32 i = 0; i < c && n < STICKY_MAX; i++)
            if (o->items[around[i]].row < probe) around[n++] = around[i];
        memcpy(out, around, n * sizeof *out);
        if (n == shown) break;
        shown = n;
    }
    return shown;
}

static void draw_sticky(EditorView *view, Renderer *r, FontSet *fonts, const Outline *o,
                        const u32 *items, u32 n, RowGeometry g, RectF area, f32 scale,
                        Arena *arena) {
    DisplayMap *dm = editor_display(view->ed);
    Buffer *buf = editor_buffer(view->ed);
    FontMetrics m = fontset_metrics(fonts);
    f32 pad = roundf(10 * scale);
    gfx_clip(r, &area);
    for (u32 i = 0; i < n; i++) {
        const OutlineItem *it = &o->items[items[i]];
        g.y = area.y + (f32)i * g.line_h;
        g.baseline = g.y + m.baseline;
        gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h}, g_theme.background);
        if (!view->plain)
            gfx_rect(r, (RectF){area.x, g.y, view->gutter_w, g.line_h}, g_theme.gutter_background);
        if (g_look.line_numbers && !view->plain) {
            char number[16];
            int len = snprintf(number, sizeof number, "%u", it->row + 1);
            draw_text(r, fonts, (Str){number, (usize)len},
                      area.x + view->gutter_w - view->blame_w - pad - (f32)len * m.space_width,
                      g.baseline, g_theme.line_number, area.x, area.x + view->gutter_w);
        }
        DisplayRow row;
        if (!dmap_row(dm, dmap_buffer_row_to_display(dm, it->row), arena, &row)) continue;
        u32 end = MIN(row.end, buf_len(buf));
        Styles st = {NULL, row.start, row.start};
        if (view->syntax && end > row.start) {
            u8 *bytes = arena_push_zero(arena, end - row.start + 1, 1);
            syntax_highlight(view->syntax, row.start, end, bytes);
            st = (Styles){bytes, row.start, end};
        }
        RectF text_clip = {g.clip_l, g.y, g.clip_r - g.clip_l, g.line_h};
        gfx_clip(r, &text_clip);
        draw_row_text(r, fonts, &row, &g, &st, NULL);
        gfx_clip(r, &area);
        view->sticky_offsets[i] = it->offset;
    }
    f32 line = MAX(1, roundf(scale));
    gfx_rect(r, (RectF){area.x, area.y + (f32)n * g.line_h - line, area.w, line},
             g_theme.gutter_line);
    view->sticky_count = n;
    view->sticky_h = (f32)n * g.line_h;
}

// The y in the view of where a line of the buffer starts, counting the rows above it.
static f64 line_y(EditorView *view, const Rope *rope, u32 line) {
    u32 lines = rope_line_count(rope);
    u32 offset = line < lines ? rope_line_start(rope, line) : rope_len(rope);
    u32 row = dmap_offset_to_point(editor_display(view->ed), offset, BIAS_RIGHT).row;
    return eview_row_y(view, row);
}

usize eview_scrollbar_git(EditorView *view, GitScrollMark *out, usize max) {
    usize count, n = 0;
    const GitHunk *hunks = view->od && !view->od->multi ? git_hunks_of(view->od, &count) : NULL;
    f64 total = eview_max_scroll(view) + view->area.h;
    if (!hunks || eview_max_scroll(view) <= 0 || total <= 0) return 0;
    const Rope *rope = buf_text(editor_buffer(view->ed));
    for (usize i = 0; i < count && n < max; i++) {
        GitHunk h = hunks[i];
        f64 top = line_y(view, rope, h.row);
        f64 bottom = h.count ? line_y(view, rope, h.row + h.count) : top;
        out[n++] = (GitScrollMark){h.count == 0  ? GIT_REMOVED
                                   : h.old_count ? GIT_CHANGED
                                                 : GIT_ADDED,
                                   h.staged, (f32)(top / total), (f32)((bottom - top) / total)};
    }
    return n;
}

// What changed since the last commit, as marks on the scroll bar's track under the thumb.
// Staged changes are fainter, as in the gutter. They stay when the bar fades: where a file was
// changed is worth seeing without scrolling it.
static void draw_scrollbar_git(EditorView *view, Renderer *r, RectF track, f32 scale) {
    ArenaMark scratch = scratch_begin(NULL);
    usize max = 4096;
    GitScrollMark *marks = arena_alloc_n(scratch.arena, GitScrollMark, max);
    usize n = eview_scrollbar_git(view, marks, max);
    view->git_marks = n;
    f32 least = MAX(2, roundf(2 * scale));
    for (usize i = 0; i < n; i++) {
        GitScrollMark m = marks[i];
        Color c = m.kind == GIT_ADDED     ? g_theme.git_added
                  : m.kind == GIT_CHANGED ? g_theme.git_modified
                                          : g_theme.git_deleted;
        if (m.staged) c = color_alpha(c, 0.4f);
        f32 top = track.y + m.top * track.h;
        f32 height = MAX(m.height * track.h, least);
        // A removal has no lines of its own: a thin mark centred on where they were.
        if (m.kind == GIT_REMOVED) top -= height * 0.5f;
        top = CLAMP(top, track.y, track.y + track.h - height);
        gfx_rect(r, (RectF){track.x, roundf(top), track.w, roundf(height)}, c);
    }
    scratch_end(scratch);
}

// How many lines of the minimap fit in its strip, and how many rows the view shows.
static u32 minimap_fit(const EditorView *view) {
    return (u32)(view->minimap.h / MAX(view->minimap_line, 1));
}

static u32 rows_on_screen(const EditorView *view) {
    return (u32)MAX(view->area.h / MAX(view->line_h, 1), 1);
}

// The first row the minimap shows now.
static u32 minimap_first(EditorView *view) {
    f64 max = eview_max_scroll(view);
    return minimap_first_row(dmap_row_count(editor_display(view->ed)), minimap_fit(view),
                             max > 0 ? view->scroll_y / max : 0);
}

// The band of the minimap over the rows on screen.
static RectF minimap_band(EditorView *view) {
    RectF strip = view->minimap;
    f32 top = (f32)eview_row_at(view, view->scroll_y, NULL) - (f32)minimap_first(view);
    return (RectF){strip.x, strip.y + top * view->minimap_line, strip.w,
                   (f32)rows_on_screen(view) * view->minimap_line};
}

bool eview_minimap(EditorView *view, u32 *rows, u32 *first, u32 *last, u32 *top, u32 *bottom) {
    if (view->minimap.w <= 0) return false;
    u32 n = dmap_row_count(editor_display(view->ed));
    u32 from = minimap_first(view);
    u32 on_top = eview_row_at(view, view->scroll_y, NULL);
    *rows = n;
    *first = from + 1;
    *last = MIN(from + minimap_fit(view), n);
    *top = on_top + 1;
    *bottom = MIN(on_top + rows_on_screen(view), n);
    return true;
}

// The glyph of a character of the minimap. Those of ASCII, nearly all of them, are found once
// for each drawing.
static AtlasGlyph minimap_glyph(FontSet *fonts, Str text, AtlasGlyph *ascii, bool *known) {
    u8 ch = (u8)text.ptr[0];
    bool plain = text.len == 1 && ch < 128;
    if (plain && known[ch]) return ascii[ch];
    const ShapedLine *line = fontset_shape(fonts, text);
    AtlasGlyph g = {0};
    if (line->count) g = fontset_glyph(fonts, line->glyphs[0].font, line->glyphs[0].glyph_id, 0);
    if (plain) ascii[ch] = g, known[ch] = true;
    return g;
}

// The whole text in small letters, each row in the colors of its syntax, the rows on screen
// under a lighter band.
static void draw_minimap(EditorView *view, Renderer *r, f32 scale) {
    RectF strip = view->minimap;
    DisplayMap *dm = editor_display(view->ed);
    Buffer *buf = editor_buffer(view->ed);
    u32 rows = dmap_row_count(dm), fit = minimap_fit(view);
    u32 first = minimap_first(view);
    u32 last = MIN(first + fit, rows);
    f32 line = view->minimap_line, cell = eview_minimap_cell(scale);
    gfx_clip(r, &strip);
    gfx_rect(r, strip, g_theme.background);
    gfx_rect(r, (RectF){strip.x, strip.y, MAX(1, roundf(scale)), strip.h}, g_theme.gutter_line);
    gfx_rect(r, minimap_band(view), color_alpha(g_theme.scrollbar, 0.35f));
    ArenaMark scratch = scratch_begin(NULL);
    DisplayRow *drows = arena_alloc_n(scratch.arena, DisplayRow, MAX(last - first, 1));
    u32 n = dmap_row_starts(dm, first, last - first, MINIMAP_LINE_BYTES, scratch.arena, drows);
    // The colors of what is shown, as in the text.
    Styles styles = {0};
    u32 from = n ? drows[0].start : 0, to = n ? MIN(drows[n - 1].end + 1, buf_len(buf)) : 0;
    if (view->syntax && to > from && to - from <= MINIMAP_MAX_STYLED) {
        u8 *bytes = arena_push_zero(scratch.arena, (usize)to - from + 1, 1);
        syntax_highlight(view->syntax, from, to, bytes);
        styles = (Styles){bytes, from, to};
    }
    AtlasGlyph ascii[128];
    bool known[128] = {0};
    f32 left = strip.x + roundf(3 * scale);
    for (u32 k = 0; k < n; k++) {
        const DisplayRow *row = &drows[k];
        f32 baseline = strip.y + (f32)k * line + roundf(line * 0.75f);
        for (u32 i = 0; i < row->count && row->clusters[i].col < MINIMAP_COLUMNS; i++) {
            const DisplayCluster *c = &row->clusters[i];
            if (is_blank(c) || c->kind == CLUSTER_INLAY) continue;
            AtlasGlyph g = minimap_glyph(view->minimap_fonts, c->text, ascii, known);
            if (!g.w) continue;
            gfx_glyph(r, left + (f32)c->col * cell + (f32)g.left, baseline - (f32)g.top, (f32)g.w,
                      (f32)g.h, (f32)g.x, (f32)g.y, theme_syntax(style_at(&styles, c->offset)),
                      g.color);
        }
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
}

// A press in the minimap takes the band over the rows on screen, to be dragged. Outside the
// band, the row under the pointer first goes to the middle of the view.
static void minimap_press(EditorView *view, f32 y) {
    f64 max = eview_max_scroll(view);
    RectF band = minimap_band(view);
    if (y < band.y || y >= band.y + band.h) {
        u32 rows = dmap_row_count(editor_display(view->ed));
        u32 row =
            minimap_row_at(minimap_first(view), rows, y - view->minimap.y, view->minimap_line);
        f64 to = eview_row_y(view, minimap_top_for(row, rows_on_screen(view), rows));
        view->scroll_y = clampd(to, 0, max);
    }
    view->target_y = view->scroll_y;
    view->minimap_grab_y = y;
    view->minimap_grab_scrolled = max > 0 ? view->scroll_y / max : 0;
    view->drag = DRAG_MINIMAP;
}

// The band follows the pointer, and the text the band.
static void minimap_drag(EditorView *view, f32 y) {
    f64 max = eview_max_scroll(view);
    // Where the band is with the text at its bottom; with the text at its top it is at 0.
    u32 rows = dmap_row_count(editor_display(view->ed));
    f32 end =
        (f32)eview_row_at(view, max, NULL) - (f32)minimap_first_row(rows, minimap_fit(view), 1);
    f64 to = minimap_dragged(view->minimap_grab_scrolled, y - view->minimap_grab_y,
                             end * view->minimap_line);
    view->target_y = view->scroll_y = to * max;
}

usize eview_scrollbar_marks(EditorView *view, ScrollMark *out, usize max) {
    f64 total = eview_max_scroll(view) + view->area.h;
    if (eview_max_scroll(view) <= 0 || total <= 0 || (view->od && view->od->multi)) return 0;
    Editor *ed = view->ed;
    const Rope *rope = buf_text(editor_buffer(ed));
    usize n = 0;
    ArenaMark scratch = scratch_begin(NULL);
    if (g_look.scrollbar_search_results && editor_find_count(ed) > 0) {
        u32 cap = (u32)MIN(max, 1024);
        SelRange *found = arena_alloc_n(scratch.arena, SelRange, MAX(cap, 1));
        u32 count = editor_find_in_range(ed, 0, rope_len(rope), found, cap);
        for (u32 i = 0; i < count && n < max; i++) {
            f32 top =
                (f32)(line_y(view, rope, rope_offset_to_point(rope, found[i].start).row) / total);
            // One mark for the matches that fall on the same place of the track.
            if (n && out[n - 1].kind == 0 && fabsf(out[n - 1].top - top) < 0.002f) continue;
            out[n++] = (ScrollMark){0, top};
        }
    }
    if (g_look.scrollbar_diagnostics != SCROLLBAR_DIAG_NONE) {
        LspDiagnostic *diags;
        u32 ndiags = app_diagnostics(view->app, view->od, view->lsp, scratch.arena, &diags);
        // LspSeverity counts up from the worst: the setting says how far down to go.
        u32 least = g_look.scrollbar_diagnostics == SCROLLBAR_DIAG_ALL
                        ? LSP_HINT
                        : (u32)g_look.scrollbar_diagnostics;
        for (u32 i = 0; i < ndiags && n < max; i++) {
            if ((u32)diags[i].severity > least) continue;
            u32 row = rope_offset_to_point(rope, MIN(diags[i].start, rope_len(rope))).row;
            out[n++] = (ScrollMark){(u8)diags[i].severity, (f32)(line_y(view, rope, row) / total)};
        }
    }
    // The lines the tests did not run, one mark for those that fall on the same place.
    CoverageShown cover = view->od ? coverage_shown(view->od) : (CoverageShown){0};
    for (usize i = 0; cover.marks && i < cover.marks->items.len && n < max; i++) {
        const CoverageMark *cm = &cover.marks->items.items[i];
        if (cm->line.hits) continue;
        f32 top = (f32)(line_y(view, rope, cm->row) / total);
        if (n && out[n - 1].kind == SCROLL_MARK_UNCOVERED && fabsf(out[n - 1].top - top) < 0.004f)
            continue;
        out[n++] = (ScrollMark){SCROLL_MARK_UNCOVERED, top};
    }
    scratch_end(scratch);
    return n;
}

// Matches at the left of the scroll bar's track and diagnostics at its right, over the marks
// of git and under the thumb.
static void draw_scrollbar_marks(EditorView *view, Renderer *r, RectF track, f32 scale, f32 alpha) {
    ArenaMark scratch = scratch_begin(NULL);
    usize max = 2048;
    ScrollMark *marks = arena_alloc_n(scratch.arena, ScrollMark, max);
    usize n = eview_scrollbar_marks(view, marks, max);
    bool cover_dim = view->od && coverage_shown(view->od).dim;
    f32 h = MAX(2, roundf(2 * scale)), half = roundf(track.w * 0.5f);
    for (usize i = 0; i < n; i++) {
        bool match = marks[i].kind == 0;
        f32 y = CLAMP(track.y + marks[i].top * track.h, track.y, track.y + track.h - h);
        if (marks[i].kind == SCROLL_MARK_UNCOVERED) {
            // In the middle of the track, between the matches and the diagnostics.
            f32 third = MAX(2, roundf(track.w / 3));
            gfx_rect(r, (RectF){track.x + roundf((track.w - third) * 0.5f), roundf(y), third, h},
                     color_alpha(g_theme.coverage_uncovered, alpha * (cover_dim ? 0.4f : 1)));
            continue;
        }
        Color c = match ? g_theme.find_current : severity_color((LspSeverity)marks[i].kind);
        c.a = 1;
        gfx_rect(r, (RectF){match ? track.x : track.x + track.w - half, roundf(y), half, h},
                 color_alpha(c, alpha));
    }
    scratch_end(scratch);
}

u32 eview_cursor(const EditorView *view, u32 index) {
    return view->modal.m ? modal_cursor(view->modal.m, index)
                         : sel_head(editor_sel(view->ed, index));
}

void eview_draw(EditorView *view, Renderer *r, FontSet *fonts, f32 scale, u64 now_ns) {
    Editor *ed = view->ed;
    Buffer *buf = editor_buffer(ed);
    DisplayMap *dm = editor_display(ed);
    FontMetrics m = fontset_metrics(fonts);
    RectF area = view->area;
    f32 pad = roundf(10 * scale);
    u32 rows = dmap_row_count(dm);

    f64 scroll = floor(view->scroll_y);
    u32 first = eview_row_at(view, scroll, NULL);
#define ROW_Y(k) (area.y + (f32)(eview_row_y(view, first + (k)) - scroll))
    u32 visible = (u32)(area.h / m.line_height) + 2;
    u32 last = MIN(rows, first + visible);

    ArenaMark scratch = scratch_begin(NULL);
    DisplayRow *drows = arena_alloc_n(scratch.arena, DisplayRow, MAX(last - first, 1));
    u32 nrows = 0;
    for (u32 row = first; row < last; row++)
        if (dmap_row(dm, row, scratch.arena, &drows[nrows])) nrows++;
    u32 vis_start = nrows ? drows[0].start : 0;
    u32 vis_end = nrows ? drows[nrows - 1].end + 1 : 0;

    // Everything that paints behind or over the text, as buffer ranges.
    Spans spans = {0};
    Carets carets = {0};
    SelRange primary = editor_primary(ed);
    u32 primary_row =
        rope_offset_to_point(buf_text(buf), eview_cursor(view, editor_primary_index(ed))).row;

    SelRange matches[512];
    u32 nm = editor_find_in_range(ed, vis_start, vis_end, matches, ARRAY_LEN(matches));
    i32 current = editor_find_current(ed);
    for (u32 i = 0; i < nm; i++) {
        bool is_current = current >= 0 && matches[i].start == primary.start;
        Span s = {matches[i].start, matches[i].end,
                  is_current ? g_theme.find_current : g_theme.find_match};
        array_push(&spans, s);
    }
    u32 open, close;
    if (view->focused && editor_matching_bracket(ed, &open, &close)) {
        Span a = {open, open + 1, g_theme.bracket}, b = {close, close + 1, g_theme.bracket};
        array_push(&spans, a);
        array_push(&spans, b);
    }
    // Other replicas' selections, one color each.
    for (u32 replica = 1; replica <= 32; replica++) {
        if (replica == buf_replica(buf)) continue;
        u32 count;
        const Selection *sels = buf_selections(buf, replica, &count);
        Color color = theme_remote(replica);
        for (u32 i = 0; i < count; i++) {
            u32 s = buf_anchor_offset(buf, sels[i].start), e = buf_anchor_offset(buf, sels[i].end);
            if (e > s) {
                Span sp = {s, e, color_alpha(color, 0.28f)};
                array_push(&spans, sp);
            }
            Caret c = {sels[i].reversed ? s : MAX(s, e), color};
            array_push(&carets, c);
        }
    }
    // The other uses of the name at the cursor, from the language server.
    u32 nuses = 0;
    const MarkRange *uses = view->focused ? lspx_highlights(view->od, &nuses) : NULL;
    for (u32 i = 0; i < nuses; i++) {
        u32 s = buf_anchor_offset(buf, uses[i].start), e = buf_anchor_offset(buf, uses[i].end);
        if (e <= vis_start || s >= vis_end || e <= s) continue;
        Span sp = {s, e, color_alpha(g_theme.selection, 0.5f)};
        array_push(&spans, sp);
    }
    for (usize i = 0; view->od && i < view->od->marks.len; i++) {
        MarkRange mr = view->od->marks.items[i];
        u32 s = buf_anchor_offset(buf, mr.start), e = buf_anchor_offset(buf, mr.end);
        if (e <= vis_start || s >= vis_end) continue;
        Span sp = {s, e, g_theme.find_match};
        array_push(&spans, sp);
    }
    bool blink_on =
        !g_look.cursor_blink || ((now_ns - view->blink_epoch_ns) / CURSOR_BLINK_NS) % 2 == 0;
    for (u32 i = 0; i < editor_sel_count(ed); i++) {
        SelRange s = editor_sel(ed, i);
        if (s.end > s.start) {
            Span sp = {s.start, s.end, g_theme.selection};
            array_push(&spans, sp);
        }
        if (view->focused && blink_on) {
            Caret c = {eview_cursor(view, i), g_theme.cursor};
            array_push(&carets, c);
        }
    }
    if (view->modal.yank_end > view->modal.yank_start) {
        Span sp = {view->modal.yank_start, view->modal.yank_end, g_theme.find_current};
        array_push(&spans, sp);
    }

    RowGeometry g = {.x0 = view->text_x - (f32)floor(view->scroll_x),
                     .cell_w = view->cell_w,
                     .line_h = m.line_height,
                     .clip_l = view->text_x - pad * 0.5f,
                     .clip_r = view->minimap.w > 0 ? view->minimap.x : area.x + area.w};
    RectF text_clip = {g.clip_l, area.y, g.clip_r - g.clip_l, area.h};

    // Pass 1: backgrounds.
    bool excerpts = view->od && view->od->multi;
    GitPeek change = {0};
    bool peek = view->peek && view->gap_rows && git_peek(view->od, peek_row(view), &change);
    u32 nconflicts = 0;
    const ConflictRegion *conflicts =
        view->band_count && view->od && !excerpts ? conflicts_of(view->od, &nconflicts) : NULL;
    if (!view->plain) {
        gfx_clip(r, &area);
        gfx_rect(r, (RectF){area.x, area.y, view->gutter_w, area.h}, g_theme.gutter_background);
    }
    // Where an agent is or last was in this file (agent.c, set by the owner): the lines it
    // read or wrote tinted for a moment, what it wrote marked in the gutter while the change
    // waits to be accepted, and the label at the first line, drawn by the owner.
    const AgentMark *agent = &view->agent;
    bool agent_marked =
        agent->shown && !excerpts && !view->plain && view->od && view->od->doc->buf == buf;
    u32 agent_first = agent->first, agent_last = agent->last;
    f32 agent_tint = agent_marked ? agent->tint : 0;
    view->agent_label_shown = false;
    gfx_clip(r, &text_clip);
    // What the coverage reports say of this text's lines; excerpts ask for each row's file.
    CoverageShown cover =
        !excerpts && !view->plain && view->od ? coverage_shown(view->od) : (CoverageShown){0};
    for (u32 k = 0; k < nrows; k++) {
        const DisplayRow *row = &drows[k];
        g.y = ROW_Y(k);
        OpenDoc *od;
        u32 line;
        ExcerptKind kind = EXCERPT_TEXT;
        bool agent_row =
            agent_marked && row->buffer_row >= agent_first && row->buffer_row <= agent_last;
        if (agent_row && agent_tint > 0)
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h},
                     color_alpha(g_theme.accent, (agent->read ? 0.12f : 0.2f) * agent_tint));
        // The label goes at the first row shown of those lines.
        if (agent_row && agent->label[0] && !view->agent_label_shown) {
            view->agent_label_shown = true;
            view->agent_label_x = col_x(&g, col_of(row, row->end));
            view->agent_label_right = g.clip_r;
            view->agent_label_y = g.y;
        }
        if (excerpts && row_source(view, row, &od, &line, &kind) && kind != EXCERPT_TEXT) {
            bool added = kind == EXCERPT_ADDED;
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h},
                     color_alpha(added ? g_theme.good : g_theme.bad, 0.14f));
            u32 starts[32], ends[32];
            u32 n = view->hooks && view->hooks->words
                        ? view->hooks->words(view->hooks->user, view, row->start, row->end, starts,
                                             ends, ARRAY_LEN(starts))
                        : 0;
            for (u32 w = 0; w < n; w++) {
                u32 c0, c1;
                if (row_span(row, starts[w], ends[w], &c0, &c1))
                    fill_span(r, &g, c0, c1,
                              added ? g_theme.diff_word_added : g_theme.diff_word_removed);
            }
        }
        // A line the tests did not run, or ran in part, when the settings ask for its tint.
        if (cover.marks && cover.highlight) {
            const CoverageMark *cm = coverage_marks_on_row(cover.marks, row->buffer_row);
            CoverageMarkKind ck =
                cm ? coverage_mark_kind(&cm->line, cover.branches) : COVERAGE_MARK_COVERED;
            if (ck != COVERAGE_MARK_COVERED)
                gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h},
                         coverage_line_tint(ck, cover.dim));
        }
        Color side;
        if (conflicts && conflict_row_color(conflicts, nconflicts, row->start, &side))
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h}, side);
        if (peek && row->buffer_row >= change.hunk.row &&
            row->buffer_row < change.hunk.row + change.hunk.count)
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h}, color_alpha(g_theme.good, 0.14f));
        // Not in a field such as the message to the agent: its frame has one color.
        if (view->focused && !view->plain &&
            (g_look.current_line_highlight & LINE_HIGHLIGHT_LINE) && primary.start == primary.end &&
            row->buffer_row == primary_row)
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h}, g_theme.line_highlight);
        for (usize i = 0; i < spans.len; i++) {
            u32 c0, c1;
            if (row_span(row, spans.items[i].start, spans.items[i].end, &c0, &c1))
                fill_span(r, &g, c0, c1, spans.items[i].color);
        }
    }
    // Indent guides: a thin line at each level of indentation a row is inside, behind the
    // text. A row that wraps keeps them on every row it takes.
    if (g_look.indent_guides && !excerpts && !view->plain && nrows) {
        u32 *indent = arena_alloc_n(scratch.arena, u32, nrows);
        u32 *extent = arena_alloc_n(scratch.arena, u32, nrows);
        bool *blank = arena_alloc_n(scratch.arena, bool, nrows);
        bool *tabs = arena_alloc_n(scratch.arena, bool, nrows);
        for (u32 k = 0; k < nrows; k++) {
            const DisplayRow *row = &drows[k];
            u32 first_text = 0;
            while (first_text < row->count && is_blank(&row->clusters[first_text])) first_text++;
            blank[k] = first_text == row->count;
            indent[k] = blank[k] ? row->width : row->clusters[first_text].col;
            tabs[k] = row->count > 0 && row->clusters[0].kind == CLUSTER_TAB;
            // The rest of a wrapped line: as its first row, when that one is on screen.
            if (row->segment > 0) {
                blank[k] = k == 0;
                indent[k] = k ? indent[k - 1] : 0;
                tabs[k] = k ? tabs[k - 1] : false;
            }
        }
        indent_guide_extents(indent, blank, nrows, extent);
        f32 hair = MAX(1, roundf(scale));
        for (u32 k = 0; k < nrows; k++) {
            u32 step = tabs[k] ? MAX(view->tab_width, 1) : editor_indent_width(ed);
            u32 count = indent_guide_count(extent[k], step);
            for (u32 i = 0; i < count; i++) {
                f32 x = col_x(&g, i * step);
                if (x >= g.clip_l && x < g.clip_r)
                    gfx_rect(r, (RectF){x, ROW_Y(k), hair, g.line_h}, g_theme.gutter_line);
            }
        }
    }
    // Wrap guides: a thin line at each column of "wrap_guides", behind the text.
    for (u32 i = 0; i < g_look.wrap_guide_count; i++) {
        f32 x = col_x(&g, g_look.wrap_guides[i]);
        if (x >= g.clip_l && x < g.clip_r)
            gfx_rect(r, (RectF){x, area.y, MAX(1, roundf(scale)), area.h}, g_theme.wrap_guide);
    }
    if (view->ec_guide) {
        f32 x = col_x(&g, view->ec_guide);
        if (x >= g.clip_l && x < g.clip_r)
            gfx_rect(r, (RectF){x, area.y, MAX(1, roundf(scale)), area.h}, g_theme.wrap_guide);
    }

    // Pass 2: line numbers, in the color of the worst diagnostic of the line.
    LspDiagnostic *diags;
    u32 ndiags;
    // Colors for exactly the bytes on screen.
    Styles styles = {NULL, vis_start, MIN(vis_end, buf_len(buf))};
    u8 *bytes =
        arena_push_zero(scratch.arena, (usize)MAX(styles.end, styles.start) - styles.start + 1, 1);
    if (excerpts && styles.end > styles.start) {
        excerpt_styles(view, styles.start, styles.end, bytes, scratch.arena, &diags, &ndiags);
        styles.bytes = bytes;
    } else {
        // A file of a shared project: what the host's server found; Wye's own inspections too.
        ndiags = app_diagnostics(view->app, view->od, view->lsp, scratch.arena, &diags);
        // Tokens alone color a text without a grammar, such as the git log.
        if ((view->syntax || view->token_count) && styles.end > styles.start) {
            if (view->syntax) syntax_highlight(view->syntax, styles.start, styles.end, bytes);
            paint_tokens(view, styles.start, styles.end, bytes);
            styles.bytes = bytes;
        } else {
            styles.end = styles.start;
        }
    }
    // A conflict's markers are no code: what a server makes of them, or of the sides around
    // them, would only cover the region with errors until it is solved.
    if (conflicts) {
        u32 kept = 0;
        for (u32 i = 0; i < ndiags; i++)
            if (!conflict_holds(conflicts, nconflicts, diags[i].start)) diags[kept++] = diags[i];
        ndiags = kept;
    }
    gfx_clip(r, &area); // a row half scrolled out must not cover the tab bar
    if (!view->plain)
        gfx_rect(r, (RectF){area.x + view->gutter_w, area.y, MAX(1, roundf(scale)), area.h},
                 g_theme.gutter_line);
    refresh_runs(view);
    OpenDoc *cover_od = NULL;
    CoverageShown cover_row = {0};
    for (u32 k = 0; k < nrows; k++) {
        const DisplayRow *row = &drows[k];
        if (view->blame_w > 0) draw_blame_age(view, r, row, ROW_Y(k), m.line_height, scale);
        if (row->segment != 0 || view->plain) continue;
        f32 y = ROW_Y(k);
        OpenDoc *od;
        u32 line;
        ExcerptKind kind;
        if (!row_source(view, row, &od, &line, &kind)) {
            if (!view->hooks || !view->hooks->gap_row ||
                !view->hooks->gap_row(view->hooks->user, view, r, fonts, row->start, y))
                draw_header(view, r, fonts, row, y, scale);
            continue;
        }
        if (kind == EXCERPT_DELETED) {
            // Lines of the old side keep their old number; others have none any more.
            Excerpt ex;
            u32 at;
            if (g_look.line_numbers && multi_to_source(view->od->multi, row->start, &ex, &at) &&
                ex.source_text) {
                char number[16];
                int n = snprintf(number, sizeof number, "%u", line + 1);
                draw_text(r, fonts, (Str){number, (usize)n},
                          area.x + view->gutter_w - pad - (f32)n * m.space_width, y + m.baseline,
                          color_alpha(g_theme.bad, 0.8f), area.x, area.x + view->gutter_w);
            }
            continue;
        }
        // What changed since the last commit: a bar, fainter once staged.
        GitMark mark = g_look.git_gutter ? git_mark_at(od, line) : (GitMark){0};
        if (mark.kind) {
            Color c = mark.kind == GIT_ADDED     ? g_theme.git_added
                      : mark.kind == GIT_CHANGED ? g_theme.git_modified
                                                 : g_theme.git_deleted;
            if (mark.staged) c = color_alpha(c, 0.4f);
            f32 w = roundf(3 * scale);
            if (mark.kind == GIT_REMOVED)
                gfx_rect(
                    r,
                    (RectF){area.x, y - roundf(2 * scale), roundf(10 * scale), roundf(4 * scale)},
                    c);
            else
                gfx_rect(r, (RectF){area.x, y, w, m.line_height}, c);
        }
        // What an agent last wrote here: a thinner bar beside that one.
        if (agent_marked && agent->bar && row->buffer_row >= agent_first &&
            row->buffer_row <= agent_last)
            gfx_rect(r, (RectF){area.x + roundf(4 * scale), y, roundf(2 * scale), m.line_height},
                     g_theme.accent);
        u32 debug_marks = debug_row_marks(od, line);
        // A code cell starts here: a line across the view, above its marker.
        bool cell =
            od == view->od && !row->fold_marker && row->segment == 0 && cell_of_row(view, line);
        if (cell)
            gfx_rect(r, (RectF){area.x, y, view->area.w, MAX(roundf(scale), 1)},
                     g_theme.gutter_line);
        // A target that can be run, unless a breakpoint sits there.
        if (g_look.gutter_runnables && !(debug_marks & (DEBUG_MARK_BREAK | DEBUG_MARK_PENDING)) &&
            !row->fold_marker && od == view->od && (cell || run_of_row(view, line))) {
            RectF b = run_button((RectF){area.x, y, area.w, m.line_height}, scale);
            // Green or red once the last run said how its tests went.
            TestMark verdict = tests_mark(view->od, run_of_row(view, line));
            Color c = verdict == TEST_MARK_FAILED   ? g_theme.bad
                      : verdict == TEST_MARK_PASSED ? g_theme.good
                                                    : g_theme.dim;
            // A triangle made of bars that get shorter, like the debugger's arrow.
            f32 h = roundf(b.h * 0.72f), w = roundf(h * 0.8f);
            f32 x0 = b.x + roundf((b.w - w) * 0.5f), y0 = b.y + roundf((b.h - h) * 0.5f);
            u32 steps = (u32)MAX(w, 3);
            for (u32 i = 0; i < steps; i++) {
                f32 t = (f32)i / (f32)steps, bar = h * (1 - t);
                gfx_rect(r,
                         (RectF){x0 + (f32)i * w / (f32)steps, y0 + (h - bar) * 0.5f,
                                 ceilf(w / (f32)steps), bar},
                         c);
            }
        }
        if (debug_marks)
            debug_draw_marks(r, debug_marks, (RectF){area.x, y, area.w, m.line_height},
                             view->gutter_w - view->blame_w, scale);
        // Coverage: a bar at the gutter's right edge, beside the text. A tab of excerpts, such
        // as a review, marks only the lines that did not run.
        if (od != cover_od) {
            cover_od = od;
            cover_row = od == view->od ? cover : coverage_shown(od);
        }
        if (cover_row.marks && cover_row.gutter) {
            const CoverageMark *cm = coverage_marks_on_row(cover_row.marks, line);
            CoverageMarkKind ck =
                cm ? coverage_mark_kind(&cm->line, cover_row.branches) : COVERAGE_MARK_NONE;
            if (excerpts && ck == COVERAGE_MARK_COVERED) ck = COVERAGE_MARK_NONE;
            coverage_draw_mark(
                r, ck, (RectF){area.x, y, view->gutter_w - MAX(1, roundf(scale)), m.line_height},
                scale, cover_row.dim);
        }
        // A bookmark: a ribbon between the number and the text, on the line's first row.
        if (od == view->od && row->segment == 0 && !row->fold_marker && bookmark_on_row(od, line))
            bookmark_draw_mark(
                r, (RectF){area.x + view->gutter_w - view->blame_w - pad, y, pad, m.line_height});
        // Relative numbers count from the cursor's line, which keeps its own.
        u32 shown = line + 1;
        if ((g_look.relative_line_numbers || view->modal.relative) && od == view->od &&
            row->buffer_row != primary_row)
            shown = row->buffer_row > primary_row ? row->buffer_row - primary_row
                                                  : primary_row - row->buffer_row;
        char number[16];
        int n = snprintf(number, sizeof number, "%u", shown);
        f32 number_w = (f32)n * m.space_width;
        Color color = row->buffer_row == primary_row &&
                              (g_look.current_line_highlight & LINE_HIGHLIGHT_GUTTER)
                          ? g_theme.line_number_active
                          : g_theme.line_number;
        LspSeverity worst = LSP_INFO;
        for (u32 i = 0; i < ndiags; i++)
            if (diags[i].start >= row->start && diags[i].severity < worst &&
                diags[i].start <= rope_line_end(buf_text(buf), row->buffer_row))
                worst = diags[i].severity;
        if (worst < LSP_INFO) color = severity_color(worst);
        if (g_look.line_numbers)
            draw_text(r, fonts, (Str){number, (usize)n},
                      area.x + view->gutter_w - view->blame_w - pad - number_w, y + m.baseline,
                      color, area.x, area.x + view->gutter_w);
        // The blame column, after the numbers: the first line of each commit's run says who.
        char who[GIT_BLAME_BYTES];
        if (view->blame_w > 0 && od == view->od && git_blame_cell(od, line, who, sizeof who))
            draw_text(r, fonts, str_from_cstr(who),
                      area.x + view->gutter_w - view->blame_w + m.space_width, y + m.baseline,
                      g_theme.dim, area.x, area.x + view->gutter_w);
        if (row->fold_marker && g_look.gutter_folds)
            draw_text(r, fonts, S("+"), area.x + roundf(4 * scale), y + m.baseline, g_theme.warn,
                      area.x, area.x + view->gutter_w);
    }

    // Pass 3: text, then carets on top.
    RowPaint paint = {.scale = scale};
    if (g_look.colorize_brackets && view->syntax && !excerpts && vis_end > vis_start) {
        SyntaxBracket *found = arena_alloc_n(scratch.arena, SyntaxBracket, BRACKETS_ON_SCREEN);
        paint.bracket_count = syntax_bracket_depths(
            view->syntax, vis_start, MIN(vis_end, buf_len(buf)), found, BRACKETS_ON_SCREEN);
        paint.brackets = found;
    }
    if (view->swatches) paint.swatch_text = buf_text(buf);
    if (view->swatches && view->swatch_server) paint.swatch_doc = view->od;
    // The selections on screen, for marks of blank characters inside them.
    SelRange *ws_sels = NULL;
    u32 ws_nsels = 0;
    if (g_look.show_whitespace == WHITESPACE_SELECTION) {
        ws_sels = arena_alloc_n(scratch.arena, SelRange, editor_sel_count(ed) + 1);
        for (u32 i = 0; i < editor_sel_count(ed); i++) {
            SelRange s = editor_sel(ed, i);
            if (s.end > s.start && s.end > vis_start && s.start < vis_end) ws_sels[ws_nsels++] = s;
        }
    }
    gfx_clip(r, &text_clip);
    for (u32 k = 0; k < nrows; k++) {
        const DisplayRow *row = &drows[k];
        g.y = ROW_Y(k);
        g.baseline = g.y + m.baseline;
        draw_row_text(r, fonts, row, &g, &styles, &paint);
        OpenDoc *ws_od;
        u32 ws_line;
        ExcerptKind ws_kind;
        if (g_look.show_whitespace != WHITESPACE_NONE &&
            (!excerpts || row_source(view, row, &ws_od, &ws_line, &ws_kind)))
            draw_whitespace(r, fonts, row, &g, ws_sels, ws_nsels, buf_len(buf));
        bool noted = view->note[0] && view->focused && row->buffer_row == view->note_row;
        if (noted && row->line_end)
            draw_text(r, fonts, str_from_cstr(view->note), col_x(&g, row->width + 4), g.baseline,
                      g_theme.dim, g.clip_l, g.clip_r);
        // What each marker line of a conflict opens.
        Color note_color;
        const char *note = !noted && row->line_end && row->segment == 0 && conflicts
                               ? conflict_note(conflicts, nconflicts, row->start, &note_color)
                               : NULL;
        if (note)
            draw_text(r, fonts, str_from_cstr(note), col_x(&g, row->width + 4), g.baseline,
                      note_color, g.clip_l, g.clip_r);
        // The line's worst diagnostic, written after its text where nothing else is.
        if (g_look.inline_diagnostics && !excerpts && !noted && !note && row->line_end &&
            !row->fold_marker) {
            u32 line_start = rope_line_start(buf_text(buf), row->buffer_row);
            const LspDiagnostic *worst = NULL;
            for (u32 i = 0; i < ndiags && diags[i].start <= row->end; i++)
                if (diags[i].start >= line_start && (!worst || diags[i].severity < worst->severity))
                    worst = &diags[i];
            if (worst) {
                Str message = worst->message;
                usize cut = MIN(MIN(str_find_char(message, '\n'), message.len), 240);
                while (cut > 0 && cut < message.len && !utf8_is_boundary((u8)message.ptr[cut]))
                    cut--;
                draw_text(r, fonts, str_sub(message, 0, cut), col_x(&g, row->width + 4), g.baseline,
                          color_alpha(severity_color(worst->severity), 0.75f), g.clip_l, g.clip_r);
            }
        }
        // A header that folds its file's excerpts says so with its own arrow.
        OpenDoc *fold_od;
        u32 fold_line;
        ExcerptKind fold_kind;
        if (row->fold_marker && row_source(view, row, &fold_od, &fold_line, &fold_kind)) {
            f32 x = col_x(&g, row->width + 1);
            gfx_rect_styled(
                r, (RectF){x, g.y + roundf(3 * scale), 3 * g.cell_w, g.line_h - roundf(6 * scale)},
                g_theme.bracket, roundf(4 * scale), 0, g_theme.bracket);
            draw_text(r, fonts, S("..."), x, g.baseline, g_theme.dim, g.clip_l, g.clip_r);
        }
    }
    // Diagnostics: a line under the text, at least one cell wide.
    for (u32 i = ndiags; i-- > 0;) {
        u32 start = diags[i].start, end = MAX(diags[i].end, start + 1);
        if (start > vis_end || end < vis_start) continue;
        for (u32 k = 0; k < nrows; k++) {
            const DisplayRow *row = &drows[k];
            u32 c0, c1;
            if (!row_span(row, start, end, &c0, &c1)) continue;
            f32 x0 = MAX(col_x(&g, c0), g.clip_l), x1 = MIN(col_x(&g, c1), g.clip_r);
            f32 thick = MAX(1, roundf(1.5f * scale));
            if (x1 > x0)
                gfx_rect(r, (RectF){x0, ROW_Y(k) + m.line_height - thick, x1 - x0, thick},
                         severity_color(diags[i].severity));
        }
    }
    // The links a language server reports: a thin line under them, as Cmd+click opens them.
    for (u32 i = 0, nlinks = excerpts ? 0 : lspx_link_count(view->od); i < nlinks; i++) {
        u32 start, end;
        lspx_link(view->od, i, &start, &end);
        if (start > vis_end || end < vis_start) continue;
        for (u32 k = 0; k < nrows; k++) {
            u32 c0, c1;
            if (!row_span(&drows[k], start, end, &c0, &c1)) continue;
            f32 x0 = MAX(col_x(&g, c0), g.clip_l), x1 = MIN(col_x(&g, c1), g.clip_r);
            f32 thick = MAX(1, roundf(scale));
            if (x1 > x0)
                gfx_rect(r, (RectF){x0, ROW_Y(k) + m.line_height - thick, x1 - x0, thick},
                         g_theme.dim);
        }
    }
    // Misspelled words: a dotted line under them.
    if (nrows) {
        SpellWord *miss;
        u32 typing = view->focused ? sel_head(primary) : UINT32_MAX;
        u32 nmiss = spell_marks(view, buf_text(buf), vis_start, MIN(vis_end, buf_len(buf)),
                                styles.bytes && styles.end > styles.start ? styles.bytes : NULL,
                                typing, scratch.arena, &miss);
        f32 dot = MAX(1, roundf(1.5f * scale));
        for (u32 i = 0; i < nmiss; i++) {
            for (u32 k = 0; k < nrows; k++) {
                u32 c0, c1;
                if (!row_span(&drows[k], miss[i].start, miss[i].end, &c0, &c1)) continue;
                f32 x0 = MAX(col_x(&g, c0), g.clip_l), x1 = MIN(col_x(&g, c1), g.clip_r);
                for (f32 x = x0; x < x1; x += dot * 3)
                    gfx_rect(r,
                             (RectF){x, ROW_Y(k) + m.line_height - dot, MIN(dot * 2, x1 - x), dot},
                             g_theme.diagnostic_info);
            }
        }
    }
    f32 caret_w = MAX(1, roundf(g_look.cursor_width * scale));
    for (usize i = 0; i < carets.len; i++) {
        u32 offset = carets.items[i].offset;
        for (u32 k = 0; k < nrows; k++) {
            const DisplayRow *row = &drows[k];
            // The end of a wrapped row is also the start of the next: draw there.
            bool here = offset >= row->start &&
                        (offset < row->end || (offset == row->end && row->line_end));
            if (!here) continue;
            f32 x = col_x(&g, col_of(row, offset));
            f32 y = ROW_Y(k);
            Color cc = carets.items[i].color;
            bool own = cc.r == g_theme.cursor.r && cc.g == g_theme.cursor.g;
            f32 cell = MAX(g.cell_w, 1);
            u8 shape = view->modal.on ? view->modal.cursor_shape : g_look.cursor_shape;
            switch (own ? shape : CURSOR_BAR) {
            case CURSOR_BLOCK:
                gfx_rect(r, (RectF){x, y, cell, m.line_height}, color_alpha(cc, 0.55f));
                break;
            case CURSOR_UNDERLINE:
                gfx_rect(r, (RectF){x, y + m.line_height - MAX(2, caret_w), cell, MAX(2, caret_w)},
                         cc);
                break;
            case CURSOR_HOLLOW:
                gfx_rect_styled(r, (RectF){x, y, cell, m.line_height}, color_alpha(cc, 0), 0,
                                MAX(1, roundf(scale)), cc);
                break;
            default:
                gfx_rect(r, (RectF){x - caret_w * 0.5f, y, caret_w, m.line_height}, cc);
            }
            if (offset == eview_cursor(view, editor_primary_index(ed)) &&
                carets.items[i].color.r == g_theme.cursor.r) {
                view->cursor_x = x;
                view->cursor_y = y;
            }
            break;
        }
    }
    // Text being composed by an input method, drawn over the text at the cursor.
    if (view->composing[0]) {
        Str comp = str_from_cstr(view->composing);
        f32 w = fontset_shape(fonts, comp)->width;
        gfx_rect(r, (RectF){view->cursor_x, view->cursor_y, w, m.line_height}, g_theme.background);
        draw_text(r, fonts, comp, view->cursor_x, view->cursor_y + m.baseline, g_theme.text,
                  g.clip_l, g.clip_r);
        gfx_rect(r,
                 (RectF){view->cursor_x, view->cursor_y + m.line_height - MAX(1, roundf(scale)), w,
                         MAX(1, roundf(scale))},
                 g_theme.cursor);
    }
    // The bands of conflicts and of code lenses, each above its line.
    view->button_count = 0;
    view->button_edits = buf_text_edit_count(buf);
    for (u32 i = 0; i < view->band_count; i++) {
        const ViewBand *b = &view->bands[i];
        if (b->row < first || b->row > last) continue;
        f32 y = area.y + (f32)(band_y(view, i) - scroll);
        if (b->conflict == BAND_LENS) {
            gfx_clip(r, &text_clip);
            draw_lens_band(view, r, fonts, b, y, m.baseline, g.clip_l, g.clip_r);
        } else if (b->conflict < nconflicts) {
            gfx_clip(r, &area);
            conflict_draw_band(view, r, b->conflict, y);
        }
    }
    // The buttons of an opened change are where this frame draws them, and nowhere when it
    // draws none.
    memset(view->peek_buttons, 0, sizeof view->peek_buttons);
    if (peek) {
        gfx_clip(r, &area);
        f32 y = area.y + (f32)(gap_y(view) - scroll);
        draw_peek(view, r, fonts, &change, &g, y);
    }
    // The headers of the scopes the top of the view is inside, over the text.
    view->sticky_count = 0;
    view->sticky_h = 0;
    const Outline *outline =
        g_look.sticky_scroll && !excerpts && scroll > 0 && nrows ? outline_of(view->od) : NULL;
    if (outline && outline->len) {
        u32 items[STICKY_MAX];
        u32 n = sticky_items(view, outline, drows, nrows, first, scroll, m.line_height, items);
        if (n) draw_sticky(view, r, fonts, outline, items, n, g, area, scale, scratch.arena);
    }
    gfx_clip(r, NULL);
#undef ROW_Y

    if (view->minimap.w > 0) draw_minimap(view, r, scale);
    // The scroll bar down the right edge: the marks on its track, then the thumb.
    f64 max_scroll = eview_max_scroll(view);
    f32 bar_w = roundf((g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8) * scale);
    RectF bar = {area.x + area.w - bar_w - roundf(3 * scale), area.y, bar_w, area.h};
    bool has_bar = max_scroll > 0 && g_look.scrollbar_show != SCROLLBAR_NEVER;
    view->git_marks = 0;
    if (has_bar && g_look.scrollbar_git_diff) draw_scrollbar_git(view, r, bar, scale);
    if (has_bar && view->scrollbar_alpha > 0) {
        draw_scrollbar_marks(view, r, bar, scale, view->scrollbar_alpha);
        f32 thumb_h = MAX(roundf(24 * scale), area.h * area.h / (f32)(max_scroll + area.h));
        f32 thumb_y = area.y + (area.h - thumb_h) * (f32)(view->scroll_y / max_scroll);
        Color c = color_alpha(g_theme.scrollbar, view->scrollbar_alpha);
        gfx_rect_styled(r, (RectF){bar.x, thumb_y, bar_w, thumb_h}, c, bar_w * 0.5f, 0, c);
    }
    // Sideways, along the bottom of the text (not under the gutter), short of the corner the
    // other bar is drawn in.
    if (view->max_x > 0 && g_look.scrollbar_show != SCROLLBAR_NEVER && view->scrollbar_alpha > 0) {
        f32 w = roundf((g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8) * scale);
        f32 inset = roundf(3 * scale), left = view->text_x;
        f32 track = area.x + area.w - view->minimap.w - left - (max_scroll > 0 ? w + inset : 0);
        if (track > 0) {
            f32 len = MAX(roundf(24 * scale), track * track / (f32)(view->max_x + track));
            f32 at = left + (track - len) * (f32)(view->scroll_x / view->max_x);
            Color c = color_alpha(g_theme.scrollbar, view->scrollbar_alpha);
            gfx_rect_styled(r, (RectF){at, area.y + area.h - w - inset, len, w}, c, w * 0.5f, 0, c);
        }
    }
    array_free(&spans);
    array_free(&carets);
    scratch_end(scratch);
}

// --- mouse --------------------------------------------------------------------

// The display point under (x, y); the column may be past the end of the row.
static DisplayPoint hit_point(EditorView *view, f32 x, f32 y) {
    DisplayMap *dm = editor_display(view->ed);
    u32 rows = dmap_row_count(dm);
    u32 row = eview_row_at(view, (f64)y - view->area.y + view->scroll_y, NULL);
    row = MIN(row, rows ? rows - 1 : 0);
    // Round to the nearest cell boundary: a click on the right half of a
    // character puts the cursor after it.
    f64 fx = ((f64)x - view->text_x + view->scroll_x) / view->cell_w;
    u32 col = fx <= 0 ? 0 : (u32)MIN(fx + 0.5, 100000.0);
    return (DisplayPoint){row, col};
}

u32 eview_hit(EditorView *view, f32 x, f32 y) {
    return dmap_point_to_offset(editor_display(view->ed), hit_point(view, x, y));
}

void eview_mouse_down(EditorView *view, f32 x, f32 y, u32 clicks, bool extend, bool add) {
    Editor *ed = view->ed;
    if (view->minimap.w > 0 && rect_contains(view->minimap, x, y)) {
        minimap_press(view, y);
        return;
    }
    u32 offset = eview_hit(view, x, y);
    view->drag_x = x;
    view->drag_y = y;
    // A sticky line goes to its header.
    if (view->sticky_count && y >= view->area.y && y < view->area.y + view->sticky_h) {
        u32 i = MIN((u32)((y - view->area.y) / (view->sticky_h / (f32)view->sticky_count)),
                    view->sticky_count - 1);
        editor_set_cursor(ed, view->sticky_offsets[i]);
        view->drag = 0;
        return;
    }
    if (x < view->area.x + view->gutter_w) {
        // The gutter selects whole lines.
        editor_select_line_at(ed, offset, add);
        view->drag = 3;
        return;
    }
    switch (clicks % 3) {
    case 2:
        editor_select_word_at(ed, offset, add);
        view->drag = 2;
        break;
    case 0:
        editor_select_line_at(ed, offset, add);
        view->drag = 3;
        break;
    default:
        view->drag = 1;
        if (extend) {
            editor_extend_to(ed, offset);
        } else if (add) {
            // Alt-click adds a cursor; dragging from there makes a column selection.
            editor_add_selection(ed, offset, offset);
            view->col_tail = hit_point(view, x, y);
            view->drag = 4;
        } else {
            editor_set_cursor(ed, offset);
        }
        break;
    }
}

void eview_mouse_drag(EditorView *view, f32 x, f32 y) {
    if (!view->drag) return;
    if (view->drag == DRAG_MINIMAP) {
        minimap_drag(view, y);
        return;
    }
    view->drag_x = x;
    view->drag_y = y;
    f32 cy = CLAMP(y, view->area.y, view->area.y + view->area.h - 1);
    if (view->drag == 4) {
        DisplayPoint head = hit_point(view, x, cy);
        if (head.row != view->col_tail.row || head.col != view->col_tail.col)
            editor_select_columns(view->ed, view->col_tail, head);
        return;
    }
    u32 offset = eview_hit(view, x, cy);
    if (view->drag == 1)
        editor_extend_to(view->ed, offset);
    else if (view->drag == 2)
        editor_extend_by_word(view->ed, offset);
    else
        editor_extend_by_line(view->ed, offset);
}

void eview_mouse_up(EditorView *view) {
    view->drag = 0;
}

// Where the first row of each buffer line on screen is, in points, for a screen reader to
// place a range of text. Wrapped rows after the first and folded lines have no spot.
void eview_line_spots(const EditorView *view, A11yTree *t, A11yText *x, f32 scale) {
    DisplayMap *dm = editor_display(view->ed);
    f64 scroll = floor(view->scroll_y);
    u32 first = eview_row_at(view, scroll, NULL);
    u32 visible = view->line_h > 0 ? (u32)(view->area.h / view->line_h) + 2 : 0;
    u32 last = MIN(dmap_row_count(dm), first + visible);
    x->spots = arena_push(t->arena, (last - first + 1) * sizeof *x->spots, _Alignof(A11yLineSpot));
    x->spot_count = 0;
    ArenaMark scratch = scratch_begin(t->arena);
    f32 left = (view->text_x - (f32)floor(view->scroll_x)) / scale;
    for (u32 row = first; row < last; row++) {
        DisplayRow d;
        if (!dmap_row(dm, row, scratch.arena, &d) || d.segment != 0) continue;
        if (x->spot_count && x->spots[x->spot_count - 1].line >= d.buffer_row) continue;
        f32 y = (view->area.y + (f32)(eview_row_y(view, row) - scroll)) / scale;
        x->spots[x->spot_count++] = (A11yLineSpot){d.buffer_row, y, left};
    }
    scratch_end(scratch);
}

// --- one-line field -----------------------------------------------------------

FieldDrawn field_draw(App *app, Renderer *r, FontSet *fonts, Editor *ed, RectF box, bool focused,
                      Str placeholder, f32 scale, u64 now_ns) {
    return field_draw_inset(app, r, fonts, ed, box, 0, focused, placeholder, scale, now_ns);
}

FieldDrawn field_draw_inset(App *app, Renderer *r, FontSet *fonts, Editor *ed, RectF box, f32 inset,
                            bool focused, Str placeholder, f32 scale, u64 now_ns) {
    a11y_editor(app, placeholder, A11Y_TEXT_FIELD, placeholder.len ? placeholder : S("Text"), ed,
                NULL, box, focused);
    FontMetrics m = fontset_metrics(fonts);
    f32 line = MAX(1, roundf(scale));
    gfx_rect_styled(r, box, g_theme.background, roundf(UI_RADIUS * scale), line,
                    focused ? g_theme.cursor : g_theme.panel_border);
    f32 pad = roundf(UI_PAD * scale);
    f32 y = roundf(box.y + (box.h - m.line_height) * 0.5f);
    f32 clip_l = box.x + 2 * line, clip_r = box.x + box.w - 2 * line - inset;
    RectF clip = {clip_l, box.y, clip_r - clip_l, box.h};
    gfx_clip(r, &clip);
    ArenaMark scratch = scratch_begin(NULL);
    // A field is one line in the interface's font, which need not be monospaced: positions are
    // measured on the text as it is drawn, not counted in cells.
    Str text = rope_to_str(buf_text(editor_buffer(ed)), scratch.arena);
    usize nl = str_find_char(text, '\n');
    if (nl != STR_NPOS) text.len = nl; // only the first line shows, as before
    SelRange sel = editor_primary(ed);
    u32 head = MIN(sel_head(sel), (u32)text.len);
    u32 s0 = MIN(sel.start, (u32)text.len), s1 = MIN(sel.end, (u32)text.len);
    f32 cursor_px = text_width(fonts, str_sub(text, 0, head));
    // Keep the cursor in sight in a field narrower than its text.
    f32 x0 = box.x + pad, room = box.w - 2 * pad - inset;
    if (cursor_px > room) x0 -= cursor_px - room;
    if (focused && s1 > s0) {
        f32 a = MAX(roundf(x0 + text_width(fonts, str_sub(text, 0, s0))), clip_l);
        f32 b = MIN(roundf(x0 + text_width(fonts, str_sub(text, 0, s1))), clip_r);
        if (b > a) gfx_rect(r, (RectF){a, y, b - a, m.line_height}, g_theme.selection);
    }
    if (!text.len)
        draw_text(r, fonts, placeholder, x0, y + m.baseline, g_theme.dim, clip_l, clip_r);
    else
        draw_text(r, fonts, text, x0, y + m.baseline, g_theme.text, clip_l - 64, clip_r);
    FieldDrawn drawn = {roundf(x0 + cursor_px), roundf(x0 + text_width(fonts, text))};
    if (focused && (now_ns / CURSOR_BLINK_NS) % 2 == 0)
        gfx_rect(r, (RectF){drawn.cursor_x - 1, y, 2, m.line_height}, g_theme.cursor);
    scratch_end(scratch);
    gfx_clip(r, NULL);
    return drawn;
}
