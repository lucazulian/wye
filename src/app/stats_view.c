// The Statistics tab: what the files of the project, or of one of its folders, are made of
// (workspace/code_stats). One per window. The counting runs on the thread pool from a scan of
// its own, so the file tree's snapshot is never shared with it; this file only draws finished
// results and turns clicks into actions: a folder is entered, a file opened, the path at the top
// goes back up.
#include "app/app.h"

#include "workspace/code_stats.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The languages shown with a color of their own; the others share one.
#define STATS_COLORS 7
// Rows of languages shown before "N more".
#define STATS_LANGUAGES 8

typedef enum StatsHit {
    HIT_CRUMB,   // index: how many folders deep, 0 for the project
    HIT_FOLDER,  // index into CodeStats.folders
    HIT_FILE,    // index into CodeStats.largest
    HIT_REFRESH, // the buttons
    HIT_IGNORED,
    HIT_MORE, // the languages: all of them, or the first again
} StatsHit;

typedef struct StatsTarget {
    RectF rect;
    StatsHit kind;
    u32 index;
} StatsTarget;

typedef struct Stats {
    Tab *tab;
    CodeStats *result;
    char *scope;       // the folder wanted, as a project path; "" for the whole project
    bool show_ignored; // what .gitignore hides is counted too
    bool all_languages;
    bool scanning, wanted; // a count runs; another is wanted once it ends
    atomic_bool cancel;
    atomic_uint done, total;
    u64 started_ns;
    f64 seconds; // the last count took
    f32 scroll, content_h;
    RectF area;
    Array(StatsTarget) targets;
    i32 hover, pressed; // into targets; -1 for none
} Stats;

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static char *own(Str s);
static char *own_c(const char *s) {
    return own(str_from_cstr(s));
}

static char *own(Str s) {
    char *c = malloc(s.len + 1);
    ASSERT(c);
    memcpy(c, s.ptr, s.len);
    c[s.len] = 0;
    return c;
}

static Stats *stats_of(App *app) {
    if (!app->stats) {
        app->stats = calloc(1, sizeof *app->stats);
        ASSERT(app->stats);
        app->stats->scope = own(S(""));
        app->stats->hover = app->stats->pressed = -1;
    }
    return app->stats;
}

bool stats_is(const Tab *t) {
    return t && t->kind == TAB_STATS;
}

// --- fonts ---------------------------------------------------------------------------------------

// The big numbers and the title, sharing the atlas of the text's set.
enum { FONT_NUMBER, FONT_TITLE, STATS_FONTS };
static FontSet *g_fonts[STATS_FONTS];
static f32 g_font_px[STATS_FONTS];
static FontSet *g_fonts_parent;
static const f32 k_font_pt[STATS_FONTS] = {24, 18};

void stats_fonts_shutdown(void) {
    for (u32 i = 0; i < STATS_FONTS; i++) {
        fontset_free(g_fonts[i]);
        g_fonts[i] = NULL;
        g_font_px[i] = 0;
    }
    g_fonts_parent = NULL;
}

static FontSet *big_font(App *app, u32 which) {
    if (g_fonts_parent != app->fonts) stats_fonts_shutdown();
    f32 size = px(app, k_font_pt[which]);
    if (!g_fonts[which]) {
        char own[1024];
        const char *paths[40];
        u32 n = 0;
        if (app_ui_font_path(app, own, sizeof own)) paths[n++] = own;
        n += app_font_paths(app, paths + n, (u32)(ARRAY_LEN(paths) - n));
        g_fonts[which] = fontset_new_shared(app->fonts, paths, n, size);
        g_font_px[which] = size;
        g_fonts_parent = app->fonts;
        if (!g_fonts[which]) return app->ui_fonts;
    } else if (g_font_px[which] != size) {
        fontset_set_size(g_fonts[which], size);
        g_font_px[which] = size;
    }
    return g_fonts[which];
}

// --- counting ------------------------------------------------------------------------------------

typedef struct StatsJob {
    App *app;
    Stats *st; // outlives the job: freed only once the pool is idle
    char *root;
    char **folders;
    u32 folder_count;
    char *exclusions, *inclusions, *scope;
    CodeStats *result;
} StatsJob;

static void start_count(App *app);

static void count_done(void *arg) {
    StatsJob *job = arg;
    App *app = job->app;
    Stats *st = stats_of(app);
    st->scanning = false;
    bool cancelled = atomic_load(&st->cancel);
    atomic_store(&st->cancel, false);
    // A count of another project, or of a folder no longer wanted, says nothing here.
    bool same = !strcmp(job->root, app->root) && !strcmp(job->scope, st->scope);
    if (job->result && st->tab && same && !cancelled) {
        code_stats_free(st->result);
        st->result = job->result;
        job->result = NULL;
        st->seconds = (f64)(os_now_ns() - st->started_ns) / 1e9;
        app->dirty = true;
    }
    code_stats_free(job->result);
    free(job->root);
    for (u32 i = 0; i < job->folder_count; i++) free(job->folders[i]);
    free(job->folders);
    free(job->exclusions);
    free(job->inclusions);
    free(job->scope);
    free(job);
    if (st->wanted && st->tab) start_count(app);
}

static void count_work(void *arg) {
    StatsJob *job = arg;
    Stats *st = job->st;
    ProjectSnapshot *snap =
        project_scan_folders(job->root, job->folders, job->folder_count,
                             str_from_cstr(job->exclusions), str_from_cstr(job->inclusions));
    if (snap) {
        Str scope = str_from_cstr(job->scope);
        atomic_store(&st->total, code_stats_file_count(snap, scope));
        job->result = code_stats_scan(snap, scope, &st->cancel, &st->done);
        project_snapshot_free(snap);
    }
    pool_post_main(job->app->pool, count_done, job);
}

