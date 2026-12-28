// Coverage: which lines the tests ran, from the reports coverage tools write
// (workspace/coverage.h reads them; this file loads, shows and lists them).
//
// A report comes from one of three places: a file named by "coverage.files" (looked for when
// the project opens and whenever its files change), a file a task or the person names, or the
// temporary file of a Run with Coverage. Each is read, parsed and has its paths resolved on the
// thread pool; the main thread merges what came back into one set. A file of the set that is
// open gets marks anchored in its buffer, which the text view draws in the gutter.
#include "app/app.h"

#include "app/database.h"
#include "platform/os.h"
#include "workspace/coverage.h"
#include "workspace/editorconfig.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define REPORT_MAX_BYTES MB(512)
#define WALK_MAX_ENTRIES 200000u // of a search for the globs of "coverage.files"
#define WALK_MAX_DEPTH 12
#define RUN_KEY "run" // the report of the last Run with Coverage, whatever its file was
#define TAB_TITLE "Coverage"

typedef Array(char *) CStrings;

// A report that is loaded, or on its way.
typedef struct CovSource {
    char *key;    // the report's file, absolute; RUN_KEY for a Run with Coverage
    char *shown;  // as the Coverage tab names it
    bool watched; // found through "coverage.files"
    bool loaded;
    i64 mtime_ns; // when the report was written
    u64 size;
    u32 serial;            // of the last load asked for; older answers are dropped
    CoverageReport report; // its paths resolved: relative to the project
    CStrings missing;      // the paths it names that are no file of the project
    char error[200];
} CovSource;

// The marks of an open document.
typedef struct CovDoc {
    const OpenDoc *od;
    const Buffer *buf;
    u64 serial; // of the set the marks were made from
    bool stale; // the file changed after its report was written
    CoverageMarks marks;
} CovDoc;

struct AppCoverage {
    Array(CovSource) sources;
    CoverageReport merged;
    CoverageSummary summary;
    u64 serial; // changes with the set
    Array(CovDoc) docs;
    bool hidden;       // coverage-toggle: the marks are not drawn, the data stays
    u64 settings_hash; // of "coverage.files" and "coverage.path_map" as last used
    bool walking, walk_again;
    u32 jobs; // loads on their way
    // The Coverage tab.
    u64 grid;
    int sort; // column, or -1 for the paths' own order
    bool desc;
    char filter[256];
    // The mark last told about under the pointer.
    const OpenDoc *hover_od;
    u32 hover_row;
};

static const CoverageSettings *settings(const App *app) {
    return &app->settings.coverage;
}

