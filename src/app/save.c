// Saving: Save, Save As and Save All, the questions they ask, and the write itself, which
// format on save, autosave and closing a tab also end in.
#include "app/app.h"
#include "platform/os.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Why the document cannot be written as text, said in the status bar; false when it can. A
// file that is only shown (an image, a PDF, a workbook, a binary model: od->binary) has an
// empty document, and a file still loading has only part of its text: either would be written
// over the file.
static bool refuse_unsavable(App *app, const OpenDoc *od) {
    if (od->binary) {
        app_set_status(app, "%s cannot be edited",
                       preview_is_image(od->path)    ? "images"
                       : sheet_is_workbook(od->path) ? "spreadsheets"
                                                     : "binary STL files");
        return true;
    }
    if (od->load) {
        app_set_status(app, "still loading: the file can be saved once it is in");
        return true;
    }
    return false;
}

// A save waiting for the formatter is dropped: the write being made replaces it.
static void drop_waiting_format(OpenDoc *od) {
    lsp_cancel(od->lsp, od->format_request);
    od->format_request = od->format_deadline_ns = 0;
}

// What follows a write of the document's file, and only a write that succeeded.
static void saved(App *app, OpenDoc *od) {
    od->conflict = od->missing = false;
    app_set_status_as(app, ANNOUNCE_SAVE, "saved %s", od->path);
    localhist_record(app, od, "Saved");
    lsp_doc_saved(od->lsp);
    git_refresh(app);
    app_config_changed(app, od->path);
    app_rescan(app);
}

bool app_save_now(App *app, OpenDoc *od) {
    if (od->hex) return hex_view_save(app, od);
    if (refuse_unsavable(app, od)) return false;
    drop_waiting_format(od);
    editorconfig_file_format(editorconfig_rules(app, od), od->doc);
    if (app_refuse_unencodable(app, od)) return false;
    // As late as can be: a save that waited for the formatter never writes over what changed
    // on disk meanwhile. Save asks about it; a person who chose to overwrite accepted the file
    // as it was then (doc_accept_disk), not a change after that.
    ASSERT(!od->path || (od->doc->path && !strcmp(od->path, od->doc->path)));
    switch (doc_save_if_unchanged(od->doc)) {
    case DOC_SAVED:
        saved(app, od);
        return true;
    case DOC_SAVE_CHANGED_ON_DISK: {
        od->conflict = true;
        ArenaMark scratch = scratch_begin(NULL);
        Str name = app_display_path(app, od, scratch.arena);
        app_set_status(app,
                       "not saved: %.*s changed on disk since it was read; Save asks what to do",
                       STR_ARG(name));
        scratch_end(scratch);
        return false;
    }
    case DOC_SAVE_FAILED:
        break;
    }
    app_set_status(app, "cannot save: %s", strerror(errno));
    return false;
}

static bool is_markdown(const App *app, const OpenDoc *od) {
    const Language *lang = app_doc_language(app, od);
    return lang && str_eq(language_name(lang), S("markdown"));
}

// An editor showing the document: the active tab's when it does, so its undo has the change.
static Editor *doc_editor(App *app, const OpenDoc *od) {
    Tab *active = app_active_tab(app);
    if (active && active->od == od && active->kind == TAB_TEXT) return active->ed;
    Tab *other = app_doc_tab(app, od, true, false);
    return other ? other->ed : NULL;
}

// remove_trailing_whitespace_on_save and ensure_final_newline_on_save, as an edit that undo
// takes back.
static void whitespace_on_save(App *app, OpenDoc *od) {
    if (od->multi || od->binary) return;
    bool trim = app->settings.remove_trailing_whitespace_on_save;
    bool newline = app->settings.ensure_final_newline_on_save;
    const EditorConfig *ec = editorconfig_rules(app, od);
    editorconfig_file_format(ec, od->doc);
    if (ec->trim_trailing_whitespace >= 0) trim = ec->trim_trailing_whitespace == 1;
    if (ec->insert_final_newline >= 0) newline = ec->insert_final_newline == 1;
    if (!trim && !newline) return;
    Editor *ed = doc_editor(app, od);
    if (!ed) return;
    if (trim) editor_trim_trailing_whitespace(ed, true, is_markdown(app, od));
    if (newline) editor_ensure_final_newline(ed);
}

// With format on save, the file is written when the formatter has answered.
static bool save_doc(App *app, OpenDoc *od) {
    if (refuse_unsavable(app, od)) return false;
    whitespace_on_save(app, od);
    return assist_format_then_save(app, od) || app_save_now(app, od);
}

