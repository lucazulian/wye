// hot exit: quitting asks nothing, and the next start has the unsaved changes back.
//
// While a file has unsaved changes, or an untitled tab holds text, that text is kept in a
// folder beside the project's session (workspace/hot_exit.h says how). It is written on the
// thread pool a moment after an edit, from a snapshot of the buffer, so that a crash loses a
// few seconds at most; and once more, at once, when the workspace shuts down. A write on the
// pool goes to a file of its own, which the main thread renames over the kept text only when
// the write is still the document's latest (keep_done): one that ends late, for a tab closed
// and opened again, cannot replace or remove the newer text. A kept text goes
// when its file is saved or its tab is closed. At the next start a file that is opened takes
// its kept text back, and whatever is still kept after the session's tabs gets a tab too.
//
// A text is only brought back where a session is (not with --no-session, nor with
// "restore_session" off): elsewhere nothing is kept, and leaving asks as it always did.
#include "app.h"

#include "workspace/hot_exit.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A text is written this long after the first edit it does not have yet.
#define HOT_EXIT_DELAY_NS 2000000000ull

bool hot_exit_restores(const App *app) {
    return app->settings.restore_session && !app->opt.no_session;
}

static bool hot_exit_on(const App *app) {
    return app->settings.hot_exit && hot_exit_restores(app);
}

static Str kept_dir(const App *app, Arena *arena) {
    return hot_exit_dir(arena, config_session_path(arena, str_from_cstr(app->root)));
}

Str hot_exit_folder(const App *app, Arena *arena) {
    return kept_dir(app, arena);
}

// What can be kept of a document that needs saving: a text of this Wye, all of it in memory,
// short enough, under a path that can be written down.
static bool can_keep(const App *app, const OpenDoc *od) {
    if (od->load || od->hex || app->peer.od == od) return false; // a hex tab's bytes are not text
    return hot_exit_can_keep(od->path ? str_from_cstr(od->path) : S(""), buf_len(od->doc->buf));
}

// Whether the document's text is to be on disk: it has unsaved changes that can be kept.
static bool wanted(const App *app, const OpenDoc *od) {
    return hot_exit_on(app) && app_needs_saving(od) && can_keep(app, od);
}

bool hot_exit_keeps(const App *app, const OpenDoc *od) {
    return wanted(app, od) && !od->hot_exit_failed;
}

// The name the document's text is kept under; empty for an untitled tab with no number yet.
static Str kept_name(const OpenDoc *od, Arena *arena) {
    if (od->path) return hot_exit_file_name(arena, str_from_cstr(od->path));
    return od->hot_exit_id ? hot_exit_untitled_name(arena, od->hot_exit_id) : S("");
}

static OpenDoc *doc_kept_as(const App *app, Str name) {
    ArenaMark scratch = scratch_begin(NULL);
    OpenDoc *found = NULL;
    for (usize i = 0; i < app->docs.len && !found; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->title && str_eq(kept_name(od, scratch.arena), name)) found = od;
    }
    scratch_end(scratch);
    return found;
}

// An untitled tab is numbered when its text is first kept. False when every number is taken.
static bool number_untitled(App *app, OpenDoc *od) {
    if (od->path || od->hot_exit_id) return true;
    ArenaMark scratch = scratch_begin(NULL);
    Array(u32) taken = {0};
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->hot_exit_id) array_push(&taken, app->docs.items[i]->hot_exit_id);
    od->hot_exit_id = hot_exit_free_id(kept_dir(app, scratch.arena), taken.items, (u32)taken.len);
    array_free(&taken);
    scratch_end(scratch);
    return od->hot_exit_id != 0;
}

// The language chosen by hand for an untitled tab, whose name says nothing. A file is given
// its language by its name when it comes back.
static const Language *chosen_language(const OpenDoc *od) {
    return !od->path && od->language_chosen ? od->language : NULL;
}

