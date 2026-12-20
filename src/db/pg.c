#include "db/pg.h"
#include "db/session.h"

#include "base/secret.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PgReq {
    u64 id;
    char kind; // 'r' run, 'f' fetch, 'x' finish
    PgQuery q; // its strings in arena
    Arena *arena;
} PgReq;

typedef struct PgParam {
    char name[48];
    char value[160];
} PgParam;

struct PgConn {
    PgOptions opt;
    char user[128], database[128], app[64];
    char *password; // malloc'd, wiped and freed when authentication is over
    usize password_len;
    PgParser parser;
    ByteBuf out;
    PgState state;
    PgScram scram;
    bool scram_used, auth_ok;
    u32 pid;
    u8 secret[256];
    usize secret_len;
    bool have_key;
    PgParam params[32];
    u32 param_count;

    Array(PgEvent) events;
    usize event_head;
    Array(PgReq) queue;

    PgReq cur;
    bool has_cur;
    bool synced;    // a Sync (or a simple Query) was sent: a ReadyForQuery will end the exchange
    bool finishing; // the portal is being closed by the client
    bool closed_idle;
    u64 started_ns, last_fetch_ns;
    // The result being received.
    u32 ncols;
    bool have_cols, dropping, truncated, copy_out;
    usize result_bytes;
    u64 result_rows;
    u32 statement;
    // The page being filled.
    Arena *page_arena;
    Array(Str) page_cells;
    Array(bool) page_nulls;
    u32 page_rows;
    usize page_bytes;
    Str cells[PG_MAX_COLUMNS];
    bool nulls[PG_MAX_COLUMNS];
};

static usize result_cap(const PgConn *c) {
    return c->opt.max_result_bytes ? c->opt.max_result_bytes : MB(256);
}

// --- events ----------------------------------------------------------------------------

void pg_page_free(PgPage *page) {
    if (page) arena_free(page->arena); // the page lives in its own arena
}

void pg_event_free(PgEvent *e) {
    pg_page_free(e->page);
    e->page = NULL;
    if (e->arena) arena_free(e->arena);
    e->arena = NULL;
}

static PgEvent *push_event(PgConn *c, PgEventKind kind, u64 request) {
    PgEvent e = {0};
    e.kind = kind;
    e.request = request;
    e.arena = arena_new(KB(4));
    array_push(&c->events, e);
    return &c->events.items[c->events.len - 1];
}

static void copy_notice(Arena *arena, PgNotice *dst, const PgNotice *src) {
    *dst = *src;
    Str *fields[] = {&dst->severity, &dst->code,   &dst->message, &dst->detail, &dst->hint,
                     &dst->where,    &dst->schema, &dst->table,   &dst->column, &dst->constraint};
    for (usize i = 0; i < ARRAY_LEN(fields); i++)
        *fields[i] = str_dup(arena, str_sub(*fields[i], 0, 8192));
}

bool pg_conn_next_event(PgConn *c, PgEvent *out) {
    if (c->event_head >= c->events.len) {
        array_clear(&c->events);
        c->event_head = 0;
        return false;
    }
    *out = c->events.items[c->event_head++];
    return true;
}

// --- life ------------------------------------------------------------------------------

PgConn *pg_conn_new(const PgOptions *o, char *password, usize password_len) {
    PgConn *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->opt = *o;
    snprintf(c->user, sizeof c->user, "%s", o->user ? o->user : "");
    snprintf(c->database, sizeof c->database, "%s", o->database ? o->database : "");
    snprintf(c->app, sizeof c->app, "%s", o->application_name ? o->application_name : "Wye");
    c->opt.user = c->user;
    c->opt.database = c->database;
    c->opt.application_name = c->app;
    if (password && password_len) {
        c->password = malloc(password_len + 1);
        ASSERT(c->password);
        memcpy(c->password, password, password_len);
        c->password[password_len] = 0;
        c->password_len = password_len;
    }
    if (password) crypto_wipe(password, password_len);
    pg_parser_init(&c->parser);
    c->state = PG_STARTING;
    return c;
}

