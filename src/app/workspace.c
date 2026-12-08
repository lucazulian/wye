// Documents, panes and tabs, the project, settings, the session and every
// named action.
#include "app/app.h"

#include "base/fuzzy.h"
#include "base/json.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static char *dup_cstr(const char *s) {
    usize n = strlen(s) + 1;
    char *p = malloc(n);
    ASSERT(p);
    memcpy(p, s, n);
    return p;
}

void app_set_status(App *app, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(app->status, sizeof app->status, fmt, ap);
    va_end(ap);
    app->status_until_ns = app->now_ns + 6000000000ull;
    app->dirty = true;
}

Tab *app_active_tab(App *app) {
    Pane *p = app->active_pane;
    return p && p->tabs.len ? p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)] : NULL;
}

Editor *app_focused_editor(App *app) {
    if (app->focus == FOCUS_PICKER) return app->picker.query;
    if (app->focus == FOCUS_FIND) return app->find.query;
    if (app->focus == FOCUS_REPLACE) return app->find.replace;
    Tab *t = app_active_tab(app);
    return t ? t->ed : NULL;
}

Str app_display_path(App *app, const OpenDoc *od, Arena *arena) {
    if (!od->path && od->shared_name) return str_dup(arena, str_from_cstr(od->shared_name));
    if (!od->path) return S("untitled");
    Str path = str_from_cstr(od->path), root = str_from_cstr(app->root);
    if (str_starts_with(path, root) && path.len > root.len && path.ptr[root.len] == '/')
        return str_dup(arena, str_sub(path, root.len + 1, path.len));
    return str_dup(arena, path);
}

static Str base_name(Str path) {
    usize slash = STR_NPOS;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
}

// --- settings, keymap, theme ---------------------------------------------------

typedef struct DefaultBinding {
    const char *keys, *context, *action;
} DefaultBinding;

// Bindings for a context come before the general ones: first match wins.
// "cmd" is Command on macOS and Control elsewhere.
static const DefaultBinding k_default_keymap[] = {
    {"up", "menu", "menu-previous"},
    {"down", "menu", "menu-next"},
    {"ctrl-p", "menu", "menu-previous"},
    {"ctrl-n", "menu", "menu-next"},
    {"enter", "menu", "menu-confirm"},
    {"f2", "tree", "tree-rename"},
    {"cmd-backspace", "tree", "tree-trash"},
    {"cmd-n", "tree", "tree-new-file"},
    {"alt-cmd-n", "tree", "tree-new-folder"},
    {"up", "completion", "completion-previous"},
    {"down", "completion", "completion-next"},
    {"ctrl-p", "completion", "completion-previous"},
    {"ctrl-n", "completion", "completion-next"},
    {"enter", "completion", "completion-confirm"},
    {"tab", "completion", "completion-accept"},
    {"up", "picker", "picker-previous"},
    {"down", "picker", "picker-next"},
    {"ctrl-p", "picker", "picker-previous"},
    {"ctrl-n", "picker", "picker-next"},
    {"enter", "picker", "picker-confirm"},
    {"up", "tree", "tree-previous"},
    {"down", "tree", "tree-next"},
    {"left", "tree", "tree-collapse"},
    {"right", "tree", "tree-expand"},
    {"enter", "tree", "tree-open"},
    {"enter", "find", "find-confirm"},
    {"shift-enter", "find", "find-previous"},
    {"cmd-enter", "find", "replace-all"},
    {"tab", "find", "find-switch-field"},
    {"alt-cmd-c", "find", "find-toggle-case"},
    {"alt-cmd-w", "find", "find-toggle-word"},
    {"alt-cmd-r", "find", "find-toggle-regex"},
    {"enter", "editor", "newline"},
    {"tab", "editor", "indent"},
    {"shift-tab", "editor", "outdent"},
    {"alt-cmd-up", "editor", "add-cursor-above"},
    {"alt-cmd-down", "editor", "add-cursor-below"},
    {"cmd-d", "editor", "select-next-occurrence"},
    {"alt-cmd-[", "editor", "toggle-fold"},
    {"cmd-m", "editor", "jump-to-bracket"},
    {"alt-z", "editor", "toggle-wrap"},
#ifdef __APPLE__ // elsewhere "cmd" is Control, and these would hide its bindings
    {"ctrl-up", "editor", "scroll-up"},
    {"ctrl-down", "editor", "scroll-down"},
    {"ctrl--", NULL, "go-back"},
    {"ctrl-shift--", NULL, "go-forward"},
#else
    {"ctrl-alt--", NULL, "go-back"},
    {"ctrl-shift--", NULL, "go-forward"},
#endif
    {"ctrl-g", "editor", "go-to-line"},
    {"cmd-shift-o", "editor", "go-to-symbol"},
    {"alt-up", "editor", "select-larger-syntax-node"},
    {"alt-down", "editor", "select-smaller-syntax-node"},
    {"ctrl-space", "editor", "complete"},
    {"cmd-i", "editor", "hover"},
    {"cmd-shift-space", "editor", "signature-help"},
    {"f12", "editor", "go-to-definition"},
    {"cmd-f12", "editor", "go-to-implementation"},
    {"shift-f12", "editor", "find-references"},
    {"f2", "editor", "rename"},
    {"cmd-.", "editor", "code-actions"},
    {"alt-shift-f", "editor", "format-document"},
    {"f8", NULL, "next-problem"},
    {"shift-f8", NULL, "previous-problem"},
    {"cmd-shift-m", NULL, "problems"},
    {"left", NULL, "move-left"},
    {"right", NULL, "move-right"},
    {"up", NULL, "move-up"},
    {"down", NULL, "move-down"},
    {"alt-left", NULL, "move-word-left"},
    {"alt-right", NULL, "move-word-right"},
    {"cmd-left", NULL, "move-line-start"},
    {"cmd-right", NULL, "move-line-end"},
    {"home", NULL, "move-line-start"},
    {"end", NULL, "move-line-end"},
    {"pageup", NULL, "move-page-up"},
    {"pagedown", NULL, "move-page-down"},
    {"cmd-up", NULL, "move-document-start"},
    {"cmd-down", NULL, "move-document-end"},
    {"shift-left", NULL, "select-left"},
    {"shift-right", NULL, "select-right"},
    {"shift-up", NULL, "select-up"},
    {"shift-down", NULL, "select-down"},
    {"alt-shift-left", NULL, "select-word-left"},
    {"alt-shift-right", NULL, "select-word-right"},
    {"cmd-shift-left", NULL, "select-line-start"},
    {"cmd-shift-right", NULL, "select-line-end"},
    {"shift-home", NULL, "select-line-start"},
    {"shift-end", NULL, "select-line-end"},
    {"shift-pageup", NULL, "select-page-up"},
    {"shift-pagedown", NULL, "select-page-down"},
    {"cmd-shift-up", NULL, "select-document-start"},
    {"cmd-shift-down", NULL, "select-document-end"},
    {"cmd-a", NULL, "select-all"},
    {"backspace", NULL, "delete-left"},
    {"shift-backspace", NULL, "delete-left"},
    {"delete", NULL, "delete-right"},
    {"alt-backspace", NULL, "delete-word-left"},
    {"alt-delete", NULL, "delete-word-right"},
    {"cmd-backspace", NULL, "delete-line-start"},
    {"cmd-delete", NULL, "delete-line-end"},
    {"cmd-z", NULL, "undo"},
    {"cmd-shift-z", NULL, "redo"},
    {"cmd-c", NULL, "copy"},
    {"cmd-x", NULL, "cut"},
    {"cmd-v", NULL, "paste"},
    {"escape", NULL, "cancel"},
    {"cmd-f", NULL, "find"},
    {"alt-cmd-f", NULL, "replace"},
    {"cmd-g", NULL, "find-next"},
    {"cmd-shift-g", NULL, "find-previous"},
    {"cmd-s", NULL, "save"},
    {"cmd-shift-s", NULL, "save-as"},
    {"alt-cmd-s", NULL, "save-all"},
    {"cmd-n", NULL, "new-file"},
    {"cmd-o", NULL, "open-file"},
    {"alt-cmd-o", NULL, "open-folder"},
    {"ctrl-r", NULL, "open-recent"},
    {"alt-cmd-c", NULL, "copy-path"},
    {"cmd-p", NULL, "find-file"},
    {"cmd-shift-p", NULL, "command-palette"},
    {"cmd-w", NULL, "close-tab"},
    {"cmd-shift-]", NULL, "next-tab"},
    {"cmd-shift-[", NULL, "previous-tab"},
    {"ctrl-tab", NULL, "next-tab"},
    {"ctrl-shift-tab", NULL, "previous-tab"},
    {"cmd-\\", NULL, "split-right"},
    {"cmd-shift-\\", NULL, "split-down"},
    {"cmd-k", NULL, "focus-next-pane"},
    {"cmd-b", NULL, "toggle-sidebar"},
    {"cmd-shift-e", NULL, "focus-file-tree"},
    {"cmd-,", NULL, "open-settings"},
    {"cmd-=", NULL, "font-bigger"},
    {"cmd-shift-=", NULL, "font-bigger"},
    {"cmd--", NULL, "font-smaller"},
    {"cmd-0", NULL, "font-reset"},
    {"cmd-q", NULL, "quit"},
};

// Parses "alt-cmd-left" into modifiers and a key.
static bool parse_keys(const char *keys, u32 *mods, u32 *key) {
    static const struct {
        const char *name;
        u32 key;
    } names[] = {{"left", KEY_LEFT},
                 {"right", KEY_RIGHT},
                 {"up", KEY_UP},
                 {"down", KEY_DOWN},
                 {"home", KEY_HOME},
                 {"end", KEY_END},
                 {"pageup", KEY_PAGE_UP},
                 {"pagedown", KEY_PAGE_DOWN},
                 {"enter", KEY_ENTER},
                 {"tab", KEY_TAB},
                 {"backspace", KEY_BACKSPACE},
                 {"delete", KEY_DELETE},
                 {"escape", KEY_ESCAPE},
                 {"space", ' '},
                 {"f1", KEY_F1},
                 {"f2", KEY_F2},
                 {"f3", KEY_F3},
                 {"f4", KEY_F4},
                 {"f5", KEY_F5},
                 {"f6", KEY_F6},
                 {"f7", KEY_F7},
                 {"f8", KEY_F8},
                 {"f9", KEY_F9},
                 {"f10", KEY_F10},
                 {"f11", KEY_F11},
                 {"f12", KEY_F12}};
#ifdef __APPLE__
    const u32 cmd = MOD_SUPER;
#else
    const u32 cmd = MOD_CTRL;
#endif
    *mods = 0;
    const char *p = keys;
    for (;;) {
        const char *dash = strchr(p, '-');
        // The last token is the key, and a key may itself be "-".
        if (!dash || dash[1] == 0 || dash == p) break;
        usize n = (usize)(dash - p);
        if (n == 3 && !memcmp(p, "cmd", 3))
            *mods |= cmd;
        else if (n == 4 && !memcmp(p, "ctrl", 4))
            *mods |= MOD_CTRL;
        else if (n == 3 && !memcmp(p, "alt", 3))
            *mods |= MOD_ALT;
        else if (n == 5 && !memcmp(p, "shift", 5))
            *mods |= MOD_SHIFT;
        else
            return false;
        p = dash + 1;
    }
    for (usize i = 0; i < ARRAY_LEN(names); i++) {
        if (!strcmp(p, names[i].name)) {
            *key = names[i].key;
            return true;
        }
    }
    if (strlen(p) != 1) return false;
    *key = (u8)p[0];
    return true;
}

