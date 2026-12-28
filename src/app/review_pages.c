// The Commits and Discussion pages of a review (review.h).
#include "app/review.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// --- the pages: Commits and Discussion --------------------------------------------------------
//
// Drawn where the changes are, over the view, which stays as it was underneath. What takes a
// click is noted while drawing (rv->hits); the keys of a list move rv->page_sel.

// One commit's changes in place of all of them, with the marks of the review: a change read
// here is read there, as both are known by their lines.
void review_commit_open(Review *rv, u32 index) {
    if (index >= rv->log_count || rv->listing) return;
    const RvCommit *c = &rv->log[index];
    snprintf(rv->commit, sizeof rv->commit, "%.*s", (int)MIN(c->sha.len, sizeof rv->commit - 1),
             c->sha.ptr);
    snprintf(rv->commit_subject, sizeof rv->commit_subject, "%.*s",
             (int)MIN(c->subject.len, sizeof rv->commit_subject - 1), c->subject.ptr);
    if (rv->composing) review_composer_close(rv);
    review_comments_sync(rv);
    rv->built = false;
    rv->mode = MODE_DIFF;
    review_set_section(rv, SEC_CHANGES);
    rv->build_due = true;
    review_list_start(rv);
}

static void commit_close(Review *rv) {
    if (!rv->commit[0]) return;
    rv->commit[0] = rv->commit_subject[0] = 0;
    rv->built = false;
    rv->build_due = true;
    if (rv->listing)
        rv->list_again = true;
    else
        review_list_start(rv);
}

bool review_thread_listed(const Review *rv, const ReviewComment *c) {
    return c->resolved == rv->page_resolved;
}

u32 review_page_items(const Review *rv) {
    if (rv->section == SEC_COMMITS) return rv->log_count;
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++)
        n += review_thread_listed(rv, &rv->store.comments.items[i]);
    return n;
}

// The comment the Discussion lists at a place, counted from 0; NULL past the last.
ReviewComment *review_page_thread(Review *rv, u32 nth) {
    for (usize i = 0; i < rv->store.comments.len; i++) {
        ReviewComment *c = &rv->store.comments.items[i];
        if (review_thread_listed(rv, c) && nth-- == 0) return c;
    }
    return NULL;
}

// Shows a comment where it was made, among all the changes, and starts a reply when asked.
void review_thread_show(Review *rv, u64 id, bool reply) {
    App *app = rv->app;
    ReviewComment *c = review_find_comment(&rv->store, id);
    Tab *t = review_tab_of(app, rv);
    if (!c || !t) return;
    if (rv->commit[0]) {
        // Its lines are not this commit's: once all the changes are back.
        rv->show_thread = id;
        commit_close(rv);
        return;
    }
    if (c->resolved && !review_resolved_open(rv, id)) array_push(&rv->open_resolved, id);
    rv->mode = MODE_DIFF;
    rv->filter = FILTER_ALL;
    review_set_section(rv, SEC_CHANGES);
    review_rebuild(rv);
    app->win->focus = FOCUS_EDITOR;
    for (usize p = 0; p < rv->parts.len; p++) {
        u32 first = rv->parts.items[p].row;
        if (first == UINT32_MAX) continue;
        Excerpt e = multi_excerpt(rv->od->multi, (u32)p);
        for (u32 k = 0; first < rv->rows.len && k < rv->rows.items[first].count; k++) {
            const Row *row = &rv->rows.items[first + k];
            if (row->kind != ROW_THREAD || row->id != id) continue;
            editor_set_cursor(t->ed, e.start + k);
            DisplayPoint at = dmap_offset_to_point(editor_display(t->ed), e.start + k, BIAS_LEFT);
            t->view.target_y = MAX(eview_row_y(&t->view, at.row) - 4 * t->view.line_h, 0);
            t->view.seen_revision = editor_revision(t->ed);
            if (reply) review_composer_open(rv, row->file, NULL, 0, 0, id);
            app->dirty = true;
            return;
        }
    }
    app_set_status(app, "the lines of this comment are not among the changes any more");
}

