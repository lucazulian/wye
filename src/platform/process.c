#include "platform/process.h"

#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifdef __linux__
#include <sys/syscall.h>
#endif

extern char **environ;

struct Process {
    pid_t pid;
    Channel *channel;
};

const char *process_search_path(Arena *arena) {
    const char *path = getenv("PATH"), *home = getenv("HOME");
    Str out = str_from_cstr(path && *path ? path : "/usr/bin:/bin");
    out = str_concat(arena, out, S(":/opt/homebrew/bin:/usr/local/bin"));
    static const char *const below_home[] = {
        ".cargo/bin", ".local/bin", "go/bin",           ".asdf/shims", ".local/share/mise/shims",
        ".ghcup/bin", ".elan/bin",  ".opam/default/bin"};
    for (usize i = 0; home && *home && i < ARRAY_LEN(below_home); i++)
        out = str_fmt(arena, "%.*s:%s/%s", STR_ARG(out), home, below_home[i]);
    return str_cstr(arena, out);
}

static bool is_program(const char *path) {
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir && access(path, X_OK) == 0;
}

char *process_find(Arena *arena, const char *name) {
    if (!*name) return NULL;
    if (strchr(name, '/')) return is_program(name) ? str_cstr(arena, str_from_cstr(name)) : NULL;
    Str path = str_from_cstr(process_search_path(arena));
    while (path.len) {
        usize colon = str_find_char(path, ':');
        Str dir = str_sub(path, 0, MIN(colon, path.len));
        path = colon == STR_NPOS ? (Str){0} : str_sub(path, colon + 1, path.len);
        // Relative entries would run programs from whatever folder is open.
        if (!dir.len || dir.ptr[0] != '/') continue;
        char *full = str_cstr(arena, str_fmt(arena, "%.*s/%s", STR_ARG(dir), name));
        if (is_program(full)) return full;
    }
    return NULL;
}

// The environment with PATH replaced, so "#!/usr/bin/env node" works too.
char **process_environment(Arena *arena, char *const a[], char *const b[]) {
    Array(char *) out = {0};
    array_push(&out, str_cstr(arena, str_fmt(arena, "PATH=%s", process_search_path(arena))));
    for (; a && *a; a++) array_push(&out, *a);
    for (; b && *b; b++) array_push(&out, *b);
    usize own = out.len;
    for (char **e = environ; *e; e++) {
        const char *eq = strchr(*e, '=');
        usize n = eq ? (usize)(eq - *e) + 1 : 0, i = 0;
        while (n && i < own && strncmp(out.items[i], *e, n) != 0) i++;
        if (n && i == own) array_push(&out, *e);
    }
    char **env = arena_alloc_n(arena, char *, out.len + 1);
    memcpy(env, out.items, out.len * sizeof(char *));
    array_free(&out);
    return env;
}

// Another thread forking between a pipe and its close-on-exec flag would keep
// that pipe open in its child for good.
static pthread_mutex_t g_fork_mutex = PTHREAD_MUTEX_INITIALIZER;
void process_lock(void) {
    pthread_mutex_lock(&g_fork_mutex);
}
void process_unlock(void) {
    pthread_mutex_unlock(&g_fork_mutex);
}

// The most descriptors swept one at a time. Numbers are given lowest first, so one above this
// means as many are open.
#define CLOSE_SWEEP_MAX ((rlim_t)1 << 20)

void process_close_inherited(void) {
#ifdef SYS_close_range
    // Linux 5.9 and later; an older kernel refuses, and the sweep below does it.
    if (syscall(SYS_close_range, 3u, ~0u, 0u) == 0) return; // mutate: ignore (Linux only)
#endif
    // The limit only shortens the sweep: no test sees it.
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0) lim.rlim_cur = CLOSE_SWEEP_MAX; // mutate: ignore
    int end = (int)MIN(lim.rlim_cur, CLOSE_SWEEP_MAX);                       // mutate: ignore
    for (int fd = 3; fd < end; fd++) close(fd);
}

