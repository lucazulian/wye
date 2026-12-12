// Compare: two files, or a file and a text (its saved version, the clipboard, a revision of the
// local history), as a diff in a tab of their own. Unified, the removed lines sit above the
// added ones in one column; split, the old text is at the left and the new one at the right,
// with blank rows where one side has fewer lines so that rows face each other.
//
// The tab is a view of excerpts (multibuffer) of the two documents, so the new side stays
// editable when it is a file, and the diff follows edits and changes on disk. Unchanged lines
// far from a change are folded into a row that unfolds on a click. The split's left column is
// a second, read-only view of excerpts that scrolls with the right one. What is shown comes
// from diff_lines and diff_layout (text/diff.c); nothing is kept between runs.
#include "app/app.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "text/diff.h"
#include "workspace/local_history.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COMPARE_MAX_BYTES MB(4)
#define EXPAND_LINES 20
#define REBUILD_DELAY_NS 250000000ull // an edit waits this long before the rows follow it

typedef enum CRowKind {
    CROW_GAP,  // space above and below the text
    CROW_NOTE, // a line about the comparison: the same texts, binary, too big
    CROW_FOLD, // "N unchanged lines"
    CROW_PAD,  // split: where the other side has lines this side has not
} CRowKind;

// One blank row of a side, and what is drawn on it.
typedef struct CRow {
    u8 kind;
    u8 place;                // FOLD: DiffFoldPlace
    u32 old_a, new_a, count; // FOLD: the rows folded away, from old_a and new_a
    const char *text;        // NOTE
} CRow;

// What each excerpt of a side is.
typedef struct CPart {
    i32 hunk; // the change a removed, added or padding excerpt belongs to, else -1
    u32 row;  // EXCERPT_SPACE: its first CRow, else UINT32_MAX
} CPart;

typedef struct Compare Compare;

// One column of excerpts: the whole view unified, or one half of the split.
typedef struct CSide {
    Compare *c;
    bool left;
    OpenDoc *od; // whose multibuffer it fills; not owned
    Array(CRow) rows;
    Array(CPart) parts;
    ViewHooks hooks;
} CSide;

struct Compare {
    App *app;
    OpenDoc *od; // the tab's document: the unified view, or the right column of the split
    OpenDoc *old_doc, *new_doc;
    bool old_fixed, new_fixed; // a text taken once (a revision, the clipboard), not a file
    u8 layout;                 // CompareLayout
    bool ignore_space, word_diff, show_all;
    u32 context;
    DiffHunks hunks;
    usize old_edits, new_edits; // of the texts the hunks are of
    u64 edited_ns;
    u32 old_rows, new_rows, added, removed;
    bool binary, too_big;
    Array(u32) reveal; // pairs [a, b) of new rows shown beside the context
    bool build_due;
    Buffer *blank; // the buffer blank rows are said to be in
    CSide right, left;
    // The left column of the split.
    OpenDoc *left_od;
    Editor *left_ed;
    EditorView left_view;
    // Layout of the last frame.
    RectF bar, view_area, left_area;
    RectF b_unified, b_split, b_space, b_swap, b_prev, b_next;
};

static char g_selected[4096]; // the file "Select for Compare" chose

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static Compare *cmp_of(const Tab *t) {
    Compare *c = t && t->kind == TAB_TEXT && t->od ? t->od->compare : NULL;
    return c && c->od == t->od ? c : NULL;
}

bool compare_is(const Tab *t) {
    return cmp_of(t) != NULL;
}

static Compare *active(App *app) {
    return cmp_of(app_active_tab(app));
}

static Tab *g_found;
static const OpenDoc *g_want;
static void match_tab(App *app, Tab *t) {
    UNUSED(app);
    if (!g_found && t->od == g_want) g_found = t;
}

static Tab *tab_of(Compare *c) {
    g_found = NULL;
    g_want = c->od;
    app_each_tab(c->app, c->app->root_pane, match_tab);
    if (!g_found) app_each_tab(c->app, c->app->dock, match_tab);
    return g_found;
}

static Str base_name(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, slash, path.len);
}

// Rows of a text as diff_lines counts its lines: not the empty one after a final newline.
static u32 content_rows(const Buffer *b) {
    const Rope *rope = buf_text(b);
    u32 rows = rope_line_count(rope);
    if (rows > 1 && rope_line_start(rope, rows - 1) == rope_len(rope)) rows--;
    return buf_len(b) ? rows : 0;
}

static Str line_text(const Buffer *b, u32 row, Arena *arena) {
    const Rope *rope = buf_text(b);
    if (row >= rope_line_count(rope)) return S("");
    u32 start = rope_line_start(rope, row), end = rope_line_end(rope, row);
    char *p = arena_push(arena, (usize)(end - start) + 1, 1);
    return (Str){p, rope_read(rope, start, end, p)};
}

static bool looks_binary(Str s) {
    return s.len && memchr(s.ptr, 0, MIN(s.len, (usize)8000)) != NULL; // no text: no pointer
}

static Str readable(Arena *arena, Str s) {
    if (str_starts_with(s, S("\xEF\xBB\xBF"))) s = str_sub(s, 3, s.len);
    if (!utf8_valid(s)) s = utf8_sanitize(arena, s);
    return text_normalize_newlines(arena, s);
}

// What a side is called: its path in the project, or the title of a text.
static Str label_of(Compare *c, const OpenDoc *od, Arena *arena) {
    return app_display_path(c->app, od, arena);
}

// --- the changes ----------------------------------------------------------------------------

static void compute(Compare *c) {
    array_clear(&c->hunks);
    c->added = c->removed = 0;
    const Buffer *ob = c->old_doc->doc->buf, *nb = c->new_doc->doc->buf;
    c->old_edits = buf_text_edit_count(ob);
    c->new_edits = buf_text_edit_count(nb);
    c->old_rows = content_rows(ob);
    c->new_rows = content_rows(nb);
    c->too_big = buf_len(ob) > COMPARE_MAX_BYTES || buf_len(nb) > COMPARE_MAX_BYTES;
    c->binary = false;
    if (c->too_big) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str a = rope_to_str(buf_text(ob), scratch.arena), b = rope_to_str(buf_text(nb), scratch.arena);
    c->binary = looks_binary(a) || looks_binary(b);
    if (!c->binary) {
        if (c->ignore_space)
            diff_lines_ignoring_space(a, b, &c->hunks);
        else
            diff_lines(a, b, &c->hunks);
    }
    scratch_end(scratch);
    for (usize i = 0; i < c->hunks.len; i++) {
        c->added += c->hunks.items[i].new_count;
        c->removed += c->hunks.items[i].old_count;
    }
}

// Whether two lists of changes cover the same lines: then the rows need not be built again.
static bool same_shape(const DiffHunks *a, const DiffHunks *b) {
    if (a->len != b->len) return false;
    for (usize i = 0; i < a->len; i++) {
        const DiffHunk *x = &a->items[i], *y = &b->items[i];
        if (x->old_start != y->old_start || x->old_count != y->old_count ||
            x->new_start != y->new_start || x->new_count != y->new_count)
            return false;
    }
    return true;
}

