#include "debug/dap.h"

#include "base/utf8.h"
#include "language/rpc.h"
#include "platform/os.h"
#include "platform/process.h"
#include "text/rope.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_PENDING 4096
#define MAX_ADAPTER_INPUT MB(32)         // one message of the adapter
#define MAX_BAD_MESSAGES 16              // framed, but not JSON
#define MAX_EXPANDED 256                 // rows of the tree remembered as open
#define MAX_PATH_TEXT 1024               // of such a row
#define MAX_AUTO_DEPTH 12                // rows opened again without being asked
#define START_PATIENCE_NS 30000000000ull // for the answer to "initialize"
#define END_PATIENCE_NS 2000000000ull    // for the adapter to leave when told to

typedef enum ReqKind {
    REQ_INITIALIZE,
    REQ_LAUNCH,
    REQ_CONFIGURED,
    REQ_BREAKPOINTS,
    REQ_THREADS,
    REQ_STACK,
    REQ_SCOPES,
    REQ_VARIABLES,
    REQ_WATCH,
    REQ_EVALUATE,
    REQ_RESUME, // continue and the steps
    REQ_DISCONNECT,
    REQ_OTHER,
} ReqKind;

typedef struct Pending {
    i64 seq;
    ReqKind kind;
    u64 tag;   // which file, row of the tree or watch it is about
    u64 epoch; // what the program's state was when it was sent
    DapEvalFn fn;
    void *user;
} Pending;

typedef struct Thread {
    i64 id;
    char *name;
} Thread;

typedef struct Frame {
    i64 id;
    char *name, *path;
    u32 row;
} Frame;

typedef struct Node {
    u64 serial;
    char *name, *value, *type;
    i64 ref; // the adapter's handle for its members; 0 when it has none
    u32 depth;
    bool scope, expanded;
} Node;

typedef struct Watch {
    u64 serial;
    char *expr, *value;
    bool failed;
} Watch;

typedef struct BreakFile {
    u64 serial;
    char *path;
    const Buffer *buf;     // while the file is open
    Array(Anchor) anchors; // then: one per breakpoint
    usize edits;           // of the buffer when `rows` was computed
    U32Array rows;         // sorted, without repeats
    // What the adapter was last told, and what it answered.
    U32Array sent;
    Array(i64) ids;
    Array(u8) verified;
    i64 asked; // the request the answer is awaited for
    bool answered, stale;
} BreakFile;

struct DapSession {
    DapHost host;
    Process *process;
    bool detached;
    ByteBuf outbox; // detached: what would have been written
    DapState state;
    u64 run; // changes with every start and end
    ByteBuf in;
    usize in_pos;
    Array(Pending) pending;
    i64 seq;
    u64 epoch;
    bool attach, ready, can_configure;
    bool can_clipboard; // "clipboard" is a context of evaluate: the whole value, not cut
    char *arguments, *adapter, *log_path;
    Array(char *) filters; // exceptions the adapter stops at unless told otherwise
    char status[256], reason[64], text[512];
    bool has_exit;
    i64 exit_code;
    u64 place_serial, breaks_serial, next_serial;
    u64 deadline_ns;
    u32 bad;
    bool changed;

    Array(Thread) threads;
    i64 thread;
    Array(Frame) frames;
    u32 frame;
    Array(Node) vars;
    Array(char *) expanded;
    Array(Watch) watches;
    Array(BreakFile) files;
    char *temp_path; // "run to cursor"
    u32 temp_row;
};

// --- small things ------------------------------------------------------------------

static char *dup_text(Str s) {
    if (s.len > DAP_MAX_TEXT) s.len = DAP_MAX_TEXT;
    s.len = utf8_valid_prefix(s);
    char *out = malloc(s.len + 1);
    ASSERT(out);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return out;
}

static char *dup_cstr(const char *s) {
    return dup_text(str_from_cstr(s ? s : ""));
}

static void set_text(char **slot, Str s) {
    free(*slot);
    *slot = dup_text(s);
}

static void copy_text(char *out, usize cap, Str s) {
    if (s.len > cap - 1) s.len = cap - 1;
    s.len = utf8_valid_prefix(s);
    if (s.len) memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    for (char *p = out; *p; p++)
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
}

static void set_status(DapSession *s, const char *fmt, ...) WYE_PRINTF(2, 3);
static void set_status(DapSession *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->status, sizeof s->status, fmt, ap);
    va_end(ap);
    s->changed = true;
}

static void say(DapSession *s, const char *category, Str text) {
    if (s->host.output && text.len) s->host.output(s->host.user, category, text);
}

static bool live(const DapSession *s) {
    return s->state != DAP_OFF;
}

static u32 row_of_line(const JsonValue *line) {
    i64 n = json_int(line, 0);
    return n >= 1 && n <= (i64)UINT32_MAX ? (u32)(n - 1) : 0;
}

// --- sending -----------------------------------------------------------------------

static void send_body(DapSession *s, ByteBuf *body) {
    ByteBuf framed = {0};
    rpc_frame(&framed, (Str){(const char *)body->items, body->len});
    if (s->process) {
        channel_send(process_channel(s->process), framed.items, framed.len);
    } else if (s->detached) {
        if (s->outbox.len > MB(4)) array_clear(&s->outbox);
        array_append(&s->outbox, framed.items, framed.len);
    }
    array_free(&framed);
    array_free(body);
}

typedef struct Message {
    ByteBuf body;
    JsonWriter w;
    i64 seq;
} Message;

// Opens a request up to its "arguments" key.
static void request_begin(DapSession *s, Message *m, const char *command) {
    memset(m, 0, sizeof *m);
    m->seq = ++s->seq;
    m->w = json_writer(&m->body);
    json_begin_object(&m->w);
    json_key(&m->w, "seq");
    json_write_int(&m->w, m->seq);
    json_key(&m->w, "type");
    json_write_str(&m->w, S("request"));
    json_key(&m->w, "command");
    json_write_str(&m->w, str_from_cstr(command));
    json_key(&m->w, "arguments");
}

static void eval_fail(Pending p, const char *why) {
    if (p.fn) p.fn(p.user, false, str_from_cstr(why));
}

static void request_send(DapSession *s, Message *m, ReqKind kind, u64 tag, DapEvalFn fn,
                         void *user) {
    json_end_object(&m->w);
    send_body(s, &m->body);
    // An adapter that never answers must not make this grow for ever.
    if (s->pending.len >= MAX_PENDING) {
        Pending old = s->pending.items[0];
        array_remove(&s->pending, 0);
        eval_fail(old, "the debug adapter did not answer");
    }
    Pending p = {m->seq, kind, tag, s->epoch, fn, user};
    array_push(&s->pending, p);
}

// A request whose arguments are one number.
static void request_simple(DapSession *s, const char *command, const char *key, i64 value,
                           ReqKind kind, u64 tag) {
    Message m;
    request_begin(s, &m, command);
    json_begin_object(&m.w);
    if (key) {
        json_key(&m.w, key);
        json_write_int(&m.w, value);
    }
    json_end_object(&m.w);
    request_send(s, &m, kind, tag, NULL, NULL);
}

