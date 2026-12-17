#include "net/jupyter.h"

#include "base/sha256.h"
#include "net/zmtp.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// --- the connection file --------------------------------------------------------------------

static void hex(char *out, const u8 *bytes, usize n) {
    static const char digits[] = "0123456789abcdef";
    for (usize i = 0; i < n; i++) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
    out[2 * n] = 0;
}

bool jupyter_connection_new(JupyterConnection *out) {
    *out = (JupyterConnection){.ip = "127.0.0.1"};
    // Five ports the system says are free. They are let go before the kernel takes them, as
    // every Jupyter client does: nothing else is told to listen there in between.
    u16 *ports[5] = {&out->shell_port, &out->iopub_port, &out->stdin_port, &out->control_port,
                     &out->hb_port};
    int fds[5];
    bool ok = true;
    for (u32 i = 0; i < 5; i++) {
        fds[i] = socket_listen("127.0.0.1", 0, ports[i]);
        // A port is written only for a socket that listens.
        if (!*ports[i]) ok = false;
    }
    for (u32 i = 0; i < 5; i++)
        if (fds[i] >= 0) close(fds[i]);
    u8 key[32];
    os_random(key, sizeof key);
    hex(out->key, key, sizeof key);
    return ok;
}

Str jupyter_connection_write(Arena *arena, const JupyterConnection *c) {
    ByteBuf b = {0};
    JsonWriter w = json_writer_pretty(&b, 2);
    json_begin_object(&w);
    json_key(&w, "shell_port");
    json_write_int(&w, c->shell_port);
    json_key(&w, "iopub_port");
    json_write_int(&w, c->iopub_port);
    json_key(&w, "stdin_port");
    json_write_int(&w, c->stdin_port);
    json_key(&w, "control_port");
    json_write_int(&w, c->control_port);
    json_key(&w, "hb_port");
    json_write_int(&w, c->hb_port);
    json_key(&w, "ip");
    json_write_str(&w, str_from_cstr(c->ip));
    json_key(&w, "key");
    json_write_str(&w, str_from_cstr(c->key));
    json_key(&w, "transport");
    json_write_str(&w, S("tcp"));
    json_key(&w, "signature_scheme");
    json_write_str(&w, S("hmac-sha256"));
    json_end_object(&w);
    Str out = str_dup(arena, (Str){(char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return out;
}

static bool read_port(const JsonValue *v, const char *name, u16 *out) {
    const JsonValue *p = json_get(v, name);
    if (!p || p->type != JSON_NUMBER || p->number < 1 || p->number > 65535 ||
        p->number != (f64)(u32)p->number)
        return false;
    *out = (u16)p->number;
    return true;
}

bool jupyter_connection_parse(Arena *arena, Str text, JupyterConnection *out) {
    *out = (JupyterConnection){0};
    const JsonValue *v = json_parse(arena, text, NULL);
    if (!v || v->type != JSON_OBJECT) return false;
    if (!str_eq(json_str(json_get(v, "transport"), S("tcp")), S("tcp"))) return false;
    Str ip = json_str(json_get(v, "ip"), S("127.0.0.1")), key = json_str(json_get(v, "key"), S(""));
    if (!ip.len || ip.len >= sizeof out->ip || key.len >= sizeof out->key) return false;
    // An address, not a name with something else in it.
    for (usize i = 0; i < ip.len; i++) {
        char c = ip.ptr[i];
        bool fine = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    c == '.' || c == ':' || c == '-';
        if (!fine) return false;
    }
    for (usize i = 0; i < key.len; i++)
        if ((u8)key.ptr[i] < 0x20 || (u8)key.ptr[i] > 0x7e) return false;
    if (key.len &&
        !str_eq(json_str(json_get(v, "signature_scheme"), S("hmac-sha256")), S("hmac-sha256")))
        return false;
    memcpy(out->ip, ip.ptr, ip.len);
    if (key.len) memcpy(out->key, key.ptr, key.len);
    bool ok = read_port(v, "shell_port", &out->shell_port) &&
              read_port(v, "iopub_port", &out->iopub_port) &&
              read_port(v, "stdin_port", &out->stdin_port) &&
              read_port(v, "control_port", &out->control_port) &&
              read_port(v, "hb_port", &out->hb_port);
    if (!ok) *out = (JupyterConnection){0};
    return ok;
}

// --- messages -------------------------------------------------------------------------------

#define DELIMITER "<IDS|MSG>"
// An HMAC-SHA256 as hexadecimal.
#define SIGNATURE_LEN 64

// The signature of the four JSON parts, as hexadecimal; "" without a key.
static Str sign(Arena *arena, Str key, const Str four[4]) {
    if (!key.len) return S("");
    usize total = 0;
    for (u32 i = 0; i < 4; i++) total += four[i].len;
    u8 *all = arena_push(arena, total, 1);
    usize n = 0;
    for (u32 i = 0; i < 4; i++) {
        if (four[i].len) memcpy(all + n, four[i].ptr, four[i].len);
        n += four[i].len;
    }
    u8 mac[32];
    hmac_sha256(mac, key.ptr, key.len, all, total);
    char *out = arena_push(arena, SIGNATURE_LEN + 1, 1);
    hex(out, mac, sizeof mac);
    return (Str){out, SIGNATURE_LEN};
}

void jupyter_message(Arena *arena, Str key, Str session, const char *type, Str content,
                     char id[JUPYTER_ID_LEN + 1], Str parts[6]) {
    u8 random[JUPYTER_ID_LEN / 2];
    os_random(random, sizeof random);
    char own[JUPYTER_ID_LEN + 1];
    hex(own, random, sizeof random);
    if (id) memcpy(id, own, sizeof own);
    char date[40];
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S.000000Z", &tm);
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "msg_id");
    json_write_str(&w, str_from_cstr(own));
    json_key(&w, "session");
    json_write_str(&w, session);
    json_key(&w, "username");
    json_write_str(&w, S("wye"));
    json_key(&w, "date");
    json_write_str(&w, str_from_cstr(date));
    json_key(&w, "msg_type");
    json_write_str(&w, str_from_cstr(type));
    json_key(&w, "version");
    json_write_str(&w, S("5.3"));
    json_end_object(&w);
    Str four[4] = {str_dup(arena, (Str){(char *)b.items, b.len}), S("{}"), S("{}"),
                   content.len ? content : S("{}")};
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    parts[0] = S(DELIMITER);
    parts[1] = sign(arena, key, four);
    for (u32 i = 0; i < 4; i++) parts[2 + i] = four[i];
}

// Whether two strings are equal, in a time that does not say where they differ.
static bool same(Str a, Str b) {
    if (a.len != b.len) return false;
    u8 diff = 0;
    for (usize i = 0; i < a.len; i++) diff |= (u8)(a.ptr[i] ^ b.ptr[i]);
    return diff == 0;
}

bool jupyter_parse(Arena *arena, const Str *parts, u32 count, Str key, JupyterMsg *out) {
    *out = (JupyterMsg){0};
    // Identities come first, then the delimiter, the signature and four parts of JSON.
    u32 at = 0;
    while (at < count && !str_eq(parts[at], S(DELIMITER))) at++;
    if (count < 6 || at > count - 6) return false;
    const Str *four = parts + at + 2;
    if (key.len && !same(sign(arena, key, four), parts[at + 1])) return false;
    const JsonValue *header = json_parse(arena, four[0], NULL);
    const JsonValue *parent = json_parse(arena, four[1], NULL);
    const JsonValue *content = json_parse(arena, four[3], NULL);
    if (!content || content->type != JSON_OBJECT) return false;
    // A header that is not an object has no type, which is refused below.
    out->type = json_str(json_get(header, "msg_type"), S(""));
    out->id = json_str(json_get(header, "msg_id"), S(""));
    out->parent_id = json_str(json_get(parent, "msg_id"), S(""));
    out->content = content;
    return out->type.len > 0 && out->type.len < 64;
}

// A text the protocol sends as a string, or (in old kernels) as a list of lines.
static Str text_of(Arena *arena, const JsonValue *v) {
    if (!v) return S("");
    if (v->type == JSON_STRING) return v->string;
    if (v->type != JSON_ARRAY) return S("");
    Str all = S("");
    for (u32 i = 0; i < v->item_count; i++)
        if (v->items[i]->type == JSON_STRING) all = str_concat(arena, all, v->items[i]->string);
    return all;
}

static Str written(Arena *arena, ByteBuf *b) {
    Str out = str_dup(arena, (Str){(char *)b->items, b->len});
    array_free(b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return out;
}

// A value of the content, or `fallback` JSON when it is absent or not of the type it must be.
static void member(JsonWriter *w, const JsonValue *content, const char *name, JsonType type,
                   const char *fallback) {
    const JsonValue *v = json_get(content, name);
    json_key(w, name);
    if (v && v->type == type)
        json_write_value(w, v);
    else
        json_write_raw(w, str_from_cstr(fallback));
}

void jupyter_event(Arena *arena, const JupyterMsg *msg, JupyterEvent *out) {
    *out = (JupyterEvent){.parent_id = msg->parent_id, .count = -1};
    const JsonValue *c = msg->content;
    const JsonValue *count = json_get(c, "execution_count");
    if (count && count->type == JSON_NUMBER && count->number >= 0 && count->number < 1e15)
        out->count = (i64)count->number;
    Str type = msg->type;
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    if (str_eq(type, S("status"))) {
        out->kind = JUPYTER_STATUS;
        out->state = json_str(json_get(c, "execution_state"), S(""));
    } else if (str_eq(type, S("stream"))) {
        out->kind = JUPYTER_STREAM;
        out->is_stderr = str_eq(json_str(json_get(c, "name"), S("")), S("stderr"));
        out->text = text_of(arena, json_get(c, "text"));
    } else if (str_eq(type, S("display_data")) || str_eq(type, S("execute_result")) ||
               str_eq(type, S("update_display_data"))) {
        // As the notebook's format writes it: the same members, and the type's name.
        bool result = str_eq(type, S("execute_result"));
        out->kind = JUPYTER_OUTPUT;
        json_begin_object(&w);
        member(&w, c, "data", JSON_OBJECT, "{}");
        if (result) {
            json_key(&w, "execution_count");
            if (out->count >= 0)
                json_write_int(&w, out->count);
            else
                json_write_null(&w);
        }
        member(&w, c, "metadata", JSON_OBJECT, "{}");
        json_key(&w, "output_type");
        json_write_str(&w, result ? S("execute_result") : S("display_data"));
        json_end_object(&w);
        out->output = written(arena, &b);
    } else if (str_eq(type, S("error"))) {
        out->kind = JUPYTER_OUTPUT;
        json_begin_object(&w);
        member(&w, c, "ename", JSON_STRING, "\"\"");
        member(&w, c, "evalue", JSON_STRING, "\"\"");
        json_key(&w, "output_type");
        json_write_str(&w, S("error"));
        member(&w, c, "traceback", JSON_ARRAY, "[]");
        json_end_object(&w);
        out->output = written(arena, &b);
    } else if (str_eq(type, S("clear_output"))) {
        out->kind = JUPYTER_CLEAR;
    } else if (str_eq(type, S("execute_input"))) {
        out->kind = JUPYTER_INPUT;
    } else if (str_eq(type, S("execute_reply"))) {
        out->kind = JUPYTER_REPLY;
        out->ok = str_eq(json_str(json_get(c, "status"), S("")), S("ok"));
    } else if (str_eq(type, S("kernel_info_reply"))) {
        out->kind = JUPYTER_INFO;
        out->text = json_str(json_get(c, "banner"), S(""));
        out->state = json_str(json_path(c, "language_info.name"), S(""));
    } else if (str_eq(type, S("input_request"))) {
        out->kind = JUPYTER_ASKS;
        out->text = json_str(json_get(c, "prompt"), S(""));
        out->password = json_bool(json_get(c, "password"), false);
    } else if (str_eq(type, S("interrupt_reply")) || str_eq(type, S("shutdown_reply"))) {
        out->kind = JUPYTER_DONE;
        out->restart = json_bool(json_get(c, "restart"), false);
    }
    array_free(&b); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

Str jupyter_execute_content(Arena *arena, Str code, bool silent) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "code");
    json_write_str(&w, code);
    json_key(&w, "silent");
    json_write_bool(&w, silent);
    json_key(&w, "store_history");
    json_write_bool(&w, !silent);
    json_key(&w, "user_expressions");
    json_write_raw(&w, S("{}"));
    json_key(&w, "allow_stdin");
    json_write_bool(&w, !silent);
    json_key(&w, "stop_on_error");
    json_write_bool(&w, true);
    json_end_object(&w);
    return written(arena, &b);
}

Str jupyter_input_content(Arena *arena, Str value) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "value");
    json_write_str(&w, value);
    json_end_object(&w);
    return written(arena, &b);
}

