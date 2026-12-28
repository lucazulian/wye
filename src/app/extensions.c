// Extensions: languages, themes and commands added at run time.
//
// What an extension is and how its commands run is in ext/extension.h. Here:
// the installed ones (folders of <config>/extensions), their languages put in
// the registry, their commands as the actions "ext:<extension>.<command>",
// installing and removing, turning them off, the registry they are installed and updated from
// (ext/registry.h), and the panel that lists them.
#include "app/app.h"

#include "browser/search.h"
#include "ext/extension.h"
#include "ext/registry.h"
#include "version.h"
#include "platform/os.h"

#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct Installed {
    char id[64];     // the folder's name
    Extension *ext;  // NULL when it could not be loaded
    char error[240]; // then why; or what part of a loaded one does not work
    bool disabled;   // turned off: listed, its languages, themes and commands not loaded
    bool dev;        // installed for development: loaded from the author's own folder
    char update[64]; // the registry's newer version; empty for none
    char revoked[304]; // why the registry took this version back; empty when it did not
    Array(const Language *) languages;
    RectF rect; // in the panel, last frame
} Installed;

// A folder installed for development: loaded where it is, and again when its files change.
typedef struct DevFolder {
    char path[4096];
    u64 stamp;         // what its files looked like when it was last loaded
    Extension *agreed; // the manifest the person agreed to; a later one may not ask for more
} DevFolder;

// A command, flattened out of its extension.
typedef struct Command {
    u32 owner, index;
    char action[48];
} Command;

struct Extensions {
    Array(Installed) items;
    u64 generation; // grows whenever the list is made again
    Array(Command) commands;
    u32 selected;
    f64 scroll, content_h;
    RectF list;
    u64 asked_ns;       // when the folder dialog was opened; 0 when it is not awaited
    char pending[4096]; // a folder with a grammar, while the person is asked
    bool pending_dev;   // that folder is to be installed for development
    bool asked_dev;     // the folder dialog is for a development install
    Array(DevFolder) dev;
    u64 dev_checked_ns;
    char removing[64];
    // The registry: its entries as last read, and what is on its way.
    Arena *registry_arena;
    Registry registry;
    bool fetching;
    bool asked_alone;      // updates were looked for by themselves in this run
    bool installing_alone; // updates are being installed one after the other, asking nothing
    char alone_after[64];  // the id of the last one tried so
    u32 browsing;          // the entry the person is asked about, in Browse Registry
    char unpacked[4096]; // an archive unpacked for installing, removed once it is done
};

#define MAX_INDEX_BYTES MB(4)
#define MAX_SIGNATURE_BYTES KB(1)
#define MAX_ARCHIVE_BYTES MB(64)

static char *extensions_dir(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/extensions", STR_ARG(config_dir(arena))));
}

// <config>/extensions.json: which installed extensions are turned off.
static char *state_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/extensions.json", STR_ARG(config_dir(arena))));
}

// The extension as the rest of the editor sees it: none when it is turned off.
static const Extension *active(const Installed *it) {
    return it->disabled ? NULL : it->ext;
}

// --- loading --------------------------------------------------------------------

static int name_cmp(const void *a, const void *b) {
    return strcmp(((const Installed *)a)->id, ((const Installed *)b)->id);
}

static void register_languages(App *app, Installed *it) {
    Extension *ext = it->ext;
    ArenaMark scratch = scratch_begin(NULL);
    for (u32 i = 0; i < ext->language_count; i++) {
        const ExtLanguage *l = &ext->languages[i];
        LanguageSpec spec = {.name = l->name,
                             .symbol = l->symbol,
                             .extensions = l->extensions,
                             .filenames = l->filenames,
                             .extension_count = l->extension_count,
                             .filename_count = l->filename_count,
                             .settings = l->settings};
        Str library = l->grammar.len ? extension_file(ext, l->grammar, EXT_LIBRARY_SUFFIX) : S("");
        Str queries = l->queries.len ? extension_file(ext, l->queries, NULL) : S("");
        if (library.len) spec.library = library.ptr;
        if (queries.len) spec.queries_dir = queries.ptr;
        Str error = {0};
        const Language *lang = l->grammar.len && !library.len
                                   ? NULL
                                   : registry_add(app->languages, &spec, scratch.arena, &error);
        if (lang)
            array_push(&it->languages, lang);
        else if (!it->error[0])
            snprintf(it->error, sizeof it->error, "language %.*s: %.*s", STR_ARG(l->name),
                     STR_ARG(error.len ? error : S("its grammar is missing")));
    }
    scratch_end(scratch);
}

static void forget_dev(struct Extensions *x, usize index) {
    extension_free(x->dev.items[index].agreed);
    array_remove(&x->dev, index);
}

static void dev_tick(App *app);

// What a folder's files look like: it changes when one of them is written, added or removed.
static u64 folder_stamp(const char *path) {
    u64 stamp = 1469598103934665603ull;
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        char file[4400];
        snprintf(file, sizeof file, "%s/%s", path, e->d_name);
        FileInfo info = os_file_info(file);
        if (!info.exists) continue;
        u64 parts[] = {str_hash(str_from_cstr(e->d_name)), info.size, (u64)info.mtime_ns};
        for (u32 i = 0; i < ARRAY_LEN(parts); i++) stamp = (stamp ^ parts[i]) * 1099511628211ull;
    }
    if (d) closedir(d);
    return stamp;
}

// The folders installed for development, each in place of an installed copy of the same id.
static void load_dev(App *app) {
    struct Extensions *x = app->ext;
    for (usize i = 0; i < x->dev.len; i++) {
        DevFolder *dev = &x->dev.items[i];
        Installed it = {.dev = true};
        dev->stamp = folder_stamp(dev->path);
        it.ext = extension_load(dev->path, it.error, sizeof it.error);
        Str id = it.ext ? it.ext->id : dev->agreed->id;
        snprintf(it.id, sizeof it.id, "%.*s", STR_ARG(id));
        // What was agreed to is what it may do: a manifest that came to ask for more (after
        // a pull, say) waits for the person to install the folder again.
        if (it.ext && ((it.ext->native && !dev->agreed->native) ||
                       ext_lists_more(&it.ext->permissions, &dev->agreed->permissions))) {
            snprintf(it.error, sizeof it.error,
                     "its manifest asks for more than was agreed to: install the folder again");
            extension_free(it.ext);
            it.ext = NULL;
        }
        for (usize k = 0; k < x->items.len; k++) {
            if (strcmp(x->items.items[k].id, it.id)) continue;
            extension_free(x->items.items[k].ext);
            array_remove(&x->items, k);
            break;
        }
        array_push(&x->items, it);
    }
}

static void load_all(App *app) {
    struct Extensions *x = app->ext;
    x->generation++;
    ArenaMark scratch = scratch_begin(NULL);
    const char *dir = extensions_dir(scratch.arena);
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(((Installed *)0)->id)) continue;
        char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", dir, e->d_name));
        if (!os_file_info(path).is_dir) continue;
        Installed it = {0};
        snprintf(it.id, sizeof it.id, "%s", e->d_name);
        it.ext = extension_load(path, it.error, sizeof it.error);
        // The folder is the identity: actions and settings are named after it.
        if (it.ext && !str_eq(it.ext->id, str_from_cstr(it.id))) {
            snprintf(it.error, sizeof it.error, "its id is \"%.*s\", not the name of its folder",
                     STR_ARG(it.ext->id));
            extension_free(it.ext);
            it.ext = NULL;
        }
        array_push(&x->items, it);
    }
    if (d) closedir(d);
    load_dev(app);
    Str state, *off = NULL;
    u32 offs = os_read_file(scratch.arena, state_file(scratch.arena), &state)
                   ? ext_disabled_parse(state, scratch.arena, &off)
                   : 0;
    for (usize i = 0; i < x->items.len; i++)
        for (u32 k = 0; k < offs; k++)
            if (str_eq(off[k], str_from_cstr(x->items.items[i].id)))
                x->items.items[i].disabled = true;
    scratch_end(scratch);
    if (x->items.len) qsort(x->items.items, x->items.len, sizeof(Installed), name_cmp);
    for (usize i = 0; i < x->items.len; i++) {
        Installed *it = &x->items.items[i];
        if (!active(it)) continue;
        register_languages(app, it);
        for (u32 k = 0; k < it->ext->command_count; k++) {
            Command c = {(u32)i, k, ""};
            snprintf(c.action, sizeof c.action, "ext:%s.%.*s", it->id,
                     STR_ARG(it->ext->commands[k].id));
            array_push(&x->commands, c);
        }
    }
    x->selected = x->items.len ? MIN(x->selected, (u32)x->items.len - 1) : 0;
}

