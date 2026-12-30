// language/lsp: the Language Server Protocol client.
//
//   LspManager  starts one server per command, restarts it when it crashes,
//               and keeps the diagnostics of every file
//   LspDoc      one open file, kept in step with its buffer
//
// Headless, and driven from the main thread: lsp_poll sends what changed and
// runs the callbacks of the replies that arrived. Offsets given to requests
// and taken from replies are byte offsets; the protocol's row and column
// positions stay inside this module and LspPos.
#ifndef WYE_LSP_H
#define WYE_LSP_H

#include "base/arena.h"
#include "base/base.h"
#include "base/json.h"
#include "base/pool.h"
#include "base/str.h"
#include "text/buffer.h"

typedef struct LspManager LspManager;
typedef struct LspDoc LspDoc;

// A protocol position. col counts bytes or UTF-16 units, as the server chose.
typedef struct LspPos {
    u32 row, col;
    bool utf8;
} LspPos;

u32 lsp_pos_offset(const Rope *text, LspPos pos);

typedef struct LspTextEdit {
    LspPos start, end;
    Str text; // '\n' line endings
} LspTextEdit;

typedef struct LspFileEdit {
    Str path;
    i64 version; // of the document the edit was made for; -1 when not given
    LspTextEdit *edits;
    u32 count;
} LspFileEdit;

// A file created, renamed or deleted by a workspace edit (documentChanges' resource
// operations). Paths are absolute.
typedef enum LspFileOpKind {
    LSP_OP_CREATE = 1,
    LSP_OP_RENAME,
    LSP_OP_DELETE,
} LspFileOpKind;
typedef struct LspFileOp {
    LspFileOpKind kind;
    Str path, to;           // to: a rename's new name
    bool overwrite;         // create, rename: replace what is there
    bool ignore_if_exists;  // create, rename: leave what is there, and skip the step
    bool recursive;         // delete: a folder with what it holds
    bool ignore_if_missing; // delete: nothing there is not a failure
} LspFileOp;

// One step of a workspace edit, in the order the server gave: the text edits of files[index],
// or ops[index]. The text edits of one file are gathered at the first step that names it.
typedef struct LspEditStep {
    bool is_op;
    u32 index;
} LspEditStep;

typedef struct LspWorkspaceEdit {
    LspFileEdit *files; // one entry per file
    u32 count;
    LspFileOp *ops;
    u32 op_count;
    LspEditStep *steps; // every entry of files and ops, once, in order
    u32 step_count;
} LspWorkspaceEdit;

typedef struct LspHost {
    void *user;
    // From another thread: something arrived, call lsp_poll.
    void (*wake)(void *user);
    // A message for the person, from or about a server.
    void (*message)(void *user, Str text);
    // A server asks for an edit (the effect of a code action's command).
    bool (*apply_edit)(void *user, const LspWorkspaceEdit *edit);
} LspHost;

// log_dir (may be NULL) gets each server's stderr. Large messages are parsed
// on the pool when there is one.
LspManager *lsp_new(LspHost host, const char *root, const char *log_dir, ThreadPool *pool);
void lsp_free(LspManager *mgr);
// Replaces the configuration: the built-in servers, overridden by
//   { "c": { "command": ["clangd", "--log=error"], "enabled": true,
//            "initialization_options": {}, "settings": {},
//            "additional_servers": [ { "command": ["ruff", "server"],
//                                      "features": ["formatting", "code_actions"],
//                                      "settings": {}, "initialization_options": {} } ] } }
// A file then has a document on each server of its language. Its problems are those of every
// server. A request goes to an additional server that names its feature, else to the
// language's own server if it offers it, else to an additional server without "features" that
// does: lsp_doc_can and the requests follow the same choice, and a reply's `doc` is the
// document of the server that answered (lsp_doc_primary gives the file's own).
// `config` may be NULL. True when it changed: documents must then be closed
// and opened again to reach their new servers, and lsp_restart called.
bool lsp_configure(LspManager *mgr, const JsonValue *config);
void lsp_restart(LspManager *mgr);
// The folders added to the project (absolute). The project's servers that take workspace
// folders are told of the change; files in a folder go to such a server, or else to an
// instance of their server started in that folder.
void lsp_set_folders(LspManager *mgr, const char *const *folders, u32 count);
// Where the servers Wye downloads by itself are kept, and whether it may
// download any (see language/install.h). Without a folder, only servers found
// in PATH are used.
void lsp_set_downloads(LspManager *mgr, const char *data_dir, bool allowed);
// Servers that run a project's own code (build scripts, mix.exs) only start in
// a trusted project. A new manager trusts its project.
void lsp_set_trusted(LspManager *mgr, bool trusted);
// The name of a server waiting for that, or NULL.
const char *lsp_wants_trust(const LspManager *mgr);
// The project's Python interpreter (NULL or "" for none): what a server gets as
// "python.pythonPath" when it asks for its configuration and the person's own "settings" do
// not say. Servers that asked before are told that their configuration changed.
void lsp_set_python(LspManager *mgr, const char *python);
// Once per loop. True when something worth a redraw happened.
bool lsp_poll(LspManager *mgr);

