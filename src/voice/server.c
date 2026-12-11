#include "voice/server.h"

#include "platform/os.h"
#include "platform/process.h"
#include "predict/server.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#define RESERVE_BYTES (1ull * 1000 * 1000 * 1000) // free space to leave after a model
#define START_WAIT_MS (120 * 1000)                // for a model to load
#define CRASH_LIMIT 3
#define CRASH_WINDOW_MS (180 * 1000)

struct VoiceServer {
    char data_dir[1024];
    char mirror[1024];
    VoiceSettings settings;     // a copy; its phrases are not used here
    VoiceServerOptions options; // a copy, for what tests replace; its strings are not used
    void (*wake)(void *user);
    void *user;
    pthread_t thread;
    bool started;
    atomic_bool cancel;
    atomic_bool unreachable;
    atomic_uint percent;
    pthread_mutex_t mutex; // guards setup and url
    pthread_cond_t cond;
    VoiceSetup setup;
    char url[128];
    // The thread's own.
    char server_bin[1100], model_path[1100], log_path[1100];
    pid_t pid;
    u16 port;
    u64 crashes[CRASH_LIMIT];
    u32 crash_count;
};

static u64 now_ms(void) {
    return os_now_ns() / 1000000;
}

static void set_state(VoiceServer *s, VoiceSetupState state, const char *fmt, ...) {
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

static bool cancelled(VoiceServer *s) {
    return atomic_load(&s->cancel);
}

static bool nap(VoiceServer *s, u32 ms) {
    for (u32 done = 0; done < ms && !cancelled(s); done += 20) os_sleep_ms(20);
    return !cancelled(s);
}

static bool make_dirs(const char *path) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
        *p = '/';
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST;
}

bool voice_model_present(const char *data_dir, const VoiceModel *model) {
    char path[1200];
    snprintf(path, sizeof path, "%s/voice/models/%s", data_dir, model->file);
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir;
}

u64 voice_delete_models(const char *data_dir) {
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/voice/models", data_dir);
    DIR *d = opendir(dir);
    if (!d) return 0;
    u64 freed = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        usize n = strlen(e->d_name);
        bool model =
            !strncmp(e->d_name, "ggml-", 5) && ((n > 4 && !strcmp(e->d_name + n - 4, ".bin")) ||
                                                (n > 9 && !strcmp(e->d_name + n - 9, ".bin.part")));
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

// --- getting whisper-server ---------------------------------------------------------------

// Runs a program to its end, its output appended to a log, in a group of its own so that a
// cancel ends what it started too (cmake starts the compilers). The exit code, or -1 when it
// could not run or was stopped.
static int run(char *const argv[], const char *log_path, atomic_bool *cancel) {
    process_lock();
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        int null = open("/dev/null", O_RDONLY);
        int log = log_path ? open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0600) : -1;
        if (null >= 0) dup2(null, 0);
        if (log < 0) log = open("/dev/null", O_WRONLY);
        if (log >= 0) {
            dup2(log, 1);
            dup2(log, 2);
        }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    process_unlock();
    if (pid < 0) return -1;
    setpgid(pid, pid);
    for (;;) {
        int status;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (r < 0 && errno != EINTR) return -1;
        if (cancel && atomic_load(cancel)) {
            kill(-pid, SIGTERM);
            waitpid(pid, &status, 0);
            return -1;
        }
        os_sleep_ms(50);
    }
}

// Removes a folder Wye made, and what is in it; links are removed, never followed.
static void remove_tree(const char *dir) {
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char path[1400];
            snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
            struct stat st;
            if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
                remove_tree(path);
            else
                unlink(path);
        }
        closedir(d);
    }
    rmdir(dir);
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
        if (S_ISREG(st.st_mode) && !strcmp(e->d_name, "whisper-server") &&
            access(path, X_OK) == 0) {
            snprintf(out, cap, "%s", path);
            found = true;
        } else if (S_ISDIR(st.st_mode) && depth > 0) {
            found = find_server(path, depth - 1, out, cap);
        }
    }
    closedir(d);
    return found;
}

