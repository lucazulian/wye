// Data sources against a real PostgreSQL, as far as a machine can take it:
// `make pg`. Not in CI: it needs initdb, pg_ctl and postgres on the PATH (Homebrew's
// postgresql@16 or later, or the PostgreSQL.app's bin folder).
//
//   pg_check DIR
//
// Makes a throwaway cluster in DIR (which must be empty or missing), with SCRAM-SHA-256 and
// TLS only, from a CA made on the spot, on a free port of 127.0.0.1, then:
//
//   1. connects as a data source of the settings would, the password coming from an
//      environment variable ("$NAME"), with sslmode verify-full on that CA; a wrong name fails;
//   2. creates 500 tables in one schema and a table of 1,000,000 rows;
//   3. reads the schema of 500 tables through the catalog, timing the main thread's share;
//   4. shows the first page of the big table as the grid asks for it (within 300 ms), then ten
//      more pages by key, and ten pages of a console's portal;
//   5. stops SELECT pg_sleep(30) within 1 s of the cancel, and uses the connection again;
//   6. reads the plans EXPLAIN writes: a scan of the big table with its filter, the same
//      table by its key lined up with it, an UPDATE measured and rolled back, and a failed
//      one that leaves no transaction open;
//   6b. sees a read-only source refuse an UPDATE;
//   7. sees a portal left alone closed after 60 s, its transaction with it (this waits 61 s);
//   8. finds the password in no process's command line and in nothing the server wrote.
//
// The password is made at random for the run and is not a secret: the cluster is stopped at
// the end, and its folder is the Makefile's to remove.
#include "base/arena.h"
#include "base/json.h"
#include "base/secret.h"
#include "db/catalog.h"
#include "db/db.h"
#include "db/plan.h"
#include "db/sources.h"
#include "db/sql.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/socket.h"
#include "platform/tls.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PASSWORD_ENV "WYE_PG_CHECK_PASSWORD"

static u32 g_failures;
static char g_dir[512];
static char g_password[33];

static void check(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fflush(stdout);
    if (!ok) g_failures++;
}

static f64 ms_since(u64 start) {
    return (f64)(os_now_ns() - start) / 1e6;
}

// Runs a program of PostgreSQL's to its end; its output is shown when it fails.
static bool run(const char *what, char **argv) {
    static char out[1 << 16];
    char err[2048] = "";
    usize len = 0;
    int code = process_capture(argv, out, sizeof out, &len, err, sizeof err, 120000);
    if (code != 0) {
        fprintf(stderr, "%s failed (%d): %.*s%s\n", what, code, (int)len, out, err);
        return false;
    }
    return true;
}

typedef struct Seen {
    char kinds[64];
    u64 rows; // received in pages
    char text[256];
    char code[8];
    u64 request;       // of the last event
    u64 first_rows_ns; // when the first page came
} Seen;

// Events until one of `until` (by letter), or the timeout. Pages handed to `on_page` if given.
static Seen wait_events(DbConn *c, const char *until, u32 timeout_ms,
                        void (*on_page)(void *user, const PgEvent *e), void *user) {
    static const char k_letters[] = "cPFLTRSKNED";
    Seen s = {0};
    usize n = 0;
    u64 end = os_now_ns() + (u64)timeout_ms * 1000000ull;
    while (os_now_ns() < end) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        char letter = k_letters[e.kind];
        if (n + 1 < sizeof s.kinds) s.kinds[n++] = letter;
        s.request = e.request;
        if (e.kind == PG_EV_ROWS) {
            if (!s.first_rows_ns) s.first_rows_ns = os_now_ns();
            s.rows += e.page->rows;
            if (on_page) on_page(user, &e);
        } else if (on_page && (e.kind == PG_EV_COMPLETE || e.kind == PG_EV_ERROR)) {
            on_page(user, &e);
        }
        if (e.text.len) snprintf(s.text, sizeof s.text, "%.*s", STR_ARG(e.text));
        if (e.has_notice && e.notice.code.len) {
            snprintf(s.code, sizeof s.code, "%.*s", STR_ARG(e.notice.code));
            if (e.notice.message.len)
                snprintf(s.text, sizeof s.text, "%.*s", STR_ARG(e.notice.message));
        }
        pg_event_free(&e);
        if (strchr(until, letter)) break;
    }
    s.kinds[n] = 0;
    return s;
}