// --- building the rows ----------------------------------------------------------------------

static void side_add_space(CSide *s, const CRow *rows, u32 n, i32 hunk) {
    if (!n) return;
    u32 first = (u32)s->rows.len;
    for (u32 i = 0; i < n; i++) array_push(&s->rows, rows[i]);
    multi_add_space(s->od->multi, s->c->blank, NULL, n, GAP_JOINED);
    array_push(&s->parts, ((CPart){hunk, first}));
}

static void side_add_rows(CSide *s, u8 kind, u32 n, i32 hunk) {
    for (u32 done = 0; done < n;) {
        CRow rows[64];
        u32 k = MIN(n - done, (u32)ARRAY_LEN(rows));
        for (u32 i = 0; i < k; i++) rows[i] = (CRow){.kind = kind};
        side_add_space(s, rows, k, hunk);
        done += k;
    }
}

static void side_add_text(CSide *s, OpenDoc *od, u32 first, u32 count, ExcerptKind kind, i32 hunk) {
    if (!count) return;
    multi_add(s->od->multi, od->doc->buf, od, first, first + count - 1, GAP_JOINED, kind);
    array_push(&s->parts, ((CPart){hunk, UINT32_MAX}));
}

static void side_note(CSide *s, const char *text) {
    CRow r = {.kind = CROW_NOTE, .text = text};
    side_add_space(s, &r, 1, -1);
}

static void side_clear(CSide *s) {
    if (s->od && s->od->multi) multi_clear(s->od->multi);
    array_clear(&s->rows);
    array_clear(&s->parts);
}

static const char *note_of(const Compare *c) {
    if (c->too_big) return "Over 4 MB: not compared.";
    if (c->binary) return "A binary file: its content is not compared.";
    if (!c->hunks.len)
        return c->ignore_space ? "The two texts are the same, apart from blanks."
                               : "The two texts are the same.";
    return NULL;
}

// Where the cursor of an editor of excerpts is in its source, to come back to after a rebuild.
typedef struct SidePlace {
    const Buffer *buf;
    u32 at;
    bool ok;
} SidePlace;

static SidePlace place_of(MultiBuffer *m, Editor *ed) {
    SidePlace p = {0};
    Excerpt ex;
    if (ed && m && multi_to_source(m, sel_head(editor_primary(ed)), &ex, &p.at)) {
        p.buf = ex.source;
        p.ok = ex.kind != EXCERPT_SPACE;
    }
    return p;
}

static bool restore_place(MultiBuffer *m, Editor *ed, SidePlace p) {
    u32 back;
    if (!p.ok || !multi_from_source(m, p.buf, p.at, &back)) return false;
    editor_set_cursor(ed, back);
    return true;
}

static u32 first_change(const CSide *s) {
    for (usize i = 0; i < s->parts.len; i++)
        if (s->parts.items[i].hunk >= 0) return multi_excerpt(s->od->multi, (u32)i).start;
    return 0;
}

static void rebuild(Compare *c) {
    App *app = c->app;
    Tab *t = tab_of(c);
    c->build_due = false;
    bool split = c->layout == COMPARE_SPLIT && c->left_od;
    SidePlace right_was = place_of(c->od->multi, t ? t->ed : NULL);
    SidePlace left_was = split ? place_of(c->left_od->multi, c->left_ed) : (SidePlace){0};
    f64 scroll = t ? t->view.target_y : 0;
    bool first = !c->right.parts.len;
    side_clear(&c->right);
    side_clear(&c->left);
    CRow gap = {.kind = CROW_GAP};
    side_add_space(&c->right, &gap, 1, -1);
    if (split) side_add_space(&c->left, &gap, 1, -1);
    const char *note = note_of(c);
    if (note) {
        side_note(&c->right, note);
        if (split) side_note(&c->left, note);
    } else {
        DiffBlocks blocks = {0};
        u32 all[2] = {0, UINT32_MAX};
        diff_layout(c->hunks.items, (u32)c->hunks.len, c->old_rows, c->new_rows, c->context,
                    c->show_all ? all : c->reveal.items, c->show_all ? 2 : (u32)c->reveal.len,
                    &blocks);
        for (usize i = 0; i < blocks.len; i++) {
            DiffBlock k = blocks.items[i];
            i32 h = (i32)k.hunk;
            switch ((DiffBlockKind)k.kind) {
            case DIFF_SAME:
                side_add_text(&c->right, c->new_doc, k.new_start, k.new_count, EXCERPT_TEXT, -1);
                if (split)
                    side_add_text(&c->left, c->old_doc, k.old_start, k.old_count, EXCERPT_TEXT, -1);
                break;
            case DIFF_CHANGE:
                if (split) {
                    side_add_text(&c->left, c->old_doc, k.old_start, k.old_count, EXCERPT_DELETED,
                                  h);
                    if (k.new_count > k.old_count)
                        side_add_rows(&c->left, CROW_PAD, k.new_count - k.old_count, h);
                    side_add_text(&c->right, c->new_doc, k.new_start, k.new_count, EXCERPT_ADDED,
                                  h);
                    if (k.old_count > k.new_count)
                        side_add_rows(&c->right, CROW_PAD, k.old_count - k.new_count, h);
                } else {
                    side_add_text(&c->right, c->old_doc, k.old_start, k.old_count, EXCERPT_DELETED,
                                  h);
                    side_add_text(&c->right, c->new_doc, k.new_start, k.new_count, EXCERPT_ADDED,
                                  h);
                }
                break;
            case DIFF_FOLD: {
                CRow r = {.kind = CROW_FOLD,
                          .place = k.place,
                          .old_a = k.old_start,
                          .new_a = k.new_start,
                          .count = k.new_count};
                side_add_space(&c->right, &r, 1, -1);
                if (split) side_add_space(&c->left, &r, 1, -1);
                break;
            }
            }
        }
        array_free(&blocks);
    }
    CRow end[2] = {gap, gap};
    side_add_space(&c->right, end, 2, -1);
    if (split) side_add_space(&c->left, end, 2, -1);
    // Only the new side of a file takes edits; the old side is shown, never changed here.
    MultiBuffer *m = c->od->multi;
    multi_protect(m, c->blank);
    multi_protect(m, c->old_doc->doc->buf);
    if (c->new_fixed) multi_protect(m, c->new_doc->doc->buf);
    if (split) {
        MultiBuffer *lm = c->left_od->multi;
        multi_protect(lm, c->blank);
        multi_protect(lm, c->old_doc->doc->buf);
        multi_protect(lm, c->new_doc->doc->buf);
        if (!restore_place(lm, c->left_ed, left_was)) editor_set_cursor(c->left_ed, 0);
    }
    if (t) {
        if (restore_place(m, t->ed, right_was) && !first) {
            t->view.target_y = t->view.scroll_y = scroll;
        } else {
            editor_set_cursor(t->ed, first_change(&c->right));
            t->view.seen_revision = 0;
        }
    }
    app->dirty = true;
}

// --- where things are -----------------------------------------------------------------------

