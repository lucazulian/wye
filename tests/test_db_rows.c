// Data sources beyond PostgreSQL's protocol: the SQL of each dialect, rows added to and deleted
// from a table grid, and files imported into a table.
#include "test.h"

#include "db/edit.h"
#include "db/export.h"
#include "db/import.h"
#include "db/sql.h"

#include <string.h>

// --- dialects ------------------------------------------------------------------------------

static SqlTokenKind kind_at(SqlDialect d, const char *text, u32 at) {
    return sql_token(d, str_from_cstr(text), at).kind;
}

static u32 token_end(SqlDialect d, const char *text, u32 at) {
    return sql_token(d, str_from_cstr(text), at).end;
}

TEST(sql_dialect_tokens) {
    // MySQL: backticks, # comments, "--" only before a space, strings with backslashes.
    CHECK_EQ(kind_at(SQL_MYSQL, "`a``b` x", 0), SQLT_QUOTED_ID);
    CHECK_EQ(token_end(SQL_MYSQL, "`a``b` x", 0), 6);
    CHECK_EQ(kind_at(SQL_MYSQL, "# note\nSELECT", 0), SQLT_COMMENT);
    CHECK_EQ(token_end(SQL_MYSQL, "# note\nSELECT", 0), 6);
    CHECK_EQ(kind_at(SQL_MYSQL, "-- note", 0), SQLT_COMMENT);
    CHECK_EQ(kind_at(SQL_MYSQL, "--1", 0), SQLT_OPERATOR);
    CHECK_EQ(token_end(SQL_MYSQL, "'it\\'s' x", 0), 7);
    CHECK_EQ(kind_at(SQL_MYSQL, "\"text\"", 0), SQLT_STRING);
    CHECK_EQ(kind_at(SQL_MYSQL, "/* a /* b */ x */", 0), SQLT_COMMENT);
    CHECK_EQ(token_end(SQL_MYSQL, "/* a /* b */ x */", 0), 12); // not nested
    // SQL Server: brackets, N'' strings, nested comments; no backslash escapes.
    CHECK_EQ(kind_at(SQL_SQLSERVER, "[a]]b] x", 0), SQLT_QUOTED_ID);
    CHECK_EQ(token_end(SQL_SQLSERVER, "[a]]b] x", 0), 6);
    CHECK_EQ(kind_at(SQL_SQLSERVER, "N'x''y'", 0), SQLT_STRING);
    CHECK_EQ(token_end(SQL_SQLSERVER, "'a\\' x", 0), 4);
    CHECK_EQ(token_end(SQL_SQLSERVER, "/* a /* b */ x */ y", 0), 17);
    // SQLite: [names] without escapes, `names`, X'' blobs; PostgreSQL's E'' is not one.
    CHECK_EQ(token_end(SQL_SQLITE, "[a]b] x", 0), 3);
    CHECK_EQ(kind_at(SQL_SQLITE, "X'00ff'", 0), SQLT_STRING);
    CHECK_EQ(kind_at(SQL_SQLITE, "E'x'", 0), SQLT_WORD);
    // PostgreSQL keeps its dollar quotes; others do not have them.
    CHECK_EQ(kind_at(SQL_POSTGRES, "$a$ ; $a$", 0), SQLT_STRING);
    CHECK(kind_at(SQL_MYSQL, "$a$ ; $a$", 0) != SQLT_STRING);
    CHECK_EQ(kind_at(SQL_MYSQL, "$2", 0), SQLT_PARAM);
}

static u32 split_count(SqlDialect d, const char *text, SqlRange *r, u32 max) {
    return sql_split(d, str_from_cstr(text), r, max);
}

static Str piece(const char *text, SqlRange r) {
    return str_sub(str_from_cstr(text), r.start, r.end);
}

