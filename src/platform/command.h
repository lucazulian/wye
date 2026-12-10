// platform/command: a shell command run for an agent. Its output (stdout and stderr together)
// is collected, it has a time limit, and where the system allows it runs in a sandbox that lets
// it write only inside the folders it is given: sandbox-exec on macOS, Landlock on Linux.
// Headless.
//
// The sandbox confines writing, not reading: a command can read what the person can. On macOS
// it can also be kept off the network; Linux's Landlock cannot do that before ABI 4, which is
// not used here.
#ifndef WYE_COMMAND_H
#define WYE_COMMAND_H

#include "base/arena.h"
#include "base/str.h"

#define COMMAND_OUTPUT_MAX KB(64) // bytes of output kept: the last ones
#define COMMAND_WRITABLE_MAX 8

typedef struct CommandSpec {
    const char *command; // for /bin/sh -c
    const char *cwd;
    // Folders it may write in, besides a temporary folder of its own (its TMPDIR). Count 0 with
    // `confined` false: no sandbox at all.
    const char *writable[COMMAND_WRITABLE_MAX];
    u32 writable_count;
    // Inside those, paths it may still not write (a repository's .git, whose hooks would run
    // later outside the sandbox). macOS only: Landlock cannot take back what it allowed.
    const char *protected_paths[4];
    u32 protected_count;
    bool confined;    // run in the sandbox; command_start fails where there is none
    bool network;     // it may reach the network (macOS sandbox only)
    char *const *env; // NAME=value for its environment, beside Wye's own; may be NULL
    u32 timeout_ms;   // 0: none
    usize output_max; // 0: COMMAND_OUTPUT_MAX
} CommandSpec;

typedef struct Command Command;

// Starts it. NULL, with why in *error, when it cannot be: no sandbox here while one is asked
// for, a folder the sandbox cannot name, a program that cannot be started. `wake` (may be NULL)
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
const char *command_sandbox_name(void);

// A word for /bin/sh: in single quotes, with the quotes it holds written as '\''.
Str command_quote(Arena *arena, Str word);

#endif