// --- what a run leaves behind ------------------------------------------------------

static void node_free(Node *n) {
    free(n->name);
    free(n->value);
    free(n->type);
}

static void clear_vars(DapSession *s) {
    for (usize i = 0; i < s->vars.len; i++) node_free(&s->vars.items[i]);
    array_clear(&s->vars);
}

static void clear_frames(DapSession *s) {
    for (usize i = 0; i < s->frames.len; i++) {
        free(s->frames.items[i].name);
        free(s->frames.items[i].path);
    }
    array_clear(&s->frames);
    s->frame = 0;
}

static void clear_threads(DapSession *s) {
    for (usize i = 0; i < s->threads.len; i++) free(s->threads.items[i].name);
    array_clear(&s->threads);
}

static void clear_watch_values(DapSession *s) {
    for (usize i = 0; i < s->watches.len; i++) {
        set_text(&s->watches.items[i].value, S(""));
        s->watches.items[i].failed = false;
    }
}

// The last thing the adapter wrote to its log: often why it stopped.
static void last_words(const DapSession *s, char *out, usize cap) {
    out[0] = 0;
    if (!s->log_path) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str log;
    if (os_file_info(s->log_path).size < MB(1) && os_read_file(scratch.arena, s->log_path, &log)) {
        log = str_trim(log);
        usize start = log.len;
        while (start > 0 && log.ptr[start - 1] != '\n') start--;
        copy_text(out, cap, str_sub(log, start, log.len));
    }
    scratch_end(scratch);
}

// Ends the run, whatever state it is in. `why` is NULL when it ended as asked.
static void finish(DapSession *s, const char *why) {
    if (!live(s)) return;
    char words[160] = "";
    if (why) last_words(s, words, sizeof words);
    if (s->process) process_stop(s->process, 0);
    s->process = NULL;
    s->detached = false;
    s->run++;
    s->state = DAP_OFF;
    s->ready = false;
    s->deadline_ns = 0;
    array_clear(&s->in);
    s->in_pos = 0;
    s->epoch++;
    clear_vars(s);
    clear_frames(s);
    clear_threads(s);
    clear_watch_values(s);
    s->thread = 0;
    s->reason[0] = s->text[0] = 0;
    free(s->temp_path);
    s->temp_path = NULL;
    for (usize i = 0; i < s->files.len; i++) {
        BreakFile *f = &s->files.items[i];
        array_clear(&f->sent);
        array_clear(&f->ids);
        array_clear(&f->verified);
        f->answered = false;
        f->stale = true;
    }
    for (usize i = 0; i < s->filters.len; i++) free(s->filters.items[i]);
    array_clear(&s->filters);
    if (why)
        set_status(s, "%s%s%s", why, *words ? ": " : "", words);
    else if (s->has_exit)
        set_status(s, "exited with code %lld", (long long)s->exit_code);
    else
        set_status(s, "ended");
    s->place_serial++;
    say(s, "console", str_from_cstr(s->status));
    say(s, "console", S("\n"));
    // Callbacks last: they may start something.
    Pending *pending = s->pending.items;
    usize count = s->pending.len;
    memset(&s->pending, 0, sizeof s->pending);
    for (usize i = 0; i < count; i++) eval_fail(pending[i], "the debugger stopped");
    free(pending);
}

static void begin_end(DapSession *s) {
    if (!live(s) || s->state == DAP_ENDING) return;
    Message m;
    request_begin(s, &m, "disconnect");
    json_begin_object(&m.w);
    json_key(&m.w, "terminateDebuggee");
    json_write_bool(&m.w, !s->attach);
    json_end_object(&m.w);
    request_send(s, &m, REQ_DISCONNECT, 0, NULL, NULL);
    s->state = DAP_ENDING;
    s->deadline_ns = os_now_ns() + END_PATIENCE_NS;
    s->changed = true;
}

// The program runs: what was known about where it stood is gone.
static void set_running(DapSession *s) {
    s->state = DAP_RUNNING;
    s->epoch++;
    clear_vars(s);
    clear_frames(s);
    clear_watch_values(s);
    s->reason[0] = s->text[0] = 0;
    set_status(s, "running");
    s->place_serial++;
}

// --- breakpoints -------------------------------------------------------------------

static BreakFile *find_file(const DapSession *s, const char *path) {
    for (usize i = 0; i < s->files.len; i++)
        if (!strcmp(s->files.items[i].path, path)) return &s->files.items[i];
    return NULL;
}

