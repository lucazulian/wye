#include "platform/command.h"

#include "base/array.h"
#include "platform/os.h"
#include "platform/process.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__linux__) && defined(__has_include)
#if __has_include(<linux/landlock.h>)
#include <linux/landlock.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#define HAVE_LANDLOCK 1
// O_PATH needs _GNU_SOURCE, which Wye does not define; Landlock takes any descriptor.
#ifdef O_PATH
#define PATH_FD_FLAGS O_PATH
#else
#define PATH_FD_FLAGS O_RDONLY
#endif
#ifndef SYS_landlock_create_ruleset
#define SYS_landlock_create_ruleset 444
#define SYS_landlock_add_rule 445
#define SYS_landlock_restrict_self 446
#endif
#endif
#endif

#define GRACE_NS 300000000ull // output still coming after the shell ended, read this long

struct Command {
    pid_t pid;
    int out_fd;
    pthread_t reader;
    bool reading;
    pthread_mutex_t lock;
    ByteBuf out; // the last bytes, at most 2 * cap
    usize cap;
    u64 dropped; // bytes no longer kept
    atomic_bool ended;
    int status;
    bool timed_out;
    u64 deadline_ns; // 0: none
    char tmpdir[PATH_MAX];
    void (*wake)(void *user);
    void *user;
};

// --- the sandbox ---------------------------------------------------------------------------------

#ifdef HAVE_LANDLOCK
static int landlock_abi(void) {
    long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
    return abi < 0 ? 0 : (int)abi;
}

static u64 landlock_writes(int abi) {
    u64 w = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR |
            LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR |
            LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG |
            LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO |
            LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
#ifdef LANDLOCK_ACCESS_FS_REFER
    if (abi >= 2) w |= LANDLOCK_ACCESS_FS_REFER;
#endif
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
    if (abi >= 3) w |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
    return w;
}

// In the child, before exec: writing is allowed below the given folders and to a few devices
// only, and without `network`, from ABI 4 (Linux 6.7), no TCP connection is made or port bound.
// Returns false when the kernel refused.
static bool landlock_confine(const int *dirs, u32 count, const int *files, u32 file_count,
                             bool network) {
    int abi = landlock_abi();
    if (abi < 1) return false;
    u64 writes = landlock_writes(abi);
    struct landlock_ruleset_attr attr = {.handled_access_fs = writes};
    usize attr_size = sizeof attr;
#ifdef LANDLOCK_ACCESS_NET_CONNECT_TCP
    // Handled and given to no port: refused everywhere. An older kernel takes the smaller
    // attribute, without the field.
    if (!network && abi >= 4)
        attr.handled_access_net = LANDLOCK_ACCESS_NET_BIND_TCP | LANDLOCK_ACCESS_NET_CONNECT_TCP;
    else
        attr_size = offsetof(struct landlock_ruleset_attr, handled_access_net);
#else
    UNUSED(network);
#endif
    int ruleset = (int)syscall(SYS_landlock_create_ruleset, &attr, attr_size, 0);
    if (ruleset < 0) return false;
    for (u32 i = 0; i < count; i++) {
        struct landlock_path_beneath_attr rule = {.allowed_access = writes, .parent_fd = dirs[i]};
        if (syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0) != 0)
            return false;
    }
    u64 file_rights = LANDLOCK_ACCESS_FS_WRITE_FILE;
#ifdef LANDLOCK_ACCESS_FS_TRUNCATE
    if (abi >= 3) file_rights |= LANDLOCK_ACCESS_FS_TRUNCATE;
#endif
    for (u32 i = 0; i < file_count; i++) {
        if (files[i] < 0) continue;
        struct landlock_path_beneath_attr rule = {.allowed_access = file_rights,
                                                  .parent_fd = files[i]};
        syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &rule, 0);
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return false;
    return syscall(SYS_landlock_restrict_self, ruleset, 0) == 0;
}
#endif

bool command_sandbox_network(void) {
#ifdef __APPLE__
    return command_sandbox_available();
#elif defined(HAVE_LANDLOCK) && defined(LANDLOCK_ACCESS_NET_CONNECT_TCP)
    return landlock_abi() >= 4;
#else
    return false;
#endif
}