// A comment as text for somewhere else: where it is, the lines, what was said.
static Str thread_text(const ReviewComment *c, Arena *arena) {
    Str s = str_fmt(arena, "%.*s:%u\n", STR_ARG(c->path), c->last + 1);
    Str quote = c->quote;
    while (quote.len) {
        usize nl = str_find_char(quote, '\n');
        s = str_fmt(arena, "%.*s> %.*s\n", STR_ARG(s), (int)(nl == STR_NPOS ? quote.len : nl),
                    quote.ptr);
        quote = nl == STR_NPOS ? S("") : str_sub(quote, nl + 1, quote.len);
    }
    s = str_fmt(arena, "%.*s\n%.*s\n", STR_ARG(s), STR_ARG(c->text));
    for (u32 k = 0; k < c->reply_count; k++)
        s = str_fmt(arena, "%.*s\n%.*s: %.*s\n", STR_ARG(s), STR_ARG(c->replies[k].author),
                    STR_ARG(c->replies[k].text));
    return s;
}

static void page_hit(Review *rv, PageHit h) {
    App *app = rv->app;
    ReviewComment *c =
        h.what >= HIT_THREAD && h.what <= HIT_COPY && h.index < rv->store.comments.len
            ? &rv->store.comments.items[h.index]
            : NULL;
    switch (h.what) {
    case HIT_COMMIT:
        review_commit_open(rv, h.index);
        break;
    case HIT_THREAD:
        if (c) review_thread_show(rv, c->id, false);
        break;
    case HIT_REPLY:
        if (c) review_thread_show(rv, c->id, true);
        break;
    case HIT_RESOLVE:
        if (c) review_comment_resolve(rv, c);
        break;
    case HIT_COPY:
        if (c) {
            ArenaMark scratch = scratch_begin(NULL);
            bool copied = clipboard_set(thread_text(c, scratch.arena));
            scratch_end(scratch);
            if (!c->resolved) review_comment_resolve(rv, c);
            app_set_status(app, copied ? "comment copied and resolved" : "comment resolved");
        }
        break;
    case HIT_OPEN:
    case HIT_RESOLVED:
        rv->page_resolved = h.what == HIT_RESOLVED;
        rv->page_sel = 0;
        rv->page_scroll = 0;
        break;
    case HIT_CHECKS:
        app_run_action(app, "hosting-checks");
        break;
    case HIT_NOTE:
        app_run_action(app, "hosting-comment");
        break;
    default:
        break;
    }
    app->dirty = true;
}

static bool page_mouse_down(Review *rv, f32 x, f32 y) {
    rv->focus = FOCUS_LIST;
    rv->app->win->focus = FOCUS_REVIEW;
    // The buttons of a card were noted after the card.
    for (usize i = rv->hits.len; i-- > 0;) {
        PageHit h = rv->hits.items[i];
        if (!rect_contains(h.r, x, y)) continue;
        page_hit(rv, h);
        break;
    }
    return true;
}

static void page_note(Review *rv, RectF r, u8 what, u32 index) {
    PageHit h = {r, what, index};
    array_push(&rv->hits, h);
}

static f32 code_base(App *app, f32 y, f32 h) {
    FontMetrics m = fontset_metrics(app->win->fonts);
    return y + roundf((h - m.line_height) * 0.5f) + m.baseline;
}

// A word that takes a click, laid out from the right. Returns where the next one ends.
static f32 page_button(Review *rv, f32 right, f32 y, f32 h, const char *label, u8 what, u32 index) {
    App *app = rv->app;
    Str t = str_from_cstr(label);
    f32 w = ui_button_width(app, t, 0);
    RectF b = {right - w, y + px(app, 1), w, h - px(app, 2)};
    ui_button(app, b, t, UI_BUTTON_FLAT, 0);
    page_note(rv, b, what, index);
    return b.x - px(app, UI_INSET);
}

static f32 page_line_h(App *app) {
    return fontset_metrics(app->win->ui_fonts).line_height + px(app, 6);
}

