// ext/extension: what an extension is, on disk and in memory. Headless.
//
// An extension is a folder with a manifest, extension.json (JSON with
// comments), and the files the manifest names:
//
//   { "id": "example", "name": "Example", "version": "1.0.0",
//     "description": "...",
//     "languages": [ { "name": "quill", "extensions": ["ql"], "filenames": [],
//                      "grammar": "grammar/quill",   // + .dylib or .so
//                      "queries": "queries",         // highlights.scm, ...
//                      "tab_width": 4, "indent_width": 4, "use_tabs": false,
//                      "lsp": { "command": ["quill-ls"] } } ],
//     "themes": [ { "name": "dusk", "path": "themes/dusk.json" } ],
//     "icon_themes": [ { "name": "dusk", "path": "icons/dusk.json" } ],
//     "module": "example.wasm",
//     "commands": [ { "id": "shout", "title": "Shout", "function": "shout",
//                     "keys": "ctrl-alt-u", "menu": "Edit" } ],
//     "search_providers": [ { "id": "brave", "title": "Brave Search",
//                             "host": "api.search.brave.com",
//                             "key_header": "X-Subscription-Token",
//                             "key_env": "BRAVE_SEARCH_API_KEY",
//                             "request": "brave_request", "results": "brave_results" } ],
//     "events": [ { "on": "will-save", "function": "strip_trailing",
//                   "languages": ["c"], "paths": ["src/**"] } ],
//     "permissions": { "exec": ["clang-format"], "net": ["api.example.com"],
//                      "actions": ["save", "open-project:*"] } }
//
// A grammar and a language server command are native code, asked about at
// installation; the rest is data, or WebAssembly run by
// ext/wasm with the few functions of the command API as its only way out
// (see extensions/wye.h for the side an extension's author sees). Every path
// of a manifest stays inside the extension's folder.
#ifndef WYE_EXTENSION_H
#define WYE_EXTENSION_H

#include "base/arena.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"
#include "ext/wasm.h"
#include "language/language.h"
#include "platform/os.h"
#include "text/buffer.h"

#define EXT_API_VERSION 2

typedef struct ExtLanguage {
    Str name;
    Str *extensions, *filenames;
    u32 extension_count, filename_count;
    Str grammar; // relative, without the suffix of shared libraries; empty for none
    Str symbol;  // the grammar's entry point; empty for tree_sitter_<name>
    Str queries; // relative folder; empty for none
    LanguageSettings settings;
    const JsonValue *lsp; // as lsp_configure takes it for one language, or NULL
} ExtLanguage;

typedef struct ExtTheme {
    Str name, path;
} ExtTheme;

typedef struct ExtCommand {
    Str id, title;
    Str function; // the module's export
    Str keys;     // default shortcut, "ctrl-alt-u"; may be empty
    Str menu;     // a menu of the bar, "Extensions" for the application menu's; may be empty
} ExtCommand;

// A web search service (browser/search.h): two functions of the module that
// reach nothing. `request` reads a query and writes the path of the request;
// `results` reads the answer's body and hands back the results. Who makes the
// request sends it to `host` alone, with the key from the variable `key_env`
// as the header `key_header` (both empty: the service needs no key).
typedef struct ExtSearchProvider {
    Str id, title;
    Str host; // "name" or "name:port"
    Str key_header, key_env;
    Str request, results; // the module's exports
} ExtSearchProvider;

typedef struct ExtSearchResult {
    Str title, url, extract;
} ExtSearchResult;

#define EXT_SEARCH_PATH_MAX 4000  // bytes of the path a provider writes
#define EXT_SEARCH_FIELD_MAX 2048 // bytes kept of a title, an address or an extract
#define EXT_SEARCH_RESULTS_MAX 20 // results kept of an answer