static void forget_password(PgConn *c) {
    if (c->password) {
        crypto_wipe(c->password, c->password_len);
        free(c->password);
    }
    c->password = NULL;
    c->password_len = 0;
    pg_scram_wipe(&c->scram);
}

static void drop_page(PgConn *c) {
    if (c->page_arena) arena_free(c->page_arena);
    c->page_arena = NULL;
    array_clear(&c->page_cells);
    array_clear(&c->page_nulls);
    c->page_rows = 0;
    c->page_bytes = 0;
}

static void free_req(PgReq *r) {
    if (r->arena) arena_free(r->arena);
    r->arena = NULL;
}

void pg_conn_free(PgConn *c) {
    if (!c) return;
    forget_password(c);
    pg_parser_free(&c->parser);
    // What was sent may hold a password message.
    if (c->out.items) crypto_wipe(c->out.items, c->out.cap);
    array_free(&c->out);
    for (usize i = c->event_head; i < c->events.len; i++) pg_event_free(&c->events.items[i]);
    array_free(&c->events);
    for (usize i = 0; i < c->queue.len; i++) free_req(&c->queue.items[i]);
    array_free(&c->queue);
    if (c->has_cur) free_req(&c->cur);
    drop_page(c);
    array_free(&c->page_cells);
    array_free(&c->page_nulls);
    free(c);
}

PgState pg_conn_state(const PgConn *c) {
    return c->state;
}

Str pg_conn_out(PgConn *c) {
    return (Str){(const char *)c->out.items, c->out.len};
}

void pg_conn_sent(PgConn *c, usize n) {
    n = MIN(n, c->out.len);
    // Sent bytes may be a password: wipe them as they go.
    crypto_wipe(c->out.items, n);
    memmove(c->out.items, c->out.items + n, c->out.len - n);
    c->out.len -= n;
}

void pg_conn_start(PgConn *c) {
    const char *params[16];
    u32 n = 0;
    params[n++] = "user";
    params[n++] = c->user;
    if (c->database[0]) {
        params[n++] = "database";
        params[n++] = c->database;
    }
    params[n++] = "application_name";
    params[n++] = c->app;
    params[n++] = "client_encoding";
    params[n++] = "UTF8";
    params[n++] = "DateStyle";
    params[n++] = "ISO";
    if (c->opt.read_only) {
        // Enforced by the server, whatever Wye thinks a statement does.
        params[n++] = "default_transaction_read_only";
        params[n++] = "on";
    }
    params[n] = NULL;
    pg_msg_startup(&c->out, params);
}

Str pg_conn_parameter(const PgConn *c, const char *name) {
    for (u32 i = 0; i < c->param_count; i++)
        if (!strcmp(c->params[i].name, name)) return str_from_cstr(c->params[i].value);
    return S("");
}

bool pg_conn_cancel_key(const PgConn *c, u32 *pid, u8 secret[256], usize *secret_len) {
    if (!c->have_key) return false;
    *pid = c->pid;
    memcpy(secret, c->secret, c->secret_len);
    *secret_len = c->secret_len;
    return true;
}

void pg_conn_terminate(PgConn *c) {
    if (c->state == PG_FAILED || c->state == PG_CLOSED) return;
    pg_msg_terminate(&c->out);
}

// --- failures --------------------------------------------------------------------------