// Starts following a buffer. NULL when no server is configured for the
// language.
LspDoc *lsp_doc_open(LspManager *mgr, Str language, const char *path, Buffer *buf);
void lsp_doc_close(LspDoc *doc);
// The file's own document of one of its servers' documents: what the editor holds.
LspDoc *lsp_doc_primary(LspDoc *doc);
void lsp_doc_saved(LspDoc *doc);
// The server has the document and answers requests.
bool lsp_doc_ready(const LspDoc *doc);
// Whether a server a document waits for is on its way: started and not yet initialized, or
// due to start at the next poll. A server waiting for trust, for a download or for the delay
// after a crash is not.
bool lsp_starting(const LspManager *mgr);
// "clangd", "clangd: starting", "clangd: indexing 40%",
// "clangd: downloading 12%", "clangd: stopped".
Str lsp_doc_status(const LspDoc *doc, Arena *arena);
// Whether the server offers something: "hoverProvider", "renameProvider.prepareProvider".
bool lsp_doc_can(const LspDoc *doc, const char *capability);
// Whether typing c asks for completion or signature help (by provider name).
bool lsp_doc_trigger(const LspDoc *doc, const char *provider, char c);
bool lsp_doc_utf8(const LspDoc *doc);
// Whether typing c asks for on-type formatting (documentOnTypeFormattingProvider).
bool lsp_doc_on_type_trigger(const LspDoc *doc, char c);

// --- diagnostics ---

typedef enum LspSeverity { LSP_ERROR = 1, LSP_WARNING, LSP_INFO, LSP_HINT } LspSeverity;

typedef struct LspDiagnostic {
    u32 start, end;
    LspSeverity severity;
    Str message;
} LspDiagnostic;

// Diagnostics of an open document, where its text is now, in text order.
u32 lsp_diagnostics(const LspDoc *doc, Arena *arena, LspDiagnostic **out);
void lsp_diagnostic_counts(const LspDoc *doc, u32 *errors, u32 *warnings);

// Of the whole project, open files or not.
void lsp_problem_counts(const LspManager *mgr, u32 *errors, u32 *warnings);

typedef struct LspServerInfo {
    Str name;
    Str what; // what it is doing, or why it failed; empty when it is idle
    bool ready, failed;
} LspServerInfo;
// The servers of the files opened so far.
u32 lsp_servers(const LspManager *mgr, Arena *arena, LspServerInfo **out);

typedef struct LspProblem {
    Str path; // absolute
    LspPos pos;
    LspSeverity severity;
    Str message;
} LspProblem;
// Every diagnostic the servers have reported, open files or not.
u32 lsp_problems(const LspManager *mgr, Arena *arena, LspProblem **out);

// --- requests ---

typedef struct LspReply {
    LspDoc *doc;
    const JsonValue *result; // NULL for an error or a null result
    Str error;               // empty when the request succeeded
    BufferSnapshot at;       // the document when the request was sent
    bool doc_unchanged;      // its text is still that
    bool all_unchanged;      // and so is the text of every other open document
    Arena *arena;            // holds result: see lsp_reply_keep
} LspReply;

