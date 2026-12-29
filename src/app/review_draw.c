// A review drawn (review.h): the cards, their headers and comments, the bar, the side column
// and the guide.
#include "app/review.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// --- drawing --------------------------------------------------------------------------------

// An arrow up or down for the rows that unfold.
static void arrow(App *app, f32 cx, f32 cy, bool up, Color c) {
    Renderer *r = app->win->renderer;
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

// Where the Reviewed box of a file's header and of each of its changes starts: one place for
// both, with room for the longer of their labels before the header's menu.
static f32 check_x(App *app, RectF row) {
    f32 label = ceilf(text_width(app->win->ui_fonts, S("Mark as reviewed")));
    return row.x + row.w - px(app, 32) - px(app, UI_PAD) - label - px(app, UI_GAP) -
           px(app, UI_CHECKBOX_SIDE);
}

HeaderLayout review_header_layout(App *app, RectF row) {
    HeaderLayout h = {.row = row};
    f32 side = px(app, UI_CHECKBOX_SIDE), right = row.x + row.w - px(app, 12);
    h.menu = (RectF){right - px(app, 20), row.y, px(app, 20), row.h};
    h.check = (RectF){check_x(app, row), row.y + roundf((row.h - side) * 0.5f), side, side};
    h.counts_x = h.check.x - px(app, 14);
    h.fold = (RectF){row.x, row.y, px(app, 28), row.h};
    h.name = (RectF){row.x + px(app, 28), row.y, h.counts_x - row.x - px(app, 28), row.h};
    return h;
}

static void draw_counts(App *app, RvFile *f, f32 right, f32 base, f32 clip_l) {
    char add[16], del[16];
    snprintf(add, sizeof add, "+%u", f->added);
    snprintf(del, sizeof del, "-%u", f->removed);
    f32 x = right;
    if (f->removed) {
        x -= ceilf(text_width(app->win->ui_fonts, str_from_cstr(del)));
        draw_text(app->win->renderer, app->win->ui_fonts, str_from_cstr(del), x, base, g_theme.bad,
                  clip_l, right);
        x -= px(app, 6);
    }
    if (f->added || !f->removed) {
        x -= ceilf(text_width(app->win->ui_fonts, str_from_cstr(add)));
        draw_text(app->win->renderer, app->win->ui_fonts, str_from_cstr(add), x, base, g_theme.good,
                  clip_l, right);
    }
}

static Color name_color(const RvFile *f) {
    return f->f.status == 'A' ? g_theme.good : f->f.status == 'D' ? g_theme.bad : g_theme.text;
}

// "changed lines: 18 of 25 covered" for a file whose newer side is the working tree's: the
// coverage of the rows its changes added or modified. False when no report says anything.
bool review_changed_coverage(Review *rv, const RvFile *f, char *out, usize cap, bool *all) {
    if (!f->live || !f->after || !f->hunks.len) return false;
    U32s rows = {0};
    for (usize i = 0; i < f->hunks.len; i++)
        for (u32 k = 0; k < f->hunks.items[i].new_count && rows.len < 100000; k++)
            array_push(&rows, f->hunks.items[i].new_start + k);
    bool any = coverage_changed_text(rv->app, f->after, rows.items, (u32)rows.len, out, cap, all);
    array_free(&rows);
    return any;
}

void review_draw_file_header(Review *rv, RvFile *f, RectF row, bool sticky) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    HeaderLayout h = review_header_layout(app, row);
    f32 radius = px(app, UI_RADIUS_CARD);
    // The band of a card's top, rounded above.
    gfx_clip(r, &row);
    gfx_rect_styled(r, (RectF){row.x + px(app, 4), row.y, row.w - px(app, 8), row.h + radius},
                    g_theme.panel, sticky ? 0 : radius, ui_hair(app), g_theme.panel_border);
    gfx_clip(r, NULL);
    f32 base = ui_text_base(app->win->ui_fonts, row.y, row.h);
    ui_disclosure(app, h.fold.x + px(app, 12), row.y + row.h * 0.5f, px(app, 4), !f->fold,
                  g_theme.dim);
    f32 x = h.name.x;
    f32 limit = h.counts_x - px(app, 90);
    FontMetrics cm = fontset_metrics(app->win->fonts);
    f32 mono = row.y + roundf((row.h - cm.line_height) * 0.5f) + cm.baseline;
    if (f->f.from.len) {
        ArenaMark scratch = scratch_begin(NULL);
        Str from = str_fmt(scratch.arena, "%.*s → ", STR_ARG(f->f.from));
        x = draw_text(r, app->win->fonts, from, x, mono, g_theme.dim, row.x, limit);
        scratch_end(scratch);
    }
    x = ui_file_title(app, app->win->fonts, f->f.path, x, row, name_color(f), limit);
    if (review_file_stale(rv, f))
        x = draw_text(r, app->win->ui_fonts, S("changed since reviewed"), x + px(app, 10), base,
                      g_theme.warn, row.x, limit + px(app, 80));
    // How much of what the change added or modified the tests ran, with a report loaded.
    char covered[64];
    bool all_covered;
    if (review_changed_coverage(rv, f, covered, sizeof covered, &all_covered))
        draw_text(r, app->win->ui_fonts, str_from_cstr(covered), x + px(app, 10), base,
                  all_covered ? g_theme.dim : g_theme.warn, row.x, limit + px(app, 80));
    draw_counts(app, f, h.counts_x, base, h.name.x);
    bool done = review_file_reviewed(rv, f);
    bool partly = false;
    for (usize i = 0; !done && i < f->hunks.len; i++)
        partly |= review_is_reviewed(&rv->store, f->hunks.items[i].key);
    ui_checkbox(app, h.check, S("Reviewed"), done, partly);
    draw_text(r, app->win->ui_fonts, S("Reviewed"), h.check.x + h.check.w + px(app, 6), base,
              done ? g_theme.text : g_theme.dim, row.x, row.x + row.w);
    draw_text(r, app->win->ui_fonts, S("⋯"), h.menu.x + px(app, 4), base, g_theme.dim, row.x,
              row.x + row.w);
}

RectF review_card_box(Review *rv, EditorView *view) {
    App *app = rv->app;
    f32 x0 = view->text_x - px(app, 6);
    f32 x1 = MIN(view->area.x + view->area.w - px(app, 16), x0 + px(app, CARD_MAX_PT));
    return (RectF){x0, 0, x1 - x0, 0};
}

// The buttons of a comment's first row, from the right: Delete, Reply, Resolve; for a proposal
// of the agent's, Dismiss, Discuss, Accept.
ThreadButtons review_thread_buttons(Review *rv, RectF box, f32 y, f32 h, bool proposal) {
    App *app = rv->app;
    ThreadButtons b;
    f32 x = box.x + box.w - px(app, 12);
    static const char *const k_comment[] = {"Delete", "Reply", "Resolve"};
    static const char *const k_proposal[] = {"Dismiss", "Discuss", "Accept"};
    const char *const *labels = proposal ? k_proposal : k_comment;
    RectF *slots[] = {&b.del, &b.reply, &b.resolve};
    for (int i = 0; i < 3; i++) {
        f32 w = ceilf(text_width(app->win->ui_fonts, str_from_cstr(labels[i]))) + px(app, 12);
        x -= w;
        *slots[i] = (RectF){x, y, w, h};
        x -= px(app, 4);
    }
    return b;
}