static void unload_all(App *app) {
    struct Extensions *x = app->ext;
    ext_runs_cancel(app, NULL); // none runs a module that is about to be freed
    for (usize i = 0; i < x->items.len; i++) {
        Installed *it = &x->items.items[i];
        for (usize k = 0; k < it->languages.len; k++)
            registry_retire(app->languages, it->languages.items[k]);
        array_free(&it->languages);
        extension_free(it->ext);
    }
    array_clear(&x->items);
    array_clear(&x->commands);
}

static bool was_retired(App *app, const Language *lang) {
    if (!lang) return false;
    for (u32 i = 0; i < registry_count(app->languages); i++)
        if (registry_at(app->languages, i) == lang) return false;
    return true;
}

// Reads the extensions again. Open files follow: one whose language came or
// went gets a new syntax tree, and settings, keys and menus are read again
// because extensions add to all three.
static void reload(App *app) {
    unload_all(app);
    load_all(app);
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->multi || !od->doc) continue;
        if (od->language_chosen && was_retired(app, od->language)) {
            od->language_chosen = false;
            od->language = NULL;
        }
        if (!od->syntax || syntax_language(od->syntax) == app_doc_language(app, od)) continue;
        syntax_free(od->syntax);
        od->syntax = NULL;
        app_wake_doc(app, od);
    }
    app_reload_config(app);
    app->dirty = true;
}

void ext_init(App *app) {
    app->ext = calloc(1, sizeof *app->ext);
    ASSERT(app->ext);
    ext_runs_init(app);
    load_all(app);
}

void ext_shutdown(App *app) {
    struct Extensions *x = app->ext;
    if (!x) return;
    ext_runs_shutdown(app);
    // The registry is freed next, and the languages with it.
    for (usize i = 0; i < x->items.len; i++) {
        array_free(&x->items.items[i].languages);
        extension_free(x->items.items[i].ext);
    }
    array_free(&x->items);
    array_free(&x->commands);
    while (x->dev.len) forget_dev(x, x->dev.len - 1);
    array_free(&x->dev);
    if (x->unpacked[0]) ext_registry_remove_tree(x->unpacked);
    if (x->registry_arena) arena_free(x->registry_arena);
    free(x);
    app->ext = NULL;
}

void ext_configure(App *app, const JsonValue *settings) {
    ext_runs_configure(app, settings);
}

static void updates_tick(App *app);

void ext_tick(App *app) {
    struct Extensions *x = app->ext;
    // A folder dialog that was closed without a choice says nothing: stop
    // waiting, or a folder dropped later would be taken for an extension.
    if (x->asked_ns && app->now_ns - x->asked_ns > 120ull * 1000000000ull) x->asked_ns = 0;
    dev_tick(app);
    updates_tick(app);
    ext_runs_tick(app);
}

// --- what the rest of the editor asks ---------------------------------------------

u64 ext_generation(App *app) {
    return app->ext ? app->ext->generation : 0;
}

u32 ext_installed_count(App *app) {
    return app->ext ? (u32)app->ext->items.len : 0;
}

const Extension *ext_installed(App *app, u32 index, const char **id) {
    const Installed *it = &app->ext->items.items[index];
    *id = it->id;
    return active(it);
}

const JsonValue *ext_lsp_config(App *app, const JsonValue *user, Arena *arena) {
    struct Extensions *x = app->ext;
    u32 count = 0;
    for (usize i = 0; x && i < x->items.len; i++) {
        const Extension *ext = active(&x->items.items[i]);
        for (u32 k = 0; ext && k < ext->language_count; k++) count += ext->languages[k].lsp != NULL;
    }
    if (!count) return user;
    // The extensions' servers first: what the person wrote is applied on top.
    u32 theirs = user && user->type == JSON_OBJECT ? user->member_count : 0;
    JsonValue *merged = arena_alloc(arena, JsonValue);
    merged->type = JSON_OBJECT;
    merged->members = arena_alloc_n(arena, JsonMember, count + theirs);
    for (usize i = 0; i < x->items.len; i++) {
        const Extension *ext = active(&x->items.items[i]);
        for (u32 k = 0; ext && k < ext->language_count; k++) {
            if (!ext->languages[k].lsp) continue;
            merged->members[merged->member_count++] =
                (JsonMember){ext->languages[k].name, (JsonValue *)ext->languages[k].lsp};
        }
    }
    for (u32 i = 0; i < theirs; i++) merged->members[merged->member_count++] = user->members[i];
    return merged;
}

static bool theme_path(App *app, Str name, bool icons, char *out, usize cap) {
    struct Extensions *x = app->ext;
    for (usize i = 0; x && i < x->items.len; i++) {
        Extension *ext = x->items.items[i].disabled ? NULL : x->items.items[i].ext;
        u32 count = !ext ? 0 : icons ? ext->icon_theme_count : ext->theme_count;
        for (u32 k = 0; k < count; k++) {
            const ExtTheme *theme = icons ? &ext->icon_themes[k] : &ext->themes[k];
            if (!str_eq(theme->name, name)) continue;
            Str path = extension_file(ext, theme->path, NULL);
            if (!path.len || path.len >= cap) return false;
            snprintf(out, cap, "%.*s", STR_ARG(path));
            return true;
        }
    }
    return false;
}

bool ext_theme_path(App *app, Str name, char *out, usize cap) {
    return theme_path(app, name, false, out, cap);
}

bool ext_icon_theme_path(App *app, Str name, char *out, usize cap) {
    return theme_path(app, name, true, out, cap);
}

void ext_theme_choices(App *app, bool icons, ThemeChoices *list) {
    struct Extensions *x = app->ext;
    for (usize i = 0; x && i < x->items.len; i++) {
        Extension *ext = x->items.items[i].disabled ? NULL : x->items.items[i].ext;
        u32 count = !ext ? 0 : icons ? ext->icon_theme_count : ext->theme_count;
        for (u32 k = 0; k < count; k++)
            theme_choices_add(list, icons ? ext->icon_themes[k].name : ext->themes[k].name,
                              THEME_ORIGIN_EXTENSION);
    }
}

// --- search providers ---------------------------------------------------------------

// The extension that is on and brings the provider `id`; the first, by name, when two do.
static Extension *search_owner(App *app, const char *id) {
    struct Extensions *x = app->ext;
    for (usize i = 0; x && i < x->items.len; i++) {
        Extension *ext = x->items.items[i].disabled ? NULL : x->items.items[i].ext;
        for (u32 k = 0; ext && k < ext->search_provider_count; k++)
            if (str_eq(ext->search_providers[k].id, str_from_cstr(id))) return ext;
    }
    return NULL;
}

// A search keeps the provider it started with, not the extension: it is looked for again at
// each call, since extensions are removed and read again while a search is under way.
static bool search_request(const WebSearchProvider *p, Str query, u32 count, Arena *arena,
                           Str *path, Str *error) {
    Extension *ext = search_owner(p->user, p->id);
    if (ext)
        return extension_search_request(ext, str_from_cstr(p->id), query, count, arena, path,
                                        error);
    *error = S("its extension is no longer installed");
    return false;
}

