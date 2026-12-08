// ai/tools: what the built-in agent can do in a project: list files, read
// one, search them all, and propose new text for one. Headless.
//
// Nothing here runs a command or writes a file. Every path a model names is
// confined to the project folder, and what a tool reads is on its way to the
// model's provider: files that the project's ignore rules leave out (where
// keys and passwords tend to live) are not read.
#ifndef WYE_AI_TOOLS_H
#define WYE_AI_TOOLS_H

#include "ai/provider.h"
#include "workspace/project_search.h"

#define TOOL_MAX_RESULT KB(256) // text handed back by one call
#define TOOL_MAX_WRITE MB(8)    // text proposed by one call
#define TOOL_MAX_HITS 200       // lines of a search
#define TOOL_MAX_LISTED 2000    // names of a listing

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
    // Texts being edited, searched instead of what is on disk. May be NULL.
    u32 (*open_texts)(void *user, Arena *arena, OpenText **out);
} ToolEnv;

// The tools, as they are described to a model.
const AiTool *tools_builtin(u32 *count);
bool tools_is_builtin(Str name);

// The absolute path a model's path stands for (in arena), or NULL and why:
// outside the project, through a link that leaves it, or inside .git.
char *tool_resolve(const char *root, Str path, Arena *arena, const char **error);
// Replaces old with new in text. NULL on success, else why not.
const char *tool_replace(Arena *arena, Str text, Str old, Str new_text, bool all, Str *out);

// The text of a file: the editor's, or the disk's. NULL, or why it is not given.
const char *tool_file_text(const ToolEnv *env, const char *abs, Arena *arena, Str *out,
                           bool *exists);

// One call. Most finish at once; a search takes a few frames.
typedef struct ToolRun ToolRun;
ToolRun *tool_start(const ToolEnv *env, Str name, const JsonValue *input);
// True once finished: *result is valid until tool_free.
bool tool_poll(ToolRun *run, Str *result, bool *is_error);
void tool_free(ToolRun *run);
// A line for a person: "read_file src/a.c".
Str tool_summary(Arena *arena, Str name, const JsonValue *input);

#endif
