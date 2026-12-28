#include "ext/extension.h"

#include "base/array.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/config.h"
#include "workspace/icon_theme.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    MAX_MANIFEST = 1 << 20,
    MAX_MODULE_FILE = 16 << 20,
    MAX_THEME_FILE = 1 << 20,
    MAX_LANGUAGES = 32,
    MAX_THEMES = 64,
    MAX_ICON_THEMES = 16,
    MAX_COMMANDS = 200,
    MAX_SEARCH_PROVIDERS = 8,
    MAX_WORDS = 64,
    MAX_ACTION = 47, // "ext:<id>.<command>" fits where actions are kept
    MAX_INSTALL_FILES = 2000,
    MAX_INSTALL_DEPTH = 12,
    MAX_EDITS = 100000,
    MAX_MESSAGE = 300,
    MAX_LOG = 4096,
    MAX_SEARCH_BODY = 2 << 20,
    MAX_SEARCH_QUERY = 1000,
};
static const u64 k_max_install_bytes = 64ull << 20;
static const u64 k_max_inserted = 64ull << 20;

// --- the manifest -----------------------------------------------------------------

typedef struct Check {
    char *error;
    usize cap;
    bool failed;
} Check;

static bool bad(Check *c, const char *fmt, ...) WYE_PRINTF(2, 3);
static bool bad(Check *c, const char *fmt, ...) {
    if (!c->failed && c->error && c->cap) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(c->error, c->cap, fmt, args);
        va_end(args);
    }
    c->failed = true;
    return false;
}

static bool in_set(char ch, const char *extra) {
    return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || (ch && strchr(extra, ch));
}

static bool word_ok(Str s, usize max, const char *extra) {
    if (!s.len || s.len > max) return false;
    for (usize i = 0; i < s.len; i++)
        if (!in_set(s.ptr[i], extra)) return false;
    return true;
}

bool extension_id_ok(Str id) {
    return word_ok(id, 24, "-") && id.ptr[0] != '-';
}

// Text shown to the person: one line, no control characters.
static bool line_ok(Str s, usize max) {
    if (s.len > max) return false;
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7F) return false;
    return true;
}

bool extension_path_ok(Str path) {
    if (!path.len || path.len > 200 || path.ptr[0] == '/') return false;
    usize start = 0;
    for (usize i = 0; i <= path.len; i++) {
        if (i < path.len) {
            u8 ch = (u8)path.ptr[i];
            if (ch < 0x20 || ch == 0x7F || ch == '\\') return false;
            if (ch != '/') continue;
        }
        Str part = str_sub(path, start, i);
        if (!part.len || str_eq(part, S(".")) || str_eq(part, S(".."))) return false;
        start = i + 1;
    }
    return true;
}

static Str member(Check *c, const JsonValue *obj, const char *key, const char *where, bool needed) {
    const JsonValue *v = json_get(obj, key);
    if (!v) {
        if (needed) bad(c, "%s: \"%s\" is missing", where, key);
        return (Str){0};
    }
    if (v->type != JSON_STRING) {
        bad(c, "%s: \"%s\" must be a string", where, key);
        return (Str){0};
    }
    return v->string;
}

static const JsonValue *list(Check *c, const JsonValue *obj, const char *key, u32 max) {
    const JsonValue *v = json_get(obj, key);
    if (!v) return NULL;
    if (v->type != JSON_ARRAY) {
        bad(c, "\"%s\" must be a list", key);
        return NULL;
    }
    if (v->item_count > max) {
        bad(c, "\"%s\" has more than %u entries", key, max);
        return NULL;
    }
    return v;
}

// File extensions and file names: short, and never a path.
static Str *words(Check *c, Arena *arena, const JsonValue *obj, const char *key, const char *where,
                  u32 *count) {
    const JsonValue *v = list(c, obj, key, MAX_WORDS);
    *count = 0;
    if (!v) return NULL;
    Str *out = arena_alloc_n(arena, Str, v->item_count + 1);
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        if (!s.len || s.len > 64 || !line_ok(s, 64) || str_find_char(s, '/') != STR_NPOS) {
            bad(c, "%s: \"%s\" has an entry that is not a file name", where, key);
            return NULL;
        }
        out[(*count)++] = s;
    }
    return out;
}

static void parse_language(Check *c, Extension *ext, const JsonValue *v, ExtLanguage *lang) {
    lang->name = member(c, v, "name", "a language", true);
    if (c->failed) return;
    if (!word_ok(lang->name, 31, "_")) {
        bad(c, "the language name \"%.*s\" must be made of a-z, 0-9 and _",
            (int)MIN(lang->name.len, 40), lang->name.ptr);
        return;
    }
    char where[64];
    snprintf(where, sizeof where, "language %.*s", STR_ARG(lang->name));
    lang->extensions = words(c, ext->arena, v, "extensions", where, &lang->extension_count);
    lang->filenames = words(c, ext->arena, v, "filenames", where, &lang->filename_count);
    lang->grammar = member(c, v, "grammar", where, false);
    lang->symbol = member(c, v, "symbol", where, false);
    lang->queries = member(c, v, "queries", where, false);
    if (c->failed) return;
    if (lang->grammar.len && !extension_path_ok(lang->grammar))
        bad(c, "%s: the grammar's path leaves the extension's folder", where);
    if (lang->queries.len && !extension_path_ok(lang->queries))
        bad(c, "%s: the queries' path leaves the extension's folder", where);
    for (usize i = 0; i < lang->symbol.len; i++) {
        char ch = lang->symbol.ptr[i];
        if (lang->symbol.len > 64 || !(in_set(ch, "_") || (ch >= 'A' && ch <= 'Z')))
            bad(c, "%s: \"symbol\" is not the name of a function", where);
    }
    if (lang->grammar.len) ext->native = true;

    lang->settings.use_tabs = -1;
    const JsonValue *tab = json_get(v, "tab_width"), *indent = json_get(v, "indent_width");
    if (tab) lang->settings.tab_width = (u32)CLAMP(json_int(tab, 0), 1, 16);
    if (indent) lang->settings.indent_width = (u32)CLAMP(json_int(indent, 0), 1, 16);
    const JsonValue *tabs = json_get(v, "use_tabs");
    if (tabs && tabs->type == JSON_BOOL) lang->settings.use_tabs = tabs->boolean ? 1 : 0;
    language_read_comments(&lang->settings, v);

    const JsonValue *lsp = json_get(v, "lsp");
    if (!lsp) return;
    const JsonValue *command = json_get(lsp, "command");
    bool ok = lsp->type == JSON_OBJECT && command && command->type == JSON_ARRAY &&
              command->item_count > 0 && command->item_count <= 32;
    for (u32 i = 0; ok && i < command->item_count; i++) {
        Str arg = json_str(command->items[i], S(""));
        ok = command->items[i]->type == JSON_STRING && (i > 0 || arg.len) && arg.len < 1024 &&
             memchr(arg.ptr, 0, arg.len) == NULL;
    }
    if (!ok)
        bad(c, "%s: \"lsp\" needs a \"command\", a list of strings", where);
    else {
        lang->lsp = lsp;
        ext->native = true; // a program Wye starts, outside the sandbox
    }
}