bool command_sandbox_available(void) {
#ifdef __APPLE__
    return access("/usr/bin/sandbox-exec", X_OK) == 0;
#elif defined(HAVE_LANDLOCK)
    return landlock_abi() >= 1;
#else
    return false;
#endif
}

const char *command_sandbox_name(void) {
#ifdef __APPLE__
    return "sandbox-exec";
#elif defined(HAVE_LANDLOCK)
    return "Landlock";
#else
    return "none";
#endif
}

#ifdef __APPLE__
// The sandbox's profile: everything allowed but writing outside the folders, and the network
// unless it is wanted. NULL when a folder's name cannot be written in the profile's language.
static char *mac_profile(Arena *arena, char *const *dirs, u32 count, char *const *kept,
                         u32 kept_count, char *const *reopened, u32 reopened_count,
                         char *const *sealed, u32 sealed_count, bool network) {
    Str p = S("(version 1)\n(allow default)\n(deny file-write*)\n(allow file-write*\n"
              "  (literal \"/dev/null\") (literal \"/dev/zero\") (literal \"/dev/tty\")\n"
              "  (literal \"/dev/dtracehelper\") (regex #\"^/dev/fd/\")");
    for (u32 i = 0; i < count; i++) {
        if (strpbrk(dirs[i], "\"\\\n")) return NULL;
        p = str_fmt(arena, "%.*s\n  (subpath \"%s\")", STR_ARG(p), dirs[i]);
    }
    p = str_fmt(arena, "%.*s)\n", STR_ARG(p));
    // Later rules win: these stay closed inside what was opened.
    for (u32 i = 0; i < kept_count; i++) {
        if (strpbrk(kept[i], "\"\\\n")) return NULL;
        p = str_fmt(arena, "%.*s(deny file-write* (subpath \"%s\"))\n", STR_ARG(p), kept[i]);
    }
    for (u32 i = 0; i < reopened_count; i++) {
        if (strpbrk(reopened[i], "\"\\\n")) return NULL;
        p = str_fmt(arena, "%.*s(allow file-write* (subpath \"%s\"))\n", STR_ARG(p), reopened[i]);
    }
    for (u32 i = 0; i < sealed_count; i++) {
        if (strpbrk(sealed[i], "\"\\\n")) return NULL;
        p = str_fmt(arena, "%.*s(deny file-write* (subpath \"%s\"))\n", STR_ARG(p), sealed[i]);
    }
    // Local sockets too: a command must not reach Wye's own control socket either.
    if (!network) p = str_fmt(arena, "%.*s(deny network*)\n", STR_ARG(p));
    return str_cstr(arena, p);
}
#endif

// --- running -----------------------------------------------------------------------------------

// A path's real name, also for one that does not exist yet: its folder's real name and its own.
// False when neither it nor its folder is there.
static bool resolve_maybe(const char *path, char *out) {
    if (realpath(path, out)) return true;
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path || !slash[1]) return false;
    char dir[PATH_MAX], real[PATH_MAX];
    if ((usize)(slash - path) >= sizeof dir) return false;
    memcpy(dir, path, (usize)(slash - path));
    dir[slash - path] = 0;
    if (!realpath(dir, real)) return false;
    return snprintf(out, PATH_MAX, "%s%s", real, slash) < PATH_MAX;
}

Str command_quote(Arena *arena, Str word) {
    Str out = S("'");
    usize from = 0;
    for (usize i = 0; i < word.len; i++) {
        if (word.ptr[i] != '\'') continue;
        out = str_fmt(arena, "%.*s%.*s'\\''", STR_ARG(out), (int)(i - from), word.ptr + from);
        from = i + 1;
    }
    return str_fmt(arena, "%.*s%.*s'", STR_ARG(out), (int)(word.len - from), word.ptr + from);
}

static void keep(Command *c, const u8 *data, usize n) {
    pthread_mutex_lock(&c->lock);
    array_append(&c->out, data, n);
    if (c->out.len > 2 * c->cap) {
        usize drop = c->out.len - c->cap;
        memmove(c->out.items, c->out.items + drop, c->cap);
        c->out.len = c->cap;
        c->dropped += drop;
    }
    pthread_mutex_unlock(&c->lock);
}

