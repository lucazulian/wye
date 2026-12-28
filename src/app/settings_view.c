// The Settings tab: every key of settings.json with a control, in the groups of the
// documentation. What a row is (its type, range, group, description) comes from the schemas of
// the modules (workspace/settings_schema.h, and those of the agent, edit predictions and voice
// input) and from k_app_rows below for what the application reads itself. A change is written
// into settings.json by base/jsonc_edit, which keeps every other byte of the file, through the
// open document when there is one (so it can be undone there) and otherwise by an atomic write;
// the settings are then read again, as when the file is saved by hand.
//
// What a row shows is the value in force: what settings_write writes for the settings read (so
// a number brought within range shows as it is used), the person's value for the keys the
// application reads, else the default document's (defaults.c). The file is read again whenever
// its modification time changes, so the tab follows edits made elsewhere.
#include "app/app.h"

#include "ai/provider.h"
#include "ai/tools.h"
#include "base/fuzzy.h"
#include "base/json.h"
#include "base/jsonc_edit.h"
#include "language/language.h"
#include "predict/predict.h"
#include "text/rope.h"
#include "voice/voice.h"
#include "workspace/config.h"
#include "workspace/icon_theme.h"
#include "workspace/settings_schema.h"

#include "ext/extension.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXTENSION_NUMBER_MAX 9007199254740992.0

// What the application reads itself (agent.c, collab.c, assist.c, database.c), and the
// objects that are edited in the file.
static const SettingRow k_app_rows[] = {
    {"languages", "Editing", NULL,
     "Settings of one language that win over the general ones; choose the language above", 0, 0,
     SETTING_OBJECT, 0},
    {"theme_overrides", "Theme", NULL,
     "Colors and styles changed in every theme, or in one theme by its name", 0, 0, SETTING_OBJECT,
     0},
    {"lsp", "Language servers", NULL, "Language servers changed, or added for a language", 0, 0,
     SETTING_OBJECT, 0},
    {"extensions", "Extensions", NULL,
     "The settings extensions declare, by extension id: \"tidy\": { \"notes_folder\": ... }", 0, 0,
     SETTING_OBJECT, 0},
    {"collab.relay", "Collaboration", NULL, "The relay a shared session goes through, host:port", 0,
     0, SETTING_STRING, 0},
    {"collab.name", "Collaboration", NULL, "The name the others see at your cursor", 0, 0,
     SETTING_STRING, 0},
    {"collab.read_only", "Collaboration", NULL, "Guests can read but not edit", 0, 0, SETTING_BOOL,
     0},
    {"collab.listen_port", "Collaboration", NULL,
     "Host directly on this port, without a relay; 0 for off", 1, 65535, SETTING_NUMBER,
     SETTING_INTEGER | SETTING_ZERO | SETTING_IGNORE},
    {"ai.notify_command", "AI agent", NULL,
     "A command run when a thread finishes, fails or asks, one word a line", 0, 0, SETTING_STRINGS,
     0},
    {"ai.keep_threads", "AI agent", NULL, "Threads are kept on disk and come back with the session",
     0, 0, SETTING_BOOL, 0},
    {"ai.project_rules", "AI agent", NULL, "Wye Agent follows the project's rules file", 0, 0,
     SETTING_BOOL, 0},
    {"ai.permission_mode", "AI agent", "ask|auto|plan",
     "What the agents may run: each command asked, confined without asking, or nothing", 0, 0,
     SETTING_ENUM, 0},
    {"ai.command_network", "AI agent", NULL, "Confined commands may reach the network", 0, 0,
     SETTING_BOOL, 0},
    {"ai.command_timeout", "AI agent", NULL, "Seconds a command may run", 1, TOOL_COMMAND_TIMEOUT,
     SETTING_NUMBER, SETTING_INTEGER},
    {"ai.allowed_commands", "AI agent", NULL,
     "Commands that run without asking, by their first words", 0, 0, SETTING_STRINGS, 0},
    {"ai.denied_commands", "AI agent", NULL, "Commands refused in every mode", 0, 0,
     SETTING_STRINGS, 0},
    {"ai.web.search", "AI agent", NULL,
     "The service web_search asks: none, searxng, or the id of a search provider an extension "
     "brings",
     0, 0, SETTING_STRING, 0},
    {"ai.web.search_url", "AI agent", NULL,
     "Where the SearXNG instance is, such as http://localhost:8888", 0, 0, SETTING_STRING, 0},
    {"ai.web.allowed_sites", "AI agent", NULL,
     "Sites the agents reach without asking, such as docs.python.org or localhost:5173", 0, 0,
     SETTING_STRINGS, 0},
    {"ai.web.denied_sites", "AI agent", NULL, "Sites never reached, by any request", 0, 0,
     SETTING_STRINGS, 0},
    {"ai.browser.enabled", "AI agent", NULL,
     "The agents drive a browser of this machine (Chrome, Chromium, Edge, Brave) for pages that "
     "need one",
     0, 0, SETTING_BOOL, 0},
    {"ai.browser.program", "AI agent", NULL,
     "The browser to run, a path or a name on the PATH; empty: the first one found", 0, 0,
     SETTING_STRING, 0},
    {"ai.browser.viewport", "AI agent", NULL,
     "The size of its pages in points, width then height: 320 to 3840 by 240 to 2160", 240, 3840,
     SETTING_NUMBERS, SETTING_INTEGER},
    {"ai.browser.record", "AI agent", NULL,
     "Every browser session of a thread is recorded as a video beside its downloads", 0, 0,
     SETTING_BOOL, 0},
    {"ai.browser.idle_close", "AI agent", NULL,
     "Seconds without a call after which a thread's browser is closed", 60, 86400, SETTING_NUMBER,
     SETTING_INTEGER},
    {"ai.browser.offer_to_external_agents", "AI agent", NULL,
     "External agents are given the browser's tools too, as an MCP server", 0, 0, SETTING_BOOL, 0},
    {"ai.max_delegates", "AI agent", NULL,
     "Delegated threads one thread may have at work at once; 0: no delegation", 0,
     AGENT_DELEGATES_MAX, SETTING_NUMBER, SETTING_INTEGER},
    {"ai.follow", "AI agent", NULL, "The editors follow the agent to the files it reads and writes",
     0, 0, SETTING_BOOL, 0},
    {"ai.change_highlight_ms", "AI agent", NULL,
     "Milliseconds the lines an agent wrote stay tinted", 0, AGENT_TINT_MAX_MS, SETTING_NUMBER,
     SETTING_INTEGER},
    {"ai.default_profile", "AI agent", NULL,
     "The profile a run starts with: write, ask, minimal or one of yours", 0, 0, SETTING_STRING, 0},
    {"ai.profiles", "AI agent", NULL, "Profiles of your own: the tools Wye Agent is offered", 0, 0,
     SETTING_OBJECT, 0},
    {"inline_completions", "AI agent", NULL, "Ghost-text completions from the language server", 0,
     0, SETTING_BOOL, 0},
    {"mcp_servers", "AI agent", NULL, "MCP servers the agent can use, by name", 0, 0,
     SETTING_OBJECT, 0},
    {"agents", "AI agent", NULL, "External agents spoken to over ACP, by name", 0, 0,
     SETTING_OBJECT, 0},
    {"data_sources", "Data sources", NULL, "The databases of the Database panel, by name", 0, 0,
     SETTING_OBJECT, 0},
};

typedef enum SvHit {
    HIT_GROUP,    // a: the group
    HIT_LANGUAGE, // the language button
    HIT_OPEN,     // Open settings.json
    HIT_ERROR,    // Open at the error
    HIT_SEARCH,   // the search field
    HIT_VALUE,    // a: the row; the control of its value
    HIT_RESET,    // a: the row
    HIT_ITEM,     // a: the row, b: the item of its list
    HIT_ITEM_UP,
    HIT_ITEM_DOWN,
    HIT_ITEM_REMOVE,
    HIT_ITEM_ADD, // a: the row
} SvHit;

typedef struct SvTarget {
    RectF rect;
    u8 kind;
    i32 a, b;
} SvTarget;

// What a choice made in a list is for.
typedef enum SvChoosing {
    CHOOSE_NONE,
    CHOOSE_VALUE,    // a value of the row `choose_row`
    CHOOSE_LANGUAGE, // the language whose settings are shown
} SvChoosing;

typedef struct SettingsView {
    Tab *tab;
    const SettingRow **rows; // every table, in their order, then what extensions declare
    u32 row_count;
    u32 table_count;        // how many of them are the tables'
    Arena *extension_arena; // the rows of installed extensions, and their texts
    u64 extensions_seen;    // ext_generation when they were made
    Buffer *search_buf, *field_buf;
    Editor *search, *field;
    bool field_open;           // the field edits a value: of `editing`, item `editing_item`
    bool search_focus;         // the search has the keys (else nothing does)
    i32 editing, editing_item; // -1: the value itself; an item of a list; its count: a new one
    u32 group;                 // shown while nothing is searched
    char language[64];         // whose settings are shown; "" for the general ones

    // The file and what is in force, made again when either changes.
    Arena *arena;
    bool fresh;
    i64 mtime;
    u64 seen_settings; // App.settings_mtime when made
    Str text;          // settings.json, "" when there is none
    const JsonValue *user, *defaults, *effective;
    Str error; // why the file does not parse; empty when it does
    u32 error_at;

    // A change held while the person is asked about unsaved changes of the open file.
    char *pending_key;
    char *pending_json;
    char pending_language[64];

    SvChoosing choosing;
    i32 choose_row;
    u32 preselect; // the item of the list in force, while it is filled
    // A list of themes is open: the one selected in it is drawn (App.theme_preview) until the
    // list goes, in the window it opened in.
    bool previewing;
    u8 preview_kind; // SETTING_THEME or SETTING_ICON_THEME
    AppWindow *preview_win;

    f32 scroll, content_h, groups_scroll, groups_h;
    RectF area, list_area, groups_area;
    Array(SvTarget) targets;
    i32 hover, pressed;
    u64 revision, field_revision; // what the search and the field held when last drawn
} SettingsView;

static void refresh(App *app, SettingsView *sv);