// A built-in theme wins over an extension's of the same name, which would never be seen.
static bool theme_name_builtin(Str name) {
    for (u32 i = 0; theme_builtin_name(i); i++)
        if (str_eq(name, str_from_cstr(theme_builtin_name(i)))) return true;
    return false;
}

static void parse_theme(Check *c, const JsonValue *v, ExtTheme *theme) {
    theme->name = member(c, v, "name", "a theme", true);
    theme->path = member(c, v, "path", "a theme", true);
    if (c->failed) return;
    // The name is typed in settings.json and is not a path.
    bool ok = theme->name.len && theme->name.len <= 48;
    for (usize i = 0; ok && i < theme->name.len; i++) {
        char ch = theme->name.ptr[i];
        ok = in_set(ch, "-_ ") || (ch >= 'A' && ch <= 'Z');
    }
    if (!ok)
        bad(c, "a theme's name must be made of letters, digits, spaces, - and _");
    else if (theme_name_builtin(theme->name))
        bad(c, "the theme name \"%.*s\" is taken", STR_ARG(theme->name));
    else if (!extension_path_ok(theme->path))
        bad(c, "theme %.*s: its path leaves the extension's folder", STR_ARG(theme->name));
}

static void parse_icon_theme(Check *c, const JsonValue *v, ExtTheme *theme) {
    theme->name = member(c, v, "name", "an icon theme", true);
    theme->path = member(c, v, "path", "an icon theme", true);
    if (c->failed) return;
    if (!icon_theme_name_ok(theme->name))
        bad(c, "an icon theme's name must be made of letters, digits, spaces, ., - and _");
    else if (str_eq(theme->name, S(ICON_THEME_BUILTIN)))
        bad(c, "the icon theme name \"%.*s\" is taken", STR_ARG(theme->name));
    else if (!extension_path_ok(theme->path))
        bad(c, "icon theme %.*s: its path leaves the extension's folder", STR_ARG(theme->name));
}

static void parse_command(Check *c, Extension *ext, const JsonValue *v, ExtCommand *cmd) {
    cmd->id = member(c, v, "id", "a command", true);
    cmd->title = member(c, v, "title", "a command", true);
    if (c->failed) return;
    if (!word_ok(cmd->id, 40, "-_") || cmd->id.ptr[0] == '-' ||
        4 + ext->id.len + 1 + cmd->id.len > MAX_ACTION) {
        bad(c, "the command id \"%.*s\" must be short and made of a-z, 0-9, - and _",
            (int)MIN(cmd->id.len, 40), cmd->id.ptr);
        return;
    }
    char where[64];
    snprintf(where, sizeof where, "command %.*s", STR_ARG(cmd->id));
    if (!cmd->title.len || !line_ok(cmd->title, 60))
        bad(c, "%s: it needs a title of one line", where);
    cmd->keys = member(c, v, "keys", where, false);
    cmd->menu = member(c, v, "menu", where, false);
    cmd->function = member(c, v, "function", where, false);
    if (c->failed) return;
    if (!cmd->function.len) {
        // "sort-lines" is the function sort_lines.
        char *name = str_cstr(ext->arena, cmd->id);
        for (char *p = name; *p; p++)
            if (*p == '-') *p = '_';
        cmd->function = str_from_cstr(name);
    }
    for (usize i = 0; i < cmd->function.len; i++) {
        char ch = cmd->function.ptr[i];
        if (cmd->function.len > 64 || !(in_set(ch, "_") || (ch >= 'A' && ch <= 'Z')))
            bad(c, "%s: \"function\" is not the name of a function", where);
    }
    if (cmd->keys.len > 39 || !line_ok(cmd->keys, 39) || str_find_char(cmd->keys, ' ') != STR_NPOS)
        bad(c, "%s: \"keys\" is not a shortcut", where);
    if (cmd->menu.len > 24 || !line_ok(cmd->menu, 24) ||
        str_find_char(cmd->menu, '>') != STR_NPOS || str_starts_with(cmd->menu, S("@")) ||
        !str_eq(str_trim(cmd->menu), cmd->menu))
        bad(c, "%s: \"menu\" is not the name of a menu", where);
}

// A function of the module, as a manifest names it.
static bool function_ok(Str name) {
    if (!name.len || name.len > 64) return false;
    for (usize i = 0; i < name.len; i++)
        if (!(in_set(name.ptr[i], "_") || (name.ptr[i] >= 'A' && name.ptr[i] <= 'Z'))) return false;
    return true;
}

// "name" or "name:port": labels of a-z, 0-9 and -, with a dot between them.
static bool search_host_ok(Str host) {
    usize colon = str_find_char(host, ':');
    Str name = colon == STR_NPOS ? host : str_sub(host, 0, colon);
    if (colon != STR_NPOS) {
        Str port = str_sub(host, colon + 1, host.len);
        u32 value = 0;
        if (!port.len || port.len > 5) return false;
        for (usize i = 0; i < port.len; i++) {
            if (port.ptr[i] < '0' || port.ptr[i] > '9') return false;
            value = value * 10 + (u32)(port.ptr[i] - '0');
        }
        if (!value || value > 65535) return false;
    }
    if (!word_ok(name, 253, "-.") || str_find_char(name, '.') == STR_NPOS) return false;
    for (usize i = 0; i < name.len; i++) {
        bool edge = i == 0 || i + 1 == name.len || name.ptr[i - 1] == '.' || name.ptr[i + 1] == '.';
        if (edge && (name.ptr[i] == '.' || name.ptr[i] == '-')) return false;
    }
    return true;
}