// A text in lines no wider than `w`, from `y` down; returns the height it takes. Only
// measured when `draw` is false.
static f32 page_text(App *app, Str text, f32 x, f32 y, f32 w, Color c, bool draw) {
    f32 lh = page_line_h(app), h = 0;
    u32 lines = 0;
    while (text.len && lines++ < 400) {
        Str line = review_wrap_next(app->win->ui_fonts, &text, w);
        if (draw)
            draw_text(app->win->renderer, app->win->ui_fonts, line, x,
                      ui_text_base(app->win->ui_fonts, y + h, lh), c, x, x + w);
        h += lh;
    }
    return h;
}

// One comment of the Discussion with its replies, in a box `w` wide at `y`. Returns its height.
static f32 thread_card(Review *rv, u32 index, f32 x, f32 y, f32 w, bool draw, bool draft) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    const ReviewComment *c = &rv->store.comments.items[index];
    f32 lh = page_line_h(app), pad = px(app, UI_CARD_PAD), cy = y + px(app, 8);
    ArenaMark scratch = scratch_begin(NULL);
    if (draw) {
        f32 right = x + w - pad + px(app, 6);
        if (!c->resolved)
            right = page_button(rv, right, cy, lh, "Copy and resolve", HIT_COPY, index);
        right = page_button(rv, right, cy, lh, c->resolved ? "Unresolve" : "Resolve", HIT_RESOLVE,
                            index);
        right = page_button(rv, right, cy, lh, "Reply", HIT_REPLY, index);
        Str place = str_fmt(scratch.arena, "%.*s:%u%s", STR_ARG(c->path), c->last + 1,
                            c->old_side ? " (old)" : "");
        draw_text(r, app->win->fonts, place, x + pad, code_base(app, cy, lh), g_theme.accent, x,
                  right - px(app, 8));
    }
    cy += lh;
    // The lines it is on, as they were: the first few.
    Str quote = c->quote;
    f32 quote_top = cy;
    for (u32 k = 0; k < 3 && quote.len; k++) {
        usize nl = str_find_char(quote, '\n');
        Str line = str_sub(quote, 0, nl == STR_NPOS ? quote.len : nl);
        quote = nl == STR_NPOS ? S("") : str_sub(quote, nl + 1, quote.len);
        if (draw)
            draw_text(r, app->win->fonts, line, x + pad + px(app, 10), code_base(app, cy, lh),
                      g_theme.dim, x, x + w - pad);
        cy += lh;
    }
    if (draw && cy > quote_top)
        gfx_rect(r,
                 (RectF){x + pad, quote_top + px(app, 2), MAX(2, px(app, 2)),
                         cy - quote_top - px(app, 4)},
                 g_theme.panel_border);
    for (u32 k = 0; k <= c->reply_count; k++) {
        Str author = k ? c->replies[k - 1].author : c->author;
        Str text = k ? c->replies[k - 1].text : c->text;
        i64 when = k ? c->replies[k - 1].time : c->time;
        f32 in = k ? px(app, 24) : 0;
        if (draw) {
            f32 base = ui_text_base(app->win->ui_fonts, cy, lh);
            f32 nx = draw_text_styled(r, app->win->ui_fonts, author, x + pad + in, base,
                                      g_theme.text, x, x + w - pad, FONT_BOLD);
            char since[32] = "";
            if (when > 0) review_ago(when, since, sizeof since);
            nx = draw_text(r, app->win->ui_fonts, str_from_cstr(since), nx + px(app, 8), base,
                           g_theme.dim, x, x + w - pad);
            if (!k && draft)
                draw_text(r, app->win->ui_fonts, S("Draft"), nx + px(app, 10), base,
                          g_theme.diagnostic_warning, x, x + w - pad);
        }
        cy += lh;
        cy += page_text(app, text, x + pad + in, cy, w - 2 * pad - in, g_theme.text, draw);
    }
    scratch_end(scratch);
    return cy + px(app, 8) - y;
}