static void start_count(App *app) {
    Stats *st = stats_of(app);
    st->wanted = false;
    if (st->scanning) {
        // The one running is for what was wanted before.
        atomic_store(&st->cancel, true);
        st->wanted = true;
        return;
    }
    StatsJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->st = st;
    job->root = own_c(app->root);
    job->folder_count = app->folder_count;
    job->folders = calloc(MAX(app->folder_count, 1), sizeof *job->folders);
    ASSERT(job->folders);
    for (u32 i = 0; i < app->folder_count; i++) job->folders[i] = own_c(app->folders[i]);
    job->exclusions = own_c(app->settings.file_scan_exclusions);
    // A pattern that matches every name brings back everything .gitignore hides; the
    // exclusions still leave out .git and the like.
    job->inclusions = st->show_ignored ? own_c("*") : own_c(app->settings.file_scan_inclusions);
    job->scope = own_c(st->scope);
    atomic_store(&st->done, 0);
    atomic_store(&st->total, 0);
    st->started_ns = os_now_ns(); // the real clock: a test's stands still
    st->scanning = true;
    app->dirty = true;
    pool_submit_named(app->pool, "Statistics", count_work, job);
}

static void set_scope(App *app, Str scope) {
    Stats *st = stats_of(app);
    if (str_eq(str_from_cstr(st->scope), scope) && (st->result || st->scanning)) return;
    free(st->scope);
    st->scope = own(scope);
    code_stats_free(st->result);
    st->result = NULL;
    st->scroll = 0;
    st->all_languages = false;
    start_count(app);
}

// --- the tab -------------------------------------------------------------------------------------

static void show_tab(App *app, Str scope) {
    Stats *st = stats_of(app);
    if (st->tab) {
        Pane *found = NULL;
        u32 index = 0;
        Pane *stack[64];
        u32 top = 0;
        stack[top++] = app->root_pane;
        while (top && !found) {
            Pane *p = stack[--top];
            if (p->split) {
                if (top + 2 <= ARRAY_LEN(stack)) {
                    stack[top++] = p->a;
                    stack[top++] = p->b;
                }
                continue;
            }
            for (usize i = 0; i < p->tabs.len; i++)
                if (p->tabs.items[i] == st->tab) found = p, index = (u32)i;
        }
        if (found) app_activate(app, found, index);
    }
    if (!st->tab) {
        OpenDoc *od = app_add_virtual(app, doc_new(1), "Statistics");
        Tab *t = app_show_doc(app, od);
        t->kind = TAB_STATS;
        st->tab = t;
        code_stats_free(st->result);
        st->result = NULL;
        free(st->scope);
        st->scope = own(S(""));
    }
    app->focus = FOCUS_EDITOR;
    set_scope(app, scope);
}

void stats_tab_free(App *app, Tab *t) {
    Stats *st = app->stats;
    if (!st || st->tab != t) return;
    st->tab = NULL;
    if (st->scanning) atomic_store(&st->cancel, true);
    st->wanted = false;
    code_stats_free(st->result);
    st->result = NULL;
    st->hover = st->pressed = -1;
    st->targets.len = 0;
}

void stats_shutdown(App *app) {
    Stats *st = app->stats;
    if (!st) return;
    if (st->scanning) {
        atomic_store(&st->cancel, true);
        st->wanted = false;
        pool_wait_idle(app->pool);
        pool_run_main(app->pool);
    }
    code_stats_free(st->result);
    array_free(&st->targets);
    free(st->scope);
    free(st);
    app->stats = NULL;
}

// The parent of a project path: "" for a top-level one.
static Str parent_of(Str path) {
    usize i = path.len;
    while (i > 0 && path.ptr[i - 1] != '/') i--;
    return (Str){path.ptr, i ? i - 1 : 0};
}

void act_stats(App *app, int what, int b) {
    if (app->no_project || collab_is_guest(app)) return;
    Stats *st = stats_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    switch (what) {
    case STATS_SHOW_PROJECT:
        show_tab(app, S(""));
        break;
    case STATS_SHOW_FOLDER: {
        Str abs;
        bool is_dir, is_root;
        if (!files_target(app, scratch.arena, &abs, &is_dir, &is_root)) {
            show_tab(app, S(""));
            break;
        }
        Str rel = is_root ? S("") : project_rel_path(app->project, app->root, scratch.arena, abs);
        // A file stands for its folder; a path outside the project for the whole of it.
        if (!is_dir && !is_root) rel = parent_of(rel);
        if (rel.len && rel.ptr[0] == '/') rel = S("");
        show_tab(app, rel);
        break;
    }
    case STATS_REFRESH:
        if (st->tab) start_count(app);
        break;
    case STATS_IGNORED:
        if (!st->tab) break;
        st->show_ignored = !st->show_ignored;
        start_count(app);
        break;
    case STATS_UP:
        if (st->tab && st->scope[0])
            set_scope(app, str_dup(scratch.arena, parent_of(str_from_cstr(st->scope))));
        break;
    case STATS_SCROLL: {
        // b: ±1 a line of 40 points, ±2 a page, ±3 to an end; the drawing clamps it.
        if (!st->tab) break;
        f32 sign = b < 0 ? -1.0f : 1.0f;
        u32 step = (u32)abs(b);
        if (step == 1) st->scroll += sign * px(app, 40);
        if (step == 2) st->scroll += sign * MAX(st->area.h - px(app, 60), px(app, 40));
        if (step == 3) st->scroll = b > 0 ? st->content_h : 0;
        app->dirty = true;
        break;
    }
    default:
        break;
    }
    scratch_end(scratch);
}

