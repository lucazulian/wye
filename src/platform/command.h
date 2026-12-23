// platform/command: a shell command run for an agent. Its output (stdout and stderr together)
// is collected, it has a time limit, and where the system allows it runs in a sandbox that lets
// it write only inside the folders it is given: sandbox-exec on macOS, Landlock on Linux.
// Headless.
//
// The sandbox confines writing, not reading: a command can read what the person can. It can also
// be kept off the network: on macOS wholly, on Linux from Landlock's ABI 4 (Linux 6.7) for TCP,
// connections and bound ports, not UDP.
#ifndef WYE_COMMAND_H
#define WYE_COMMAND_H

#include "base/arena.h"
#include "base/str.h"

#define COMMAND_OUTPUT_MAX KB(64) // bytes of output kept: the last ones
#define COMMAND_WRITABLE_MAX 8
#define COMMAND_REOPENED_MAX 8
#define COMMAND_SEALED_MAX 8

typedef struct CommandSpec {
    const char *command; // for /bin/sh -c
    // Instead of `command`: a program and its arguments, ending with NULL, started as they are
    // with no shell to read them. The program is a path, or a name looked for in PATH.
    const char *const *argv;
    Str input; // what it reads on its standard input; empty: nothing
    const char *cwd;
    // Folders it may write in, besides a temporary folder of its own (its TMPDIR). Count 0 with
    // `confined` false: no sandbox at all.
    const char *writable[COMMAND_WRITABLE_MAX];
    u32 writable_count;
    // Inside those, paths it may still not write (a repository's .git, whose hooks would run
    // later outside the sandbox). macOS only: Landlock cannot take back what it allowed.
    const char *protected_paths[4];
    u32 protected_count;
    // Paths it may write after all, inside protected ones or anywhere, each with what is below
    // it (a git worktree's index, the repository's objects and the branch's ref, so that it can
    // commit), and paths inside those it may still not write. A path that does not exist yet
    // may be named. On Linux, where Landlock takes a folder, a path that is not a folder opens
    // its folder, and the sealed paths are not kept closed.
    const char *reopened[COMMAND_REOPENED_MAX];
    u32 reopened_count;
    // The last this many of `reopened` are single files whose folder must not be opened: left
    // out on Linux.
    u32 reopened_files;
    const char *sealed[COMMAND_SEALED_MAX];
    u32 sealed_count;
    bool confined;    // run in the sandbox; command_start fails where there is none
    bool network;     // it may reach the network (macOS sandbox only)
    char *const *env; // NAME=value for its environment, beside Wye's own; may be NULL
    u32 timeout_ms;   // 0: none
    usize output_max; // 0: COMMAND_OUTPUT_MAX
} CommandSpec;

typedef struct Command Command;

// Starts it. NULL, with why in *error, when it cannot be: no sandbox here while one is asked
// for, a folder the sandbox cannot name, a program of `argv` that is not there, a program that
// cannot be started. `wake` (may be NULL)
// is called from another thread when it has ended.
Command *command_start(const CommandSpec *spec, void (*wake)(void *user), void *user,
                       const char **error);
// True once it has ended (or was killed); *status is its exit code, or -1 when it was killed or
// ran past its time.
bool command_poll(Command *c, int *status);
bool command_timed_out(const Command *c);
// What it wrote so far: the last output_max bytes, after a line saying how much came before
// when some was dropped. Not necessarily UTF-8 for a program that writes bytes.
Str command_output(Command *c, Arena *arena, bool *truncated);
// Ends it and everything it started.
void command_kill(Command *c);
// Kills it when it still runs, waits for its end and frees it.
void command_free(Command *c);

// Whether commands can be confined on this system, and by what ("sandbox-exec", "Landlock").
bool command_sandbox_available(void);
// Whether the sandbox also keeps them off the network: on macOS, and on Linux with Landlock's
// ABI 4 (Linux 6.7), for TCP only.
bool command_sandbox_network(void);
const char *command_sandbox_name(void);

// A word for /bin/sh: in single quotes, with the quotes it holds written as '\''.
Str command_quote(Arena *arena, Str word);

#endif