void review_draw_page(Review *rv, bool focused) {
    App *app = rv->app;
    Renderer *r = app->win->renderer;
    RectF area = rv->view_area;
    array_clear(&rv->hits);
    gfx_rect(r, area, g_theme.background);
    gfx_clip(r, &area);
    f32 lh = page_line_h(app), line = ui_hair(app);
    f32 w = MIN(area.w - px(app, 48), px(app, 900)), x = area.x + px(app, 24);
    f32 y = area.y + px(app, 14) - (f32)floor(rv->page_scroll);
    HostingPull pull;
    bool page = review_pull_page(rv, &pull);
    RectF sel_box = {0};
    ArenaMark scratch = scratch_begin(NULL);
    if (rv->error[0] || !rv->listed) {
        draw_text(r, app->win->ui_fonts,
                  rv->error[0] ? str_from_cstr(rv->error) : S("Listing\xe2\x80\xa6"), x,
                  ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, x, x + w);
        y += lh;
    } else if (rv->section == SEC_COMMITS) {
        if (!rv->log_count) {
            draw_text(r, app->win->ui_fonts, S("No commits."), x,
                      ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, x, x + w);
            y += lh;
        }
        f32 sha_w = ceilf(text_width(app->win->fonts, S("0000000"))) + px(app, 16);
        for (u32 i = 0; i < rv->log_count; i++) {
            const RvCommit *c = &rv->log[i];
            RectF row = {x, y, w, lh + px(app, 6)};
            bool sel = rv->page_sel == i;
            bool hover = rect_contains(row, app->assist.mouse_x, app->assist.mouse_y) &&
                         rect_contains(area, app->assist.mouse_x, app->assist.mouse_y);
            if ((sel && focused) || hover)
                gfx_rect_styled(r, row,
                                sel && focused ? color_alpha(g_theme.accent, 0.18f)
                                               : color_alpha(g_theme.line_highlight, 0.6f),
                                px(app, UI_RADIUS), 0, g_theme.panel_border);
            if (sel) sel_box = row;
            page_note(rv, row, HIT_COMMIT, i);
            char since[32] = "";
            if (c->time > 0) review_ago(c->time, since, sizeof since);
            Str who = str_fmt(scratch.arena, "%.*s%s%s", STR_ARG(c->author),
                              since[0] ? " \xc2\xb7 " : "", since);
            f32 ww = ceilf(text_width(app->win->ui_fonts, who)), end = x + w - px(app, 10);
            draw_text(r, app->win->fonts, str_sub(c->sha, 0, MIN(c->sha.len, 7)), x + px(app, 10),
                      code_base(app, row.y, row.h), g_theme.accent, x, x + w);
            draw_text(r, app->win->ui_fonts, c->subject, x + px(app, 10) + sha_w,
                      ui_text_base(app->win->ui_fonts, row.y, row.h), g_theme.text, x,
                      end - ww - px(app, 12));
            draw_text(r, app->win->ui_fonts, who, end - ww,
                      ui_text_base(app->win->ui_fonts, row.y, row.h), g_theme.dim, x, end);
            y += row.h;
        }
    } else {
        if (page) {
            // What the pull request says it is.
            Str body = hosting_review_body(app, rv->spec);
            if (!str_trim(body).len) body = S("No description provided.");
            f32 inner = w - px(app, 24);
            f32 h = lh + page_text(app, body, x, y, inner, g_theme.text, false) + px(app, 16);
            gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, UI_RADIUS_CARD), line,
                            g_theme.panel_border);
            f32 base = ui_text_base(app->win->ui_fonts, y + px(app, 8), lh);
            f32 nx = draw_text_styled(r, app->win->ui_fonts, str_from_cstr(pull.author),
                                      x + px(app, 12), base, g_theme.text, x, x + w, FONT_BOLD);
            draw_text(r, app->win->ui_fonts, S("opened this pull request"), nx + px(app, 6), base,
                      g_theme.dim, x, x + w - px(app, 12));
            page_text(app, body, x + px(app, 12), y + px(app, 8) + lh, inner, g_theme.text, true);
            y += h + px(app, 12);
            // Its conversation: what was said of the whole of it.
            Str who, said;
            i64 when;
            for (u32 k = 0; hosting_review_note(app, rv->spec, k, &who, &said, &when); k++) {
                h = lh + page_text(app, said, x, y, inner, g_theme.text, false) + px(app, 16);
                gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, UI_RADIUS_CARD),
                                line, g_theme.panel_border);
                base = ui_text_base(app->win->ui_fonts, y + px(app, 8), lh);
                nx = draw_text_styled(r, app->win->ui_fonts, who, x + px(app, 12), base,
                                      g_theme.text, x, x + w, FONT_BOLD);
                char since[32] = "";
                if (when > 0) review_ago(when, since, sizeof since);
                nx = draw_text(r, app->win->ui_fonts, S("commented"), nx + px(app, 6), base,
                               g_theme.dim, x, x + w - px(app, 12));
                draw_text(r, app->win->ui_fonts, str_from_cstr(since), nx + px(app, 8), base,
                          g_theme.dim, x, x + w - px(app, 12));
                page_text(app, said, x + px(app, 12), y + px(app, 8) + lh, inner, g_theme.text,
                          true);
                y += h + px(app, 12);
            }
        }
        // Which threads: those to answer, or those done with.
        u32 open = review_open_comments(rv), all = (u32)rv->store.comments.len;
        RectF tabs = {x, y, w, review_bar_row_h(app)}, tab;
        f32 tx = review_filter_tab(app, x, tabs, "Open", open, !rv->page_resolved, &tab);
        page_note(rv, tab, HIT_OPEN, 0);
        review_filter_tab(app, tx, tabs, "Resolved", all - open, rv->page_resolved, &tab);
        page_note(rv, tab, HIT_RESOLVED, 0);
        y += tabs.h + px(app, 8);
        u32 nth = 0;
        for (usize i = 0; i < rv->store.comments.len; i++) {
            const ReviewComment *c = &rv->store.comments.items[i];
            if (!review_thread_listed(rv, c)) continue;
            bool draft = pull.number && !c->host && !c->resolved;
            f32 h = thread_card(rv, (u32)i, x, y, w, false, draft);
            RectF box = {x, y, w, h};
            bool sel = rv->page_sel == nth;
            if (y + h >= area.y && y <= area.y + area.h) {
                gfx_rect_styled(r, box, g_theme.panel, px(app, UI_RADIUS_CARD), line,
                                sel && focused ? g_theme.accent : g_theme.panel_border);
                page_note(rv, box, HIT_THREAD, (u32)i);
                thread_card(rv, (u32)i, x, y, w, true, draft);
            }
            if (sel) sel_box = box;
            y += h + px(app, 10);
            nth++;
        }
        if (!nth) {
            draw_text(r, app->win->ui_fonts,
                      rv->page_resolved ? S("No resolved threads.")
                      : all             ? S("No open threads.")
                                        : S("No comments yet. Comment on a line of the changes "
                                            "with the + beside it."),
                      x, ui_text_base(app->win->ui_fonts, y, lh), g_theme.dim, x, x + w);
            y += lh;
        }
        if (page) {
            // Where the pull request stands.
            y += px(app, 6);
            u32 drafts = review_draft_count(rv);
            f32 h = lh * (drafts ? 2 : 1) + px(app, 16);
            gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, px(app, UI_RADIUS_CARD), line,
                            g_theme.panel_border);
            f32 cy = y + px(app, 8), base = ui_text_base(app->win->ui_fonts, cy, lh);
            f32 nx = draw_text_styled(r, app->win->ui_fonts, S("Checks"), x + px(app, 12), base,
                                      g_theme.text, x, x + w, FONT_BOLD);
            draw_text(r, app->win->ui_fonts,
                      pull.checks[0] ? str_from_cstr(pull.checks) : S("none reported yet"),
                      nx + px(app, 10), base, g_theme.dim, x, x + w - px(app, 120));
            f32 bx = page_button(rv, x + w - px(app, 8), cy, lh, "Show checks", HIT_CHECKS, 0);
            page_button(rv, bx, cy, lh, "Comment", HIT_NOTE, 0);
            if (drafts) {
                Str note = str_fmt(scratch.arena,
                                   "%u draft comment%s: sent with the review (Review, above).",
                                   drafts, drafts == 1 ? "" : "s");
                draw_text(r, app->win->ui_fonts, note, x + px(app, 12),
                          ui_text_base(app->win->ui_fonts, cy + lh, lh), g_theme.dim, x,
                          x + w - px(app, 12));
            }
            y += h;
        }
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
    f64 height = (f64)(y - area.y) + floor(rv->page_scroll) + px(app, 24);
    f64 max = MAX(height - area.h, 0);
    // The commit or thread the keys moved to comes into view.
    if (rv->page_reveal && sel_box.h > 0) {
        if (sel_box.y < area.y) rv->page_scroll -= area.y - sel_box.y + px(app, 8);
        if (sel_box.y + sel_box.h > area.y + area.h)
            rv->page_scroll += sel_box.y + sel_box.h - (area.y + area.h) + px(app, 8);
        app->dirty = true;
    }
    rv->page_reveal = false;
    if (rv->page_scroll > max || rv->page_scroll < 0) {
        rv->page_scroll = CLAMP(rv->page_scroll, 0, max);
        app->dirty = true;
    }
    scrollbar_draw(app, &rv->hits, area, rv->page_scroll, max, 0, 0);
}