bool stats_enabled(App *app, const char *action) {
    if (!strcmp(action, "project-statistics") || !strcmp(action, "folder-statistics"))
        return !app->no_project && !collab_is_guest(app);
    Tab *t = app_active_tab(app);
    if (!stats_is(t)) return false;
    if (!strcmp(action, "statistics-up")) return app->stats && app->stats->scope[0];
    return true;
}

// --- drawing -------------------------------------------------------------------------------------

// "12,345".
static Str count_text(Arena *arena, u64 n) {
    char digits[32], out[48];
    int len = snprintf(digits, sizeof digits, "%llu", (unsigned long long)n);
    int o = 0;
    for (int i = 0; i < len; i++) {
        if (i && (len - i) % 3 == 0) out[o++] = ',';
        out[o++] = digits[i];
    }
    return str_dup(arena, (Str){out, (usize)o});
}

// "62%", "<1%" for a share that is not nothing but rounds to it.
static Str share_text(Arena *arena, u64 part, u64 whole) {
    if (!whole || !part) return S("0%");
    f64 share = (f64)part * 100.0 / (f64)whole;
    if (share < 0.5) return S("<1%");
    return str_fmt(arena, "%.0f%%", share);
}

static Str size_text(Arena *arena, u64 bytes) {
    char text[32];
    usize n = disk_size_text(bytes, text, sizeof text);
    return str_dup(arena, (Str){text, n});
}

static Color language_color(u32 rank) {
    // Seven hues the built-in themes keep apart; a theme's own may repeat some.
    const Color *palette[STATS_COLORS] = {
        &g_theme.syn_keyword, &g_theme.syn_function, &g_theme.syn_string, &g_theme.syn_type,
        &g_theme.syn_number,  &g_theme.syn_constant, &g_theme.bad,
    };
    return rank < STATS_COLORS ? *palette[rank] : color_alpha(g_theme.dim, 0.6f);
}

typedef struct Draw {
    App *app;
    Stats *st;
    Renderer *r;
    FontSet *ui;
    FontMetrics m; // of ui
    Arena *arena;
    f32 x, w; // the column
    f32 y;    // the top of what comes next
} Draw;

static i32 add_target(Draw *d, RectF rect, StatsHit kind, u32 index) {
    StatsTarget t = {rect, kind, index};
    array_push(&d->st->targets, t);
    return (i32)d->st->targets.len - 1;
}

static bool hovered(Draw *d, i32 target) {
    return target >= 0 && d->st->hover == target;
}

static f32 text_at(Draw *d, Str text, f32 x, f32 top, Color color) {
    return draw_text(d->r, d->ui, text, x, top + d->m.baseline, color, d->st->area.x,
                     d->st->area.x + d->st->area.w);
}

static f32 bold_at(Draw *d, Str text, f32 x, f32 top, Color color) {
    return draw_text_styled(d->r, d->ui, text, x, top + d->m.baseline, color, d->st->area.x,
                            d->st->area.x + d->st->area.w, FONT_BOLD);
}

// Right-aligned at `right`; returns where it starts.
static f32 text_right(Draw *d, Str text, f32 right, f32 top, Color color) {
    f32 x = right - text_width(d->ui, text);
    text_at(d, text, x, top, color);
    return x;
}

static void heading(Draw *d, const char *title, Str note) {
    App *app = d->app;
    d->y += px(app, 28);
    bold_at(d, str_from_cstr(title), d->x, d->y, g_theme.text);
    if (note.len) text_right(d, note, d->x + d->w, d->y, g_theme.dim);
    d->y += d->m.line_height + px(app, 10);
}

// A pill-shaped button at the right of the title row; returns its left edge.
static f32 button(Draw *d, Str label, bool on, f32 right, f32 top, StatsHit kind) {
    App *app = d->app;
    f32 pad = px(app, 10), h = d->m.line_height + px(app, 8);
    f32 w = text_width(d->ui, label) + 2 * pad;
    RectF r = {right - w, top, w, h};
    i32 t = add_target(d, r, kind, 0);
    Color fill = on              ? color_alpha(g_theme.accent, 0.18f)
                 : hovered(d, t) ? color_alpha(g_theme.text, 0.08f)
                                 : (Color){0};
    gfx_rect_styled(d->r, r, fill, h * 0.5f, px(app, 1),
                    on ? color_alpha(g_theme.accent, 0.7f) : g_theme.panel_border);
    text_at(d, label, r.x + pad, top + px(app, 4), on ? g_theme.text : g_theme.dim);
    return r.x;
}

