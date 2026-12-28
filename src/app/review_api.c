// What the rest of the application asks of a review (review.h): queries for tests, previews,
// the hosting service's threads, the actions, and the agent's view of a review.
#include "app/review.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// --- for application tests --------------------------------------------------------------------

bool review_query(App *app, Str name, Str arg, Arena *arena, Str *out, Str *error) {
    UNUSED(arg);
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) {
        *error = S("no review is open");
        return false;
    }
    Str newer, older, detail;
    review_side_names(rv, arena, &newer, &older, &detail);
    if (str_eq(name, S("review.spec"))) {
        *out = str_dup(arena, str_from_cstr(rv->spec));
    } else if (str_eq(name, S("review.branch"))) {
        *out = str_dup(arena, newer);
    } else if (str_eq(name, S("review.base"))) {
        *out = str_dup(arena, older);
    } else if (str_eq(name, S("review.against"))) {
        // The whole of what follows the arrow: "main (merge base 1a2b3c4)".
        *out = str_dup(arena, str_from_cstr(rv->sides.label));
    } else if (str_eq(name, S("review.editable"))) {
        *out = rv->listed && !rv->sides.new_rev[0] ? S("true") : S("false");
    } else if (str_eq(name, S("review.files"))) {
        // The files in order, each with its status letter and counts: "M a.txt +1 -1".
        *out = S("");
        for (usize i = 0; i < rv->files.len; i++) {
            const RvFile *f = &rv->files.items[i];
            *out = str_fmt(arena, "%.*s%s%c %.*s +%u -%u", STR_ARG(*out), i ? ", " : "",
                           f->f.status, STR_ARG(f->f.path), f->added, f->removed);
        }
    } else if (str_eq(name, S("review.coverage"))) {
        // What each file's header says of its changed lines: "a.c: changed lines: 1 of 2 covered".
        *out = S("");
        for (usize i = 0; i < rv->files.len; i++) {
            const RvFile *f = &rv->files.items[i];
            char text[64];
            bool all;
            if (!review_changed_coverage(rv, f, text, sizeof text, &all)) continue;
            *out = str_fmt(arena, "%.*s%s%.*s: %s", STR_ARG(*out), out->len ? "; " : "",
                           STR_ARG(f->f.path), text);
        }
    } else if (str_eq(name, S("review.hidden"))) {
        // Each row of hidden lines as the view has them now: how many, and what the row says
        // the lines after it are in. "13: int main(void) {; 1: "
        *out = S("");
        bool any = false;
        for (usize i = 0; i < rv->rows.len; i++) {
            const Row *row = &rv->rows.items[i];
            // The header of a change stands for the lines hidden above it.
            if (row->kind != ROW_EXPAND && !(row->kind == ROW_HUNK && row->b > row->a)) continue;
            const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
            *out = str_fmt(arena, "%.*s%s%u: %.*s", STR_ARG(*out), any ? "; " : "", row->b - row->a,
                           STR_ARG(review_expander_context(f, row, arena)));
            any = true;
        }
    } else if (str_eq(name, S("review.layout"))) {
        // What is shown, then what was asked for when that differs: "unified (split asked)".
        *out = rv->split_on ? S("split") : rv->split ? S("unified (split asked)") : S("unified");
    } else if (str_eq(name, S("review.rows"))) {
        // The display rows of the newer side, and of the older side in the split layout: the
        // same number when the two are level.
        Tab *t = review_tab_of(app, rv);
        u32 n = t ? dmap_row_count(editor_display(t->ed)) : 0;
        *out = rv->split_on ? str_fmt(arena, "%u | %u", dmap_row_count(editor_display(rv->l_ed)), n)
                            : str_fmt(arena, "%u", n);
    } else if (str_eq(name, S("review.row"))) {
        // Display row N, from 1: the text of the newer side, or in the split layout
        // "older | newer". A row that is not a line of a file is empty; one with no line on
        // a side says "~".
        Tab *t = review_tab_of(app, rv);
        u32 n = 0;
        for (usize i = 0; i < arg.len && arg.ptr[i] >= '0' && arg.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(arg.ptr[i] - '0');
        if (!t || n < 1 || n > dmap_row_count(editor_display(t->ed))) {
            *error = S("there is no such row");
            return false;
        }
        Str side[2] = {S(""), S("")};
        for (u32 k = 0; k < 2; k++) {
            if (k == 0 && !rv->split_on) continue;
            Editor *ed = k == 0 ? rv->l_ed : t->ed;
            MultiBuffer *m = k == 0 ? rv->l_od->multi : rv->od->multi;
            DisplayMap *dm = editor_display(ed);
            if (n > dmap_row_count(dm)) continue;
            u32 offset = dmap_point_to_offset(dm, (DisplayPoint){n - 1, 0});
            Excerpt ex;
            u32 src;
            if (!multi_to_source(m, offset, &ex, &src) || ex.kind == EXCERPT_SPACE) {
                Row *row = k == 1 ? review_row_at(rv, offset, NULL) : NULL;
                Excerpt other;
                bool pad = k == 1 ? row && row->kind == ROW_PAD
                                  : review_level_row(rv, offset, &other, &row) && !row;
                side[k] = pad ? S("~") : S("");
                continue;
            }
            const Rope *rope = buf_text(ex.source);
            side[k] = review_line_text(ex.source, rope_offset_to_point(rope, src).row, arena);
        }
        *out = rv->split_on ? str_fmt(arena, "%.*s | %.*s", STR_ARG(side[0]), STR_ARG(side[1]))
                            : side[1];
    } else if (str_eq(name, S("review.file"))) {
        // The path of the file the cursor is in, empty off every file.
        Tab *t = review_tab_of(app, rv);
        i32 card = t ? review_card_at(rv, sel_head(editor_primary(t->ed))) : -1;
        u32 fi = card >= 0 ? review_card_file(rv, (u32)card) : UINT32_MAX;
        *out = fi < rv->files.len ? str_dup(arena, rv->files.items[fi].f.path) : S("");
    } else if (str_eq(name, S("review.reviewed"))) {
        *out = str_fmt(arena, "%u / %zu", review_files_reviewed(rv), rv->files.len);
    } else if (str_eq(name, S("review.mode"))) {
        *out = rv->mode == MODE_GUIDE ? S("guide") : S("diff");
    } else if (str_eq(name, S("review.commits"))) {
        *out = str_fmt(arena, "%u", rv->commits);
    } else if (str_eq(name, S("review.comments"))) {
        *out = str_fmt(arena, "%u", review_open_comments(rv));
    } else if (str_eq(name, S("review.proposals"))) {
        // The agent's proposals waiting under their lines: "a.c:3 (old) N", one per line.
        Str list = S("");
        for (usize i = 0; i < rv->proposals.len; i++) {
            const RvProposal *p = &rv->proposals.items[i];
            list = str_fmt(arena, "%.*s%s%s:%u%s %u", STR_ARG(list), i ? "\n" : "", p->path,
                           p->last + 1, p->left ? " (old)" : "", p->number);
        }
        *out = list;
    } else if (str_eq(name, S("review.threads"))) {
        *out = str_fmt(arena, "%zu", rv->store.comments.len);
    } else if (str_eq(name, S("review.thread"))) {
        // "path:LINE author: text | author: reply", then what it is: resolved, of the service.
        u64 n = 0;
        for (usize i = 0; i < arg.len && i < 9; i++)
            n = arg.ptr[i] >= '0' && arg.ptr[i] <= '9' ? n * 10 + (u64)(arg.ptr[i] - '0') : 0;
        if (!n || n > rv->store.comments.len) {
            *error = S("review.thread takes the number of a thread, from 1");
            return false;
        }
        const ReviewComment *c = &rv->store.comments.items[n - 1];
        Str s = str_fmt(arena, "%.*s:%u%s %.*s: %.*s", STR_ARG(c->path), c->last + 1,
                        c->old_side ? " (old)" : "", STR_ARG(c->author), STR_ARG(c->text));
        for (u32 k = 0; k < c->reply_count; k++)
            s = str_fmt(arena, "%.*s | %.*s: %.*s", STR_ARG(s), STR_ARG(c->replies[k].author),
                        STR_ARG(c->replies[k].text));
        *out = str_fmt(arena, "%.*s%s%s", STR_ARG(s), c->resolved ? " [resolved]" : "",
                       c->host ? " [service]" : "");
    } else if (str_eq(name, S("review.section"))) {
        static const char *const k_names[] = {"changes", "commits", "discussion"};
        *out = str_from_cstr(k_names[rv->section]);
    } else if (str_eq(name, S("review.filter"))) {
        static const char *const k_names[] = {"unreviewed", "reviewed", "all"};
        *out = str_from_cstr(k_names[rv->filter]);
    } else if (str_eq(name, S("review.changes"))) {
        // The changes not read yet, of all of them: "2 / 5".
        u32 total, unreviewed;
        review_unit_counts(rv, &total, &unreviewed);
        *out = str_fmt(arena, "%u / %u", unreviewed, total);
    } else if (str_eq(name, S("review.hunks"))) {
        // The header of each change shown, in order: "@@ -1,3 +1,4 @@", then "[reviewed]".
        *out = S("");
        bool any = false;
        for (usize i = 0; i < rv->rows.len; i++) {
            const Row *row = &rv->rows.items[i];
            const RvFile *f = row->file < rv->files.len ? &rv->files.items[row->file] : NULL;
            if (row->kind != ROW_HUNK || !f) continue;
            *out =
                str_fmt(arena, "%.*s%s%.*s%s", STR_ARG(*out), any ? "; " : "", STR_ARG(row->text),
                        review_hunks_reviewed(rv, f, row->h0, row->h1) ? " [reviewed]" : "");
            any = true;
        }
    } else if (str_eq(name, S("review.unchanged"))) {
        *out = rv->full ? S("shown") : S("hidden");
    } else if (str_eq(name, S("review.log"))) {
        // The subjects of the commits listed, the newest first.
        *out = S("");
        for (u32 i = 0; i < rv->log_count; i++)
            *out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(*out), i ? " | " : "",
                           STR_ARG(rv->log[i].subject));
    } else if (str_eq(name, S("review.commit"))) {
        // The subject of the commit shown alone, empty with all the changes.
        *out = str_dup(arena, str_from_cstr(rv->commit[0] ? rv->commit_subject : ""));
    } else if (str_eq(name, S("review.discussion"))) {
        // What the Discussion lists, "open" or "resolved", then each thread: "path:LINE text".
        *out = rv->page_resolved ? S("resolved") : S("open");
        for (usize i = 0; i < rv->store.comments.len; i++) {
            const ReviewComment *c = &rv->store.comments.items[i];
            if (!review_thread_listed(rv, c)) continue;
            *out = str_fmt(arena, "%.*s | %.*s:%u %.*s", STR_ARG(*out), STR_ARG(c->path),
                           c->last + 1, STR_ARG(c->text));
        }
    } else if (str_eq(name, S("review.conversation"))) {
        // The comments on the pull request itself: "author: text", the oldest first.
        *out = S("");
        Str who, said;
        i64 when;
        for (u32 k = 0; hosting_review_note(app, rv->spec, k, &who, &said, &when); k++)
            *out = str_fmt(arena, "%.*s%s%.*s: %.*s", STR_ARG(*out), k ? " | " : "", STR_ARG(who),
                           STR_ARG(said));
    } else if (str_eq(name, S("review.selected"))) {
        // The commit or thread of a page the keys are on, from 1; 0 on the changes.
        *out = str_fmt(arena, "%u", rv->section == SEC_CHANGES ? 0 : rv->page_sel + 1);
    } else if (str_eq(name, S("review.state"))) {
        *out = rv->listing || !rv->listed ? S("listing") : rv->error[0] ? S("error") : S("ready");
    } else {
        *error = str_fmt(arena, "unknown query \"%.*s\"", STR_ARG(name));
        return false;
    }
    return true;
}