// The header of the document's kept text; the text itself is the caller's to give.
static HotExitBackup backup_of(const OpenDoc *od) {
    const Document *doc = od->doc;
    return (HotExitBackup){.path = od->path ? str_from_cstr(od->path) : S(""),
                           .language =
                               chosen_language(od) ? language_name(chosen_language(od)) : S(""),
                           .encoding = doc->encoding,
                           .bom = doc->has_bom,
                           .on_disk = doc->on_disk,
                           .disk_size = doc->disk_size,
                           .disk_mtime_ns = doc->disk_mtime_ns};
}

static bool up_to_date(const OpenDoc *od) {
    return od->hot_exit_kept && od->hot_exit_edits == buf_text_edit_count(od->doc->buf) &&
           od->hot_exit_language == chosen_language(od) &&
           od->hot_exit_encoding == od->doc->encoding && od->hot_exit_bom == od->doc->has_bom;
}

// The kept text now says what the document held after `edits` edits, with this language and
// the encoding of `header`.
static void written(OpenDoc *od, usize edits, const Language *language,
                    const HotExitBackup *header) {
    od->hot_exit_kept = true;
    od->hot_exit_failed = false;
    od->hot_exit_edits = edits;
    od->hot_exit_language = language;
    od->hot_exit_encoding = header->encoding;
    od->hot_exit_bom = header->bom;
}

// The document is written in the encoding its kept text names, which the bytes on disk, or
// none for an untitled tab, could not tell.
static void take_encoding(Document *doc, const HotExitBackup *b) {
    if (doc->encoding != b->encoding || doc->has_bom != b->bom)
        doc_set_encoding(doc, b->encoding, b->bom);
}

void hot_exit_forget(App *app, OpenDoc *od) {
    ArenaMark scratch = scratch_begin(NULL);
    Str name = kept_name(od, scratch.arena);
    if (name.len && od->hot_exit_kept) hot_exit_remove(kept_dir(app, scratch.arena), name);
    scratch_end(scratch);
    // A write under way (hot_exit_job) ends by itself: it finds the document saved, or
    // under another name, and drops what it wrote without publishing it.
    od->hot_exit_kept = od->hot_exit_failed = false;
    od->hot_exit_due_ns = 0;
    od->hot_exit_id = 0;
}

void hot_exit_doc_dropped(App *app, OpenDoc *od) {
    if (!app->hot_exit.closing) hot_exit_forget(app, od);
}

bool hot_exit_kept_at_exit(const App *app, const OpenDoc *od) {
    return app->hot_exit.closing && od->hot_exit_kept;
}

// --- writing, on the thread pool -----------------------------------------------------------

// A text that could not be written is not counted as kept: leaving asks about its document,
// as without hot exit. It is tried again like any other, and counts again once written.
static void not_written(App *app, OpenDoc *od) {
    if (!od->hot_exit_failed)
        app_set_status(app, "unsaved changes cannot be kept for the next start: no file could be "
                            "written beside the session");
    od->hot_exit_failed = true;
}

typedef struct KeepJob {
    App *app;
    OpenDoc *od; // compared, never read: the document may be gone when the job ends
    u64 serial;
    usize edits;
    const Language *language;
    BufferSnapshot snap;
    char *dir, *name, *path, *language_name;
    HotExitBackup header;
    bool ok;
} KeepJob;

static char *dup_str(Str s) {
    char *p = malloc(s.len + 1);
    ASSERT(p);
    if (s.len) memcpy(p, s.ptr, s.len);
    p[s.len] = 0;
    return p;
}

