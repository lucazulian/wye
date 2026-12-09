// platform/crash: reports written when the process dies of a signal, and the
// stack of the main thread on demand (for a hang).
//
// os_crash_install opens nothing until a crash happens: the handler then
// creates the file, writes the header, the signal, a backtrace and whatever
// the `extra` callback adds, and gives the signal back to the handler that was
// there before (the default one, or a sanitizer's), so the process still dies
// as it would have. Everything a handler calls is async-signal-safe, except
// the backtrace itself, which is what every crash reporter relies on anyway.
//
// Where there is no backtrace (not macOS or glibc), the report says so.
#ifndef WYE_CRASH_H
#define WYE_CRASH_H

#include "base/base.h"

// Adds text to a report, from inside the signal handler.
typedef void (*CrashExtra)(int fd);

// path and header are copied. Installing again replaces the path and header.
bool os_crash_install(const char *path, const char *header, CrashExtra extra);
void os_crash_uninstall(void);
bool os_crash_installed(void);

// Remembers the calling thread as the main one, for os_crash_dump_main.
void os_crash_mark_main(void);
// From another thread: writes the main thread's backtrace to fd. False when it
// did not answer within timeout_ms (it may be blocked with signals masked).
bool os_crash_dump_main(int fd, u32 timeout_ms);

// Async-signal-safe writing, for CrashExtra callbacks.
void os_fd_puts(int fd, const char *s);
void os_fd_putn(int fd, const char *s, usize n);
void os_fd_put_u64(int fd, u64 v);

// Whether a process with this id exists.
bool os_process_exists(int pid);
int os_pid(void);

#endif
