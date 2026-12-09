// db/pg_proto: the PostgreSQL frontend/backend protocol, version 3.0, as pure functions.
// Headless, and nothing here touches a socket.
//
// What the client sends is built into a ByteBuf by the pg_msg_* functions. What the server sends
// is fed, in pieces of any size, to a PgParser, which hands out one whole message at a time;
// pg_decode_* then read the body of each kind. The server is not trusted: every length is
// checked against what is left, every count is bounded, and a stream that makes no sense is a
// failure that ends the connection, never an assertion.
//
// SCRAM-SHA-256 (RFC 5802, RFC 7677) and MD5 authentication are here too, on Wye's own hashes.
#ifndef WYE_PG_PROTO_H
#define WYE_PG_PROTO_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// The largest message accepted from the server. The protocol allows 1 GB; a row (one DataRow
// message) above this is refused, and the connection with it.
#define PG_MAX_MESSAGE MB(64)
// PostgreSQL cannot return more columns than this in one result.
#define PG_MAX_COLUMNS 1664
// Bind carries the number of parameters in 16 bits.
#define PG_MAX_PARAMS 65535

// --- messages the client sends -----------------------------------------------------------

void pg_msg_ssl_request(ByteBuf *out);
// params: name, value, name, value..., NULL. "user" is required; the rest are optional.
void pg_msg_startup(ByteBuf *out, const char *const *params);
void pg_msg_password(ByteBuf *out, Str password);
void pg_msg_sasl_initial(ByteBuf *out, Str mechanism, Str data);
void pg_msg_sasl_response(ByteBuf *out, Str data);
// The simple protocol: one or more statements, every row of every result.
void pg_msg_query(ByteBuf *out, Str sql);
// The extended protocol. Parameters are sent as text, their types left to the server; results
// come back as text.
void pg_msg_parse(ByteBuf *out, Str statement, Str sql);
// values[i] is ignored when nulls[i]; nulls may be NULL. count <= PG_MAX_PARAMS.
void pg_msg_bind(ByteBuf *out, Str portal, Str statement, const Str *values, const bool *nulls,
                 u32 count);
void pg_msg_describe(ByteBuf *out, char kind, Str name); // kind 'S' statement, 'P' portal
// max_rows 0: all of them.
void pg_msg_execute(ByteBuf *out, Str portal, u32 max_rows);
void pg_msg_flush(ByteBuf *out);
void pg_msg_sync(ByteBuf *out);
void pg_msg_close(ByteBuf *out, char kind, Str name);
void pg_msg_copy_fail(ByteBuf *out, Str reason);
void pg_msg_terminate(ByteBuf *out);
// Sent alone, on a connection of its own, to stop what the other one is running.
void pg_msg_cancel(ByteBuf *out, u32 pid, Str secret);

// --- messages the server sends -----------------------------------------------------------

typedef struct PgParser {
    ByteBuf buf;
    usize start; // where the next message begins in buf
    bool failed;
    char error[160];
} PgParser;

typedef struct PgMsg {
    char type; // 'R', 'S', 'K', 'Z', 'T', 'D', 'C', 'E', 'N'...
    Str body;  // after the type and length; valid until the next feed or next
} PgMsg;

void pg_parser_init(PgParser *p);
void pg_parser_free(PgParser *p);
void pg_parser_feed(PgParser *p, const void *data, usize len);
// 1 with the next whole message in *out, 0 when more bytes are needed, -1 when the stream is
// not the protocol (p->error says why; it stays failed).
int pg_parser_next(PgParser *p, PgMsg *out);
// Bytes received and not yet handed out.
usize pg_parser_pending(const PgParser *p);

// 'R'. code 0 ok, 3 cleartext, 5 MD5 (data: the 4-byte salt), 10 SASL (data: the mechanisms,
// each ended by a NUL), 11 SASL continue, 12 SASL final.
typedef struct PgAuth {
    u32 code;
    Str data;
} PgAuth;
bool pg_decode_auth(Str body, PgAuth *out);
// 'S': a parameter of the session (server_version, TimeZone...).
bool pg_decode_parameter(Str body, Str *name, Str *value);
// 'K': what a CancelRequest must name. The secret is 4 bytes in 3.0 and up to 256 after.
bool pg_decode_backend_key(Str body, u32 *pid, Str *secret);
// 'Z': 'I' idle, 'T' in a transaction, 'E' in a failed one.
bool pg_decode_ready(Str body, char *status);

typedef struct PgColumn {
    Str name;
    u32 table_oid; // 0 when it is not a column of a table
    u16 attnum;    // its number in that table
    u32 type_oid;
    i16 type_size;
    i32 type_mod;
    u16 format; // 0 text, 1 binary
} PgColumn;
// 'T'. The names are copied into the arena.
bool pg_decode_row_description(Str body, Arena *arena, PgColumn **columns, u32 *count);
// 'D'. cells and nulls have room for `count` (the RowDescription's); a row with another number
// of fields is refused. The cells point into body.
bool pg_decode_data_row(Str body, u32 count, Str *cells, bool *nulls);
// 'C': "SELECT 3", "UPDATE 12", "CREATE TABLE"...
bool pg_decode_command_complete(Str body, Str *tag);
// The number at the end of a command tag ("INSERT 0 5" -> 5); false when there is none.
bool pg_tag_rows(Str tag, u64 *rows);

// 'E' and 'N': the fields PostgreSQL documents, those Wye shows. Missing ones are empty.
typedef struct PgNotice {
    Str severity; // the untranslated one (V) when the server sends it, else S
    Str code;     // SQLSTATE
    Str message, detail, hint, where;
    Str schema, table, column, constraint;
    u32 position; // in the statement, characters from 1; 0 when absent
} PgNotice;
// The strings point into body.
bool pg_decode_notice(Str body, PgNotice *out);
// 'v': the server speaks an older minor version, and these options were not recognised.
bool pg_decode_negotiate(Str body, u32 *minor, u32 *unrecognised);

// --- authentication ----------------------------------------------------------------------

// The answer to an MD5 challenge: "md5" followed by 32 hexadecimal digits, NUL-terminated.
void pg_md5_password(char out[36], Str user, Str password, const u8 salt[4]);

typedef struct PgScram {
    char nonce[64];          // the client's part of the nonce
    char first_bare[200];    // client-first-message-bare, kept for the signature
    u8 server_signature[32]; // what the server must prove at the end
    int step;                // 0 not started, 1 first sent, 2 final sent, 3 verified
} PgScram;

// The client-first-message (gs2 header included). PostgreSQL ignores the user name, which goes
// empty; nonce NULL means a random one (tests give the RFC's).
Str pg_scram_first(PgScram *s, Arena *arena, Str user, const char *nonce);
// From the server-first-message, the client-final-message with its proof. False, with a
// message, when the server's message is malformed, its nonce does not extend ours, or its
// iteration count is outside 1..1,000,000.
bool pg_scram_final(PgScram *s, Arena *arena, Str server_first, Str password, Str *client_final,
                    char *error, usize error_cap);
// Checks the server-final-message: the server must know the password too.
bool pg_scram_verify(PgScram *s, Str server_final, char *error, usize error_cap);
void pg_scram_wipe(PgScram *s);

#endif