static void fail_requests(PgConn *c, const char *why) {
    if (c->has_cur) {
        PgEvent *e = push_event(c, PG_EV_ERROR, c->cur.id);
        e->text = str_dup(e->arena, str_from_cstr(why));
        e = push_event(c, PG_EV_DONE, c->cur.id);
        e->elapsed_ns = os_now_ns() - c->started_ns;
        free_req(&c->cur);
        c->has_cur = false;
    }
    for (usize i = 0; i < c->queue.len; i++) {
        if (c->queue.items[i].kind == 'r') {
            PgEvent *e = push_event(c, PG_EV_ERROR, c->queue.items[i].id);
            e->text = str_dup(e->arena, str_from_cstr(why));
            push_event(c, PG_EV_DONE, c->queue.items[i].id);
        }
        free_req(&c->queue.items[i]);
    }
    array_clear(&c->queue);
    drop_page(c);
}

// The session is over: before it was ready (FAILED) or after (LOST).
static void end_session(PgConn *c, const char *why, const PgNotice *notice) {
    if (c->state == PG_FAILED || c->state == PG_CLOSED) return;
    bool started = c->state != PG_STARTING;
    forget_password(c);
    fail_requests(c, why);
    PgEvent *e = push_event(c, started ? PG_EV_LOST : PG_EV_FAILED, 0);
    e->text = str_dup(e->arena, str_from_cstr(why));
    if (notice) {
        copy_notice(e->arena, &e->notice, notice);
        e->has_notice = true;
    }
    c->state = started ? PG_CLOSED : PG_FAILED;
}

void pg_conn_eof(PgConn *c, const char *why) {
    end_session(c, why, NULL);
}

static void protocol_error(PgConn *c, const char *what) {
    char why[200];
    snprintf(why, sizeof why, "the server broke the protocol: %s", what);
    end_session(c, why, NULL);
}

// --- requests --------------------------------------------------------------------------

static void start_next(PgConn *c);

static void begin_result(PgConn *c) {
    c->have_cols = false;
    c->dropping = false;
    c->truncated = false;
    c->result_bytes = 0;
    c->result_rows = 0;
    c->ncols = 0;
    drop_page(c);
}

static void send_finish(PgConn *c) {
    pg_msg_close(&c->out, 'P', S(""));
    pg_msg_sync(&c->out);
    c->synced = true;
    c->finishing = true;
    c->state = PG_BUSY;
}

static void start_request(PgConn *c, PgReq r) {
    c->cur = r;
    c->has_cur = true;
    c->synced = false;
    c->finishing = false;
    c->closed_idle = false;
    c->statement = 0;
    c->started_ns = c->last_fetch_ns = os_now_ns();
    c->state = PG_BUSY;
    begin_result(c);
    const PgQuery *q = &r.q;
    if (q->simple) {
        pg_msg_query(&c->out, q->sql);
        c->synced = true;
        return;
    }
    pg_msg_parse(&c->out, S(""), q->sql);
    pg_msg_bind(&c->out, S(""), S(""), q->params, q->nulls, q->param_count);
    pg_msg_describe(&c->out, 'P', S(""));
    pg_msg_execute(&c->out, S(""), q->page_rows);
    if (q->page_rows) {
        pg_msg_flush(&c->out);
    } else {
        pg_msg_sync(&c->out);
        c->synced = true;
    }
}

// Starts what is queued, as far as the state allows.
static void start_next(PgConn *c) {
    while (c->queue.len && (c->state == PG_IDLE || c->state == PG_PORTAL)) {
        PgReq r = c->queue.items[0];
        if (c->state == PG_PORTAL) {
            if (r.kind == 'r') {
                send_finish(c); // the next statement closes the open portal first
                return;
            }
            array_remove(&c->queue, 0);
            if (!c->has_cur || r.id != c->cur.id) {
                free_req(&r);
                continue;
            }
            if (r.kind == 'f') {
                pg_msg_execute(&c->out, S(""), c->cur.q.page_rows);
                pg_msg_flush(&c->out);
                c->state = PG_BUSY;
                c->last_fetch_ns = os_now_ns();
            } else {
                send_finish(c);
            }
            free_req(&r);
            return;
        }
        array_remove(&c->queue, 0);
        if (r.kind != 'r') { // fetch or finish of something already over
            free_req(&r);
            continue;
        }
        start_request(c, r);
        return;
    }
}

