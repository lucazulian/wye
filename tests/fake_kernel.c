// A scripted Jupyter kernel for the tests: started as a kernel is
// (`fake_kernel -m ipykernel_launcher -f CONNECTION_FILE`), it listens on the ports of the
// connection file, speaks ZMTP 3.0 as a kernel's sockets do (ROUTER for shell, stdin and
// control, PUB for iopub) and runs a few lines that look like Python:
//
//   x = 41                      a number kept until the kernel ends
//   x + 1                       as the last line: the value, as an execute_result
//   print("text")               stdout; print(x) prints a value
//   print("text", file=sys.stderr)
//   name = input("Prompt: ")    asks on the stdin channel and keeps the answer; print(name)
//   raise ValueError("why")     an error with a coloured traceback; the cell ends there
//   time.sleep(N)               busy for N seconds, or until SIGINT: KeyboardInterrupt
//   show()                      a picture (image/png) with a text beside it
//   HTML("...")                 a value that is only text/html
//   clear_output()              the outputs so far are to go
//   df = frame(450)             a table of 450 rows, for a request to view it (fake_table.h)
//
// A request that is not signed with the connection's key ends it with status 3, so a client
// that signs wrongly fails its test. `--no-module` stands for an interpreter without
// ipykernel: it says so on stderr and leaves with status 1.
#include "base/arena.h"
#include "base/json.h"
#include "base/sha256.h"
#include "net/jupyter.h"
#include "net/zmtp.h"
#include "platform/os.h"
#include "platform/socket.h"
#include "fake_table.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { SHELL, IOPUB, STDIN, CONTROL, KINDS };
#define MAX_CONNS 32

typedef struct Conn {
    int fd, kind;
    ZmtpReader reader;
    bool subscribed;
} Conn;

static Conn g_conns[MAX_CONNS];
static u32 g_conn_count;
static JupyterConnection g_info;
static volatile sig_atomic_t g_interrupted;

// The cell being run: where it has got to, and what it waits for.
typedef struct Run {
    bool active, asks, sleeping, failed;
    char *code;
    usize at;
    char *parent; // the request's header
    int shell_fd;
    i64 deadline_ms;
    char ask_into[64];
    bool has_value;
    char value[256];
} Run;
static Run g_run;
static i64 g_count;

typedef struct Var {
    char name[64];
    bool is_text, is_table;
    i64 number;
    char text[256];
} Var;
static Var g_vars[64];
static u32 g_var_count;

static void on_sigint(int sig) {
    UNUSED(sig);
    g_interrupted = 1;
}

