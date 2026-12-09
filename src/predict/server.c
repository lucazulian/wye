#include "predict/server.h"

#include "base/sha256.h"
#include "platform/os.h"
#include "platform/process.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define RESERVE_BYTES (2ull * 1000 * 1000 * 1000) // free space to leave after a model
#define START_WAIT_MS (180 * 1000)                // for a model to load
#define CRASH_LIMIT 5
#define CRASH_WINDOW_MS (180 * 1000)

struct PredictServer {
    char data_dir[1024];
    char mirror[1024];
    PredictSettings settings; // a copy; its lists are not used here
    PredictModel model;       // of the settings, or the test's
    bool has_model;
    void (*wake)(void *user);
    void *user;
    pthread_t thread;
    bool started;
    atomic_bool cancel;
    atomic_uint percent;
    atomic_bool unreachable;
    pthread_mutex_t mutex; // guards what follows
    pthread_cond_t cond;
    PredictSetup setup;
    PredictConfig config;
    // The thread's own.
    char server_bin[1100], model_path[1100], socket_path[104], log_path[1100], pid_path[1100];
    char lock_path[1100], users_path[1100];
    int users_fd;
    u64 crashes[CRASH_LIMIT];
    u32 crash_count;
};

static u64 now_ms(void) {
    return os_now_ns() / 1000000;
}

static void set_state(PredictServer *s, PredictSetupState state, const char *fmt, ...) {
    pthread_mutex_lock(&s->mutex);
    s->setup.state = state;
    s->setup.message[0] = 0;
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(s->setup.message, sizeof s->setup.message, fmt, ap);
        va_end(ap);
    }
    pthread_mutex_unlock(&s->mutex);
    if (s->wake) s->wake(s->user);
}

static bool cancelled(PredictServer *s) {
    return atomic_load(&s->cancel);
}

// Sleeps, less when asked to stop. False once cancelled.
static bool nap(PredictServer *s, u32 ms) {
    for (u32 done = 0; done < ms && !cancelled(s); done += 20) os_sleep_ms(20);
    return !cancelled(s);
}

static bool make_dirs(const char *path, mode_t last) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
        *p = '/';
    }
    if (mkdir(tmp, last) != 0 && errno != EEXIST) return false;
    return last != 0700 || chmod(tmp, 0700) == 0;
}

// --- downloads ----------------------------------------------------------------------------

bool predict_sha256_file(const char *path, char hex[65]) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    Sha256 sha;
    sha256_init(&sha);
    u8 *buf = malloc(MB(1));
    ASSERT(buf);
    ssize_t n;
    while ((n = read(fd, buf, MB(1))) > 0 || (n < 0 && errno == EINTR))
        if (n > 0) sha256_update(&sha, buf, (usize)n);
    free(buf);
    close(fd);
    if (n < 0) return false;
    sha256_finish(&sha, hex);
    return true;
}

// Runs a program and waits; the child ends when *cancel is set. `progress`, when given,
// is called a few times a second. Returns the exit code, -1 when it could not run or was
// stopped.
static int run(char *const argv[], atomic_bool *cancel, void (*progress)(void *), void *user) {
    process_lock();
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            dup2(null, 2);
        }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    process_unlock();
    if (pid < 0) return -1;
    for (;;) {
        int status;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (r < 0 && errno != EINTR) return -1;
        if (cancel && atomic_load(cancel)) {
            kill(pid, SIGTERM);
            waitpid(pid, &status, 0);
            return -1;
        }
        if (progress) progress(user);
        os_sleep_ms(50);
    }
}

typedef struct Progress {
    const char *part;
    u64 bytes;
    atomic_uint *percent;
} Progress;

static void fetch_progress(void *user) {
    Progress *p = user;
    struct stat st;
    if (!p->percent || !p->bytes || stat(p->part, &st) != 0) return;
    atomic_store(p->percent, (unsigned)MIN((u64)st.st_size * 100 / p->bytes, 100));
}