static void keymap_add(App *app, const char *keys, const char *context, const char *action) {
    Binding b = {0};
    if (!parse_keys(keys, &b.mods, &b.key)) {
        app_set_status(app, "keymap: cannot read \"%s\"", keys);
        return;
    }
    snprintf(b.keys, sizeof b.keys, "%s", keys);
    snprintf(b.context, sizeof b.context, "%s", context ? context : "");
    snprintf(b.action, sizeof b.action, "%s", action);
    array_push(&app->keymap, b);
}

static i64 file_mtime(const char *path) {
    FileInfo info = os_file_info(path);
    return info.exists ? info.mtime_ns : 0;
}

static void load_keymap(App *app) {
    array_clear(&app->keymap);
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/keymap.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    app->keymap_mtime = file_mtime(path);
    Str json;
    // The user's bindings go first, so they win over the defaults.
    if (os_read_file(scratch.arena, path, &json)) {
        Keymap user = {0};
        Str err = {0};
        if (keymap_load(&user, json, scratch.arena, &err)) {
            for (usize i = 0; i < user.len; i++)
                keymap_add(app, user.items[i].keys, user.items[i].context, user.items[i].action);
        } else {
            app_set_status(app, "keymap.json: %.*s", STR_ARG(err));
        }
        array_free(&user);
    }
    for (usize i = 0; i < ARRAY_LEN(k_default_keymap); i++)
        keymap_add(app, k_default_keymap[i].keys, k_default_keymap[i].context,
                   k_default_keymap[i].action);
    scratch_end(scratch);
    menus_build(app); // it shows the shortcuts
}

bool app_binding_keys(App *app, const char *action, u32 *mods, u32 *key) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        if (strcmp(b->action, action) != 0) continue;
        *mods = b->mods;
        *key = b->key;
        return true;
    }
    return false;
}

bool app_key_bound(App *app, u32 mods, u32 key) {
    for (usize i = 0; i < app->keymap.len; i++)
        if (app->keymap.items[i].mods == mods && app->keymap.items[i].key == key &&
            app->keymap.items[i].action[0])
            return true;
    return false;
}

static void load_theme(App *app) {
    ThemeSpec spec;
    Str name = str_from_cstr(app->settings.theme);
    ArenaMark scratch = scratch_begin(NULL);
    app->theme_mtime = 0;
    if (!theme_builtin(&spec, name)) {
        // A user theme starts from the dark one and overrides what it names.
        theme_builtin(&spec, S("wye-dark"));
        char *path =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/themes/%.*s.json",
                                            STR_ARG(config_dir(scratch.arena)), STR_ARG(name)));
        app->theme_mtime = file_mtime(path);
        Str json, err = {0};
        if (!os_read_file(scratch.arena, path, &json))
            app_set_status(app, "theme \"%.*s\" not found", STR_ARG(name));
        else if (!theme_load(&spec, json, scratch.arena, &err))
            app_set_status(app, "theme %.*s: %.*s", STR_ARG(name), STR_ARG(err));
    }
    theme_apply(&spec);
    scratch_end(scratch);
}

static void load_settings(App *app) {
    settings_default(&app->settings);
    registry_reset_options(app->languages); // overrides removed from the file must not linger
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json",
                                                 STR_ARG(config_dir(scratch.arena))));
    app->settings_mtime = file_mtime(path);
    Str json, err = {0};
    if (os_read_file(scratch.arena, path, &json)) {
        if (!settings_load(&app->settings, json, scratch.arena, &err))
            app_set_status(app, "settings.json: %.*s", STR_ARG(err));
        // "languages": { "c": { "tab_width": 8, "use_tabs": true } }
        const JsonValue *root = json_parse(scratch.arena, json, NULL);
        const JsonValue *langs = json_get(root, "languages");
        for (u32 i = 0; langs && langs->type == JSON_OBJECT && i < langs->member_count; i++) {
            const JsonValue *opts = langs->members[i].value;
            for (u32 k = 0; opts->type == JSON_OBJECT && k < opts->member_count; k++) {
                const JsonValue *v = opts->members[k].value;
                i64 value = v->type == JSON_BOOL ? v->boolean : json_int(v, 0);
                registry_set_option(app->languages, langs->members[i].key, opts->members[k].key,
                                    value);
            }
        }
        if (root) assist_configure(app, root);
    } else {
        assist_configure(app, NULL);
    }
    scratch_end(scratch);
    if (app->opt.size_pt > 0) app->settings.font_size = app->opt.size_pt;
    if (app->opt.wrap) app->settings.soft_wrap = true;
}

static void tab_apply_settings(App *app, Tab *t) {
    // The language's conventions win over the general settings.
    u32 indent = app->settings.indent_width, tab = app->settings.tab_width;
    bool use_tabs = app->settings.use_tabs;
    const Language *lang =
        t->od->path ? registry_for_path(app->languages, str_from_cstr(t->od->path)) : NULL;
    if (lang) {
        LanguageSettings ls = language_settings(lang);
        if (ls.indent_width) indent = ls.indent_width;
        if (ls.tab_width) tab = ls.tab_width;
        if (ls.use_tabs >= 0) use_tabs = ls.use_tabs != 0;
    }
    editor_set_indent(t->ed, indent, use_tabs);
    dmap_set_tab_width(editor_display(t->ed), tab);
    t->view.syntax = t->od->syntax;
    editor_set_syntax(t->ed, t->od->syntax);
}

// (Re)creates a document's syntax tree for the language its path names.
static void doc_attach_syntax(App *app, OpenDoc *od) {
    syntax_free(od->syntax);
    const Language *lang =
        registry_for_path(app->languages, str_from_cstr(od->path          ? od->path
                                                        : od->shared_name ? od->shared_name
                                                                          : ""));
    od->syntax = syntax_new(od->doc->buf, app->languages, lang, app->pool);
    od->syntax_seen = 0;
    assist_detach(app, od);
    assist_attach(app, od);
}

void app_each_tab(App *app, Pane *p, void (*fn)(App *, Tab *)) {
    if (!p) return;
    if (p->split) {
        app_each_tab(app, p->a, fn);
        app_each_tab(app, p->b, fn);
        return;
    }
    for (usize i = 0; i < p->tabs.len; i++) fn(app, p->tabs.items[i]);
}

static void tab_reveal(App *app, Tab *t) {
    UNUSED(app);
    t->view.seen_revision = 0; // makes the view bring its cursor back into sight
}

void app_apply_settings(App *app) {
    load_theme(app);
    if (app->fonts) fontset_set_size(app->fonts, app->settings.font_size * app->scale);
    app_each_tab(app, app->root_pane, tab_apply_settings);
    app_each_tab(app, app->root_pane, tab_reveal);
    app->dirty = true;
}

// --- project ------------------------------------------------------------------

typedef struct ScanJob {
    App *app;
    char *root;
    ProjectSnapshot *snap;
} ScanJob;

static void scan_done(void *arg) {
    ScanJob *job = arg;
    App *app = job->app;
    app->scanning = false;
    if (job->snap && (!app->project || app->project->fingerprint != job->snap->fingerprint)) {
        project_snapshot_free(app->project);
        app->project = job->snap;
        app->tree.rows_stamp = 0;
        app->picker.seen_edits = (usize)-1; // an open file finder lists the new files
        app->dirty = true;
    } else {
        project_snapshot_free(job->snap);
    }
    free(job->root);
    free(job);
}

static void scan_work(void *arg) {
    ScanJob *job = arg;
    job->snap = project_scan(job->root);
    pool_post_main(job->app->pool, scan_done, job);
}

static void start_scan(App *app) {
    if (app->no_project) return;
    if (app->scanning) {
        app->rescan_wanted = true;
        return;
    }
    ScanJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->app = app;
    job->root = dup_cstr(app->root);
    app->scanning = true;
    app->rescan_wanted = false;
    pool_submit(app->pool, scan_work, job);
}

void app_rescan(App *app) {
    start_scan(app);
}

static void on_fs_change(void *user) {
    App *app = user;
    atomic_store(&app->fs_changed, true);
    window_wake(app->window);
}

// --- documents and tabs ---------------------------------------------------------

static Pane *pane_new(Pane *parent) {
    Pane *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->parent = parent;
    p->ratio = 0.5f;
    return p;
}

static void peer_stop(App *app) {
    if (!app->peer.buf) return;
    buf_set_op_listener(app->peer.od->doc->buf, NULL, NULL);
    buf_free(app->peer.buf);
    memset(&app->peer, 0, sizeof app->peer);
}

static void share_stop(App *app) {
    share_free(app->share);
    app->share = NULL;
    app->share_od = NULL;
}

// A guest's copy belongs to the host, who saves it.
static bool needs_saving(const OpenDoc *od) {
    return doc_is_dirty(od->doc) && !(od->shared_name && !od->path);
}

void app_drop_doc(App *app, OpenDoc *od) {
    if (app->peer.od == od) peer_stop(app);
    if (app->share_od == od) share_stop(app);
    assist_detach(app, od);
    for (usize i = 0; i < app->docs.len; i++) {
        if (app->docs.items[i] == od) {
            array_remove(&app->docs, i);
            break;
        }
    }
    syntax_free(od->syntax);
    doc_free(od->doc);
    free(od->path);
    free(od->shared_name);
    free(od);
}

static void doc_release(App *app, OpenDoc *od) {
    if (--od->views == 0) app_drop_doc(app, od);
}

static void tab_free(App *app, Tab *t) {
    if (app->drag_tab == t) app->drag_tab = NULL;
    assist_tab_closed(app, t);
    editor_free(t->ed);
    doc_release(app, t->od);
    free(t);
}

static Tab *tab_new(App *app, OpenDoc *od) {
    Tab *t = calloc(1, sizeof *t);
    ASSERT(t);
    t->od = od;
    od->views++;
    t->ed = editor_new(od->doc->buf);
    eview_init(&t->view, t->ed);
    t->view.wrap = app->settings.soft_wrap;
    tab_apply_settings(app, t);
    return t;
}

static void find_reset(App *app) {
    app->find.open = false;
    if (app->focus == FOCUS_FIND || app->focus == FOCUS_REPLACE) app->focus = FOCUS_EDITOR;
}

void app_activate(App *app, Pane *pane, u32 tab_index) {
    Tab *before = app_active_tab(app);
    app->active_pane = pane;
    if (pane->tabs.len) pane->active = MIN(tab_index, (u32)pane->tabs.len - 1);
    Tab *now = app_active_tab(app);
    if (before != now) {
        assist_close(app);
        if (before) editor_find_set(before->ed, S(""), 0, NULL);
        find_reset(app);
    }
    if (app->focus == FOCUS_TREE) app->focus = FOCUS_EDITOR;
    app->dirty = true;
}