static char *dup_str(Str s) {
    char *out = malloc(s.len + 1);
    ASSERT(out);
    memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

static void strings_free(CStrings *s) {
    for (usize i = 0; i < s->len; i++) free(s->items[i]);
    array_free(s);
}

static void source_free(CovSource *s) {
    free(s->key);
    free(s->shown);
    coverage_report_free(&s->report);
    strings_free(&s->missing);
}

static CovSource *source_find(struct AppCoverage *c, const char *key) {
    for (usize i = 0; i < c->sources.len; i++)
        if (!strcmp(c->sources.items[i].key, key)) return &c->sources.items[i];
    return NULL;
}

// A path of the project as the person reads it: from its folder when inside.
static Str shown_path(const App *app, Str path) {
    Str root = str_from_cstr(app->root);
    if (str_starts_with(path, root) && path.len > root.len && path.ptr[root.len] == '/')
        return str_sub(path, root.len + 1, path.len);
    return path;
}

// The path of a document from the project's folder; false outside it.
static bool doc_rel(const OpenDoc *od, Str *out) {
    if (!od || !od->app || !od->path || od->multi) return false;
    Str rel = shown_path(od->app, str_from_cstr(od->path));
    if (rel.len && rel.ptr[0] == '/') return false;
    *out = rel;
    return true;
}

static void grid_fill(App *app);

// The set made again from the reports that are loaded.
static void rebuild(App *app) {
    struct AppCoverage *c = app->coverage;
    coverage_report_free(&c->merged);
    coverage_report_init(&c->merged);
    for (usize i = 0; i < c->sources.len; i++)
        if (c->sources.items[i].loaded) coverage_merge(&c->merged, &c->sources.items[i].report);
    coverage_summary(&c->merged, &c->summary);
    c->serial++;
    c->hover_od = NULL;
    grid_fill(app);
    app->win->tree.content_key = 0;
    app->dirty = true;
}

// --- loading ------------------------------------------------------------------------------

typedef struct LoadJob {
    App *app;
    char *key, *path, *shown;
    bool watched, remove, announce;
    u32 serial;
    Arena *arena; // what follows, until the report
    Str root;
    Str *files;
    u32 file_count;
    Str *map;
    u32 map_count;
    // The answer.
    bool ok;
    i64 mtime_ns;
    u64 size;
    CoverageReport report;
    CStrings missing;
    char error[200];
} LoadJob;

static bool file_exists(void *user, Str path) {
    UNUSED(user);
    char buf[2048];
    if (path.len >= sizeof buf) return false;
    memcpy(buf, path.ptr, path.len);
    buf[path.len] = 0;
    FileInfo info = os_file_info(buf);
    return info.exists && !info.is_dir;
}

static void load_done(void *arg) {
    LoadJob *j = arg;
    App *app = j->app;
    struct AppCoverage *c = app->coverage;
    CovSource *s = c ? source_find(c, j->key) : NULL;
    if (c) c->jobs--;
    // Cleared, or asked again, while it was read: this answer is no one's.
    if (!s || s->serial != j->serial) {
        coverage_report_free(&j->report);
        strings_free(&j->missing);
    } else {
        coverage_report_free(&s->report);
        strings_free(&s->missing);
        s->report = j->report;
        s->missing = j->missing;
        s->loaded = j->ok;
        s->mtime_ns = j->mtime_ns;
        s->size = j->size;
        snprintf(s->error, sizeof s->error, "%s", j->error);
        if (!j->ok)
            app_set_status(app, "coverage: %s: %s", s->shown, j->error);
        else if (j->announce)
            app_set_status_as(app, ANNOUNCE_TASKS, "coverage: %s loaded, %u file%s%s", s->shown,
                              (u32)s->report.files.len, s->report.files.len == 1 ? "" : "s",
                              s->missing.len ? ", some not found" : "");
        rebuild(app);
    }
    free(j->key);
    free(j->path);
    free(j->shown);
    arena_free(j->arena);
    free(j);
}

static void load_work(void *arg) {
    LoadJob *j = arg;
    FileInfo info = os_file_info(j->path);
    j->mtime_ns = info.mtime_ns;
    j->size = info.size;
    coverage_report_init(&j->report);
    Str text = S(""), error = S("");
    CoverageReport raw;
    coverage_report_init(&raw);
    if (!info.exists || info.is_dir)
        snprintf(j->error, sizeof j->error, "no such file");
    else if (info.size > REPORT_MAX_BYTES)
        snprintf(j->error, sizeof j->error, "larger than %u MB", (u32)(REPORT_MAX_BYTES >> 20));
    else if (!os_read_file(j->arena, j->path, &text))
        snprintf(j->error, sizeof j->error, "cannot be read");
    else if (!coverage_parse(text, &raw, &error))
        snprintf(j->error, sizeof j->error, "%.*s", (int)MIN(error.len, 180), error.ptr);
    else
        j->ok = true;
    if (j->remove) os_remove_file(j->path);
    if (j->ok) {
        Str dir = str_from_cstr(j->path);
        while (dir.len && dir.ptr[dir.len - 1] != '/') dir.len--;
        if (dir.len > 1) dir.len--;
        CoveragePaths paths = {.root = j->root,
                               .report_dir = dir,
                               .roots = raw.roots.items,
                               .root_count = (u32)raw.roots.len,
                               .map = j->map,
                               .map_count = j->map_count,
                               .files = j->files,
                               .file_count = j->file_count,
                               .exists = file_exists};
        // A file that is not found keeps no path: it is listed, and its records dropped below.
        for (usize i = 0; i < raw.files.len; i++) {
            ArenaMark scratch = scratch_begin(NULL);
            Str rel;
            if (coverage_resolve(&paths, raw.files.items[i].path, scratch.arena, &rel)) {
                raw.files.items[i].path = str_dup(raw.arena, rel);
            } else {
                if (j->missing.len < 1000)
                    array_push(&j->missing, dup_str(raw.files.items[i].path));
                raw.files.items[i].path = S("");
            }
            scratch_end(scratch);
        }
        // Two paths of the report may be one file of the project: merged as two reports are.
        coverage_merge(&j->report, &raw);
        if (j->report.files.len && !j->report.files.items[0].path.len) {
            CoverageFile *none = &j->report.files.items[0];
            array_free(&none->lines);
            array_free(&none->branches);
            array_free(&none->functions);
            array_remove(&j->report.files, 0);
        }
        j->report.format = raw.format;
    }
    coverage_report_free(&raw);
    pool_post_main(j->app->pool, load_done, j);
}

// Reads a report in the background; what it holds replaces what its key held.
static void load(App *app, const char *key, const char *path, Str shown, bool watched, bool remove,
                 bool announce) {
    struct AppCoverage *c = app->coverage;
    CovSource *s = source_find(c, key);
    if (!s) {
        CovSource fresh = {.key = dup_str(str_from_cstr(key))};
        coverage_report_init(&fresh.report);
        fresh.shown = dup_str(shown);
        // In the order of their names, so that the list does not depend on which was read first.
        array_push(&c->sources, fresh);
        usize at = c->sources.len - 1;
        for (; at > 0 && strcmp(c->sources.items[at - 1].shown, fresh.shown) > 0; at--)
            c->sources.items[at] = c->sources.items[at - 1];
        c->sources.items[at] = fresh;
        s = &c->sources.items[at];
    }
    free(s->shown);
    s->shown = dup_str(shown);
    s->watched = watched;
    s->serial++;
    LoadJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->key = dup_str(str_from_cstr(key));
    j->path = dup_str(str_from_cstr(path));
    j->shown = dup_str(shown);
    j->watched = watched;
    j->remove = remove;
    j->announce = announce;
    j->serial = s->serial;
    j->arena = arena_new(0);
    j->root = str_dup(j->arena, str_from_cstr(app->root));
    // The project's files as they are now: the job may not look at the snapshot, which a
    // scan replaces.
    const ProjectSnapshot *p = app->project;
    if (p && p->file_count) {
        j->files = arena_alloc_n(j->arena, Str, p->file_count);
        for (u32 i = 0; i < p->count && j->file_count < p->file_count; i++)
            if (!p->entries[i].is_dir && !p->entries[i].mount)
                j->files[j->file_count++] = str_dup(j->arena, p->entries[i].path);
    }
    const CoverageSettings *cs = settings(app);
    j->map = arena_alloc_n(j->arena, Str, 2 * MAX(cs->path_map_count, 1));
    for (u32 i = 0; i < cs->path_map_count; i++) {
        j->map[2 * i] = str_dup(j->arena, str_from_cstr(cs->path_map[i][0]));
        j->map[2 * i + 1] = str_dup(j->arena, str_from_cstr(cs->path_map[i][1]));
    }
    j->map_count = cs->path_map_count;
    c->jobs++;
    pool_submit_named(app->pool, "Coverage", load_work, j);
}

void coverage_load_file(App *app, const char *path, bool announce) {
    if (!app->coverage || app->no_project) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str abs = str_from_cstr(path);
    if (!abs.len) {
        scratch_end(scratch);
        return;
    }
    if (abs.ptr[0] != '/') abs = str_fmt(scratch.arena, "%s/%s", app->root, path);
    const char *key = str_cstr(scratch.arena, abs);
    CovSource *s = source_find(app->coverage, key);
    load(app, key, key, shown_path(app, abs), s && s->watched, false, announce);
    scratch_end(scratch);
}

void coverage_load_run(App *app, const char *path) {
    if (!app->coverage) {
        os_remove_file(path);
        return;
    }
    load(app, RUN_KEY, path, S("test run"), false, true, true);
}

// --- the reports of "coverage.files" ------------------------------------------------------

typedef struct Found {
    char *path;
    i64 mtime_ns;
    u64 size;
} Found;

typedef struct WalkJob {
    App *app;
    char *root;
    char patterns[COVERAGE_FILES_MAX][256];
    u32 pattern_count;
    Array(Found) found;
    u32 seen;
} WalkJob;

static bool is_glob(const char *pattern) {
    return strpbrk(pattern, "*?[{") != NULL;
}

static void found_add(WalkJob *j, const char *path) {
    for (usize i = 0; i < j->found.len; i++)
        if (!strcmp(j->found.items[i].path, path)) return;
    FileInfo info = os_file_info(path);
    if (!info.exists || info.is_dir || j->found.len >= 256) return;
    Found f = {dup_str(str_from_cstr(path)), info.mtime_ns, info.size};
    array_push(&j->found, f);
}

// Every file under a folder that one of the globs matches. Version control folders and
// node_modules are not entered: no report is kept there, and they are large.
static void walk(WalkJob *j, const char *dir, const char *rel, u32 depth) {
    DIR *d = depth < WALK_MAX_DEPTH ? opendir(dir) : NULL;
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && j->seen < WALK_MAX_ENTRIES) {
        const char *name = e->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || !strcmp(name, ".git") ||
            !strcmp(name, ".hg") || !strcmp(name, ".svn") || !strcmp(name, "node_modules"))
            continue;
        j->seen++;
        char path[2048], sub[2048];
        if ((usize)snprintf(path, sizeof path, "%s/%s", dir, name) >= sizeof path) continue;
        snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", name);
        FileInfo info = os_file_info(path);
        if (info.is_dir) {
            walk(j, path, sub, depth + 1);
            continue;
        }
        for (u32 i = 0; i < j->pattern_count; i++)
            if (is_glob(j->patterns[i]) &&
                editorconfig_glob(str_from_cstr(j->patterns[i]), str_from_cstr(sub))) {
                found_add(j, path);
                break;
            }
    }
    closedir(d);
}

