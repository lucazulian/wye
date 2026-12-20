// db/pg: one PostgreSQL session as a state machine. Headless, and without a socket.
//
// Bytes from the server (already out of TLS) go in through pg_conn_feed; bytes for the server
// come out of pg_conn_out; what happened comes out as events. db.c drives it from a thread of
// its own over a socket; the tests and the fuzz target drive it directly.
//
// Requests are served one at a time, in order. A query either runs to the end (every row, or a
// LIMIT of its own: catalog queries and table pages), or pages through a portal: the first
// page_rows rows, then more on pg_conn_fetch. While a portal is open the session is inside an
// implicit transaction that holds a snapshot and locks, so it is closed by pg_conn_finish, by
// the next request, or after PG_PORTAL_IDLE_NS without a fetch.
//
// The password is copied in and wiped as soon as authentication is over, whatever its outcome.
#ifndef WYE_PG_H
#define WYE_PG_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "db/pg_proto.h"

#define PG_PORTAL_IDLE_NS (60ull * 1000000000ull)
// Rows of a page when the query does not page (a page is also cut at PG_PAGE_BYTES).
#define PG_PAGE_ROWS 500
#define PG_PAGE_BYTES MB(8)

typedef struct PgOptions {
    const char *user, *database, *application_name;
    bool read_only;         // default_transaction_read_only=on, set at startup
    bool encrypted;         // over TLS: a password may then be sent in clear text
    usize max_result_bytes; // rows of one result kept in memory; 0 for 256 MB
} PgOptions;

typedef struct PgQuery {
    Str sql;
    const Str *params; // text values for $1, $2...; NULL entries of nulls are SQL NULL
    const bool *nulls; // may be NULL
    u32 param_count;
    u32 page_rows; // 0: every row, and the transaction ends with the query; else a portal
    bool simple;   // the simple protocol: several statements, no parameters, every row
    // The statements run as one transaction, and stop at the first error. PostgreSQL's simple
    // protocol does this by itself; the other servers' sessions wrap them in their own.
    bool atomic;
} PgQuery;

typedef enum PgEventKind {
    PG_EV_CONNECTED,     // ready for requests; text: the server's version
    PG_EV_NEED_PASSWORD, // the server asks for a password and none was given (then FAILED)
    PG_EV_FAILED,        // could not connect or authenticate; text and maybe notice say why
    PG_EV_LOST,          // the session ended after it was ready; text says why
    PG_EV_COLUMNS,       // a result begins
    PG_EV_ROWS,          // a page of rows, in order
    PG_EV_SUSPENDED,     // the portal holds more rows: pg_conn_fetch or pg_conn_finish
    PG_EV_COMPLETE,      // a statement finished; text: its command tag ("SELECT 3")
    PG_EV_NOTICE,        // a notice or warning from the server
    PG_EV_ERROR,         // the request failed; notice has the server's fields
    PG_EV_DONE,          // the request is over: the session is free for the next one
} PgEventKind;

// Rows of one page, immutable once handed out. Cells are text (as the server writes them).
typedef struct PgPage {
    Arena *arena; // owns the page and its cells
    u32 rows, cols;
    Str *cells;  // rows * cols, row by row
    bool *nulls; // the same shape
    usize bytes; // of cell text
} PgPage;
void pg_page_free(PgPage *page);

typedef struct PgEvent {
    PgEventKind kind;
    u64 request;  // 0 for the session's own events
    Arena *arena; // owns text, columns and notice
    Str text;
    PgColumn *columns; // COLUMNS
    u32 column_count;
    PgPage *page;    // ROWS: owned by the event until taken (set it to NULL)
    PgNotice notice; // NOTICE, ERROR, and FAILED when the server said why
    bool has_notice;
    u32 statement;  // simple protocol: the result's statement, counted from 0
    u64 rows;       // COMPLETE: rows the command tag counts, else rows received
    bool truncated; // COMPLETE: rows were left out (memory cap, or the portal was closed)
    u64 elapsed_ns; // COMPLETE and DONE: since the request was sent
} PgEvent;
void pg_event_free(PgEvent *e);

typedef enum PgState {
    PG_STARTING, // startup and authentication
    PG_IDLE,     // ready, nothing running
    PG_BUSY,     // a request is running
    PG_PORTAL,   // a request's portal is open, waiting for fetch or finish
    PG_FAILED,   // never connected
    PG_CLOSED,   // was connected, is no more
} PgState;

typedef struct PgConn PgConn;

// Takes a copy of the password (len bytes; NULL when there is none) and wipes the caller's.
PgConn *pg_conn_new(const PgOptions *options, char *password, usize password_len);
void pg_conn_free(PgConn *c);
// Queues the StartupMessage.
void pg_conn_start(PgConn *c);
void pg_conn_feed(PgConn *c, const void *data, usize len);
// Bytes to send; the caller removes what it wrote (pg_conn_sent).
Str pg_conn_out(PgConn *c);
void pg_conn_sent(PgConn *c, usize n);
// The connection under it ended: what was running fails with `why`.
void pg_conn_eof(PgConn *c, const char *why);
PgState pg_conn_state(const PgConn *c);
bool pg_conn_next_event(PgConn *c, PgEvent *out);

// Requests: id is the caller's, carried by the events. The query is copied.
void pg_conn_run(PgConn *c, u64 id, const PgQuery *q);
void pg_conn_fetch(PgConn *c, u64 id);
void pg_conn_finish(PgConn *c, u64 id);
// Closes a portal left idle too long; call now and then.
void pg_conn_tick(PgConn *c, u64 now_ns);
// When the next tick has something to do, or 0.
u64 pg_conn_deadline(const PgConn *c);
// What a CancelRequest must name; false before the server said.
bool pg_conn_cancel_key(const PgConn *c, u32 *pid, u8 secret[256], usize *secret_len);
// A parameter the server reported (server_version, TimeZone...), or "".
Str pg_conn_parameter(const PgConn *c, const char *name);
// Ends the session politely: Terminate is queued.
void pg_conn_terminate(PgConn *c);

#endif
