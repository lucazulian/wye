// ai/tools: what the built-in agent can do in a project: list files, read
// one, search them all, propose new text for one, propose deleting or renaming
// one, in a folder the person trusted run a command, in plan mode write its plan
// for the person to review, give a task to a thread of its own, and read a page of the web.
// Headless.
//
// Nothing here writes a file: edits, deletions and renames are proposals. Every
// path a model names is confined to the project folder, and what a tool reads is
// on its way to the model's provider: files that the project's ignore rules leave
// out (where keys and passwords tend to live) are not read, deleted or renamed.
// A command runs in a shell in the thread's folder, confined by the sandbox to
// writing there (platform/command.h).
#ifndef WYE_AI_TOOLS_H
#define WYE_AI_TOOLS_H

#include "ai/command_rules.h"
#include "ai/provider.h"
#include "ai/web.h"
#include "platform/command.h"
#include "workspace/project_search.h"

#define TOOL_MAX_RESULT KB(256)  // text handed back by one call
#define TOOL_MAX_WRITE MB(8)     // text proposed by one call
#define TOOL_MAX_HITS 200        // lines of a search
#define TOOL_MAX_LISTED 2000     // names of a listing
#define TOOL_COMMAND_TIMEOUT 600 // seconds a command may run at most

// What the agent may do beyond reading and proposing edits, chosen per thread.
typedef enum ToolMode {
    TOOL_MODE_ASK,  // commands run after the person says yes to each (the default)
    TOOL_MODE_AUTO, // commands run without asking, in the sandbox
    TOOL_MODE_PLAN, // nothing is changed or run: the agent reads and answers with a plan
    TOOL_MODE_COUNT,
} ToolMode;

const char *tool_mode_name(ToolMode m); // "ask", "auto", "plan"
bool tool_mode_parse(Str name, ToolMode *out);

// What an agent does at a file it is at (ToolEnv.visit).
typedef enum ToolVisit {
    TOOL_VISIT_AT,    // it says it works there
    TOOL_VISIT_READ,  // it reads it
    TOOL_VISIT_WRITE, // it is about to change it, or changes it
    TOOL_VISIT_WROTE, // it has changed it
    TOOL_VISIT_RUN,   // it runs a command in that folder (abs is a folder, line 0)
} ToolVisit;

// What a delegate call asks for. The strings are the model's, checked, valid during the call.
typedef struct ToolDelegation {
    Str title;    // the thread's name, at most TOOL_DELEGATE_TITLE_MAX bytes
    Str task;     // its first message
    Str worktree; // a git worktree of its own named so; empty for the parent's folder
    u8 mode;      // a ToolMode, never more permissive than the parent's (tool_delegate_mode)
} ToolDelegation;

#define TOOL_DELEGATE_TITLE_MAX 60
#define TOOL_DELEGATE_TASK_MAX KB(64)

typedef struct ToolEnv {
    const char *root; // the project folder, absolute
    ThreadPool *pool;
    const ProjectSnapshot *project; // the files that exist and are not ignored
    void *user;
    // The text of a file as it is being edited. False: read it from disk.
    bool (*open_text)(void *user, const char *abs, Arena *arena, Str *out);
    // Proposes the whole new text of a file, which may not exist yet. Returns
    // NULL, or why it cannot be done.
    const char *(*propose)(void *user, const char *abs, Str text);
    // Propose deleting a file (to the Trash), or giving it another name, which may be in
    // another folder. Nothing changes on disk until the person accepts. NULL, or why it cannot
    // be done. May be NULL: delete_file and rename_file are then not offered.
    const char *(*propose_delete)(void *user, const char *abs);
    const char *(*propose_rename)(void *user, const char *from, const char *to);
    // Texts being edited, searched instead of what is on disk. May be NULL.
    u32 (*open_texts)(void *user, Arena *arena, OpenText **out);
    // The agent is at a file: it reads it, writes it, or says it works there (`how`); or at a
    // folder, where a command of its runs (TOOL_VISIT_RUN). `line` counts from 1, 0 is no line
    // in particular; `lines` is how many it reads from there, 0 to the end or not known. For
    // whoever follows the agent and shows where it is; may be NULL.
    void (*visit)(void *user, const char *abs, u32 line, u32 lines, ToolVisit how);
    // Commands. The app sets these, and may change them between calls.
    u8 mode;         // ToolMode
    bool commands;   // the person trusted the folder: run_command exists
    bool unconfined; // there is no sandbox here: commands are not confined
    bool network;    // confined commands may still reach the network
    u32 timeout_ms;  // a command's time at most; 0: TOOL_COMMAND_TIMEOUT
    // Commands run without asking, or refused (ai/command_rules.h); may be NULL. The app's.
    const CommandRules *command_rules;
    // In a worktree: the paths of the repository's git data a command may still write, so that
    // it can commit, and those inside them it may not (platform/command.h). The app's.
    const char *git_open[COMMAND_REOPENED_MAX];
    u32 git_open_count;
    u32 git_open_files; // the last of git_open that are single files (CommandSpec.reopened_files)
    const char *git_sealed[COMMAND_SEALED_MAX];
    u32 git_sealed_count;
    bool rules;     // the project's rules file (ai/rules.h) goes into the system prompt
    u64 tools_off;  // a profile's (ai/profile.h): bit i, the i-th of tools_builtin() is not offered
    bool mcp_off;   // nor the MCP servers' tools
    Str user_rules; // the person's default rules (ai/rule_library.h), as rule_library_prompt gives
                    // them; owned by the app
    // The plan written in plan mode (write_plan), for the person to review: the app keeps it
    // with the thread. NULL, or why it cannot be kept. May be NULL: write_plan is then not
    // offered.
    const char *(*plan_write)(void *user, Str plan);
    // Delegation (the delegate tool): a thread of its own, which the person sees, is given a
    // task; its last answer comes back as the result. delegate_start returns a handle, or 0 and
    // why; delegate_poll is true once the thread has finished, with what to tell the model;
    // delegate_cancel gives it up (the call was stopped), and stops the thread's turn. NULL:
    // delegate is not offered, as in a thread that was itself delegated.
    u64 (*delegate_start)(void *user, const ToolDelegation *d, const char **error);
    bool (*delegate_poll)(void *user, u64 handle, Arena *arena, Str *result, bool *is_error);
    void (*delegate_cancel)(void *user, u64 handle);
    // Who makes pictures for generate_image (AiConfig.image_*); NULL, or one whose provider is
    // none: generate_image is not offered. The app's.
    const AiConfig *images;
    // The web (ai/web.h): the sites this thread may reach. NULL: no web tool is offered. The
    // app's.
    const WebEnv *web;
} ToolEnv;