static OpenDoc *doc_find(App *app, const char *abs) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i]->path && !strcmp(app->docs.items[i]->path, abs))
            return app->docs.items[i];
    return NULL;
}

// Absolute path of a file that may not exist yet. Relative paths are taken
// from the project root.
static char *absolute_path(App *app, const char *path) {
    char resolved[PATH_MAX];
    ArenaMark scratch = scratch_begin(NULL);
    Str full =
        path[0] == '/' ? str_from_cstr(path) : str_fmt(scratch.arena, "%s/%s", app->root, path);
    char *out;
    if (realpath(str_cstr(scratch.arena, full), resolved))
        out = dup_cstr(resolved);
    else
        out = dup_cstr(str_cstr(scratch.arena, full));
    scratch_end(scratch);
    return out;
}

static OpenDoc *doc_add(App *app, Document *doc, char *path) {
    OpenDoc *od = calloc(1, sizeof *od);
    ASSERT(od);
    od->doc = doc;
    od->path = path;
    doc_attach_syntax(app, od);
    array_push(&app->docs, od);
    return od;
}

OpenDoc *app_load_doc(App *app, const char *path) {
    char *abs = absolute_path(app, path);
    OpenDoc *od = doc_find(app, abs);
    Document *doc = od ? NULL : doc_open(1, abs);
    if (doc) return doc_add(app, doc, abs);
    free(abs);
    return od;
}

static Tab *g_found_view;
static OpenDoc *g_find_od;
static void match_view(App *app, Tab *t) {
    if (t->od == g_find_od && (!g_found_view || t == app_active_tab(app))) g_found_view = t;
}

Tab *app_view_of(App *app, OpenDoc *od) {
    g_found_view = NULL;
    g_find_od = od;
    app_each_tab(app, app->root_pane, match_view);
    if (!g_found_view) {
        g_found_view = tab_new(app, od);
        array_push(&app->active_pane->tabs, g_found_view);
    }
    return g_found_view;
}

Tab *app_open_path(App *app, const char *path) {
    char *abs = absolute_path(app, path);
    Pane *pane = app->active_pane;
    // Already shown in this pane: switch to it.
    for (usize i = 0; i < pane->tabs.len; i++) {
        if (pane->tabs.items[i]->od->path && !strcmp(pane->tabs.items[i]->od->path, abs)) {
            free(abs);
            app_activate(app, pane, (u32)i);
            return pane->tabs.items[i];
        }
    }
    // One buffer per file: another tab on the same file shares its document.
    OpenDoc *od = doc_find(app, abs);
    if (!od) {
        FileInfo info = os_file_info(abs);
        if (info.exists && info.is_dir) {
            app_set_status(app, "%s is a folder", path);
            free(abs);
            return NULL;
        }
        Document *doc = doc_open(1, abs);
        if (!doc && errno == ENOENT) {
            // A new file: start empty and create it on the first save.
            doc = doc_new(1);
            doc->path = dup_cstr(abs);
            app_set_status(app, "new file %s", path);
        }
        if (!doc) {
            app_set_status(app, "cannot open %s: %s", path, strerror(errno));
            free(abs);
            return NULL;
        }
        od = doc_add(app, doc, abs);
    } else {
        free(abs);
    }
    Tab *t = tab_new(app, od);
    // Replace a pristine untitled tab instead of leaving it behind.
    Tab *cur = app_active_tab(app);
    if (cur && !cur->od->path && cur->od->views == 1 && buf_len(cur->od->doc->buf) == 0 &&
        !buf_can_undo(cur->od->doc->buf)) {
        pane->tabs.items[pane->active] = t;
        tab_free(app, cur);
    } else {
        array_push(&pane->tabs, t);
        pane->active = (u32)pane->tabs.len - 1;
    }
    app_activate(app, pane, pane->active);
    return t;
}

static Tab *new_untitled(App *app) {
    OpenDoc *od = doc_add(app, doc_new(1), NULL);
    app->untitled_count++;
    Tab *t = tab_new(app, od);
    array_push(&app->active_pane->tabs, t);
    app_activate(app, app->active_pane, (u32)app->active_pane->tabs.len - 1);
    return t;
}

// Removes an empty pane from the tree: its sibling takes the parent's place.
static void pane_collapse(App *app, Pane *p) {
    Pane *parent = p->parent;
    if (!parent) return; // the root pane may be empty
    Pane *sibling = parent->a == p ? parent->b : parent->a;
    Pane *grand = parent->parent;
    sibling->parent = grand;
    if (!grand)
        app->root_pane = sibling;
    else if (grand->a == parent)
        grand->a = sibling;
    else
        grand->b = sibling;
    array_free(&p->tabs);
    array_free(&p->tab_rects);
    free(p);
    array_free(&parent->tab_rects);
    free(parent);
    Pane *leaf = sibling;
    while (leaf->split) leaf = leaf->a;
    app->active_pane = leaf;
    if (app->drag_divider) app->drag_divider = NULL;
}

static void picker_choice(App *app, const char *title, const char *const *choices, u32 count,
                          PickAccept accept);

static Pane *g_close_pane;
static u32 g_close_index;

static void close_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Pane *pane = g_close_pane;
    if (!pane || g_close_index >= pane->tabs.len) return;
    Tab *t = pane->tabs.items[g_close_index];
    if (item->ref == 0) {
        if (!t->od->path || !app_save_now(app, t->od)) {
            app_set_status(app, "not saved: use Save As first");
            return;
        }
        app_close_tab(app, pane, g_close_index, true);
    } else if (item->ref == 1) {
        app_close_tab(app, pane, g_close_index, true);
    }
}

void app_close_tab(App *app, Pane *pane, u32 index, bool force) {
    if (index >= pane->tabs.len) return;
    Tab *t = pane->tabs.items[index];
    // A save still waiting for the formatter must not be lost.
    if (t->od->format_deadline_ns) app_save_now(app, t->od);
    if (!force && t->od->views == 1 && needs_saving(t->od)) {
        static const char *const choices[] = {"Save and close", "Discard changes", "Cancel"};
        g_close_pane = pane;
        g_close_index = index;
        ArenaMark scratch = scratch_begin(NULL);
        Str name = base_name(app_display_path(app, t->od, scratch.arena));
        char title[160];
        snprintf(title, sizeof title, "%.*s has unsaved changes", STR_ARG(name));
        scratch_end(scratch);
        picker_choice(app, title, choices, 3, close_answer);
        return;
    }
    bool was_active_pane = pane == app->active_pane;
    if (was_active_pane) find_reset(app);
    array_remove(&pane->tabs, index);
    tab_free(app, t);
    if (pane->active >= pane->tabs.len && pane->active > 0) pane->active--;
    if (pane->tabs.len == 0) pane_collapse(app, pane);
    app->dirty = true;
}

// --- demo peer ----------------------------------------------------------------
// A second replica living in the same process, to exercise collaboration
// (remote edits and selections) before there is a network.

static void to_peer(void *user, const Operation *op) {
    buf_apply(((App *)user)->peer.buf, op);
}

static void from_peer(void *user, const Operation *op) {
    App *app = user;
    buf_apply(app->peer.od->doc->buf, op);
    app->dirty = true;
}

static void peer_start(App *app, Tab *t) {
    Buffer *main_buf = t->od->doc->buf;
    ArenaMark scratch = scratch_begin(NULL);
    app->peer.buf = buf_new(2, rope_to_str(buf_text(main_buf), scratch.arena));
    scratch_end(scratch);
    app->peer.od = t->od;
    app->peer.rng = 7;
    app->peer.pos = buf_len(main_buf) / 3;
    buf_set_op_listener(main_buf, to_peer, app);
    buf_set_op_listener(app->peer.buf, from_peer, app);
    editor_set_publish_selections(t->ed, true);
}

static u32 peer_random(DemoPeer *p, u32 n) {
    p->rng = p->rng * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)(p->rng >> 33) % n;
}

static void peer_step(App *app) {
    static const char *words[] = {"peer ", "edit ", "// hello\n", "x", "collab "};
    DemoPeer *p = &app->peer;
    Buffer *b = p->buf;
    p->pos = MIN(p->pos, buf_len(b));
    u32 action = peer_random(p, 6);
    if (action < 3) {
        Str w = str_from_cstr(words[peer_random(p, ARRAY_LEN(words))]);
        buf_edit(b, p->pos, p->pos, w);
        p->pos += (u32)w.len;
    } else if (action == 3 && p->pos > 4) {
        buf_edit(b, p->pos - 3, p->pos, S(""));
        p->pos -= 3;
    } else {
        i32 jump = (i32)peer_random(p, 400) - 200;
        p->pos = (u32)CLAMP((i32)p->pos + jump, 0, (i32)buf_len(b));
        p->pos = rope_clip(buf_text(b), p->pos, false);
    }
    u32 end = rope_clip(buf_text(b), MIN(buf_len(b), p->pos + (action == 5 ? 12 : 0)), false);
    Selection sel = {buf_anchor_at(b, p->pos, BIAS_RIGHT), buf_anchor_at(b, end, BIAS_LEFT), 0};
    buf_set_selections(b, &sel, 1);
}

// --- picker -------------------------------------------------------------------

static void picker_init(App *app) {
    Picker *p = &app->picker;
    if (p->query) return;
    p->buf = buf_new(1, S(""));
    p->query = editor_new(p->buf);
}

void picker_open(App *app, PickerKind kind, const char *title, PickAccept accept) {
    picker_init(app);
    Picker *p = &app->picker;
    if (!p->open) p->return_focus = app->focus == FOCUS_PICKER ? FOCUS_EDITOR : app->focus;
    p->open = true;
    p->kind = kind;
    p->accept = accept;
    array_clear(&p->items);
    p->selected = p->first_visible = 0;
    snprintf(p->title, sizeof p->title, "%s", title);
    editor_select_all(p->query);
    editor_insert(p->query, S(""));
    p->seen_edits = (usize)-1; // forces the list to be built
    app->focus = FOCUS_PICKER;
    app->dirty = true;
}

void picker_close(App *app) {
    Picker *p = &app->picker;
    if (!p->open) return;
    p->open = false;
    app->focus = p->return_focus;
    if (app->focus == FOCUS_PICKER) app->focus = FOCUS_EDITOR;
    app->dirty = true;
}

static int item_cmp(const void *a_, const void *b_) {
    const PickItem *a = a_, *b = b_;
    if (a->score != b->score) return a->score > b->score ? -1 : 1;
    return strcmp(a->label, b->label);
}

static void action_title(const char *name, char *out, usize cap);