static bool search_results(const WebSearchProvider *p, Str body, Arena *arena,
                           WebSearchResult **out, u32 *count, Str *error) {
    Extension *ext = search_owner(p->user, p->id);
    ExtSearchResult *found = NULL;
    *out = NULL, *count = 0;
    if (!ext) {
        *error = S("its extension is no longer installed");
        return false;
    }
    if (!extension_search_results(ext, str_from_cstr(p->id), body, arena, &found, count, error))
        return false;
    *out = arena_alloc_n(arena, WebSearchResult, *count + 1);
    for (u32 i = 0; i < *count; i++)
        (*out)[i] = (WebSearchResult){found[i].title, found[i].url, found[i].extract};
    return true;
}

u32 ext_search_providers(App *app, WebSearchProvider *out, u32 cap) {
    struct Extensions *x = app->ext;
    u32 n = 0;
    for (usize i = 0; x && i < x->items.len; i++) {
        const Extension *ext = active(&x->items.items[i]);
        for (u32 k = 0; ext && k < ext->search_provider_count && n < cap; k++) {
            const ExtSearchProvider *sp = &ext->search_providers[k];
            bool twice = false;
            for (u32 j = 0; j < n; j++) twice |= str_eq(sp->id, str_from_cstr(out[j].id));
            if (twice) continue;
            WebSearchProvider *p = &out[n++];
            *p = (WebSearchProvider){
                .user = app, .request = search_request, .results = search_results};
            snprintf(p->id, sizeof p->id, "%.*s", STR_ARG(sp->id));
            snprintf(p->title, sizeof p->title, "%.*s", STR_ARG(sp->title));
            snprintf(p->host, sizeof p->host, "%.*s", STR_ARG(sp->host));
            snprintf(p->key_header, sizeof p->key_header, "%.*s", STR_ARG(sp->key_header));
            snprintf(p->key_env, sizeof p->key_env, "%.*s", STR_ARG(sp->key_env));
        }
    }
    return n;
}

u32 ext_command_count(App *app) {
    return app->ext ? (u32)app->ext->commands.len : 0;
}

bool ext_command_at(App *app, u32 index, ExtCommandInfo *out) {
    struct Extensions *x = app->ext;
    if (!x || index >= x->commands.len) return false;
    const Command *c = &x->commands.items[index];
    const Extension *ext = x->items.items[c->owner].ext;
    const ExtCommand *cmd = &ext->commands[c->index];
    *out = (ExtCommandInfo){0};
    out->action = c->action;
    snprintf(out->title, sizeof out->title, "%.*s", STR_ARG(cmd->title));
    snprintf(out->owner, sizeof out->owner, "%.*s", STR_ARG(ext->name));
    snprintf(out->keys, sizeof out->keys, "%.*s", STR_ARG(cmd->keys));
    snprintf(out->menu, sizeof out->menu, "%.*s", STR_ARG(cmd->menu));
    return true;
}

static const Command *find_command(App *app, const char *name) {
    struct Extensions *x = app->ext;
    for (usize i = 0; x && i < x->commands.len; i++)
        if (!strcmp(x->commands.items[i].action + 4, name)) return &x->commands.items[i];
    return NULL;
}

bool ext_action_exists(App *app, const char *name) {
    return find_command(app, name) != NULL;
}

// --- running a command ------------------------------------------------------------

bool ext_run_action(App *app, const char *name) {
    const Command *c = find_command(app, name);
    if (!c) return false;
    const Installed *it = &app->ext->items.items[c->owner];
    const ExtCommand *cmd = &it->ext->commands[c->index];
    ext_runs_start(app, it->ext, it->id, cmd->function, cmd->title);
    return true;
}

// --- installing and removing ------------------------------------------------------

static void install_from(App *app, const char *folder, bool agreed);
static void install_dev(App *app, const char *folder, bool agreed);

// The archive unpacked for an installation from the registry, once it is not needed.
static void forget_download(struct Extensions *x) {
    if (!x->unpacked[0]) return;
    ext_registry_remove_tree(x->unpacked);
    x->unpacked[0] = 0;
}

static void native_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref != 0)
        forget_download(app->ext);
    else if (app->ext->pending_dev)
        install_dev(app, app->ext->pending, true);
    else
        install_from(app, app->ext->pending, true);
}

static void mark_updates(App *app);

// What the person is asked before an extension that can do more than edit is installed: the
// native code it brings, and each program, host and action its manifest declares.
static void ask_to_install(App *app, const char *folder, const char *id) {
    static const char *const choices[] = {"Install", "Cancel"};
    ArenaMark scratch = scratch_begin(NULL);
    char unused[8];
    Extension *ext = extension_load(folder, unused, sizeof unused);
    Str may = ext ? ext_permissions_text(scratch.arena, &ext->permissions) : S("");
    // A grammar is a shared library and a language server a program: both run as Wye
    // does, with no sandbox.
    const char *native = ext && ext->native
                             ? "brings native code (a grammar or a language server), not sandboxed"
                             : "";
    char title[700];
    snprintf(title, sizeof title, "\"%s\" %s%s%s%.*s. Install it?", id, native,
             native[0] && may.len ? ", and " : "", may.len ? "asks to " : "", STR_ARG(may));
    extension_free(ext);
    scratch_end(scratch);
    snprintf(app->ext->pending, sizeof app->ext->pending, "%s", folder);
    app_ask(app, title, choices, 2, native_answer);
}

// Loads a folder where it is, for its author: built again, it is loaded again.
static void install_dev(App *app, const char *folder, bool agreed) {
    struct Extensions *x = app->ext;
    char resolved[PATH_MAX], error[300];
    Extension *ext =
        realpath(folder, resolved) ? extension_load(resolved, error, sizeof error) : NULL;
    if (!ext) {
        app_set_status(app, "not installed: %s",
                       realpath(folder, resolved) ? error : "no such folder");
        return;
    }
    if (ext_asks_more(ext, NULL) && !agreed) {
        char id[64];
        snprintf(id, sizeof id, "%.*s", STR_ARG(ext->id));
        extension_free(ext);
        x->pending_dev = true;
        ask_to_install(app, resolved, id);
        return;
    }
    for (usize i = x->dev.len; i-- > 0;)
        if (!strcmp(x->dev.items[i].path, resolved) || str_eq(x->dev.items[i].agreed->id, ext->id))
            forget_dev(x, i);
    DevFolder dev = {.agreed = ext};
    snprintf(dev.path, sizeof dev.path, "%s", resolved);
    array_push(&x->dev, dev);
    char id[64];
    snprintf(id, sizeof id, "%.*s", STR_ARG(ext->id));
    reload(app);
    for (usize i = 0; i < x->items.len; i++)
        if (!strcmp(x->items.items[i].id, id)) x->selected = (u32)i;
    app_set_status(app, "installed %s for development: it is loaded again when its files change",
                   id);
    if (!app_side_shown(app, SIDE_EXTENSIONS))
        app_toggle_side(app, SIDE_EXTENSIONS, FOCUS_EXTENSIONS);
}

void ext_install_dev_folder(App *app, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    // A relative folder is one of the project's.
    if (path[0] != '/' && app->root)
        path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", app->root, path));
    install_dev(app, path, false);
    scratch_end(scratch);
}

// A folder installed for development whose files changed is loaded again.
static void dev_tick(App *app) {
    struct Extensions *x = app->ext;
    if (!x->dev.len || app->now_ns - x->dev_checked_ns < 500ull * 1000000ull) return;
    x->dev_checked_ns = app->now_ns;
    for (usize i = 0; i < x->dev.len; i++) {
        if (folder_stamp(x->dev.items[i].path) == x->dev.items[i].stamp) continue;
        char id[64];
        snprintf(id, sizeof id, "%.*s", STR_ARG(x->dev.items[i].agreed->id));
        reload(app);
        const char *why = "";
        for (usize k = 0; k < x->items.len; k++)
            if (!strcmp(x->items.items[k].id, id)) why = x->items.items[k].error;
        if (why[0])
            app_set_status(app, "%s was not loaded again: %s", id, why);
        else
            app_set_status(app, "loaded %s again", id);
        return;
    }
}

