// A PostgreSQL server with scripted answers, for the tests and `make smoke-db`.
//
//   fake_pg [--auth trust|password|md5|scram] [--password PW] [--tls DIR] [--port N]
//
// Listens on 127.0.0.1 (a free port unless --port), prints the port on stdout, and serves any
// number of connections at once, single-threaded. With --tls DIR it accepts SSLRequest with
// DIR/server.pem and DIR/server.key. It speaks the parts of protocol 3.0 Wye uses: startup,
// the four kinds of authentication, simple and extended queries with portals, Close, Flush,
// Sync, CancelRequest, Terminate. What it answers depends on the statement:
//
//   SELECT n FROM numbers      1200 rows, one column (paging)
//   SELECT pg_sleep(...)       nothing, until cancelled
//   SELEC ...                  a syntax error at position 1
//   ... missing_table ...      "relation does not exist", at the position of the name
//   ... 'notice' ...           a notice before the result
//   SELECT 'bye'               the connection is closed half way through the result
//   the catalog queries        a database "app" with a schema "public", a table "users"
//                              (3 columns, a primary key, an index), a view and a function
//   SELECT * FROM "public"."users" ...   the users, 1000 of them, with LIMIT and a WHERE
//                              "id > N" honoured
//   EXPLAIN (...) ...          a plan as JSON: a sort over a scan of orders, an index scan
//                              under a Limit when the statement has LIMIT, a ModifyTable for
//                              one that writes; with ANALYZE the nodes have times and rows
//   BEGIN, ROLLBACK, COMMIT    their tag; SELECT in_transaction says whether the last BEGIN
//                              of any connection is still open
//   UPDATE ... WHERE "id" = E'n'   "UPDATE 1": a changed cell of a grid, found by its key
//   DELETE ... WHERE "id" = E'n'   "DELETE 1": a row of a grid deleted, found by its key
//   INSERT ...                 "INSERT 0 n": rows added to a grid or imported, n of them
//   INSERT ... E'duplicate...  a unique violation, 23505
//   anything else              one row "1", or "UPDATE 0" for a statement that writes
//
// A user name with '#' in it ("me#app", as Warpgate takes them) gets a notice with a login
// link before AuthenticationOk.
#include "base/arena.h"
#include "base/array.h"
#include "db/pg_proto.h"
#include "db/sql.h"
#include "pg_server.h"
#include "platform/socket.h"
#include "platform/tls.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_CONNS 64

typedef struct Result {
    Array(char *) names;
    Array(char **) rows; // each row has names.len cells, NULL for SQL NULL
    char tag[64];
    bool error;                 // an error instead
    const char *code, *message; // of the error
    u32 position;               // of the error in the statement, from 1
    bool sleep;                 // until cancelled
    bool bye;                   // close half way
    bool notice;                // a notice first
    bool writes;                // no rows: a command tag only
} Result;

typedef struct Conn {
    int fd;
    Tls *tls;
    bool handshaking, started, authed, closing, skip_to_sync;
    ByteBuf in, out;
    u32 pid, secret;
    char user[128];
    ScramServer scram;
    int auth_step;
    u8 md5_salt[4];
    // The extended protocol's unnamed statement and portal.
    char *sql;
    Result result;
    bool have_result, described;
    usize at; // next row of the portal
    bool sleeping, sleeping_simple;
    bool resume; // cancelled: what came in meanwhile waits to be handled
} Conn;

static Conn *g_conns[MAX_CONNS];
static const char *g_auth = "trust";
static const char *g_password = "secret";
static char g_tls_dir[1024];
static u32 g_next_pid = 1000;

// --- results ---------------------------------------------------------------------------

static void result_free(Result *r) {
    for (usize i = 0; i < r->names.len; i++) free(r->names.items[i]);
    for (usize i = 0; i < r->rows.len; i++) {
        for (usize k = 0; k < r->names.len; k++) free(r->rows.items[i][k]);
        free(r->rows.items[i]);
    }
    array_free(&r->names);
    array_free(&r->rows);
    memset(r, 0, sizeof *r);
}

static void cols(Result *r, const char *const *names, u32 n) {
    for (u32 i = 0; i < n; i++) array_push(&r->names, strdup(names[i]));
}

static void row(Result *r, const char *const *cells) {
    char **copy = calloc(r->names.len ? r->names.len : 1, sizeof(char *));
    for (usize i = 0; i < r->names.len; i++) copy[i] = cells[i] ? strdup(cells[i]) : NULL;
    array_push(&r->rows, copy);
}