// Rebuilds the list for the current query.
static void picker_refresh(App *app) {
    Picker *p = &app->picker;
    p->seen_edits = buf_text_edit_count(p->buf);
    if (p->kind == PICK_CHOICE || p->kind == PICK_INPUT) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str query = rope_to_str(buf_text(p->buf), scratch.arena);
    array_clear(&p->items);
    p->selected = p->first_visible = 0;
    if (p->kind == PICK_LIST) {
        for (usize i = 0; i < p->all.len; i++) {
            PickItem item = p->all.items[i];
            if (fuzzy_match(query, str_from_cstr(item.label), &item.score, NULL))
                array_push(&p->items, item);
        }
    } else if (p->kind == PICK_SYMBOLS) {
        Tab *tab = app_active_tab(app);
        Outline outline = {0};
        if (tab) {
            syntax_update(tab->od->syntax);
            syntax_outline(tab->od->syntax, scratch.arena, &outline);
        }
        for (usize i = 0; i < outline.len; i++) {
            const OutlineItem *it = &outline.items[i];
            PickItem item = {.ref = it->offset};
            if (!fuzzy_match(query, it->name, &item.score, NULL)) continue;
            // Nesting shows as indentation while the list is in document order.
            snprintf(item.label, sizeof item.label, "%*s%.*s", query.len ? 0 : (int)it->depth * 2,
                     "", STR_ARG(it->name));
            snprintf(item.detail, sizeof item.detail, "%u", it->row + 1);
            array_push(&p->items, item);
        }
        array_free(&outline);
    } else if (p->kind == PICK_COMMANDS) {
        for (u32 i = 0; i < app_action_count(); i++) {
            PickItem item = {.ref = i};
            action_title(app_action_name(i), item.label, sizeof item.label);
            if (!fuzzy_match(query, str_from_cstr(item.label), &item.score, NULL)) continue;
            const char *keys = app_binding_for(app, app_action_name(i));
            snprintf(item.detail, sizeof item.detail, "%s", keys ? keys : "");
            array_push(&p->items, item);
        }
    } else if (app->project) {
        // Keep only the best matches: sorting a whole large project on every
        // keystroke would be wasted work.
        enum { KEEP = 200 };
        for (u32 i = 0; i < app->project->count; i++) {
            const ProjectEntry *e = &app->project->entries[i];
            if (e->is_dir || e->path.len >= sizeof(((PickItem *)0)->label)) continue;
            i32 score;
            if (!fuzzy_match(query, e->path, &score, NULL)) continue;
            if (p->items.len >= KEEP && query.len == 0) break;
            PickItem item = {.score = score, .ref = i};
            memcpy(item.label, e->path.ptr, e->path.len);
            array_push(&p->items, item);
        }
    }
    if (query.len) qsort(p->items.items, p->items.len, sizeof(PickItem), item_cmp);
    if (p->items.len > 500) p->items.len = 500;
    scratch_end(scratch);
    app->dirty = true;
}

void picker_move(App *app, int delta) {
    Picker *p = &app->picker;
    if (p->items.len == 0) return;
    i64 next = (i64)p->selected + delta;
    if (next < 0) next = (i64)p->items.len - 1;
    if (next >= (i64)p->items.len) next = 0;
    p->selected = (u32)next;
    app->dirty = true;
}

void picker_accept(App *app) {
    Picker *p = &app->picker;
    if (!p->open) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(p->buf), scratch.arena);
    PickItem none = {0};
    PickItem item = p->selected < p->items.len ? p->items.items[p->selected] : none;
    bool has_item = p->selected < p->items.len;
    PickAccept accept = p->accept;
    PickerKind kind = p->kind;
    picker_close(app);
    if (accept && (has_item || kind == PICK_INPUT)) accept(app, &item, text);
    scratch_end(scratch);
}

void picker_open_list(App *app, const char *title, PickAccept accept) {
    picker_open(app, PICK_LIST, title, accept);
}

void app_ask(App *app, const char *title, const char *const *choices, u32 count,
             PickAccept accept) {
    picker_choice(app, title, choices, count, accept);
}

static void picker_choice(App *app, const char *title, const char *const *choices, u32 count,
                          PickAccept accept) {
    picker_open(app, PICK_CHOICE, title, accept);
    array_clear(&app->picker.items);
    for (u32 i = 0; i < count; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%s", choices[i]);
        array_push(&app->picker.items, item);
    }
    app->picker.seen_edits = buf_text_edit_count(app->picker.buf);
}

// --- file tree ----------------------------------------------------------------

void tree_rows(App *app) {
    FileTree *t = &app->tree;
    if (!app->project) {
        array_clear(&t->rows);
        return;
    }
    u64 stamp = hash_u64(app->project->fingerprint ^ (t->revision * 0x9e3779b97f4a7c15ull)) | 1;
    if (stamp == t->rows_stamp) return;
    t->rows_stamp = stamp;
    array_clear(&t->rows);
    // Entries are in tree order: skip everything below a closed folder.
    u32 hidden_below = UINT32_MAX;
    for (u32 i = 0; i < app->project->count; i++) {
        const ProjectEntry *e = &app->project->entries[i];
        if (e->depth > hidden_below) continue;
        hidden_below = UINT32_MAX;
        array_push(&t->rows, i);
        if (e->is_dir && !map_get(&t->expanded, str_hash(e->path), NULL)) hidden_below = e->depth;
    }
    if (t->selected >= t->rows.len) t->selected = t->rows.len ? (u32)t->rows.len - 1 : 0;
}

static const ProjectEntry *tree_entry(App *app, u32 row) {
    tree_rows(app);
    if (row >= app->tree.rows.len) return NULL;
    return &app->project->entries[app->tree.rows.items[row]];
}

static void tree_set_expanded(App *app, const ProjectEntry *e, bool expanded) {
    if (expanded)
        map_put(&app->tree.expanded, str_hash(e->path), 1);
    else
        map_remove(&app->tree.expanded, str_hash(e->path));
    app->tree.revision++;
    app->dirty = true;
}