// What happens in the editor that a function of the module can be run at.
typedef enum ExtEventKind {
    EXT_ON_PROJECT_OPEN, // the project is ready; no document
    EXT_ON_OPEN,         // a document was loaded into a tab
    EXT_ON_CHANGE,       // the person changed it, and paused
    EXT_ON_WILL_SAVE,    // a save is about to write it: the handler's edits are written too
    EXT_ON_SAVE,         // it was written
    EXT_ON_CLOSE,        // its last tab closed
    EXT_EVENT_KINDS
} ExtEventKind;

// One entry of "events". The filters are lists: a document passes a list that is empty, or
// that holds its language, or a glob its path inside the project matches.
typedef struct ExtEvent {
    ExtEventKind on;
    Str function;
    Str *languages, *paths;
    u32 language_count, path_count;
} ExtEvent;

// What a module may do that leaves the project's documents, as "permissions" declares it and
// the person agreed to at installation.
typedef struct ExtPermissions {
    Str *exec;    // programs it may run, by name: never a path
    Str *net;     // hosts it may reach, over https
    Str *actions; // named actions it may run; "name:*" is the action with any argument
    u32 exec_count, net_count, action_count;
} ExtPermissions;

// A setting the extension reads with wye_setting, as "settings" of the manifest declares it:
//   "settings": { "notes_folder": { "type": "string", "default": "notes",
//                                   "description": "Where New Note puts its files." } }
// The person's value is "extensions": { "<id>": { "notes_folder": ... } } of settings.json.
typedef struct ExtSetting {
    Str key, description;
    const JsonValue *fallback; // the default: a string, a number or a boolean, as "type" says
} ExtSetting;

typedef struct Extension {
    Arena *arena;
    Str dir; // absolute; empty for a manifest that was only parsed
    Str id, name, version, description;
    u32 api;         // which imports its module may use: 1, or 2 for all of extensions/wye.h
    Str module_path; // relative; empty when it has no commands
    ExtLanguage *languages;
    ExtTheme *themes;
    ExtTheme *icon_themes; // see workspace/icon_theme.h; drawings beside the file
    ExtCommand *commands;
    ExtSearchProvider *search_providers;
    ExtSetting *settings;
    ExtEvent *events; // in the manifest's order
    ExtPermissions permissions;
    u32 language_count, theme_count, icon_theme_count, command_count, search_provider_count,
        setting_count, event_count;
    bool native; // it brings a grammar or a language server: code that runs unconfined
    WasmModule *module;
} Extension;

// Reads a manifest and checks all of it: names, lengths, paths. NULL with the
// reason in `error`. Files are not looked at.
Extension *extension_parse(Str manifest, char *error, usize error_cap);
// The same for a folder, and then the files: they must exist inside the
// folder, and the module must be valid, link against the command API and
// export every command's function.
Extension *extension_load(const char *dir, char *error, usize error_cap);
void extension_free(Extension *ext);

// "will-save" for EXT_ON_WILL_SAVE: the event as a manifest names it.
const char *ext_event_name(ExtEventKind kind);
// Whether the event is for a document of this language at this path (relative to the
// project's folder; empty for a file outside it, which no glob matches).
bool ext_event_matches(const ExtEvent *event, Str language, Str relative);

// Whether the manifest lets the module run this program (argv[0] as the module gave it), reach
// this URL (https://HOST/..., a declared host, no user or password in it) or run this action
// (listed as it is, or as "name:*" for "name:anything").
bool ext_may_exec(const Extension *ext, Str program);
bool ext_may_reach(const Extension *ext, Str url);
bool ext_may_act(const Extension *ext, Str action);
// An action no manifest may list: installing or changing extensions, trust, permissions, and
// the commands of extensions, which would lend one extension the permissions of another.
bool ext_action_forbidden(Str action);
// Whether `p` lists a program, a host or an action that `q` does not allow.
bool ext_lists_more(const ExtPermissions *p, const ExtPermissions *q);
// The "permissions" of a manifest, or of a registry's entry, checked as a manifest's are.
// NULL is no permissions. False, and none, when it is not well formed.
bool ext_permissions_parse(const JsonValue *v, Arena *arena, ExtPermissions *out);
// Whether `ext` declares a permission, or native code, that `installed` does not: what an
// update has to ask the person about again. `installed` may be NULL.
bool ext_asks_more(const Extension *ext, const Extension *installed);
// The permissions in words, for the question at installation and the panel:
// "run clang-format; reach api.example.com; run the actions save, open-project:*". Empty for
// none.
Str ext_permissions_text(Arena *arena, const ExtPermissions *permissions);