static u64 run_sql(DbConn *c, const char *sql, u32 page_rows, bool simple) {
    PgQuery q = {.sql = str_from_cstr(sql), .page_rows = page_rows, .simple = simple};
    return db_run(c, &q);
}

// A data source as the settings would name it, and a connection to it with its password.
static DbConn *connect_source(const char *name, bool read_only, const char *tls_host,
                              const char *application, u16 port, Seen *seen) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text = str_fmt(scratch.arena,
                       "{ \"%s\": { \"host\": \"127.0.0.1\", \"port\": %u, \"database\": "
                       "\"postgres\", \"user\": \"wye\", \"password\": \"$" PASSWORD_ENV "\", "
                       "\"sslmode\": \"verify-full\", \"sslrootcert\": \"%s/ca.pem\", "
                       "\"read_only\": %s } }",
                       name, port, g_dir, read_only ? "true" : "false");
    Str error = {0};
    JsonValue *v = json_parse(scratch.arena, text, &error);
    DataSources sources = {0};
    sources_load(&sources, v, false);
    DbConn *c = NULL;
    if (sources.len == 1 && !sources.items[0].error[0]) {
        char secret[256], why[256];
        if (sources_resolve(&sources.items[0], secret, sizeof secret, why, sizeof why) ==
            SECRET_FOUND) {
            DbConnect o = sources_connect_options(&sources.items[0]);
            o.tls_host = tls_host;
            o.application_name = application;
            c = db_open(&o, secret, NULL, NULL);
        }
        crypto_wipe(secret, sizeof secret);
    }
    array_free(&sources);
    scratch_end(scratch);
    if (c) *seen = wait_events(c, "cF", 10000, NULL, NULL);
    return c;
}

// --- the catalog, fed as the panel feeds it ----------------------------------------------

typedef struct Feed {
    Catalog *cat;
    CatNode *node;
    CatQuery q;
    u64 main_ns; // time spent in the catalog, as the main thread would
} Feed;

static void feed_page(void *user, const PgEvent *e) {
    Feed *f = user;
    u64 t = os_now_ns();
    if (e->kind == PG_EV_ROWS) catalog_rows(f->cat, f->node, f->q, e->page);
    f->main_ns += os_now_ns() - t;
}

static bool load(DbConn *c, Catalog *cat, CatNode *n, u64 *main_ns) {
    CatQuery qs[3];
    u32 count = catalog_loads(n, qs);
    for (u32 i = 0; i < count; i++) {
        ArenaMark scratch = scratch_begin(NULL);
        PgQuery q;
        catalog_query(cat, n, qs[i], scratch.arena, &q);
        db_run(c, &q);
        Feed f = {cat, n, qs[i], 0};
        u64 t = os_now_ns();
        catalog_begin(cat, n, qs[i]);
        f.main_ns += os_now_ns() - t;
        Seen s = wait_events(c, "D", 20000, feed_page, &f);
        t = os_now_ns();
        catalog_end(cat, n, qs[i], strchr(s.kinds, 'E') ? s.text : NULL);
        f.main_ns += os_now_ns() - t;
        if (main_ns) *main_ns += f.main_ns;
        scratch_end(scratch);
        if (strchr(s.kinds, 'E')) {
            fprintf(stderr, "catalog query %d: %s\n", qs[i], s.text);
            return false;
        }
    }
    return true;
}

static CatNode *child(CatNode *n, CatKind kind, const char *name) {
    for (usize i = 0; n && i < n->children.len; i++) {
        CatNode *k = n->children.items[i];
        if (k->kind == kind && (!name || !strcmp(k->name, name))) return k;
    }
    return NULL;
}