void tree_activate(App *app, u32 row) {
    const ProjectEntry *e = tree_entry(app, row);
    if (!e) return;
    app->tree.selected = row;
    app->tree.at_root = false;
    if (e->is_dir) {
        tree_set_expanded(app, e, !map_get(&app->tree.expanded, str_hash(e->path), NULL));
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    app_open_path(app, str_cstr(scratch.arena, e->path));
    scratch_end(scratch);
    app->focus = FOCUS_EDITOR;
}

// --- session ------------------------------------------------------------------

static void session_write_pane(App *app, JsonWriter *w, Pane *p) {
    json_begin_object(w);
    if (p->split) {
        json_key(w, "split");
        json_write_str(w, p->dir == UI_ROW ? S("row") : S("column"));
        json_key(w, "ratio");
        json_write_num(w, p->ratio);
        json_key(w, "a");
        session_write_pane(app, w, p->a);
        json_key(w, "b");
        session_write_pane(app, w, p->b);
    } else {
        json_key(w, "active");
        json_write_int(w, p->active);
        json_key(w, "focused");
        json_write_bool(w, p == app->active_pane);
        json_key(w, "tabs");
        json_begin_array(w);
        for (usize i = 0; i < p->tabs.len; i++) {
            Tab *t = p->tabs.items[i];
            if (!t->od->path) continue; // unsaved scratch files are not restored
            json_begin_object(w);
            json_key(w, "path");
            json_write_str(w, str_from_cstr(t->od->path));
            json_key(w, "cursor");
            json_write_int(w, sel_head(editor_primary(t->ed)));
            json_key(w, "scroll");
            json_write_num(w, t->view.target_y / (f64)MAX(app->scale, 1));
            json_key(w, "wrap");
            json_write_bool(w, t->view.wrap);
            json_end_object(w);
        }
        json_end_array(w);
    }
    json_end_object(w);
}

void app_save_session(App *app) {
    if (app->opt.no_session || !app->root_pane) return;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    json_key(&w, "root");
    json_write_str(&w, str_from_cstr(app->root));
    json_key(&w, "sidebar");
    json_write_bool(&w, app->sidebar_visible);
    json_key(&w, "sidebar_width");
    json_write_num(&w, app->sidebar_w / MAX(app->scale, 1));
    json_key(&w, "expanded");
    json_begin_array(&w);
    if (app->project) {
        for (u32 i = 0; i < app->project->count; i++) {
            const ProjectEntry *e = &app->project->entries[i];
            if (e->is_dir && map_get(&app->tree.expanded, str_hash(e->path), NULL))
                json_write_str(&w, e->path);
        }
    }
    json_end_array(&w);
    json_key(&w, "panes");
    session_write_pane(app, &w, app->root_pane);
    json_end_object(&w);

    Str dir = config_dir(scratch.arena);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    mkdir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/sessions", STR_ARG(dir))), 0755);
    Str path = config_session_path(scratch.arena, str_from_cstr(app->root));
    os_write_file(str_cstr(scratch.arena, path), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}

static Pane *g_restore_focus;

static void session_read_pane(App *app, Pane *p, const JsonValue *v, int depth) {
    Str split = json_str(json_get(v, "split"), S(""));
    if (split.len && depth < 8 && json_get(v, "a") && json_get(v, "b")) {
        p->split = true;
        p->dir = str_eq(split, S("row")) ? UI_ROW : UI_COLUMN;
        p->ratio = (f32)CLAMP(json_num(json_get(v, "ratio"), 0.5), 0.1, 0.9);
        p->a = pane_new(p);
        p->b = pane_new(p);
        session_read_pane(app, p->a, json_get(v, "a"), depth + 1);
        session_read_pane(app, p->b, json_get(v, "b"), depth + 1);
        return;
    }
    const JsonValue *tabs = json_get(v, "tabs");
    for (u32 i = 0; tabs && i < tabs->item_count; i++) {
        const JsonValue *tv = tabs->items[i];
        ArenaMark scratch = scratch_begin(NULL);
        char *path = str_cstr(scratch.arena, json_str(json_get(tv, "path"), S("")));
        if (*path && os_file_info(path).exists) {
            app->active_pane = p;
            Tab *t = app_open_path(app, path);
            if (t) {
                editor_set_cursor(t->ed, (u32)json_int(json_get(tv, "cursor"), 0));
                t->view.wrap = json_bool(json_get(tv, "wrap"), t->view.wrap);
                f64 y = json_num(json_get(tv, "scroll"), 0) * (f64)app->scale;
                t->view.scroll_y = t->view.target_y = y;
                // Keep the restored scroll: do not jump to the cursor.
                t->view.seen_revision = editor_revision(t->ed);
            }
        }
        scratch_end(scratch);
    }
    if (p->tabs.len)
        p->active = (u32)CLAMP(json_int(json_get(v, "active"), 0), 0, (i64)p->tabs.len - 1);
    if (json_bool(json_get(v, "focused"), false)) g_restore_focus = p;
}

// Empty leaves left by files that no longer exist are folded away.
static void prune_empty(App *app, Pane *p) {
    if (p->split) {
        Pane *a = p->a, *b = p->b;
        prune_empty(app, a);
        prune_empty(app, b);
        return;
    }
    if (p->tabs.len == 0 && p->parent) pane_collapse(app, p);
}

static bool restore_session(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str path = config_session_path(scratch.arena, str_from_cstr(app->root));
    Str json;
    bool ok = false;
    if (os_read_file(scratch.arena, str_cstr(scratch.arena, path), &json)) {
        JsonValue *root = json_parse(scratch.arena, json, NULL);
        const JsonValue *panes = json_get(root, "panes");
        if (panes) {
            app->sidebar_visible = json_bool(json_get(root, "sidebar"), app->sidebar_visible);
            app->sidebar_w =
                (f32)CLAMP(json_num(json_get(root, "sidebar_width"), app->settings.sidebar_width),
                           120, 800) *
                app->scale;
            const JsonValue *expanded = json_get(root, "expanded");
            for (u32 i = 0; expanded && i < expanded->item_count; i++)
                map_put(&app->tree.expanded, str_hash(json_str(expanded->items[i], S(""))), 1);
            g_restore_focus = NULL;
            session_read_pane(app, app->root_pane, panes, 0);
            prune_empty(app, app->root_pane);
            Pane *leaf = app->root_pane;
            while (leaf->split) leaf = leaf->a;
            app->active_pane = leaf;
            // The focused pane may have been pruned; only use it if it survived.
            if (g_restore_focus) {
                Pane *stack[64];
                int n = 0;
                stack[n++] = app->root_pane;
                while (n > 0) {
                    Pane *q = stack[--n];
                    if (q == g_restore_focus && !q->split) app->active_pane = q;
                    if (q->split && n < 62) stack[n++] = q->a, stack[n++] = q->b;
                }
            }
            ok = app_active_tab(app) != NULL;
        }
    }
    scratch_end(scratch);
    return ok;
}

// --- actions --------------------------------------------------------------------

typedef void (*ActionFn)(App *app, int a, int b);

typedef struct Action {
    const char *name;
    ActionFn run;
    int a, b;
} Action;

#define NEED_EDITOR()                                                                              \
    Editor *ed = app_focused_editor(app);                                                          \
    if (!ed) return
#define NEED_TAB()                                                                                 \
    Tab *tab = app_active_tab(app);                                                                \
    if (!tab) return

static void act_move(App *app, int motion, int extend) {
    NEED_EDITOR();
    editor_move(ed, (Motion)motion, extend != 0);
}
static void act_delete(App *app, int motion, int b) {
    NEED_EDITOR();
    editor_delete(ed, (Motion)motion);
}
static void act_newline(App *app, int a, int b) {
    NEED_TAB();
    editor_newline(tab->ed);
}
static void act_tab(App *app, int outdent, int b) {
    NEED_TAB();
    if (editor_snippet_next(tab->ed, outdent != 0)) return;
    if (outdent)
        editor_indent_lines(tab->ed, true);
    else
        editor_tab(tab->ed);
}
static void act_undo(App *app, int redo, int b) {
    NEED_EDITOR();
    if (app->focus == FOCUS_EDITOR && assist_undo_group(app, app_active_tab(app)->od, redo != 0))
        return;
    if (redo)
        editor_redo(ed);
    else
        editor_undo(ed);
}
static void act_copy(App *app, int cut, int b) {
    NEED_EDITOR();
    ArenaMark scratch = scratch_begin(NULL);
    Str s = editor_copy(ed, scratch.arena, cut != 0);
    if (s.len) clipboard_set(s);
    scratch_end(scratch);
}
static void act_paste(App *app, int a, int b) {
    NEED_EDITOR();
    ArenaMark scratch = scratch_begin(NULL);
    Str s = clipboard_get(scratch.arena);
    s = text_normalize_newlines(scratch.arena, s);
    if (!utf8_valid(s)) s = utf8_sanitize(scratch.arena, s);
    if (app->focus != FOCUS_EDITOR) {
        // One-line fields: newlines become spaces.
        char *flat = arena_push(scratch.arena, s.len + 1, 1);
        for (usize i = 0; i < s.len; i++) flat[i] = s.ptr[i] == '\n' ? ' ' : s.ptr[i];
        s = (Str){flat, s.len};
    }
    if (s.len) editor_paste(ed, s);
    scratch_end(scratch);
}
static void act_select_all(App *app, int a, int b) {
    NEED_EDITOR();
    editor_select_all(ed);
}
static void act_add_cursor(App *app, int direction, int b) {
    NEED_TAB();
    editor_add_cursor_vertical(tab->ed, direction);
}
static void act_next_occurrence(App *app, int a, int b) {
    NEED_TAB();
    editor_select_next_occurrence(tab->ed);
}

// Find bar.
static Str field_text(Editor *ed, Arena *arena) {
    return rope_to_str(buf_text(editor_buffer(ed)), arena);
}

static void find_refresh(App *app, bool jump) {
    FindBar *f = &app->find;
    Tab *tab = app_active_tab(app);
    if (!tab) return;
    ArenaMark scratch = scratch_begin(NULL);
    f->error = NULL;
    if (editor_find_set(tab->ed, field_text(f->query, scratch.arena), f->flags, &f->error) &&
        jump) {
        editor_set_cursor(tab->ed, f->origin);
        editor_find_next(tab->ed, false);
    }
    scratch_end(scratch);
    f->seen_query_edits = buf_text_edit_count(f->query_buf);
    app->dirty = true;
}

static void find_open(App *app, Focus focus) {
    NEED_TAB();
    FindBar *f = &app->find;
    if (!f->query) {
        f->query_buf = buf_new(1, S(""));
        f->replace_buf = buf_new(1, S(""));
        f->query = editor_new(f->query_buf);
        f->replace = editor_new(f->replace_buf);
    }
    SelRange sel = editor_primary(tab->ed);
    f->origin = sel.start;
    if (sel.end > sel.start && sel.end - sel.start < 200) {
        ArenaMark scratch = scratch_begin(NULL);
        char *buf = arena_push(scratch.arena, sel.end - sel.start, 1);
        u32 n = rope_read(buf_text(tab->od->doc->buf), sel.start, sel.end, buf);
        Str s = {buf, n};
        if (str_find_char(s, '\n') == STR_NPOS) {
            editor_select_all(f->query);
            editor_insert(f->query, s);
        }
        scratch_end(scratch);
    }
    editor_select_all(f->query);
    f->open = true;
    app->focus = focus;
    find_refresh(app, true);
}

static void act_escape(App *app, int a, int b) {
    if (app->ctx.open) {
        menus_close(app);
    } else if (app->picker.open) {
        picker_close(app);
    } else if (app->find.open) {
        Tab *tab = app_active_tab(app);
        if (tab) editor_find_set(tab->ed, S(""), 0, NULL);
        find_reset(app);
    } else if (app->focus == FOCUS_TREE) {
        app->focus = FOCUS_EDITOR;
    } else {
        Tab *tab = app_active_tab(app);
        Assist *as = &app->assist;
        if (as->menu.open || as->hover.open || as->signature.open)
            assist_close(app);
        else if (tab) {
            editor_snippet_end(tab->ed);
            editor_collapse(tab->ed);
        }
    }
}
static void act_find(App *app, int replace, int b) {
    find_open(app, replace ? FOCUS_REPLACE : FOCUS_FIND);
}
static void act_find_next(App *app, int backward, int b) {
    NEED_TAB();
    if (!app->find.open) {
        find_open(app, FOCUS_FIND);
        return;
    }
    if (!editor_find_next(tab->ed, backward != 0)) app_set_status(app, "no matches");
    app->find.origin = editor_primary(tab->ed).start;
}
static void act_find_enter(App *app, int all, int b) {
    NEED_TAB();
    FindBar *f = &app->find;
    if (!f->open) return;
    if (app->focus == FOCUS_REPLACE || all) {
        ArenaMark scratch = scratch_begin(NULL);
        u32 n = editor_replace(tab->ed, field_text(f->replace, scratch.arena), all != 0);
        scratch_end(scratch);
        if (all) app_set_status(app, "replaced %u occurrences", n);
        f->origin = editor_primary(tab->ed).start;
    } else {
        act_find_next(app, 0, 0);
    }
}
static void act_find_switch(App *app, int a, int b) {
    if (!app->find.open) return;
    app->focus = app->focus == FOCUS_FIND ? FOCUS_REPLACE : FOCUS_FIND;
    editor_select_all(app_focused_editor(app));
}
static void act_find_toggle(App *app, int flag, int b) {
    app->find.flags ^= (u32)flag;
    if (app->find.open) find_refresh(app, true);
}
static void act_fold(App *app, int a, int b) {
    NEED_TAB();
    editor_toggle_fold(tab->ed);
}
static void act_bracket(App *app, int a, int b) {
    NEED_TAB();
    editor_jump_to_bracket(tab->ed);
}
static void act_wrap(App *app, int a, int b) {
    NEED_TAB();
    tab->view.wrap = !tab->view.wrap;
    tab->view.scroll_x = tab->view.target_x = 0;
    tab->view.seen_revision = 0;
}
static void act_scroll(App *app, int direction, int b) {
    NEED_TAB();
    eview_scroll_by(&tab->view, 0, direction * 3.0 * tab->view.line_h, true);
}

// Saving.
static void config_changed(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    if (str_starts_with(str_from_cstr(path), dir)) {
        load_settings(app);
        load_keymap(app);
        app_apply_settings(app);
    }
    scratch_end(scratch);
}

bool app_save_now(App *app, OpenDoc *od) {
    lsp_cancel(od->lsp, od->format_request);
    od->format_request = od->format_deadline_ns = 0;
    if (!doc_save(od->doc, NULL)) {
        app_set_status(app, "cannot save: %s", strerror(errno));
        return false;
    }
    od->conflict = od->missing = false;
    app_set_status(app, "saved %s", od->path);
    lsp_doc_saved(od->lsp);
    config_changed(app, od->path);
    start_scan(app);
    return true;
}

// With format on save, the file is written when the formatter has answered.
static bool save_doc(App *app, OpenDoc *od) {
    return assist_format_then_save(app, od) || app_save_now(app, od);
}

static void save_as_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    NEED_TAB();
    text = str_trim(text);
    if (!text.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *abs = absolute_path(app, str_cstr(scratch.arena, text));
    scratch_end(scratch);
    if (doc_find(app, abs) && doc_find(app, abs) != tab->od) {
        app_set_status(app, "%s is already open", abs);
        free(abs);
        return;
    }
    if (!doc_save(tab->od->doc, abs)) {
        app_set_status(app, "cannot save %s: %s", abs, strerror(errno));
        free(abs);
        return;
    }
    free(tab->od->path);
    tab->od->path = abs;
    tab->od->conflict = tab->od->missing = false;
    // The new name may mean another language.
    doc_attach_syntax(app, tab->od);
    app_each_tab(app, app->root_pane, tab_apply_settings);
    app_set_status(app, "saved %s", abs);
    start_scan(app);
}

static void act_save_as(App *app, int a, int b) {
    NEED_TAB();
    picker_open(app, PICK_INPUT, "Save as (path, relative to the project)", save_as_answer);
    if (tab->od->path) {
        ArenaMark scratch = scratch_begin(NULL);
        editor_insert(app->picker.query, app_display_path(app, tab->od, scratch.arena));
        scratch_end(scratch);
    }
}

static void conflict_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    NEED_TAB();
    if (item->ref == 0) {
        save_doc(app, tab->od);
    } else if (item->ref == 1) {
        if (doc_reload(tab->od->doc)) {
            tab->od->conflict = false;
            app_set_status(app, "reloaded from disk (undo brings your changes back)");
        }
    }
}

static void act_save(App *app, int a, int b) {
    NEED_TAB();
    if (!tab->od->path) {
        act_save_as(app, 0, 0);
        return;
    }
    // The file changed under us: never overwrite silently.
    if (doc_disk_state(tab->od->doc) == DISK_MODIFIED) {
        static const char *const choices[] = {"Overwrite the file on disk",
                                              "Reload from disk, discarding my changes", "Cancel"};
        picker_choice(app, "The file changed on disk since it was opened", choices, 3,
                      conflict_answer);
        return;
    }
    save_doc(app, tab->od);
}

static void act_save_all(App *app, int now, int b) {
    u32 saved = 0, skipped = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!needs_saving(od)) continue;
        if (!od->path || doc_disk_state(od->doc) == DISK_MODIFIED)
            skipped++;
        else if (now ? app_save_now(app, od) : save_doc(app, od))
            saved++;
    }
    if (skipped)
        app_set_status(app, "saved %u files, %u need attention", saved, skipped);
    else
        app_set_status(app, "saved %u files", saved);
}