static bool has(const char *sql, const char *part) {
    return strstr(sql, part) != NULL;
}

// What EXPLAIN (FORMAT JSON) answers. A scan of orders reads the whole table and is far off
// its estimate; with a LIMIT the planner uses an index. With ANALYZE the nodes have run.
static const char *const k_plan_seq =
    "[{\"Plan\": {\"Node Type\": \"Sort\", \"Startup Cost\": 900.0, \"Total Cost\": 950.0,"
    " \"Plan Rows\": 50, \"Plan Width\": 40, \"Sort Key\": [\"total DESC\"]%s,"
    " \"Plans\": [{\"Node Type\": \"Seq Scan\", \"Parent Relationship\": \"Outer\","
    " \"Relation Name\": \"orders\", \"Schema\": \"public\", \"Alias\": \"orders\","
    " \"Startup Cost\": 0.0, \"Total Cost\": 800.0, \"Plan Rows\": 50, \"Plan Width\": 40,"
    " \"Filter\": \"(total > 10)\"%s}]}%s}]";
static const char *const k_plan_seq_sort =
    ", \"Sort Method\": \"external merge\", \"Sort Space Used\": 4096,"
    " \"Sort Space Type\": \"Disk\", \"Actual Startup Time\": 470.0,"
    " \"Actual Total Time\": 480.0, \"Actual Rows\": 5000, \"Actual Loops\": 1,"
    " \"Shared Hit Blocks\": 120, \"Shared Read Blocks\": 3000";
static const char *const k_plan_seq_scan =
    ", \"Actual Startup Time\": 0.1, \"Actual Total Time\": 400.0, \"Actual Rows\": 5000,"
    " \"Actual Loops\": 1, \"Rows Removed by Filter\": 95000,"
    " \"Shared Hit Blocks\": 120, \"Shared Read Blocks\": 3000";
static const char *const k_plan_index =
    "[{\"Plan\": {\"Node Type\": \"Limit\", \"Startup Cost\": 0.3, \"Total Cost\": 12.0,"
    " \"Plan Rows\": 10, \"Plan Width\": 40%s,"
    " \"Plans\": [{\"Node Type\": \"Index Scan\", \"Parent Relationship\": \"Outer\","
    " \"Scan Direction\": \"Backward\", \"Index Name\": \"orders_total_idx\","
    " \"Relation Name\": \"orders\", \"Schema\": \"public\", \"Alias\": \"orders\","
    " \"Startup Cost\": 0.3, \"Total Cost\": 400.0, \"Plan Rows\": 5000, \"Plan Width\": 40,"
    " \"Index Cond\": \"(total > 10)\"%s}]}%s}]";
static const char *const k_plan_index_limit =
    ", \"Actual Startup Time\": 0.05, \"Actual Total Time\": 0.4, \"Actual Rows\": 10,"
    " \"Actual Loops\": 1, \"Shared Hit Blocks\": 4, \"Shared Read Blocks\": 0";
static const char *const k_plan_index_scan =
    ", \"Actual Startup Time\": 0.04, \"Actual Total Time\": 0.3, \"Actual Rows\": 10,"
    " \"Actual Loops\": 1, \"Shared Hit Blocks\": 4, \"Shared Read Blocks\": 0";
// A statement that writes: its plan is the write over a scan.
static const char *const k_plan_write =
    "[{\"Plan\": {\"Node Type\": \"ModifyTable\", \"Operation\": \"Update\","
    " \"Relation Name\": \"users\", \"Alias\": \"users\", \"Total Cost\": 20.0,"
    " \"Plan Rows\": 0%s,"
    " \"Plans\": [{\"Node Type\": \"Seq Scan\", \"Relation Name\": \"users\","
    " \"Alias\": \"users\", \"Total Cost\": 20.0, \"Plan Rows\": 1000%s}]}%s}]";

// Whether a client is inside a BEGIN it has not ended: what a plan run must not leave.
static bool g_in_transaction;

