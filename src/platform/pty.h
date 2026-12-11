// platform/pty: a program running in a pseudo-terminal.
#ifndef WYE_PTY_H
#define WYE_PTY_H

#include "base/array.h"
#include "base/base.h"

typedef struct Pty Pty;

// argv ends with NULL; env (may be NULL) is a NULL-terminated list of
// "NAME=value" added to the environment. NULL (see errno) when the program
// cannot be started. `wake` is called from another thread when there is output.
Pty *pty_start(char *const argv[], const char *cwd, char *const env[], u32 cols, u32 rows,
               void (*wake)(void *), void *user);
void pty_write(Pty *p, const void *data, usize len);
// Appends what the program has printed. False once it has ended and all its
// output was handed over.
bool pty_read(Pty *p, ByteBuf *out);
void pty_resize(Pty *p, u32 cols, u32 rows);
// After pty_read has returned false: the exit code, or 128 + the signal.
int pty_exit_code(const Pty *p);
// Hangs up, as closing a terminal window does, and ends what does not react.
void pty_free(Pty *p);
// The shell's (or the program's) process id.
int pty_pid(const Pty *p);

#endif