static void write_all(int fd, const u8 *data, usize len) {
    while (len) {
        ssize_t n = write(fd, data, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        data += n, len -= (usize)n;
    }
}

static void hex(char *out, const u8 *bytes, usize n) {
    for (usize i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", bytes[i]);
}

static Str signature(Arena *a, const Str four[4]) {
    usize key_len = strlen(g_info.key);
    if (!key_len) return S("");
    ByteBuf all = {0};
    for (u32 i = 0; i < 4; i++) array_append(&all, (const u8 *)four[i].ptr, four[i].len);
    u8 mac[32];
    hmac_sha256(mac, g_info.key, key_len, all.items, all.len);
    array_free(&all);
    char *out = arena_push(a, 65, 1);
    hex(out, mac, 32);
    return (Str){out, 64};
}

// A message to one connection. On iopub the first part is a topic, as a kernel sends.
static void send_to(int fd, bool topic, const char *type, const char *parent, Str content) {
    static u32 serial;
    Arena *a = arena_new(0);
    Str header = str_fmt(a,
                         "{\"msg_id\":\"fake-%u\",\"session\":\"fake\",\"username\":\"kernel\","
                         "\"date\":\"2026-01-01T00:00:00.000000Z\",\"msg_type\":\"%s\","
                         "\"version\":\"5.3\"}",
                         ++serial, type);
    Str four[4] = {header, str_from_cstr(parent ? parent : "{}"), S("{}"), content};
    Str parts[7];
    u32 n = 0;
    if (topic) parts[n++] = str_fmt(a, "kernel.fake.%s", type);
    parts[n++] = S("<IDS|MSG>");
    parts[n++] = signature(a, four);
    for (u32 i = 0; i < 4; i++) parts[n++] = four[i];
    ByteBuf out = {0};
    zmtp_message(&out, parts, n);
    write_all(fd, out.items, out.len);
    array_free(&out);
    arena_free(a);
}

static void publish(const char *type, const char *parent, Str content) {
    for (u32 i = 0; i < g_conn_count; i++)
        if (g_conns[i].kind == IOPUB && g_conns[i].subscribed && g_conns[i].fd >= 0)
            send_to(g_conns[i].fd, true, type, parent, content);
}

static void status(const char *state, const char *parent) {
    char content[64];
    snprintf(content, sizeof content, "{\"execution_state\":\"%s\"}", state);
    publish("status", parent, str_from_cstr(content));
}

static Str quoted(Arena *a, Str text) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_write_str(&w, text);
    Str out = str_dup(a, (Str){(char *)b.items, b.len});
    array_free(&b);
    return out;
}

static void stream(const char *name, Str text) {
    Arena *a = arena_new(0);
    Str q = quoted(a, text);
    publish("stream", g_run.parent,
            str_fmt(a, "{\"name\":\"%s\",\"text\":%.*s}", name, STR_ARG(q)));
    arena_free(a);
}

static void error(const char *ename, const char *evalue) {
    Arena *a = arena_new(0);
    Str q = quoted(a, str_from_cstr(evalue));
    Str content = str_fmt(a,
                          "{\"ename\":\"%s\",\"evalue\":%.*s,\"traceback\":["
                          "\"\\u001b[0;31m%s\\u001b[0m: \",%.*s]}",
                          ename, STR_ARG(q), ename, STR_ARG(q));
    publish("error", g_run.parent, content);
    arena_free(a);
    g_run.failed = true;
}

static Var *var_find(Str name) {
    for (u32 i = 0; i < g_var_count; i++)
        if (str_eq(str_from_cstr(g_vars[i].name), name)) return &g_vars[i];
    return NULL;
}

static Var *var_set(Str name) {
    Var *v = var_find(name);
    if (!v) {
        if (g_var_count == ARRAY_LEN(g_vars) || name.len >= sizeof v->name) return NULL;
        v = &g_vars[g_var_count++];
        memset(v, 0, sizeof *v);
        memcpy(v->name, name.ptr, name.len);
    }
    return v;
}

static bool is_name(Str s) {
    if (!s.len || (s.ptr[0] >= '0' && s.ptr[0] <= '9')) return false;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_'))
            return false;
    }
    return true;
}

// A sum of numbers and names. False (with the unknown name in *unknown) when it is neither.
static bool evaluate(Str text, i64 *out, Str *unknown) {
    *out = 0;
    *unknown = S("");
    text = str_trim(text);
    if (!text.len) return false;
    usize at = 0;
    while (at <= text.len) {
        usize plus = str_find_char(str_sub(text, at, text.len), '+');
        usize end = plus == STR_NPOS ? text.len : at + plus;
        Str term = str_trim(str_sub(text, at, end));
        if (!term.len) return false;
        bool digits = true;
        i64 n = 0;
        for (usize i = 0; i < term.len; i++) {
            if (term.ptr[i] < '0' || term.ptr[i] > '9' || i > 15) digits = false;
            n = n * 10 + (term.ptr[i] - '0');
        }
        if (digits) {
            *out += n;
        } else if (is_name(term)) {
            Var *v = var_find(term);
            if (!v || v->is_text) {
                *unknown = term;
                return false;
            }
            *out += v->number;
        } else {
            return false;
        }
        if (plus == STR_NPOS) break;
        at = end + 1;
    }
    return true;
}

// What is between the first pair of quotes of a line.
static Str in_quotes(Str line) {
    usize open = STR_NPOS;
    for (usize i = 0; i < line.len; i++) {
        if (line.ptr[i] != '"' && line.ptr[i] != '\'') continue;
        if (open == STR_NPOS) {
            open = i;
        } else if (line.ptr[i] == line.ptr[open]) {
            return str_sub(line, open + 1, i);
        }
    }
    return S("");
}

static void finish(void) {
    Arena *a = arena_new(0);
    Str reply = g_run.failed
                    ? str_fmt(a,
                              "{\"status\":\"error\",\"execution_count\":%lld,\"ename\":\"Error\","
                              "\"evalue\":\"\",\"traceback\":[]}",
                              (long long)g_count)
                    : str_fmt(a,
                              "{\"status\":\"ok\",\"execution_count\":%lld,\"payload\":[],"
                              "\"user_expressions\":{}}",
                              (long long)g_count);
    send_to(g_run.shell_fd, false, "execute_reply", g_run.parent, reply);
    status("idle", g_run.parent);
    arena_free(a);
    free(g_run.code);
    free(g_run.parent);
    g_run = (Run){0};
}