// Pipe whose ends are not inherited, and never one of the standard three.
static bool make_pipe(int fds[2]) {
    if (pipe(fds) != 0) return false;
    for (int i = 0; i < 2; i++) {
        int moved = fcntl(fds[i], F_DUPFD, 3);
        close(fds[i]);
        fds[i] = moved;
        if (moved < 0) {
            // Out of descriptors: the other end goes too, moved already or not.
            close(fds[1 - i]);
            return false;
        }
        fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    }
    return true;
}

static void close_pipe(int fds[2]) {
    close(fds[0]);
    close(fds[1]);
}

Process *process_start(char *const argv[], const char *cwd, const char *log_path,
                       void (*wake)(void *user), void *user) {
    ArenaMark scratch = scratch_begin(NULL);
    char *program = process_find(scratch.arena, argv[0]);
    char **env = process_environment(scratch.arena, NULL, NULL);
    int in[2], out[2], status[2];
    if (!program) {
        scratch_end(scratch);
        errno = ENOENT;
        return NULL;
    }
    process_lock();
    if (!make_pipe(in)) goto fail_in;
    if (!make_pipe(out)) goto fail_out;
    if (!make_pipe(status)) goto fail_status;
    pid_t pid = fork();
    if (pid == 0) {
        // Child: only async-signal-safe calls until exec.
        setpgid(0, 0); // its own group, so its children can be ended with it
        int log = open(log_path ? log_path : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (log >= 0) dup2(log, 2);
        if (log > 2) close(log);
        struct sigaction dfl = {0};
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGPIPE, &dfl, NULL);
        if (dup2(in[0], 0) >= 0 && dup2(out[1], 1) >= 0 && (!cwd || chdir(cwd) == 0))
            execve(program, argv, env);
        int err = errno;
        ssize_t n = write(status[1], &err, sizeof err);
        _exit(n == sizeof err ? 127 : 126);
    }
    int err = errno;
    process_unlock();
    close(status[1]);
    if (pid > 0) {
        // The pipe closes by itself when exec succeeds.
        ssize_t n;
        do n = read(status[0], &err, sizeof err);
        while (n < 0 && errno == EINTR);
        if (n != sizeof err) err = 0;
        if (err) waitpid(pid, NULL, 0);
    }
    close(status[0]);
    close(in[0]);
    close(out[1]);
    scratch_end(scratch);
    Channel *ch = err || pid < 0 ? NULL : channel_open(out[0], in[1], wake, user);
    if (!ch) {
        close(in[1]);
        close(out[0]);
        if (pid > 0 && !err) {
            kill(-pid, SIGKILL);
            waitpid(pid, NULL, 0);
        }
        errno = err;
        return NULL;
    }
    Process *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->pid = pid;
    p->channel = ch;
    return p;

fail_status:
    close_pipe(out);
fail_out:
    close_pipe(in);
fail_in:
    process_unlock();
    scratch_end(scratch);
    return NULL;
}

int process_pid(const Process *p) {
    return p ? (int)p->pid : 0;
}

Channel *process_channel(Process *p) {
    return p->channel;
}

char *process_self(Arena *arena) {
    char path[4096], real[4096];
#ifdef __APPLE__
    u32 size = sizeof path;
    if (_NSGetExecutablePath(path, &size) != 0) return NULL;
#else
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0) return NULL;
    path[n] = 0;
#endif
    if (!realpath(path, real)) return NULL;
    return str_cstr(arena, str_from_cstr(real));
}

