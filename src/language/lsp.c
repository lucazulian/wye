#include "language/lsp.h"

#include "base/array.h"
#include "base/utf8.h"
#include "language/install.h"
#include "language/lsp_internal.h"
#include "language/rpc.h"
#include "platform/os.h"
#include "platform/process.h"
#include "telemetry/telemetry.h"
#include "text/patch.h"

#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define SNAPSHOT_HISTORY 8      // versions a late diagnostic can still refer to
#define MAX_HUNKS 500           // beyond this, resending the text is cheaper
#define MAX_DOC_BYTES MB(16)    // larger files are left to the syntax tree
#define MAX_DIAGNOSTICS 2000    // per file
#define POOL_PARSE_BYTES KB(64) // messages above this are parsed on the pool
#define CRASH_LIMIT 5
#define PULL_REST_NS 200000000ull // quiet time before asking for diagnostics
#define CRASH_WINDOW_NS 180000000000ull

typedef Array(char *) Strings;

typedef struct ServerConfig {
    char *language;
    bool extra;   // one of "additional_servers": beside the language's own server
    u32 features; // FEATURE_ bits it is asked first for; 0: only what the others lack
    Strings argv; // without the final NULL
    char *init_options, *settings; // JSON, or NULL
    bool enabled;
    const char *recipe; // the server install.h finds; NULL for the person's own command
    bool runs_code;     // it runs the code of the project it is given
} ServerConfig;

#define K_JSON_SETTINGS "{\"json\":{\"validate\":{\"enable\":true}}}"
// Schemas on the network are asked of Wye, which does not fetch them: opening
// a file must not contact an address written in it.
#define K_JSON_OPTIONS "{\"provideFormatter\":true,\"handledSchemaProtocols\":[\"file\"]}"
// The same for XML: lemminx would otherwise download the schemas and DTDs a document names.
#define K_XML_SETTINGS "{\"xml\":{\"downloadExternalResources\":{\"enabled\":false}}}"
#define K_XML_OPTIONS "{\"settings\":" K_XML_SETTINGS "}"

const char *lsp_language_id(const char *language, const char *path) {
    static const struct {
        const char *language, *id;
    } k_ids[] = {
        {"bash", "shellscript"},    {"ocaml_interface", "ocaml.interface"},
        {"lean", "lean4"},          {"gomod", "go.mod"},
        {"tsx", "typescriptreact"}, {"objc", "objective-c"},
        {"arduino", "cpp"},         {"fsharp_signature", "fsharp"},
    };
    // terraform-ls reads variable definitions apart from modules.
    if (!strcmp(language, "terraform") && str_ends_with(str_from_cstr(path), S(".tfvars")))
        return "terraform-vars";
    for (usize i = 0; i < ARRAY_LEN(k_ids); i++)
        if (!strcmp(language, k_ids[i].language)) return k_ids[i].id;
    return language;
}

static const struct {
    const char *language, *recipe;
    bool runs_code;
    const char *settings; // JSON, for a server that cannot do without
    const char *init_options;
} k_default_servers[] = {
    {"c", "clangd", false, NULL, NULL},
    {"cpp", "clangd", false, NULL, NULL},
    {"arduino", "clangd", false, NULL, NULL},
    {"rust", "rust-analyzer", true, NULL, NULL},
    {"python", "pyright", false, NULL, NULL},
    {"php", "intelephense", false, NULL, NULL},
    // PerlNavigator compiles a file to check it (`perl -c`), which runs its BEGIN blocks.
    {"perl", "perlnavigator", true, NULL, NULL},
    {"objc", "clangd", false, NULL, NULL},
    // Gradle, Maven, MSBuild, SwiftPM and nimsuggest run the project's build scripts.
    {"java", "jdtls", true, NULL, NULL},
    {"kotlin", "kotlin-lsp", true, NULL, NULL},
    {"csharp", "csharp-ls", true, NULL, NULL},
    {"fsharp", "fsautocomplete", true, NULL, NULL},
    {"fsharp_signature", "fsautocomplete", true, NULL, NULL},
    {"swift", "sourcekit-lsp", true, NULL, NULL},
    {"nim", "nimlangserver", true, NULL, NULL},
    {"elm", "elm-language-server", false, NULL, NULL},
    {"ada", "ada_language_server", false, NULL, NULL},
    // Metals imports the build (sbt, Mill), terraform-ls runs terraform and its providers,
    // and a GraphQL configuration can be a JavaScript or TypeScript file.
    {"scala", "metals", true, NULL, NULL},
    {"terraform", "terraform-ls", true, NULL, NULL},
    {"graphql", "graphql-lsp", true, NULL, NULL},
    {"openscad", "openscad-lsp", false, NULL, NULL},
    {"typescript", "typescript", false, NULL, NULL},
    {"javascript", "typescript", false, NULL, NULL},
    {"tsx", "typescript", false, NULL, NULL},
    {"bash", "bash-language-server", false, NULL, NULL},
    {"awk", "awk-language-server", false, NULL, NULL},
    {"elixir", "expert", true, NULL, NULL},
    {"erlang", "elp", true, NULL, NULL},
    {"lua", "lua-language-server", false, NULL, NULL},
    {"haskell", "haskell-language-server", true, NULL, NULL},
    {"ocaml", "ocamllsp", true, NULL, NULL},
    {"ocaml_interface", "ocamllsp", true, NULL, NULL},
    {"lean", "lean", true, NULL, NULL},
    {"clojure", "clojure-lsp", true, NULL, NULL},
    // Expanding a module's macros runs them.
    {"racket", "racket-langserver", true, NULL, NULL},
    // nil runs `nix flake archive`, which fetches the inputs a flake names.
    {"nix", "nil", true, NULL, NULL},
    {"gleam", "gleam", true, NULL, NULL},
    // Its diagnostics come from running the assembler or compiler the project names.
    {"asm", "asm-lsp", true, NULL, NULL},
    {"r", "r-languageserver", true, NULL, NULL}, // R runs the project's .Rprofile
    {"roc", "roc_language_server", true, NULL, NULL},
    {"ruby", "ruby-lsp", true, NULL, NULL},
    {"zig", "zls", true, NULL, NULL},
    // Building runs what the document asks for (\write18, latexmkrc): the folder is trusted first.
    {"latex", "texlab", true, NULL, NULL},
    {"go", "gopls", true, NULL, NULL},
    {"gomod", "gopls", true, NULL, NULL},
    {"dockerfile", "dockerfile-language-server", false, NULL, NULL},
    {"cmake", "neocmakelsp", false, NULL, NULL},
    {"css", "css-language-server", false,
     "{\"css\":{\"validate\":true,\"lint\":{\"unknownAtRules\":\"ignore\"}}}", NULL}, // Tailwind's
    {"scss", "css-language-server", false, "{\"scss\":{\"validate\":true}}", NULL},
    {"less", "css-language-server", false, "{\"less\":{\"validate\":true}}", NULL},
    {"html", "html-language-server", false, NULL, "{\"provideFormatter\":true}"},
    {"json", "json-language-server", false, K_JSON_SETTINGS, K_JSON_OPTIONS},
    {"jsonc", "json-language-server", false, K_JSON_SETTINGS, K_JSON_OPTIONS},
    {"xml", "lemminx", false, K_XML_SETTINGS, K_XML_OPTIONS},
};

typedef enum ServerState {
    SERVER_DOWN,     // waiting to be (re)started
    SERVER_FINDING,  // being looked for, or downloaded
    SERVER_STARTING, // initialize was sent
    SERVER_READY,
    SERVER_FAILED, // gave up
} ServerState;

typedef struct Pending {
    u64 id;
    LspDoc *doc; // NULL for initialize
    LspCallback fn;
    void *user;
    u64 tag;
    BufferSnapshot at;
    usize edits; // text edits of the document when it was sent
    u64 epoch;
    u64 sent_ns;     // from tel_now: 0 while metrics are off
    char method[40]; // for its latency, without "textDocument/"
} Pending;

typedef struct ParseJob {
    Arena *arena;
    Str body;
    JsonValue *value;
    atomic_bool done;
    void (*wake)(void *);
    void *user;
} ParseJob;

// A pattern of files the server asked to be told about (workspace/didChangeWatchedFiles).
typedef struct Watcher {
    char *id;   // of its registration
    char *glob; // matched against the path from base, or the absolute path when base is empty
    char *base;
    u8 kinds; // 1 created, 2 changed, 4 deleted
} Watcher;

typedef struct LspServer {
    LspManager *mgr;
    char *root;      // the folder it was started in; NULL for the project's
    bool folders_ok; // it takes workspace folders, and hears when they change
    Array(Watcher) watchers;
    char *name;    // last part of the program's path
    char *command; // the whole command line: what tells servers apart
    Strings argv;
    char *init_options, *settings;
    bool asked_python; // it asked for the "python" section of its configuration
    const char *recipe;
    bool runs_code;
    Installer *installer;
    Process *process;
    ServerState state;
    ByteBuf in;
    usize in_pos;
    ParseJob *parsing;
    Array(Pending) pending;
    Arena *caps_arena;
    const JsonValue *caps;
    bool utf8;
    int sync_kind; // 0 none, 1 full, 2 incremental
    u64 started_ns, restart_ns;
    u32 crashes;
    char progress[96];
    char why[200]; // what the installer is doing, or why the server failed
    u32 progress_count;
} LspServer;

typedef struct VersionedSnapshot {
    i64 version;
    BufferSnapshot snap;
} VersionedSnapshot;

struct LspDoc {
    LspServer *server;
    // A file has one document per server: the first, the language's own, holds the others.
    LspDoc *primary; // NULL for the language's own
    Array(LspDoc *) extras;
    u32 features; // of an extra: FEATURE_ bits it is asked first for
    char *path, *language;
    Buffer *buf;
    bool open; // the server has been told about it
    i64 version;
    usize seen_edits;
    u64 pull_due_ns; // when to ask for diagnostics, with servers that wait to be asked
    u64 pull_request;
    VersionedSnapshot history[SNAPSHOT_HISTORY]; // newest first
    u32 history_len;
};

typedef struct StoredDiagnostic {
    LspPos start, end;
    Anchor a, b;
    bool anchored;
    LspSeverity severity;
    Str message;
    const JsonValue *raw;
} StoredDiagnostic;

typedef struct FileDiagnostics {
    char *path;
    LspServer *server;
    Arena *arena;
    StoredDiagnostic *items;
    u32 count;
} FileDiagnostics;

struct LspManager {
    LspHost host;
    char *root, *log_dir, *data_dir;
    char *python;    // the project's interpreter; NULL for none
    Strings folders; // added to the project, absolute
    u64 next_id;     // of requests, for every server
    bool allow_downloads, trusted;
    ThreadPool *pool;
    Array(ServerConfig) configs;
    char *config_text;
    Array(LspServer *) servers;
    Array(LspDoc *) docs;
    Array(FileDiagnostics) files;
    u64 epoch; // counts the changes sent for any document
    bool changed;
};

static char *dup_cstr(const char *s) {
    char *p = strdup(s);
    ASSERT(p);
    return p;
}
static char *dup_str(Str s) {
    char *p = strndup(s.len ? s.ptr : "", s.len);
    ASSERT(p);
    return p;
}

static void free_strings(Strings *list) {
    for (usize i = 0; i < list->len; i++) free(list->items[i]);
    array_free(list);
}

static void say(LspManager *mgr, const char *fmt, ...) WYE_PRINTF(2, 3);
static void say(LspManager *mgr, const char *fmt, ...) {
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    mgr->changed = true;
    if (mgr->host.message) mgr->host.message(mgr->host.user, str_from_cstr(text));
}

// --- sending ------------------------------------------------------------------