Str jupyter_shutdown_content(Arena *arena, bool restart) {
    return str_dup(arena, restart ? S("{\"restart\":true}") : S("{\"restart\":false}"));
}

// --- the connections ------------------------------------------------------------------------

typedef struct Link {
    SocketConnect *connecting;
    Channel *ch;
    ZmtpReader reader;
    ByteBuf waiting; // what was sent before the handshake ended
    u64 retry_ns;    // when to try connecting again; 0 while trying or connected
    bool ready, closed;
} Link;

struct JupyterClient {
    Link links[JUPYTER_CHANNELS];
    char key[128], session[JUPYTER_ID_LEN + 1];
    void (*wake)(void *user);
    void *user;
    char failure[96];
    JupyterConnection conn;
    u64 patience_ns; // until when a refused connection is tried again
};

// A kernel takes a moment to listen after it is started: until then it refuses.
#define CONNECT_PATIENCE_NS (30ull * 1000000000ull)
#define CONNECT_RETRY_NS (50ull * 1000000ull)
// How long one attempt to connect may take, and how long what was sent last may take to leave.
#define CONNECT_TIMEOUT_MS 10000
#define CLOSE_FLUSH_MS 200

static u16 link_port(const JupyterClient *c, u32 index) {
    switch (index) {
    case JUPYTER_SHELL:
        return c->conn.shell_port;
    case JUPYTER_IOPUB:
        return c->conn.iopub_port;
    case JUPYTER_STDIN:
        return c->conn.stdin_port;
    default:
        return c->conn.control_port;
    }
}