static void make_plan(Result *r, const char *sql) {
    bool analyze = strstr(sql, "ANALYZE") != NULL;
    char json[4096];
    SqlInfo inner =
        sql_classify(SQL_POSTGRES, str_from_cstr(strstr(sql, ") ") ? strstr(sql, ") ") + 2 : sql));
    if (inner.kind == SQL_WRITE)
        snprintf(
            json, sizeof json, k_plan_write,
            analyze ? ", \"Actual Total Time\": 3.0, \"Actual Rows\": 0, \"Actual Loops\": 1" : "",
            analyze ? ", \"Actual Total Time\": 2.0, \"Actual Rows\": 1000, \"Actual Loops\": 1"
                    : "",
            analyze ? ", \"Planning Time\": 0.1, \"Execution Time\": 3.2" : "");
    else if (strstr(sql, "LIMIT"))
        snprintf(json, sizeof json, k_plan_index, analyze ? k_plan_index_limit : "",
                 analyze ? k_plan_index_scan : "",
                 analyze ? ", \"Planning Time\": 0.2, \"Execution Time\": 0.5" : "");
    else
        snprintf(json, sizeof json, k_plan_seq, analyze ? k_plan_seq_sort : "",
                 analyze ? k_plan_seq_scan : "",
                 analyze ? ", \"Planning Time\": 0.3, \"Execution Time\": 481.0" : "");
    const char *n[] = {"QUERY PLAN"};
    cols(r, n, 1);
    const char *a[] = {json};
    row(r, a);
    snprintf(r->tag, sizeof r->tag, "EXPLAIN");
}

