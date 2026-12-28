#include "ext/extension.h"

#include "ext/run.h"

#include "base/array.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/config.h"
#include "workspace/icon_theme.h"
#include "workspace/project_search.h"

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
    MAX_SETTINGS = 64,
    MAX_SEARCH_BODY = 2 << 20,
    MAX_SEARCH_QUERY = 1000,
    MAX_EVENTS = 64,
    MAX_PERMISSIONS = 32,
};
static const u64 k_max_install_bytes = 64ull << 20;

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

// The name of an export: what C calls an identifier.
static bool function_ok(Str name) {
    if (!name.len || name.len > 64) return false;
    for (usize i = 0; i < name.len; i++) {
        char ch = name.ptr[i];
        if (!(in_set(ch, "_") || (ch >= 'A' && ch <= 'Z'))) return false;
    }
    return true;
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
    if (!function_ok(cmd->function))
        bad(c, "%s: \"function\" is not the name of a function", where);
    if (cmd->keys.len > 39 || !line_ok(cmd->keys, 39) || str_find_char(cmd->keys, ' ') != STR_NPOS)
        bad(c, "%s: \"keys\" is not a shortcut", where);
    if (cmd->menu.len > 24 || !line_ok(cmd->menu, 24) ||
        str_find_char(cmd->menu, '>') != STR_NPOS || str_starts_with(cmd->menu, S("@")) ||
        !str_eq(str_trim(cmd->menu), cmd->menu))
        bad(c, "%s: \"menu\" is not the name of a menu", where);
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

// "settings": { "<key>": { "type": "string" | "number" | "boolean", "default": ...,
//                           "description": "..." } }
static const char *const k_event_names[EXT_EVENT_KINDS] = {
    [EXT_ON_PROJECT_OPEN] = "project-open", [EXT_ON_OPEN] = "open", [EXT_ON_CHANGE] = "change",
    [EXT_ON_WILL_SAVE] = "will-save",       [EXT_ON_SAVE] = "save", [EXT_ON_CLOSE] = "close",
};

const char *ext_event_name(ExtEventKind kind) {
    return kind < EXT_EVENT_KINDS ? k_event_names[kind] : "";
}

bool ext_event_matches(const ExtEvent *event, Str language, Str relative) {
    bool language_ok = event->language_count == 0, path_ok = event->path_count == 0;
    for (u32 i = 0; i < event->language_count && !language_ok; i++)
        language_ok = str_eq(event->languages[i], language);
    for (u32 i = 0; i < event->path_count && !path_ok && relative.len; i++)
        path_ok = psearch_wants(event->paths[i], relative);
    return language_ok && path_ok;
}

// A filter of an event: language names, or globs. A glob is one pattern: a comma would make
// it a list, and "!" an exclusion, which a filter that only takes documents in has no use for.
static Str *filter(Check *c, Arena *arena, const JsonValue *obj, const char *key, bool globs,
                   u32 *count) {
    const JsonValue *v = list(c, obj, key, MAX_WORDS);
    *count = 0;
    if (!v) return NULL;
    Str *out = arena_alloc_n(arena, Str, v->item_count + 1);
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        bool ok = s.len && s.len <= 200 && line_ok(s, 200);
        if (ok && globs)
            ok = str_find_char(s, ',') == STR_NPOS && s.ptr[0] != '!' && s.ptr[0] != '/';
        else if (ok)
            ok = word_ok(s, 31, "_");
        if (!ok) {
            bad(c, "an event: \"%s\" has an entry that is not a %s", key,
                globs ? "glob" : "language name");
            return NULL;
        }
        out[(*count)++] = s;
    }
    return out;
}