bool review_target(App *app, Str name, RectF *out) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) return false;
    static const struct {
        const char *name;
        usize offset;
    } k_parts[] = {
        {"branch", offsetof(Review, newer_button)},
        {"base", offsetof(Review, older_button)},
        {"guide", offsetof(Review, tab_guide)},
        {"diff", offsetof(Review, tab_diff)},
        {"tab-changes", offsetof(Review, sec_tab[SEC_CHANGES])},
        {"tab-commits", offsetof(Review, sec_tab[SEC_COMMITS])},
        {"tab-discussion", offsetof(Review, sec_tab[SEC_DISCUSSION])},
        {"filter-unreviewed", offsetof(Review, filter_tab[FILTER_UNREVIEWED])},
        {"filter-reviewed", offsetof(Review, filter_tab[FILTER_REVIEWED])},
        {"filter-all", offsetof(Review, filter_tab[FILTER_ALL])},
        {"unchanged", offsetof(Review, full_button)},
        {"all-changes", offsetof(Review, all_button)},
        {"more", offsetof(Review, more_button)},
        {"agent", offsetof(Review, agent_button)},
        {"comment-explain", offsetof(Review, c_explain)},
        {"comment-ask", offsetof(Review, c_ask)},
        {"comment-review", offsetof(Review, c_review)},
        {"checks", offsetof(Review, checks_button)},
        {"submit", offsetof(Review, submit_button)},
        {"older-side", offsetof(Review, left_area)},
        {"newer-side", offsetof(Review, main_area)},
    };
    // "plus:N", "older-plus:N": the + of the gutter on display row N, from 1, of the newer
    // side or of the split layout's older side.
    bool older = str_starts_with(name, S("older-plus:"));
    if (older || str_starts_with(name, S("plus:"))) {
        Tab *t = review_tab(app);
        EditorView *view = older ? &rv->l_view : &t->view;
        u32 n = 0;
        for (usize i = str_find_char(name, ':') + 1; i < name.len; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u32)(name.ptr[i] - '0');
        }
        if ((older && !rv->split_on) || n < 1 || n > dmap_row_count(editor_display(t->ed)))
            return false;
        f32 y = view->area.y + (f32)(eview_row_y(view, n - 1) - floor(view->scroll_y));
        f32 d = MIN(view->line_h - px(app, 2), px(app, 18));
        *out = (RectF){view->area.x + px(app, 3), y + roundf((view->line_h - d) * 0.5f), d, d};
        return y >= view->area.y && y + view->line_h <= view->area.y + view->area.h;
    }
    // Of a page: "commit:N" a commit of the Commits; of the Discussion "thread:N" a thread
    // listed and "thread-reply:N", "thread-resolve:N", "thread-copy:N" its buttons, N from 1;
    // "threads-open", "threads-resolved" and "page-checks".
    static const struct {
        const char *name;
        u8 what;
        bool counted;
    } k_hits[] = {
        {"commit:", HIT_COMMIT, true},
        {"thread:", HIT_THREAD, true},
        {"thread-reply:", HIT_REPLY, true},
        {"thread-resolve:", HIT_RESOLVE, true},
        {"thread-copy:", HIT_COPY, true},
        {"threads-open", HIT_OPEN, false},
        {"threads-resolved", HIT_RESOLVED, false},
        {"page-checks", HIT_CHECKS, false},
        {"page-comment", HIT_NOTE, false},
    };
    for (usize k = 0; k < ARRAY_LEN(k_hits); k++) {
        Str prefix = str_from_cstr(k_hits[k].name);
        if (k_hits[k].counted ? !str_starts_with(name, prefix) : !str_eq(name, prefix)) continue;
        if (rv->section == SEC_CHANGES) return false;
        u32 n = 0;
        for (usize i = prefix.len; i < name.len && i < prefix.len + 6; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u32)(name.ptr[i] - '0');
        }
        if (k_hits[k].counted && !n) return false;
        // The buttons of the Nth thread are those noted with its place in the store.
        u32 index = n ? n - 1 : 0;
        if (k_hits[k].counted && k_hits[k].what != HIT_COMMIT) {
            ReviewComment *c = review_page_thread(rv, n - 1);
            if (!c) return false;
            index = (u32)(c - rv->store.comments.items);
        }
        for (usize i = rv->hits.len; i-- > 0;) {
            const PageHit *h = &rv->hits.items[i];
            if (h->what != k_hits[k].what || h->index != index) continue;
            *out = h->r;
            // A card is clicked where it has no button: its upper left.
            if (h->what == HIT_THREAD) *out = (RectF){h->r.x, h->r.y, px(app, 40), px(app, 24)};
            return rect_contains(rv->view_area, out->x + out->w * 0.5f, out->y + out->h * 0.5f);
        }
        return false;
    }
    // "hunk:N", "hunk-revert:N": the mark and the Revert of the Nth change shown, from 1.
    bool revert = str_starts_with(name, S("hunk-revert:"));
    if (revert || str_starts_with(name, S("hunk:"))) {
        Tab *t = review_tab(app);
        EditorView *view = &t->view;
        u32 n = 0, seen = 0;
        for (usize i = str_find_char(name, ':') + 1; i < name.len; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u32)(name.ptr[i] - '0');
        }
        if (rv->section != SEC_CHANGES) return false;
        for (usize p = 0; n && p < rv->parts.len; p++) {
            u32 first = rv->parts.items[p].row;
            if (first == UINT32_MAX) continue;
            Excerpt e = multi_excerpt(rv->od->multi, (u32)p);
            for (u32 k = 0; first < rv->rows.len && k < rv->rows.items[first].count; k++) {
                const Row *row = &rv->rows.items[first + k];
                if (row->kind != ROW_HUNK || ++seen != n) continue;
                DisplayPoint at =
                    dmap_offset_to_point(editor_display(t->ed), e.start + k, BIAS_LEFT);
                f32 y = view->area.y + (f32)(eview_row_y(view, at.row) - floor(view->scroll_y));
                EditorView *across = rv->split_on ? &rv->wide : view;
                HunkLayout h = review_hunk_layout(
                    rv, row, (RectF){across->area.x, y, across->area.w, view->line_h});
                *out = revert ? h.revert : h.check;
                return out->w > 0 && y >= view->area.y &&
                       y + view->line_h <= view->area.y + view->area.h;
            }
        }
        return false;
    }
    // "proposal-accept:N", "proposal-discuss:N", "proposal-dismiss:N": a button of proposal N
    // under its lines.
    static const char *const k_verbs[] = {
        "proposal-accept:", "proposal-discuss:", "proposal-dismiss:"};
    for (int v = 0; v < 3; v++) {
        Str prefix = str_from_cstr(k_verbs[v]);
        if (!str_starts_with(name, prefix)) continue;
        u64 n = 0;
        for (usize i = prefix.len; i < name.len && i < prefix.len + 9; i++) {
            if (name.ptr[i] < '0' || name.ptr[i] > '9') return false;
            n = n * 10 + (u64)(name.ptr[i] - '0');
        }
        Tab *t = review_tab(app);
        EditorView *view = &t->view;
        for (usize p = 0; n && p < rv->parts.len; p++) {
            u32 r = rv->parts.items[p].row;
            const Row *row = r < rv->rows.len ? &rv->rows.items[r] : NULL;
            if (!row || row->kind != ROW_THREAD || row->sub != LINE_AUTHOR ||
                row->id != PROPOSAL_MARK + n)
                continue;
            Excerpt e = multi_excerpt(rv->od->multi, (u32)p);
            DisplayPoint at = dmap_offset_to_point(editor_display(t->ed), e.start, BIAS_LEFT);
            f32 y = view->area.y + (f32)(eview_row_y(view, at.row) - floor(view->scroll_y));
            ThreadButtons b =
                review_thread_buttons(rv, review_card_box(rv, view), y, view->line_h, true);
            *out = v == 0 ? b.resolve : v == 1 ? b.reply : b.del;
            return y >= view->area.y && y + view->line_h <= view->area.y + view->area.h;
        }
        return false;
    }
    for (usize i = 0; i < ARRAY_LEN(k_parts); i++) {
        if (!str_eq(name, str_from_cstr(k_parts[i].name))) continue;
        *out = *(const RectF *)(const void *)((const char *)rv + k_parts[i].offset);
        return out->w > 0;
    }
    return false;
}