typedef void (*LspCallback)(void *user, u64 tag, LspReply *reply);
// Takes over the memory of the result, so it outlives the callback.
Arena *lsp_reply_keep(LspReply *reply);

// An extra member of the request's parameters, its value already encoded.
typedef struct LspExtra {
    const char *key;
    Str json;
} LspExtra;

// Requests return an id, or 0 when the server cannot take them now. The
// callback runs exactly once, unless the request is cancelled or the document
// is closed first. Callbacks must not close documents.
u64 lsp_request_doc(LspDoc *doc, const char *method, LspExtra extra, LspCallback fn, void *user,
                    u64 tag);
u64 lsp_request_at(LspDoc *doc, const char *method, u32 offset, LspExtra extra, LspCallback fn,
                   void *user, u64 tag);
u64 lsp_request_range(LspDoc *doc, const char *method, u32 start, u32 end, LspExtra extra,
                      LspCallback fn, void *user, u64 tag);
// How many servers of one file lsp_request_all_at is asked to reach, by those who keep the ids.
#define LSP_ASK_MAX 4

// The same request to every server of the file that offers what the method needs: the
// language's own and its additional servers, but for one whose "features" do not name it.
// What several servers know about one place (completions, hover) is theirs to give together.
// Returns how many requests were sent, at most `cap`, with their ids in `ids`; each reply's
// doc is its server's document and its tag is tag + k, k counting the requests sent from 0.
u32 lsp_request_all_at(LspDoc *doc, const char *method, u32 offset, LspExtra extra, LspCallback fn,
                       void *user, u64 tag, u64 *ids, u32 cap);
// With a value taken from an earlier reply as parameters (".../resolve").
u64 lsp_request_value(LspDoc *doc, const char *method, const JsonValue *params, LspCallback fn,
                      void *user, u64 tag);
// textDocument/onTypeFormatting: the character just typed before offset, and the
// FormattingOptions as JSON.
u64 lsp_request_on_type(LspDoc *doc, u32 offset, char ch, Str options, LspCallback fn, void *user,
                        u64 tag);
// Code actions for a range, from every server of the file that offers them, each with the
// diagnostics it reported that the range touches. Returns how many requests were sent. Each
// reply's doc is its server's document, and its tag is tag + k, k the server's place: 0 for
// the file's own server, then its additional servers in order (fewer than 256).
u32 lsp_request_code_actions(LspDoc *doc, u32 start, u32 end, LspCallback fn, void *user, u64 tag);
// The same as lsp_request_value, to this document's own server rather than to the one that
// would answer for the method: a code action goes back to the server that offered it.
u64 lsp_request_to(LspDoc *doc, const char *method, const JsonValue *params, LspCallback fn,
                   void *user, u64 tag);
// The name of the server behind a document ("ruff").
const char *lsp_doc_server_name(const LspDoc *doc);
void lsp_cancel(LspDoc *doc, u64 id);

// --- the files of the project ---

typedef enum LspFileChangeKind {
    LSP_FILE_CREATED = 1,
    LSP_FILE_CHANGED = 2,
    LSP_FILE_DELETED = 3,
} LspFileChangeKind;
typedef struct LspFileChange {
    Str path; // absolute
    LspFileChangeKind kind;
} LspFileChange;
// Tells the servers that asked to watch files (workspace/didChangeWatchedFiles, registered
// with client/registerCapability) about the changes that match their patterns. Changes inside
// a .git folder are never sent.
void lsp_files_changed(LspManager *mgr, const LspFileChange *changes, u32 count);
// Asks the servers that take part in renames (workspace.fileOperations.willRename) for the
// edits a rename needs, such as imports: one request per server whose filters match, sent
// through an open document of that server. Returns how many were sent; each reply comes to fn
// with a WorkspaceEdit, or none.
u32 lsp_will_rename_files(LspManager *mgr, Str from, Str to, bool folder, LspCallback fn,
                          void *user, u64 tag);
// Once the rename is made: workspace/didRenameFiles, to the servers that want it.
void lsp_did_rename_files(LspManager *mgr, Str from, Str to, bool folder);

// --- reading replies (lsp_parse.c) ---
// Strings point into the reply or the arena.