static CatNode *group(CatNode *schema, CatGroup g) {
    for (usize i = 0; schema && i < schema->children.len; i++) {
        CatNode *k = schema->children.items[i];
        if (k->kind == CAT_GROUP && k->group == g) return k;
    }
    return NULL;
}

// --- the checks --------------------------------------------------------------------------

static bool start_cluster(u16 *port) {
    char data[600], pwfile[600], conf[600], hba[600], log[600];
    snprintf(data, sizeof data, "%s/data", g_dir);
    snprintf(pwfile, sizeof pwfile, "%s/pwfile", g_dir);
    snprintf(conf, sizeof conf, "%s/data/postgresql.conf", g_dir);
    snprintf(hba, sizeof hba, "%s/data/pg_hba.conf", g_dir);
    snprintf(log, sizeof log, "%s/server.log", g_dir);
    // initdb reads the password from a file; it lives only as long as initdb runs.
    if (!os_write_file(pwfile, str_from_cstr(g_password))) return false;
    chmod(pwfile, 0600);
    char *init[] = {"initdb",
                    "-D",
                    data,
                    "-U",
                    "wye",
                    "-E",
                    "UTF8",
                    "--auth-local=trust",
                    "--auth-host=scram-sha-256",
                    "--pwfile",
                    pwfile,
                    "--no-instructions",
                    NULL};
    bool ok = run("initdb", init);
    os_write_file(pwfile, S("")); // emptied, then gone
    unlink(pwfile);
    if (!ok) return false;
    char error[256];
    if (!tls_make_test_certs(g_dir, error, sizeof error)) {
        fprintf(stderr, "certificates: %s\n", error);
        return false;
    }
    char key[600];
    snprintf(key, sizeof key, "%s/server.key", g_dir);
    chmod(key, 0600);
    u16 free_port = 0;
    int fd = socket_listen("127.0.0.1", 0, &free_port);
    if (fd < 0) return false;
    close(fd);
    *port = free_port;
    ArenaMark scratch = scratch_begin(NULL);
    Str old;
    if (!os_read_file(scratch.arena, conf, &old)) return false;
    Str settings = str_fmt(scratch.arena,
                           "%.*s\n# pg_check\nport = %u\nlisten_addresses = '127.0.0.1'\n"
                           "unix_socket_directories = '%s'\nssl = on\n"
                           "ssl_cert_file = '%s/server.pem'\nssl_key_file = '%s/server.key'\n"
                           "password_encryption = 'scram-sha-256'\nfsync = off\n",
                           STR_ARG(old), free_port, g_dir, g_dir, g_dir);
    ok = os_write_file(conf, settings) &&
         os_write_file(hba, S("local all all trust\nhostssl all all 127.0.0.1/32 "
                              "scram-sha-256\n"));
    scratch_end(scratch);
    if (!ok) return false;
    char *start[] = {"pg_ctl", "-D", data, "-l", log, "-w", "-t", "60", "start", NULL};
    return run("pg_ctl start", start);
}

static void stop_cluster(void) {
    char data[600];
    snprintf(data, sizeof data, "%s/data", g_dir);
    char *stop[] = {"pg_ctl", "-D", data, "-m", "fast", "-w", "stop", NULL};
    run("pg_ctl stop", stop);
}

static void check_setup(DbConn *c) {
    printf("     creating 500 tables and a table of 1,000,000 rows...\n");
    fflush(stdout);
    run_sql(c,
            "CREATE SCHEMA many;"
            "DO $$ BEGIN FOR i IN 1..500 LOOP EXECUTE format('CREATE TABLE many.t%s (id int "
            "PRIMARY KEY, name text NOT NULL, created timestamptz DEFAULT now())', i); END LOOP; "
            "END $$;"
            "CREATE TABLE public.big AS SELECT g AS id, md5(g::text) AS v, "
            "now() - g * interval '1 second' AS t FROM generate_series(1, 1000000) g;"
            "ALTER TABLE public.big ADD PRIMARY KEY (id);"
            "ANALYZE public.big;",
            0, true);
    Seen s = wait_events(c, "D", 120000, NULL, NULL);
    check(!strchr(s.kinds, 'E') && strchr(s.kinds, 'D'), "the sample schema is created");
    if (strchr(s.kinds, 'E')) fprintf(stderr, "     %s\n", s.text);
}