TEST(sql_dialect_split) {
    SqlRange r[8];
    // MySQL's DELIMITER: the body of a procedure keeps its ';', the DELIMITER lines are gone.
    const char *proc = "DELIMITER $$\nCREATE PROCEDURE p() BEGIN SELECT 1; SELECT 2; END$$\n"
                       "DELIMITER ;\nCALL p();\nSELECT ';' # a ; comment\n;";
    CHECK_EQ(split_count(SQL_MYSQL, proc, r, 8), 3);
    CHECK_STR(piece(proc, r[0]), S("CREATE PROCEDURE p() BEGIN SELECT 1; SELECT 2; END"));
    CHECK_STR(piece(proc, r[1]), S("CALL p()"));
    CHECK_STR(piece(proc, r[2]), S("SELECT ';'")); // a comment at the end is not part of it
    // A delimiter inside a string does not end anything.
    const char *quoted = "DELIMITER //\nSELECT '//' //\nSELECT 2//";
    CHECK_EQ(split_count(SQL_MYSQL, quoted, r, 8), 2);
    CHECK_STR(piece(quoted, r[0]), S("SELECT '//'"));
    // SQL Server: GO alone on its line ends a batch, a BEGIN ... END block keeps its ';'.
    const char *tsql = "CREATE PROCEDURE p AS BEGIN SELECT 1; SELECT 2; END\nGO\n"
                       "SELECT go FROM t;\n  go 2\nBEGIN TRAN; SELECT 1;";
    CHECK_EQ(split_count(SQL_SQLSERVER, tsql, r, 8), 4);
    CHECK_STR(piece(tsql, r[0]), S("CREATE PROCEDURE p AS BEGIN SELECT 1; SELECT 2; END"));
    CHECK_STR(piece(tsql, r[1]), S("SELECT go FROM t"));
    CHECK_STR(piece(tsql, r[2]), S("BEGIN TRAN"));
    // Batches end only at GO.
    CHECK_EQ(sql_split_batches(SQL_SQLSERVER, str_from_cstr(tsql), r, 8), 3);
    CHECK_STR(piece(tsql, r[1]), S("SELECT go FROM t;"));
    CHECK_STR(piece(tsql, r[2]), S("BEGIN TRAN; SELECT 1;"));
    CHECK_EQ(sql_split_batches(SQL_MYSQL, S("SELECT 1; SELECT 2"), r, 8), 2);
    // SQLite: a trigger's body.
    const char *trig = "CREATE TRIGGER t AFTER INSERT ON a BEGIN UPDATE b SET n = CASE WHEN 1 "
                       "THEN 2 END; DELETE FROM c; END; SELECT 1";
    CHECK_EQ(split_count(SQL_SQLITE, trig, r, 8), 2);
    CHECK_STR(piece(trig, r[1]), S("SELECT 1"));
    // PostgreSQL does not know these.
    CHECK_EQ(split_count(SQL_POSTGRES, "SELECT 1\nGO\nSELECT 2", r, 8), 1);
}

static SqlKind kind_of(SqlDialect d, const char *s) {
    return sql_classify(d, str_from_cstr(s)).kind;
}