// The write is published only when it is still the document's latest: the document is open,
// this is the write it waits for (its serial, which no other document's write has), it still
// wants its text kept, under the same name. Otherwise the document was saved, closed or renamed
// meanwhile, and the write is dropped: it never touched the text kept under that name, which
// may be another document's by now.
static void keep_done(void *arg) {
    KeepJob *j = arg;
    App *app = j->app;
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = str_from_cstr(j->dir), name = str_from_cstr(j->name);
    OpenDoc *od = NULL;
    for (usize i = 0; i < app->docs.len && !od; i++)
        if (app->docs.items[i] == j->od && j->od->hot_exit_job == j->serial) od = j->od;
    if (od) od->hot_exit_job = 0;
    bool still = od && wanted(app, od) && str_eq(kept_name(od, scratch.arena), name);
    if (still && j->ok && hot_exit_publish(dir, name, j->serial)) {
        bool first = !od->hot_exit_kept;
        written(od, j->edits, j->language, &j->header);
        // A tab the session did not list yet is listed, to come back where it is.
        if (first) app_save_session(app);
    } else {
        hot_exit_discard(dir, name, j->serial);
        if (still) not_written(app, od);
    }
    scratch_end(scratch);
    snapshot_free(&j->snap);
    free(j->dir);
    free(j->name);
    free(j->path);
    free(j->language_name);
    free(j);
}

static void keep_write(KeepJob *j) {
    ArenaMark scratch = scratch_begin(NULL);
    j->header.text = rope_to_str(&j->snap.text, scratch.arena);
    j->ok = hot_exit_prepare(str_from_cstr(j->dir), str_from_cstr(j->name), j->serial, &j->header);
    scratch_end(scratch);
}

static void keep_work(void *arg) {
    KeepJob *j = arg;
    keep_write(j);
    pool_post_main(j->app->pool, keep_done, j);
}

static void release_held(App *app) {
    usize n = app->hot_exit.held.len;
    KeepJob **held = app->hot_exit.held.items;
    for (usize i = n; i-- > 0;) keep_write(held[i]);
    for (usize i = 0; i < n; i++) keep_done(held[i]);
    array_free(&app->hot_exit.held);
}

void hot_exit_hold(App *app, bool on) {
    app->hot_exit.hold = on;
    if (!on) release_held(app);
}

static void keep_later(App *app, OpenDoc *od) {
    if (!number_untitled(app, od)) {
        not_written(app, od);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    KeepJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->od = od;
    j->serial = od->hot_exit_job = ++app->hot_exit.jobs;
    j->edits = buf_text_edit_count(od->doc->buf);
    j->language = chosen_language(od);
    j->snap = buf_snapshot(od->doc->buf);
    j->dir = dup_str(kept_dir(app, scratch.arena));
    j->name = dup_str(kept_name(od, scratch.arena));
    j->header = backup_of(od);
    j->path = dup_str(j->header.path);
    j->language_name = dup_str(j->header.language);
    j->header.path = str_from_cstr(j->path);
    j->header.language = str_from_cstr(j->language_name);
    scratch_end(scratch);
    if (app->hot_exit.hold)
        array_push(&app->hot_exit.held, j);
    else
        pool_submit_named(app->pool, "hot exit", keep_work, j);
}

static void keep_now(App *app, OpenDoc *od) {
    if (!number_untitled(app, od)) {
        not_written(app, od);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    HotExitBackup b = backup_of(od);
    b.text = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    if (hot_exit_write(kept_dir(app, scratch.arena), kept_name(od, scratch.arena), &b))
        written(od, buf_text_edit_count(od->doc->buf), chosen_language(od), &b);
    else
        not_written(app, od);
    scratch_end(scratch);
}

void hot_exit_tick(App *app) {
    if (app->hot_exit.note[0]) {
        app_set_status(app, "%s", app->hot_exit.note);
        app->hot_exit.note[0] = 0;
    }
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!wanted(app, od)) {
            // Saved, or no longer to be kept: what is on disk for it goes.
            if (od->hot_exit_kept || od->hot_exit_failed || od->hot_exit_due_ns)
                hot_exit_forget(app, od);
            continue;
        }
        if (od->hot_exit_job || up_to_date(od)) continue;
        if (!od->hot_exit_due_ns) {
            od->hot_exit_due_ns = app->now_ns + HOT_EXIT_DELAY_NS;
        } else if (app->now_ns >= od->hot_exit_due_ns) {
            od->hot_exit_due_ns = 0;
            keep_later(app, od);
        }
    }
}