// The folder path as a title, each part a way back up to it.
static void draw_title(Draw *d) {
    App *app = d->app;
    Stats *st = d->st;
    FontSet *title = big_font(app, FONT_TITLE);
    FontMetrics tm = fontset_metrics(title);
    f32 right = d->x + d->w;
    f32 bh = d->m.line_height + px(app, 8);
    f32 by = d->y + (tm.line_height - bh) * 0.5f;
    right = button(d, S("Refresh"), false, right, by, HIT_REFRESH) - px(app, 8);
    right = button(d, S("Include ignored files"), st->show_ignored, right, by, HIT_IGNORED) -
            px(app, 16);
    Str scope = str_from_cstr(st->scope);
    const char *root = app->root;
    const char *slash = strrchr(root, '/');
    Str parts[64];
    u32 n = 0;
    parts[n++] = str_from_cstr(slash && slash[1] ? slash + 1 : root);
    for (usize i = 0, from = 0; i <= scope.len && scope.len && n < ARRAY_LEN(parts); i++) {
        if (i < scope.len && scope.ptr[i] != '/') continue;
        parts[n++] = (Str){scope.ptr + from, i - from};
        from = i + 1;
    }
    f32 x = d->x;
    Str sep = S("  /  ");
    for (u32 i = 0; i < n && x < right; i++) {
        bool last = i + 1 == n;
        Str part = text_fit(d->arena, title, parts[i], right - x);
        f32 w = text_width(title, part);
        i32 t = -1;
        if (!last) t = add_target(d, (RectF){x, d->y, w, tm.line_height}, HIT_CRUMB, i);
        Color color = last ? g_theme.text : hovered(d, t) ? g_theme.accent : g_theme.dim;
        x = draw_text_styled(d->r, title, part, x, d->y + tm.baseline, color, d->st->area.x, right,
                             last ? FONT_BOLD : FONT_REGULAR);
        if (!last)
            x = draw_text(d->r, title, sep, x, d->y + tm.baseline, color_alpha(g_theme.dim, 0.6f),
                          d->st->area.x, right);
    }
    d->y += tm.line_height + px(app, 4);
}

static void draw_subtitle(Draw *d) {
    App *app = d->app;
    Stats *st = d->st;
    const CodeStats *s = st->result;
    Str line;
    if (st->scanning) {
        u32 done = atomic_load(&st->done), total = atomic_load(&st->total);
        line = total ? str_fmt(d->arena, "Counting… %.*s of %.*s files",
                               STR_ARG(count_text(d->arena, done)),
                               STR_ARG(count_text(d->arena, total)))
                     : S("Listing the files…");
        f32 top = d->y + d->m.line_height + px(app, 6);
        RectF track = {d->x, top, d->w, px(app, 3)};
        gfx_rect_styled(d->r, track, color_alpha(g_theme.text, 0.08f), track.h * 0.5f, 0,
                        (Color){0});
        if (total) {
            RectF fill = track;
            fill.w = track.w * (f32)MIN(done, total) / (f32)total;
            gfx_rect_styled(d->r, fill, g_theme.accent, track.h * 0.5f, 0, (Color){0});
        }
        app->dirty = true; // the progress moves
    } else if (s) {
        Str took = st->seconds < 0.1 ? S("under 0.1 s") : str_fmt(d->arena, "%.1f s", st->seconds);
        line = str_fmt(d->arena, "%s in %.*s · %s",
                       s->scope.len ? "This folder, counted" : "The whole project, counted",
                       STR_ARG(took),
                       st->show_ignored ? "ignored files included" : "ignored files left out");
    } else {
        line = S("");
    }
    text_at(d, line, d->x, d->y, g_theme.dim);
    d->y += d->m.line_height + px(app, 12);
}

typedef struct Tile {
    const char *caption;
    Str number, note;
} Tile;

static void draw_tiles(Draw *d, const Tile *tiles, u32 count) {
    App *app = d->app;
    FontSet *big = big_font(app, FONT_NUMBER);
    FontMetrics bm = fontset_metrics(big);
    f32 gap = px(app, 12), pad = px(app, 14);
    u32 across = d->w >= px(app, 560) ? count : 2;
    f32 w = (d->w - gap * (f32)(across - 1)) / (f32)across;
    f32 h = pad * 2 + d->m.line_height * 2 + bm.line_height + px(app, 2);
    for (u32 i = 0; i < count; i++) {
        f32 x = d->x + (f32)(i % across) * (w + gap);
        f32 y = d->y + (f32)(i / across) * (h + gap);
        RectF r = {x, y, w, h};
        gfx_rect_styled(d->r, r, g_theme.panel, px(app, 8), px(app, 1), g_theme.panel_border);
        f32 room = w - 2 * pad;
        text_at(d, text_fit(d->arena, d->ui, str_from_cstr(tiles[i].caption), room), x + pad,
                y + pad, g_theme.dim);
        draw_text_styled(d->r, big, text_fit(d->arena, big, tiles[i].number, room), x + pad,
                         y + pad + d->m.line_height + bm.baseline, g_theme.text, x, x + w - pad,
                         FONT_BOLD);
        text_at(d, text_fit(d->arena, d->ui, tiles[i].note, room), x + pad,
                y + pad + d->m.line_height + bm.line_height + px(app, 2), g_theme.dim);
    }
    u32 rows = (count + across - 1) / across;
    d->y += (f32)rows * h + (f32)(rows - 1) * gap;
}

// A bar of parts side by side, each in its color, with a thin gap between them.
static void stacked_bar(Draw *d, f32 y, f32 h, const u64 *parts, const Color *colors, u32 n) {
    u64 whole = 0;
    for (u32 i = 0; i < n; i++) whole += parts[i];
    RectF track = {d->x, y, d->w, h};
    gfx_rect_styled(d->r, track, color_alpha(g_theme.text, 0.06f), h * 0.5f, 0, (Color){0});
    if (!whole) return;
    f32 x = d->x, gap = MAX(1, px(d->app, 2));
    for (u32 i = 0; i < n; i++) {
        if (!parts[i]) continue;
        f32 w = d->w * (f32)((f64)parts[i] / (f64)whole);
        f32 end = MIN(x + w, d->x + d->w);
        // Rounded at the two ends of the bar alone.
        RectF seg = {x, y, MAX(end - x - (end < d->x + d->w - 0.5f ? gap : 0), 1), h};
        gfx_rect_styled(d->r, seg, colors[i], MIN(h * 0.5f, seg.w * 0.5f), 0, (Color){0});
        x = end;
    }
}