TEST(sql_dialect_classify) {
    CHECK_EQ(kind_of(SQL_MYSQL, "SHOW TABLES"), SQL_READ);
    CHECK_EQ(kind_of(SQL_MYSQL, "DESCRIBE users"), SQL_READ);
    CHECK_EQ(kind_of(SQL_MYSQL, "USE shop"), SQL_SESSION);
    CHECK_EQ(kind_of(SQL_MYSQL, "SET NAMES utf8mb4"), SQL_SESSION);
    CHECK_EQ(kind_of(SQL_MYSQL, "SET GLOBAL max_connections = 10"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_MYSQL, "SET @@GLOBAL.max_connections = 10"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_MYSQL, "SET SESSION TRANSACTION READ WRITE"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_MYSQL, "REPLACE INTO t VALUES (1)"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_MYSQL, "SELECT REPLACE(a, 'x', 'y') FROM t"), SQL_READ);
    CHECK_EQ(kind_of(SQL_MYSQL, "SELECT 1 /*!50000 , (DELETE FROM t) */"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_MYSQL, "SELECT 1 # DELETE"), SQL_READ);
    CHECK_EQ(kind_of(SQL_MYSQL, "EXPLAIN ANALYZE DELETE FROM t WHERE id = 1"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_MYSQL, "EXPLAIN FORMAT=JSON SELECT 1"), SQL_READ);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "SELECT TOP 10 * FROM [dbo].[t]"), SQL_READ);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "DECLARE @x int = 1"), SQL_SESSION);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "DECLARE @x int SELECT @x = 1 DELETE FROM t"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "SELECT 1 EXEC sp_who"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "EXEC sp_who"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "BEGIN TRANSACTION"), SQL_SESSION);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "BEGIN SELECT 1 END"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLSERVER, "USE master"), SQL_SESSION);
    CHECK_EQ(kind_of(SQL_SQLITE, "PRAGMA table_info(users)"), SQL_READ);
    CHECK_EQ(kind_of(SQL_SQLITE, "PRAGMA main.index_list('users')"), SQL_READ);
    CHECK_EQ(kind_of(SQL_SQLITE, "PRAGMA journal_mode"), SQL_SESSION);
    CHECK_EQ(kind_of(SQL_SQLITE, "PRAGMA journal_mode = WAL"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLITE, "PRAGMA journal_mode(WAL)"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLITE, "ATTACH 'x.db' AS x"), SQL_WRITE);
    CHECK_EQ(kind_of(SQL_SQLITE, "EXPLAIN QUERY PLAN SELECT 1"), SQL_READ);
    CHECK_EQ(kind_of(SQL_SQLITE, "VACUUM"), SQL_WRITE);
    // The danger questions are the same everywhere.
    CHECK(sql_classify(SQL_MYSQL, S("DELETE FROM `t`")).dangerous);
    CHECK(sql_classify(SQL_SQLSERVER, S("TRUNCATE TABLE [t]")).dangerous);
    CHECK(!sql_classify(SQL_SQLITE, S("DELETE FROM t WHERE id = 1")).dangerous);
}

TEST(sql_dialect_quoting) {
    Arena *a = arena_new(0);
    CHECK_STR(sql_quote_ident(a, SQL_MYSQL, S("a`b")), S("`a``b`"));
    CHECK_STR(sql_quote_ident(a, SQL_SQLSERVER, S("a]b")), S("[a]]b]"));
    CHECK_STR(sql_quote_ident(a, SQL_SQLITE, S("a\"b")), S("\"a\"\"b\""));
    CHECK_STR(sql_quote_literal(a, SQL_MYSQL, S("it's")), S("'it''s'"));
    CHECK_STR(sql_quote_literal(a, SQL_MYSQL, S("a\\b")), S("_utf8mb4 X'615C62'"));
    CHECK_STR(sql_quote_literal(a, SQL_SQLSERVER, S("it's \\")), S("N'it''s \\'"));
    CHECK_STR(sql_quote_literal(a, SQL_SQLITE, S("it's")), S("'it''s'"));
    CHECK_STR(sql_qualified(a, SQL_SQLSERVER, S("dbo"), S("t")), S("[dbo].[t]"));
    // Binding: placeholders outside strings only, NULL where asked.
    Str values[2] = {S("o'k"), S("")};
    bool nulls[2] = {false, true};
    CHECK_STR(
        sql_bind(a, SQL_MYSQL, S("SELECT '$1', $1, $2, $3 FROM t WHERE x = $1"), values, nulls, 2),
        S("SELECT '$1', 'o''k', NULL, $3 FROM t WHERE x = 'o''k'"));
    CHECK_STR(sql_bind(a, SQL_SQLSERVER, S("$1"), values, NULL, 1), S("N'o''k'"));
    // GO cannot hide in a filter of SQL Server.
    const char *why = NULL;
    CHECK(!sql_fragment_ok(SQL_SQLSERVER, S("1 = 1\nGO\nDROP TABLE t"), &why));
    CHECK(sql_fragment_ok(SQL_MYSQL, S("name = 'a;b' # x"), &why));
    CHECK(!sql_fragment_ok(SQL_MYSQL, S("1; DROP TABLE t"), &why));
    arena_free(a);
}