void hot_exit_flush(App *app) {
    release_held(app);
    bool stale = false;
    for (usize i = 0; i < app->docs.len && !stale; i++) {
        const OpenDoc *od = app->docs.items[i];
        stale = od->hot_exit_job || (wanted(app, od) != od->hot_exit_kept) ||
                (od->hot_exit_kept && !up_to_date(od));
    }
    if (!stale) return;
    // The writes under way end first, so that none lands after what is written here.
    pool_wait_idle(app->pool);
    pool_run_main(app->pool);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!wanted(app, od)) {
            if (od->hot_exit_kept) hot_exit_forget(app, od);
        } else if (!up_to_date(od)) {
            keep_now(app, od);
        }
    }
}

void hot_exit_closing(App *app) {
    hot_exit_flush(app);
    app->hot_exit.closing = true;
}

// --- bringing texts back -------------------------------------------------------------------

static void note(App *app, const char *fmt, ...) WYE_PRINTF(2, 3);
static void note(App *app, const char *fmt, ...) {
    // The first thing that went wrong is the one said: the others are in the same folder.
    if (app->hot_exit.note[0]) return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(app->hot_exit.note, sizeof app->hot_exit.note, fmt, args);
    va_end(args);
}

// A kept text that cannot be read is moved aside, for a person to look at, and noted.
static void set_aside(App *app, Arena *arena, Str name, Str what) {
    Str aside = hot_exit_set_aside(arena, kept_dir(app, arena), name);
    if (aside.len)
        note(app, "the unsaved text of %.*s could not be read: it is kept as %.*s", STR_ARG(what),
             STR_ARG(aside));
    else
        note(app, "the unsaved text of %.*s could not be read", STR_ARG(what));
}

// Reads the text kept as `name`, which must be the text of `path` (empty: an untitled tab).
static bool read_kept(App *app, Arena *arena, Str name, Str path, HotExitBackup *out) {
    HotExitRead got = hot_exit_read(arena, kept_dir(app, arena), name, out);
    if (got == HOT_EXIT_MISSING) return false;
    if (got == HOT_EXIT_OK && str_eq(out->path, path)) {
        out->text = text_normalize_newlines(arena, out->text);
        return true;
    }
    set_aside(app, arena, name, path.len ? path : S("an untitled tab"));
    return false;
}