// The part an offset of a side is in, and the CRow when it is a blank one.
static CRow *row_at(CSide *s, u32 offset, i32 *part) {
    MultiBuffer *m = s->od ? s->od->multi : NULL;
    i32 p = m ? multi_excerpt_at(m, offset) : -1;
    if (part) *part = p;
    if (p < 0 || (usize)p >= s->parts.len) return NULL;
    CPart *pi = &s->parts.items[p];
    if (pi->row == UINT32_MAX) return NULL;
    Excerpt ex = multi_excerpt(m, (u32)p);
    u32 index = offset >= ex.start ? offset - ex.start : 0;
    u32 row = pi->row + index;
    // A block of rows ends where the next part's rows start.
    u32 end = (u32)s->rows.len;
    for (usize k = (usize)p + 1; k < s->parts.len; k++)
        if (s->parts.items[k].row != UINT32_MAX) {
            end = s->parts.items[k].row;
            break;
        }
    return row < end ? &s->rows.items[row] : &s->rows.items[end - 1];
}

// The offset of the row under a point of a view, or false over a gap.
static bool offset_under(EditorView *view, f32 y, u32 *offset, f32 *row_y) {
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(y - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap) return false;
    *offset = dmap_point_to_offset(editor_display(view->ed), (DisplayPoint){drow, 0});
    *row_y = view->area.y + (f32)(eview_row_y(view, drow) - floor(view->scroll_y));
    return true;
}

// --- drawing --------------------------------------------------------------------------------

static f32 ui_base(App *app, f32 y, f32 h) {
    FontMetrics um = fontset_metrics(app->ui_fonts);
    return y + roundf((h - um.line_height) * 0.5f) + um.baseline;
}

// An arrow up or down for the rows that unfold.
static void arrow(App *app, f32 cx, f32 cy, bool up, Color c) {
    Renderer *r = app->renderer;
    f32 s = px(app, 7);
    u32 steps = (u32)MAX(s / 1.5f, 3);
    for (u32 i = 0; i < steps; i++) {
        f32 t = (f32)i / (f32)steps, w = s * (up ? t : 1 - t) + px(app, 1);
        gfx_rect(r,
                 (RectF){cx - w * 0.5f, cy - s * 0.5f + (f32)i * s / (f32)steps, w,
                         ceilf(s / (f32)steps)},
                 c);
    }
}

static bool hook_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    CSide *s = user;
    Compare *c = s->c;
    App *app = c->app;
    CRow *row = row_at(s, offset, NULL);
    if (!row) return false;
    f32 lh = view->line_h;
    RectF full = {view->area.x, y, view->area.w, lh};
    f32 base = ui_base(app, y, lh);
    switch ((CRowKind)row->kind) {
    case CROW_GAP:
        break;
    case CROW_NOTE:
        draw_text(r, app->ui_fonts, str_from_cstr(row->text), view->text_x, base, g_theme.dim,
                  full.x, full.x + full.w);
        break;
    case CROW_PAD:
        // Nothing of this side faces the other side's lines here.
        gfx_rect(
            r,
            (RectF){view->text_x - px(app, 4), y, full.x + full.w - view->text_x + px(app, 4), lh},
            color_alpha(g_theme.dim, 0.07f));
        break;
    case CROW_FOLD: {
        bool hover = rect_contains(full, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect(r, full, hover ? g_theme.line_highlight : color_alpha(g_theme.accent, 0.06f));
        f32 cx = view->area.x + px(app, 18), cy = y + lh * 0.5f;
        if (row->place == DIFF_FOLD_BETWEEN) {
            arrow(app, cx, cy - lh * 0.22f, false, g_theme.dim);
            arrow(app, cx, cy + lh * 0.22f, true, g_theme.dim);
        } else {
            arrow(app, cx, cy, row->place == DIFF_FOLD_ABOVE, g_theme.dim);
        }
        // The last line folded away, as git diff shows the function a hunk is in.
        const OpenDoc *od = s->left ? c->old_doc : c->new_doc;
        u32 last = (s->left ? row->old_a : row->new_a) + row->count;
        if (row->place != DIFF_FOLD_BELOW && row->count) {
            ArenaMark scratch = scratch_begin(NULL);
            Str line = line_text(od->doc->buf, last - 1, scratch.arena);
            draw_text(r, fonts, str_trim(line), view->text_x, y + fontset_metrics(fonts).baseline,
                      g_theme.dim, view->text_x, full.x + full.w * 0.45f);
            scratch_end(scratch);
        }
        char label[64];
        snprintf(label, sizeof label, "%u unchanged line%s", row->count,
                 row->count == 1 ? "" : "s");
        draw_text(r, app->ui_fonts, str_from_cstr(label), full.x + full.w * 0.5f, base, g_theme.dim,
                  full.x, full.x + full.w);
        break;
    }
    }
    return true;
}

// The words that changed in a removed or added row: the row is paired with the row at the same
// place of the change on the other side, as git diff --word-diff does.
static u32 hook_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap) {
    UNUSED(view);
    CSide *s = user;
    Compare *c = s->c;
    if (!c->word_diff) return 0;
    MultiBuffer *m = s->od->multi;
    i32 p = multi_excerpt_at(m, row_start);
    if (p < 0 || (usize)p >= s->parts.len) return 0;
    CPart *pi = &s->parts.items[p];
    if (pi->hunk < 0 || (usize)pi->hunk >= c->hunks.len) return 0;
    DiffHunk h = c->hunks.items[pi->hunk];
    Excerpt ex;
    u32 src;
    if (!multi_to_source(m, row_start, &ex, &src)) return 0;
    if (ex.kind != EXCERPT_ADDED && ex.kind != EXCERPT_DELETED) return 0;
    bool removed = ex.kind == EXCERPT_DELETED;
    const Rope *rope = buf_text(ex.source);
    u32 row = rope_offset_to_point(rope, src).row;
    u32 start = removed ? h.old_start : h.new_start;
    if (row < start) return 0;
    u32 k = row - start;
    if (k >= (removed ? h.new_count : h.old_count)) return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str mine = line_text(ex.source, row, scratch.arena);
    Str other = removed ? line_text(c->new_doc->doc->buf, h.new_start + k, scratch.arena)
                        : line_text(c->old_doc->doc->buf, h.old_start + k, scratch.arena);
    DiffSpans a = {0}, b = {0};
    u32 n = 0;
    if (diff_words(removed ? mine : other, removed ? other : mine, &a, &b)) {
        DiffSpans *own = removed ? &a : &b;
        u32 line_start = ex.start + (rope_line_start(rope, row) - ex.source_start);
        for (usize i = 0; i < own->len && n < cap; i++) {
            u32 s0 = MAX(line_start + own->items[i].start, row_start);
            u32 e0 = MIN(line_start + own->items[i].end, row_end);
            if (e0 > s0) starts[n] = s0, ends[n++] = e0;
        }
    }
    array_free(&a);
    array_free(&b);
    scratch_end(scratch);
    return n;
}