// --- rows added and deleted ----------------------------------------------------------------

static bool rows_cell(void *user, u64 row, u32 col, Str *value) {
    UNUSED(user);
    static const char *const k_cells[3][3] = {
        {"1", "ada", "first"}, {"2", "o'brien", NULL}, {"3", "grace", "x"}};
    if (row >= 3 || col >= 3 || !k_cells[row][col]) return false;
    *value = str_from_cstr(k_cells[row][col]);
    return true;
}

static const Str k_names[3] = {{"id", 2}, {"name", 4}, {"note", 4}};

static bool rows_sql(Arena *a, SqlDialect d, const DbChangeSet *cs, u32 key_count, Str *sql,
                     Str *error) {
    static const u32 key = 0;
    DbTable t = {d, S("s"), S("t"), k_names, 3, &key, key_count};
    return db_changes_sql(a, cs, &t, rows_cell, NULL, sql, error);
}

TEST(db_edit_rows_added_and_deleted) {
    Arena *a = arena_new(0);
    DbChangeSet cs = {0};
    Str sql, error;
    CHECK(!db_changes_any(&cs));
    u64 first = db_changes_add_row(&cs), second = db_changes_add_row(&cs);
    CHECK_EQ(first, DB_ROW_ADDED);
    CHECK_EQ(second, DB_ROW_ADDED | 1);
    CHECK(db_changes_any(&cs));
    // On a row added every value is kept, even the empty text; nothing is "as read".
    db_changes_set(&cs, second, 1, S(""), false, S(""), true);
    db_changes_set(&cs, second, 2, S(""), true, S(""), true);
    CHECK(db_changes_get(&cs, second, 1) && !db_changes_get(&cs, second, 1)->null);
    CHECK(db_changes_get(&cs, second, 2)->null);
    CHECK_EQ(db_changes_rows(&cs), 0); // rows added are not rows changed
    db_changes_set(&cs, 2, 1, S("hopper"), false, S("grace"), false);
    db_changes_delete_row(&cs, 0);
    CHECK(db_changes_is_deleted(&cs, 0));
    CHECK(rows_sql(a, SQL_POSTGRES, &cs, 1, &sql, &error));
    CHECK_STR(sql, S("DELETE FROM \"s\".\"t\" WHERE \"id\" = E'1';\n"
                     "UPDATE \"s\".\"t\" SET \"name\" = E'hopper' WHERE \"id\" = E'3';\n"
                     "INSERT INTO \"s\".\"t\" DEFAULT VALUES;\n"
                     "INSERT INTO \"s\".\"t\" (\"name\", \"note\") VALUES (E'', NULL);\n"));
    // Taking the first row added away moves the second down, with its cells.
    db_changes_delete_row(&cs, first);
    CHECK_EQ(cs.added, 1);
    CHECK(db_changes_get(&cs, DB_ROW_ADDED, 1) != NULL);
    CHECK(db_changes_get(&cs, DB_ROW_ADDED | 1, 1) == NULL);
    // A row deleted loses its changes; taking the deletion back keeps it as read.
    db_changes_delete_row(&cs, 2);
    CHECK(db_changes_get(&cs, 2, 1) == NULL);
    CHECK(db_changes_undelete(&cs, 2));
    CHECK(!db_changes_undelete(&cs, 2));
    CHECK(!db_changes_is_deleted(&cs, 2));
    // Deleting twice marks once.
    db_changes_delete_row(&cs, 0);
    CHECK_EQ(cs.deleted.len, 1);
    // MySQL's row of defaults, in its quoting.
    CHECK(rows_sql(a, SQL_MYSQL, &cs, 1, &sql, &error));
    CHECK_STR(sql, S("DELETE FROM `s`.`t` WHERE `id` = '1';\n"
                     "INSERT INTO `s`.`t` (`name`, `note`) VALUES ('', NULL);\n"));
    // Without a key, rows can still be added, but not deleted.
    CHECK(!rows_sql(a, SQL_SQLITE, &cs, 0, &sql, &error));
    CHECK(str_find(error, S("primary key")) != STR_NPOS);
    CHECK(db_changes_undelete(&cs, 0));
    CHECK(rows_sql(a, SQL_SQLITE, &cs, 0, &sql, &error));
    CHECK_STR(sql, S("INSERT INTO \"s\".\"t\" (\"name\", \"note\") VALUES ('', NULL);\n"));
    // SQL Server's names and texts, and its row of defaults.
    db_changes_clear(&cs);
    CHECK(!db_changes_any(&cs));
    db_changes_add_row(&cs);
    db_changes_delete_row(&cs, 1);
    CHECK(rows_sql(a, SQL_SQLSERVER, &cs, 1, &sql, &error));
    CHECK_STR(sql, S("DELETE FROM [s].[t] WHERE [id] = N'2';\n"
                     "INSERT INTO [s].[t] DEFAULT VALUES;\n"));
    // A row read that is NULL in its key is found with IS NULL.
    static const u32 note_key = 2;
    DbTable by_note = {SQL_POSTGRES, S("s"), S("t"), k_names, 3, &note_key, 1};
    CHECK(db_changes_sql(a, &cs, &by_note, rows_cell, NULL, &sql, &error));
    CHECK(str_find(sql, S("WHERE \"note\" IS NULL")) != STR_NPOS);
    db_changes_clear(&cs);
    CHECK(!rows_sql(a, SQL_POSTGRES, &cs, 1, &sql, &error));
    CHECK(str_find(error, S("no changes")) != STR_NPOS);
    // An id past the rows added is ignored, the one just past the last as well.
    db_changes_delete_row(&cs, DB_ROW_ADDED | 5);
    CHECK_EQ(cs.added, 0);
    db_changes_add_row(&cs);
    db_changes_delete_row(&cs, DB_ROW_ADDED | 1);
    CHECK_EQ(cs.added, 1);
    db_changes_clear(&cs);
    // Deletions come in the order of the rows, whatever the order they were marked in.
    db_changes_delete_row(&cs, 2);
    db_changes_delete_row(&cs, 0);
    CHECK(rows_sql(a, SQL_POSTGRES, &cs, 1, &sql, &error));
    CHECK_STR(sql, S("DELETE FROM \"s\".\"t\" WHERE \"id\" = E'1';\n"
                     "DELETE FROM \"s\".\"t\" WHERE \"id\" = E'3';\n"));
    db_changes_clear(&cs);
    // Taking a row added away leaves the rows read where they are.
    db_changes_add_row(&cs);
    db_changes_set(&cs, 4, 1, S("x"), false, S("y"), false);
    db_changes_delete_row(&cs, DB_ROW_ADDED);
    CHECK(db_changes_get(&cs, 4, 1) != NULL);
    db_changes_clear(&cs);
    // The only change of a row goes with the row.
    db_changes_set(&cs, 4, 1, S("x"), false, S("y"), false);
    db_changes_delete_row(&cs, 4);
    CHECK(db_changes_get(&cs, 4, 1) == NULL);
    db_changes_clear(&cs);
    arena_free(a);
}