static void walk_start(App *app);

static void walk_done(void *arg) {
    WalkJob *j = arg;
    App *app = j->app;
    struct AppCoverage *c = app->coverage;
    if (c) {
        c->walking = false;
        // Reports that are new or were written again are read; those gone are dropped.
        for (usize i = 0; i < j->found.len; i++) {
            const Found *f = &j->found.items[i];
            CovSource *s = source_find(c, f->path);
            if (s && s->watched && s->mtime_ns == f->mtime_ns && s->size == f->size) continue;
            load(app, f->path, f->path, shown_path(app, str_from_cstr(f->path)), true, false,
                 false);
        }
        bool dropped = false;
        for (usize i = c->sources.len; i-- > 0;) {
            CovSource *s = &c->sources.items[i];
            bool there = !s->watched;
            for (usize k = 0; k < j->found.len && !there; k++)
                there = !strcmp(j->found.items[k].path, s->key);
            if (there) continue;
            source_free(s);
            array_remove(&c->sources, i);
            dropped = true;
        }
        if (dropped) rebuild(app);
        if (c->walk_again) walk_start(app);
    }
    for (usize i = 0; i < j->found.len; i++) free(j->found.items[i].path);
    array_free(&j->found);
    free(j->root);
    free(j);
}

static void walk_work(void *arg) {
    WalkJob *j = arg;
    bool globs = false;
    for (u32 i = 0; i < j->pattern_count; i++) {
        const char *p = j->patterns[i];
        if (is_glob(p)) {
            globs = true;
            continue;
        }
        char path[2048];
        if (p[0] == '/')
            snprintf(path, sizeof path, "%s", p);
        else
            snprintf(path, sizeof path, "%s/%s", j->root, p);
        found_add(j, path);
    }
    if (globs) walk(j, j->root, "", 0);
    pool_post_main(j->app->pool, walk_done, j);
}

// Looks for the reports "coverage.files" names; one search at a time.
static void walk_start(App *app) {
    struct AppCoverage *c = app->coverage;
    if (app->no_project) return;
    c->walk_again = c->walking;
    if (c->walking) return;
    c->walking = true;
    WalkJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->root = dup_str(str_from_cstr(app->root));
    const CoverageSettings *cs = settings(app);
    j->pattern_count = cs->file_count;
    memcpy(j->patterns, cs->files, sizeof j->patterns);
    pool_submit_named(app->pool, "Coverage", walk_work, j);
}

// The newest of the reports that hold a file: what the file is stale against.
static i64 report_time(struct AppCoverage *c, Str rel) {
    i64 newest = 0;
    for (usize i = 0; i < c->sources.len; i++) {
        const CovSource *s = &c->sources.items[i];
        if (s->loaded && coverage_find(&s->report, rel)) newest = MAX(newest, s->mtime_ns);
    }
    return newest;
}

// The line numbers are those of the file as the tests ran it. A file written since then may
// have other lines at those numbers.
static bool doc_stale(struct AppCoverage *c, const OpenDoc *od, Str rel) {
    return coverage_find(&c->merged, rel) && os_file_info(od->path).mtime_ns > report_time(c, rel);
}

static bool watches(App *app) {
    struct AppCoverage *c = app->coverage;
    if (settings(app)->file_count) return true;
    for (usize i = 0; i < c->sources.len; i++)
        if (c->sources.items[i].watched) return true;
    return false;
}

void coverage_disk_changed(App *app, bool changed) {
    struct AppCoverage *c = app->coverage;
    if (!c || app->no_project) return;
    // A file saved or written by another program after its report.
    for (usize i = 0; i < c->docs.len; i++) {
        CovDoc *d = &c->docs.items[i];
        Str rel;
        bool stale = doc_rel(d->od, &rel) && doc_stale(c, d->od, rel);
        if (stale != d->stale) app->dirty = true;
        d->stale = stale;
    }
    // A report loaded by hand or by a task, written again.
    for (usize i = 0; i < c->sources.len; i++) {
        CovSource *s = &c->sources.items[i];
        if (s->watched || !strcmp(s->key, RUN_KEY) || !s->loaded) continue;
        FileInfo info = os_file_info(s->key);
        if (info.exists && (info.mtime_ns != s->mtime_ns || info.size != s->size)) {
            ArenaMark scratch = scratch_begin(NULL);
            load(app, s->key, str_cstr(scratch.arena, str_from_cstr(s->key)),
                 str_dup(scratch.arena, str_from_cstr(s->shown)), false, false, false);
            scratch_end(scratch);
        }
    }
    if (changed && watches(app)) walk_start(app);
}

bool coverage_busy(App *app) {
    return app->coverage && (app->coverage->jobs || app->coverage->walking);
}

// --- marks --------------------------------------------------------------------------------