typedef struct Message {
    ByteBuf body;
    JsonWriter w;
} Message;

static void write_member(JsonWriter *w, const char *key, const char *s) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(s));
}

// Opens a message up to its "params" key. id 0 makes it a notification.
static void message_begin(Message *m, const char *method, u64 id) {
    memset(m, 0, sizeof *m);
    m->w = json_writer(&m->body);
    json_begin_object(&m->w);
    write_member(&m->w, "jsonrpc", "2.0");
    if (id) {
        json_key(&m->w, "id");
        json_write_int(&m->w, (i64)id);
    }
    write_member(&m->w, "method", method);
    json_key(&m->w, "params");
}

static void send_body(LspServer *s, ByteBuf *body) {
    if (s->process) {
        ByteBuf framed = {0};
        rpc_frame(&framed, (Str){(const char *)body->items, body->len});
        channel_send(process_channel(s->process), framed.items, framed.len);
        array_free(&framed);
    }
    array_free(body);
}

static void message_send(LspServer *s, Message *m) {
    json_end_object(&m->w);
    send_body(s, &m->body);
}

static void write_uri(JsonWriter *w, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    json_write_str(w, lsp_path_to_uri(scratch.arena, str_from_cstr(path)));
    scratch_end(scratch);
}

static void write_position(JsonWriter *w, const Rope *text, u32 offset, bool utf8) {
    u32 row, col;
    if (utf8) {
        TextPoint p = rope_offset_to_point(text, offset);
        row = p.row, col = p.col;
    } else {
        TextPointUtf16 p = rope_offset_to_point_utf16(text, offset);
        row = p.row, col = p.col;
    }
    json_begin_object(w);
    json_key(w, "line");
    json_write_int(w, row);
    json_key(w, "character");
    json_write_int(w, col);
    json_end_object(w);
}

static void write_range(JsonWriter *w, const Rope *text, u32 start, u32 end, bool utf8) {
    json_begin_object(w);
    json_key(w, "start");
    write_position(w, text, start, utf8);
    json_key(w, "end");
    write_position(w, text, end, utf8);
    json_end_object(w);
}

static void write_text(JsonWriter *w, const Rope *text, u32 start, u32 end) {
    Rope part = rope_slice(text, start, end);
    ArenaMark scratch = scratch_begin(NULL);
    json_write_str(w, rope_to_str(&part, scratch.arena));
    scratch_end(scratch);
    rope_free(&part);
}

// Writes "textDocument": { "uri": ... and leaves the object open.
static void begin_text_document(JsonWriter *w, const LspDoc *doc) {
    json_key(w, "textDocument");
    json_begin_object(w);
    json_key(w, "uri");
    write_uri(w, doc->path);
}

// --- documents ----------------------------------------------------------------

static void drop_history(LspDoc *doc) {
    for (u32 i = 0; i < doc->history_len; i++) snapshot_free(&doc->history[i].snap);
    doc->history_len = 0;
}

static void remember_version(LspDoc *doc) {
    if (doc->history_len == SNAPSHOT_HISTORY) snapshot_free(&doc->history[--doc->history_len].snap);
    memmove(doc->history + 1, doc->history, doc->history_len * sizeof doc->history[0]);
    doc->history[0] = (VersionedSnapshot){doc->version, buf_snapshot(doc->buf)};
    doc->history_len++;
    doc->seen_edits = buf_text_edit_count(doc->buf);
    doc->server->mgr->epoch++;
    doc->pull_due_ns = os_now_ns() + PULL_REST_NS;
}

static void doc_send_open(LspDoc *doc) {
    LspServer *s = doc->server;
    if (doc->open || s->state != SERVER_READY || buf_len(doc->buf) > MAX_DOC_BYTES) return;
    doc->version++;
    Message m;
    message_begin(&m, "textDocument/didOpen", 0);
    json_begin_object(&m.w);
    begin_text_document(&m.w, doc);
    write_member(&m.w, "languageId", lsp_language_id(doc->language, doc->path));
    json_key(&m.w, "version");
    json_write_int(&m.w, doc->version);
    json_key(&m.w, "text");
    write_text(&m.w, buf_text(doc->buf), 0, buf_len(doc->buf));
    json_end_object(&m.w);
    json_end_object(&m.w);
    message_send(s, &m);
    doc->open = true;
    remember_version(doc);
}

// Sends what changed in the buffer since the last call.
static void doc_flush(LspDoc *doc) {
    LspServer *s = doc->server;
    usize count;
    const TextEdit *log = buf_text_edits(doc->buf, doc->seen_edits, &count);
    if (!doc->open || !count) return;
    Patch patch = {0};
    bool whole = s->sync_kind != 2;
    for (usize i = 0; i < count && !whole; i++) {
        patch_add(&patch, log[i].start, log[i].old_len, log[i].new_len);
        whole = patch.len > MAX_HUNKS;
    }
    const Rope *now = buf_text(doc->buf), *before = &doc->history[0].snap.text;
    doc->version++;
    if (s->sync_kind != 0) {
        Message m;
        message_begin(&m, "textDocument/didChange", 0);
        json_begin_object(&m.w);
        begin_text_document(&m.w, doc);
        json_key(&m.w, "version");
        json_write_int(&m.w, doc->version);
        json_end_object(&m.w);
        json_key(&m.w, "contentChanges");
        json_begin_array(&m.w);
        if (whole) {
            json_begin_object(&m.w);
            json_key(&m.w, "text");
            write_text(&m.w, now, 0, rope_len(now));
            json_end_object(&m.w);
        }
        // Changes apply one after the other: going backwards, the positions
        // of those still to come are not disturbed.
        for (usize i = whole ? 0 : patch.len; i-- > 0;) {
            Hunk h = patch.items[i];
            json_begin_object(&m.w);
            json_key(&m.w, "range");
            write_range(&m.w, before, h.old_start, h.old_end, s->utf8);
            json_key(&m.w, "text");
            write_text(&m.w, now, h.new_start, h.new_end);
            json_end_object(&m.w);
        }
        json_end_array(&m.w);
        json_end_object(&m.w);
        message_send(s, &m);
    }
    array_free(&patch);
    remember_version(doc);
}

static void flush_all(LspManager *mgr) {
    for (usize i = 0; i < mgr->docs.len; i++) doc_flush(mgr->docs.items[i]);
}

// The language's own document of a file: the one the editor holds.
static LspDoc *find_doc(const LspManager *mgr, Str path) {
    for (usize i = 0; i < mgr->docs.len; i++)
        if (!mgr->docs.items[i]->primary && str_eq(str_from_cstr(mgr->docs.items[i]->path), path))
            return mgr->docs.items[i];
    return NULL;
}

// The document of a file that one server has.
static LspDoc *find_doc_of(const LspManager *mgr, const LspServer *s, Str path) {
    for (usize i = 0; i < mgr->docs.len; i++)
        if (mgr->docs.items[i]->server == s &&
            str_eq(str_from_cstr(mgr->docs.items[i]->path), path))
            return mgr->docs.items[i];
    return NULL;
}

// --- which server answers ------------------------------------------------------

// What "features" names in the settings, and the capabilities each covers.
static const struct {
    const char *name, *capability;
} k_features[] = {
    {"completion", "completionProvider"},
    {"hover", "hoverProvider"},
    {"signature_help", "signatureHelpProvider"},
    {"definition", "definitionProvider"},
    {"type_definition", "typeDefinitionProvider"},
    {"implementation", "implementationProvider"},
    {"references", "referencesProvider"},
    {"symbols", "documentSymbolProvider"},
    {"rename", "renameProvider"},
    {"formatting", "documentFormattingProvider"},
    {"formatting", "documentRangeFormattingProvider"},
    {"formatting", "documentOnTypeFormattingProvider"},
    {"code_actions", "codeActionProvider"},
    {"inlay_hints", "inlayHintProvider"},
    {"semantic_tokens", "semanticTokensProvider"},
    {"highlights", "documentHighlightProvider"},
    {"code_lens", "codeLensProvider"},
    {"links", "documentLinkProvider"},
    {"colors", "colorProvider"},
    {"linked_editing", "linkedEditingRangeProvider"},
    {"inline_completion", "inlineCompletionProvider"},
    {"folding", "foldingRangeProvider"},
    {"selection", "selectionRangeProvider"},
    {"hierarchy", "callHierarchyProvider"},
    {"hierarchy", "typeHierarchyProvider"},
};

// The bit of a feature name, or of the feature a capability ("renameProvider.prepareProvider")
// belongs to; 0 for none.
static u32 feature_bit(Str name, bool capability) {
    if (capability) {
        usize dot = str_find_char(name, '.');
        if (dot != STR_NPOS) name = str_sub(name, 0, dot);
    }
    for (usize i = 0; i < ARRAY_LEN(k_features); i++) {
        if (!str_eq(name,
                    str_from_cstr(capability ? k_features[i].capability : k_features[i].name)))
            continue;
        // Bits by name: the first row of a name gives it.
        for (usize k = 0; k <= i; k++)
            if (!strcmp(k_features[k].name, k_features[i].name)) return 1u << k;
    }
    return 0;
}

// The capability a request needs: what decides which server it goes to. NULL for requests
// that go to the document they are made on.
static const char *capability_of(const char *method) {
    static const struct {
        const char *method, *capability;
    } k_methods[] = {
        {"textDocument/completion", "completionProvider"},
        {"completionItem/resolve", "completionProvider"},
        {"textDocument/hover", "hoverProvider"},
        {"textDocument/signatureHelp", "signatureHelpProvider"},
        {"textDocument/definition", "definitionProvider"},
        {"textDocument/typeDefinition", "typeDefinitionProvider"},
        {"textDocument/implementation", "implementationProvider"},
        {"textDocument/references", "referencesProvider"},
        {"textDocument/documentSymbol", "documentSymbolProvider"},
        {"textDocument/rename", "renameProvider"},
        {"textDocument/prepareRename", "renameProvider"},
        {"textDocument/formatting", "documentFormattingProvider"},
        {"textDocument/rangeFormatting", "documentRangeFormattingProvider"},
        {"textDocument/onTypeFormatting", "documentOnTypeFormattingProvider"},
        {"textDocument/codeAction", "codeActionProvider"},
        {"codeAction/resolve", "codeActionProvider"},
        {"textDocument/inlayHint", "inlayHintProvider"},
        {"textDocument/semanticTokens/full", "semanticTokensProvider"},
        {"textDocument/documentHighlight", "documentHighlightProvider"},
        {"textDocument/codeLens", "codeLensProvider"},
        {"codeLens/resolve", "codeLensProvider"},
        {"textDocument/documentLink", "documentLinkProvider"},
        {"documentLink/resolve", "documentLinkProvider"},
        {"textDocument/documentColor", "colorProvider"},
        {"textDocument/linkedEditingRange", "linkedEditingRangeProvider"},
        {"textDocument/inlineCompletion", "inlineCompletionProvider"},
        {"textDocument/foldingRange", "foldingRangeProvider"},
        {"textDocument/selectionRange", "selectionRangeProvider"},
        {"textDocument/prepareCallHierarchy", "callHierarchyProvider"},
        {"callHierarchy/incomingCalls", "callHierarchyProvider"},
        {"callHierarchy/outgoingCalls", "callHierarchyProvider"},
        {"textDocument/prepareTypeHierarchy", "typeHierarchyProvider"},
        {"typeHierarchy/supertypes", "typeHierarchyProvider"},
        {"typeHierarchy/subtypes", "typeHierarchyProvider"},
    };
    for (usize i = 0; i < ARRAY_LEN(k_methods); i++)
        if (!strcmp(method, k_methods[i].method)) return k_methods[i].capability;
    return NULL;
}