static void draw_languages(Draw *d) {
    App *app = d->app;
    Stats *st = d->st;
    const CodeStats *s = st->result;
    heading(d, "Languages", S("by lines of code"));
    u64 parts[STATS_COLORS + 1] = {0};
    Color colors[STATS_COLORS + 1];
    u32 n = 0;
    for (u32 i = 0; i < s->language_count; i++) {
        u32 at = MIN(i, (u32)STATS_COLORS);
        parts[at] += s->languages[i].lines.code;
        n = MAX(n, at + 1);
    }
    for (u32 i = 0; i < n; i++) colors[i] = language_color(i);
    stacked_bar(d, d->y, px(app, 12), parts, colors, n);
    d->y += px(app, 12) + px(app, 14);

    u64 top = s->language_count ? MAX(s->languages[0].lines.code, 1) : 1;
    u32 shown = st->all_languages ? s->language_count : MIN(s->language_count, STATS_LANGUAGES);
    f32 row = d->m.line_height + px(app, 10);
    f32 name_w = MIN(px(app, 170), d->w * 0.3f);
    f32 numbers_w = MIN(px(app, 230), d->w * 0.36f);
    for (u32 i = 0; i < shown; i++) {
        const CodeLanguage *l = &s->languages[i];
        f32 y = d->y;
        f32 mid = y + row * 0.5f;
        f32 dot = px(app, 9);
        gfx_rect_styled(d->r, (RectF){d->x, mid - dot * 0.5f, dot, dot}, language_color(i),
                        dot * 0.5f, 0, (Color){0});
        f32 tx = d->x + dot + px(app, 10);
        f32 top_text = mid - d->m.line_height * 0.5f;
        text_at(d, text_fit(d->arena, d->ui, l->name, name_w - (tx - d->x)), tx, top_text,
                l->known ? g_theme.text : g_theme.dim);
        // How far it goes against the first one.
        f32 bx = d->x + name_w, bw = d->w - name_w - numbers_w - px(app, 16);
        if (bw > px(app, 40)) {
            RectF track = {bx, mid - px(app, 3), bw, px(app, 6)};
            gfx_rect_styled(d->r, track, color_alpha(g_theme.text, 0.05f), px(app, 3), 0,
                            (Color){0});
            RectF fill = track;
            fill.w = MAX(bw * (f32)((f64)l->lines.code / (f64)top), l->lines.code ? px(app, 3) : 0);
            gfx_rect_styled(d->r, fill, color_alpha(language_color(i), 0.85f), px(app, 3), 0,
                            (Color){0});
        }
        f32 right = d->x + d->w;
        Str files = str_fmt(d->arena, "%u file%s", l->files, l->files == 1 ? "" : "s");
        f32 files_w = text_width(d->ui, S("00,000 files"));
        text_right(d, files, right, top_text, g_theme.dim);
        f32 share_x = right - files_w - px(app, 12);
        text_right(d, share_text(d->arena, l->lines.code, s->lines.code), share_x, top_text,
                   g_theme.dim);
        f32 lines_x = share_x - text_width(d->ui, S("100%")) - px(app, 12);
        Str lines = count_text(d->arena, l->lines.code);
        f32 lw = text_width(d->ui, lines);
        bold_at(d, lines, lines_x - lw, top_text, g_theme.text);
        d->y += row;
    }
    if (s->language_count > STATS_LANGUAGES) {
        u64 rest = 0;
        u32 more = s->language_count - STATS_LANGUAGES;
        for (u32 i = STATS_LANGUAGES; i < s->language_count; i++)
            rest += s->languages[i].lines.code;
        Str label = st->all_languages
                        ? S("Show fewer")
                        : str_fmt(d->arena, "%u more kinds of file, with %.*s lines of code", more,
                                  STR_ARG(count_text(d->arena, rest)));
        f32 w = text_width(d->ui, label);
        RectF r = {d->x, d->y + px(app, 4), w + px(app, 19), d->m.line_height};
        i32 t = add_target(d, r, HIT_MORE, 0);
        text_at(d, label, d->x + px(app, 19), r.y, hovered(d, t) ? g_theme.accent : g_theme.dim);
        d->y += row;
    }
}

static void draw_composition(Draw *d) {
    App *app = d->app;
    const CodeStats *s = d->st->result;
    u64 total = code_lines_total(s->lines);
    heading(d, "Lines", str_fmt(d->arena, "%.*s in all", STR_ARG(count_text(d->arena, total))));
    u64 parts[3] = {s->lines.code, s->lines.comment, s->lines.blank};
    Color colors[3] = {g_theme.accent, g_theme.syn_string, color_alpha(g_theme.dim, 0.35f)};
    const char *names[3] = {"Code", "Comments", "Blank"};
    stacked_bar(d, d->y, px(app, 12), parts, colors, 3);
    d->y += px(app, 12) + px(app, 12);
    f32 x = d->x;
    for (u32 i = 0; i < 3; i++) {
        f32 dot = px(app, 9);
        f32 mid = d->y + d->m.line_height * 0.5f;
        gfx_rect_styled(d->r, (RectF){x, mid - dot * 0.5f, dot, dot}, colors[i], px(app, 2), 0,
                        (Color){0});
        x += dot + px(app, 8);
        x = bold_at(d, str_from_cstr(names[i]), x, d->y, g_theme.text) + px(app, 8);
        x = text_at(d,
                    str_fmt(d->arena, "%.*s  %.*s", STR_ARG(share_text(d->arena, parts[i], total)),
                            STR_ARG(count_text(d->arena, parts[i]))),
                    x, d->y, g_theme.dim) +
            px(app, 28);
    }
    d->y += d->m.line_height;
}