// The marks of a document, brought up to date with the set and with its buffer; NULL for a
// document that is no file of the project, or while nothing is loaded.
static CovDoc *doc_marks(const OpenDoc *od) {
    struct AppCoverage *c = od && od->app ? od->app->coverage : NULL;
    Str rel;
    if (!c || !c->merged.files.len || !doc_rel(od, &rel)) return NULL;
    CovDoc *d = NULL;
    for (usize i = 0; i < c->docs.len && !d; i++)
        if (c->docs.items[i].od == od) d = &c->docs.items[i];
    if (!d) {
        CovDoc fresh = {.od = od};
        array_push(&c->docs, fresh);
        d = &array_last(&c->docs);
    }
    if (d->serial != c->serial || d->buf != od->doc->buf) {
        d->serial = c->serial;
        d->buf = od->doc->buf;
        coverage_marks_attach(&d->marks, d->buf, coverage_find(&c->merged, rel));
        d->stale = doc_stale(c, od, rel);
    }
    coverage_marks_refresh(&d->marks);
    return d;
}

void coverage_doc_dropped(App *app, const OpenDoc *od) {
    struct AppCoverage *c = app->coverage;
    if (!c) return;
    for (usize i = 0; i < c->docs.len; i++) {
        if (c->docs.items[i].od != od) continue;
        coverage_marks_free(&c->docs.items[i].marks);
        array_remove(&c->docs, i);
        break;
    }
    if (c->hover_od == od) c->hover_od = NULL;
}

CoverageShown coverage_shown(const OpenDoc *od) {
    CoverageShown out = {0};
    const App *app = od ? od->app : NULL;
    if (!app || !app->coverage || app->coverage->hidden || !settings(app)->show) return out;
    CovDoc *d = doc_marks(od);
    if (!d || !d->marks.items.len) return out;
    if (d->stale && settings(app)->stale == COVERAGE_STALE_HIDE) return out;
    out.marks = &d->marks;
    out.dim = d->stale && settings(app)->stale == COVERAGE_STALE_DIM;
    out.branches = settings(app)->branches;
    out.highlight = settings(app)->highlight_lines;
    out.gutter = app->settings.gutter_coverage;
    return out;
}

static Color mark_color(CoverageMarkKind kind) {
    return kind == COVERAGE_MARK_COVERED     ? g_theme.coverage_covered
           : kind == COVERAGE_MARK_UNCOVERED ? g_theme.coverage_uncovered
                                             : g_theme.coverage_partial;
}

void coverage_draw_mark(Renderer *r, CoverageMarkKind kind, RectF at, f32 scale, bool dim) {
    if (kind == COVERAGE_MARK_NONE) return;
    Color c = color_alpha(mark_color(kind), dim ? 0.35f : 1);
    // Told apart without their colors too: a thin bar ran, a wide one did not, and a wide
    // one in pieces ran in part.
    f32 wide = MAX(3, roundf(4 * scale)), thin = MAX(1, roundf(2 * scale));
    f32 x = at.x + at.w - wide;
    if (kind == COVERAGE_MARK_COVERED) {
        gfx_rect(r, (RectF){x + wide - thin, at.y, thin, at.h}, c);
    } else if (kind == COVERAGE_MARK_UNCOVERED) {
        gfx_rect(r, (RectF){x, at.y, wide, at.h}, c);
    } else {
        f32 piece = MAX(2, roundf(at.h / 5));
        for (f32 y = at.y; y < at.y + at.h; y += 2 * piece)
            gfx_rect(r, (RectF){x, y, wide, MIN(piece, at.y + at.h - y)}, c);
    }
}

Color coverage_line_tint(CoverageMarkKind kind, bool dim) {
    return color_alpha(mark_color(kind), dim ? 0.05f : 0.12f);
}

// --- figures ------------------------------------------------------------------------------

static Color figure_color(const App *app, f64 percent) {
    const CoverageSettings *cs = settings(app);
    return percent < cs->bad ? g_theme.bad : percent < cs->warn ? g_theme.warn : g_theme.good;
}

// Whole percents, rounded down, so that 100% is said only of what is all covered.
static u32 whole_percent(CoverageTotals t) {
    return t.lines ? (u32)(100 * t.covered / t.lines) : 0;
}

static const CoverageSummaryRow *row_of(const App *app, Str rel) {
    const struct AppCoverage *c = app->coverage;
    return c && c->summary.len > 1 ? coverage_summary_find(&c->summary, rel) : NULL;
}

bool coverage_status_text(App *app, const OpenDoc *od, char *out, usize cap, Color *color) {
    Str rel;
    if (!app->coverage || !settings(app)->status_bar || !doc_rel(od, &rel)) return false;
    const CoverageSummaryRow *row = row_of(app, rel);
    if (!row || row->folder || !row->totals.lines) return false;
    CovDoc *d = doc_marks(od);
    if (d && d->stale) {
        snprintf(out, cap, "coverage: stale");
        *color = g_theme.status_bar_text;
    } else {
        snprintf(out, cap, "%u%%", whole_percent(row->totals));
        *color = figure_color(app, coverage_percent(row->totals));
    }
    return true;
}

bool coverage_tree_text(App *app, Str rel, char *out, usize cap, Color *color) {
    if (!app->coverage || !settings(app)->show_in_tree) return false;
    const CoverageSummaryRow *row = row_of(app, rel);
    if (!row || !row->totals.lines) return false;
    snprintf(out, cap, "%u%%", whole_percent(row->totals));
    *color = figure_color(app, coverage_percent(row->totals));
    return true;
}

// The records of the rows of a document that a change added or modified, as a file of their
// own: coverage_changed_lines counts them.
bool coverage_changed_text(App *app, const OpenDoc *od, const u32 *rows, u32 count, char *out,
                           usize cap, bool *all) {
    CovDoc *d = app->coverage ? doc_marks(od) : NULL;
    if (!d || !d->marks.items.len || !count) return false;
    CoverageFile changed = {0};
    U32Array lines = {0};
    for (u32 i = 0; i < count; i++) {
        const CoverageMark *m = coverage_marks_on_row(&d->marks, rows[i]);
        if (!m) continue;
        CoverageLine l = m->line;
        l.line = rows[i] + 1;
        if (!settings(app)->branches) l.branches = l.taken = 0;
        array_push(&changed.lines, l);
        array_push(&lines, l.line);
    }
    CoverageTotals t = coverage_changed_lines(&changed, lines.items, (u32)lines.len, NULL);
    array_free(&changed.lines);
    array_free(&lines);
    if (!t.lines) return false;
    u64 covered = t.covered - t.partial;
    snprintf(out, cap, "changed lines: %llu of %llu covered", (unsigned long long)covered,
             (unsigned long long)t.lines);
    *all = covered == t.lines;
    return true;
}

