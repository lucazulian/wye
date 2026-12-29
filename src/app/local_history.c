// Local history: revisions of the project's files recorded as they are saved, opened and changed
// on disk, labels at moments of the project, browsing and restoring them, bringing back a
// deleted file, and undo kept across restarts. The store is workspace/local_history, the kept
// undo text/undo_file; this file decides when to record and shows the lists.
#include "app/app.h"

#include "text/undo_file.h"
#include "workspace/local_history.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct LocalHist {
    char *dir;  // <data>/history/<hash of the root>; NULL without a project
    char *root; // the project's root, with links resolved: paths are made relative to it
    // What the open list shows: the file, its revisions and labels, newest first.
    Arena *arena;
    char rel[PATH_MAX];
    LhistEntry *entries;
    u32 count;
    u32 chosen; // the revision a question is about
    LhistDeleted *deleted;
    u32 deleted_count;
};

static i64 wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (i64)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const LocalHistorySettings *limits(App *app) {
    return &app->settings.local_history;
}

// The path of a file of the project relative to its root; false for one outside it.
static bool relative(App *app, Arena *arena, const char *abs, Str *rel) {
    struct LocalHist *h = app->lhist;
    if (!h || !h->dir || !abs) return false;
    Str path = str_from_cstr(abs), root = str_from_cstr(h->root);
    char real[PATH_MAX];
    if (!str_starts_with(path, root) && realpath(abs, real))
        path = str_dup(arena, str_from_cstr(real));
    if (!str_starts_with(path, root) || path.len <= root.len + 1 || path.ptr[root.len] != '/')
        return false;
    *rel = str_sub(path, root.len + 1, path.len);
    return lhist_path_ok(*rel);
}

// --- recording, on the thread pool ---------------------------------------------------------

typedef struct RecordJob {
    char *dir;
    char *rel;
    char *abs;   // read when the job runs; NULL when `content` is given
    Str content; // owned
    i64 time_ms;
    char label[LHIST_LABEL_MAX + 1];
} RecordJob;

static void record_work(void *arg) {
    RecordJob *j = arg;
    ArenaMark scratch = scratch_begin(NULL);
    Str content = j->content;
    FileInfo info = j->abs ? os_file_info(j->abs) : (FileInfo){0};
    bool ok = !j->abs || (info.exists && !info.is_dir && info.size <= LHIST_MAX_FILE_BYTES &&
                          os_read_file(scratch.arena, j->abs, &content));
    if (ok)
        lhist_record(str_from_cstr(j->dir), str_from_cstr(j->rel), content, j->time_ms,
                     str_from_cstr(j->label));
    scratch_end(scratch);
    free(j->dir);
    free(j->rel);
    free(j->abs);
    free((void *)j->content.ptr);
    free(j);
}

// Records the file as it is on disk now, or `content` when given, off the main thread.
static void record(App *app, const char *abs, const Str *content, const char *label) {
    if (!limits(app)->enabled || !app->pool) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str rel;
    if (relative(app, scratch.arena, abs, &rel)) {
        RecordJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->dir = strdup(app->lhist->dir);
        j->rel = strdup(str_cstr(scratch.arena, rel));
        if (content) {
            char *copy = malloc(content->len + 1);
            ASSERT(copy);
            memcpy(copy, content->ptr, content->len);
            j->content = (Str){copy, content->len};
        } else {
            j->abs = strdup(abs);
        }
        j->time_ms = wall_ms();
        snprintf(j->label, sizeof j->label, "%s", label);
        pool_submit_named(app->pool, "History", record_work, j);
    }
    scratch_end(scratch);
}

void localhist_record(App *app, OpenDoc *od, const char *label) {
    if (od && od->path && !od->title && !preview_is_binary(od->path))
        record(app, od->path, NULL, label);
}

void localhist_trashing(App *app, const char *abs) {
    FileInfo info = os_file_info(abs);
    if (!info.exists || info.is_dir || info.size > LHIST_MAX_FILE_BYTES) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str content;
    if (os_read_file(scratch.arena, abs, &content))
        record(app, abs, &content, "Moved to the Trash");
    scratch_end(scratch);
}

typedef struct LabelJob {
    char *dir;
    i64 time_ms;
    char label[LHIST_LABEL_MAX + 1];
} LabelJob;

static void label_work(void *arg) {
    LabelJob *j = arg;
    lhist_label(str_from_cstr(j->dir), str_from_cstr(j->label), j->time_ms);
    free(j->dir);
    free(j);
}

void localhist_label(App *app, const char *label) {
    if (!app->lhist || !app->lhist->dir || !limits(app)->enabled || !app->pool) return;
    LabelJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->dir = strdup(app->lhist->dir);
    j->time_ms = wall_ms();
    snprintf(j->label, sizeof j->label, "%s", label);
    pool_submit_named(app->pool, "History", label_work, j);
}