// Runs the cell from where it is until it ends, asks for input or sleeps.
static void run_on(void) {
    Arena *a = arena_new(0);
    Str code = str_from_cstr(g_run.code);
    while (!g_run.failed && g_run.at < code.len) {
        usize nl = str_find_char(str_sub(code, g_run.at, code.len), '\n');
        usize end = nl == STR_NPOS ? code.len : g_run.at + nl;
        Str line = str_trim(str_sub(code, g_run.at, end));
        bool last = true;
        for (usize i = end; i < code.len; i++)
            if (code.ptr[i] != '\n' && code.ptr[i] != ' ') last = false;
        g_run.at = MIN(end + 1, code.len);
        usize eq = str_find_char(line, '=');
        if (!line.len || line.ptr[0] == '#' || str_starts_with(line, S("import "))) continue;
        if (str_starts_with(line, S("print("))) {
            Str text = in_quotes(line);
            Str inner = str_sub(line, 6, line.len - 1);
            Var *v = var_find(str_trim(inner));
            i64 n;
            Str unknown;
            if (v && v->is_text)
                text = str_from_cstr(v->text);
            else if (!text.len && evaluate(inner, &n, &unknown))
                text = str_fmt(a, "%lld", (long long)n);
            bool err = str_find(line, S("sys.stderr")) != STR_NPOS;
            stream(err ? "stderr" : "stdout", str_concat(a, text, S("\n")));
        } else if (str_starts_with(line, S("raise "))) {
            usize paren = str_find_char(line, '(');
            Str ename = str_sub(line, 6, paren == STR_NPOS ? line.len : paren);
            error(str_cstr(a, ename), str_cstr(a, in_quotes(line)));
        } else if (str_find(line, S("input(")) != STR_NPOS) {
            Str into = eq == STR_NPOS ? S("") : str_trim(str_sub(line, 0, eq));
            snprintf(g_run.ask_into, sizeof g_run.ask_into, "%.*s", STR_ARG(into));
            Str q = quoted(a, in_quotes(line));
            bool password = str_find(line, S("getpass")) != STR_NPOS;
            for (u32 i = 0; i < g_conn_count; i++)
                if (g_conns[i].kind == STDIN && g_conns[i].fd >= 0)
                    send_to(g_conns[i].fd, false, "input_request", g_run.parent,
                            str_fmt(a, "{\"prompt\":%.*s,\"password\":%s}", STR_ARG(q),
                                    password ? "true" : "false"));
            g_run.asks = true;
            arena_free(a);
            return;
        } else if (str_starts_with(line, S("time.sleep("))) {
            g_run.sleeping = true;
            g_run.deadline_ms = os_wall_ms() + 1000 * (i64)atoi(line.ptr + 11);
            arena_free(a);
            return;
        } else if (str_starts_with(line, S("show("))) {
            // A 1x1 red PNG.
            publish("display_data", g_run.parent,
                    S("{\"data\":{\"image/"
                      "png\":\"iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4"
                      "2mP8z8DwHwAFBQIAX8jx0gAAAABJRU5ErkJggg==\",\"text/plain\":\"<Figure>\"},"
                      "\"metadata\":{}}"));
        } else if (str_starts_with(line, S("HTML("))) {
            Str q = quoted(a, in_quotes(line));
            publish("execute_result", g_run.parent,
                    str_fmt(a,
                            "{\"data\":{\"text/html\":%.*s},\"metadata\":{},"
                            "\"execution_count\":%lld}",
                            STR_ARG(q), (long long)g_count));
        } else if (str_starts_with(line, S("clear_output("))) {
            publish("clear_output", g_run.parent, S("{\"wait\":false}"));
        } else if (eq != STR_NPOS && is_name(str_trim(str_sub(line, 0, eq)))) {
            i64 n;
            Str unknown;
            Str right = str_sub(line, eq + 1, line.len);
            Var *v = var_set(str_trim(str_sub(line, 0, eq)));
            Str text = in_quotes(right);
            if (v && str_starts_with(str_trim(right), S("frame("))) {
                v->is_text = false, v->is_table = true;
                v->number = atoi(str_trim(right).ptr + 6);
            } else if (v && evaluate(right, &n, &unknown)) {
                v->is_text = false, v->is_table = false, v->number = n;
            } else if (v && text.len) {
                v->is_text = true;
                snprintf(v->text, sizeof v->text, "%.*s", STR_ARG(text));
            } else {
                error("SyntaxError", "invalid syntax");
            }
        } else {
            i64 n;
            Str unknown;
            Var *v = var_find(line);
            if (v && v->is_text) {
                if (last) {
                    Str q = quoted(a, str_fmt(a, "'%s'", v->text));
                    publish("execute_result", g_run.parent,
                            str_fmt(a,
                                    "{\"data\":{\"text/plain\":%.*s},\"metadata\":{},"
                                    "\"execution_count\":%lld}",
                                    STR_ARG(q), (long long)g_count));
                }
            } else if (evaluate(line, &n, &unknown)) {
                if (last)
                    publish("execute_result", g_run.parent,
                            str_fmt(a,
                                    "{\"data\":{\"text/plain\":\"%lld\"},\"metadata\":{},"
                                    "\"execution_count\":%lld}",
                                    (long long)n, (long long)g_count));
            } else if (unknown.len) {
                error("NameError",
                      str_cstr(a, str_fmt(a, "name '%.*s' is not defined", STR_ARG(unknown))));
            } else {
                error("SyntaxError", "invalid syntax");
            }
        }
    }
    arena_free(a);
    finish();
}