bool predict_fetch(const char *url, const char *dest, const char *sha256, u64 bytes, u64 need,
                   u64 free_space, atomic_bool *cancel, atomic_uint *percent, char *error,
                   usize cap) {
    char part[1200], dir[1200];
    snprintf(part, sizeof part, "%s.part", dest);
    snprintf(dir, sizeof dir, "%s", dest);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    struct stat st;
    u64 have = stat(part, &st) == 0 ? (u64)st.st_size : 0;
    if (need) {
        struct statvfs vfs;
        if (!free_space && statvfs(dir, &vfs) == 0)
            free_space = (u64)vfs.f_bavail * (u64)vfs.f_frsize;
        if (free_space && free_space + have < need) {
            snprintf(error, cap, "not enough disk space");
            return false;
        }
    }
    // What is there is longer than the file can be: it is not the start of it.
    if (bytes && have > bytes) unlink(part);
    bool is_file = !strncmp(url, "file://", 7);
    char *argv[] = {"curl",
                    "--fail",
                    "--location",
                    "--silent",
                    "--continue-at",
                    "-",
                    "--proto",
                    is_file ? "=file" : "=https",
                    "--proto-redir",
                    "=https",
                    "--connect-timeout",
                    "30",
                    // A stall, not a slow line, ends it: under 1 KB/s for a minute.
                    "--speed-limit",
                    "1024",
                    "--speed-time",
                    "60",
                    "--output",
                    part,
                    (char *)url,
                    NULL};
    Progress progress = {part, bytes, percent};
    bool whole = bytes && have == bytes; // only the check was left to do
    int code = whole ? 0 : run(argv, cancel, fetch_progress, &progress);
    if (cancel && atomic_load(cancel)) {
        snprintf(error, cap, "stopped");
        return false;
    }
    // 33: the server cannot resume; start over next time. 416: there was nothing left.
    if (code == 33) unlink(part);
    if (code != 0) {
        snprintf(error, cap, code == 127 ? "curl is not installed" : "the download failed");
        return false;
    }
    char hex[65];
    if (!predict_sha256_file(part, hex) || strcmp(hex, sha256) != 0) {
        // Never opened, never kept.
        unlink(part);
        snprintf(error, cap, "the download does not match its checksum");
        return false;
    }
    if (rename(part, dest) != 0) {
        snprintf(error, cap, "cannot write %s", dest);
        return false;
    }
    if (percent) atomic_store(percent, 100);
    return true;
}

static void models_dir(const char *data_dir, char *out, usize cap) {
    snprintf(out, cap, "%s/predict/models", data_dir);
}

bool predict_model_present(const char *data_dir, const PredictModel *model) {
    char path[1200];
    snprintf(path, sizeof path, "%s/predict/models/%s", data_dir, model->file);
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir;
}

u64 predict_delete_models(const char *data_dir) {
    char dir[1100];
    models_dir(data_dir, dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d) return 0;
    u64 freed = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        usize n = strlen(e->d_name);
        bool model = (n > 5 && !strcmp(e->d_name + n - 5, ".gguf")) ||
                     (n > 10 && !strcmp(e->d_name + n - 10, ".gguf.part"));
        if (!model) continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && unlink(path) == 0)
            freed += (u64)st.st_size;
    }
    closedir(d);
    return freed;
}

u64 predict_machine_memory(void) {
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? (u64)pages * (u64)size : 0;
}

// --- the server ---------------------------------------------------------------------------

// GET /health on the socket: 1 it answers and is ready, 0 it answers but is loading, -1
// nobody is there.
static int health(const char *socket_path) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", socket_path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    int result = -1;
    static const char request[] =
        "GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0 &&
        send(fd, request, sizeof request - 1, flags) == (ssize_t)(sizeof request - 1)) {
        char head[64] = "";
        usize got = 0;
        ssize_t n;
        while (got < sizeof head - 1 && (n = recv(fd, head + got, sizeof head - 1 - got, 0)) > 0)
            got += (usize)n;
        head[got] = 0;
        if (!strncmp(head, "HTTP/1.", 7)) result = strstr(head, " 200") == head + 8 ? 1 : 0;
    }
    close(fd);
    return result;
}

// Blocks until the lock is ours or the work is cancelled.
static int lock_file(PredictServer *s, const char *path, int how) {
    int fd = open(path, O_RDWR | O_CREAT, 0600);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    while (flock(fd, how | LOCK_NB) != 0) {
        if (errno != EWOULDBLOCK && errno != EINTR) {
            close(fd);
            return -1;
        }
        if (!nap(s, 100)) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static bool find_server(const char *dir, int depth, char *out, usize cap) {
    DIR *d = opendir(dir);
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISREG(st.st_mode) && !strcmp(e->d_name, "llama-server") && access(path, X_OK) == 0) {
            snprintf(out, cap, "%s", path);
            found = true;
        } else if (S_ISDIR(st.st_mode) && depth > 0) {
            found = find_server(path, depth - 1, out, cap);
        }
    }
    closedir(d);
    return found;
}

