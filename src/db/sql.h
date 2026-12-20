// db/sql: just enough of the SQL of each database Wye talks to to be safe with it. Headless.
//
// A tokenizer that knows each dialect's comments, quoted strings and quoted identifiers
// (PostgreSQL's dollar quotes and E'' strings, MySQL's backticks, # comments and backslash
// escapes, SQL Server's [brackets] and N'' strings, SQLite's three ways of quoting a name); on
// it, splitting a script into statements (MySQL's DELIMITER, SQL Server's GO, the bodies of
// PostgreSQL's BEGIN ATOMIC and SQLite's triggers), finding the statement under the cursor,
// and telling what kind of statement it is: one that only reads, one that sets up the session,
// or one that writes. That kind is what read-only data sources and the questions before
// dangerous statements go by. It is a first barrier, not a parser: a function called from a
// SELECT may write, which is why read-only sources are also enforced by the server where the
// server can (see documentation/data-sources.md).
//
// Identifiers and literals that Wye puts into SQL are always quoted by sql_quote_*, in the
// dialect of the server they go to.
#ifndef WYE_SQL_H
#define WYE_SQL_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

typedef enum SqlDialect {
    SQL_POSTGRES,
    SQL_MYSQL, // MySQL and MariaDB
    SQL_SQLSERVER,
    SQL_SQLITE,
    SQL_DIALECT_COUNT
} SqlDialect;

typedef enum SqlTokenKind {
    SQLT_END,
    SQLT_WORD,      // a keyword or an unquoted identifier
    SQLT_QUOTED_ID, // "Name", `Name` (MySQL, SQLite), [Name] (SQL Server, SQLite)
    SQLT_STRING,    // 'text', E'text', U&'text', B'01', X'ff', N'text', $tag$text$tag$
    SQLT_NUMBER,
    SQLT_PARAM,    // $1
    SQLT_OPERATOR, // + - * / < > = ~ ! @ # % ^ & | ` ? and their combinations, ::
    SQLT_PUNCT,    // ( ) [ ] , ; . :
    SQLT_COMMENT,  // -- to the end of the line, /* nested */ (where the dialect nests), # (MySQL)
    SQLT_SPACE,
    SQLT_UNTERMINATED, // a string, identifier or comment still open at the end of the text
} SqlTokenKind;

typedef struct SqlToken {
    SqlTokenKind kind;
    u32 start, end; // bytes of the text
} SqlToken;

// The token at `at`. Never fails: any byte belongs to some token.
SqlToken sql_token(SqlDialect d, Str text, u32 at);
// Whether a word token is this keyword, case-insensitively.
bool sql_is_word(Str text, SqlToken t, const char *keyword);

typedef struct SqlRange {
    u32 start, end; // the statement without the space around it, nor its ';'
} SqlRange;

// The statements of a script, in order; empty ones are left out. Returns how many there are
// (more than max may exist: only max are written). MySQL's DELIMITER lines and SQL Server's GO
// lines end statements and are not statements themselves.
u32 sql_split(SqlDialect d, Str text, SqlRange *out, u32 max);
// SQL Server's batches: the text between GO lines, each sent to the server whole, since the
// variables a batch declares live until its end. Other dialects: the statements.
u32 sql_split_batches(SqlDialect d, Str text, SqlRange *out, u32 max);
// The statement to run for a cursor at `offset`: the one it is in, or, between statements, the
// one that ends just before it on the same line or the next one when there is none. False on
// a script with no statement.
bool sql_statement_at(SqlDialect d, Str text, u32 offset, SqlRange *out);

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

SqlInfo sql_classify(SqlDialect d, Str statement);

// "name" with every '"' doubled (PostgreSQL, SQLite), `name` (MySQL), [name] (SQL Server).
Str sql_quote_ident(Arena *arena, SqlDialect d, Str name);
// A string literal whatever the server's settings: E'text' with quotes and backslashes doubled
// (PostgreSQL, whatever standard_conforming_strings is), N'text' (SQL Server), 'text' (SQLite,
// and MySQL when there is no backslash), _utf8mb4 X'hex' (MySQL with a backslash, which means
// something else with NO_BACKSLASH_ESCAPES). NUL bytes are left out.
Str sql_quote_literal(Arena *arena, SqlDialect d, Str text);
// "schema"."name", quoted for the dialect.
Str sql_qualified(Arena *arena, SqlDialect d, Str schema, Str name);
// The query with its $1, $2... replaced by the values as literals (NULL where nulls[i]), for
// the servers that are sent text only. Placeholders inside strings, names and comments are left
// alone; one with no value is left as it is, and the server refuses it.
Str sql_bind(Arena *arena, SqlDialect d, Str sql, const Str *values, const bool *nulls, u32 count);

// A fragment typed into a grid's WHERE or ORDER BY field: one expression, nothing that could
// end the statement it goes into (no ';' outside quotes, parentheses balanced, nothing left
// open). False with a reason otherwise.
bool sql_fragment_ok(SqlDialect d, Str fragment, const char **why);

// The byte offset in `statement` of a character position the server reports (from 1).
u32 sql_position_offset(Str statement, u32 position);

#endif