static void make_result(Result *r, const char *sql, Str *params, u32 nparams) {
    memset(r, 0, sizeof *r);
    UNUSED(nparams);
    if (!strncmp(sql, "SELEC ", 6)) {
        *r = (Result){.error = true,
                      .code = "42601",
                      .message = "syntax error at or near \"SELEC\"",
                      .position = 1};
        return;
    }
    const char *missing = strstr(sql, "missing_table");
    if (missing) {
        *r = (Result){.error = true,
                      .code = "42P01",
                      .message = "relation \"missing_table\" does not exist",
                      .position = (u32)(missing - sql) + 1};
        return;
    }
    if (!strncmp(sql, "INSERT", 6) && has(sql, "E'duplicate")) {
        *r = (Result){.error = true,
                      .code = "23505",
                      .message = "duplicate key value violates unique constraint \"users_pkey\""};
        return;
    }
    if (has(sql, "pg_sleep")) {
        r->sleep = true;
        return;
    }
    if (!strncmp(sql, "EXPLAIN (", 9)) {
        make_plan(r, sql);
        return;
    }
    // Transaction control answers its own tag and no rows.
    if (!strcmp(sql, "BEGIN") || !strcmp(sql, "ROLLBACK") || !strcmp(sql, "COMMIT")) {
        g_in_transaction = !strcmp(sql, "BEGIN");
        r->writes = true;
        snprintf(r->tag, sizeof r->tag, "%s", sql);
        return;
    }
    if (has(sql, "in_transaction")) {
        const char *n[] = {"in_transaction"};
        cols(r, n, 1);
        const char *a[] = {g_in_transaction ? "t" : "f"};
        row(r, a);
        snprintf(r->tag, sizeof r->tag, "SELECT 1");
        return;
    }
    if (has(sql, "'bye'")) r->bye = true;
    if (has(sql, "'notice'")) r->notice = true;
    if (has(sql, "FROM numbers")) {
        const char *n[] = {"n"};
        cols(r, n, 1);
        for (int i = 1; i <= 1200; i++) {
            char v[16];
            snprintf(v, sizeof v, "%d", i);
            const char *c[] = {v};
            row(r, c);
        }
    } else if (has(sql, "FROM pg_database")) {
        const char *n[] = {"datname"};
        cols(r, n, 1);
        const char *a[] = {"app"}, *b[] = {"postgres"};
        row(r, a);
        row(r, b);
    } else if (has(sql, "FROM pg_namespace WHERE")) {
        const char *n[] = {"oid", "nspname"};
        cols(r, n, 2);
        const char *a[] = {"2200", "public"};
        row(r, a);
    } else if (has(sql, "FROM pg_class c WHERE c.relnamespace")) {
        const char *n[] = {"oid", "relname", "relkind", "reltuples", "obj_description"};
        cols(r, n, 5);
        const char *a[] = {"16384", "users", "r", "1000", "the people"};
        const char *b[] = {"16390", "active_users", "v", "-1", NULL};
        row(r, a);
        row(r, b);
    } else if (has(sql, "FROM pg_proc p")) {
        const char *n[] = {"oid", "proname", "args", "prokind"};
        cols(r, n, 4);
        const char *a[] = {"16400", "add_user", "name text", "f"};
        row(r, a);
    } else if (has(sql, "FROM pg_attribute a LEFT JOIN")) {
        const char *n[] = {"attnum", "attname", "type", "attnotnull", "default", "comment"};
        cols(r, n, 6);
        bool view = params && params[0].len && !strncmp(params[0].ptr, "16390", 5);
        const char *a[] = {"1", "id", "integer", "t", NULL, NULL};
        const char *b[] = {"2", "email", "text", "f", NULL, "where to write"};
        const char *c[] = {"3", "created_at", "timestamp with time zone", "t", "now()", NULL};
        row(r, a);
        row(r, b);
        if (!view) row(r, c);
    } else if (has(sql, "FROM pg_constraint")) {
        const char *n[] = {"conname", "contype", "def", "conkey", "confrelid"};
        cols(r, n, 5);
        const char *a[] = {"users_pkey", "p", "PRIMARY KEY (id)", "{1}", "-"};
        row(r, a);
    } else if (has(sql, "FROM pg_index x")) {
        const char *n[] = {"relname", "def", "indisunique", "indisprimary"};
        cols(r, n, 4);
        const char *a[] = {"users_email_idx",
                           "CREATE INDEX users_email_idx ON public.users USING btree (email)", "f",
                           "f"};
        const char *b[] = {"users_pkey",
                           "CREATE UNIQUE INDEX users_pkey ON public.users USING btree (id)", "t",
                           "t"};
        row(r, a);
        row(r, b);
    } else if (has(sql, "JOIN pg_namespace n ON")) {
        const char *n[] = {"nspname", "relname", "attname", "type"};
        cols(r, n, 4);
        const char *a[] = {"public", "users", "id", "integer"};
        const char *b[] = {"public", "users", "email", "text"};
        const char *c[] = {"public", "users", "created_at", "timestamp with time zone"};
        row(r, a);
        row(r, b);
        row(r, c);
    } else if (has(sql, "pg_get_viewdef")) {
        const char *n[] = {"pg_get_viewdef"};
        cols(r, n, 1);
        const char *a[] = {" SELECT users.id,\n    users.email\n   FROM users;"};
        row(r, a);
    } else if (has(sql, "pg_get_functiondef")) {
        const char *n[] = {"pg_get_functiondef"};
        cols(r, n, 1);
        const char *a[] = {"CREATE OR REPLACE FUNCTION public.add_user(name text)\n RETURNS void\n "
                           "LANGUAGE sql\nAS $function$ SELECT 1 $function$\n"};
        row(r, a);
    } else if (has(sql, "SELECT count(*) FROM \"public\".\"users\"")) {
        const char *n[] = {"count"};
        cols(r, n, 1);
        const char *a[] = {"1000"};
        row(r, a);
    } else if (has(sql, "FROM \"public\".\"users\"") && strncmp(sql, "DELETE", 6)) {
        const char *n[] = {"id", "email", "created_at"};
        cols(r, n, 3);
        // Keyset paging: rows after $1; a LIMIT is honoured.
        int after = 0, limit = 1000;
        if (params && params[0].len) {
            char v[32];
            snprintf(v, sizeof v, "%.*s", (int)MIN(params[0].len, 31), params[0].ptr);
            after = atoi(v);
        }
        const char *lim = strstr(sql, "LIMIT ");
        if (lim) limit = atoi(lim + 6);
        // The one filter it understands, as the WHERE field of a grid sends it.
        const char *where = strstr(sql, "WHERE");
        const char *gt = where ? strstr(where, "id > ") : NULL;
        if (gt) after = MAX(after, atoi(gt + 5));
        const char *offset = strstr(sql, "OFFSET ");
        if (offset) after += atoi(offset + 7);
        for (int i = after + 1; i <= 1000 && (int)r->rows.len < limit; i++) {
            char id[16], email[64];
            snprintf(id, sizeof id, "%d", i);
            snprintf(email, sizeof email, "user%d@example.com", i);
            const char *c[] = {id, i % 7 == 0 ? NULL : email, "2026-11-02 09:14:03+01"};
            row(r, c);
        }
    } else {
        SqlInfo info = sql_classify(SQL_POSTGRES, str_from_cstr(sql));
        if (info.kind == SQL_WRITE) {
            r->writes = true;
            bool by_key = (!strcmp(info.verb, "UPDATE") || !strcmp(info.verb, "DELETE")) &&
                          strstr(sql, "WHERE \"id\" = E'");
            if (!strcmp(info.verb, "INSERT")) {
                int rows = 1; // one more for each row after the first of a multi-row INSERT
                for (const char *p = strstr(sql, "),\n  ("); p; p = strstr(p + 1, "),\n  ("))
                    rows++;
                snprintf(r->tag, sizeof r->tag, "INSERT 0 %d", rows);
            } else
                snprintf(r->tag, sizeof r->tag, "%s %d", info.verb[0] ? info.verb : "UPDATE",
                         by_key);
            return;
        }
        const char *n[] = {"?column?"};
        cols(r, n, 1);
        const char *a[] = {"1"};
        row(r, a);
    }
    snprintf(r->tag, sizeof r->tag, "SELECT %zu", r->rows.len);
}