// --- questions about a save ---------------------------------------------------------
//
// A question is about the document that asked it (AppWindow.asked.save_od, let go with the
// document), whatever tab is in front when it is answered, and about the file as it was when
// it was asked: when that file changed meanwhile, it is asked about again.

static bool same_file_state(FileInfo a, FileInfo b) {
    return a.exists == b.exists && a.size == b.size && a.mtime_ns == b.mtime_ns;
}

static void ask_about_save(App *app, OpenDoc *od, const char *path, const char *title,
                           const char *const *choices, u32 count, PickAccept accept) {
    app->win->asked.save_od = od;
    snprintf(app->win->asked.save_path, sizeof app->win->asked.save_path, "%s", path);
    app->win->asked.save_seen = os_file_info(path);
    app_ask(app, title, choices, count, accept);
}

// The document a save question was about, when the file it named is still as it was; NULL
// otherwise, when `again` has been called to ask once more.
static OpenDoc *answered_save(App *app, void (*again)(App *app, OpenDoc *od)) {
    OpenDoc *od = app->win->asked.save_od;
    app->win->asked.save_od = NULL;
    if (!od) return NULL;
    if (!same_file_state(os_file_info(app->win->asked.save_path), app->win->asked.save_seen)) {
        again(app, od);
        return NULL;
    }
    return od;
}

static void ask_conflict(App *app, OpenDoc *od);

static void conflict_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 2) return;
    OpenDoc *od = answered_save(app, ask_conflict);
    if (!od) return;
    if (item->ref == 0) {
        doc_accept_disk(od->doc);
        save_doc(app, od);
    } else if (item->ref == 1) {
        predict_not_typing(app, od);
        if (doc_reload(od->doc)) {
            od->conflict = false;
            localhist_record(app, od, "Reloaded from disk");
            app_set_status(app, "reloaded from disk (undo brings your changes back)");
        }
    }
}

// The file changed under us: never overwrite silently.
static void ask_conflict(App *app, OpenDoc *od) {
    static const char *const choices[] = {"Overwrite the file on disk",
                                          "Reload from disk, discarding my changes", "Cancel"};
    ask_about_save(app, od, od->path, "The file changed on disk since it was opened", choices, 3,
                   conflict_answer);
}

// Save of a document of a file: a file changed on disk is asked about first.
static void save_file(App *app, OpenDoc *od) {
    if (refuse_unsavable(app, od)) return;
    if (doc_disk_state(od->doc) == DISK_MODIFIED) {
        ask_conflict(app, od);
        return;
    }
    save_doc(app, od);
}

// The new name decides the encoding and line endings, but only a successful write adopts them.
static bool write_as(App *app, OpenDoc *od, const char *abs) {
    Document before = *od->doc;
    if (app->settings.editorconfig) {
        EditorConfig rules;
        editorconfig_resolve(&rules, abs);
        editorconfig_file_format(&rules, od->doc);
    }
    if (!app_refuse_unencodable(app, od)) {
        drop_waiting_format(od);
        if (doc_save(od->doc, abs)) return true;
        app_set_status(app, "cannot save %s: %s", abs, strerror(errno));
    }
    *od->doc = before;
    return false;
}

// Save As takes ownership of `abs`.
static void save_as_write(App *app, OpenDoc *od, char *abs) {
    if (!write_as(app, od, abs)) {
        free(abs);
        return;
    }
    hot_exit_forget(app, od); // while it has the name its text was kept under
    app_doc_set_path(od, abs);
    free(abs);
    // The new name may mean another language.
    app_doc_attach_syntax(app, od);
    app_each_editor_tab(app, app_tab_apply_settings);
    saved(app, od);
}

static void ask_replace(App *app, OpenDoc *od);

static bool open_in_any_project(const Wye *wye, const char *path) {
    for (usize i = 0; i < wye->apps.len; i++)
        if (app_find_doc(wye->apps.items[i], path)) return true;
    return false;
}

static void replace_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0) return;
    OpenDoc *od = answered_save(app, ask_replace);
    if (!od) return;
    if (open_in_any_project(app->wye, app->win->asked.save_path)) {
        app_set_status(app, "%s is already open", app->win->asked.save_path);
        return;
    }
    char *abs = strdup(app->win->asked.save_path);
    ASSERT(abs);
    save_as_write(app, od, abs);
}