static void draw_thread_row(Review *rv, EditorView *view, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    f32 lh = view->line_h;
    RectF box = review_card_box(rv, view);
    f32 top = y - (f32)row->index * lh, height = (f32)row->count * lh - px(app, 4);
    RectF slice = {view->area.x, y, view->area.w, lh};
    gfx_clip(r, &slice);
    RvProposal *pr = review_proposal_of(rv, row->id);
    gfx_rect_styled(r, (RectF){box.x, top + px(app, 2), box.w, height}, g_theme.panel,
                    px(app, UI_RADIUS_CARD), ui_hair(app),
                    pr ? g_theme.accent : g_theme.panel_border);
    ReviewComment *c = review_find_comment(&rv->store, row->id);
    f32 base = ui_text_base(app->win->ui_fonts, y, lh), x = box.x + px(app, 12);
    switch (row->sub) {
    case LINE_AUTHOR:
    case LINE_REPLY_AUTHOR: {
        if (row->sub == LINE_REPLY_AUTHOR) x += px(app, 24);
        // A round mark with the first letter of the name.
        f32 d = px(app, 18);
        RectF dot = {x, y + roundf((lh - d) * 0.5f), d, d};
        gfx_rect_styled(r, dot, color_alpha(g_theme.accent, 0.35f), d * 0.5f, 0, g_theme.accent);
        Str initial = str_sub(row->text, 0, row->text.len ? 1 : 0);
        draw_text(r, app->win->ui_fonts, initial, dot.x + px(app, 5), base, g_theme.text, dot.x,
                  dot.x + d);
        f32 nx = draw_text_styled(r, app->win->ui_fonts, row->text, x + d + px(app, 8), base,
                                  g_theme.text, box.x, box.x + box.w, FONT_BOLD);
        draw_text(r, app->win->ui_fonts, row->right, nx + px(app, 8), base, g_theme.dim, box.x,
                  box.x + box.w);
        if (row->sub == LINE_AUTHOR && (c || pr)) {
            ThreadButtons b = review_thread_buttons(rv, box, y, lh, pr != NULL);
            Str labels[3] = {S("Delete"), S("Reply"),
                             c && c->resolved ? S("Reopen") : S("Resolve")};
            if (pr) labels[0] = S("Dismiss"), labels[1] = S("Discuss"), labels[2] = S("Accept");
            RectF rects[3] = {b.del, b.reply, b.resolve};
            for (int i = 0; i < 3; i++) {
                bool hover = rect_contains(rects[i], app->assist.mouse_x, app->assist.mouse_y);
                if (hover)
                    gfx_rect_styled(r, rects[i], g_theme.line_highlight, px(app, UI_RADIUS), 0,
                                    g_theme.line_highlight);
                draw_text(r, app->win->ui_fonts, labels[i], rects[i].x + px(app, 6), base,
                          hover ? g_theme.text : g_theme.dim, box.x, box.x + box.w);
            }
            if (c && c->resolved)
                draw_text(r, app->win->ui_fonts, S("resolved"), b.resolve.x - px(app, 70), base,
                          g_theme.good, box.x, box.x + box.w);
        }
        break;
    }
    case LINE_TEXT:
        draw_text(r, app->win->ui_fonts, row->text, x + px(app, 26), base, g_theme.text, box.x,
                  box.x + box.w - px(app, 8));
        break;
    case LINE_REPLY_TEXT:
        draw_text(r, app->win->ui_fonts, row->text, x + px(app, 50), base, g_theme.text, box.x,
                  box.x + box.w - px(app, 8));
        break;
    default:
        break;
    }
    gfx_clip(r, NULL);
}

ComposerLayout review_composer_layout(Review *rv, EditorView *view, f32 top, u32 rows) {
    App *app = rv->app;
    f32 lh = view->line_h;
    RectF card = review_card_box(rv, view);
    ComposerLayout c;
    c.box = (RectF){card.x, top + px(app, 2), card.w, (f32)rows * lh - px(app, 4)};
    f32 bh = lh - px(app, 4), by = c.box.y + c.box.h - bh - px(app, 4);
    f32 sw = ui_button_width(app, S("Comment"), 0), cw = ui_button_width(app, S("Cancel"), 0);
    c.save = (RectF){c.box.x + c.box.w - sw - px(app, UI_PAD), by, sw, bh};
    c.cancel = (RectF){c.save.x - cw - px(app, UI_GAP), by, cw, bh};
    c.agent = c.review = (RectF){0};
    c.ask = rv->c_buf && buf_len(rv->c_buf) > 0;
    if (app->agent && !rv->c_reply) {
        f32 rw = ui_button_width(app, S("Review"), 0);
        f32 aw = ui_button_width(app, c.ask ? S("Ask Agent") : S("Explain"), 0);
        c.review = (RectF){c.cancel.x - rw - px(app, 14), by, rw, bh};
        c.agent = (RectF){c.review.x - aw - px(app, UI_GAP), by, aw, bh};
        // Not over the hint at the left.
        if (c.agent.x < c.box.x + px(app, 140)) c.agent = c.review = (RectF){0};
    }
    c.text = (RectF){c.box.x + px(app, 8), c.box.y + px(app, 6), c.box.w - px(app, 16),
                     c.save.y - c.box.y - px(app, 10)};
    return c;
}

static void draw_composer_row(Review *rv, EditorView *view, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    f32 lh = view->line_h;
    ComposerLayout c = review_composer_layout(rv, view, y - (f32)row->index * lh, row->count);
    RectF slice = {view->area.x, y, view->area.w, lh};
    gfx_clip(r, &slice);
    bool typing = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_COMMENT;
    gfx_rect_styled(r, c.box, g_theme.background, px(app, UI_RADIUS_CARD), ui_hair(app),
                    typing ? g_theme.accent : g_theme.panel_border);
    if (row->index + 1 == row->count) {
        f32 base = ui_text_base(app->win->ui_fonts, c.save.y, c.save.h);
        ui_button(app, c.save, S("Comment"), UI_BUTTON_PRIMARY, 0);
        ui_button(app, c.cancel, S("Cancel"), UI_BUTTON_OUTLINE, 0);
        rv->c_explain = c.ask ? (RectF){0} : c.agent;
        rv->c_ask = c.ask ? c.agent : (RectF){0};
        rv->c_review = c.review;
        const RectF agent_buttons[2] = {c.agent, c.review};
        const char *const k_agent_labels[2] = {c.ask ? "Ask Agent" : "Explain", "Review"};
        const char *const k_agent_actions[2] = {c.ask ? "review-ask" : "review-explain",
                                                "review-agent-review-selection"};
        for (int i = 0; i < 2; i++) {
            if (agent_buttons[i].w <= 0) continue;
            ui_button(app, agent_buttons[i], str_from_cstr(k_agent_labels[i]), UI_BUTTON_OUTLINE,
                      0);
            app_hint(app, agent_buttons[i], k_agent_actions[i]);
        }
        char hint[64];
        menus_keys(app, "review-comment-save", hint, sizeof hint);
        if (hint[0]) {
            char full[96];
            snprintf(full, sizeof full, "%s to save", hint);
            draw_text(r, app->win->ui_fonts, str_from_cstr(full), c.box.x + px(app, 12), base,
                      g_theme.dim, c.box.x, c.agent.w > 0 ? c.agent.x : c.cancel.x);
        }
    }
    gfx_clip(r, NULL);
}

// What the lines after a row of hidden lines are in: the first line of the function, type or
// heading around them, as git diff shows after its @@; when they are in none, or it starts on
// the very line shown, the last line hidden.
Str review_expander_context(const RvFile *f, const Row *row, Arena *arena) {
    if (row->sub == 2 || !f || !f->after || row->b <= row->a) return S("");
    const Buffer *buf = f->after->doc->buf;
    const Rope *rope = buf_text(buf);
    if (row->b < rope_line_count(rope)) {
        const Outline *o = outline_of(f->after);
        u32 around[8];
        u32 n = o ? outline_enclosing(o->items, o->len, rope_line_start(rope, row->b), around,
                                      ARRAY_LEN(around))
                  : 0;
        // The innermost one that starts above the first line shown.
        for (u32 i = n; i-- > 0;) {
            const OutlineItem *it = &o->items[around[i]];
            if (it->row < row->b) return str_trim(review_line_text(buf, it->row, arena));
        }
    }
    return str_trim(review_line_text(buf, row->b - 1, arena));
}