static BreakFile *add_file(DapSession *s, const char *path) {
    BreakFile *f = find_file(s, path);
    if (f) return f;
    if (s->files.len >= DAP_MAX_BREAK_FILES || !*path) return NULL;
    BreakFile nf = {.serial = ++s->next_serial};
    usize n = strlen(path);
    nf.path = malloc(n + 1); // whole: a cut path would be another file
    ASSERT(nf.path);
    memcpy(nf.path, path, n + 1);
    array_push(&s->files, nf);
    return &array_last(&s->files);
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

static void sort_unique(U32Array *rows) {
    if (!rows->len) return;
    qsort(rows->items, rows->len, sizeof(u32), cmp_u32);
    usize n = 1;
    for (usize i = 1; i < rows->len; i++)
        if (rows->items[i] != rows->items[n - 1]) rows->items[n++] = rows->items[i];
    rows->len = n;
}

// Brings `rows` up to date with the anchors. True when a row has changed.
static bool file_rows(BreakFile *f) {
    if (!f->buf || f->edits == buf_text_edit_count(f->buf)) return false;
    f->edits = buf_text_edit_count(f->buf);
    U32Array rows = {0};
    const Rope *text = buf_text(f->buf);
    for (usize i = 0; i < f->anchors.len; i++)
        array_push(&rows,
                   rope_offset_to_point(text, buf_anchor_offset(f->buf, f->anchors.items[i])).row);
    sort_unique(&rows);
    bool changed = rows.len != f->rows.len ||
                   (rows.len && memcmp(rows.items, f->rows.items, rows.len * sizeof(u32)) != 0);
    // Lines that were joined leave one breakpoint, not two on the same row.
    if (rows.len != f->anchors.len) {
        array_clear(&f->anchors);
        for (usize i = 0; i < rows.len; i++)
            array_push(&f->anchors,
                       buf_anchor_at(f->buf, rope_line_start(text, rows.items[i]), BIAS_RIGHT));
    }
    array_free(&f->rows);
    f->rows = rows;
    return changed;
}

static void file_anchor(BreakFile *f) {
    array_clear(&f->anchors);
    const Rope *text = buf_text(f->buf);
    u32 lines = rope_line_count(text);
    for (usize i = 0; i < f->rows.len; i++) {
        if (f->rows.items[i] >= lines) f->rows.items[i] = lines ? lines - 1 : 0;
        array_push(&f->anchors,
                   buf_anchor_at(f->buf, rope_line_start(text, f->rows.items[i]), BIAS_RIGHT));
    }
    sort_unique(&f->rows);
    f->edits = buf_text_edit_count(f->buf) + 1; // not current: file_rows tidies up
    file_rows(f);
}

static void file_free(BreakFile *f) {
    free(f->path);
    array_free(&f->anchors);
    array_free(&f->rows);
    array_free(&f->sent);
    array_free(&f->ids);
    array_free(&f->verified);
}

static void send_breaks(DapSession *s, BreakFile *f) {
    f->stale = false;
    array_clear(&f->sent);
    array_clear(&f->ids);
    array_clear(&f->verified);
    f->answered = false;
    array_append(&f->sent, f->rows.items, f->rows.len);
    if (s->temp_path && !strcmp(s->temp_path, f->path)) {
        array_push(&f->sent, s->temp_row);
        sort_unique(&f->sent);
    }
    Message m;
    request_begin(s, &m, "setBreakpoints");
    json_begin_object(&m.w);
    json_key(&m.w, "source");
    json_begin_object(&m.w);
    const char *name = strrchr(f->path, '/');
    json_key(&m.w, "name");
    json_write_str(&m.w, str_from_cstr(name ? name + 1 : f->path));
    json_key(&m.w, "path");
    json_write_str(&m.w, str_from_cstr(f->path));
    json_end_object(&m.w);
    json_key(&m.w, "breakpoints");
    json_begin_array(&m.w);
    for (usize i = 0; i < f->sent.len; i++) {
        json_begin_object(&m.w);
        json_key(&m.w, "line");
        json_write_int(&m.w, (i64)f->sent.items[i] + 1);
        json_end_object(&m.w);
    }
    json_end_array(&m.w);
    json_key(&m.w, "sourceModified");
    json_write_bool(&m.w, false);
    json_end_object(&m.w);
    f->asked = m.seq;
    request_send(s, &m, REQ_BREAKPOINTS, f->serial, NULL, NULL);
}

// Follows the text, and tells the adapter what has changed.
static void flush_breaks(DapSession *s) {
    for (usize i = 0; i < s->files.len; i++) {
        BreakFile *f = &s->files.items[i];
        if (file_rows(f)) {
            f->stale = true;
            s->breaks_serial++;
            s->changed = true;
        }
        if (f->stale && s->ready && s->state != DAP_ENDING) send_breaks(s, f);
    }
    // Files that have nothing left, once the adapter knows.
    for (usize i = s->files.len; i-- > 0;) {
        BreakFile *f = &s->files.items[i];
        bool told = !s->ready || (!f->stale && !f->sent.len);
        if (f->buf || f->rows.len || !told) continue;
        if (s->temp_path && !strcmp(s->temp_path, f->path)) continue;
        file_free(f);
        array_remove(&s->files, i);
    }
}

bool dap_break_toggle(DapSession *s, const char *path, u32 row) {
    BreakFile *f = add_file(s, path);
    if (!f) return false;
    file_rows(f);
    bool now = true;
    for (usize i = 0; i < f->rows.len; i++) {
        if (f->rows.items[i] != row) continue;
        array_remove(&f->rows, i);
        now = false;
        break;
    }
    if (now && f->rows.len >= DAP_MAX_BREAKS) return false;
    if (now) {
        array_push(&f->rows, row);
        sort_unique(&f->rows);
    }
    if (f->buf) file_anchor(f);
    f->stale = true;
    s->breaks_serial++;
    s->changed = true;
    flush_breaks(s);
    return now;
}

void dap_breaks_attach(DapSession *s, const char *path, const Buffer *buf) {
    BreakFile *f = add_file(s, path);
    if (!f || f->buf == buf) return;
    f->buf = buf;
    file_anchor(f);
}

void dap_breaks_detach(DapSession *s, const char *path) {
    BreakFile *f = find_file(s, path);
    if (!f) return;
    // The buffer may be gone already: `rows` is what is known of it.
    f->buf = NULL;
    array_clear(&f->anchors);
}

void dap_breaks_clear(DapSession *s) {
    for (usize i = 0; i < s->files.len; i++) {
        BreakFile *f = &s->files.items[i];
        if (!f->rows.len) continue;
        array_clear(&f->rows);
        array_clear(&f->anchors);
        f->stale = true;
    }
    s->breaks_serial++;
    s->changed = true;
    flush_breaks(s);
}

u32 dap_break_rows(DapSession *s, const char *path, Arena *arena, u32 **rows) {
    BreakFile *f = find_file(s, path);
    *rows = NULL;
    if (!f) return 0;
    if (file_rows(f)) {
        f->stale = true;
        s->breaks_serial++;
    }
    *rows = arena_alloc_n(arena, u32, f->rows.len + 1);
    if (f->rows.len) memcpy(*rows, f->rows.items, f->rows.len * sizeof(u32));
    return (u32)f->rows.len;
}

bool dap_break_at(DapSession *s, const char *path, u32 row) {
    BreakFile *f = find_file(s, path);
    if (!f) return false;
    if (file_rows(f)) {
        f->stale = true;
        s->breaks_serial++;
    }
    for (usize i = 0; i < f->rows.len && f->rows.items[i] <= row; i++)
        if (f->rows.items[i] == row) return true;
    return false;
}

int dap_break_verified(DapSession *s, const char *path, u32 row) {
    const BreakFile *f = find_file(s, path);
    if (!f || !s->ready || !f->answered) return -1;
    for (usize i = 0; i < f->sent.len && i < f->verified.len; i++)
        if (f->sent.items[i] == row) return f->verified.items[i];
    return -1;
}

u32 dap_break_file_count(const DapSession *s) {
    return (u32)s->files.len;
}

const char *dap_break_file(const DapSession *s, u32 index) {
    return index < s->files.len ? s->files.items[index].path : "";
}

u64 dap_breaks_serial(const DapSession *s) {
    return s->breaks_serial;
}

// --- the variables tree ------------------------------------------------------------

// The names from the scope down to a row: what tells rows apart across stops.
static bool node_path(const DapSession *s, usize index, char *out, usize cap) {
    const char *parts[MAX_AUTO_DEPTH + 2];
    u32 n = 0, depth = s->vars.items[index].depth;
    if (depth > MAX_AUTO_DEPTH) return false;
    for (usize i = index + 1; i-- > 0;) {
        const Node *node = &s->vars.items[i];
        if (node->depth != depth) continue;
        parts[n++] = node->name;
        if (depth-- == 0) break;
    }
    usize len = 0;
    out[0] = 0;
    while (n-- > 0) {
        usize part = strlen(parts[n]);
        if (len + part + 2 > cap) return false;
        memcpy(out + len, parts[n], part);
        len += part;
        out[len++] = '\x1f';
        out[len] = 0;
    }
    return true;
}

static i64 remembered(const DapSession *s, const char *path) {
    for (usize i = 0; i < s->expanded.len; i++)
        if (!strcmp(s->expanded.items[i], path)) return (i64)i;
    return -1;
}

static void remember(DapSession *s, usize index, bool open) {
    char path[MAX_PATH_TEXT];
    if (!node_path(s, index, path, sizeof path)) return;
    i64 at = remembered(s, path);
    if (open && at < 0) {
        if (s->expanded.len >= MAX_EXPANDED) {
            free(s->expanded.items[0]);
            array_remove(&s->expanded, 0);
        }
        usize n = strlen(path);
        char *copy = malloc(n + 1);
        ASSERT(copy);
        memcpy(copy, path, n + 1);
        array_push(&s->expanded, copy);
    } else if (!open && at >= 0) {
        free(s->expanded.items[at]);
        array_remove(&s->expanded, (usize)at);
    }
}

static void node_expand(DapSession *s, usize index) {
    Node *n = &s->vars.items[index];
    if (n->expanded || n->ref <= 0) return;
    n->expanded = true;
    request_simple(s, "variables", "variablesReference", n->ref, REQ_VARIABLES, n->serial);
}

static void node_collapse(DapSession *s, usize index) {
    Node *n = &s->vars.items[index];
    n->expanded = false;
    usize end = index + 1;
    while (end < s->vars.len && s->vars.items[end].depth > n->depth)
        node_free(&s->vars.items[end++]);
    memmove(s->vars.items + index + 1, s->vars.items + end,
            (s->vars.len - end) * sizeof *s->vars.items);
    s->vars.len -= end - index - 1;
}

static Node node_make(DapSession *s, const JsonValue *v, u32 depth, bool scope) {
    Node n = {.serial = ++s->next_serial, .depth = depth, .scope = scope};
    n.name = dup_text(json_str(json_get(v, "name"), S("")));
    n.value = dup_text(json_str(json_get(v, "value"), S("")));
    n.type = dup_text(json_str(json_get(v, "type"), S("")));
    n.ref = json_int(json_get(v, "variablesReference"), 0);
    if (n.ref < 0) n.ref = 0;
    return n;
}

static void on_scopes(DapSession *s, const JsonValue *body) {
    const JsonValue *list = json_get(body, "scopes");
    clear_vars(s);
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count && i < 64; i++)
        array_push(&s->vars, node_make(s, list->items[i], 0, true));
    // The first scope is the frame's own variables; the others when they
    // were open before.
    for (usize i = 0; i < s->vars.len; i++) {
        char path[MAX_PATH_TEXT];
        bool cheap = !json_bool(json_get(list->items[i], "expensive"), false);
        if ((i == 0 && cheap) || (node_path(s, i, path, sizeof path) && remembered(s, path) >= 0))
            node_expand(s, i);
    }
}

