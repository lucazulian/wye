// The merge editor: a file in conflict with its two sides beside it. The tab stays the file's
// own, with the conflict regions and their buttons (conflicts.c); this adds a read-only column
// at its left with our side (stage 2 of the index) and one at its right with theirs (stage 3),
// each marked where it differs from the common ancestor, and both scrolled to follow the file.
#include "app/app.h"

#include "platform/os.h"
#include "text/diff.h"
#include "text/merge3.h"
#include "workspace/conflict.h"
#include "workspace/git.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define MERGE_MIN_PT 720       // a narrower tab shows the file alone
#define MERGE_SYNC_BYTES MB(4) // a larger file is not compared again after every edit

enum { OURS, THEIRS };

struct MergeView {
    App *app;
    Arena *arena;
    Merge3 m; // of the three texts as the index has them
    OpenDoc *side_od[2];
    Editor *side_ed[2];
    EditorView side_view[2];
    RectF side_area[2], head_area, main_area;
    char label[2][80]; // what the file's markers call each side: "HEAD", "topic"
    bool shown;        // false while the tab is too narrow
    // Where each side's lines are in the file as it is now: the difference from the side to
    // the file, worked out again when the file is edited.
    DiffHunks map[2];
    usize map_edits;
    bool mapped;
};

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

// --- opening ------------------------------------------------------------------------------

typedef struct MergeJob {
    App *app;
    Arena *arena;
    char *dir, *path;
    Str rel;
    Str text[3];
    bool have[3];
} MergeJob;

static bool refuse_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "the sides are as git has them: edit the file in the middle");
    return false;
}

static void side_free(App *app, MergeView *mv) {
    for (int s = 0; s < 2; s++) {
        if (mv->side_ed[s]) editor_free(mv->side_ed[s]);
        free(mv->side_view[s].runs);
        free(mv->side_view[s].bands);
        if (mv->side_od[s] && --mv->side_od[s]->refs == 0 && !mv->side_od[s]->views)
            app_drop_doc(app, mv->side_od[s]);
        array_free(&mv->map[s]);
    }
}

void merge_tab_free(App *app, Tab *t) {
    MergeView *mv = t->merge;
    if (!mv) return;
    t->merge = NULL;
    side_free(app, mv);
    if (mv->arena) arena_free(mv->arena);
    free(mv);
}

static void label_of(const OpenDoc *od, Str text, bool theirs, char *out, usize cap) {
    snprintf(out, cap, "%s", theirs ? "theirs" : "ours");
    if (!od->conflicts.len) return;
    const ConflictRegion *r = &od->conflicts.items[0];
    ConflictSpan span = theirs ? r->theirs_label : r->ours_label;
    if (span.end > span.start && span.end <= text.len)
        snprintf(out, cap, "%.*s", (int)MIN(span.end - span.start, cap - 1), text.ptr + span.start);
}