static const char *remote(PredictServer *s, const char *url, const char *file, char *buf,
                          usize cap) {
    if (!s->mirror[0]) return url;
    snprintf(buf, cap, "%s/%s", s->mirror, file);
    return buf;
}

static bool get_server(PredictServer *s) {
    if (s->settings.server_path[0]) {
        snprintf(s->server_bin, sizeof s->server_bin, "%s", s->settings.server_path);
        if (access(s->server_bin, X_OK) == 0) return true;
        set_state(s, PREDICT_SETUP_FAILED, "\"server_path\" is not a program");
        return false;
    }
    char dir[1100], error[160], url[1400];
    snprintf(dir, sizeof dir, "%s/predict/llama-" PREDICT_SERVER_VERSION, s->data_dir);
    if (find_server(dir, 4, s->server_bin, sizeof s->server_bin)) return true;
    if (!s->settings.download) {
        set_state(s, PREDICT_SETUP_FAILED, "llama-server is not downloaded and \"download\" is off");
        return false;
    }
    struct utsname un;
    const PredictServerBuild *build = uname(&un) == 0 ? predict_server_build(un.sysname, un.machine)
                                                      : NULL;
    if (!build) {
        set_state(s, PREDICT_SETUP_FAILED,
                  "no llama-server to download for this machine: set \"server_path\"");
        return false;
    }
    char archive[1300], lock[1300];
    snprintf(archive, sizeof archive, "%s/predict/%s", s->data_dir, build->file);
    snprintf(lock, sizeof lock, "%s/predict/server.lock", s->data_dir);
    if (!make_dirs(dir, 0755)) {
        set_state(s, PREDICT_SETUP_FAILED, "cannot write to %s", s->data_dir);
        return false;
    }
    // One window downloads; the others wait and find it there.
    int fd = lock_file(s, lock, LOCK_EX);
    if (fd < 0) return false;
    bool ok = find_server(dir, 4, s->server_bin, sizeof s->server_bin);
    if (!ok) {
        atomic_store(&s->percent, 0);
        pthread_mutex_lock(&s->mutex);
        s->setup.total_bytes = 0;
        pthread_mutex_unlock(&s->mutex);
        set_state(s, PREDICT_SETUP_DOWNLOADING, NULL);
        ok = predict_fetch(remote(s, build->url, build->file, url, sizeof url), archive,
                           build->sha256, 0, 0, 0, &s->cancel, NULL, error, sizeof error);
        if (ok) {
            char *argv[] = {"tar", "-xzf", archive, "-C", dir, NULL};
            ok = run(argv, &s->cancel, NULL, NULL) == 0 &&
                 find_server(dir, 4, s->server_bin, sizeof s->server_bin);
            if (!ok) snprintf(error, sizeof error, "cannot unpack llama-server");
            unlink(archive);
        }
        if (!ok && !cancelled(s)) set_state(s, PREDICT_SETUP_FAILED, "llama-server: %s", error);
    }
    close(fd);
    return ok;
}

static bool get_model(PredictServer *s) {
    if (!s->has_model) { // "custom" with a file of the person's own
        snprintf(s->model_path, sizeof s->model_path, "%s", s->settings.custom_model_path);
        FileInfo info = os_file_info(s->model_path);
        if (info.exists && !info.is_dir) return true;
        set_state(s, PREDICT_SETUP_FAILED, "\"model_path\" is not a file");
        return false;
    }
    char dir[1100], lock[1300], error[160], url[1400];
    models_dir(s->data_dir, dir, sizeof dir);
    snprintf(s->model_path, sizeof s->model_path, "%s/%s", dir, s->model.file);
    if (os_file_info(s->model_path).exists) return true;
    if (!s->settings.download) {
        set_state(s, PREDICT_SETUP_FAILED, "the model is not downloaded and \"download\" is off");
        return false;
    }
    if (!make_dirs(dir, 0755)) {
        set_state(s, PREDICT_SETUP_FAILED, "cannot write to %s", s->data_dir);
        return false;
    }
    snprintf(lock, sizeof lock, "%s.lock", s->model_path);
    int fd = lock_file(s, lock, LOCK_EX);
    if (fd < 0) return false;
    bool ok = os_file_info(s->model_path).exists;
    if (!ok) {
        atomic_store(&s->percent, 0);
        pthread_mutex_lock(&s->mutex);
        s->setup.total_bytes = s->model.bytes;
        pthread_mutex_unlock(&s->mutex);
        set_state(s, PREDICT_SETUP_DOWNLOADING, NULL);
        ok = predict_fetch(remote(s, s->model.url, s->model.file, url, sizeof url), s->model_path,
                           s->model.sha256, s->model.bytes, s->model.bytes + RESERVE_BYTES, 0,
                           &s->cancel, &s->percent, error, sizeof error);
        if (!ok && !cancelled(s)) set_state(s, PREDICT_SETUP_FAILED, "%s", error);
    }
    close(fd);
    unlink(lock);
    return ok;
}