static void on_variables(DapSession *s, u64 serial, const JsonValue *body) {
    usize at = 0;
    while (at < s->vars.len && s->vars.items[at].serial != serial) at++;
    if (at == s->vars.len || !s->vars.items[at].expanded) return;
    // Asked twice: the second answer replaces the first.
    node_collapse(s, at);
    s->vars.items[at].expanded = true;
    const JsonValue *list = json_get(body, "variables");
    u32 total = list && list->type == JSON_ARRAY ? list->item_count : 0, count = total;
    usize room = s->vars.len < DAP_MAX_VARS ? DAP_MAX_VARS - s->vars.len : 0;
    if (count > DAP_MAX_CHILDREN) count = DAP_MAX_CHILDREN;
    if (count > room) count = (u32)room;
    bool more = count < total;
    usize add = count + (more ? 1 : 0);
    u32 depth = s->vars.items[at].depth + 1;
    array_reserve(&s->vars, s->vars.len + add);
    memmove(s->vars.items + at + 1 + add, s->vars.items + at + 1,
            (s->vars.len - at - 1) * sizeof *s->vars.items);
    s->vars.len += add;
    for (u32 i = 0; i < count; i++)
        s->vars.items[at + 1 + i] = node_make(s, list->items[i], depth, false);
    if (more) {
        Node n = {.serial = ++s->next_serial, .depth = depth};
        char text[64];
        snprintf(text, sizeof text, "%u more not shown", total - count);
        n.name = dup_cstr("...");
        n.value = dup_cstr(text);
        n.type = dup_cstr("");
        s->vars.items[at + 1 + count] = n;
    }
    for (usize i = at + 1; i < at + 1 + count; i++) {
        char path[MAX_PATH_TEXT];
        if (s->vars.items[i].ref > 0 && node_path(s, i, path, sizeof path) &&
            remembered(s, path) >= 0)
            node_expand(s, i);
    }
}

// --- where the program stands ------------------------------------------------------

static void eval_watch(DapSession *s, const Watch *w) {
    if (s->state != DAP_STOPPED) return;
    Message m;
    request_begin(s, &m, "evaluate");
    json_begin_object(&m.w);
    json_key(&m.w, "expression");
    json_write_str(&m.w, str_from_cstr(w->expr));
    if (s->frame < s->frames.len) {
        json_key(&m.w, "frameId");
        json_write_int(&m.w, s->frames.items[s->frame].id);
    }
    json_key(&m.w, "context");
    json_write_str(&m.w, S("watch"));
    json_end_object(&m.w);
    request_send(s, &m, REQ_WATCH, w->serial, NULL, NULL);
}

static void show_frame(DapSession *s, u32 index) {
    s->frame = index;
    s->place_serial++;
    s->changed = true;
    clear_vars(s);
    if (index >= s->frames.len) return;
    request_simple(s, "scopes", "frameId", s->frames.items[index].id, REQ_SCOPES, 0);
    for (usize i = 0; i < s->watches.len; i++) eval_watch(s, &s->watches.items[i]);
}

static void ask_stack(DapSession *s) {
    Message m;
    request_begin(s, &m, "stackTrace");
    json_begin_object(&m.w);
    json_key(&m.w, "threadId");
    json_write_int(&m.w, s->thread);
    json_key(&m.w, "startFrame");
    json_write_int(&m.w, 0);
    json_key(&m.w, "levels");
    json_write_int(&m.w, DAP_MAX_FRAMES);
    json_end_object(&m.w);
    request_send(s, &m, REQ_STACK, 0, NULL, NULL);
}

// The program stands still: ask where.
static void ask_place(DapSession *s) {
    request_simple(s, "threads", NULL, 0, REQ_THREADS, 0);
    if (s->thread) ask_stack(s);
}

static void on_threads(DapSession *s, const JsonValue *body) {
    const JsonValue *list = json_get(body, "threads");
    clear_threads(s);
    bool known = false;
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count && i < DAP_MAX_THREADS;
         i++) {
        Thread t = {json_int(json_get(list->items[i], "id"), 0), NULL};
        t.name = dup_text(json_str(json_get(list->items[i], "name"), S("")));
        known |= t.id == s->thread;
        array_push(&s->threads, t);
    }
    // The stop did not say which thread: the first one will do.
    if (!known && s->threads.len && s->state == DAP_STOPPED) {
        s->thread = s->threads.items[0].id;
        ask_stack(s);
    }
}