static void merge_posted(void *arg) {
    MergeJob *j = arg;
    App *app = j->app;
    Tab *t = app_text_tab(app);
    if (app->git.closing || !t || t->merge || t->od->multi || !t->od->path ||
        strcmp(t->od->path, j->path) != 0) {
        // The tab went, or another file is in front: nothing to show the sides beside.
    } else if (!j->have[MERGE3_OURS] || !j->have[MERGE3_THEIRS]) {
        app_set_status(app, "this file has no two sides in the index: it is not in conflict, or "
                            "one side deleted it");
    } else {
        MergeView *mv = calloc(1, sizeof *mv);
        ASSERT(mv);
        mv->app = app;
        mv->arena = j->arena;
        j->arena = NULL;
        if (!merge3(j->text[MERGE3_BASE], j->text[MERGE3_OURS], j->text[MERGE3_THEIRS], mv->arena,
                    &mv->m)) {
            app_set_status(app, "the file is too large for the merge editor");
            arena_free(mv->arena);
            free(mv);
        } else {
            ArenaMark scratch = scratch_begin(NULL);
            Str now = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
            for (int s = 0; s < 2; s++) {
                label_of(t->od, now, s == THEIRS, mv->label[s], sizeof mv->label[s]);
                OpenDoc *od =
                    app_add_revision(app, j->text[s == OURS ? MERGE3_OURS : MERGE3_THEIRS],
                                     s == OURS ? "Ours" : "Theirs", t->od->path);
                od->refs++;
                buf_set_edit_filter(od->doc->buf, refuse_edit, app);
                mv->side_od[s] = od;
                mv->side_ed[s] = editor_new(od->doc->buf);
                editor_set_syntax(mv->side_ed[s], od->syntax);
                eview_init(&mv->side_view[s], mv->side_ed[s]);
                mv->side_view[s].od = od;
                mv->side_view[s].syntax = od->syntax;
            }
            scratch_end(scratch);
            t->merge = mv;
            app_set_status(app, "%u conflict%s between %s and %s", mv->m.conflict_count,
                           mv->m.conflict_count == 1 ? "" : "s", mv->label[OURS],
                           mv->label[THEIRS]);
        }
    }
    app->dirty = true;
    if (j->arena) arena_free(j->arena);
    free(j->path);
    free(j);
}

static void merge_work(void *arg) {
    MergeJob *j = arg;
    for (int stage = 1; stage <= 3; stage++) {
        const char *what =
            str_cstr(j->arena, str_fmt(j->arena, ":%d:%.*s", stage, STR_ARG(j->rel)));
        GitResult r = git_run(j->arena, j->dir, (const char *[]){"show", what, NULL});
        // Stage 1 is the common ancestor, 2 ours, 3 theirs: Merge3Side plus one.
        j->have[stage - 1] = r.code == 0;
        j->text[stage - 1] = r.code == 0 ? r.out : S("");
    }
    pool_post_main(j->app->pool, merge_posted, j);
}

static void merge_toggle(App *app) {
    Tab *t = app_text_tab(app);
    if (t && t->merge) {
        merge_tab_free(app, t);
        app->dirty = true;
        return;
    }
    Str top = str_from_cstr(app->git.top);
    Str path = str_from_cstr(t && t->od->path ? t->od->path : "");
    if (!app->git.repo || !t || t->od->multi || path.len <= top.len + 1 ||
        !str_starts_with(path, top) || path.ptr[top.len] != '/') {
        app_set_status(app, "the merge editor is for a file of the repository that is in conflict");
        return;
    }
    MergeJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->arena = arena_new(0);
    j->dir = str_cstr(j->arena, top);
    j->path = strdup(t->od->path);
    ASSERT(j->path);
    j->rel = str_dup(j->arena, str_sub(path, top.len + 1, path.len));
    pool_submit_named(app->pool, "Git", merge_work, j);
}

// --- where the sides are --------------------------------------------------------------------

// The line of a side that stands where a line of the file does: the same line where the two
// agree, the start of the side's lines where they differ.
static u32 side_line(const DiffHunks *map, u32 line) {
    i64 shift = 0; // side line minus file line, before the next difference
    for (usize i = 0; i < map->len; i++) {
        DiffHunk h = map->items[i];
        if (line < h.new_start) break;
        if (line < h.new_start + h.new_count)
            return h.old_start + MIN(line - h.new_start, h.old_count ? h.old_count - 1 : 0);
        shift += (i64)h.old_count - (i64)h.new_count;
    }
    return (u32)MAX((i64)line + shift, 0);
}

static void map_sides(MergeView *mv, Tab *t) {
    usize edits = buf_text_edit_count(t->od->doc->buf);
    if (mv->mapped && edits == mv->map_edits) return;
    mv->mapped = true;
    mv->map_edits = edits;
    ArenaMark scratch = scratch_begin(NULL);
    Str now = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
    for (int s = 0; s < 2; s++) {
        array_clear(&mv->map[s]);
        Str side = mv->m.text[s == OURS ? MERGE3_OURS : MERGE3_THEIRS];
        if (now.len <= MERGE_SYNC_BYTES && side.len <= MERGE_SYNC_BYTES)
            diff_lines(side, now, &mv->map[s]);
    }
    scratch_end(scratch);
}