// --- import --------------------------------------------------------------------------------

static bool import_text(Arena *a, DbImportFormat f, bool header, const char *text, DbImportData *d,
                        Str *error) {
    DbImportOptions o = {.format = f, .header = header, .empty_null = true};
    return db_import_read(a, str_from_cstr(text), &o, d, error);
}

static Str cell_at(const DbImportData *d, u32 row, u32 col) {
    return d->cells[(usize)row * d->cols + col];
}

static bool null_at(const DbImportData *d, u32 row, u32 col) {
    return d->nulls[(usize)row * d->cols + col];
}

TEST(db_import_csv) {
    Arena *a = arena_new(0);
    DbImportData d;
    Str error;
    const char *csv = "\xEF\xBB\xBFid,note,ok\r\n1,\"a, \"\"b\"\"\nc\",t\r\n2,,\"\"\n3,x,f";
    CHECK(import_text(a, DB_IMPORT_CSV, true, csv, &d, &error));
    CHECK_EQ(d.cols, 3);
    CHECK_EQ(d.rows, 3);
    CHECK_STR(d.names[0], S("id"));
    CHECK_STR(cell_at(&d, 0, 1), S("a, \"b\"\nc"));
    CHECK(null_at(&d, 1, 1));  // empty: NULL
    CHECK(!null_at(&d, 1, 2)); // "": an empty text
    CHECK_STR(cell_at(&d, 1, 2), S(""));
    CHECK_STR(cell_at(&d, 2, 2), S("f")); // no newline at the end
    CHECK_EQ(d.lines[0], 2);
    CHECK_EQ(d.lines[1], 4); // the quoted field took two lines
    // Empty as text, when asked.
    DbImportOptions o = {.format = DB_IMPORT_CSV, .header = true, .empty_null = false};
    CHECK(db_import_read(a, str_from_cstr(csv), &o, &d, &error));
    CHECK(!null_at(&d, 1, 1));
    // Without a header the first row is data, and the columns are numbered.
    CHECK(import_text(a, DB_IMPORT_CSV, false, "a,b\n1,2\n", &d, &error));
    CHECK_EQ(d.rows, 2);
    CHECK_STR(d.names[1], S("column2"));
    // ';' when the first line has more of them than ','.
    CHECK(import_text(a, DB_IMPORT_CSV, true, "a;b\n1,5;2\n", &d, &error));
    CHECK_STR(cell_at(&d, 0, 0), S("1,5"));
    // One column: a blank line is a row of NULL.
    CHECK(import_text(a, DB_IMPORT_CSV, true, "a\n1\n\n2\n", &d, &error));
    CHECK_EQ(d.rows, 3);
    CHECK(null_at(&d, 1, 0));
    // Mistakes say where.
    CHECK(!import_text(a, DB_IMPORT_CSV, true, "a,b\n1,2\n3\n", &d, &error));
    CHECK_STR(error, S("line 3: 1 field where the first row has 2"));
    CHECK(!import_text(a, DB_IMPORT_CSV, true, "a\n\"open\n", &d, &error));
    CHECK_STR(error, S("line 2: a quoted field is not closed"));
    CHECK(!import_text(a, DB_IMPORT_CSV, true, "a\n\"x\"y\n", &d, &error));
    CHECK(str_find(error, S("after its closing quote")) != STR_NPOS);
    arena_free(a);
}