// What a line's record says: "ran 12 times", "2 of 4 branches taken", and those not taken.
static Str line_text(App *app, const OpenDoc *od, const CoverageMark *m, Arena *arena) {
    const CoverageLine *l = &m->line;
    Str out = !l->hits       ? S("did not run")
              : l->hits == 1 ? S("ran once")
                             : str_fmt(arena, "ran %llu times", (unsigned long long)l->hits);
    if (!l->branches || !settings(app)->branches) return out;
    out = str_fmt(arena, "%.*s, %u of %u branches taken", STR_ARG(out), l->taken, l->branches);
    Str rel;
    const CoverageFile *f = doc_rel(od, &rel) ? coverage_find(&app->coverage->merged, rel) : NULL;
    u32 named = 0;
    for (usize i = 0; f && i < f->branches.len && named < 8; i++) {
        const CoverageBranch *b = &f->branches.items[i];
        if (b->line != l->line || b->hits) continue;
        out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out),
                      named++ ? ", " : "; not taken: ", (int)MIN(b->name.len, 40), b->name.ptr);
    }
    return out;
}

// --- the Coverage tab ---------------------------------------------------------------------

enum { COL_FILE, COL_LINES, COL_PERCENT, COL_BRANCHES, COL_BAR, COL_COUNT };

typedef struct SortBy {
    int column;
    bool desc;
} SortBy;

static f64 branch_percent(CoverageTotals t) {
    return t.branches ? 100.0 * (f64)t.taken / (f64)t.branches : -1;
}

static int cmp_rows(const CoverageSummaryRow *a, const CoverageSummaryRow *b, SortBy by) {
    f64 x = 0, y = 0;
    switch (by.column) {
    case COL_LINES:
        x = (f64)a->totals.lines, y = (f64)b->totals.lines;
        break;
    case COL_PERCENT:
    case COL_BAR:
        x = coverage_percent(a->totals), y = coverage_percent(b->totals);
        break;
    case COL_BRANCHES:
        x = branch_percent(a->totals), y = branch_percent(b->totals);
        break;
    default:
        break;
    }
    int c = x < y ? -1 : x > y ? 1 : str_cmp(a->path, b->path);
    return by.desc ? -c : c;
}

// A bar of ten cells, as text: the grid shows text.
static Str bar_text(Arena *arena, CoverageTotals t) {
    if (!t.lines) return S("");
    u32 full = (u32)(10 * t.covered / t.lines);
    Str out = S("");
    for (u32 i = 0; i < 10; i++)
        out = str_concat(arena, out, i < full ? S("\xe2\x96\x88") : S("\xe2\x96\x91")); // █ ░
    return out;
}

static void row_cells(Arena *arena, Str name, CoverageTotals t, Str *cells) {
    cells[COL_FILE] = name;
    cells[COL_LINES] =
        str_fmt(arena, "%llu/%llu", (unsigned long long)t.covered, (unsigned long long)t.lines);
    cells[COL_PERCENT] = t.lines ? str_fmt(arena, "%.1f", coverage_percent(t)) : S("");
    cells[COL_BRANCHES] = t.branches ? str_fmt(arena, "%llu/%llu", (unsigned long long)t.taken,
                                               (unsigned long long)t.branches)
                                     : S("");
    cells[COL_BAR] = bar_text(arena, t);
}

static bool contains_folded(Str hay, Str needle) {
    if (!needle.len) return true;
    for (usize i = 0; i + needle.len <= hay.len; i++) {
        usize k = 0;
        while (k < needle.len && (hay.ptr[i + k] | 0x20) == (needle.ptr[k] | 0x20)) k++;
        if (k == needle.len) return true;
    }
    return false;
}