// Tabs and panes.
static void act_new_file(App *app, int a, int b) {
    new_untitled(app);
    app->focus = FOCUS_EDITOR;
}
static void act_close_tab(App *app, int a, int b) {
    Pane *p = app->active_pane;
    if (p->tabs.len) app_close_tab(app, p, p->active, false);
}
static void act_cycle_tab(App *app, int delta, int b) {
    Pane *p = app->active_pane;
    if (p->tabs.len < 2) return;
    u32 n = (u32)p->tabs.len;
    app_activate(app, p, (p->active + n + (u32)delta) % n);
}
static void act_split(App *app, int dir, int b) {
    NEED_TAB();
    Pane *p = app->active_pane;
    // The pane becomes a split; its tabs move to the first half and the
    // second half opens another view of the same file.
    Pane *first = pane_new(p), *second = pane_new(p);
    first->tabs = p->tabs;
    first->active = p->active;
    first->tab_rects = p->tab_rects;
    memset(&p->tabs, 0, sizeof p->tabs);
    memset(&p->tab_rects, 0, sizeof p->tab_rects);
    p->split = true;
    p->dir = (UiDir)dir;
    p->ratio = 0.5f;
    p->a = first;
    p->b = second;
    Tab *view = tab_new(app, tab->od);
    editor_set_cursor(view->ed, sel_head(editor_primary(tab->ed)));
    view->view.wrap = tab->view.wrap;
    array_push(&second->tabs, view);
    app_activate(app, second, 0);
}
static void collect_leaves(Pane *p, Pane **out, u32 *n) {
    if (p->split) {
        collect_leaves(p->a, out, n);
        collect_leaves(p->b, out, n);
    } else if (*n < 64) {
        out[(*n)++] = p;
    }
}
static void act_next_pane(App *app, int a, int b) {
    Pane *leaves[64];
    u32 n = 0;
    collect_leaves(app->root_pane, leaves, &n);
    for (u32 i = 0; i < n; i++) {
        if (leaves[i] == app->active_pane) {
            Pane *next = leaves[(i + 1) % n];
            app_activate(app, next, next->active);
            app->focus = FOCUS_EDITOR;
            return;
        }
    }
}
static void act_sidebar(App *app, int a, int b) {
    app->sidebar_visible = !app->sidebar_visible;
    if (!app->sidebar_visible && app->focus == FOCUS_TREE) app->focus = FOCUS_EDITOR;
}
static void act_focus_tree(App *app, int a, int b) {
    app->sidebar_visible = true;
    app->focus = app->focus == FOCUS_TREE ? FOCUS_EDITOR : FOCUS_TREE;
}

// Pickers.
static void command_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    app_run_action(app, app_action_name(item->ref));
}
static void act_palette(App *app, int a, int b) {
    picker_open(app, PICK_COMMANDS, "Run a command", command_answer);
}
static void file_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    assist_push_place(app);
    app_open_path(app, item->label);
    app->focus = FOCUS_EDITOR;
}
static void act_find_file(App *app, int a, int b) {
    picker_open(app, PICK_FILES, "Open a file", file_answer);
}
static void line_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    NEED_TAB();
    ArenaMark scratch = scratch_begin(NULL);
    long line = strtol(str_cstr(scratch.arena, str_trim(text)), NULL, 10);
    scratch_end(scratch);
    if (line < 1) return;
    const Rope *rope = buf_text(tab->od->doc->buf);
    assist_push_place(app);
    editor_set_cursor(tab->ed, rope_line_start(rope, (u32)MIN(line - 1, 0x7fffffff)));
}
static void act_go_to_line(App *app, int a, int b) {
    picker_open(app, PICK_INPUT, "Go to line", line_answer);
}
static void symbol_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    NEED_TAB();
    assist_push_place(app);
    editor_set_cursor(tab->ed, item->ref);
    app->focus = FOCUS_EDITOR;
}
static void act_go_to_symbol(App *app, int a, int b) {
    NEED_TAB();
    // Without a grammar the language server's outline has to do.
    const Language *lang = syntax_language(tab->od->syntax);
    if ((!lang || !language_has_grammar(lang)) && tab->od->lsp) {
        act_lsp(app, LSP_SYMBOLS, 0);
        return;
    }
    picker_open(app, PICK_SYMBOLS, "Go to symbol", symbol_answer);
}
static void act_select_node(App *app, int smaller, int b) {
    NEED_TAB();
    if (smaller)
        editor_select_smaller_node(tab->ed);
    else
        editor_select_larger_node(tab->ed);
}
static void act_picker_move(App *app, int delta, int b) {
    picker_move(app, delta);
}
static void act_picker_confirm(App *app, int a, int b) {
    picker_accept(app);
}

// File tree.
static void act_tree_move(App *app, int delta, int b) {
    tree_rows(app);
    FileTree *t = &app->tree;
    if (!t->rows.len) return;
    t->at_root = false;
    i64 next = CLAMP((i64)t->selected + delta, 0, (i64)t->rows.len - 1);
    t->selected = (u32)next;
}
static void act_tree_expand(App *app, int expand, int b) {
    const ProjectEntry *e = tree_entry(app, app->tree.selected);
    if (!e) return;
    bool open = map_get(&app->tree.expanded, str_hash(e->path), NULL);
    if (e->is_dir && open != (expand != 0)) {
        tree_set_expanded(app, e, expand != 0);
    } else if (!expand) {
        // Left on a file or a closed folder goes to its parent.
        for (u32 row = app->tree.selected; row-- > 0;) {
            const ProjectEntry *p = tree_entry(app, row);
            if (p->is_dir && p->depth + 1 == e->depth) {
                app->tree.selected = row;
                break;
            }
        }
    }
}
static void act_tree_open(App *app, int a, int b) {
    tree_activate(app, app->tree.selected);
}

// Configuration files.
static void act_open_config(App *app, int which, int b) {
    static const char *const names[] = {"settings.json", "keymap.json"};
    static const char *const templates[] = {
        "// Wye settings. Saved changes apply at once.\n{\n"
        "    \"font_size\": 13,\n    \"tab_width\": 4,\n    \"indent_width\": 4,\n"
        "    \"use_tabs\": false,\n    \"soft_wrap\": false,\n    \"show_sidebar\": true,\n"
        "    \"restore_session\": true,\n"
        "    // From language servers (clangd, rust-analyzer, ...):\n"
        "    \"format_on_save\": false,\n    \"inlay_hints\": false,\n"
        "    \"semantic_highlighting\": true,\n"
        "    // \"wye-dark\", \"wye-light\", or the name of a file in themes/\n"
        "    \"theme\": \"wye-dark\"\n}\n",
        "// Wye keymap. Bindings here win over the defaults; null unbinds.\n"
        "// Contexts: editor, find, picker, tree. Leave it out for anywhere.\n[\n"
        "    {\n        \"context\": \"editor\",\n        \"bindings\": {\n"
        "            // \"cmd-d\": \"select-next-occurrence\"\n        }\n    }\n]\n"};
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    mkdir(str_cstr(scratch.arena, dir), 0755);
    char *path =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/%s", STR_ARG(dir), names[which]));
    if (!os_file_info(path).exists) os_write_file(path, str_from_cstr(templates[which]));
    app_open_path(app, path);
    app->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}

static void act_font(App *app, int delta, int b) {
    app->settings.font_size =
        CLAMP(delta == 0 ? 13 : app->settings.font_size + (f32)delta, 6.0f, 72.0f);
    fontset_set_size(app->fonts, app->settings.font_size * app->scale);
    app_each_tab(app, app->root_pane, tab_reveal);
}

static void quit_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) {
        act_save_all(app, 1, 0);
        bool clean = true;
        for (usize i = 0; i < app->docs.len; i++) clean &= !needs_saving(app->docs.items[i]);
        if (clean) app->quit = true;
    } else if (item->ref == 1) {
        app->quit = true;
    }
}

static void act_quit(App *app, int a, int b) {
    u32 unsaved = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->format_deadline_ns) app_save_now(app, od);
        unsaved += needs_saving(od);
    }
    if (unsaved == 0 || app->peer.buf) {
        app->quit = true;
        return;
    }
    static const char *const choices[] = {"Save all and quit", "Quit without saving", "Cancel"};
    char title[96];
    snprintf(title, sizeof title, "%u file%s unsaved changes", unsaved,
             unsaved == 1 ? " has" : "s have");
    picker_choice(app, title, choices, 3, quit_answer);
}

