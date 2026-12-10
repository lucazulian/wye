// Extensions: languages, themes and commands added at run time (phase 13).
//
// What an extension is and how its commands run is in ext/extension.h. Here:
// the installed ones (folders of <config>/extensions), their languages put in
// the registry, their commands as the actions "ext:<extension>.<command>",
// installing and removing, and the panel that lists them.
#include "app/app.h"

#include "ext/extension.h"
#include "platform/os.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct Installed {
    char id[64];     // the folder's name
    Extension *ext;  // NULL when it could not be loaded
    char error[240]; // then why; or what part of a loaded one does not work
    Array(const Language *) languages;
    RectF rect; // in the panel, last frame
} Installed;

// A command, flattened out of its extension.
typedef struct Command {
    u32 owner, index;
    char action[48];
} Command;

struct Extensions {
    Array(Installed) items;
    Array(Command) commands;
    u32 selected;
    f64 scroll, content_h;
    RectF list;
    u64 asked_ns;       // when the folder dialog was opened; 0 when it is not awaited
    char pending[4096]; // a folder with a grammar, while the person is asked
    char removing[64];
};

static f32 px(const App *app, f32 points) {
    return roundf(points * app->scale);
}

static char *extensions_dir(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/extensions", STR_ARG(config_dir(arena))));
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

static void load_all(App *app) {
    struct Extensions *x = app->ext;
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
    scratch_end(scratch);
    if (x->items.len) qsort(x->items.items, x->items.len, sizeof(Installed), name_cmp);
    for (usize i = 0; i < x->items.len; i++) {
        Installed *it = &x->items.items[i];
        if (!it->ext) continue;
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
    load_all(app);
}

void ext_shutdown(App *app) {
    struct Extensions *x = app->ext;
    if (!x) return;
    // The registry is freed next, and the languages with it.
    for (usize i = 0; i < x->items.len; i++) {
        array_free(&x->items.items[i].languages);
        extension_free(x->items.items[i].ext);
    }
    array_free(&x->items);
    array_free(&x->commands);
    free(x);
    app->ext = NULL;
}

void ext_configure(App *app, const JsonValue *settings) {
    UNUSED(app);
    UNUSED(settings);
}

void ext_tick(App *app) {
    struct Extensions *x = app->ext;
    // A folder dialog that was closed without a choice says nothing: stop
    // waiting, or a folder dropped later would be taken for an extension.
    if (x->asked_ns && app->now_ns - x->asked_ns > 120ull * 1000000000ull) x->asked_ns = 0;
}

// --- what the rest of the editor asks ---------------------------------------------

const JsonValue *ext_lsp_config(App *app, const JsonValue *user, Arena *arena) {
    struct Extensions *x = app->ext;
    u32 count = 0;
    for (usize i = 0; x && i < x->items.len; i++) {
        const Extension *ext = x->items.items[i].ext;
        for (u32 k = 0; ext && k < ext->language_count; k++) count += ext->languages[k].lsp != NULL;
    }
    if (!count) return user;
    // The extensions' servers first: what the person wrote is applied on top.
    u32 theirs = user && user->type == JSON_OBJECT ? user->member_count : 0;
    JsonValue *merged = arena_alloc(arena, JsonValue);
    merged->type = JSON_OBJECT;
    merged->members = arena_alloc_n(arena, JsonMember, count + theirs);
    for (usize i = 0; i < x->items.len; i++) {
        const Extension *ext = x->items.items[i].ext;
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
        Extension *ext = x->items.items[i].ext;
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

typedef struct RunHost {
    App *app;
    Tab *tab;
    const char *id;
} RunHost;

// Commands work on a file's text, not on a list of excerpts or a terminal.
static Tab *command_tab(App *app) {
    Tab *t = app_text_tab(app);
    return t && !t->od->multi ? t : NULL;
}

static bool host_document(void *user, Arena *arena, ExtDocument *out) {
    RunHost *h = user;
    Tab *t = h->tab;
    if (!t) return false;
    out->text = rope_to_str(buf_text(editor_buffer(t->ed)), arena);
    out->path = str_from_cstr(t->od->path ? t->od->path : "");
    const Language *lang = app_doc_language(h->app, t->od);
    out->language = lang ? language_name(lang) : S("");
    u32 n = editor_sel_count(t->ed);
    ExtRange *ranges = arena_alloc_n(arena, ExtRange, n + 1);
    SelRange primary = editor_primary(t->ed);
    u32 count = 0;
    ranges[count++] = (ExtRange){primary.start, primary.end};
    for (u32 i = 0; i < n; i++) {
        SelRange s = editor_sel(t->ed, i);
        if (s.start == primary.start && s.end == primary.end) continue;
        ranges[count++] = (ExtRange){s.start, s.end};
    }
    out->selections = ranges;
    out->selection_count = count;
    return true;
}

static bool host_apply(void *user, const Replacement *edits, u32 count) {
    RunHost *h = user;
    if (!h->tab) return false;
    editor_set_time(h->tab->ed, h->app->now_ns / 1000000);
    editor_apply(h->tab->ed, edits, count);
    return true;
}

static void host_message(void *user, Str text) {
    RunHost *h = user;
    app_set_status(h->app, "%.*s", STR_ARG(text));
}

static void host_log(void *user, Str text) {
    RunHost *h = user;
    fprintf(stderr, "wye: [%s] %.*s\n", h->id, STR_ARG(text));
}

bool ext_run_action(App *app, const char *name) {
    const Command *c = find_command(app, name);
    if (!c) return false;
    Installed *it = &app->ext->items.items[c->owner];
    RunHost run = {app, command_tab(app), it->id};
    ExtHost host = {&run, host_document, host_apply, host_message, host_log};
    char error[240];
    if (!extension_run(it->ext, it->ext->commands[c->index].id, &host, NULL, error, sizeof error))
        app_set_status(app, "%s", error);
    app->dirty = true;
    return true;
}

// --- installing and removing ------------------------------------------------------

static void install_from(App *app, const char *folder, bool allow_native);

static void native_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) install_from(app, app->ext->pending, true);
}

static void install_from(App *app, const char *folder, bool allow_native) {
    struct Extensions *x = app->ext;
    ArenaMark scratch = scratch_begin(NULL);
    const char *dir = extensions_dir(scratch.arena);
    char id[64], error[300];
    bool native = false, replaced = false;
    bool ok =
        extension_install(folder, dir, allow_native, id, sizeof id, &native, error, sizeof error);
    char *target = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", dir, id));
    if (!ok && native && !allow_native) {
        // A grammar is a shared library and a language server a program: both run
        // as Wye does, with no sandbox.
        static const char *const choices[] = {"Install", "Cancel"};
        char title[200];
        snprintf(title, sizeof title,
                 "\"%s\" brings native code (a grammar or a language server), not sandboxed. "
                 "Install it?",
                 id);
        snprintf(x->pending, sizeof x->pending, "%s", folder);
        app_ask(app, title, choices, 2, native_answer);
        scratch_end(scratch);
        return;
    }
    if (!ok && id[0] && os_file_info(target).exists) {
        // A newer copy of one that is installed: the old one goes to the Trash.
        if (platform_trash(target)) {
            replaced = true;
            ok = extension_install(folder, dir, allow_native, id, sizeof id, &native, error,
                                   sizeof error);
        }
    }
    if (!ok) {
        app_set_status(app, "not installed: %s", error);
        scratch_end(scratch);
        return;
    }
    reload(app);
    for (usize i = 0; i < x->items.len; i++)
        if (!strcmp(x->items.items[i].id, id)) x->selected = (u32)i;
    const Installed *it = x->items.len ? &x->items.items[x->selected] : NULL;
    if (it && it->error[0])
        app_set_status(app, "installed %s, but %s", id, it->error);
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
    install_from(app, path, false);
    return true;
}

void ext_install_folder(App *app, const char *path) {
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
    reload(app);
    app_set_status(app, ok ? "moved the extension %s to the Trash" : "cannot remove %s",
                   x->removing);
    scratch_end(scratch);
}

static const Installed *selected(App *app) {
    struct Extensions *x = app->ext;
    return x->selected < x->items.len ? &x->items.items[x->selected] : NULL;
}

bool ext_enabled(App *app, const char *action) {
    if (!strncmp(action, "ext:", 4)) return command_tab(app) != NULL;
    if (!strcmp(action, "remove-extension"))
        return app_side_shown(app, SIDE_EXTENSIONS) && selected(app) != NULL;
    if (!strcmp(action, "extension-next") || !strcmp(action, "extension-previous"))
        return app->focus == FOCUS_EXTENSIONS;
    return true;
}

void act_ext(App *app, int what, int b) {
    struct Extensions *x = app->ext;
    switch (what) {
    case EXT_PANEL:
        app_toggle_side(app, SIDE_EXTENSIONS, FOCUS_EXTENSIONS);
        break;
    case EXT_INSTALL: {
        if (app->opt.hidden) {
            app_set_status(app, "no dialogs without a window: use install-extension:<folder>");
            break;
        }
        const char *home = getenv("HOME");
        x->asked_ns = MAX(app->now_ns, 1);
        window_open_dialog(app->window, true, home && *home ? home : app->root);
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
    }
    app->dirty = true;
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
    FontMetrics m = fontset_metrics(app->ui_fonts);
    u32 lines = 0;
    while (text.len && lines < max_lines) {
        // The longest prefix that fits, cut between characters.
        usize fit = text.len;
        while (fit > 1 && text_width(app->ui_fonts, str_sub(text, 0, fit)) > w) {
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
            draw_text(app->renderer, app->ui_fonts, str_sub(text, 0, cut), x,
                      y + (f32)lines * m.line_height + m.baseline, color, x, x + w);
        text = str_trim(str_sub(text, cut, text.len));
        lines++;
    }
    return lines;
}

// One extension's block. With draw == false it only measures. Returns its height.
static f32 item_block(App *app, const Installed *it, RectF at, bool draw) {
    FontMetrics m = fontset_metrics(app->ui_fonts);
    Renderer *r = app->renderer;
    f32 pad = px(app, 10), x = at.x + pad, w = at.w - 2 * pad, y = at.y + px(app, 5);
    ArenaMark scratch = scratch_begin(NULL);
    const Extension *ext = it->ext;
    if (draw) {
        Str name = ext ? ext->name : str_from_cstr(it->id);
        f32 after = draw_text_styled(r, app->ui_fonts, name, x, y + m.baseline,
                                     ext ? g_theme.text : g_theme.bad, x, x + w, FONT_BOLD);
        if (ext && ext->version.len)
            draw_text(r, app->ui_fonts, ext->version, after + m.space_width, y + m.baseline,
                      g_theme.dim, x, x + w);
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
            f32 label_w = text_width(app->ui_fonts, str_from_cstr(labels[kind]));
            if (draw)
                draw_text(r, app->ui_fonts, str_from_cstr(labels[kind]), x, y + m.baseline,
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
    scratch_end(scratch);
    return y + px(app, 6) - at.y;
}

void ext_panel_draw(App *app, RectF area) {
    struct Extensions *x = app->ext;
    Renderer *r = app->renderer;
    FontMetrics m = fontset_metrics(app->ui_fonts);
    f32 pad = px(app, 10);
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
    if (app->focus == FOCUS_EXTENSIONS) {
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
            if (i == x->selected && app->focus == FOCUS_EXTENSIONS)
                gfx_rect(r, it->rect, g_theme.selection);
            item_block(app, it, it->rect, true);
            if (i + 1 < x->items.len)
                gfx_rect(r, (RectF){area.x + pad, y + h - 1, area.w - 2 * pad, MAX(1, px(app, 1))},
                         g_theme.panel_border);
        }
        y += h;
    }
    gfx_clip(r, NULL);
}

static void select_at(App *app, f32 px_x, f32 px_y) {
    struct Extensions *x = app->ext;
    for (usize i = 0; i < x->items.len; i++)
        if (rect_contains(x->items.items[i].rect, px_x, px_y)) x->selected = (u32)i;
}

void ext_panel_click(App *app, const Event *ev) {
    select_at(app, ev->x, ev->y);
    app->focus = FOCUS_EXTENSIONS;
    app->dirty = true;
}

void ext_panel_scroll(App *app, f64 dy) {
    struct Extensions *x = app->ext;
    x->scroll = CLAMP(x->scroll + dy, 0, MAX(x->content_h - x->list.h, 0));
    app->dirty = true;
}

void ext_panel_context(App *app, const Event *ev) {
    static const MenuRowDef rows[] = {
        {"Remove Extension", "remove-extension"},
        {"-", NULL},
        {"Reload Extensions", "reload-extensions"},
        {"Install Extension from Folder…", "install-extension"},
    };
    select_at(app, ev->x, ev->y);
    app->focus = FOCUS_EXTENSIONS;
    menus_open_rows(app, ev->x, ev->y, rows, ARRAY_LEN(rows));
}