static void install_from(App *app, const char *folder, bool agreed) {
    struct Extensions *x = app->ext;
    x->pending_dev = false;
    ArenaMark scratch = scratch_begin(NULL);
    const char *dir = extensions_dir(scratch.arena);
    char id[64], error[300];
    bool asks = false, replaced = false;
    // The version installed before, to say what changed.
    char before[64] = "";
    bool ok = extension_install(folder, dir, agreed, id, sizeof id, &asks, error, sizeof error);
    for (usize i = 0; id[0] && i < x->items.len; i++)
        if (!strcmp(x->items.items[i].id, id) && x->items.items[i].ext)
            snprintf(before, sizeof before, "%.*s", STR_ARG(x->items.items[i].ext->version));
    char *target = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", dir, id));
    if (!ok && asks && !agreed) {
        ask_to_install(app, folder, id);
        scratch_end(scratch);
        return;
    }
    if (!ok && id[0] && os_file_info(target).exists) {
        // A newer copy of one that is installed: the old one goes to the Trash.
        if (platform_trash(target)) {
            replaced = true;
            // What was compared with the copy that just left needs no second question.
            bool unused;
            ok = extension_install(folder, dir, true, id, sizeof id, &unused, error, sizeof error);
        }
    }
    forget_download(x);
    if (!ok) {
        app_set_status(app, "not installed: %s", error);
        scratch_end(scratch);
        return;
    }
    reload(app);
    mark_updates(app);
    for (usize i = 0; i < x->items.len; i++)
        if (!strcmp(x->items.items[i].id, id)) x->selected = (u32)i;
    const Installed *it = x->items.len ? &x->items.items[x->selected] : NULL;
    Str now = it && it->ext ? it->ext->version : S("");
    int order = ext_version_compare(now, str_from_cstr(before));
    if (it && it->error[0])
        app_set_status(app, "installed %s, but %s", id, it->error);
    else if (replaced && before[0] && order < 0)
        app_set_status(app, "replaced %s %s with the older %.*s; the previous copy is in the Trash",
                       id, before, STR_ARG(now));
    else if (replaced && before[0] && order > 0)
        app_set_status(app, "updated %s from %s to %.*s; the previous copy is in the Trash", id,
                       before, STR_ARG(now));
    else
        app_set_status(
            app, replaced ? "updated %s; the previous copy is in the Trash" : "installed %s", id);
    if (!app_side_shown(app, SIDE_EXTENSIONS))
        app_toggle_side(app, SIDE_EXTENSIONS, FOCUS_EXTENSIONS);
    scratch_end(scratch);
}

bool ext_take_folder(App *app, const char *path) {
    struct Extensions *x = app->ext;
    if (!x || !x->asked_ns) return false;
    x->asked_ns = 0;
    if (x->asked_dev)
        install_dev(app, path, false);
    else
        install_from(app, path, false);
    return true;
}

void ext_install_folder(App *app, const char *path) {
    // A relative folder is one of the project's.
    if (path[0] != '/' && app->root) {
        ArenaMark scratch = scratch_begin(NULL);
        install_from(app, str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", app->root, path)),
                     false);
        scratch_end(scratch);
        return;
    }
    install_from(app, path, false);
}

static void remove_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Extensions *x = app->ext;
    if (item->ref != 0 || !extension_id_ok(str_from_cstr(x->removing))) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(
        scratch.arena, str_fmt(scratch.arena, "%s/%s", extensions_dir(scratch.arena), x->removing));
    // Unloaded first: nothing of it is in use when its files go.
    unload_all(app);
    bool ok = platform_trash(path);
    if (ok) ext_runs_forget(app, x->removing);
    reload(app);
    app_set_status(app, ok ? "moved the extension %s to the Trash" : "cannot remove %s",
                   x->removing);
    scratch_end(scratch);
}

static const Installed *selected(App *app) {
    struct Extensions *x = app->ext;
    return x->selected < x->items.len ? &x->items.items[x->selected] : NULL;
}

// Why the index is read: to list it, to look for updates when asked or by itself (FETCH_ALONE,
// which says nothing unless it finds something), to update one extension.
enum { FETCH_BROWSE, FETCH_CHECK, FETCH_ALONE, FETCH_UPDATE };
static void fetch_index(App *app, int purpose, const char *id);
static void toggle(App *app);

bool ext_enabled(App *app, const char *action) {
    if (!strncmp(action, "ext:", 4)) {
        // A command of the first API can only work on the active document.
        const Command *c = find_command(app, action + 4);
        return c && (app->ext->items.items[c->owner].ext->api >= 2 || ext_runs_has_document(app));
    }
    if (!strcmp(action, "remove-extension"))
        return app_side_shown(app, SIDE_EXTENSIONS) && selected(app) != NULL;
    if (!strcmp(action, "extension-next") || !strcmp(action, "extension-previous"))
        return app->win->focus == FOCUS_EXTENSIONS;
    if (!strcmp(action, "toggle-extension"))
        return app_side_shown(app, SIDE_EXTENSIONS) && selected(app) != NULL;
    if (!strcmp(action, "update-extension")) {
        const Installed *it = selected(app);
        return app_side_shown(app, SIDE_EXTENSIONS) && it && it->update[0];
    }
    if (!strcmp(action, "browse-extensions") || !strcmp(action, "check-extension-updates"))
        return app->settings.extension_registry[0] != 0;
    return true;
}

void act_ext(App *app, int what, int b) {
    struct Extensions *x = app->ext;
    switch (what) {
    case EXT_PANEL:
        app_toggle_side(app, SIDE_EXTENSIONS, FOCUS_EXTENSIONS);
        break;
    case EXT_INSTALL:
    case EXT_INSTALL_DEV: {
        if (app->opt.hidden) {
            app_set_status(app, "no dialogs without a window: use %s:<folder>",
                           what == EXT_INSTALL ? "install-extension" : "install-extension-dev");
            break;
        }
        const char *home = getenv("HOME");
        x->asked_dev = what == EXT_INSTALL_DEV;
        x->asked_ns = MAX(app->now_ns, 1);
        window_open_dialog(app->win->window, true, home && *home ? home : app->root);
        break;
    }
    case EXT_RELOAD:
        reload(app);
        app_set_status(app, "%zu extension%s", x->items.len, x->items.len == 1 ? "" : "s");
        break;
    case EXT_REMOVE: {
        const Installed *it = selected(app);
        if (!it || !app_side_shown(app, SIDE_EXTENSIONS)) {
            app_set_status(app, "choose an extension in the Extensions panel first");
            break;
        }
        // Only folders this panel listed, by a name that cannot be a path.
        if (!extension_id_ok(str_from_cstr(it->id))) {
            app_set_status(app, "\"%s\" is not the name of an extension: remove the folder by hand",
                           it->id);
            break;
        }
        if (it->dev) {
            // The folder is its author's: it is let go, not moved anywhere.
            char id[64];
            snprintf(id, sizeof id, "%s", it->id);
            for (usize i = x->dev.len; i-- > 0;)
                if (str_eq(x->dev.items[i].agreed->id, str_from_cstr(id))) forget_dev(x, i);
            ext_runs_forget(app, id);
            reload(app);
            app_set_status(app, "%s is no longer loaded; its folder was left as it is", id);
            break;
        }
        static const char *const choices[] = {"Move to Trash", "Cancel"};
        char title[160];
        snprintf(title, sizeof title, "Move the extension %s to the Trash?", it->id);
        snprintf(x->removing, sizeof x->removing, "%s", it->id);
        app_ask(app, title, choices, 2, remove_answer);
        break;
    }
    case EXT_MOVE:
        if (!x->items.len) break;
        x->selected = (u32)CLAMP((i64)x->selected + b, 0, (i64)x->items.len - 1);
        break;
    case EXT_BROWSE:
        fetch_index(app, FETCH_BROWSE, NULL);
        break;
    case EXT_CHECK_UPDATES:
        fetch_index(app, FETCH_CHECK, NULL);
        break;
    case EXT_UPDATE: {
        const Installed *it = selected(app);
        if (!it || !app_side_shown(app, SIDE_EXTENSIONS)) {
            app_set_status(app, "choose an extension in the Extensions panel first");
            break;
        }
        // The index again: what it says now is what gets installed.
        fetch_index(app, FETCH_UPDATE, it->id);
        break;
    }
    case EXT_TOGGLE:
        toggle(app);
        break;
    }
    app->dirty = true;
}