static const char *raw_header(Arena *a, const Str *parts, u32 count, bool *signed_right) {
    u32 at = 0;
    while (at < count && !str_eq(parts[at], S("<IDS|MSG>"))) at++;
    *signed_right = false;
    if (count < 6 || at > count - 6) return NULL;
    *signed_right = str_eq(signature(a, parts + at + 2), parts[at + 1]);
    return str_cstr(a, parts[at + 2]);
}

static void on_message(Conn *c, Arena *a, const Str *parts, u32 count) {
    if (c->kind == IOPUB) {
        if (count == 1 && parts[0].len >= 1 && parts[0].ptr[0] == 1) c->subscribed = true;
        return;
    }
    bool signed_right;
    const char *header = raw_header(a, parts, count, &signed_right);
    JupyterMsg msg;
    if (!header || !signed_right ||
        !jupyter_parse(a, parts, count, str_from_cstr(g_info.key), &msg)) {
        fprintf(stderr, "fake_kernel: a request that is not signed with the key\n");
        exit(3);
    }
    if (str_eq(msg.type, S("kernel_info_request"))) {
        status("busy", header);
        send_to(c->fd, false, "kernel_info_reply", header,
                S("{\"status\":\"ok\",\"protocol_version\":\"5.3\",\"implementation\":\"fake\","
                  "\"implementation_version\":\"1\",\"language_info\":{\"name\":\"python\","
                  "\"version\":\"3.12.0\",\"mimetype\":\"text/x-python\","
                  "\"file_extension\":\".py\"},\"banner\":\"A scripted kernel\"}"));
        status("idle", header);
    } else if (str_eq(msg.type, S("execute_request"))) {
        Str code = json_str(json_get(msg.content, "code"), S(""));
        bool silent = json_bool(json_get(msg.content, "silent"), false);
        // A table asked for aside: its page is printed, and nothing else is run.
        FakeTableAsk ask;
        if (fake_table_ask(code, &ask)) {
            Var *v = var_find(ask.name);
            Str page =
                v && v->is_table ? fake_table_page(a, &ask, (u32)v->number)
                : v ? fake_table_error(a, "TypeError: a value of type int is not a table", S(""))
                    : fake_table_error(a, "NameError: name is not defined: ", ask.name);
            g_run = (Run){.active = true, .shell_fd = c->fd};
            g_run.code = strdup("");
            g_run.parent = strdup(header);
            status("busy", header);
            stream("stdout", str_concat(a, page, S("\n")));
            finish(); // like any silent request, it leaves the count as it was
            return;
        }
        g_run = (Run){.active = true, .shell_fd = c->fd};
        g_run.code = strdup(str_cstr(a, code));
        g_run.parent = strdup(header);
        if (!silent) g_count++;
        status("busy", header);
        if (!silent) {
            Str q = quoted(a, code);
            publish("execute_input", header,
                    str_fmt(a, "{\"code\":%.*s,\"execution_count\":%lld}", STR_ARG(q),
                            (long long)g_count));
        }
        run_on();
    } else if (str_eq(msg.type, S("input_reply"))) {
        if (!g_run.asks) return;
        Str value = json_str(json_get(msg.content, "value"), S(""));
        Var *v = g_run.ask_into[0] ? var_set(str_from_cstr(g_run.ask_into)) : NULL;
        if (v) {
            v->is_text = true;
            snprintf(v->text, sizeof v->text, "%.*s", STR_ARG(value));
        }
        g_run.asks = false;
        run_on();
    } else if (str_eq(msg.type, S("interrupt_request"))) {
        g_interrupted = 1;
        send_to(c->fd, false, "interrupt_reply", header, S("{\"status\":\"ok\"}"));
    } else if (str_eq(msg.type, S("shutdown_request"))) {
        bool restart = json_bool(json_get(msg.content, "restart"), false);
        send_to(c->fd, false, "shutdown_reply", header,
                restart ? S("{\"status\":\"ok\",\"restart\":true}")
                        : S("{\"status\":\"ok\",\"restart\":false}"));
        exit(0);
    }
}