static SettingsView *sv_of(App *app) {
    if (app->settings_view) return app->settings_view;
    SettingsView *sv = calloc(1, sizeof *sv);
    ASSERT(sv);
    const SettingRow *tables[5];
    u32 counts[5];
    tables[0] = settings_schema(&counts[0]);
    tables[1] = ai_settings_schema(&counts[1]);
    tables[2] = predict_settings_schema(&counts[2]);
    tables[3] = voice_settings_schema(&counts[3]);
    tables[4] = k_app_rows;
    counts[4] = ARRAY_LEN(k_app_rows);
    u32 total = 0;
    for (u32 t = 0; t < 5; t++) total += counts[t];
    sv->rows = calloc(total, sizeof *sv->rows);
    ASSERT(sv->rows);
    for (u32 t = 0; t < 5; t++)
        for (u32 i = 0; i < counts[t]; i++) sv->rows[sv->row_count++] = &tables[t][i];
    sv->table_count = sv->row_count;
    sv->extension_arena = arena_new(KB(4));
    sv->extensions_seen = (u64)-1;
    sv->search_buf = buf_new(1, S(""));
    sv->search = editor_new(sv->search_buf);
    sv->field_buf = buf_new(1, S(""));
    sv->field = editor_new(sv->field_buf);
    sv->arena = arena_new(KB(64));
    sv->editing = sv->choose_row = sv->hover = sv->pressed = -1;
    sv->search_focus = true;
    app->settings_view = sv;
    return sv;
}

bool settings_view_is(const Tab *t) {
    return t && t->kind == TAB_SETTINGS;
}

static bool shown(App *app) {
    SettingsView *sv = app->settings_view;
    return sv && sv->tab && app_active_tab(app) == sv->tab;
}

// --- the file and the values in force --------------------------------------------------------

static Str settings_path(Arena *arena) {
    return str_fmt(arena, "%.*s/settings.json", STR_ARG(config_dir(arena)));
}

// A JSON document from a writer's output, parsed into the view's arena.
static const JsonValue *parse_written(SettingsView *sv, ByteBuf *out) {
    const JsonValue *v =
        json_parse(sv->arena, str_dup(sv->arena, (Str){(const char *)out->items, out->len}), NULL);
    array_free(out);
    return v;
}

static void close_field(App *app, SettingsView *sv);

// The settings installed extensions declare, one row each after the tables' rows:
// "extensions.<id>.<key>", with the type and the description of the manifest. Made again
// when the list of extensions is.
static void extension_rows(App *app, SettingsView *sv) {
    if (sv->extensions_seen == ext_generation(app)) return;
    sv->extensions_seen = ext_generation(app);
    // A row being edited may be one that goes.
    if (sv->field_open) close_field(app, sv);
    sv->editing = sv->choose_row = sv->hover = sv->pressed = -1;
    array_clear(&sv->targets);
    sv->fresh = false;
    Arena *arena = sv->extension_arena;
    arena_clear(arena);
    u32 declared = 0;
    for (u32 i = 0; i < ext_installed_count(app); i++) {
        const char *id;
        const Extension *ext = ext_installed(app, i, &id);
        if (ext) declared += ext->setting_count;
    }
    sv->rows = realloc(sv->rows, (sv->table_count + declared + 1) * sizeof *sv->rows);
    ASSERT(sv->rows);
    sv->row_count = sv->table_count;
    for (u32 i = 0; i < ext_installed_count(app); i++) {
        const char *id;
        const Extension *ext = ext_installed(app, i, &id);
        for (u32 k = 0; ext && k < ext->setting_count; k++) {
            const ExtSetting *setting = &ext->settings[k];
            SettingRow *row = arena_alloc_n(arena, SettingRow, 1);
            Str about = setting->description.len ? setting->description : S("A setting");
            *row = (SettingRow){
                .key = str_cstr(arena,
                                str_fmt(arena, "extensions.%s.%.*s", id, STR_ARG(setting->key))),
                .group = "Extensions",
                .description = str_cstr(
                    arena, str_fmt(arena, "%.*s (%.*s)", STR_ARG(about), STR_ARG(ext->name))),
                .kind = setting->fallback->type == JSON_STRING   ? SETTING_STRING
                        : setting->fallback->type == JSON_NUMBER ? SETTING_NUMBER
                                                                 : SETTING_BOOL,
                // A manifest gives a number no range: any a JSON number holds exactly.
                .min = -EXTENSION_NUMBER_MAX,
                .max = EXTENSION_NUMBER_MAX,
            };
            sv->rows[sv->row_count++] = row;
        }
    }
}

static void refresh(App *app, SettingsView *sv) {
    extension_rows(app, sv);
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, settings_path(scratch.arena));
    FileInfo info = os_file_info(path);
    i64 mtime = info.exists ? info.mtime_ns : 0;
    if (sv->fresh && mtime == sv->mtime && sv->seen_settings == (u64)app->settings_mtime) {
        scratch_end(scratch);
        return;
    }
    arena_clear(sv->arena);
    sv->fresh = true;
    sv->mtime = mtime;
    sv->seen_settings = (u64)app->settings_mtime;
    sv->text = S("");
    sv->error = S("");
    sv->error_at = 0;
    Str text;
    if (os_read_file(scratch.arena, path, &text)) sv->text = str_dup(sv->arena, text);
    sv->user = NULL;
    bool blank = true;
    for (usize i = 0; i < sv->text.len && blank; i++)
        blank = sv->text.ptr[i] == ' ' || sv->text.ptr[i] == '\n' || sv->text.ptr[i] == '\t' ||
                sv->text.ptr[i] == '\r';
    if (!blank) {
        Str err = {0};
        sv->user = json_parse(sv->arena, sv->text, &err);
        if (!sv->user || sv->user->type != JSON_OBJECT) {
            sv->user = NULL;
            sv->error = err.len ? str_dup(sv->arena, err) : S("the file is not a JSON object");
            // "line N, column M" leads the parser's message: the place to open the file at.
            Str e = sv->error;
            u32 line = 0, col = 0;
            if (str_starts_with(e, S("line "))) {
                usize i = 5;
                while (i < e.len && e.ptr[i] >= '0' && e.ptr[i] <= '9')
                    line = line * 10 + (u32)(e.ptr[i++] - '0');
                if (str_starts_with(str_sub(e, i, e.len), S(", column "))) {
                    i += 9;
                    while (i < e.len && e.ptr[i] >= '0' && e.ptr[i] <= '9')
                        col = col * 10 + (u32)(e.ptr[i++] - '0');
                }
            }
            u32 at = 0;
            for (u32 l = 1; l < line && at < sv->text.len; at++)
                if (sv->text.ptr[at] == '\n') l++;
            sv->error_at = (u32)MIN((usize)at + (col ? col - 1 : 0), sv->text.len);
        }
    }
    sv->defaults = json_parse(sv->arena, app_default_settings(app, scratch.arena), NULL);
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &app->settings);
    json_end_object(&w);
    sv->effective = parse_written(sv, &out);
    scratch_end(scratch);
}

static bool in_workspace_table(const SettingRow *row) {
    u32 n;
    const SettingRow *rows = settings_schema(&n);
    return row >= rows && row < rows + n;
}

static bool for_language(const SettingsView *sv, const SettingRow *row) {
    return sv->language[0] && (row->flags & SETTING_LANGUAGE);
}

// The person's value at a dotted key. *modified also when a key above it holds something
// else than an object, a shorthand such as "cursor": "block" that sets it.
static const JsonValue *user_at(const JsonValue *root, Str key, bool *modified) {
    *modified = false;
    const JsonValue *v = root;
    while (v && key.len) {
        usize dot = str_find_char(key, '.');
        Str part = dot == STR_NPOS ? key : str_sub(key, 0, dot);
        key = dot == STR_NPOS ? S("") : str_sub(key, dot + 1, key.len);
        if (v->type != JSON_OBJECT) {
            *modified = true;
            return NULL;
        }
        const JsonValue *next = NULL;
        for (u32 i = v->member_count; i-- > 0;)
            if (str_eq(v->members[i].key, part)) {
                next = v->members[i].value;
                break;
            }
        v = next;
    }
    if (v) *modified = true;
    return v;
}

static const JsonValue *language_object(const JsonValue *root, Str language) {
    const JsonValue *langs = json_get(root, "languages");
    if (!langs || langs->type != JSON_OBJECT) return NULL;
    for (u32 i = langs->member_count; i-- > 0;)
        if (str_eq(langs->members[i].key, language)) return langs->members[i].value;
    return NULL;
}

// The value of a row in force, and whether the person set it. NULL for a row that does not
// apply as things are (theme.mode while "theme" is a name).
static const JsonValue *value_of(SettingsView *sv, const SettingRow *row, bool *modified) {
    Str key = str_from_cstr(row->key);
    if (for_language(sv, row)) {
        Str name = str_from_cstr(sv->language);
        const JsonValue *v = user_at(language_object(sv->user, name), key, modified);
        if (v) return v;
        bool unused;
        v = user_at(language_object(sv->defaults, name), key, &unused);
        if (v) return v;
        return user_at(sv->effective, key, &unused);
    }
    const JsonValue *mine = user_at(sv->user, key, modified);
    bool unused;
    if (in_workspace_table(row)) return user_at(sv->effective, key, &unused);
    if (mine) return mine;
    return user_at(sv->defaults, key, &unused);
}

static bool row_applies(SettingsView *sv, const SettingRow *row) {
    if (row->flags & SETTING_ALIAS) return false;
    if (sv->language[0] && !(row->flags & SETTING_LANGUAGE)) return false;
    bool modified;
    const JsonValue *v = value_of(sv, row, &modified);
    if (!v) return false;
    // "theme" as an object is shown through theme.mode, theme.light and theme.dark.
    if (v->type == JSON_OBJECT && row->kind != SETTING_OBJECT && row->kind != SETTING_ENUM)
        return false;
    return true;
}

// "soft_wrap" is "Soft wrap"; "cursor.width" is "Cursor width".
static Str row_title(Arena *arena, const SettingRow *row) {
    Str key = str_dup(arena, str_from_cstr(row->key));
    char *p = (char *)key.ptr;
    for (usize i = 0; i < key.len; i++)
        if (p[i] == '_' || p[i] == '.') p[i] = ' ';
    if (key.len && p[0] >= 'a' && p[0] <= 'z') p[0] = (char)(p[0] - 'a' + 'A');
    return key;
}

// What a row's control shows: an ENUM written as an object ("autosave": {"after_delay": ...})
// is the name of its member.
static Str value_text(Arena *arena, const SettingRow *row, const JsonValue *v) {
    if (!v) return S("");
    if (row->kind == SETTING_ENUM && v->type == JSON_OBJECT && v->member_count)
        return v->members[0].key;
    return setting_text(arena, v);
}