// --- previews -------------------------------------------------------------------------------
//
// A Markdown file, a picture or a PDF of the review is shown as it is on the side the cursor is
// on (the newer one, or the older one for a deleted file or a removed line). The working tree's
// file is opened where it is; a revision is copied under the data folder, in a folder named by
// its content, so that the viewer reads a file of the same name.

static bool is_markdown_path(Str path) {
    return str_ends_with(path, S(".md")) || str_ends_with(path, S(".markdown")) ||
           str_ends_with(path, S(".mdx"));
}

static bool previewable(Str path, Arena *arena) {
    return is_markdown_path(path) || str_ends_with(path, S(".svg")) || pcb_is_board_file(path) ||
           preview_is_image(str_cstr(arena, path));
}

// Shows a file of the disk as a picture: an SVG or a circuit board is drawn rather than
// shown as text.
static void preview_path(App *app, const char *path) {
    Tab *t = app_open_path(app, path);
    if (t && t->kind == TAB_TEXT && preview_is_drawn(t->od)) {
        t->kind = TAB_IMAGE;
        t->zoom = 0; // fit
        t->pan_x = t->pan_y = 0;
    }
    app->win->focus = FOCUS_EDITOR;
}

typedef struct PreviewJob {
    App *app;
    u64 serial;
    Arena *arena;
    char top[4096];
    ReviewSides sides;
    bool old_side;
    Str path, data_dir;
    Str written; // the copy, empty when the revision could not be read or written
} PreviewJob;

static void preview_posted(void *arg) {
    PreviewJob *j = arg;
    if (review_by_serial(j->app, j->serial)) {
        if (j->written.len)
            preview_path(j->app, str_cstr(j->arena, j->written));
        else
            app_set_status(j->app, "%.*s cannot be read from git", STR_ARG(j->path));
    }
    arena_free(j->arena);
    free(j);
}

static void preview_work(void *arg) {
    PreviewJob *j = arg;
    Str data;
    if (review_read_side(j->arena, j->top, &j->sides, j->old_side, j->path, &data)) {
        char key[33];
        review_hunk_key(j->path, data, S(""), key);
        Str dir = str_fmt(j->arena, "%.*s/review-preview/%.16s", STR_ARG(j->data_dir), key);
        Str file = str_fmt(j->arena, "%.*s/%.*s", STR_ARG(dir), STR_ARG(review_base_name(j->path)));
        char *d =
            str_cstr(j->arena, str_fmt(j->arena, "%.*s/review-preview", STR_ARG(j->data_dir)));
        if (os_make_dir(d) && os_make_dir(str_cstr(j->arena, dir)) &&
            os_write_file(str_cstr(j->arena, file), data))
            j->written = file;
    }
    pool_post_main(j->app->pool, preview_posted, j);
}