TEST(db_import_tsv_and_json) {
    Arena *a = arena_new(0);
    DbImportData d;
    Str error;
    CHECK(import_text(a, DB_IMPORT_TSV, true, "id\tnote\n1\ta\\tb\\nc\\\\d\\x\n2\t\\N\n", &d,
                      &error));
    CHECK_EQ(d.rows, 2);
    CHECK_STR(cell_at(&d, 0, 1), S("a\tb\nc\\d\\x"));
    CHECK(null_at(&d, 1, 1));
    const char *json =
        "[\n  {\"id\": 12345678901234567890, \"name\": \"a\\u00e9\\n\", \"ok\": "
        "true},\n  {\"name\": null, \"tags\": [1, {\"x\": \"]\"}], \"id\": -1.5e3}\n]";
    CHECK(import_text(a, DB_IMPORT_JSON, false, json, &d, &error));
    CHECK_EQ(d.rows, 2);
    CHECK_EQ(d.cols, 4);
    CHECK_STR(d.names[3], S("tags"));
    CHECK_STR(cell_at(&d, 0, 0), S("12345678901234567890")); // as written, not as a double
    CHECK_EQ(d.kinds[0], DB_CELL_NUMBER);
    CHECK_STR(cell_at(&d, 0, 1), S("a\xc3\xa9\n"));
    CHECK_EQ(d.kinds[2], DB_CELL_BOOL);
    CHECK(null_at(&d, 0, 3)); // a key the first object has not got
    CHECK(null_at(&d, 1, 1)); // null
    CHECK(null_at(&d, 1, 2));
    CHECK_STR(cell_at(&d, 1, 3), S("[1, {\"x\": \"]\"}]"));
    CHECK_EQ(d.lines[1], 3);
    CHECK(import_text(a, DB_IMPORT_JSON, false, "[]", &d, &error));
    CHECK_EQ(d.rows, 0);
    // JSON lines: an object per line, blank lines skipped; a key given twice keeps the last.
    CHECK(import_text(a, DB_IMPORT_JSON_LINES, false, "{\"a\": 1, \"a\": 2}\n\n{\"b\": \"x\"}\n",
                      &d, &error));
    CHECK_EQ(d.rows, 2);
    CHECK_STR(cell_at(&d, 0, 0), S("2"));
    CHECK_STR(cell_at(&d, 1, 1), S("x"));
    CHECK(!import_text(a, DB_IMPORT_JSON_LINES, false, "{\"a\": 1} {\"a\": 2}\n", &d, &error));
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "[{\"a\": 01}]", &d, &error));
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "[1]", &d, &error));
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "[{\"a\": \"\\q\"}]", &d, &error));
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "[{\"a\": [}]", &d, &error));
    // Objects that name no column give rows with nothing to insert.
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "[{}, {}]", &d, &error));
    CHECK(str_find(error, S("no column")) != STR_NPOS);
    CHECK(!import_text(a, DB_IMPORT_JSON_LINES, true, "{}\t\t", &d, &error));
    CHECK(str_find(error, S("no column")) != STR_NPOS);
    CHECK(import_text(a, DB_IMPORT_JSON, false, "[{}, {\"a\": 1}]", &d, &error));
    CHECK(d.rows == 2 && d.cols == 1 && d.nulls[0]);
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "[{\"a\": 1}] x", &d, &error));
    CHECK(!import_text(a, DB_IMPORT_JSON, false, "{\"a\": 1}", &d, &error));
    CHECK_EQ(db_import_format_of(S("x.TSV")), DB_IMPORT_TSV);
    CHECK_EQ(db_import_format_of(S("x.ndjson")), DB_IMPORT_JSON_LINES);
    CHECK_EQ(db_import_format_of(S("x.json")), DB_IMPORT_JSON);
    CHECK_EQ(db_import_format_of(S("x.txt")), DB_IMPORT_CSV);
    arena_free(a);
}