typedef struct PruneJob {
    char *dir;
    i64 now_ms;
    LhistLimits limits;
} PruneJob;

static void prune_work(void *arg) {
    PruneJob *j = arg;
    LhistPruned pruned;
    lhist_prune(str_from_cstr(j->dir), j->now_ms, &j->limits, &pruned);
    free(j->dir);
    free(j);
}

void localhist_init(App *app) {
    struct LocalHist *h = calloc(1, sizeof *h);
    ASSERT(h);
    app->lhist = h;
    h->arena = arena_new(0);
    if (app->no_project) return;
    ArenaMark scratch = scratch_begin(NULL);
    char real[PATH_MAX];
    h->root = strdup(realpath(app->root, real) ? real : app->root);
    h->dir = strdup(str_cstr(scratch.arena, lhist_dir(scratch.arena, config_data_dir(scratch.arena),
                                                      str_from_cstr(h->root))));
    scratch_end(scratch);
    // What is past the limits goes once per start, in the background.
    if (app->pool) {
        PruneJob *j = calloc(1, sizeof *j);
        ASSERT(j);
        j->dir = strdup(h->dir);
        j->now_ms = wall_ms();
        j->limits.max_age_ms = (i64)limits(app)->max_age_days * 24 * 3600 * 1000;
        j->limits.max_bytes = (u64)limits(app)->max_size_mb * MB(1);
        pool_submit_named(app->pool, "History", prune_work, j);
    }
}

void localhist_shutdown(App *app) {
    struct LocalHist *h = app->lhist;
    if (!h) return;
    arena_free(h->arena);
    free(h->dir);
    free(h->root);
    free(h);
    app->lhist = NULL;
}

// --- undo kept across restarts --------------------------------------------------------------

// Makes a folder and those above it; path is changed while it runs.
static bool make_dirs(char *path) {
    for (char *s = path + 1; *s; s++) {
        if (*s != '/') continue;
        *s = 0;
        bool ok = os_make_dir(path);
        *s = '/';
        if (!ok) return false;
    }
    return os_make_dir(path);
}

static char *undo_file(App *app, Arena *arena, const char *abs) {
    Str rel;
    if (!relative(app, arena, abs, &rel)) return NULL;
    return str_cstr(arena, lhist_undo_path(arena, str_from_cstr(app->lhist->dir), rel));
}

void localhist_restore_undo(App *app, Document *doc) {
    if (!limits(app)->keep_undo || !doc || !doc->path) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = undo_file(app, scratch.arena, doc->path);
    Str data;
    if (path && os_read_file(scratch.arena, path, &data) &&
        !undo_file_restore(doc, (const u8 *)data.ptr, data.len))
        os_remove_file(path); // kept for a text the file no longer has
    scratch_end(scratch);
}

bool localhist_restore_unsaved(App *app, Document *doc, Str text) {
    if (!limits(app)->keep_undo || !doc->path) return false;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = undo_file(app, scratch.arena, doc->path);
    Str data;
    Buffer *buf = NULL;
    if (path && os_read_file(scratch.arena, path, &data))
        buf = undo_file_decode(buf_replica(doc->buf), (const u8 *)data.ptr, data.len, text);
    scratch_end(scratch);
    // The document keeps the version it was read at, which is what says it has changes: a
    // history with no edit in it would leave it looking saved.
    if (buf && version_eq(&doc->saved_version, buf_edit_version(buf))) {
        buf_free(buf);
        buf = NULL;
    }
    if (!buf) return false;
    buf_free(doc->buf);
    doc->buf = buf;
    return true;
}