static void installed_dir(const char *data_dir, char *out, usize cap) {
    snprintf(out, cap, "%s/voice/whisper-" VOICE_SERVER_VERSION, data_dir);
}

// The release build for this machine, the test's, or NULL.
static const VoiceServerBuild *release_build(const VoiceServerOptions *o) {
    if (o->build) return o->build;
    if (o->no_release) return NULL;
    struct utsname un;
    return uname(&un) == 0 ? voice_server_build(un.sysname, un.machine) : NULL;
}

void voice_server_plan(const VoiceServerOptions *o, VoicePlan *out) {
    *out = (VoicePlan){0};
    const VoiceSettings *s = o->settings;
    char dir[1100], found[1400];
    installed_dir(o->data_dir, dir, sizeof dir);
    ArenaMark scratch = scratch_begin(NULL);
    if (s->server_path[0]) {
        out->way = VOICE_WAY_GIVEN;
    } else if (find_server(dir, 3, found, sizeof found)) {
        out->way = VOICE_WAY_INSTALLED;
    } else if (!o->no_path && process_find(scratch.arena, "whisper-server")) {
        out->way = VOICE_WAY_FOUND;
    } else if (!s->download) {
        out->way = VOICE_WAY_NONE;
    } else if (release_build(o)) {
        out->way = VOICE_WAY_DOWNLOAD;
        out->server_bytes = release_build(o)->bytes;
    } else if (process_find(scratch.arena, o->cmake ? o->cmake : "cmake")) {
        out->way = VOICE_WAY_BUILD;
        out->server_bytes = (o->source ? o->source : voice_server_source())->bytes;
    } else {
        out->way = VOICE_WAY_NONE;
    }
    scratch_end(scratch);
    const VoiceModel *m = voice_model_find(str_from_cstr(s->model));
    if (!s->model_path[0] && m && !voice_model_present(o->data_dir, m)) out->model_bytes = m->bytes;
}

static const char *remote(VoiceServer *s, const VoiceServerBuild *b, char *buf, usize cap) {
    if (!s->mirror[0]) return b->url;
    snprintf(buf, cap, "%s/%s", s->mirror, b->file);
    return buf;
}

// Downloads the release build for this machine and unpacks it where it is kept.
static bool download_server(VoiceServer *s, const VoiceServerBuild *b, const char *dir) {
    char archive[1300], url[1400], error[160];
    snprintf(archive, sizeof archive, "%s/voice/%s", s->data_dir, b->file);
    atomic_store(&s->percent, 0);
    set_state(s, VOICE_SETUP_DOWNLOADING, "whisper-server");
    if (!predict_fetch(remote(s, b, url, sizeof url), archive, b->sha256, b->bytes, b->bytes * 4, 0,
                       &s->cancel, &s->percent, error, sizeof error)) {
        if (!cancelled(s)) set_state(s, VOICE_SETUP_FAILED, "whisper-server: %s", error);
        return false;
    }
    char *argv[] = {"tar", "-xzf", archive, "-C", (char *)dir, NULL};
    bool ok = make_dirs(dir) && run(argv, NULL, &s->cancel) == 0 &&
              find_server(dir, 3, s->server_bin, sizeof s->server_bin);
    unlink(archive);
    if (!ok && !cancelled(s)) set_state(s, VOICE_SETUP_FAILED, "cannot unpack whisper-server");
    return ok;
}

