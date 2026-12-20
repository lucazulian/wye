#include "docker/podman.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/json.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MS (1000000ull)
#define OUTPUT_MAX MB(1)       // what podman machine inspect prints
#define START_TIMEOUT_MS 30000 // for the service's socket to appear
#define SOCKET_POLL_MS 50
#define SAID_MAX 300       // mutate: ignore (how much of a line podman wrote goes in a message)
#define STOP_GRACE_MS 1000 // mutate: ignore (how long a child has to end, not whether it does)

PodmanMachine podman_machine_socket(Str json, char *path, usize path_cap, char *name,
                                    usize name_cap) {
    ASSERT(path_cap > 1 && name_cap > 1);
    path[0] = name[0] = 0;
    ArenaMark scratch = scratch_begin(NULL);
    JsonValue *root = json_parse(scratch.arena, json, NULL);
    PodmanMachine result = PODMAN_MACHINE_NONE;
    for (u32 i = 0; root && root->type == JSON_ARRAY && i < root->item_count; i++) {
        const JsonValue *m = root->items[i];
        if (!m || m->type != JSON_OBJECT) continue;
        // Cut to fit on a UTF-8 boundary, and cleaned: it goes into a message.
        Str machine =
            utf8_clean_line(scratch.arena, json_str(json_get(m, "Name"), S("")), name_cap - 1);
        Str state = json_str(json_get(m, "State"), S(""));
        Str socket = json_str(json_path(m, "ConnectionInfo.PodmanSocket.Path"), S(""));
        bool clean = str_eq(utf8_clean_line(scratch.arena, socket, socket.len), socket);
        if (str_eq(state, S("running")) && socket.len && socket.ptr[0] == '/' && clean &&
            socket.len < path_cap) {
            snprintf(path, path_cap, "%.*s", STR_ARG(socket));
            snprintf(name, name_cap, "%.*s", STR_ARG(machine));
            result = PODMAN_MACHINE_RUNNING;
            break;
        }
        if (result == PODMAN_MACHINE_NONE) {
            snprintf(name, name_cap, "%.*s", STR_ARG(machine));
            result = PODMAN_MACHINE_STOPPED;
        }
    }
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory, nothing else)
    return result;
}

struct PodmanService {
    char program[1024];
    char dir[64]; // the private folder: the service's socket and the logs
    // The service's own socket, short: a Unix socket's path is at most 104 bytes on macOS.
    char own[128];
    char socket[1024]; // the answer: a machine's socket, or own
    char why[256];
    char error[512];
    void (*wake)(void *user);
    void *user;
    PodmanServiceState state;
    Process *child; // podman machine inspect, then podman system service
    ByteBuf out;
    u64 deadline_ns;
};

static void no_wake(void *user) {
    UNUSED(user);
}

static void log_path(const PodmanService *s, const char *name, char *out, usize cap) {
    snprintf(out, cap, "%s/%s.log", s->dir, name);
}

// The last line podman wrote on stderr that says something.
static void child_said(const PodmanService *s, const char *name, char *out, usize cap) {
    char path[128];
    log_path(s, name, path, sizeof path);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = {0};
    out[0] = 0; // mutate: ignore (process_start makes the log, so it is always read)
    if (os_read_file(scratch.arena, path, &text)) {
        text = str_trim(text);
        usize nl = text.len;
        while (nl > 0 && text.ptr[nl - 1] != '\n') nl--;
        Str last = utf8_clean_line(scratch.arena, str_sub(text, nl, text.len), SAID_MAX);
        snprintf(out, cap, "%.*s", STR_ARG(last));
    }
    scratch_end(scratch); // mutate: ignore (see podman_machine_socket)
}

static void stop_child(PodmanService *s) {
    if (s->child) process_stop(s->child, STOP_GRACE_MS);
    s->child = NULL;
}

static void fail(PodmanService *s, const char *message) {
    stop_child(s); // mutate: ignore (podman_service_free stops it too: only when it ends changes)
    s->state = PODMAN_FAILED;
    snprintf(s->error, sizeof s->error, "%s", message);
}

static Process *start_podman(PodmanService *s, char *const *args, const char *log_name) {
    char log[128];
    log_path(s, log_name, log, sizeof log);
    char *argv[8];
    u32 n = 0;
    argv[n++] = s->program;
    for (u32 i = 0; args[i] && n < ARRAY_LEN(argv) - 1; i++) // mutate: ignore (callers pass four)
        argv[n++] = args[i];
    argv[n] = NULL;
    Process *p = process_start(argv, NULL, log, s->wake, s->user);
    if (!p) {
        char message[1200];
        snprintf(message, sizeof message,
                 "podman could not be started (%s): install it, or name it in "
                 "\"podman\": {\"program\": \"/path/to/podman\"}",
                 s->program);
        fail(s, message);
        return NULL;
    }
    os_child_named(process_pid(p), "podman"); // mutate: ignore (a name for the system's tools)
    return p;
}

static void start_service(PodmanService *s, u64 now_ns) {
    s->state = PODMAN_STARTING;
    char address[160];
    snprintf(address, sizeof address, "unix://%s", s->own);
    // --time=0: the service never ends by itself; it ends with the tab.
    char *args[] = {"system", "service", "--time=0", address, NULL};
    s->child = start_podman(s, args, "service");
    s->deadline_ns = now_ns + (u64)START_TIMEOUT_MS * MS;
    snprintf(s->why, sizeof s->why, "podman system service, run by Wye");
}