static void check_catalog(DbConn *c) {
    Catalog cat;
    catalog_init(&cat, "check", "postgres");
    u64 main_ns = 0, start = os_now_ns();
    bool ok = load(c, &cat, cat.root, NULL);
    CatNode *db = child(cat.root, CAT_DATABASE, "postgres");
    ok = ok && db && load(c, &cat, db, NULL);
    CatNode *schema = child(db, CAT_SCHEMA, "many");
    ok = ok && schema && load(c, &cat, schema, &main_ns);
    CatNode *tables = group(schema, GROUP_TABLES);
    usize n = tables ? tables->children.len : 0;
    char what[200];
    snprintf(what, sizeof what,
             "the schema of 500 tables opens: %zu tables, %.1f ms in all, "
             "%.2f ms of it on the main thread (at most 8)",
             n, ms_since(start), (f64)main_ns / 1e6);
    check(ok && n == 500 && main_ns < 8000000, what);
    // A table of it opens with its columns and its key.
    CatNode *t1 = tables ? child(tables, CAT_TABLE, "t1") : NULL;
    ok = t1 && load(c, &cat, t1, NULL);
    CatNode *id = t1 ? child(t1, CAT_COLUMN, "id") : NULL;
    check(ok && id && id->primary, "a table's columns and primary key load");
    catalog_free(&cat);
}

typedef struct LastKey {
    char key[32];
} LastKey;

static void keep_last_key(void *user, const PgEvent *e) {
    LastKey *k = user;
    if (e->kind != PG_EV_ROWS || !e->page->rows) return;
    const PgPage *p = e->page;
    Str v = p->cells[(usize)(p->rows - 1) * p->cols];
    snprintf(k->key, sizeof k->key, "%.*s", STR_ARG(v));
}

static void check_paging(DbConn *c) {
    // The grid's first page: in key order.
    static const char *const keys[] = {"id"};
    ArenaMark scratch = scratch_begin(NULL);
    TablePage page = {
        .schema = "public", .table = "big", .key_columns = keys, .key_count = 1, .limit = 500};
    PgQuery q;
    catalog_table_query(&page, scratch.arena, &q);
    u64 start = os_now_ns();
    db_run(c, &q);
    LastKey last = {0};
    Seen s = wait_events(c, "D", 10000, keep_last_key, &last);
    f64 first = s.first_rows_ns ? (f64)(s.first_rows_ns - start) / 1e6 : -1;
    char what[200];
    snprintf(what, sizeof what,
             "the first page of 1,000,000 rows: %llu rows in %.1f ms (at "
             "most 300)",
             (unsigned long long)s.rows, first);
    check(s.rows == 500 && first >= 0 && first < 300, what);
    // Ten more, each after the last key of the one before.
    f64 worst = 0;
    u64 rows = 0;
    bool ordered = true;
    for (int i = 0; i < 10; i++) {
        Str after = str_from_cstr(last.key);
        char expect[32];
        snprintf(expect, sizeof expect, "%d", (i + 2) * 500);
        TablePage next = page;
        next.after = &after;
        catalog_table_query(&next, scratch.arena, &q);
        u64 t = os_now_ns();
        db_run(c, &q);
        Seen p = wait_events(c, "D", 10000, keep_last_key, &last);
        worst = MAX(worst, ms_since(t));
        rows += p.rows;
        ordered &= !strcmp(last.key, expect);
    }
    snprintf(what, sizeof what, "ten more pages by key: %llu rows, the slowest in %.1f ms",
             (unsigned long long)rows, worst);
    check(rows == 5000 && ordered && worst < 100, what);
    // A console's portal: a page at a time.
    start = os_now_ns();
    u64 id = run_sql(c, "SELECT * FROM public.big", 500, false);
    s = wait_events(c, "S", 10000, NULL, NULL);
    first = s.first_rows_ns ? (f64)(s.first_rows_ns - start) / 1e6 : -1;
    rows = s.rows;
    worst = 0;
    for (int i = 0; i < 10; i++) {
        u64 t = os_now_ns();
        db_fetch(c, id);
        Seen p = wait_events(c, "S", 10000, NULL, NULL);
        worst = MAX(worst, ms_since(t));
        rows += p.rows;
    }
    db_finish(c, id);
    Seen end = wait_events(c, "D", 10000, NULL, NULL);
    snprintf(what, sizeof what,
             "a console's portal: first page in %.1f ms, ten fetches, the "
             "slowest in %.1f ms",
             first, worst);
    check(rows == 5500 && first < 300 && worst < 100 && strchr(end.kinds, 'D'), what);
    scratch_end(scratch);
}

