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
    REQ_FUNC_BREAKS,
    REQ_DATA_INFO,
    REQ_DATA_BREAKS,
    REQ_SET_VARIABLE,
    REQ_DISASSEMBLE,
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
    char *ip; // instructionPointerReference: where the frame is in memory, or ""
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

// A breakpoint on a row of a file. Its anchor follows the text while the file is open.
typedef struct Break {
    u32 row;
    Anchor anchor;
    char *condition, *hit, *log; // NULL when not set
} Break;

// A breakpoint on a function, by its name.
typedef struct FuncBreak {
    char *name, *condition, *hit;
    i8 verified; // -1 until the adapter has answered
} FuncBreak;

// A breakpoint on the value of a variable, for this run: the adapter's handle for it.
typedef struct DataBreak {
    char *id, *description;
    i8 verified;
} DataBreak;

// An instruction of the disassembly around the current frame.
typedef struct Instruction {
    char *address, *bytes, *text, *symbol;
    bool current;
} Instruction;

typedef struct BreakFile {
    u64 serial;
    char *path;
    const Buffer *buf;   // while the file is open: the breakpoints' anchors are in it
    usize edits;         // of the buffer when the rows were computed
    Array(Break) breaks; // sorted by row, one per row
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
    // What else the adapter said it can do, in its answer to "initialize".
    bool can_condition, can_hit, can_log, can_function, can_data, can_set_variable, can_hover;
    bool can_disassemble, can_granularity;
    bool instruction_steps; // steps go by instruction (the disassembly is in front)
    u8 told_unsupported;    // the settings the console said the adapter ignores, this run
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
    Array(FuncBreak) funcs;
    i64 funcs_asked;
    Array(DataBreak) datas;
    i64 datas_asked;
    Array(Instruction) instructions;
    u64 disassembly_serial;
    // Child sessions, which the adapter asked for (startDebugging): each runs another instance
    // of the adapter, with the breakpoints and watches of this one. What the person sees and
    // does goes to the session in focus: the last that stopped, or the one chosen.
    DapSession *parent;
    Array(DapSession *) children;
    DapSession *focus; // NULL: this one
    u64 focus_serial;  // changes with the focus
    u64 synced;        // a child: the parent's breaks_serial its breakpoints are copies of
    char **argv, *cwd; // how the adapter was started, for the children
    char name[64];
};

// The session the person sees: the one in focus.
static DapSession *view(const DapSession *s) {
    return s->focus ? s->focus : (DapSession *)s;
}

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

static void clear_datas(DapSession *s) {
    for (usize i = 0; i < s->datas.len; i++) {
        free(s->datas.items[i].id);
        free(s->datas.items[i].description);
    }
    array_clear(&s->datas);
}

static void clear_instructions(DapSession *s) {
    if (s->instructions.len) s->disassembly_serial++;
    for (usize i = 0; i < s->instructions.len; i++) {
        Instruction *in = &s->instructions.items[i];
        free(in->address);
        free(in->bytes);
        free(in->text);
        free(in->symbol);
    }
    array_clear(&s->instructions);
}

static void clear_vars(DapSession *s) {
    for (usize i = 0; i < s->vars.len; i++) node_free(&s->vars.items[i]);
    array_clear(&s->vars);
}