// --- output ----------------------------------------------------------------------------

static void send_columns(Conn *c, const Result *r) {
    be_columns(&c->out, (const char *const *)r->names.items, (u32)r->names.len);
}

static void send_row(Conn *c, const Result *r, usize i) {
    be_row(&c->out, (const char *const *)r->rows.items[i], (u32)r->names.len);
}

static void send_error(Conn *c, const char *severity, const char *code, const char *message,
                       u32 position) {
    be_notice(&c->out, 'E', severity, code, message, position);
}

static void conn_close(int slot) {
    Conn *c = g_conns[slot];
    if (!c) return;
    if (c->tls) tls_free(c->tls);
    close(c->fd);
    array_free(&c->in);
    array_free(&c->out);
    free(c->sql);
    result_free(&c->result);
    free(c);
    g_conns[slot] = NULL;
}

// --- statements ------------------------------------------------------------------------

// The simple protocol: each statement in turn, every row.
static void simple_query(Conn *c, const char *sql) {
    SqlRange ranges[32];
    u32 n = sql_split(SQL_POSTGRES, str_from_cstr(sql), ranges, 32);
    if (!n) be_empty(&c->out, 'I');
    for (u32 i = 0; i < n && i < 32; i++) {
        char *one = strndup(sql + ranges[i].start, ranges[i].end - ranges[i].start);
        Result r;
        make_result(&r, one, NULL, 0);
        free(one);
        if (r.sleep) {
            c->sleeping = true;
            c->sleeping_simple = true;
            result_free(&r);
            return; // the rest waits for a cancel
        }
        if (r.error) {
            send_error(c, "ERROR", r.code, r.message, ranges[i].start + r.position);
            result_free(&r);
            break;
        }
        if (r.notice) be_notice(&c->out, 'N', "NOTICE", "00000", "a notice from the server", 0);
        if (r.writes) {
            be_complete(&c->out, r.tag);
        } else {
            send_columns(c, &r);
            for (usize k = 0; k < r.rows.len; k++) send_row(c, &r, k);
            be_complete(&c->out, r.tag);
        }
        result_free(&r);
    }
    be_ready(&c->out, 'I');
}

static void execute(Conn *c, u32 max_rows, int slot) {
    if (!c->have_result) {
        be_empty(&c->out, 'I');
        return;
    }
    Result *r = &c->result;
    if (r->sleep) {
        c->sleeping = true;
        return;
    }
    if (r->error) {
        send_error(c, "ERROR", r->code, r->message, r->position);
        c->skip_to_sync = true;
        return;
    }
    if (r->notice && c->at == 0)
        be_notice(&c->out, 'N', "NOTICE", "00000", "a notice from the server", 0);
    if (r->writes) {
        be_complete(&c->out, r->tag);
        return;
    }
    usize sent = 0;
    while (c->at < r->rows.len && (!max_rows || sent < max_rows)) {
        send_row(c, r, c->at++);
        sent++;
        if (r->bye && c->at == 1) {
            c->closing = true; // the rest is never sent
            UNUSED(slot);
            return;
        }
    }
    if (c->at < r->rows.len)
        be_empty(&c->out, 's');
    else
        be_complete(&c->out, r->tag);
}