// --- turning off ------------------------------------------------------------------

// Writes <config>/extensions.json with `id` turned off or on (NULL: as they are) and what
// is remembered of the registries as the file has it, `seen` changed when given.
static bool write_state(App *app, const char *id, bool off, const RegistrySeen *changed) {
    struct Extensions *x = app->ext;
    ArenaMark scratch = scratch_begin(NULL);
    Str *ids = arena_alloc_n(scratch.arena, Str, x->items.len + 1);
    u32 n = 0;
    for (usize i = 0; i < x->items.len; i++) {
        const Installed *it = &x->items.items[i];
        bool is = id && !strcmp(it->id, id) ? off : it->disabled;
        if (is && extension_id_ok(str_from_cstr(it->id)))
            ids[n++] = str_dup(scratch.arena, str_from_cstr(it->id));
    }
    Str state;
    RegistrySeen *seen = NULL;
    u32 seen_count = os_read_file(scratch.arena, state_file(scratch.arena), &state)
                         ? ext_seen_parse(state, scratch.arena, &seen)
                         : 0;
    if (changed) *ext_seen_of(scratch.arena, &seen, &seen_count, changed->index) = *changed;
    bool ok = os_write_file(state_file(scratch.arena),
                            ext_state_write(scratch.arena, ids, n, seen, seen_count));
    if (!ok) app_set_status(app, "cannot write %s", state_file(scratch.arena));
    scratch_end(scratch);
    return ok;
}

static void toggle(App *app) {
    const Installed *sel = selected(app);
    if (!sel || !app_side_shown(app, SIDE_EXTENSIONS)) {
        app_set_status(app, "choose an extension in the Extensions panel first");
        return;
    }
    char id[64];
    snprintf(id, sizeof id, "%s", sel->id);
    bool off = !sel->disabled;
    if (!write_state(app, id, off, NULL)) return;
    reload(app);
    mark_updates(app);
    app_set_status(app, off ? "turned %s off" : "turned %s on", id);
}

// --- the registry ----------------------------------------------------------------------

// The index's address: relative paths from the project's folder.
static Str registry_url(App *app, Arena *arena) {
    Str url = str_from_cstr(app->settings.extension_registry);
    if (!url.len || url.ptr[0] == '/' || str_find(url, S("://")) != STR_NPOS) return url;
    if (url.len > 1 && url.ptr[0] == '~' && url.ptr[1] == '/' && getenv("HOME"))
        return str_fmt(arena, "%s%.*s", getenv("HOME"), (int)(url.len - 1), url.ptr + 1);
    return str_fmt(arena, "%s/%.*s", app->root ? app->root : ".", STR_ARG(url));
}

static const RegistryEntry *entry_of(struct Extensions *x, const char *id) {
    for (u32 i = 0; i < x->registry.count; i++)
        if (str_eq(x->registry.entries[i].id, str_from_cstr(id))) return &x->registry.entries[i];
    return NULL;
}

// What the registry says of what is installed: a newer version, a version taken back.
static void mark_updates(App *app) {
    struct Extensions *x = app->ext;
    for (usize i = 0; i < x->items.len; i++) {
        Installed *it = &x->items.items[i];
        it->update[0] = it->revoked[0] = 0;
        const RegistryEntry *e = entry_of(x, it->id);
        if (e && it->ext && ext_version_compare(e->version, it->ext->version) > 0)
            snprintf(it->update, sizeof it->update, "%.*s", STR_ARG(e->version));
        // A folder under development is its author's own, whatever its id and version.
        Str why = it->ext && !it->dev
                      ? ext_registry_revoked(&x->registry, it->ext->id, it->ext->version)
                      : S("");
        snprintf(it->revoked, sizeof it->revoked, "%.*s", STR_ARG(why));
    }
}

// Turns off what is installed of the versions the registry took back. Returns how many.
static u32 turn_revoked_off(App *app) {
    struct Extensions *x = app->ext;
    char said[400] = "";
    u32 n = 0;
    for (usize i = 0; i < x->items.len; i++) {
        const Installed *it = &x->items.items[i];
        if (!it->revoked[0] || it->disabled) continue;
        char id[64];
        snprintf(id, sizeof id, "%s", it->id);
        snprintf(said, sizeof said, "turned %s %.*s off: the registry revoked it: %s", id,
                 STR_ARG(it->ext->version), it->revoked);
        if (!write_state(app, id, true, NULL)) return n;
        // The list is made again: this one is off in it, and the loop goes on from here.
        reload(app);
        mark_updates(app);
        n++;
    }
    if (n) app_set_status(app, "%s", said);
    return n;
}

typedef struct FetchJob {
    App *app;
    int purpose;
    char id[64]; // FETCH_UPDATE: which one
    char url[1200];
    char key[65]; // the key the index must be signed with; empty for none
    RegistryHost host;
    Arena *arena;
    Registry registry;
    bool ok;
    char error[400];
} FetchJob;

static void install_entry(App *app, const RegistryEntry *e, bool alone);

// What an entry may do and where it comes from, as the person reads it before installing.
static Str entry_facts(Arena *arena, const RegistryEntry *e) {
    Str may = ext_permissions_text(arena, &e->permissions);
    Str out = e->native ? S("native code, not sandboxed") : S("");
    if (may.len)
        out = str_fmt(arena, "%.*s%smay %.*s", STR_ARG(out), out.len ? "; " : "", STR_ARG(may));
    if (!out.len) out = S("asks for no permissions");
    out = str_fmt(arena, "%.*s. License: %.*s.", STR_ARG(out),
                  STR_ARG(e->license.len ? e->license : S("not said")));
    if (e->repository.len)
        out = str_fmt(arena, "%.*s Repository: %.*s.", STR_ARG(out), STR_ARG(e->repository));
    return out;
}

static void browse_confirmed(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Extensions *x = app->ext;
    if (item->ref == 0 && x->browsing < x->registry.count)
        install_entry(app, &x->registry.entries[x->browsing], false);
}

// The entry chosen: what it may do, its license and its repository, before anything is fetched.
static void browse_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct Extensions *x = app->ext;
    if (item->ref >= x->registry.count) return;
    static const char *const choices[] = {"Install", "Cancel"};
    const RegistryEntry *e = &x->registry.entries[item->ref];
    ArenaMark scratch = scratch_begin(NULL);
    char title[900];
    snprintf(title, sizeof title, "Install %.*s %.*s? It %.*s", (int)MIN(e->name.len, 100),
             e->name.ptr, STR_ARG(e->version), STR_ARG(entry_facts(scratch.arena, e)));
    scratch_end(scratch);
    x->browsing = item->ref;
    app_ask(app, title, choices, 2, browse_confirmed);
}

static void browse(App *app) {
    struct Extensions *x = app->ext;
    picker_open_list(app, "Install an extension from the registry\xe2\x80\xa6", browse_answer);
    array_clear(&app->win->picker.all); // what an earlier list left
    app->win->picker.two_lines = true;
    app->win->picker.search_sub = true; // found by its description as by its name
    for (u32 i = 0; i < x->registry.count; i++) {
        const RegistryEntry *e = &x->registry.entries[i];
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%.*s", (int)MIN(e->name.len, 200), e->name.ptr);
        snprintf(item.detail, sizeof item.detail, "%.*s", (int)MIN(e->version.len, 60),
                 e->version.ptr);
        // What is installed of it, then what it is.
        char state[96] = "";
        for (usize k = 0; k < x->items.len; k++) {
            const Installed *it = &x->items.items[k];
            if (!str_eq(e->id, str_from_cstr(it->id)) || !it->ext) continue;
            int order = ext_version_compare(e->version, it->ext->version);
            snprintf(state, sizeof state,
                     order > 0 ? "installed %.*s, update available \xe2\x80\xa2 "
                               : "installed \xe2\x80\xa2 ",
                     STR_ARG(it->ext->version));
        }
        bool asks =
            e->permissions.exec_count || e->permissions.net_count || e->permissions.action_count;
        snprintf(item.sub, sizeof item.sub, "%s%s%s%.*s", state,
                 e->native ? "native code \xe2\x80\xa2 " : "",
                 asks ? "asks for permissions \xe2\x80\xa2 " : "",
                 (int)MIN(e->description.len, 120), e->description.ptr);
        array_push(&app->win->picker.all, item);
    }
    app->win->picker.seen_edits = (usize)-1;
    if (!x->registry.count) {
        picker_close(app);
        app_set_status(app, "the registry lists no extensions");
    }
}

