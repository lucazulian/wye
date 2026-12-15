#include "debug/gdb_adapter.h"

#include "base/json.h"
#include "debug/gdbmi.h"
#include "debug/svd.h"
#include "language/rpc.h"
#include "platform/os.h"
#include "platform/process.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define MAX_CLIENT_INPUT MB(16) // of the client, not yet a whole message
#define MAX_LINE MB(8)          // of gdb
#define MAX_FRAMES 200          // of one stack
#define MAX_FRAME_IDS 20000     // handed out between two stops
#define MAX_REFS 100000         // things that can be opened, between two stops
#define MAX_CHILDREN 2000       // asked of gdb under one variable
#define MAX_BREAKS 1024         // in one file
#define MAX_ALL_BREAKS 8192
#define MAX_THREADS 1024
#define MAX_TEXT 4096       // of a name or a value
#define MAX_CAPTURE KB(256) // of what one console command prints
#define MAX_COMMANDS 64     // in one list of the configuration
#define MAX_RUN 256         // bytes of registers read with one command

// How long gdb may stay silent on a command. It answers at once unless the probe is slow or
// gone; writing a program to flash is slow but keeps reporting.
#define COMMAND_MS 30000
#define BUSY_MS 3000      // while the program runs, when gdb may not be listening at all
#define HALT_MS 2000      // for the program to stop when asked
#define INTERRUPT_MS 1000 // for gdb to stop it by command, before Ctrl-C is tried

typedef enum RefKind {
    REF_LOCALS,      // of frame
    REF_EXPRESSION,  // a local of frame, by name: a variable object is made when it is opened
    REF_VAROBJ,      // a variable object of gdb, by name
    REF_REGISTERS,   // of frame
    REF_PERIPHERALS, // every peripheral of the SVD file
    REF_PERIPHERAL,  // a: its index
    REF_FIELDS,      // of register b of peripheral a, whose value was read
} RefKind;

typedef struct Ref {
    u8 kind;
    u32 frame; // index into frames
    u32 a, b;
    u64 value;
    char *text;
} Ref;

typedef struct Frame {
    i64 thread;
    u32 level;
} Frame;

typedef struct Break {
    char *path;
    char *condition; // may be empty
    i64 line;
    i64 number; // gdb's
    bool verified;
    bool keep;
} Break;

typedef struct ThreadName {
    i64 id;
    char name[96];
} ThreadName;

typedef struct Adapter {
    int in_fd, out_fd, wake_r;
    ByteBuf in;
    usize in_pos, scan_pos;
    i64 seq;
    bool quit;   // the session is over
    bool cancel; // the client is leaving: no more waiting on gdb
    bool broken; // the client's stream made no sense

    Arena *arena; // what lasts as long as the session
    Process *gdb, *server;
    ByteBuf gdb_in, server_in;
    usize gdb_pos;
    bool gdb_dead, server_dead;
    u64 heard_ns; // when gdb last wrote a line
    i64 token;
    struct {
        bool active, done;
        i64 token;
        Arena *arena;
        MiRecord *out;
    } wait;
    Str why;            // why the last command failed
    Array(char *) held; // gdb's log during a command, until it is known whether it failed
    ByteBuf *capture;   // what a console command prints goes here
    bool mute;          // nothing gdb says is shown (attempts to connect)

    bool launched, connected, configured, ending, ended;
    bool running;
    bool quiet, quiet_hit; // a stop asked for the adapter's own needs, and whether it came
    bool hide_running;     // the client knows of the next resume: it asked for it
    bool pause_asked;
    i64 thread; // the one that last stopped
    bool big_endian, hard_breaks, stop_on_entry;
    Str run_to, cwd;
    Svd svd;
    bool has_svd;

    Array(Ref) refs;
    Array(Frame) frames;
    Array(Break) breaks;
    Array(ThreadName) threads;
    Array(char *) varobjs; // made since the last stop
} Adapter;

static volatile sig_atomic_t g_term;
static int g_wake_w = -1;

static void wake(void *user) {
    UNUSED(user);
    if (g_wake_w >= 0) {
        ssize_t n = write(g_wake_w, "w", 1);
        UNUSED(n);
    }
}

static void on_signal(int sig) {
    UNUSED(sig);
    g_term = 1;
    int saved = errno;
    wake(NULL);
    errno = saved;
}

static char *dup_text(Str s) {
    if (s.len > MAX_TEXT) s.len = MAX_TEXT;
    char *text = malloc(s.len + 1);
    ASSERT(text);
    if (s.len) memcpy(text, s.ptr, s.len);
    text[s.len] = 0;
    return text;
}

static Str cut(Str s) {
    if (s.len > MAX_TEXT) s.len = MAX_TEXT;
    return s;
}

// --- messages to the client ----------------------------------------------------------

typedef struct Msg {
    ByteBuf body;
    JsonWriter w;
} Msg;

static void msg_begin(Adapter *a, Msg *m, const char *type) {
    m->body = (ByteBuf){0};
    m->w = json_writer(&m->body);
    json_begin_object(&m->w);
    json_key(&m->w, "seq");
    json_write_int(&m->w, ++a->seq);
    json_key(&m->w, "type");
    json_write_str(&m->w, str_from_cstr(type));
}

static void msg_drop(Msg *m) {
    array_free(&m->body);
}

static void msg_send(Adapter *a, Msg *m) {
    json_end_object(&m->w);
    ByteBuf framed = {0};
    rpc_frame(&framed, (Str){(const char *)m->body.items, m->body.len});
    for (usize done = 0; done < framed.len && !a->broken;) {
        ssize_t n = write(a->out_fd, framed.items + done, framed.len - done);
        if (n > 0)
            done += (usize)n;
        else if (n < 0 && errno == EINTR)
            continue;
        else
            a->broken = a->quit = a->cancel = true; // nobody is reading any more
    }
    array_free(&framed);
    msg_drop(m);
}

// The caller writes the body's value and sends.
static void event_begin(Adapter *a, Msg *m, const char *name) {
    msg_begin(a, m, "event");
    json_key(&m->w, "event");
    json_write_str(&m->w, str_from_cstr(name));
    json_key(&m->w, "body");
}

static void event_empty(Adapter *a, const char *name) {
    Msg m;
    event_begin(a, &m, name);
    json_write_raw(&m.w, S("{}"));
    msg_send(a, &m);
}

static void output(Adapter *a, const char *category, Str text) {
    if (!text.len) return;
    Msg m;
    event_begin(a, &m, "output");
    json_begin_object(&m.w);
    json_key(&m.w, "category");
    json_write_str(&m.w, str_from_cstr(category));
    json_key(&m.w, "output");
    json_write_str(&m.w, text);
    json_end_object(&m.w);
    msg_send(a, &m);
}

// What gdb says to a person: to the console, or to the command that is collecting it.
static void console(Adapter *a, const char *category, Str text) {
    if (a->mute) return;
    if (a->capture) {
        usize room = a->capture->len < MAX_CAPTURE ? MAX_CAPTURE - a->capture->len : 0;
        array_append(a->capture, (const u8 *)text.ptr, MIN(text.len, room));
        return;
    }
    output(a, category, text);
}