// Reads what it writes until it has ended and nothing more comes; kills it at its deadline,
// also when it closed its output and runs on.
static void *reader(void *arg) {
    Command *c = arg;
    u8 buf[16384];
    bool exited = false, eof = false;
    int st = 0;
    u64 exited_ns = 0;
    while (!eof || !exited) {
        // Once the output has ended, poll only waits between two looks at the child.
        struct pollfd p = {.fd = eof ? -1 : c->out_fd, .events = POLLIN};
        int r = poll(&p, 1, 50);
        if (r > 0) {
            ssize_t n = read(c->out_fd, buf, sizeof buf);
            if (n > 0)
                keep(c, buf, (usize)n);
            else if (n == 0 || (errno != EINTR && errno != EAGAIN))
                eof = true;
        }
        if (!exited && waitpid(c->pid, &st, WNOHANG) == c->pid) {
            exited = true;
            exited_ns = os_now_ns();
        }
        u64 now = os_now_ns();
        // Something it left behind may hold the output open: not waited for long.
        if (exited && now - exited_ns > GRACE_NS) break;
        if (!exited && c->deadline_ns && now > c->deadline_ns) {
            c->timed_out = true;
            kill(-c->pid, SIGKILL);
        }
    }
    // What it started goes with it.
    kill(-c->pid, SIGKILL);
    c->status = !c->timed_out && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    atomic_store(&c->ended, true);
    if (c->wake) c->wake(c->user);
    return NULL;
}

static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *e;
        while (d && (e = readdir(d)) != NULL) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char sub[PATH_MAX];
            if (snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) < (int)sizeof sub)
                remove_tree(sub);
        }
        if (d) closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

// The path of a program: itself when it is a path, else the first file of that name in PATH
// that can be run. NULL for none.
static const char *find_program(Arena *a, const char *name) {
    if (!name[0]) return NULL;
    if (strchr(name, '/')) return access(name, X_OK) == 0 ? name : NULL;
    const char *path = getenv("PATH");
    Str rest = str_from_cstr(path && path[0] ? path : "/usr/bin:/bin");
    while (rest.len) {
        usize colon = str_find_char(rest, ':');
        Str dir = colon == STR_NPOS ? rest : str_sub(rest, 0, colon);
        rest = colon == STR_NPOS ? S("") : str_sub(rest, colon + 1, rest.len);
        if (!dir.len) continue;
        char *full = str_cstr(a, str_fmt(a, "%.*s/%s", STR_ARG(dir), name));
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, X_OK) == 0) return full;
    }
    return NULL;
}