static void parse_event(Check *c, Extension *ext, const JsonValue *v, ExtEvent *event) {
    Str on = member(c, v, "on", "an event", true);
    event->function = member(c, v, "function", "an event", true);
    if (c->failed) return;
    event->on = EXT_EVENT_KINDS;
    for (u32 k = 0; k < EXT_EVENT_KINDS; k++)
        if (str_eq(on, str_from_cstr(k_event_names[k]))) event->on = (ExtEventKind)k;
    if (event->on == EXT_EVENT_KINDS) {
        bad(c,
            "an event: \"%.*s\" is not an event (project-open, open, change, will-save, "
            "save, close)",
            (int)MIN(on.len, 40), on.ptr);
        return;
    }
    if (!function_ok(event->function)) {
        bad(c, "event %s: \"function\" is not the name of a function", k_event_names[event->on]);
        return;
    }
    event->languages = filter(c, ext->arena, v, "languages", false, &event->language_count);
    event->paths = filter(c, ext->arena, v, "paths", true, &event->path_count);
    if (!c->failed && event->on == EXT_ON_PROJECT_OPEN &&
        (event->language_count || event->path_count))
        bad(c, "event project-open: it has no document for \"languages\" or \"paths\" to pick");
}

bool ext_action_forbidden(Str action) {
    usize colon = str_find_char(action, ':');
    Str name = colon == STR_NPOS ? action : str_sub(action, 0, colon);
    static const char *const words[] = {"extension", "trust", "permission"};
    for (u32 i = 0; i < ARRAY_LEN(words); i++)
        if (str_find(name, str_from_cstr(words[i])) != STR_NPOS) return true;
    return str_eq(name, S("ext"));
}

static bool listed(const Str *list, u32 count, Str s) {
    for (u32 i = 0; i < count; i++)
        if (str_eq(list[i], s)) return true;
    return false;
}

bool ext_may_exec(const Extension *ext, Str program) {
    return listed(ext->permissions.exec, ext->permissions.exec_count, program);
}

bool ext_may_reach(const Extension *ext, Str url) {
    if (!str_starts_with(url, S("https://"))) return false;
    Str rest = str_sub(url, 8, url.len);
    usize end = 0;
    while (end < rest.len && rest.ptr[end] != '/' && rest.ptr[end] != '?' && rest.ptr[end] != '#')
        end++;
    Str authority = str_sub(rest, 0, end);
    // "host@evil.example" is a user name, not a host: nothing of that kind is taken.
    if (str_find_char(authority, '@') != STR_NPOS) return false;
    usize colon = str_find_char(authority, ':');
    Str host = colon == STR_NPOS ? authority : str_sub(authority, 0, colon);
    for (usize i = colon == STR_NPOS ? authority.len : colon + 1; i < authority.len; i++)
        if (authority.ptr[i] < '0' || authority.ptr[i] > '9') return false;
    char lower[254];
    if (!host.len || host.len >= sizeof lower) return false;
    for (usize i = 0; i < host.len; i++)
        lower[i] = host.ptr[i] >= 'A' && host.ptr[i] <= 'Z' ? host.ptr[i] + 32 : host.ptr[i];
    return listed(ext->permissions.net, ext->permissions.net_count, (Str){lower, host.len});
}

static bool may_act(const ExtPermissions *p, Str action) {
    if (ext_action_forbidden(action)) return false;
    if (listed(p->actions, p->action_count, action)) return true;
    usize colon = str_find_char(action, ':');
    if (colon == STR_NPOS) return false;
    // "open-project:*" is the action with whatever argument.
    for (u32 i = 0; i < p->action_count; i++) {
        Str a = p->actions[i];
        if (a.len == colon + 2 && a.ptr[colon + 1] == '*' &&
            str_eq(str_sub(a, 0, colon + 1), str_sub(action, 0, colon + 1)))
            return true;
    }
    return false;
}

bool ext_may_act(const Extension *ext, Str action) {
    return may_act(&ext->permissions, action);
}