// "a-z", digits and "-", starting with a letter or a digit, at most 24 long.
bool extension_id_ok(Str id);
// A relative path that cannot leave the folder it starts from.
bool extension_path_ok(Str path);
// The absolute path of one of the extension's files, in the extension's
// arena; an empty string when it does not resolve to a place inside the folder.
Str extension_file(Extension *ext, Str relative, const char *suffix);
#define EXT_LIBRARY_SUFFIX OS_LIBRARY_SUFFIX

// Copies a valid extension from `from` into <extensions_dir>/<id>, made
// whole or not at all. Fails when that folder exists (remove it first), when
// the source holds links or more than an extension should (64 MiB, 2000
// files), and when it brings native code or permissions the copy installed
// now does not have and `agreed` is false: `asks` then tells the caller that
// this is what to ask the person about.
bool extension_install(const char *from, const char *extensions_dir, bool agreed, char *id,
                       usize id_cap, bool *asks, char *error, usize error_cap);

// --- commands ---------------------------------------------------------------------

typedef struct ExtRange {
    u32 start, end;
} ExtRange;

// Running a command at once, with one document and nobody to ask: what a test or a tool
// needs. The editor's runs, which wait and see every document, are ext/run.h's.

// The document a command sees: the text as it was when the command started.
typedef struct ExtDocument {
    Str text, path, language;
    const ExtRange *selections; // the primary one first
    u32 selection_count;
} ExtDocument;

// What the editor offers to a running command.
typedef struct ExtHost {
    void *user;
    // The active document, valid until the command returns. False for none.
    bool (*document)(void *user, Arena *arena, ExtDocument *out);
    // Everything the command changed, once it has returned: sorted, apart from
    // each other, as offsets into the text `document` gave. One undo step.
    bool (*apply)(void *user, const Replacement *edits, u32 count);
    void (*message)(void *user, Str text); // for the status bar; one line
    void (*log)(void *user, Str text);
} ExtHost;

// Runs a command in a fresh instance of the module. False with the reason in
// `error` when it trapped, ran out of fuel, or asked for edits that overlap;
// then nothing was changed. What it asks the person is answered as cancelled, and what it
// does to other documents is dropped. `limits` may be NULL.
bool extension_run(Extension *ext, Str command, const ExtHost *host, const WasmLimits *limits,
                   char *error, usize error_cap);

// --- search providers -------------------------------------------------------------

// The path and query string of the request for `query` (1000 bytes of UTF-8 at
// most) and `count` results, in `arena`: from '/', printable ASCII with no
// space, EXT_SEARCH_PATH_MAX at most. False with the reason in `error` (in
// `arena` too) when there is no such provider, its function trapped or ran too
// long, or what it wrote is not such a path.
bool extension_search_request(Extension *ext, Str provider, Str query, u32 count, Arena *arena,
                              Str *path, Str *error);
// The results a provider reads out of an answer (2 MiB at most), in `arena`,
// as it gave them: at most EXT_SEARCH_RESULTS_MAX, each field cut at
// EXT_SEARCH_FIELD_MAX bytes and not checked any further. False, with why.
bool extension_search_results(Extension *ext, Str provider, Str body, Arena *arena,
                              ExtSearchResult **out, u32 *count, Str *error);

#endif