static void on_stack(DapSession *s, const JsonValue *body) {
    const JsonValue *list = json_get(body, "stackFrames");
    clear_frames(s);
    u32 first = UINT32_MAX;
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count && i < DAP_MAX_FRAMES;
         i++) {
        const JsonValue *v = list->items[i];
        Frame f = {.id = json_int(json_get(v, "id"), 0), .row = row_of_line(json_get(v, "line"))};
        f.name = dup_text(json_str(json_get(v, "name"), S("")));
        // A source with a reference is made up by the adapter (disassembly):
        // there is no such file to open.
        bool file = json_int(json_path(v, "source.sourceReference"), 0) <= 0;
        f.path = dup_text(file ? json_str(json_path(v, "source.path"), S("")) : S(""));
        if (first == UINT32_MAX && f.path[0] == '/') first = i;
        array_push(&s->frames, f);
    }
    // A crash is often reported inside a system library: the place to look
    // at is the innermost frame that has a file.
    show_frame(s, first == UINT32_MAX ? 0 : first);
}

static void on_stopped(DapSession *s, const JsonValue *body) {
    s->state = DAP_STOPPED;
    s->epoch++;
    clear_vars(s);
    clear_frames(s);
    copy_text(s->reason, sizeof s->reason, json_str(json_get(body, "reason"), S("stopped")));
    Str text = json_str(json_get(body, "description"), S(""));
    Str more = json_str(json_get(body, "text"), S(""));
    if (!text.len) text = more;
    copy_text(s->text, sizeof s->text, text);
    if (s->text[0] && strcmp(s->text, s->reason) != 0)
        set_status(s, "stopped: %s (%s)", s->reason, s->text);
    else
        set_status(s, "stopped: %s", s->reason);
    const JsonValue *thread = json_get(body, "threadId");
    if (thread && thread->type == JSON_NUMBER) s->thread = json_int(thread, 0);
    // "Run to cursor" has done its work, wherever the program stopped.
    if (s->temp_path) {
        BreakFile *f = find_file(s, s->temp_path);
        if (f) f->stale = true;
        free(s->temp_path);
        s->temp_path = NULL;
    }
    ask_place(s);
}

// --- messages of the adapter -------------------------------------------------------

static void configure(DapSession *s) {
    if (s->ready) return;
    s->ready = true;
    for (usize i = 0; i < s->files.len; i++) s->files.items[i].stale = true;
    flush_breaks(s);
    Message m;
    request_begin(s, &m, "setExceptionBreakpoints");
    json_begin_object(&m.w);
    json_key(&m.w, "filters");
    json_begin_array(&m.w);
    for (usize i = 0; i < s->filters.len; i++)
        json_write_str(&m.w, str_from_cstr(s->filters.items[i]));
    json_end_array(&m.w);
    json_end_object(&m.w);
    request_send(s, &m, REQ_OTHER, 0, NULL, NULL);
    if (s->can_configure) request_simple(s, "configurationDone", NULL, 0, REQ_CONFIGURED, 0);
}

static void on_initialized(DapSession *s, const JsonValue *body) {
    s->can_configure = json_bool(json_get(body, "supportsConfigurationDoneRequest"), false);
    s->can_clipboard = json_bool(json_get(body, "supportsClipboardContext"), false);
    const JsonValue *filters = json_get(body, "exceptionBreakpointFilters");
    for (u32 i = 0; filters && filters->type == JSON_ARRAY && i < filters->item_count && i < 32;
         i++) {
        const JsonValue *f = filters->items[i];
        Str name = json_str(json_get(f, "filter"), S(""));
        if (name.len && name.len < 128 && json_bool(json_get(f, "default"), false))
            array_push(&s->filters, dup_text(name));
    }
    s->deadline_ns = 0;
    Message m;
    request_begin(s, &m, s->attach ? "attach" : "launch");
    json_write_raw(&m.w, str_from_cstr(s->arguments));
    request_send(s, &m, REQ_LAUNCH, 0, NULL, NULL);
}

static Str failure(Arena *arena, const JsonValue *v) {
    Str why = json_str(json_path(v, "body.error.format"), S(""));
    if (!why.len) why = json_str(json_get(v, "message"), S("the request failed"));
    if (why.len > 400) why.len = utf8_valid_prefix(str_sub(why, 0, 400));
    return str_dup(arena, why);
}

static void on_response(DapSession *s, Pending p, const JsonValue *v, Arena *arena) {
    bool ok = json_bool(json_get(v, "success"), false);
    const JsonValue *body = json_get(v, "body");
    Str why = ok ? S("") : failure(arena, v);
    bool current = p.epoch == s->epoch && s->state == DAP_STOPPED;
    s->changed = true;
    switch (p.kind) {
    case REQ_INITIALIZE:
        if (ok)
            on_initialized(s, body);
        else
            finish(s, str_cstr(arena, str_fmt(arena, "the debug adapter refused to start: %.*s",
                                              STR_ARG(why))));
        break;
    case REQ_LAUNCH:
        if (!ok) {
            finish(s, str_cstr(arena, str_fmt(arena, "cannot %s: %.*s",
                                              s->attach ? "attach" : "launch", STR_ARG(why))));
        } else if (s->state == DAP_STARTING) {
            s->state = DAP_RUNNING;
            set_status(s, "running");
        }
        break;
    case REQ_BREAKPOINTS: {
        BreakFile *f = NULL;
        for (usize i = 0; i < s->files.len; i++)
            if (s->files.items[i].serial == p.tag) f = &s->files.items[i];
        if (!f || f->asked != p.seq) break; // sent again since
        const JsonValue *list = json_get(body, "breakpoints");
        array_clear(&f->ids);
        array_clear(&f->verified);
        for (usize i = 0; i < f->sent.len; i++) {
            const JsonValue *b = ok ? json_at(list, (u32)i) : NULL;
            array_push(&f->ids, json_int(json_get(b, "id"), -1));
            array_push(&f->verified, (u8)json_bool(json_get(b, "verified"), false));
        }
        f->answered = true;
        break;
    }
    case REQ_THREADS:
        if (ok && s->state == DAP_STOPPED) on_threads(s, body);
        break;
    case REQ_STACK:
        if (current && ok) on_stack(s, body);
        break;
    case REQ_SCOPES:
        if (current && ok) on_scopes(s, body);
        break;
    case REQ_VARIABLES:
        if (current && ok) on_variables(s, p.tag, body);
        break;
    case REQ_WATCH:
        for (usize i = 0; current && i < s->watches.len; i++) {
            Watch *w = &s->watches.items[i];
            if (w->serial != p.tag) continue;
            set_text(&w->value, ok ? json_str(json_get(body, "result"), S("")) : why);
            w->failed = !ok;
        }
        break;
    case REQ_EVALUATE:
        if (p.fn) p.fn(p.user, ok, ok ? json_str(json_get(body, "result"), S("")) : why);
        break;
    case REQ_RESUME:
        // It did not move after all: look again at where it stands.
        if (!ok && p.epoch == s->epoch && s->state == DAP_RUNNING) {
            say(s, "console", str_fmt(arena, "%.*s\n", STR_ARG(why)));
            s->state = DAP_STOPPED;
            set_status(s, "stopped");
            ask_place(s);
        }
        break;
    case REQ_DISCONNECT:
        // It has let go of the program: nothing more is expected of it.
        finish(s, NULL);
        break;
    case REQ_CONFIGURED:
    case REQ_OTHER:
    default:
        break;
    }
}

