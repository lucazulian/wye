#include "net/spawn.h"

#include "base/arena.h"
#include "platform/os.h"
#include "platform/process.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

// Pipe whose ends are not inherited and stay clear of the descriptors the
// child is given (0 to 4).
static bool make_pipe(int fds[2]) {
    if (pipe(fds) != 0) return false;
    for (int i = 0; i < 2; i++) {
        int moved = fcntl(fds[i], F_DUPFD, 10);
        close(fds[i]);
        fds[i] = moved;
        if (moved >= 0) fcntl(moved, F_SETFD, FD_CLOEXEC);
    }
    if (fds[0] >= 0 && fds[1] >= 0) return true;
    if (fds[0] >= 0) close(fds[0]);
    if (fds[1] >= 0) close(fds[1]);
    return false;
}

static void close_pair(int fds[2]) {
    if (fds[0] >= 0) close(fds[0]);
    if (fds[1] >= 0) close(fds[1]);
}

bool ai_spawn(const AiSpawn *spec, AiChild *out) {
    ArenaMark scratch = scratch_begin(NULL);
    char *program = process_find(scratch.arena, spec->argv[0]);
    char **env = process_environment(scratch.arena, spec->env, NULL);
    int in[2] = {-1, -1}, outp[2] = {-1, -1}, err[2] = {-1, -1}, extra[2] = {-1, -1};
    int extra_out[2] = {-1, -1}, status[2] = {-1, -1};
    *out = (AiChild){
        .pid = -1, .in_fd = -1, .out_fd = -1, .err_fd = -1, .extra_fd = -1, .extra_out_fd = -1};
    if (!program) {
        scratch_end(scratch);
        errno = ENOENT;
        return false;
    }
    process_lock();
    bool ok = make_pipe(in) && make_pipe(outp) && make_pipe(status) &&
              (!spec->pipe_stderr || make_pipe(err)) && (!spec->extra_input || make_pipe(extra)) &&
              (!spec->extra_output || make_pipe(extra_out));
    pid_t pid = ok ? fork() : -1;
    if (pid == 0) {
        // Child: only async-signal-safe calls until exec.
        setpgid(0, 0); // its own group, so its children can be ended with it
        struct sigaction dfl = {0};
        dfl.sa_handler = SIG_DFL;
        sigaction(SIGPIPE, &dfl, NULL);
        bool fine = dup2(in[0], 0) >= 0 && dup2(outp[1], 1) >= 0;
        if (spec->pipe_stderr) {
            fine = fine && dup2(err[1], 2) >= 0;
        } else {
            int log = open(spec->log ? spec->log : "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (log >= 0) dup2(log, 2);
            if (log > 2) close(log);
        }
        if (spec->extra_input) fine = fine && dup2(extra[0], 3) >= 0;
        if (spec->extra_output) fine = fine && dup2(extra_out[1], 4) >= 0;
        if (fine && (!spec->cwd || chdir(spec->cwd) == 0)) execve(program, spec->argv, env);
        int code = errno;
        ssize_t n = write(status[1], &code, sizeof code);
        _exit(n == sizeof code ? 127 : 126);
    }
    int code = ok ? errno : EMFILE;
    process_unlock();
    if (status[1] >= 0) close(status[1]);
    status[1] = -1;
    if (pid > 0) {
        // The pipe closes by itself when exec succeeds.
        ssize_t n;
        do n = read(status[0], &code, sizeof code);
        while (n < 0 && errno == EINTR);
        if (n != sizeof code) code = 0;
        if (code) waitpid(pid, NULL, 0);
    }
    close_pair(status);
    scratch_end(scratch);
    if (pid <= 0 || code) {
        close_pair(in);
        close_pair(outp);
        close_pair(err);
        close_pair(extra);
        close_pair(extra_out);
        errno = code ? code : EAGAIN;
        return false;
    }
    close(in[0]);
    close(outp[1]);
    if (err[1] >= 0) close(err[1]);
    if (extra[0] >= 0) close(extra[0]);
    if (extra_out[1] >= 0) close(extra_out[1]);
    *out = (AiChild){pid, in[1], outp[0], err[0], extra[1], extra_out[0]};
    return true;
}

static bool wait_exit(pid_t pid, u32 ms, int *status) {
    for (u32 waited = 0;; waited += 5) {
        pid_t r = waitpid(pid, status, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) return true;
        if (waited >= ms) return false;
        os_sleep_ms(5);
    }
}

int ai_reap(pid_t pid, u32 grace_ms) {
    int status = -1, ignored;
    bool gone = wait_exit(pid, grace_ms, &status);
    kill(-pid, SIGTERM); // also whatever it left behind
    if (!gone && !wait_exit(pid, 200, &ignored)) {
        kill(-pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
    return gone && status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

struct AiProcess {
    pid_t pid;
    Channel *channel;
};

AiProcess *ai_process_start(char *const argv[], char *const env[], const char *cwd, const char *log,
                            void (*wake)(void *user), void *user) {
    AiChild child;
    AiSpawn spec = {.argv = argv, .env = env, .cwd = cwd, .log = log};
    if (!ai_spawn(&spec, &child)) return NULL;
    Channel *ch = channel_open(child.out_fd, child.in_fd, wake, user);
    if (!ch) {
        close(child.in_fd);
        close(child.out_fd);
        ai_reap(child.pid, 0);
        return NULL;
    }
    AiProcess *p = calloc(1, sizeof *p);
    ASSERT(p);
    p->pid = child.pid;
    p->channel = ch;
    return p;
}

int ai_process_pid(const AiProcess *p) {
    return p ? (int)p->pid : 0;
}

Channel *ai_process_channel(AiProcess *p) {
    return p->channel;
}

void ai_process_stop(AiProcess *p, u32 grace_ms) {
    if (!p) return;
    channel_close(p->channel, grace_ms);
    ai_reap(p->pid, grace_ms);
    free(p);
}