bool process_spawn_detached(char *const argv[], const char *cwd) {
    ArenaMark scratch = scratch_begin(NULL);
    char *program = process_find(scratch.arena, argv[0]);
    char **env = process_environment(scratch.arena, NULL, NULL);
    int status[2];
    if (!program) {
        scratch_end(scratch);
        errno = ENOENT;
        return false;
    }
    process_lock();
    if (!make_pipe(status)) {
        process_unlock();
        scratch_end(scratch);
        return false;
    }
    // Twice: the grandchild is adopted by init, so nobody has to wait for it.
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        pid_t grandchild = fork();
        if (grandchild < 0) {
            // Said as a failed exec is: nothing runs.
            int why = errno;
            ssize_t n = write(status[1], &why, sizeof why);
            _exit(n == sizeof why ? 127 : 126);
        }
        if (grandchild != 0) _exit(0);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) dup2(null, 0), dup2(null, 1);
        if (null > 1) close(null);
        struct sigaction dfl = {0};
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGPIPE, &dfl, NULL);
        if (!cwd || chdir(cwd) == 0) execve(program, argv, env);
        int err = errno;
        ssize_t n = write(status[1], &err, sizeof err);
        _exit(n == sizeof err ? 127 : 126);
    }
    int err = pid < 0 ? errno : 0;
    process_unlock();
    close(status[1]);
    if (pid > 0) {
        waitpid(pid, NULL, 0);
        // Closed by exec when it succeeds, or carrying its errno when not.
        ssize_t n;
        do n = read(status[0], &err, sizeof err);
        while (n < 0 && errno == EINTR);
        if (n != sizeof err) err = 0;
    }
    close(status[0]);
    scratch_end(scratch);
    errno = err;
    return err == 0;
}

int process_start_on(char *const argv[], int fd, const char *log_path) {
    ArenaMark scratch = scratch_begin(NULL);
    char *program = process_find(scratch.arena, argv[0]);
    char **env = process_environment(scratch.arena, NULL, NULL);
    int status[2];
    if (!program) {
        scratch_end(scratch);
        errno = ENOENT;
        return -1;
    }
    process_lock();
    // Opened here rather than in the child, so that the log is emptied before the child runs
    // and a failure to open it is an error, not a log that keeps an earlier run's lines.
    int log =
        open(log_path ? log_path : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (log < 0 || !make_pipe(status)) {
        int err = errno;
        if (log >= 0) close(log);
        process_unlock();
        scratch_end(scratch);
        errno = err;
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        // Child: only async-signal-safe calls until exec.
        setpgid(0, 0);
        dup2(log, 2);
        struct sigaction dfl = {0};
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGPIPE, &dfl, NULL);
        // The socket is non-blocking on our side; the child expects ordinary descriptors.
        if (dup2(fd, 0) >= 0 && dup2(fd, 1) >= 0 &&
            fcntl(0, F_SETFL, fcntl(0, F_GETFL) & ~O_NONBLOCK) >= 0) {
            if (fd > 2) close(fd);
            execve(program, argv, env);
        }
        int err = errno;
        ssize_t n = write(status[1], &err, sizeof err);
        _exit(n == sizeof err ? 127 : 126);
    }
    int err = pid < 0 ? errno : 0;
    // Closed before the lock is let go, so no other fork takes a copy of them along.
    close(log);
    close(status[1]);
    process_unlock();
    if (pid > 0) {
        ssize_t n;
        do n = read(status[0], &err, sizeof err);
        while (n < 0 && errno == EINTR);
        if (n != sizeof err) err = 0;
        if (err) waitpid(pid, NULL, 0);
    }
    close(status[0]);
    scratch_end(scratch);
    if (err || pid < 0) {
        errno = err;
        return -1;
    }
    return (int)pid;
}

bool process_ended(int pid, int *code) {
    int status = 0;
    pid_t r;
    do r = waitpid((pid_t)pid, &status, WNOHANG);
    while (r < 0 && errno == EINTR);
    // Only "no such child" means it is gone; any other failure says nothing.
    if (r == 0 || (r < 0 && errno != ECHILD)) return false;
    if (code) *code = r == (pid_t)pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return true;
}

static bool wait_exit(pid_t pid, u32 ms, int *status);

void process_end(int pid, u32 grace_ms) {
    if (pid <= 0) return;
    int status;
    kill(-(pid_t)pid, SIGTERM);
    if (!wait_exit((pid_t)pid, grace_ms, &status)) {
        kill(-(pid_t)pid, SIGKILL);
        waitpid((pid_t)pid, NULL, 0);
    }
}