void pg_conn_run(PgConn *c, u64 id, const PgQuery *q) {
    PgReq r = {id, 'r', *q, arena_new(0)};
    r.q.sql = str_dup(r.arena, q->sql);
    u32 n = MIN(q->param_count, PG_MAX_PARAMS);
    r.q.param_count = n;
    if (n) {
        Str *values = arena_alloc_n(r.arena, Str, n);
        bool *nulls = arena_alloc_n(r.arena, bool, n);
        for (u32 i = 0; i < n; i++) {
            nulls[i] = q->nulls ? q->nulls[i] : false;
            values[i] = nulls[i] ? (Str){0} : str_dup(r.arena, q->params[i]);
        }
        r.q.params = values;
        r.q.nulls = nulls;
    } else {
        r.q.params = NULL;
        r.q.nulls = NULL;
    }
    if (c->state == PG_FAILED || c->state == PG_CLOSED) {
        PgEvent *e = push_event(c, PG_EV_ERROR, id);
        e->text = str_dup(e->arena, S("not connected"));
        push_event(c, PG_EV_DONE, id);
        free_req(&r);
        return;
    }
    array_push(&c->queue, r);
    start_next(c);
}

static void queue_small(PgConn *c, u64 id, char kind) {
    if (c->state == PG_FAILED || c->state == PG_CLOSED) return;
    PgReq r = {id, kind, {0}, NULL};
    array_push(&c->queue, r);
    start_next(c);
}

void pg_conn_fetch(PgConn *c, u64 id) {
    queue_small(c, id, 'f');
}

void pg_conn_finish(PgConn *c, u64 id) {
    queue_small(c, id, 'x');
}

void pg_conn_tick(PgConn *c, u64 now_ns) {
    if (c->state != PG_PORTAL || now_ns - c->last_fetch_ns < PG_PORTAL_IDLE_NS) return;
    PgEvent *e = push_event(c, PG_EV_NOTICE, c->cur.id);
    e->has_notice = true;
    e->notice.severity = S("NOTICE");
    e->notice.message = str_dup(e->arena, S("the rest of the result was let go after 60 s without "
                                            "fetching, to end the transaction it held open"));
    c->closed_idle = true;
    send_finish(c);
}

u64 pg_conn_deadline(const PgConn *c) {
    return c->state == PG_PORTAL ? c->last_fetch_ns + PG_PORTAL_IDLE_NS : 0;
}

// --- results ---------------------------------------------------------------------------

static void flush_page(PgConn *c) {
    if (!c->page_rows || !c->has_cur) {
        drop_page(c);
        return;
    }
    PgPage *page = arena_alloc(c->page_arena, PgPage);
    page->arena = c->page_arena;
    page->rows = c->page_rows;
    page->cols = c->ncols;
    page->bytes = c->page_bytes;
    usize n = c->page_cells.len;
    page->cells = arena_alloc_n(c->page_arena, Str, n ? n : 1);
    page->nulls = arena_alloc_n(c->page_arena, bool, n ? n : 1);
    if (n) {
        memcpy(page->cells, c->page_cells.items, n * sizeof(Str));
        memcpy(page->nulls, c->page_nulls.items, n * sizeof(bool));
    }
    PgEvent *e = push_event(c, PG_EV_ROWS, c->cur.id);
    e->page = page;
    e->statement = c->statement;
    c->page_arena = NULL; // the page's now
    array_clear(&c->page_cells);
    array_clear(&c->page_nulls);
    c->page_rows = 0;
    c->page_bytes = 0;
}