// A click on the older side of the split layout. Its rows are level with the tab's view's, so
// a row drawn across both sides is clicked as there; the + of a line's gutter comments on it,
// a removed line as it was, an unchanged one as it is now. Anywhere else the cursor of the
// tab's view goes to the row beside the click: the older side has none of its own.
static bool left_mouse_down(Review *rv, Tab *t, f32 x, f32 y) {
    App *app = rv->app;
    EditorView *left = &rv->l_view;
    bool in_gap;
    u32 drow = eview_row_at(left, (f64)(y - left->area.y) + left->scroll_y, &in_gap);
    DisplayMap *dm = editor_display(t->ed);
    if (in_gap || drow >= dmap_row_count(dm)) return true;
    u32 offset = dmap_point_to_offset(dm, (DisplayPoint){drow, 0});
    f32 row_y = left->area.y + (f32)(eview_row_y(left, drow) - floor(left->scroll_y));
    Row *row = review_row_at(rv, offset, NULL);
    if (row && row->kind != ROW_PAD) return review_click_row(rv, t, row, offset, x, y, row_y);
    if (app->win->focus == FOCUS_REVIEW && rv->focus != FOCUS_COMMENT)
        app->win->focus = FOCUS_EDITOR;
    editor_set_cursor(t->ed, offset);
    if (x >= left->area.x + px(app, 24) || !review_settings(app)->comments) return true;
    Excerpt ex;
    u32 src;
    u32 left_offset = dmap_point_to_offset(editor_display(rv->l_ed), (DisplayPoint){drow, 0});
    if (!multi_to_source(rv->l_od->multi, left_offset, &ex, &src) || ex.kind == EXCERPT_SPACE)
        return true;
    review_gutter_press(rv, t, y, true);
    return true;
}