static void respond(DapSession *s, const JsonValue *request, bool ok, const char *why) {
    ByteBuf body = {0};
    JsonWriter w = json_writer(&body);
    json_begin_object(&w);
    json_key(&w, "seq");
    json_write_int(&w, ++s->seq);
    json_key(&w, "type");
    json_write_str(&w, S("response"));
    json_key(&w, "request_seq");
    json_write_int(&w, json_int(json_get(request, "seq"), 0));
    json_key(&w, "success");
    json_write_bool(&w, ok);
    json_key(&w, "command");
    json_write_str(&w, json_str(json_get(request, "command"), S("")));
    if (!ok) {
        json_key(&w, "message");
        json_write_str(&w, str_from_cstr(why));
    }
    json_key(&w, "body");
    json_write_raw(&w, S("{}"));
    json_end_object(&w);
    send_body(s, &body);
}

// The adapter wants the program started in a terminal of ours.
static void on_run_in_terminal(DapSession *s, const JsonValue *request, Arena *arena) {
    const JsonValue *a = json_get(request, "arguments");
    const JsonValue *args = json_get(a, "args"), *env = json_get(a, "env");
    u32 argc = args && args->type == JSON_ARRAY ? args->item_count : 0;
    u32 envc = env && env->type == JSON_OBJECT ? env->member_count : 0;
    if (!argc || argc > 4096 || envc > 4096 || !s->host.run_in_terminal) {
        respond(s, request, false, "no terminal to run it in");
        return;
    }
    DapTerminal t = {.title = str_cstr(arena, json_str(json_get(a, "title"), S(""))),
                     .cwd = str_cstr(arena, json_str(json_get(a, "cwd"), S(""))),
                     .argv = arena_alloc_n(arena, char *, argc + 1),
                     .env = arena_alloc_n(arena, char *, envc + 1)};
    for (u32 i = 0; i < argc; i++) t.argv[i] = str_cstr(arena, json_str(args->items[i], S("")));
    u32 n = 0;
    for (u32 i = 0; i < envc; i++) {
        Str key = env->members[i].key;
        if (!key.len || str_find_char(key, '=') != STR_NPOS || str_find_char(key, 0) != STR_NPOS)
            continue;
        t.env[n++] = str_cstr(arena, str_fmt(arena, "%.*s=%.*s", STR_ARG(key),
                                             STR_ARG(json_str(env->members[i].value, S("")))));
    }
    bool ok = s->host.run_in_terminal(s->host.user, &t);
    respond(s, request, ok, "the terminal could not be started");
}

static void on_event(DapSession *s, Str event, const JsonValue *body, Arena *arena) {
    s->changed = true;
    if (str_eq(event, S("initialized"))) {
        configure(s);
    } else if (str_eq(event, S("stopped"))) {
        if (s->state != DAP_ENDING) on_stopped(s, body);
    } else if (str_eq(event, S("continued"))) {
        if (s->state == DAP_STOPPED) set_running(s);
    } else if (str_eq(event, S("exited"))) {
        s->has_exit = true;
        s->exit_code = json_int(json_get(body, "exitCode"), 0);
    } else if (str_eq(event, S("terminated"))) {
        begin_end(s);
    } else if (str_eq(event, S("output"))) {
        Str category = json_str(json_get(body, "category"), S("console"));
        Str text = json_str(json_get(body, "output"), S(""));
        if (str_eq(category, S("telemetry"))) return;
        if (text.len > KB(256)) text.len = utf8_valid_prefix(str_sub(text, 0, KB(256)));
        say(s,
            str_eq(category, S("stdout"))   ? "stdout"
            : str_eq(category, S("stderr")) ? "stderr"
                                            : "console",
            text);
    } else if (str_eq(event, S("breakpoint"))) {
        const JsonValue *b = json_get(body, "breakpoint"), *id = json_get(b, "id");
        if (!id || id->type != JSON_NUMBER) return;
        for (usize i = 0; i < s->files.len; i++) {
            BreakFile *f = &s->files.items[i];
            for (usize k = 0; k < f->ids.len && k < f->verified.len; k++)
                if (f->ids.items[k] == json_int(id, -1))
                    f->verified.items[k] = (u8)json_bool(json_get(b, "verified"), false);
        }
    } else if (str_eq(event, S("thread"))) {
        if (s->state == DAP_STOPPED) request_simple(s, "threads", NULL, 0, REQ_THREADS, 0);
    }
    UNUSED(arena);
}

static void on_message(DapSession *s, const JsonValue *v, Arena *arena) {
    Str type = json_str(json_get(v, "type"), S(""));
    if (str_eq(type, S("event"))) {
        on_event(s, json_str(json_get(v, "event"), S("")), json_get(v, "body"), arena);
    } else if (str_eq(type, S("response"))) {
        const JsonValue *seq = json_get(v, "request_seq");
        if (!seq || seq->type != JSON_NUMBER) return;
        for (usize i = 0; i < s->pending.len; i++) {
            Pending p = s->pending.items[i];
            if (p.seq != json_int(seq, 0)) continue;
            array_remove(&s->pending, i);
            on_response(s, p, v, arena);
            return;
        }
    } else if (str_eq(type, S("request"))) {
        if (str_eq(json_str(json_get(v, "command"), S("")), S("runInTerminal")))
            on_run_in_terminal(s, v, arena);
        else
            respond(s, v, false, "not supported");
    }
}

// --- the life of a run -------------------------------------------------------------

