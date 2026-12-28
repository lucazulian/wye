// net/spawn: child processes for the HTTP client and the AI module: curl,
// MCP servers and external agents. Like platform/process, plus what those
// need: variables added to the environment (never to the command line, which
// anyone can read), the child's errors on a pipe, a second input on
// descriptor 3 and a second output on descriptor 4 (together, the pipe a
// browser is driven through).
#ifndef WYE_NET_SPAWN_H
#define WYE_NET_SPAWN_H

#include "base/base.h"
#include "platform/channel.h"

#include <sys/types.h>

typedef struct AiSpawn {
    char *const *argv; // ends with NULL; argv[0] is looked up in the PATH
    char *const *env;  // "NAME=value", ends with NULL; may be NULL
    const char *cwd;   // may be NULL
    const char *log;   // where stderr goes when it is not piped; NULL: nowhere
    bool pipe_stderr;  // err_fd reads the child's stderr
    bool extra_input;  // extra_fd writes to the child's descriptor 3
    bool extra_output; // extra_out_fd reads the child's descriptor 4
} AiSpawn;

typedef struct AiChild {
    pid_t pid;
    int in_fd;        // write: the child's stdin
    int out_fd;       // read: its stdout
    int err_fd;       // read: its stderr, or -1
    int extra_fd;     // write: its descriptor 3, or -1
    int extra_out_fd; // read: its descriptor 4, or -1
} AiChild;

// False (see errno) when the program cannot be started.
bool ai_spawn(const AiSpawn *spec, AiChild *out);
// Ends the child and what it started; waits for it. Returns its exit code,
// or -1 when it had to be killed.
int ai_reap(pid_t pid, u32 grace_ms);

// A child talked to over stdin and stdout through a Channel.
typedef struct AiProcess AiProcess;
AiProcess *ai_process_start(char *const argv[], char *const env[], const char *cwd, const char *log,
                            void (*wake)(void *user), void *user);
Channel *ai_process_channel(AiProcess *p);
int ai_process_pid(const AiProcess *p);
void ai_process_stop(AiProcess *p, u32 grace_ms);

#endif