static void preview_file(Review *rv, u32 fi, bool old_side) {
    App *app = rv->app;
    RvFile *f = &rv->files.items[fi];
    ArenaMark scratch = scratch_begin(NULL);
    Str path = old_side && f->f.from.len ? f->f.from : f->f.path;
    if (!previewable(path, scratch.arena)) {
        app_set_status(app, "only Markdown files, pictures, SVG and PDF files have a preview");
        scratch_end(scratch);
        return;
    }
    // A deleted file has only its older side, an added one only its newer.
    if (f->f.status == 'D') old_side = true;
    if (f->f.status == 'A') old_side = false;
    if (is_markdown_path(path) && (old_side ? f->before : f->after)) {
        // The side's document, as the review has it (the working tree's own when it is live),
        // rendered in a tab of its own.
        Tab *t = app_show_doc(app, old_side ? f->before : f->after);
        t->kind = TAB_MARKDOWN;
    } else if (!old_side && f->live) {
        preview_path(app, str_cstr(scratch.arena,
                                   str_fmt(scratch.arena, "%s/%.*s", rv->top, STR_ARG(path))));
    } else {
        PreviewJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->app = app;
        j->serial = rv->serial;
        j->arena = arena_new(0);
        snprintf(j->top, sizeof j->top, "%s", rv->top);
        j->sides = rv->sides;
        j->old_side = old_side;
        j->path = str_dup(j->arena, path);
        j->data_dir = str_dup(j->arena, config_data_dir(scratch.arena));
        pool_submit_named(app->pool, "Review", preview_work, j);
    }
    scratch_end(scratch);
}

// --- for the hosting service (hosting.c) ----------------------------------------------------

const char *review_spec(App *app) {
    Review *rv = review_rv_of(review_tab(app));
    return rv && rv->listed && !rv->listing ? rv->spec : NULL;
}

u64 review_marks_serial(App *app) {
    Review *rv = review_rv_of(review_tab(app));
    return rv ? rv->marks_serial : 0;
}

u32 review_file_count(App *app) {
    Review *rv = review_rv_of(review_tab(app));
    // One commit alone says nothing of the files of the whole change.
    return rv && !rv->commit[0] ? (u32)rv->files.len : 0;
}

Str review_file_state(App *app, u32 index, bool *reviewed) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv || index >= rv->files.len) return S("");
    *reviewed = review_file_reviewed(rv, &rv->files.items[index]);
    return rv->files.items[index].f.path;
}

void review_mark_path_reviewed(App *app, Str path, bool on) {
    Review *rv = review_rv_of(review_tab(app));
    u32 fi = rv && !rv->commit[0] ? review_file_index(rv, path) : UINT32_MAX;
    if (fi == UINT32_MAX || review_file_reviewed(rv, &rv->files.items[fi]) == on) return;
    review_set_file_reviewed(rv, &rv->files.items[fi], on);
}

u32 review_set_host_threads(App *app, const ReviewComment *threads, u32 count) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) return 0;
    // The lines of the comments written here as they are now, before all are placed again.
    review_comments_sync(rv);
    if (rv->composing && rv->c_reply) {
        ReviewComment *c = review_find_comment(&rv->store, rv->c_reply);
        if (c && c->host) review_composer_close(rv);
    }
    review_remove_host_comments(&rv->store);
    u32 shown = 0;
    for (u32 i = 0; i < count; i++) {
        ReviewComment c = threads[i];
        u32 fi = review_file_index(rv, c.path);
        if (fi == UINT32_MAX) continue;
        const RvFile *f = &rv->files.items[fi];
        if (!(c.old_side ? f->before : f->after)) continue;
        c.object = str_from_cstr(c.old_side ? rv->sides.old_rev : rv->sides.new_rev);
        review_add_comment(&rv->store, &c);
        shown++;
    }
    review_place_comments(rv);
    review_count_comments(rv);
    rv->build_due = true;
    app->dirty = true;
    return shown;
}

u32 review_drafts(App *app, Arena *arena, ReviewComment **out) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) return 0;
    review_comments_sync(rv);
    ReviewComment *list = arena_alloc_n(arena, ReviewComment, rv->store.comments.len + 1);
    u32 n = 0;
    for (usize i = 0; i < rv->store.comments.len; i++) {
        const ReviewComment *c = &rv->store.comments.items[i];
        if (c->host || c->resolved) continue;
        list[n] = *c;
        list[n].path = str_dup(arena, c->path);
        list[n].text = str_dup(arena, c->text);
        list[n].replies = NULL;
        list[n++].reply_count = 0;
    }
    *out = list;
    return n;
}

void review_drafts_sent(App *app, const u64 *ids, u32 count) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) return;
    for (u32 i = 0; i < count; i++) {
        ReviewComment *c = review_find_comment(&rv->store, ids[i]);
        if (c && !c->host) review_comment_delete(rv, ids[i]);
    }
}

// --- actions --------------------------------------------------------------------------------

// Whether a part of the view shows lines of a change: added or removed lines, or in the split
// layout the blank rows beside lines only the older side has.
static bool part_changed(Review *rv, u32 p) {
    Excerpt ex = multi_excerpt(rv->od->multi, p);
    if (ex.kind == EXCERPT_ADDED || ex.kind == EXCERPT_DELETED) return true;
    return p < rv->parts.len && rv->parts.items[p].hunk >= 0;
}

bool review_enabled(App *app, const char *action) {
    Review *rv = review_active_review(app);
    if ((!strncmp(action, "review-open", 11) && strcmp(action, "review-open-file") != 0) ||
        !strcmp(action, "review-compare"))
        return app->git.repo;
    if (!strcmp(action, "review-choose-branch") || !strcmp(action, "review-choose-base"))
        return review_rv_of(review_tab(app)) != NULL;
    if (!rv) return false;
    if (!strcmp(action, "review-regenerate-guide")) return rv->mode == MODE_GUIDE && !rv->call;
    if (!strcmp(action, "review-send-comments") || !strcmp(action, "review-export-comments"))
        return rv->store.comments.len > 0;
    if (!strcmp(action, "review-preview-file")) {
        u32 fi = review_current_file(rv);
        ArenaMark scratch = scratch_begin(NULL);
        bool ok = fi != UINT32_MAX && previewable(rv->files.items[fi].f.path, scratch.arena);
        scratch_end(scratch);
        return ok;
    }
    if (!strcmp(action, "review-stage-file") || !strcmp(action, "review-revert-file"))
        return !rv->sides.new_rev[0] && review_current_file(rv) != UINT32_MAX;
    return true;
}

static void comments_text(Review *rv, bool unresolved, ByteBuf *out) {
    review_comments_sync(rv);
    char title[300];
    snprintf(title, sizeof title, "%s against %s",
             rv->sides.new_rev[0] ? rv->spec
                                  : (review_branch(rv).len ? "the working tree" : "HEAD"),
             rv->sides.label);
    review_comments_markdown(&rv->store, str_from_cstr(title), unresolved, out);
}

static void revert_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Review *rv = review_active_review(app);
    // The file the question named, not the one the cursor is in by now.
    if (!rv || !rv->revert_path) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_from_cstr(rv->revert_path));
    free(rv->revert_path);
    rv->revert_path = NULL;
    if (item->ref != 1) {
        scratch_end(scratch);
        return;
    }
    if (rv->sides.old_index) {
        git_run_change(app, (const char *[]){"restore", "--worktree", "--", path, NULL},
                       "put back as staged");
    } else {
        git_run_change(app,
                       (const char *[]){"restore", "--source", rv->sides.old_rev, "--worktree",
                                        "--", path, NULL},
                       "put back as it is in the base");
    }
    scratch_end(scratch);
}