// Whether this document's own server offers something.
static bool server_can(const LspDoc *doc, const char *capability) {
    if (!doc || !doc->open || doc->server->state != SERVER_READY) return false;
    const JsonValue *v = json_path(doc->server->caps, capability);
    return v && v->type != JSON_NULL && !(v->type == JSON_BOOL && !v->boolean);
}

// The document, of a file's several, whose server answers for a capability: an extra server
// asked first for its feature; else the language's own server if it can; else an extra server
// that can, for what the others lack. A request made on an extra goes to it.
static LspDoc *route(LspDoc *doc, const char *capability) {
    if (!doc || doc->primary || !doc->extras.len || !capability) return doc;
    u32 bit = feature_bit(str_from_cstr(capability), true);
    for (usize i = 0; bit && i < doc->extras.len; i++) {
        LspDoc *e = doc->extras.items[i];
        if ((e->features & bit) && server_can(e, capability)) return e;
    }
    if (server_can(doc, capability)) return doc;
    for (usize i = 0; i < doc->extras.len; i++) {
        LspDoc *e = doc->extras.items[i];
        if (!e->features && server_can(e, capability)) return e;
    }
    return doc;
}

// workspace/executeCommand goes to the server that lists the command.
static LspDoc *route_command(LspDoc *doc, const JsonValue *params) {
    if (!doc || doc->primary || !doc->extras.len) return doc;
    Str command = json_str(json_get(params, "command"), S(""));
    for (usize i = 0; i <= doc->extras.len; i++) {
        LspDoc *d = i ? doc->extras.items[i - 1] : doc;
        if (!server_can(d, "executeCommandProvider")) continue;
        const JsonValue *list = json_path(d->server->caps, "executeCommandProvider.commands");
        for (u32 k = 0; list && list->type == JSON_ARRAY && k < list->item_count; k++)
            if (str_eq(json_str(list->items[k], S("")), command)) return d;
    }
    return doc;
}

// --- requests -----------------------------------------------------------------

static bool all_synced(const LspManager *mgr) {
    for (usize i = 0; i < mgr->docs.len; i++) {
        const LspDoc *doc = mgr->docs.items[i];
        if (doc->open && buf_text_edit_count(doc->buf) != doc->seen_edits) return false;
    }
    return true;
}

static void pending_free(Pending *p) {
    if (p->doc) snapshot_free(&p->at);
}

// Runs the callback of a request with a reply, or with an error.
static void deliver(LspServer *s, Pending *p, Arena **arena, const JsonValue *result, Str error) {
    if (p->fn) {
        LspReply reply = {.doc = p->doc,
                          .result = result && result->type != JSON_NULL ? result : NULL,
                          .error = error,
                          .at = p->at,
                          .doc_unchanged = buf_text_edit_count(p->doc->buf) == p->edits,
                          .all_unchanged = s->mgr->epoch == p->epoch && all_synced(s->mgr),
                          .arena = *arena};
        p->fn(p->user, p->tag, &reply);
        *arena = reply.arena;
    }
    pending_free(p);
    s->mgr->changed = true;
}

Arena *lsp_reply_keep(LspReply *reply) {
    Arena *a = reply->arena;
    reply->arena = NULL;
    return a;
}

static bool request_begin(LspDoc *doc, const char *method, Message *m, u64 *id) {
    if (!doc || doc->server->state != SERVER_READY || !doc->open) return false;
    flush_all(doc->server->mgr);
    *id = ++doc->server->mgr->next_id; // unique across servers: a file may have several
    message_begin(m, method, *id);
    return true;
}

static u64 request_end(LspDoc *doc, const char *method, Message *m, u64 id, LspCallback fn,
                       void *user, u64 tag) {
    LspServer *s = doc->server;
    message_send(s, m);
    Pending p = {.id = id,
                 .sent_ns = tel_now(),
                 .doc = doc,
                 .fn = fn,
                 .user = user,
                 .tag = tag,
                 .at = buf_snapshot(doc->buf),
                 .edits = buf_text_edit_count(doc->buf),
                 .epoch = s->mgr->epoch};
    if (!strncmp(method, "textDocument/", 13)) method += 13;
    snprintf(p.method, sizeof p.method, "%s", method);
    array_push(&s->pending, p);
    return id;
}

static void write_extra(JsonWriter *w, LspExtra extra) {
    if (!extra.key) return;
    json_key(w, extra.key);
    json_write_raw(w, extra.json);
}

u64 lsp_request_doc(LspDoc *doc, const char *method, LspExtra extra, LspCallback fn, void *user,
                    u64 tag) {
    Message m;
    u64 id;
    doc = route(doc, capability_of(method));
    if (!request_begin(doc, method, &m, &id)) return 0;
    json_begin_object(&m.w);
    begin_text_document(&m.w, doc);
    json_end_object(&m.w);
    write_extra(&m.w, extra);
    json_end_object(&m.w);
    return request_end(doc, method, &m, id, fn, user, tag);
}

// A request about a position, to the server of this very document.
static u64 position_request_to(LspDoc *doc, const char *method, u32 offset, LspExtra extra,
                               LspCallback fn, void *user, u64 tag) {
    Message m;
    u64 id;
    if (!request_begin(doc, method, &m, &id)) return 0;
    json_begin_object(&m.w);
    begin_text_document(&m.w, doc);
    json_end_object(&m.w);
    json_key(&m.w, "position");
    write_position(&m.w, buf_text(doc->buf), offset, doc->server->utf8);
    write_extra(&m.w, extra);
    json_end_object(&m.w);
    return request_end(doc, method, &m, id, fn, user, tag);
}

u64 lsp_request_at(LspDoc *doc, const char *method, u32 offset, LspExtra extra, LspCallback fn,
                   void *user, u64 tag) {
    return position_request_to(route(doc, capability_of(method)), method, offset, extra, fn, user,
                               tag);
}

u32 lsp_request_all_at(LspDoc *doc, const char *method, u32 offset, LspExtra extra, LspCallback fn,
                       void *user, u64 tag, u64 *ids, u32 cap) {
    LspDoc *top = doc && doc->primary ? doc->primary : doc;
    const char *capability = capability_of(method);
    u32 bit = capability ? feature_bit(str_from_cstr(capability), true) : 0;
    u32 sent = 0;
    for (usize i = 0; top && capability && i <= top->extras.len && sent < cap; i++) {
        LspDoc *d = i ? top->extras.items[i - 1] : top;
        // A server whose "features" are listed is asked for those alone.
        if (i && d->features && !(d->features & bit)) continue;
        if (!server_can(d, capability)) continue;
        ids[sent] = position_request_to(d, method, offset, extra, fn, user, tag + sent);
        if (ids[sent]) sent++;
    }
    return sent;
}

u64 lsp_request_on_type(LspDoc *doc, u32 offset, char ch, Str options, LspCallback fn, void *user,
                        u64 tag) {
    Message m;
    u64 id;
    doc = route(doc, "documentOnTypeFormattingProvider");
    if (!request_begin(doc, "textDocument/onTypeFormatting", &m, &id)) return 0;
    json_begin_object(&m.w);
    begin_text_document(&m.w, doc);
    json_end_object(&m.w);
    json_key(&m.w, "position");
    write_position(&m.w, buf_text(doc->buf), offset, doc->server->utf8);
    json_key(&m.w, "ch");
    json_write_str(&m.w, (Str){&ch, 1});
    json_key(&m.w, "options");
    json_write_raw(&m.w, options);
    json_end_object(&m.w);
    return request_end(doc, "textDocument/onTypeFormatting", &m, id, fn, user, tag);
}

// A request about a range, to this document's own server.
static u64 range_request_to(LspDoc *doc, const char *method, u32 start, u32 end, LspExtra extra,
                            LspCallback fn, void *user, u64 tag) {
    Message m;
    u64 id;
    if (!request_begin(doc, method, &m, &id)) return 0;
    json_begin_object(&m.w);
    begin_text_document(&m.w, doc);
    json_end_object(&m.w);
    json_key(&m.w, "range");
    write_range(&m.w, buf_text(doc->buf), start, end, doc->server->utf8);
    write_extra(&m.w, extra);
    json_end_object(&m.w);
    return request_end(doc, method, &m, id, fn, user, tag);
}

u64 lsp_request_range(LspDoc *doc, const char *method, u32 start, u32 end, LspExtra extra,
                      LspCallback fn, void *user, u64 tag) {
    return range_request_to(route(doc, capability_of(method)), method, start, end, extra, fn, user,
                            tag);
}

u64 lsp_request_to(LspDoc *doc, const char *method, const JsonValue *params, LspCallback fn,
                   void *user, u64 tag) {
    Message m;
    u64 id;
    if (!request_begin(doc, method, &m, &id)) return 0;
    json_write_value(&m.w, params);
    return request_end(doc, method, &m, id, fn, user, tag);
}

u64 lsp_request_value(LspDoc *doc, const char *method, const JsonValue *params, LspCallback fn,
                      void *user, u64 tag) {
    Message m;
    u64 id;
    doc = !strcmp(method, "workspace/executeCommand") ? route_command(doc, params)
                                                      : route(doc, capability_of(method));
    if (!request_begin(doc, method, &m, &id)) return 0;
    json_write_value(&m.w, params);
    return request_end(doc, method, &m, id, fn, user, tag);
}

void lsp_cancel(LspDoc *doc, u64 id) {
    if (!doc || !id) return;
    // The request may have gone to another server of the file: ids are per server, so the
    // pending entry of this document is the one.
    LspDoc *top = doc->primary ? doc->primary : doc;
    for (usize f = 0; f <= top->extras.len; f++) {
        LspDoc *d = f ? top->extras.items[f - 1] : top;
        LspServer *srv = d->server;
        for (usize i = 0; i < srv->pending.len; i++)
            if (srv->pending.items[i].id == id && srv->pending.items[i].doc == d) {
                doc = d;
                goto found;
            }
    }
    return;
found:;
    LspServer *s = doc->server;
    for (usize i = 0; i < s->pending.len; i++) {
        if (s->pending.items[i].id != id || s->pending.items[i].doc != doc) continue;
        pending_free(&s->pending.items[i]);
        array_remove(&s->pending, i);
        Message m;
        message_begin(&m, "$/cancelRequest", 0);
        json_begin_object(&m.w);
        json_key(&m.w, "id");
        json_write_int(&m.w, (i64)id);
        json_end_object(&m.w);
        message_send(s, &m);
        return;
    }
}

// --- diagnostics --------------------------------------------------------------

static void file_diagnostics_clear(FileDiagnostics *f) {
    if (f->arena) arena_free(f->arena);
    f->arena = NULL;
    f->count = 0;
}

// What one server reports about a file; each server of a file keeps its own.
static FileDiagnostics *find_file(const LspManager *mgr, const LspServer *s, Str path) {
    for (usize i = 0; i < mgr->files.len; i++)
        if (mgr->files.items[i].server == s &&
            str_eq(str_from_cstr(mgr->files.items[i].path), path))
            return &mgr->files.items[i];
    return NULL;
}

static int stored_cmp(const void *a_, const void *b_) {
    const StoredDiagnostic *a = a_, *b = b_;
    if (a->start.row != b->start.row) return a->start.row < b->start.row ? -1 : 1;
    if (a->start.col != b->start.col) return a->start.col < b->start.col ? -1 : 1;
    return (int)a->severity - (int)b->severity;
}