static u32 rd_u32(const u8 *p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static u16 rd_u16(const u8 *p) {
    return (u16)(p[0] << 8 | p[1]);
}

static void finish_auth(Conn *c) {
    c->authed = true;
    // A bastion such as Warpgate takes "user#target" and, before letting the session in,
    // sends the link where the login is approved as a notice.
    if (strchr(c->user, '#'))
        be_notice(&c->out, 'N', "NOTICE", "00000",
                  "approve this login at https://gate.example/login security key 4F2A", 0);
    be_auth(&c->out, 0, NULL, 0);
    be_param(&c->out, "server_version", "16.4 (fake)");
    be_param(&c->out, "server_encoding", "UTF8");
    be_param(&c->out, "client_encoding", "UTF8");
    be_param(&c->out, "TimeZone", "Europe/Rome");
    be_param(&c->out, "is_superuser", "off");
    be_key(&c->out, c->pid, c->secret);
    be_ready(&c->out, 'I');
}

static void wrong_password(Conn *c) {
    char msg[200];
    snprintf(msg, sizeof msg, "password authentication failed for user \"%s\"", c->user);
    send_error(c, "FATAL", "28P01", msg, 0);
    c->closing = true;
}

static void on_startup(Conn *c, const u8 *body, usize len) {
    // name, value pairs after the version.
    usize i = 4;
    while (i < len && body[i]) {
        const char *name = (const char *)body + i;
        i += strlen(name) + 1;
        if (i >= len) break;
        const char *value = (const char *)body + i;
        i += strlen(value) + 1;
        if (!strcmp(name, "user")) snprintf(c->user, sizeof c->user, "%s", value);
    }
    c->started = true;
    if (!strcmp(g_auth, "trust")) {
        finish_auth(c);
    } else if (!strcmp(g_auth, "password")) {
        be_auth(&c->out, 3, NULL, 0);
    } else if (!strcmp(g_auth, "md5")) {
        for (int k = 0; k < 4; k++) c->md5_salt[k] = (u8)(rand() & 0xff);
        be_auth(&c->out, 5, c->md5_salt, 4);
    } else {
        static const u8 salt[] = {0x41, 0x25, 0xc2, 0x47, 0xe4, 0x3a, 0xb1, 0xe9,
                                  0x3c, 0x6d, 0xff, 0x76, 0x09, 0x0e, 0x43, 0x8d};
        scram_server_init(&c->scram, g_password, salt, sizeof salt, 4096);
        be_auth(&c->out, 10, "SCRAM-SHA-256\0\0", 15);
    }
}

static void on_password(Conn *c, const u8 *body, usize len) {
    Str msg = {(const char *)body, len};
    if (!strcmp(g_auth, "password")) {
        if (len && body[len - 1] == 0 && !strcmp((const char *)body, g_password))
            finish_auth(c);
        else
            wrong_password(c);
        return;
    }
    if (!strcmp(g_auth, "md5")) {
        char expected[36];
        pg_md5_password(expected, str_from_cstr(c->user), str_from_cstr(g_password), c->md5_salt);
        if (len && body[len - 1] == 0 && !strcmp((const char *)body, expected))
            finish_auth(c);
        else
            wrong_password(c);
        return;
    }
    // SCRAM: the initial response, then the final one.
    char reply[512];
    if (c->auth_step == 0) {
        usize mech = strnlen(msg.ptr, msg.len);
        if (mech + 5 > len) {
            wrong_password(c);
            return;
        }
        u32 n = rd_u32(body + mech + 1);
        Str first = {msg.ptr + mech + 5, MIN(n, (u32)(len - mech - 5))};
        if (!scram_server_first(&c->scram, first, reply, sizeof reply)) {
            wrong_password(c);
            return;
        }
        be_auth(&c->out, 11, reply, strlen(reply));
        c->auth_step = 1;
        return;
    }
    if (!scram_server_final(&c->scram, msg, reply, sizeof reply)) {
        wrong_password(c);
        return;
    }
    be_auth(&c->out, 12, reply, strlen(reply));
    finish_auth(c);
}

static void on_cancel(u32 pid, u32 secret) {
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = g_conns[i];
        if (!c || c->pid != pid || c->secret != secret || !c->sleeping) continue;
        c->sleeping = false;
        send_error(c, "ERROR", "57014", "canceling statement due to user request", 0);
        if (c->sleeping_simple)
            be_ready(&c->out, 'I');
        else
            c->skip_to_sync = true;
        c->sleeping_simple = false;
        c->resume = true;
    }
}