static const Action k_actions[] = {
    {"move-left", act_move, MOVE_LEFT, 0},
    {"move-right", act_move, MOVE_RIGHT, 0},
    {"move-up", act_move, MOVE_UP, 0},
    {"move-down", act_move, MOVE_DOWN, 0},
    {"move-word-left", act_move, MOVE_WORD_LEFT, 0},
    {"move-word-right", act_move, MOVE_WORD_RIGHT, 0},
    {"move-line-start", act_move, MOVE_LINE_START, 0},
    {"move-line-end", act_move, MOVE_LINE_END, 0},
    {"move-page-up", act_move, MOVE_PAGE_UP, 0},
    {"move-page-down", act_move, MOVE_PAGE_DOWN, 0},
    {"move-document-start", act_move, MOVE_DOC_START, 0},
    {"move-document-end", act_move, MOVE_DOC_END, 0},
    {"select-left", act_move, MOVE_LEFT, 1},
    {"select-right", act_move, MOVE_RIGHT, 1},
    {"select-up", act_move, MOVE_UP, 1},
    {"select-down", act_move, MOVE_DOWN, 1},
    {"select-word-left", act_move, MOVE_WORD_LEFT, 1},
    {"select-word-right", act_move, MOVE_WORD_RIGHT, 1},
    {"select-line-start", act_move, MOVE_LINE_START, 1},
    {"select-line-end", act_move, MOVE_LINE_END, 1},
    {"select-page-up", act_move, MOVE_PAGE_UP, 1},
    {"select-page-down", act_move, MOVE_PAGE_DOWN, 1},
    {"select-document-start", act_move, MOVE_DOC_START, 1},
    {"select-document-end", act_move, MOVE_DOC_END, 1},
    {"select-all", act_select_all, 0, 0},
    {"delete-left", act_delete, MOVE_LEFT, 0},
    {"delete-right", act_delete, MOVE_RIGHT, 0},
    {"delete-word-left", act_delete, MOVE_WORD_LEFT, 0},
    {"delete-word-right", act_delete, MOVE_WORD_RIGHT, 0},
    {"delete-line-start", act_delete, MOVE_LINE_START, 0},
    {"delete-line-end", act_delete, MOVE_LINE_END, 0},
    {"newline", act_newline, 0, 0},
    {"indent", act_tab, 0, 0},
    {"outdent", act_tab, 1, 0},
    {"undo", act_undo, 0, 0},
    {"redo", act_undo, 1, 0},
    {"copy", act_copy, 0, 0},
    {"cut", act_copy, 1, 0},
    {"paste", act_paste, 0, 0},
    {"add-cursor-above", act_add_cursor, -1, 0},
    {"add-cursor-below", act_add_cursor, 1, 0},
    {"select-next-occurrence", act_next_occurrence, 0, 0},
    {"cancel", act_escape, 0, 0},
    {"find", act_find, 0, 0},
    {"replace", act_find, 1, 0},
    {"find-next", act_find_next, 0, 0},
    {"find-previous", act_find_next, 1, 0},
    {"find-confirm", act_find_enter, 0, 0},
    {"replace-all", act_find_enter, 1, 0},
    {"find-switch-field", act_find_switch, 0, 0},
    {"find-toggle-case", act_find_toggle, FIND_CASE, 0},
    {"find-toggle-word", act_find_toggle, FIND_WORD, 0},
    {"find-toggle-regex", act_find_toggle, FIND_REGEX, 0},
    {"toggle-fold", act_fold, 0, 0},
    {"jump-to-bracket", act_bracket, 0, 0},
    {"toggle-wrap", act_wrap, 0, 0},
    {"scroll-up", act_scroll, -1, 0},
    {"scroll-down", act_scroll, 1, 0},
    {"go-to-line", act_go_to_line, 0, 0},
    {"go-to-symbol", act_go_to_symbol, 0, 0},
    {"select-larger-syntax-node", act_select_node, 0, 0},
    {"select-smaller-syntax-node", act_select_node, 1, 0},
    {"save", act_save, 0, 0},
    {"save-as", act_save_as, 0, 0},
    {"save-all", act_save_all, 0, 0},
    {"new-file", act_new_file, 0, 0},
    {"find-file", act_find_file, 0, 0},
    {"command-palette", act_palette, 0, 0},
    {"close-tab", act_close_tab, 0, 0},
    {"next-tab", act_cycle_tab, 1, 0},
    {"previous-tab", act_cycle_tab, -1, 0},
    {"split-right", act_split, UI_ROW, 0},
    {"split-down", act_split, UI_COLUMN, 0},
    {"focus-next-pane", act_next_pane, 0, 0},
    {"toggle-sidebar", act_sidebar, 0, 0},
    {"focus-file-tree", act_focus_tree, 0, 0},
    {"picker-next", act_picker_move, 1, 0},
    {"picker-previous", act_picker_move, -1, 0},
    {"picker-confirm", act_picker_confirm, 0, 0},
    {"tree-next", act_tree_move, 1, 0},
    {"tree-previous", act_tree_move, -1, 0},
    {"tree-expand", act_tree_expand, 1, 0},
    {"tree-collapse", act_tree_expand, 0, 0},
    {"tree-open", act_tree_open, 0, 0},
    {"open-settings", act_open_config, 0, 0},
    {"open-keymap", act_open_config, 1, 0},
    {"font-bigger", act_font, 1, 0},
    {"font-smaller", act_font, -1, 0},
    {"font-reset", act_font, 0, 0},
    {"complete", act_lsp, LSP_COMPLETE, 0},
    {"completion-next", act_completion, 1, 0},
    {"completion-previous", act_completion, -1, 0},
    {"completion-accept", act_lsp, LSP_ACCEPT, 0},
    {"completion-confirm", act_lsp, LSP_ACCEPT, 1}, // a new line when the word is complete
    {"hover", act_lsp, LSP_HOVER, 0},
    {"signature-help", act_lsp, LSP_SIGNATURE, 0},
    {"go-to-definition", act_lsp, LSP_DEFINITION, 0},
    {"go-to-type-definition", act_lsp, LSP_TYPE_DEFINITION, 0},
    {"go-to-implementation", act_lsp, LSP_IMPLEMENTATION, 0},
    {"find-references", act_lsp, LSP_REFERENCES, 0},
    {"language-server-symbols", act_lsp, LSP_SYMBOLS, 0},
    {"rename", act_lsp, LSP_RENAME, 0},
    {"code-actions", act_lsp, LSP_CODE_ACTION, 0},
    {"format-document", act_lsp, LSP_FORMAT, 0},
    {"problems", act_lsp, LSP_PROBLEMS, 0},
    {"next-problem", act_lsp, LSP_PROBLEM_NEXT, 0},
    {"previous-problem", act_lsp, LSP_PROBLEM_NEXT, 1},
    {"go-back", act_lsp, LSP_BACK, 0},
    {"go-forward", act_lsp, LSP_FORWARD, 0},
    {"toggle-inlay-hints", act_lsp, LSP_TOGGLE_HINTS, 0},
    {"restart-language-servers", act_lsp, LSP_RESTART, 0},
    {"menu-next", act_menu, 1, 0},
    {"menu-previous", act_menu, -1, 0},
    {"menu-confirm", act_menu, 0, 0},
    {"open-file", act_file, FILE_OPEN_DIALOG, 0},
    {"open-folder", act_file, FILE_OPEN_FOLDER_DIALOG, 0},
    {"open-recent", act_file, FILE_OPEN_RECENT, 0},
    {"close-other-tabs", act_file, FILE_CLOSE_OTHERS, 0},
    {"close-tabs-to-the-right", act_file, FILE_CLOSE_RIGHT, 0},
    {"close-all-tabs", act_file, FILE_CLOSE_ALL, 0},
    {"tree-new-file", act_file, FILE_NEW, 0},
    {"tree-new-folder", act_file, FILE_NEW_FOLDER, 0},
    {"tree-rename", act_file, FILE_RENAME, 0},
    {"tree-trash", act_file, FILE_TRASH, 0},
    {"copy-path", act_file, FILE_COPY_PATH, 0},
    {"copy-relative-path", act_file, FILE_COPY_RELATIVE_PATH, 0},
    {"reveal-in-file-manager", act_file, FILE_REVEAL, 0},
    {"reveal-in-file-tree", act_file, FILE_REVEAL_IN_TREE, 0},
    {"quit", act_quit, 0, 0},
};

bool app_action_exists(const char *name) {
    for (usize i = 0; i < ARRAY_LEN(k_actions); i++)
        if (!strcmp(k_actions[i].name, name)) return true;
    return !strncmp(name, "open-project:", 13);
}

u32 app_action_count(void) {
    return ARRAY_LEN(k_actions);
}

const char *app_action_name(u32 index) {
    return k_actions[index].name;
}

// "select-next-occurrence" -> "Select next occurrence"
static void action_title(const char *name, char *out, usize cap) {
    usize i = 0;
    for (; name[i] && i + 1 < cap; i++) out[i] = name[i] == '-' ? ' ' : name[i];
    out[i] = 0;
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 32);
}

const char *app_binding_for(App *app, const char *action) {
    for (usize i = 0; i < app->keymap.len; i++)
        if (!strcmp(app->keymap.items[i].action, action)) return app->keymap.items[i].keys;
    return NULL;
}

bool app_run_action(App *app, const char *name) {
    // The one action with an argument: "open-project:/path/to/folder".
    if (!strncmp(name, "open-project:", 13)) {
        app_request_project(app, name + 13);
        return true;
    }
    for (usize i = 0; i < ARRAY_LEN(k_actions); i++) {
        if (strcmp(k_actions[i].name, name) != 0) continue;
        Editor *ed = app_focused_editor(app);
        if (ed) editor_set_time(ed, app->now_ns / 1000000);
        k_actions[i].run(app, k_actions[i].a, k_actions[i].b);
        app->dirty = true;
        return true;
    }
    app_set_status(app, "unknown action \"%s\"", name);
    return false;
}

static const char *focus_context(const App *app) {
    switch (app->focus) {
    case FOCUS_PICKER:
        return "picker";
    case FOCUS_FIND:
    case FOCUS_REPLACE:
        return "find";
    case FOCUS_TREE:
        return "tree";
    default:
        return "editor";
    }
}

static bool dispatch_in(App *app, const char *context, bool only, u32 mods, u32 key) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        if (b->key != key || b->mods != mods) continue;
        if ((b->context[0] || only) && strcmp(b->context, context) != 0) continue;
        if (!b->action[0]) return false; // unbound by the user
        return app_run_action(app, b->action);
    }
    return false;
}

bool app_dispatch_key(App *app, u32 mods, u32 key) {
    // An open context menu takes the keyboard; any other key dismisses it.
    if (app->ctx.open) {
        if (!dispatch_in(app, "menu", true, mods, key)) menus_close(app);
        return true;
    }
    // The completion menu takes a few keys and leaves the rest to the editor.
    if (app->assist.menu.open && app->focus == FOCUS_EDITOR &&
        dispatch_in(app, "completion", true, mods, key))
        return true;
    return dispatch_in(app, focus_context(app), false, mods, key);
}

void app_type_text(App *app, Str s) {
    Editor *ed = app_focused_editor(app);
    if (!ed || s.len == 0 || !utf8_valid(s) || app->focus == FOCUS_TREE) return;
    if (app->focus == FOCUS_PICKER && app->picker.kind == PICK_CHOICE) return;
    if (app->ctx.open) {
        menus_close(app);
        return;
    }
    editor_set_time(ed, app->now_ns / 1000000);
    if (app->focus == FOCUS_EDITOR) {
        editor_type(ed, s);
        assist_typed(app, s);
    } else
        editor_insert(ed, s);
    app->dirty = true;
}

// --- housekeeping ---------------------------------------------------------------

static void check_disk(App *app) {
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->path || app->peer.od == od) continue;
        DiskState state = doc_disk_state(od->doc);
        if (state == DISK_MODIFIED) {
            if (!doc_is_dirty(od->doc)) {
                // Nothing to lose: follow the file.
                if (doc_reload(od->doc)) {
                    config_changed(app, od->path);
                    app->dirty = true;
                }
            } else if (!od->conflict) {
                od->conflict = true;
                app_set_status(app, "%s changed on disk; saving will ask what to do", od->path);
            }
        } else if (state == DISK_DELETED && !od->missing) {
            od->missing = true;
            app_set_status(app, "%s was deleted on disk", od->path);
        } else if (state == DISK_UNCHANGED && od->missing) {
            od->missing = false;
        }
    }
}