static void check_cancel(DbConn *c) {
    run_sql(c, "SELECT pg_sleep(30)", 0, false);
    os_sleep_ms(300);
    u64 start = os_now_ns();
    db_cancel(c);
    Seen s = wait_events(c, "D", 5000, NULL, NULL);
    f64 took = ms_since(start);
    char what[200];
    snprintf(what, sizeof what, "SELECT pg_sleep(30) stops %.0f ms after Stop (at most 1000)",
             took);
    check(!strcmp(s.code, "57014") && took < 1000, what);
    run_sql(c, "SELECT 1", 0, false);
    s = wait_events(c, "DL", 5000, NULL, NULL);
    check(s.rows == 1 && strchr(s.kinds, 'D'), "the connection is usable after the cancel");
}

// The first column of every row a statement answers, joined by newlines; `failed` when the
// server refused it.
static Str query_text(DbConn *c, Str sql, bool simple, Arena *arena, bool *failed) {
    PgQuery q = {.sql = sql, .simple = simple};
    db_run(c, &q);
    Str text = S("");
    *failed = false;
    for (u64 end = os_now_ns() + 30000000000ull; os_now_ns() < end;) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        for (u32 r = 0; e.kind == PG_EV_ROWS && r < e.page->rows; r++)
            text = text.len ? str_fmt(arena, "%.*s\n%.*s", STR_ARG(text),
                                      STR_ARG(e.page->cells[(usize)r * e.page->cols]))
                            : str_dup(arena, e.page->cells[(usize)r * e.page->cols]);
        if (e.kind == PG_EV_ERROR) *failed = true;
        bool done = e.kind == PG_EV_DONE || e.kind == PG_EV_LOST;
        pg_event_free(&e);
        if (done) break;
    }
    return text;
}

static bool explain(DbConn *c, const char *statement, bool rollback, Arena *arena, Plan *plan,
                    bool *failed) {
    Str sql;
    const char *why = NULL;
    if (!plan_explain_sql(arena, str_from_cstr(statement), true, rollback, &sql, &why))
        return false;
    Str json = query_text(c, sql, rollback, arena, failed);
    Str error = S("");
    return !*failed && plan_parse(arena, json, plan, &error);
}

static u32 node_on(const Plan *plan, const char *relation) {
    for (u32 i = 0; i < plan->count; i++)
        if (str_eq(plan->nodes[i].relation, str_from_cstr(relation))) return i;
    return PLAN_NONE;
}