// The faint band of a row that has no line on this side of the split layout.
static void draw_pad(EditorView *view, Renderer *r, f32 y) {
    gfx_rect(r, (RectF){view->area.x, y, view->area.w, view->line_h},
             color_alpha(g_theme.dim, 0.07f));
}

bool review_hook_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    Review *rv = user;
    Row *row = review_row_at(rv, offset, NULL);
    if (!row) return false;
    if (row->kind == ROW_PAD)
        draw_pad(view, r, y);
    else if (!rv->split_on) // else drawn across both sides, after them (draw_wide)
        review_draw_row(rv, view, r, fonts, row, y);
    return true;
}

// The row of the tab's view level with a row of the older side's: the two have as many.
bool review_level_row(Review *rv, u32 left_offset, Excerpt *ex, Row **row) {
    Tab *t = review_tab_of(rv->app, rv);
    if (!t) return false;
    u32 drow = dmap_offset_to_point(editor_display(rv->l_ed), left_offset, BIAS_LEFT).row;
    DisplayMap *dm = editor_display(t->ed);
    if (drow >= dmap_row_count(dm)) return false;
    u32 offset = dmap_point_to_offset(dm, (DisplayPoint){drow, 0});
    *row = review_row_at(rv, offset, NULL);
    u32 src;
    if (!*row && !multi_to_source(rv->od->multi, offset, ex, &src)) return false;
    return true;
}

// The older side's blank rows: nothing where a row is drawn across both sides, a faint band
// beside a line only the newer side has.
bool review_left_gap_row(void *user, EditorView *view, Renderer *r, FontSet *fonts, u32 offset,
                         f32 y) {
    UNUSED(fonts);
    Review *rv = user;
    Excerpt ex;
    Row *row = NULL;
    if (review_level_row(rv, offset, &ex, &row) && !row) draw_pad(view, r, y);
    return true;
}

// A change can be put back when its lines are the working tree's and there is an older side
// to take them from.
bool review_hunk_revertable(const Review *rv, const RvFile *f) {
    return f && f->live && f->after && !f->after->missing && f->before && !rv->sides.new_rev[0];
}

static bool hunk_armed(const Review *rv, const Row *row) {
    const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    return f && row->h0 < f->hunks.len && rv->armed_file == row->file &&
           !memcmp(rv->armed_key, f->hunks.items[row->h0].key, 32) &&
           rv->app->now_ns - rv->armed_ns < REVERT_ARMED_NS;
}

// The right end of a change's header, under the Reviewed box of the file's.
HunkLayout review_hunk_layout(Review *rv, const Row *row, RectF full) {
    App *app = rv->app;
    HunkLayout h = {0};
    f32 side = px(app, UI_CHECKBOX_SIDE), right = full.x + full.w - px(app, 32);
    h.check = (RectF){check_x(app, full), full.y + roundf((full.h - side) * 0.5f), side, side};
    h.mark = (RectF){h.check.x - px(app, 6), full.y, right - h.check.x + px(app, 6), full.h};
    const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    f32 revert_right = h.mark.x - px(app, 10);
    // A file with one change has one box, its own: a second one under it would say the same.
    if (f && f->hunks.len < 2) h.check = h.mark = (RectF){0};
    if (review_hunk_revertable(rv, f)) {
        h.armed = hunk_armed(rv, row);
        f32 w = ceilf(text_width(app->win->ui_fonts,
                                 h.armed ? S("Click again to revert") : S("Revert"))) +
                px(app, 16);
        h.revert = (RectF){revert_right - w, full.y + px(app, 2), w, full.h - px(app, 4)};
    }
    return h;
}

static void draw_hunk_row(Review *rv, EditorView *view, FontSet *fonts, Row *row, f32 y) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    f32 lh = view->line_h;
    RectF full = {view->area.x, y, view->area.w, lh};
    RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    if (!f) return;
    bool hover = rect_contains(full, app->assist.mouse_x, app->assist.mouse_y);
    bool unfolds = row->b > row->a && !row->blocked;
    gfx_rect(r, full, color_alpha(g_theme.accent, hover && unfolds ? 0.10f : 0.06f));
    f32 cx = view->area.x + px(app, 18), cy = y + lh * 0.5f;
    if (unfolds) {
        if (row->sub == 1) {
            arrow(app, cx, cy - lh * 0.22f, false, g_theme.dim);
            arrow(app, cx, cy + lh * 0.22f, true, g_theme.dim);
        } else {
            arrow(app, cx, cy, true, g_theme.dim);
        }
    }
    HunkLayout h = review_hunk_layout(rv, row, full);
    f32 limit = (h.revert.w > 0 ? h.revert.x
                 : h.mark.w > 0 ? h.mark.x
                                : full.x + full.w) -
                px(app, 12);
    f32 base = y + fontset_metrics(fonts).baseline;
    f32 x = draw_text(r, fonts, row->text, view->text_x, base, g_theme.dim, view->text_x, limit);
    ArenaMark scratch = scratch_begin(NULL);
    Str where = review_expander_context(f, row, scratch.arena);
    if (where.len)
        draw_text(r, fonts, where, x + px(app, 10), base, color_alpha(g_theme.dim, 0.8f),
                  view->text_x, limit);
    scratch_end(scratch);
    f32 ui = ui_text_base(app->win->ui_fonts, y, lh);
    if (h.revert.w > 0) {
        bool over = rect_contains(h.revert, app->assist.mouse_x, app->assist.mouse_y);
        // No frame, as the buttons of the other bands in the text: lit under the pointer.
        Color lit = h.armed ? color_alpha(g_theme.bad, 0.18f) : g_theme.line_highlight;
        if (h.armed || over) gfx_rect_styled(r, h.revert, lit, px(app, UI_RADIUS), 0, lit);
        draw_text(r, app->win->ui_fonts, h.armed ? S("Click again to revert") : S("Revert"),
                  h.revert.x + px(app, 8), ui, h.armed ? g_theme.bad : g_theme.dim, h.revert.x,
                  h.revert.x + h.revert.w);
    }
    if (h.check.w <= 0) return;
    bool done = review_hunks_reviewed(rv, f, row->h0, row->h1);
    ui_checkbox(app, h.check, S("Mark as reviewed"), done, false);
    draw_text(r, app->win->ui_fonts, done ? S("Reviewed") : S("Mark as reviewed"),
              h.check.x + h.check.w + px(app, 6), ui, done ? g_theme.text : g_theme.dim, full.x,
              full.x + full.w);
}