static void on_row(PgConn *c, Str body) {
    if (!c->have_cols || !c->has_cur) {
        protocol_error(c, "a row came before its description");
        return;
    }
    if (!pg_decode_data_row(body, c->ncols, c->cells, c->nulls)) {
        protocol_error(c, "a row does not match its description");
        return;
    }
    c->result_rows++;
    if (c->dropping) return;
    // A row costs something even with no column, so that rows of nothing meet the cap too.
    usize bytes = sizeof(Str);
    for (u32 i = 0; i < c->ncols; i++) bytes += c->cells[i].len + sizeof(Str) + 1;
    if (c->result_bytes + bytes > result_cap(c)) {
        // Past the cap the rows are read and let go: the result says it is incomplete.
        c->dropping = true;
        c->truncated = true;
        return;
    }
    c->result_bytes += bytes;
    if (!c->page_arena) c->page_arena = arena_new(0);
    for (u32 i = 0; i < c->ncols; i++) {
        Str v = c->nulls[i] ? (Str){0} : str_dup(c->page_arena, c->cells[i]);
        array_push(&c->page_cells, v);
        array_push(&c->page_nulls, c->nulls[i]);
        c->page_bytes += c->cells[i].len;
    }
    c->page_rows++;
    u32 limit = c->cur.q.page_rows ? c->cur.q.page_rows : PG_PAGE_ROWS;
    if (c->page_rows >= limit || c->page_bytes >= PG_PAGE_BYTES) flush_page(c);
}

static void on_complete(PgConn *c, Str tag, bool empty) {
    flush_page(c);
    if (!c->has_cur) return;
    PgEvent *e = push_event(c, PG_EV_COMPLETE, c->cur.id);
    e->text = str_dup(e->arena, empty ? S("") : tag);
    e->statement = c->statement;
    u64 counted;
    e->rows = !empty && pg_tag_rows(tag, &counted) ? counted : c->result_rows;
    e->truncated = c->truncated;
    e->elapsed_ns = os_now_ns() - c->started_ns;
    c->statement++;
    begin_result(c);
    if (!c->synced) {
        pg_msg_sync(&c->out);
        c->synced = true;
    }
}

static void on_error(PgConn *c, Str body) {
    PgNotice n;
    if (!pg_decode_notice(body, &n)) {
        protocol_error(c, "an error message is malformed");
        return;
    }
    drop_page(c);
    if (c->has_cur) {
        PgEvent *e = push_event(c, PG_EV_ERROR, c->cur.id);
        copy_notice(e->arena, &e->notice, &n);
        e->has_notice = true;
        e->text = e->notice.message;
        e->statement = c->statement;
    }
    begin_result(c);
    // After an error the server skips everything up to the next Sync.
    if (!c->synced) {
        pg_msg_sync(&c->out);
        c->synced = true;
    }
}

// --- authentication --------------------------------------------------------------------

static void need_password(PgConn *c) {
    push_event(c, PG_EV_NEED_PASSWORD, 0);
    end_session(c, "the server asks for a password and none was given", NULL);
}

static bool has_mechanism(Str list, const char *name) {
    usize i = 0;
    while (i < list.len) {
        usize end = i;
        while (end < list.len && list.ptr[end]) end++;
        if (str_eq((Str){list.ptr + i, end - i}, str_from_cstr(name))) return true;
        i = end + 1;
    }
    return false;
}