// Handles the whole messages in c->in. False when the connection is to be closed now.
static bool process(Conn *c, int slot) {
    usize at = 0;
    bool keep = true;
    while (keep && !c->sleeping && !c->closing) { // a running statement holds back the rest
        u8 *p = c->in.items + at;
        usize have = c->in.len - at;
        if (!c->started) {
            if (have < 8) break;
            u32 len = rd_u32(p), code = rd_u32(p + 4);
            if (len < 8 || len > 10000) return false;
            if (have < len) break;
            at += len;
            if (code == 80877103) { // SSLRequest
                bool tls = g_tls_dir[0] != 0;
                u8 answer = tls ? 'S' : 'N';
                ssize_t n = send(c->fd, &answer, 1, 0);
                UNUSED(n);
                if (tls) {
                    char cert[1100], key[1100], err[256];
                    snprintf(cert, sizeof cert, "%s/server.pem", g_tls_dir);
                    snprintf(key, sizeof key, "%s/server.key", g_tls_dir);
                    c->tls = tls_server(c->fd, cert, key, err, sizeof err);
                    if (!c->tls) return false;
                    c->handshaking = true;
                    keep = false;
                }
                continue;
            }
            if (code == 80877102) { // CancelRequest
                if (len >= 16) on_cancel(rd_u32(p + 8), rd_u32(p + 12));
                return false;
            }
            if (code != 196608) return false;
            on_startup(c, p + 4, len - 4);
            continue;
        }
        if (have < 5) break;
        char type = (char)p[0];
        u32 len = rd_u32(p + 1);
        if (len < 4 || len > MB(16)) return false;
        if (have < (usize)len + 1) break;
        const u8 *body = p + 5;
        usize blen = len - 4;
        at += (usize)len + 1;
        if (!c->authed) {
            if (type != 'p') return false;
            on_password(c, body, blen);
            continue;
        }
        if (c->skip_to_sync && type != 'S') continue;
        switch (type) {
        case 'Q':
            simple_query(c, (const char *)body);
            break;
        case 'P': {
            free(c->sql);
            usize name = strnlen((const char *)body, blen) + 1;
            c->sql = strndup((const char *)body + name, blen > name ? blen - name : 0);
            be_empty(&c->out, '1');
            break;
        }
        case 'B': {
            // portal, statement, formats, then the parameters.
            usize i = strnlen((const char *)body, blen) + 1;
            i += strnlen((const char *)body + i, blen - i) + 1;
            u16 nf = rd_u16(body + i);
            i += 2 + 2u * nf;
            u16 np = rd_u16(body + i);
            i += 2;
            Str params[16] = {{0}};
            for (u16 k = 0; k < np && k < 16; k++) {
                u32 plen = rd_u32(body + i);
                i += 4;
                if (plen != 0xffffffffu) {
                    params[k] = (Str){(const char *)body + i, plen};
                    i += plen;
                }
            }
            result_free(&c->result);
            make_result(&c->result, c->sql ? c->sql : "", params, np);
            c->have_result = true;
            c->at = 0;
            be_empty(&c->out, '2');
            break;
        }
        case 'D':
            if (c->have_result && !c->result.error && !c->result.sleep && !c->result.writes)
                send_columns(c, &c->result);
            else
                be_empty(&c->out, 'n');
            break;
        case 'E': {
            usize name = strnlen((const char *)body, blen) + 1;
            u32 max_rows = name + 4 <= blen ? rd_u32(body + name) : 0;
            execute(c, max_rows, slot);
            break;
        }
        case 'C':
            result_free(&c->result);
            c->have_result = false;
            be_empty(&c->out, '3');
            break;
        case 'H':
            break;
        case 'S':
            c->skip_to_sync = false;
            be_ready(&c->out, 'I');
            break;
        case 'X':
            return false;
        default:
            send_error(c, "ERROR", "08P01", "unexpected message", 0);
            break;
        }
    }
    memmove(c->in.items, c->in.items + at, c->in.len - at);
    c->in.len -= at;
    return true;
}

// --- input and output ------------------------------------------------------------------

static bool flush(Conn *c) {
    while (c->out.len) {
        usize sent = 0;
        if (c->tls) {
            TlsStatus st = tls_write(c->tls, c->out.items, c->out.len, &sent);
            if (st == TLS_WANT_READ || st == TLS_WANT_WRITE) return true;
            if (st != TLS_OK) return false;
        } else {
            ssize_t n = send(c->fd, c->out.items, c->out.len, 0);
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) return true;
            if (n <= 0) return false;
            sent = (usize)n;
        }
        memmove(c->out.items, c->out.items + sent, c->out.len - sent);
        c->out.len -= sent;
    }
    return true;
}