static void check_config_files(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    char *settings =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/settings.json", STR_ARG(dir)));
    char *keymap =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/keymap.json", STR_ARG(dir)));
    char *theme = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/themes/%s.json",
                                                  STR_ARG(dir), app->settings.theme));
    bool settings_changed = file_mtime(settings) != app->settings_mtime;
    bool theme_changed = app->theme_mtime != 0 && file_mtime(theme) != app->theme_mtime;
    if (settings_changed) load_settings(app);
    if (settings_changed || theme_changed) app_apply_settings(app);
    if (file_mtime(keymap) != app->keymap_mtime) load_keymap(app);
    scratch_end(scratch);
}

static void share_tick(App *app) {
    if (!app->share) return;
    u64 received = share_received(app->share);
    ShareState state = share_poll(app->share);
    if (share_received(app->share) != received) app->dirty = true;
    if (state == app->share_state) return;
    app->share_state = state;
    if (state == SHARE_CONNECTED && !app->share_od) {
        // The host's file has arrived: show it.
        Document *doc = doc_new(1);
        buf_free(doc->buf);
        doc->buf = share_buffer(app->share);
        OpenDoc *od = doc_add(app, doc, NULL);
        ArenaMark scratch = scratch_begin(NULL);
        od->shared_name = dup_cstr(str_cstr(scratch.arena, share_name(app->share)));
        scratch_end(scratch);
        doc_attach_syntax(app, od);
        app->share_od = od;
        Tab *t = tab_new(app, od);
        array_push(&app->active_pane->tabs, t);
        app_activate(app, app->active_pane, (u32)app->active_pane->tabs.len - 1);
    }
    if (state == SHARE_CONNECTED)
        editor_set_publish_selections(app_view_of(app, app->share_od)->ed, true);
    app_set_status(app, state == SHARE_CONNECTED ? "sharing: connected"
                                                 : "sharing: the other side left");
}

// --- switching project ----------------------------------------------------------

static void switch_project(App *app, const char *path) {
    app_shutdown_workspace(app);
    usize from = offsetof(App, settings), to = offsetof(App, meter);
    memset((char *)app + from, 0, to - from);
    app->drag_divider = NULL;
    app->drag_tab = NULL;
    app->drag_sidebar = false;
    app->untitled_count = 0;
    // What the command line asked for belonged to the first project.
    app->opt.host = app->opt.join = NULL;
    app->opt.demo_peer = false;
    app->opt.start_line = 0;
    app_init_workspace(app, path);
    if (app->fonts) fontset_set_size(app->fonts, app->settings.font_size * app->scale);
    app_set_status(app, "opened %s", app->root);
}

void app_request_project(App *app, const char *path) {
    free(app->pending_project);
    app->pending_project = dup_cstr(path);
    app->switch_confirmed = false;
    app->dirty = true;
}

static char *g_switch_to;

static void switch_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (!g_switch_to || item->ref == 2) return;
    if (item->ref == 0) {
        act_save_all(app, 1, 0);
        for (usize i = 0; i < app->docs.len; i++)
            if (needs_saving(app->docs.items[i])) return; // save-all said what is in the way
    }
    app_request_project(app, g_switch_to);
    app->switch_confirmed = true;
}

static void project_tick(App *app) {
    if (!app->pending_project) return;
    char *path = app->pending_project;
    bool confirmed = app->switch_confirmed;
    app->pending_project = NULL;
    app->switch_confirmed = false;
    char resolved[PATH_MAX];
    bool ok = realpath(path, resolved) && os_file_info(resolved).is_dir;
    if (!ok) app_set_status(app, "%s is not a folder", path);
    free(path);
    if (!ok) return;
    if (!app->no_project && !strcmp(resolved, app->root)) {
        app_set_status(app, "%s is already open", resolved);
        return;
    }
    u32 unsaved = 0;
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->format_deadline_ns) app_save_now(app, od);
        unsaved += needs_saving(od);
    }
    if (unsaved && !confirmed) {
        static const char *const choices[] = {"Save all and open the folder",
                                              "Open the folder without saving", "Cancel"};
        free(g_switch_to);
        g_switch_to = dup_cstr(resolved);
        char title[96];
        snprintf(title, sizeof title, "%u file%s unsaved changes", unsaved,
                 unsaved == 1 ? " has" : "s have");
        picker_choice(app, title, choices, 3, switch_answer);
        return;
    }
    switch_project(app, resolved);
}

void app_path_renamed(App *app, const char *from, const char *to) {
    usize n = strlen(from);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (!od->path || strncmp(od->path, from, n) != 0 || (od->path[n] && od->path[n] != '/'))
            continue;
        ArenaMark scratch = scratch_begin(NULL);
        char *moved =
            dup_cstr(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s%s", to, od->path + n)));
        scratch_end(scratch);
        free(od->path);
        od->path = moved;
        free(od->doc->path);
        od->doc->path = dup_cstr(moved);
        doc_attach_syntax(app, od); // the new name may mean another language
    }
    app_each_tab(app, app->root_pane, tab_apply_settings);
    app->dirty = true;
}

void app_tick(App *app) {
    project_tick(app);
    static u64 last_check_ns, last_session_ns;
    bool fs = atomic_exchange(&app->fs_changed, false);
    if (fs || app->now_ns - last_check_ns > 1000000000ull) {
        last_check_ns = app->now_ns;
        check_disk(app);
        check_config_files(app);
        if (fs) start_scan(app);
    }
    if (app->rescan_wanted && !app->scanning) start_scan(app);
    if (app->now_ns - last_session_ns > 30000000000ull) {
        last_session_ns = app->now_ns;
        app_save_session(app);
    }
    if (app->peer.buf && app->now_ns / 1000000 >= app->peer.next_ms) {
        peer_step(app);
        app->peer.next_ms = app->now_ns / 1000000 + 350;
        app->dirty = true;
    }
    share_tick(app);
    // Syntax trees follow their buffers; a newly installed tree means new colors.
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        syntax_update(od->syntax);
        if (syntax_generation(od->syntax) != od->syntax_seen) {
            od->syntax_seen = syntax_generation(od->syntax);
            app->dirty = true;
        }
    }
    assist_tick(app);
    // Typing in a field updates what it drives.
    if (app->find.open && buf_text_edit_count(app->find.query_buf) != app->find.seen_query_edits)
        find_refresh(app, true);
    if (app->picker.open && buf_text_edit_count(app->picker.buf) != app->picker.seen_edits)
        picker_refresh(app);
    if (app->status[0] && app->now_ns > app->status_until_ns) {
        app->status[0] = 0;
        app->dirty = true;
    }
}

static void wake_window(void *user) {
    window_wake(((App *)user)->window);
}

void app_init_workspace(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    // Built-in grammars, then any the user installed as shared libraries.
    app->languages = registry_new(true);
    registry_load_dir(app->languages,
                      str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/grammars",
                                                      STR_ARG(config_dir(scratch.arena)))));
    const char *start = path ? path : ".";
    app->root = dup_cstr(str_cstr(scratch.arena, project_find_root(scratch.arena, start)));
    // Launched from the Dock or the Finder the working folder is "/": that is
    // not a project. Start with no folder, and relative paths go to the home.
    if (!path && !strcmp(app->root, "/")) {
        const char *home = getenv("HOME");
        free(app->root);
        app->root = dup_cstr(home && *home ? home : "/");
        app->no_project = true;
    }
    assist_init(app);
    load_settings(app);
    load_keymap(app);
    load_theme(app);
    app->sidebar_visible = app->settings.show_sidebar && !app->no_project;
    app->sidebar_w = app->settings.sidebar_width * app->scale;
    app->root_pane = pane_new(NULL);
    app->active_pane = app->root_pane;

    bool is_file = path && !os_file_info(path).is_dir;
    bool restored = false;
    if (!is_file && app->settings.restore_session && !app->opt.no_session)
        restored = restore_session(app);
    if (is_file) {
        // On the command line a path is relative to the working folder, which
        // need not be the project's root.
        char cwd[PATH_MAX];
        const char *full = path;
        if (path[0] != '/' && getcwd(cwd, sizeof cwd))
            full = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", cwd, path));
        Tab *t = app_open_path(app, full);
        if (t && app->opt.start_line > 1)
            editor_set_cursor(t->ed,
                              rope_line_start(buf_text(t->od->doc->buf), app->opt.start_line - 1));
    }
    if (!app_active_tab(app) && !restored) new_untitled(app);
    Tab *t = app_active_tab(app);
    if (t && app->opt.demo_peer) peer_start(app, t);
    if (t && app->opt.host) {
        Str name = base_name(app_display_path(app, t->od, scratch.arena));
        app->share = share_host(app->opt.host, t->od->doc->buf, name, wake_window, app);
        app->share_od = app->share ? t->od : NULL;
    } else if (app->opt.join) {
        app->share = share_join(app->opt.join, wake_window, app);
    }
    if ((app->opt.host || app->opt.join) && !app->share) {
        fprintf(stderr, "wye: sharing: %s\n", strerror(errno));
        app_set_status(app, "sharing: %s", strerror(errno));
    }
    app->focus = FOCUS_EDITOR;

    start_scan(app);
    if (!app->no_project) app->watcher = watch_start(app->root, on_fs_change, app);
    const char *name = strrchr(app->root, '/');
    char title[512];
    snprintf(title, sizeof title, "%s - Wye", name && name[1] ? name + 1 : app->root);
    window_set_title(app->window, app->no_project ? "Wye" : title);
    files_recent_add(app);
    scratch_end(scratch);
}

static void pane_free(App *app, Pane *p) {
    if (!p) return;
    if (p->split) {
        pane_free(app, p->a);
        pane_free(app, p->b);
    }
    for (usize i = 0; i < p->tabs.len; i++) tab_free(app, p->tabs.items[i]);
    array_free(&p->tabs);
    array_free(&p->tab_rects);
    free(p);
}

void app_shutdown_workspace(App *app) {
    app_save_session(app);
    watch_stop(app->watcher);
    pool_wait_idle(app->pool);
    pool_run_main(app->pool); // a scan that just finished hands over its snapshot
    peer_stop(app);
    pane_free(app, app->root_pane);
    share_stop(app);
    assist_shutdown(app);
    menus_shutdown(app);
    array_free(&app->docs);
    project_snapshot_free(app->project);
    FindBar *f = &app->find;
    editor_free(f->query);
    editor_free(f->replace);
    buf_free(f->query_buf);
    buf_free(f->replace_buf);
    editor_free(app->picker.query);
    buf_free(app->picker.buf);
    array_free(&app->picker.items);
    array_free(&app->picker.all);
    map_free(&app->tree.expanded);
    array_free(&app->tree.rows);
    array_free(&app->keymap);
    ui_layout_free(&app->layout);
    registry_free(app->languages);
    free(app->root);
}
