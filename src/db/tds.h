// db/tds: a SQL Server session (TDS 7.4) as a state machine (db/session.h). Headless, and
// without a socket.
//
// PRELOGIN says whether TLS is used; when it is, its handshake travels inside PRELOGIN packets
// (db.c carries it, DB_TLS_WRAPPED) and everything after it is TLS on the socket. LOGIN7 signs
// in with a SQL Server login. Requests are SQLBatch messages, one GO batch at a time
// (DbScript); their replies are token streams, read as they arrive: column descriptions, rows,
// DONE tokens with their row counts, errors and messages. Every value comes out as text, as
// SQL Server Management Studio writes it (see tds_value_text). Cancelling sends an attention
// message and waits for the server to acknowledge it.
//
// The decoders below are exposed for the tests and the fuzz target. Server bytes are hostile:
// a decoder returns failure on anything malformed, and the session then ends.
#ifndef WYE_DB_TDS_H
#define WYE_DB_TDS_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "db/session.h"

extern const DbSessionOps k_tds_session;

// --- packets -----------------------------------------------------------------------------

#define TDS_HEADER 8
#define TDS_PACKET_SIZE 4096        // asked for in LOGIN7
#define TDS_MAX_PACKET_SIZE 32767   // the most a server may choose
#define TDS_MAX_TOKEN_BYTES MB(256) // a single row or message larger than this ends the session

enum {
    TDS_SQL_BATCH = 0x01,
    TDS_REPLY = 0x04,
    TDS_ATTENTION = 0x06,
    TDS_LOGIN7 = 0x10,
    TDS_PRELOGIN = 0x12,
};
#define TDS_STATUS_EOM 0x01

// Appends a message as packets of `type`, each at most packet_size bytes with its header, the
// last one marked end of message. An empty message is one packet with no payload.
void tds_packets(ByteBuf *out, u8 type, const void *payload, usize len, u32 packet_size);

typedef struct TdsPacket {
    u8 type, status;
    Str payload; // points into the parser, valid until the next call
} TdsPacket;

typedef struct TdsParser {
    ByteBuf buf;
    usize at;
} TdsParser;

void tds_parser_feed(TdsParser *p, const void *data, usize len);
// 1 a packet, 0 more bytes are needed, -1 malformed (a length shorter than the header or
// longer than TDS_MAX_PACKET_SIZE).
int tds_parser_next(TdsParser *p, TdsPacket *out);
void tds_parser_free(TdsParser *p);

// --- PRELOGIN and LOGIN7 -----------------------------------------------------------------

enum { TDS_ENCRYPT_OFF = 0, TDS_ENCRYPT_ON = 1, TDS_ENCRYPT_NOT_SUP = 2, TDS_ENCRYPT_REQ = 3 };

// The payload of the client's PRELOGIN.
void tds_prelogin(ByteBuf *out, u8 encryption);
// The server's (or, for the fake, the client's) PRELOGIN: its ENCRYPTION byte, and VERSION.
bool tds_decode_prelogin(Str payload, u8 *encryption, u32 *version);

typedef struct TdsLogin {
    const char *host; // the client's machine
    const char *user, *password, *app, *server, *database;
    u32 packet_size;
} TdsLogin;

// The payload of LOGIN7, with the password scrambled.
void tds_login7(ByteBuf *out, const TdsLogin *login);
// LOGIN7's scrambling of the password's UTF-16 bytes: each byte's nibbles swapped, then XOR
// 0xA5. tds_unscramble undoes it (the fake server uses it).
void tds_scramble(u8 *bytes, usize n);
void tds_unscramble(u8 *bytes, usize n);

// The payload of a SQLBatch: ALL_HEADERS with the transaction descriptor, then the text as
// UTF-16LE (invalid UTF-8 becomes U+FFFD).
void tds_sql_batch(ByteBuf *out, Str sql, u64 transaction);

// UTF-16LE to UTF-8 (unpaired surrogates become U+FFFD), and back.
Str tds_utf16_to_utf8(Arena *arena, Str utf16);
void tds_utf8_to_utf16(ByteBuf *out, Str utf8);

// --- the token stream --------------------------------------------------------------------

