// platform/process: child processes talked to over stdin and stdout
// (language servers, and later debug adapters and tools).
#ifndef WYE_PROCESS_H
#define WYE_PROCESS_H

#include "base/arena.h"
#include "base/base.h"
#include "platform/channel.h"

// PATH plus the folders where developer tools usually live: an application
// started from the Dock gets a PATH that holds none of them.
const char *process_search_path(Arena *arena);
// Full path of a program, or NULL when it is not installed.
char *process_find(Arena *arena, const char *name);

// The environment for a child: PATH as above, and two lists (may be NULL) of
// "NAME=value" that replace what is there.
char **process_environment(Arena *arena, char *const a[], char *const b[]);
// Held while descriptors that a child must not inherit are made, and forking.
void process_lock(void);
void process_unlock(void);
// In a child, between fork and exec: closes every descriptor but the standard three, whatever
// its number, so that a program started to last holds nothing of this one's. Only makes calls
// that are safe there.
void process_close_inherited(void);

typedef struct Process Process;

// argv ends with NULL; cwd may be NULL. stderr goes to log_path (truncated),
// or nowhere when it is NULL. Returns NULL (see errno) when the program
// cannot be started. `wake` as in channel_open.
Process *process_start(char *const argv[], const char *cwd, const char *log_path,
                       void (*wake)(void *user), void *user);
Channel *process_channel(Process *p);
// The child's process id.
int process_pid(const Process *p);

// The running program's own executable, absolute; NULL when it cannot be told.
char *process_self(Arena *arena);
// Starts a program that is not a child to look after: it outlives this one,
// with its own session, stdin and stdout on /dev/null, and this process's
// stderr. Returns false (see errno) when it could not be started.
bool process_spawn_detached(char *const argv[], const char *cwd);
// Runs a program to its end and keeps what it writes: stdout into out (more than cap bytes is a
// failure), the start of stderr into err (NUL-terminated). Made for secrets ("op read"):
// stdout goes straight into the caller's buffer, which the caller wipes, and nowhere else.
// Blocks: call it off the main thread. Returns the exit code, or -1 when the program could not
// be started, wrote too much, or did not end within timeout_ms (it is then killed).
int process_capture(char *const argv[], char *out, usize cap, usize *len, char *err, usize err_cap,
                    u32 timeout_ms);
// Starts argv (looked up as process_start does) in its own process group, with stdin and
// stdout on `fd` (a socket; the caller keeps its own descriptor) and stderr written to
// log_path (truncated; NULL: nowhere). For a transport such as ssh, whose other end is talked to
// through the socket. Returns the process id, or -1 (see errno) when it cannot be started.
int process_start_on(char *const argv[], int fd, const char *log_path);
// Whether a child started with process_start_on has ended; its exit code goes to *code (-1
// when a signal ended it). Never blocks.
bool process_ended(int pid, int *code);
// Ends such a child and what it started: SIGTERM, then after grace_ms SIGKILL. Waits for it.
void process_end(int pid, u32 grace_ms);
// What Ctrl-C at a terminal would do to the process and what it started (SIGINT). A debugger
// takes it as "stop the program", and goes on.
void process_interrupt(Process *p);
// Asks the process and what it started to end (SIGTERM), without waiting; process_stop still
// has to follow. For when there is no time to be patient with each child in turn.
void process_terminate(Process *p);
// Ends the process: closes its stdin, waits up to grace_ms for it to leave,
// then terminates it and everything it started. Returns its exit code, or -1
// when it did not end by itself.
int process_stop(Process *p, u32 grace_ms);

#endif