// Installs the next update that asks nothing of the person: no native code, no permission
// the installed version does not have. One at a time, in the order of the panel.
static void install_next_alone(App *app) {
    struct Extensions *x = app->ext;
    if (!x->installing_alone || x->fetching) return;
    for (usize i = 0; i < x->items.len; i++) {
        const Installed *it = &x->items.items[i];
        if (strcmp(it->id, x->alone_after) <= 0) continue;
        const RegistryEntry *e = entry_of(x, it->id);
        if (!it->update[0] || !e || !it->ext || it->dev || it->disabled) continue;
        if (e->native || ext_lists_more(&e->permissions, &it->ext->permissions)) continue;
        snprintf(x->alone_after, sizeof x->alone_after, "%s", it->id);
        install_entry(app, e, true);
        return;
    }
    x->installing_alone = false;
}

// The updates there are, as the status bar lists them. Returns how many.
static u32 list_updates(const struct Extensions *x, char *list, usize cap) {
    u32 n = 0;
    usize len = 0;
    list[0] = 0;
    for (usize i = 0; i < x->items.len; i++) {
        const Installed *it = &x->items.items[i];
        if (!it->update[0]) continue;
        n++;
        int k = snprintf(list + len, cap - len, "%s%s %s", len ? ", " : "", it->id, it->update);
        if (k > 0) len = MIN(len + (usize)k, cap - 1);
    }
    return n;
}

// Takes note of an index read: its serial, which may not be lower than one accepted before,
// and, for a look made by itself, the time.
static bool accept_index(App *app, FetchJob *j) {
    ArenaMark scratch = scratch_begin(NULL);
    Str state, index = str_from_cstr(j->url);
    RegistrySeen *seen = NULL;
    u32 count = os_read_file(scratch.arena, state_file(scratch.arena), &state)
                    ? ext_seen_parse(state, scratch.arena, &seen)
                    : 0;
    RegistrySeen now = *ext_seen_of(scratch.arena, &seen, &count, index);
    u64 before = now.serial;
    bool ok = ext_seen_accept(&now, j->registry.serial);
    if (!ok)
        snprintf(j->error, sizeof j->error,
                 "its index is older than the one read before (serial %llu, after %llu)",
                 (unsigned long long)j->registry.serial, (unsigned long long)before);
    if (j->purpose == FETCH_ALONE) now.checked = (u64)time(NULL);
    if (ok && (now.serial != before || j->purpose == FETCH_ALONE))
        ok = write_state(app, NULL, false, &now);
    scratch_end(scratch);
    return ok;
}

static void fetch_done(void *arg) {
    FetchJob *j = arg;
    App *app = j->app;
    struct Extensions *x = app->ext;
    if (!x) { // the workspace went away meanwhile
        arena_free(j->arena);
        free(j);
        return;
    }
    x->fetching = false;
    if (j->ok) j->ok = accept_index(app, j);
    if (!j->ok) {
        // A look nobody asked for says nothing when it finds no registry to read.
        if (j->purpose != FETCH_ALONE || j->error[0] == 'i')
            app_set_status(app, "registry: %s", j->error);
        arena_free(j->arena);
        free(j);
        return;
    }
    if (x->registry_arena) arena_free(x->registry_arena);
    x->registry_arena = j->arena;
    x->registry = j->registry;
    mark_updates(app);
    app_set_status(app, "");
    bool revoked = turn_revoked_off(app) > 0;
    if (j->purpose == FETCH_BROWSE) {
        browse(app);
    } else if (j->purpose == FETCH_CHECK || j->purpose == FETCH_ALONE) {
        char list[300];
        u32 n = list_updates(x, list, sizeof list);
        // What was just turned off is said rather than what is newer, which the panel shows.
        if (n && !revoked)
            app_set_status(app, "%u update%s: %s", n, n == 1 ? "" : "s", list);
        else if (!n && !revoked && j->purpose == FETCH_CHECK)
            app_set_status(app, "every extension is up to date");
        if (n && app->settings.extension_updates == EXTENSION_UPDATES_INSTALL) {
            x->installing_alone = true;
            x->alone_after[0] = 0;
            install_next_alone(app);
        }
    } else {
        const RegistryEntry *e = entry_of(x, j->id);
        if (e)
            install_entry(app, e, false);
        else
            app_set_status(app, "the registry does not list %s", j->id);
    }
    app->dirty = true;
    free(j);
}

// Reads the index and, when the registry has a key, the signature beside it.
static bool fetch_signed(FetchJob *j, const char *tmp, Str *text) {
    if (!ext_registry_fetch(j->url, tmp, MAX_INDEX_BYTES, j->error, sizeof j->error) ||
        !os_read_file(j->arena, tmp, text))
        return false;
    if (!j->key[0]) return true;
    char from[sizeof j->url + 8], why[200] = "";
    Str signature = S("");
    snprintf(from, sizeof from, "%s.sig", j->url);
    if (!ext_registry_fetch(from, tmp, MAX_SIGNATURE_BYTES, why, sizeof why) ||
        !os_read_file(j->arena, tmp, &signature)) {
        snprintf(j->error, sizeof j->error, "its index is not signed: no index.json.sig (%s)", why);
        return false;
    }
    return ext_registry_verify(*text, signature, str_from_cstr(j->key), j->error, sizeof j->error);
}

static void fetch_work(void *arg) {
    FetchJob *j = arg;
    char tmp[] = "/tmp/wye-index-XXXXXX";
    j->arena = arena_new(0);
    if (!os_temp_file(tmp)) {
        snprintf(j->error, sizeof j->error, "cannot write to /tmp");
    } else {
        Str text;
        j->ok =
            fetch_signed(j, tmp, &text) &&
            ext_registry_parse(text, &j->host, j->arena, &j->registry, j->error, sizeof j->error);
        os_remove_file(tmp);
    }
    pool_post_main(j->app->pool, fetch_done, j);
}

static void fetch_index(App *app, int purpose, const char *id) {
    struct Extensions *x = app->ext;
    if (!app->settings.extension_registry[0]) {
        app_set_status(app, "no registry: set \"extension_registry\" in settings.json");
        return;
    }
    if (x->fetching) {
        if (purpose != FETCH_ALONE) app_set_status(app, "the registry is still being read");
        return;
    }
    FetchJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->purpose = purpose;
    j->host = (RegistryHost){EXT_API_VERSION, S(WYE_VERSION), os_platform()};
    snprintf(j->id, sizeof j->id, "%s", id ? id : "");
    ArenaMark scratch = scratch_begin(NULL);
    Str url = registry_url(app, scratch.arena);
    Str key = ext_registry_key_for(url, str_from_cstr(app->settings.extension_registry_key));
    snprintf(j->url, sizeof j->url, "%.*s", (int)MIN(url.len, sizeof j->url - 1), url.ptr);
    snprintf(j->key, sizeof j->key, "%.*s", (int)MIN(key.len, sizeof j->key - 1), key.ptr);
    scratch_end(scratch);
    x->fetching = true;
    if (purpose != FETCH_ALONE) app_set_status(app, "reading the registry\xe2\x80\xa6");
    pool_submit_named(app->pool, "Extension registry", fetch_work, j);
}

