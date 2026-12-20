// SQLite data sources against the real sqlite3 program: `make sqlite`. Not in CI's tests,
// which use tests/fake_sqlite3.c: it needs sqlite3 3.37 or later (for -safe) on the PATH.
//
//   sqlite_check DIR
//
// Makes a database in DIR (which must exist), then:
//
//   1. connects as a data source would and creates two tables, a view, an index and rows;
//   2. reads the whole tree through the catalog queries of src/db/catalog.c, and checks what
//      each node holds: the database, the schema "main", the tables and the view, columns with
//      their types and NOT NULL, the primary key marked, a foreign key, the indexes;
//   3. asks for completion's columns and the DDL of a table;
//   4. reads pages of a table as the grid does: the first, then by key, then by OFFSET;
//   5. reads values of every kind back: NULL, integers, reals in their shortest form (as
//      precise as the program writes them: its 17th digit can be off), text with newlines and
//      quotes, blobs;
//   6. rolls back an atomic script that fails half way;
//   7. stops a long statement when cancelled (the program ends with it);
//   8. opens the file read-only and sees a write refused, and safe mode refuse ATTACH.
#include "base/arena.h"
#include "db/catalog.h"
#include "db/db.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define EXPECT(cond, ...)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            g_failures++;                                                                          \
            fprintf(stderr, "sqlite_check:%d: ", __LINE__);                                        \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fprintf(stderr, "\n");                                                                 \
        }                                                                                          \
    } while (0)

// What one request gave: its events in letters, its rows, the first cells, the last text.
typedef struct Got {
    char kinds[64];
    u64 rows;
    char text[512];
    char cells[16][128];
    bool nulls[16];
    u32 cols;
} Got;

static Got wait_for(DbConn *c, const char *until, Catalog *cat, CatNode *n, CatQuery q) {
    static const char k_letters[] = "cPFLTRSKNED";
    Got g = {0};
    usize k = 0;
    u64 end = os_now_ns() + 30000000000ull;
    while (os_now_ns() < end) {
        PgEvent e;
        if (!db_poll(c, &e)) {
            os_sleep_ms(1);
            continue;
        }
        char letter = k_letters[e.kind];
        if (k + 1 < sizeof g.kinds) g.kinds[k++] = letter;
        if (e.text.len) snprintf(g.text, sizeof g.text, "%.*s", STR_ARG(e.text));
        if (cat && e.kind == PG_EV_COLUMNS) catalog_begin(cat, n, q);
        if (e.kind == PG_EV_ROWS) {
            if (cat) catalog_rows(cat, n, q, e.page);
            if (!g.rows) {
                g.cols = e.page->cols;
                for (u32 i = 0; i < e.page->cols && i < 16; i++) {
                    g.nulls[i] = e.page->nulls[i];
                    snprintf(g.cells[i], sizeof g.cells[i], "%.*s", STR_ARG(e.page->cells[i]));
                }
            }
            g.rows += e.page->rows;
        }
        if (cat && e.kind == PG_EV_ERROR) fprintf(stderr, "  %.*s\n", STR_ARG(e.text));
        pg_event_free(&e);
        if (strchr(until, letter)) break;
    }
    g.kinds[k] = 0;
    if (cat && strchr(g.kinds, 'D')) catalog_end(cat, n, q, strchr(g.kinds, 'E') ? "failed" : NULL);
    return g;
}

static Got run(DbConn *c, const char *sql) {
    db_run(c, &(PgQuery){.sql = str_from_cstr(sql)});
    return wait_for(c, "D", NULL, NULL, 0);
}

static void load(DbConn *c, Catalog *cat, CatNode *n) {
    CatQuery qs[3];
    u32 count = catalog_loads(n, qs);
    for (u32 i = 0; i < count; i++) {
        ArenaMark scratch = scratch_begin(NULL);
        PgQuery q;
        catalog_query(cat, n, qs[i], scratch.arena, &q);
        db_run(c, &q);
        Got g = wait_for(c, "D", cat, n, qs[i]);
        EXPECT(!strchr(g.kinds, 'E'), "catalog query %d of %s failed: %s", qs[i], n->name, g.text);
        scratch_end(scratch);
    }
}

static CatNode *child(CatNode *n, const char *name) {
    for (usize i = 0; i < n->children.len; i++) {
        CatNode *c = n->children.items[i];
        if (!strcmp(c->name, name)) return c;
        if (c->kind == CAT_GROUP) {
            CatNode *in = child(c, name);
            if (in) return in;
        }
    }
    return NULL;
}