// A header a key may be sent as: a name of its own, not one the request is made of.
static bool key_header_ok(Str name) {
    static const char *const k_taken[] = {"host",       "content-length", "transfer-encoding",
                                          "connection", "user-agent",     "accept"};
    if (!name.len || name.len > 63) return false;
    for (usize i = 0; i < name.len; i++) {
        char ch = name.ptr[i];
        if (!(in_set(ch, "-") || (ch >= 'A' && ch <= 'Z'))) return false;
    }
    for (usize i = 0; i < ARRAY_LEN(k_taken); i++)
        if (name.len == strlen(k_taken[i]) && !strncasecmp(name.ptr, k_taken[i], name.len))
            return false;
    return true;
}

static bool env_name_ok(Str name) {
    if (!name.len || name.len > 63 || (name.ptr[0] >= '0' && name.ptr[0] <= '9')) return false;
    for (usize i = 0; i < name.len; i++) {
        char ch = name.ptr[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    return true;
}

static void parse_search_provider(Check *c, const JsonValue *v, ExtSearchProvider *sp) {
    sp->id = member(c, v, "id", "a search provider", true);
    if (c->failed) return;
    // "none" and "searxng" are what ai.web.search means without an extension.
    if (!extension_id_ok(sp->id) || str_eq(sp->id, S("none")) || str_eq(sp->id, S("searxng"))) {
        bad(c,
            "the search provider id \"%.*s\" must be at most 24 of a-z, 0-9 and -, and "
            "neither none nor searxng",
            (int)MIN(sp->id.len, 40), sp->id.ptr);
        return;
    }
    char where[64];
    snprintf(where, sizeof where, "search provider %.*s", STR_ARG(sp->id));
    sp->title = member(c, v, "title", where, true);
    sp->host = member(c, v, "host", where, true);
    sp->key_header = member(c, v, "key_header", where, false);
    sp->key_env = member(c, v, "key_env", where, false);
    sp->request = member(c, v, "request", where, true);
    sp->results = member(c, v, "results", where, true);
    if (c->failed) return;
    if (!sp->title.len || !line_ok(sp->title, 60))
        bad(c, "%s: it needs a title of one line", where);
    if (!search_host_ok(sp->host))
        bad(c, "%s: \"host\" must be the name of one host, in lower case", where);
    if (!sp->key_header.len != !sp->key_env.len)
        bad(c, "%s: \"key_header\" and \"key_env\" go together", where);
    if (sp->key_header.len && !key_header_ok(sp->key_header))
        bad(c, "%s: \"key_header\" is not a header a key can be sent as", where);
    if (sp->key_env.len && !env_name_ok(sp->key_env))
        bad(c, "%s: \"key_env\" is not the name of an environment variable", where);
    if (!function_ok(sp->request) || !function_ok(sp->results))
        bad(c, "%s: \"request\" and \"results\" must name functions", where);
}

Extension *extension_parse(Str manifest, char *error, usize error_cap) {
    Check c = {error, error_cap, false};
    if (error && error_cap) error[0] = 0;
    if (manifest.len > MAX_MANIFEST) {
        bad(&c, "the manifest is larger than 1 MiB");
        return NULL;
    }
    Arena *arena = arena_new(0);
    Extension *ext = arena_alloc(arena, Extension);
    ext->arena = arena;
    Str json_error = {0};
    const JsonValue *root = json_parse(arena, str_dup(arena, manifest), &json_error);
    if (!root || root->type != JSON_OBJECT) {
        bad(&c, "%.*s", STR_ARG(root ? S("the manifest must be an object") : json_error));
        goto failed;
    }
    ext->id = member(&c, root, "id", "the manifest", true);
    ext->name = member(&c, root, "name", "the manifest", false);
    ext->version = member(&c, root, "version", "the manifest", false);
    ext->description = member(&c, root, "description", "the manifest", false);
    ext->module_path = member(&c, root, "module", "the manifest", false);
    if (c.failed) goto failed;
    if (!extension_id_ok(ext->id)) {
        bad(&c, "the id \"%.*s\" must be at most 24 of a-z, 0-9 and -", (int)MIN(ext->id.len, 40),
            ext->id.ptr);
        goto failed;
    }
    if (!ext->name.len) ext->name = ext->id;
    if (!line_ok(ext->name, 60) || !line_ok(ext->version, 32) || !line_ok(ext->description, 300)) {
        bad(&c, "the name, version or description is too long or has more than one line");
        goto failed;
    }
    if (ext->module_path.len && !extension_path_ok(ext->module_path)) {
        bad(&c, "the module's path leaves the extension's folder");
        goto failed;
    }

    const JsonValue *langs = list(&c, root, "languages", MAX_LANGUAGES);
    const JsonValue *themes = list(&c, root, "themes", MAX_THEMES);
    const JsonValue *icon_themes = list(&c, root, "icon_themes", MAX_ICON_THEMES);
    const JsonValue *commands = list(&c, root, "commands", MAX_COMMANDS);
    const JsonValue *providers = list(&c, root, "search_providers", MAX_SEARCH_PROVIDERS);
    if (c.failed) goto failed;
    ext->languages = arena_alloc_n(arena, ExtLanguage, (langs ? langs->item_count : 0) + 1);
    ext->themes = arena_alloc_n(arena, ExtTheme, (themes ? themes->item_count : 0) + 1);
    ext->icon_themes =
        arena_alloc_n(arena, ExtTheme, (icon_themes ? icon_themes->item_count : 0) + 1);
    ext->commands = arena_alloc_n(arena, ExtCommand, (commands ? commands->item_count : 0) + 1);
    for (u32 i = 0; langs && i < langs->item_count && !c.failed; i++) {
        ExtLanguage *lang = &ext->languages[i];
        parse_language(&c, ext, langs->items[i], lang);
        for (u32 k = 0; k < i && !c.failed; k++)
            if (str_eq(ext->languages[k].name, lang->name))
                bad(&c, "the language %.*s is there twice", STR_ARG(lang->name));
        ext->language_count = i + 1;
    }
    for (u32 i = 0; themes && i < themes->item_count && !c.failed; i++) {
        ExtTheme *theme = &ext->themes[i];
        parse_theme(&c, themes->items[i], theme);
        for (u32 k = 0; k < i && !c.failed; k++)
            if (str_eq(ext->themes[k].name, theme->name))
                bad(&c, "the theme %.*s is there twice", STR_ARG(theme->name));
        ext->theme_count = i + 1;
    }
    for (u32 i = 0; icon_themes && i < icon_themes->item_count && !c.failed; i++) {
        ExtTheme *theme = &ext->icon_themes[i];
        parse_icon_theme(&c, icon_themes->items[i], theme);
        for (u32 k = 0; k < i && !c.failed; k++)
            if (str_eq(ext->icon_themes[k].name, theme->name))
                bad(&c, "the icon theme %.*s is there twice", STR_ARG(theme->name));
        ext->icon_theme_count = i + 1;
    }
    for (u32 i = 0; commands && i < commands->item_count && !c.failed; i++) {
        ExtCommand *cmd = &ext->commands[i];
        parse_command(&c, ext, commands->items[i], cmd);
        for (u32 k = 0; k < i && !c.failed; k++)
            if (str_eq(ext->commands[k].id, cmd->id))
                bad(&c, "the command %.*s is there twice", STR_ARG(cmd->id));
        ext->command_count = i + 1;
    }
    ext->search_providers =
        arena_alloc_n(arena, ExtSearchProvider, (providers ? providers->item_count : 0) + 1);
    for (u32 i = 0; providers && i < providers->item_count && !c.failed; i++) {
        ExtSearchProvider *sp = &ext->search_providers[i];
        parse_search_provider(&c, providers->items[i], sp);
        for (u32 k = 0; k < i && !c.failed; k++)
            if (str_eq(ext->search_providers[k].id, sp->id))
                bad(&c, "the search provider %.*s is there twice", STR_ARG(sp->id));
        ext->search_provider_count = i + 1;
    }
    if (!c.failed && (ext->command_count || ext->search_provider_count) && !ext->module_path.len)
        bad(&c, "commands and search providers need a \"module\", the WebAssembly file that "
                "implements them");
    if (c.failed) goto failed;
    return ext;
failed:
    arena_free(arena);
    return NULL;
}

void extension_free(Extension *ext) {
    if (!ext) return;
    wasm_module_free(ext->module);
    arena_free(ext->arena);
}

Str extension_file(Extension *ext, Str relative, const char *suffix) {
    if (!ext->dir.len || !extension_path_ok(relative)) return (Str){0};
    char resolved[PATH_MAX];
    char *path = str_cstr(ext->arena, str_fmt(ext->arena, "%.*s/%.*s%s", STR_ARG(ext->dir),
                                              STR_ARG(relative), suffix ? suffix : ""));
    // A link could lead anywhere: what counts is where the file really is.
    if (!realpath(path, resolved)) return (Str){0};
    Str real = str_from_cstr(resolved);
    if (!str_starts_with(real, ext->dir) || real.len <= ext->dir.len ||
        real.ptr[ext->dir.len] != '/')
        return (Str){0};
    return str_dup(ext->arena, real);
}

static bool read_limited(Arena *arena, const char *path, u64 max, Str *out) {
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir && info.size <= max && os_read_file(arena, path, out);
}

// --- the command API ----------------------------------------------------------------

typedef struct Edit {
    Replacement r;
    u32 order;
} Edit;

// One command being run.
typedef struct Run {
    const ExtHost *host;
    Arena *arena;
    ExtDocument doc;
    bool has_doc;
    Array(Edit) edits;
    u64 inserted;
    // A search provider's function: what it reads, and what it writes.
    Str input;
    u32 count;
    Array(char) path;
    Array(ExtSearchResult) results;
    bool path_long;
} Run;

static bool guest_text(WasmInstance *inst, u64 ptr, u64 len, u32 max, Str *out, WasmTrap *trap) {
    *trap = WASM_OK;
    const u8 *bytes = wasm_memory(inst, (u32)ptr, (u32)len);
    if (!bytes) {
        *trap = WASM_TRAP_MEMORY;
        return false;
    }
    *out = (Str){(const char *)bytes, (u32)len};
    return (u32)len <= max && utf8_valid(*out);
}

static WasmTrap host_text_len(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    Run *run = user;
    *result = run->has_doc ? run->doc.text.len : 0;
    return WASM_OK;
}

// (offset, pointer, length) -> bytes copied.
static WasmTrap host_text_read(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Run *run = user;
    u32 offset = (u32)args[0], len = (u32)args[2];
    Str text = run->has_doc ? run->doc.text : S("");
    u32 n = offset < text.len ? (u32)MIN((usize)len, text.len - offset) : 0;
    u8 *to = wasm_memory(inst, (u32)args[1], n);
    if (!to) return WASM_TRAP_MEMORY;
    if (n) memcpy(to, text.ptr + offset, n);
    *result = n;
    return WASM_OK;
}

// (pointer, capacity) -> the whole length; what fits is copied.
static WasmTrap copy_out(WasmInstance *inst, Str s, const u64 *args, u64 *result) {
    u32 n = (u32)MIN(s.len, (usize)(u32)args[1]);
    u8 *to = wasm_memory(inst, (u32)args[0], n);
    if (!to) return WASM_TRAP_MEMORY;
    if (n) memcpy(to, s.ptr, n);
    *result = s.len;
    return WASM_OK;
}

static WasmTrap host_path(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Run *run = user;
    return copy_out(inst, run->has_doc ? run->doc.path : S(""), args, result);
}

static WasmTrap host_language(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Run *run = user;
    return copy_out(inst, run->has_doc ? run->doc.language : S(""), args, result);
}

static WasmTrap host_selection_count(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    Run *run = user;
    *result = run->has_doc ? run->doc.selection_count : 0;
    return WASM_OK;
}

static WasmTrap host_selection_start(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    Run *run = user;
    u32 i = (u32)args[0];
    *result = run->has_doc && i < run->doc.selection_count ? run->doc.selections[i].start : 0;
    return WASM_OK;
}

static WasmTrap host_selection_end(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    Run *run = user;
    u32 i = (u32)args[0];
    *result = run->has_doc && i < run->doc.selection_count ? run->doc.selections[i].end : 0;
    return WASM_OK;
}

static bool on_boundary(Str text, u32 offset) {
    return offset == text.len || utf8_is_boundary((u8)text.ptr[offset]);
}

// (start, end, pointer, length) -> 1 when the edit was taken.
static WasmTrap host_replace(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Run *run = user;
    u32 start = (u32)args[0], end = (u32)args[1];
    Str text;
    WasmTrap trap;
    *result = 0;
    bool valid = guest_text(inst, args[2], args[3], UINT32_MAX, &text, &trap);
    if (trap) return trap;
    if (!valid || !run->has_doc || start > end || end > run->doc.text.len ||
        !on_boundary(run->doc.text, start) || !on_boundary(run->doc.text, end) ||
        run->edits.len >= MAX_EDITS || run->inserted + text.len > k_max_inserted)
        return WASM_OK;
    *result = 1;
    if (start == end && !text.len) return WASM_OK; // nothing to do
    run->inserted += text.len;
    Edit e = {{start, end, str_dup(run->arena, text)}, (u32)run->edits.len};
    array_push(&run->edits, e);
    *result = 1;
    return WASM_OK;
}

static WasmTrap say(WasmInstance *inst, Run *run, const u64 *args, u32 max, bool log) {
    Str text;
    WasmTrap trap;
    bool valid = guest_text(inst, args[0], MIN(args[1], (u64)max), max, &text, &trap);
    if (trap) return trap;
    // Cut at `max` it may end inside a character: drop the broken end.
    if (!valid) text.len = utf8_valid_prefix(text), valid = true;
    if (!run->host || !text.len) return WASM_OK;
    char *copy = str_cstr(run->arena, text);
    for (usize i = 0; i < text.len; i++)
        if ((u8)copy[i] < 0x20 && !(log && (copy[i] == '\n' || copy[i] == '\t'))) copy[i] = ' ';
    void (*fn)(void *, Str) = log ? run->host->log : run->host->message;
    if (fn) fn(run->host->user, (Str){copy, text.len});
    return WASM_OK;
}

static WasmTrap host_message(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    return say(inst, user, args, MAX_MESSAGE, false);
}

static WasmTrap host_log(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    return say(inst, user, args, MAX_LOG, true);
}

// --- the search API -----------------------------------------------------------------
//
// A command has no input and writes no path or results: there these do nothing.

static WasmTrap host_input_len(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    Run *run = user;
    *result = run->input.len;
    return WASM_OK;
}

// (offset, pointer, length) -> bytes copied.
static WasmTrap host_input_read(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    Run *run = user;
    u32 offset = (u32)args[0], len = (u32)args[2];
    u32 n = offset < run->input.len ? (u32)MIN((usize)len, run->input.len - offset) : 0;
    u8 *to = wasm_memory(inst, (u32)args[1], n);
    if (!to) return WASM_TRAP_MEMORY;
    if (n) memcpy(to, run->input.ptr + offset, n);
    *result = n;
    return WASM_OK;
}

static void path_add(Run *run, const char *bytes, usize len) {
    if (run->path.len + len > EXT_SEARCH_PATH_MAX) {
        run->path_long = true;
        return;
    }
    array_append(&run->path, bytes, len);
}

static WasmTrap host_search_path(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    Run *run = user;
    u32 len = (u32)MIN(args[1], (u64)EXT_SEARCH_PATH_MAX + 1);
    const u8 *bytes = wasm_memory(inst, (u32)args[0], len);
    if (!bytes) return WASM_TRAP_MEMORY;
    path_add(run, (const char *)bytes, len);
    return WASM_OK;
}

// Everything but letters, digits and "-._~" as %XX, so that no byte of a query
// can end the value it is written in.
static WasmTrap host_search_path_escaped(WasmInstance *inst, void *user, const u64 *args,
                                         u64 *result) {
    UNUSED(result);
    Run *run = user;
    u32 len = (u32)MIN(args[1], (u64)EXT_SEARCH_PATH_MAX + 1);
    const u8 *bytes = wasm_memory(inst, (u32)args[0], len);
    if (!bytes) return WASM_TRAP_MEMORY;
    for (u32 i = 0; i < len; i++) {
        u8 ch = bytes[i];
        bool plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                     (ch >= '0' && ch <= '9') || ch == '-' || ch == '.' || ch == '_' || ch == '~';
        char hex[4];
        snprintf(hex, sizeof hex, "%%%02X", ch);
        path_add(run, plain ? (const char *)&bytes[i] : hex, plain ? 1 : 3);
    }
    return WASM_OK;
}

// The count asked for, in decimal.
static WasmTrap host_search_count(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(inst);
    UNUSED(args);
    UNUSED(result);
    Run *run = user;
    char digits[16];
    int n = snprintf(digits, sizeof digits, "%u", run->count);
    path_add(run, digits, (usize)n);
    return WASM_OK;
}

// (title, length, address, length, extract, length). A field is cut at
// EXT_SEARCH_FIELD_MAX; results past EXT_SEARCH_RESULTS_MAX are dropped.
static WasmTrap host_search_result(WasmInstance *inst, void *user, const u64 *args, u64 *result) {
    UNUSED(result);
    Run *run = user;
    Str field[3];
    for (u32 i = 0; i < 3; i++) {
        u32 len = (u32)MIN(args[2 * i + 1], (u64)EXT_SEARCH_FIELD_MAX);
        const u8 *bytes = wasm_memory(inst, (u32)args[2 * i], len);
        if (!bytes) return WASM_TRAP_MEMORY;
        field[i] = (Str){(const char *)bytes, len};
    }
    if (run->results.len >= EXT_SEARCH_RESULTS_MAX) return WASM_OK;
    ExtSearchResult r = {str_dup(run->arena, field[0]), str_dup(run->arena, field[1]),
                         str_dup(run->arena, field[2])};
    array_push(&run->results, r);
    return WASM_OK;
}

static const WasmImport k_api[] = {
    {"wye", "text_len", ":i", host_text_len},
    {"wye", "text_read", "iii:i", host_text_read},
    {"wye", "path", "ii:i", host_path},
    {"wye", "language", "ii:i", host_language},
    {"wye", "selection_count", ":i", host_selection_count},
    {"wye", "selection_start", "i:i", host_selection_start},
    {"wye", "selection_end", "i:i", host_selection_end},
    {"wye", "replace", "iiii:i", host_replace},
    {"wye", "message", "ii:", host_message},
    {"wye", "log", "ii:", host_log},
    {"wye", "input_len", ":i", host_input_len},
    {"wye", "input_read", "iii:i", host_input_read},
    {"wye", "search_path", "ii:", host_search_path},
    {"wye", "search_path_escaped", "ii:", host_search_path_escaped},
    {"wye", "search_count", ":", host_search_count},
    {"wye", "search_result", "iiiiii:", host_search_result},
};

static int edit_cmp(const void *pa, const void *pb) {
    const Edit *a = pa, *b = pb;
    if (a->r.start != b->r.start) return a->r.start < b->r.start ? -1 : 1;
    if (a->r.end != b->r.end) return a->r.end < b->r.end ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

// Sorts the edits and joins the ones that touch, so that what the host gets
// is a list of separate places. False when two of them overlap.
static bool settle_edits(Run *run, Replacement **out, u32 *count) {
    usize n = run->edits.len;
    *out = arena_alloc_n(run->arena, Replacement, n + 1);
    *count = 0;
    if (!n) return true;
    qsort(run->edits.items, n, sizeof(Edit), edit_cmp);
    for (usize i = 0; i < n; i++) {
        Replacement r = run->edits.items[i].r;
        Replacement *last = *count ? &(*out)[*count - 1] : NULL;
        if (last && r.start < last->end) return false;
        // Two replacements of the same range are a conflict too, not a sequence.
        if (last && r.start == last->start && r.end == last->end && r.end > r.start) return false;
        if (last && r.start == last->end) {
            last->end = r.end;
            last->text = str_concat(run->arena, last->text, r.text);
        } else {
            (*out)[(*count)++] = r;
        }
    }
    return true;
}

bool extension_run(Extension *ext, Str command, const ExtHost *host, const WasmLimits *limits,
                   char *error, usize error_cap) {
    char unused[1];
    if (!error) error = unused, error_cap = sizeof unused;
    error[0] = 0;
    const ExtCommand *cmd = NULL;
    for (u32 i = 0; i < ext->command_count; i++)
        if (str_eq(ext->commands[i].id, command)) cmd = &ext->commands[i];
    if (!cmd || !ext->module) {
        snprintf(error, error_cap, "no such command");
        return false;
    }
    Run run = {.host = host, .arena = arena_new(0)};
    if (host && host->document)
        run.has_doc = host->document(host->user, run.arena, &run.doc) && utf8_valid(run.doc.text);
    bool ok = false;
    char why[160];
    WasmInstance *inst =
        wasm_instantiate(ext->module, k_api, ARRAY_LEN(k_api), &run, limits, why, sizeof why);
    if (!inst) {
        snprintf(error, error_cap, "%.*s: %s", STR_ARG(cmd->title), why);
        goto done;
    }
    WasmTrap trap = wasm_call(inst, cmd->function, NULL, 0, NULL, 0);
    wasm_instance_free(inst);
    if (trap) {
        snprintf(error, error_cap, "%.*s stopped: %s", STR_ARG(cmd->title), wasm_trap_name(trap));
        goto done;
    }
    Replacement *edits;
    u32 count;
    if (!settle_edits(&run, &edits, &count)) {
        snprintf(error, error_cap, "%.*s asked for changes that overlap", STR_ARG(cmd->title));
        goto done;
    }
    ok = true;
    if (count && !(host && host->apply && host->apply(host->user, edits, count))) {
        snprintf(error, error_cap, "%.*s: the text cannot be changed", STR_ARG(cmd->title));
        ok = false;
    }
done:
    array_free(&run.edits);
    arena_free(run.arena);
    return ok;
}

// --- search providers -------------------------------------------------------------

// Runs one function of a provider on `input`. False, with why.
static bool search_call(Extension *ext, Str provider, bool results, Run *run, Str *error) {
    const ExtSearchProvider *sp = NULL;
    for (u32 i = 0; i < ext->search_provider_count; i++)
        if (str_eq(ext->search_providers[i].id, provider)) sp = &ext->search_providers[i];
    if (!sp || !ext->module) {
        *error = S("no such search provider");
        return false;
    }
    char why[160];
    WasmInstance *inst =
        wasm_instantiate(ext->module, k_api, ARRAY_LEN(k_api), run, NULL, why, sizeof why);
    if (!inst) {
        *error = str_fmt(run->arena, "%.*s: %s", STR_ARG(sp->title), why);
        return false;
    }
    WasmTrap trap = wasm_call(inst, results ? sp->results : sp->request, NULL, 0, NULL, 0);
    wasm_instance_free(inst);
    if (trap)
        *error = str_fmt(run->arena, "%.*s stopped: %s", STR_ARG(sp->title), wasm_trap_name(trap));
    return !trap;
}

bool extension_search_request(Extension *ext, Str provider, Str query, u32 count, Arena *arena,
                              Str *path, Str *error) {
    *path = *error = S("");
    if (query.len > MAX_SEARCH_QUERY || !utf8_valid(query)) {
        *error = S("the query is too long or is not text");
        return false;
    }
    Run run = {.arena = arena, .input = query, .count = count};
    bool ok = search_call(ext, provider, false, &run, error);
    // What goes on a request line: from '/', and nothing that could end the line or start
    // another header.
    bool written = run.path.len && run.path.items[0] == '/' && !run.path_long;
    for (usize i = 0; i < run.path.len; i++)
        if ((u8)run.path.items[i] <= 0x20 || (u8)run.path.items[i] >= 0x7F) written = false;
    if (ok && !written) {
        *error = S("the provider wrote no path a request can be made of");
        ok = false;
    }
    if (ok) *path = str_dup(arena, (Str){run.path.items, run.path.len});
    array_free(&run.path);
    array_free(&run.results);
    array_free(&run.edits);
    return ok;
}

bool extension_search_results(Extension *ext, Str provider, Str body, Arena *arena,
                              ExtSearchResult **out, u32 *count, Str *error) {
    *out = NULL;
    *count = 0;
    *error = S("");
    if (body.len > MAX_SEARCH_BODY) {
        *error = S("the answer is larger than 2 MiB");
        return false;
    }
    Run run = {.arena = arena, .input = body};
    bool ok = search_call(ext, provider, true, &run, error);
    if (ok) {
        *count = (u32)run.results.len;
        *out = arena_alloc_n(arena, ExtSearchResult, run.results.len + 1);
        if (run.results.len)
            memcpy(*out, run.results.items, run.results.len * sizeof(ExtSearchResult));
    }
    array_free(&run.path);
    array_free(&run.results);
    array_free(&run.edits);
    return ok;
}

// --- loading from a folder --------------------------------------------------------

Extension *extension_load(const char *dir, char *error, usize error_cap) {
    Check c = {error, error_cap, false};
    if (error && error_cap) error[0] = 0;
    char resolved[PATH_MAX];
    if (!realpath(dir, resolved) || !os_file_info(resolved).is_dir) {
        bad(&c, "%s is not a folder", dir);
        return NULL;
    }
    Arena *scratch = arena_new(0);
    Str manifest;
    Extension *ext = NULL;
    if (!read_limited(scratch, str_cstr(scratch, str_fmt(scratch, "%s/extension.json", resolved)),
                      MAX_MANIFEST, &manifest)) {
        bad(&c, "there is no extension.json in the folder");
        goto done;
    }
    ext = extension_parse(manifest, error, error_cap);
    if (!ext) {
        c.failed = true;
        goto done;
    }
    ext->dir = str_dup(ext->arena, str_from_cstr(resolved));

    for (u32 i = 0; i < ext->language_count && !c.failed; i++) {
        ExtLanguage *lang = &ext->languages[i];
        if (lang->grammar.len && !extension_file(ext, lang->grammar, EXT_LIBRARY_SUFFIX).len)
            bad(&c, "language %.*s: there is no %.*s" EXT_LIBRARY_SUFFIX " in the extension",
                STR_ARG(lang->name), STR_ARG(lang->grammar));
        Str queries = lang->queries.len ? extension_file(ext, lang->queries, NULL) : S("");
        if (lang->queries.len && !(queries.len && os_file_info(queries.ptr).is_dir))
            bad(&c, "language %.*s: there is no folder %.*s in the extension", STR_ARG(lang->name),
                STR_ARG(lang->queries));
    }
    for (u32 i = 0; i < ext->theme_count && !c.failed; i++) {
        ExtTheme *theme = &ext->themes[i];
        Str path = extension_file(ext, theme->path, NULL), json, why = {0};
        ThemeSpec spec;
        theme_builtin(&spec, S("wye-dark"));
        if (!path.len || !read_limited(scratch, path.ptr, MAX_THEME_FILE, &json))
            bad(&c, "theme %.*s: there is no %.*s in the extension", STR_ARG(theme->name),
                STR_ARG(theme->path));
        else if (!theme_load(&spec, json, scratch, &why))
            bad(&c, "theme %.*s: %.*s", STR_ARG(theme->name), STR_ARG(why));
    }
    for (u32 i = 0; i < ext->icon_theme_count && !c.failed; i++) {
        ExtTheme *theme = &ext->icon_themes[i];
        Str path = extension_file(ext, theme->path, NULL), json, why = {0};
        if (!path.len || !read_limited(scratch, path.ptr, MAX_THEME_FILE, &json)) {
            bad(&c, "icon theme %.*s: there is no %.*s in the extension", STR_ARG(theme->name),
                STR_ARG(theme->path));
            break;
        }
        // Its drawings are read from the folder the file is in.
        usize slash = path.len;
        while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
        char *folder = str_cstr(scratch, str_sub(path, 0, slash ? slash - 1 : 0));
        IconTheme *icons = icon_theme_load(json, folder, scratch, &why);
        if (!icons || why.len) bad(&c, "icon theme %.*s: %.*s", STR_ARG(theme->name), STR_ARG(why));
        icon_theme_free(icons);
    }
    if (ext->module_path.len && !c.failed) {
        Str path = extension_file(ext, ext->module_path, NULL), bytes;
        char why[160];
        if (!path.len || !read_limited(scratch, path.ptr, MAX_MODULE_FILE, &bytes)) {
            bad(&c, "there is no %.*s in the extension (16 MiB at most)",
                STR_ARG(ext->module_path));
            goto done;
        }
        ext->module = wasm_parse((const u8 *)bytes.ptr, bytes.len, why, sizeof why);
        if (!ext->module) {
            bad(&c, "%.*s: %s", STR_ARG(ext->module_path), why);
            goto done;
        }
        for (u32 i = 0; i < ext->command_count && !c.failed; i++) {
            u32 params, results;
            if (!wasm_exports(ext->module, ext->commands[i].function, &params, &results))
                bad(&c, "command %.*s: the module does not export %.*s",
                    STR_ARG(ext->commands[i].id), STR_ARG(ext->commands[i].function));
            else if (params || results)
                bad(&c, "command %.*s: %.*s must take and return nothing",
                    STR_ARG(ext->commands[i].id), STR_ARG(ext->commands[i].function));
        }
        for (u32 i = 0; i < 2 * ext->search_provider_count && !c.failed; i++) {
            const ExtSearchProvider *sp = &ext->search_providers[i / 2];
            Str function = i % 2 ? sp->results : sp->request;
            u32 params, results;
            if (!wasm_exports(ext->module, function, &params, &results))
                bad(&c, "search provider %.*s: the module does not export %.*s", STR_ARG(sp->id),
                    STR_ARG(function));
            else if (params || results)
                bad(&c, "search provider %.*s: %.*s must take and return nothing", STR_ARG(sp->id),
                    STR_ARG(function));
        }
        // Linked once here, so that a missing import shows now and not when a
        // command is first run.
        Run run = {.arena = scratch};
        WasmLimits limits = wasm_default_limits();
        limits.fuel = 10000000;
        WasmInstance *inst = c.failed ? NULL
                                      : wasm_instantiate(ext->module, k_api, ARRAY_LEN(k_api), &run,
                                                         &limits, why, sizeof why);
        if (!c.failed && !inst) bad(&c, "%.*s: %s", STR_ARG(ext->module_path), why);
        wasm_instance_free(inst);
        array_free(&run.edits);
    }
done:
    arena_free(scratch);
    if (c.failed) {
        extension_free(ext);
        return NULL;
    }
    return ext;
}

// --- installing -------------------------------------------------------------------

typedef struct Budget {
    u64 bytes;
    u32 files;
} Budget;

static bool copy_file(const char *from, const char *to, mode_t mode, Budget *budget, Check *c) {
    int in = open(from, O_RDONLY | O_NOFOLLOW);
    if (in < 0) return bad(c, "cannot read %s", from);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL, (mode & 0755) | 0600);
    if (out < 0) {
        close(in);
        return bad(c, "cannot write %s", to);
    }
    char buf[65536];
    bool ok = true;
    for (;;) {
        ssize_t n = read(in, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            ok = n == 0;
            break;
        }
        budget->bytes += (u64)n;
        if (budget->bytes > k_max_install_bytes) {
            ok = false;
            break;
        }
        for (ssize_t done = 0; ok && done < n;) {
            ssize_t w = write(out, buf + done, (usize)(n - done));
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0)
                ok = false;
            else
                done += w;
        }
        if (!ok) break;
    }
    close(in);
    ok = close(out) == 0 && ok;
    if (!ok && budget->bytes > k_max_install_bytes)
        bad(c, "the folder holds more than 64 MiB");
    else if (!ok)
        bad(c, "cannot copy %s", from);
    return ok;
}

// Regular files and folders only. Names that start with a dot stay behind
// (.git, .DS_Store).
static bool copy_tree(const char *from, const char *to, u32 depth, Budget *budget, Check *c) {
    if (depth > MAX_INSTALL_DEPTH) return bad(c, "the folder is nested too deep");
    if (mkdir(to, 0755) != 0) return bad(c, "cannot create %s", to);
    DIR *d = opendir(from);
    if (!d) return bad(c, "cannot read %s", from);
    bool ok = true;
    for (struct dirent *e; ok && (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        char src[PATH_MAX], dst[PATH_MAX];
        if (snprintf(src, sizeof src, "%s/%s", from, e->d_name) >= (int)sizeof src ||
            snprintf(dst, sizeof dst, "%s/%s", to, e->d_name) >= (int)sizeof dst) {
            ok = bad(c, "a path in the folder is too long");
            break;
        }
        struct stat st;
        if (lstat(src, &st) != 0) {
            ok = bad(c, "cannot read %s", src);
        } else if (S_ISDIR(st.st_mode)) {
            ok = copy_tree(src, dst, depth + 1, budget, c);
        } else if (S_ISREG(st.st_mode)) {
            if (++budget->files > MAX_INSTALL_FILES)
                ok = bad(c, "the folder holds more than %d files", MAX_INSTALL_FILES);
            else
                ok = copy_file(src, dst, st.st_mode, budget, c);
        } else {
            ok = bad(c, "%s is a link or a special file: an extension is made of plain files", src);
        }
    }
    closedir(d);
    return ok;
}

// Only ever given the folder an interrupted or failed installation left.
static void remove_tree(const char *path, u32 depth) {
    DIR *d = depth <= MAX_INSTALL_DEPTH + 1 ? opendir(path) : NULL;
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[PATH_MAX];
        struct stat st;
        if (snprintf(child, sizeof child, "%s/%s", path, e->d_name) >= (int)sizeof child) continue;
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode))
            remove_tree(child, depth + 1);
        else
            unlink(child);
    }
    if (d) closedir(d);
    rmdir(path);
}