int main(int argc, char **argv) {
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-module")) {
            fprintf(stderr, "/usr/bin/python3: No module named ipykernel_launcher\n");
            return 1;
        }
        if (!strcmp(argv[i], "-f") && i + 1 < argc) file = argv[++i];
    }
    Arena *arena = arena_new(0);
    Str text;
    if (!file || !os_read_file(arena, file, &text) ||
        !jupyter_connection_parse(arena, text, &g_info)) {
        fprintf(stderr, "fake_kernel: no connection file\n");
        return 2;
    }
    struct sigaction sa = {0};
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    const u16 ports[KINDS] = {g_info.shell_port, g_info.iopub_port, g_info.stdin_port,
                              g_info.control_port};
    int listeners[KINDS];
    for (u32 i = 0; i < KINDS; i++) {
        u16 bound;
        listeners[i] = socket_listen(g_info.ip, ports[i], &bound);
        if (listeners[i] < 0) {
            fprintf(stderr, "fake_kernel: port %u is taken\n", ports[i]);
            return 2;
        }
    }
    for (;;) {
        struct pollfd fds[KINDS + MAX_CONNS + 1];
        u32 n = 0;
        for (u32 i = 0; i < KINDS; i++) fds[n++] = (struct pollfd){listeners[i], POLLIN, 0};
        for (u32 i = 0; i < g_conn_count; i++) fds[n++] = (struct pollfd){g_conns[i].fd, POLLIN, 0};
        // The editor's end of stdin closing means the editor is gone.
        fds[n++] = (struct pollfd){0, 0, 0};
        int timeout = g_run.sleeping ? 20 : 1000;
        int got = poll(fds, n, timeout);
        if (g_run.sleeping && (g_interrupted || os_wall_ms() >= g_run.deadline_ms)) {
            g_run.sleeping = false;
            if (g_interrupted) error("KeyboardInterrupt", "");
            g_interrupted = 0;
            run_on();
        } else if (g_run.asks && g_interrupted) {
            g_run.asks = false;
            g_interrupted = 0;
            error("KeyboardInterrupt", "Interrupted by user");
            run_on();
        } else if (!g_run.active) {
            g_interrupted = 0;
        }
        if (got <= 0) continue;
        if (fds[n - 1].revents & (POLLHUP | POLLERR | POLLNVAL)) return 0;
        for (u32 i = 0; i < KINDS; i++) {
            if (!(fds[i].revents & POLLIN) || g_conn_count == MAX_CONNS) continue;
            int fd = socket_accept(listeners[i]);
            if (fd < 0) continue;
            g_conns[g_conn_count++] = (Conn){.fd = fd, .kind = (int)i};
            ByteBuf hello = {0};
            zmtp_greeting(&hello);
            write_all(fd, hello.items, hello.len);
            array_free(&hello);
        }
        for (u32 i = 0; i < g_conn_count && KINDS + i < n - 1; i++) {
            Conn *c = &g_conns[i];
            if (c->fd < 0 || !(fds[KINDS + i].revents & (POLLIN | POLLHUP))) continue;
            u8 buf[65536];
            ssize_t r = read(c->fd, buf, sizeof buf);
            if (r <= 0) {
                if (r < 0 && errno == EINTR) continue;
                close(c->fd);
                zmtp_reader_free(&c->reader);
                *c = g_conns[--g_conn_count];
                i--;
                continue;
            }
            zmtp_feed(&c->reader, buf, (usize)r);
        }
        // Requests are taken one at a time: while a cell runs, the shell waits.
        for (u32 i = 0; i < g_conn_count; i++) {
            Conn *c = &g_conns[i];
            for (;;) {
                if (c->kind == SHELL && g_run.active) break;
                Arena *a = arena_new(0);
                Str *parts;
                u32 count;
                ZmtpEvent ev = zmtp_next(&c->reader, a, &parts, &count);
                if (ev == ZMTP_PEER) {
                    ByteBuf ready = {0};
                    zmtp_ready(&ready, c->kind == IOPUB ? "PUB" : "ROUTER", S(""));
                    write_all(c->fd, ready.items, ready.len);
                    array_free(&ready);
                } else if (ev == ZMTP_MESSAGE) {
                    on_message(c, a, parts, count);
                }
                arena_free(a);
                if (ev == ZMTP_WAIT || ev == ZMTP_FAILED) break;
            }
        }
    }
}