// Looks for updates by itself: once a day for a registry, as its record in the state file
// says, and never in a run made for a script, a test or a measurement.
static void updates_tick(App *app) {
    struct Extensions *x = app->ext;
    const Options *o = &app->opt;
    if (x->asked_alone || x->fetching || !app->settings.extension_registry[0]) return;
    if (app->settings.extension_updates == EXTENSION_UPDATES_OFF) return;
    if (o->hidden || o->script || o->screenshot || o->bench_seconds > 0) return;
    x->asked_alone = true;
    ArenaMark scratch = scratch_begin(NULL);
    Str state;
    RegistrySeen *seen = NULL;
    u32 count = os_read_file(scratch.arena, state_file(scratch.arena), &state)
                    ? ext_seen_parse(state, scratch.arena, &seen)
                    : 0;
    u64 checked =
        ext_seen_of(scratch.arena, &seen, &count, registry_url(app, scratch.arena))->checked;
    scratch_end(scratch);
    if (ext_update_due(checked, (u64)time(NULL))) fetch_index(app, FETCH_ALONE, NULL);
}

typedef struct InstallJob {
    App *app;
    char id[64], version[64], sha256[65], url[2100];
    char unpacked[4096], folder[4096];
    bool alone; // an update installed by itself: it may ask nothing
    bool ok;
    char error[300];
} InstallJob;

// Whether the extension unpacked in `folder` asks for more than the installed `id` has: what
// an update installed by itself must leave to the person, whatever the index said of it.
static bool unpacked_asks_more(App *app, const char *folder, const char *id) {
    struct Extensions *x = app->ext;
    char unused[8];
    Extension *ext = extension_load(folder, unused, sizeof unused);
    const Extension *installed = NULL;
    for (usize i = 0; i < x->items.len; i++)
        if (!strcmp(x->items.items[i].id, id)) installed = x->items.items[i].ext;
    bool more = !ext || !installed || ext_asks_more(ext, installed);
    extension_free(ext);
    return more;
}

static void download_done(void *arg) {
    InstallJob *j = arg;
    App *app = j->app;
    struct Extensions *x = app->ext;
    if (!x) {
        if (j->unpacked[0]) ext_registry_remove_tree(j->unpacked);
        free(j);
        return;
    }
    x->fetching = false;
    if (!j->ok) {
        if (j->unpacked[0]) ext_registry_remove_tree(j->unpacked);
        app_set_status(app, "not installed: %s", j->error);
    } else if (j->alone && unpacked_asks_more(app, j->folder, j->id)) {
        ext_registry_remove_tree(j->unpacked);
        app_set_status(app, "%s %s asks for more than the registry said: update it yourself", j->id,
                       j->version);
    } else {
        forget_download(x);
        snprintf(x->unpacked, sizeof x->unpacked, "%s", j->unpacked);
        // By itself it was just checked to ask nothing; otherwise the person is asked about
        // native code and new permissions, as from a folder.
        install_from(app, j->folder, j->alone);
    }
    free(j);
    install_next_alone(app);
}

static void download_work(void *arg) {
    InstallJob *j = arg;
    char tmp[] = "/tmp/wye-extension-XXXXXX";
    if (!os_temp_file(tmp)) {
        snprintf(j->error, sizeof j->error, "cannot write to /tmp");
    } else {
        j->ok =
            ext_registry_fetch(j->url, tmp, MAX_ARCHIVE_BYTES, j->error, sizeof j->error) &&
            ext_registry_unpack(tmp, str_from_cstr(j->sha256), str_from_cstr(j->id),
                                str_from_cstr(j->version), "/tmp", j->unpacked, sizeof j->unpacked,
                                j->folder, sizeof j->folder, j->error, sizeof j->error);
        os_remove_file(tmp);
    }
    pool_post_main(j->app->pool, download_done, j);
}

