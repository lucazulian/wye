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

typedef struct Process Process;

// argv ends with NULL; cwd may be NULL. stderr goes to log_path (truncated),
// or nowhere when it is NULL. Returns NULL (see errno) when the program
// cannot be started. `wake` as in channel_open.
Process *process_start(char *const argv[], const char *cwd, const char *log_path,
                       void (*wake)(void *user), void *user);
Channel *process_channel(Process *p);
// Ends the process: closes its stdin, waits up to grace_ms for it to leave,
// then terminates it and everything it started.
void process_stop(Process *p, u32 grace_ms);

#endif