// Replaces what is known about a file. `snap` is the text the positions refer
// to, when the file is open. Takes the arena, which holds `list`.
static void store_diagnostics(LspServer *s, Str path, const JsonValue *list,
                              const BufferSnapshot *snap, Arena **arena) {
    LspManager *mgr = s->mgr;
    FileDiagnostics *f = find_file(mgr, s, path);
    if (!f) {
        FileDiagnostics fresh = {.path = dup_str(path), .server = s};
        array_push(&mgr->files, fresh);
        f = &array_last(&mgr->files);
    }
    file_diagnostics_clear(f);
    f->server = s;
    mgr->changed = true;
    u32 count = list && list->type == JSON_ARRAY ? MIN(list->item_count, MAX_DIAGNOSTICS) : 0;
    if (!count) return;
    f->items = arena_alloc_n(*arena, StoredDiagnostic, count);
    for (u32 i = 0; i < count; i++) {
        const JsonValue *d = list->items[i];
        StoredDiagnostic sd = {.raw = d, .message = json_str(json_get(d, "message"), S(""))};
        if (!lsp_parse_pos(json_path(d, "range.start"), s->utf8, &sd.start) ||
            !lsp_parse_pos(json_path(d, "range.end"), s->utf8, &sd.end))
            continue;
        sd.severity = (LspSeverity)CLAMP(json_int(json_get(d, "severity"), 1), 1, 4);
        if (snap) {
            sd.a = snapshot_anchor_at(snap, lsp_pos_offset(&snap->text, sd.start), BIAS_RIGHT);
            sd.b = snapshot_anchor_at(snap, lsp_pos_offset(&snap->text, sd.end), BIAS_LEFT);
            sd.anchored = true;
        }
        f->items[f->count++] = sd;
    }
    qsort(f->items, f->count, sizeof *f->items, stored_cmp);
    f->arena = *arena;
    *arena = NULL;
}

static void publish_diagnostics(LspServer *s, const JsonValue *params, Arena **arena) {
    LspManager *mgr = s->mgr;
    Str path = lsp_uri_to_path(*arena, json_str(json_get(params, "uri"), S("")));
    const JsonValue *list = json_get(params, "diagnostics");
    if (!path.len) return;
    LspDoc *doc = find_doc_of(mgr, s, path);
    // Positions refer to the version they were computed for. A version too old
    // to be remembered will be followed by diagnostics for a newer one.
    const JsonValue *version = json_get(params, "version");
    const BufferSnapshot *snap = NULL;
    for (u32 i = 0; doc && i < doc->history_len && !snap; i++)
        if (!version || version->type != JSON_NUMBER ||
            doc->history[i].version == json_int(version, -1))
            snap = &doc->history[i].snap;
    if (doc && doc->open && !snap) return;

    store_diagnostics(s, path, list, snap, arena);
}

static LspDiagnostic resolve_diagnostic(const LspDoc *doc, const StoredDiagnostic *sd) {
    const Rope *text = buf_text(doc->buf);
    LspDiagnostic d = {.severity = sd->severity, .message = sd->message};
    d.start = sd->anchored ? buf_anchor_offset(doc->buf, sd->a) : lsp_pos_offset(text, sd->start);
    d.end = sd->anchored ? buf_anchor_offset(doc->buf, sd->b) : lsp_pos_offset(text, sd->end);
    d.end = MAX(d.end, d.start);
    return d;
}

static int diagnostic_cmp(const void *a_, const void *b_) {
    const LspDiagnostic *a = a_, *b = b_;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    return (int)a->severity - (int)b->severity;
}

// What every server reports about the file of a document, in text order.
u32 lsp_diagnostics(const LspDoc *doc, Arena *arena, LspDiagnostic **out) {
    const LspManager *mgr = doc ? doc->server->mgr : NULL;
    Str path = doc ? str_from_cstr(doc->path) : S("");
    u32 n = 0;
    for (usize i = 0; mgr && i < mgr->files.len; i++)
        if (str_eq(str_from_cstr(mgr->files.items[i].path), path)) n += mgr->files.items[i].count;
    *out = arena_alloc_n(arena, LspDiagnostic, MAX(n, 1));
    u32 k = 0;
    for (usize i = 0; mgr && i < mgr->files.len; i++) {
        const FileDiagnostics *f = &mgr->files.items[i];
        if (!str_eq(str_from_cstr(f->path), path)) continue;
        for (u32 j = 0; j < f->count; j++) (*out)[k++] = resolve_diagnostic(doc, &f->items[j]);
    }
    if (k > 1) qsort(*out, k, sizeof **out, diagnostic_cmp);
    return k;
}

void lsp_diagnostic_counts(const LspDoc *doc, u32 *errors, u32 *warnings) {
    *errors = *warnings = 0;
    const LspManager *mgr = doc ? doc->server->mgr : NULL;
    Str path = doc ? str_from_cstr(doc->path) : S("");
    for (usize i = 0; mgr && i < mgr->files.len; i++) {
        const FileDiagnostics *f = &mgr->files.items[i];
        if (!str_eq(str_from_cstr(f->path), path)) continue;
        for (u32 k = 0; k < f->count; k++) {
            *errors += f->items[k].severity == LSP_ERROR;
            *warnings += f->items[k].severity == LSP_WARNING;
        }
    }
}

void lsp_problem_counts(const LspManager *mgr, u32 *errors, u32 *warnings) {
    *errors = *warnings = 0;
    for (usize i = 0; i < mgr->files.len; i++) {
        const FileDiagnostics *f = &mgr->files.items[i];
        for (u32 k = 0; k < f->count; k++) {
            *errors += f->items[k].severity == LSP_ERROR;
            *warnings += f->items[k].severity == LSP_WARNING;
        }
    }
}

u32 lsp_problems(const LspManager *mgr, Arena *arena, LspProblem **out) {
    u32 total = 0, n = 0;
    for (usize i = 0; i < mgr->files.len; i++) total += mgr->files.items[i].count;
    *out = arena_alloc_n(arena, LspProblem, MAX(total, 1));
    for (usize i = 0; i < mgr->files.len; i++) {
        const FileDiagnostics *f = &mgr->files.items[i];
        Str path = str_from_cstr(f->path);
        const LspDoc *doc = find_doc(mgr, path);
        for (u32 k = 0; k < f->count; k++) {
            const StoredDiagnostic *sd = &f->items[k];
            LspPos pos = sd->start;
            if (doc) {
                // Where the text is now, not where it was.
                TextPoint p =
                    rope_offset_to_point(buf_text(doc->buf), resolve_diagnostic(doc, sd).start);
                pos = (LspPos){p.row, p.col, true};
            }
            (*out)[n++] = (LspProblem){path, pos, sd->severity, sd->message};
        }
    }
    return n;
}