static void note(Adapter *a, const char *fmt, ...) WYE_PRINTF(2, 3);
static void note(Adapter *a, const char *fmt, ...) {
    char text[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    output(a, "console", str_from_cstr(text));
}

typedef struct Request {
    i64 seq;
    Str command;
    const JsonValue *args;
    Arena *arena;
} Request;

// The caller writes the body's value and sends.
static void reply_begin(Adapter *a, Msg *m, const Request *r, bool ok) {
    msg_begin(a, m, "response");
    json_key(&m->w, "request_seq");
    json_write_int(&m->w, r->seq);
    json_key(&m->w, "success");
    json_write_bool(&m->w, ok);
    json_key(&m->w, "command");
    json_write_str(&m->w, r->command);
    json_key(&m->w, "body");
}

static void reply_ok(Adapter *a, const Request *r) {
    Msg m;
    reply_begin(a, &m, r, true);
    json_write_raw(&m.w, S("{}"));
    msg_send(a, &m);
}

static void reply_fail(Adapter *a, const Request *r, Str why) {
    if (!why.len) why = S("the request failed");
    Msg m;
    reply_begin(a, &m, r, false);
    json_begin_object(&m.w);
    json_key(&m.w, "error");
    json_begin_object(&m.w);
    json_key(&m.w, "id");
    json_write_int(&m.w, 1);
    json_key(&m.w, "format");
    json_write_str(&m.w, cut(why));
    json_end_object(&m.w);
    json_end_object(&m.w);
    json_key(&m.w, "message");
    json_write_str(&m.w, cut(why));
    msg_send(a, &m);
}

// --- what can be opened in the variables tree ------------------------------------------

static void forget_places(Adapter *a) {
    for (usize i = 0; i < a->refs.len; i++) free(a->refs.items[i].text);
    array_clear(&a->refs);
    array_clear(&a->frames);
}

// The number the client gives back to open it; 0 (nothing to open) when there are too many.
static i64 ref_make(Adapter *a, Ref ref, Str text) {
    if (a->refs.len >= MAX_REFS) return 0;
    ref.text = text.len ? dup_text(text) : NULL;
    array_push(&a->refs, ref);
    return (i64)a->refs.len;
}

static void write_variable(JsonWriter *w, Str name, Str value, Str type, i64 ref) {
    json_begin_object(w);
    json_key(w, "name");
    json_write_str(w, cut(name));
    json_key(w, "value");
    json_write_str(w, cut(value));
    if (type.len) {
        json_key(w, "type");
        json_write_str(w, cut(type));
    }
    json_key(w, "variablesReference");
    json_write_int(w, ref);
    json_end_object(w);
}

// --- gdb -----------------------------------------------------------------------------

static void emit_terminated(Adapter *a) {
    if (a->ended) return;
    a->ended = true;
    event_empty(a, "terminated");
}

static i64 current_thread(const Adapter *a) {
    return a->thread > 0 ? a->thread : a->threads.len ? a->threads.items[0].id : 1;
}

static void emit_stopped(Adapter *a, const char *reason, Str description) {
    Msg m;
    event_begin(a, &m, "stopped");
    json_begin_object(&m.w);
    json_key(&m.w, "reason");
    json_write_str(&m.w, str_from_cstr(reason));
    if (description.len) {
        json_key(&m.w, "description");
        json_write_str(&m.w, cut(description));
    }
    json_key(&m.w, "threadId");
    json_write_int(&m.w, current_thread(a));
    json_key(&m.w, "allThreadsStopped");
    json_write_bool(&m.w, true);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static bool is_interrupt(Str reason, Str signal) {
    return !reason.len || (str_eq(reason, S("signal-received")) &&
                           (str_eq(signal, S("SIGINT")) || str_eq(signal, S("0")) || !signal.len));
}

static void on_stopped(Adapter *a, const MiRecord *r, Arena *arena) {
    Str reason = mi_text(&r->results, "reason");
    Str signal = mi_text(&r->results, "signal-name");
    a->running = false;
    forget_places(a);
    if (str_starts_with(reason, S("exited"))) {
        // gdb writes the exit code in octal.
        Str code = mi_text(&r->results, "exit-code");
        i64 n = 0;
        for (usize i = 0; i < code.len && i < 12 && code.ptr[i] >= '0' && code.ptr[i] <= '7'; i++)
            n = n * 8 + (code.ptr[i] - '0');
        if (a->configured) {
            Msg m;
            event_begin(a, &m, "exited");
            json_begin_object(&m.w);
            json_key(&m.w, "exitCode");
            json_write_int(&m.w, n);
            json_end_object(&m.w);
            msg_send(a, &m);
            emit_terminated(a);
        }
        return;
    }
    i64 thread = mi_int(mi_get(&r->results, "thread-id"), 0);
    if (thread > 0) a->thread = thread;
    if (a->quiet && is_interrupt(reason, signal)) {
        a->quiet_hit = true;
        return;
    }
    if (!a->configured) return;
    bool asked = a->pause_asked;
    a->pause_asked = false;
    if (str_eq(reason, S("breakpoint-hit"))) {
        emit_stopped(a, "breakpoint", S(""));
    } else if (str_eq(reason, S("end-stepping-range")) || str_eq(reason, S("function-finished")) ||
               str_eq(reason, S("location-reached"))) {
        emit_stopped(a, "step", S(""));
    } else if (str_ends_with(reason, S("watchpoint-trigger"))) {
        emit_stopped(a, "data breakpoint", S(""));
    } else if (is_interrupt(reason, signal)) {
        emit_stopped(a, asked ? "pause" : "stopped", S(""));
    } else if (str_eq(reason, S("signal-received"))) {
        Str meaning = mi_text(&r->results, "signal-meaning");
        // A probe reports a halt it did not ask for as a trap: a breakpoint in the code, or
        // a reset that leaves the processor halted.
        bool trap = str_eq(signal, S("SIGTRAP"));
        emit_stopped(a, trap ? "breakpoint" : "exception",
                     meaning.len
                         ? str_fmt(arena, "%.*s, %.*s", STR_ARG(cut(signal)), STR_ARG(cut(meaning)))
                         : signal);
    } else {
        emit_stopped(a, "stopped", reason);
    }
}

static void on_running(Adapter *a, const MiRecord *r) {
    a->running = true;
    forget_places(a);
    if (a->hide_running) {
        a->hide_running = false;
        return;
    }
    if (!a->configured || a->quiet) return;
    Msg m;
    event_begin(a, &m, "continued");
    json_begin_object(&m.w);
    json_key(&m.w, "threadId");
    json_write_int(&m.w, mi_int(mi_get(&r->results, "thread-id"), current_thread(a)));
    json_key(&m.w, "allThreadsContinued");
    json_write_bool(&m.w, true);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static Break *break_numbered(Adapter *a, i64 number) {
    for (usize i = 0; i < a->breaks.len; i++)
        if (a->breaks.items[i].number == number) return &a->breaks.items[i];
    return NULL;
}

// A breakpoint has a place in the program when gdb gives it an address; one set on a file
// gdb does not know yet is pending.
static bool break_placed(const MiValue *bkpt) {
    Str addr = mi_text(bkpt, "addr");
    return addr.len && !str_eq(addr, S("<PENDING>")) && !mi_get(bkpt, "pending");
}

static void write_break(JsonWriter *w, const Break *b) {
    json_begin_object(w);
    json_key(w, "id");
    json_write_int(w, b->number);
    json_key(w, "verified");
    json_write_bool(w, b->verified);
    json_key(w, "line");
    json_write_int(w, b->line);
    json_end_object(w);
}

static void on_notify(Adapter *a, const MiRecord *r) {
    if (str_eq(r->klass, S("breakpoint-modified"))) {
        const MiValue *bkpt = mi_get(&r->results, "bkpt");
        Break *b = break_numbered(a, mi_int(mi_get(bkpt, "number"), -1));
        if (!b || b->verified == break_placed(bkpt)) return;
        b->verified = break_placed(bkpt);
        Msg m;
        event_begin(a, &m, "breakpoint");
        json_begin_object(&m.w);
        json_key(&m.w, "reason");
        json_write_str(&m.w, S("changed"));
        json_key(&m.w, "breakpoint");
        write_break(&m.w, b);
        json_end_object(&m.w);
        msg_send(a, &m);
    } else if (str_eq(r->klass, S("thread-created")) || str_eq(r->klass, S("thread-exited"))) {
        if (!a->configured || a->ending) return;
        Msg m;
        event_begin(a, &m, "thread");
        json_begin_object(&m.w);
        json_key(&m.w, "reason");
        json_write_str(&m.w, str_eq(r->klass, S("thread-created")) ? S("started") : S("exited"));
        json_key(&m.w, "threadId");
        json_write_int(&m.w, mi_int(mi_get(&r->results, "id"), 0));
        json_end_object(&m.w);
        msg_send(a, &m);
    } else if (str_eq(r->klass, S("thread-group-exited"))) {
        // The target is gone: the probe was unplugged, the server ended, the emulator quit.
        if (a->connected && a->configured && !a->ending) {
            a->running = false;
            emit_terminated(a);
        }
    }
}

// Writing a program to the target: one line for each section as it starts.
static void on_download(Adapter *a, const MiRecord *r, Arena *arena) {
    const MiValue *v = r->results.count ? r->results.items[0] : NULL;
    if (!v || mi_get(v, "section-sent")) return;
    Str section = mi_text(v, "section");
    if (!section.len) return;
    console(a, "console",
            str_fmt(arena, "Loading section %.*s, %lld bytes\n", STR_ARG(cut(section)),
                    (long long)mi_int(mi_get(v, "section-size"), 0)));
}

static void on_gdb_line(Adapter *a, Str line) {
    a->heard_ns = os_now_ns();
    // The answer that is being waited for outlives this function: it is read into the
    // arena of who waits.
    bool awaited = false;
    if (a->wait.active && !a->wait.done) {
        char head[32];
        int n = snprintf(head, sizeof head, "%lld^", (long long)a->wait.token);
        awaited = str_starts_with(line, (Str){head, (usize)n});
    }
    if (awaited) {
        if (!mi_parse(a->wait.arena, str_dup(a->wait.arena, line), a->wait.out)) {
            *a->wait.out = (MiRecord){.token = a->wait.token, .klass = S("error")};
            a->wait.out->results.type = MI_TUPLE;
        }
        // The program runs from this answer on, not from the "*running" that follows it: a
        // pause asked in between is for a program that runs.
        if (str_eq(a->wait.out->klass, S("running"))) a->running = true;
        a->wait.done = true;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    MiRecord r;
    if (mi_parse(scratch.arena, line, &r)) {
        switch (r.kind) {
        case MI_EXEC:
            if (str_eq(r.klass, S("stopped")))
                on_stopped(a, &r, scratch.arena);
            else if (str_eq(r.klass, S("running")))
                on_running(a, &r);
            break;
        case MI_NOTIFY:
            on_notify(a, &r);
            break;
        case MI_STATUS:
            if (str_eq(r.klass, S("download"))) on_download(a, &r, scratch.arena);
            break;
        case MI_CONSOLE:
            // What gdb says of a stop made for the adapter's own needs is nobody's business.
            if (!a->quiet) console(a, "console", r.text);
            break;
        case MI_TARGET:
            console(a, "stdout", r.text);
            break;
        case MI_LOG:
            // An error is said twice, here and in the answer: which one is shown is decided
            // when the answer comes.
            if (a->wait.active && a->held.len < 4096)
                array_push(&a->held, dup_text(r.text));
            else if (!a->quiet)
                console(a, "console", r.text);
            break;
        case MI_OTHER:
            if (r.text.len) console(a, "stdout", str_fmt(scratch.arena, "%.*s\n", STR_ARG(r.text)));
            break;
        case MI_RESULT: // of a command nobody waits for any more
        case MI_PROMPT:
        default:
            break;
        }
    }
    scratch_end(scratch);
}

// Whether the client has asked to leave, among the messages not yet handled: a long wait
// on gdb (a connection, a download) is then given up.
static void scan_for_leave(Adapter *a) {
    for (;;) {
        Str body;
        usize pos = a->scan_pos;
        if (rpc_next(&a->in, &pos, &body) <= 0) break;
        a->scan_pos = pos;
        if (str_find(body, S("\"disconnect\"")) == STR_NPOS) continue;
        ArenaMark scratch = scratch_begin(NULL);
        const JsonValue *v = json_parse(scratch.arena, str_dup(scratch.arena, body), NULL);
        if (str_eq(json_str(json_get(v, "command"), S("")), S("disconnect"))) a->cancel = true;
        scratch_end(scratch);
    }
}

static void take_server_output(Adapter *a, bool all) {
    usize end = a->server_in.len;
    if (!all && end < KB(64))
        while (end > 0 && a->server_in.items[end - 1] != '\n') end--;
    if (!end) return;
    if (!a->ending) output(a, "console", (Str){(const char *)a->server_in.items, end});
    memmove(a->server_in.items, a->server_in.items + end, a->server_in.len - end);
    a->server_in.len -= end;
}

// Waits up to timeout_ms for something to happen, and takes what has arrived: bytes of the
// client, lines of gdb (acted upon), what the server printed.
static void pump(Adapter *a, int timeout_ms) {
    struct pollfd fds[2] = {{.fd = a->in_fd, .events = POLLIN},
                            {.fd = a->wake_r, .events = POLLIN}};
    if (poll(fds, 2, timeout_ms) > 0) {
        if (fds[1].revents) {
            char drain[256];
            ssize_t n = read(a->wake_r, drain, sizeof drain);
            UNUSED(n);
        }
        if (fds[0].revents) {
            u8 bytes[16384];
            ssize_t n = read(a->in_fd, bytes, sizeof bytes);
            if (n > 0) {
                array_append(&a->in, bytes, (usize)n);
                scan_for_leave(a);
            } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                a->in_fd = -1; // the client is gone
                a->quit = a->cancel = true;
            }
        }
    }
    if (g_term) a->quit = a->cancel = true;
    if (a->gdb && !a->gdb_dead) {
        if (!channel_receive(process_channel(a->gdb), &a->gdb_in)) a->gdb_dead = true;
        for (;;) {
            // Nothing read yet is no array at all, and no address to count from.
            if (a->gdb_pos >= a->gdb_in.len) break;
            u8 *start = a->gdb_in.items + a->gdb_pos;
            u8 *nl = memchr(start, '\n', a->gdb_in.len - a->gdb_pos);
            if (!nl) break;
            usize len = (usize)(nl - start);
            a->gdb_pos += len + 1;
            on_gdb_line(a, (Str){(const char *)start, len});
        }
        if (a->gdb_pos) {
            memmove(a->gdb_in.items, a->gdb_in.items + a->gdb_pos, a->gdb_in.len - a->gdb_pos);
            a->gdb_in.len -= a->gdb_pos;
            a->gdb_pos = 0;
        }
        // A line without an end is not gdb speaking any more.
        if (a->gdb_in.len > MAX_LINE) {
            process_terminate(a->gdb);
            a->gdb_dead = true;
        }
    }
    if (a->server && !a->server_dead) {
        if (!channel_receive(process_channel(a->server), &a->server_in)) a->server_dead = true;
        take_server_output(a, a->server_dead);
        if (a->server_dead && !a->ending) note(a, "The gdb server has ended.\n");
    }
}

typedef ByteBuf Command;

static Command command(const char *text) {
    Command c = {0};
    array_append(&c, (const u8 *)text, strlen(text));
    return c;
}

static void command_word(Command *c, const char *word) {
    array_push(c, (u8)' ');
    array_append(c, (const u8 *)word, strlen(word));
}

static void command_text(Command *c, Str text) {
    array_push(c, (u8)' ');
    mi_quote(c, text);
}

static void command_number(Command *c, const char *option, i64 n) {
    char text[64];
    int len = snprintf(text, sizeof text, " %s%s%lld", option, *option ? " " : "", (long long)n);
    array_append(c, (const u8 *)text, (usize)len);
}

// Sends a command and waits for its answer, which is read into the arena; what gdb reports
// meanwhile is acted upon. False when gdb refuses it, has ended or stays silent for
// timeout_ms; a->why then says so. Takes the command's bytes.
static bool run(Adapter *a, Arena *arena, MiRecord *out, u32 timeout_ms, Command c) {
    MiRecord local;
    if (!out) out = &local;
    *out = (MiRecord){.token = -1};
    out->results.type = MI_TUPLE;
    a->why = S("");
    // Never from inside the handling of what gdb reports: one answer is awaited at a time.
    ASSERT(!a->wait.active);
    bool leaving = a->cancel && !a->ending;
    if (!a->gdb || a->gdb_dead || leaving) {
        a->why = leaving ? S("the session is ending") : S("gdb is not running");
        array_free(&c);
        return false;
    }
    i64 token = ++a->token;
    char head[32];
    int n = snprintf(head, sizeof head, "%lld", (long long)token);
    Channel *ch = process_channel(a->gdb);
    channel_send(ch, head, (usize)n);
    channel_send(ch, c.items, c.len);
    channel_send(ch, "\n", 1);
    array_free(&c);
    a->wait.active = true;
    a->wait.done = false;
    a->wait.token = token;
    a->wait.arena = arena;
    a->wait.out = out;
    a->heard_ns = os_now_ns();
    bool silent = false;
    while (!a->wait.done && !a->gdb_dead && !(a->cancel && !a->ending)) {
        u64 waited_ms = (os_now_ns() - a->heard_ns) / 1000000;
        silent = waited_ms >= timeout_ms;
        if (silent) break;
        pump(a, (int)MIN((u64)timeout_ms - waited_ms, 200));
    }
    bool done = a->wait.done;
    a->wait.active = false;
    bool ok = done && !str_eq(out->klass, S("error"));
    Str msg = done ? mi_text(&out->results, "msg") : S("");
    for (usize i = 0; i < a->held.len; i++) {
        Str text = str_trim(str_from_cstr(a->held.items[i]));
        if (ok || !str_eq(text, str_trim(msg)))
            console(a, "console", str_from_cstr(a->held.items[i]));
        free(a->held.items[i]);
    }
    array_clear(&a->held);
    if (!ok)
        a->why = done          ? (msg.len ? msg : S("gdb refused the command"))
                 : a->gdb_dead ? S("gdb has ended")
                 : silent      ? S("gdb did not answer")
                               : S("the session is ending");
    return ok;
}

static bool mi(Adapter *a, Arena *arena, MiRecord *out, const char *text) {
    return run(a, arena, out, COMMAND_MS, command(text));
}

// A command as typed at gdb's own prompt.
static bool cli(Adapter *a, Arena *arena, Str text, u32 timeout_ms) {
    Command c = command("-interpreter-exec console");
    command_text(&c, text);
    return run(a, arena, NULL, timeout_ms, c);
}

// Waits for the program to stand still.
static bool wait_stopped(Adapter *a, u32 ms) {
    u64 until = os_now_ns() + (u64)ms * 1000000;
    while (a->running && !a->gdb_dead && !a->quit && os_now_ns() < until) pump(a, 50);
    return !a->running;
}

// Asks gdb to stop the program. gdb takes commands while the program runs only when the
// target allows it; when it does not, the command waits in gdb's input and what a person
// would do with Ctrl-C is the way. The command's answer is not waited for, for that reason.
static void interrupt(Adapter *a) {
    if (!a->gdb || a->gdb_dead) return;
    char line[64];
    int n = snprintf(line, sizeof line, "%lld-exec-interrupt\n", (long long)++a->token);
    channel_send(process_channel(a->gdb), line, (usize)n);
    if (wait_stopped(a, INTERRUPT_MS)) return;
    process_interrupt(a->gdb);
    wait_stopped(a, HALT_MS);
}

// Breakpoints cannot be changed while the program runs on such targets: it is stopped,
// without telling the client, and resumed after. True when it has to be resumed.
static bool halt_quietly(Adapter *a) {
    if (!a->running || !a->connected) return false;
    a->quiet = true;
    a->quiet_hit = false;
    interrupt(a);
    a->quiet = false;
    // Stopped for a reason of its own at that very moment: the client was told, and it stays.
    return a->quiet_hit;
}

static void resume_quietly(Adapter *a, Arena *arena) {
    a->hide_running = true;
    if (!mi(a, arena, NULL, "-exec-continue")) {
        a->hide_running = false;
        emit_stopped(a, "stopped", a->why);
    }
}

static void refresh_threads(Adapter *a, Arena *arena) {
    MiRecord r;
    if (!mi(a, arena, &r, "-thread-info")) return;
    const MiValue *list = mi_get(&r.results, "threads");
    array_clear(&a->threads);
    bool known = false;
    for (u32 i = 0; list && list->type != MI_STRING && i < list->count && i < MAX_THREADS; i++) {
        const MiValue *t = list->items[i];
        ThreadName name = {.id = mi_int(mi_get(t, "id"), 0)};
        if (name.id <= 0) continue;
        Str text = mi_text(t, "name");
        if (!text.len) text = mi_text(t, "target-id");
        snprintf(name.name, sizeof name.name, "%.*s", (int)MIN(text.len, sizeof name.name - 1),
                 text.ptr);
        known |= name.id == a->thread;
        array_push(&a->threads, name);
    }
    i64 current = mi_int(mi_get(&r.results, "current-thread-id"), 0);
    if (!known) a->thread = current > 0 ? current : a->threads.len ? a->threads.items[0].id : 0;
}

// --- launch --------------------------------------------------------------------------

static void stop_children(Adapter *a, u32 grace_ms) {
    // Both are told first, so that neither waits for the other's patience to run out.
    if (a->server) process_terminate(a->server);
    if (a->gdb) {
        if (!grace_ms) process_terminate(a->gdb);
        process_stop(a->gdb, grace_ms);
    }
    if (a->server) process_stop(a->server, grace_ms);
    a->gdb = a->server = NULL;
    a->gdb_dead = a->server_dead = true;
    a->connected = a->running = false;
}

static Str in_folder(Arena *arena, Str folder, Str path) {
    if (!path.len || path.ptr[0] == '/' || !folder.len) return path;
    return str_fmt(arena, "%.*s/%.*s", STR_ARG(folder), STR_ARG(path));
}

// The gdb to run: the one the configuration names, or the first installed of those that
// know more than this machine's own processor.
static char *find_gdb(Adapter *a, Arena *arena, Str name, Str *error) {
    static const char *const usual[] = {"arm-none-eabi-gdb", "gdb-multiarch", "gdb"};
    if (name.len) {
        char *found = str_find_char(name, '/') != STR_NPOS
                          ? str_cstr(arena, in_folder(arena, a->cwd, name))
                          : process_find(arena, str_cstr(arena, name));
        if (found && os_file_info(found).exists) return found;
        *error = str_fmt(arena, "%.*s is not installed", STR_ARG(cut(name)));
        return NULL;
    }
    for (usize i = 0; i < ARRAY_LEN(usual); i++) {
        char *found = process_find(arena, usual[i]);
        if (found) return found;
    }
    *error = S("gdb is not installed: \"gdb\" names the one to run, such as arm-none-eabi-gdb");
    return NULL;
}

static bool start_server(Adapter *a, Arena *arena, const JsonValue *server, Str *error) {
    char **argv = NULL;
    if (server->type == JSON_STRING && str_trim(server->string).len) {
        argv = arena_alloc_n(arena, char *, 4);
        argv[0] = "/bin/sh";
        argv[1] = "-c";
        // Servers report on stderr: both streams are one here.
        argv[2] = str_cstr(arena, str_fmt(arena, "exec 2>&1; %.*s", STR_ARG(server->string)));
    } else if (server->type == JSON_ARRAY && server->item_count) {
        u32 count = MIN(server->item_count, (u32)MAX_COMMANDS);
        argv = arena_alloc_n(arena, char *, count + 5);
        argv[0] = "/bin/sh";
        argv[1] = "-c";
        argv[2] = "exec \"$@\" 2>&1";
        argv[3] = "sh";
        for (u32 i = 0; i < count; i++)
            argv[4 + i] = str_cstr(arena, json_str(server->items[i], S("")));
    } else {
        *error = S("\"server\" is a command line, or a list of its words");
        return false;
    }
    a->server = process_start(argv, a->cwd.len ? str_cstr(arena, a->cwd) : NULL, NULL, wake, a);
    a->server_dead = false;
    if (!a->server) {
        *error = str_fmt(arena, "cannot start the gdb server: %s", strerror(errno));
        return false;
    }
    return true;
}

static bool run_commands(Adapter *a, Arena *arena, const JsonValue *args, const char *key,
                         Str *error) {
    const JsonValue *list = json_get(args, key);
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count && i < MAX_COMMANDS;
         i++) {
        Str text = str_trim(json_str(list->items[i], S("")));
        if (!text.len) continue;
        if (!cli(a, arena, text, COMMAND_MS)) {
            *error = str_fmt(arena, "%s: \"%.*s\" failed: %.*s", key, STR_ARG(cut(text)),
                             STR_ARG(cut(a->why)));
            return false;
        }
    }
    return true;
}

static bool connect_target(Adapter *a, Arena *arena, Str target, u32 patience_ms, Str *error) {
    if (str_find_char(target, '\n') != STR_NPOS || str_find_char(target, '\r') != STR_NPOS) {
        *error = S("\"target\" is one line");
        return false;
    }
    // "localhost:3333" and a probe's serial port are the usual ones; anything with a space
    // is what would follow "target" at gdb's prompt, as it is.
    Str how = str_find_char(target, ' ') == STR_NPOS
                  ? str_fmt(arena, "extended-remote %.*s", STR_ARG(target))
                  : target;
    u64 until = os_now_ns() + (u64)patience_ms * 1000000;
    for (;;) {
        Command c = command("-target-select ");
        array_append(&c, (const u8 *)how.ptr, how.len);
        // A server that has just been started is not listening yet: refusals are expected.
        a->mute = a->server != NULL;
        bool ok = run(a, arena, NULL, patience_ms, c);
        a->mute = false;
        if (ok) return true;
        Str why = str_dup(arena, a->why);
        bool again =
            a->server && !a->server_dead && !a->gdb_dead && !a->cancel && os_now_ns() < until;
        if (!again) {
            *error = a->server_dead && a->server
                         ? str_fmt(arena, "the gdb server ended before gdb could connect to %.*s",
                                   STR_ARG(cut(target)))
                         : str_fmt(arena, "cannot connect to %.*s: %.*s", STR_ARG(cut(target)),
                                   STR_ARG(cut(why)));
            return false;
        }
        pump(a, 200);
    }
}

static void load_svd(Adapter *a, Arena *arena, Str path) {
    const char *file = str_cstr(arena, in_folder(arena, a->cwd, path));
    FileInfo info = os_file_info(file);
    Str xml, error = S("");
    if (!info.exists || info.is_dir || info.size > SVD_MAX_FILE ||
        !os_read_file(arena, file, &xml)) {
        note(a, "Peripherals are not shown: %s cannot be read.\n", file);
    } else if (!svd_parse(xml, a->arena, &a->svd, &error)) {
        note(a, "Peripherals are not shown: %s: %.*s\n", file, STR_ARG(cut(error)));
    } else {
        a->has_svd = true;
    }
}

static bool launch(Adapter *a, const Request *r, Str *error) {
    Arena *arena = r->arena;
    const JsonValue *args = r->args;
    if (a->launched) {
        *error = S("the session has already started");
        return false;
    }
    a->launched = true;
    a->cwd = str_dup(a->arena, json_str(json_get(args, "cwd"), S("")));
    Str target = str_trim(json_str(json_get(args, "target"), S("")));
    if (!target.len) {
        *error = S("the configuration names no \"target\": where gdb connects, such as "
                   "\"localhost:3333\"");
        return false;
    }
    char *gdb = find_gdb(a, arena, str_trim(json_str(json_get(args, "gdb"), S(""))), error);
    if (!gdb) return false;
    const JsonValue *server = json_get(args, "server");
    if (server && server->type != JSON_NULL && !start_server(a, arena, server, error)) return false;

    // Without the person's .gdbinit: what runs is what the configuration says.
    char *argv[] = {gdb, "--interpreter=mi2", "-nx", "-q", NULL};
    a->gdb = process_start(argv, a->cwd.len ? str_cstr(arena, a->cwd) : NULL, NULL, wake, a);
    a->gdb_dead = false;
    if (!a->gdb) {
        *error = str_fmt(arena, "cannot start %s: %s", gdb, strerror(errno));
        return false;
    }
    mi(a, arena, NULL, "-gdb-set mi-async on");
    mi(a, arena, NULL, "-gdb-set confirm off");
    mi(a, arena, NULL, "-gdb-set breakpoint pending on");
    if (a->gdb_dead) {
        *error = str_fmt(arena, "%s ended as soon as it started", gdb);
        return false;
    }
    Str program = json_str(json_get(args, "program"), S(""));
    if (program.len) {
        Command c = command("-file-exec-and-symbols");
        command_text(&c, program);
        if (!run(a, arena, NULL, COMMAND_MS, c)) {
            *error = str_dup(arena, a->why);
            return false;
        }
    }
    if (!run_commands(a, arena, args, "initCommands", error)) return false;
    i64 patience = json_int(json_get(args, "connectTimeout"), 10);
    if (!connect_target(a, arena, target, (u32)CLAMP(patience, 1, 120) * 1000, error)) return false;
    a->connected = true;
    if (!run_commands(a, arena, args, "connectCommands", error)) return false;
    if (json_bool(json_get(args, "load"), false)) {
        if (!program.len) {
            *error = S("\"load\" needs a \"program\" to write to the target");
            return false;
        }
        MiRecord done;
        if (!mi(a, arena, &done, "-target-download")) {
            *error = str_fmt(arena, "cannot write the program to the target: %.*s",
                             STR_ARG(cut(a->why)));
            return false;
        }
        note(a, "Wrote %lld bytes to the target.\n",
             (long long)mi_int(mi_get(&done.results, "load-size"), 0));
    }
    if (!run_commands(a, arena, args, "launchCommands", error)) return false;

    // Bytes of memory become register values: which end comes first has to be known.
    ByteBuf said = {0};
    a->capture = &said;
    cli(a, arena, S("show endian"), COMMAND_MS);
    a->capture = NULL;
    a->big_endian =
        str_find((Str){(const char *)said.items, said.len}, S("big endian")) != STR_NPOS;
    array_free(&said);
    Str svd = json_str(json_get(args, "svd"), S(""));
    if (svd.len) load_svd(a, arena, svd);
    a->hard_breaks = json_bool(json_get(args, "hardwareBreakpoints"), false);
    a->stop_on_entry = json_bool(json_get(args, "stopOnEntry"), false);
    a->run_to = str_dup(a->arena, str_trim(json_str(json_get(args, "runToEntryPoint"), S(""))));
    refresh_threads(a, arena);
    return !a->gdb_dead;
}

static void on_launch(Adapter *a, const Request *r) {
    Str error = S("");
    if (!launch(a, r, &error)) {
        if (!error.len) error = a->why.len ? a->why : S("gdb has ended");
        error = str_dup(r->arena, error);
        stop_children(a, 0);
        reply_fail(a, r, error);
        return;
    }
    reply_ok(a, r);
    // Breakpoints can be set now that gdb has the program.
    event_empty(a, "initialized");
}

static void on_configured(Adapter *a, const Request *r) {
    reply_ok(a, r);
    if (a->configured || !a->connected) return;
    a->configured = true;
    if (a->running) return; // a command of the configuration has set it going
    if (a->run_to.len) {
        Command c = command("-break-insert -t");
        if (a->hard_breaks) command_word(&c, "-h");
        command_text(&c, a->run_to);
        if (!run(a, r->arena, NULL, COMMAND_MS, c))
            note(a, "Cannot stop at %.*s: %.*s\n", STR_ARG(cut(a->run_to)), STR_ARG(cut(a->why)));
    } else if (a->stop_on_entry) {
        emit_stopped(a, "entry", S(""));
        return;
    }
    a->hide_running = true;
    if (!mi(a, r->arena, NULL, "-exec-continue")) {
        a->hide_running = false;
        note(a, "The program does not run: %.*s\n", STR_ARG(cut(a->why)));
        emit_stopped(a, "entry", S(""));
    }
}

static void on_disconnect(Adapter *a, const Request *r) {
    a->ending = true;
    if (a->gdb && !a->gdb_dead && a->connected) {
        // Detached from, the program runs on: the board keeps doing its work.
        if (a->running) {
            a->quiet = true;
            interrupt(a);
            a->quiet = false;
        }
        if (!a->running) run(a, r->arena, NULL, HALT_MS, command("-target-detach"));
    }
    if (a->gdb && !a->gdb_dead) channel_send(process_channel(a->gdb), "-gdb-exit\n", 10);
    stop_children(a, 500);
    reply_ok(a, r);
    a->quit = true;
}

// --- breakpoints ---------------------------------------------------------------------

static void break_free(Break *b) {
    free(b->path);
    free(b->condition);
}

static void on_set_breakpoints(Adapter *a, const Request *r) {
    Arena *arena = r->arena;
    Str path = json_str(json_path(r->args, "source.path"), S(""));
    const JsonValue *list = json_get(r->args, "breakpoints");
    u32 count = list && list->type == JSON_ARRAY ? MIN(list->item_count, (u32)MAX_BREAKS) : 0;
    if (!path.len || path.len > MAX_TEXT || !a->gdb || a->gdb_dead) {
        reply_fail(a, r, path.len ? S("gdb is not running") : S("the source has no path"));
        return;
    }
    bool resume = halt_quietly(a);
    for (usize i = 0; i < a->breaks.len; i++) a->breaks.items[i].keep = false;
    i64 *numbers = arena_alloc_n(arena, i64, count + 1);
    Str *errors = arena_alloc_n(arena, Str, count + 1);
    for (u32 i = 0; i < count; i++) {
        i64 line = json_int(json_get(list->items[i], "line"), 0);
        Str condition = cut(str_trim(json_str(json_get(list->items[i], "condition"), S(""))));
        numbers[i] = -1;
        // One that is already there keeps its place, and its count of hits.
        for (usize k = 0; k < a->breaks.len && numbers[i] < 0; k++) {
            Break *b = &a->breaks.items[k];
            if (b->keep || b->line != line || !str_eq(str_from_cstr(b->path), path) ||
                !str_eq(str_from_cstr(b->condition), condition))
                continue;
            b->keep = true;
            numbers[i] = b->number;
        }
        if (numbers[i] >= 0) continue;
        if (line <= 0 || a->breaks.len >= MAX_ALL_BREAKS) {
            errors[i] = line <= 0 ? S("no such line") : S("too many breakpoints");
            continue;
        }
        Command c = command("-break-insert -f");
        if (a->hard_breaks) command_word(&c, "-h");
        if (condition.len) {
            command_word(&c, "-c");
            command_text(&c, condition);
        }
        command_word(&c, "--source");
        command_text(&c, path);
        command_number(&c, "--line", line);
        MiRecord made;
        if (!run(a, arena, &made, COMMAND_MS, c)) {
            errors[i] = str_dup(arena, a->why);
            continue;
        }
        const MiValue *bkpt = mi_get(&made.results, "bkpt");
        Break b = {.line = line, .number = mi_int(mi_get(bkpt, "number"), -1), .keep = true};
        if (b.number < 0) {
            errors[i] = S("gdb did not say which breakpoint it made");
            continue;
        }
        b.path = dup_text(path);
        b.condition = dup_text(condition);
        b.verified = break_placed(bkpt);
        array_push(&a->breaks, b);
        numbers[i] = b.number;
    }
    // Those of this file that were not asked for again.
    Command gone = command("-break-delete");
    bool any = false;
    for (usize i = a->breaks.len; i-- > 0;) {
        Break *b = &a->breaks.items[i];
        if (b->keep || !str_eq(str_from_cstr(b->path), path)) continue;
        command_number(&gone, "", b->number);
        any = true;
        break_free(b);
        array_remove(&a->breaks, i);
    }
    if (any)
        run(a, arena, NULL, COMMAND_MS, gone);
    else
        array_free(&gone);
    if (resume) resume_quietly(a, arena);

    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "breakpoints");
    json_begin_array(&m.w);
    for (u32 i = 0; i < count; i++) {
        const Break *b = numbers[i] >= 0 ? break_numbered(a, numbers[i]) : NULL;
        if (b) {
            write_break(&m.w, b);
            continue;
        }
        json_begin_object(&m.w);
        json_key(&m.w, "verified");
        json_write_bool(&m.w, false);
        json_key(&m.w, "message");
        json_write_str(&m.w, cut(errors[i]));
        json_end_object(&m.w);
    }
    json_end_array(&m.w);
    json_end_object(&m.w);
    msg_send(a, &m);
}

// --- where the program stands ----------------------------------------------------------

// False, with the request answered, when the program is not standing still.
static bool need_stopped(Adapter *a, const Request *r) {
    if (a->connected && !a->running && a->gdb && !a->gdb_dead) return true;
    reply_fail(a, r, a->running ? S("the program is running") : S("there is no program"));
    return false;
}

static void on_threads(Adapter *a, const Request *r) {
    // While the program runs gdb may not answer at all: what was last known will do.
    if (a->connected && !a->running) refresh_threads(a, r->arena);
    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "threads");
    json_begin_array(&m.w);
    for (usize i = 0; i < a->threads.len; i++) {
        json_begin_object(&m.w);
        json_key(&m.w, "id");
        json_write_int(&m.w, a->threads.items[i].id);
        json_key(&m.w, "name");
        json_write_str(&m.w, str_from_cstr(a->threads.items[i].name));
        json_end_object(&m.w);
    }
    json_end_array(&m.w);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static void on_stack(Adapter *a, const Request *r) {
    if (!need_stopped(a, r)) return;
    i64 thread = json_int(json_get(r->args, "threadId"), current_thread(a));
    i64 first = CLAMP(json_int(json_get(r->args, "startFrame"), 0), 0, 100000);
    i64 levels = json_int(json_get(r->args, "levels"), MAX_FRAMES);
    if (levels <= 0 || levels > MAX_FRAMES) levels = MAX_FRAMES;
    Command c = command("-stack-list-frames");
    command_number(&c, "--thread", thread);
    command_number(&c, "", first);
    command_number(&c, "", first + levels - 1);
    MiRecord got;
    if (!run(a, r->arena, &got, COMMAND_MS, c)) {
        reply_fail(a, r, a->why);
        return;
    }
    const MiValue *stack = mi_get(&got.results, "stack");
    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "stackFrames");
    json_begin_array(&m.w);
    for (u32 i = 0; stack && stack->type == MI_LIST && i < stack->count && i < (u32)levels; i++) {
        const MiValue *f = stack->items[i];
        if (a->frames.len >= MAX_FRAME_IDS) break;
        Frame frame = {thread, (u32)CLAMP(mi_int(mi_get(f, "level"), first + i), 0, 1000000)};
        array_push(&a->frames, frame);
        Str func = mi_text(f, "func"), addr = mi_text(f, "addr");
        Str file = mi_text(f, "file"), full = mi_text(f, "fullname");
        json_begin_object(&m.w);
        json_key(&m.w, "id");
        json_write_int(&m.w, (i64)a->frames.len);
        json_key(&m.w, "name");
        json_write_str(&m.w, cut(func.len && !str_eq(func, S("??")) ? func : addr));
        json_key(&m.w, "line");
        json_write_int(&m.w, mi_int(mi_get(f, "line"), 0));
        json_key(&m.w, "column");
        json_write_int(&m.w, 0);
        if (full.len && full.ptr[0] == '/') {
            json_key(&m.w, "source");
            json_begin_object(&m.w);
            json_key(&m.w, "name");
            json_write_str(&m.w, cut(file.len ? file : full));
            json_key(&m.w, "path");
            json_write_str(&m.w, cut(full));
            json_end_object(&m.w);
        }
        if (addr.len) {
            json_key(&m.w, "instructionPointerReference");
            json_write_str(&m.w, cut(addr));
        }
        json_end_object(&m.w);
    }
    json_end_array(&m.w);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static void write_scope(Adapter *a, JsonWriter *w, const char *name, RefKind kind, u32 frame,
                        bool expensive) {
    json_begin_object(w);
    json_key(w, "name");
    json_write_str(w, str_from_cstr(name));
    json_key(w, "variablesReference");
    json_write_int(w, ref_make(a, (Ref){.kind = (u8)kind, .frame = frame}, S("")));
    json_key(w, "expensive");
    json_write_bool(w, expensive);
    json_end_object(w);
}

static void on_scopes(Adapter *a, const Request *r) {
    if (!need_stopped(a, r)) return;
    i64 id = json_int(json_get(r->args, "frameId"), 0);
    if (id <= 0 || (usize)id > a->frames.len) {
        reply_fail(a, r, S("no such frame"));
        return;
    }
    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "scopes");
    json_begin_array(&m.w);
    write_scope(a, &m.w, "Locals", REF_LOCALS, (u32)id - 1, false);
    write_scope(a, &m.w, "Registers", REF_REGISTERS, (u32)id - 1, false);
    // Reading them is a round trip to the probe for each run of registers: only when opened.
    if (a->has_svd) write_scope(a, &m.w, "Peripherals", REF_PERIPHERALS, (u32)id - 1, true);
    json_end_array(&m.w);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static void command_frame(Adapter *a, Command *c, u32 frame) {
    if (frame >= a->frames.len) return;
    command_number(c, "--thread", a->frames.items[frame].thread);
    command_number(c, "--frame", a->frames.items[frame].level);
}

static bool list_locals(Adapter *a, Arena *arena, JsonWriter *w, u32 frame) {
    Command c = command("-stack-list-variables");
    command_frame(a, &c, frame);
    command_word(&c, "--simple-values");
    MiRecord got;
    if (!run(a, arena, &got, COMMAND_MS, c)) return false;
    const MiValue *list = mi_get(&got.results, "variables");
    for (u32 i = 0; list && list->type == MI_LIST && i < list->count && i < MAX_CHILDREN; i++) {
        const MiValue *v = list->items[i];
        Str name = mi_text(v, "name"), type = mi_text(v, "type");
        const MiValue *value = mi_get(v, "value");
        // gdb gives no value for what has parts (structures, arrays); what a pointer points
        // to can be opened as well.
        bool parts = !value || (type.len && type.ptr[type.len - 1] == '*');
        i64 ref = parts && name.len
                      ? ref_make(a, (Ref){.kind = REF_EXPRESSION, .frame = frame}, name)
                      : 0;
        write_variable(w, name, mi_str(value, S("{...}")), type, ref);
    }
    return true;
}

static bool list_children(Adapter *a, Arena *arena, JsonWriter *w, Str varobj) {
    Command c = command("-var-list-children --all-values");
    command_text(&c, varobj);
    command_number(&c, "", 0);
    command_number(&c, "", MAX_CHILDREN);
    MiRecord got;
    if (!run(a, arena, &got, COMMAND_MS, c)) return false;
    const MiValue *list = mi_get(&got.results, "children");
    for (u32 i = 0; list && list->type == MI_LIST && i < list->count && i < MAX_CHILDREN; i++) {
        const MiValue *v = list->items[i];
        Str name = mi_text(v, "name");
        bool parts = mi_int(mi_get(v, "numchild"), 0) > 0 || mi_int(mi_get(v, "dynamic"), 0) > 0;
        i64 ref = parts && name.len ? ref_make(a, (Ref){.kind = REF_VAROBJ}, name) : 0;
        write_variable(w, mi_text(v, "exp"), mi_str(mi_get(v, "value"), S("{...}")),
                       mi_text(v, "type"), ref);
    }
    return true;
}

static bool list_expression(Adapter *a, Arena *arena, JsonWriter *w, const Ref *ref) {
    Command c = command("-var-create");
    command_frame(a, &c, ref->frame);
    command_word(&c, "- *");
    command_text(&c, str_from_cstr(ref->text));
    MiRecord made;
    if (!run(a, arena, &made, COMMAND_MS, c)) return false;
    Str name = mi_text(&made.results, "name");
    if (!name.len) {
        a->why = S("gdb did not name the variable");
        return false;
    }
    if (a->varobjs.len < MAX_REFS) array_push(&a->varobjs, dup_text(name));
    return list_children(a, arena, w, name);
}

static bool list_registers(Adapter *a, Arena *arena, JsonWriter *w, u32 frame) {
    MiRecord names, values;
    if (!mi(a, arena, &names, "-data-list-register-names")) return false;
    Command c = command("-data-list-register-values");
    command_frame(a, &c, frame);
    command_word(&c, "x");
    if (!run(a, arena, &values, COMMAND_MS, c)) return false;
    const MiValue *name_list = mi_get(&names.results, "register-names");
    const MiValue *list = mi_get(&values.results, "register-values");
    u32 shown = 0;
    for (u32 i = 0; list && list->type == MI_LIST && i < list->count && shown < MAX_CHILDREN; i++) {
        const MiValue *v = list->items[i];
        i64 number = mi_int(mi_get(v, "number"), -1);
        // Numbers without a name are holes in the processor's numbering.
        Str name =
            name_list && name_list->type == MI_LIST && number >= 0 && number < (i64)name_list->count
                ? mi_str(name_list->items[number], S(""))
                : S("");
        if (!name.len) continue;
        write_variable(w, name, mi_text(v, "value"), S(""), 0);
        shown++;
    }
    return true;
}

static void list_peripherals(Adapter *a, Arena *arena, JsonWriter *w) {
    for (u32 i = 0; i < a->svd.peripheral_count && i < MAX_CHILDREN; i++) {
        const SvdPeripheral *p = &a->svd.peripherals[i];
        i64 ref = p->register_count ? ref_make(a, (Ref){.kind = REF_PERIPHERAL, .a = i}, S("")) : 0;
        write_variable(w, p->name, str_fmt(arena, "0x%08llx", (unsigned long long)p->base), S(""),
                       ref);
    }
}

static u32 hex_digit(char c) {
    return c >= '0' && c <= '9'   ? (u32)(c - '0')
           : c >= 'a' && c <= 'f' ? (u32)(c - 'a') + 10
           : c >= 'A' && c <= 'F' ? (u32)(c - 'A') + 10
                                  : 16;
}

// Reads len bytes of the target's memory. False when any of them cannot be read.
static bool read_memory(Adapter *a, Arena *arena, u64 address, u32 len, u8 *out) {
    Command c = command("-data-read-memory-bytes");
    char text[64];
    snprintf(text, sizeof text, "0x%llx %u", (unsigned long long)address, len);
    command_word(&c, text);
    MiRecord got;
    if (!run(a, arena, &got, COMMAND_MS, c)) return false;
    const MiValue *list = mi_get(&got.results, "memory");
    const MiValue *first = list && list->type == MI_LIST && list->count ? list->items[0] : NULL;
    Str contents = mi_text(first, "contents");
    if ((u64)mi_int(mi_get(first, "begin"), -1) != address || contents.len < (usize)len * 2)
        return false;
    for (u32 i = 0; i < len; i++) {
        u32 hi = hex_digit(contents.ptr[i * 2]), lo = hex_digit(contents.ptr[i * 2 + 1]);
        if (hi > 15 || lo > 15) return false;
        out[i] = (u8)(hi << 4 | lo);
    }
    return true;
}

static u32 register_bytes(const SvdRegister *reg) {
    return reg->size == 8 || reg->size == 16 || reg->size == 64 ? reg->size / 8u : 4;
}

// A register that can be looked at without changing what the hardware does.
static bool register_readable(const SvdPeripheral *p, const SvdRegister *reg) {
    return reg->access != SVD_WRITE_ONLY && !reg->read_action && p->base <= UINT64_MAX - 8 &&
           reg->offset <= UINT64_MAX - 8 - p->base;
}

static u64 register_value(const Adapter *a, const u8 *bytes, u32 count) {
    u64 value = 0;
    for (u32 i = 0; i < count; i++)
        value |= (u64)bytes[i] << 8 * (a->big_endian ? count - 1 - i : i);
    return value;
}

static void list_peripheral(Adapter *a, Arena *arena, JsonWriter *w, u32 index) {
    const SvdPeripheral *p = &a->svd.peripherals[index];
    u32 count = MIN(p->register_count, (u32)MAX_CHILDREN);
    u64 *values = arena_alloc_n(arena, u64, count + 1);
    bool *known = arena_alloc_n(arena, bool, count + 1);
    for (u32 i = 0; i < count;) {
        const SvdRegister *reg = &p->registers[i];
        if (!register_readable(p, reg)) {
            i++;
            continue;
        }
        // Registers that follow each other are read with one command: a probe is slow by
        // the round trip, not by the byte. A run never reaches over a register that must
        // not be read, since those are in the list too, in the order of their addresses.
        u64 start = reg->offset, end = start + register_bytes(reg);
        u32 last = i;
        while (last + 1 < count) {
            const SvdRegister *next = &p->registers[last + 1];
            u64 next_end = next->offset + register_bytes(next);
            if (!register_readable(p, next) || next->offset > end + 16 || next_end < end ||
                next_end - start > MAX_RUN)
                break;
            end = next_end;
            last++;
        }
        u8 bytes[MAX_RUN];
        if (read_memory(a, arena, p->base + start, (u32)(end - start), bytes)) {
            for (u32 k = i; k <= last; k++) {
                const SvdRegister *in = &p->registers[k];
                values[k] = register_value(a, bytes + (in->offset - start), register_bytes(in));
                known[k] = true;
            }
        } else if (last > i) {
            // Some part of the run has no memory behind it: each on its own.
            for (u32 k = i; k <= last; k++) {
                const SvdRegister *in = &p->registers[k];
                known[k] = read_memory(a, arena, p->base + in->offset, register_bytes(in), bytes);
                if (known[k]) values[k] = register_value(a, bytes, register_bytes(in));
            }
        }
        i = last + 1;
    }
    for (u32 i = 0; i < count; i++) {
        const SvdRegister *reg = &p->registers[i];
        Str value = reg->access == SVD_WRITE_ONLY ? S("<write-only>")
                    : reg->read_action            ? S("<not read: reading changes it>")
                    : !known[i] ? S("<cannot be read>")
                                : str_fmt(arena, "0x%0*llx", (int)register_bytes(reg) * 2,
                                          (unsigned long long)values[i]);
        i64 ref =
            known[i] && reg->field_count
                ? ref_make(a, (Ref){.kind = REF_FIELDS, .a = index, .b = i, .value = values[i]},
                           S(""))
                : 0;
        write_variable(w, reg->name, value, S(""), ref);
    }
}

static void list_fields(Adapter *a, Arena *arena, JsonWriter *w, const Ref *ref) {
    const SvdRegister *reg = &a->svd.peripherals[ref->a].registers[ref->b];
    for (u32 i = 0; i < reg->field_count; i++) {
        const SvdField *f = &reg->fields[i];
        u64 value = svd_field_value(f, ref->value);
        Str name = f->width > 1 ? str_fmt(arena, "%.*s [%u:%u]", STR_ARG(f->name),
                                          (u32)f->lsb + f->width - 1, (u32)f->lsb)
                                : str_fmt(arena, "%.*s [%u]", STR_ARG(f->name), (u32)f->lsb);
        Str text = f->width > 1 ? str_fmt(arena, "0x%llx", (unsigned long long)value)
                   : value      ? S("1")
                                : S("0");
        write_variable(w, name, text, S(""), 0);
    }
}

static void on_variables(Adapter *a, const Request *r) {
    if (!need_stopped(a, r)) return;
    i64 id = json_int(json_get(r->args, "variablesReference"), 0);
    if (id <= 0 || (usize)id > a->refs.len) {
        reply_fail(a, r, S("it is no longer there: the program has moved"));
        return;
    }
    // A copy: listing makes new ones, and the table may move.
    Ref ref = a->refs.items[id - 1];
    Str text = str_dup(r->arena, str_from_cstr(ref.text ? ref.text : ""));
    ref.text = (char *)text.ptr;
    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "variables");
    json_begin_array(&m.w);
    bool ok = true;
    switch ((RefKind)ref.kind) {
    case REF_LOCALS:
        ok = list_locals(a, r->arena, &m.w, ref.frame);
        break;
    case REF_EXPRESSION:
        ok = list_expression(a, r->arena, &m.w, &ref);
        break;
    case REF_VAROBJ:
        ok = list_children(a, r->arena, &m.w, text);
        break;
    case REF_REGISTERS:
        ok = list_registers(a, r->arena, &m.w, ref.frame);
        break;
    case REF_PERIPHERALS:
        list_peripherals(a, r->arena, &m.w);
        break;
    case REF_PERIPHERAL:
        list_peripheral(a, r->arena, &m.w, ref.a);
        break;
    case REF_FIELDS:
        list_fields(a, r->arena, &m.w, &ref);
        break;
    }
    if (!ok) {
        msg_drop(&m);
        a->seq--;
        reply_fail(a, r, a->why);
        return;
    }
    json_end_array(&m.w);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static void reply_result(Adapter *a, const Request *r, Str result) {
    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "result");
    json_write_str(&m.w, result);
    json_key(&m.w, "variablesReference");
    json_write_int(&m.w, 0);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static void on_evaluate(Adapter *a, const Request *r) {
    Arena *arena = r->arena;
    Str text = str_trim(json_str(json_get(r->args, "expression"), S("")));
    bool typed = str_eq(json_str(json_get(r->args, "context"), S("")), S("repl"));
    if (!text.len || !a->gdb || a->gdb_dead) {
        reply_fail(a, r, text.len ? S("gdb is not running") : S("nothing to evaluate"));
        return;
    }
    // What a person types in the console is an expression when it is one, and otherwise a
    // command of gdb; a backtick first says it is a command. What the editor asks on its
    // own (watches) is never run as a command.
    bool is_command = false;
    if (typed && (text.ptr[0] == '`' || str_starts_with(text, S("-exec ")))) {
        text = str_trim(str_sub(text, text.ptr[0] == '`' ? 1 : 6, text.len));
        is_command = true;
    }
    Str refused = S("");
    if (!is_command && !a->running) {
        Command c = command("-data-evaluate-expression");
        i64 frame = json_int(json_get(r->args, "frameId"), 0);
        if (frame > 0) command_frame(a, &c, (u32)frame - 1);
        command_text(&c, text);
        MiRecord got;
        if (run(a, arena, &got, COMMAND_MS, c)) {
            reply_result(a, r, cut(mi_text(&got.results, "value")));
            return;
        }
        refused = str_dup(arena, a->why);
    }
    if (!typed) {
        reply_fail(a, r, a->running ? S("the program is running") : refused);
        return;
    }
    ByteBuf said = {0};
    a->capture = &said;
    bool ok = cli(a, arena, text, a->running ? BUSY_MS : COMMAND_MS);
    a->capture = NULL;
    Str printed = str_dup(arena, (Str){(const char *)said.items, said.len});
    array_free(&said);
    while (printed.len && printed.ptr[printed.len - 1] == '\n') printed.len--;
    if (ok) {
        reply_result(a, r, printed);
    } else {
        // Not a command either: what was wrong with it as an expression says more.
        bool unknown = str_starts_with(a->why, S("Undefined command"));
        reply_fail(a, r, unknown && refused.len ? refused : str_dup(arena, a->why));
    }
}

static void on_resume(Adapter *a, const Request *r, const char *how, bool one_thread) {
    if (!need_stopped(a, r)) return;
    Command c = command(how);
    if (one_thread)
        command_number(&c, "--thread", json_int(json_get(r->args, "threadId"), current_thread(a)));
    a->hide_running = true;
    if (!run(a, r->arena, NULL, COMMAND_MS, c)) {
        a->hide_running = false;
        reply_fail(a, r, a->why);
        return;
    }
    Msg m;
    reply_begin(a, &m, r, true);
    json_begin_object(&m.w);
    json_key(&m.w, "allThreadsContinued");
    json_write_bool(&m.w, true);
    json_end_object(&m.w);
    msg_send(a, &m);
}

static void on_pause(Adapter *a, const Request *r) {
    reply_ok(a, r);
    if (!a->running || !a->connected) return;
    a->pause_asked = true;
    interrupt(a);
}

// Variable objects made for a place the program has left.
static void drop_varobjs(Adapter *a, Arena *arena) {
    for (usize i = 0; i < a->varobjs.len; i++) {
        if (a->gdb && !a->gdb_dead && !a->cancel) {
            Command c = command("-var-delete");
            command_text(&c, str_from_cstr(a->varobjs.items[i]));
            run(a, arena, NULL, COMMAND_MS, c);
        }
        free(a->varobjs.items[i]);
    }
    array_clear(&a->varobjs);
}

static void on_request(Adapter *a, const Request *r) {
    Str c = r->command;
    // What was opened at the last stop is of no use once the tree has been asked anew.
    if (a->varobjs.len && !a->refs.len && !a->running && !str_eq(c, S("disconnect")))
        drop_varobjs(a, r->arena);
    if (str_eq(c, S("initialize"))) {
        Msg m;
        reply_begin(a, &m, r, true);
        json_begin_object(&m.w);
        json_key(&m.w, "supportsConfigurationDoneRequest");
        json_write_bool(&m.w, true);
        json_key(&m.w, "supportsConditionalBreakpoints");
        json_write_bool(&m.w, true);
        json_end_object(&m.w);
        msg_send(a, &m);
    } else if (str_eq(c, S("launch")) || str_eq(c, S("attach"))) {
        on_launch(a, r);
    } else if (str_eq(c, S("configurationDone"))) {
        on_configured(a, r);
    } else if (str_eq(c, S("setBreakpoints"))) {
        on_set_breakpoints(a, r);
    } else if (str_eq(c, S("setExceptionBreakpoints"))) {
        reply_ok(a, r);
    } else if (str_eq(c, S("threads"))) {
        on_threads(a, r);
    } else if (str_eq(c, S("stackTrace"))) {
        on_stack(a, r);
    } else if (str_eq(c, S("scopes"))) {
        on_scopes(a, r);
    } else if (str_eq(c, S("variables"))) {
        on_variables(a, r);
    } else if (str_eq(c, S("evaluate"))) {
        on_evaluate(a, r);
    } else if (str_eq(c, S("continue"))) {
        on_resume(a, r, "-exec-continue", false);
    } else if (str_eq(c, S("next"))) {
        on_resume(a, r, "-exec-next", true);
    } else if (str_eq(c, S("stepIn"))) {
        on_resume(a, r, "-exec-step", true);
    } else if (str_eq(c, S("stepOut"))) {
        on_resume(a, r, "-exec-finish", true);
    } else if (str_eq(c, S("pause"))) {
        on_pause(a, r);
    } else if (str_eq(c, S("disconnect")) || str_eq(c, S("terminate"))) {
        on_disconnect(a, r);
    } else {
        reply_fail(a, r, S("not supported"));
    }
}

int gdb_adapter_run(int in_fd, int out_fd) {
    Adapter *a = calloc(1, sizeof *a);
    ASSERT(a);
    a->in_fd = in_fd;
    a->out_fd = out_fd;
    a->arena = arena_new(0);
    int ends[2];
    if (pipe(ends) != 0) {
        arena_free(a->arena);
        free(a);
        return 1;
    }
    for (int i = 0; i < 2; i++) {
        fcntl(ends[i], F_SETFL, fcntl(ends[i], F_GETFL) | O_NONBLOCK);
        fcntl(ends[i], F_SETFD, FD_CLOEXEC);
    }
    a->wake_r = ends[0];
    g_wake_w = ends[1];
    // gdb and the server are in process groups of their own, so that Ctrl-C reaches gdb
    // alone; they have to be ended by hand, whatever ends this process.
    struct sigaction leave = {.sa_handler = on_signal}, ignore = {.sa_handler = SIG_IGN};
    sigaction(SIGTERM, &leave, NULL);
    sigaction(SIGINT, &leave, NULL);
    sigaction(SIGHUP, &leave, NULL);
    sigaction(SIGPIPE, &ignore, NULL);

    while (!a->quit) {
        Str body;
        int got = rpc_next(&a->in, &a->in_pos, &body);
        if (got < 0 || (got == 0 && a->in.len - a->in_pos > MAX_CLIENT_INPUT)) {
            a->broken = true;
            break;
        }
        if (got == 0) {
            if (a->in_pos == a->in.len) {
                array_clear(&a->in);
                a->in_pos = a->scan_pos = 0;
            }
            if (a->launched && a->gdb && a->gdb_dead && !a->ended) {
                note(a, "gdb has ended.\n");
                emit_terminated(a);
            }
            pump(a, 200);
            continue;
        }
        Arena *arena = arena_new(0);
        // The text moves into the arena: more bytes may arrive, and move the buffer, while
        // the request waits on gdb.
        const JsonValue *v = json_parse(arena, str_dup(arena, body), NULL);
        if (v && v->type == JSON_OBJECT &&
            str_eq(json_str(json_get(v, "type"), S("")), S("request"))) {
            Request r = {.seq = json_int(json_get(v, "seq"), 0),
                         .command = json_str(json_get(v, "command"), S("")),
                         .args = json_get(v, "arguments"),
                         .arena = arena};
            on_request(a, &r);
        }
        arena_free(arena);
    }
    a->ending = true;
    stop_children(a, 0);

    int status = a->broken ? 1 : 0;
    forget_places(a);
    for (usize i = 0; i < a->breaks.len; i++) break_free(&a->breaks.items[i]);
    for (usize i = 0; i < a->varobjs.len; i++) free(a->varobjs.items[i]);
    for (usize i = 0; i < a->held.len; i++) free(a->held.items[i]);
    array_free(&a->refs);
    array_free(&a->frames);
    array_free(&a->breaks);
    array_free(&a->threads);
    array_free(&a->varobjs);
    array_free(&a->held);
    array_free(&a->in);
    array_free(&a->gdb_in);
    array_free(&a->server_in);
    close(a->wake_r);
    close(g_wake_w);
    g_wake_w = -1;
    arena_free(a->arena);
    free(a);
    return status;
}