// --- search ----------------------------------------------------------------------------------

static Str search_text(SettingsView *sv, Arena *arena) {
    return str_trim(rope_to_str(buf_text(sv->search_buf), arena));
}

// Whether a row is shown for the search: "@modified" keeps the rows set in the file, the rest
// is matched fuzzily against the key and the title, and against the description when it
// matches well there. *score orders the results.
static bool row_matches(SettingsView *sv, const SettingRow *row, Str query, Arena *arena,
                        i32 *score) {
    *score = 0;
    if (str_starts_with(query, S("@modified"))) {
        bool modified;
        value_of(sv, row, &modified);
        if (!modified) return false;
        query = str_trim(str_sub(query, 9, query.len));
    }
    if (!query.len) return true;
    // A key or title found, typos and all, comes before a description that matches well.
    i32 s, best = INT32_MIN;
    if (fuzzy_find(query, str_from_cstr(row->key), &s)) best = MAX(best, s + 1000);
    if (fuzzy_find(query, row_title(arena, row), &s)) best = MAX(best, s + 1000);
    if (best == INT32_MIN && fuzzy_find(query, str_from_cstr(row->description), &s) && s > 0)
        best = s;
    *score = best;
    return best != INT32_MIN;
}

typedef struct Shown {
    i32 row;
    i32 score;
} Shown;

static int shown_order(const void *a, const void *b) {
    const Shown *x = a, *y = b;
    if (x->score != y->score) return x->score > y->score ? -1 : 1;
    return x->row - y->row;
}

// A group with no row as things are (Fonts, for one language) gives way to the first that has.
static void keep_group(SettingsView *sv) {
    u32 count;
    const char *const *names = settings_groups(&count);
    i32 first = -1;
    for (u32 g = 0; g < count; g++)
        for (u32 i = 0; i < sv->row_count; i++)
            if (!strcmp(sv->rows[i]->group, names[g]) && row_applies(sv, sv->rows[i])) {
                if (g == sv->group) return;
                if (first < 0) first = (i32)g;
                break;
            }
    if (first >= 0) sv->group = (u32)first;
}

// The rows to draw, in order: those of the group chosen, or the matches of the search, best
// first. In `arena`.
static u32 rows_shown(SettingsView *sv, Arena *arena, Shown **out) {
    keep_group(sv);
    Str query = search_text(sv, arena);
    u32 groups;
    const char *const *names = settings_groups(&groups);
    Shown *list = arena_alloc_n(arena, Shown, sv->row_count + 1);
    u32 n = 0;
    for (u32 i = 0; i < sv->row_count; i++) {
        const SettingRow *row = sv->rows[i];
        if (!row_applies(sv, row)) continue;
        i32 score = 0;
        if (query.len) {
            if (!row_matches(sv, row, query, arena, &score)) continue;
        } else if (sv->group < groups && strcmp(row->group, names[sv->group]) != 0) {
            continue;
        }
        list[n++] = (Shown){(i32)i, score};
    }
    if (query.len && !str_starts_with(query, S("@modified")))
        qsort(list, n, sizeof *list, shown_order);
    *out = list;
    return n;
}

// --- writing -----------------------------------------------------------------------------------

// The path of a row's key in the file, in `arena`.
static u32 key_path(SettingsView *sv, const SettingRow *row, const char *language, Arena *arena,
                    Str **out) {
    Str key = str_from_cstr(row->key);
    Str *parts = arena_alloc_n(arena, Str, 10);
    u32 n = 0;
    if (language && language[0] && (row->flags & SETTING_LANGUAGE)) {
        parts[n++] = S("languages");
        parts[n++] = str_dup(arena, str_from_cstr(language));
    }
    while (key.len && n < 10) {
        usize dot = str_find_char(key, '.');
        parts[n++] = dot == STR_NPOS ? key : str_sub(key, 0, dot);
        key = dot == STR_NPOS ? S("") : str_sub(key, dot + 1, key.len);
    }
    UNUSED(sv);
    *out = parts;
    return n;
}

// The text with the change made; false with the reason in the status bar. A key above the one
// written that holds a shorthand ("cursor": "block") is first written out as the object in
// force, which it stands for.
static bool changed_text(App *app, SettingsView *sv, Str text, const SettingRow *row,
                         const char *language, Str json, Arena *arena, Str *out) {
    Str *path;
    u32 n = key_path(sv, row, language, arena, &path);
    Str error = {0};
    if (json.len) {
        const JsonValue *root = json_parse(arena, text, NULL);
        const JsonValue *v = root;
        for (u32 d = 0; d + 1 < n && v; d++) {
            const JsonValue *next = NULL;
            for (u32 i = 0; v->type == JSON_OBJECT && i < v->member_count; i++)
                if (str_eq(v->members[i].key, path[d])) next = v->members[i].value;
            if (next && next->type != JSON_OBJECT) {
                // Its value in force, from the start of the path.
                Str dotted = path[0];
                for (u32 k = 1; k <= d; k++)
                    dotted = str_fmt(arena, "%.*s.%.*s", STR_ARG(dotted), STR_ARG(path[k]));
                bool unused;
                const JsonValue *whole = user_at(sv->effective, dotted, &unused);
                if (!whole || whole->type != JSON_OBJECT) break;
                ByteBuf buf = {0};
                JsonWriter w = json_writer(&buf);
                json_write_value(&w, whole);
                Str written = str_dup(arena, (Str){(const char *)buf.items, buf.len});
                array_free(&buf);
                if (!jsonc_set(text, path, d + 1, written, arena, &text, &error)) break;
                break;
            }
            v = next;
        }
    }
    if (error.len || !jsonc_set(text, path, n, json, arena, out, &error)) {
        app_set_status(app, "settings.json: %.*s", STR_ARG(error));
        return false;
    }
    return true;
}

// The first byte that differs and the bytes after it that are the same, as one replacement.
static Replacement difference(Str from, Str to) {
    usize start = 0;
    while (start < from.len && start < to.len && from.ptr[start] == to.ptr[start]) start++;
    usize end_from = from.len, end_to = to.len;
    while (end_from > start && end_to > start && from.ptr[end_from - 1] == to.ptr[end_to - 1])
        end_from--, end_to--;
    return (Replacement){(u32)start, (u32)end_from, str_sub(to, start, end_to)};
}

static void forget_pending(SettingsView *sv) {
    free(sv->pending_key);
    free(sv->pending_json);
    sv->pending_key = sv->pending_json = NULL;
}

static const SettingRow *row_named(SettingsView *sv, const char *key) {
    for (u32 i = 0; i < sv->row_count; i++)
        if (!strcmp(sv->rows[i]->key, key)) return sv->rows[i];
    return NULL;
}

// Makes the change: in the open document, saved, or in the file. `ask`: an open document with
// unsaved changes is first asked about.
static void commit(App *app, const SettingRow *row, const char *language, Str json, bool ask);

static void unsaved_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    SettingsView *sv = sv_of(app);
    if (!sv->pending_key) return;
    const SettingRow *row = row_named(sv, sv->pending_key);
    ArenaMark scratch = scratch_begin(NULL);
    Str json = str_dup(scratch.arena, str_from_cstr(sv->pending_json));
    char language[64];
    snprintf(language, sizeof language, "%s", sv->pending_language);
    forget_pending(sv);
    if (item && item->ref == 0 && row) commit(app, row, language, json, false);
    scratch_end(scratch);
}

static void commit(App *app, const SettingRow *row, const char *language, Str json, bool ask) {
    SettingsView *sv = sv_of(app);
    refresh(app, sv);
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    os_make_dir(str_cstr(scratch.arena, dir));
    char *path = str_cstr(scratch.arena, settings_path(scratch.arena));
    OpenDoc *od = app_find_doc(app, path);
    if (od && ask && app_is_dirty(od)) {
        forget_pending(sv);
        sv->pending_key = strdup(row->key);
        sv->pending_json = strdup(str_cstr(scratch.arena, json));
        ASSERT(sv->pending_key && sv->pending_json);
        snprintf(sv->pending_language, sizeof sv->pending_language, "%s", language);
        static const char *const k_choices[] = {"Save settings.json with this change", "Cancel"};
        app_ask(app, "settings.json has unsaved changes", k_choices, ARRAY_LEN(k_choices),
                unsaved_answer);
        scratch_end(scratch);
        return;
    }
    if (!od && sv->error.len) {
        app_set_status(app, "settings.json does not parse: fix it first");
        scratch_end(scratch);
        return;
    }
    Str text = od ? rope_to_str(buf_text(od->doc->buf), scratch.arena) : sv->text;
    Str changed;
    if (!changed_text(app, sv, text, row, language, json, scratch.arena, &changed)) {
        scratch_end(scratch);
        return;
    }
    if (str_eq(changed, text)) {
        scratch_end(scratch);
        return;
    }
    bool saved;
    if (od) {
        Replacement r = difference(text, changed);
        app_edit_doc(app, od, &r, 1);
        saved = app_save_now(app, od);
    } else {
        saved = os_write_file(path, changed);
    }
    if (!saved) app_set_status(app, "settings.json could not be written");
    sv->fresh = false;
    app_reload_config(app);
    refresh(app, sv);
    app->dirty = true;
    scratch_end(scratch);
}

// What a person typed or chose for a row, written. Empty text for a list empties it.
static void put_text(App *app, const SettingRow *row, Str typed) {
    SettingsView *sv = sv_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str json, note;
    if (!setting_encode(scratch.arena, row, typed, &json, &note)) {
        app_set_status(app, "%s: %.*s", row->key, STR_ARG(note));
    } else {
        commit(app, row, for_language(sv, row) ? sv->language : "", json, true);
        if (note.len) app_set_status(app, "%s: %.*s", row->key, STR_ARG(note));
    }
    scratch_end(scratch);
}

static void reset_row(App *app, const SettingRow *row) {
    SettingsView *sv = sv_of(app);
    commit(app, row, for_language(sv, row) ? sv->language : "", S(""), true);
}

// --- lists of values to choose from -----------------------------------------------------------

static void add_item_detail(App *app, Str label, Str detail, u32 ref, bool current) {
    PickItem it = {0};
    snprintf(it.label, sizeof it.label, "%.*s", STR_ARG(label));
    snprintf(it.detail, sizeof it.detail, "%.*s", STR_ARG(detail));
    it.ref = ref;
    if (current) sv_of(app)->preselect = (u32)app->win->picker.all.len;
    array_push(&app->win->picker.all, it);
}