bool review_mouse_down(App *app, Tab *t, const Event *ev) {
    Review *rv = review_rv_of(t);
    if (!rv) return false;
    f32 x = ev->x, y = ev->y;
    app->dirty = true;
    if (rect_contains(rv->bar, x, y)) {
        for (u8 i = 0; i < SEC_COUNT; i++)
            if (rect_contains(rv->sec_tab[i], x, y)) review_set_section(rv, i);
        for (u8 i = 0; i < FILTER_COUNT; i++)
            if (rect_contains(rv->filter_tab[i], x, y)) review_set_filter(rv, i);
        if (rect_contains(rv->tab_diff, x, y))
            review_set_mode(rv, MODE_DIFF);
        else if (rect_contains(rv->all_button, x, y))
            commit_close(rv);
        else if (rect_contains(rv->full_button, x, y))
            act_review(app, REVIEW_TOGGLE_UNCHANGED, 0);
        else if (rect_contains(rv->more_button, x, y))
            app_run_action(app, "hosting-pull-menu");
        else if (rect_contains(rv->agent_button, x, y))
            app_run_action(app, "review-agent");
        else if (rect_contains(rv->checks_button, x, y))
            app_run_action(app, "hosting-checks");
        else if (rect_contains(rv->submit_button, x, y))
            app_run_action(app, "hosting-submit-review");
        else if (rect_contains(rv->regen_button, x, y))
            act_review(app, REVIEW_REGENERATE_GUIDE, 0);
        else if (rect_contains(rv->newer_button, x, y))
            act_review(app, REVIEW_CHOOSE_NEWER, 0);
        else if (rect_contains(rv->older_button, x, y))
            act_review(app, REVIEW_CHOOSE_OLDER, 0);
        return true;
    }
    if (rv->section != SEC_CHANGES) return page_mouse_down(rv, x, y);
    if (rv->side.w > 0 && rect_contains(rv->side, x, y)) {
        if (rv->mode == MODE_GUIDE) {
            for (u32 s = 0; s < rv->guide.step_count; s++) {
                f32 sy;
                StepLayout l;
                if (!review_step_place(rv, t, s, &sy, &l)) continue;
                if (rect_contains(l.check, x, y)) {
                    review_toggle_step(rv, s);
                    return true;
                }
                for (u32 k = 0; k < l.file_count; k++) {
                    if (!rect_contains(l.files[k], x, y)) continue;
                    for (usize c = 0; c < rv->cards.len; c++) {
                        PartInfo *pi = &rv->parts.items[rv->cards.items[c]];
                        if (pi->step == s && review_card_file(rv, (u32)c) == l.file_ids[k]) {
                            review_go_to_card(rv, (u32)c);
                            break;
                        }
                    }
                    return true;
                }
            }
            return true;
        }
        if (rect_contains(rv->filter_rect, x, y)) {
            rv->focus = FOCUS_FILTER;
            app->win->focus = FOCUS_REVIEW;
            return true;
        }
        if (rect_contains(rv->list_rect, x, y)) {
            f32 rh = review_list_row_h(app);
            u32 i = (u32)(((f64)(y - rv->list_rect.y) + rv->list_scroll) / rh);
            if (i >= rv->list.len) return true;
            rv->list_sel = i;
            rv->focus = FOCUS_LIST;
            app->win->focus = FOCUS_REVIEW;
            ListRow *lr = &rv->list.items[i];
            f32 pad = px(app, UI_CARD_PAD);
            if (lr->file != UINT32_MAX && x > rv->side.x + rv->side.w - pad - px(app, 18))
                review_toggle_reviewed(rv, lr->file);
            else
                review_list_open(rv, i);
        }
        return true;
    }
    if (rv->split_on && rect_contains(rv->left_area, x, y) && !rect_contains(rv->sticky, x, y))
        return left_mouse_down(rv, t, x, y);
    if (!rect_contains(t->view.area, x, y) && !rect_contains(rv->sticky, x, y)) return false;
    if (rect_contains(rv->sticky, x, y) && rv->sticky_file < rv->files.len) {
        Row fake = review_row_of(ROW_FILE, rv->sticky_file);
        HeaderLayout h = review_header_layout(app, rv->sticky);
        if (rect_contains(h.check, x, y) || (x >= h.check.x && x < h.menu.x))
            review_toggle_reviewed(rv, rv->sticky_file);
        else if (rect_contains(h.menu, x, y))
            review_file_menu(rv, x, y);
        else
            review_go_to_file(rv, fake.file);
        return true;
    }
    if (app->win->focus == FOCUS_REVIEW && rv->focus != FOCUS_COMMENT)
        app->win->focus = FOCUS_EDITOR;
    bool in_gap;
    f64 at = (f64)(y - t->view.area.y) + t->view.scroll_y;
    u32 drow = eview_row_at(&t->view, at, &in_gap);
    if (in_gap) return false;
    u32 offset = dmap_point_to_offset(editor_display(t->ed), (DisplayPoint){drow, 0});
    Row *row = review_row_at(rv, offset, NULL);
    if (row) {
        f32 row_y = t->view.area.y + (f32)(eview_row_y(&t->view, drow) - floor(t->view.scroll_y));
        return review_click_row(rv, t, row, offset, x, y, row_y);
    }
    // The + in the gutter of a line starts a comment on it, and on the lines it is dragged over.
    if (x < t->view.area.x + px(app, 24) && review_settings(app)->comments) {
        Excerpt ex;
        u32 src;
        if (multi_to_source(rv->od->multi, offset, &ex, &src) && ex.kind != EXCERPT_SPACE) {
            review_gutter_press(rv, t, y, false);
            return true;
        }
    }
    if (app->win->focus == FOCUS_REVIEW) app->win->focus = FOCUS_EDITOR;
    return false;
}