void review_draw_row(Review *rv, EditorView *view, Renderer *r, FontSet *fonts, Row *row, f32 y) {
    App *app = rv->app;
    f32 lh = view->line_h;
    RectF full = {view->area.x, y, view->area.w, lh};
    f32 base = ui_text_base(app->win->ui_fonts, y, lh);
    RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
    switch ((RowKind)row->kind) {
    case ROW_GAP:
    case ROW_STEP:
    case ROW_PAD:
        break;
    case ROW_FILE:
        if (f) review_draw_file_header(rv, f, full, false);
        break;
    case ROW_NOTE:
        draw_text(r, app->win->ui_fonts, row->text, view->text_x, base, g_theme.dim, full.x,
                  full.x + full.w);
        break;
    case ROW_EXPAND: {
        bool hover = rect_contains(full, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect(r, full,
                 hover && !row->blocked ? g_theme.line_highlight
                                        : color_alpha(g_theme.accent, 0.06f));
        f32 cx = view->area.x + px(app, 18), cy = y + lh * 0.5f;
        if (!row->blocked) {
            if (row->sub == 1) {
                arrow(app, cx, cy - lh * 0.22f, false, g_theme.dim);
                arrow(app, cx, cy + lh * 0.22f, true, g_theme.dim);
            } else {
                arrow(app, cx, cy, row->sub == 0, g_theme.dim);
            }
        }
        {
            ArenaMark scratch = scratch_begin(NULL);
            Str line = review_expander_context(f, row, scratch.arena);
            if (line.len)
                draw_text(r, fonts, line, view->text_x, y + fontset_metrics(fonts).baseline,
                          g_theme.dim, view->text_x, full.x + full.w * 0.45f);
            scratch_end(scratch);
        }
        char label[96];
        u32 n = row->b - row->a;
        snprintf(label, sizeof label,
                 row->blocked ? (rv->mode == MODE_GUIDE ? "%u lines, with changes of another step"
                                                        : "%u lines, with changes not shown")
                              : "%u unchanged line%s",
                 n, n == 1 ? "" : "s");
        f32 lx = full.x + full.w * 0.5f;
        draw_text(r, app->win->ui_fonts, str_from_cstr(label), lx, base, g_theme.dim, full.x,
                  full.x + full.w);
        break;
    }
    case ROW_HUNK:
        draw_hunk_row(rv, view, fonts, row, y);
        break;
    case ROW_THREAD:
        draw_thread_row(rv, view, row, y);
        break;
    case ROW_RESOLVED: {
        RectF box = review_card_box(rv, view);
        RectF band = {box.x, y + px(app, 2), box.w, lh - px(app, 4)};
        bool hover = rect_contains(band, app->assist.mouse_x, app->assist.mouse_y);
        gfx_rect_styled(r, band, hover ? g_theme.line_highlight : g_theme.panel,
                        px(app, UI_RADIUS_CARD), ui_hair(app), g_theme.panel_border);
        f32 d = px(app, 13);
        RectF icon = {band.x + px(app, 10), y + roundf((lh - d) * 0.5f), d, d};
        gfx_rect_styled(r, icon, color_alpha(g_theme.good, 0), d * 0.5f, ui_hair(app), g_theme.dim);
        ui_icon_draw(app, UI_CHECK, icon, g_theme.dim);
        draw_text(r, app->win->ui_fonts, row->text, icon.x + d + px(app, 8), base, g_theme.dim,
                  band.x, band.x + band.w - px(app, 24));
        ui_disclosure(app, band.x + band.w - px(app, 20), y + lh * 0.5f, px(app, 4), false,
                      g_theme.dim);
        break;
    }
    case ROW_COMPOSER:
        draw_composer_row(rv, view, row, y);
        break;
    }
}

// The file a document is the older side of, or UINT32_MAX.
u32 review_file_of_before(const Review *rv, const OpenDoc *od) {
    for (usize i = 0; i < rv->files.len; i++)
        if (rv->files.items[i].before == od) return (u32)i;
    return UINT32_MAX;
}

// The words that changed in a removed line of the older side, against the added line it is
// beside.
u32 review_left_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap) {
    UNUSED(view);
    Review *rv = user;
    if (!review_settings(rv->app)->word_diff || !rv->l_od) return 0;
    Excerpt ex;
    u32 src;
    if (!multi_to_source(rv->l_od->multi, row_start, &ex, &src) || ex.kind != EXCERPT_DELETED)
        return 0;
    u32 fi = review_file_of_before(rv, ex.owner);
    if (fi == UINT32_MAX) return 0;
    RvFile *f = &rv->files.items[fi];
    if (!f->after) return 0;
    const Rope *rope = buf_text(ex.source);
    u32 row = rope_offset_to_point(rope, src).row;
    const RvHunk *h = NULL;
    for (usize i = 0; i < f->hunks.len && !h; i++) {
        const RvHunk *x = &f->hunks.items[i];
        if (row >= x->old_start && row < x->old_start + x->old_count) h = x;
    }
    if (!h || row - h->old_start >= h->new_count) return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str mine = review_line_text(ex.source, row, scratch.arena);
    Str other =
        review_line_text(f->after->doc->buf, h->new_start + (row - h->old_start), scratch.arena);
    DiffSpans a = {0}, b = {0};
    u32 n = 0;
    if (diff_words(mine, other, &a, &b)) {
        u32 line_start = ex.start + (rope_line_start(rope, row) - ex.source_start);
        for (usize i = 0; i < a.len && n < cap; i++) {
            u32 s0 = MAX(line_start + a.items[i].start, row_start);
            u32 e0 = MIN(line_start + a.items[i].end, row_end);
            if (e0 > s0) starts[n] = s0, ends[n++] = e0;
        }
    }
    array_free(&a);
    array_free(&b);
    scratch_end(scratch);
    return n;
}

u32 review_hook_words(void *user, EditorView *view, u32 row_start, u32 row_end, u32 *starts,
                      u32 *ends, u32 cap) {
    UNUSED(view);
    Review *rv = user;
    if (!review_settings(rv->app)->word_diff) return 0;
    MultiBuffer *m = rv->od->multi;
    i32 p = multi_excerpt_at(m, row_start);
    if (p < 0 || (usize)p >= rv->parts.len) return 0;
    PartInfo *pi = &rv->parts.items[p];
    if (pi->hunk < 0 || pi->file >= rv->files.len) return 0;
    RvFile *f = &rv->files.items[pi->file];
    if ((usize)pi->hunk >= f->hunks.len || !f->before || !f->after) return 0;
    RvHunk *h = &f->hunks.items[pi->hunk];
    Excerpt ex;
    u32 src;
    if (!multi_to_source(m, row_start, &ex, &src)) return 0;
    if (ex.kind != EXCERPT_ADDED && ex.kind != EXCERPT_DELETED) return 0;
    bool removed = ex.kind == EXCERPT_DELETED;
    const Rope *rope = buf_text(ex.source);
    u32 row = rope_offset_to_point(rope, src).row;
    u32 k = removed ? row - h->old_start : row - h->new_start;
    if (row < (removed ? h->old_start : h->new_start) ||
        k >= (removed ? h->new_count : h->old_count))
        return 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str mine = review_line_text(ex.source, row, scratch.arena);
    Str other = removed ? review_line_text(f->after->doc->buf, h->new_start + k, scratch.arena)
                        : review_line_text(f->before->doc->buf, h->old_start + k, scratch.arena);
    DiffSpans a = {0}, b = {0};
    u32 n = 0;
    if (diff_words(removed ? mine : other, removed ? other : mine, &a, &b)) {
        DiffSpans *own = removed ? &a : &b;
        u32 line_start = ex.start + (rope_line_start(rope, row) - ex.source_start);
        for (usize i = 0; i < own->len && n < cap; i++) {
            u32 s = line_start + own->items[i].start, e = line_start + own->items[i].end;
            s = MAX(s, row_start);
            e = MIN(e, row_end);
            if (e > s) starts[n] = s, ends[n++] = e;
        }
    }
    array_free(&a);
    array_free(&b);
    scratch_end(scratch);
    return n;
}

// --- the bar and the side column -------------------------------------------------------------

static f32 pill(App *app, f32 x, RectF bar, const char *label, RectF *out, bool on) {
    Str t = str_from_cstr(label);
    f32 inset = px(app, UI_INSET);
    *out = (RectF){x, bar.y + inset, ui_button_width(app, t, 0), bar.h - 2 * inset};
    ui_button(app, *out, t, UI_BUTTON_FLAT, on ? UI_ON : 0);
    return x + out->w + px(app, UI_INSET);
}