static f32 pill(App *app, f32 x, RectF row, const char *label, RectF *out, bool on) {
    Str t = str_from_cstr(label);
    f32 w = ceilf(text_width(app->ui_fonts, t)) + px(app, 18);
    *out = (RectF){x, row.y + px(app, 4), w, row.h - px(app, 8)};
    bool hover = rect_contains(*out, app->assist.mouse_x, app->assist.mouse_y);
    gfx_rect_styled(app->renderer, *out,
                    on      ? g_theme.line_highlight
                    : hover ? color_alpha(g_theme.line_highlight, 0.6f)
                            : color_alpha(g_theme.panel, 0),
                    px(app, 6), on ? MAX(1, px(app, 1)) : 0, g_theme.panel_border);
    draw_text(app->renderer, app->ui_fonts, t, x + px(app, 9), ui_base(app, out->y, out->h),
              on ? g_theme.text : g_theme.dim, x, x + w);
    return x + w + px(app, 4);
}

// A side's name: its icon, the name in bold, its folder dim.
static f32 draw_label(Compare *c, const OpenDoc *od, f32 x, RectF row, f32 limit, Color color) {
    App *app = c->app;
    Renderer *r = app->renderer;
    ArenaMark scratch = scratch_begin(NULL);
    Str label = label_of(c, od, scratch.arena);
    Str name = base_name(label), folder = str_sub(label, 0, label.len - name.len);
    f32 base = ui_base(app, row.y, row.h);
    x += file_icon_draw(app, od->path ? str_from_cstr(od->path) : name, false, false, x, row.y,
                        row.h, g_theme.dim) +
         px(app, 4);
    x = draw_text_styled(r, app->ui_fonts, name, x, base, color, row.x, limit, FONT_BOLD);
    if (folder.len)
        x = draw_text(r, app->ui_fonts, folder, x + px(app, 8), base, g_theme.dim, row.x, limit);
    scratch_end(scratch);
    return x;
}

static void draw_bar(Compare *c) {
    App *app = c->app;
    Renderer *r = app->renderer;
    RectF bar = c->bar;
    gfx_rect(r, bar, g_theme.background);
    f32 row_h = bar.h * 0.5f;
    RectF top = {bar.x, bar.y, bar.w, row_h}, low = {bar.x, bar.y + row_h, bar.w, row_h};
    f32 base = ui_base(app, top.y, top.h);
    char counts[48];
    snprintf(counts, sizeof counts, "+%u  -%u", c->added, c->removed);
    f32 cw = ceilf(text_width(app->ui_fonts, str_from_cstr(counts)));
    f32 right = bar.x + bar.w - px(app, 14) - cw;
    if (c->layout == COMPARE_SPLIT && c->left_area.w > 0) {
        // Each name above its column.
        f32 mid = c->left_area.x + c->left_area.w;
        draw_label(c, c->old_doc, c->left_area.x + px(app, 14), top, mid - px(app, 8), g_theme.bad);
        draw_label(c, c->new_doc, mid + px(app, 14), top, right - px(app, 10), g_theme.good);
    } else {
        f32 x =
            draw_label(c, c->old_doc, bar.x + px(app, 14), top, bar.x + bar.w * 0.45f, g_theme.bad);
        x = draw_text(r, app->ui_fonts, S("  →  "), x, base, g_theme.dim, bar.x, right);
        draw_label(c, c->new_doc, x, top, right - px(app, 10), g_theme.good);
    }
    char add[16], del[16];
    snprintf(add, sizeof add, "+%u", c->added);
    snprintf(del, sizeof del, "-%u", c->removed);
    f32 x = draw_text(r, app->ui_fonts, str_from_cstr(add), right, base, g_theme.good, bar.x,
                      bar.x + bar.w);
    draw_text(r, app->ui_fonts, str_from_cstr(del), x + px(app, 6), base, g_theme.bad, bar.x,
              bar.x + bar.w);
    // The second row: the two layouts, blanks, the sides, and moving between changes.
    x = bar.x + px(app, 10);
    x = pill(app, x, low, "Unified", &c->b_unified, c->layout == COMPARE_UNIFIED);
    x = pill(app, x, low, "Split", &c->b_split, c->layout == COMPARE_SPLIT);
    x += px(app, 12);
    x = pill(app, x, low, "Ignore Whitespace", &c->b_space, c->ignore_space);
    x = pill(app, x, low, "Swap", &c->b_swap, false);
    char changes[48];
    u32 n = (u32)c->hunks.len;
    snprintf(changes, sizeof changes, "%u change%s", n, n == 1 ? "" : "s");
    draw_text(r, app->ui_fonts, str_from_cstr(changes), x + px(app, 12), ui_base(app, low.y, low.h),
              g_theme.dim, bar.x, bar.x + bar.w);
    f32 nw = ceilf(text_width(app->ui_fonts, S("Next"))) + px(app, 18);
    f32 pw = ceilf(text_width(app->ui_fonts, S("Previous"))) + px(app, 18);
    f32 px0 = bar.x + bar.w - px(app, 14) - nw - pw - px(app, 4);
    if (px0 > x + px(app, 100)) {
        f32 nx = pill(app, px0, low, "Previous", &c->b_prev, false);
        pill(app, nx, low, "Next", &c->b_next, false);
    } else {
        c->b_prev = c->b_next = (RectF){0};
    }
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - MAX(1, px(app, 1)), bar.w, MAX(1, px(app, 1))},
             g_theme.gutter_line);
}

// --- the split's left column ----------------------------------------------------------------

static void left_make(Compare *c) {
    if (c->left_od) return;
    App *app = c->app;
    Document *doc = doc_new(1);
    buf_free(doc->buf);
    MultiBuffer *m = multi_new();
    doc->buf = multi_buffer(m);
    c->left_od = app_add_virtual(app, doc, "Compare (old side)");
    c->left_od->multi = m;
    c->left_od->compare = c; // for the refusal of an edit; c->od says whose tab it is
    // The sources are listed for the width of the line numbers, not held: the tab holds them,
    // and closing it counts its own holds to ask about unsaved changes.
    array_push(&c->left_od->sources, c->old_doc);
    if (c->new_doc != c->old_doc) array_push(&c->left_od->sources, c->new_doc);
    c->left.od = c->left_od;
    c->left_ed = editor_new(doc->buf);
    eview_init(&c->left_view, c->left_ed);
    c->left_view.od = c->left_od;
    c->left_view.hooks = &c->left.hooks;
}

static void left_free(Compare *c) {
    if (!c->left_od) return;
    App *app = c->app;
    if (app->focus == FOCUS_COMPARE) app->focus = FOCUS_EDITOR;
    free(c->left_view.runs);
    free(c->left_view.bands);
    editor_free(c->left_ed);
    c->left_ed = NULL;
    OpenDoc *od = c->left_od;
    c->left_od = NULL;
    c->left.od = NULL;
    array_clear(&c->left.rows);
    array_clear(&c->left.parts);
    od->compare = NULL;
    array_clear(&od->sources); // listed, never held: nothing to let go
    app_drop_doc(app, od);
}

// --- layout and drawing of the tab ----------------------------------------------------------