static void begin(DapSession *s, const DapLaunch *launch) {
    s->run++;
    s->state = DAP_STARTING;
    s->ready = s->can_configure = s->has_exit = false;
    s->attach = launch->attach;
    s->bad = 0;
    s->thread = 0;
    s->seq = 0;
    s->epoch++;
    free(s->arguments);
    free(s->adapter);
    free(s->log_path);
    // What cannot be an object would make the request itself malformed.
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *args = json_parse(scratch.arena, launch->arguments, NULL);
    Str text = args && args->type == JSON_OBJECT ? launch->arguments : S("{}");
    s->arguments = malloc(text.len + 1);
    ASSERT(s->arguments);
    memcpy(s->arguments, text.ptr, text.len);
    s->arguments[text.len] = 0;
    scratch_end(scratch);
    s->adapter = dup_cstr(launch->adapter ? launch->adapter : "adapter");
    s->log_path = launch->log_path ? dup_cstr(launch->log_path) : NULL;
    s->deadline_ns = os_now_ns() + START_PATIENCE_NS;
    set_status(s, "starting");

    Message m;
    request_begin(s, &m, "initialize");
    json_begin_object(&m.w);
    json_key(&m.w, "clientID");
    json_write_str(&m.w, S("wye"));
    json_key(&m.w, "clientName");
    json_write_str(&m.w, S("Wye"));
    json_key(&m.w, "adapterID");
    json_write_str(&m.w, str_from_cstr(s->adapter));
    json_key(&m.w, "linesStartAt1");
    json_write_bool(&m.w, true);
    json_key(&m.w, "columnsStartAt1");
    json_write_bool(&m.w, true);
    json_key(&m.w, "pathFormat");
    json_write_str(&m.w, S("path"));
    json_key(&m.w, "supportsVariableType");
    json_write_bool(&m.w, true);
    json_key(&m.w, "supportsRunInTerminalRequest");
    json_write_bool(&m.w, s->host.run_in_terminal != NULL);
    json_end_object(&m.w);
    request_send(s, &m, REQ_INITIALIZE, 0, NULL, NULL);
}

bool dap_start(DapSession *s, const DapLaunch *launch) {
    if (live(s)) return false;
    if (!launch->argv || !launch->argv[0]) {
        set_status(s, "no debug adapter to start");
        return false;
    }
    s->process =
        process_start(launch->argv, launch->cwd, launch->log_path, s->host.wake, s->host.user);
    if (!s->process) {
        set_status(s, "cannot start %s: %s", launch->argv[0], strerror(errno));
        return false;
    }
    os_child_named(process_pid(s->process), "Debug adapter");
    begin(s, launch);
    return true;
}

void dap_start_detached(DapSession *s, const DapLaunch *launch) {
    if (live(s)) return;
    s->detached = true;
    array_clear(&s->outbox);
    begin(s, launch);
}

void dap_feed(DapSession *s, Str bytes) {
    if (s->detached) array_append(&s->in, (const u8 *)bytes.ptr, bytes.len);
}

void dap_take_sent(DapSession *s, ByteBuf *out) {
    array_append(out, s->outbox.items, s->outbox.len);
    array_clear(&s->outbox);
}

bool dap_poll(DapSession *s) {
    if (live(s)) {
        bool alive = true;
        if (s->process) alive = channel_receive(process_channel(s->process), &s->in);
        const char *wrong = NULL;
        for (u64 run = s->run; s->run == run && !wrong;) {
            Str body;
            int got = rpc_next(&s->in, &s->in_pos, &body);
            if (got < 0) wrong = "the debug adapter sent something that is not its protocol";
            if (got == 0 && s->in.len - s->in_pos > MAX_ADAPTER_INPUT)
                wrong = "the debug adapter sent a message too large to read";
            if (got <= 0) break;
            Arena *arena = arena_new(0);
            // The text moves into the arena: parsed strings may point into it.
            const JsonValue *v = json_parse(arena, str_dup(arena, body), NULL);
            if (v && v->type == JSON_OBJECT)
                on_message(s, v, arena);
            else if (++s->bad > MAX_BAD_MESSAGES)
                wrong = "the debug adapter sent something that is not its protocol";
            arena_free(arena);
        }
        if (live(s) && s->in_pos) {
            memmove(s->in.items, s->in.items + s->in_pos, s->in.len - s->in_pos);
            s->in.len -= s->in_pos;
            s->in_pos = 0;
        }
        if (live(s) && wrong) {
            finish(s, wrong);
        } else if (live(s) && !alive) {
            // Leaving is what it was asked to do, or what follows the program's end.
            finish(s, s->state == DAP_ENDING || s->has_exit
                          ? NULL
                          : "the debug adapter stopped unexpectedly");
        } else if (live(s) && s->deadline_ns && os_now_ns() > s->deadline_ns) {
            finish(s, s->state == DAP_ENDING ? NULL : "the debug adapter did not answer");
        }
    }
    flush_breaks(s);
    bool changed = s->changed;
    s->changed = false;
    return changed;
}

DapSession *dap_new(DapHost host) {
    DapSession *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->host = host;
    snprintf(s->status, sizeof s->status, "not running");
    return s;
}

void dap_free(DapSession *s) {
    if (!s) return;
    s->host.output = NULL; // nobody is listening any more
    finish(s, NULL);
    for (usize i = 0; i < s->files.len; i++) file_free(&s->files.items[i]);
    for (usize i = 0; i < s->watches.len; i++) {
        free(s->watches.items[i].expr);
        free(s->watches.items[i].value);
    }
    for (usize i = 0; i < s->expanded.len; i++) free(s->expanded.items[i]);
    array_free(&s->files);
    array_free(&s->watches);
    array_free(&s->expanded);
    array_free(&s->threads);
    array_free(&s->frames);
    array_free(&s->vars);
    array_free(&s->filters);
    array_free(&s->pending);
    array_free(&s->in);
    array_free(&s->outbox);
    free(s->arguments);
    free(s->adapter);
    free(s->log_path);
    free(s);
}

// --- what the person does ----------------------------------------------------------

DapState dap_state(const DapSession *s) {
    return s->state;
}
const char *dap_status(const DapSession *s) {
    return s->status;
}
const char *dap_stop_reason(const DapSession *s) {
    return s->reason;
}
const char *dap_stop_text(const DapSession *s) {
    return s->text;
}
u64 dap_place_serial(const DapSession *s) {
    return s->place_serial;
}
bool dap_exit_code(const DapSession *s, i64 *code) {
    *code = s->exit_code;
    return s->has_exit;
}

static void resume(DapSession *s, const char *command) {
    if (s->state != DAP_STOPPED) return;
    i64 thread = s->thread;
    set_running(s);
    request_simple(s, command, "threadId", thread, REQ_RESUME, 0);
}

void dap_continue(DapSession *s) {
    resume(s, "continue");
}
void dap_step_over(DapSession *s) {
    resume(s, "next");
}
void dap_step_in(DapSession *s) {
    resume(s, "stepIn");
}
void dap_step_out(DapSession *s) {
    resume(s, "stepOut");
}

void dap_pause(DapSession *s) {
    if (s->state != DAP_RUNNING) return;
    // Some thread has to be named; adapters stop them all.
    i64 thread = s->thread ? s->thread : s->threads.len ? s->threads.items[0].id : 1;
    request_simple(s, "pause", "threadId", thread, REQ_OTHER, 0);
}

void dap_run_to(DapSession *s, const char *path, u32 row) {
    if (s->state != DAP_STOPPED) return;
    BreakFile *f = add_file(s, path);
    if (!f) return;
    free(s->temp_path);
    s->temp_path = dup_cstr(f->path);
    s->temp_row = row;
    f->stale = true;
    flush_breaks(s);
    dap_continue(s);
}