void review_totals(Review *rv, u32 *added, u32 *removed) {
    *added = *removed = 0;
    for (usize i = 0; i < rv->files.len; i++) {
        *added += rv->files.items[i].added;
        *removed += rv->files.items[i].removed;
    }
}

// What the two sides are called in the bar: the branch reviewed (the current branch for the
// working tree), what it is compared with, and what the label adds to that name, such as
// "(merge base 1a2b3c4)".
void review_side_names(const Review *rv, Arena *arena, Str *newer, Str *older, Str *detail) {
    const App *app = rv->app;
    char n[200], o[200];
    review_base_sides(&rv->base, n, sizeof n, o, sizeof o);
    Str label = str_from_cstr(rv->sides.label);
    *detail = S("");
    *newer = n[0]                    ? str_dup(arena, str_from_cstr(n))
             : review_branch(rv).len ? review_branch(rv)
                                     : S("HEAD");
    char pull_branch[200];
    if (hosting_review_branch((App *)app, rv->spec, pull_branch, sizeof pull_branch))
        *newer = str_dup(arena, str_from_cstr(pull_branch));
    switch (rv->base.kind) {
    case REVIEW_HEAD:
    case REVIEW_INDEX:
        *older = label.len ? label : str_dup(arena, str_from_cstr(o));
        break;
    case REVIEW_COMMIT:
        *older = S("its parent");
        break;
    default:
        *older = str_dup(arena, str_from_cstr(o));
        if (str_starts_with(label, *older))
            *detail = str_trim(str_sub(label, older->len, label.len));
        break;
    }
}

// A side of the comparison in the bar: its name and a small triangle, in a box that lights up
// under the pointer.
static f32 chip(App *app, f32 x, RectF row, Str label, bool strong, RectF *out) {
    u32 state = UI_DROPDOWN | (strong ? UI_BOLD : 0);
    f32 inset = px(app, UI_INSET);
    *out = (RectF){x, row.y + inset, ui_button_width(app, label, state), row.h - 2 * inset};
    ui_button(app, *out, label, UI_BUTTON_OUTLINE, state);
    return x + out->w;
}

// The bar's buttons, for the shortcut hints.
void review_hint_bar(Review *rv) {
    App *app = rv->app;
    app_hint(app, rv->newer_button, "review-choose-branch");
    app_hint(app, rv->older_button, "review-choose-base");
    app_hint(app, rv->sec_tab[SEC_CHANGES], "review-section-changes");
    app_hint(app, rv->sec_tab[SEC_COMMITS], "review-section-commits");
    app_hint(app, rv->sec_tab[SEC_DISCUSSION], "review-section-discussion");
    app_hint(app, rv->filter_tab[FILTER_UNREVIEWED], "review-filter-unreviewed");
    app_hint(app, rv->filter_tab[FILTER_REVIEWED], "review-filter-reviewed");
    app_hint(app, rv->filter_tab[FILTER_ALL], "review-filter-all");
    app_hint(app, rv->full_button, "review-toggle-unchanged");
    app_hint(app, rv->tab_diff, "review-diff");
    app_hint(app, rv->agent_button, "review-agent");
    app_hint(app, rv->checks_button, "hosting-checks");
    app_hint(app, rv->submit_button, "hosting-submit-review");
}

f32 review_bar_row_h(App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, 14);
}

// Whether the review is a pull request's own page, opened from the list: its header names
// the pull request, where any other review names the branch and what it is compared with.
bool review_pull_page(const Review *rv, HostingPull *pull) {
    HostingPull p;
    bool is = hosting_review_pull(rv->app, rv->spec, &p);
    if (pull) *pull = is ? p : (HostingPull){0};
    return is && !p.linked;
}

u32 review_bar_rows(const Review *rv) {
    return 2 + (review_pull_page(rv, NULL) ? 1 : 0) + (rv->section == SEC_CHANGES ? 1 : 0) +
           (rv->section == SEC_CHANGES && rv->commit[0] ? 1 : 0);
}

// A tab of the bar: its label, and a count in a small pill when there is one (count < 0: none).
static f32 tab_draw(App *app, f32 x, RectF row, const char *label, i64 count, bool on, bool minor,
                    RectF *out) {
    Renderer *r = app->win->renderer;
    Str t = str_from_cstr(label);
    char num[24];
    snprintf(num, sizeof num, "%lld", (long long)count);
    Str n = str_from_cstr(num);
    f32 pad = px(app, UI_PAD), gap = px(app, UI_GAP), inset = px(app, UI_INSET);
    bool bold = on && !minor;
    f32 tw = ceilf(text_width(app->win->ui_fonts, t)) * (bold ? 1.06f : 1.0f);
    f32 nw = count >= 0 ? ui_badge_width(app, n) - px(app, UI_INSET) : 0;
    f32 w = tw + 2 * pad + (nw > 0 ? nw + gap : 0);
    *out = (RectF){x, row.y + inset, w, row.h - 2 * inset};
    // The tabs of the sections carry the accent; a choice inside a section is quieter: the
    // fill and the border of a flat button that is on.
    gfx_rect_styled(r, *out,
                    on && minor         ? g_theme.line_highlight
                    : on                ? color_alpha(g_theme.accent, 0.22f)
                    : ui_hot(app, *out) ? color_alpha(g_theme.line_highlight, 0.6f)
                                        : color_alpha(g_theme.panel, 0),
                    px(app, UI_RADIUS), on && minor ? ui_hair(app) : 0, g_theme.panel_border);
    f32 base = ui_text_base(app->win->ui_fonts, out->y, out->h);
    if (bold)
        draw_text_styled(r, app->win->ui_fonts, t, x + pad, base, g_theme.text, x, x + w,
                         FONT_BOLD);
    else
        draw_text(r, app->win->ui_fonts, t, x + pad, base, on ? g_theme.text : g_theme.dim, x,
                  x + w);
    // The count keeps its ring on the tab that is on, in the color of its text.
    if (nw > 0)
        ui_badge(app, (RectF){x + pad + tw + gap, out->y + px(app, 3), nw, out->h - px(app, 6)}, n,
                 on ? g_theme.text : g_theme.dim, false);
    return x + w + px(app, UI_INSET);
}

static f32 bar_tab(App *app, f32 x, RectF row, const char *label, i64 count, bool on, RectF *out) {
    return tab_draw(app, x, row, label, count, on, false, out);
}

// A choice inside a section: which changes are listed, which threads.
f32 review_filter_tab(App *app, f32 x, RectF row, const char *label, i64 count, bool on,
                      RectF *out) {
    return tab_draw(app, x, row, label, count, on, true, out);
}

// A button at the right of a row, laid out from the right: plain (0), with a border (1), or
// the one that matters (2). Returns where the next one ends.
static f32 bar_button(App *app, f32 right, RectF row, const char *label, int style, RectF *out) {
    Str t = str_from_cstr(label);
    f32 inset = px(app, UI_INSET), w = ui_button_width(app, t, 0);
    *out = (RectF){right - w, row.y + inset, w, row.h - 2 * inset};
    ui_button(app, *out, t,
              style == 2   ? UI_BUTTON_PRIMARY
              : style == 1 ? UI_BUTTON_OUTLINE
                           : UI_BUTTON_FLAT,
              0);
    return out->x - px(app, UI_GAP);
}

// A word in a tinted box: the state of a pull request.
static f32 bar_label(App *app, f32 x, RectF row, const char *label, Color c) {
    Str t = str_from_cstr(label);
    f32 w = ui_badge_width(app, t);
    ui_badge(app, (RectF){x, row.y + px(app, 5), w, row.h - px(app, 10)}, t, c, true);
    return x + w;
}