static bool code_actions_to(LspDoc *doc, u32 start, u32 end, LspCallback fn, void *user, u64 tag) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "diagnostics");
    json_begin_array(&w);
    // The problems this server found: it knows what its own fixes are for.
    const FileDiagnostics *f = find_file(doc->server->mgr, doc->server, str_from_cstr(doc->path));
    for (u32 i = 0; f && i < f->count; i++) {
        LspDiagnostic d = resolve_diagnostic(doc, &f->items[i]);
        if (d.start > end || d.end < start) continue;
        // As the server sent it, except that the text may have moved.
        const JsonValue *raw = f->items[i].raw;
        json_begin_object(&w);
        json_key(&w, "range");
        write_range(&w, buf_text(doc->buf), d.start, d.end, doc->server->utf8);
        for (u32 k = 0; k < raw->member_count; k++) {
            if (str_eq(raw->members[k].key, S("range"))) continue;
            ArenaMark scratch = scratch_begin(NULL);
            json_key(&w, str_cstr(scratch.arena, raw->members[k].key));
            scratch_end(scratch);
            json_write_value(&w, raw->members[k].value);
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    u64 id = range_request_to(doc, "textDocument/codeAction", start, end,
                              (LspExtra){"context", {(const char *)b.items, b.len}}, fn, user, tag);
    array_free(&b);
    return id != 0;
}

u32 lsp_request_code_actions(LspDoc *doc, u32 start, u32 end, LspCallback fn, void *user, u64 tag) {
    LspDoc *top = doc && doc->primary ? doc->primary : doc;
    u32 sent = 0;
    for (usize i = 0; top && i <= top->extras.len && i < 256; i++) {
        LspDoc *d = i ? top->extras.items[i - 1] : top;
        if (server_can(d, "codeActionProvider"))
            sent += code_actions_to(d, start, end, fn, user, tag + i);
    }
    return sent;
}

const char *lsp_doc_server_name(const LspDoc *doc) {
    return doc ? doc->server->name : "";
}

// --- server life ----------------------------------------------------------------

// What Wye can do, kept to what is implemented.
static const char k_client_capabilities[] =
    "{\"general\":{\"positionEncodings\":[\"utf-8\",\"utf-16\"]},"
    "\"offsetEncoding\":[\"utf-8\",\"utf-16\"]," // clangd's older name for it
    "\"window\":{\"workDoneProgress\":true},"
    "\"workspace\":{\"applyEdit\":true,\"configuration\":true,\"workspaceFolders\":true,"
    "\"workspaceEdit\":{\"documentChanges\":true,"
    "\"resourceOperations\":[\"create\",\"rename\",\"delete\"],\"failureHandling\":\"abort\"},"
    "\"didChangeWatchedFiles\":{\"dynamicRegistration\":true,\"relativePatternSupport\":true},"
    "\"fileOperations\":{\"willRename\":true,\"didRename\":true}},"
    "\"textDocument\":{"
    "\"synchronization\":{\"didSave\":true},"
    "\"publishDiagnostics\":{\"versionSupport\":true},"
    "\"completion\":{\"contextSupport\":true,\"completionItem\":{\"snippetSupport\":true,"
    "\"deprecatedSupport\":true,\"documentationFormat\":[\"markdown\",\"plaintext\"],"
    "\"resolveSupport\":{\"properties\":[\"documentation\",\"detail\",\"additionalTextEdits\"]}},"
    "\"completionList\":{\"itemDefaults\":[\"editRange\",\"insertTextFormat\"]}},"
    "\"hover\":{\"contentFormat\":[\"markdown\",\"plaintext\"]},"
    "\"signatureHelp\":{\"signatureInformation\":{\"documentationFormat\":[\"plaintext\"],"
    "\"parameterInformation\":{\"labelOffsetSupport\":true},\"activeParameterSupport\":true}},"
    "\"definition\":{\"linkSupport\":true},\"implementation\":{\"linkSupport\":true},"
    "\"typeDefinition\":{\"linkSupport\":true},\"references\":{},"
    "\"documentSymbol\":{\"hierarchicalDocumentSymbolSupport\":true},"
    "\"codeAction\":{\"isPreferredSupport\":true,\"dataSupport\":true,"
    "\"resolveSupport\":{\"properties\":[\"edit\"]},"
    "\"codeActionLiteralSupport\":{\"codeActionKind\":{\"valueSet\":"
    "[\"quickfix\",\"refactor\",\"source\"]}}},"
    "\"rename\":{\"prepareSupport\":true},\"formatting\":{},\"rangeFormatting\":{},"
    "\"onTypeFormatting\":{},\"documentHighlight\":{},\"codeLens\":{},"
    "\"documentLink\":{\"tooltipSupport\":true},\"foldingRange\":{\"lineFoldingOnly\":true},"
    "\"selectionRange\":{},\"callHierarchy\":{},\"typeHierarchy\":{},"
    "\"colorProvider\":{},\"linkedEditingRange\":{},\"inlineCompletion\":{},"
    "\"inlayHint\":{},"
    "\"semanticTokens\":{\"requests\":{\"full\":true},\"formats\":[\"relative\"],"
    "\"tokenTypes\":[\"namespace\",\"type\",\"class\",\"enum\",\"interface\",\"struct\","
    "\"typeParameter\",\"parameter\",\"variable\",\"property\",\"enumMember\",\"function\","
    "\"method\",\"macro\",\"decorator\",\"label\"],\"tokenModifiers\":[]}}}";

// Asks install.h for the command first. False until there is one.
static bool server_find(LspServer *s) {
    LspManager *mgr = s->mgr;
    if (!s->recipe) return true;
    if (!s->installer)
        s->installer = install_start(s->recipe, mgr->data_dir, mgr->log_dir, mgr->allow_downloads,
                                     mgr->host.wake, mgr->host.user);
    char now[sizeof s->why];
    InstallState state = install_poll(s->installer, now, sizeof now);
    if (strcmp(now, s->why) != 0) mgr->changed = true;
    memcpy(s->why, now, sizeof now);
    if (state == INSTALL_READY) {
        free_strings(&s->argv);
        for (char *const *a = install_command(s->installer); *a; a++)
            array_push(&s->argv, dup_cstr(*a));
        return true;
    }
    s->state = state == INSTALL_FAILED ? SERVER_FAILED : SERVER_FINDING;
    return false;
}

static void write_folder(JsonWriter *w, const char *path) {
    json_begin_object(w);
    json_key(w, "uri");
    write_uri(w, path);
    write_member(w, "name", path);
    json_end_object(w);
}

// A server's workspace folders: the one it was started in; the project's server also has the
// folders added to the project.
static void write_folders(JsonWriter *w, const LspServer *s) {
    json_begin_array(w);
    write_folder(w, s->root ? s->root : s->mgr->root);
    for (usize i = 0; !s->root && i < s->mgr->folders.len; i++)
        write_folder(w, s->mgr->folders.items[i]);
    json_end_array(w);
}

static void server_start(LspServer *s) {
    LspManager *mgr = s->mgr;
    if (!server_find(s)) return;
    ArenaMark scratch = scratch_begin(NULL);
    char **argv = arena_alloc_n(scratch.arena, char *, s->argv.len + 1);
    for (usize i = 0; i < s->argv.len; i++) argv[i] = s->argv.items[i];
    char *log = mgr->log_dir ? str_cstr(scratch.arena,
                                        str_fmt(scratch.arena, "%s/%s.log", mgr->log_dir, s->name))
                             : NULL;
    const char *root = s->root ? s->root : mgr->root;
    s->process = process_start(argv, root, log, mgr->host.wake, mgr->host.user);
    s->started_ns = os_now_ns();
    if (!s->process) {
        s->state = SERVER_FAILED;
        say(mgr, "%s: cannot start: %s", s->name, strerror(errno));
        scratch_end(scratch);
        return;
    }
    os_child_named(process_pid(s->process), s->name);
    s->state = SERVER_STARTING;
    Message m;
    u64 id = ++s->mgr->next_id;
    message_begin(&m, "initialize", id);
    json_begin_object(&m.w);
    json_key(&m.w, "processId");
    json_write_int(&m.w, (i64)getpid());
    json_key(&m.w, "clientInfo");
    json_write_raw(&m.w, S("{\"name\":\"Wye\"}"));
    json_key(&m.w, "rootUri");
    write_uri(&m.w, root);
    // Deprecated since rootUri, but some servers still require it: racket-langserver
    // refuses an initialize without it.
    json_key(&m.w, "rootPath");
    json_write_str(&m.w, str_from_cstr(root));
    json_key(&m.w, "workspaceFolders");
    write_folders(&m.w, s);
    json_key(&m.w, "capabilities");
    json_write_raw(&m.w, S(k_client_capabilities));
    if (s->init_options) {
        json_key(&m.w, "initializationOptions");
        json_write_raw(&m.w, str_from_cstr(s->init_options));
    }
    json_end_object(&m.w);
    message_send(s, &m);
    Pending p = {.id = id};
    array_push(&s->pending, p);
    scratch_end(scratch);
}

static void parse_work(void *arg) {
    ParseJob *job = arg;
    job->value = json_parse(job->arena, job->body, NULL);
    void (*wake)(void *) = job->wake;
    void *user = job->user;
    atomic_store(&job->done, true); // the main thread may free the job from here on
    if (wake) wake(user);
}

static void parse_abandon(LspServer *s) {
    if (!s->parsing) return;
    while (!atomic_load(&s->parsing->done)) os_sleep_ms(1);
    arena_free(s->parsing->arena);
    free(s->parsing);
    s->parsing = NULL;
}

// Everything that belongs to one run of the process goes with it.
static void watchers_clear(LspServer *s, Str id) {
    for (usize i = s->watchers.len; i-- > 0;) {
        Watcher *w = &s->watchers.items[i];
        if (id.ptr && !str_eq(str_from_cstr(w->id), id)) continue;
        free(w->id);
        free(w->glob);
        free(w->base);
        array_remove(&s->watchers, i);
    }
}

static void server_reset(LspServer *s, u32 grace_ms) {
    LspManager *mgr = s->mgr;
    watchers_clear(s, (Str){0});
    process_stop(s->process, grace_ms);
    s->process = NULL;
    parse_abandon(s);
    array_clear(&s->in);
    s->in_pos = 0;
    s->state = SERVER_DOWN;
    s->progress_count = 0;
    s->progress[0] = 0;
    if (s->caps_arena) arena_free(s->caps_arena);
    s->caps_arena = NULL;
    s->caps = NULL;
    for (usize i = 0; i < mgr->docs.len; i++) {
        if (mgr->docs.items[i]->server != s) continue;
        mgr->docs.items[i]->open = false;
        drop_history(mgr->docs.items[i]);
    }
    for (usize i = 0; i < mgr->files.len; i++)
        if (mgr->files.items[i].server == s) file_diagnostics_clear(&mgr->files.items[i]);
    // Callbacks last: they may send new requests, which are now refused.
    Pending *pending = s->pending.items;
    usize count = s->pending.len;
    memset(&s->pending, 0, sizeof s->pending);
    for (usize i = 0; i < count; i++) {
        Arena *none = NULL;
        if (pending[i].doc) deliver(s, &pending[i], &none, NULL, S("the language server stopped"));
    }
    free(pending);
    mgr->changed = true;
}

// The last thing the server wrote to its log: often why it stopped.
static void last_words(LspServer *s, char *out, usize cap) {
    out[0] = 0;
    if (!s->mgr->log_dir) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path =
        str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s.log", s->mgr->log_dir, s->name));
    Str log;
    if (os_file_info(path).size < MB(1) && os_read_file(scratch.arena, path, &log)) {
        log = str_trim(log);
        usize start = log.len;
        while (start > 0 && log.ptr[start - 1] != '\n') start--;
        log = str_sub(log, start, log.len);
        snprintf(out, cap, "%.*s", (int)MIN(log.len, cap - 1), log.ptr);
        while (*out && !utf8_valid(str_from_cstr(out))) out[strlen(out) - 1] = 0;
    }
    scratch_end(scratch);
}

static void server_crashed(LspServer *s) {
    u64 now = os_now_ns();
    if (now - s->started_ns > CRASH_WINDOW_NS) s->crashes = 0;
    s->crashes++;
    server_reset(s, 0);
    if (s->crashes >= CRASH_LIMIT) {
        s->state = SERVER_FAILED;
        char why[160];
        last_words(s, why, sizeof why);
        say(s->mgr, "%s keeps stopping%s%s; \"Restart language servers\" tries again", s->name,
            *why ? ": " : "", why);
        tel_event(TEL_ERROR, TEL_LSP, "%s keeps stopping; given up", s->name);
        return;
    }
    s->restart_ns = now + (500000000ull << s->crashes); // 1 s, 2 s, 4 s...
    say(s->mgr, "%s stopped; restarting", s->name);
    tel_count(TEL_LSP, "server crashes", 1);
    tel_event(TEL_WARN, TEL_LSP, "%s stopped (%u in a row); restarting", s->name, s->crashes);
}

static void shutdown_server(LspServer *s) {
    if (s->state == SERVER_READY) {
        Message m;
        message_begin(&m, "shutdown", ++s->mgr->next_id);
        json_write_null(&m.w);
        message_send(s, &m);
        message_begin(&m, "exit", 0);
        json_write_null(&m.w);
        message_send(s, &m);
    }
    server_reset(s, 400);
}

static void initialized(LspServer *s, const JsonValue *result, Arena **arena) {
    s->caps = json_get(result, "capabilities");
    s->caps_arena = *arena;
    *arena = NULL;
    Str encoding = json_str(json_get(s->caps, "positionEncoding"),
                            json_str(json_get(result, "offsetEncoding"), S("utf-16")));
    s->utf8 = str_eq(encoding, S("utf-8"));
    const JsonValue *sync = json_get(s->caps, "textDocumentSync");
    s->sync_kind = (int)json_int(sync, json_int(json_get(sync, "change"), 0));
    const JsonValue *folders = json_path(s->caps, "workspace.workspaceFolders");
    const JsonValue *notify = json_get(folders, "changeNotifications");
    s->folders_ok = json_bool(json_get(folders, "supported"), false) && notify &&
                    notify->type != JSON_NULL && !(notify->type == JSON_BOOL && !notify->boolean);
    s->state = SERVER_READY;
    Message m;
    message_begin(&m, "initialized", 0);
    json_write_raw(&m.w, S("{}"));
    message_send(s, &m);
    if (s->settings) {
        message_begin(&m, "workspace/didChangeConfiguration", 0);
        json_begin_object(&m.w);
        json_key(&m.w, "settings");
        json_write_raw(&m.w, str_from_cstr(s->settings));
        json_end_object(&m.w);
        message_send(s, &m);
    }
    for (usize i = 0; i < s->mgr->docs.len; i++)
        if (s->mgr->docs.items[i]->server == s) doc_send_open(s->mgr->docs.items[i]);
    s->mgr->changed = true;
}

// --- receiving ----------------------------------------------------------------

static void on_progress(LspServer *s, const JsonValue *v) {
    Str kind = json_str(json_get(v, "kind"), S(""));
    Str title = json_str(json_get(v, "title"), S(""));
    if (str_eq(kind, S("begin"))) {
        s->progress_count++;
        snprintf(s->progress, sizeof s->progress, "%.*s", (int)MIN(title.len, 60), title.ptr);
    } else if (str_eq(kind, S("end"))) {
        if (s->progress_count) s->progress_count--;
        if (!s->progress_count) s->progress[0] = 0;
    } else if (json_get(v, "percentage")) {
        char *cut = strstr(s->progress, " (");
        usize at = cut ? (usize)(cut - s->progress) : strlen(s->progress);
        snprintf(s->progress + at, sizeof s->progress - at, " (%d%%)",
                 (int)CLAMP(json_int(json_get(v, "percentage"), 0), 0, 100));
    }
    s->mgr->changed = true;
}

static void on_notification(LspServer *s, Str method, const JsonValue *params, Arena **arena) {
    if (str_eq(method, S("textDocument/publishDiagnostics"))) {
        publish_diagnostics(s, params, arena);
    } else if (str_eq(method, S("$/progress"))) {
        on_progress(s, json_get(params, "value"));
    } else if (str_eq(method, S("window/showMessage"))) {
        Str text = json_str(json_get(params, "message"), S(""));
        if (json_int(json_get(params, "type"), 4) <= 2)
            say(s->mgr, "%s: %.*s", s->name, (int)MIN(text.len, 400), text.ptr);
    }
}

// An edit from the server applies only to the text it was computed for.
static bool edit_is_current(const LspManager *mgr, const LspWorkspaceEdit *edit) {
    for (u32 i = 0; i < edit->count; i++) {
        const LspDoc *doc = find_doc(mgr, edit->files[i].path);
        if (!doc || !doc->open) continue;
        if (buf_text_edit_count(doc->buf) != doc->seen_edits) return false;
        if (edit->files[i].version >= 0 && edit->files[i].version != doc->version) return false;
    }
    return true;
}

static void on_request(LspServer *s, const JsonValue *id, Str method, const JsonValue *params,
                       Arena *arena) {
    Message m = {0};
    m.w = json_writer(&m.body);
    json_begin_object(&m.w);
    write_member(&m.w, "jsonrpc", "2.0");
    json_key(&m.w, "id");
    json_write_value(&m.w, id);
    if (str_eq(method, S("workspace/applyEdit"))) {
        LspWorkspaceEdit edit;
        bool ok = lsp_parse_workspace_edit(json_get(params, "edit"), s->utf8, arena, &edit) &&
                  edit_is_current(s->mgr, &edit) && s->mgr->host.apply_edit &&
                  s->mgr->host.apply_edit(s->mgr->host.user, &edit);
        json_key(&m.w, "result");
        json_begin_object(&m.w);
        json_key(&m.w, "applied");
        json_write_bool(&m.w, ok);
        json_end_object(&m.w);
    } else if (str_eq(method, S("workspace/configuration"))) {
        // One value per item asked for: the section of "settings" it names.
        const JsonValue *items = json_get(params, "items");
        const JsonValue *settings =
            s->settings ? json_parse(arena, str_from_cstr(s->settings), NULL) : NULL;
        json_key(&m.w, "result");
        json_begin_array(&m.w);
        for (u32 i = 0; items && i < items->item_count; i++) {
            Str section = json_str(json_get(items->items[i], "section"), S(""));
            const JsonValue *own =
                section.len ? json_path(settings, str_cstr(arena, section)) : settings;
            const char *python = s->mgr->python;
            if (str_eq(section, S("python"))) s->asked_python = true;
            if (python && str_eq(section, S("python")) && (!own || own->type == JSON_OBJECT)) {
                // The project's interpreter, under what the person's own settings say.
                json_begin_object(&m.w);
                if (!json_get(own, "pythonPath")) {
                    json_key(&m.w, "pythonPath");
                    json_write_str(&m.w, str_from_cstr(python));
                }
                for (u32 k = 0; own && k < own->member_count; k++) {
                    json_key(&m.w, str_cstr(arena, own->members[k].key));
                    json_write_value(&m.w, own->members[k].value);
                }
                json_end_object(&m.w);
            } else if (python && str_eq(section, S("python.pythonPath")) && !own) {
                s->asked_python = true;
                json_write_str(&m.w, str_from_cstr(python));
            } else {
                json_write_value(&m.w, own);
            }
        }
        json_end_array(&m.w);
    } else if (str_eq(method, S("workspace/workspaceFolders"))) {
        json_key(&m.w, "result");
        write_folders(&m.w, s);
    } else if (str_eq(method, S("vscode/content"))) {
        // A schema that allows everything.
        write_member(&m.w, "result", "{}");
    } else if (str_eq(method, S("client/registerCapability")) ||
               str_eq(method, S("client/unregisterCapability"))) {
        bool add = str_eq(method, S("client/registerCapability"));
        const JsonValue *list =
            json_get(params, add ? "registrations" : "unregisterations"); // sic, in the protocol
        for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++) {
            const JsonValue *r = list->items[i];
            if (!str_eq(json_str(json_get(r, "method"), S("")),
                        S("workspace/didChangeWatchedFiles")))
                continue;
            Str rid = json_str(json_get(r, "id"), S(""));
            if (!add) {
                watchers_clear(s, rid);
                continue;
            }
            const JsonValue *ws = json_path(r, "registerOptions.watchers");
            for (u32 k = 0; ws && ws->type == JSON_ARRAY && k < ws->item_count && k < 256; k++) {
                const JsonValue *pattern = json_get(ws->items[k], "globPattern");
                Str glob = json_str(pattern, S("")), base = S("");
                if (!glob.len) { // a RelativePattern
                    glob = json_str(json_get(pattern, "pattern"), S(""));
                    const JsonValue *b = json_get(pattern, "baseUri");
                    Str uri = json_str(b, json_str(json_get(b, "uri"), S("")));
                    base = lsp_uri_to_path(arena, uri);
                    if (!base.len) continue;
                }
                if (!glob.len || glob.len > 1000) continue;
                Watcher w = {dup_str(rid), dup_str(glob), dup_str(base),
                             (u8)CLAMP(json_int(json_get(ws->items[k], "kind"), 7), 0, 7)};
                array_push(&s->watchers, w);
            }
        }
        json_key(&m.w, "result");
        json_write_null(&m.w);
    } else if (str_eq(method, S("window/workDoneProgress/create")) ||
               str_eq(method, S("window/showMessageRequest"))) {
        json_key(&m.w, "result");
        json_write_null(&m.w);
    } else {
        json_key(&m.w, "error");
        json_write_raw(&m.w, S("{\"code\":-32601,\"message\":\"method not found\"}"));
    }
    message_send(s, &m);
}