void localhist_doc_dropped(App *app, OpenDoc *od) {
    Document *doc = od->doc;
    if (!limits(app)->keep_undo || !doc || !od->path || od->title || od->shared_name ||
        preview_is_binary(od->path))
        return;
    Buffer *b = doc->buf;
    if (!buf_can_undo(b) && !buf_can_redo(b)) return;
    // Unsaved changes were thrown away: whatever was kept before still matches the disk.
    // Unless the workspace shuts down with their text kept (hot exit): then its undo is
    // kept beside it, for the text as it is.
    bool unsaved = doc_is_dirty(doc) || doc_disk_state(doc) != DISK_UNCHANGED;
    if (unsaved && !hot_exit_kept_at_exit(app, od)) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = undo_file(app, scratch.arena, od->path);
    if (path) {
        ByteBuf out = {0};
        undo_file_encode(b, &out);
        // Written here and now: the file may be opened again at once (a restart), before any
        // job of the pool would have run.
        if (out.len > (usize)limits(app)->undo_max_kb * 1024)
            os_remove_file(path); // too long a history to keep
        else if (make_dirs(
                     str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/undo", app->lhist->dir))))
            wye_keep(app->wye, path, (Str){(const char *)out.items, out.len});
        array_free(&out);
    }
    scratch_end(scratch);
}

// --- browsing and restoring -----------------------------------------------------------------

static void when(i64 ms, char *out, usize cap) {
    time_t t = (time_t)(ms / 1000);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, cap, "%Y-%m-%d %H:%M:%S", &tm);
}

// The revision an entry of the list stands for: itself, or for a label the revision the file
// had at that moment, which is the next one down the list. -1 when there is none.
static i32 revision_at(const struct LocalHist *h, u32 i) {
    for (; i < h->count; i++)
        if (h->entries[i].sha[0]) return (i32)i;
    return -1;
}

static char *abs_of(App *app, Arena *arena, const char *rel) {
    return str_cstr(arena, str_fmt(arena, "%s/%s", app->lhist->root, rel));
}

// A revision's contents as a document holds text. False when they are missing or damaged.
static bool revision_text(App *app, Arena *arena, const char *sha, Str *out) {
    Str raw;
    if (!lhist_read(arena, str_from_cstr(app->lhist->dir), sha, &raw)) {
        app_set_status(app, "local history: that revision is missing or damaged");
        return false;
    }
    *out = app_decode_like(app, arena, raw, NULL);
    return true;
}

// What the file holds now: its open document, else the disk.
static Str current_text(App *app, Arena *arena, const char *abs) {
    OpenDoc *od = app_find_doc(app, abs);
    if (od) return rope_to_str(buf_text(od->doc->buf), arena);
    Str raw;
    return os_read_file(arena, abs, &raw) ? app_decode_like(app, arena, raw, NULL) : S("");
}

// The revision at the left, the file as it is now (its unsaved changes included) at the right.
static void compare(App *app, const LhistEntry *e) {
    struct LocalHist *h = app->lhist;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str old;
    if (revision_text(app, a, e->sha, &old)) {
        char at[32];
        when(e->time_ms, at, sizeof at);
        Str now = current_text(app, a, abs_of(app, a, h->rel));
        OpenDoc *od = app_load_light(app, abs_of(app, a, h->rel));
        if (str_eq(old, now)) {
            app_set_status(app, "the revision of %s is the text the file has now", at);
        } else if (!od) {
            app_set_status(app, "local history: %s cannot be read", h->rel);
        } else {
            char *title = str_cstr(a, str_fmt(a, "%s (local history, %s)", h->rel, at));
            compare_with_text(app, old, title, od);
        }
        if (od && !od->views && !od->refs) app_drop_doc(app, od);
    }
    scratch_end(scratch);
}

static void restore(App *app, const LhistEntry *e) {
    struct LocalHist *h = app->lhist;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str text;
    char at[32];
    when(e->time_ms, at, sizeof at);
    Tab *t =
        revision_text(app, a, e->sha, &text) ? app_open_path(app, abs_of(app, a, h->rel)) : NULL;
    if (t && t->kind == TAB_TEXT) {
        buf_merge_next_transaction(t->od->doc->buf, false);
        doc_set_text(t->od->doc, text);
        app_set_status(app, "restored %s as of %s (undo takes it back)", h->rel, at);
        app->dirty = true;
    }
    scratch_end(scratch);
}

static void revision_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct LocalHist *h = app->lhist;
    if (!h || h->chosen >= h->count) return;
    const LhistEntry *e = &h->entries[h->chosen];
    if (item->ref == 0) compare(app, e);
    if (item->ref == 1) restore(app, e);
}

static void history_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct LocalHist *h = app->lhist;
    i32 at = h && item->ref < h->count ? revision_at(h, item->ref) : -1;
    if (at < 0) {
        app_set_status(app, "the file has no revision before that label");
        return;
    }
    h->chosen = (u32)at;
    static const char *const choices[] = {"Compare with the current text", "Restore this revision",
                                          "Cancel"};
    char stamp[32], title[160];
    when(h->entries[at].time_ms, stamp, sizeof stamp);
    snprintf(title, sizeof title, "%.100s as of %s", h->rel, stamp);
    app_ask(app, title, choices, 3, revision_answer);
}

// The file the history is asked about: the file tree's selection or the active tab's file.
static bool target(App *app, Arena *arena, Str *rel) {
    Str abs;
    bool is_dir, is_root;
    return files_target(app, arena, &abs, &is_dir, &is_root) && !is_dir &&
           relative(app, arena, str_cstr(arena, abs), rel);
}