// Where the socket, the locks and the log are. A socket's path has to fit an address.
static bool run_paths(PredictServer *s) {
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/run", s->data_dir);
    const char *name = s->setup.name;
    if (strlen(dir) + strlen(name) + 8 >= sizeof s->socket_path) {
        const char *tmp = getenv("TMPDIR");
        snprintf(dir, sizeof dir, "%s/wye-run-%u", tmp && *tmp ? tmp : "/tmp", (unsigned)getuid());
        if (strlen(dir) + strlen(name) + 8 >= sizeof s->socket_path)
            snprintf(dir, sizeof dir, "/tmp/wye-run-%u", (unsigned)getuid());
    }
    struct stat st;
    if (!make_dirs(dir, 0700) || stat(dir, &st) != 0 || st.st_uid != getuid() ||
        (st.st_mode & 077) != 0) {
        set_state(s, PREDICT_SETUP_FAILED, "cannot make a private folder for the server");
        return false;
    }
    snprintf(s->socket_path, sizeof s->socket_path, "%s/%s.sock", dir, name);
    snprintf(s->log_path, sizeof s->log_path, "%s/%s.log", dir, name);
    snprintf(s->pid_path, sizeof s->pid_path, "%s/%s.pid", dir, name);
    snprintf(s->lock_path, sizeof s->lock_path, "%s/%s.lock", dir, name);
    snprintf(s->users_path, sizeof s->users_path, "%s/%s.users", dir, name);
    return true;
}