void review_draw_bar(Review *rv) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF bar = rv->bar;
    gfx_rect(r, bar, g_theme.background);
    f32 rh = review_bar_row_h(app), left = bar.x + px(app, 14), right = bar.x + bar.w - px(app, 14);
    HostingPull pull;
    bool page = review_pull_page(rv, &pull);
    rv->newer_button = rv->older_button = rv->checks_button = rv->submit_button = (RectF){0};
    rv->more_button = rv->agent_button = rv->full_button = rv->tab_diff = (RectF){0};
    rv->regen_button = rv->all_button = (RectF){0};
    memset(rv->sec_tab, 0, sizeof rv->sec_tab);
    memset(rv->filter_tab, 0, sizeof rv->filter_tab);
    u32 added, removed;
    review_totals(rv, &added, &removed);
    char label[160];
    ArenaMark scratch = scratch_begin(NULL);

    // The first row: what is reviewed, and at the right what can be done with it.
    RectF row = {bar.x, bar.y, bar.w, rh};
    f32 base = ui_text_base(app->win->ui_fonts, row.y, row.h), end = right;
    if (pull.number) {
        end = bar_button(app, end, row, "\xe2\x8b\xaf", 0, &rv->more_button);
        u32 drafts = review_draft_count(rv);
        if (drafts)
            snprintf(label, sizeof label, "Review (%u)", drafts);
        else
            snprintf(label, sizeof label, "Review");
        end = bar_button(app, end, row, label, 2, &rv->submit_button);
    }
    if (app->agent) end = bar_button(app, end, row, "Agent", 0, &rv->agent_button);
    f32 x = left;
    ui_icon_draw(app, UI_BRANCH, (RectF){x, row.y + px(app, 6), px(app, 16), row.h - px(app, 12)},
                 page && pull.draft ? g_theme.dim
                 : page             ? g_theme.good
                                    : g_theme.accent);
    x += px(app, 24);
    if (page) {
        snprintf(label, sizeof label, "#%u ", pull.number);
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), x, base, g_theme.dim, bar.x,
                      end);
        draw_text_styled(r, app->win->ui_fonts, str_from_cstr(pull.title), x, base, g_theme.text,
                         bar.x, end - px(app, 8), FONT_BOLD);
    } else {
        // The two sides, each a button that asks for another: the branch reviewed, then what it
        // is compared with.
        Str newer, older, detail;
        review_side_names(rv, scratch.arena, &newer, &older, &detail);
        x = chip(app, x - px(app, 6), row, newer, true, &rv->newer_button);
        x = draw_text(r, app->win->ui_fonts, S("since"), x + px(app, 8), base, g_theme.dim, bar.x,
                      end);
        x = chip(app, x + px(app, 8), row, older, false, &rv->older_button);
        if (detail.len)
            x = draw_text(r, app->win->ui_fonts, detail, x + px(app, 6), base, g_theme.dim, bar.x,
                          MIN(end, bar.x + bar.w * 0.7f));
        if (pull.number) {
            // The branch has a pull request: its number and what its checks say.
            snprintf(label, sizeof label, "#%u%s%s", pull.number,
                     pull.checks[0] ? " \xc2\xb7 " : "", pull.checks);
            if (x + px(app, 12) + text_width(app->win->ui_fonts, str_from_cstr(label)) < end)
                pill(app, x + px(app, 12), row, label, &rv->checks_button, false);
        }
    }

    // A pull request: its state, and who wants to merge what into what.
    if (page) {
        row.y += rh;
        base = ui_text_base(app->win->ui_fonts, row.y, row.h);
        x = bar_label(app, left, row, pull.draft ? "Draft" : "Open",
                      pull.draft ? g_theme.dim : g_theme.good);
        x = draw_text_styled(r, app->win->ui_fonts, str_from_cstr(pull.author), x + px(app, 10),
                             base, g_theme.text, bar.x, right, FONT_BOLD);
        x = draw_text(r, app->win->ui_fonts, S(" wants to merge "), x, base, g_theme.dim, bar.x,
                      right);
        f32 mono = row.y + roundf((row.h - fontset_metrics(app->win->fonts).line_height) * 0.5f) +
                   fontset_metrics(app->win->fonts).baseline;
        x = draw_text(r, app->win->fonts, str_from_cstr(pull.head), x, mono, g_theme.accent, bar.x,
                      right);
        x = draw_text(r, app->win->ui_fonts, S(" into "), x, base, g_theme.dim, bar.x, right);
        x = draw_text(r, app->win->fonts, str_from_cstr(pull.base), x, mono, g_theme.accent, bar.x,
                      right);
        snprintf(label, sizeof label, "+%u", added);
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), x + px(app, 14), base,
                      g_theme.good, bar.x, right);
        snprintf(label, sizeof label, "\xe2\x88\x92%u", removed);
        x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), x + px(app, 6), base,
                      g_theme.bad, bar.x, right);
        if (pull.checks[0] &&
            x + px(app, 14) + text_width(app->win->ui_fonts, str_from_cstr(pull.checks)) < right)
            pill(app, x + px(app, 14), row, pull.checks, &rv->checks_button, false);
    }

    // The sections.
    row.y += rh;
    x = bar.x + px(app, 10);
    u32 total, unreviewed;
    review_unit_counts(rv, &total, &unreviewed);
    static const u8 k_pull_order[] = {SEC_DISCUSSION, SEC_CHANGES, SEC_COMMITS};
    static const u8 k_local_order[] = {SEC_CHANGES, SEC_COMMITS, SEC_DISCUSSION};
    for (u32 i = 0; i < SEC_COUNT; i++) {
        u8 sec = page ? k_pull_order[i] : k_local_order[i];
        const char *name = sec == SEC_COMMITS      ? "Commits"
                           : sec == SEC_DISCUSSION ? "Discussion"
                           : page                  ? "Changes"
                                                   : "Review";
        i64 count = sec == SEC_COMMITS      ? (rv->commits ? (i64)rv->commits : -1)
                    : sec == SEC_DISCUSSION ? (page ? -1 : (i64)review_open_comments(rv))
                    : !rv->listed           ? -1
                    : page                  ? (i64)rv->files.len
                                            : (i64)unreviewed;
        if (sec == SEC_DISCUSSION && count == 0) count = -1;
        x = bar_tab(app, x, row, name, count, rv->section == sec, &rv->sec_tab[sec]);
    }

    // The Changes: which of them are shown, and how much there is.
    if (rv->section == SEC_CHANGES) {
        gfx_rect(r, (RectF){bar.x, row.y + rh - ui_hair(app), bar.w, ui_hair(app)},
                 g_theme.gutter_line);
        if (rv->commit[0]) {
            // One commit alone, and the way back.
            row.y += rh;
            gfx_rect(r, row, color_alpha(g_theme.accent, 0.10f));
            base = ui_text_base(app->win->ui_fonts, row.y, row.h);
            end = bar_button(app, right, row, "Show all changes", 1, &rv->all_button);
            snprintf(label, sizeof label, "Commit %.7s: ", rv->commit);
            x = draw_text(r, app->win->ui_fonts, str_from_cstr(label), left, base, g_theme.dim,
                          bar.x, end);
            draw_text_styled(r, app->win->ui_fonts, str_from_cstr(rv->commit_subject), x, base,
                             g_theme.text, bar.x, end - px(app, 8), FONT_BOLD);
        }
        row.y += rh;
        base = ui_text_base(app->win->ui_fonts, row.y, row.h);
        x = bar.x + px(app, 10);
        if (rv->mode == MODE_GUIDE) {
            x = bar_tab(app, x, row, "Guide", -1, true, &rv->tab_guide);
            x = bar_tab(app, x, row, "Changes", -1, false, &rv->tab_diff);
            if (!rv->call)
                x = pill(app, x + px(app, 8), row, "Regenerate", &rv->regen_button, false);
            draw_text(r, app->win->ui_fonts, str_from_cstr(rv->guide_note), x + px(app, 6), base,
                      g_theme.dim, bar.x, right);
        } else {
            rv->tab_guide = (RectF){0};
            x = review_filter_tab(app, x, row, "Unreviewed", rv->listed ? (i64)unreviewed : -1,
                                  rv->filter == FILTER_UNREVIEWED,
                                  &rv->filter_tab[FILTER_UNREVIEWED]);
            x = review_filter_tab(app, x, row, "Reviewed",
                                  rv->listed ? (i64)(total - unreviewed) : -1,
                                  rv->filter == FILTER_REVIEWED, &rv->filter_tab[FILTER_REVIEWED]);
            x = review_filter_tab(app, x, row, "All", rv->listed ? (i64)total : -1,
                                  rv->filter == FILTER_ALL, &rv->filter_tab[FILTER_ALL]);
            end = bar_button(app, right, row,
                             rv->full ? "Hide unchanged lines" : "Show unchanged lines", 0,
                             &rv->full_button);
            // How much changed, when there is room for it.
            char files[48], add[24], del[24];
            snprintf(files, sizeof files, "%zu file%s", rv->files.len,
                     rv->files.len == 1 ? "" : "s");
            snprintf(add, sizeof add, "+%u", added);
            snprintf(del, sizeof del, "\xe2\x88\x92%u", removed);
            f32 w = text_width(app->win->ui_fonts, str_from_cstr(files)) +
                    text_width(app->win->ui_fonts, str_from_cstr(add)) +
                    text_width(app->win->ui_fonts, str_from_cstr(del)) + px(app, 30);
            if (rv->listed && end - w > x + px(app, 8)) {
                f32 cx = end - w;
                cx = draw_text(r, app->win->ui_fonts, str_from_cstr(files), cx, base, g_theme.dim,
                               bar.x, end);
                cx = draw_text(r, app->win->ui_fonts, str_from_cstr(add), cx + px(app, 10), base,
                               g_theme.good, bar.x, end);
                draw_text(r, app->win->ui_fonts, str_from_cstr(del), cx + px(app, 6), base,
                          g_theme.bad, bar.x, end);
            }
        }
    }
    scratch_end(scratch);
    gfx_rect(r, (RectF){bar.x, bar.y + bar.h - ui_hair(app), bar.w, ui_hair(app)},
             g_theme.gutter_line);
}