static void on_message(LspServer *s, const JsonValue *v, Arena **arena) {
    const JsonValue *id = json_get(v, "id");
    Str method = json_str(json_get(v, "method"), S(""));
    if (method.len) {
        if (id)
            on_request(s, id, method, json_get(v, "params"), *arena);
        else
            on_notification(s, method, json_get(v, "params"), arena);
        return;
    }
    if (!id || id->type != JSON_NUMBER) return;
    for (usize i = 0; i < s->pending.len; i++) {
        Pending p = s->pending.items[i];
        if ((i64)p.id != json_int(id, 0)) continue;
        array_remove(&s->pending, i);
        const JsonValue *error = json_get(v, "error");
        if (!p.doc) {
            if (error) {
                Str why = json_str(json_get(error, "message"), S(""));
                server_reset(s, 0);
                s->state = SERVER_FAILED;
                say(s->mgr, "%s: %.*s", s->name, (int)MIN(why.len, 400), why.ptr);
                tel_event(TEL_ERROR, TEL_LSP, "%s refused to start", s->name);
            } else {
                char name[TEL_NAME_MAX];
                snprintf(name, sizeof name, "%s start", s->name);
                tel_record_since(TEL_LSP, name, s->started_ns);
                tel_event(TEL_INFO, TEL_LSP, "%s ready", s->name);
                initialized(s, json_get(v, "result"), arena);
            }
            return;
        }
        Str why = error ? json_str(json_get(error, "message"), S("request failed")) : S("");
        if (p.sent_ns) {
            char name[TEL_NAME_MAX];
            snprintf(name, sizeof name, "%s %s", s->name, p.method);
            tel_record_since(TEL_LSP, name, p.sent_ns);
            if (error) tel_count(TEL_LSP, "request errors", 1);
        }
        deliver(s, &p, arena, error ? NULL : json_get(v, "result"), why);
        return;
    }
}

// Handles one parsed message and releases its memory.
static void finish_message(LspServer *s, Arena *arena, const JsonValue *v) {
    if (v) on_message(s, v, &arena);
    if (arena) arena_free(arena);
}

static void server_poll(LspServer *s) {
    if (s->state == SERVER_DOWN || s->state == SERVER_FINDING) {
        bool wanted = false;
        for (usize i = 0; i < s->mgr->docs.len; i++) wanted |= s->mgr->docs.items[i]->server == s;
        if (s->runs_code && !s->mgr->trusted) return;
        if (wanted && os_now_ns() >= s->restart_ns) server_start(s);
        return;
    }
    if (!s->process) return;
    bool alive = channel_receive(process_channel(s->process), &s->in);
    for (Process *run = s->process; s->process == run;) {
        if (s->parsing) {
            if (!atomic_load(&s->parsing->done)) return;
            ParseJob *job = s->parsing;
            s->parsing = NULL;
            finish_message(s, job->arena, job->value);
            free(job);
            continue;
        }
        Str body;
        int got = rpc_next(&s->in, &s->in_pos, &body);
        if (got < 0) alive = false;
        if (got <= 0) break;
        Arena *arena = arena_new(0);
        // The text moves into the arena: `in` is reused, and parsed strings
        // may point into it.
        body = str_dup(arena, body);
        if (s->mgr->pool && body.len > POOL_PARSE_BYTES) {
            ParseJob *job = calloc(1, sizeof *job);
            ASSERT(job);
            job->arena = arena;
            job->body = body;
            job->wake = s->mgr->host.wake;
            job->user = s->mgr->host.user;
            s->parsing = job;
            pool_submit_named(s->mgr->pool, "Language servers", parse_work, job);
        } else {
            finish_message(s, arena, json_parse(arena, body, NULL));
        }
    }
    if (!s->process) return; // a message ended it
    if (s->in_pos) {
        memmove(s->in.items, s->in.items + s->in_pos, s->in.len - s->in_pos);
        s->in.len -= s->in_pos;
        s->in_pos = 0;
    }
    if (!alive) server_crashed(s);
}

void lsp_set_downloads(LspManager *mgr, const char *data_dir, bool allowed) {
    free(mgr->data_dir);
    mgr->data_dir = data_dir ? dup_cstr(data_dir) : NULL;
    mgr->allow_downloads = allowed;
}

void lsp_set_trusted(LspManager *mgr, bool trusted) {
    mgr->trusted = trusted;
    mgr->changed = true;
}

void lsp_set_python(LspManager *mgr, const char *python) {
    if (python && !*python) python = NULL;
    if ((!python && !mgr->python) || (python && mgr->python && !strcmp(python, mgr->python)))
        return;
    free(mgr->python);
    mgr->python = python ? dup_cstr(python) : NULL;
    // A server asks for its configuration again when told that it changed.
    for (usize i = 0; i < mgr->servers.len; i++) {
        LspServer *s = mgr->servers.items[i];
        if (!s->asked_python || s->state != SERVER_READY) continue;
        Message m;
        message_begin(&m, "workspace/didChangeConfiguration", 0);
        json_begin_object(&m.w);
        json_key(&m.w, "settings");
        json_write_raw(&m.w, str_from_cstr(s->settings ? s->settings : "{}"));
        json_end_object(&m.w);
        message_send(s, &m);
    }
}

const char *lsp_wants_trust(const LspManager *mgr) {
    for (usize i = 0; !mgr->trusted && i < mgr->docs.len; i++)
        if (mgr->docs.items[i]->server->runs_code) return mgr->docs.items[i]->server->name;
    return NULL;
}

// Some servers (TypeScript 7) only report problems when asked.
static void on_pulled(void *user, u64 tag, LspReply *reply) {
    UNUSED(user), UNUSED(tag);
    LspDoc *doc = reply->doc;
    doc->pull_request = 0;
    const JsonValue *items = json_get(reply->result, "items");
    // "unchanged" keeps what there is; an error means asking again.
    if (reply->error.len && lsp_doc_ready(doc)) doc->pull_due_ns = os_now_ns() + 10 * PULL_REST_NS;
    if (items)
        store_diagnostics(doc->server, str_from_cstr(doc->path), items, &reply->at, &reply->arena);
}

static void pull_diagnostics(LspDoc *doc) {
    if (!doc->pull_due_ns || os_now_ns() < doc->pull_due_ns || !lsp_doc_ready(doc)) return;
    doc->pull_due_ns = 0;
    if (!server_can(doc, "diagnosticProvider")) return;
    lsp_cancel(doc, doc->pull_request);
    doc->pull_request =
        lsp_request_doc(doc, "textDocument/diagnostic", (LspExtra){0}, on_pulled, NULL, 0);
}

bool lsp_poll(LspManager *mgr) {
    for (usize i = 0; i < mgr->servers.len; i++) server_poll(mgr->servers.items[i]);
    flush_all(mgr);
    for (usize i = 0; i < mgr->docs.len; i++) pull_diagnostics(mgr->docs.items[i]);
    bool changed = mgr->changed;
    mgr->changed = false;
    return changed;
}

// --- manager ------------------------------------------------------------------