bool review_scroll(App *app, Tab *t, const Event *ev) {
    Review *rv = review_rv_of(t);
    if (rv && rv->section != SEC_CHANGES) {
        rv->page_scroll += ev->scroll_y;
        app->dirty = true;
        return true;
    }
    if (rv && rv->split_on && rect_contains(rv->left_area, ev->x, ev->y)) {
        // The two sides go up and down as one; each goes sideways on its own.
        eview_scroll_by(&t->view, 0, ev->scroll_y, false);
        eview_scroll_by(&rv->l_view, ev->scroll_x, 0, false);
        app->dirty = true;
        return true;
    }
    if (!rv || rv->mode != MODE_DIFF || !rv->show_files || !rect_contains(rv->side, ev->x, ev->y))
        return false;
    rv->list_scroll += ev->scroll_y;
    app->dirty = true;
    return true;
}

bool review_type(App *app, Str text) {
    Review *rv = review_active_review(app);
    if (!rv || app->win->focus != FOCUS_EDITOR || text.len != 1) return false;
    Tab *t = review_tab_of(app, rv);
    if (!t || editor_sel_count(t->ed) != 1) return false;
    // Single keys on a header or a blank row, where they could not type anyway.
    if (!review_row_at(rv, sel_head(editor_primary(t->ed)), NULL)) return false;
    switch (text.ptr[0]) {
    case 'n':
        act_review(app, REVIEW_NEXT_FILE, 0);
        return true;
    case 'p':
        act_review(app, REVIEW_PREVIOUS_FILE, 0);
        return true;
    case 'r':
        act_review(app, REVIEW_TOGGLE_REVIEWED, 0);
        return true;
    case 'c':
        act_review(app, REVIEW_COMMENT, 0);
        return true;
    default:
        return false;
    }
}