// The first line of the file on screen.
static u32 top_line(Tab *t) {
    bool in_gap;
    DisplayMap *dm = editor_display(t->ed);
    u32 drow = MIN(eview_row_at(&t->view, t->view.scroll_y, &in_gap), dmap_row_count(dm) - 1);
    return rope_offset_to_point(buf_text(t->od->doc->buf),
                                dmap_point_to_offset(dm, (DisplayPoint){drow, 0}))
        .row;
}

RectF merge_layout(App *app, Tab *t, RectF content) {
    MergeView *mv = t->merge;
    if (!mv) return content;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    mv->shown = content.w >= px(app, MERGE_MIN_PT);
    if (!mv->shown) return content;
    f32 head = m.line_height + px(app, 8), line = MAX(1, px(app, 1));
    f32 w = floorf((content.w - 2 * line) / 3);
    mv->head_area = (RectF){content.x, content.y, content.w, head};
    f32 y = content.y + head, h = content.h - head;
    mv->side_area[OURS] = (RectF){content.x, y, w, h};
    mv->main_area = (RectF){content.x + w + line, y, content.w - 2 * (w + line), h};
    mv->side_area[THEIRS] = (RectF){content.x + content.w - w, y, w, h};
    return mv->main_area;
}

// The lines a side changed, tinted: its own changes, those both made alike, and the conflicts.
static void draw_marks(MergeView *mv, int s, Renderer *r) {
    EditorView *v = &mv->side_view[s];
    DisplayMap *dm = editor_display(mv->side_ed[s]);
    Merge3Side side = s == OURS ? MERGE3_OURS : MERGE3_THEIRS;
    Merge3Kind mine = s == OURS ? MERGE3_CHANGED_OURS : MERGE3_CHANGED_THEIRS;
    f32 top = v->area.y, bottom = v->area.y + v->area.h;
    for (u32 i = 0; i < mv->m.chunk_count; i++) {
        const Merge3Chunk *c = &mv->m.chunks[i];
        if (c->kind != mine && c->kind != MERGE3_CONFLICT && c->kind != MERGE3_CHANGED_SAME)
            continue;
        Merge3Range range = c->side[side];
        f32 y = v->area.y + (f32)(eview_row_y(v, dmap_buffer_row_to_display(dm, range.start)) -
                                  floor(v->scroll_y));
        // Lines the side removed leave no line to tint: a rule where they were.
        f32 h = range.count ? (f32)range.count * v->line_h : MAX(2, px(mv->app, 2));
        if (y + h < top || y > bottom) continue;
        Color color = c->kind == MERGE3_CONFLICT       ? g_theme.bad
                      : c->kind == MERGE3_CHANGED_SAME ? g_theme.git_modified
                                                       : g_theme.git_added;
        gfx_rect(r, (RectF){v->area.x, y, v->area.w, h},
                 color_alpha(color, range.count ? 0.14f : 0.8f));
        gfx_rect(r, (RectF){v->area.x, y, MAX(2, px(mv->app, 3)), h}, color_alpha(color, 0.9f));
    }
}