Command *command_start(const CommandSpec *spec, void (*wake)(void *user), void *user,
                       const char **error) {
    *error = NULL;
    if (spec->confined && !command_sandbox_available()) {
        *error = "this system has no sandbox for commands";
        return NULL;
    }
    if (spec->writable_count > COMMAND_WRITABLE_MAX ||
        spec->reopened_count > COMMAND_REOPENED_MAX || spec->sealed_count > COMMAND_SEALED_MAX) {
        *error = "too many folders to write in";
        return NULL;
    }
    Command *c = calloc(1, sizeof *c);
    if (!c) {
        *error = "out of memory";
        return NULL;
    }
    pthread_mutex_init(&c->lock, NULL);
    c->cap = spec->output_max ? spec->output_max : COMMAND_OUTPUT_MAX;
    c->wake = wake;
    c->user = user;
    c->deadline_ns = spec->timeout_ms ? os_now_ns() + (u64)spec->timeout_ms * 1000000ull : 0;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    // A temporary folder of its own: the one place outside its folders it may write.
    const char *tmp = getenv("TMPDIR");
    char made[PATH_MAX];
    snprintf(made, sizeof made, "%s/wye-cmd-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(made) || !realpath(made, c->tmpdir)) {
        *error = "no temporary folder can be made";
        goto fail;
    }
    char *dirs[COMMAND_WRITABLE_MAX + 1];
    u32 ndirs = 0;
    for (u32 i = 0; i < spec->writable_count; i++) {
        char resolved[PATH_MAX];
        if (!realpath(spec->writable[i], resolved)) {
            *error = "a folder it may write in is not there";
            goto fail;
        }
        dirs[ndirs++] = str_cstr(a, str_from_cstr(resolved));
    }
    dirs[ndirs++] = c->tmpdir;
    char *reopened[COMMAND_REOPENED_MAX], *sealed[COMMAND_SEALED_MAX];
    u32 nreopened = 0, nsealed = 0;
    for (u32 i = 0; i < spec->reopened_count; i++) {
        char resolved[PATH_MAX];
        if (resolve_maybe(spec->reopened[i], resolved))
            reopened[nreopened++] = str_cstr(a, str_from_cstr(resolved));
    }
    for (u32 i = 0; i < spec->sealed_count; i++) {
        char resolved[PATH_MAX];
        if (!resolve_maybe(spec->sealed[i], resolved)) {
            // What cannot be named cannot be kept closed: nothing is opened then.
            nreopened = 0;
            break;
        }
        sealed[nsealed++] = str_cstr(a, str_from_cstr(resolved));
    }
    UNUSED(sealed); // Landlock cannot keep them closed
    UNUSED(nsealed);
    char *tmp_var[] = {str_cstr(a, str_fmt(a, "TMPDIR=%s", c->tmpdir)), NULL};
    char **env = process_environment(a, tmp_var, spec->env);
    u32 given = 0;
    while (spec->argv && spec->argv[given]) given++;
    const char **argv = arena_alloc_n(a, const char *, given + 8);
    u32 argc = 0;
    const char *program = spec->argv ? find_program(a, spec->argv[0]) : NULL;
    if (spec->argv && !program) {
        *error = "there is no such program";
        goto fail;
    }
    // Its input waits in its own temporary folder: a pipe would need someone to keep it fed.
    char *input_path = NULL;
    if (spec->input.len) {
        input_path = str_cstr(a, str_fmt(a, "%s/.wye-input", c->tmpdir));
        if (!os_write_file(input_path, spec->input)) {
            *error = "its input cannot be written";
            goto fail;
        }
    }
#ifdef __APPLE__
    char *kept[4];
    u32 nkept = 0;
    for (u32 i = 0; i < spec->protected_count && i < 4; i++) {
        char resolved[PATH_MAX];
        if (realpath(spec->protected_paths[i], resolved))
            kept[nkept++] = str_cstr(a, str_from_cstr(resolved));
    }
    char *profile = spec->confined ? mac_profile(a, dirs, ndirs, kept, nkept, reopened, nreopened,
                                                 sealed, nsealed, spec->network)
                                   : NULL;
    if (spec->confined && !profile) {
        *error = "a folder's name cannot be given to the sandbox";
        goto fail;
    }
    if (profile) {
        argv[argc++] = "/usr/bin/sandbox-exec";
        argv[argc++] = "-p";
        argv[argc++] = profile;
    }
#endif
    if (program) {
        argv[argc++] = program;
        for (u32 i = 1; i < given; i++) argv[argc++] = spec->argv[i];
    } else {
        argv[argc++] = "/bin/sh";
        argv[argc++] = "-c";
        argv[argc++] = spec->command;
    }
    argv[argc] = NULL;
#ifdef HAVE_LANDLOCK
    int dir_fds[COMMAND_WRITABLE_MAX + 1 + COMMAND_REOPENED_MAX], file_fds[3];
    static const char *const devices[] = {"/dev/null", "/dev/zero", "/dev/tty"};
    u32 nfds = 0;
    for (u32 i = 0; spec->confined && i < ndirs; i++) {
        dir_fds[nfds] = open(dirs[i], PATH_FD_FLAGS | O_CLOEXEC | O_DIRECTORY);
        if (dir_fds[nfds] >= 0) nfds++;
    }
    // Landlock takes folders: a file to write opens the folder it is in, unless it is one of the
    // files whose folder stays closed.
    u32 by_folder = spec->reopened_files < nreopened ? nreopened - spec->reopened_files : 0;
    for (u32 i = 0; spec->confined && i < by_folder; i++) {
        struct stat st;
        char *dir = reopened[i];
        if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
            dir = str_cstr(a, str_from_cstr(dir));
            char *slash = strrchr(dir, '/');
            if (slash && slash != dir) *slash = 0;
        }
        dir_fds[nfds] = open(dir, PATH_FD_FLAGS | O_CLOEXEC | O_DIRECTORY);
        if (dir_fds[nfds] >= 0) nfds++;
    }
    for (u32 i = 0; i < 3; i++)
        file_fds[i] = spec->confined ? open(devices[i], PATH_FD_FLAGS | O_CLOEXEC) : -1;