static void on_auth(PgConn *c, Str body) {
    PgAuth a;
    if (!pg_decode_auth(body, &a)) {
        protocol_error(c, "an authentication message is malformed");
        return;
    }
    Str password = {c->password, c->password_len};
    char error[200];
    switch (a.code) {
    case 0:
        if (c->scram_used && c->scram.step != 3) {
            end_session(c,
                        "the server ended SCRAM authentication without proving it knows the "
                        "password",
                        NULL);
            return;
        }
        c->auth_ok = true;
        forget_password(c);
        return;
    case 3:
        if (!c->opt.encrypted) {
            end_session(c,
                        "the server asks for the password in clear text over a connection that "
                        "is not encrypted; Wye does not send it (use sslmode \"require\" or "
                        "stricter)",
                        NULL);
            return;
        }
        if (!c->password) {
            need_password(c);
            return;
        }
        pg_msg_password(&c->out, password);
        return;
    case 5: {
        if (a.data.len != 4) {
            protocol_error(c, "an MD5 salt is not four bytes");
            return;
        }
        if (!c->password) {
            need_password(c);
            return;
        }
        char answer[36];
        pg_md5_password(answer, str_from_cstr(c->user), password, (const u8 *)a.data.ptr);
        pg_msg_password(&c->out, str_from_cstr(answer));
        crypto_wipe(answer, sizeof answer);
        return;
    }
    case 10: {
        if (!has_mechanism(a.data, "SCRAM-SHA-256")) {
            end_session(c,
                        has_mechanism(a.data, "SCRAM-SHA-256-PLUS")
                            ? "the server requires SCRAM with channel binding, which Wye does "
                              "not support yet"
                            : "the server asks for a SASL mechanism Wye does not know",
                        NULL);
            return;
        }
        if (!c->password) {
            need_password(c);
            return;
        }
        ArenaMark scratch = scratch_begin(NULL);
        Str first = pg_scram_first(&c->scram, scratch.arena, S(""), NULL);
        pg_msg_sasl_initial(&c->out, S("SCRAM-SHA-256"), first);
        scratch_end(scratch);
        c->scram_used = true;
        return;
    }
    case 11: {
        if (!c->scram_used || !c->password) {
            protocol_error(c, "SCRAM continued before it began");
            return;
        }
        ArenaMark scratch = scratch_begin(NULL);
        Str final;
        bool ok =
            pg_scram_final(&c->scram, scratch.arena, a.data, password, &final, error, sizeof error);
        if (ok) {
            pg_msg_sasl_response(&c->out, final);
            crypto_wipe((void *) final.ptr, final.len);
        }
        scratch_end(scratch);
        if (!ok) end_session(c, error, NULL);
        return;
    }
    case 12:
        if (!c->scram_used || !pg_scram_verify(&c->scram, a.data, error, sizeof error)) {
            end_session(c, c->scram_used ? error : "SCRAM ended before it began", NULL);
            return;
        }
        return;
    default: {
        char why[160];
        snprintf(why, sizeof why,
                 "the server asks for an authentication method Wye does not support (%u: "
                 "Kerberos, GSSAPI and SSPI are not)",
                 a.code);
        end_session(c, why, NULL);
        return;
    }
    }
}

// --- messages --------------------------------------------------------------------------

static void on_parameter(PgConn *c, Str body) {
    Str name, value;
    if (!pg_decode_parameter(body, &name, &value)) {
        protocol_error(c, "a parameter message is malformed");
        return;
    }
    u32 slot = c->param_count;
    for (u32 i = 0; i < c->param_count; i++)
        if (str_eq(str_from_cstr(c->params[i].name), name)) slot = i;
    if (slot == ARRAY_LEN(c->params)) return; // enough of them
    if (slot == c->param_count) c->param_count++;
    snprintf(c->params[slot].name, sizeof c->params[slot].name, "%.*s", (int)MIN(name.len, 47),
             name.ptr);
    snprintf(c->params[slot].value, sizeof c->params[slot].value, "%.*s", (int)MIN(value.len, 159),
             value.ptr);
}