void act_review(App *app, int what, int b) {
    UNUSED(b);
    if (what == REVIEW_OPEN) {
        review_open(app, NULL, S(""));
        return;
    }
    if (what == REVIEW_COMPARE) {
        if (!app->git.repo) {
            app_set_status(app, "this folder is not in a git repository");
            return;
        }
        // The current branch against the default one, with what is not committed; the two
        // sides in the bar then change either.
        review_open_default(app, "merge-base");
        return;
    }
    if (what == REVIEW_CHOOSE_NEWER || what == REVIEW_CHOOSE_OLDER) {
        if (!review_rv_of(review_tab(app))) {
            app_set_status(app, "open a review first (Git > Compare Branches)");
            return;
        }
        app_reveal_tab(app, review_tab(app));
        review_ask_start(app, what == REVIEW_CHOOSE_NEWER ? ASK_NEWER : ASK_OLDER);
        return;
    }
    Review *rv = review_active_review(app);
    if (!rv) {
        app_set_status(app, "open a review first (Git > Review Changes…)");
        return;
    }
    Tab *t = review_tab_of(app, rv);
    i32 card = review_current_card(rv);
    u32 fi = review_current_file(rv);
    app->dirty = true;
    switch (what) {
    case REVIEW_REFRESH:
        review_list_start(rv);
        break;
    case REVIEW_NEXT_FILE:
    case REVIEW_PREVIOUS_FILE:
        if (!rv->cards.len) break;
        if (what == REVIEW_NEXT_FILE)
            review_go_to_card(rv, card < 0 ? 0 : (u32)MIN((usize)card + 1, rv->cards.len - 1));
        else
            review_go_to_card(rv, card <= 0 ? 0 : (u32)card - 1);
        break;
    case REVIEW_NEXT_UNREVIEWED: {
        for (usize k = 1; k <= rv->cards.len; k++) {
            u32 c = (u32)(((usize)(card < 0 ? 0 : card) + k) % rv->cards.len);
            if (!review_file_reviewed(rv, &rv->files.items[review_card_file(rv, c)])) {
                review_go_to_card(rv, c);
                return;
            }
        }
        app_set_status(app, "every file is reviewed");
        break;
    }
    case REVIEW_TOGGLE_REVIEWED:
        // From the list of files: the file of the row chosen there, and the view stays.
        if (app->win->focus == FOCUS_REVIEW && rv->focus == FOCUS_LIST) {
            if (rv->list_sel < rv->list.len && rv->list.items[rv->list_sel].file != UINT32_MAX)
                review_toggle_reviewed(rv, rv->list.items[rv->list_sel].file);
            break;
        }
        if (rv->mode == MODE_GUIDE && card >= 0) {
            u32 step = rv->parts.items[rv->cards.items[card]].step;
            if (step != UINT32_MAX && fi != UINT32_MAX) {
                review_toggle_reviewed(rv, fi);
                break;
            }
        }
        if (fi != UINT32_MAX) {
            review_toggle_reviewed(rv, fi);
            if (review_settings(app)->collapse_reviewed &&
                review_file_reviewed(rv, &rv->files.items[fi]))
                act_review(app, REVIEW_NEXT_UNREVIEWED, 0);
        }
        break;
    case REVIEW_COLLAPSE_ALL:
    case REVIEW_EXPAND_ALL:
        for (usize i = 0; i < rv->files.len; i++) {
            rv->files.items[i].fold = what == REVIEW_COLLAPSE_ALL;
            rv->files.items[i].fold_set = true;
        }
        rv->build_due = true;
        break;
    case REVIEW_TOGGLE_FILE:
        review_toggle_fold(rv, fi);
        break;
    case REVIEW_NEXT_CHANGE:
    case REVIEW_PREVIOUS_CHANGE: {
        if (!t) break;
        MultiBuffer *m = rv->od->multi;
        i32 here = multi_excerpt_at(m, sel_head(editor_primary(t->ed)));
        i32 n = (i32)multi_count(m), step = what == REVIEW_NEXT_CHANGE ? 1 : -1;
        for (i32 p = here + step; p >= 0 && p < n; p += step) {
            Excerpt ex = multi_excerpt(m, (u32)p);
            if (!part_changed(rv, (u32)p)) continue;
            // The start of a run of changed lines, not its middle.
            if (p > 0 && step > 0 && part_changed(rv, (u32)p - 1) && p - 1 != here) continue;
            editor_set_cursor(t->ed, ex.start);
            t->view.seen_revision = 0;
            break;
        }
        break;
    }
    case REVIEW_COMMENT:
        review_comment_here(rv);
        break;
    case REVIEW_COMMENT_SAVE:
        review_composer_save(rv);
        break;
    case REVIEW_COMMENT_RESOLVE:
    case REVIEW_COMMENT_REPLY:
    case REVIEW_COMMENT_DELETE: {
        Row *row = review_cursor_row(rv, t);
        ReviewComment *c =
            row && row->kind == ROW_THREAD ? review_find_comment(&rv->store, row->id) : NULL;
        if (!c) {
            app_set_status(app, "put the cursor on a comment first (review-next-comment)");
        } else if (what == REVIEW_COMMENT_RESOLVE) {
            review_comment_resolve(rv, c);
            app_set_status(app, c->resolved ? "comment resolved" : "comment open again");
        } else if (what == REVIEW_COMMENT_REPLY) {
            review_composer_open(rv, row->file, NULL, 0, 0, c->id);
        } else if (!c->host) {
            review_comment_delete(rv, c->id);
            app_set_status(app, "comment deleted");
        } else {
            review_comment_delete(rv, c->id);
        }
        break;
    }
    case REVIEW_SHOW_HIDDEN: {
        Row *row = review_cursor_row(rv, t);
        if (row && row->kind == ROW_EXPAND)
            review_expand(rv, row, 0);
        else if (row && row->kind == ROW_RESOLVED)
            review_resolved_show(rv, row);
        else
            app_set_status(app, "nothing is folded where the cursor is");
        break;
    }
    case REVIEW_TOGGLE_STEP: {
        i32 p = t ? multi_excerpt_at(rv->od->multi, sel_head(editor_primary(t->ed))) : -1;
        u32 step = p >= 0 && (usize)p < rv->parts.len ? rv->parts.items[p].step : UINT32_MAX;
        if (rv->mode != MODE_GUIDE || step >= rv->guide.step_count)
            app_set_status(app, "put the cursor in a step of the guide first");
        else
            review_toggle_step(rv, step);
        break;
    }
    case REVIEW_COMMENT_CANCEL:
        review_composer_close(rv);
        break;
    case REVIEW_NEXT_COMMENT: {
        if (!t || !rv->store.comments.len) {
            app_set_status(app, "no comments yet: the + beside a line, or %s",
                           app_binding_for(app, "review-comment")
                               ? app_binding_for(app, "review-comment")
                               : "review-comment");
            break;
        }
        u32 head = sel_head(editor_primary(t->ed));
        i32 best = -1, first = -1;
        for (usize i = 0; i < rv->rows.len; i++) {
            Row *row = &rv->rows.items[i];
            if (row->kind != ROW_THREAD && row->kind != ROW_RESOLVED) continue;
            if (row->index) continue;
            // The part of this row.
            for (usize p = 0; p < rv->parts.len; p++) {
                if (rv->parts.items[p].row != i) continue;
                u32 at = multi_excerpt(rv->od->multi, (u32)p).start;
                if (first < 0) first = (i32)at;
                if (at > head && best < 0) best = (i32)at;
                break;
            }
            if (best >= 0) break;
        }
        if (best < 0) best = first;
        if (best >= 0) {
            editor_set_cursor(t->ed, (u32)best);
            t->view.seen_revision = 0;
        } else {
            app_set_status(app, "the comments are on folded files: expand them to see");
        }
        break;
    }
    case REVIEW_EXPORT_COMMENTS: {
        ByteBuf out = {0};
        comments_text(rv, false, &out);
        Str text = {(const char *)out.items, out.len};
        clipboard_set(text);
        Document *doc = doc_new(1);
        buf_free(doc->buf);
        doc->buf = buf_new(1, text);
        OpenDoc *od = app_add_virtual(app, doc, "Review Comments.md");
        od->language_chosen = true;
        od->language = registry_for_path(app->languages, S("comments.md"));
        app_show_doc(app, od);
        app_set_status(app, "the comments, as a checklist, are in a tab and on the clipboard");
        array_free(&out);
        break;
    }
    case REVIEW_SEND_COMMENTS: {
        ByteBuf out = {0};
        comments_text(rv, true, &out);
        Str intro = S("Address these review comments. Each names its file and lines.\n\n");
        ByteBuf all = {0};
        array_append(&all, intro.ptr, intro.len);
        array_append(&all, out.items, out.len);
        agent_attach_text(app, S("review comments"), (Str){(const char *)all.items, all.len});
        array_free(&all);
        array_free(&out);
        break;
    }
    case REVIEW_GUIDE:
        review_set_section(rv, SEC_CHANGES);
        review_set_mode(rv, MODE_GUIDE);
        break;
    case REVIEW_SECTION:
        review_set_section(rv, (u8)b);
        break;
    case REVIEW_FILTER:
        review_set_section(rv, SEC_CHANGES);
        review_set_filter(rv, (u8)b);
        break;
    case REVIEW_TOGGLE_UNCHANGED:
        rv->full = !rv->full;
        rv->build_due = true;
        break;
    case REVIEW_TOGGLE_HUNK: {
        // The change the cursor is in, or the first one below a header it is on.
        Tab *tab = review_tab_of(app, rv);
        u32 offset = tab ? sel_head(editor_primary(tab->ed)) : 0;
        i32 part = tab ? multi_excerpt_at(rv->od->multi, offset) : -1;
        for (i32 p = part; p >= 0 && (usize)p < rv->parts.len; p--) {
            u32 ri = rv->parts.items[p].row;
            Row *row = ri < rv->rows.len ? &rv->rows.items[ri] : NULL;
            if (row && row->kind == ROW_FILE) break;
            if (!row || row->kind != ROW_HUNK || row->file >= rv->files.len) continue;
            RvFile *f = &rv->files.items[row->file];
            review_set_hunks_reviewed(rv, f, row->h0, row->h1,
                                      !review_hunks_reviewed(rv, f, row->h0, row->h1));
            break;
        }
        break;
    }
    case REVIEW_DIFF:
        review_set_mode(rv, MODE_DIFF);
        break;
    case REVIEW_REGENERATE_GUIDE:
        rv->guide_asked = true;
        review_guide_prepare(rv, true);
        rv->mode = MODE_GUIDE;
        rv->build_due = true;
        break;
    case REVIEW_NEXT_STEP:
    case REVIEW_PREVIOUS_STEP: {
        if (rv->mode != MODE_GUIDE || !rv->steps.len || !t) break;
        i32 p = multi_excerpt_at(rv->od->multi, sel_head(editor_primary(t->ed)));
        u32 here = p >= 0 && (usize)p < rv->parts.len ? rv->parts.items[p].step : 0;
        if (here == UINT32_MAX) here = 0;
        u32 to = what == REVIEW_NEXT_STEP ? MIN(here + 1, (u32)rv->steps.len - 1)
                                          : (here ? here - 1 : 0);
        u32 at = multi_excerpt(rv->od->multi, rv->steps.items[to].first_part).start;
        editor_set_cursor(t->ed, at);
        DisplayPoint dp = dmap_offset_to_point(editor_display(t->ed), at, BIAS_LEFT);
        t->view.target_y = eview_row_y(&t->view, dp.row);
        t->view.seen_revision = editor_revision(t->ed);
        break;
    }
    case REVIEW_LAYOUT_UNIFIED:
    case REVIEW_LAYOUT_SPLIT:
    case REVIEW_TOGGLE_LAYOUT:
        rv->split = what == REVIEW_TOGGLE_LAYOUT ? !rv->split : what == REVIEW_LAYOUT_SPLIT;
        if (rv->split && rv->mode != MODE_DIFF) review_set_mode(rv, MODE_DIFF);
        rv->build_due = true;
        if (rv->split && rv->view_area.w > 0 && rv->view_area.w < px(app, SPLIT_MIN_PT))
            app_set_status(app, "review: the tab is too narrow for two sides; widen it");
        break;
    case REVIEW_TOGGLE_FILES:
        rv->show_files = !rv->show_files;
        if (rv->mode != MODE_DIFF) review_set_mode(rv, MODE_DIFF);
        break;
    case REVIEW_FOCUS_FILES:
        if (rv->mode != MODE_DIFF) review_set_mode(rv, MODE_DIFF);
        rv->show_files = true;
        rv->focus = FOCUS_FILTER;
        app->win->focus = FOCUS_REVIEW;
        editor_select_all(rv->f_ed);
        break;
    case REVIEW_LIST_UP:
    case REVIEW_LIST_DOWN:
        if (rv->section != SEC_CHANGES) {
            u32 n = review_page_items(rv);
            if (what == REVIEW_LIST_UP && rv->page_sel > 0) rv->page_sel--;
            if (what == REVIEW_LIST_DOWN && rv->page_sel + 1 < n) rv->page_sel++;
            rv->page_reveal = true;
        } else if (rv->list.len) {
            i32 d = what == REVIEW_LIST_UP ? -1 : 1;
            i64 i = (i64)rv->list_sel + d;
            while (i >= 0 && i < (i64)rv->list.len && rv->list.items[i].file == UINT32_MAX) i += d;
            if (i >= 0 && i < (i64)rv->list.len) rv->list_sel = (u32)i;
        }
        break;
    case REVIEW_LIST_OPEN:
        if (rv->section == SEC_COMMITS) {
            review_commit_open(rv, rv->page_sel);
            break;
        }
        if (rv->section == SEC_DISCUSSION) {
            ReviewComment *c = review_page_thread(rv, rv->page_sel);
            if (c) review_thread_show(rv, c->id, false);
            break;
        }
        if (rv->focus == FOCUS_FILTER) {
            rv->focus = FOCUS_LIST;
            for (usize i = 0; i < rv->list.len; i++)
                if (rv->list.items[i].file != UINT32_MAX) {
                    rv->list_sel = (u32)i;
                    break;
                }
        }
        review_list_open(rv, rv->list_sel);
        app->win->focus = FOCUS_EDITOR; // the file opened takes the keys
        break;
    case REVIEW_LIST_LEAVE:
        if (rv->section != SEC_CHANGES) {
            review_set_section(rv, SEC_CHANGES);
        } else if (rv->focus == FOCUS_FILTER && buf_len(rv->f_buf)) {
            editor_select_all(rv->f_ed);
            editor_insert(rv->f_ed, S(""));
        } else {
            app->win->focus = FOCUS_EDITOR;
        }
        break;
    case REVIEW_OPEN_FILE:
        if (fi != UINT32_MAX) {
            RvFile *f = &rv->files.items[fi];
            u32 at = 0;
            OpenDoc *src = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
            ArenaMark scratch = scratch_begin(NULL);
            char *abs = str_cstr(scratch.arena,
                                 str_fmt(scratch.arena, "%s/%.*s", rv->top, STR_ARG(f->f.path)));
            Tab *opened = app_open_path(app, abs);
            scratch_end(scratch);
            if (opened && src == f->after && f->live) editor_set_cursor(opened->ed, at);
        }
        break;
    case REVIEW_COPY_PATH:
        if (fi != UINT32_MAX) {
            clipboard_set(rv->files.items[fi].f.path);
            app_set_status(app, "copied %.*s", STR_ARG(rv->files.items[fi].f.path));
        }
        break;
    case REVIEW_STAGE_FILE:
        if (fi != UINT32_MAX && !rv->sides.new_rev[0]) {
            ArenaMark scratch = scratch_begin(NULL);
            char *path = str_cstr(scratch.arena, rv->files.items[fi].f.path);
            OpenDoc *od = rv->files.items[fi].after;
            if (od && doc_is_dirty(od->doc) && od->path) app_save_now(app, od);
            git_run_change(app, (const char *[]){"add", "-A", "--", path, NULL}, "staged");
            scratch_end(scratch);
        }
        break;
    case REVIEW_REVERT_FILE: {
        if (fi == UINT32_MAX || rv->sides.new_rev[0]) break;
        RvFile *f = &rv->files.items[fi];
        if (f->f.status == 'A') {
            app_set_status(app, "%.*s is new: move it to the Trash from the file tree to drop it",
                           STR_ARG(f->f.path));
            break;
        }
        static const char *const choices[] = {"Cancel", "Put it back"};
        char title[400];
        snprintf(title, sizeof title,
                 "Put %.*s back as it is in %s? Its changes in the working tree are lost%s",
                 (int)MIN(f->f.path.len, 150), f->f.path.ptr, rv->sides.label,
                 rv->sides.old_index ? "." : "; committed versions stay in the history.");
        free(rv->revert_path);
        rv->revert_path = strndup(f->f.path.ptr, f->f.path.len);
        ASSERT(rv->revert_path);
        app_ask(app, title, choices, 2, revert_answer);
        break;
    }
    case REVIEW_FILE_HISTORY:
        if (fi != UINT32_MAX) git_show_history(app, rv->files.items[fi].f.path);
        break;
    case REVIEW_PREVIEW_FILE:
        if (fi != UINT32_MAX) {
            // The older side when the cursor is on a removed line.
            u32 at = 0;
            OpenDoc *src = t ? multi_source_at(app, t, sel_head(editor_primary(t->ed)), &at) : NULL;
            preview_file(rv, fi, src && src == rv->files.items[fi].before);
        }
        break;
    default:
        break;
    }
}