#endif
    int fds[2];
    process_lock();
    if (pipe(fds) != 0) {
        process_unlock();
        *error = "no pipe can be made";
        goto fail_fds;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        int in = open(input_path ? input_path : "/dev/null", O_RDONLY);
        if (in >= 0) dup2(in, 0);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        if (spec->cwd && chdir(spec->cwd) != 0) {
            static const char msg[] = "wye: the command's folder cannot be entered\n";
            ssize_t ignored = write(2, msg, sizeof msg - 1);
            (void)ignored;
            _exit(126);
        }
#ifdef HAVE_LANDLOCK
        if (spec->confined && !landlock_confine(dir_fds, nfds, file_fds, 3, spec->network)) {
            static const char msg[] = "wye: the sandbox could not be set up\n";
            ssize_t ignored = write(2, msg, sizeof msg - 1);
            (void)ignored;
            _exit(126);
        }
#endif
        execve(argv[0], (char *const *)argv, env);
        _exit(127);
    }
    close(fds[1]);
    process_unlock();
#ifdef HAVE_LANDLOCK
    for (u32 i = 0; i < nfds; i++) close(dir_fds[i]);
    for (u32 i = 0; i < 3; i++)
        if (file_fds[i] >= 0) close(file_fds[i]);
#endif
    if (pid < 0) {
        close(fds[0]);
        *error = "the command cannot be started";
        goto fail;
    }
    // Both sides set the group: whichever runs first, the kill finds it.
    setpgid(pid, pid);
    c->pid = pid;
    c->out_fd = fds[0];
    if (pthread_create(&c->reader, NULL, reader, c) != 0) {
        kill(-pid, SIGKILL);
        waitpid(pid, NULL, 0);
        close(fds[0]);
        *error = "no thread can be started";
        goto fail;
    }
    c->reading = true;
    scratch_end(scratch);
    return c;
fail_fds:
#ifdef HAVE_LANDLOCK
    for (u32 i = 0; i < nfds; i++) close(dir_fds[i]);
    for (u32 i = 0; i < 3; i++)
        if (file_fds[i] >= 0) close(file_fds[i]);
#endif
fail:
    if (c->tmpdir[0]) remove_tree(c->tmpdir);
    pthread_mutex_destroy(&c->lock);
    free(c);
    scratch_end(scratch);
    return NULL;
}

bool command_poll(Command *c, int *status) {
    if (!atomic_load(&c->ended)) return false;
    *status = c->status;
    return true;
}

bool command_timed_out(const Command *c) {
    return atomic_load(&((Command *)c)->ended) && c->timed_out;
}

Str command_output(Command *c, Arena *arena, bool *truncated) {
    pthread_mutex_lock(&c->lock);
    usize from = c->out.len > c->cap ? c->out.len - c->cap : 0;
    u64 dropped = c->dropped + from;
    // No output yet leaves the buffer without memory: no offset is applied to NULL.
    const char *out = c->out.items ? (const char *)c->out.items + from : NULL;
    Str kept = str_dup(arena, (Str){out, c->out.len - from});
    pthread_mutex_unlock(&c->lock);
    if (truncated) *truncated = dropped > 0;
    if (!dropped) return kept;
    return str_fmt(arena, "[%llu bytes of output before this are not kept]\n%.*s",
                   (unsigned long long)dropped, STR_ARG(kept));
}

void command_kill(Command *c) {
    if (c && c->pid > 0 && !atomic_load(&c->ended)) kill(-c->pid, SIGKILL);
}

void command_free(Command *c) {
    if (!c) return;
    command_kill(c);
    if (c->reading) pthread_join(c->reader, NULL);
    close(c->out_fd);
    remove_tree(c->tmpdir);
    array_free(&c->out);
    pthread_mutex_destroy(&c->lock);
    free(c);
}