// Downloads the source of whisper.cpp and compiles whisper-server alone, linked statically
// so that it needs nothing beside it. About a minute; what the compilers say goes to a log.
static bool build_server(VoiceServer *s, const VoiceServerBuild *src, const char *cmake,
                         const char *dir) {
    char voice[1100], archive[1300], source[1200], build[1200], log[1200], url[1400];
    char error[160];
    snprintf(voice, sizeof voice, "%s/voice", s->data_dir);
    snprintf(archive, sizeof archive, "%s/%s", voice, src->file);
    snprintf(source, sizeof source, "%s/source", voice);
    snprintf(build, sizeof build, "%s/build", voice);
    snprintf(log, sizeof log, "%s/whisper-build.log", voice);
    unlink(log);
    atomic_store(&s->percent, 0);
    set_state(s, VOICE_SETUP_DOWNLOADING, "whisper.cpp's source");
    if (!predict_fetch(remote(s, src, url, sizeof url), archive, src->sha256, src->bytes,
                       src->bytes * 30, 0, &s->cancel, &s->percent, error, sizeof error)) {
        if (!cancelled(s)) set_state(s, VOICE_SETUP_FAILED, "whisper.cpp's source: %s", error);
        return false;
    }
    remove_tree(source);
    remove_tree(build);
    bool ok = make_dirs(source);
    char *untar[] = {"tar", "-xzf", archive, "-C", source, NULL};
    ok = ok && run(untar, log, &s->cancel) == 0;
    unlink(archive);
    if (!ok) {
        if (!cancelled(s)) set_state(s, VOICE_SETUP_FAILED, "cannot unpack whisper.cpp's source");
        remove_tree(source);
        return false;
    }
    set_state(s, VOICE_SETUP_BUILDING, NULL);
    char top[1300], jobs[16];
    snprintf(top, sizeof top, "%s/%s", source, src->top);
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    snprintf(jobs, sizeof jobs, "%ld", CLAMP(cpus, 1, 16));
    char *configure[] = {(char *)cmake,
                         "-S",
                         top,
                         "-B",
                         build,
                         "-DCMAKE_BUILD_TYPE=Release",
                         "-DBUILD_SHARED_LIBS=OFF",
                         "-DWHISPER_BUILD_TESTS=OFF",
                         "-DWHISPER_BUILD_EXAMPLES=ON",
                         "-DWHISPER_BUILD_SERVER=ON",
                         "-DWHISPER_SDL2=OFF",
                         "-DWHISPER_CURL=OFF",
                         NULL};
    char *compile[] = {(char *)cmake,    "--build", build, "--target",
                       "whisper-server", "-j",      jobs,  NULL};
    char made[1300];
    snprintf(made, sizeof made, "%s/bin/whisper-server", build);
    ok = run(configure, log, &s->cancel) == 0 && run(compile, log, &s->cancel) == 0 &&
         access(made, X_OK) == 0 && make_dirs(dir);
    if (ok) {
        snprintf(s->server_bin, sizeof s->server_bin, "%s/whisper-server", dir);
        ok = rename(made, s->server_bin) == 0;
    }
    remove_tree(source);
    remove_tree(build);
    if (!ok && !cancelled(s))
        set_state(s, VOICE_SETUP_FAILED, "whisper-server did not build: see %s", log);
    return ok;
}