// --- for the agent (review_agent.c) ---------------------------------------------------------

void review_set_proposals(App *app, const char *spec, const ReviewProposal *list, u32 count) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv || strcmp(rv->spec, spec) != 0) return;
    // The same as shown: nothing to build again.
    bool same = rv->proposals.len == count;
    for (u32 i = 0; same && i < count; i++) {
        const RvProposal *o = &rv->proposals.items[i];
        same = o->number == list[i].number && o->left == list[i].left &&
               o->first + 1 == list[i].first && o->last + 1 == list[i].last &&
               o->rewritten == list[i].rewritten && str_eq(str_from_cstr(o->path), list[i].path) &&
               str_eq(str_from_cstr(o->text), list[i].text);
    }
    if (same) return;
    review_comments_sync(rv);
    review_proposals_free(rv);
    for (u32 i = 0; i < count; i++) {
        const ReviewProposal *p = &list[i];
        if (!p->first || p->first > p->last) continue;
        RvProposal made = {.number = p->number,
                           .path = strndup(p->path.ptr, p->path.len),
                           .text = strndup(p->text.ptr, p->text.len),
                           .left = p->left,
                           .rewritten = p->rewritten,
                           .first = p->first - 1,
                           .last = p->last - 1};
        ASSERT(made.path && made.text);
        array_push(&rv->proposals, made);
    }
    review_place_comments(rv);
    rv->build_due = true;
    app->dirty = true;
}