static void add_item(App *app, Str label, u32 ref, bool current) {
    add_item_detail(app, label, S(""), ref, current);
}

// The themes, or the icon themes, there are to choose from: Wye's own, the files of the
// configuration folder, those of the extensions. Free the list with array_free.
static void theme_choices(App *app, bool icons, ThemeChoices *list) {
    ArenaMark scratch = scratch_begin(NULL);
    if (icons)
        theme_choices_add(list, S(ICON_THEME_BUILTIN), THEME_ORIGIN_BUILTIN);
    else
        theme_choices_add_builtin(list);
    theme_choices_add_files(list,
                            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/%s",
                                                            STR_ARG(config_dir(scratch.arena)),
                                                            icons ? "icon_themes" : "themes")));
    ext_theme_choices(app, icons, list);
    scratch_end(scratch);
}

// The list of the themes: beside each name where it comes from, for a theme of colors that
// can be read whether it is a light or a dark one, and which one the setting holds now.
static void add_themes(App *app, bool icons, Str current) {
    static const char *const k_origin[] = {"built-in", "file", "extension"};
    ThemeChoices list = {0};
    theme_choices(app, icons, &list);
    for (usize i = 0; i < list.len; i++) {
        ArenaMark scratch = scratch_begin(NULL);
        Str name = str_from_cstr(list.items[i].name);
        Str detail = str_from_cstr(k_origin[list.items[i].origin]);
        ThemeSpec spec;
        i64 mtime;
        Str why;
        if (!icons && app_read_theme(app, name, &spec, &mtime, scratch.arena, &why))
            detail = str_fmt(scratch.arena, "%.*s, %s", STR_ARG(detail),
                             theme_is_dark(&spec) ? "dark" : "light");
        bool is_current = str_eq(name, current);
        if (is_current) detail = str_fmt(scratch.arena, "%.*s, current", STR_ARG(detail));
        add_item_detail(app, name, detail, 0, is_current);
        scratch_end(scratch);
    }
    array_free(&list);
}

static bool font_file(Str name) {
    return str_ends_with(name, S(".ttf")) || str_ends_with(name, S(".otf")) ||
           str_ends_with(name, S(".ttc")) || str_ends_with(name, S(".TTF")) ||
           str_ends_with(name, S(".OTF"));
}

// The families of the installed fonts, as the names of their files say them: "JetBrainsMono"
// for JetBrainsMono-Bold.ttf, which font_find finds again by that name.
static void add_fonts(App *app, Str current) {
    char dirs[OS_FONT_DIRS][512];
    u32 n = os_font_dirs(dirs);
    ArenaMark scratch = scratch_begin(NULL);
    Array(Str) seen = {0};
    // Folders one level down too, as fonts are often grouped in them.
    char *stack[64];
    u32 top = 0;
    for (u32 i = 0; i < n && top < ARRAY_LEN(stack); i++)
        stack[top++] = str_cstr(scratch.arena, str_from_cstr(dirs[i]));
    u32 visited = 0;
    while (top && visited < 256 && seen.len < 2000) {
        char *dir = stack[--top];
        visited++;
        DIR *d = opendir(dir);
        for (struct dirent *e; d && (e = readdir(d));) {
            if (e->d_name[0] == '.') continue;
            Str name = str_from_cstr(e->d_name);
            if (!font_file(name)) {
                if (e->d_type == DT_DIR && top < ARRAY_LEN(stack))
                    stack[top++] = str_cstr(scratch.arena,
                                            str_fmt(scratch.arena, "%s/%.*s", dir, STR_ARG(name)));
                continue;
            }
            name.len -= 4;
            usize dash = str_find_char(name, '-');
            if (dash != STR_NPOS) name.len = dash;
            if (!name.len) continue;
            bool dup = false;
            for (usize k = 0; k < seen.len && !dup; k++) dup = str_eq(seen.items[k], name);
            if (dup) continue;
            Str kept = str_dup(scratch.arena, name);
            array_push(&seen, kept);
        }
        if (d) closedir(d);
    }
    for (usize k = 0; k < seen.len; k++)
        add_item(app, seen.items[k], 0, str_eq(seen.items[k], current));
    array_free(&seen);
    scratch_end(scratch);
}

// Draws with the theme, or the icon theme, `name` instead of the settings'; "" for the
// settings' again.
static void preview_show(App *app, SettingsView *sv, const char *name) {
    char *shown = sv->preview_kind == SETTING_THEME ? app->theme_preview : app->icon_theme_preview;
    if (!strcmp(shown, name)) return;
    snprintf(shown, sizeof app->theme_preview, "%s", name);
    app_apply_theme(app);
}

static void stop_preview(App *app) {
    SettingsView *sv = app->settings_view;
    if (!sv || !sv->previewing) return;
    preview_show(app, sv, "");
    sv->previewing = false;
    sv->preview_win = NULL;
}

static void chosen(App *app, const PickItem *item, Str text) {
    SettingsView *sv = sv_of(app);
    SvChoosing what = sv->choosing;
    sv->choosing = CHOOSE_NONE;
    // The settings' theme again first: the one chosen is drawn once it is written, and a
    // change that is refused or still asked about leaves nothing of the list behind.
    stop_preview(app);
    if (!item) return;
    Str label = str_from_cstr(item->label);
    if (what == CHOOSE_LANGUAGE) {
        snprintf(sv->language, sizeof sv->language, "%.*s", item->ref ? (int)label.len : 0,
                 label.ptr);
        sv->scroll = 0;
        app->dirty = true;
        return;
    }
    if (what != CHOOSE_VALUE || sv->choose_row < 0) return;
    // Free text is a value too: a font by its path, a theme not yet installed.
    put_text(app, sv->rows[sv->choose_row], text.len && !item->label[0] ? text : label);
}

// The list of a row's choices: the languages, or the installed themes, icon themes or fonts.
static void open_choices(App *app, i32 row_index, SvChoosing what) {
    SettingsView *sv = sv_of(app);
    stop_preview(app); // of a list of themes this one takes the place of
    Picker *pk = &app->win->picker;
    array_clear(&pk->all);
    sv->preselect = 0;
    ArenaMark scratch = scratch_begin(NULL);
    const char *title = "Language";
    if (what == CHOOSE_LANGUAGE) {
        add_item(app, S("All languages"), 0, !sv->language[0]);
        for (u32 i = 0; i < registry_count(app->languages); i++) {
            Str name = language_name(registry_at(app->languages, i));
            add_item(app, name, 1, str_eq(name, str_from_cstr(sv->language)));
        }
    } else {
        const SettingRow *row = sv->rows[row_index];
        bool modified;
        Str current = value_text(scratch.arena, row, value_of(sv, row, &modified));
        title = row->key;
        if (row->kind == SETTING_THEME || row->kind == SETTING_ICON_THEME) {
            add_themes(app, row->kind == SETTING_ICON_THEME, current);
            sv->previewing = true;
            sv->preview_kind = row->kind;
            sv->preview_win = app->win;
        } else {
            add_fonts(app, current);
        }
    }
    sv->choosing = what;
    sv->choose_row = row_index;
    picker_open_list(app, title, chosen);
    pk->preselect = sv->preselect;
    pk->free_text = what == CHOOSE_VALUE;
    scratch_end(scratch);
}

// The list a theme is being chosen from, or NULL once it is gone: closed, replaced by another
// list, or its window closed.
static Picker *preview_picker(App *app, SettingsView *sv) {
    for (usize i = 0; i < app->windows.len; i++) {
        AppWindow *w = app->windows.items[i];
        if (w != sv->preview_win) continue;
        return w->picker.open && w->picker.accept == chosen ? &w->picker : NULL;
    }
    return NULL;
}

// While a list of themes is open, the theme selected in it is the one drawn; with nothing
// selected (no name matches what is typed) and once the list is gone, the settings' is.
void settings_view_tick(App *app) {
    SettingsView *sv = app->settings_view;
    if (!sv || !sv->previewing) return;
    Picker *pk = preview_picker(app, sv);
    if (!pk) {
        sv->choosing = CHOOSE_NONE;
        stop_preview(app);
        return;
    }
    preview_show(app, sv, pk->selected < pk->items.len ? pk->items.items[pk->selected].label : "");
}

// --- choosing a theme without the tab ------------------------------------------------------------

// The row a theme chosen now is written to: "theme", or with a light and a dark theme the
// one of the two in use.
static i32 theme_row(App *app, SettingsView *sv, bool icons) {
    const Settings *s = &app->settings;
    const char *in_use =
        settings_theme_name(s, !app->win->window || window_dark_appearance(app->win->window));
    const char *key = icons                      ? "icon_theme"
                      : in_use == s->theme_light ? "theme.light"
                      : in_use == s->theme_dark  ? "theme.dark"
                                                 : "theme";
    u32 row = 0;
    while (row < sv->row_count && strcmp(sv->rows[row]->key, key)) row++;
    ASSERT(row < sv->row_count); // the schema has a row for each of these keys
    return (i32)row;
}

void act_choose_theme(App *app, int icons, int b) {
    UNUSED(b);
    SettingsView *sv = sv_of(app);
    refresh(app, sv);
    open_choices(app, theme_row(app, sv, icons != 0), CHOOSE_VALUE);
    // Only a theme there is: what is typed filters the list, and is not a name of its own.
    app->win->picker.free_text = false;
    snprintf(app->win->picker.title, sizeof app->win->picker.title, "%s",
             icons ? "Icon theme" : "Theme");
}

void settings_view_set_theme(App *app, Str name, bool icons) {
    SettingsView *sv = sv_of(app);
    refresh(app, sv);
    ThemeChoices list = {0};
    theme_choices(app, icons, &list);
    bool known = theme_choices_find(&list, name) < list.len;
    array_free(&list);
    if (!known)
        app_set_status(app, "there is no %s \"%.*s\"", icons ? "icon theme" : "theme",
                       STR_ARG(name));
    else
        put_text(app, sv->rows[theme_row(app, sv, icons)], name);
}

void settings_view_set(App *app, const char *key, Str value) {
    SettingsView *sv = sv_of(app);
    refresh(app, sv);
    const SettingRow *row = row_named(sv, key);
    if (row) put_text(app, row, value);
}