static void list_rows(Review *rv) {
    array_clear(&rv->list);
    ArenaMark scratch = scratch_begin(NULL);
    Str filter = str_trim(rope_to_str(buf_text(rv->f_buf), scratch.arena));
    Str folder = S("\x01");
    for (usize i = 0; i < rv->files.len; i++) {
        RvFile *f = &rv->files.items[i];
        // The list is of what the cards show.
        if (rv->mode == MODE_DIFF && !review_file_shown(rv, f)) continue;
        if (filter.len) {
            bool hit = false;
            for (usize k = 0; k + filter.len <= f->f.path.len && !hit; k++) {
                hit = true;
                for (usize j = 0; j < filter.len && hit; j++) {
                    char a = f->f.path.ptr[k + j], b = filter.ptr[j];
                    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                    hit = a == b;
                }
            }
            if (!hit) continue;
        }
        Str dir = review_folder_of(f->f.path);
        if (!str_eq(dir, folder)) {
            folder = dir;
            if (dir.len) array_push(&rv->list, ((ListRow){UINT32_MAX, dir}));
        }
        array_push(&rv->list, ((ListRow){(u32)i, dir}));
    }
    scratch_end(scratch);
}

f32 review_list_row_h(App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, 8);
}

void review_draw_files(Review *rv) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF side = rv->side;
    gfx_rect(r, side, g_theme.background);
    f32 pad = px(app, UI_PANEL_PAD), rh = review_list_row_h(app);
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    f32 y = side.y + px(app, 8);
    rv->filter_rect = (RectF){side.x + pad, y, side.w - 2 * pad, um.line_height + px(app, 10)};
    bool typing = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_FILTER;
    field_draw(app, r, app->win->ui_fonts, rv->f_ed, rv->filter_rect, typing, S("Filter files"),
               app->win->scale, app->now_ns);
    y += rv->filter_rect.h + px(app, 8);
    rv->list_rect = (RectF){side.x, y, side.w, side.y + side.h - y};
    if (rv->f_seen != buf_text_edit_count(rv->f_buf) || !rv->list.len) {
        rv->f_seen = buf_text_edit_count(rv->f_buf);
        list_rows(rv);
    }
    f64 max = MAX((f64)rv->list.len * rh - rv->list_rect.h, 0);
    bool keys = app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_LIST;
    if (keys) {
        f64 sy = (f64)rv->list_sel * rh;
        if (sy < rv->list_scroll) rv->list_scroll = sy;
        if (sy + rh > rv->list_scroll + rv->list_rect.h)
            rv->list_scroll = sy + rh - rv->list_rect.h;
    }
    rv->list_scroll = CLAMP(rv->list_scroll, 0, max);
    u32 here = review_current_file(rv);
    gfx_clip(r, &rv->list_rect);
    for (usize i = 0; i < rv->list.len; i++) {
        f32 ry = rv->list_rect.y + (f32)i * rh - (f32)floor(rv->list_scroll);
        if (ry + rh < rv->list_rect.y || ry > rv->list_rect.y + rv->list_rect.h) continue;
        ListRow *lr = &rv->list.items[i];
        RectF rowr = {side.x + px(app, 6), ry, side.w - px(app, 12), rh};
        f32 base = ui_text_base(app->win->ui_fonts, ry, rh);
        if (lr->file == UINT32_MAX) {
            // A folder: its icon and its path, without the last "/".
            f32 fx = side.x + pad;
            fx += file_icon_draw(app, lr->folder, true, true, fx, ry, rh, g_theme.dim) + px(app, 4);
            draw_text(r, app->win->ui_fonts, str_sub(lr->folder, 0, lr->folder.len - 1), fx, base,
                      g_theme.dim, side.x, side.x + side.w - pad);
            continue;
        }
        RvFile *f = &rv->files.items[lr->file];
        bool sel = (keys && i == rv->list_sel) || lr->file == here;
        if (sel)
            gfx_rect_styled(r, rowr,
                            keys && i == rv->list_sel ? g_theme.selection : g_theme.line_highlight,
                            px(app, UI_RADIUS), 0, g_theme.line_highlight);
        f32 x = side.x + pad + (lr->folder.len ? px(app, 14) : 0);
        // What happened to it, as git says it: Added, Modified, Deleted, Renamed.
        char letter[2] = {f->f.status ? f->f.status : 'M', 0};
        bool read = review_file_reviewed(rv, f);
        draw_text_styled(r, app->win->ui_fonts, str_from_cstr(letter), x, base,
                         f->f.status == 'A'   ? g_theme.good
                         : f->f.status == 'D' ? g_theme.bad
                                              : g_theme.warn,
                         side.x, side.x + side.w, FONT_BOLD);
        x += px(app, 18);
        f32 counts = side.x + side.w - pad - px(app, 22);
        // A name longer than the room ends with an ellipsis rather than being cut.
        ArenaMark fit = scratch_begin(NULL);
        Str name = text_fit(fit.arena, app->win->ui_fonts, review_base_name(f->f.path),
                            MAX(counts - px(app, 30) - x, 0));
        x = draw_text(r, app->win->ui_fonts, name, x, base, read ? g_theme.dim : g_theme.text,
                      side.x, counts - px(app, 30));
        scratch_end(fit);
        if (f->open) {
            char c[16];
            snprintf(c, sizeof c, "%u", f->open);
            RectF badge = {x + px(app, 6), ry + px(app, 5),
                           ceilf(text_width(app->win->ui_fonts, str_from_cstr(c))) + px(app, 10),
                           rh - px(app, 10)};
            gfx_rect_styled(r, badge, color_alpha(g_theme.accent, 0.25f), badge.h * 0.5f, 0,
                            g_theme.accent);
            draw_text(r, app->win->ui_fonts, str_from_cstr(c), badge.x + px(app, 5), base,
                      g_theme.text, badge.x, badge.x + badge.w);
        }
        // Read: a check. Partly read: a dot. A click there marks the whole file, or unmarks it.
        RectF box = {side.x + side.w - pad - px(app, UI_CHECKBOX_SIDE),
                     ry + roundf((rh - px(app, UI_CHECKBOX_SIDE)) * 0.5f),
                     px(app, UI_CHECKBOX_SIDE), px(app, UI_CHECKBOX_SIDE)};
        bool partly = false;
        for (usize h = 0; !read && h < f->hunks.len; h++)
            partly |= review_is_reviewed(&rv->store, f->hunks.items[h].key);
        if (read) {
            ui_icon_draw(app, UI_CHECK, box, g_theme.good);
        } else if (partly) {
            f32 d = px(app, 7);
            gfx_rect_styled(r,
                            (RectF){box.x + (box.w - d) * 0.5f, box.y + (box.h - d) * 0.5f, d, d},
                            g_theme.warn, d * 0.5f, 0, g_theme.warn);
        } else if (rect_contains(rowr, app->assist.mouse_x, app->assist.mouse_y)) {
            ui_checkbox(app, box, S("Viewed"), false, false);
        }
    }
    gfx_clip(r, NULL);
    scrollbar_draw(app, &rv->list, rv->list_rect, rv->list_scroll, max, 0, 0);
    gfx_rect(r, (RectF){side.x + side.w - ui_hair(app), side.y, ui_hair(app), side.h},
             g_theme.gutter_line);
}