// The rows of the Coverage tab: the total, the files in the order asked for, then the reports
// and the paths that were not found.
static void grid_fill(App *app) {
    struct AppCoverage *c = app->coverage;
    Grid *g = c->grid ? grid_find(app, c->grid) : NULL;
    if (!g) {
        c->grid = 0;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    static const Str names[COL_COUNT] = {
        {"File", 4}, {"Lines", 5}, {"%", 1}, {"Branches", 8}, {"Coverage", 8}};
    static const bool numeric[COL_COUNT] = {false, false, true, false, false};
    grid_data_begin(g, names, numeric, COL_COUNT);
    grid_set_sort(g, c->sort + 1, c->desc);
    Array(Str) cells = {0};
    Array(const CoverageSummaryRow *) files = {0};
    Str filter = str_from_cstr(c->filter);
    for (usize i = 1; i < c->summary.len; i++)
        if (!c->summary.items[i].folder && contains_folded(c->summary.items[i].path, filter))
            array_push(&files, &c->summary.items[i]);
    // Few enough for an insertion sort to do; the paths' own order is the summary's.
    SortBy by = {c->sort, c->desc};
    for (usize i = 1; c->sort >= 0 && i < files.len; i++) {
        const CoverageSummaryRow *row = files.items[i];
        usize k = i;
        while (k > 0 && cmp_rows(files.items[k - 1], row, by) > 0) {
            files.items[k] = files.items[k - 1];
            k--;
        }
        files.items[k] = row;
    }
    Str row[COL_COUNT];
    CoverageTotals shown = {0};
    for (usize i = 0; i < files.len; i++) {
        shown.lines += files.items[i]->totals.lines;
        shown.covered += files.items[i]->totals.covered;
        shown.branches += files.items[i]->totals.branches;
        shown.taken += files.items[i]->totals.taken;
    }
    u32 rows = 0;
    if (c->summary.len > 1) {
        row_cells(a, filter.len ? str_fmt(a, "Total of \"%s\"", c->filter) : S("Total"), shown,
                  row);
        array_append(&cells, row, COL_COUNT);
        rows++;
    }
    for (usize i = 0; i < files.len; i++) {
        row_cells(a, files.items[i]->path, files.items[i]->totals, row);
        array_append(&cells, row, COL_COUNT);
        rows++;
    }
    u32 loaded = 0;
    for (usize i = 0; i < c->sources.len; i++) {
        const CovSource *s = &c->sources.items[i];
        char when[40] = "";
        time_t t = (time_t)(s->mtime_ns / 1000000000ll);
        struct tm tm;
        if (s->mtime_ns && localtime_r(&t, &tm))
            strftime(when, sizeof when, "written %Y-%m-%d %H:%M", &tm);
        row[COL_FILE] = str_fmt(a, "Report: %s", s->shown);
        row[COL_LINES] = S("");
        row[COL_PERCENT] = S("");
        row[COL_BRANCHES] = S("");
        row[COL_BAR] = s->loaded
                           ? str_fmt(a, "%s, %s", coverage_format_name(s->report.format), when)
                       : s->error[0] ? str_from_cstr(s->error)
                                     : S("loading");
        array_append(&cells, row, COL_COUNT);
        rows++;
        loaded += s->loaded;
    }
    for (usize i = 0; i < c->sources.len; i++)
        for (usize k = 0; k < c->sources.items[i].missing.len; k++) {
            row[COL_FILE] = str_fmt(a, "Not found: %s", c->sources.items[i].missing.items[k]);
            row[COL_BAR] = S("");
            array_append(&cells, row, COL_COUNT);
            rows++;
        }
    grid_data_rows(app, g, cells.items, NULL, rows);
    char tag[160];
    if (!c->sources.len)
        snprintf(tag, sizeof tag, "No coverage report is loaded: Run > Coverage > Load Report…");
    else if (shown.lines)
        snprintf(tag, sizeof tag, "%u file%s · %.1f%% of %llu lines · %u report%s", (u32)files.len,
                 files.len == 1 ? "" : "s", coverage_percent(shown),
                 (unsigned long long)shown.lines, loaded, loaded == 1 ? "" : "s");
    else
        snprintf(tag, sizeof tag, "%u file%s · %u report%s", (u32)files.len,
                 files.len == 1 ? "" : "s", loaded, loaded == 1 ? "" : "s");
    grid_data_end(g, tag, false);
    array_free(&cells);
    array_free(&files);
    scratch_end(scratch);
    app->dirty = true;
}

static void open_summary(App *app) {
    struct AppCoverage *c = app->coverage;
    Tab *t = grid_data_tab(app, TAB_TITLE, GRID_OWNER_COVERAGE);
    c->grid = grid_id(t->grid);
    grid_fill(app);
    // The tab is what was asked for: the keyboard goes to its rows.
    Pane *dock = app->win->dock;
    for (usize i = 0; i < dock->tabs.len; i++)
        if (dock->tabs.items[i] == t) app_activate(app, dock, (u32)i);
    app->win->dock_visible = true;
    app->dirty = true;
}

void coverage_grid_sorted(App *app, Grid *g) {
    struct AppCoverage *c = app->coverage;
    if (!c || grid_id(g) != c->grid) return;
    bool desc;
    int col = grid_sort(g, &desc);
    c->sort = col - 1;
    c->desc = desc;
    grid_fill(app);
}

static u32 first_missed_row(const OpenDoc *od, bool branches) {
    CovDoc *d = doc_marks(od);
    u32 row = 0;
    if (d && d->marks.items.len) {
        const CoverageMark *first = &d->marks.items.items[0];
        if (coverage_mark_kind(&first->line, branches) != COVERAGE_MARK_COVERED)
            row = first->row;
        else if (!coverage_marks_step(&d->marks, first->row, 1, branches, &row))
            row = 0;
    }
    return row;
}

void coverage_grid_open(App *app, Grid *g) {
    struct AppCoverage *c = app->coverage;
    ArenaMark scratch = scratch_begin(NULL);
    Str path;
    if (c && grid_cursor_cell(g, COL_FILE, scratch.arena, &path) &&
        coverage_find(&c->merged, path)) {
        Tab *t = app_open_path(app, str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%.*s",
                                                                    app->root, STR_ARG(path))));
        if (t && t->kind == TAB_TEXT && !t->od->multi) {
            u32 row = first_missed_row(t->od, settings(app)->branches);
            editor_set_cursor(t->ed, rope_line_start(buf_text(t->od->doc->buf), row));
            app->win->focus = FOCUS_EDITOR;
        }
    }
    scratch_end(scratch);
    app->dirty = true;
}

void coverage_grid_reload(App *app) {
    struct AppCoverage *c = app->coverage;
    if (!c) return;
    for (usize i = 0; i < c->sources.len; i++) c->sources.items[i].mtime_ns = 0;
    coverage_disk_changed(app, true);
}

// --- actions ------------------------------------------------------------------------------

// Whether a file's name is one coverage tools give their reports.
static bool report_name(Str name) {
    static const char *const ends[] = {"lcov.info", ".lcov",        "coverage.xml", "cobertura.xml",
                                       "cover.out", "coverage.out", ".coverprofile"};
    for (usize i = 0; i < ARRAY_LEN(ends); i++)
        if (str_ends_with(name, str_from_cstr(ends[i]))) return true;
    return false;
}

static void load_answer(App *app, const PickItem *item, Str text) {
    Str path = item->label[0] ? str_from_cstr(item->label) : str_trim(text);
    if (!path.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    coverage_load_file(app, str_cstr(scratch.arena, path), true);
    scratch_end(scratch);
}

static void ask_report(App *app) {
    array_clear(&app->win->picker.all);
    const ProjectSnapshot *p = app->project;
    for (u32 i = 0; p && i < p->count && app->win->picker.all.len < 200; i++) {
        const ProjectEntry *e = &p->entries[i];
        if (e->is_dir || e->mount || !report_name(e->name)) continue;
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(e->path.len, 250), e->path.ptr);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Load a coverage report: a path, from the project or absolute",
                     load_answer);
    app->win->picker.free_text = true;
}

static void filter_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    struct AppCoverage *c = app->coverage;
    text = str_trim(text);
    snprintf(c->filter, sizeof c->filter, "%.*s", (int)MIN(text.len, sizeof c->filter - 1),
             text.ptr);
    open_summary(app);
}

static void export_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    text = str_trim(text);
    if (!text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str path =
        text.ptr[0] == '/' ? text : str_fmt(scratch.arena, "%s/%.*s", app->root, STR_ARG(text));
    const char *file = str_cstr(scratch.arena, path);
    if (os_file_info(file).exists)
        app_set_status(app, "%s exists: it is not replaced", file);
    else if (!os_write_file(file, coverage_write_lcov(&app->coverage->merged, scratch.arena)))
        app_set_status(app, "cannot write %s", file);
    else
        app_set_status(app, "coverage written to %s", file);
    scratch_end(scratch);
}

static void ask_text(App *app, const char *title, PickAccept accept) {
    array_clear(&app->win->picker.all);
    picker_open_list(app, title, accept);
    app->win->picker.free_text = true;
}