bool ext_lists_more(const ExtPermissions *p, const ExtPermissions *q) {
    for (u32 i = 0; i < p->exec_count; i++)
        if (!listed(q->exec, q->exec_count, p->exec[i])) return true;
    for (u32 i = 0; i < p->net_count; i++)
        if (!listed(q->net, q->net_count, p->net[i])) return true;
    for (u32 i = 0; i < p->action_count; i++)
        if (!may_act(q, p->actions[i]) && !listed(q->actions, q->action_count, p->actions[i]))
            return true;
    return false;
}

bool ext_asks_more(const Extension *ext, const Extension *installed) {
    const ExtPermissions *p = &ext->permissions;
    if (ext->native) return true; // unconfined code is asked about every time
    if (!installed) return p->exec_count || p->net_count || p->action_count;
    return ext_lists_more(p, &installed->permissions);
}

static Str joined(Arena *arena, Str out, const char *what, const Str *list, u32 count) {
    if (!count) return out;
    out = str_fmt(arena, "%.*s%s%s", STR_ARG(out), out.len ? "; " : "", what);
    for (u32 i = 0; i < count; i++)
        out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out), i ? ", " : " ", STR_ARG(list[i]));
    return out;
}

Str ext_permissions_text(Arena *arena, const ExtPermissions *p) {
    Str out = joined(arena, S(""), "run", p->exec, p->exec_count);
    out = joined(arena, out, "reach", p->net, p->net_count);
    return joined(arena, out, p->action_count == 1 ? "run the action" : "run the actions",
                  p->actions, p->action_count);
}

typedef enum PermissionKind { PERMISSION_EXEC, PERMISSION_NET, PERMISSION_ACTION } PermissionKind;

static bool permission_ok(Str s, PermissionKind kind) {
    if (kind == PERMISSION_EXEC) // a name looked for in PATH: "clang-format", "python3.12"
        return word_ok(s, 64, "-_.+") && s.ptr[0] != '-' && s.ptr[0] != '.';
    if (kind == PERMISSION_NET) // a host name, as it is compared: lower case, no port
        return word_ok(s, 253, "-.") && s.ptr[0] != '-' && s.ptr[0] != '.' &&
               s.ptr[s.len - 1] != '.' && str_find(s, S("..")) == STR_NPOS;
    usize colon = str_find_char(s, ':');
    Str name = colon == STR_NPOS ? s : str_sub(s, 0, colon);
    return word_ok(name, 60, "-") && s.len <= 200 && line_ok(s, 200) && !ext_action_forbidden(s);
}

static Str *permission_list(Check *c, Arena *arena, const JsonValue *obj, const char *key,
                            PermissionKind kind, u32 *count) {
    const JsonValue *v = list(c, obj, key, MAX_PERMISSIONS);
    *count = 0;
    if (!v) return NULL;
    Str *out = arena_alloc_n(arena, Str, v->item_count + 1);
    for (u32 i = 0; i < v->item_count; i++) {
        Str s = json_str(v->items[i], S(""));
        if (!permission_ok(s, kind)) {
            static const char *const whats[] = {"the name of a program", "a host name",
                                                "an action a manifest may list"};
            bad(c, "permissions: \"%s\" has an entry that is not %s", key, whats[kind]);
            return NULL;
        }
        if (!listed(out, *count, s)) out[(*count)++] = s;
    }
    return out;
}

// Fills `p` from the "permissions" of a manifest, or of a registry's entry.
static void parse_permissions(Check *c, Arena *arena, ExtPermissions *p, const JsonValue *v) {
    if (!v || c->failed) return;
    if (v->type != JSON_OBJECT) {
        bad(c, "\"permissions\" must be an object");
        return;
    }
    for (u32 i = 0; i < v->member_count; i++) {
        Str key = v->members[i].key;
        if (!str_eq(key, S("exec")) && !str_eq(key, S("net")) && !str_eq(key, S("actions"))) {
            bad(c, "permissions: \"%.*s\" is not one (exec, net, actions)", (int)MIN(key.len, 40),
                key.ptr);
            return;
        }
    }
    p->exec = permission_list(c, arena, v, "exec", PERMISSION_EXEC, &p->exec_count);
    p->net = permission_list(c, arena, v, "net", PERMISSION_NET, &p->net_count);
    p->actions = permission_list(c, arena, v, "actions", PERMISSION_ACTION, &p->action_count);
}