enum {
    TDS_TOKEN_RETURNSTATUS = 0x79,
    TDS_TOKEN_COLMETADATA = 0x81,
    TDS_TOKEN_TABNAME = 0xA4,
    TDS_TOKEN_COLINFO = 0xA5,
    TDS_TOKEN_ORDER = 0xA9,
    TDS_TOKEN_ERROR = 0xAA,
    TDS_TOKEN_INFO = 0xAB,
    TDS_TOKEN_RETURNVALUE = 0xAC,
    TDS_TOKEN_LOGINACK = 0xAD,
    TDS_TOKEN_FEATUREEXTACK = 0xAE,
    TDS_TOKEN_ROW = 0xD1,
    TDS_TOKEN_NBCROW = 0xD2,
    TDS_TOKEN_ENVCHANGE = 0xE3,
    TDS_TOKEN_SESSIONSTATE = 0xE4,
    TDS_TOKEN_SSPI = 0xED,
    TDS_TOKEN_FEDAUTHINFO = 0xEE,
    TDS_TOKEN_DONE = 0xFD,
    TDS_TOKEN_DONEPROC = 0xFE,
    TDS_TOKEN_DONEINPROC = 0xFF,
};
enum { TDS_DONE_MORE = 0x01, TDS_DONE_ERROR = 0x02, TDS_DONE_COUNT = 0x10, TDS_DONE_ATTN = 0x20 };
enum {
    TDS_ENV_DATABASE = 1,
    TDS_ENV_PACKET_SIZE = 4,
    TDS_ENV_COLLATION = 7,
    TDS_ENV_BEGIN_TRAN = 8,
    TDS_ENV_COMMIT_TRAN = 9,
    TDS_ENV_ROLLBACK_TRAN = 10,
    TDS_ENV_TRAN_ENDED = 17,
};

#define TDS_MAX_COLUMNS 4096

// A column, from TYPE_INFO.
typedef struct TdsColumn {
    u8 type;     // the TDS type byte
    u32 max_len; // its declared length: 0xFFFF for (max), sent as PLP
    u8 precision, scale;
    u8 collation[5];
    Str name; // UTF-8, in the arena of the token
} TdsColumn;

typedef struct TdsToken {
    u8 type;
    // COLMETADATA (count 0 when the server sends none)
    TdsColumn *columns;
    u32 column_count;
    // ROW, NBCROW: one text per column (NULL: nulls[i]), in the arena
    Str *cells;
    bool *nulls;
    // DONE, DONEPROC, DONEINPROC
    u16 status, command;
    u64 rows;
    // ERROR, INFO
    u32 number, line;
    u8 state, severity;
    Str message, server, procedure; // UTF-8, in the arena
    // LOGINACK
    u32 tds_version;
    u8 version[4]; // major, minor, build high, build low
    Str program;
    // ENVCHANGE: its type; database, packet size: the new value as text; transactions: the
    // new descriptor (0 when it ended)
    u8 env;
    Str env_value;
    u64 transaction;
    // RETURNSTATUS
    i32 return_status;
} TdsToken;

// The next token of a reply, its texts in the arena. `columns` are those of the last
// COLMETADATA (rows are read with them); NULL before any. 1 a token (*used bytes long),
// 0 the token is not complete yet, -1 malformed or a token this client does not know.
int tds_token(Str data, const TdsColumn *columns, u32 column_count, Arena *arena, TdsToken *out,
              usize *used);

// The text of a value as SQL Server Management Studio writes it, from its bytes as they come
// in a row (without the length before them; PLP chunks already joined):
//   integers, bit as true and false, decimal and numeric with their scale, money with four
//   decimals, float and real in the fewest digits that read back the same, date as
//   YYYY-MM-DD, time and datetime2 with as many decimals as their scale, datetime with three,
//   smalldatetime with seconds of 00, datetimeoffset as local time and +hh:mm,
//   uniqueidentifier upper-case, binary as \x and hex (as PostgreSQL's bytea), nchar,
//   nvarchar, ntext and xml from UTF-16, char, varchar and text through code page 1252 or as
//   UTF-8 (by the collation; other code pages keep ASCII and replace the rest with U+FFFD).
// False when the bytes do not fit the type.
bool tds_value_text(const TdsColumn *column, Str raw, Arena *arena, Str *out);
// The PostgreSQL type oid of a column (DB_OID_*), which the grid and exports go by.
u32 tds_type_oid(const TdsColumn *column);

#endif