void dap_stop(DapSession *s) {
    // Before the adapter is set up there is nobody to ask politely.
    if (s->state == DAP_STARTING && !s->ready)
        finish(s, NULL);
    else
        begin_end(s);
}

u32 dap_thread_count(const DapSession *s) {
    return (u32)s->threads.len;
}
DapThread dap_thread(const DapSession *s, u32 index) {
    if (index >= s->threads.len) return (DapThread){0, ""};
    return (DapThread){s->threads.items[index].id, s->threads.items[index].name};
}
i64 dap_current_thread(const DapSession *s) {
    return s->thread;
}

void dap_select_thread(DapSession *s, i64 id) {
    if (s->state != DAP_STOPPED || id == s->thread) return;
    s->thread = id;
    s->epoch++; // answers about the other thread are of no use now
    clear_frames(s);
    clear_vars(s);
    ask_stack(s);
    s->changed = true;
}

u32 dap_frame_count(const DapSession *s) {
    return (u32)s->frames.len;
}
DapFrame dap_frame(const DapSession *s, u32 index) {
    if (index >= s->frames.len) return (DapFrame){0, "", "", 0};
    const Frame *f = &s->frames.items[index];
    return (DapFrame){f->id, f->name, f->path, f->row};
}
u32 dap_current_frame(const DapSession *s) {
    return s->frame;
}

void dap_select_frame(DapSession *s, u32 index) {
    if (s->state != DAP_STOPPED || index >= s->frames.len) return;
    s->epoch++;
    show_frame(s, index);
}

u32 dap_var_count(const DapSession *s) {
    return (u32)s->vars.len;
}
DapVar dap_var(const DapSession *s, u32 index) {
    if (index >= s->vars.len) return (DapVar){"", "", "", 0, false, false, false};
    const Node *n = &s->vars.items[index];
    return (DapVar){n->name, n->value, n->type, n->depth, n->scope, n->ref > 0, n->expanded};
}

void dap_var_toggle(DapSession *s, u32 index) {
    if (s->state != DAP_STOPPED || index >= s->vars.len || s->vars.items[index].ref <= 0) return;
    bool open = !s->vars.items[index].expanded;
    remember(s, index, open);
    if (open)
        node_expand(s, index);
    else
        node_collapse(s, index);
    s->changed = true;
}

bool dap_watch_add(DapSession *s, Str expr) {
    expr = str_trim(expr);
    if (!expr.len || expr.len > DAP_MAX_TEXT || !utf8_valid(expr) ||
        str_find_char(expr, 0) != STR_NPOS || s->watches.len >= DAP_MAX_WATCHES)
        return false;
    Watch w = {.serial = ++s->next_serial, .expr = dup_text(expr), .value = dup_cstr("")};
    array_push(&s->watches, w);
    eval_watch(s, &array_last(&s->watches));
    s->changed = true;
    return true;
}

void dap_watch_remove(DapSession *s, u32 index) {
    if (index >= s->watches.len) return;
    free(s->watches.items[index].expr);
    free(s->watches.items[index].value);
    array_remove(&s->watches, index);
    s->changed = true;
}

u32 dap_watch_count(const DapSession *s) {
    return (u32)s->watches.len;
}
DapWatch dap_watch(const DapSession *s, u32 index) {
    if (index >= s->watches.len) return (DapWatch){"", "", false};
    const Watch *w = &s->watches.items[index];
    return (DapWatch){w->expr, w->value, w->failed};
}

static void evaluate(DapSession *s, Str expr, const char *context, DapEvalFn fn, void *user) {
    if (s->state != DAP_RUNNING && s->state != DAP_STOPPED) {
        if (fn) fn(user, false, S("nothing is being debugged"));
        return;
    }
    Message m;
    request_begin(s, &m, "evaluate");
    json_begin_object(&m.w);
    json_key(&m.w, "expression");
    json_write_str(&m.w, expr);
    if (s->state == DAP_STOPPED && s->frame < s->frames.len) {
        json_key(&m.w, "frameId");
        json_write_int(&m.w, s->frames.items[s->frame].id);
    }
    json_key(&m.w, "context");
    json_write_str(&m.w, str_from_cstr(context));
    json_end_object(&m.w);
    request_send(s, &m, REQ_EVALUATE, 0, fn, user);
}

void dap_evaluate(DapSession *s, Str expr, DapEvalFn fn, void *user) {
    evaluate(s, expr, "repl", fn, user);
}

void dap_evaluate_whole(DapSession *s, Str expr, DapEvalFn fn, void *user) {
    // Adapters cut a long value short where a person reads it (debugpy at 65536 characters);
    // what is copied to the clipboard they give whole.
    evaluate(s, expr, s->can_clipboard ? "clipboard" : "repl", fn, user);
}

// --- kept between runs of the editor -----------------------------------------------

void dap_save(DapSession *s, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "breakpoints");
    json_begin_array(&w);
    for (usize i = 0; i < s->files.len; i++) {
        const BreakFile *f = &s->files.items[i];
        if (!f->rows.len) continue;
        json_begin_object(&w);
        json_key(&w, "path");
        json_write_str(&w, str_from_cstr(f->path));
        json_key(&w, "rows");
        json_begin_array(&w);
        for (usize k = 0; k < f->rows.len; k++) json_write_int(&w, f->rows.items[k]);
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "watches");
    json_begin_array(&w);
    for (usize i = 0; i < s->watches.len; i++)
        json_write_str(&w, str_from_cstr(s->watches.items[i].expr));
    json_end_array(&w);
    json_end_object(&w);
}

bool dap_load(DapSession *s, Str json) {
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, json, NULL);
    bool ok = v && v->type == JSON_OBJECT;
    const JsonValue *files = json_get(v, "breakpoints"), *watches = json_get(v, "watches");
    for (u32 i = 0; ok && files && files->type == JSON_ARRAY && i < files->item_count; i++) {
        Str path = json_str(json_get(files->items[i], "path"), S(""));
        const JsonValue *rows = json_get(files->items[i], "rows");
        if (!path.len || path.ptr[0] != '/' || path.len > 4096 ||
            str_find_char(path, 0) != STR_NPOS || !rows || rows->type != JSON_ARRAY)
            continue;
        BreakFile *f = add_file(s, str_cstr(scratch.arena, path));
        if (!f) break;
        for (u32 k = 0; k < rows->item_count && f->rows.len < DAP_MAX_BREAKS; k++) {
            i64 row = json_int(rows->items[k], -1);
            if (row >= 0 && row < (i64)UINT32_MAX) array_push(&f->rows, (u32)row);
        }
        sort_unique(&f->rows);
        if (f->buf) file_anchor(f);
        f->stale = true;
        s->breaks_serial++;
    }
    for (u32 i = 0; ok && watches && watches->type == JSON_ARRAY && i < watches->item_count; i++)
        dap_watch_add(s, json_str(watches->items[i], S("")));
    scratch_end(scratch);
    flush_breaks(s);
    return ok;
}