TEST(db_import_header_map_and_batches) {
    Arena *a = arena_new(0);
    Str table[3] = {S("id"), S("user_name"), S("created")};
    // A first row that names a column of the table, or that has no number above numbers.
    CHECK(db_import_guess_header(a, S("ID,x\n1,2\n"), DB_IMPORT_CSV, table, 3));
    CHECK(db_import_guess_header(a, S("a,b\n1,2\n"), DB_IMPORT_CSV, table, 3));
    CHECK(!db_import_guess_header(a, S("1,b\n2,c\n"), DB_IMPORT_CSV, table, 3));
    CHECK(!db_import_guess_header(a, S("a,b\nc,d\n"), DB_IMPORT_CSV, table, 3));
    DbImportData d;
    Str error;
    CHECK(import_text(a, DB_IMPORT_CSV, true, "User Name,extra,ID\nada,x,1\n'b,y,2\n", &d, &error));
    i32 map[3];
    db_import_map(&d, true, table, 3, map);
    CHECK_EQ(map[0], 2);  // ID, ignoring case
    CHECK_EQ(map[1], 0);  // User Name, ignoring spaces and '_'
    CHECK_EQ(map[2], -1); // not in the file: its default
    DbTable t = {SQL_POSTGRES, S("public"), S("users"), table, 3, NULL, 0};
    u32 *starts, count;
    Str sql = db_import_batches(a, &t, &d, map, 1, MB(1), &starts, &count);
    CHECK_EQ(count, 2);
    CHECK_EQ(starts[1], 1);
    CHECK_EQ(starts[2], 2);
    CHECK_STR(sql, S("INSERT INTO \"public\".\"users\" (\"id\", \"user_name\") VALUES\n  (E'1', "
                     "E'ada');\nINSERT INTO \"public\".\"users\" (\"id\", \"user_name\") VALUES\n"
                     "  (E'2', E'''b');\n"));
    free(starts);
    sql = db_import_batches(a, &t, &d, map, 500, MB(1), &starts, &count);
    CHECK_EQ(count, 1);
    CHECK(str_find(sql, S("),\n  (")) != STR_NPOS);
    free(starts);
    // Without a header, by position; numbers and booleans of JSON as such.
    db_import_map(&d, false, table, 3, map);
    CHECK_EQ(map[2], 2);
    CHECK(import_text(a, DB_IMPORT_JSON, false, "[{\"id\": 7, \"user_name\": false}]", &d, &error));
    db_import_map(&d, true, table, 3, map);
    t.dialect = SQL_SQLSERVER;
    sql = db_import_batches(a, &t, &d, map, 500, MB(1), &starts, &count);
    CHECK_STR(sql, S("INSERT INTO [public].[users] ([id], [user_name]) VALUES\n  (7, 0);\n"));
    free(starts);
    t.dialect = SQL_MYSQL;
    sql = db_import_batches(a, &t, &d, map, 500, MB(1), &starts, &count);
    CHECK(str_find(sql, S("(7, FALSE)")) != STR_NPOS);
    free(starts);
    // No column in common: a row of defaults each.
    i32 none[3] = {-1, -1, -1};
    sql = db_import_batches(a, &t, &d, none, 500, MB(1), &starts, &count);
    CHECK_STR(sql, S("INSERT INTO `public`.`users` () VALUES ();\n"));
    CHECK_EQ(count, 1);
    free(starts);
    arena_free(a);
}

