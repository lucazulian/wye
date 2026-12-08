// The editable text view: draws what the display map lays out and turns
// mouse input into editor commands.
#include "app/app.h"

#include "base/utf8.h"

#include "base/arena.h"
#include "base/array.h"

#include <math.h>
#include <stdio.h>

#define CURSOR_BLINK_NS 530000000ull
#define SCROLL_MARGIN_ROWS 3

void eview_init(EditorView *view, Editor *ed) {
    memset(view, 0, sizeof *view);
    view->ed = ed;
    view->focused = true;
    view->seen_revision = editor_revision(ed);
}

void eview_scroll_by(EditorView *view, f64 dx, f64 dy, bool smooth) {
    view->target_x += dx;
    view->target_y += dy;
    if (!smooth) {
        view->scroll_x = view->target_x;
        view->scroll_y = view->target_y;
    }
}

f64 eview_row_y(const EditorView *view, u32 row) {
    return (f64)(row + (row >= view->gap_at ? view->gap_rows : 0)) * view->line_h;
}

u32 eview_row_at(const EditorView *view, f64 y, bool *in_gap) {
    u32 row = y <= 0 || view->line_h <= 0 ? 0 : (u32)(y / view->line_h);
    bool gap = row >= view->gap_at && row < view->gap_at + view->gap_rows;
    if (in_gap) *in_gap = gap;
    return gap ? view->gap_at : row > view->gap_at ? row - view->gap_rows : row;
}