static DbConn *open_db(const char *file, bool read_only) {
    DbConnect o = {.driver = SQL_SQLITE, .database = file, .read_only = read_only};
    DbConn *c = db_open(&o, NULL, NULL, NULL);
    Got g = wait_for(c, "cFL", NULL, NULL, 0);
    EXPECT(!strcmp(g.kinds, "c"), "cannot connect: %s", g.text);
    return c;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: sqlite_check DIR\n");
        return 2;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (!process_find(scratch.arena, "sqlite3")) {
        fprintf(stderr, "sqlite_check: sqlite3 is not on the PATH\n");
        return 2;
    }
    char file[1024];
    snprintf(file, sizeof file, "%s/check.db", argv[1]);
    os_remove_file(file);

    // 1.
    DbConn *c = open_db(file, false);
    Got g = run(c, "CREATE TABLE users (id INTEGER PRIMARY KEY, email TEXT NOT NULL DEFAULT 'x', "
                   "score REAL, photo BLOB);"
                   "CREATE TABLE orders (id INTEGER, line INTEGER, user_id INTEGER REFERENCES "
                   "users (id), PRIMARY KEY (id, line));"
                   "CREATE INDEX users_email ON users (email);"
                   "CREATE VIEW top AS SELECT * FROM users WHERE score > 1;"
                   "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 1000) "
                   "INSERT INTO users (id, email, score) SELECT i, 'user' || i || '@example.com', "
                   "i / 10.0 FROM n;"
                   "INSERT INTO orders VALUES (1, 1, 1), (1, 2, 2)");
    EXPECT(!strcmp(g.kinds, "KKKKKKD"), "setup gave %s: %s", g.kinds, g.text);
    EXPECT(!strcmp(g.text, "INSERT 0 2"), "the last insert said %s", g.text);

    // 2.
    Catalog cat;
    catalog_init(&cat, "check", file);
    cat.dialect = SQL_SQLITE;
    load(c, &cat, cat.root);
    CatNode *db = cat.root->children.len ? cat.root->children.items[0] : NULL;
    EXPECT(db && !strcmp(db->name, "check.db") && db->current, "no database check.db");
    if (db) load(c, &cat, db);
    CatNode *main_schema = db ? child(db, "main") : NULL;
    EXPECT(main_schema && db->children.len == 1, "no schema main alone");
    if (main_schema) load(c, &cat, main_schema);
    CatNode *users = main_schema ? child(main_schema, "users") : NULL;
    CatNode *orders = main_schema ? child(main_schema, "orders") : NULL;
    CatNode *top = main_schema ? child(main_schema, "top") : NULL;
    EXPECT(users && users->kind == CAT_TABLE, "no table users");
    EXPECT(top && top->kind == CAT_VIEW, "no view top");
    if (users) {
        load(c, &cat, users);
        CatNode *id = child(users, "id"), *email = child(users, "email");
        EXPECT(id && id->primary && !strcmp(id->detail, "INTEGER"), "users.id is not its key");
        EXPECT(email && email->not_null && email->def && !strcmp(email->def, "'x'"),
               "users.email is not NOT NULL DEFAULT 'x'");
        CatNode *index = child(users, "users_email");
        EXPECT(index && index->detail && strstr(index->detail, "CREATE INDEX"),
               "no index users_email");
    }
    if (orders) {
        load(c, &cat, orders);
        CatNode *a = child(orders, "id"), *b = child(orders, "line"), *fk = NULL;
        EXPECT(a && a->primary && b && b->primary, "orders' key is not (id, line)");
        CatNode *keys = NULL;
        for (usize i = 0; i < orders->children.len; i++)
            if (orders->children.items[i]->kind == CAT_GROUP &&
                orders->children.items[i]->group == GROUP_KEYS)
                keys = orders->children.items[i];
        for (usize i = 0; keys && i < keys->children.len; i++)
            if (keys->children.items[i]->code == 'f') fk = keys->children.items[i];
        EXPECT(fk && strstr(fk->detail, "REFERENCES users"), "no foreign key to users");
    }
    if (top) load(c, &cat, top);
    EXPECT(top && child(top, "email"), "the view has no columns");

    // 3.
    {
        PgQuery q;
        catalog_query(&cat, cat.root, CQ_COMPLETION, scratch.arena, &q);
        db_run(c, &q);
        g = wait_for(c, "D", &cat, cat.root, CQ_COMPLETION);
        EXPECT(cat.columns.len == 4 + 3 + 4, "completion has %zu columns", cat.columns.len);
        if (users && catalog_ddl_query(&cat, users, scratch.arena, &q)) {
            db_run(c, &q);
            g = wait_for(c, "D", NULL, NULL, 0);
            EXPECT(strstr(g.cells[catalog_ddl_column(&cat, users)], "CREATE TABLE users"),
                   "the DDL is %s", g.cells[0]);
        }
    }

    // 4.
    {
        const char *keys[] = {"id"};
        TablePage p = {.dialect = SQL_SQLITE,
                       .schema = "main",
                       .table = "users",
                       .key_columns = keys,
                       .key_count = 1,
                       .limit = 500};
        PgQuery q;
        catalog_table_query(&p, scratch.arena, &q);
        db_run(c, &q);
        g = wait_for(c, "D", NULL, NULL, 0);
        EXPECT(g.rows == 500 && !strcmp(g.cells[0], "1"), "first page: %llu rows",
               (unsigned long long)g.rows);
        Str after[] = {S("500")};
        p.after = after;
        catalog_table_query(&p, scratch.arena, &q);
        db_run(c, &q);
        g = wait_for(c, "D", NULL, NULL, 0);
        EXPECT(g.rows == 500 && !strcmp(g.cells[0], "501"), "page by key starts at %s", g.cells[0]);
        p.key_count = 0;
        p.after = NULL;
        p.offset = 990;
        p.where = S("score >= 0 -- every row");
        catalog_table_query(&p, scratch.arena, &q);
        db_run(c, &q);
        g = wait_for(c, "D", NULL, NULL, 0);
        EXPECT(g.rows == 10, "page by offset has %llu rows", (unsigned long long)g.rows);
        catalog_count_query(SQL_SQLITE, "main", "users", S(""), scratch.arena, &q);
        db_run(c, &q);
        g = wait_for(c, "D", NULL, NULL, 0);
        EXPECT(!strcmp(g.cells[0], "1000"), "count is %s", g.cells[0]);
    }

    // 5.
    g = run(c, "SELECT NULL, 42, 0.1, 1e300, 'it''s\nhere', X'00ff', char(13) || 'x'");
    EXPECT(g.nulls[0] && !strcmp(g.cells[1], "42") && !strcmp(g.cells[2], "0.1") &&
               strtod(g.cells[3], NULL) / 1e300 > 0.999999999999999 &&
               !strcmp(g.cells[4], "it's\nhere") && !strcmp(g.cells[5], "\\x00ff") &&
               !strcmp(g.cells[6], "\rx"),
           "values: %s|%s|%s|%s|%s|%s", g.cells[1], g.cells[2], g.cells[3], g.cells[4], g.cells[5],
           g.cells[6]);

    // 6.
    db_run(c, &(PgQuery){.sql = S("DELETE FROM orders; INSERT INTO users (id) VALUES (1)"),
                         .atomic = true});
    g = wait_for(c, "D", NULL, NULL, 0);
    EXPECT(!strcmp(g.kinds, "KED"), "atomic script gave %s", g.kinds);
    g = run(c, "SELECT count(*) FROM orders");
    EXPECT(!strcmp(g.cells[0], "2"), "the delete was not rolled back: %s orders", g.cells[0]);

    // 7.
    db_run(c, &(PgQuery){.sql = S("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM "
                                  "n) SELECT count(*) FROM n")});
    os_sleep_ms(300);
    u64 asked = os_now_ns();
    db_cancel(c);
    g = wait_for(c, "L", NULL, NULL, 0);
    EXPECT(strchr(g.kinds, 'L') && os_now_ns() - asked < 2000000000ull,
           "cancel gave %s after %llu ms", g.kinds,
           (unsigned long long)((os_now_ns() - asked) / 1000000));
    db_close(c);

    // 8.
    c = open_db(file, true);
    g = run(c, "DELETE FROM users");
    EXPECT(!strcmp(g.kinds, "ED") && strstr(g.text, "readonly"), "read-only delete: %s %s", g.kinds,
           g.text);
    g = run(c, "SELECT count(*) FROM users");
    EXPECT(!strcmp(g.cells[0], "1000"), "rows after the refused delete: %s", g.cells[0]);
    db_run(c, &(PgQuery){.sql = S("ATTACH '/tmp/wye-sqlite-check-other.db' AS other")});
    g = wait_for(c, "L", NULL, NULL, 0);
    EXPECT(strchr(g.kinds, 'E') && strstr(g.text, "safe mode"), "ATTACH gave %s %s", g.kinds,
           g.text);
    db_close(c);

    catalog_free(&cat);
    db_wait_all(5000);
    scratch_end(scratch);
    if (g_failures) {
        fprintf(stderr, "sqlite_check: %d failed\n", g_failures);
        return 1;
    }
    printf("sqlite_check: ok\n");
    return 0;
}