// Whether rows [first, last] of a side of a file are lines of its diff, as a hosting service
// counts them: a change and the three lines on either side of it.
static bool in_diff(const RvFile *f, bool left, u32 first, u32 last) {
    for (usize h = 0; h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        u32 start = left ? x->old_start : x->new_start, count = left ? x->old_count : x->new_count;
        u32 lo = start > 3 ? start - 3 : 0, hi = start + count + 3;
        if (first >= lo && last < hi) return true;
    }
    return false;
}

bool review_accept_proposal(App *app, const ReviewProposal *p, Arena *arena, Str *why) {
    Review *rv = review_rv_of(review_tab(app));
    if (!rv) {
        *why = S("the review is not open");
        return false;
    }
    u32 fi = review_file_index(rv, p->path);
    OpenDoc *od = fi == UINT32_MAX ? NULL
                  : p->left        ? rv->files.items[fi].before
                                   : rv->files.items[fi].after;
    if (!od) {
        *why = str_fmt(arena, "the review does not show %.*s%s", STR_ARG(p->path),
                       p->left ? " as it was" : "");
        return false;
    }
    if (!p->first || p->first > p->last || p->last > review_content_rows(od->doc->buf)) {
        *why = str_fmt(arena, "%.*s has no line %u", STR_ARG(p->path), p->last);
        return false;
    }
    char pull[32], checks[96];
    if (hosting_review_bar(app, rv->spec, pull, sizeof pull, checks, sizeof checks) &&
        !in_diff(&rv->files.items[fi], p->left, p->first - 1, p->last - 1)) {
        *why = str_fmt(arena, "lines %u-%u of %.*s are not in the diff of %s", p->first, p->last,
                       STR_ARG(p->path), pull);
        return false;
    }
    review_comments_sync(rv);
    ReviewComment *c =
        review_comment_add(rv, fi, od, p->first - 1, p->last - 1, p->text, (i64)time(NULL));
    // Shown as a comment from now on, not as a proposal.
    for (usize i = 0; i < rv->proposals.len; i++) {
        if (rv->proposals.items[i].number != p->number) continue;
        free(rv->proposals.items[i].path);
        free(rv->proposals.items[i].text);
        array_remove(&rv->proposals, i);
        break;
    }
    review_place_comments(rv);
    review_count_comments(rv);
    rv->build_due = true;
    app->dirty = true;
    return c != NULL;
}