static void show_history(App *app) {
    struct LocalHist *h = app->lhist;
    ArenaMark scratch = scratch_begin(NULL);
    Str rel;
    if (!target(app, scratch.arena, &rel)) {
        app_set_status(app, "local history: no file of the project is chosen");
        scratch_end(scratch);
        return;
    }
    snprintf(h->rel, sizeof h->rel, "%.*s", STR_ARG(rel));
    scratch_end(scratch);
    arena_clear(h->arena);
    h->deleted_count = 0;
    h->count = lhist_list(h->arena, str_from_cstr(h->dir), str_from_cstr(h->rel), &h->entries);
    if (h->count == 0) {
        app_set_status(app, "no local history of %s yet", h->rel);
        return;
    }
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < h->count; i++) {
        const LhistEntry *e = &h->entries[i];
        PickItem item = {.ref = i};
        char stamp[32];
        when(e->time_ms, stamp, sizeof stamp);
        if (e->sha[0]) {
            Str label = e->label.len ? e->label : S("Revision");
            snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(label));
            snprintf(item.detail, sizeof item.detail, "%s, %llu bytes", stamp,
                     (unsigned long long)e->size);
        } else {
            snprintf(item.label, sizeof item.label, "Label: %.*s", STR_ARG(e->label));
            snprintf(item.detail, sizeof item.detail, "%s", stamp);
        }
        array_push(&app->win->picker.all, item);
    }
    char title[160];
    snprintf(title, sizeof title, "Local history of %.120s", h->rel);
    picker_open_list(app, title, history_chosen);
}

// Writes a file and the folders above it.
static bool write_new(Arena *arena, const char *abs, Str content) {
    char *dir = str_cstr(arena, str_from_cstr(abs));
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    return (!slash || make_dirs(dir)) && os_write_file(abs, content);
}

static void deleted_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct LocalHist *h = app->lhist;
    if (!h || item->ref >= h->deleted_count) return;
    const LhistDeleted *d = &h->deleted[item->ref];
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *rel = str_cstr(a, d->rel);
    char *abs = abs_of(app, a, rel);
    Str content;
    if (os_file_info(abs).exists) {
        app_set_status(app, "%s is there again", rel);
    } else if (!lhist_read(a, str_from_cstr(h->dir), d->sha, &content)) {
        app_set_status(app, "local history: the last revision of %s is missing or damaged", rel);
    } else if (!write_new(a, abs, content)) {
        app_set_status(app, "cannot write %s: %s", rel, strerror(errno));
    } else {
        app_rescan(app);
        app_open_path(app, abs);
        app_set_status(app, "brought back %s", rel);
    }
    scratch_end(scratch);
}

static void show_deleted(App *app) {
    struct LocalHist *h = app->lhist;
    arena_clear(h->arena);
    h->count = 0;
    h->deleted_count =
        lhist_deleted(h->arena, str_from_cstr(h->dir), str_from_cstr(h->root), &h->deleted);
    if (h->deleted_count == 0) {
        app_set_status(app, "the local history has no file that is not in the project");
        return;
    }
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < h->deleted_count; i++) {
        PickItem item = {.ref = i};
        char stamp[32];
        when(h->deleted[i].time_ms, stamp, sizeof stamp);
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(h->deleted[i].rel));
        snprintf(item.detail, sizeof item.detail, "last kept %s", stamp);
        array_push(&app->win->picker.all, item);
    }
    picker_open_list(app, "Restore a deleted file...", deleted_chosen);
}

static void label_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    text = str_trim(text);
    if (!text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    localhist_label(app, str_cstr(scratch.arena, text));
    app_set_status(app, "local history: label \"%.*s\" put", STR_ARG(text));
    scratch_end(scratch);
}

bool localhist_enabled(App *app, const char *action) {
    struct LocalHist *h = app->lhist;
    if (!h || !h->dir || !limits(app)->enabled) return false;
    if (strcmp(action, "local-history") != 0) return true;
    ArenaMark scratch = scratch_begin(NULL);
    Str rel;
    bool ok = target(app, scratch.arena, &rel);
    scratch_end(scratch);
    return ok;
}

void act_local_history(App *app, int what, int b) {
    UNUSED(b);
    if (!app->lhist || !app->lhist->dir) {
        app_set_status(app, "local history needs a project folder");
        return;
    }
    if (!limits(app)->enabled) {
        app_set_status(app, "local history is off (\"local_history\": {\"enabled\": false})");
        return;
    }
    if (what == LOCALHIST_SHOW) show_history(app);
    if (what == LOCALHIST_DELETED) show_deleted(app);
    if (what == LOCALHIST_LABEL)
        picker_open(app, PICK_INPUT, "Label for this moment of the project", label_answer);
}