JupyterClient *jupyter_client_new(const JupyterConnection *conn, void (*wake)(void *user),
                                  void *user) {
    JupyterClient *c = calloc(1, sizeof *c);
    ASSERT(c);
    memcpy(c->key, conn->key, sizeof c->key);
    u8 random[JUPYTER_ID_LEN / 2];
    os_random(random, sizeof random);
    hex(c->session, random, sizeof random);
    c->wake = wake;
    c->user = user;
    c->conn = *conn;
    c->patience_ns = os_now_ns() + CONNECT_PATIENCE_NS;
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++)
        c->links[i].connecting =
            socket_connect(conn->ip, link_port(c, i), CONNECT_TIMEOUT_MS, wake, user);
    return c;
}

void jupyter_client_free(JupyterClient *c) {
    if (!c) return;
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        Link *l = &c->links[i];
        // Both take a link that never had one.
        socket_connect_cancel(l->connecting);
        channel_close(l->ch, CLOSE_FLUSH_MS);
        zmtp_reader_free(&l->reader); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
        array_free(&l->waiting);      // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    free(c); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

static void link_fail(JupyterClient *c, Link *l, const char *why) {
    // A closed link is not looked at again and keeps nothing more to send.
    l->closed = true; // mutate: ignore (it spares work on a dead link; nothing shows it)
    if (!*c->failure) snprintf(c->failure, sizeof c->failure, "%s", why);
}

void jupyter_send(JupyterClient *c, JupyterChannel channel, const char *type, Str content,
                  char id[JUPYTER_ID_LEN + 1]) {
    Link *l = &c->links[channel];
    Arena *arena = arena_new(0); // mutate: ignore (the size of the arena's blocks)
    Str parts[6];
    jupyter_message(arena, str_from_cstr(c->key), str_from_cstr(c->session), type, content, id,
                    parts);
    ByteBuf out = {0};
    zmtp_message(&out, parts, 6);
    if (l->ready)
        channel_send(l->ch, out.items, out.len);
    else if (!l->closed)
        array_append(&l->waiting, out.items, out.len);
    array_free(&out);  // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    arena_free(arena); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
}

static bool before(u64 ns) {
    bool early = os_now_ns() < ns; // mutate: ignore (the very nanosecond is either side's)
    return early;
}

// Moves a link forward: the connection, the handshake, what has arrived.
static void link_pump(JupyterClient *c, u32 index) {
    Link *l = &c->links[index];
    if (l->closed) return;
    if (l->retry_ns) {
        if (before(l->retry_ns)) return;
        l->retry_ns = 0;
        l->connecting =
            socket_connect(c->conn.ip, link_port(c, index), CONNECT_TIMEOUT_MS, c->wake, c->user);
    }
    if (l->connecting) {
        int fd;
        int state = socket_connect_poll(l->connecting, &fd);
        if (state == 0) return;
        l->connecting = NULL;
        if (state != 1) {
            const char *why = "the kernel does not answer";
            u64 again = os_now_ns() + CONNECT_RETRY_NS; // mutate: ignore (only how long it waits)
            if (before(c->patience_ns))
                l->retry_ns = again;
            else
                link_fail(c, l, why); // mutate: ignore (after thirty seconds of refusals)
            return;
        }
        l->ch = channel_open(fd, fd, c->wake, c->user);
        ByteBuf hello = {0};
        zmtp_greeting(&hello);
        channel_send(l->ch, hello.items, hello.len);
        array_free(&hello); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    if (!l->ch) return;
    ByteBuf in = {0};
    bool open = channel_receive(l->ch, &in);
    zmtp_feed(&l->reader, in.items, in.len);
    array_free(&in); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    if (!open) link_fail(c, l, "the kernel closed the connection");
}

bool jupyter_connected(const JupyterClient *c) {
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++)
        if (!c->links[i].ready) return false;
    return true;
}

const char *jupyter_failure(const JupyterClient *c) {
    return c->failure;
}

bool jupyter_poll(JupyterClient *c, Arena *arena, JupyterEvent *out) {
    for (u32 i = 0; i < JUPYTER_CHANNELS; i++) {
        Link *l = &c->links[i];
        link_pump(c, i);
        for (;;) {
            Str *parts;
            u32 count;
            ZmtpEvent ev = zmtp_next(&l->reader, arena, &parts, &count);
            if (ev == ZMTP_WAIT) break;
            if (ev == ZMTP_FAILED) {
                link_fail(c, l, zmtp_error(&l->reader));
                break;
            }
            if (ev == ZMTP_PEER && l->ch) {
                // The greeting was answered: say what this end is.
                ByteBuf ready = {0};
                zmtp_ready(&ready, i == JUPYTER_IOPUB ? "SUB" : "DEALER",
                           i == JUPYTER_IOPUB ? S("") : str_from_cstr(c->session));
                channel_send(l->ch, ready.items, ready.len);
                array_free(&ready); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
            } else if (ev == ZMTP_READY && l->ch) {
                ByteBuf first = {0};
                if (i == JUPYTER_IOPUB) zmtp_subscribe(&first, S(""));
                array_append(&first, l->waiting.items, l->waiting.len);
                channel_send(l->ch, first.items, first.len);
                array_free(&first); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
                // Sent, so not kept until the client goes.
                array_free(&l->waiting); // mutate: ignore (memory kept longer; nothing shows it)
                l->ready = true;
            } else if (ev == ZMTP_MESSAGE) {
                JupyterMsg msg;
                if (!jupyter_parse(arena, parts, count, str_from_cstr(c->key), &msg)) continue;
                jupyter_event(arena, &msg, out);
                out->channel = (JupyterChannel)i;
                if (out->kind != JUPYTER_NONE) return true;
            }
        }
    }
    return false;
}