RectF compare_layout(App *app, Tab *t, RectF content) {
    Compare *c = cmp_of(t);
    if (!c) return review_layout(app, t, content);
    FontMetrics um = fontset_metrics(app->ui_fonts);
    f32 bar_h = 2 * (um.line_height + px(app, 14));
    c->bar = (RectF){content.x, content.y, content.w, bar_h};
    c->view_area = (RectF){content.x, content.y + bar_h, content.w, content.h - bar_h};
    c->left_area = (RectF){0};
    if (c->layout != COMPARE_SPLIT || !c->left_od) return c->view_area;
    // Rows face each other only if neither side wraps.
    t->view.wrap = false;
    f32 line = MAX(1, px(app, 1));
    f32 half = floorf((c->view_area.w - line) * 0.5f);
    c->left_area = (RectF){c->view_area.x, c->view_area.y, half, c->view_area.h};
    return (RectF){c->view_area.x + half + line, c->view_area.y, c->view_area.w - half - line,
                   c->view_area.h};
}

static void draw_left(Compare *c, Tab *t, bool focused) {
    App *app = c->app;
    Renderer *r = app->renderer;
    EditorView *lv = &c->left_view;
    lv->wrap = false;
    lv->tab_width = t->view.tab_width;
    lv->path_skip = t->view.path_skip;
    lv->focused = focused && app->focus == FOCUS_COMPARE;
    lv->scrollbar_alpha = 0; // the right column's bar scrolls both
    lv->hooks = &c->left.hooks;
    // The two columns scroll together; the left one leads while it has the keyboard.
    lv->scroll_x = t->view.scroll_x;
    lv->scroll_y = t->view.scroll_y;
    lv->target_x = t->view.target_x;
    lv->target_y = t->view.target_y;
    eview_update(lv, 0, fontset_metrics(app->fonts), c->left_area, app->scale, app->now_ns);
    if (app->focus == FOCUS_COMPARE &&
        (lv->target_y != t->view.target_y || lv->target_x != t->view.target_x)) {
        t->view.target_y = lv->target_y;
        t->view.target_x = lv->target_x;
        app->dirty = true;
    }
    gfx_clip(r, &c->left_area);
    eview_draw(lv, r, app->fonts, app->scale, app->now_ns);
    gfx_clip(r, NULL);
    f32 line = MAX(1, px(app, 1));
    gfx_rect(r, (RectF){c->left_area.x + c->left_area.w, c->left_area.y, line, c->left_area.h},
             g_theme.gutter_line);
}

void compare_draw(App *app, Tab *t, bool focused) {
    Compare *c = cmp_of(t);
    if (!c) return;
    Renderer *r = app->renderer;
    if (c->build_due) {
        rebuild(c);
        eview_update(&t->view, 0, fontset_metrics(app->fonts), t->view.area, app->scale,
                     app->now_ns);
    }
    draw_bar(c);
    t->view.lsp = NULL;
    t->view.tokens = NULL;
    t->view.token_count = 0;
    t->view.focused = focused && app->focus == FOCUS_EDITOR;
    t->view.scrollbar_alpha = app_scrollbar_alpha(app, t);
    t->view.hooks = &c->right.hooks;
    if (c->layout == COMPARE_SPLIT && c->left_area.w > 0) draw_left(c, t, focused);
    RectF area = t->view.area;
    gfx_clip(r, &area);
    eview_draw(&t->view, r, app->fonts, app->scale, app->now_ns);
    gfx_clip(r, NULL);
}

// --- input ----------------------------------------------------------------------------------

static void expand(Compare *c, const CRow *row, int how) {
    u32 a = row->new_a, b = row->new_a + row->count;
    if (how < 0) a = b > EXPAND_LINES && b - EXPAND_LINES > a ? b - EXPAND_LINES : a; // above
    if (how > 0) b = MIN(b, a + EXPAND_LINES);                                        // below
    array_push(&c->reveal, a);
    array_push(&c->reveal, b);
    c->build_due = true;
}

// A click on a row of a side: a fold opens, all of it or 20 lines from the arrows' column.
static bool click_side(Compare *c, CSide *s, EditorView *view, f32 x, f32 y) {
    u32 offset;
    f32 row_y;
    if (!offset_under(view, y, &offset, &row_y)) return false;
    CRow *row = row_at(s, offset, NULL);
    if (!row) return false;
    if (row->kind == CROW_FOLD) {
        int how = 0;
        if (x < view->text_x)
            how = row->place == DIFF_FOLD_ABOVE     ? -1
                  : row->place == DIFF_FOLD_BELOW   ? 1
                  : y < row_y + view->line_h * 0.5f ? 1
                                                    : -1;
        expand(c, row, how);
    }
    return true;
}

static void set_layout(Compare *c, u8 layout);
static void swap_sides(Compare *c);
static void toggle_space(Compare *c);
static void go_change(Compare *c, int step);

bool compare_mouse_down(App *app, Tab *t, const Event *ev) {
    Compare *c = cmp_of(t);
    if (!c) return false;
    f32 x = ev->x, y = ev->y;
    app->dirty = true;
    if (rect_contains(c->bar, x, y)) {
        if (rect_contains(c->b_unified, x, y)) set_layout(c, COMPARE_UNIFIED);
        if (rect_contains(c->b_split, x, y)) set_layout(c, COMPARE_SPLIT);
        if (rect_contains(c->b_space, x, y)) toggle_space(c);
        if (rect_contains(c->b_swap, x, y)) swap_sides(c);
        if (rect_contains(c->b_prev, x, y)) go_change(c, -1);
        if (rect_contains(c->b_next, x, y)) go_change(c, 1);
        return true;
    }
    if (c->left_area.w > 0 && rect_contains(c->left_area, x, y)) {
        if (ev->button != 1) return false;
        if (click_side(c, &c->left, &c->left_view, x, y)) return true;
        app->focus = FOCUS_COMPARE;
        editor_set_time(c->left_ed, app->now_ns / 1000000);
        eview_mouse_down(&c->left_view, x, y, ev->clicks, (ev->mods & MOD_SHIFT) != 0,
                         (ev->mods & MOD_ALT) != 0);
        app->drag_tab = t;
        return true;
    }
    if (!rect_contains(t->view.area, x, y)) return false;
    if (app->focus == FOCUS_COMPARE) app->focus = FOCUS_EDITOR;
    return click_side(c, &c->right, &t->view, x, y);
}

bool compare_mouse_drag(App *app, Tab *t, f32 x, f32 y) {
    Compare *c = cmp_of(t);
    if (!c || !c->left_od || !c->left_view.drag) return false;
    eview_mouse_drag(&c->left_view, x, y);
    app->dirty = true;
    return true;
}

void compare_mouse_up(App *app, Tab *t) {
    Compare *c = cmp_of(t);
    UNUSED(app);
    if (c && c->left_od) eview_mouse_up(&c->left_view);
}

Editor *compare_editor(App *app) {
    Compare *c = active(app);
    return c && c->left_od && c->layout == COMPARE_SPLIT ? c->left_ed : NULL;
}

bool compare_refused(App *app, OpenDoc *od) {
    Compare *c = od->compare;
    if (!c) return false;
    // Where the cursor is says which side the edit was for.
    bool left = od != c->od;
    Tab *t = left ? NULL : tab_of(c);
    Excerpt ex;
    u32 at;
    if (t && multi_to_source(od->multi, sel_head(editor_primary(t->ed)), &ex, &at))
        left = ex.kind == EXCERPT_DELETED || ex.source != c->new_doc->doc->buf;
    app_set_status(app, left || c->new_fixed
                            ? "this side of the comparison cannot be changed here"
                            : "an edit has to stay inside the lines of the new side");
    return true;
}