// A value of an ENUM row, chosen from its menu ("settings-choose:N").
void settings_view_choose(App *app, u32 index) {
    SettingsView *sv = sv_of(app);
    if (sv->choose_row < 0 || (u32)sv->choose_row >= sv->row_count) return;
    const SettingRow *row = sv->rows[sv->choose_row];
    Str value;
    if (!setting_value_at(row, index, &value)) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str json = setting_value_json(scratch.arena, value);
    // "after_delay" is an object that holds the delay; the one in force is kept.
    if (!strcmp(row->key, "autosave") && str_eq(value, S("after_delay")))
        json = str_fmt(scratch.arena, "{\"after_delay\": {\"milliseconds\": %u}}",
                       app->settings.autosave_delay_ms);
    commit(app, row, for_language(sv, row) ? sv->language : "", json, true);
    scratch_end(scratch);
}

static void open_menu(App *app, i32 row_index, RectF under) {
    SettingsView *sv = sv_of(app);
    const SettingRow *row = sv->rows[row_index];
    ArenaMark scratch = scratch_begin(NULL);
    MenuRowDef defs[32];
    u32 n = 0;
    Str value;
    while (n < ARRAY_LEN(defs) && setting_value_at(row, n, &value)) {
        defs[n].label = value.len ? str_cstr(scratch.arena, value) : "(none)";
        defs[n].action = str_cstr(scratch.arena, str_fmt(scratch.arena, "settings-choose:%u", n));
        n++;
    }
    sv->choose_row = row_index;
    menus_open_rows(app, under.x, under.y + under.h, defs, n);
    scratch_end(scratch);
}

// --- the field ---------------------------------------------------------------------------------

static void set_editor_text(Editor *ed, Str text) {
    Buffer *buf = editor_buffer(ed);
    editor_select_all(ed);
    buf_edit(buf, 0, buf_len(buf), text);
    editor_select_all(ed);
}

// The items of a list row, as text, in `arena`.
static u32 list_items(Arena *arena, const JsonValue *v, Str **out) {
    u32 n = v && v->type == JSON_ARRAY ? v->item_count : 0;
    Str *items = arena_alloc_n(arena, Str, n + 1);
    for (u32 i = 0; i < n; i++) items[i] = setting_text(arena, v->items[i]);
    *out = items;
    return n;
}

static void open_field(App *app, i32 row_index, i32 item) {
    SettingsView *sv = sv_of(app);
    const SettingRow *row = sv->rows[row_index];
    ArenaMark scratch = scratch_begin(NULL);
    bool modified;
    const JsonValue *v = value_of(sv, row, &modified);
    Str text = S("");
    if (item < 0) {
        text = value_text(scratch.arena, row, v);
    } else {
        Str *items;
        u32 n = list_items(scratch.arena, v, &items);
        if ((u32)item < n) text = items[item];
    }
    sv->field_open = true;
    sv->editing = row_index;
    sv->editing_item = item;
    sv->search_focus = false;
    set_editor_text(sv->field, text);
    app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
    scratch_end(scratch);
}

static void close_field(App *app, SettingsView *sv) {
    sv->field_open = false;
    sv->editing = -1;
    sv->search_focus = true;
    app->dirty = true;
}

// A list with one item changed, added (at its count), moved or removed, written.
static void put_list(App *app, i32 row_index, const Str *items, u32 n) {
    SettingsView *sv = sv_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str lines = S("");
    for (u32 i = 0; i < n; i++)
        lines =
            str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(lines), i ? "\n" : "", STR_ARG(items[i]));
    put_text(app, sv->rows[row_index], lines);
    scratch_end(scratch);
}

static void edit_list(App *app, i32 row_index, i32 item, i32 how, Str with) {
    SettingsView *sv = sv_of(app);
    const SettingRow *row = sv->rows[row_index];
    ArenaMark scratch = scratch_begin(NULL);
    bool modified;
    Str *items;
    u32 n = list_items(scratch.arena, value_of(sv, row, &modified), &items);
    Str *out = arena_alloc_n(scratch.arena, Str, n + 2);
    u32 m = 0;
    for (u32 i = 0; i < n; i++) out[m++] = items[i];
    if (how == 0) { // replace, or add at the end; empty text removes
        if (item >= 0 && (u32)item < m) {
            out[item] = with;
        } else {
            out[m++] = with;
        }
        u32 k = 0;
        for (u32 i = 0; i < m; i++)
            if (str_trim(out[i]).len) out[k++] = out[i];
        m = k;
    } else if (how == 1 && item > 0 && (u32)item < m) { // up
        Str t = out[item - 1];
        out[item - 1] = out[item];
        out[item] = t;
    } else if (how == 2 && item >= 0 && (u32)item + 1 < m) { // down
        Str t = out[item + 1];
        out[item + 1] = out[item];
        out[item] = t;
    } else if (how == 3 && item >= 0 && (u32)item < m) { // remove
        for (u32 i = (u32)item; i + 1 < m; i++) out[i] = out[i + 1];
        m--;
    } else {
        scratch_end(scratch);
        return;
    }
    put_list(app, row_index, out, m);
    scratch_end(scratch);
}

static void apply_field(App *app) {
    SettingsView *sv = sv_of(app);
    if (!sv->field_open || sv->editing < 0) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str typed = rope_to_str(buf_text(sv->field_buf), scratch.arena);
    i32 row = sv->editing, item = sv->editing_item;
    close_field(app, sv);
    if (item >= 0)
        edit_list(app, row, item, 0, typed);
    else
        put_text(app, sv->rows[row], typed);
    scratch_end(scratch);
}

// --- the tab -----------------------------------------------------------------------------------

static Pane *pane_of(App *app, Tab *t, u32 *index) {
    Pane *stack[64];
    u32 top = 0;
    stack[top++] = app->win->root_pane;
    while (top) {
        Pane *p = stack[--top];
        if (p->split) {
            if (top + 2 <= ARRAY_LEN(stack)) {
                stack[top++] = p->a;
                stack[top++] = p->b;
            }
            continue;
        }
        for (usize i = 0; i < p->tabs.len; i++)
            if (p->tabs.items[i] == t) {
                *index = (u32)i;
                return p;
            }
    }
    return NULL;
}

static void show_tab(App *app) {
    SettingsView *sv = sv_of(app);
    u32 index;
    Pane *found = sv->tab ? pane_of(app, sv->tab, &index) : NULL;
    if (found) {
        app_activate(app, found, index);
    } else {
        OpenDoc *od = app_add_virtual(app, doc_new(1), "Settings");
        Tab *t = app_show_doc(app, od);
        t->kind = TAB_SETTINGS;
        sv->tab = t;
        sv->fresh = false;
    }
    sv->search_focus = true;
    app->win->focus = FOCUS_EDITOR;
    app->dirty = true;
}

// Opens settings.json with the cursor on a key: the row's, or where it would go.
static void edit_in_json(App *app, const SettingRow *row) {
    SettingsView *sv = sv_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, settings_path(scratch.arena));
    if (!os_file_info(path).exists) {
        os_make_dir(str_cstr(scratch.arena, config_dir(scratch.arena)));
        os_write_file(path, S("{\n}\n"));
    }
    Tab *t = app_open_path(app, path);
    if (t && t->kind == TAB_TEXT && row) {
        Str *keys;
        u32 n = key_path(sv, row, sv->language, scratch.arena, &keys);
        Str text = rope_to_str(buf_text(t->od->doc->buf), scratch.arena);
        u32 at, depth;
        jsonc_find(text, keys, n, &at, &depth);
        editor_set_cursor(t->ed, MIN(at, buf_len(t->od->doc->buf)));
        t->view.seen_revision = 0; // brought into view
    }
    app->win->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}

static void open_at_error(App *app) {
    SettingsView *sv = sv_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    Tab *t = app_open_path(app, str_cstr(scratch.arena, settings_path(scratch.arena)));
    if (t && t->kind == TAB_TEXT) {
        editor_set_cursor(t->ed, MIN(sv->error_at, buf_len(t->od->doc->buf)));
        t->view.seen_revision = 0; // brought into view
    }
    app->win->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}