PodmanService *podman_service_new(const char *program, void (*wake)(void *user), void *user) {
    PodmanService *s = calloc(1, sizeof *s);
    ASSERT(s);
    snprintf(s->program, sizeof s->program, "%s", program[0] ? program : "podman");
    s->wake = wake ? wake : no_wake;
    s->user = user;
    snprintf(s->dir, sizeof s->dir, "/tmp/wye-podman-XXXXXX");
    // Not mutated: no test makes a /tmp where mkdtemp fails.
    if (!mkdtemp(s->dir)) {
        s->dir[0] = 0;                                                          // mutate: ignore
        fail(s, "no private folder could be made in /tmp for Podman's socket"); // mutate: ignore
        return s;                                                               // mutate: ignore
    }
    snprintf(s->own, sizeof s->own, "%s/p.sock", s->dir);
    s->state = PODMAN_ASKING; // mutate: ignore (calloc's zero is PODMAN_ASKING already)
    char *args[] = {"machine", "inspect", NULL};
    s->child = start_podman(s, args, "machine");
    return s;
}

void podman_service_free(PodmanService *s) {
    if (!s) return;
    // process_stop joins the child's reader, so no wake can come after this.
    stop_child(s);
    array_free(&s->out); // mutate: ignore (a leak: LeakSanitizer sees it on Linux, not on macOS)
    if (s->dir[0]) {     // mutate: ignore (the folder's name is never shorter than two bytes)
        char path[128];
        os_remove_file(s->own); // mutate: ignore (the fake removes its socket; podman may not)
        log_path(s, "machine", path, sizeof path);
        os_remove_file(path);
        log_path(s, "service", path, sizeof path);
        os_remove_file(path);
        rmdir(s->dir);
    }
    free(s); // mutate: ignore (see array_free above)
}

// podman machine inspect has ended: a machine's socket, or the service started.
static void machine_answered(PodmanService *s, u64 now_ns) {
    int code = process_stop(s->child, STOP_GRACE_MS);
    s->child = NULL;
    char path[sizeof s->socket], name[128]; // mutate: ignore (a buffer's size)
    Str out = {(const char *)s->out.items, s->out.len};
    PodmanMachine m = code == 0 ? podman_machine_socket(out, path, sizeof path, name, sizeof name)
                                : PODMAN_MACHINE_NONE;
    if (m == PODMAN_MACHINE_RUNNING) {
        snprintf(s->socket, sizeof s->socket, "%s", path);
        snprintf(s->why, sizeof s->why, "podman machine %s", name);
        s->state = PODMAN_READY;
        return;
    }
    if (m == PODMAN_MACHINE_STOPPED) {
        char message[400];
        snprintf(message, sizeof message,
                 "the Podman machine %s does not run: start it with podman machine start", name);
        fail(s, message);
        return;
    }
    // No machine: Podman runs here, as on Linux.
    start_service(s, now_ns);
}

static void service_starting(PodmanService *s, u64 now_ns) {
    bool going = channel_receive(process_channel(s->child), &s->out);
    array_clear(&s->out); // mutate: ignore (memory only: what the service prints is never read)
    FileInfo info = os_file_info(s->own);
    if (info.exists && !info.is_dir) {
        snprintf(s->socket, sizeof s->socket, "%s", s->own);
        s->state = PODMAN_READY;
        return;
    }
    if (!going) {
        char said[400], message[700]; // mutate: ignore (sizes)
        child_said(s, "service", said, sizeof said);
        const char *colon = said[0] ? ": " : ""; // mutate: ignore (said[1]: a one-byte line only)
        snprintf(message, sizeof message, "podman system service ended%s%s", colon, said);
        fail(s, message);
        return;
    }
    if (now_ns >= s->deadline_ns) // mutate: ignore (the one nanosecond of the deadline)
        fail(s, "podman system service did not start within 30 seconds");
}

bool podman_service_poll(PodmanService *s, u64 now_ns) {
    PodmanServiceState was = s->state;
    // Asking and starting always have a child: a podman that cannot be started is a failure.
    if (s->state == PODMAN_ASKING) {
        bool going = channel_receive(process_channel(s->child), &s->out);
        if (s->out.len > OUTPUT_MAX) s->out.len = OUTPUT_MAX; // mutate: ignore (cut to the same)
        if (!going) machine_answered(s, now_ns);
    }
    if (s->state == PODMAN_STARTING) service_starting(s, now_ns);
    return s->state != was;
}

u32 podman_service_wait_ms(const PodmanService *s, u32 ms) {
    // Nothing wakes the loop when a file appears.
    return s->state == PODMAN_STARTING ? MIN(ms, SOCKET_POLL_MS) : ms;
}

PodmanServiceState podman_service_state(const PodmanService *s) {
    return s->state;
}

const char *podman_service_socket(const PodmanService *s) {
    return s->state == PODMAN_READY ? s->socket : "";
}

const char *podman_service_why(const PodmanService *s) {
    return s->why;
}

const char *podman_service_error(const PodmanService *s) {
    return s->error;
}