// --- every loop -----------------------------------------------------------------------------

static void tick_one(Compare *c) {
    App *app = c->app;
    usize oe = buf_text_edit_count(c->old_doc->doc->buf);
    usize ne = buf_text_edit_count(c->new_doc->doc->buf);
    if (oe != c->old_edits || ne != c->new_edits) {
        if (!c->edited_ns) c->edited_ns = app->now_ns;
        if (app->now_ns - c->edited_ns >= REBUILD_DELAY_NS) {
            c->edited_ns = 0;
            DiffHunks was = c->hunks;
            bool note = note_of(c) != NULL;
            c->hunks = (DiffHunks){0};
            compute(c);
            if (!same_shape(&was, &c->hunks) || note != (note_of(c) != NULL)) c->build_due = true;
            array_free(&was);
            app->dirty = true;
        }
    }
    if (c->build_due) rebuild(c);
}

void compare_tick(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->compare && od->compare->od == od) tick_one(od->compare);
    }
}

void compare_doc_free(App *app, OpenDoc *od) {
    Compare *c = od->compare;
    if (!c || c->od != od) return; // the left column goes with its comparison
    left_free(c);
    array_free(&c->hunks);
    array_free(&c->reveal);
    array_free(&c->right.rows);
    array_free(&c->right.parts);
    array_free(&c->left.rows);
    array_free(&c->left.parts);
    if (od->multi) multi_clear(od->multi); // its excerpts point into the blank buffer
    buf_free(c->blank);
    if (app->focus == FOCUS_COMPARE) app->focus = FOCUS_EDITOR;
    free(c);
    od->compare = NULL;
}

// --- opening --------------------------------------------------------------------------------

static void set_title(Compare *c) {
    ArenaMark scratch = scratch_begin(NULL);
    Str a = base_name(label_of(c, c->old_doc, scratch.arena));
    Str b = base_name(label_of(c, c->new_doc, scratch.arena));
    char title[600];
    snprintf(title, sizeof title, "%.*s ↔ %.*s", (int)MIN(a.len, 280), a.ptr, (int)MIN(b.len, 280),
             b.ptr);
    free(c->od->title);
    c->od->title = strdup(title);
    ASSERT(c->od->title);
    scratch_end(scratch);
}

static void status_of(Compare *c) {
    App *app = c->app;
    const char *note = note_of(c);
    if (note)
        app_set_status(app, "compare: %s", note);
    else
        app_set_status(app, "compare: %zu change%s, +%u -%u", c->hunks.len,
                       c->hunks.len == 1 ? "" : "s", c->added, c->removed);
}

// Opens a comparison of two documents in a new tab. A fixed side is a text taken once.
static Compare *open_docs(App *app, OpenDoc *old_doc, bool old_fixed, OpenDoc *new_doc,
                          bool new_fixed) {
    Tab *t = multi_tab_new(app, "Compare");
    Compare *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->app = app;
    c->od = t->od;
    c->old_doc = old_doc;
    c->new_doc = new_doc;
    c->old_fixed = old_fixed;
    c->new_fixed = new_fixed;
    const CompareSettings *cs = &app->settings.compare;
    c->layout = cs->layout;
    c->context = cs->context;
    c->word_diff = cs->word_diff;
    c->ignore_space = cs->ignore_whitespace;
    c->blank = buf_new(1, S(""));
    c->right = (CSide){.c = c, .left = false, .od = t->od};
    c->left = (CSide){.c = c, .left = true};
    c->right.hooks = (ViewHooks){.user = &c->right, .gap_row = hook_gap_row, .words = hook_words};
    c->left.hooks = (ViewHooks){.user = &c->left, .gap_row = hook_gap_row, .words = hook_words};
    t->od->compare = c;
    t->view.hooks = &c->right.hooks;
    multi_hold(t->od, old_doc);
    multi_hold(t->od, new_doc);
    if (c->layout == COMPARE_SPLIT) left_make(c);
    set_title(c);
    compute(c);
    rebuild(c);
    app->focus = FOCUS_EDITOR;
    status_of(c);
    return c;
}

// A text taken once, shown as the file at like_path would be.
static OpenDoc *fixed_doc(App *app, Str text, const char *title, const char *like_path) {
    ArenaMark scratch = scratch_begin(NULL);
    OpenDoc *od = app_add_revision(app, readable(scratch.arena, text), title, like_path);
    scratch_end(scratch);
    return od;
}

// A file's document: the open one, or one loaded without a tab. NULL, with the reason said,
// when it cannot be compared.
static OpenDoc *file_doc(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    Str p = str_trim(str_from_cstr(path));
    const char *home = getenv("HOME");
    if (str_starts_with(p, S("~/")) && home)
        p = str_fmt(scratch.arena, "%s/%.*s", home, (int)(p.len - 2), p.ptr + 2);
    char *abs = app_absolute_path(app, str_cstr(scratch.arena, p));
    FileInfo info = os_file_info(abs);
    OpenDoc *od = NULL;
    if (!info.exists)
        app_set_status(app, "compare: %s does not exist", abs);
    else if (info.is_dir)
        app_set_status(app, "compare: %s is a folder; compare takes two files", abs);
    else if (info.size > COMPARE_MAX_BYTES && !app_find_doc(app, abs))
        app_set_status(app, "compare: %s is over 4 MB", abs);
    else if (!(od = app_load_light(app, abs)))
        app_set_status(app, "compare: %s cannot be read as text", abs);
    else if (od->load) {
        app_set_status(app, "compare: %s is still loading", abs);
        od = NULL;
    }
    free(abs);
    scratch_end(scratch);
    return od;
}

// A document loaded only for the comparison goes when nothing holds it.
static void drop_unused(App *app, OpenDoc *od) {
    if (od && !od->views && !od->refs) app_drop_doc(app, od);
}

bool compare_files(App *app, const char *old_path, const char *new_path) {
    OpenDoc *a = file_doc(app, old_path);
    OpenDoc *b = a ? file_doc(app, new_path) : NULL;
    if (!a || !b) {
        drop_unused(app, a);
        return false;
    }
    open_docs(app, a, false, b, false);
    return true;
}

void compare_with_text(App *app, Str old_text, const char *old_title, OpenDoc *new_doc) {
    const char *like = new_doc->path ? new_doc->path : old_title;
    OpenDoc *a = fixed_doc(app, old_text, old_title, like);
    open_docs(app, a, true, new_doc, false);
}

// --- actions --------------------------------------------------------------------------------

static void set_layout(Compare *c, u8 layout) {
    if (c->layout == layout) return;
    c->layout = layout;
    if (layout == COMPARE_SPLIT) {
        left_make(c);
    } else if (c->app->focus == FOCUS_COMPARE) {
        c->app->focus = FOCUS_EDITOR;
    }
    if (layout == COMPARE_UNIFIED && c->left_od) side_clear(&c->left);
    // Unified, the view wraps again as the settings say.
    Tab *t = tab_of(c);
    if (t && layout == COMPARE_UNIFIED) t->view.wrap = c->app->settings.soft_wrap;
    c->build_due = true;
    c->app->dirty = true;
}