void merge_draw(App *app, Tab *t) {
    MergeView *mv = t->merge;
    if (!mv || !mv->shown) return;
    Renderer *r = app->renderer;
    FontMetrics um = fontset_metrics(app->ui_fonts);
    map_sides(mv, t);
    u32 top = top_line(t);
    // How far into its first row the file is scrolled: the sides are as far into theirs.
    bool in_gap;
    u32 top_row = eview_row_at(&t->view, t->view.scroll_y, &in_gap);
    f64 into = t->view.scroll_y - eview_row_y(&t->view, top_row);
    for (int s = 0; s < 2; s++) {
        EditorView *v = &mv->side_view[s];
        v->wrap = false;
        v->focused = false;
        v->scrollbar_alpha = 0;
        v->tab_width = t->view.tab_width;
        eview_update(v, 0, fontset_metrics(app->fonts), mv->side_area[s], app->scale, app->now_ns);
        DisplayMap *dm = editor_display(mv->side_ed[s]);
        u32 line =
            MIN(side_line(&mv->map[s], top), rope_line_count(buf_text(mv->side_od[s]->doc->buf)));
        v->scroll_y = v->target_y = eview_row_y(v, dmap_buffer_row_to_display(dm, line)) + into;
        gfx_clip(r, &mv->side_area[s]);
        eview_draw(v, r, app->fonts, app->scale, app->now_ns);
        draw_marks(mv, s, r);
    }
    gfx_clip(r, NULL);
    f32 line = MAX(1, px(app, 1));
    gfx_rect(r, (RectF){mv->main_area.x - line, mv->main_area.y, line, mv->main_area.h},
             g_theme.gutter_line);
    gfx_rect(r, (RectF){mv->main_area.x + mv->main_area.w, mv->main_area.y, line, mv->main_area.h},
             g_theme.gutter_line);
    // The names of the three columns.
    gfx_rect(r, mv->head_area, g_theme.gutter_background);
    gfx_rect(
        r,
        (RectF){mv->head_area.x, mv->head_area.y + mv->head_area.h - line, mv->head_area.w, line},
        g_theme.gutter_line);
    char text[3][160];
    u32 left = (u32)t->od->conflicts.len;
    snprintf(text[0], sizeof text[0], "Ours \xc2\xb7 %s", mv->label[OURS]);
    if (left)
        snprintf(text[1], sizeof text[1], "Result \xc2\xb7 %u conflict%s left", left,
                 left == 1 ? "" : "s");
    else
        snprintf(text[1], sizeof text[1], "Result \xc2\xb7 no conflict left: Mark Resolved");
    snprintf(text[2], sizeof text[2], "Theirs \xc2\xb7 %s", mv->label[THEIRS]);
    RectF areas[3] = {mv->side_area[OURS], mv->main_area, mv->side_area[THEIRS]};
    for (int i = 0; i < 3; i++)
        draw_text(r, app->ui_fonts, str_from_cstr(text[i]), areas[i].x + px(app, 10),
                  mv->head_area.y + px(app, 4) + um.baseline,
                  i == 1 ? (left ? g_theme.bad : g_theme.good) : g_theme.dim, areas[i].x,
                  areas[i].x + areas[i].w - px(app, 6));
}

// The wheel over a side scrolls the file, which the sides follow.
bool merge_scroll(App *app, Tab *t, const Event *ev) {
    MergeView *mv = t->merge;
    if (!mv || !mv->shown) return false;
    for (int s = 0; s < 2; s++) {
        if (!rect_contains(mv->side_area[s], ev->x, ev->y)) continue;
        eview_scroll_by(&t->view, 0, ev->scroll_y, false);
        eview_scroll_by(&mv->side_view[s], ev->scroll_x, 0, false);
        app_scrollbar_touch(app, t);
        app->dirty = true;
        return true;
    }
    return false;
}

// A click on a line of a side goes to where that line is in the file.
bool merge_mouse_down(App *app, Tab *t, const Event *ev) {
    MergeView *mv = t->merge;
    if (!mv || !mv->shown) return false;
    if (rect_contains(mv->head_area, ev->x, ev->y)) return true;
    for (int s = 0; s < 2; s++) {
        if (!rect_contains(mv->side_area[s], ev->x, ev->y)) continue;
        u32 offset = eview_hit(&mv->side_view[s], ev->x, ev->y);
        u32 line = rope_offset_to_point(buf_text(mv->side_od[s]->doc->buf), offset).row;
        // The file's line whose side line is this one: the first that maps at or past it.
        const Rope *rope = buf_text(t->od->doc->buf);
        u32 lines = rope_line_count(rope), lo = 0, hi = lines;
        while (lo < hi) {
            u32 mid = lo + (hi - lo) / 2;
            if (side_line(&mv->map[s], mid) < line)
                lo = mid + 1;
            else
                hi = mid;
        }
        editor_set_cursor(t->ed, rope_line_start(rope, MIN(lo, lines ? lines - 1 : 0)));
        app->focus = FOCUS_EDITOR;
        app->dirty = true;
        return true;
    }
    return false;
}