static int lock_file(VoiceServer *s, const char *path) {
    int fd = open(path, O_RDWR | O_CREAT, 0600);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if ((errno != EWOULDBLOCK && errno != EINTR) || !nap(s, 100)) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static bool get_server(VoiceServer *s) {
    if (s->settings.server_path[0]) {
        snprintf(s->server_bin, sizeof s->server_bin, "%s", s->settings.server_path);
        if (access(s->server_bin, X_OK) == 0) return true;
        set_state(s, VOICE_SETUP_FAILED, "\"server_path\" is not a program");
        return false;
    }
    char dir[1100];
    installed_dir(s->data_dir, dir, sizeof dir);
    if (find_server(dir, 3, s->server_bin, sizeof s->server_bin)) return true;
    ArenaMark scratch = scratch_begin(NULL);
    char *found = s->options.no_path ? NULL : process_find(scratch.arena, "whisper-server");
    if (found) snprintf(s->server_bin, sizeof s->server_bin, "%s", found);
    char *cmake = process_find(scratch.arena, s->options.cmake ? s->options.cmake : "cmake");
    char cmake_path[1100] = "";
    if (cmake) snprintf(cmake_path, sizeof cmake_path, "%s", cmake);
    scratch_end(scratch);
    if (found) return true;
    if (!s->settings.download) {
        set_state(s, VOICE_SETUP_FAILED, "whisper-server is not installed and \"download\" is off");
        return false;
    }
    const VoiceServerBuild *release = release_build(&s->options);
    if (!release && !cmake_path[0]) {
        set_state(s, VOICE_SETUP_FAILED,
                  "whisper-server is not installed, and building it needs cmake: brew install "
                  "whisper.cpp, or set \"server_path\"");
        return false;
    }
    char voice[1100], lock[1200];
    snprintf(voice, sizeof voice, "%s/voice", s->data_dir);
    snprintf(lock, sizeof lock, "%s/server.lock", voice);
    if (!make_dirs(voice)) {
        set_state(s, VOICE_SETUP_FAILED, "cannot write to %s", voice);
        return false;
    }
    // One window gets it; the others wait, and find it there.
    int fd = lock_file(s, lock);
    if (fd < 0) return false;
    bool ok = find_server(dir, 3, s->server_bin, sizeof s->server_bin);
    if (!ok && release) ok = download_server(s, release, dir);
    if (!ok && !release && !cancelled(s))
        ok = build_server(s, s->options.source ? s->options.source : voice_server_source(),
                          cmake_path, dir);
    close(fd);
    return ok;
}

// --- the model ---------------------------------------------------------------------------

static bool get_model(VoiceServer *s) {
    if (s->settings.model_path[0]) {
        snprintf(s->model_path, sizeof s->model_path, "%s", s->settings.model_path);
        FileInfo info = os_file_info(s->model_path);
        if (info.exists && !info.is_dir) return true;
        set_state(s, VOICE_SETUP_FAILED, "\"model_path\" is not a file");
        return false;
    }
    const VoiceModel *m = voice_model_find(str_from_cstr(s->settings.model));
    if (!m) {
        set_state(s, VOICE_SETUP_FAILED, "there is no model \"%s\"", s->settings.model);
        return false;
    }
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/voice/models", s->data_dir);
    snprintf(s->model_path, sizeof s->model_path, "%s/%s", dir, m->file);
    if (os_file_info(s->model_path).exists) return true;
    if (!s->settings.download) {
        set_state(s, VOICE_SETUP_FAILED, "the model is not downloaded and \"download\" is off");
        return false;
    }
    if (!make_dirs(dir)) {
        set_state(s, VOICE_SETUP_FAILED, "cannot write to %s", dir);
        return false;
    }
    char url[1400], error[160];
    if (s->mirror[0])
        snprintf(url, sizeof url, "%s/%s", s->mirror, m->file);
    else
        snprintf(url, sizeof url, "%s", m->url);
    atomic_store(&s->percent, 0);
    set_state(s, VOICE_SETUP_DOWNLOADING, "the model %s", m->name);
    bool ok = predict_fetch(url, s->model_path, m->sha256, m->bytes, m->bytes + RESERVE_BYTES, 0,
                            &s->cancel, &s->percent, error, sizeof error);
    if (!ok && !cancelled(s)) set_state(s, VOICE_SETUP_FAILED, "%s: %s", m->name, error);
    return ok;
}

// --- the server -------------------------------------------------------------------------

// A port on 127.0.0.1 that nothing listens on now.
static u16 free_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    u16 port = 0;
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0 &&
        getsockname(fd, (struct sockaddr *)&addr, &len) == 0)
        port = ntohs(addr.sin_port);
    close(fd);
    return port;
}

