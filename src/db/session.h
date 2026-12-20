// db/session: what db.c needs of a database's protocol, and what the protocols share.
// Headless, and without a socket.
//
// A session is a state machine: bytes from the server go in, bytes for the server and events
// (db/pg.h) come out. pg.c speaks PostgreSQL, mysql.c MySQL and MariaDB, tds.c SQL Server and
// sqlite.c the sqlite3 program; each gives db.c a DbSessionOps, and db.c drives whichever the
// data source names over a socket (or the program's pipes) from a thread of its own. The tests
// and the fuzz targets drive them directly.
//
// The servers other than PostgreSQL send every row of a result, so their sessions read results
// whole, up to max_result_bytes (PgQuery.page_rows is not a portal there), and run the
// statements of a request one at a time (DbScript), stopping at the first error.
#ifndef WYE_DB_SESSION_H
#define WYE_DB_SESSION_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "db/pg.h"
#include "db/sql.h"

typedef enum DbSslMode {
    DB_SSL_DISABLE,
    DB_SSL_ALLOW,  // treated as prefer
    DB_SSL_PREFER, // TLS when the server offers it, without checking its certificate
    DB_SSL_REQUIRE,
    DB_SSL_VERIFY_CA,
    DB_SSL_VERIFY_FULL,
} DbSslMode;

// "disable", "allow", "prefer", "require", "verify-ca", "verify-full". False otherwise.
bool db_ssl_mode_parse(Str text, DbSslMode *out);
const char *db_ssl_mode_name(DbSslMode mode);

typedef struct DbSessionOptions {
    const char *host; // the server's name as given (TDS sends it in LOGIN7)
    const char *user, *database, *application_name;
    DbSslMode sslmode; // MySQL and TDS ask for TLS in their own messages, as this says
    bool read_only;
    // The link is TLS already (PostgreSQL's, negotiated by db.c), or MySQL's Unix socket,
    // which MySQL counts as safe for a password in clear text.
    bool encrypted;
    usize max_result_bytes; // rows of one result kept in memory; 0 for 256 MB
} DbSessionOptions;

// How a session wants TLS, once everything it wrote has been sent.
typedef enum DbTlsWant {
    DB_TLS_NONE,
    DB_TLS_DIRECT,  // a handshake on the socket itself (MySQL, after its SSLRequest)
    DB_TLS_WRAPPED, // the handshake's bytes travel inside the protocol's messages (TDS)
} DbTlsWant;

typedef struct DbSessionOps {
    // Takes a copy of the password (len bytes; NULL when there is none) and wipes the caller's.
    void *(*open)(const DbSessionOptions *options, char *password, usize password_len);
    void (*free)(void *s);
    void (*start)(void *s); // queues what opens the session
    void (*feed)(void *s, const void *data, usize len);
    // What a program writes on stderr (sqlite3); NULL for servers.
    void (*feed_err)(void *s, const void *data, usize len);
    Str (*out)(void *s);
    void (*sent)(void *s, usize n);
    void (*eof)(void *s, const char *why);
    PgState (*state)(const void *s);
    bool (*next_event)(void *s, PgEvent *out);
    void (*run)(void *s, u64 id, const PgQuery *q);
    void (*fetch)(void *s, u64 id);
    void (*finish)(void *s, u64 id);
    void (*tick)(void *s, u64 now_ns);
    u64 (*deadline)(const void *s);
    Str (*parameter)(const void *s, const char *name);
    void (*terminate)(void *s);
    // NULL for sessions that never ask for TLS themselves.
    DbTlsWant (*tls_wanted)(const void *s);
    // DB_TLS_WRAPPED: handshake bytes for the server, to be wrapped (tls_out), and those the
    // server sent, unwrapped (tls_in copies at most cap and consumes them).
    void (*tls_out)(void *s, const void *data, usize len);
    usize (*tls_in)(void *s, void *buf, usize cap);
    // The handshake asked for is over: ok, or failed with why (the session then fails).
    void (*tls_done)(void *s, bool ok, const char *why);
    // Stops what runs, in the session's own messages (TDS's attention). NULL when the
    // protocol cancels from outside (db.c does: a second connection, or a signal).
    void (*cancel)(void *s);
} DbSessionOps;