// The next or the previous line that did not run, or ran in part, from the cursor.
static void step_in_file(App *app, Tab *t, int step) {
    CovDoc *d = doc_marks(t->od);
    const Rope *text = buf_text(t->od->doc->buf);
    u32 row = rope_offset_to_point(text, editor_primary(t->ed).start).row, to;
    if (!d || !d->marks.items.len) {
        app_set_status(app, "no coverage for this file");
    } else if (!coverage_marks_step(&d->marks, row, step, settings(app)->branches, &to)) {
        app_set_status(app, "every line of this file is covered");
    } else {
        assist_push_place(app);
        editor_set_cursor(t->ed, rope_line_start(text, to));
        app->win->focus = FOCUS_EDITOR;
    }
}

// The same across the files of a tab of excerpts, such as a review: its rows that show a
// line of a file, in order.
static void step_in_excerpts(App *app, Tab *t, int step) {
    const Rope *text = buf_text(t->od->doc->buf);
    u32 rows = rope_line_count(text);
    u32 from = rope_offset_to_point(text, editor_primary(t->ed).start).row;
    bool branches = settings(app)->branches;
    for (u32 k = 1; k <= rows; k++) {
        u32 row = step > 0 ? (from + k) % rows : (from + rows - k % rows) % rows;
        Excerpt ex;
        u32 src;
        u32 at = rope_line_start(text, row);
        if (!multi_to_source(t->od->multi, at, &ex, &src) || ex.kind == EXCERPT_DELETED ||
            ex.kind == EXCERPT_SPACE || !ex.owner)
            continue;
        const OpenDoc *source = ex.owner;
        CovDoc *d = doc_marks(source);
        const CoverageMark *m =
            d ? coverage_marks_on_row(&d->marks, rope_offset_to_point(buf_text(ex.source), src).row)
              : NULL;
        if (!m || coverage_mark_kind(&m->line, branches) == COVERAGE_MARK_COVERED) continue;
        assist_push_place(app);
        editor_set_cursor(t->ed, at);
        app->dirty = true;
        return;
    }
    app_set_status(app, "no uncovered line among these changes");
}

static void show_line(App *app) {
    Tab *t = app_text_tab(app);
    if (!t || t->od->multi) return;
    CovDoc *d = doc_marks(t->od);
    u32 row = rope_offset_to_point(buf_text(t->od->doc->buf), editor_primary(t->ed).start).row;
    const CoverageMark *m = d ? coverage_marks_on_row(&d->marks, row) : NULL;
    ArenaMark scratch = scratch_begin(NULL);
    if (!m)
        app_set_status(app, "line %u: the coverage report says nothing of it", row + 1);
    else
        app_set_status(app, "line %u %.*s", row + 1,
                       STR_ARG(line_text(app, t->od, m, scratch.arena)));
    scratch_end(scratch);
}

bool coverage_enabled(App *app, const char *action) {
    struct AppCoverage *c = app->coverage;
    if (!c || app->no_project) return false;
    if (!strcmp(action, "coverage-load") || !strcmp(action, "coverage-open-summary")) return true;
    if (!strcmp(action, "coverage-clear")) return c->sources.len > 0;
    if (!strcmp(action, "coverage-filter")) return c->summary.len > 1;
    if (!c->merged.files.len) return false;
    if (!strcmp(action, "coverage-toggle") || !strcmp(action, "coverage-export")) return true;
    Tab *t = app_text_tab(app);
    if (!t) return false;
    if (t->od->multi) return strcmp(action, "coverage-show-line") != 0;
    CovDoc *d = doc_marks(t->od);
    return d && d->marks.items.len > 0;
}

void act_coverage(App *app, int what, int b) {
    UNUSED(b);
    struct AppCoverage *c = app->coverage;
    if (!c) return;
    if (app->no_project) {
        app_set_status(app, "no folder is open: there is no coverage to show");
        return;
    }
    Tab *t = app_text_tab(app);
    switch (what) {
    case COVERAGE_LOAD:
        ask_report(app);
        break;
    case COVERAGE_CLEAR:
        for (usize i = 0; i < c->sources.len; i++) source_free(&c->sources.items[i]);
        array_clear(&c->sources);
        rebuild(app);
        app_set_status(app, "coverage cleared");
        break;
    case COVERAGE_TOGGLE:
        c->hidden = !c->hidden;
        app_set_status(app, c->hidden ? "coverage marks hidden" : "coverage marks shown");
        break;
    case COVERAGE_SUMMARY:
        open_summary(app);
        break;
    case COVERAGE_NEXT:
    case COVERAGE_PREVIOUS:
        if (!c->merged.files.len)
            app_set_status(app, "no coverage report is loaded");
        else if (t && t->od->multi)
            step_in_excerpts(app, t, what == COVERAGE_NEXT ? 1 : -1);
        else if (t)
            step_in_file(app, t, what == COVERAGE_NEXT ? 1 : -1);
        break;
    case COVERAGE_SHOW_LINE:
        show_line(app);
        break;
    case COVERAGE_FILTER:
        ask_text(app, "Show the files whose path contains (empty for all)", filter_answer);
        break;
    case COVERAGE_EXPORT:
        if (!c->merged.files.len)
            app_set_status(app, "no coverage report is loaded");
        else
            ask_text(app, "Export the coverage as LCOV to (a path)", export_answer);
        break;
    default:
        break;
    }
    app->dirty = true;
}

// --- life ---------------------------------------------------------------------------------

void coverage_init(App *app) {
    struct AppCoverage *c = calloc(1, sizeof *c);
    ASSERT(c);
    coverage_report_init(&c->merged);
    c->sort = -1;
    app->coverage = c;
}

void coverage_shutdown(App *app) {
    struct AppCoverage *c = app->coverage;
    if (!c) return;
    // Loads still on their way answer to a set that is going: they find no source of theirs.
    for (usize i = 0; i < c->sources.len; i++) source_free(&c->sources.items[i]);
    array_clear(&c->sources);
    pool_wait_idle(app->pool);
    pool_run_main(app->pool);
    for (usize i = 0; i < c->sources.len; i++) source_free(&c->sources.items[i]);
    array_free(&c->sources);
    for (usize i = 0; i < c->docs.len; i++) coverage_marks_free(&c->docs.items[i].marks);
    array_free(&c->docs);
    coverage_report_free(&c->merged);
    array_free(&c->summary);
    free(c);
    app->coverage = NULL;
}