static void swap_sides(Compare *c) {
    OpenDoc *od = c->old_doc;
    c->old_doc = c->new_doc;
    c->new_doc = od;
    bool f = c->old_fixed;
    c->old_fixed = c->new_fixed;
    c->new_fixed = f;
    array_clear(&c->reveal); // rows of the new side, which has changed
    // What the cursor was on is on the other side now: start from the first change.
    side_clear(&c->right);
    set_title(c);
    compute(c);
    c->build_due = true;
    status_of(c);
}

static void toggle_space(Compare *c) {
    c->ignore_space = !c->ignore_space;
    compute(c);
    c->build_due = true;
    status_of(c);
}

// The next or previous change from the cursor, in the column that has the keyboard.
static void go_change(Compare *c, int step) {
    App *app = c->app;
    Tab *t = tab_of(c);
    if (!t) return;
    bool left = app->focus == FOCUS_COMPARE && c->left_od && c->layout == COMPARE_SPLIT;
    CSide *s = left ? &c->left : &c->right;
    Editor *ed = left ? c->left_ed : t->ed;
    MultiBuffer *m = s->od->multi;
    i32 here = multi_excerpt_at(m, sel_head(editor_primary(ed)));
    i32 n = (i32)s->parts.len;
    i32 cur = here >= 0 && here < n ? s->parts.items[here].hunk : -1;
    i32 found = -1;
    for (i32 p = here + step; p >= 0 && p < n; p += step) {
        i32 h = s->parts.items[p].hunk;
        if (h < 0 || h == cur) continue;
        found = p;
        // Going up, the first part of that change.
        while (step < 0 && found > 0 && s->parts.items[found - 1].hunk == h) found--;
        break;
    }
    if (found < 0) {
        app_set_status(app, step > 0 ? "compare: no change below" : "compare: no change above");
        return;
    }
    editor_set_cursor(ed, multi_excerpt(m, (u32)found).start);
    if (left)
        c->left_view.seen_revision = 0;
    else
        t->view.seen_revision = 0;
    app->dirty = true;
}

// The file of the active tab, or the one selected in the tree.
static bool target_path(App *app, Arena *arena, Str *abs) {
    bool is_dir, is_root;
    Tab *t = app_active_tab(app);
    if (app->focus != FOCUS_TREE && compare_is(t)) {
        Compare *c = cmp_of(t);
        if (!c->new_doc->path) return false;
        *abs = str_dup(arena, str_from_cstr(c->new_doc->path));
        return true;
    }
    return files_target(app, arena, abs, &is_dir, &is_root) && !is_dir;
}

// The active tab's document when it can be the new side: text, and not a comparison.
static OpenDoc *active_doc(App *app) {
    Tab *t = app_active_tab(app);
    if (!t || t->kind != TAB_TEXT || t->od->multi || t->od->load) return NULL;
    return t->od;
}

static char g_first[4096]; // compare-files: the old side, while the new one is asked for

// What a file picker answered: a typed path that starts at the root or at home wins over the
// file the typing happens to match.
static void answer_path(const PickItem *item, Str text, char *out, usize cap) {
    text = str_trim(text);
    bool typed = str_starts_with(text, S("/")) || str_starts_with(text, S("~/"));
    if (typed || !item->label[0])
        snprintf(out, cap, "%.*s", (int)MIN(text.len, cap - 1), text.ptr);
    else
        snprintf(out, cap, "%s", item->label);
}

static void pick_free(App *app) {
    app->picker.free_text = true; // a path outside the project can be typed
}

static void second_answer(App *app, const PickItem *item, Str text) {
    char path[4096];
    answer_path(item, text, path, sizeof path);
    if (path[0]) compare_files(app, g_first, path);
}

static void first_answer(App *app, const PickItem *item, Str text) {
    answer_path(item, text, g_first, sizeof g_first);
    if (!g_first[0]) return;
    picker_open(app, PICK_FILES, "Compare with: the new side", second_answer);
    pick_free(app);
}

static void with_answer(App *app, const PickItem *item, Str text) {
    char path[4096];
    answer_path(item, text, path, sizeof path);
    if (!path[0]) return;
    OpenDoc *nd = active_doc(app);
    OpenDoc *od = file_doc(app, path);
    if (!od) return;
    if (!nd) {
        drop_unused(app, od);
        app_set_status(app, "compare: the active tab is not a file to compare");
        return;
    }
    open_docs(app, od, false, nd, false);
}

bool compare_enabled(App *app, const char *action) {
    Compare *c = active(app);
    OpenDoc *od = active_doc(app);
    if (!strcmp(action, "compare-files")) return true;
    if (!strcmp(action, "compare-with-file") || !strcmp(action, "compare-with-clipboard"))
        return od != NULL;
    if (!strcmp(action, "compare-with-saved")) return od && od->path;
    if (!strcmp(action, "compare-select")) {
        ArenaMark scratch = scratch_begin(NULL);
        Str abs;
        bool ok = target_path(app, scratch.arena, &abs);
        scratch_end(scratch);
        return ok;
    }
    if (!strcmp(action, "compare-with-selected")) {
        if (!g_selected[0]) return false;
        ArenaMark scratch = scratch_begin(NULL);
        Str abs;
        bool ok = (app->focus == FOCUS_TREE && target_path(app, scratch.arena, &abs)) || od;
        scratch_end(scratch);
        return ok;
    }
    if (!strcmp(action, "compare-selected-files")) {
        if (app->focus != FOCUS_TREE) return false;
        ArenaMark scratch = scratch_begin(NULL);
        Str *paths;
        u32 n = tree_targets(app, scratch.arena, &paths);
        u32 files = 0;
        for (u32 i = 0; i < n; i++)
            files += !os_file_info(str_cstr(scratch.arena, paths[i])).is_dir;
        scratch_end(scratch);
        return n == 2 && files == 2;
    }
    if (!c) return false;
    if (!strcmp(action, "compare-open-file")) return c->new_doc->path != NULL;
    return true;
}

static void copy_patch(Compare *c) {
    App *app = c->app;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str old = rope_to_str(buf_text(c->old_doc->doc->buf), a);
    Str now = rope_to_str(buf_text(c->new_doc->doc->buf), a);
    Str patch = lhist_diff_text(a, old, now, label_of(c, c->old_doc, a), label_of(c, c->new_doc, a),
                                c->context);
    if (!patch.len) {
        app_set_status(app, "compare: the two texts are the same; nothing copied");
    } else {
        clipboard_set(patch);
        app_set_status(app, "compare: copied the changes as a unified diff");
    }
    scratch_end(scratch);
}