// One row of the folders or of the files: a name, a number at the right and, under them, a thin
// bar of its share.
static void list_row(Draw *d, f32 x, f32 w, f32 y, Str name, Str dim, Str number, f32 share,
                     Color bar, i32 target) {
    App *app = d->app;
    f32 row = d->m.line_height + px(app, 14);
    if (hovered(d, target))
        gfx_rect_styled(d->r, (RectF){x - px(app, 8), y, w + px(app, 16), row},
                        color_alpha(g_theme.text, 0.06f), px(app, 5), 0, (Color){0});
    f32 top = y + px(app, 4);
    f32 nw = text_width(d->ui, number);
    f32 room = w - nw - px(app, 16);
    Str shown = text_fit(d->arena, d->ui, name, room);
    f32 after = text_at(d, shown, x, top, hovered(d, target) ? g_theme.accent : g_theme.text);
    if (dim.len && after + px(app, 30) < x + room)
        text_at(d, text_fit(d->arena, d->ui, dim, x + room - after - px(app, 8)),
                after + px(app, 8), top, g_theme.dim);
    text_at(d, number, x + w - nw, top, g_theme.dim);
    RectF track = {x, top + d->m.line_height + px(app, 2), w, px(app, 3)};
    gfx_rect_styled(d->r, track, color_alpha(g_theme.text, 0.05f), px(app, 1.5f), 0, (Color){0});
    track.w = MAX(w * CLAMP(share, 0, 1), share > 0 ? px(app, 3) : 0);
    gfx_rect_styled(d->r, track, bar, px(app, 1.5f), 0, (Color){0});
}

static f32 draw_folders(Draw *d, f32 x, f32 w, f32 y0) {
    App *app = d->app;
    const CodeStats *s = d->st->result;
    f32 y = y0;
    bold_at(d, S("Folders"), x, y, g_theme.text);
    y += d->m.line_height + px(app, 8);
    u64 total = MAX(code_lines_total(s->lines), 1);
    u32 shown = MIN(s->folder_count, 10u);
    f32 row = d->m.line_height + px(app, 14);
    for (u32 i = 0; i < shown; i++) {
        const CodeFolder *f = &s->folders[i];
        bool here = !f->path.len;
        i32 t =
            here ? -1
                 : add_target(d, (RectF){x - px(app, 8), y, w + px(app, 16), row}, HIT_FOLDER, i);
        Str name = here ? S("Files here") : str_fmt(d->arena, "%.*s/", STR_ARG(f->path));
        Str note = str_fmt(d->arena, "%u file%s", f->files, f->files == 1 ? "" : "s");
        list_row(d, x, w, y, name, note, count_text(d->arena, f->lines),
                 (f32)((f64)f->lines / (f64)total), color_alpha(g_theme.accent, 0.8f), t);
        y += row;
    }
    if (s->folder_count > shown) {
        text_at(d, str_fmt(d->arena, "and %u more", s->folder_count - shown), x, y + px(app, 4),
                g_theme.dim);
        y += row;
    }
    return y;
}

static f32 draw_largest(Draw *d, f32 x, f32 w, f32 y0) {
    App *app = d->app;
    const CodeStats *s = d->st->result;
    f32 y = y0;
    bold_at(d, S("Longest files"), x, y, g_theme.text);
    y += d->m.line_height + px(app, 8);
    u64 top = s->largest_count ? MAX(s->largest[0].lines, 1) : 1;
    f32 row = d->m.line_height + px(app, 14);
    for (u32 i = 0; i < s->largest_count; i++) {
        const CodeFile *f = &s->largest[i];
        i32 t = add_target(d, (RectF){x - px(app, 8), y, w + px(app, 16), row}, HIT_FILE, i);
        Str rel = f->path;
        if (s->scope.len) rel = str_sub(rel, s->scope.len + 1, rel.len);
        Str dir = parent_of(rel);
        Str name = str_sub(rel, dir.len ? dir.len + 1 : 0, rel.len);
        u32 rank = 0;
        while (rank < s->language_count && !str_eq(s->languages[rank].name, f->language)) rank++;
        list_row(d, x, w, y, name, dir, count_text(d->arena, f->lines),
                 (f32)((f64)f->lines / (f64)top), color_alpha(language_color(rank), 0.85f), t);
        y += row;
    }
    return y;
}

static void draw_notes(Draw *d) {
    App *app = d->app;
    const CodeStats *s = d->st->result;
    Str notes[3];
    u32 n = 0;
    if (s->binary)
        notes[n++] =
            str_fmt(d->arena, "%u binary or very large file%s (%.*s) %s no lines.", s->binary,
                    s->binary == 1 ? "" : "s", STR_ARG(size_text(d->arena, s->binary_bytes)),
                    s->binary == 1 ? "has" : "have");
    if (s->unread)
        notes[n++] = str_fmt(d->arena, "%u file%s could not be read: counted by size alone.",
                             s->unread, s->unread == 1 ? "" : "s");
    if (s->truncated)
        notes[n++] = S("The project has more files than a scan lists: only the first were "
                       "counted.");
    if (!n) return;
    d->y += px(app, 24);
    for (u32 i = 0; i < n; i++) {
        text_at(d, text_fit(d->arena, d->ui, notes[i], d->w), d->x, d->y, g_theme.dim);
        d->y += d->m.line_height + px(app, 2);
    }
}