LspManager *lsp_new(LspHost host, const char *root, const char *log_dir, ThreadPool *pool) {
    LspManager *mgr = calloc(1, sizeof *mgr);
    ASSERT(mgr);
    mgr->host = host;
    mgr->root = dup_cstr(root);
    mgr->log_dir = log_dir ? dup_cstr(log_dir) : NULL;
    mgr->pool = pool;
    mgr->trusted = true;
    lsp_configure(mgr, NULL);
    return mgr;
}

static void free_configs(LspManager *mgr) {
    for (usize i = 0; i < mgr->configs.len; i++) {
        ServerConfig *c = &mgr->configs.items[i];
        free(c->language);
        free_strings(&c->argv);
        free(c->init_options);
        free(c->settings);
    }
    array_clear(&mgr->configs);
}

static void server_free(LspServer *s) {
    if (s->process || s->parsing) shutdown_server(s);
    install_free(s->installer);
    if (s->caps_arena) arena_free(s->caps_arena);
    free_strings(&s->argv);
    free(s->name);
    free(s->command);
    free(s->root);
    free(s->init_options);
    free(s->settings);
    array_free(&s->in);
    array_free(&s->pending);
    watchers_clear(s, (Str){0});
    array_free(&s->watchers);
    free(s);
}

void lsp_free(LspManager *mgr) {
    if (!mgr) return;
    ASSERT(mgr->docs.len == 0);
    for (usize i = 0; i < mgr->servers.len; i++) server_free(mgr->servers.items[i]);
    array_free(&mgr->servers);
    array_free(&mgr->docs);
    for (usize i = 0; i < mgr->files.len; i++) {
        file_diagnostics_clear(&mgr->files.items[i]);
        free(mgr->files.items[i].path);
    }
    array_free(&mgr->files);
    free_configs(mgr);
    array_free(&mgr->configs);
    free(mgr->config_text);
    free(mgr->root);
    free_strings(&mgr->folders);
    free(mgr->log_dir);
    free(mgr->python);
    free(mgr->data_dir);
    free(mgr);
}

static char *value_text(const JsonValue *v) {
    if (!v) return NULL;
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_value(&w, v);
    char *text = dup_str((Str){(const char *)b.items, b.len});
    array_free(&b);
    return text;
}

// The language's own server; its additional ones are the other configs of the language.
static ServerConfig *config_for(LspManager *mgr, Str language) {
    for (usize i = 0; i < mgr->configs.len; i++)
        if (!mgr->configs.items[i].extra &&
            str_eq(str_from_cstr(mgr->configs.items[i].language), language))
            return &mgr->configs.items[i];
    return NULL;
}

// The added folder of the project that holds a path, the innermost; NULL for none.
static const char *folder_of(const LspManager *mgr, const char *path) {
    const char *best = NULL;
    usize best_len = 0, n = strlen(path);
    for (usize i = 0; i < mgr->folders.len; i++) {
        const char *f = mgr->folders.items[i];
        usize len = strlen(f);
        if (len < n && !strncmp(path, f, len) && path[len] == '/' && len > best_len) {
            best = f;
            best_len = len;
        }
    }
    return best;
}

// The server of a config for a file. A file in a folder added to the project goes to the
// project's server when it is known to take workspace folders; else to an instance started in
// that folder.
static LspServer *server_with(LspManager *mgr, const ServerConfig *c, const char *path) {
    if (!c || !c->enabled || !c->argv.len) return NULL;
    ArenaMark scratch = scratch_begin(NULL);
    Str command = S("");
    for (usize i = 0; i < c->argv.len; i++)
        command = str_fmt(scratch.arena, "%.*s%s\n", STR_ARG(command), c->argv.items[i]);
    command = str_fmt(scratch.arena, "%.*s%s\n%s", STR_ARG(command),
                      c->init_options ? c->init_options : "", c->settings ? c->settings : "");
    const char *folder = path ? folder_of(mgr, path) : NULL;
    LspServer *s = NULL;
    for (usize i = 0; folder && i < mgr->servers.len && !s; i++) {
        LspServer *t = mgr->servers.items[i];
        if (!t->root && t->folders_ok && t->state == SERVER_READY &&
            str_eq(str_from_cstr(t->command), command))
            s = t;
    }
    for (usize i = 0; i < mgr->servers.len && !s; i++) {
        LspServer *t = mgr->servers.items[i];
        bool same_root = folder ? t->root && !strcmp(t->root, folder) : !t->root;
        if (same_root && str_eq(str_from_cstr(t->command), command)) s = t;
    }
    if (!s && (c->recipe || process_find(scratch.arena, c->argv.items[0]))) {
        s = calloc(1, sizeof *s);
        ASSERT(s);
        s->mgr = mgr;
        s->root = folder ? dup_cstr(folder) : NULL;
        s->command = dup_str(command);
        s->recipe = c->recipe;
        s->runs_code = c->runs_code;
        for (usize i = 0; i < c->argv.len; i++) array_push(&s->argv, dup_cstr(c->argv.items[i]));
        const char *slash = strrchr(s->argv.items[0], '/');
        s->name = dup_cstr(slash ? slash + 1 : s->argv.items[0]);
        s->init_options = c->init_options ? dup_cstr(c->init_options) : NULL;
        s->settings = c->settings ? dup_cstr(c->settings) : NULL;
        array_push(&mgr->servers, s);
    }
    scratch_end(scratch);
    return s;
}

bool lsp_configure(LspManager *mgr, const JsonValue *config) {
    char *text = value_text(config);
    bool same = mgr->configs.len && (text && mgr->config_text ? !strcmp(text, mgr->config_text)
                                                              : text == mgr->config_text);
    if (same) {
        free(text);
        return false;
    }
    free(mgr->config_text);
    mgr->config_text = text;
    free_configs(mgr);
    for (usize i = 0; i < ARRAY_LEN(k_default_servers); i++) {
        if (!install_knows(k_default_servers[i].recipe)) continue;
        ServerConfig c = {.language = dup_cstr(k_default_servers[i].language), .enabled = true};
        c.recipe = k_default_servers[i].recipe;
        c.runs_code = k_default_servers[i].runs_code;
        array_push(&c.argv, dup_cstr(c.recipe));
        if (k_default_servers[i].settings) c.settings = dup_cstr(k_default_servers[i].settings);
        if (k_default_servers[i].init_options)
            c.init_options = dup_cstr(k_default_servers[i].init_options);
        array_push(&mgr->configs, c);
    }
    for (u32 i = 0; config && config->type == JSON_OBJECT && i < config->member_count; i++) {
        const JsonValue *v = config->members[i].value;
        ServerConfig *c = config_for(mgr, config->members[i].key);
        if (!c) {
            ServerConfig fresh = {.language = dup_str(config->members[i].key),
                                  .enabled = true,
                                  .runs_code = true}; // unknown: assume so
            array_push(&mgr->configs, fresh);
            c = &array_last(&mgr->configs);
        }
        c->enabled = json_bool(json_get(v, "enabled"), true);
        const JsonValue *command = json_get(v, "command");
        if (command && command->type == JSON_ARRAY) {
            c->recipe = NULL;
            free_strings(&c->argv);
            for (u32 k = 0; k < command->item_count; k++)
                array_push(&c->argv, dup_str(json_str(command->items[k], S(""))));
        }
        if (json_get(v, "initialization_options")) {
            free(c->init_options);
            c->init_options = value_text(json_get(v, "initialization_options"));
        }
        if (json_get(v, "settings")) {
            free(c->settings);
            c->settings = value_text(json_get(v, "settings"));
        }
        // More servers for the language, each with the features it is asked first for.
        const JsonValue *more = json_get(v, "additional_servers");
        Str language = config->members[i].key;
        for (u32 k = 0; more && more->type == JSON_ARRAY && k < more->item_count && k < 8; k++) {
            const JsonValue *e = more->items[k];
            const JsonValue *cmd = json_get(e, "command");
            if (!cmd || cmd->type != JSON_ARRAY || !cmd->item_count) continue;
            ServerConfig x = {.language = dup_str(language),
                              .extra = true,
                              .enabled = json_bool(json_get(e, "enabled"), true),
                              .runs_code = true};
            for (u32 a = 0; a < cmd->item_count; a++)
                array_push(&x.argv, dup_str(json_str(cmd->items[a], S(""))));
            if (json_get(e, "initialization_options"))
                x.init_options = value_text(json_get(e, "initialization_options"));
            if (json_get(e, "settings")) x.settings = value_text(json_get(e, "settings"));
            const JsonValue *features = json_get(e, "features");
            for (u32 a = 0; features && features->type == JSON_ARRAY && a < features->item_count;
                 a++)
                x.features |= feature_bit(json_str(features->items[a], S("")), false);
            array_push(&mgr->configs, x);
            c = config_for(mgr, language); // the array may have moved
        }
    }
    return true;
}

void lsp_restart(LspManager *mgr) {
    for (usize i = 0; i < mgr->servers.len; i++) {
        LspServer *s = mgr->servers.items[i];
        if (s->process) shutdown_server(s);
        install_free(s->installer); // look again: it may have been installed since
        s->installer = NULL;
        s->why[0] = 0;
        s->state = SERVER_DOWN;
        s->crashes = 0;
        s->restart_ns = 0;
    }
    mgr->changed = true;
}

static LspDoc *doc_new(LspManager *mgr, LspServer *s, Str language, const char *path, Buffer *buf) {
    LspDoc *doc = calloc(1, sizeof *doc);
    ASSERT(doc);
    doc->server = s;
    doc->path = dup_cstr(path);
    doc->language = dup_str(language);
    doc->buf = buf;
    array_push(&mgr->docs, doc);
    doc_send_open(doc);
    return doc;
}

LspDoc *lsp_doc_open(LspManager *mgr, Str language, const char *path, Buffer *buf) {
    LspServer *s = server_with(mgr, config_for(mgr, language), path);
    if (!s || find_doc(mgr, str_from_cstr(path))) return NULL;
    LspDoc *doc = doc_new(mgr, s, language, path, buf);
    // The language's additional servers each get the file too.
    for (usize i = 0; i < mgr->configs.len; i++) {
        const ServerConfig *c = &mgr->configs.items[i];
        if (!c->extra || !str_eq(str_from_cstr(c->language), language)) continue;
        LspServer *t = server_with(mgr, c, path);
        if (!t || t == s) continue;
        LspDoc *e = doc_new(mgr, t, language, path, buf);
        e->primary = doc;
        e->features = c->features;
        array_push(&doc->extras, e);
    }
    return doc;
}

void lsp_doc_close(LspDoc *doc) {
    if (!doc) return;
    // The file's other servers first: they share its buffer.
    for (usize i = 0; i < doc->extras.len; i++) lsp_doc_close(doc->extras.items[i]);
    array_free(&doc->extras);
    LspServer *s = doc->server;
    LspManager *mgr = s->mgr;
    for (usize i = s->pending.len; i-- > 0;) {
        if (s->pending.items[i].doc != doc) continue;
        pending_free(&s->pending.items[i]);
        array_remove(&s->pending, i);
    }
    if (doc->open) {
        doc_flush(doc);
        Message m;
        message_begin(&m, "textDocument/didClose", 0);
        json_begin_object(&m.w);
        begin_text_document(&m.w, doc);
        json_end_object(&m.w);
        json_end_object(&m.w);
        message_send(s, &m);
    }
    // What is still reported about the file is kept by row and column.
    FileDiagnostics *f = find_file(mgr, s, str_from_cstr(doc->path));
    for (u32 i = 0; f && i < f->count; i++) f->items[i].anchored = false;
    for (usize i = 0; i < mgr->docs.len; i++) {
        if (mgr->docs.items[i] != doc) continue;
        array_remove(&mgr->docs, i);
        break;
    }
    drop_history(doc);
    free(doc->path);
    free(doc->language);
    free(doc);
}

