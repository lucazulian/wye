// db/mysql: a MySQL or MariaDB session as a state machine (db/session.h). Headless, and
// without a socket.
//
// The client/server protocol 4.1 by hand: the greeting (handshake v10), TLS asked for with an
// SSLRequest (db.c then runs the handshake on the socket), mysql_native_password (SHA-1),
// caching_sha2_password (its fast path, and its full path over TLS or a Unix socket only: the
// other way needs RSA, which only OpenSSL would give, and OpenSSL is for TLS alone here), the
// server switching method, then COM_QUERY and its text results, several per statement when a
// procedure returns them. Statements run one at a time (DbScript); results are read whole.
//
// The decoders below take one packet's payload, never trust it, and return false on anything
// malformed. They are exposed for the tests and fuzz/fuzz_mysql.c.
#ifndef WYE_DB_MYSQL_H
#define WYE_DB_MYSQL_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "db/session.h"

extern const DbSessionOps k_mysql_session;

#define MY_MAX_FRAME 0xffffffu // a payload this long continues in the next frame

// Capability flags, as the protocol numbers them.
enum {
    MY_CLIENT_LONG_PASSWORD = 0x1,
    MY_CLIENT_FOUND_ROWS = 0x2,
    MY_CLIENT_LONG_FLAG = 0x4,
    MY_CLIENT_CONNECT_WITH_DB = 0x8,
    MY_CLIENT_PROTOCOL_41 = 0x200,
    MY_CLIENT_SSL = 0x800,
    MY_CLIENT_TRANSACTIONS = 0x2000,
    MY_CLIENT_SECURE_CONNECTION = 0x8000,
    MY_CLIENT_MULTI_STATEMENTS = 0x10000,
    MY_CLIENT_MULTI_RESULTS = 0x20000,
    MY_CLIENT_PS_MULTI_RESULTS = 0x40000,
    MY_CLIENT_PLUGIN_AUTH = 0x80000,
    MY_CLIENT_PLUGIN_AUTH_LENENC_DATA = 0x200000,
    MY_CLIENT_DEPRECATE_EOF = 0x1000000,
};

enum { MY_SERVER_MORE_RESULTS_EXISTS = 0x8 };

// --- frames ----------------------------------------------------------------------------

// Writes a payload as frames, from sequence id *seq on (advanced past them). A payload of
// MY_MAX_FRAME bytes or more is cut, and one that is a multiple of it ends with an empty frame.
void my_frames_write(ByteBuf *out, u8 *seq, Str payload);
// One whole payload from the start of `in`, its frames joined: 1 with *used bytes taken and
// *seq the id the next packet must carry, 0 when more bytes are needed, -1 when a frame
// carries another sequence id than *seq.
int my_frames_read(Str in, u8 *seq, ByteBuf *payload, usize *used);

// --- the encodings of the protocol ----------------------------------------------------

void my_put_lenenc(ByteBuf *b, u64 v);
void my_put_lenenc_str(ByteBuf *b, Str s);
// At *at, advanced past it. *null when it is 0xfb (SQL NULL in a row). False when malformed.
bool my_lenenc(Str p, usize *at, u64 *v, bool *null);
bool my_lenenc_str(Str p, usize *at, Str *out, bool *null);

// --- packets from the server -------------------------------------------------------------

typedef struct MyHandshake {
    Str version;
    u32 connection_id;
    u8 nonce[20];
    u32 capabilities;
    u8 charset;
    u16 status;
    Str plugin; // "" when the server names none
} MyHandshake;
bool my_decode_handshake(Str p, MyHandshake *out);

typedef struct MyOk {
    u64 affected, insert_id;
    u16 status, warnings;
    Str info;
} MyOk;
// 0x00, or 0xfe ending a result when CLIENT_DEPRECATE_EOF was agreed.
bool my_decode_ok(Str p, MyOk *out);

typedef struct MyErr {
    u16 code;
    char state[6]; // SQLSTATE; "HY000" when the server gives none
    Str message;
} MyErr;
bool my_decode_err(Str p, MyErr *out);
// 0xfe of fewer than 9 bytes (without CLIENT_DEPRECATE_EOF).
bool my_decode_eof(Str p, u16 *warnings, u16 *status);
// Whether a packet in the rows of a result is what ends them.
bool my_is_eof(Str p, bool deprecate_eof);

typedef struct MyColumn {
    Str schema, table, name;
    u16 charset;
    u32 length;
    u8 type;
    u16 flags;
    u8 decimals;
} MyColumn;
bool my_decode_column(Str p, MyColumn *out);
// A text row: count values, each a string or NULL. cells point into p.
bool my_decode_row(Str p, u32 count, Str *cells, bool *nulls);
// A server's AuthSwitchRequest (0xfe): the method and its data (the new nonce).
bool my_decode_auth_switch(Str p, Str *plugin, Str *data);

// The PostgreSQL type oid a column is shown as (db/session.h).
u32 my_type_oid(u8 type, u16 charset);

// --- authentication ----------------------------------------------------------------------

// SHA1(password) XOR SHA1(nonce + SHA1(SHA1(password))).
void my_scramble_native(u8 out[20], Str password, const u8 *nonce, usize nonce_len);
// SHA256(password) XOR SHA256(SHA256(SHA256(password)) + nonce).
void my_scramble_sha2(u8 out[32], Str password, const u8 *nonce, usize nonce_len);

#endif