// The row the keyboard acts on for Reset and Edit in settings.json: the one being edited, else
// the one under the pointer, else the first shown.
static i32 current_row(App *app, SettingsView *sv) {
    if (sv->editing >= 0) return sv->editing;
    if (sv->hover >= 0 && (usize)sv->hover < sv->targets.len) {
        const SvTarget *t = &sv->targets.items[sv->hover];
        if (t->kind >= HIT_VALUE) return t->a;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Shown *list;
    i32 row = rows_shown(sv, scratch.arena, &list) ? list[0].row : -1;
    scratch_end(scratch);
    UNUSED(app);
    return row;
}

void act_settings_view(App *app, int what, int b) {
    UNUSED(b);
    if (what == SETTINGS_VIEW_OPEN) {
        show_tab(app);
        return;
    }
    SettingsView *sv = app->settings_view;
    if (!sv || !sv->tab) return;
    switch (what) {
    case SETTINGS_VIEW_FOCUS_SEARCH:
        show_tab(app);
        close_field(app, sv);
        editor_select_all(sv->search);
        break;
    case SETTINGS_VIEW_RESET: {
        refresh(app, sv);
        i32 row = current_row(app, sv);
        if (row >= 0) reset_row(app, sv->rows[row]);
        break;
    }
    case SETTINGS_VIEW_EDIT_JSON: {
        refresh(app, sv);
        i32 row = current_row(app, sv);
        edit_in_json(app, row >= 0 ? sv->rows[row] : NULL);
        break;
    }
    case SETTINGS_VIEW_APPLY:
        apply_field(app);
        break;
    case SETTINGS_VIEW_ESCAPE:
        if (sv->field_open) {
            close_field(app, sv);
        } else if (buf_len(sv->search_buf)) {
            set_editor_text(sv->search, S(""));
            sv->scroll = 0;
        }
        break;
    case SETTINGS_VIEW_LANGUAGE:
        open_choices(app, -1, CHOOSE_LANGUAGE);
        break;
    case SETTINGS_VIEW_SCROLL: {
        f32 sign = b < 0 ? -1.0f : 1.0f;
        u32 step = (u32)abs(b);
        if (step == 1) sv->scroll += sign * px(app, 40);
        if (step == 2) sv->scroll += sign * MAX(sv->list_area.h - px(app, 60), px(app, 40));
        break;
    }
    default:
        break;
    }
    app->dirty = true;
}

bool settings_view_enabled(App *app, const char *action) {
    if (!strcmp(action, "open-settings-editor")) return true;
    return shown(app);
}

Editor *settings_view_editor(App *app) {
    if (!shown(app) || app->win->focus != FOCUS_EDITOR) return NULL;
    SettingsView *sv = app->settings_view;
    if (sv->field_open) return sv->field;
    return sv->search_focus ? sv->search : NULL;
}

const char *settings_view_context(App *app) {
    SettingsView *sv = app->settings_view;
    return sv && sv->field_open ? "settings-field" : "settings";
}

void settings_view_tab_free(App *app, Tab *t) {
    SettingsView *sv = app->settings_view;
    if (!sv || sv->tab != t) return;
    sv->tab = NULL;
    sv->field_open = false;
    sv->editing = sv->hover = sv->pressed = -1;
    sv->targets.len = 0;
    forget_pending(sv);
}

void settings_view_shutdown(App *app) {
    SettingsView *sv = app->settings_view;
    if (!sv) return;
    // The colors are the process's: another project's windows must not keep those of a list
    // that goes with this one.
    stop_preview(app);
    editor_free(sv->search);
    editor_free(sv->field);
    buf_free(sv->search_buf);
    buf_free(sv->field_buf);
    arena_free(sv->arena);
    arena_free(sv->extension_arena);
    array_free(&sv->targets);
    forget_pending(sv);
    free(sv->rows);
    free(sv);
    app->settings_view = NULL;
}

// --- drawing -----------------------------------------------------------------------------------

typedef struct Draw {
    App *app;
    SettingsView *sv;
    Renderer *r;
    FontSet *ui;
    FontMetrics m;
    Arena *arena;
    f32 line; // the height of a line of text
} Draw;

static i32 add_target(Draw *d, RectF rect, SvHit kind, i32 a, i32 b) {
    SvTarget t = {rect, (u8)kind, a, b};
    array_push(&d->sv->targets, t);
    return (i32)d->sv->targets.len - 1;
}

static f32 text_at(Draw *d, Str text, f32 x, f32 top, Color color, RectF clip) {
    return draw_text(d->r, d->ui, text, x, top + d->m.baseline, color, clip.x, clip.x + clip.w);
}

static f32 bold_at(Draw *d, Str text, f32 x, f32 top, Color color, RectF clip) {
    return draw_text_styled(d->r, d->ui, text, x, top + d->m.baseline, color, clip.x,
                            clip.x + clip.w, FONT_BOLD);
}

static f32 control_h(Draw *d) {
    return roundf(d->line + 2 * px(d->app, UI_INSET));
}

static Str range_text(Arena *arena, const SettingRow *row) {
    char lo[32], hi[32];
    snprintf(lo, sizeof lo, "%.15g", row->min);
    snprintf(hi, sizeof hi, "%.15g", row->max);
    Str words = S("");
    Str w;
    for (u32 i = 0; setting_value_at(row, i, &w); i++)
        words = str_fmt(arena, "%.*s, %.*s", STR_ARG(words), STR_ARG(w));
    if (row->flags & SETTING_ZERO)
        return str_fmt(arena, "0, or %s to %s%.*s", lo, hi, STR_ARG(words));
    return str_fmt(arena, "%s to %s%.*s", lo, hi, STR_ARG(words));
}

static bool color_of(Str text, Color *out) {
    if (text.len != 4 && text.len != 7 && text.len != 9) return false;
    if (text.ptr[0] != '#') return false;
    u32 v = 0;
    for (usize i = 1; i < text.len; i++) {
        char c = text.ptr[i];
        u32 digit = c >= '0' && c <= '9'   ? (u32)(c - '0')
                    : c >= 'a' && c <= 'f' ? (u32)(c - 'a' + 10)
                    : c >= 'A' && c <= 'F' ? (u32)(c - 'A' + 10)
                                           : 99;
        if (digit > 15) return false;
        v = v * 16 + digit;
    }
    f32 r, g, b, a = 1;
    if (text.len == 4) {
        r = (f32)((v >> 8) & 15) / 15, g = (f32)((v >> 4) & 15) / 15, b = (f32)(v & 15) / 15;
    } else if (text.len == 7) {
        r = (f32)((v >> 16) & 255) / 255, g = (f32)((v >> 8) & 255) / 255, b = (f32)(v & 255) / 255;
    } else {
        r = (f32)((v >> 24) & 255) / 255, g = (f32)((v >> 16) & 255) / 255;
        b = (f32)((v >> 8) & 255) / 255, a = (f32)(v & 255) / 255;
    }
    *out = (Color){r, g, b, a};
    return true;
}

// A box that looks like a field and shows a value; the field itself while it is edited.
static void value_box(Draw *d, RectF box, Str text, Str placeholder, bool editing) {
    App *app = d->app;
    if (editing) {
        field_draw(app, d->r, d->ui, d->sv->field, box, app->win->focus == FOCUS_EDITOR,
                   placeholder, app->win->scale, app->now_ns);
        return;
    }
    gfx_rect_styled(d->r, box, g_theme.background, px(app, UI_RADIUS), ui_hair(app),
                    g_theme.panel_border);
    f32 pad = px(app, UI_PAD);
    RectF clip = {box.x + pad, box.y, MAX(box.w - 2 * pad, 0), box.h};
    usize nl = str_find_char(text, '\n');
    if (nl != STR_NPOS) text.len = nl;
    draw_text(d->r, d->ui, text.len ? text : placeholder, box.x + pad,
              ui_text_base(d->ui, box.y, box.h), text.len ? g_theme.text : g_theme.dim, clip.x,
              clip.x + clip.w);
}

// One row: its title, key and mark, its description, then its control. Returns its bottom.
static f32 draw_row(Draw *d, i32 index, f32 x, f32 w, f32 y) {
    App *app = d->app;
    SettingsView *sv = d->sv;
    const SettingRow *row = sv->rows[index];
    RectF clip = sv->list_area;
    bool modified;
    const JsonValue *v = value_of(sv, row, &modified);
    f32 h = control_h(d), gap = px(app, UI_GAP);
    f32 tx = bold_at(d, row_title(d->arena, row), x, y, g_theme.text, clip);
    tx = text_at(d, str_from_cstr(row->key), tx + gap * 2, y, g_theme.dim, clip);
    if (modified) {
        Str mark = S("modified");
        f32 bw = ui_badge_width(app, mark);
        ui_badge(app, (RectF){tx + gap * 2, y, bw, d->line}, mark, g_theme.accent, false);
        Str reset = S("Reset");
        f32 rw = ui_button_width(app, reset, 0);
        RectF rb = {x + w - rw, y - px(app, UI_INSET), rw, h};
        i32 at = add_target(d, rb, HIT_RESET, index, 0);
        ui_button(app, rb, reset, UI_BUTTON_FLAT, sv->hover == at ? UI_HOT : 0);
    }
    y += d->line + px(app, 2);
    text_at(d, str_from_cstr(row->description), x, y, g_theme.dim, clip);
    y += d->line + px(app, UI_GAP);
    bool editing = sv->field_open && sv->editing == index;
    f32 field_w = MIN(w, px(app, 360));
    Str text = value_text(d->arena, row, v);
    switch ((SettingKind)row->kind) {
    case SETTING_BOOL: {
        f32 side = px(app, UI_CHECKBOX_SIDE);
        RectF box = {x, y + (h - side) * 0.5f, side, side};
        bool on = v && v->type == JSON_BOOL && v->boolean;
        ui_checkbox(app, box, str_from_cstr(row->key), on, false);
        RectF hit = {x, y, side + gap + text_width(d->ui, S("Off")), h};
        text_at(d, on ? S("On") : S("Off"), x + side + gap, y + px(app, UI_INSET), g_theme.text,
                clip);
        add_target(d, hit, HIT_VALUE, index, 0);
        y += h;
        break;
    }
    case SETTING_ENUM:
    case SETTING_THEME:
    case SETTING_ICON_THEME:
    case SETTING_FONT: {
        Str label = text.len ? text : S("(none)");
        f32 bw = MAX(ui_button_width(app, label, UI_DROPDOWN), px(app, 140));
        if (row->kind == SETTING_FONT && !editing) {
            // A font is also a path: typed in the field, or chosen from the list.
            value_box(d, (RectF){x, y, field_w, h}, text, S("Default"), false);
            add_target(d, (RectF){x, y, field_w, h}, HIT_ITEM, index, -1);
            RectF b = {x + field_w + gap, y, ui_button_width(app, S("Choose"), UI_DROPDOWN), h};
            i32 at = add_target(d, b, HIT_VALUE, index, 0);
            ui_button(app, b, S("Choose"), UI_BUTTON_OUTLINE,
                      UI_DROPDOWN | (sv->hover == at ? UI_HOT : 0));
        } else if (editing) {
            value_box(d, (RectF){x, y, field_w, h}, text, S(""), true);
        } else {
            RectF b = {x, y, bw, h};
            i32 at = add_target(d, b, HIT_VALUE, index, 0);
            ui_button(app, b, label, UI_BUTTON_OUTLINE,
                      UI_DROPDOWN | (sv->hover == at ? UI_HOT : 0));
        }
        y += h;
        break;
    }
    case SETTING_NUMBER: {
        RectF box = {x, y, MIN(field_w, px(app, 160)), h};
        value_box(d, box, text, S(""), editing);
        if (!editing) add_target(d, box, HIT_VALUE, index, 0);
        text_at(d, range_text(d->arena, row), box.x + box.w + gap * 2, y + px(app, UI_INSET),
                g_theme.dim, clip);
        y += h;
        break;
    }
    case SETTING_STRING:
    case SETTING_COLOR: {
        RectF box = {x, y, field_w, h};
        Color c;
        if (row->kind == SETTING_COLOR && color_of(text, &c)) {
            f32 side = h - 2 * px(app, UI_INSET);
            RectF swatch = {x, y + px(app, UI_INSET), side, side};
            gfx_rect_styled(d->r, swatch, c, px(app, UI_RADIUS_MARK), ui_hair(app),
                            g_theme.panel_border);
            box.x += side + gap;
        }
        value_box(d, box, text, S("(none)"), editing);
        if (!editing) add_target(d, box, HIT_VALUE, index, 0);
        y += h;
        break;
    }
    case SETTING_STRINGS:
    case SETTING_NUMBERS: {
        Str *items;
        u32 n = list_items(d->arena, v, &items);
        for (u32 i = 0; i <= n; i++) {
            bool this_one = editing && sv->editing_item == (i32)i;
            if (i == n && !this_one) break;
            RectF box = {x, y, field_w, h};
            value_box(d, box, i < n ? items[i] : S(""), S(""), this_one);
            if (!this_one) add_target(d, box, HIT_ITEM, index, (i32)i);
            f32 bx = x + field_w + gap;
            static const struct {
                const char *label;
                SvHit kind;
            } k_buttons[] = {
                {"Up", HIT_ITEM_UP}, {"Down", HIT_ITEM_DOWN}, {"Remove", HIT_ITEM_REMOVE}};
            for (usize k = 0; k < ARRAY_LEN(k_buttons) && i < n; k++) {
                Str label = str_from_cstr(k_buttons[k].label);
                bool off = (k == 0 && i == 0) || (k == 1 && i + 1 == n);
                RectF b = {bx, y, ui_button_width(app, label, 0), h};
                i32 at = off ? -1 : add_target(d, b, k_buttons[k].kind, index, (i32)i);
                ui_button(app, b, label, UI_BUTTON_FLAT,
                          off               ? UI_DISABLED
                          : sv->hover == at ? UI_HOT
                                            : 0);
                bx += b.w + px(app, 2);
            }
            y += h + px(app, 2);
        }
        Str add = S("Add");
        RectF b = {x, y, ui_button_width(app, add, 0), h};
        i32 at = add_target(d, b, HIT_ITEM_ADD, index, 0);
        ui_button(app, b, add, UI_BUTTON_OUTLINE, sv->hover == at ? UI_HOT : 0);
        if (row->max > 0 && row->kind == SETTING_STRINGS) {
            Str note = str_fmt(d->arena, "the first %.0f are used", row->max);
            text_at(d, note, b.x + b.w + gap * 2, y + px(app, UI_INSET), g_theme.dim, clip);
        }
        y += h;
        break;
    }
    case SETTING_OBJECT: {
        Str label = S("Edit in settings.json");
        RectF b = {x, y, ui_button_width(app, label, 0), h};
        i32 at = add_target(d, b, HIT_VALUE, index, 0);
        ui_button(app, b, label, UI_BUTTON_OUTLINE, sv->hover == at ? UI_HOT : 0);
        if (v && v->type == JSON_OBJECT) {
            Str count = str_fmt(d->arena, "%u %s", v->member_count,
                                v->member_count == 1 ? "entry" : "entries");
            text_at(d, count, b.x + b.w + gap * 2, y + px(app, UI_INSET), g_theme.dim, clip);
        }
        y += h;
        break;
    }
    }
    // The general value, dim, under a language's own.
    if (for_language(sv, row)) {
        bool unused;
        const JsonValue *general = user_at(sv->effective, str_from_cstr(row->key), &unused);
        Str g = str_fmt(d->arena, "General: %.*s", STR_ARG(setting_text(d->arena, general)));
        y += px(app, 2);
        text_at(d, g, x, y, g_theme.dim, clip);
        y += d->line;
    }
    return y;
}

static void draw_groups(Draw *d, RectF area) {
    App *app = d->app;
    SettingsView *sv = d->sv;
    u32 count;
    const char *const *names = settings_groups(&count);
    Str query = search_text(sv, d->arena);
    f32 row_h = roundf(d->line + 2 * px(app, UI_PAD) * 0.75f);
    f32 y = area.y + px(app, UI_PANEL_PAD) - roundf(sv->groups_scroll);
    for (u32 g = 0; g < count; g++) {
        // Only the groups that have rows as things are (a language shows a few).
        bool any = false;
        for (u32 i = 0; i < sv->row_count && !any; i++)
            any = !strcmp(sv->rows[i]->group, names[g]) && row_applies(sv, sv->rows[i]);
        if (!any) continue;
        RectF r = {area.x + px(app, UI_INSET), y, area.w - 2 * px(app, UI_INSET), row_h};
        i32 at = add_target(d, r, HIT_GROUP, (i32)g, 0);
        bool on = !query.len && sv->group == g;
        if (on || sv->hover == at)
            gfx_rect_styled(d->r, r, on ? g_theme.selection : color_alpha(g_theme.text, 0.06f),
                            px(app, UI_RADIUS), 0, (Color){0});
        text_at(d, str_from_cstr(names[g]), r.x + px(app, UI_PAD), y + (row_h - d->line) * 0.5f,
                on ? g_theme.text : g_theme.dim, area);
        y += row_h;
    }
    sv->groups_h = y + roundf(sv->groups_scroll) - area.y + px(app, UI_PANEL_PAD);
}

void settings_view_draw(App *app, Tab *t, RectF area) {
    UNUSED(t);
    SettingsView *sv = sv_of(app);
    refresh(app, sv);
    Renderer *r = app->win->renderer;
    sv->area = area;
    sv->targets.len = 0;
    gfx_rect(r, area, g_theme.background);
    gfx_clip(r, &area);
    ArenaMark scratch = scratch_begin(NULL);
    Draw d = {.app = app, .sv = sv, .r = r, .ui = app->win->ui_fonts, .arena = scratch.arena};
    d.m = fontset_metrics(d.ui);
    d.line = roundf(d.m.line_height);
    f32 pad = px(app, UI_PANEL_PAD) * 2, gap = px(app, UI_GAP), h = control_h(&d);

    // The bar: the search, the language, the file.
    f32 y = area.y + pad;
    Str open = S("Open settings.json");
    f32 ow = ui_button_width(app, open, 0);
    Str lang = sv->language[0] ? str_from_cstr(sv->language) : S("All languages");
    f32 lw = ui_button_width(app, lang, UI_DROPDOWN);
    RectF open_r = {area.x + area.w - pad - ow, y, ow, h};
    RectF lang_r = {open_r.x - gap - lw, y, lw, h};
    RectF search_r = {area.x + pad, y, MAX(lang_r.x - gap - area.x - pad, px(app, 80)), h};
    bool typing = app->win->focus == FOCUS_EDITOR && sv->search_focus && !sv->field_open;
    field_draw(app, r, d.ui, sv->search, search_r, typing, S("Search settings, or @modified"),
               app->win->scale, app->now_ns);
    add_target(&d, search_r, HIT_SEARCH, 0, 0);
    i32 at = add_target(&d, lang_r, HIT_LANGUAGE, 0, 0);
    ui_button(app, lang_r, lang, UI_BUTTON_OUTLINE, UI_DROPDOWN | (sv->hover == at ? UI_HOT : 0));
    at = add_target(&d, open_r, HIT_OPEN, 0, 0);
    ui_button(app, open_r, open, UI_BUTTON_OUTLINE, sv->hover == at ? UI_HOT : 0);
    y += h + gap * 2;

    // A file that does not parse: said at the top, and nothing is written.
    if (sv->error.len) {
        Str button = S("Open at the Error");
        f32 bw = ui_button_width(app, button, 0);
        RectF card = {area.x + pad, y, area.w - 2 * pad, h + 2 * px(app, UI_CARD_PAD)};
        ui_card(app, card, color_alpha(g_theme.bad, 0.12f), g_theme.bad);
        f32 ty = card.y + (card.h - d.line) * 0.5f;
        Str message = str_fmt(scratch.arena,
                              "settings.json does not parse: %.*s. Nothing is "
                              "written until it does.",
                              STR_ARG(sv->error));
        text_at(&d, message, card.x + px(app, UI_CARD_PAD), ty, g_theme.text,
                (RectF){card.x, card.y, card.w - bw - 3 * px(app, UI_CARD_PAD), card.h});
        RectF b = {card.x + card.w - px(app, UI_CARD_PAD) - bw, card.y + px(app, UI_CARD_PAD), bw,
                   h};
        at = add_target(&d, b, HIT_ERROR, 0, 0);
        ui_button(app, b, button, UI_BUTTON_DANGER, sv->hover == at ? UI_HOT : 0);
        y += card.h + gap * 2;
    }

    // The groups, then the rows.
    f32 groups_w = MIN(px(app, 200), area.w * 0.3f);
    sv->groups_area = (RectF){area.x, y, groups_w, area.y + area.h - y};
    sv->list_area = (RectF){area.x + groups_w, y, area.w - groups_w, area.y + area.h - y};
    gfx_rect(
        r, (RectF){sv->groups_area.x + groups_w - ui_hair(app), y, ui_hair(app), sv->groups_area.h},
        g_theme.panel_border);
    sv->groups_scroll = CLAMP(sv->groups_scroll, 0, MAX(0, sv->groups_h - sv->groups_area.h));
    gfx_clip(r, &sv->groups_area);
    draw_groups(&d, sv->groups_area);
    gfx_clip(r, &sv->list_area);
    sv->scroll = CLAMP(sv->scroll, 0, MAX(0, sv->content_h - sv->list_area.h));
    f32 x = sv->list_area.x + pad, w = MIN(sv->list_area.w - 2 * pad, px(app, 900));
    f32 top = y + px(app, UI_PANEL_PAD) - roundf(sv->scroll);
    f32 ry = top;
    Shown *list;
    u32 n = rows_shown(sv, scratch.arena, &list);
    Str query = search_text(sv, scratch.arena);
    const char *group = NULL;
    for (u32 i = 0; i < n; i++) {
        const SettingRow *row = sv->rows[list[i].row];
        if (!query.len && (!group || strcmp(group, row->group) != 0)) {
            group = row->group;
            if (i == 0) {
                bold_at(&d, str_from_cstr(group), x, ry, g_theme.text, sv->list_area);
                ry += d.line + gap * 2;
            }
        }
        if (query.len) {
            text_at(&d, str_from_cstr(row->group), x, ry, g_theme.dim, sv->list_area);
            ry += d.line;
        }
        ry = draw_row(&d, list[i].row, x, w, ry) + gap * 3;
    }
    if (!n)
        text_at(&d, query.len ? S("No setting matches.") : S("Nothing to show."), x, ry,
                g_theme.dim, sv->list_area);
    sv->content_h = ry - top + px(app, 48);
    gfx_clip(r, &area);

    // What the pointer is over may have moved with the content.
    sv->hover = -1;
    for (usize i = 0; i < sv->targets.len; i++) {
        const SvTarget *tg = &sv->targets.items[i];
        RectF within = tg->kind == HIT_GROUP   ? sv->groups_area
                       : tg->kind >= HIT_VALUE ? sv->list_area
                                               : area;
        if (rect_contains(tg->rect, app->assist.mouse_x, app->assist.mouse_y) &&
            rect_contains(within, app->assist.mouse_x, app->assist.mouse_y))
            sv->hover = (i32)i;
    }
    scratch_end(scratch);
    gfx_clip(r, NULL);
}

// --- input -------------------------------------------------------------------------------------

static i32 target_at(SettingsView *sv, f32 x, f32 y) {
    if (!rect_contains(sv->area, x, y)) return -1;
    for (usize i = sv->targets.len; i-- > 0;) {
        const SvTarget *t = &sv->targets.items[i];
        RectF within = t->kind == HIT_GROUP   ? sv->groups_area
                       : t->kind >= HIT_VALUE ? sv->list_area
                                              : sv->area;
        if (rect_contains(t->rect, x, y) && rect_contains(within, x, y)) return (i32)i;
    }
    return -1;
}

void settings_view_mouse_down(App *app, Tab *t, const Event *ev) {
    UNUSED(t);
    SettingsView *sv = sv_of(app);
    app->win->focus = FOCUS_EDITOR;
    sv->pressed = ev->button == 1 ? target_at(sv, ev->x, ev->y) : -1;
    // A click elsewhere ends the edit of a value, keeping what was typed.
    if (sv->field_open && ev->button == 1) apply_field(app);
    app->dirty = true;
}

static void follow(App *app, SvTarget target) {
    SettingsView *sv = sv_of(app);
    const SettingRow *row = target.kind >= HIT_VALUE ? sv->rows[target.a] : NULL;
    switch ((SvHit)target.kind) {
    case HIT_GROUP:
        sv->group = (u32)target.a;
        set_editor_text(sv->search, S(""));
        sv->scroll = 0;
        break;
    case HIT_LANGUAGE:
        open_choices(app, -1, CHOOSE_LANGUAGE);
        break;
    case HIT_OPEN:
        edit_in_json(app, NULL);
        break;
    case HIT_ERROR:
        open_at_error(app);
        break;
    case HIT_SEARCH:
        close_field(app, sv);
        sv->search_focus = true;
        break;
    case HIT_VALUE: {
        bool modified;
        const JsonValue *v = value_of(sv, row, &modified);
        switch ((SettingKind)row->kind) {
        case SETTING_BOOL: {
            bool on = v && v->type == JSON_BOOL && v->boolean;
            commit(app, row, for_language(sv, row) ? sv->language : "", on ? S("false") : S("true"),
                   true);
            break;
        }
        case SETTING_ENUM:
            open_menu(app, target.a, target.rect);
            break;
        case SETTING_THEME:
        case SETTING_ICON_THEME:
        case SETTING_FONT:
            open_choices(app, target.a, CHOOSE_VALUE);
            break;
        case SETTING_OBJECT:
            edit_in_json(app, row);
            break;
        default:
            open_field(app, target.a, -1);
            break;
        }
        break;
    }
    case HIT_RESET:
        reset_row(app, row);
        break;
    case HIT_ITEM:
        open_field(app, target.a, target.b);
        break;
    case HIT_ITEM_UP:
        edit_list(app, target.a, target.b, 1, S(""));
        break;
    case HIT_ITEM_DOWN:
        edit_list(app, target.a, target.b, 2, S(""));
        break;
    case HIT_ITEM_REMOVE:
        edit_list(app, target.a, target.b, 3, S(""));
        break;
    case HIT_ITEM_ADD: {
        ArenaMark scratch = scratch_begin(NULL);
        bool modified;
        Str *items;
        u32 n = list_items(scratch.arena, value_of(sv, row, &modified), &items);
        scratch_end(scratch);
        open_field(app, target.a, (i32)n);
        break;
    }
    }
    app->dirty = true;
}

void settings_view_mouse_up(App *app, Tab *t, f32 x, f32 y) {
    UNUSED(t);
    SettingsView *sv = sv_of(app);
    i32 at = target_at(sv, x, y);
    i32 pressed = sv->pressed;
    sv->pressed = -1;
    if (at < 0 || at != pressed) return;
    follow(app, sv->targets.items[at]);
}

void settings_view_mouse_move(App *app, f32 x, f32 y) {
    if (!shown(app)) return;
    SettingsView *sv = app->settings_view;
    if (target_at(sv, x, y) != sv->hover) app->dirty = true;
}

void settings_view_scroll(App *app, Tab *t, const Event *ev) {
    UNUSED(t);
    SettingsView *sv = sv_of(app);
    if (rect_contains(sv->groups_area, ev->x, ev->y))
        sv->groups_scroll += ev->scroll_y;
    else
        sv->scroll += ev->scroll_y;
    app->dirty = true;
}

// Whether the fields changed since the last frame: the list follows what is typed.
bool settings_view_update(App *app, Tab *t) {
    UNUSED(t);
    SettingsView *sv = app->settings_view;
    if (!sv) return false;
    // A new search starts at the top; typing a value keeps the row where it is.
    u64 search = editor_revision(sv->search), field = editor_revision(sv->field);
    if (search != sv->revision) sv->scroll = 0;
    if (search != sv->revision || field != sv->field_revision) app->dirty = true;
    sv->revision = search;
    sv->field_revision = field;
    return false;
}

// --- tests -------------------------------------------------------------------------------------

// The rows shown, one a line: "key = value", with " (modified)" for those set in the file; then
// the state of the tab.
Str settings_view_state(App *app, Arena *arena) {
    SettingsView *sv = app->settings_view;
    if (!sv || !sv->tab) return S("closed");
    refresh(app, sv);
    keep_group(sv);
    ArenaMark scratch = scratch_begin(arena);
    u32 groups;
    const char *const *names = settings_groups(&groups);
    Str query = search_text(sv, scratch.arena);
    Str out = str_fmt(
        arena, "group: %s\nsearch: %.*s\nlanguage: %s\nerror: %.*s\nediting: %s\nscrolled: %s\n",
        sv->group < groups ? names[sv->group] : "", STR_ARG(query),
        sv->language[0] ? sv->language : "all", STR_ARG(sv->error.len ? sv->error : S("none")),
        sv->field_open && sv->editing >= 0 ? sv->rows[sv->editing]->key : "none",
        sv->scroll > 0 ? "yes" : "no");
    Shown *list;
    u32 n = rows_shown(sv, scratch.arena, &list);
    for (u32 i = 0; i < n; i++) {
        const SettingRow *row = sv->rows[list[i].row];
        bool modified;
        Str value = value_text(scratch.arena, row, value_of(sv, row, &modified));
        for (usize k = 0; k < value.len; k++)
            if (value.ptr[k] == '\n') ((char *)value.ptr)[k] = ',';
        out = str_fmt(arena, "%.*s%s = %.*s%s\n", STR_ARG(out), row->key, STR_ARG(value),
                      modified ? " (modified)" : "");
    }
    scratch_end(scratch);
    return out;
}

// The keys of the default document no row covers, one a line; "none" when every key has one.
Str settings_view_unlisted(App *app, Arena *arena) {
    SettingsView *sv = sv_of(app);
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *doc =
        json_parse(scratch.arena, app_default_settings(app, scratch.arena), NULL);
    const SettingRow *tables[1] = {NULL};
    u32 counts[1] = {0};
    // One table of pointers is not a table of rows: copy them.
    SettingRow *rows = arena_alloc_n(scratch.arena, SettingRow, sv->row_count);
    for (u32 i = 0; i < sv->row_count; i++) rows[i] = *sv->rows[i];
    tables[0] = rows;
    counts[0] = sv->row_count;
    Str out = settings_schema_unlisted(arena, doc, tables, counts, 1);
    scratch_end(scratch);
    return out.len ? out : S("none");
}

// The rows of the application whose key the default document does not have, one a line:
// such a row would never be shown. "none" when every one has its default.
Str settings_view_absent(App *app, Arena *arena) {
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *doc =
        json_parse(scratch.arena, app_default_settings(app, scratch.arena), NULL);
    Str out = settings_schema_absent(arena, &doc, 1, k_app_rows, ARRAY_LEN(k_app_rows));
    scratch_end(scratch);
    return out.len ? out : S("none");
}

// "setting KEY" is a row's control, "setting-reset KEY" its Reset button, "setting-item KEY:N"
// the N-th item of a list (from 1), "setting-add KEY" its Add, "setting-remove KEY:N",
// "setting-up KEY:N", "setting-down KEY:N"; "settings-group NAME" (quoted when it has spaces),
// "settings-search", "settings-language", "settings-open", "settings-error".
bool settings_view_target(App *app, Str what, Str arg, RectF *out) {
    SettingsView *sv = app->settings_view;
    if (!sv || !sv->tab) return false;
    static const struct {
        const char *name;
        SvHit kind;
    } k_names[] = {
        {"settings-search", HIT_SEARCH}, {"settings-language", HIT_LANGUAGE},
        {"settings-open", HIT_OPEN},     {"settings-error", HIT_ERROR},
        {"settings-group", HIT_GROUP},   {"setting", HIT_VALUE},
        {"setting-reset", HIT_RESET},    {"setting-item", HIT_ITEM},
        {"setting-add", HIT_ITEM_ADD},   {"setting-remove", HIT_ITEM_REMOVE},
        {"setting-up", HIT_ITEM_UP},     {"setting-down", HIT_ITEM_DOWN},
    };
    for (usize k = 0; k < ARRAY_LEN(k_names); k++) {
        if (!str_eq(what, str_from_cstr(k_names[k].name))) continue;
        SvHit kind = k_names[k].kind;
        Str key = arg;
        i32 item = 0;
        usize space = str_find_char(arg, ':');
        if (space != STR_NPOS && kind >= HIT_ITEM && kind != HIT_ITEM_ADD) {
            key = str_sub(arg, 0, space);
            // Items are counted from 1: what is not such a number names none of them.
            u32 number = 0;
            bool counted = str_to_u32(str_sub(arg, space + 1, arg.len), &number);
            item = counted && number <= INT32_MAX ? (i32)number - 1 : -1;
        }
        u32 groups;
        const char *const *names = settings_groups(&groups);
        for (usize i = 0; i < sv->targets.len; i++) {
            const SvTarget *t = &sv->targets.items[i];
            if (t->kind != kind) continue;
            if (kind == HIT_GROUP && !str_eq(str_from_cstr(names[t->a]), arg)) continue;
            if (kind >= HIT_VALUE && !str_eq(str_from_cstr(sv->rows[t->a]->key), key)) continue;
            if (kind >= HIT_ITEM && kind != HIT_ITEM_ADD && t->b != item) continue;
            *out = t->rect;
            return true;
        }
        return false;
    }
    return false;
}