static bool pump(Conn *c, int slot) {
    if (c->handshaking) {
        TlsStatus st = tls_handshake(c->tls);
        if (st == TLS_FAILED || st == TLS_CLOSED) return false;
        if (st != TLS_OK) return true;
        c->handshaking = false;
    }
    u8 buf[KB(64)];
    for (;;) {
        if (c->tls) {
            usize got = 0;
            TlsStatus st = tls_read(c->tls, buf, sizeof buf, &got);
            if (st == TLS_OK) {
                array_append(&c->in, buf, got);
                continue;
            }
            if (st == TLS_CLOSED || st == TLS_FAILED) return false;
            break;
        }
        ssize_t n = recv(c->fd, buf, sizeof buf, 0);
        if (n > 0) {
            array_append(&c->in, buf, (usize)n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) break;
        return false;
    }
    if (!process(c, slot)) return false;
    if (c->handshaking) return pump(c, slot); // TLS began in the middle
    return true;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    u16 port = 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--auth")) g_auth = argv[i + 1];
        if (!strcmp(argv[i], "--password")) g_password = argv[i + 1];
        if (!strcmp(argv[i], "--tls")) snprintf(g_tls_dir, sizeof g_tls_dir, "%s", argv[i + 1]);
        if (!strcmp(argv[i], "--port")) port = (u16)atoi(argv[i + 1]);
    }
    u16 bound = 0;
    int lfd = socket_listen("127.0.0.1", port, &bound);
    if (lfd < 0) {
        fprintf(stderr, "fake_pg: cannot listen: %s\n", strerror(errno));
        return 1;
    }
    printf("%u\n", (unsigned)bound);
    fflush(stdout);
    // Started by a test, stdin is a pipe whose end says the test is over. Started in the
    // background by `make smoke-db` it is /dev/null, and the Makefile ends it with a signal.
    struct stat in;
    bool watch_stdin = fstat(0, &in) == 0 && S_ISFIFO(in.st_mode);
    for (;;) {
        struct pollfd p[MAX_CONNS + 2];
        int slots[MAX_CONNS + 2];
        int n = 0;
        p[n] = (struct pollfd){lfd, POLLIN, 0};
        slots[n++] = -1;
        p[n] = (struct pollfd){watch_stdin ? 0 : -1, POLLIN, 0}; // the test ending closes it
        slots[n++] = -2;
        for (int i = 0; i < MAX_CONNS; i++) {
            if (!g_conns[i]) continue;
            p[n] = (struct pollfd){g_conns[i]->fd,
                                   (short)(POLLIN | (g_conns[i]->out.len ? POLLOUT : 0)), 0};
            slots[n++] = i;
        }
        bool resume = false;
        for (int i = 0; i < MAX_CONNS; i++) resume |= g_conns[i] && g_conns[i]->resume;
        if (poll(p, (nfds_t)n, resume ? 0 : 1000) < 0 && errno != EINTR) break;
        if (p[1].revents & (POLLIN | POLLHUP)) {
            char b[64];
            if (read(0, b, sizeof b) <= 0) break;
        }
        if (p[0].revents & POLLIN) {
            int fd;
            while ((fd = socket_accept(lfd)) >= 0) {
                int slot = -1;
                for (int i = 0; i < MAX_CONNS && slot < 0; i++)
                    if (!g_conns[i]) slot = i;
                if (slot < 0) {
                    close(fd);
                    continue;
                }
                Conn *c = calloc(1, sizeof *c);
                c->fd = fd;
                c->pid = g_next_pid++;
                c->secret = (u32)rand();
                g_conns[slot] = c;
            }
        }
        for (int k = 2; k < n; k++) {
            int slot = slots[k];
            Conn *c = g_conns[slot];
            if (!c) continue;
            bool ok = true;
            if (p[k].revents || c->resume || (c->tls && tls_pending(c->tls))) {
                c->resume = false;
                ok = pump(c, slot);
            }
            // A cancel may have given another connection something to say.
            for (int i = 0; i < MAX_CONNS; i++)
                if (g_conns[i] && g_conns[i]->out.len && !flush(g_conns[i])) conn_close(i);
            if (!g_conns[slot]) continue;
            if (!ok || (c->closing && !c->out.len)) conn_close(slot);
        }
    }
    for (int i = 0; i < MAX_CONNS; i++) conn_close(i);
    close(lfd);
    return 0;
}