static void on_ready(PgConn *c, Str body) {
    char status;
    if (!pg_decode_ready(body, &status)) {
        protocol_error(c, "a ReadyForQuery message is malformed");
        return;
    }
    if (c->state == PG_STARTING) {
        if (!c->auth_ok) {
            protocol_error(c, "the session was declared ready before authentication");
            return;
        }
        c->state = PG_IDLE;
        PgEvent *e = push_event(c, PG_EV_CONNECTED, 0);
        e->text = str_dup(e->arena, pg_conn_parameter(c, "server_version"));
        start_next(c);
        return;
    }
    if (!c->has_cur) {
        c->state = PG_IDLE;
        start_next(c);
        return;
    }
    flush_page(c);
    if (c->finishing) {
        // The portal was let go: its result ends here, with the rows it gave.
        PgEvent *e = push_event(c, PG_EV_COMPLETE, c->cur.id);
        e->rows = c->result_rows;
        e->truncated = true;
        e->statement = c->statement;
        e->elapsed_ns = os_now_ns() - c->started_ns;
        e->text = str_dup(e->arena, c->closed_idle ? S("closed after 60 s") : S("closed"));
    }
    PgEvent *e = push_event(c, PG_EV_DONE, c->cur.id);
    e->elapsed_ns = os_now_ns() - c->started_ns;
    free_req(&c->cur);
    c->has_cur = false;
    c->state = PG_IDLE;
    start_next(c);
}

static void handle(PgConn *c, PgMsg m) {
    // Some messages may come at any time.
    switch (m.type) {
    case 'N': {
        PgNotice n;
        if (!pg_decode_notice(m.body, &n)) {
            protocol_error(c, "a notice is malformed");
            return;
        }
        PgEvent *e = push_event(c, PG_EV_NOTICE, c->has_cur ? c->cur.id : 0);
        copy_notice(e->arena, &e->notice, &n);
        e->has_notice = true;
        e->text = e->notice.message;
        return;
    }
    case 'S':
        on_parameter(c, m.body);
        return;
    case 'A': // LISTEN/NOTIFY: not shown yet
        return;
    case 'K': {
        u32 pid;
        Str secret;
        if (!pg_decode_backend_key(m.body, &pid, &secret)) {
            protocol_error(c, "the cancel key is malformed");
            return;
        }
        c->pid = pid;
        memcpy(c->secret, secret.ptr, secret.len);
        c->secret_len = secret.len;
        c->have_key = true;
        return;
    }
    case 'v': {
        u32 minor, unknown;
        if (!pg_decode_negotiate(m.body, &minor, &unknown))
            protocol_error(c, "a protocol negotiation is malformed");
        return;
    }
    default:
        break;
    }
    if (c->state == PG_STARTING) {
        switch (m.type) {
        case 'R':
            on_auth(c, m.body);
            return;
        case 'E': {
            PgNotice n;
            if (!pg_decode_notice(m.body, &n)) {
                protocol_error(c, "an error message is malformed");
                return;
            }
            char why[400];
            snprintf(why, sizeof why, "%.*s", (int)MIN(n.message.len, 380), n.message.ptr);
            end_session(c, why, &n);
            return;
        }
        case 'Z':
            on_ready(c, m.body);
            return;
        default:
            protocol_error(c, "an unexpected message during startup");
            return;
        }
    }
    if (c->copy_out && m.type != 'd' && m.type != 'c' && m.type != 'E') {
        protocol_error(c, "COPY data was interrupted");
        return;
    }
    switch (m.type) {
    case '1':
    case '2':
    case '3':
    case 't':
        return;
    case 'n': // no result to describe: an UPDATE, a CREATE...
        return;
    case 'T': {
        begin_result(c);
        if (!c->has_cur) {
            protocol_error(c, "a result came with no request");
            return;
        }
        PgEvent *e = push_event(c, PG_EV_COLUMNS, c->cur.id);
        if (!pg_decode_row_description(m.body, e->arena, &e->columns, &e->column_count)) {
            protocol_error(c, "a row description is malformed");
            return;
        }
        e->statement = c->statement;
        c->ncols = e->column_count;
        c->have_cols = true;
        return;
    }
    case 'D':
        on_row(c, m.body);
        return;
    case 's':
        flush_page(c);
        if (!c->has_cur) return;
        if (c->truncated || c->result_bytes >= result_cap(c)) {
            send_finish(c); // nothing more would be kept
            return;
        }
        push_event(c, PG_EV_SUSPENDED, c->cur.id);
        c->state = PG_PORTAL;
        c->last_fetch_ns = os_now_ns();
        start_next(c);
        return;
    case 'C': {
        Str tag;
        if (!pg_decode_command_complete(m.body, &tag)) {
            protocol_error(c, "a command tag is malformed");
            return;
        }
        on_complete(c, tag, false);
        return;
    }
    case 'I':
        on_complete(c, S(""), true);
        return;
    case 'E':
        c->copy_out = false;
        on_error(c, m.body);
        return;
    case 'Z':
        on_ready(c, m.body);
        return;
    case 'G': // COPY FROM STDIN: there is nothing to send
        pg_msg_copy_fail(&c->out, S("COPY FROM STDIN is not supported in Wye"));
        if (!c->synced) {
            pg_msg_sync(&c->out);
            c->synced = true;
        }
        return;
    case 'H':
        c->copy_out = true;
        return;
    case 'd':
        if (!c->copy_out) protocol_error(c, "COPY data out of place");
        return;
    case 'c':
        c->copy_out = false;
        return;
    default: {
        char what[64];
        snprintf(what, sizeof what, "an unexpected message '%c'", m.type);
        protocol_error(c, what);
        return;
    }
    }
}

