// posix_openpt and friends need this on Linux.
#if !defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "platform/pty.h"

#include "platform/channel.h"
#include "platform/os.h"
#include "platform/process.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define READ_AHEAD MB(1) // little, so Ctrl+C on a flood of output is felt at once

struct Pty {
    pid_t pid;
    int fd; // for resizing; the channel has its own
    Channel *channel;
    int status;
    bool exited;
    u64 exited_ns;
};

static struct winsize window_size(u32 cols, u32 rows) {
    return (struct winsize){.ws_row = (unsigned short)rows, .ws_col = (unsigned short)cols};
}

Pty *pty_start(char *const argv[], const char *cwd, char *const env[], u32 cols, u32 rows,
               void (*wake)(void *), void *user) {
    ArenaMark scratch = scratch_begin(NULL);
    char *program = process_find(scratch.arena, argv[0]);
    static char *const terminal[] = {"TERM=xterm-256color", "COLORTERM=truecolor",
                                     "TERM_PROGRAM=Wye", NULL};
    char **environment = process_environment(scratch.arena, terminal, env);
    if (!program) {
        scratch_end(scratch);
        errno = ENOENT;
        return NULL;
    }
    process_lock();
    int master = posix_openpt(O_RDWR | O_NOCTTY), slave = -1;
    if (master >= 0) fcntl(master, F_SETFD, FD_CLOEXEC);
    if (master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0)
        slave = open(ptsname(master), O_RDWR | O_NOCTTY | O_CLOEXEC);
    pid_t pid = -1;
    if (slave >= 0) {
        struct winsize ws = window_size(cols, rows);
        ioctl(slave, TIOCSWINSZ, &ws);
        struct termios t;
        if (tcgetattr(slave, &t) == 0) {
#ifdef IUTF8
            t.c_iflag |= IUTF8; // backspace erases whole characters
#endif
            t.c_cc[VERASE] = 0x7f;
            tcsetattr(slave, TCSANOW, &t);
        }
        pid = fork();
    }
    if (pid == 0) {
        // Child: only async-signal-safe calls until exec.
        setsid();
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        struct sigaction dfl = {0};
        dfl.sa_handler = SIG_DFL;
        for (int s = 1; s < 32; s++) sigaction(s, &dfl, NULL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        if (cwd && chdir(cwd) != 0) _exit(126);
        execve(program, argv, environment);
        _exit(127);
    }
    int err = errno;
    process_unlock();
    if (slave >= 0) close(slave);
    scratch_end(scratch);
    int copy = pid > 0 ? fcntl(master, F_DUPFD_CLOEXEC, 3) : -1;
    Channel *ch = copy >= 0 ? channel_open(copy, copy, wake, user) : NULL;
    if (!ch) {
        if (copy >= 0) close(copy);
        if (master >= 0) close(master);
        // The shell was started all the same: it goes, and is waited for.
        if (pid > 0) {
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            waitpid(pid, NULL, 0);
        }
        errno = err;
        return NULL;
    }
    channel_set_limit(ch, READ_AHEAD);
    Pty *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->pid = pid;
    p->fd = master;
    p->channel = ch;
    return p;
}

void pty_write(Pty *p, const void *data, usize len) {
    channel_send(p->channel, data, len);
}

void pty_resize(Pty *p, u32 cols, u32 rows) {
    struct winsize ws = window_size(cols, rows);
    ioctl(p->fd, TIOCSWINSZ, &ws); // the kernel tells the program
}

bool pty_read(Pty *p, ByteBuf *out) {
    usize before = out->len;
    bool open = channel_receive(p->channel, out);
    if (!p->exited && waitpid(p->pid, &p->status, WNOHANG) == p->pid) {
        p->exited = true;
        p->exited_ns = os_now_ns();
    }
    if (out->len > before) return true;
    // Something left in the background may keep the terminal open for ever:
    // when the program itself is gone, its last output is enough.
    return !p->exited || (open && os_now_ns() - p->exited_ns < 200000000ull);
}

int pty_exit_code(const Pty *p) {
    return WIFEXITED(p->status) ? WEXITSTATUS(p->status) : 128 + WTERMSIG(p->status);
}

void pty_free(Pty *p) {
    if (!p) return;
    if (!p->exited) kill(-p->pid, SIGHUP);
    channel_close(p->channel, 0);
    close(p->fd);
    for (int i = 0; i < 60 && !p->exited; i++) {
        p->exited = waitpid(p->pid, &p->status, WNOHANG) != 0;
        if (!p->exited) os_sleep_ms(5);
    }
    if (!p->exited) {
        kill(-p->pid, SIGKILL);
        waitpid(p->pid, &p->status, 0);
    }
    free(p);
}

int pty_pid(const Pty *p) {
    return p ? (int)p->pid : 0;
}