bool hot_exit_has(const App *app, const char *abs) {
    if (!hot_exit_restores(app)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str file = str_fmt(scratch.arena, "%.*s/%.*s", STR_ARG(kept_dir(app, scratch.arena)),
                       STR_ARG(hot_exit_file_name(scratch.arena, str_from_cstr(abs))));
    bool has = os_file_info(str_cstr(scratch.arena, file)).exists;
    scratch_end(scratch);
    return has;
}

// The document takes what was known of the disk when the text was kept: a file that changed
// since then is found changed, one that is gone is found deleted, by whoever looks next.
static void take_disk(Document *doc, const HotExitBackup *b) {
    doc->on_disk = b->on_disk;
    doc->disk_size = b->disk_size;
    doc->disk_mtime_ns = b->disk_mtime_ns;
}

// With "hot_exit" off a text found on disk still comes back, once: the file is removed, and
// leaving asks about the changes as it does about any.
static void adopted_or_removed(App *app, OpenDoc *od) {
    HotExitBackup header = backup_of(od);
    written(od, buf_text_edit_count(od->doc->buf), chosen_language(od), &header);
    if (!hot_exit_on(app)) hot_exit_forget(app, od);
}

bool hot_exit_doc_opened(App *app, Document *doc, const char *abs) {
    if (!hot_exit_restores(app)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str path = str_from_cstr(abs), name = hot_exit_file_name(scratch.arena, path);
    HotExitBackup b;
    bool restored = false;
    if (read_kept(app, scratch.arena, name, path, &b)) {
        Str now = rope_to_str(buf_text(doc->buf), scratch.arena);
        if (str_eq(now, b.text) && doc->on_disk) {
            // The file has caught up with the text: there is nothing unsaved to bring back.
            hot_exit_remove(kept_dir(app, scratch.arena), name);
        } else {
            // With its undo when that was kept too; else as one edit of the file's text.
            if (!localhist_restore_unsaved(app, doc, b.text)) doc_set_text(doc, b.text);
            take_disk(doc, &b);
            take_encoding(doc, &b);
            restored = true;
        }
    }
    scratch_end(scratch);
    return restored;
}

void hot_exit_adopted(OpenDoc *od) {
    adopted_or_removed(od->app, od);
}

void hot_exit_doc_loaded(App *app, OpenDoc *od) {
    if (!od->path || !hot_exit_restores(app)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str path = str_from_cstr(od->path);
    HotExitBackup b;
    if (read_kept(app, scratch.arena, hot_exit_file_name(scratch.arena, path), path, &b)) {
        doc_set_text(od->doc, b.text);
        take_encoding(od->doc, &b);
        if (doc_is_dirty(od->doc)) take_disk(od->doc, &b);
        adopted_or_removed(app, od);
    }
    scratch_end(scratch);
}

Tab *hot_exit_open_untitled(App *app, u32 id) {
    if (!hot_exit_restores(app)) return NULL;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->path && !od->title && od->hot_exit_id == id) return app_show_doc(app, od);
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str name = hot_exit_untitled_name(scratch.arena, id);
    HotExitBackup b;
    Tab *t = NULL;
    if (read_kept(app, scratch.arena, name, S(""), &b)) {
        t = app_new_untitled(app, b.text);
        t->od->hot_exit_id = id;
        if (b.language.len) app_set_language(app, t->od, str_cstr(scratch.arena, b.language));
        take_encoding(t->od->doc, &b);
        adopted_or_removed(app, t->od);
    } else {
        note(app, "the text of an untitled tab was not found: it does not come back");
    }
    scratch_end(scratch);
    return t;
}

void hot_exit_restore(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = kept_dir(app, scratch.arena);
    hot_exit_clear_pending(dir); // writes a crash stopped before they were published
    if (!hot_exit_restores(app)) {
        scratch_end(scratch);
        return;
    }
    Str *names;
    u32 count = hot_exit_list(scratch.arena, dir, &names);
    Tab *front = app_active_tab(app); // the session's: it stays in front
    for (u32 i = 0; i < count; i++) {
        if (doc_kept_as(app, names[i])) continue; // came back with its tab
        u32 id = hot_exit_untitled_id(names[i]);
        HotExitBackup b;
        if (id)
            hot_exit_open_untitled(app, id);
        else if (hot_exit_read(scratch.arena, dir, names[i], &b) == HOT_EXIT_OK && b.path.len &&
                 str_eq(hot_exit_file_name(scratch.arena, b.path), names[i]))
            app_open_path(app, str_cstr(scratch.arena, b.path)); // see hot_exit_doc_opened
        else
            set_aside(app, scratch.arena, names[i], S("a file"));
    }
    if (front) app_reveal_tab(app, front);
    scratch_end(scratch);
}

static int compare_shown(const void *a, const void *b) {
    return str_cmp(*(const Str *)a, *(const Str *)b);
}

Str hot_exit_state_text(App *app, Arena *arena) {
    Str *names;
    u32 count = hot_exit_list(arena, kept_dir(app, arena), &names);
    for (u32 i = 0; i < count; i++) {
        // A file's name is a digest: its document's path instead, as its tab shows it.
        const OpenDoc *od = doc_kept_as(app, names[i]);
        u32 id = hot_exit_untitled_id(names[i]);
        if (id) names[i] = str_fmt(arena, "untitled %u", id);
        if (od && od->path) names[i] = app_display_path(app, od, arena);
    }
    if (count) qsort(names, count, sizeof *names, compare_shown);
    Str out = S("");
    for (u32 i = 0; i < count; i++)
        out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out), i ? ", " : "", STR_ARG(names[i]));
    return out;
}