// GET /health: 1 ready, 0 it answers but is loading, -1 nobody is there. A server too old
// to have /health answers 404, and only listens once its model is loaded.
static int health(u16 port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    struct sockaddr_in addr = {
        .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    static const char request[] =
        "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    int result = -1;
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0 &&
        send(fd, request, sizeof request - 1, flags) == (ssize_t)(sizeof request - 1)) {
        char head[64] = "";
        usize got = 0;
        ssize_t n;
        while (got < sizeof head - 1 && (n = recv(fd, head + got, sizeof head - 1 - got, 0)) > 0)
            got += (usize)n;
        head[got] = 0;
        if (!strncmp(head, "HTTP/1.", 7))
            result = strstr(head, " 200") == head + 8 || strstr(head, " 404") == head + 8 ? 1 : 0;
    }
    close(fd);
    return result;
}

static bool child_alive(VoiceServer *s) {
    if (s->pid <= 0) return false;
    int status;
    pid_t r = waitpid(s->pid, &status, WNOHANG);
    if (r == 0) return true;
    if (r == s->pid || (r < 0 && errno == ECHILD)) s->pid = 0;
    return s->pid > 0;
}

static void kill_child(VoiceServer *s) {
    if (s->pid <= 0) return;
    kill(-s->pid, SIGTERM); // its group: whatever it started goes too
    for (int i = 0; i < 100 && child_alive(s); i++) os_sleep_ms(20);
    if (s->pid > 0) {
        kill(-s->pid, SIGKILL);
        int status;
        waitpid(s->pid, &status, 0);
        s->pid = 0;
    }
}

static bool spawn(VoiceServer *s) {
    char port[16];
    snprintf(port, sizeof port, "%u", s->port);
    // A release build keeps its shared libraries beside the program.
    char libs[1200];
    snprintf(libs, sizeof libs, "LD_LIBRARY_PATH=%s", s->server_bin);
    char *slash = strrchr(libs, '/');
    if (slash) *slash = 0;
    char *extra[] = {libs, NULL};
    ArenaMark scratch = scratch_begin(NULL);
    char **env = process_environment(scratch.arena, extra, NULL);
    char *argv[] = {s->server_bin, "-m", s->model_path,        "--host", "127.0.0.1", "--port",
                    port,          "-l", s->settings.language, NULL};
    process_lock();
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        int null = open("/dev/null", O_RDONLY);
        int log = open(s->log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (null >= 0) dup2(null, 0);
        if (log >= 0) {
            dup2(log, 1);
            dup2(log, 2);
        }
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execve(argv[0], argv, env);
        _exit(127);
    }
    process_unlock();
    scratch_end(scratch);
    if (pid < 0) {
        set_state(s, VOICE_SETUP_FAILED, "cannot start whisper-server");
        return false;
    }
    os_child_named((int)pid, "Voice input");
    setpgid(pid, pid); // also here: whichever of the two runs first
    s->pid = pid;
    return true;
}

// Waits for the model to load. False when the server left, or took too long.
static bool wait_ready(VoiceServer *s) {
    u64 until = now_ms() + START_WAIT_MS;
    while (now_ms() < until) {
        int h = health(s->port);
        if (h == 1) return true;
        if (h < 0 && !child_alive(s)) return false;
        if (!nap(s, 100)) return false;
    }
    kill_child(s);
    return false;
}

static bool crashed_too_often(VoiceServer *s) {
    u64 now = now_ms();
    if (s->crash_count == CRASH_LIMIT) {
        memmove(s->crashes, s->crashes + 1, (CRASH_LIMIT - 1) * sizeof(u64));
        s->crash_count--;
    }
    s->crashes[s->crash_count++] = now;
    return s->crash_count == CRASH_LIMIT && now - s->crashes[0] <= CRASH_WINDOW_MS;
}