static void draw_result(Draw *d) {
    App *app = d->app;
    const CodeStats *s = d->st->result;
    if (!s->files) {
        d->y += px(app, 20);
        text_at(d, S("There are no files here."), d->x, d->y, g_theme.dim);
        d->y += d->m.line_height;
        return;
    }
    u64 total = code_lines_total(s->lines);
    u32 known = 0;
    for (u32 i = 0; i < s->language_count; i++) known += s->languages[i].known;
    Tile tiles[4] = {
        {"Lines of code", count_text(d->arena, s->lines.code),
         str_fmt(d->arena, "of %.*s lines", STR_ARG(count_text(d->arena, total)))},
        {"Files", count_text(d->arena, s->files),
         str_fmt(d->arena, "in %.*s folder%s", STR_ARG(count_text(d->arena, s->dirs)),
                 s->dirs == 1 ? "" : "s")},
        {"Size", size_text(d->arena, s->bytes),
         s->binary
             ? str_fmt(d->arena, "%.*s of it binary", STR_ARG(size_text(d->arena, s->binary_bytes)))
             : S("all of it text")},
        {"Languages", count_text(d->arena, known),
         s->language_count && s->lines.code
             ? str_fmt(d->arena, "mostly %.*s, %.*s", STR_ARG(s->languages[0].name),
                       STR_ARG(share_text(d->arena, s->languages[0].lines.code, s->lines.code)))
             : S("")},
    };
    draw_tiles(d, tiles, ARRAY_LEN(tiles));
    if (s->language_count) {
        draw_languages(d);
        draw_composition(d);
    }
    d->y += px(app, 28);
    f32 gap = px(app, 40);
    if (d->w >= px(app, 640)) {
        f32 w = (d->w - gap) * 0.5f;
        f32 a = draw_folders(d, d->x, w, d->y);
        f32 b = draw_largest(d, d->x + w + gap, w, d->y);
        d->y = MAX(a, b);
    } else {
        d->y = draw_folders(d, d->x, d->w, d->y) + px(app, 20);
        d->y = draw_largest(d, d->x, d->w, d->y);
    }
    draw_notes(d);
}

void stats_draw(App *app, Tab *t, RectF area) {
    UNUSED(t);
    Stats *st = stats_of(app);
    Renderer *r = app->renderer;
    for (u32 i = 0; i < STATS_FONTS; i++)
        if (g_fonts[i] && g_fonts_parent == app->fonts) fontset_begin_frame(g_fonts[i]);
    st->area = area;
    st->targets.len = 0;
    gfx_rect(r, area, g_theme.background);
    gfx_clip(r, &area);
    ArenaMark scratch = scratch_begin(NULL);
    Draw d = {.app = app, .st = st, .r = r, .ui = app->ui_fonts, .arena = scratch.arena};
    d.m = fontset_metrics(d.ui);
    f32 pad = px(app, 32);
    d.w = MIN(area.w - 2 * pad, px(app, 980));
    d.w = MAX(d.w, px(app, 200));
    d.x = area.x + MAX(pad, (area.w - d.w) * 0.5f);
    f32 max_scroll = MAX(0, st->content_h - area.h);
    st->scroll = CLAMP(st->scroll, 0, max_scroll);
    f32 top = area.y + px(app, 24) - roundf(st->scroll);
    d.y = top;
    draw_title(&d);
    draw_subtitle(&d);
    if (st->result) draw_result(&d);
    st->content_h = d.y - top + px(app, 48);
    // What the pointer is over may have moved with the content.
    st->hover = -1;
    for (usize i = 0; i < st->targets.len; i++)
        if (rect_contains(st->targets.items[i].rect, app->assist.mouse_x, app->assist.mouse_y) &&
            rect_contains(area, app->assist.mouse_x, app->assist.mouse_y))
            st->hover = (i32)i;
    scratch_end(scratch);
    gfx_clip(r, NULL);
}

// --- input ---------------------------------------------------------------------------------------

static i32 target_at(Stats *st, f32 x, f32 y) {
    if (!rect_contains(st->area, x, y)) return -1;
    for (usize i = st->targets.len; i-- > 0;)
        if (rect_contains(st->targets.items[i].rect, x, y)) return (i32)i;
    return -1;
}

void stats_mouse_down(App *app, Tab *t, const Event *ev) {
    UNUSED(t);
    Stats *st = stats_of(app);
    app->focus = FOCUS_EDITOR;
    st->pressed = ev->button == 1 ? target_at(st, ev->x, ev->y) : -1;
}

