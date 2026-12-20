// db/sqlite: a SQLite database through the sqlite3 program, as a session (db/session.h).
// Headless, and without a pipe of its own.
//
// No SQLite library is linked: db.c runs `sqlite3 -safe -batch -init /dev/null [-readonly] FILE`
// and this session talks to it as a person would, in text. It sets quote mode (every value
// written as an SQL literal), headers and `.changes on`, then sends one statement at a time,
// each followed by `.print` of a marker that carries a nonce of the session: what the program
// writes up to the marker is that statement's result, and what it wrote on stderr meanwhile
// (db.c hands stderr in before stdout) is its error. Values are read with a tokenizer that
// knows the literals of quote mode, so a string that holds newlines, or the marker's text, is
// still one value.
//
// What this way cannot do, and the documentation says:
//   - a result with no row has no column names: the program prints its header only before a
//     first row;
//   - cancelling sends SIGINT, which stops the statement and also ends the program, as it does
//     when it reads a pipe: the session is lost, and its open transaction rolled back;
//   - safe mode refuses ATTACH, load_extension(), writefile() and the dot-commands that reach
//     outside the database; a statement that tries ends the program too;
//   - the column types are those of the first row's values (SQLite's are per value);
//   - one row larger than max_result_bytes (and 1 MB more) ends the session.
#ifndef WYE_DB_SQLITE_H
#define WYE_DB_SQLITE_H

#include "base/arena.h"
#include "db/session.h"

extern const DbSessionOps k_sqlite_session;

typedef enum SqliteKind {
    SQLITE_NULL,
    SQLITE_INTEGER,
    SQLITE_REAL,
    SQLITE_TEXT,
    SQLITE_BLOB,
} SqliteKind;

// One line of quote mode (without its newline): values separated by commas, each NULL, a
// number, Inf, 'text', X'hex', or the forms the program writes text with control characters
// in: unistr('...') and replace(..., '\n', char(10)). Decoded into the arena: text as it is,
// reals in the shortest form that reads back the same, blobs as \x... (PostgreSQL's bytea).
// False when the line is not that, or has more than max values.
bool sqlite_parse_row(Str line, Arena *arena, Str *cells, bool *nulls, SqliteKind *kinds, u32 max,
                      u32 *count);
// A real as quote mode writes it (17 digits), in the shortest form that is the same double;
// Infinity and -Infinity as PostgreSQL writes them. The literal unchanged when it is not a
// number.
Str sqlite_real_text(Arena *arena, Str literal);

#endif
