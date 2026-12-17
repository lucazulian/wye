// Messages from a kernel on arbitrary bytes: as the parts of a message with and without a
// key, as a connection file, and as the content of every kind of message a notebook reads.
// Nothing unsigned is taken when there is a key, and an output made from a message is JSON a
// notebook can keep.
#include "base/arena.h"
#include "base/json.h"
#include "net/jupyter.h"
#include "text/notebook.h"

#include <string.h>

static void check_event(Arena *a, const JupyterMsg *m) {
    JupyterEvent ev;
    jupyter_event(a, m, &ev);
    ASSERT(ev.kind <= JUPYTER_DONE);
    ASSERT(ev.count >= -1);
    ASSERT(str_eq(ev.parent_id, m->parent_id));
    if (ev.kind != JUPYTER_OUTPUT) {
        ASSERT(ev.output.len == 0);
        return;
    }
    // What goes into a notebook's file is an object, and the notebook takes it.
    const JsonValue *v = json_parse(a, ev.output, NULL);
    ASSERT(v && v->type == JSON_OBJECT);
    ASSERT(json_str(json_get(v, "output_type"), S("")).len > 0);
    Str text = S("{\"cells\":[{\"cell_type\":\"code\",\"execution_count\":null,\"outputs\":[],"
                 "\"source\":\"\"}],\"nbformat\":4,\"nbformat_minor\":4}");
    Notebook nb;
    Str error;
    bool parsed = notebook_parse(a, text, &nb, &error);
    ASSERT(parsed);
    NbEdits edits = {0};
    bool made = notebook_append_output(a, text, &nb, 0, ev.output, &edits);
    ASSERT(made && edits.len);
    Str next = notebook_apply(a, text, edits.items, edits.len);
    array_free(&edits);
    bool again = notebook_parse(a, next, &nb, &error);
    ASSERT(again && nb.count == 1 && nb.cells[0].output_count == 1);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Arena *a = arena_new(0);
    Str all = {(const char *)data, size};

    JupyterConnection conn;
    if (jupyter_connection_parse(a, all, &conn)) {
        ASSERT(conn.shell_port && conn.iopub_port && conn.stdin_port && conn.control_port);
        ASSERT(conn.ip[0] && strlen(conn.ip) < sizeof conn.ip &&
               strlen(conn.key) < sizeof conn.key);
        JupyterConnection back;
        bool again = jupyter_connection_parse(a, jupyter_connection_write(a, &conn), &back);
        ASSERT(again && !memcmp(&conn, &back, sizeof conn));
    }

    // The bytes cut into parts at each 0xFF.
    Str parts[16];
    u32 count = 0;
    usize start = 0;
    for (usize i = 0; i <= size && count < ARRAY_LEN(parts); i++) {
        if (i < size && data[i] != 0xFF) continue;
        parts[count++] = (Str){(const char *)data + start, i - start};
        start = i + 1;
    }
    JupyterMsg m;
    if (jupyter_parse(a, parts, count, S(""), &m)) {
        ASSERT(m.type.len && m.content && m.content->type == JSON_OBJECT);
        check_event(a, &m);
    }
    // With a key, bytes that were not signed with it are never a message: finding the
    // signature of a key one does not have is not something a fuzzer does.
    ASSERT(!jupyter_parse(a, parts, count, S("a key the bytes do not know"), &m));

    // The bytes as the content of each kind of message, when they are an object.
    static const char *const k_types[] = {
        "status",
        "stream",
        "display_data",
        "execute_result",
        "error",
        "clear_output",
        "execute_input",
        "execute_reply",
        "input_request",
        "kernel_info_reply",
        "update_display_data",
        "shutdown_reply",
        "interrupt_reply",
        "comm_msg",
    };
    Str built[6] = {S("<IDS|MSG>"), S(""), S(""), S("{\"msg_id\":\"p\"}"), S("{}"), all};
    for (u32 i = 0; i < ARRAY_LEN(k_types); i++) {
        built[2] = str_fmt(a, "{\"msg_id\":\"m\",\"msg_type\":\"%s\"}", k_types[i]);
        if (!jupyter_parse(a, built, 6, S(""), &m)) break;
        check_event(a, &m);
        // Signed by the sender, it is read under that key and no other.
        Str sent[6];
        jupyter_message(a, S("k"), S("s"), k_types[i], all, NULL, sent);
        bool mine = jupyter_parse(a, sent, 6, S("k"), &m);
        ASSERT(mine && str_eq(m.type, str_from_cstr(k_types[i])));
        ASSERT(!jupyter_parse(a, sent, 6, S("K"), &m));
    }
    arena_free(a);
    return 0;
}