// Save As named a file that exists (AppWindow.asked.save_path): it is replaced only when the
// person says so.
static void ask_replace(App *app, OpenDoc *od) {
    const char *path = app->win->asked.save_path;
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    char title[160], replace[96];
    snprintf(title, sizeof title, "%s exists: replace it?", name);
    snprintf(replace, sizeof replace, "Replace %s", name);
    const char *const choices[] = {replace, "Cancel"};
    char kept[sizeof app->win->asked.save_path];
    snprintf(kept, sizeof kept, "%s", path); // ask_about_save writes where `path` points
    ask_about_save(app, od, kept, title, choices, 2, replace_answer);
}

static void save_as_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    OpenDoc *od = app->win->asked.save_od;
    app->win->asked.save_od = NULL;
    text = str_trim(text);
    if (!od || !text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = app_absolute_path(app, str_cstr(scratch.arena, text));
    scratch_end(scratch);
    // Its own name: Save, with the question about a change on disk.
    if (od->path && !strcmp(abs, od->path)) {
        free(abs);
        save_file(app, od);
        return;
    }
    FileInfo info = os_file_info(abs);
    if (open_in_any_project(app->wye, abs) || (info.exists && info.is_dir)) {
        app_set_status(app, info.is_dir ? "%s is a folder" : "%s is already open", abs);
        free(abs);
        return;
    }
    if (!info.exists) {
        save_as_write(app, od, abs);
        return;
    }
    snprintf(app->win->asked.save_path, sizeof app->win->asked.save_path, "%s", abs);
    free(abs);
    ask_replace(app, od);
}

static void save_as(App *app) {
    Tab *tab = app_active_tab(app);
    if (!tab) return;
    OpenDoc *od = tab->od;
    if (od->hex) {
        app_set_status(app, "the hex editor writes the file it shows: it has no Save As");
        return;
    }
    if (od->title || refuse_unsavable(app, od)) return;
    picker_open(app, PICK_INPUT, "Save as (path, relative to the project)", save_as_answer);
    app->win->asked.save_od = od;
    if (od->path) {
        ArenaMark scratch = scratch_begin(NULL);
        editor_insert(app->win->picker.query, app_display_path(app, od, scratch.arena));
        scratch_end(scratch);
    }
}

static void save(App *app) {
    Tab *tab = app_active_tab(app);
    if (!tab) return;
    if (tab->od->hex) {
        hex_view_save(app, tab->od);
        return;
    }
    if (tab->od->title) {
        // Excerpts save the files they show; the rest has nothing to save.
        u32 saved_files = 0, skipped = 0;
        for (usize i = 0; i < tab->od->sources.len; i++) {
            OpenDoc *od = tab->od->sources.items[i];
            if (!app_needs_saving(od)) continue;
            if (doc_disk_state(od->doc) == DISK_MODIFIED || !save_doc(app, od))
                skipped++;
            else
                saved_files++;
        }
        app_set_status_as(app, ANNOUNCE_SAVE,
                          skipped ? "saved %u files, %u need attention" : "saved %u files",
                          saved_files, skipped);
        return;
    }
    if (refuse_unsavable(app, tab->od)) return;
    if (collab_save(app, tab->od)) return; // the host writes its own files
    if (!tab->od->path) {
        save_as(app);
        return;
    }
    save_file(app, tab->od);
}

// Save All asks nothing: a file that would need a question (no name yet, changed on disk) is
// left, and counted.
static void save_all(App *app, bool now) {
    u32 saved_files = 0, skipped = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!app_needs_saving(od)) continue;
        bool ok = false;
        if (od->hex)
            ok = hex_view_save(app, od);
        else if (od->path && doc_disk_state(od->doc) != DISK_MODIFIED)
            ok = now ? app_save_now(app, od) : save_doc(app, od);
        if (ok)
            saved_files++;
        else
            skipped++;
    }
    if (skipped)
        app_set_status_as(app, ANNOUNCE_SAVE, "saved %u files, %u need attention", saved_files,
                          skipped);
    else
        app_set_status_as(app, ANNOUNCE_SAVE, "saved %u files", saved_files);
}

void act_save(App *app, int what, int b) {
    UNUSED(b);
    switch ((SaveWhat)what) {
    case SAVE_FILE:
        save(app);
        break;
    case SAVE_AS:
        save_as(app);
        break;
    case SAVE_ALL:
        save_all(app, false);
        break;
    case SAVE_ALL_NOW:
        save_all(app, true);
        break;
    }
}