static void server_run(VoiceServer *s) {
    set_state(s, VOICE_SETUP_STARTING, NULL);
    if (!get_server(s) || cancelled(s) || !get_model(s) || cancelled(s)) return;
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/voice", s->data_dir);
    if (!make_dirs(dir)) {
        set_state(s, VOICE_SETUP_FAILED, "cannot write to %s", dir);
        return;
    }
    for (;;) {
        set_state(s, VOICE_SETUP_STARTING, NULL);
        s->port = free_port();
        if (!s->port) {
            set_state(s, VOICE_SETUP_FAILED, "no free port on 127.0.0.1");
            return;
        }
        if (!spawn(s)) return;
        if (wait_ready(s)) {
            pthread_mutex_lock(&s->mutex);
            snprintf(s->url, sizeof s->url, "http://127.0.0.1:%u/inference", s->port);
            pthread_mutex_unlock(&s->mutex);
            atomic_store(&s->unreachable, false);
            set_state(s, VOICE_SETUP_READY, NULL);
            // Until a request fails and the server is found gone.
            for (;;) {
                pthread_mutex_lock(&s->mutex);
                while (!atomic_load(&s->unreachable) && !cancelled(s))
                    pthread_cond_wait(&s->cond, &s->mutex);
                pthread_mutex_unlock(&s->mutex);
                if (cancelled(s)) return;
                atomic_store(&s->unreachable, false);
                if (child_alive(s) && health(s->port) >= 0) continue;
                break;
            }
            pthread_mutex_lock(&s->mutex);
            s->url[0] = 0;
            pthread_mutex_unlock(&s->mutex);
        }
        kill_child(s);
        if (cancelled(s)) return;
        if (crashed_too_often(s)) {
            set_state(s, VOICE_SETUP_FAILED, "whisper-server keeps stopping: see %s", s->log_path);
            return;
        }
        if (!nap(s, 500)) return;
    }
}

static void *server_thread(void *arg) {
    server_run(arg);
    scratch_release();
    return NULL;
}

VoiceServer *voice_server_start(const VoiceServerOptions *o) {
    VoiceServer *s = calloc(1, sizeof *s);
    ASSERT(s);
    snprintf(s->data_dir, sizeof s->data_dir, "%s", o->data_dir ? o->data_dir : "");
    snprintf(s->mirror, sizeof s->mirror, "%s", o->mirror ? o->mirror : "");
    s->settings = *o->settings;
    s->settings.phrases = NULL;
    s->settings.phrase_count = 0;
    s->wake = o->wake;
    s->user = o->user;
    s->options = *o;
    s->options.data_dir = s->options.mirror = NULL;
    s->options.settings = NULL;
    pthread_mutex_init(&s->mutex, NULL);
    pthread_cond_init(&s->cond, NULL);
    s->setup.state = VOICE_SETUP_STARTING;
    snprintf(s->log_path, sizeof s->log_path, "%s/voice/whisper-server.log", s->data_dir);
    if (!s->data_dir[0]) {
        s->setup.state = VOICE_SETUP_FAILED;
        snprintf(s->setup.message, sizeof s->setup.message, "there is no data folder");
        return s;
    }
    s->started = pthread_create(&s->thread, NULL, server_thread, s) == 0;
    if (!s->started) {
        s->setup.state = VOICE_SETUP_FAILED;
        snprintf(s->setup.message, sizeof s->setup.message, "cannot start a thread");
    }
    return s;
}

void voice_server_poll(VoiceServer *s, VoiceSetup *setup, char *url, usize cap) {
    pthread_mutex_lock(&s->mutex);
    *setup = s->setup;
    setup->percent = atomic_load(&s->percent);
    if (url) snprintf(url, cap, "%s", setup->state == VOICE_SETUP_READY ? s->url : "");
    pthread_mutex_unlock(&s->mutex);
}

void voice_server_unreachable(VoiceServer *s) {
    pthread_mutex_lock(&s->mutex);
    atomic_store(&s->unreachable, true);
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mutex);
}

const char *voice_server_log(const VoiceServer *s) {
    return s->log_path;
}

void voice_server_stop(VoiceServer *s) {
    if (!s) return;
    pthread_mutex_lock(&s->mutex);
    atomic_store(&s->cancel, true);
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mutex);
    if (s->started) pthread_join(s->thread, NULL);
    kill_child(s);
    pthread_mutex_destroy(&s->mutex);
    pthread_cond_destroy(&s->cond);
    free(s);
}