static void check_plans(DbConn *c) {
    Arena *arena = arena_new(KB(64));
    Plan scan, by_key, write;
    bool failed;
    bool ok = explain(c, "SELECT * FROM public.big WHERE v = 'no such value'", false, arena, &scan,
                      &failed);
    check(ok && scan.analyzed && scan.buffers && scan.execution_ms > 0,
          "EXPLAIN ANALYZE of a scan of the big table is read as a plan, with times and buffers");
    u32 big = ok ? node_on(&scan, "big") : PLAN_NONE;
    check(big != PLAN_NONE && (scan.nodes[big].flags & PLAN_FILTER),
          "its scan is marked: the filter removed every row it read");
    if (ok) printf("%s", str_cstr(arena, plan_text(arena, &scan, NULL, NULL)));
    bool ok2 = explain(c, "SELECT * FROM public.big WHERE id = 5", false, arena, &by_key, &failed);
    u32 keyed = ok2 ? node_on(&by_key, "big") : PLAN_NONE;
    check(keyed != PLAN_NONE && by_key.nodes[keyed].index.len > 0,
          "the same table by its key is read through the index");
    if (ok && ok2 && big != PLAN_NONE && keyed != PLAN_NONE) {
        PlanDiff d;
        plan_compare(arena, &scan, &by_key, &d);
        check(d.before_of[keyed] == big && d.changed >= 1 &&
                  by_key.execution_ms < scan.execution_ms,
              "the two plans line up on the table: one node that changed, and less time");
        printf("%s", str_cstr(arena, plan_text(arena, &by_key, &scan, &d)));
    }
    // A statement that writes is measured inside a transaction that is rolled back.
    Str before = query_text(c, S("SELECT v FROM public.big WHERE id = 1"), false, arena, &failed);
    bool ok3 = explain(c, "UPDATE public.big SET v = 'changed by explain' WHERE id = 1", true,
                       arena, &write, &failed);
    check(ok3 && str_eq(write.nodes[0].type, S("ModifyTable")) && write.analyzed,
          "EXPLAIN ANALYZE of an UPDATE inside BEGIN and ROLLBACK is read as a plan");
    Str after = query_text(c, S("SELECT v FROM public.big WHERE id = 1"), false, arena, &failed);
    check(before.len && str_eq(before, after), "and the row is as it was");
    // One that fails stops before the ROLLBACK: the one sent after it ends the transaction.
    Plan none;
    check(!explain(c, "UPDATE public.no_such_table SET v = 1", true, arena, &none, &failed) &&
              failed,
          "an UPDATE of a missing table fails inside its transaction");
    query_text(c, S("ROLLBACK"), false, arena, &failed);
    Str one = query_text(c, S("SELECT 1"), false, arena, &failed);
    check(!failed && str_eq(one, S("1")), "and after ROLLBACK the connection runs statements");
    arena_free(arena);
}

static void check_read_only(u16 port) {
    Seen seen;
    DbConn *c = connect_source("reader", true, NULL, "pg_check reader", port, &seen);
    check(c && strchr(seen.kinds, 'c'), "a read-only source connects");
    if (!c) return;
    const char *sql = "UPDATE public.big SET v = v WHERE id = 1";
    check(sql_classify(SQL_POSTGRES, str_from_cstr(sql)).kind == SQL_WRITE,
          "the UPDATE is a write to the console's rules, which refuse it before sending");
    run_sql(c, sql, 0, false);
    Seen s = wait_events(c, "D", 5000, NULL, NULL);
    check(!strcmp(s.code, "25006"), "and the server refuses it too (25006, read-only "
                                    "transaction)");
    db_close(c);
}

static Str activity(DbConn *c, Arena *arena) {
    run_sql(c,
            "SELECT CASE WHEN xact_start IS NULL THEN 'no transaction' ELSE 'a transaction' "
            "END || ', ' || coalesce(state, '') FROM pg_stat_activity WHERE application_name = "
            "'pg_check portal'",
            0, false);
    Str state = S("");
    for (u64 end = os_now_ns() + 5000000000ull; os_now_ns() < end;) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        if (e.kind == PG_EV_ROWS && e.page->rows) state = str_dup(arena, e.page->cells[0]);
        bool done = e.kind == PG_EV_DONE || e.kind == PG_EV_LOST;
        pg_event_free(&e);
        if (done) break;
    }
    return state;
}