static void clear_frames(DapSession *s) {
    for (usize i = 0; i < s->frames.len; i++) {
        free(s->frames.items[i].name);
        free(s->frames.items[i].path);
        free(s->frames.items[i].ip);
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
    // The children go with the session that started them.
    for (usize i = 0; i < s->children.len; i++) dap_stop(s->children.items[i]);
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
    clear_datas(s); // their handles were the run's
    clear_instructions(s);
    for (usize i = 0; i < s->funcs.len; i++) s->funcs.items[i].verified = -1;
    s->told_unsupported = 0;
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
    clear_instructions(s);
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

static int cmp_break(const void *a, const void *b) {
    return cmp_u32(&((const Break *)a)->row, &((const Break *)b)->row);
}

static void break_free(Break *b) {
    free(b->condition);
    free(b->hit);
    free(b->log);
    b->condition = b->hit = b->log = NULL; // mutate: ignore (callers drop or refill it)
}

static bool break_has_settings(const Break *b) {
    return b->condition || b->hit || b->log;
}

// Sorted by row; of several on one row, the first stays, with the settings of the first that
// has any.
static void sort_breaks(BreakFile *f) {
    if (!f->breaks.len) return;
    // A stable sort: insertion, as the list is short and nearly sorted.
    for (usize i = 1; i < f->breaks.len; i++) // mutate: ignore (i = 0 sorts nothing)
        for (usize k = i; k > 0 && cmp_break(&f->breaks.items[k - 1], &f->breaks.items[k]) > 0;
             k--) {
            Break tmp = f->breaks.items[k];
            f->breaks.items[k] = f->breaks.items[k - 1];
            f->breaks.items[k - 1] = tmp;
        }
    usize n = 1;
    for (usize i = 1; i < f->breaks.len; i++) {
        Break *b = &f->breaks.items[i], *kept = &f->breaks.items[n - 1];
        if (b->row != kept->row) {
            f->breaks.items[n++] = *b;
            continue;
        }
        if (!break_has_settings(kept)) {
            Break tmp = *kept;
            kept->condition = b->condition;
            kept->hit = b->hit;
            kept->log = b->log;
            b->condition = tmp.condition;
            b->hit = tmp.hit;
            b->log = tmp.log;
        }
        break_free(b);
    }
    f->breaks.len = n;
}

static void sort_unique(U32Array *rows) {
    if (!rows->len) return;
    qsort(rows->items, rows->len, sizeof(u32), cmp_u32);
    usize n = 1;
    for (usize i = 1; i < rows->len; i++)
        if (rows->items[i] != rows->items[n - 1]) rows->items[n++] = rows->items[i];
    rows->len = n;
}

// Brings the rows up to date with the anchors. True when a row has changed.
static bool file_rows(BreakFile *f) {
    if (!f->buf || f->edits == buf_text_edit_count(f->buf)) return false;
    f->edits = buf_text_edit_count(f->buf);
    const Rope *text = buf_text(f->buf);
    U32Array before = {0};
    for (usize i = 0; i < f->breaks.len; i++) array_push(&before, f->breaks.items[i].row);
    usize count = f->breaks.len;
    for (usize i = 0; i < f->breaks.len; i++) {
        Break *b = &f->breaks.items[i];
        b->row = rope_offset_to_point(text, buf_anchor_offset(f->buf, b->anchor)).row;
    }
    sort_breaks(f);
    bool changed = before.len != f->breaks.len;
    for (usize i = 0; !changed && i < before.len; i++)
        changed = before.items[i] != f->breaks.items[i].row;
    array_free(&before);
    // Lines that were joined leave one breakpoint, not two on the same row.
    if (f->breaks.len != count)
        for (usize i = 0; i < f->breaks.len; i++)
            f->breaks.items[i].anchor =
                buf_anchor_at(f->buf, rope_line_start(text, f->breaks.items[i].row), BIAS_RIGHT);
    return changed;
}

static void file_anchor(BreakFile *f) {
    const Rope *text = buf_text(f->buf);
    u32 last = rope_line_count(text) - 1; // a text has at least one line
    for (usize i = 0; i < f->breaks.len; i++) {
        Break *b = &f->breaks.items[i];
        // Past the end is the start of the last line, which text added after it does not move.
        b->row = MIN(b->row, last);
        b->anchor = buf_anchor_at(f->buf, rope_line_start(text, b->row), BIAS_RIGHT);
    }
    f->edits = buf_text_edit_count(f->buf) + 1; // not current: file_rows sorts and merges them
    file_rows(f);
}

static void file_free(BreakFile *f) {
    free(f->path);
    for (usize i = 0; i < f->breaks.len; i++) break_free(&f->breaks.items[i]);
    array_free(&f->breaks);
    array_free(&f->sent);
    array_free(&f->ids);
    array_free(&f->verified);
}

// What an adapter does not take is left out, and said once a run.
static void write_settings(DapSession *s, JsonWriter *w, const char *condition, const char *hit,
                           const char *log) {
    const struct {
        const char *value, *key, *what;
        bool can;
    } settings[] = {
        {condition, "condition", "conditions", s->can_condition},
        {hit, "hitCondition", "hit counts", s->can_hit},
        {log, "logMessage", "log messages", s->can_log},
    };
    for (usize i = 0; i < ARRAY_LEN(settings); i++) {
        if (!settings[i].value) continue;
        if (!settings[i].can) {
            if (s->told_unsupported & (1u << i)) continue; // once a run
            s->told_unsupported |= (u8)(1u << i);
            ArenaMark scratch = scratch_begin(NULL);
            say(s, "console",
                str_fmt(scratch.arena, "%s does not take %s on breakpoints: ignored\n",
                        s->adapter ? s->adapter : "the debug adapter", settings[i].what));
            scratch_end(scratch);
            continue;
        }
        json_key(w, settings[i].key);
        json_write_str(w, str_from_cstr(settings[i].value));
    }
}

static void send_breaks(DapSession *s, BreakFile *f) {
    f->stale = false;
    array_clear(&f->sent);
    array_clear(&f->ids);
    array_clear(&f->verified);
    f->answered = false;
    for (usize i = 0; i < f->breaks.len; i++) array_push(&f->sent, f->breaks.items[i].row);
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
        const Break *b = NULL;
        for (usize k = 0; k < f->breaks.len && !b; k++)
            if (f->breaks.items[k].row == f->sent.items[i]) b = &f->breaks.items[k];
        if (b) write_settings(s, &m.w, b->condition, b->hit, b->log);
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
        if (f->buf || f->breaks.len || !told) continue;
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
    for (usize i = 0; i < f->breaks.len; i++) {
        if (f->breaks.items[i].row != row) continue;
        break_free(&f->breaks.items[i]);
        array_remove(&f->breaks, i);
        now = false;
        break;
    }
    if (now && f->breaks.len >= DAP_MAX_BREAKS) return false;
    if (now) {
        array_push(&f->breaks, ((Break){.row = row}));
        sort_breaks(f);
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
    // The buffer may be gone already: the rows are what is known of it.
    f->buf = NULL;
}

void dap_breaks_clear(DapSession *s) {
    for (usize i = 0; i < s->files.len; i++) {
        BreakFile *f = &s->files.items[i];
        if (!f->breaks.len) continue;
        for (usize k = 0; k < f->breaks.len; k++) break_free(&f->breaks.items[k]);
        array_clear(&f->breaks);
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
    *rows = arena_alloc_n(arena, u32, f->breaks.len + 1); // mutate: ignore (never empty)
    for (usize i = 0; i < f->breaks.len; i++) (*rows)[i] = f->breaks.items[i].row;
    return (u32)f->breaks.len;
}

bool dap_break_at(DapSession *s, const char *path, u32 row) {
    BreakFile *f = find_file(s, path);
    if (!f) return false;
    if (file_rows(f)) {
        f->stale = true;
        s->breaks_serial++;
    }
    for (usize i = 0; i < f->breaks.len && f->breaks.items[i].row <= row; i++)
        if (f->breaks.items[i].row == row) return true;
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
    // The disassembly was around the frame that was shown.
    clear_instructions(s);
    s->disassembly_serial++;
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
        f.ip = dup_text(json_str(json_get(v, "instructionPointerReference"), S("")));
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

// A setting as it is kept: NULL for none, else a copy cut to a sane length, without NULs.
static char *setting_dup(Str v) {
    v = str_trim(v);
    if (!v.len || str_find_char(v, 0) != STR_NPOS) return NULL;
    return dup_text(v);
}

static Break *break_find(BreakFile *f, u32 row) {
    for (usize i = 0; f && i < f->breaks.len; i++)
        if (f->breaks.items[i].row == row) return &f->breaks.items[i];
    return NULL;
}

bool dap_break_settings(DapSession *s, const char *path, u32 row, DapBreakSettings *out) {
    BreakFile *f = find_file(s, path);
    if (f && file_rows(f)) {
        f->stale = true;
        s->breaks_serial++;
    }
    const Break *b = break_find(f, row);
    *out = (DapBreakSettings){0};
    if (!b) return false;
    if (b->condition) out->condition = str_from_cstr(b->condition);
    if (b->hit) out->hit = str_from_cstr(b->hit);
    if (b->log) out->log = str_from_cstr(b->log);
    return true;
}

bool dap_break_set(DapSession *s, const char *path, u32 row, const DapBreakSettings *settings) {
    BreakFile *f = add_file(s, path);
    if (!f) return false;
    file_rows(f);
    // Past the end of an open file is its last line, where file_anchor would put it.
    if (f->buf) {
        u32 lines = rope_line_count(buf_text(f->buf));
        row = MIN(row, lines ? lines - 1 : 0);
    }
    Break *b = break_find(f, row);
    if (!b) {
        if (f->breaks.len >= DAP_MAX_BREAKS) return false;
        array_push(&f->breaks, ((Break){.row = row}));
        sort_breaks(f);
        if (f->buf) file_anchor(f);
        b = break_find(f, row);
    }
    break_free(b);
    b->condition = setting_dup(settings->condition);
    b->hit = setting_dup(settings->hit);
    b->log = setting_dup(settings->log);
    f->stale = true;
    s->breaks_serial++;
    s->changed = true;
    flush_breaks(s);
    return true;
}

// --- breakpoints on functions and on data ------------------------------------------

static void send_funcs(DapSession *s) {
    if (!s->ready || s->state == DAP_ENDING) return;
    if (!s->can_function) {
        if (s->funcs.len)
            say(s, "console",
                S("the debug adapter takes no breakpoints on "
                  "functions\n"));
        return;
    }
    for (usize i = 0; i < s->funcs.len; i++) s->funcs.items[i].verified = -1;
    Message m;
    request_begin(s, &m, "setFunctionBreakpoints");
    json_begin_object(&m.w);
    json_key(&m.w, "breakpoints");
    json_begin_array(&m.w);
    for (usize i = 0; i < s->funcs.len; i++) {
        const FuncBreak *fb = &s->funcs.items[i];
        json_begin_object(&m.w);
        json_key(&m.w, "name");
        json_write_str(&m.w, str_from_cstr(fb->name));
        write_settings(s, &m.w, fb->condition, fb->hit, NULL);
        json_end_object(&m.w);
    }
    json_end_array(&m.w);
    json_end_object(&m.w);
    s->funcs_asked = m.seq;
    request_send(s, &m, REQ_FUNC_BREAKS, 0, NULL, NULL); // mutate: ignore (not read)
}

bool dap_func_break_add(DapSession *s, Str name, const DapBreakSettings *settings) {
    char *kept = setting_dup(name);
    if (!kept) return false;
    for (usize i = 0; i < s->funcs.len; i++) {
        if (strcmp(s->funcs.items[i].name, kept) != 0) continue;
        free(kept);
        return false;
    }
    if (s->funcs.len >= DAP_MAX_BREAKS) {
        free(kept);
        return false;
    }
    FuncBreak fb = {.name = kept, .verified = -1};
    if (settings) {
        fb.condition = setting_dup(settings->condition);
        fb.hit = setting_dup(settings->hit);
    }
    array_push(&s->funcs, fb);
    s->breaks_serial++;
    s->changed = true;
    send_funcs(s);
    return true;
}

void dap_func_break_remove(DapSession *s, u32 index) {
    if (index >= s->funcs.len) return;
    FuncBreak *fb = &s->funcs.items[index];
    free(fb->name);
    free(fb->condition);
    free(fb->hit);
    array_remove(&s->funcs, index);
    s->breaks_serial++;
    s->changed = true;
    send_funcs(s);
}

u32 dap_func_break_count(const DapSession *s) {
    return (u32)s->funcs.len;
}

DapFuncBreak dap_func_break(const DapSession *s, u32 index) {
    if (index >= s->funcs.len) return (DapFuncBreak){"", "", "", -1};
    const FuncBreak *fb = &s->funcs.items[index];
    return (DapFuncBreak){fb->name, fb->condition ? fb->condition : "", fb->hit ? fb->hit : "",
                          fb->verified};
}

static void send_datas(DapSession *s) {
    if (!s->ready || s->state == DAP_ENDING || !s->can_data) return;
    for (usize i = 0; i < s->datas.len; i++) s->datas.items[i].verified = -1;
    Message m;
    request_begin(s, &m, "setDataBreakpoints");
    json_begin_object(&m.w);
    json_key(&m.w, "breakpoints");
    json_begin_array(&m.w);
    for (usize i = 0; i < s->datas.len; i++) {
        json_begin_object(&m.w);
        json_key(&m.w, "dataId");
        json_write_str(&m.w, str_from_cstr(s->datas.items[i].id));
        json_key(&m.w, "accessType");
        json_write_str(&m.w, S("write"));
        json_end_object(&m.w);
    }
    json_end_array(&m.w);
    json_end_object(&m.w);
    s->datas_asked = m.seq;
    request_send(s, &m, REQ_DATA_BREAKS, 0, NULL, NULL); // mutate: ignore (not read)
}

// The handle of the members a row is one of, or 0 for a scope.
static i64 parent_ref(const DapSession *s, u32 index) {
    const Node *n = &s->vars.items[index];
    for (u32 i = index; n->depth && i-- > 0;) // mutate: ignore (a scope is always above)
        if (s->vars.items[i].depth < n->depth) return s->vars.items[i].ref;
    return 0; // mutate: ignore (only scopes, which named_var refuses)
}

// A row the adapter can be asked about by name: a variable, not a scope or "... more".
static bool named_var(const DapSession *s, u32 index, i64 *parent) {
    if (s->state != DAP_STOPPED || index >= s->vars.len) return false;
    const Node *n = &s->vars.items[index];
    *parent = parent_ref(s, index);
    return !n->scope && *parent > 0 && strcmp(n->name, "...") != 0;
}

bool dap_can_data_break(const DapSession *s) {
    s = view(s);
    return s->can_data;
}

void dap_data_break_add(DapSession *s, u32 index, DapEvalFn fn, void *user) {
    s = view(s);
    i64 parent;
    if (!s->can_data) {
        if (fn) fn(user, false, S("the debug adapter takes no breakpoints on data"));
        return;
    }
    if (!named_var(s, index, &parent)) {
        if (fn) fn(user, false, S("choose a variable while the program is stopped"));
        return;
    }
    if (s->datas.len >= DAP_MAX_BREAKS) {
        if (fn) fn(user, false, S("too many breakpoints on data"));
        return;
    }
    Message m;
    request_begin(s, &m, "dataBreakpointInfo");
    json_begin_object(&m.w);
    json_key(&m.w, "variablesReference");
    json_write_int(&m.w, parent);
    json_key(&m.w, "name");
    json_write_str(&m.w, str_from_cstr(s->vars.items[index].name));
    json_end_object(&m.w);
    request_send(s, &m, REQ_DATA_INFO, 0, fn, user); // mutate: ignore (not read)
}

void dap_data_break_remove(DapSession *s, u32 index) {
    s = view(s);
    if (index >= s->datas.len) return;
    free(s->datas.items[index].id);
    free(s->datas.items[index].description);
    array_remove(&s->datas, index);
    s->breaks_serial++;
    s->changed = true;
    send_datas(s);
}

u32 dap_data_break_count(const DapSession *s) {
    s = view(s);
    return (u32)s->datas.len;
}

DapDataBreak dap_data_break(const DapSession *s, u32 index) {
    s = view(s);
    if (index >= s->datas.len) return (DapDataBreak){"", -1};
    return (DapDataBreak){s->datas.items[index].description, s->datas.items[index].verified};
}

static void on_data_info(DapSession *s, Pending p, bool ok, const JsonValue *body, Str why) {
    const JsonValue *id = json_get(body, "dataId");
    Str description = json_str(json_get(body, "description"), S(""));
    if (!ok || !id || id->type != JSON_STRING || !id->string.len) {
        if (p.fn)
            p.fn(p.user, false,
                 ok ? (description.len ? description
                                       : S("this cannot be "
                                           "watched"))
                    : why);
        return;
    }
    for (usize i = 0; i < s->datas.len; i++) {
        if (!str_eq(str_from_cstr(s->datas.items[i].id), id->string)) continue;
        if (p.fn) p.fn(p.user, false, S("already watched"));
        return;
    }
    DataBreak d = {dup_text(id->string), dup_text(description.len ? description : id->string), -1};
    array_push(&s->datas, d);
    s->breaks_serial++;
    send_datas(s);
    if (p.fn) p.fn(p.user, true, str_from_cstr(d.description));
}

// --- changing a variable -----------------------------------------------------------

bool dap_can_set_variable(const DapSession *s) {
    s = view(s);
    return s->can_set_variable;
}

void dap_var_set(DapSession *s, u32 index, Str value, DapEvalFn fn, void *user) {
    s = view(s);
    i64 parent;
    if (!s->can_set_variable) {
        if (fn) fn(user, false, S("the debug adapter cannot change variables"));
        return;
    }
    if (!named_var(s, index, &parent)) {
        if (fn) fn(user, false, S("choose a variable while the program is stopped"));
        return;
    }
    Message m;
    request_begin(s, &m, "setVariable");
    json_begin_object(&m.w);
    json_key(&m.w, "variablesReference");
    json_write_int(&m.w, parent);
    json_key(&m.w, "name");
    json_write_str(&m.w, str_from_cstr(s->vars.items[index].name));
    json_key(&m.w, "value");
    json_write_str(&m.w, value);
    json_end_object(&m.w);
    request_send(s, &m, REQ_SET_VARIABLE, s->vars.items[index].serial, fn, user);
}

static void on_set_variable(DapSession *s, Pending p, bool ok, const JsonValue *body, Str why) {
    bool current = p.epoch == s->epoch && s->state == DAP_STOPPED;
    if (!ok) {
        if (p.fn) p.fn(p.user, false, why);
        return;
    }
    // lldb-dap 20 answers setVariable with the same field as evaluate.
    Str value = json_str(json_get(body, "value"), json_str(json_get(body, "result"), S("")));
    for (usize i = 0; current && i < s->vars.len; i++) {
        Node *n = &s->vars.items[i];
        if (n->serial != p.tag) continue;
        set_text(&n->value, value);
        const JsonValue *type = json_get(body, "type");
        if (type && type->type == JSON_STRING) set_text(&n->type, type->string);
        // Its members are those of the new value.
        const JsonValue *ref = json_get(body, "variablesReference");
        if (ref) {
            bool open = n->expanded;
            if (open) node_collapse(s, i);
            n = &s->vars.items[i];
            n->ref = MAX(json_int(ref, 0), 0);
            if (open && n->ref) node_expand(s, i);
        }
    }
    // Watches may read what changed.
    for (usize i = 0; current && i < s->watches.len; i++) eval_watch(s, &s->watches.items[i]);
    if (p.fn) p.fn(p.user, true, value);
}

// --- the disassembly ---------------------------------------------------------------

#define DISASM_BEFORE 24 // instructions shown before the current one
#define DISASM_AFTER 40

bool dap_can_disassemble(const DapSession *s) {
    s = view(s);
    return s->can_disassemble && s->state == DAP_STOPPED && s->frame < s->frames.len &&
           s->frames.items[s->frame].ip[0];
}

bool dap_disassemble(DapSession *s) {
    s = view(s);
    if (!dap_can_disassemble(s)) return false;
    Message m;
    request_begin(s, &m, "disassemble");
    json_begin_object(&m.w);
    json_key(&m.w, "memoryReference");
    json_write_str(&m.w, str_from_cstr(s->frames.items[s->frame].ip));
    json_key(&m.w, "instructionOffset");
    json_write_int(&m.w, -DISASM_BEFORE);
    json_key(&m.w, "instructionCount");
    json_write_int(&m.w, DISASM_BEFORE + DISASM_AFTER);
    json_key(&m.w, "resolveSymbols");
    json_write_bool(&m.w, true);
    json_end_object(&m.w);
    request_send(s, &m, REQ_DISASSEMBLE, s->frame, NULL, NULL);
    return true;
}

// An address as a number, from "0x1f40" or "8000": addresses are compared as numbers, as
// adapters write them in either form.
static bool address_value(const char *text, u64 *out) {
    const char *p = text;
    int base = 10;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        base = 16;
    }
    if (!*p) return false;
    u64 v = 0;
    for (; *p; p++) {
        int d = *p >= '0' && *p <= '9'                                   ? *p - '0'
                : base == 16 && (*p | 0x20) >= 'a' && (*p | 0x20) <= 'f' ? (*p | 0x20) - 'a' + 10
                                                                         : -1;
        if (d < 0 || v > (UINT64_MAX - (u64)d) / (u64)base) return false;
        v = v * (u64)base + (u64)d;
    }
    *out = v;
    return true;
}

static void on_disassembly(DapSession *s, Pending p, const JsonValue *body) {
    if (p.tag != s->frame || s->frame >= s->frames.len) return;
    clear_instructions(s);
    u64 here = 0;
    bool known = address_value(s->frames.items[s->frame].ip, &here);
    const JsonValue *list = json_get(body, "instructions");
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count &&
                    i < DISASM_BEFORE + DISASM_AFTER;
         i++) {
        const JsonValue *v = list->items[i];
        Instruction in = {
            .address = dup_text(json_str(json_get(v, "address"), S(""))),
            .bytes = dup_text(json_str(json_get(v, "instructionBytes"), S(""))),
            .text = dup_text(json_str(json_get(v, "instruction"), S(""))),
            .symbol = dup_text(json_str(json_get(v, "symbol"), S(""))),
        };
        u64 at;
        in.current = known && address_value(in.address, &at) && at == here;
        array_push(&s->instructions, in);
    }
    s->disassembly_serial++;
}

u32 dap_instruction_count(const DapSession *s) {
    s = view(s);
    return (u32)s->instructions.len;
}

DapInstruction dap_instruction(const DapSession *s, u32 index) {
    s = view(s);
    if (index >= s->instructions.len) return (DapInstruction){"", "", "", "", false};
    const Instruction *in = &s->instructions.items[index];
    return (DapInstruction){in->address, in->bytes, in->text, in->symbol, in->current};
}

u64 dap_disassembly_serial(const DapSession *s) {
    s = view(s);
    return s->disassembly_serial;
}

void dap_step_by_instruction(DapSession *s, bool on) {
    s = view(s);
    s->instruction_steps = on;
}

// --- messages of the adapter -------------------------------------------------------

static void configure(DapSession *s) {
    if (s->ready) return;
    s->ready = true;
    for (usize i = 0; i < s->files.len; i++) s->files.items[i].stale = true;
    flush_breaks(s);
    if (s->funcs.len) send_funcs(s);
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
    s->can_condition = json_bool(json_get(body, "supportsConditionalBreakpoints"), false);
    s->can_hit = json_bool(json_get(body, "supportsHitConditionalBreakpoints"), false);
    s->can_log = json_bool(json_get(body, "supportsLogPoints"), false);
    s->can_function = json_bool(json_get(body, "supportsFunctionBreakpoints"), false);
    s->can_data = json_bool(json_get(body, "supportsDataBreakpoints"), false);
    s->can_set_variable = json_bool(json_get(body, "supportsSetVariable"), false);
    s->can_hover = json_bool(json_get(body, "supportsEvaluateForHovers"), false);
    s->can_disassemble = json_bool(json_get(body, "supportsDisassembleRequest"), false);
    s->can_granularity = json_bool(json_get(body, "supportsSteppingGranularity"), false);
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
    case REQ_FUNC_BREAKS:
        if (p.seq != s->funcs_asked) break;
        for (usize i = 0; i < s->funcs.len; i++)
            s->funcs.items[i].verified =
                (i8)(ok &&
                     json_bool(json_get(json_at(json_get(body, "breakpoints"), (u32)i), "verified"),
                               false));
        break;
    case REQ_DATA_INFO:
        on_data_info(s, p, ok, body, why);
        break;
    case REQ_DATA_BREAKS:
        if (p.seq != s->datas_asked) break;
        for (usize i = 0; i < s->datas.len; i++)
            s->datas.items[i].verified =
                (i8)(ok &&
                     json_bool(json_get(json_at(json_get(body, "breakpoints"), (u32)i), "verified"),
                               false));
        break;
    case REQ_SET_VARIABLE:
        on_set_variable(s, p, ok, body, why);
        break;
    case REQ_DISASSEMBLE:
        if (current && ok) on_disassembly(s, p, body);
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

#define DAP_MAX_CHILDREN_SESSIONS 8

// The breakpoints of a child are copies of its parent's, made again when those change.
static void sync_child(DapSession *parent, DapSession *child) {
    if (child->synced == parent->breaks_serial) return;
    child->synced = parent->breaks_serial;
    for (usize i = 0; i < child->files.len; i++) {
        BreakFile *f = &child->files.items[i];
        for (usize k = 0; k < f->breaks.len; k++) break_free(&f->breaks.items[k]);
        array_clear(&f->breaks);
        f->stale = true;
    }
    for (usize i = 0; i < parent->files.len; i++) {
        const BreakFile *from = &parent->files.items[i];
        BreakFile *to = add_file(child, from->path);
        if (!to) break;
        for (usize k = 0; k < from->breaks.len; k++) {
            const Break *b = &from->breaks.items[k];
            Break copy = {.row = b->row};
            if (b->condition) copy.condition = dup_cstr(b->condition);
            if (b->hit) copy.hit = dup_cstr(b->hit);
            if (b->log) copy.log = dup_cstr(b->log);
            array_push(&to->breaks, copy);
        }
        to->stale = true;
    }
    for (usize i = child->funcs.len; i-- > 0;) dap_func_break_remove(child, (u32)i);
    for (usize i = 0; i < parent->funcs.len; i++) {
        const FuncBreak *fb = &parent->funcs.items[i];
        DapBreakSettings bs = {str_from_cstr(fb->condition ? fb->condition : ""),
                               str_from_cstr(fb->hit ? fb->hit : ""), S("")};
        dap_func_break_add(child, str_from_cstr(fb->name), &bs);
    }
}

// The adapter asks for another session (a child process, a worker): another instance of it
// is started with the configuration it gives.
static void on_start_debugging(DapSession *s, const JsonValue *request, Arena *arena) {
    DapSession *root = s->parent ? s->parent : s;
    const JsonValue *args = json_get(request, "arguments");
    const JsonValue *config = json_get(args, "configuration");
    Str kind = json_str(json_get(args, "request"), S("launch"));
    if (!config || config->type != JSON_OBJECT || !root->argv ||
        (!str_eq(kind, S("launch")) && !str_eq(kind, S("attach")))) {
        respond(s, request, false, "a configuration and a request are needed");
        return;
    }
    if (root->children.len >= DAP_MAX_CHILDREN_SESSIONS) {
        respond(s, request, false, "too many debug sessions");
        return;
    }
    ByteBuf text = {0};
    JsonWriter w = json_writer(&text);
    json_write_value(&w, config);
    DapSession *child = dap_new(root->host);
    child->parent = root;
    Str name = json_str(json_get(config, "name"), S(""));
    if (name.len)
        copy_text(child->name, sizeof child->name, name);
    else
        snprintf(child->name, sizeof child->name, "session %zu", root->children.len + 2);
    for (usize i = 0; i < root->watches.len; i++)
        dap_watch_add(child, str_from_cstr(root->watches.items[i].expr));
    sync_child(root, child);
    DapLaunch launch = {.argv = root->argv,
                        .cwd = root->cwd,
                        .adapter = root->adapter,
                        .attach = str_eq(kind, S("attach")),
                        .arguments = {(const char *)text.items, text.len}};
    bool ok =
        root->detached ? (dap_start_detached(child, &launch), true) : dap_start(child, &launch);
    array_free(&text);
    if (!ok) {
        respond(s, request, false, child->status);
        dap_free(child);
        return;
    }
    array_push(&root->children, child);
    say(root, "console", str_fmt(arena, "started the debug session %s\n", child->name));
    respond(s, request, true, NULL);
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
        Str command = json_str(json_get(v, "command"), S(""));
        if (str_eq(command, S("runInTerminal")))
            on_run_in_terminal(s, v, arena);
        else if (str_eq(command, S("startDebugging")))
            on_start_debugging(s, v, arena);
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
    if (launch->name) copy_text(s->name, sizeof s->name, str_from_cstr(launch->name));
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

static void free_argv(char **argv) {
    for (char **a = argv; a && *a; a++) free(*a);
    free(argv);
}

// How the adapter was started, for the children it may ask for.
static void keep_launch(DapSession *s, const DapLaunch *launch) {
    free_argv(s->argv);
    free(s->cwd);
    usize n = 0;
    while (launch->argv && launch->argv[n]) n++;
    s->argv = calloc(n + 1, sizeof *s->argv);
    ASSERT(s->argv);
    for (usize i = 0; i < n; i++) s->argv[i] = dup_cstr(launch->argv[i]);
    s->cwd = launch->cwd ? dup_cstr(launch->cwd) : NULL;
}

bool dap_start(DapSession *s, const DapLaunch *launch) {
    if (live(s)) return false;
    if (!launch->argv || !launch->argv[0]) {
        set_status(s, "no debug adapter to start");
        return false;
    }
    keep_launch(s, launch);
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
    keep_launch(s, launch);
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

// The children follow the breakpoints; one that stops comes into focus, one that ended goes.
static bool poll_children(DapSession *s) {
    bool changed = false;
    DapState before = s->state;
    for (usize i = 0; i < s->children.len; i++) {
        DapSession *c = s->children.items[i];
        DapState was = c->state;
        sync_child(s, c);
        changed |= dap_poll(c);
        if (c->state == DAP_STOPPED && was != DAP_STOPPED && s->focus != c) {
            s->focus = c;
            s->focus_serial++;
            changed = true;
        }
    }
    for (usize i = s->children.len; i-- > 0;) {
        DapSession *c = s->children.items[i];
        if (c->state != DAP_OFF) continue;
        if (s->focus == c) {
            s->focus = NULL;
            s->focus_serial++;
        }
        dap_free(c);
        array_remove(&s->children, i);
        changed = true;
    }
    if (s->state == DAP_STOPPED && before != DAP_STOPPED && s->focus) {
        s->focus = NULL;
        s->focus_serial++;
    }
    return changed;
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
    changed |= poll_children(s);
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
    for (usize i = 0; i < s->children.len; i++) dap_free(s->children.items[i]);
    array_free(&s->children);
    free_argv(s->argv);
    free(s->cwd);
    s->host.output = NULL; // nobody is listening any more
    finish(s, NULL);
    for (usize i = 0; i < s->files.len; i++) file_free(&s->files.items[i]);
    for (usize i = 0; i < s->watches.len; i++) {
        free(s->watches.items[i].expr);
        free(s->watches.items[i].value);
    }
    for (usize i = 0; i < s->expanded.len; i++) free(s->expanded.items[i]);
    for (usize i = 0; i < s->funcs.len; i++) {
        free(s->funcs.items[i].name);
        free(s->funcs.items[i].condition);
        free(s->funcs.items[i].hit);
    }
    array_free(&s->funcs);
    array_free(&s->datas);
    array_free(&s->instructions);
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
    s = view(s);
    return s->state;
}
const char *dap_status(const DapSession *s) {
    s = view(s);
    return s->status;
}
const char *dap_stop_reason(const DapSession *s) {
    s = view(s);
    return s->reason;
}
const char *dap_stop_text(const DapSession *s) {
    s = view(s);
    return s->text;
}
u64 dap_place_serial(const DapSession *s) {
    return view(s)->place_serial + s->focus_serial;
}
bool dap_exit_code(const DapSession *s, i64 *code) {
    *code = s->exit_code;
    return s->has_exit;
}

static void resume(DapSession *s, const char *command) {
    if (s->state != DAP_STOPPED) return;
    i64 thread = s->thread;
    set_running(s);
    Message m;
    request_begin(s, &m, command);
    json_begin_object(&m.w);
    json_key(&m.w, "threadId");
    json_write_int(&m.w, thread);
    // In the disassembly, a step is one instruction.
    if (s->instruction_steps && s->can_granularity && strcmp(command, "continue") != 0) {
        json_key(&m.w, "granularity");
        json_write_str(&m.w, S("instruction"));
    }
    json_end_object(&m.w);
    request_send(s, &m, REQ_RESUME, 0, NULL, NULL);
}

void dap_continue(DapSession *s) {
    s = view(s);
    resume(s, "continue");
}
void dap_step_over(DapSession *s) {
    s = view(s);
    resume(s, "next");
}
void dap_step_in(DapSession *s) {
    s = view(s);
    resume(s, "stepIn");
}
void dap_step_out(DapSession *s) {
    s = view(s);
    resume(s, "stepOut");
}

void dap_pause(DapSession *s) {
    s = view(s);
    if (s->state != DAP_RUNNING) return;
    // Some thread has to be named; adapters stop them all.
    i64 thread = s->thread ? s->thread : s->threads.len ? s->threads.items[0].id : 1;
    request_simple(s, "pause", "threadId", thread, REQ_OTHER, 0);
}

void dap_run_to(DapSession *s, const char *path, u32 row) {
    s = view(s);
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
    for (usize i = 0; i < s->children.len; i++) dap_stop(s->children.items[i]);
    // Before the adapter is set up there is nobody to ask politely.
    if (s->state == DAP_STARTING && !s->ready)
        finish(s, NULL);
    else
        begin_end(s);
}

u32 dap_session_count(const DapSession *s) {
    return 1 + (u32)s->children.len;
}

const char *dap_session_name(const DapSession *s, u32 index) {
    if (index == 0) return s->name[0] ? s->name : s->adapter ? s->adapter : "";
    return index <= s->children.len ? s->children.items[index - 1]->name : "";
}

DapState dap_session_state(const DapSession *s, u32 index) {
    if (index == 0) return s->state;
    return index <= s->children.len ? s->children.items[index - 1]->state : DAP_OFF;
}

u32 dap_session_focus(const DapSession *s) {
    for (usize i = 0; i < s->children.len; i++)
        if (s->focus == s->children.items[i]) return (u32)i + 1;
    return 0;
}

void dap_session_select(DapSession *s, u32 index) {
    DapSession *f = index && index <= s->children.len ? s->children.items[index - 1] : NULL;
    if (f == s->focus) return;
    s->focus = f;
    s->focus_serial++;
    s->changed = true;
}

u32 dap_thread_count(const DapSession *s) {
    s = view(s);
    return (u32)s->threads.len;
}
DapThread dap_thread(const DapSession *s, u32 index) {
    s = view(s);
    if (index >= s->threads.len) return (DapThread){0, ""};
    return (DapThread){s->threads.items[index].id, s->threads.items[index].name};
}
i64 dap_current_thread(const DapSession *s) {
    s = view(s);
    return s->thread;
}

void dap_select_thread(DapSession *s, i64 id) {
    s = view(s);
    if (s->state != DAP_STOPPED || id == s->thread) return;
    s->thread = id;
    s->epoch++; // answers about the other thread are of no use now
    clear_frames(s);
    clear_vars(s);
    ask_stack(s);
    s->changed = true;
}

u32 dap_frame_count(const DapSession *s) {
    s = view(s);
    return (u32)s->frames.len;
}
DapFrame dap_frame(const DapSession *s, u32 index) {
    s = view(s);
    if (index >= s->frames.len) return (DapFrame){0, "", "", 0};
    const Frame *f = &s->frames.items[index];
    return (DapFrame){f->id, f->name, f->path, f->row};
}
u32 dap_current_frame(const DapSession *s) {
    s = view(s);
    return s->frame;
}

void dap_select_frame(DapSession *s, u32 index) {
    s = view(s);
    if (s->state != DAP_STOPPED || index >= s->frames.len) return;
    s->epoch++;
    show_frame(s, index);
}

u32 dap_var_count(const DapSession *s) {
    s = view(s);
    return (u32)s->vars.len;
}
DapVar dap_var(const DapSession *s, u32 index) {
    s = view(s);
    if (index >= s->vars.len) return (DapVar){"", "", "", 0, false, false, false};
    const Node *n = &s->vars.items[index];
    return (DapVar){n->name, n->value, n->type, n->depth, n->scope, n->ref > 0, n->expanded};
}

void dap_var_toggle(DapSession *s, u32 index) {
    s = view(s);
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
    // Every session has the watches.
    for (usize i = 0; i < s->children.len; i++) dap_watch_add(s->children.items[i], expr);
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
    for (usize i = 0; i < s->children.len; i++) dap_watch_remove(s->children.items[i], index);
    if (index >= s->watches.len) return;
    free(s->watches.items[index].expr);
    free(s->watches.items[index].value);
    array_remove(&s->watches, index);
    s->changed = true;
}

u32 dap_watch_count(const DapSession *s) {
    s = view(s);
    return (u32)s->watches.len;
}
DapWatch dap_watch(const DapSession *s, u32 index) {
    s = view(s);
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

bool dap_awaiting(const DapSession *s) {
    if (s->pending.len) return true;
    for (usize i = 0; i < s->children.len; i++)
        if (s->children.items[i]->pending.len) return true;
    return false;
}

void dap_evaluate(DapSession *s, Str expr, DapEvalFn fn, void *user) {
    s = view(s);
    evaluate(s, expr, "repl", fn, user);
}

void dap_evaluate_hover(DapSession *s, Str expr, DapEvalFn fn, void *user) {
    s = view(s);
    if (s->state != DAP_STOPPED) {
        if (fn) fn(user, false, S("the program is not stopped"));
        return;
    }
    evaluate(s, expr, s->can_hover ? "hover" : "watch", fn, user);
}

void dap_evaluate_whole(DapSession *s, Str expr, DapEvalFn fn, void *user) {
    s = view(s);
    // Adapters cut a long value short where a person reads it (debugpy at 65536 characters);
    // what is copied to the clipboard they give whole.
    evaluate(s, expr, s->can_clipboard ? "clipboard" : "repl", fn, user);
}

// --- kept between runs of the editor -----------------------------------------------

static void write_setting(JsonWriter *w, const char *key, const char *value) {
    if (!value) return;
    json_key(w, key);
    json_write_str(w, str_from_cstr(value));
}

void dap_save(DapSession *s, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "breakpoints");
    json_begin_array(&w);
    for (usize i = 0; i < s->files.len; i++) {
        const BreakFile *f = &s->files.items[i];
        if (!f->breaks.len) continue;
        json_begin_object(&w);
        json_key(&w, "path");
        json_write_str(&w, str_from_cstr(f->path));
        json_key(&w, "rows");
        json_begin_array(&w);
        for (usize k = 0; k < f->breaks.len; k++) json_write_int(&w, f->breaks.items[k].row);
        json_end_array(&w);
        // Those with settings, by row.
        bool any = false;
        for (usize k = 0; k < f->breaks.len; k++) any |= break_has_settings(&f->breaks.items[k]);
        if (any) {
            json_key(&w, "settings");
            json_begin_array(&w);
            for (usize k = 0; k < f->breaks.len; k++) {
                const Break *b = &f->breaks.items[k];
                if (!break_has_settings(b)) continue;
                json_begin_object(&w);
                json_key(&w, "row");
                json_write_int(&w, b->row);
                write_setting(&w, "condition", b->condition);
                write_setting(&w, "hit", b->hit);
                write_setting(&w, "log", b->log);
                json_end_object(&w);
            }
            json_end_array(&w);
        }
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "functions");
    json_begin_array(&w);
    for (usize i = 0; i < s->funcs.len; i++) {
        json_begin_object(&w);
        json_key(&w, "name");
        json_write_str(&w, str_from_cstr(s->funcs.items[i].name));
        write_setting(&w, "condition", s->funcs.items[i].condition);
        write_setting(&w, "hit", s->funcs.items[i].hit);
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

static DapBreakSettings read_settings(const JsonValue *v) {
    return (DapBreakSettings){json_str(json_get(v, "condition"), S("")),
                              json_str(json_get(v, "hit"), S("")),
                              json_str(json_get(v, "log"), S(""))};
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
        for (u32 k = 0; k < rows->item_count && f->breaks.len < DAP_MAX_BREAKS; k++) {
            i64 row = json_int(rows->items[k], -1);
            if (row >= 0 && row < (i64)UINT32_MAX)
                array_push(&f->breaks, ((Break){.row = (u32)row}));
        }
        sort_breaks(f);
        const JsonValue *settings = json_get(files->items[i], "settings");
        for (u32 k = 0; settings && settings->type == JSON_ARRAY && k < settings->item_count; k++) {
            i64 row = json_int(json_get(settings->items[k], "row"), -1);
            Break *b = row >= 0 && row < (i64)UINT32_MAX ? break_find(f, (u32)row) : NULL;
            if (!b) continue;
            DapBreakSettings bs = read_settings(settings->items[k]);
            break_free(b);
            b->condition = setting_dup(bs.condition);
            b->hit = setting_dup(bs.hit);
            b->log = setting_dup(bs.log);
        }
        if (f->buf) file_anchor(f);
        f->stale = true;
        s->breaks_serial++;
    }
    const JsonValue *funcs = json_get(v, "functions");
    for (u32 i = 0; ok && funcs && funcs->type == JSON_ARRAY && i < funcs->item_count; i++) {
        DapBreakSettings bs = read_settings(funcs->items[i]);
        dap_func_break_add(s, json_str(json_get(funcs->items[i], "name"), S("")), &bs);
    }
    for (u32 i = 0; ok && watches && watches->type == JSON_ARRAY && i < watches->item_count; i++)
        dap_watch_add(s, json_str(watches->items[i], S("")));
    scratch_end(scratch);
    flush_breaks(s);
    return ok;
}