// One file's changes as a unified diff, with three lines around each change.
static void file_diff(Review *rv, const RvFile *f, Arena *arena, ByteBuf *out) {
    ArenaMark scratch = scratch_begin(arena);
    Str old_text = f->old_text, new_text = review_after_text(f, scratch.arena);
    Str head = str_fmt(scratch.arena, "--- a/%.*s\n+++ b/%.*s\n",
                       STR_ARG(f->f.from.len ? f->f.from : f->f.path), STR_ARG(f->f.path));
    array_append(out, (const u8 *)head.ptr, head.len);
    if (f->binary || f->too_big) {
        Str note = f->binary ? S("(a binary file)\n") : S("(too big to show)\n");
        array_append(out, (const u8 *)note.ptr, note.len);
    }
    for (usize h = 0; h < f->hunks.len; h++) {
        const RvHunk *x = &f->hunks.items[h];
        u32 before = MIN(3, MIN(x->old_start, x->new_start)), after = 3;
        u32 o0 = x->old_start - before, n0 = x->new_start - before;
        Str at = str_fmt(scratch.arena, "@@ -%u,%u +%u,%u @@\n", o0 + 1, x->old_count + before,
                         n0 + 1, x->new_count + before);
        array_append(out, (const u8 *)at.ptr, at.len);
        Str parts[4] = {review_lines_of(new_text, n0, before),
                        review_lines_of(old_text, x->old_start, x->old_count),
                        review_lines_of(new_text, x->new_start, x->new_count),
                        review_lines_of(new_text, x->new_start + x->new_count, after)};
        const char marks[4] = {' ', '-', '+', ' '};
        for (int k = 0; k < 4; k++) {
            Str rest = parts[k];
            while (rest.len) {
                usize nl = str_find_char(rest, '\n');
                Str line = str_sub(rest, 0, nl == STR_NPOS ? rest.len : nl);
                rest = str_sub(rest, nl == STR_NPOS ? rest.len : nl + 1, rest.len);
                array_push(out, (u8)marks[k]);
                array_append(out, (const u8 *)line.ptr, line.len);
                array_push(out, '\n');
            }
        }
    }
    scratch_end(scratch);
}

Str review_agent_context(App *app, Arena *arena, usize budget, bool *cut) {
    Review *rv = review_rv_of(review_tab(app));
    *cut = false;
    if (!rv) return S("");
    Str newer, older, detail;
    review_side_names(rv, arena, &newer, &older, &detail);
    u32 added, removed;
    review_totals(rv, &added, &removed);
    ByteBuf out = {0};
    Str head =
        str_fmt(arena,
                "The review compares %.*s%s with %.*s%s%.*s (the base \"%s\"): %zu files, "
                "+%u -%u.\n\nFiles:\n",
                STR_ARG(newer), rv->sides.new_rev[0] ? "" : " (the working tree)", STR_ARG(older),
                detail.len ? " " : "", STR_ARG(detail), rv->spec, rv->files.len, added, removed);
    array_append(&out, (const u8 *)head.ptr, head.len);
    for (usize i = 0; i < rv->files.len; i++) {
        const RvFile *f = &rv->files.items[i];
        Str line = str_fmt(arena, "- %c %.*s +%u -%u\n", f->f.status, STR_ARG(f->f.path), f->added,
                           f->removed);
        array_append(&out, (const u8 *)line.ptr, line.len);
    }
    Str fence = S("\nThe diff:\n\n```diff\n");
    array_append(&out, (const u8 *)fence.ptr, fence.len);
    usize diff_start = out.len;
    for (usize i = 0; i < rv->files.len; i++) {
        usize before = out.len;
        file_diff(rv, &rv->files.items[i], arena, &out);
        if (out.len - diff_start > budget) {
            out.len = before;
            *cut = true;
            Str more = str_fmt(arena, "(%zu more files, left out: read them with your tools)\n",
                               rv->files.len - i);
            array_append(&out, (const u8 *)more.ptr, more.len);
            break;
        }
    }
    Str close = S("```\n");
    array_append(&out, (const u8 *)close.ptr, close.len);
    // What was written so far, so that the agent does not propose it again.
    review_comments_sync(rv);
    bool any = false;
    for (usize i = 0; i < rv->store.comments.len; i++) {
        const ReviewComment *c = &rv->store.comments.items[i];
        if (c->resolved) continue;
        if (!any) {
            Str t = S("\nComments already written on the review:\n");
            array_append(&out, (const u8 *)t.ptr, t.len);
            any = true;
        }
        Str line = str_fmt(arena, "- %.*s:%u%s, %.*s: %.*s\n", STR_ARG(c->path), c->last + 1,
                           c->old_side ? " (removed lines)" : "",
                           STR_ARG(c->author.len ? c->author : S("someone")), STR_ARG(c->text));
        array_append(&out, (const u8 *)line.ptr, line.len);
    }
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}

Str review_comment_draft(App *app, Arena *arena) {
    Review *rv = review_active_review(app);
    if (!rv || !rv->composing || rv->c_reply || !rv->c_buf) return S("");
    return str_trim(rope_to_str(buf_text(rv->c_buf), arena));
}

void review_comment_drop(App *app) {
    Review *rv = review_active_review(app);
    if (rv && rv->composing) review_composer_close(rv);
}

u32 review_proposal_here(App *app) {
    Tab *t = review_tab(app);
    Review *rv = review_rv_of(t);
    if (!rv || t != app_active_tab(app)) return 0;
    Row *row = review_cursor_row(rv, t);
    RvProposal *p = row && row->kind == ROW_THREAD ? review_proposal_of(rv, row->id) : NULL;
    return p ? p->number : 0;
}

bool review_selection(App *app, Arena *arena, Str *where, Str *lines) {
    Review *rv = review_active_review(app);
    Tab *t = rv ? review_tab_of(app, rv) : NULL;
    if (!t) return false;
    u32 file, first, last;
    OpenDoc *od;
    const char *why;
    // A comment being written on lines: those lines, whatever the cursor is on.
    bool composing = rv->composing && !rv->c_reply && rv->c_od && rv->c_file < rv->files.len;
    if (composing) {
        const Buffer *b = rv->c_od->doc->buf;
        const Rope *rope = buf_text(b);
        file = rv->c_file;
        od = rv->c_od;
        first = rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_start)).row;
        last = MAX(rope_offset_to_point(rope, buf_anchor_offset(b, rv->c_end)).row, first);
    }
    if (composing || review_selected_lines(rv, &file, &od, &first, &last, &why)) {
        RvFile *f = &rv->files.items[file];
        bool old = od == f->before;
        *where = first == last
                     ? str_fmt(arena, "%.*s:%u", STR_ARG(f->f.path), first + 1)
                     : str_fmt(arena, "%.*s:%u-%u", STR_ARG(f->f.path), first + 1, last + 1);
        if (old) *where = str_fmt(arena, "%.*s (removed lines, as they were)", STR_ARG(*where));
        // Each line with its number and whether the change added or removed it.
        ByteBuf out = {0};
        array_append(&out, (const u8 *)"```diff\n", 8);
        for (u32 r = first; r <= last; r++) {
            bool changed = false;
            for (usize h = 0; h < f->hunks.len && !changed; h++) {
                const RvHunk *x = &f->hunks.items[h];
                u32 start = old ? x->old_start : x->new_start,
                    count = old ? x->old_count : x->new_count;
                changed = r >= start && r < start + count;
            }
            Str text = review_line_text(od->doc->buf, r, arena);
            Str line = str_fmt(arena, "%c%.*s\n", changed ? (old ? '-' : '+') : ' ', STR_ARG(text));
            array_append(&out, (const u8 *)line.ptr, line.len);
        }
        array_append(&out, (const u8 *)"```\n", 4);
        *lines = str_dup(arena, (Str){(const char *)out.items, out.len});
        array_free(&out);
        return true;
    }
    // On a file's header, or a row of it that is not a line: the file's changes.
    Row *row = review_row_at(rv, sel_head(editor_primary(t->ed)), NULL);
    if (row && row->file < rv->files.len) {
        RvFile *f = &rv->files.items[row->file];
        ByteBuf out = {0};
        array_append(&out, (const u8 *)"```diff\n", 8);
        file_diff(rv, f, arena, &out);
        array_append(&out, (const u8 *)"```\n", 4);
        *where = str_fmt(arena, "%.*s (the whole file's changes)", STR_ARG(f->f.path));
        *lines = str_dup(arena, (Str){(const char *)out.items, out.len});
        array_free(&out);
        return true;
    }
    *where = S("the whole change");
    *lines = S("");
    return true;
}