static bool wait_exit(pid_t pid, u32 ms, int *status) {
    for (u32 waited = 0;; waited += 5) {
        pid_t r = waitpid(pid, status, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) return true;
        if (waited >= ms) return false;
        os_sleep_ms(5);
    }
}

void process_interrupt(Process *p) {
    if (p) kill(-p->pid, SIGINT);
}

void process_terminate(Process *p) {
    if (p) kill(-p->pid, SIGTERM);
}

int process_stop(Process *p, u32 grace_ms) {
    if (!p) return -1;
    int status = -1;
    channel_close(p->channel, grace_ms);
    bool gone = wait_exit(p->pid, grace_ms, &status);
    kill(-p->pid, SIGTERM); // also whatever it left behind
    int ignored;
    if (!gone && !wait_exit(p->pid, 200, &ignored)) {
        kill(-p->pid, SIGKILL);
        waitpid(p->pid, NULL, 0);
    }
    free(p);
    return gone && status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int process_capture(char *const argv[], char *out, usize cap, usize *len, char *err, usize err_cap,
                    u32 timeout_ms) {
    *len = 0;
    if (err_cap) err[0] = 0;
    ArenaMark scratch = scratch_begin(NULL);
    char *program = process_find(scratch.arena, argv[0]);
    char **env = process_environment(scratch.arena, NULL, NULL);
    if (!program) {
        scratch_end(scratch);
        if (err_cap) snprintf(err, err_cap, "%s is not installed", argv[0]);
        return -1;
    }
    int o[2], e[2];
    process_lock();
    if (!make_pipe(o)) {
        process_unlock();
        scratch_end(scratch);
        return -1;
    }
    if (!make_pipe(e)) {
        close_pipe(o);
        process_unlock();
        scratch_end(scratch);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        struct sigaction dfl = {0};
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGPIPE, &dfl, NULL);
        if (dup2(o[1], 1) >= 0 && dup2(e[1], 2) >= 0) execve(program, argv, env);
        _exit(127);
    }
    process_unlock();
    close(o[1]);
    close(e[1]);
    scratch_end(scratch);
    if (pid < 0) {
        close(o[0]);
        close(e[0]);
        return -1;
    }
    fcntl(o[0], F_SETFL, fcntl(o[0], F_GETFL) | O_NONBLOCK);
    fcntl(e[0], F_SETFL, fcntl(e[0], F_GETFL) | O_NONBLOCK);
    usize err_len = 0;
    bool open_out = true, open_err = true, failed = false;
    u64 deadline = os_now_ns() + (u64)timeout_ms * 1000000ull;
    while ((open_out || open_err) && !failed) {
        u64 now = os_now_ns();
        if (now >= deadline) {
            failed = true;
            break;
        }
        struct pollfd p[2] = {{open_out ? o[0] : -1, POLLIN, 0}, {open_err ? e[0] : -1, POLLIN, 0}};
        int n = poll(p, 2, (int)MIN((deadline - now) / 1000000 + 1, 1000));
        if (n < 0 && errno != EINTR) failed = true;
        if (n <= 0) continue;
        if (open_out && p[0].revents) {
            if (*len == cap) {
                failed = true; // more than a secret should be
                break;
            }
            ssize_t got = read(o[0], out + *len, cap - *len);
            if (got > 0)
                *len += (usize)got;
            else if (got == 0 || (errno != EAGAIN && errno != EINTR))
                open_out = false;
        }
        if (open_err && p[1].revents) {
            char buf[256];
            ssize_t got = read(e[0], buf, sizeof buf);
            if (got > 0) {
                usize take = MIN((usize)got, err_cap > err_len + 1 ? err_cap - err_len - 1 : 0);
                memcpy(err + err_len, buf, take);
                err_len += take;
                if (err_cap) err[err_len] = 0;
            } else if (got == 0 || (errno != EAGAIN && errno != EINTR)) {
                open_err = false;
            }
        }
    }
    close(o[0]);
    close(e[0]);
    int status = 0;
    if (failed) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        return -1;
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