// --- actions and queries --------------------------------------------------------------------

// The file again as the merge left it, every conflict open, with the common ancestor's lines
// between the two sides, whatever the repository's conflict style is.
static void merge_reset(App *app) {
    Tab *t = app_text_tab(app);
    MergeView *mv = t ? t->merge : NULL;
    if (!mv) {
        app_set_status(app, "open the merge editor first (Git > Merge Editor)");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Merge3Labels labels = {.ours = str_from_cstr(mv->label[OURS]),
                           .base = S("base"),
                           .theirs = str_from_cstr(mv->label[THEIRS])};
    Str text = merge3_result(&mv->m, NULL, 0, &labels, scratch.arena);
    Replacement rep = {0, buf_len(t->od->doc->buf), text};
    app_edit_doc(app, t->od, &rep, 1);
    editor_set_cursor(t->ed, 0);
    app_set_status(app, "the file is as the merge left it: %u conflict%s; undo brings back yours",
                   mv->m.conflict_count, mv->m.conflict_count == 1 ? "" : "s");
    scratch_end(scratch);
}

void act_merge(App *app, int what, int b) {
    UNUSED(b);
    if (what == MERGE_TOGGLE)
        merge_toggle(app);
    else
        merge_reset(app);
}

bool merge_enabled(App *app, const char *action) {
    Tab *t = app_text_tab(app);
    if (!strcmp(action, "merge-reset-result")) return t && t->merge;
    return app->git.repo && t && !t->od->multi && t->od->path;
}

bool merge_query(App *app, Str name, Arena *arena, Str *out) {
    Tab *t = app_text_tab(app);
    MergeView *mv = t ? t->merge : NULL;
    if (str_eq(name, S("merge"))) {
        // "closed", "narrow" (open, the tab too narrow for the sides) or the two sides' names.
        *out = !mv          ? S("closed")
               : !mv->shown ? S("narrow")
                            : str_fmt(arena, "%s | %s", mv->label[OURS], mv->label[THEIRS]);
    } else if (str_eq(name, S("merge.chunks"))) {
        // What the merge found: "1 ours, 2 theirs, 0 same, 1 conflict".
        u32 n[5] = {0};
        for (u32 i = 0; mv && i < mv->m.chunk_count; i++) n[mv->m.chunks[i].kind]++;
        *out =
            mv ? str_fmt(arena, "%u ours, %u theirs, %u same, %u conflict%s",
                         n[MERGE3_CHANGED_OURS], n[MERGE3_CHANGED_THEIRS], n[MERGE3_CHANGED_SAME],
                         n[MERGE3_CONFLICT], n[MERGE3_CONFLICT] == 1 ? "" : "s")
               : S("");
    } else if (str_eq(name, S("merge.top"))) {
        // The first line on screen of each column, from 1: "ours 3 | result 5 | theirs 4".
        if (!mv || !mv->shown) {
            *out = S("");
        } else {
            map_sides(mv, t);
            u32 top = top_line(t);
            *out = str_fmt(arena, "ours %u | result %u | theirs %u",
                           side_line(&mv->map[OURS], top) + 1, top + 1,
                           side_line(&mv->map[THEIRS], top) + 1);
        }
    } else if (str_eq(name, S("merge.ours")) || str_eq(name, S("merge.theirs"))) {
        int s = str_eq(name, S("merge.theirs")) ? THEIRS : OURS;
        *out = mv ? rope_to_str(buf_text(mv->side_od[s]->doc->buf), arena) : S("");
    } else {
        return false;
    }
    return true;
}