// The text of a step, drawn at y (or only measured when draw is false).
static StepLayout step_text(Review *rv, u32 s, f32 x, f32 y, f32 w, bool draw) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    FontMetrics um = fontset_metrics(app->win->ui_fonts);
    StepLayout l = {.y = y};
    const ReviewStep *st = &rv->guide.steps[s];
    f32 lh = um.line_height + px(app, 4);
    // The title, larger in weight.
    Str title = st->title;
    f32 cy = y;
    for (u32 guard = 0; title.len && guard < 6; guard++) {
        Str line = review_wrap_next(app->win->ui_fonts, &title, w);
        if (draw)
            draw_text_styled(r, app->win->ui_fonts, line, x, cy + um.baseline, g_theme.text, x,
                             x + w, FONT_BOLD);
        cy += lh;
    }
    // "01 / 07  [ ] Reviewed"
    char counter[32];
    snprintf(counter, sizeof counter, "%02u / %02u", s + 1, rv->guide.step_count);
    bool done = st->hunk_count > 0, partly = false;
    for (u32 k = 0; k < st->hunk_count; k++) {
        bool on = review_is_reviewed(&rv->store, st->hunks[k]);
        done &= on;
        partly |= on;
    }
    f32 nx = x;
    if (draw)
        nx = draw_text(r, app->win->ui_fonts, str_from_cstr(counter), x, cy + um.baseline,
                       g_theme.dim, x, x + w);
    else
        nx = x + ceilf(text_width(app->win->ui_fonts, str_from_cstr(counter)));
    l.check =
        (RectF){nx + px(app, 12), cy + roundf((um.line_height - px(app, UI_CHECKBOX_SIDE)) * 0.5f),
                px(app, UI_CHECKBOX_SIDE), px(app, UI_CHECKBOX_SIDE)};
    if (draw) {
        ui_checkbox(app, l.check, S("Reviewed"), done, partly);
        draw_text(r, app->win->ui_fonts, S("Reviewed"), l.check.x + l.check.w + px(app, 6),
                  cy + um.baseline, done ? g_theme.text : g_theme.dim, x, x + w);
    }
    l.check.w += px(app, 6) + ceilf(text_width(app->win->ui_fonts, S("Reviewed")));
    cy += lh + px(app, 10);
    Str body = st->body;
    for (u32 guard = 0; body.len && guard < 200; guard++) {
        Str line = review_wrap_next(app->win->ui_fonts, &body, w);
        if (draw)
            draw_text(r, app->win->ui_fonts, line, x, cy + um.baseline, g_theme.text, x, x + w);
        cy += lh;
    }
    cy += px(app, 12);
    // Its files.
    u32 last = UINT32_MAX, here = review_current_file(rv);
    for (u32 k = 0; k < st->hunk_count && l.file_count < ARRAY_LEN(l.files); k++) {
        HunkRef h;
        if (!review_find_key(rv, st->hunks[k], &h) || h.file == last) continue;
        last = h.file;
        RvFile *f = &rv->files.items[h.file];
        RectF row = {x - px(app, 6), cy, w + px(app, 12), um.line_height + px(app, 8)};
        l.files[l.file_count] = row;
        l.file_ids[l.file_count++] = h.file;
        if (draw) {
            if (h.file == here)
                gfx_rect_styled(r, row, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                                g_theme.line_highlight);
            f32 base = ui_text_base(app->win->ui_fonts, row.y, row.h);
            f32 fx = x +
                     file_icon_draw(app, f->f.path, false, false, x, row.y, row.h, g_theme.dim) +
                     px(app, 4);
            fx = draw_text(r, app->win->ui_fonts, review_base_name(f->f.path), fx, base,
                           name_color(f), x, x + w - px(app, 60));
            draw_text(r, app->win->ui_fonts, review_folder_of(f->f.path), fx + px(app, 8), base,
                      g_theme.dim, x, x + w - px(app, 60));
            draw_counts(app, f, x + w, base, x);
        }
        cy += row.h;
    }
    l.h = cy - y;
    return l;
}

// The text of the step beside its cards: it stays at the top while they scroll under it.
bool review_step_place(Review *rv, Tab *t, u32 s, f32 *out_y, StepLayout *out) {
    if (s >= rv->steps.len || s >= rv->guide.step_count) return false;
    App *app = rv->app;
    MultiBuffer *m = rv->od->multi;
    StepPlace pl = rv->steps.items[s];
    f32 top = review_offset_y(t, multi_excerpt(m, pl.first_part).start);
    Excerpt z = multi_excerpt(m, pl.last_part);
    f32 bottom = review_offset_y(t, z.end) + t->view.line_h;
    f32 x = rv->side.x + px(app, 22), w = rv->side.w - px(app, 40);
    StepLayout l = step_text(rv, s, x, 0, w, false);
    f32 y = MAX(top + px(app, 14), rv->side.y + px(app, 14));
    y = MIN(y, bottom - l.h - px(app, 10));
    y = MAX(y, top + px(app, 14));
    if (y > rv->side.y + rv->side.h || y + l.h < rv->side.y) return false;
    *out_y = y;
    if (out) *out = step_text(rv, s, x, y, w, false);
    return true;
}

void review_draw_guide_side(Review *rv, Tab *t) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF side = rv->side;
    gfx_rect(r, side, g_theme.background);
    gfx_clip(r, &side);
    f32 x = side.x + px(app, 22), w = side.w - px(app, 40);
    for (u32 s = 0; s < rv->guide.step_count; s++) {
        f32 y;
        if (review_step_place(rv, t, s, &y, NULL)) step_text(rv, s, x, y, w, true);
    }
    if (!rv->guide.step_count) {
        FontMetrics um = fontset_metrics(app->win->ui_fonts);
        draw_text(r, app->win->ui_fonts, S("No steps yet."), x, side.y + px(app, 20) + um.baseline,
                  g_theme.dim, side.x, side.x + side.w);
    }
    gfx_clip(r, NULL);
}