static void follow(App *app, StatsTarget target) {
    Stats *st = stats_of(app);
    const CodeStats *s = st->result;
    ArenaMark scratch = scratch_begin(NULL);
    switch (target.kind) {
    case HIT_CRUMB: {
        // The first `index` parts of the folder path.
        Str scope = str_from_cstr(st->scope);
        usize end = 0;
        for (u32 k = 0; k < target.index && end < scope.len; k++) {
            if (k) end++;
            while (end < scope.len && scope.ptr[end] != '/') end++;
        }
        set_scope(app, str_dup(scratch.arena, str_sub(scope, 0, end)));
        break;
    }
    case HIT_FOLDER:
        if (s && target.index < s->folder_count) {
            Str path = s->folders[target.index].path;
            set_scope(app, s->scope.len ? str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(s->scope),
                                                  STR_ARG(path))
                                        : str_dup(scratch.arena, path));
        }
        break;
    case HIT_FILE:
        if (s && target.index < s->largest_count) {
            Str abs = project_abs_path(app->project, app->root, scratch.arena,
                                       s->largest[target.index].path);
            app_open_path(app, str_cstr(scratch.arena, abs));
        }
        break;
    case HIT_REFRESH:
        act_stats(app, STATS_REFRESH, 0);
        break;
    case HIT_IGNORED:
        act_stats(app, STATS_IGNORED, 0);
        break;
    case HIT_MORE:
        st->all_languages = !st->all_languages;
        break;
    }
    scratch_end(scratch);
    app->dirty = true;
}

void stats_mouse_up(App *app, Tab *t, f32 x, f32 y) {
    UNUSED(t);
    Stats *st = stats_of(app);
    i32 at = target_at(st, x, y);
    i32 pressed = st->pressed;
    st->pressed = -1;
    if (at < 0 || at != pressed) return;
    follow(app, st->targets.items[at]);
}

void stats_mouse_move(App *app, f32 x, f32 y) {
    Stats *st = app->stats;
    if (!st || !st->tab || app_active_tab(app) != st->tab) return;
    i32 at = target_at(st, x, y);
    if (at != st->hover) app->dirty = true;
}

void stats_scroll(App *app, Tab *t, const Event *ev) {
    UNUSED(t);
    Stats *st = stats_of(app);
    st->scroll += ev->scroll_y;
    app->dirty = true;
}

// --- tests ---------------------------------------------------------------------------------------

Str stats_state(App *app, Arena *arena) {
    Stats *st = app->stats;
    if (!st || !st->tab) return S("closed");
    const CodeStats *s = st->result;
    Str out = str_fmt(arena, "scope: %s\nstate: %s\nignored: %s\n", st->scope[0] ? st->scope : "/",
                      st->scanning ? "counting"
                      : s          ? "done"
                                   : "none",
                      st->show_ignored ? "included" : "left out");
    if (!s) return out;
    out = str_fmt(arena, "%.*sfiles: %u, %u binary, %u unread, %u folders\n", STR_ARG(out),
                  s->files, s->binary, s->unread, s->dirs);
    out = str_fmt(arena, "%.*slines: %llu code, %llu comment, %llu blank\nlanguages:", STR_ARG(out),
                  (unsigned long long)s->lines.code, (unsigned long long)s->lines.comment,
                  (unsigned long long)s->lines.blank);
    for (u32 i = 0; i < s->language_count; i++)
        out =
            str_fmt(arena, "%.*s%s %.*s %llu", STR_ARG(out), i ? "," : "",
                    STR_ARG(s->languages[i].name), (unsigned long long)s->languages[i].lines.code);
    out = str_fmt(arena, "%.*s\nfolders:", STR_ARG(out));
    for (u32 i = 0; i < s->folder_count; i++)
        out = str_fmt(arena, "%.*s%s %.*s %llu", STR_ARG(out), i ? "," : "",
                      STR_ARG(s->folders[i].path.len ? s->folders[i].path : S(".")),
                      (unsigned long long)s->folders[i].lines);
    out = str_fmt(arena, "%.*s\nlongest:", STR_ARG(out));
    for (u32 i = 0; i < s->largest_count; i++)
        out = str_fmt(arena, "%.*s%s %.*s %llu", STR_ARG(out), i ? "," : "",
                      STR_ARG(s->largest[i].path), (unsigned long long)s->largest[i].lines);
    return out;
}

// what: "folder", "file" (arg from 1, in the order drawn), "crumb" (arg from 0, the project),
// or the buttons "refresh", "ignored", "more" (no arg).
bool stats_target(App *app, Str what, Str arg, RectF *out) {
    Stats *st = app->stats;
    if (!st || !st->tab) return false;
    static const struct {
        const char *name;
        StatsHit kind;
        bool numbered;
    } k_names[] = {
        {"folder", HIT_FOLDER, true},    {"file", HIT_FILE, true},
        {"crumb", HIT_CRUMB, true},      {"refresh", HIT_REFRESH, false},
        {"ignored", HIT_IGNORED, false}, {"more", HIT_MORE, false},
    };
    for (usize k = 0; k < ARRAY_LEN(k_names); k++) {
        if (!str_eq(what, str_from_cstr(k_names[k].name))) continue;
        u32 want = 0;
        if (k_names[k].numbered) {
            char buf[16];
            snprintf(buf, sizeof buf, "%.*s", (int)MIN(arg.len, sizeof buf - 1), arg.ptr);
            char *end;
            unsigned long n = strtoul(buf, &end, 10);
            if (!arg.len || *end) return false;
            want = (u32)n;
            if (k_names[k].kind != HIT_CRUMB) {
                if (!want) return false;
                want--;
            }
        }
        // Folders are numbered among those that can be entered, which the files directly in
        // the folder shown are not.
        u32 seen = 0;
        for (usize i = 0; i < st->targets.len; i++) {
            const StatsTarget *t = &st->targets.items[i];
            if (t->kind != k_names[k].kind) continue;
            u32 n = k_names[k].kind == HIT_FOLDER ? seen++ : t->index;
            if (n != want) continue;
            *out = t->rect;
            return true;
        }
        return false;
    }
    return false;
}