bool ext_permissions_parse(const JsonValue *v, Arena *arena, ExtPermissions *out) {
    Check c = {0};
    *out = (ExtPermissions){0};
    parse_permissions(&c, arena, out, v);
    if (c.failed) *out = (ExtPermissions){0};
    return !c.failed;
}

static void parse_settings(Check *c, Extension *ext, const JsonValue *v) {
    if (!v || c->failed) return;
    if (v->type != JSON_OBJECT || v->member_count > MAX_SETTINGS) {
        bad(c, "\"settings\" must be an object of at most %d settings", MAX_SETTINGS);
        return;
    }
    ext->settings = arena_alloc_n(ext->arena, ExtSetting, v->member_count + 1);
    for (u32 i = 0; i < v->member_count && !c->failed; i++) {
        ExtSetting *s = &ext->settings[i];
        const JsonValue *spec = v->members[i].value;
        s->key = v->members[i].key;
        if (!word_ok(s->key, 40, "_") || !(s->key.ptr[0] >= 'a' && s->key.ptr[0] <= 'z')) {
            bad(c, "the setting \"%.*s\" must be short and made of a-z, 0-9 and _",
                (int)MIN(s->key.len, 40), s->key.ptr);
            return;
        }
        for (u32 k = 0; k < i; k++)
            if (str_eq(ext->settings[k].key, s->key))
                bad(c, "the setting %.*s is there twice", STR_ARG(s->key));
        char where[64];
        snprintf(where, sizeof where, "setting %.*s", STR_ARG(s->key));
        Str type = member(c, spec, "type", where, true);
        s->description = member(c, spec, "description", where, false);
        s->fallback = json_get(spec, "default");
        JsonType want = str_eq(type, S("string"))    ? JSON_STRING
                        : str_eq(type, S("number"))  ? JSON_NUMBER
                        : str_eq(type, S("boolean")) ? JSON_BOOL
                                                     : JSON_NULL;
        if (c->failed) return;
        if (want == JSON_NULL)
            bad(c, "%s: \"type\" must be \"string\", \"number\" or \"boolean\"", where);
        else if (!s->fallback || s->fallback->type != want)
            bad(c, "%s: it needs a \"default\" of its type", where);
        else if (!line_ok(s->description, 200) ||
                 (want == JSON_STRING && !line_ok(s->fallback->string, 1000)))
            bad(c, "%s: its default or description is too long or has more than one line", where);
        ext->setting_count = i + 1;
    }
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
    const JsonValue *api = json_get(root, "api");
    ext->api = api ? (u32)json_num(api, 0) : 1;
    if (api && (api->type != JSON_NUMBER || api->number != ext->api || !ext->api ||
                ext->api > EXT_API_VERSION))
        bad(&c, "\"api\" must be 1 or %d, the versions of the API this Wye has", EXT_API_VERSION);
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
    parse_settings(&c, ext, json_get(root, "settings"));
    const JsonValue *events = list(&c, root, "events", MAX_EVENTS);
    ext->events = arena_alloc_n(arena, ExtEvent, (events ? events->item_count : 0) + 1);
    for (u32 i = 0; events && i < events->item_count && !c.failed; i++) {
        parse_event(&c, ext, events->items[i], &ext->events[i]);
        ext->event_count = i + 1;
    }
    parse_permissions(&c, ext->arena, &ext->permissions, json_get(root, "permissions"));
    const ExtPermissions *may = &ext->permissions;
    if (!c.failed && (may->exec_count || may->net_count || may->action_count) && ext->api < 2)
        bad(&c, "permissions need \"api\": 2");
    if (!c.failed && ext->event_count && ext->api < 2) bad(&c, "events need \"api\": 2");
    bool runs = ext->command_count || ext->search_provider_count || ext->event_count;
    if (!c.failed && runs && !ext->module_path.len)
        bad(&c, "commands, search providers and events need a \"module\", the WebAssembly file "
                "that implements them");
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

// --- running a command at once ------------------------------------------------------

static void tell_host(ExtRun *run, const ExtHost *host) {
    u32 count;
    const ExtTelling *told = ext_run_tellings(run, &count);
    for (u32 i = 0; host && i < count; i++) {
        void (*fn)(void *, Str) = told[i].kind == EXT_TELL_MESSAGE ? host->message : host->log;
        if (fn) fn(host->user, told[i].text);
    }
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
    Arena *arena = arena_new(0);
    ExtDocument doc = {0};
    bool has_doc =
        host && host->document && host->document(host->user, arena, &doc) && utf8_valid(doc.text);
    ExtDocInput in = {.id = 1, .path = doc.path, .language = doc.language};
    in.selections = doc.selections;
    in.selection_count = doc.selection_count;
    if (has_doc) {
        Buffer *buf = buf_new(1, doc.text);
        in.snap = buf_snapshot(buf);
        buf_free(buf);
    }
    ExtRunInput input = {.docs = &in, .doc_count = has_doc, .active = has_doc};
    ExtRun *run = ext_run_new(ext, cmd->function, cmd->title, &input, limits, error, error_cap);
    bool ok = false;
    if (!run) goto done;
    ExtStep step;
    while ((step = ext_run_step(run)) == EXT_STEP_ASKS) {
        tell_host(run, host);
        ext_run_answer(run, &(ExtAnswer){.cancelled = true});
    }
    tell_host(run, host);
    if (step == EXT_STEP_FAILED) {
        snprintf(error, error_cap, "%s", ext_run_error(run));
        goto done;
    }
    ok = true;
    const ExtEffects *effects = ext_run_effects(run);
    for (u32 i = 0; i < effects->doc_count; i++) {
        const ExtDocEffects *d = &effects->docs[i];
        if (d->id != in.id || !d->edit_count) continue;
        u32 count;
        Replacement *edits = ext_join_edits(arena, d->edits, d->edit_count, &count);
        if (host->apply && host->apply(host->user, edits, count)) continue;
        snprintf(error, error_cap, "%.*s: the text cannot be changed", STR_ARG(cmd->title));
        ok = false;
    }
done:
    ext_run_free(run);
    arena_free(arena);
    return ok;
}

// --- search providers -------------------------------------------------------------

// Runs one function of a provider. NULL, with why; else the run, to read what it wrote from
// and to free.
static ExtRun *search_call(Extension *ext, Str provider, bool results, const ExtRunInput *input,
                           Arena *arena, Str *error) {
    const ExtSearchProvider *sp = NULL;
    for (u32 i = 0; i < ext->search_provider_count; i++)
        if (str_eq(ext->search_providers[i].id, provider)) sp = &ext->search_providers[i];
    if (!sp || !ext->module) {
        *error = S("no such search provider");
        return NULL;
    }
    char why[240];
    ExtRun *run = ext_run_new(ext, results ? sp->results : sp->request, sp->title, input, NULL, why,
                              sizeof why);
    if (!run) {
        *error = str_dup(arena, str_from_cstr(why));
        return NULL;
    }
    // A provider reaches nothing and nobody: what it asks for is refused.
    ExtStep step;
    while ((step = ext_run_step(run)) == EXT_STEP_ASKS)
        ext_run_answer(run, &(ExtAnswer){.cancelled = true});
    if (step == EXT_STEP_DONE) return run;
    *error = str_dup(arena, str_from_cstr(ext_run_error(run)));
    ext_run_free(run);
    return NULL;
}

bool extension_search_request(Extension *ext, Str provider, Str query, u32 count, Arena *arena,
                              Str *path, Str *error) {
    *path = *error = S("");
    if (query.len > MAX_SEARCH_QUERY || !utf8_valid(query)) {
        *error = S("the query is too long or is not text");
        return false;
    }
    ExtRunInput input = {.search_input = query, .search_count = count};
    ExtRun *run = search_call(ext, provider, false, &input, arena, error);
    if (!run) return false;
    ExtSearchWritten written = ext_run_search(run);
    // What goes on a request line: from '/', and nothing that could end the line or start
    // another header.
    bool ok = written.path.len && written.path.ptr[0] == '/' && !written.path_long;
    for (usize i = 0; i < written.path.len; i++)
        if ((u8)written.path.ptr[i] <= 0x20 || (u8)written.path.ptr[i] >= 0x7F) ok = false;
    if (ok)
        *path = str_dup(arena, written.path);
    else
        *error = S("the provider wrote no path a request can be made of");
    ext_run_free(run);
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
    ExtRunInput input = {.search_input = body};
    ExtRun *run = search_call(ext, provider, true, &input, arena, error);
    if (!run) return false;
    // The run's results are in its own arena: copied before it goes.
    ExtSearchWritten written = ext_run_search(run);
    *count = written.result_count;
    *out = arena_alloc_n(arena, ExtSearchResult, written.result_count + 1);
    for (u32 i = 0; i < written.result_count; i++) {
        const ExtSearchResult *r = &written.results[i];
        (*out)[i] = (ExtSearchResult){str_dup(arena, r->title), str_dup(arena, r->url),
                                      str_dup(arena, r->extract)};
    }
    ext_run_free(run);
    return true;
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
        for (u32 i = 0; i < ext->event_count && !c.failed; i++) {
            u32 params, results;
            const ExtEvent *event = &ext->events[i];
            if (!wasm_exports(ext->module, event->function, &params, &results))
                bad(&c, "event %s: the module does not export %.*s", ext_event_name(event->on),
                    STR_ARG(event->function));
            else if (params || results)
                bad(&c, "event %s: %.*s must take and return nothing", ext_event_name(event->on),
                    STR_ARG(event->function));
        }
        // Linked once here, so that a missing import shows now and not when a
        // command is first run.
        bool links = c.failed || ext_module_links(ext, why, sizeof why);
        if (!links) bad(&c, "%.*s: %s", STR_ARG(ext->module_path), why);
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

bool extension_install(const char *from, const char *extensions_dir, bool agreed, char *id,
                       usize id_cap, bool *asks, char *error, usize error_cap) {
    Check c = {error, error_cap, false};
    if (asks) *asks = false;
    if (id && id_cap) id[0] = 0;
    Extension *ext = extension_load(from, error, error_cap);
    if (!ext) return false;
    if (id) snprintf(id, id_cap, "%.*s", STR_ARG(ext->id));
    char target[PATH_MAX], staging[PATH_MAX];
    int n = snprintf(target, sizeof target, "%s/%.*s", extensions_dir, STR_ARG(ext->id));
    int n2 =
        snprintf(staging, sizeof staging, "%s/.installing-%.*s", extensions_dir, STR_ARG(ext->id));
    // What the copy installed now was agreed to is not asked about again.
    char unused[8];
    Extension *installed =
        n < (int)sizeof target ? extension_load(target, unused, sizeof unused) : NULL;
    bool more = ext_asks_more(ext, installed);
    extension_free(installed);
    if (asks) *asks = more;
    if (more && !agreed) {
        bad(&c, ext->native
                    ? "it brings a grammar or a language server command, which is native code"
                    : "it asks for permissions that were not agreed to");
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
            else if (!str_eq(copy->id, ext->id) || (copy->native && !ext->native) ||
                     ext_lists_more(&copy->permissions, &ext->permissions))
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