typedef struct LspLocation {
    Str path;
    LspPos start, end;
} LspLocation;
u32 lsp_parse_locations(const LspDoc *doc, const JsonValue *v, Arena *arena, LspLocation **out);

typedef struct LspCompletionItem {
    Str label, detail, filter, sort, insert;
    Str documentation;
    bool doc_markdown; // the documentation is Markdown, to be laid out as such
    u32 kind;
    bool snippet, has_range, deprecated;
    u32 start, end;              // what to replace, in the snapshot of the request
    const JsonValue *additional; // additionalTextEdits, or NULL
    const JsonValue *raw;        // for completionItem/resolve
    LspDoc *doc;                 // the document of the server that gave it; NULL for none
} LspCompletionItem;
u32 lsp_parse_completion(const LspReply *reply, Arena *arena, LspCompletionItem **out,
                         bool *incomplete);
// Plain text of a hover or a documentation field (strings, marked strings, markup).
Str lsp_parse_markup(const JsonValue *v, Arena *arena);
// The same as the server wrote it: *markdown says whether it is Markdown
// (code fences kept) or plain text.
Str lsp_parse_markup_rich(const JsonValue *v, Arena *arena, bool *markdown);

typedef struct LspSignature {
    Str label, documentation;
    u32 param_start, param_end; // the active parameter, in label; equal when none
    u32 index, count;           // which overload this is
} LspSignature;
bool lsp_parse_signature(const JsonValue *v, Arena *arena, LspSignature *out);

typedef struct LspSymbol {
    Str name, detail;
    LspPos pos;
    u32 depth;
} LspSymbol;
u32 lsp_parse_symbols(const LspDoc *doc, const JsonValue *v, Arena *arena, LspSymbol **out);

typedef struct LspHint {
    u32 offset; // in the snapshot of the request
    Str text;
} LspHint;
u32 lsp_parse_hints(const LspReply *reply, Arena *arena, LspHint **out);

typedef struct LspToken {
    u32 start, end; // in the snapshot of the request
    u8 style;       // SyntaxStyle
} LspToken;
u32 lsp_parse_tokens(const LspReply *reply, Arena *arena, LspToken **out);
// Paints tokens (sorted by start) over the grammar's styles of [start, end), except where
// the grammar found a keyword: syntax the server knows less of than the grammar does, such
// as a macro racket-langserver calls a variable.
void lsp_paint_tokens(const LspToken *tokens, u32 count, u32 start, u32 end, u8 *styles);

bool lsp_parse_workspace_edit(const JsonValue *v, bool utf8, Arena *arena, LspWorkspaceEdit *out);

// What is at a path on disk, for lsp_plan_workspace_edit.
typedef struct LspPathState {
    bool exists, is_dir;
} LspPathState;
typedef LspPathState (*LspDiskFn)(void *user, Str path);

// How the steps of a workspace edit play out, checked before any is made.
typedef struct LspEditPlan {
    bool *skip;  // per step: an operation left out by its ignoreIfExists or ignoreIfNotExists
    Str *origin; // per file: the path on disk whose text the file has when its edits come
                 // (moved by earlier renames), or empty for a file the edit creates
} LspEditPlan;
// Plays the steps in order over what `disk` says is there: a file created where one exists
// without overwrite, a rename of nothing or onto something, a deletion of nothing or of a
// folder without recursive, text edits for a file that is not there at that point: false,
// with the reason in *error.
bool lsp_plan_workspace_edit(const LspWorkspaceEdit *we, LspDiskFn disk, void *user, Arena *arena,
                             LspEditPlan *out, Str *error);
// A TextEdit[]; false when it is malformed.
bool lsp_parse_text_edits(const JsonValue *v, bool utf8, Arena *arena, LspTextEdit **out,
                          u32 *count);
// Turns edits into replacements for `text`, sorted by position. False when
// they overlap or are malformed.
bool lsp_resolve_edits(const Rope *text, const LspTextEdit *edits, u32 count, Arena *arena,
                       Replacement **out);