static void check_idle_portal(DbConn *watcher, u16 port) {
    Seen seen;
    DbConn *c = connect_source("portal", true, NULL, "pg_check portal", port, &seen);
    if (!c) {
        check(false, "a second connection for the portal");
        return;
    }
    run_sql(c, "SELECT * FROM public.big", 500, false);
    wait_events(c, "S", 10000, NULL, NULL);
    ArenaMark scratch = scratch_begin(NULL);
    Str before = activity(watcher, scratch.arena);
    char what[200];
    snprintf(what, sizeof what, "a portal holds a transaction open while it waits (\"%.*s\")",
             STR_ARG(before));
    check(str_find(before, S("a transaction")) == 0, what);
    printf("     waiting 61 s for the portal to be closed...\n");
    fflush(stdout);
    u64 end = os_now_ns() + 61000000000ull;
    Seen closed = {0};
    while (os_now_ns() < end && !strchr(closed.kinds, 'D')) {
        Seen s = wait_events(c, "D", 1000, NULL, NULL);
        snprintf(closed.kinds + strlen(closed.kinds), sizeof closed.kinds - strlen(closed.kinds),
                 "%s", s.kinds);
        if (s.text[0]) snprintf(closed.text, sizeof closed.text, "%s", s.text);
    }
    Str after = activity(watcher, scratch.arena);
    snprintf(what, sizeof what,
             "after 60 s without a fetch the portal is closed (\"%s\") and "
             "the session is \"%.*s\"",
             closed.text, STR_ARG(after));
    check(strchr(closed.kinds, 'D') && str_eq(after, S("no transaction, idle")), what);
    scratch_end(scratch);
    db_close(c);
}

static bool contains(Str haystack, const char *needle) {
    return str_find(haystack, str_from_cstr(needle)) != STR_NPOS;
}

static void check_no_trace(void) {
    static char out[1 << 20];
    char err[256];
    usize len = 0;
    char *ps[] = {"ps", "-ax", "-o", "command", NULL};
    int code = process_capture(ps, out, sizeof out, &len, err, sizeof err, 10000);
    check(code == 0 && !contains((Str){out, len}, g_password),
          "the password is in no process's command line");
    crypto_wipe(out, len);
    ArenaMark scratch = scratch_begin(NULL);
    char log[600];
    snprintf(log, sizeof log, "%s/server.log", g_dir);
    Str text = {0};
    bool read = os_read_file(scratch.arena, log, &text);
    check(read && !contains(text, g_password), "the password is not in the server's log");
    char pwfile[600];
    snprintf(pwfile, sizeof pwfile, "%s/pwfile", g_dir);
    check(access(pwfile, F_OK) != 0, "initdb's password file is gone");
    scratch_end(scratch);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: pg_check DIR\n");
        return 2;
    }
    snprintf(g_dir, sizeof g_dir, "%s", argv[1]);
    os_make_dir(g_dir);
    u8 random[16];
    os_random(random, sizeof random);
    for (int i = 0; i < 16; i++) snprintf(g_password + 2 * i, 3, "%02x", random[i]);
    u16 port = 0;
    if (!start_cluster(&port)) {
        fprintf(stderr, "pg_check: the cluster did not start (are initdb and pg_ctl on the "
                        "PATH?)\n");
        return 1;
    }
    // Only now: the server, started above, does not inherit it.
    setenv(PASSWORD_ENV, g_password, 1);
    Seen seen;
    DbConn *c = connect_source("check", false, NULL, "pg_check", port, &seen);
    char what[300];
    snprintf(what, sizeof what, "SCRAM-SHA-256 over TLS verify-full, the password from $%s: %s",
             PASSWORD_ENV, seen.text);
    check(c && strchr(seen.kinds, 'c'), what);
    Seen wrong;
    DbConn *w = connect_source("wrong-name", false, "db.example.com", "pg_check", port, &wrong);
    check(w && strchr(wrong.kinds, 'F'), "verify-full refuses a certificate for another name");
    if (w) db_close(w);
    if (c && strchr(seen.kinds, 'c')) {
        check_setup(c);
        check_catalog(c);
        check_paging(c);
        check_cancel(c);
        check_plans(c);
        check_read_only(port);
        check_idle_portal(c, port);
        check_no_trace();
    }
    if (c) db_close(c);
    db_wait_all(3000);
    stop_cluster();
    unsetenv(PASSWORD_ENV);
    crypto_wipe(g_password, sizeof g_password);
    printf("%s\n", g_failures ? "pg_check: failed" : "pg_check: ok");
    return g_failures ? 1 : 0;
}
