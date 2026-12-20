// db/db: connections to the databases of data sources, each served by a thread of its own.
// Headless.
//
// The main thread never waits on the network: db_open returns at once and the connection is
// made in the background; requests are queued with db_run, db_fetch and db_finish; what comes
// back is read with db_poll, once per loop, after `wake` said there is something. Events are
// those of db/pg.h, whatever the server. A connection that fails or drops reports it once
// (PG_EV_FAILED or PG_EV_LOST) and is then dead: the caller opens another one for the next
// request, resolving the password again.
//
// The thread drives the session of the source's driver (db/session.h) over a socket, or over
// the pipes of the sqlite3 program. TLS is negotiated as each server does it: PostgreSQL's
// SSLRequest with libpq's meaning of sslmode, MySQL's after its greeting, SQL Server's inside
// its PRELOGIN messages. Cancelling is each server's way too: a CancelRequest on a second
// connection (PostgreSQL), KILL QUERY on a second session (MySQL, which is why its password is
// kept until the connection ends), an attention message (SQL Server), SIGINT (sqlite3).
#ifndef WYE_DB_H
#define WYE_DB_H

#include "base/base.h"
#include "db/pg.h"
#include "db/session.h"
#include "db/sql.h"

typedef struct DbConnect {
    SqlDialect driver; // the protocol: SQL_POSTGRES unless said
    // A name, an address, or a Unix socket: PostgreSQL's folder ("/tmp"), MySQL's file.
    const char *host;
    u16 port;
    const char *tls_host; // the name the certificate must carry; NULL for host (tunnels differ)
    const char *database; // SQLite: the file, an absolute path
    const char *user, *application_name;
    DbSslMode sslmode;
    const char *sslrootcert; // a PEM file of CAs; NULL or "" for the system's
    bool read_only;
    usize max_result_bytes;
    u32 connect_timeout_ms; // 0 for 10 s
} DbConnect;

typedef struct DbConn DbConn;

// Starts connecting. The password (NUL-terminated, may be NULL) is copied and the caller's
// buffer wiped. `wake` is called from the connection's thread, never after db_close returns.
DbConn *db_open(const DbConnect *options, char *password, void (*wake)(void *user), void *user);
// Requests; they wait their turn behind a connection still being made. Returns the request's id.
u64 db_run(DbConn *c, const PgQuery *q);
void db_fetch(DbConn *c, u64 request);
void db_finish(DbConn *c, u64 request);
// Asks the server to stop what runs now. The request then ends with an error.
void db_cancel(DbConn *c);
// The next event; false when there is none now. Free it with pg_event_free.
bool db_poll(DbConn *c, PgEvent *out);
// Connected and not lost.
bool db_ready(DbConn *c);
// A parameter the server reported, copied into the arena.
Str db_parameter(DbConn *c, const char *name, Arena *arena);
// Ends the connection without waiting: the handle is gone, its events are dropped, and its
// thread ends on its own shortly after.
void db_close(DbConn *c);
// The program SQLite sources run: "sqlite3" from the PATH unless the tests give a stand-in.
void db_set_sqlite_program(const char *path);
// Waits up to timeout_ms for every connection thread to end (at exit, and in tests). Returns
// whether they all did.
bool db_wait_all(u32 timeout_ms);

#endif