static void open_new_side(Compare *c) {
    App *app = c->app;
    Tab *t = tab_of(c);
    if (!c->new_doc->path) {
        app_set_status(app, "compare: the new side is not a file");
        return;
    }
    u32 at = 0;
    Excerpt ex;
    bool here = t && multi_to_source(c->od->multi, sel_head(editor_primary(t->ed)), &ex, &at) &&
                ex.source == c->new_doc->doc->buf && ex.kind != EXCERPT_DELETED;
    char path[4096];
    snprintf(path, sizeof path, "%s", c->new_doc->path);
    Tab *opened = app_open_path(app, path);
    if (opened && here) editor_set_cursor(opened->ed, at);
}

void act_compare(App *app, int what, int b) {
    UNUSED(b);
    app->dirty = true;
    Compare *c = active(app);
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    switch (what) {
    case COMPARE_FILES:
        picker_open(app, PICK_FILES, "Compare: the old side", first_answer);
        pick_free(app);
        break;
    case COMPARE_WITH_FILE:
        if (!active_doc(app)) {
            app_set_status(app, "compare: the active tab is not a file to compare");
            break;
        }
        picker_open(app, PICK_FILES, "Compare the active file with", with_answer);
        pick_free(app);
        break;
    case COMPARE_WITH_SAVED: {
        OpenDoc *od = active_doc(app);
        Str raw;
        if (!od || !od->path) {
            app_set_status(app, "compare: the active tab is not a saved file");
        } else if (!os_read_file(a, od->path, &raw)) {
            app_set_status(app, "compare: %s cannot be read", od->path);
        } else {
            Str name = base_name(str_from_cstr(od->path));
            char *title = str_cstr(a, str_fmt(a, "%.*s (saved)", STR_ARG(name)));
            compare_with_text(app, doc_decode(a, raw), title, od);
        }
        break;
    }
    case COMPARE_WITH_CLIPBOARD: {
        OpenDoc *od = active_doc(app);
        if (!od) {
            app_set_status(app, "compare: the active tab is not a file to compare");
            break;
        }
        Str text = clipboard_get(a);
        if (!text.len) {
            app_set_status(app, "compare: the clipboard holds no text");
            break;
        }
        compare_with_text(app, text, "Clipboard", od);
        break;
    }
    case COMPARE_SELECT: {
        Str abs;
        if (!target_path(app, a, &abs)) {
            app_set_status(app, "compare: no file is chosen");
            break;
        }
        snprintf(g_selected, sizeof g_selected, "%.*s", STR_ARG(abs));
        app_set_status(app, "compare: %.*s selected; now choose Compare with Selected",
                       STR_ARG(base_name(abs)));
        break;
    }
    case COMPARE_WITH_SELECTED: {
        if (!g_selected[0]) {
            app_set_status(app, "compare: choose Select for Compare on a file first");
            break;
        }
        Str abs;
        OpenDoc *nd = app->focus == FOCUS_TREE ? NULL : active_doc(app);
        if (nd) {
            OpenDoc *od = file_doc(app, g_selected);
            if (od) open_docs(app, od, false, nd, false);
        } else if (target_path(app, a, &abs)) {
            compare_files(app, g_selected, str_cstr(a, abs));
        } else {
            app_set_status(app, "compare: no file to compare with %s", g_selected);
        }
        break;
    }
    case COMPARE_SELECTED_FILES: {
        Str *paths;
        u32 n = app->focus == FOCUS_TREE ? tree_targets(app, a, &paths) : 0;
        if (n != 2) {
            app_set_status(app, "compare: select two files in the tree");
            break;
        }
        compare_files(app, str_cstr(a, paths[0]), str_cstr(a, paths[1]));
        break;
    }
    default:
        if (!c) {
            app_set_status(app, "compare: the active tab is not a comparison");
            break;
        }
        switch (what) {
        case COMPARE_SWAP:
            swap_sides(c);
            break;
        case COMPARE_TOGGLE_LAYOUT:
            set_layout(c, c->layout == COMPARE_SPLIT ? COMPARE_UNIFIED : COMPARE_SPLIT);
            break;
        case COMPARE_TOGGLE_WHITESPACE:
            toggle_space(c);
            break;
        case COMPARE_NEXT_CHANGE:
            go_change(c, 1);
            break;
        case COMPARE_PREVIOUS_CHANGE:
            go_change(c, -1);
            break;
        case COMPARE_SHOW_ALL:
            c->show_all = !c->show_all;
            if (!c->show_all) array_clear(&c->reveal);
            c->build_due = true;
            app_set_status(app, c->show_all ? "compare: every line shown"
                                            : "compare: unchanged lines folded again");
            break;
        case COMPARE_COPY_PATCH:
            copy_patch(c);
            break;
        case COMPARE_OPEN_FILE:
            open_new_side(c);
            break;
        default:
            break;
        }
    }
    scratch_end(scratch);
}

// --- what tests ask -------------------------------------------------------------------------

Str compare_state(App *app, Arena *arena) {
    Compare *c = active(app);
    if (!c) return S("");
    return str_fmt(arena, "%s %.*s → %.*s +%u -%u",
                   c->layout == COMPARE_SPLIT ? "split" : "unified",
                   STR_ARG(label_of(c, c->old_doc, arena)), STR_ARG(label_of(c, c->new_doc, arena)),
                   c->added, c->removed);
}

u32 compare_changes(App *app) {
    Compare *c = active(app);
    return c ? (u32)c->hunks.len : 0;
}

Str compare_left_text(App *app, Arena *arena) {
    Compare *c = active(app);
    if (!c || !c->left_od || c->layout != COMPARE_SPLIT) return S("");
    return rope_to_str(buf_text(c->left_od->doc->buf), arena);
}

// Where a place of the left column is on screen: the row and column of its text, from 1.
bool compare_left_point(App *app, u32 row, u32 col, f32 *x, f32 *y) {
    Compare *c = active(app);
    if (!c || !c->left_od || c->layout != COMPARE_SPLIT || c->left_area.w <= 0) return false;
    EditorView *lv = &c->left_view;
    const Rope *rope = buf_text(c->left_od->doc->buf);
    if (row < 1 || row > rope_line_count(rope)) return false;
    u32 start = rope_line_start(rope, row - 1), end = rope_line_end(rope, row - 1);
    u32 at = MIN(start + (col ? col - 1 : 0), end);
    DisplayPoint p = dmap_offset_to_point(editor_display(c->left_ed), at, BIAS_LEFT);
    *y = lv->area.y + (f32)(eview_row_y(lv, p.row) - floor(lv->scroll_y)) + lv->line_h * 0.5f;
    *x = lv->text_x + ((f32)p.col + 0.2f) * lv->cell_w - (f32)lv->scroll_x;
    return *y >= lv->area.y && *y <= lv->area.y + lv->area.h;
}

// A button of the bar: "unified", "split", "whitespace", "swap", "previous", "next".
bool compare_button(App *app, Str name, RectF *out) {
    Compare *c = active(app);
    if (!c) return false;
    static const char *const names[] = {"unified", "split",    "whitespace",
                                        "swap",    "previous", "next"};
    RectF rects[] = {c->b_unified, c->b_split, c->b_space, c->b_swap, c->b_prev, c->b_next};
    for (usize i = 0; i < ARRAY_LEN(names); i++)
        if (str_eq(name, str_from_cstr(names[i]))) {
            *out = rects[i];
            return out->w > 0;
        }
    return false;
}