// The permission mode of a delegated thread: the one asked for (TOOL_MODE_COUNT: the parent's),
// but never more permissive than the parent's. Plan is the least permissive, then ask, auto.
ToolMode tool_delegate_mode(ToolMode parent, ToolMode asked);

// Every tool, as they are described to a model.
const AiTool *tools_builtin(u32 *count);
bool tools_is_builtin(Str name);
// The tools this environment offers now: in plan mode none that changes anything,
// run_command only where commands are allowed, delete_file and rename_file only where the
// environment can propose them, none that the profile turned off (tools_off). Returns how many
// were written to out.
u32 tools_offered(const ToolEnv *env, AiTool *out, u32 cap);
// Whether a call needs the person's yes first: run_command in ask mode, unless an allow rule
// takes `command`, or with no sandbox.
bool tool_needs_approval(const ToolEnv *env, Str name, Str command);
// The deny rule that refuses `command`, or NULL.
const char *tool_command_denied(const ToolEnv *env, Str command);
// NAME=value lines for the environment of a command in a worktree: git's own upkeep after a
// commit (packing refs, collecting garbage) is turned off, as it writes where the sandbox does
// not let the command write. TOOL_GIT_ENV_COUNT of them, then NULL.
#define TOOL_GIT_ENV_COUNT 5
char *const *tool_git_env(void);

// The absolute path a model's path stands for (in arena), or NULL and why:
// outside the project, through a link that leaves it, or inside .git.
char *tool_resolve(const char *root, Str path, Arena *arena, const char **error);
// Replaces old with new in text. NULL on success, else why not.
const char *tool_replace(Arena *arena, Str text, Str old, Str new_text, bool all, Str *out);

// The text of a file: the editor's, or the disk's. NULL, or why it is not given.
const char *tool_file_text(const ToolEnv *env, const char *abs, Arena *arena, Str *out,
                           bool *exists);
// The same for reading alone: a document (Word, Excel, PowerPoint, OpenDocument, EPUB, RTF) or
// a ZIP archive gives its text as office/office reads it.
const char *tool_read_text(const ToolEnv *env, const char *abs, Arena *arena, Str *out,
                           bool *exists);

// One call. Most finish at once; a search takes a few frames.
typedef struct ToolRun ToolRun;
ToolRun *tool_start(const ToolEnv *env, Str name, const JsonValue *input);
// True once finished: *result is valid until tool_free.
bool tool_poll(ToolRun *run, Str *result, bool *is_error);
void tool_free(ToolRun *run);
// Whether a call under way waits for the person before it goes on, and what it asks: a web
// tool at a site no rule names, a script, an upload or a download of the browser's (WebAsk).
// The answer goes back with tool_answer; a call that is not
// asking ignores one.
bool tool_asking(ToolRun *run, WebQuestion *out);
void tool_answer(ToolRun *run, bool allow);
// The picture a finished call made for the model to see (browser_screenshot), as a PNG valid
// until tool_free. False for a call that made none.
bool tool_picture(const ToolRun *run, Str *png);
// Where a finished browser_screenshot kept the whole picture; "" for a call that kept none.
const char *tool_picture_path(const ToolRun *run);
// The browser's tools as an MCP server lists them: a JSON array of {"name", "description",
// "inputSchema"}.
Str tools_browser_list(Arena *arena);
// Whether a name is one of them, and whether it is one that acts on a page (a click, a key, a
// script, a file given) rather than reads it.
bool tool_is_browser(Str name);
bool tool_acts_on_a_page(Str name);
// A line for a person: "read_file src/a.c".
Str tool_summary(Arena *arena, Str name, const JsonValue *input);

#endif