// textDocument/documentHighlight, selectionRange: ranges of the snapshot of the request.
// kind is 1 text, 2 read, 3 write (0 when the server did not say).
typedef struct LspRange {
    u32 start, end;
    u8 kind;
} LspRange;
u32 lsp_parse_highlights(const LspReply *reply, Arena *arena, LspRange **out);
// The ranges around the position asked for, the innermost first, each holding the one before.
u32 lsp_parse_selection_ranges(const LspReply *reply, Arena *arena, LspRange **out);

// textDocument/codeLens: a title and a command above a line, or none until resolved.
typedef struct LspLens {
    u32 offset; // its range's start, in the snapshot of the request
    Str title;  // empty when the lens still has to be resolved
    Str command;
    const JsonValue *arguments; // NULL for none
    const JsonValue *raw;       // for codeLens/resolve
} LspLens;
u32 lsp_parse_lenses(const LspReply *reply, Arena *arena, LspLens **out);

// textDocument/documentLink.
typedef struct LspLink {
    u32 start, end; // in the snapshot of the request
    Str target;     // a URI; empty when the link still has to be resolved
    Str tooltip;
    const JsonValue *raw; // for documentLink/resolve
} LspLink;
u32 lsp_parse_links(const LspReply *reply, Arena *arena, LspLink **out);

// textDocument/documentColor: the colors written in the text, each channel from 0 to 1.
typedef struct LspColor {
    u32 start, end; // in the snapshot of the request
    f32 red, green, blue, alpha;
} LspColor;
// In the order of the text. Ranges that are empty or overlap an earlier one are left out.
u32 lsp_parse_colors(const LspReply *reply, Arena *arena, LspColor **out);

// textDocument/linkedEditingRange: the ranges that hold one text, such as the two names of a
// tag, in the order of the text. Fewer than two, or ranges that overlap or differ in length,
// are none.
u32 lsp_parse_linked_ranges(const LspReply *reply, Arena *arena, LspRange **out);

// textDocument/inlineCompletion: text offered at the cursor, to show before it is taken.
typedef struct LspInlineCompletion {
    Str text;       // what replaces the range; a snippet's text as the server wrote it
    bool has_range; // false: it is inserted at the position asked about
    u32 start, end; // in the snapshot of the request
} LspInlineCompletion;
// Items without text are left out.
u32 lsp_parse_inline_completions(const LspReply *reply, Arena *arena, LspInlineCompletion **out);

// textDocument/foldingRange: rows, the first one staying visible.
typedef struct LspFold {
    u32 start_row, end_row;
} LspFold;
// Ranges of fewer than two rows, or whose end is before their start, are left out.
u32 lsp_parse_folds(const JsonValue *v, Arena *arena, LspFold **out);

// textDocument/prepareRename: the range of the name and what to start the new name with. False
// when the server says the place cannot be renamed. default_behavior: the server leaves the
// name to the client (the word at the cursor).
typedef struct LspPrepared {
    u32 start, end; // in the snapshot of the request
    Str placeholder;
    bool default_behavior;
} LspPrepared;
bool lsp_parse_prepare_rename(const LspReply *reply, Arena *arena, LspPrepared *out);

// callHierarchy and typeHierarchy items, from prepare, or from the "from" or "to" member of
// the calls (key: "from" for incomingCalls, "to" for outgoingCalls, NULL for a list of items).
typedef struct LspHierarchyItem {
    Str name, detail, path;
    LspPos start; // of its selectionRange: where its name is
    const JsonValue *raw;
} LspHierarchyItem;
u32 lsp_parse_hierarchy(const LspDoc *doc, const JsonValue *v, const char *key, Arena *arena,
                        LspHierarchyItem **out);

// The glob patterns of the protocol: * and ? within a name, ** across folders, {a,b}
// alternatives and [a-z] classes ([!a] for the others).
bool lsp_glob_match(Str glob, Str path);

// The languageId a server is told for a file of a Wye language: most are the same name,
// some go by another in the protocol ("bash" is "shellscript", a .tfvars file is
// "terraform-vars").
const char *lsp_language_id(const char *language, const char *path);

Str lsp_path_to_uri(Arena *arena, Str path);
// Empty for anything but a file:// URI.
Str lsp_uri_to_path(Arena *arena, Str uri);
bool lsp_parse_pos(const JsonValue *v, bool utf8, LspPos *out);

#endif