void pg_conn_feed(PgConn *c, const void *data, usize len) {
    if (c->state == PG_FAILED || c->state == PG_CLOSED) return;
    pg_parser_feed(&c->parser, data, len);
    PgMsg m;
    int r;
    while (c->state != PG_FAILED && c->state != PG_CLOSED &&
           (r = pg_parser_next(&c->parser, &m)) != 0) {
        if (r < 0) {
            protocol_error(c, c->parser.error);
            return;
        }
        handle(c, m);
    }
}

// --- as db.c drives a session ----------------------------------------------------------

static void *session_open(const DbSessionOptions *o, char *password, usize password_len) {
    PgOptions po = {.user = o->user,
                    .database = o->database,
                    .application_name = o->application_name,
                    .read_only = o->read_only,
                    .encrypted = o->encrypted,
                    .max_result_bytes = o->max_result_bytes};
    return pg_conn_new(&po, password, password_len);
}
static void session_free(void *s) {
    pg_conn_free(s);
}
static void session_start(void *s) {
    pg_conn_start(s);
}
static void session_feed(void *s, const void *data, usize len) {
    pg_conn_feed(s, data, len);
}
static Str session_out(void *s) {
    return pg_conn_out(s);
}
static void session_sent(void *s, usize n) {
    pg_conn_sent(s, n);
}
static void session_eof(void *s, const char *why) {
    pg_conn_eof(s, why);
}
static PgState session_state(const void *s) {
    return pg_conn_state(s);
}
static bool session_next_event(void *s, PgEvent *out) {
    return pg_conn_next_event(s, out);
}
static void session_run(void *s, u64 id, const PgQuery *q) {
    pg_conn_run(s, id, q);
}
static void session_fetch(void *s, u64 id) {
    pg_conn_fetch(s, id);
}
static void session_finish(void *s, u64 id) {
    pg_conn_finish(s, id);
}
static void session_tick(void *s, u64 now_ns) {
    pg_conn_tick(s, now_ns);
}
static u64 session_deadline(const void *s) {
    return pg_conn_deadline(s);
}
static Str session_parameter(const void *s, const char *name) {
    return pg_conn_parameter(s, name);
}
static void session_terminate(void *s) {
    pg_conn_terminate(s);
}

const DbSessionOps k_pg_session = {
    .open = session_open,
    .free = session_free,
    .start = session_start,
    .feed = session_feed,
    .out = session_out,
    .sent = session_sent,
    .eof = session_eof,
    .state = session_state,
    .next_event = session_next_event,
    .run = session_run,
    .fetch = session_fetch,
    .finish = session_finish,
    .tick = session_tick,
    .deadline = session_deadline,
    .parameter = session_parameter,
    .terminate = session_terminate,
};