Editor *review_editor(App *app) {
    Review *rv = review_active_review(app);
    if (!rv) return NULL;
    if (rv->focus == FOCUS_COMMENT && rv->composing) return rv->c_ed;
    if (rv->focus == FOCUS_FILTER) return rv->f_ed;
    return NULL;
}

const char *review_context(App *app) {
    Review *rv = review_active_review(app);
    if (!rv) return "review-list";
    return rv->focus == FOCUS_COMMENT  ? "review-comment"
           : rv->focus == FOCUS_FILTER ? "review-filter"
                                       : "review-list";
}

bool review_refused(App *app, OpenDoc *od) {
    Review *rv = od->review;
    if (!rv) return false;
    Tab *t = review_tab_of(app, rv);
    Excerpt ex;
    u32 at;
    bool revision = t && multi_to_source(od->multi, sel_head(editor_primary(t->ed)), &ex, &at) &&
                    (ex.kind == EXCERPT_DELETED || ex.owner != NULL);
    if (revision && ex.kind != EXCERPT_DELETED) {
        bool live = false;
        for (usize i = 0; i < rv->files.len; i++)
            live |= rv->files.items[i].after == ex.owner && rv->files.items[i].live;
        revision = !live;
    }
    app_set_status(app, revision
                            ? "this side of the review is a revision: open the file to change it"
                            : "an edit has to stay inside the lines of one file");
    return true;
}