extern const DbSessionOps k_pg_session;

// --- results, for the sessions of the servers that send every row -------------------------

typedef struct DbResults {
    Array(PgEvent) events;
    usize head;
    usize cap; // of one result's rows in memory
    // The result being read.
    u64 request;
    u32 statement;
    u32 cols;
    bool open, dropping, truncated;
    usize bytes;
    u64 rows;
    // The page being filled.
    Arena *page_arena;
    Array(Str) cells;
    Array(bool) nulls;
    u32 page_rows;
    usize page_bytes;
} DbResults;

void db_results_init(DbResults *r, usize max_result_bytes);
void db_results_free(DbResults *r);
PgEvent *db_results_push(DbResults *r, PgEventKind kind, u64 request);
bool db_results_next(DbResults *r, PgEvent *out);
// A result begins. Types are PostgreSQL's type oids, which the grid and the exports go by
// (DB_OID_*); 0 for text.
void db_results_columns(DbResults *r, u64 request, u32 statement, const Str *names,
                        const u32 *types, u32 count);
// A row of the current result, copied. Past the cap rows are counted and let go.
void db_results_row(DbResults *r, const Str *cells, const bool *nulls);
// The statement is over: its rows go out, then COMPLETE with the tag and the rows it counts
// (affected rows for a write; for a result, pass the rows received: db_results_rows).
void db_results_complete(DbResults *r, u64 request, u32 statement, Str tag, u64 rows,
                         u64 elapsed_ns);
u64 db_results_rows(const DbResults *r);
// The statement failed: rows of a result not complete are dropped.
void db_results_error(DbResults *r, u64 request, u32 statement, const PgNotice *notice);
void db_results_notice(DbResults *r, u64 request, const PgNotice *notice);
void db_results_done(DbResults *r, u64 request, u64 elapsed_ns);

// The type oids the other servers' types are given.
enum {
    DB_OID_BOOL = 16,
    DB_OID_BYTEA = 17,
    DB_OID_INT8 = 20,
    DB_OID_INT2 = 21,
    DB_OID_INT4 = 23,
    DB_OID_TEXT = 25,
    DB_OID_JSON = 114,
    DB_OID_XML = 142,
    DB_OID_FLOAT4 = 700,
    DB_OID_FLOAT8 = 701,
    DB_OID_MONEY = 790,
    DB_OID_DATE = 1082,
    DB_OID_TIME = 1083,
    DB_OID_TIMESTAMP = 1114,
    DB_OID_TIMESTAMPTZ = 1184,
    DB_OID_NUMERIC = 1700,
    DB_OID_UUID = 2950,
};

// --- the statements of a request -------------------------------------------------------

typedef struct DbStep {
    Str sql;       // in the script's arena
    bool control;  // BEGIN, COMMIT or ROLLBACK added around an atomic request: no events
    u32 statement; // of the request, counted from 0 (control steps: the next one's)
} DbStep;

typedef struct DbScript {
    Arena *arena;
    DbStep *steps;
    u32 count;
    bool atomic;
} DbScript;

// The statements of a query, in order, with its parameters bound as literals (sql_bind) and,
// when it is atomic, a transaction around them. For SQL Server the units are batches (GO).
// begin and commit are the dialect's words ("BEGIN", "START TRANSACTION"...). A query with no
// statement gives no step. False with a reason when a statement is not complete (an open
// quote or comment would swallow what follows it).
bool db_script_make(DbScript *out, SqlDialect d, const PgQuery *q, const char *begin,
                    const char *commit, const char **why);
void db_script_free(DbScript *s);
// The ROLLBACK an atomic script ends with after an error.
#define DB_SCRIPT_ROLLBACK "ROLLBACK"

#endif