static void install_entry(App *app, const RegistryEntry *e, bool alone) {
    struct Extensions *x = app->ext;
    if (x->fetching) {
        app_set_status(app, "the registry is still being read");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str url = ext_registry_resolve(scratch.arena, registry_url(app, scratch.arena), e->archive);
    if (!url.len) {
        app_set_status(app, "the registry gives %.*s an address Wye does not fetch",
                       STR_ARG(e->id));
        scratch_end(scratch);
        return;
    }
    InstallJob *j = calloc(1, sizeof *j);
    ASSERT(j);
    j->app = app;
    j->alone = alone;
    snprintf(j->id, sizeof j->id, "%.*s", STR_ARG(e->id));
    snprintf(j->version, sizeof j->version, "%.*s", STR_ARG(e->version));
    snprintf(j->sha256, sizeof j->sha256, "%.*s", STR_ARG(e->sha256));
    snprintf(j->url, sizeof j->url, "%.*s", (int)MIN(url.len, sizeof j->url - 1), url.ptr);
    scratch_end(scratch);
    x->fetching = true;
    app_set_status(app, "downloading %s %s\xe2\x80\xa6", j->id, j->version);
    pool_submit_named(app->pool, "Extension download", download_work, j);
}

Str ext_permissions_summary(App *app, Arena *arena) {
    struct Extensions *x = app->ext;
    Str out = S("");
    for (usize i = 0; x && i < x->items.len; i++) {
        const Installed *it = &x->items.items[i];
        Str may = it->ext ? ext_permissions_text(arena, &it->ext->permissions) : S("");
        if (may.len)
            out = str_fmt(arena, "%.*s%s%s may %.*s", STR_ARG(out), out.len ? "\n" : "", it->id,
                          STR_ARG(may));
    }
    return out;
}

Str ext_summary(App *app, Arena *arena) {
    struct Extensions *x = app->ext;
    Str out = S("");
    for (usize i = 0; x && i < x->items.len; i++) {
        const Installed *it = &x->items.items[i];
        Str version = it->ext ? it->ext->version : S("?");
        out =
            str_fmt(arena, "%.*s%s%s %.*s%s%s%s%s%s", STR_ARG(out), i ? ", " : "", it->id,
                    STR_ARG(version), it->dev ? " (development)" : "", it->disabled ? " (off)" : "",
                    it->update[0] ? " (update " : "", it->update, it->update[0] ? ")" : "");
        if (it->revoked[0]) out = str_fmt(arena, "%.*s (revoked: %s)", STR_ARG(out), it->revoked);
    }
    return out;
}

// --- the panel ----------------------------------------------------------------------

Editor *ext_editor(App *app) {
    UNUSED(app);
    return NULL;
}

// Draws text over as many lines as it needs, at most `max_lines`, breaking at
// spaces when it can. Returns the number of lines.
static u32 draw_wrapped(App *app, Str text, f32 x, f32 y, f32 w, u32 max_lines, Color color,
                        bool draw) {
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    u32 lines = 0;
    while (text.len && lines < max_lines) {
        // The longest prefix that fits, cut between characters.
        usize fit = text.len;
        while (fit > 1 && text_width(app->win->ui_fonts, str_sub(text, 0, fit)) > w) {
            fit--;
            while (fit > 1 && ((u8)text.ptr[fit] & 0xC0) == 0x80) fit--;
        }
        usize cut = fit;
        if (fit < text.len) {
            usize space = fit;
            while (space > 0 && text.ptr[space - 1] != ' ') space--;
            if (space > fit / 2) cut = space;
        }
        if (draw)
            draw_text(app->win->renderer, app->win->ui_fonts, str_sub(text, 0, cut), x,
                      y + (f32)lines * m.line_height + m.baseline, color, x, x + w);
        text = str_trim(str_sub(text, cut, text.len));
        lines++;
    }
    return lines;
}

// One extension's block. With draw == false it only measures. Returns its height.
static f32 item_block(App *app, const Installed *it, RectF at, bool draw) {
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    Renderer *r = app->win->renderer;
    f32 pad = px(app, UI_PANEL_PAD), x = at.x + pad, w = at.w - 2 * pad, y = at.y + px(app, 5);
    ArenaMark scratch = scratch_begin(NULL);
    const Extension *ext = it->ext;
    if (draw) {
        Str name = ext ? ext->name : str_from_cstr(it->id);
        f32 after = draw_text_styled(r, app->win->ui_fonts, name, x, y + m.baseline,
                                     ext ? g_theme.text : g_theme.bad, x, x + w, FONT_BOLD);
        if (ext && ext->version.len)
            after = draw_text(r, app->win->ui_fonts, ext->version, after + m.space_width,
                              y + m.baseline, g_theme.dim, x, x + w);
        if (it->disabled)
            after = draw_text(r, app->win->ui_fonts, S("off"), after + m.space_width,
                              y + m.baseline, g_theme.warn, x, x + w);
        if (it->update[0]) {
            char note[96];
            snprintf(note, sizeof note, "update: %s", it->update);
            draw_text(r, app->win->ui_fonts, str_from_cstr(note), after + m.space_width,
                      y + m.baseline, g_theme.accent, x, x + w);
        }
    }
    y += m.line_height;
    if (ext && ext->description.len)
        y +=
            (f32)draw_wrapped(app, ext->description, x, y, w, 3, g_theme.dim, draw) * m.line_height;
    if (ext) {
        // What it brings, one line per kind.
        ByteBuf line = {0};
        for (int kind = 0; kind < 4; kind++) {
            static const char *const labels[] = {
                "Languages: ", "Themes: ", "Icon themes: ", "Commands: "};
            u32 count = kind == 0   ? ext->language_count
                        : kind == 1 ? ext->theme_count
                        : kind == 2 ? ext->icon_theme_count
                                    : ext->command_count;
            if (!count) continue;
            array_clear(&line);
            for (u32 i = 0; i < count; i++) {
                Str s = kind == 0   ? ext->languages[i].name
                        : kind == 1 ? ext->themes[i].name
                        : kind == 2 ? ext->icon_themes[i].name
                                    : ext->commands[i].title;
                if (i) array_append(&line, (const u8 *)", ", 2);
                array_append(&line, (const u8 *)s.ptr, s.len);
                if (kind != 3) continue;
                char action[48], keys[32];
                snprintf(action, sizeof action, "ext:%s.%.*s", it->id,
                         STR_ARG(ext->commands[i].id));
                menus_keys(app, action, keys, sizeof keys);
                if (!keys[0]) continue;
                Str shown = str_fmt(scratch.arena, " (%s)", keys);
                array_append(&line, (const u8 *)shown.ptr, shown.len);
            }
            f32 label_w = text_width(app->win->ui_fonts, str_from_cstr(labels[kind]));
            if (draw)
                draw_text(r, app->win->ui_fonts, str_from_cstr(labels[kind]), x, y + m.baseline,
                          g_theme.dim, x, x + w);
            y += (f32)draw_wrapped(app, (Str){(const char *)line.items, line.len}, x + label_w, y,
                                   w - label_w, 4, g_theme.text, draw) *
                 m.line_height;
        }
        array_free(&line);
    }
    if (it->error[0])
        y += (f32)draw_wrapped(app, str_from_cstr(it->error), x, y, w, 5, g_theme.bad, draw) *
             m.line_height;
    if (it->revoked[0]) {
        Str line = str_fmt(scratch.arena, "Revoked by the registry: %s", it->revoked);
        y += (f32)draw_wrapped(app, line, x, y, w, 4, g_theme.bad, draw) * m.line_height;
    }
    Str may = ext ? ext_permissions_text(scratch.arena, &ext->permissions) : S("");
    if (may.len) {
        Str line = str_fmt(scratch.arena, "May %.*s", STR_ARG(may));
        y += (f32)draw_wrapped(app, line, x, y, w, 4, g_theme.dim, draw) * m.line_height;
    }
    // Its handlers that failed, each once however often it ran.
    Str failures = ext_runs_failures(app, it->id, scratch.arena);
    while (failures.len) {
        usize end = str_find_char(failures, '\n');
        Str line = end == STR_NPOS ? failures : str_sub(failures, 0, end);
        failures = end == STR_NPOS ? S("") : str_sub(failures, end + 1, failures.len);
        y += (f32)draw_wrapped(app, line, x, y, w, 3, g_theme.bad, draw) * m.line_height;
    }
    scratch_end(scratch);
    return y + px(app, 6) - at.y;
}

void ext_panel_draw(App *app, RectF area) {
    struct Extensions *x = app->ext;
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    f32 pad = px(app, UI_PANEL_PAD);
    x->list = area;
    if (!x->items.len) {
        f32 y = area.y + px(app, 4);
        y += (f32)draw_wrapped(app, S("No extensions installed."), area.x + pad, y,
                               area.w - 2 * pad, 2, g_theme.dim, true) *
             m.line_height;
        draw_wrapped(app, S("Wye > Extensions > Install Extension from Folder… adds one."),
                     area.x + pad, y + px(app, 4), area.w - 2 * pad, 4, g_theme.dim, true);
        return;
    }
    // Heights first: the selection must be kept in sight before anything is drawn.
    f32 total = 0, sel_top = 0, sel_h = 0;
    for (usize i = 0; i < x->items.len; i++) {
        f32 h = item_block(app, &x->items.items[i], (RectF){area.x, 0, area.w, 0}, false);
        if (i == x->selected) sel_top = total, sel_h = h;
        total += h;
    }
    x->content_h = total;
    if (app->win->focus == FOCUS_EXTENSIONS) {
        if (sel_top < x->scroll) x->scroll = sel_top;
        if (sel_top + sel_h > x->scroll + area.h) x->scroll = sel_top + sel_h - area.h;
    }
    x->scroll = CLAMP(x->scroll, 0, MAX((f64)total - area.h, 0));
    gfx_clip(r, &area);
    f32 y = area.y - (f32)floor(x->scroll);
    for (usize i = 0; i < x->items.len; i++) {
        Installed *it = &x->items.items[i];
        f32 h = item_block(app, it, (RectF){area.x, y, area.w, 0}, false);
        it->rect = (RectF){area.x, y, area.w, h};
        if (y + h >= area.y && y <= area.y + area.h) {
            if (i == x->selected && app->win->focus == FOCUS_EXTENSIONS)
                gfx_rect(r, it->rect, g_theme.selection);
            item_block(app, it, it->rect, true);
            if (i + 1 < x->items.len)
                gfx_rect(r, (RectF){area.x + pad, y + h - 1, area.w - 2 * pad, ui_hair(app)},
                         g_theme.panel_border);
        }
        y += h;
    }
    scrollbar_draw(app, x, area, x->scroll, MAX((f64)total - area.h, 0), 0, 0);
    gfx_clip(r, NULL);
}

static void select_at(App *app, f32 px_x, f32 px_y) {
    struct Extensions *x = app->ext;
    for (usize i = 0; i < x->items.len; i++)
        if (rect_contains(x->items.items[i].rect, px_x, px_y)) x->selected = (u32)i;
}

void ext_panel_click(App *app, const Event *ev) {
    select_at(app, ev->x, ev->y);
    app->win->focus = FOCUS_EXTENSIONS;
    app->dirty = true;
}

void ext_panel_scroll(App *app, f64 dy) {
    struct Extensions *x = app->ext;
    x->scroll = CLAMP(x->scroll + dy, 0, MAX(x->content_h - x->list.h, 0));
    app->dirty = true;
}

void ext_panel_context(App *app, const Event *ev) {
    static const MenuRowDef rows[] = {
        {"Turn Extension Off or On", "toggle-extension"},
        {"Update Extension", "update-extension"},
        {"Remove Extension", "remove-extension"},
        {"-", NULL},
        {"Browse Registry…", "browse-extensions"},
        {"Check for Updates", "check-extension-updates"},
        {"Reload Extensions", "reload-extensions"},
        {"Install Extension from Folder…", "install-extension"},
        {"Install Extension for Development…", "install-extension-dev"},
    };
    select_at(app, ev->x, ev->y);
    app->win->focus = FOCUS_EXTENSIONS;
    menus_open_rows(app, ev->x, ev->y, rows, ARRAY_LEN(rows));
}
