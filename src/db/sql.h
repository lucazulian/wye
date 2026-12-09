// db/sql: just enough of PostgreSQL's SQL to be safe with it. Headless.
//
// A tokenizer that knows comments (nested ones too), quoted strings in their three forms,
// quoted identifiers and dollar quotes; on it, splitting a script into statements, finding the
// statement under the cursor, and telling what kind of statement it is: one that only reads,
// one that sets up the session, or one that writes. That kind is what read-only data sources
// and the questions before dangerous statements go by. It is a first barrier, not a parser: a
// function called from a SELECT may write, which is why read-only sources are also enforced by
// the server (default_transaction_read_only).
//
// Identifiers and literals that Wye puts into SQL are always quoted by sql_quote_*.
#ifndef WYE_SQL_H
#define WYE_SQL_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

typedef enum SqlTokenKind {
    SQLT_END,
    SQLT_WORD,      // a keyword or an unquoted identifier
    SQLT_QUOTED_ID, // "Name"
    SQLT_STRING,    // 'text', E'text', U&'text', B'01', X'ff', $tag$text$tag$
    SQLT_NUMBER,
    SQLT_PARAM,    // $1
    SQLT_OPERATOR, // + - * / < > = ~ ! @ # % ^ & | ` ? and their combinations, ::
    SQLT_PUNCT,    // ( ) [ ] , ; . :
    SQLT_COMMENT,  // -- to the end of the line, /* nested */
    SQLT_SPACE,
    SQLT_UNTERMINATED, // a string, identifier or comment still open at the end of the text
} SqlTokenKind;

typedef struct SqlToken {
    SqlTokenKind kind;
    u32 start, end; // bytes of the text
} SqlToken;

// The token at `at`. Never fails: any byte belongs to some token.
SqlToken sql_token(Str text, u32 at);
// Whether a word token is this keyword, case-insensitively.
bool sql_is_word(Str text, SqlToken t, const char *keyword);

typedef struct SqlRange {
    u32 start, end; // the statement without the space around it, nor its ';'
} SqlRange;

// The statements of a script, in order; empty ones are left out. Returns how many there are
// (more than max may exist: only max are written).
u32 sql_split(Str text, SqlRange *out, u32 max);
// The statement to run for a cursor at `offset`: the one it is in, or, between statements, the
// one that ends just before it on the same line or the next one when there is none. False on
// a script with no statement.
bool sql_statement_at(Str text, u32 offset, SqlRange *out);

typedef enum SqlKind {
    SQL_EMPTY,   // only comments and space
    SQL_READ,    // SELECT, SHOW, EXPLAIN, VALUES, TABLE, WITH that only selects
    SQL_SESSION, // transaction control and settings that cannot change data
    SQL_WRITE,   // everything else
} SqlKind;

typedef struct SqlInfo {
    SqlKind kind;
    char verb[24];  // the first keyword, upper case: "SELECT", "DELETE", "CREATE"...
    bool dangerous; // DROP, TRUNCATE, ALTER, or UPDATE / DELETE without WHERE
    char why[96];   // what makes it dangerous, for the question
} SqlInfo;

SqlInfo sql_classify(Str statement);

// "name" with every '"' doubled.
Str sql_quote_ident(Arena *arena, Str name);
// E'text' with quotes and backslashes doubled, right whatever standard_conforming_strings is.
Str sql_quote_literal(Arena *arena, Str text);
// "schema"."name"
Str sql_qualified(Arena *arena, Str schema, Str name);

// A fragment typed into a grid's WHERE or ORDER BY field: one expression, nothing that could
// end the statement it goes into (no ';' outside quotes, parentheses balanced, nothing left
// open). False with a reason otherwise.
bool sql_fragment_ok(Str fragment, const char **why);

// The byte offset in `statement` of a character position the server reports (from 1).
u32 sql_position_offset(Str statement, u32 position);

#endif