static bool make_dirs(const char *path) {
    char buf[PATH_MAX];
    if (snprintf(buf, sizeof buf, "%s", path) >= (int)sizeof buf) return false;
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        os_make_dir(buf);
        *p = '/';
    }
    return os_make_dir(buf);
}

bool extension_install(const char *from, const char *extensions_dir, bool allow_native, char *id,
                       usize id_cap, bool *native, char *error, usize error_cap) {
    Check c = {error, error_cap, false};
    if (native) *native = false;
    if (id && id_cap) id[0] = 0;
    Extension *ext = extension_load(from, error, error_cap);
    if (!ext) return false;
    if (id) snprintf(id, id_cap, "%.*s", STR_ARG(ext->id));
    if (native) *native = ext->native;
    char target[PATH_MAX], staging[PATH_MAX];
    int n = snprintf(target, sizeof target, "%s/%.*s", extensions_dir, STR_ARG(ext->id));
    int n2 =
        snprintf(staging, sizeof staging, "%s/.installing-%.*s", extensions_dir, STR_ARG(ext->id));
    if (ext->native && !allow_native) {
        bad(&c, "it brings a grammar or a language server command, which is native code");
    } else if (n >= (int)sizeof target || n2 >= (int)sizeof staging || !make_dirs(extensions_dir)) {
        bad(&c, "cannot create %s", extensions_dir);
    } else if (os_file_info(target).exists) {
        bad(&c, "%.*s is installed already", STR_ARG(ext->id));
    } else {
        // Copied aside and moved into place in one step: a half-copied
        // extension is never found there.
        Budget budget = {0};
        remove_tree(staging, 0);
        char *source = str_cstr(ext->arena, ext->dir);
        if (copy_tree(source, staging, 0, &budget, &c)) {
            // What was checked is the source, which may have changed since; what stays is the
            // copy. So the copy is checked too, and has to be the extension that was asked for.
            char why[256] = "";
            Extension *copy = extension_load(staging, why, sizeof why);
            if (!copy)
                bad(&c, "the folder changed while it was copied: %s", why);
            else if (!str_eq(copy->id, ext->id) || (copy->native && !ext->native))
                bad(&c, "the folder changed while it was copied");
            extension_free(copy);
            if (!c.failed && rename(staging, target) != 0)
                bad(&c, "cannot move the extension into %s", extensions_dir);
        }
        if (c.failed) remove_tree(staging, 0);
    }
    extension_free(ext);
    return !c.failed;
}