void lsp_doc_saved(LspDoc *doc) {
    if (!doc || !doc->open) return;
    doc_flush(doc);
    Message m;
    message_begin(&m, "textDocument/didSave", 0);
    json_begin_object(&m.w);
    begin_text_document(&m.w, doc);
    json_end_object(&m.w);
    json_end_object(&m.w);
    message_send(doc->server, &m);
}

bool lsp_doc_ready(const LspDoc *doc) {
    return doc && doc->open && doc->server->state == SERVER_READY;
}

bool lsp_starting(const LspManager *mgr) {
    for (usize i = 0; i < mgr->docs.len; i++) {
        const LspServer *s = mgr->docs.items[i]->server;
        if (s->state == SERVER_STARTING) return true;
        if (s->state == SERVER_DOWN && !(s->runs_code && !mgr->trusted) &&
            os_now_ns() >= s->restart_ns)
            return true;
    }
    return false;
}

static const char *server_doing(const LspServer *s) {
    return s->state == SERVER_FAILED          ? (s->why[0] ? s->why : "stopped")
           : s->state == SERVER_FINDING       ? s->why
           : s->runs_code && !s->mgr->trusted ? "waiting for trust"
           : s->state != SERVER_READY         ? "starting"
                                              : s->progress;
}

u32 lsp_servers(const LspManager *mgr, Arena *arena, LspServerInfo **out) {
    *out = arena_alloc_n(arena, LspServerInfo, MAX(mgr->servers.len, 1));
    for (usize i = 0; i < mgr->servers.len; i++) {
        const LspServer *s = mgr->servers.items[i];
        (*out)[i] = (LspServerInfo){str_from_cstr(s->name), str_from_cstr(server_doing(s)),
                                    s->state == SERVER_READY, s->state == SERVER_FAILED};
    }
    return (u32)mgr->servers.len;
}

Str lsp_doc_status(const LspDoc *doc, Arena *arena) {
    if (!doc) return S("");
    const LspServer *s = doc->server;
    const char *what = server_doing(s);
    // "pyright + ruff: indexing"
    Str names = str_from_cstr(s->name);
    for (usize i = 0; i < doc->extras.len; i++)
        names = str_fmt(arena, "%.*s + %s", STR_ARG(names), doc->extras.items[i]->server->name);
    return str_fmt(arena, "%.*s%s%s", STR_ARG(names), *what ? ": " : "", what);
}

const JsonValue *lsp_doc_capabilities(const LspDoc *doc) {
    return doc ? doc->server->caps : NULL;
}
bool lsp_doc_utf8(const LspDoc *doc) {
    return !doc || doc->server->utf8;
}

// Through the server that would answer: any server of the file that offers it.
bool lsp_doc_can(const LspDoc *doc, const char *capability) {
    if (!lsp_doc_ready(doc)) return false;
    return server_can(route((LspDoc *)doc, capability), capability);
}

bool lsp_doc_trigger(const LspDoc *doc, const char *provider, char c) {
    if (!lsp_doc_ready(doc)) return false;
    doc = route((LspDoc *)doc, provider);
    if (!server_can(doc, provider)) return false;
    const JsonValue *list = json_get(json_get(doc->server->caps, provider), "triggerCharacters");
    for (u32 i = 0; list && i < list->item_count; i++)
        if (str_eq(json_str(list->items[i], S("")), (Str){&c, 1})) return true;
    return false;
}

// --- the files of the project ------------------------------------------------------

static bool watched(const LspServer *s, Str path, LspFileChangeKind kind) {
    for (usize i = 0; i < s->watchers.len; i++) {
        const Watcher *w = &s->watchers.items[i];
        if (!(w->kinds & (1u << (kind - 1)))) continue;
        Str base = str_from_cstr(w->base), p = path;
        if (base.len) {
            if (!str_starts_with(path, base) || path.len <= base.len) continue;
            p = str_sub(path, base.len + (path.ptr[base.len] == '/'), path.len);
        }
        if (lsp_glob_match(str_from_cstr(w->glob), p)) return true;
        // A pattern written from the project's folder, not from the root of the disk.
        Str root = str_from_cstr(s->mgr->root);
        if (!base.len && str_starts_with(path, root) && path.len > root.len + 1 &&
            path.ptr[root.len] == '/' &&
            lsp_glob_match(str_from_cstr(w->glob), str_sub(path, root.len + 1, path.len)))
            return true;
    }
    return false;
}

static bool in_git_folder(Str path) {
    return str_find(path, S("/.git/")) != STR_NPOS || str_ends_with(path, S("/.git"));
}

void lsp_files_changed(LspManager *mgr, const LspFileChange *changes, u32 count) {
    for (usize i = 0; mgr && i < mgr->servers.len; i++) {
        LspServer *s = mgr->servers.items[i];
        if (s->state != SERVER_READY || !s->watchers.len) continue;
        Message m;
        message_begin(&m, "workspace/didChangeWatchedFiles", 0);
        json_begin_object(&m.w);
        json_key(&m.w, "changes");
        json_begin_array(&m.w);
        u32 sent = 0;
        for (u32 k = 0; k < count; k++) {
            if (in_git_folder(changes[k].path) || changes[k].kind < LSP_FILE_CREATED ||
                changes[k].kind > LSP_FILE_DELETED || !watched(s, changes[k].path, changes[k].kind))
                continue;
            ArenaMark scratch = scratch_begin(NULL);
            json_begin_object(&m.w);
            json_key(&m.w, "uri");
            json_write_str(&m.w, lsp_path_to_uri(scratch.arena, changes[k].path));
            json_key(&m.w, "type");
            json_write_int(&m.w, changes[k].kind);
            json_end_object(&m.w);
            scratch_end(scratch);
            sent++;
        }
        json_end_array(&m.w);
        json_end_object(&m.w);
        if (sent)
            message_send(s, &m);
        else
            array_free(&m.body);
    }
}

// Whether a server's filters for a file operation take this path (workspace.fileOperations).
static bool operation_wanted(const LspServer *s, const char *operation, Str path, bool folder) {
    const JsonValue *op = json_get(json_path(s->caps, "workspace.fileOperations"), operation);
    const JsonValue *filters = json_get(op, "filters");
    if (!op || !filters || filters->type != JSON_ARRAY) return false;
    for (u32 i = 0; i < filters->item_count; i++) {
        const JsonValue *f = filters->items[i];
        Str scheme = json_str(json_get(f, "scheme"), S("file"));
        const JsonValue *pattern = json_get(f, "pattern");
        Str glob = json_str(json_get(pattern, "glob"), S(""));
        Str matches = json_str(json_get(pattern, "matches"), S(""));
        if (!str_eq(scheme, S("file")) || !glob.len) continue;
        if ((str_eq(matches, S("file")) && folder) || (str_eq(matches, S("folder")) && !folder))
            continue;
        if (lsp_glob_match(glob, path)) return true;
        Str root = str_from_cstr(s->mgr->root);
        if (str_starts_with(path, root) && path.len > root.len + 1 && path.ptr[root.len] == '/' &&
            lsp_glob_match(glob, str_sub(path, root.len + 1, path.len)))
            return true;
    }
    return false;
}

static void write_rename(JsonWriter *w, Str from, Str to) {
    ArenaMark scratch = scratch_begin(NULL);
    json_begin_object(w);
    json_key(w, "files");
    json_begin_array(w);
    json_begin_object(w);
    json_key(w, "oldUri");
    json_write_str(w, lsp_path_to_uri(scratch.arena, from));
    json_key(w, "newUri");
    json_write_str(w, lsp_path_to_uri(scratch.arena, to));
    json_end_object(w);
    json_end_array(w);
    json_end_object(w);
    scratch_end(scratch);
}

u32 lsp_will_rename_files(LspManager *mgr, Str from, Str to, bool folder, LspCallback fn,
                          void *user, u64 tag) {
    u32 sent = 0;
    for (usize i = 0; mgr && i < mgr->servers.len; i++) {
        LspServer *s = mgr->servers.items[i];
        if (s->state != SERVER_READY || !operation_wanted(s, "willRename", from, folder)) continue;
        LspDoc *doc = NULL;
        for (usize k = 0; k < mgr->docs.len && !doc; k++)
            if (mgr->docs.items[k]->server == s && mgr->docs.items[k]->open)
                doc = mgr->docs.items[k];
        if (!doc) continue;
        Message m;
        u64 id;
        if (!request_begin(doc, "workspace/willRenameFiles", &m, &id)) continue;
        write_rename(&m.w, from, to);
        request_end(doc, "workspace/willRenameFiles", &m, id, fn, user, tag);
        sent++;
    }
    return sent;
}

void lsp_did_rename_files(LspManager *mgr, Str from, Str to, bool folder) {
    for (usize i = 0; mgr && i < mgr->servers.len; i++) {
        LspServer *s = mgr->servers.items[i];
        if (s->state != SERVER_READY || !operation_wanted(s, "didRename", from, folder)) continue;
        Message m;
        message_begin(&m, "workspace/didRenameFiles", 0);
        write_rename(&m.w, from, to);
        message_send(s, &m);
    }
}

bool lsp_doc_on_type_trigger(const LspDoc *doc, char c) {
    if (!lsp_doc_ready(doc)) return false;
    doc = route((LspDoc *)doc, "documentOnTypeFormattingProvider");
    if (!server_can(doc, "documentOnTypeFormattingProvider")) return false;
    const JsonValue *p = json_get(doc->server->caps, "documentOnTypeFormattingProvider");
    if (str_eq(json_str(json_get(p, "firstTriggerCharacter"), S("")), (Str){&c, 1})) return true;
    const JsonValue *more = json_get(p, "moreTriggerCharacter");
    for (u32 i = 0; more && more->type == JSON_ARRAY && i < more->item_count; i++)
        if (str_eq(json_str(more->items[i], S("")), (Str){&c, 1})) return true;
    return false;
}

// --- folders added to the project ------------------------------------------------------

static bool has_folder(const Strings *list, const char *path) {
    for (usize i = 0; i < list->len; i++)
        if (!strcmp(list->items[i], path)) return true;
    return false;
}

void lsp_set_folders(LspManager *mgr, const char *const *folders, u32 count) {
    Strings now = {0};
    for (u32 i = 0; i < count; i++)
        if (folders[i] && folders[i][0] == '/' && !has_folder(&now, folders[i]))
            array_push(&now, dup_cstr(folders[i]));
    // The project's servers that take folders hear what changed; the others kept theirs, and
    // files of a new folder get an instance of their own.
    for (usize k = 0; k < mgr->servers.len; k++) {
        LspServer *s = mgr->servers.items[k];
        if (s->root || !s->folders_ok || s->state != SERVER_READY) continue;
        Message m;
        message_begin(&m, "workspace/didChangeWorkspaceFolders", 0);
        json_begin_object(&m.w);
        json_key(&m.w, "event");
        json_begin_object(&m.w);
        u32 changes = 0;
        for (int added = 1; added >= 0; added--) {
            json_key(&m.w, added ? "added" : "removed");
            json_begin_array(&m.w);
            const Strings *from = added ? &now : &mgr->folders,
                          *other = added ? &mgr->folders : &now;
            for (usize i = 0; i < from->len; i++)
                if (!has_folder(other, from->items[i])) {
                    write_folder(&m.w, from->items[i]);
                    changes++;
                }
            json_end_array(&m.w);
        }
        json_end_object(&m.w);
        json_end_object(&m.w);
        if (changes)
            message_send(s, &m);
        else
            array_free(&m.body);
    }
    free_strings(&mgr->folders);
    mgr->folders = now;
}

LspDoc *lsp_doc_primary(LspDoc *doc) {
    return doc && doc->primary ? doc->primary : doc;
}