f64 eview_max_scroll(EditorView *view) {
    u32 rows = dmap_row_count(editor_display(view->ed)) + view->gap_rows;
    return rows > 0 ? (f64)(rows - 1) * view->line_h : 0;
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
    f64 margin = MIN((f64)SCROLL_MARGIN_ROWS * lh, floor(view->area.h / lh / 3) * lh);
    f64 y = eview_row_y(view, p.row);
    if (y < view->target_y + margin) view->target_y = y - margin;
    if (y + lh > view->target_y + view->area.h - margin)
        view->target_y = y + lh - view->area.h + margin;
    f64 x = (f64)p.col * view->cell_w;
    f64 visible = view->area.x + view->area.w - view->text_x - 3 * view->cell_w;
    if (x < view->target_x) view->target_x = x - 4 * view->cell_w;
    if (x > view->target_x + visible) view->target_x = x - visible + 4 * view->cell_w;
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
    f64 y = (f64)view->gap_at * view->line_h;
    f64 h = MIN((f64)(view->gap_rows + p.hunk.count + 1) * view->line_h, view->area.h * 0.6);
    if (y + h > view->target_y + view->area.h) view->target_y = y + h - view->area.h;
    if (y < view->target_y) view->target_y = y - view->line_h;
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
        roundf((f32)MAX(digits_of(lines), 3) * m.space_width + 2 * pad + m.space_width);
    if (view->plain) view->gutter_w = 0;
    view->text_x = area.x + view->gutter_w + pad;

    f32 text_w = area.x + area.w - view->text_x - roundf(14 * scale);
    u32 cols = text_w > 0 ? (u32)(text_w / view->cell_w) : 8;
    dmap_set_wrap_width(editor_display(ed), view->wrap ? cols : 0);
    editor_set_page_rows(ed, (u32)MAX(1, area.h / view->line_h - 2));

    // Dragging past the top or bottom edge keeps scrolling and selecting.
    bool moving = false;
    if (view->drag) {
        f32 over = view->drag_y < area.y            ? view->drag_y - area.y
                   : view->drag_y > area.y + area.h ? view->drag_y - (area.y + area.h)
                                                    : 0;
        if (over != 0) {
            eview_scroll_by(view, 0, (f64)over * dt * 20, false);
            eview_mouse_drag(view, view->drag_x, view->drag_y);
            moving = true;
        }
    }

    update_peek(view);
    if (editor_revision(ed) != view->seen_revision) {
        view->seen_revision = editor_revision(ed);
        view->blink_epoch_ns = now_ns;
        if (!view->drag) reveal_cursor(view);
    }

    f64 max_y = eview_max_scroll(view);
    f64 max_x = view->wrap ? 0 : (f64)DMAP_MAX_LINE * view->cell_w;
    view->target_y = clampd(view->target_y, 0, max_y);
    view->target_x = clampd(view->target_x, 0, max_x);
    view->scroll_y = clampd(view->scroll_y, 0, max_y);
    view->scroll_x = clampd(view->scroll_x, 0, max_x);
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
static void draw_row_text(Renderer *r, FontSet *fonts, const DisplayRow *row, const RowGeometry *g,
                          const Styles *styles) {
    u32 i = 0;
    while (i < row->count) {
        const DisplayCluster *c = &row->clusters[i];
        f32 x = col_x(g, c->col);
        if (x > g->clip_r) break;
        if (c->kind == CLUSTER_TAB) {
            i++;
            continue;
        }
        u32 j = i + 1;
        u8 style = c->kind == CLUSTER_TEXT ? style_at(styles, c->offset) : 0;
        if (c->kind == CLUSTER_TEXT && c->text.len == 1) {
            while (j < row->count && row->clusters[j].kind == CLUSTER_TEXT &&
                   row->clusters[j].text.len == 1 &&
                   row->clusters[j].text.ptr == c->text.ptr + (j - i) &&
                   style_at(styles, row->clusters[j].offset) == style)
                j++;
        }
        Str run = {c->text.ptr, c->kind == CLUSTER_TEXT && c->text.len == 1 ? j - i : c->text.len};
        Color color = c->kind == CLUSTER_INLAY ? g_theme.inlay : theme_syntax(style);
        if (col_x(g, row->clusters[j - 1].col + row->clusters[j - 1].width) >= g->clip_l)
            draw_text_styled(r, fonts, run, x, g->baseline, color, g->clip_l - 64, g->clip_r,
                             theme_font_style(style));
        i = j;
    }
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
    return s == LSP_ERROR ? g_theme.bad : s == LSP_WARNING ? g_theme.warn : g_theme.dim;
}

// Paints the language server's colors over the grammar's.
static void paint_tokens(const EditorView *view, u32 start, u32 end, u8 *styles) {
    u32 lo = 0, hi = view->token_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (view->tokens[mid].end <= start)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (; lo < view->token_count && view->tokens[lo].start < end; lo++) {
        LspToken t = view->tokens[lo];
        u32 a = MAX(t.start, start), b = MIN(t.end, end);
        if (b > a) memset(styles + (a - start), t.style, b - a);
    }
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
        if (ex.kind == EXCERPT_DELETED || a >= b) continue;
        u32 from = ex.source_start + (a - ex.start), to = MIN(from + (b - a), buf_len(ex.source));
        if (!od->syntax) {
            od->want_syntax = true;
        } else if (to > from) {
            syntax_highlight(od->syntax, from, to, bytes + (a - start));
            EditorView src = {.tokens = od->tokens, .token_count = od->token_count};
            paint_tokens(&src, from, to, bytes + (a - start));
        }
        LspDiagnostic *d;
        u32 n = lsp_diagnostics(od->lsp, arena, &d);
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
    f32 x = draw_text(r, fonts, str_from_cstr(od->path ? od->path + view->path_skip : ""),
                      area.x + roundf(10 * scale), y + fm.baseline, g_theme.text, area.x,
                      area.x + area.w);
    if (doc_is_dirty(od->doc))
        draw_text(r, fonts, S("  *"), x, y + fm.baseline, g_theme.warn, area.x, area.x + area.w);
}

// An opened change, in the gap above its lines: buttons, then the lines that
// were there before.
static void draw_peek(EditorView *view, Renderer *r, FontSet *fonts, const GitPeek *p,
                      const RowGeometry *g, f32 y, f32 scale) {
    FontMetrics m = fontset_metrics(fonts);
    RectF area = view->area;
    f32 lh = m.line_height, right = area.x + area.w;
    gfx_rect(r, (RectF){area.x, y, area.w, lh}, g_theme.panel);
    Str labels[3] = {p->hunk.staged ? S("Unstage") : S("Stage"), S("Revert"), S("Close")};
    f32 x = view->text_x;
    for (int i = 0; i < 3; i++) {
        f32 w = (f32)(labels[i].len + 2) * m.space_width;
        view->peek_buttons[i] = (RectF){x, y, w, lh};
        gfx_rect_styled(r, (RectF){x, y + roundf(2 * scale), w, lh - roundf(4 * scale)},
                        g_theme.bracket, roundf(4 * scale), 0, g_theme.bracket);
        draw_text(r, fonts, labels[i], x + m.space_width, y + m.baseline, g_theme.text, area.x,
                  right);
        x += w + m.space_width;
    }
    char info[64];
    snprintf(info, sizeof info, "-%u +%u%s", p->hunk.old_count, p->hunk.count,
             p->hunk.staged ? "  staged" : "");
    draw_text(r, fonts, str_from_cstr(info), x, y + m.baseline, g_theme.dim, area.x, right);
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
    u32 primary_row = rope_offset_to_point(buf_text(buf), sel_head(primary)).row;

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
    for (usize i = 0; view->od && i < view->od->marks.len; i++) {
        MarkRange mr = view->od->marks.items[i];
        u32 s = buf_anchor_offset(buf, mr.start), e = buf_anchor_offset(buf, mr.end);
        if (e <= vis_start || s >= vis_end) continue;
        Span sp = {s, e, g_theme.find_match};
        array_push(&spans, sp);
    }
    bool blink_on = ((now_ns - view->blink_epoch_ns) / CURSOR_BLINK_NS) % 2 == 0;
    for (u32 i = 0; i < editor_sel_count(ed); i++) {
        SelRange s = editor_sel(ed, i);
        if (s.end > s.start) {
            Span sp = {s.start, s.end, g_theme.selection};
            array_push(&spans, sp);
        }
        if (view->focused && blink_on) {
            Caret c = {sel_head(s), g_theme.cursor};
            array_push(&carets, c);
        }
    }

    RowGeometry g = {.x0 = view->text_x - (f32)floor(view->scroll_x),
                     .cell_w = view->cell_w,
                     .line_h = m.line_height,
                     .clip_l = view->text_x - pad * 0.5f,
                     .clip_r = area.x + area.w};
    RectF text_clip = {g.clip_l, area.y, g.clip_r - g.clip_l, area.h};

    // Pass 1: backgrounds.
    bool excerpts = view->od && view->od->multi;
    GitPeek change = {0};
    bool peek = view->peek && view->gap_rows && git_peek(view->od, peek_row(view), &change);
    gfx_clip(r, &text_clip);
    for (u32 k = 0; k < nrows; k++) {
        const DisplayRow *row = &drows[k];
        g.y = ROW_Y(k);
        OpenDoc *od;
        u32 line;
        ExcerptKind kind = EXCERPT_TEXT;
        if (excerpts && row_source(view, row, &od, &line, &kind) && kind != EXCERPT_TEXT)
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h},
                     color_alpha(kind == EXCERPT_ADDED ? g_theme.good : g_theme.bad, 0.14f));
        if (peek && row->buffer_row >= change.hunk.row &&
            row->buffer_row < change.hunk.row + change.hunk.count)
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h}, color_alpha(g_theme.good, 0.14f));
        if (view->focused && primary.start == primary.end && row->buffer_row == primary_row)
            gfx_rect(r, (RectF){area.x, g.y, area.w, g.line_h}, g_theme.line_highlight);
        for (usize i = 0; i < spans.len; i++) {
            u32 c0, c1;
            if (row_span(row, spans.items[i].start, spans.items[i].end, &c0, &c1))
                fill_span(r, &g, c0, c1, spans.items[i].color);
        }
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
        ndiags = lsp_diagnostics(view->lsp, scratch.arena, &diags);
        if (view->syntax && styles.end > styles.start) {
            syntax_highlight(view->syntax, styles.start, styles.end, bytes);
            paint_tokens(view, styles.start, styles.end, bytes);
            styles.bytes = bytes;
        } else {
            styles.end = styles.start;
        }
    }
    gfx_clip(r, &area); // a row half scrolled out must not cover the tab bar
    if (!view->plain)
        gfx_rect(r, (RectF){area.x + view->gutter_w, area.y, MAX(1, roundf(scale)), area.h},
                 g_theme.gutter_line);
    for (u32 k = 0; k < nrows; k++) {
        const DisplayRow *row = &drows[k];
        if (row->segment != 0 || view->plain) continue;
        f32 y = ROW_Y(k);
        OpenDoc *od;
        u32 line;
        ExcerptKind kind;
        if (!row_source(view, row, &od, &line, &kind)) {
            draw_header(view, r, fonts, row, y, scale);
            continue;
        }
        if (kind == EXCERPT_DELETED) continue; // these lines have no number any more
        // What changed since the last commit: a bar, fainter once staged.
        GitMark mark = git_mark_at(od, line);
        if (mark.kind) {
            Color c = mark.kind == GIT_ADDED     ? g_theme.good
                      : mark.kind == GIT_CHANGED ? g_theme.warn
                                                 : g_theme.bad;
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
        char number[16];
        int n = snprintf(number, sizeof number, "%u", line + 1);
        f32 number_w = (f32)n * m.space_width;
        Color color = row->buffer_row == primary_row ? g_theme.text : g_theme.dim;
        LspSeverity worst = LSP_INFO;
        for (u32 i = 0; i < ndiags; i++)
            if (diags[i].start >= row->start && diags[i].severity < worst &&
                diags[i].start <= rope_line_end(buf_text(buf), row->buffer_row))
                worst = diags[i].severity;
        if (worst < LSP_INFO) color = severity_color(worst);
        draw_text(r, fonts, (Str){number, (usize)n}, area.x + view->gutter_w - pad - number_w,
                  y + m.baseline, color, area.x, area.x + view->gutter_w);
        if (row->fold_marker)
            draw_text(r, fonts, S("+"), area.x + roundf(4 * scale), y + m.baseline, g_theme.warn,
                      area.x, area.x + view->gutter_w);
    }

    // Pass 3: text, then carets on top.
    gfx_clip(r, &text_clip);
    for (u32 k = 0; k < nrows; k++) {
        const DisplayRow *row = &drows[k];
        g.y = ROW_Y(k);
        g.baseline = g.y + m.baseline;
        draw_row_text(r, fonts, row, &g, &styles);
        if (view->note[0] && view->focused && row->buffer_row == view->note_row && row->line_end)
            draw_text(r, fonts, str_from_cstr(view->note), col_x(&g, row->width + 4), g.baseline,
                      g_theme.dim, g.clip_l, g.clip_r);
        if (row->fold_marker) {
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
    f32 caret_w = MAX(2, roundf(1.5f * scale));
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
            gfx_rect(r, (RectF){x - caret_w * 0.5f, y, caret_w, m.line_height},
                     carets.items[i].color);
            if (offset == sel_head(primary) && carets.items[i].color.r == g_theme.cursor.r) {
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
    if (peek) {
        gfx_clip(r, &area);
        f32 y = area.y + (f32)((f64)view->gap_at * m.line_height - scroll);
        draw_peek(view, r, fonts, &change, &g, y, scale);
    }
    gfx_clip(r, NULL);
#undef ROW_Y

    // Scrollbar thumb.
    f64 max_scroll = eview_max_scroll(view);
    if (max_scroll > 0) {
        f32 thumb_h = MAX(roundf(24 * scale), area.h * area.h / (f32)(max_scroll + area.h));
        f32 thumb_y = area.y + (area.h - thumb_h) * (f32)(view->scroll_y / max_scroll);
        f32 w = roundf(8 * scale);
        gfx_rect_styled(r, (RectF){area.x + area.w - w - roundf(3 * scale), thumb_y, w, thumb_h},
                        g_theme.scrollbar, w * 0.5f, 0, g_theme.scrollbar);
    }
    array_free(&spans);
    array_free(&carets);
    scratch_end(scratch);
}

// --- mouse --------------------------------------------------------------------

u32 eview_hit(EditorView *view, f32 x, f32 y) {
    DisplayMap *dm = editor_display(view->ed);
    u32 rows = dmap_row_count(dm);
    u32 row = eview_row_at(view, (f64)y - view->area.y + view->scroll_y, NULL);
    row = MIN(row, rows ? rows - 1 : 0);
    // Round to the nearest cell boundary: a click on the right half of a
    // character puts the cursor after it.
    f64 fx = ((f64)x - view->text_x + view->scroll_x) / view->cell_w;
    u32 col = fx <= 0 ? 0 : (u32)(fx + 0.5);
    return dmap_point_to_offset(dm, (DisplayPoint){row, col});
}

void eview_mouse_down(EditorView *view, f32 x, f32 y, u32 clicks, bool extend, bool add) {
    Editor *ed = view->ed;
    u32 offset = eview_hit(view, x, y);
    view->drag_x = x;
    view->drag_y = y;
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
        if (extend)
            editor_extend_to(ed, offset);
        else if (add)
            editor_add_selection(ed, offset, offset);
        else
            editor_set_cursor(ed, offset);
        view->drag = 1;
        break;
    }
}

void eview_mouse_drag(EditorView *view, f32 x, f32 y) {
    if (!view->drag) return;
    view->drag_x = x;
    view->drag_y = y;
    f32 cy = CLAMP(y, view->area.y, view->area.y + view->area.h - 1);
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

// --- one-line field -----------------------------------------------------------

void field_draw(Renderer *r, FontSet *fonts, Editor *ed, RectF box, bool focused, Str placeholder,
                u64 now_ns) {
    FontMetrics m = fontset_metrics(fonts);
    gfx_rect_styled(r, box, g_theme.background, 4, 1,
                    focused ? g_theme.cursor : g_theme.panel_border);
    f32 pad = roundf(m.space_width * 0.7f);
    RowGeometry g = {.x0 = box.x + pad,
                     .y = roundf(box.y + (box.h - m.line_height) * 0.5f),
                     .cell_w = m.space_width,
                     .line_h = m.line_height,
                     .clip_l = box.x + 2,
                     .clip_r = box.x + box.w - 2};
    g.baseline = g.y + m.baseline;
    RectF clip = {g.clip_l, box.y, g.clip_r - g.clip_l, box.h};
    gfx_clip(r, &clip);
    ArenaMark scratch = scratch_begin(NULL);
    DisplayRow row;
    if (dmap_row(editor_display(ed), 0, scratch.arena, &row)) {
        // Keep the cursor in sight in a field narrower than its text.
        SelRange sel = editor_primary(ed);
        f32 cursor_px = (f32)col_of(&row, sel_head(sel)) * g.cell_w;
        f32 room = box.w - 2 * pad;
        if (cursor_px > room) g.x0 -= cursor_px - room;
        u32 c0, c1;
        if (focused && row_span(&row, sel.start, sel.end, &c0, &c1))
            fill_span(r, &g, c0, c1, g_theme.selection);
        if (row.count == 0)
            draw_text(r, fonts, placeholder, g.x0, g.baseline, g_theme.dim, g.clip_l, g.clip_r);
        draw_row_text(r, fonts, &row, &g, NULL);
        if (focused && (now_ns / CURSOR_BLINK_NS) % 2 == 0)
            gfx_rect(r, (RectF){col_x(&g, col_of(&row, sel_head(sel))) - 1, g.y, 2, g.line_h},
                     g_theme.cursor);
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
}