// What the pointer is over in the gutter of the text in front: its line's counts are said.
static void hover(App *app) {
    struct AppCoverage *c = app->coverage;
    Tab *t = app_text_tab(app);
    f32 x = app->assist.mouse_x, y = app->assist.mouse_y;
    const CoverageMark *m = NULL;
    u32 row = 0;
    if (t && !t->od->multi && !app->win->picker.open && !app->win->ctx.open) {
        const EditorView *v = &t->view;
        f32 right = v->area.x + v->gutter_w, left = right - px(app, 8);
        CoverageShown shown = coverage_shown(t->od);
        if (shown.marks && shown.gutter && x >= left && x < right && y >= v->area.y &&
            y < v->area.y + v->area.h) {
            row = rope_offset_to_point(buf_text(t->od->doc->buf), eview_hit(&t->view, x, y)).row;
            m = coverage_marks_on_row(shown.marks, row);
        }
    }
    if (!m) {
        c->hover_od = NULL;
        return;
    }
    if (c->hover_od == t->od && c->hover_row == row) return;
    c->hover_od = t->od;
    c->hover_row = row;
    ArenaMark scratch = scratch_begin(NULL);
    app_set_status(app, "line %u %.*s", row + 1, STR_ARG(line_text(app, t->od, m, scratch.arena)));
    scratch_end(scratch);
}

void coverage_tick(App *app) {
    struct AppCoverage *c = app->coverage;
    if (!c || app->no_project) return;
    // The reports of the settings, when the project opens and when the settings change; a
    // path map that changed resolves every report again.
    const CoverageSettings *cs = settings(app);
    u64 hash = str_hash((Str){(const char *)cs->files, sizeof cs->files}) ^
               hash_u64(cs->file_count) ^
               str_hash((Str){(const char *)cs->path_map, sizeof cs->path_map}) * 31 ^
               hash_u64(cs->path_map_count + 77);
    if (hash != c->settings_hash) {
        bool first = c->settings_hash == 0;
        c->settings_hash = hash;
        if (!first) coverage_grid_reload(app);
        if (first && cs->file_count) walk_start(app);
    }
    if (c->merged.files.len) hover(app);
}

// --- for application tests ----------------------------------------------------------------

Str coverage_query(App *app, Str what, Arena *arena) {
    struct AppCoverage *c = app->coverage;
    if (!c) return S("");
    Tab *t = app_text_tab(app);
    const OpenDoc *od = t && !t->od->multi ? t->od : NULL;
    CovDoc *d = od ? doc_marks(od) : NULL;
    Str out = S("");
    if (str_eq(what, S("coverage"))) {
        bool branches = settings(app)->branches;
        for (usize i = 0; d && i < d->marks.items.len; i++) {
            const CoverageMark *m = &d->marks.items.items[i];
            CoverageMarkKind kind = coverage_mark_kind(&m->line, branches);
            Str one = kind == COVERAGE_MARK_PARTIAL
                          ? str_fmt(arena, "%u:partial:%u/%u", m->row + 1, m->line.taken,
                                    m->line.branches)
                          : str_fmt(arena, "%u:%s:%llu", m->row + 1,
                                    kind == COVERAGE_MARK_COVERED ? "covered" : "uncovered",
                                    (unsigned long long)m->line.hits);
            out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out), i ? ", " : "", STR_ARG(one));
        }
        return out;
    }
    if (str_eq(what, S("coverage.summary"))) {
        for (usize i = 0; i < c->summary.len && c->summary.len > 1; i++) {
            const CoverageSummaryRow *r = &c->summary.items[i];
            if (r->folder && i) continue;
            out =
                str_fmt(arena, "%.*s%s%.*s %u%% %llu/%llu", STR_ARG(out), i ? "; " : "",
                        STR_ARG(i ? r->path : S("total")), whole_percent(r->totals),
                        (unsigned long long)r->totals.covered, (unsigned long long)r->totals.lines);
        }
        return out;
    }
    if (str_eq(what, S("coverage.stale"))) return d && d->stale ? S("yes") : S("no");
    if (str_eq(what, S("coverage.shown")))
        return od && coverage_shown(od).marks && coverage_shown(od).gutter ? S("yes") : S("no");
    if (str_eq(what, S("coverage.dimmed")))
        return od && coverage_shown(od).dim ? S("yes") : S("no");
    if (str_eq(what, S("coverage.status"))) {
        char text[64];
        Color color;
        return od && coverage_status_text(app, od, text, sizeof text, &color)
                   ? str_dup(arena, str_from_cstr(text))
                   : S("");
    }
    if (str_eq(what, S("coverage.reports"))) {
        for (usize i = 0; i < c->sources.len; i++) {
            const CovSource *s = &c->sources.items[i];
            out = str_fmt(arena, "%.*s%s%s (%s)", STR_ARG(out), i ? "; " : "", s->shown,
                          s->loaded     ? coverage_format_name(s->report.format)
                          : s->error[0] ? s->error
                                        : "loading");
        }
        return out;
    }
    if (str_eq(what, S("coverage.not_found"))) {
        u32 n = 0;
        for (usize i = 0; i < c->sources.len; i++)
            for (usize k = 0; k < c->sources.items[i].missing.len; k++)
                out = str_fmt(arena, "%.*s%s%s", STR_ARG(out), n++ ? "; " : "",
                              c->sources.items[i].missing.items[k]);
        return out;
    }
    if (str_eq(what, S("coverage.tree"))) {
        // The figures the file tree shows, for the files of the set.
        for (usize i = 1; i < c->summary.len; i++) {
            char text[16];
            Color color;
            const CoverageSummaryRow *r = &c->summary.items[i];
            if (!coverage_tree_text(app, r->path, text, sizeof text, &color)) continue;
            out = str_fmt(arena, "%.*s%s%.*s %s %s", STR_ARG(out), out.len ? "; " : "",
                          STR_ARG(r->path), text,
                          color.r == g_theme.bad.r && color.g == g_theme.bad.g     ? "bad"
                          : color.r == g_theme.warn.r && color.g == g_theme.warn.g ? "warn"
                                                                                   : "good");
        }
        return out;
    }
    if (str_eq(what, S("coverage.tab"))) {
        Grid *g = c->grid ? grid_find(app, c->grid) : NULL;
        Pane *dock = app->win->dock;
        for (usize i = 0; g && dock && i < dock->tabs.len; i++)
            if (dock->tabs.items[i]->grid == g)
                return grid_state_text(app, dock->tabs.items[i], arena);
        return S("");
    }
    return S("");
}