// An export read back is what was exported, in each format that keeps NULL apart.
TEST(db_import_reads_what_export_writes) {
    Arena *a = arena_new(0);
    PgColumn cols[2] = {{.name = S("n"), .type_oid = 23}, {.name = S("t"), .type_oid = 25}};
    Str values[6] = {S("1"), S("a,\"b\"\n\tc\\"), S("2"), S(""), S("3"), S("")};
    bool nulls[6] = {false, false, false, false, false, true};
    DbExportFormat formats[3] = {DB_EXPORT_CSV, DB_EXPORT_TSV, DB_EXPORT_JSON};
    DbImportFormat readers[3] = {DB_IMPORT_CSV, DB_IMPORT_TSV, DB_IMPORT_JSON};
    for (int f = 0; f < 3; f++) {
        ByteBuf out = {0};
        DbExport e = {.format = formats[f], .cols = cols, .col_count = 2, .header = true};
        db_export_begin(&e, &out);
        for (int r = 0; r < 3; r++) db_export_row(&e, &out, values + r * 2, nulls + r * 2);
        db_export_end(&e, &out);
        DbImportData d;
        Str error;
        DbImportOptions o = {.format = readers[f], .header = true, .empty_null = true};
        CHECK(db_import_read(a, (Str){(const char *)out.items, out.len}, &o, &d, &error));
        CHECK_EQ(d.rows, 3);
        CHECK_EQ(d.cols, 2);
        for (int i = 0; i < 6 && d.rows == 3; i++) {
            CHECK_EQ(d.nulls[i], nulls[i]);
            if (!nulls[i]) CHECK_STR(d.cells[i], values[i]);
        }
        array_free(&out);
    }
    arena_free(a);
}