// Starts a program that outlives this one, its output in a log. Returns its process id.
static pid_t spawn_server(char *const argv[], const char *log_path) {
    int pipefd[2];
    process_lock();
    if (pipe(pipefd) != 0) {
        process_unlock();
        return -1;
    }
    pid_t first = fork();
    if (first == 0) {
        // The server is nobody's child: this one leaves at once.
        setsid();
        pid_t second = fork();
        if (second == 0) {
            int null = open("/dev/null", O_RDONLY);
            int log = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (null >= 0) dup2(null, 0);
            if (log >= 0) {
                dup2(log, 1);
                dup2(log, 2);
            }
            for (int fd = 3; fd < 1024; fd++) close(fd);
            execv(argv[0], argv);
            _exit(127);
        }
        ssize_t w = write(pipefd[1], &second, sizeof second);
        UNUSED(w);
        _exit(0);
    }
    close(pipefd[1]);
    process_unlock();
    pid_t pid = -1;
    if (first > 0) {
        int status;
        if (read(pipefd[0], &pid, sizeof pid) != (ssize_t)sizeof pid) pid = -1;
        waitpid(first, &status, 0);
    }
    close(pipefd[0]);
    return pid;
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

// The server this file records, when it is still running: its process id, or 0. A
// server is the only member left of the process group it was started in, so a process
// with the recorded number that is in the recorded group is that server and nothing
// else, whatever its name is at the moment: a program that was just downloaded can take
// seconds to become llama-server, and is the same process all along.
static pid_t recorded_server(const char *pid_path) {
    FILE *f = fopen(pid_path, "r");
    if (!f) return 0;
    long pid = 0, group = 0;
    char program[256] = "";
    int n = fscanf(f, "%ld %255s %ld", &pid, program, &group);
    fclose(f);
    if (n != 3 || pid <= 1 || group <= 1) return 0;
    return getpgid((pid_t)pid) == (pid_t)group ? (pid_t)pid : 0;
}

// Ends the recorded server and waits for it to be gone.
static void kill_server(const char *pid_path) {
    pid_t pid = recorded_server(pid_path);
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    for (int i = 0; i < 100 && kill(pid, 0) == 0; i++) os_sleep_ms(20);
    if (kill(pid, 0) == 0) kill(pid, SIGKILL);
    for (int i = 0; i < 100 && kill(pid, 0) == 0; i++) os_sleep_ms(20);
}

static bool start_server(PredictServer *s) {
    int lock = lock_file(s, s->lock_path, LOCK_EX);
    if (lock < 0) return false;
    // Another window's server, or one that was started and is not listening yet: joined,
    // never doubled. Two servers would leave one that nothing knows how to stop.
    bool ok = health(s->socket_path) >= 0 || recorded_server(s->pid_path) > 0;
    if (!ok) {
        unlink(s->socket_path); // left by a server that is gone
        char *argv[] = {s->server_bin,
                        "-m",
                        s->model_path,
                        "-c",
                        "8192",
                        "-np",
                        "1",
                        "-ngl",
                        "99",
                        "--spec-type",
                        "ngram-simple",
                        "--host",
                        s->socket_path,
                        "--no-ui",
                        "--no-slots",
                        "--offline",
                        "--cache-ram",
                        "512",
                        "--sleep-idle-seconds",
                        "600",
                        NULL};
        pid_t pid = spawn_server(argv, s->log_path);
        ok = pid > 0;
        if (ok) {
            FILE *f = fopen(s->pid_path, "w");
            if (f) {
                fprintf(f, "%ld %s %ld\n%s\n%s\n", (long)pid, base_name(s->server_bin),
                        (long)getpgid(pid), PREDICT_SERVER_VERSION, s->model_path);
                fclose(f);
            }
        } else {
            set_state(s, PREDICT_SETUP_FAILED, "cannot start llama-server");
        }
    }
    close(lock);
    return ok;
}

// Waits for the model to load. False when the server went away, or it took too long.
static bool wait_ready(PredictServer *s) {
    u64 until = now_ms() + START_WAIT_MS, missing_since = 0;
    while (now_ms() < until) {
        int h = health(s->socket_path);
        if (h == 1) return true;
        if (h < 0) {
            // Not listening yet, or gone: gone when the process is.
            if (!missing_since) missing_since = now_ms();
            if (now_ms() - missing_since > 1500 && !recorded_server(s->pid_path)) return false;
        } else {
            missing_since = 0;
        }
        if (!nap(s, 100)) return false;
    }
    // Running, and of no use: it must not be there when the next one starts.
    kill_server(s->pid_path);
    return false;
}

static bool crashed_too_often(PredictServer *s) {
    u64 now = now_ms();
    if (s->crash_count == CRASH_LIMIT) {
        memmove(s->crashes, s->crashes + 1, (CRASH_LIMIT - 1) * sizeof(u64));
        s->crash_count--;
    }
    s->crashes[s->crash_count++] = now;
    return s->crash_count == CRASH_LIMIT && now - s->crashes[0] <= CRASH_WINDOW_MS;
}

static void server_run(PredictServer *s) {
    if (s->settings.custom_api_url[0] && !s->has_model) {
        // A server that is already running, on this machine: nothing to get or start.
        pthread_mutex_lock(&s->mutex);
        snprintf(s->config.url, sizeof s->config.url, "%s", s->settings.custom_api_url);
        snprintf(s->config.model, sizeof s->config.model, "%s", s->settings.custom_model);
        s->setup.sleeps = false;
        pthread_mutex_unlock(&s->mutex);
        set_state(s, PREDICT_SETUP_READY, NULL);
        return;
    }
    set_state(s, PREDICT_SETUP_STARTING, NULL);
    if (!get_server(s) || cancelled(s) || !get_model(s) || cancelled(s) || !run_paths(s))
        return;
    // Holding this says that a window is using the server.
    s->users_fd = lock_file(s, s->users_path, LOCK_SH);
    if (s->users_fd < 0) return;
    u32 backoff_ms = 0;
    for (;;) {
        set_state(s, PREDICT_SETUP_STARTING, NULL);
        if (backoff_ms && !nap(s, backoff_ms)) return;
        if (!start_server(s)) return;
        if (!wait_ready(s)) {
            if (cancelled(s)) return;
            if (crashed_too_often(s)) {
                set_state(s, PREDICT_SETUP_FAILED, "llama-server keeps stopping: see %s",
                          s->log_path);
                return;
            }
            backoff_ms = backoff_ms ? MIN(backoff_ms * 2, 60000) : 1000;
            continue;
        }
        pthread_mutex_lock(&s->mutex);
        snprintf(s->config.url, sizeof s->config.url, "http://localhost");
        snprintf(s->config.unix_socket, sizeof s->config.unix_socket, "%s", s->socket_path);
        s->setup.sleeps = true;
        pthread_mutex_unlock(&s->mutex);
        atomic_store(&s->unreachable, false);
        set_state(s, PREDICT_SETUP_READY, NULL);
        // Until someone says it does not answer.
        for (;;) {
            pthread_mutex_lock(&s->mutex);
            while (!atomic_load(&s->unreachable) && !cancelled(s))
                pthread_cond_wait(&s->cond, &s->mutex);
            pthread_mutex_unlock(&s->mutex);
            if (cancelled(s)) return;
            atomic_store(&s->unreachable, false);
            if (health(s->socket_path) >= 0) continue;
            // Gone, or there and deaf: either way the next one starts alone.
            kill_server(s->pid_path);
            break;
        }
        if (crashed_too_often(s)) {
            set_state(s, PREDICT_SETUP_FAILED, "llama-server keeps stopping: see %s", s->log_path);
            return;
        }
        backoff_ms = backoff_ms ? MIN(backoff_ms * 2, 60000) : 1000;
    }
}

static void *server_thread(void *arg) {
    server_run(arg);
    scratch_release(); // whatever the calls above took from this thread's scratch arena
    return NULL;
}

PredictServer *predict_server_start(const PredictServerOptions *o) {
    PredictServer *s = calloc(1, sizeof *s);
    ASSERT(s);
    snprintf(s->data_dir, sizeof s->data_dir, "%s", o->data_dir ? o->data_dir : "");
    snprintf(s->mirror, sizeof s->mirror, "%s", o->mirror ? o->mirror : "");
    s->settings = *o->settings;
    s->settings.disabled_languages = s->settings.disabled_globs = NULL;
    s->settings.language_count = s->settings.glob_count = 0;
    s->wake = o->wake;
    s->user = o->user;
    s->users_fd = -1;
    pthread_mutex_init(&s->mutex, NULL);
    pthread_cond_init(&s->cond, NULL);
    const PredictModel *model =
        o->model ? o->model : predict_model_find(str_from_cstr(s->settings.model));
    snprintf(s->setup.name, sizeof s->setup.name, "%s", s->settings.model);
    s->config.format = s->settings.custom_format;
    s->config.max_prompt_tokens = s->settings.custom_max_prompt_tokens;
    s->config.debounce_ms = s->settings.custom_debounce_ms;
    if (model) {
        s->model = *model;
        s->has_model = true;
        snprintf(s->setup.name, sizeof s->setup.name, "%s", model->name);
        s->config.format = model->format;
        s->config.max_prompt_tokens = model->max_prompt_tokens;
        s->config.debounce_ms = model->debounce_ms;
    }
    snprintf(s->config.name, sizeof s->config.name, "%s", s->setup.name);
    s->setup.state = PREDICT_SETUP_STARTING;
    if (!s->data_dir[0] && !s->settings.custom_api_url[0]) {
        s->setup.state = PREDICT_SETUP_FAILED;
        snprintf(s->setup.message, sizeof s->setup.message, "there is no data folder");
        return s;
    }
    s->started = pthread_create(&s->thread, NULL, server_thread, s) == 0;
    if (!s->started) {
        s->setup.state = PREDICT_SETUP_FAILED;
        snprintf(s->setup.message, sizeof s->setup.message, "cannot start a thread");
    }
    return s;
}

void predict_server_poll(PredictServer *s, PredictSetup *setup, PredictConfig *config) {
    pthread_mutex_lock(&s->mutex);
    *setup = s->setup;
    setup->percent = atomic_load(&s->percent);
    if (config) *config = s->config;
    pthread_mutex_unlock(&s->mutex);
}

void predict_server_unreachable(PredictServer *s) {
    pthread_mutex_lock(&s->mutex);
    atomic_store(&s->unreachable, true);
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mutex);
}

const char *predict_server_log(const PredictServer *s) {
    return s->log_path;
}

void predict_server_stop(PredictServer *s) {
    if (!s) return;
    pthread_mutex_lock(&s->mutex);
    atomic_store(&s->cancel, true);
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mutex);
    if (s->started) pthread_join(s->thread, NULL);
    if (s->users_fd >= 0) {
        // Alone with the server: it has no one left to answer.
        if (flock(s->users_fd, LOCK_EX | LOCK_NB) == 0) {
            kill_server(s->pid_path);
            unlink(s->socket_path);
            unlink(s->pid_path);
        }
        close(s->users_fd);
    }
    pthread_mutex_destroy(&s->mutex);
    pthread_cond_destroy(&s->cond);
    free(s);
}
