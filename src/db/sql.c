#include "db/sql.h"
#include "base/array.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- tokens ----------------------------------------------------------------------------

static bool is_space(u8 c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool is_digit(u8 c) {
    return c >= '0' && c <= '9';
}

// Bytes above 127 are letters to PostgreSQL's lexer, so identifiers in any script work.
static bool is_ident_start(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 128;
}

static bool is_ident_char(u8 c) {
    return is_ident_start(c) || is_digit(c) || c == '$';
}

static bool is_op_char(u8 c) {
    return c && strchr("+-*/<>=~!@#%^&|`?", c) != NULL;
}

// A quoted run that ends at `quote` (doubled, it stands for itself). With `backslash`, a
// backslash escapes the next byte, as in E'...'.
static SqlToken quoted(Str text, u32 start, u32 open_len, char quote, bool backslash,
                       SqlTokenKind kind) {
    const u8 *p = (const u8 *)text.ptr;
    u32 i = start + open_len;
    while (i < text.len) {
        if (backslash && p[i] == '\\') {
            i += 2;
            continue;
        }
        if (p[i] == (u8)quote) {
            if (i + 1 < text.len && p[i + 1] == (u8)quote) {
                i += 2;
                continue;
            }
            return (SqlToken){kind, start, i + 1};
        }
        i++;
    }
    return (SqlToken){SQLT_UNTERMINATED, start, (u32)text.len};
}

// "$tag$" at i: the length of the tag with both dollars, or 0 when it is not one.
static u32 dollar_tag(Str text, u32 i) {
    const u8 *p = (const u8 *)text.ptr;
    if (i >= text.len || p[i] != '$') return 0;
    u32 k = i + 1;
    if (k < text.len && is_digit(p[k])) return 0; // $1 is a parameter
    while (k < text.len && (is_ident_start(p[k]) || is_digit(p[k]))) k++;
    if (k < text.len && p[k] == '$') return k + 1 - i;
    return 0;
}

// A /* comment */ from i: nested where the dialect nests them (PostgreSQL, SQL Server).
static SqlToken block_comment(Str text, u32 at, bool nests) {
    const u8 *p = (const u8 *)text.ptr;
    u32 n = (u32)text.len, i = at;
    u32 depth = 0;
    while (i + 1 < n) {
        if (p[i] == '/' && p[i + 1] == '*' && (nests || depth == 0)) {
            depth++;
            i += 2;
        } else if (p[i] == '*' && p[i + 1] == '/') {
            i += 2;
            if (--depth == 0) return (SqlToken){SQLT_COMMENT, at, i};
        } else {
            i++;
        }
    }
    return (SqlToken){SQLT_UNTERMINATED, at, n};
}

static SqlToken line_comment(Str text, u32 at) {
    const u8 *p = (const u8 *)text.ptr;
    u32 i = at;
    // To the end of the line as the server sees it: a carriage return ends one too.
    while (i < text.len && p[i] != '\n' && p[i] != '\r') i++;
    return (SqlToken){SQLT_COMMENT, at, i};
}

// What only one dialect has, or 0 length when the text at `at` is not one of those.
static SqlToken dialect_token(SqlDialect d, Str text, u32 at) {
    const u8 *p = (const u8 *)text.ptr;
    u32 n = (u32)text.len;
    u8 c = p[at];
    u8 next = at + 1 < n ? p[at + 1] : 0;
    switch (d) {
    case SQL_POSTGRES:
        // Prefixed strings: E'..' takes backslash escapes; B'..', X'..', N'..' and U&'..' do not.
        if (next == '\'') {
            if (c == 'E' || c == 'e') return quoted(text, at, 2, '\'', true, SQLT_STRING);
            if (strchr("BbXxNn", c)) return quoted(text, at, 2, '\'', false, SQLT_STRING);
        }
        if ((c == 'U' || c == 'u') && next == '&' && at + 2 < n) {
            if (p[at + 2] == '\'') return quoted(text, at, 3, '\'', false, SQLT_STRING);
            if (p[at + 2] == '"') return quoted(text, at, 3, '"', false, SQLT_QUOTED_ID);
        }
        break;
    case SQL_MYSQL:
        // Strings in either quote take backslash escapes (unless NO_BACKSLASH_ESCAPES, where a
        // backslash before a quote would end the string one character early: Wye then sees
        // one string run into the next, which is safe for splitting). "--" is a comment only
        // before a space, as the server reads it.
        if (c == '#') return line_comment(text, at);
        if (c == '-' && next == '-' && (at + 2 >= n || p[at + 2] <= ' '))
            return line_comment(text, at);
        if (c == '\'') return quoted(text, at, 1, '\'', true, SQLT_STRING);
        if (c == '"') return quoted(text, at, 1, '"', true, SQLT_STRING);
        if (c == '`') return quoted(text, at, 1, '`', false, SQLT_QUOTED_ID);
        if (next == '\'' && strchr("BbXxNn", c))
            return quoted(text, at, 2, '\'', true, SQLT_STRING);
        break;
    case SQL_SQLSERVER:
        if (c == '[') return quoted(text, at, 1, ']', false, SQLT_QUOTED_ID);
        if ((c == 'N' || c == 'n') && next == '\'')
            return quoted(text, at, 2, '\'', false, SQLT_STRING);
        break;
    case SQL_SQLITE:
        if (c == '[') {
            // No escape inside brackets: the name ends at the first ']'.
            for (u32 i = at + 1; i < n; i++)
                if (p[i] == ']') return (SqlToken){SQLT_QUOTED_ID, at, i + 1};
            return (SqlToken){SQLT_UNTERMINATED, at, n};
        }
        if (c == '`') return quoted(text, at, 1, '`', false, SQLT_QUOTED_ID);
        if ((c == 'X' || c == 'x') && next == '\'')
            return quoted(text, at, 2, '\'', false, SQLT_STRING);
        break;
    default:
        break;
    }
    return (SqlToken){SQLT_END, at, at};
}

SqlToken sql_token(SqlDialect d, Str text, u32 at) {
    const u8 *p = (const u8 *)text.ptr;
    u32 n = (u32)text.len;
    if (at >= n) return (SqlToken){SQLT_END, n, n};
    u8 c = p[at];
    u32 i = at;
    if (is_space(c)) {
        while (i < n && is_space(p[i])) i++;
        return (SqlToken){SQLT_SPACE, at, i};
    }
    SqlToken special = dialect_token(d, text, at);
    if (special.end > at) return special;
    if (c == '-' && i + 1 < n && p[i + 1] == '-' && d != SQL_MYSQL) return line_comment(text, at);
    if (c == '/' && i + 1 < n && p[i + 1] == '*')
        return block_comment(text, at, d == SQL_POSTGRES || d == SQL_SQLSERVER);
    if (c == '\'') return quoted(text, at, 1, '\'', false, SQLT_STRING);
    if (c == '"') return quoted(text, at, 1, '"', false, SQLT_QUOTED_ID);
    if (c == '$') {
        u32 tag = d == SQL_POSTGRES ? dollar_tag(text, at) : 0;
        if (tag) {
            Str t = {text.ptr + at, tag};
            for (u32 k = at + tag; k + tag <= n; k++)
                if (p[k] == '$' && !memcmp(p + k, t.ptr, tag))
                    return (SqlToken){SQLT_STRING, at, k + tag};
            return (SqlToken){SQLT_UNTERMINATED, at, n};
        }
        if (i + 1 < n && is_digit(p[i + 1])) {
            i++;
            while (i < n && is_digit(p[i])) i++;
            return (SqlToken){SQLT_PARAM, at, i};
        }
    }
    if (is_ident_start(c)) {
        while (i < n && is_ident_char(p[i])) i++;
        return (SqlToken){SQLT_WORD, at, i};
    }
    if (is_digit(c) || (c == '.' && i + 1 < n && is_digit(p[i + 1]))) {
        while (i < n && (is_digit(p[i]) || p[i] == '_')) i++;
        if (i < n && p[i] == '.' && !(i + 1 < n && p[i + 1] == '.')) {
            i++;
            while (i < n && (is_digit(p[i]) || p[i] == '_')) i++;
        }
        if (i < n && (p[i] == 'e' || p[i] == 'E')) {
            u32 k = i + 1;
            if (k < n && (p[k] == '+' || p[k] == '-')) k++;
            if (k < n && is_digit(p[k])) {
                i = k;
                while (i < n && is_digit(p[i])) i++;
            }
        }
        // 0x1f, 0o17, 0b101 (PostgreSQL 16)
        while (i < n && (is_ident_char(p[i]))) i++;
        return (SqlToken){SQLT_NUMBER, at, i};
    }
    if (c == ':' && i + 1 < n && p[i + 1] == ':') return (SqlToken){SQLT_OPERATOR, at, at + 2};
    if (strchr("()[],;.:", c) && c) return (SqlToken){SQLT_PUNCT, at, at + 1};
    if (is_op_char(c)) {
        // An operator never holds the start of a comment.
        while (i < n && is_op_char(p[i]) &&
               !(i + 1 < n &&
                 ((p[i] == '-' && p[i + 1] == '-') || (p[i] == '/' && p[i + 1] == '*'))) &&
               !(d == SQL_MYSQL && p[i] == '#'))
            i++;
        if (i == at) i++;
        return (SqlToken){SQLT_OPERATOR, at, i};
    }
    // Anything else is one byte on its own; the server will say what it thinks of it.
    return (SqlToken){SQLT_OPERATOR, at, at + 1};
}

bool sql_is_word(Str text, SqlToken t, const char *keyword) {
    if (t.kind != SQLT_WORD) return false;
    usize len = strlen(keyword);
    if (t.end - t.start != len) return false;
    for (usize i = 0; i < len; i++) {
        char a = text.ptr[t.start + i], b = keyword[i];
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return false;
    }
    return true;
}

static bool significant(SqlToken t) {
    return t.kind != SQLT_SPACE && t.kind != SQLT_COMMENT;
}

static bool is_punct(Str text, SqlToken t, char c) {
    return t.kind == SQLT_PUNCT && text.ptr[t.start] == c;
}

// --- statements ------------------------------------------------------------------------

typedef struct Piece {
    SqlRange range;
    u32 stop; // the ';' that ends it, or the end of its last token
} Piece;

// Whether a word token is alone on its line (but for what may follow it on the line, which
// `rest_ok` judges), and where that line ends.
static bool alone_on_line(Str text, SqlToken t, u32 *line_end, bool digits_after) {
    for (u32 k = t.start; k > 0 && text.ptr[k - 1] != '\n'; k--)
        if (!is_space((u8)text.ptr[k - 1])) return false;
    u32 e = t.end;
    while (e < text.len && text.ptr[e] != '\n') {
        u8 c = (u8)text.ptr[e];
        if (!is_space(c) && !(digits_after && is_digit(c))) return false;
        e++;
    }
    *line_end = e;
    return true;
}

// MySQL's DELIMITER line: the new delimiter is the first word after it.
static bool delimiter_line(Str text, SqlToken t, u32 *line_end, Str *delim) {
    if (!sql_is_word(text, t, "DELIMITER")) return false;
    u32 e = t.end;
    while (e < text.len && text.ptr[e] != '\n') e++;
    Str rest = str_trim((Str){text.ptr + t.end, e - t.end});
    usize n = 0;
    while (n < rest.len && !is_space((u8)rest.ptr[n])) n++;
    if (!n || t.end >= text.len || !is_space((u8)text.ptr[t.end])) return false;
    *delim = (Str){rest.ptr, n};
    *line_end = e;
    return true;
}

// Where a custom delimiter starts within a token, or the token's end when it does not.
static u32 delimiter_in(Str text, SqlToken t, Str delim) {
    for (u32 k = t.start; k < t.end; k++)
        if (k + delim.len <= text.len && !memcmp(text.ptr + k, delim.ptr, delim.len)) return k;
    return t.end;
}

static bool quoted_kind(SqlTokenKind k) {
    return k == SQLT_STRING || k == SQLT_QUOTED_ID || k == SQLT_COMMENT || k == SQLT_UNTERMINATED;
}

// The statements of a script, into out when there is room. A ';' ends a statement only outside
// parentheses and outside a body whose statements have their own: PostgreSQL's BEGIN ATOMIC
// ... END, a SQLite trigger's BEGIN ... END, and SQL Server's BEGIN ... END blocks. MySQL's
// DELIMITER changes what ends a statement; SQL Server's GO always ends one. With `batches`,
// SQL Server's statements end only at GO.
static u32 split(SqlDialect d, Str text, Piece *out, u32 max, bool batches) {
    u32 count = 0, at = 0;
    i32 depth = 0;
    u32 blocks = 0, cases = 0;
    bool open = false, trigger = false;
    Str delim = S(";");
    Piece cur = {{0, 0}, 0};
    SqlToken first = {SQLT_END, 0, 0}; // the statement's first token
    SqlToken prev = {SQLT_END, 0, 0};  // the token before, within the statement
    for (;;) {
        SqlToken t = sql_token(d, text, at);
        u32 stop = t.start, resume = t.end, line_end = 0;
        bool ends = t.kind == SQLT_END;
        if (!ends && d == SQL_MYSQL && !open && delimiter_line(text, t, &line_end, &delim)) {
            at = line_end;
            continue;
        }
        if (!ends && d == SQL_SQLSERVER && sql_is_word(text, t, "GO") &&
            alone_on_line(text, t, &line_end, true)) {
            ends = true;
            resume = line_end;
        } else if (!ends && d == SQL_MYSQL && !str_eq(delim, S(";"))) {
            u32 hit = quoted_kind(t.kind) ? t.end : delimiter_in(text, t, delim);
            if (hit < t.end) {
                ends = true;
                stop = hit;
                resume = hit + (u32)delim.len;
                t.end = hit; // what comes before the delimiter in the token is the statement's
            }
        } else if (!ends && is_punct(text, t, ';') && depth <= 0 && blocks == 0 &&
                   !(batches && d == SQL_SQLSERVER)) {
            ends = true;
        }
        if (ends) {
            if (t.end > t.start && t.start < stop && significant(t)) { // a token cut by a delimiter
                if (!open) cur.range.start = t.start;
                open = true;
                cur.range.end = stop;
            }
            if (open) {
                cur.stop = t.kind == SQLT_END ? cur.range.end : stop;
                if (count < max) out[count] = cur;
                count++;
            }
            if (t.kind == SQLT_END) break;
            open = trigger = false;
            depth = 0;
            blocks = cases = 0;
            prev = first = (SqlToken){SQLT_END, 0, 0};
            at = resume;
            continue;
        }
        if (significant(t)) {
            if (!open) {
                open = true;
                cur.range.start = t.start;
                first = t;
            }
            cur.range.end = t.end;
            if (is_punct(text, t, '(')) depth++;
            if (is_punct(text, t, ')')) depth--;
            if (d == SQL_POSTGRES && sql_is_word(text, t, "ATOMIC") &&
                sql_is_word(text, prev, "BEGIN"))
                blocks++;
            if (d == SQL_SQLITE && sql_is_word(text, first, "CREATE") &&
                sql_is_word(text, t, "TRIGGER"))
                trigger = true;
            if (d == SQL_SQLITE && trigger && sql_is_word(text, t, "BEGIN")) blocks++;
            // BEGIN TRANSACTION starts a transaction; any other BEGIN, a block.
            if (d == SQL_SQLSERVER && sql_is_word(text, prev, "BEGIN") &&
                !sql_is_word(text, t, "TRAN") && !sql_is_word(text, t, "TRANSACTION") &&
                !sql_is_word(text, t, "DISTRIBUTED") && !is_punct(text, t, ';'))
                blocks++;
            if (blocks && sql_is_word(text, t, "CASE")) cases++;
            if (blocks && sql_is_word(text, t, "END")) {
                if (cases)
                    cases--;
                else
                    blocks--;
            }
            prev = t;
        }
        at = t.end;
    }
    return count;
}

u32 sql_split(SqlDialect d, Str text, SqlRange *out, u32 max) {
    u32 n = split(d, text, NULL, 0, false);
    if (!out || !max || !n) return n;
    Piece *all = malloc(sizeof(Piece) * n);
    if (!all) return 0;
    split(d, text, all, n, false);
    for (u32 k = 0; k < n && k < max; k++) out[k] = all[k].range;
    free(all);
    return n;
}

u32 sql_split_batches(SqlDialect d, Str text, SqlRange *out, u32 max) {
    u32 n = split(d, text, NULL, 0, true);
    if (!out || !max || !n) return n;
    Piece *all = malloc(sizeof(Piece) * n);
    if (!all) return 0;
    split(d, text, all, n, true);
    for (u32 k = 0; k < n && k < max; k++) out[k] = all[k].range;
    free(all);
    return n;
}

bool sql_statement_at(SqlDialect d, Str text, u32 offset, SqlRange *out) {
    u32 n = split(d, text, NULL, 0, false);
    if (!n) return false;
    Piece *all = malloc(sizeof(Piece) * n);
    if (!all) return false;
    split(d, text, all, n, false);
    i64 pick = -1;
    for (u32 i = 0; i < n && pick < 0; i++)
        if (offset >= all[i].range.start && offset <= all[i].stop + 1) pick = i;
    // After a statement, on the rest of its line.
    for (u32 i = n; i-- > 0 && pick < 0;) {
        if (all[i].stop >= offset) continue;
        bool same_line = true;
        for (u32 k = all[i].stop; k < offset && k < text.len; k++)
            if (text.ptr[k] == '\n') same_line = false;
        if (same_line) pick = i;
        break;
    }
    for (u32 i = 0; i < n && pick < 0; i++)
        if (all[i].range.start > offset) pick = i;
    if (pick < 0) pick = n - 1;
    *out = all[pick].range;
    free(all);
    return true;
}

// --- kinds -----------------------------------------------------------------------------

// The significant tokens of a statement, from `at`.
typedef struct Walker {
    SqlDialect d;
    Str text;
    u32 at;
} Walker;

static SqlToken next_sig(Walker *w) {
    for (;;) {
        SqlToken t = sql_token(w->d, w->text, w->at);
        w->at = t.end;
        if (significant(t)) return t;
    }
}

static void upper_word(Str text, SqlToken t, char *out, usize cap) {
    usize n = MIN((usize)(t.end - t.start), cap - 1);
    for (usize i = 0; i < n; i++) {
        char c = text.ptr[t.start + i];
        out[i] = c >= 'a' && c <= 'z' ? (char)(c - 32) : c;
    }
    out[n] = 0;
}

static bool word_contains(Str text, SqlToken t, const char *part) {
    if (t.kind != SQLT_WORD && t.kind != SQLT_QUOTED_ID && t.kind != SQLT_STRING) return false;
    char buf[128];
    usize n = MIN((usize)(t.end - t.start), sizeof buf - 1);
    for (usize i = 0; i < n; i++) {
        char c = text.ptr[t.start + i];
        buf[i] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    }
    buf[n] = 0;
    return strstr(buf, part) != NULL;
}

// UPDATE and DELETE where they start a statement (or a part of WITH): is there a WHERE at the
// same depth before the part ends? The verb's own position is given as a token.
static bool has_where(SqlDialect d, Str text, SqlToken verb) {
    Walker w = {d, text, verb.end};
    i32 depth = 0;
    for (;;) {
        SqlToken t = next_sig(&w);
        if (t.kind == SQLT_END) return false;
        if (is_punct(text, t, '(')) depth++;
        if (is_punct(text, t, ')') && --depth < 0) return false;
        if (depth == 0 && sql_is_word(text, t, "WHERE")) return true;
        if (depth == 0 && is_punct(text, t, ';')) return false;
    }
}

static SqlInfo classify_from(SqlDialect d, Str text, u32 at, int nesting);

// EXPLAIN runs its statement only with ANALYZE; then it is what that statement is.
static SqlInfo classify_explain(Str text, Walker *w, int nesting) {
    SqlInfo info = {.kind = SQL_READ};
    bool analyze = false;
    u32 rest = w->at;
    SqlToken t = next_sig(w);
    if (is_punct(text, t, '(')) {
        i32 depth = 1;
        while (depth > 0) {
            t = next_sig(w);
            if (t.kind == SQLT_END) return info;
            if (is_punct(text, t, '(')) depth++;
            if (is_punct(text, t, ')')) depth--;
            if (depth == 1 &&
                (sql_is_word(text, t, "ANALYZE") || sql_is_word(text, t, "ANALYSE"))) {
                Walker peek = *w;
                SqlToken v = next_sig(&peek);
                analyze = !(sql_is_word(text, v, "FALSE") || sql_is_word(text, v, "OFF") ||
                            (v.kind == SQLT_NUMBER && text.ptr[v.start] == '0'));
            }
        }
        rest = w->at;
    } else {
        while (sql_is_word(text, t, "ANALYZE") || sql_is_word(text, t, "ANALYSE") ||
               sql_is_word(text, t, "VERBOSE")) {
            if (!sql_is_word(text, t, "VERBOSE")) analyze = true;
            rest = w->at;
            t = next_sig(w);
        }
    }
    if (!analyze) return info;
    SqlInfo inner = classify_from(w->d, text, rest, nesting + 1);
    snprintf(inner.verb, sizeof inner.verb, "EXPLAIN");
    if (inner.kind == SQL_EMPTY) inner.kind = SQL_READ;
    return inner;
}

static bool any_word(Str text, SqlToken t, const char *const *words, usize n) {
    for (usize i = 0; i < n; i++)
        if (sql_is_word(text, t, words[i])) return true;
    return false;
}

// The first word's kind in a dialect: 1 reads, 2 sets up the session, 0 neither.
static int verb_kind(SqlDialect d, Str text, SqlToken first, Walker after) {
    static const char *const reads[] = {"SELECT", "VALUES", "TABLE", "SHOW", "WITH"};
    static const char *const session[] = {
        "BEGIN",     "START",   "COMMIT", "END",     "ROLLBACK", "ABORT",
        "SAVEPOINT", "RELEASE", "SET",    "RESET",   "DISCARD",  "DEALLOCATE",
        "FETCH",     "MOVE",    "CLOSE",  "DECLARE", "PREPARE",
    };
    static const char *const mysql_reads[] = {"SELECT", "VALUES",   "TABLE", "SHOW",
                                              "WITH",   "DESCRIBE", "DESC",  "HELP"};
    static const char *const mysql_session[] = {"BEGIN",      "START",   "COMMIT", "ROLLBACK",
                                                "SAVEPOINT",  "RELEASE", "SET",    "USE",
                                                "DEALLOCATE", "PREPARE", "XA"};
    static const char *const mssql_reads[] = {"SELECT", "WITH", "PRINT", "RAISERROR", "THROW"};
    static const char *const mssql_session[] = {"COMMIT", "ROLLBACK",  "SAVE",  "SET",
                                                "USE",    "DECLARE",   "FETCH", "OPEN",
                                                "CLOSE",  "DEALLOCATE"};
    static const char *const sqlite_reads[] = {"SELECT", "VALUES", "WITH"};
    static const char *const sqlite_session[] = {"BEGIN",     "COMMIT",  "END",   "ROLLBACK",
                                                 "SAVEPOINT", "RELEASE", "DETACH"};
    // PRAGMAs that only report, even with an argument in parentheses.
    static const char *const sqlite_read_pragmas[] = {
        "table_info",      "table_xinfo", "table_list",       "index_list",
        "index_info",      "index_xinfo", "foreign_key_list", "foreign_key_check",
        "integrity_check", "quick_check", "database_list",    "collation_list",
        "function_list",   "pragma_list", "compile_options",  "module_list"};
    switch (d) {
    case SQL_MYSQL:
        if (any_word(text, first, mysql_reads, ARRAY_LEN(mysql_reads))) return 1;
        if (sql_is_word(text, first, "SET")) {
            // SET GLOBAL and SET PERSIST change the server for everyone.
            SqlToken t = next_sig(&after);
            if (sql_is_word(text, t, "GLOBAL") || sql_is_word(text, t, "PERSIST") ||
                sql_is_word(text, t, "PERSIST_ONLY") || sql_is_word(text, t, "PASSWORD"))
                return 0;
            if (t.kind == SQLT_OPERATOR && t.end - t.start >= 2 && text.ptr[t.start] == '@' &&
                text.ptr[t.start + 1] == '@') {
                SqlToken v = next_sig(&after);
                if (sql_is_word(text, v, "GLOBAL") || sql_is_word(text, v, "PERSIST")) return 0;
            }
            return 2;
        }
        return any_word(text, first, mysql_session, ARRAY_LEN(mysql_session)) ? 2 : 0;
    case SQL_SQLSERVER:
        if (any_word(text, first, mssql_reads, ARRAY_LEN(mssql_reads))) return 1;
        if (sql_is_word(text, first, "BEGIN")) {
            SqlToken t = next_sig(&after);
            return sql_is_word(text, t, "TRAN") || sql_is_word(text, t, "TRANSACTION") ? 2 : 0;
        }
        return any_word(text, first, mssql_session, ARRAY_LEN(mssql_session)) ? 2 : 0;
    case SQL_SQLITE:
        if (any_word(text, first, sqlite_reads, ARRAY_LEN(sqlite_reads))) return 1;
        if (sql_is_word(text, first, "PRAGMA")) {
            // PRAGMA name reads a setting, PRAGMA name = value or name(value) changes it, but
            // for those that only report.
            SqlToken name = next_sig(&after);
            SqlToken t = next_sig(&after);
            if (is_punct(text, t, '.')) {
                name = next_sig(&after);
                t = next_sig(&after);
            }
            if (any_word(text, name, sqlite_read_pragmas, ARRAY_LEN(sqlite_read_pragmas))) return 1;
            if (t.kind == SQLT_END || is_punct(text, t, ';')) return 2;
            return 0;
        }
        return any_word(text, first, sqlite_session, ARRAY_LEN(sqlite_session)) ? 2 : 0;
    default:
        if (any_word(text, first, reads, ARRAY_LEN(reads))) return 1;
        return any_word(text, first, session, ARRAY_LEN(session)) ? 2 : 0;
    }
}

static SqlInfo classify_from(SqlDialect d, Str text, u32 at, int nesting) {
    SqlInfo info = {0};
    Walker w = {d, text, at};
    SqlToken first = next_sig(&w);
    if (first.kind == SQLT_END) return info;
    // A statement in parentheses is what is inside: (SELECT 1) UNION (SELECT 2).
    while (is_punct(text, first, '(')) first = next_sig(&w);
    upper_word(text, first, info.verb, sizeof info.verb);
    info.kind = SQL_WRITE;
    if (first.kind != SQLT_WORD || nesting > 4) return info;
    // MySQL runs what is inside /*! ... */: Wye does not read it, so it counts as a write.
    if (d == SQL_MYSQL) {
        for (u32 k = at; k < text.len;) {
            SqlToken t = sql_token(d, text, k);
            if (t.kind == SQLT_END) break;
            if (t.kind == SQLT_COMMENT && t.end - t.start > 2 && text.ptr[t.start] == '/' &&
                text.ptr[t.start + 2] == '!')
                return info;
            k = t.end;
        }
    }
    if (sql_is_word(text, first, "EXPLAIN")) return classify_explain(text, &w, nesting);
    int kind = verb_kind(d, text, first, w);
    bool read = kind == 1, sess = kind == 2;
    if (sql_is_word(text, first, "DROP") || sql_is_word(text, first, "TRUNCATE") ||
        sql_is_word(text, first, "ALTER")) {
        info.dangerous = true;
        snprintf(info.why, sizeof info.why, "%s cannot be undone", info.verb);
    }
    // Walk the rest once: what writes inside a read, what unlocks writing inside a setting,
    // and UPDATE or DELETE without WHERE wherever they start a statement.
    SqlToken prev = first;
    i32 depth = 0;
    bool writes = false;
    if ((sql_is_word(text, first, "UPDATE") || sql_is_word(text, first, "DELETE")) &&
        !has_where(d, text, first)) {
        info.dangerous = true;
        snprintf(info.why, sizeof info.why, "%s without WHERE changes every row", info.verb);
    }
    for (;;) {
        SqlToken t = next_sig(&w);
        if (t.kind == SQLT_END) break;
        if (is_punct(text, t, '(')) depth++;
        if (is_punct(text, t, ')')) depth--;
        bool starts = is_punct(text, prev, '(') || is_punct(text, prev, ')');
        if (read) {
            // SELECT ... INTO makes a table; in WITH, INTO comes with INSERT, which writes too.
            if (sql_is_word(text, t, "INTO")) writes = true;
            if (sql_is_word(text, t, "INSERT") || sql_is_word(text, t, "MERGE") ||
                (d != SQL_POSTGRES && sql_is_word(text, t, "REPLACE") &&
                 !is_punct(text, next_sig(&(Walker){w.d, w.text, w.at}), '(')))
                writes = true;
            if ((sql_is_word(text, t, "UPDATE") || sql_is_word(text, t, "DELETE")) &&
                !sql_is_word(text, prev, "FOR") && !sql_is_word(text, prev, "KEY") &&
                !sql_is_word(text, prev, "ON") && !sql_is_word(text, prev, "DO"))
                writes = true;
            if (sql_is_word(text, prev, "FOR") &&
                (sql_is_word(text, t, "UPDATE") || sql_is_word(text, t, "SHARE") ||
                 sql_is_word(text, t, "NO") || sql_is_word(text, t, "KEY")))
                writes = true; // row locks need a transaction that may write
            // SQL Server: SELECT and EXEC in one batch.
            if (d == SQL_SQLSERVER &&
                (sql_is_word(text, t, "EXEC") || sql_is_word(text, t, "EXECUTE")))
                writes = true;
        }
        if (sess && (word_contains(text, t, "read_only") ||
                     (sql_is_word(text, prev, "READ") && sql_is_word(text, t, "WRITE"))))
            writes = true;
        if (sess && sql_is_word(text, first, "PREPARE") && sql_is_word(text, prev, "AS")) {
            // PREPARE does not run its statement, but EXECUTE will: judge it now.
            SqlInfo inner = classify_from(d, text, t.start, nesting + 1);
            if (inner.kind == SQL_WRITE) writes = true;
        }
        if (sess && d == SQL_MYSQL && sql_is_word(text, first, "PREPARE")) writes = true;
        if (sess && sql_is_word(text, first, "DECLARE") && sql_is_word(text, prev, "FOR") &&
            depth == 0) {
            SqlInfo inner = classify_from(d, text, t.start, nesting + 1);
            if (inner.kind == SQL_WRITE) writes = true;
        }
        // SQL Server: a batch of statements without ';' between them: any that writes.
        if (sess && d == SQL_SQLSERVER &&
            (sql_is_word(text, t, "INSERT") || sql_is_word(text, t, "UPDATE") ||
             sql_is_word(text, t, "DELETE") || sql_is_word(text, t, "MERGE") ||
             sql_is_word(text, t, "EXEC") || sql_is_word(text, t, "EXECUTE") ||
             sql_is_word(text, t, "INTO") || sql_is_word(text, t, "CREATE") ||
             sql_is_word(text, t, "DROP") || sql_is_word(text, t, "ALTER") ||
             sql_is_word(text, t, "TRUNCATE")))
            writes = true;
        if (starts && !info.dangerous &&
            (sql_is_word(text, t, "UPDATE") || sql_is_word(text, t, "DELETE")) &&
            !has_where(d, text, t)) {
            info.dangerous = true;
            char verb[16];
            upper_word(text, t, verb, sizeof verb);
            snprintf(info.why, sizeof info.why, "%s without WHERE changes every row", verb);
        }
        prev = t;
    }
    if (read && !writes) info.kind = SQL_READ;
    if (sess && !writes) info.kind = SQL_SESSION;
    return info;
}

SqlInfo sql_classify(SqlDialect d, Str statement) {
    return classify_from(d, statement, 0, 0);
}

// --- quoting ---------------------------------------------------------------------------

Str sql_quote_ident(Arena *arena, SqlDialect d, Str name) {
    char open = d == SQL_MYSQL ? '`' : d == SQL_SQLSERVER ? '[' : '"';
    char close = d == SQL_MYSQL ? '`' : d == SQL_SQLSERVER ? ']' : '"';
    usize extra = 0;
    for (usize i = 0; i < name.len; i++) extra += name.ptr[i] == close;
    char *out = arena_push(arena, name.len + extra + 3, 1);
    usize o = 0;
    out[o++] = open;
    for (usize i = 0; i < name.len; i++) {
        if (!name.ptr[i]) continue; // a NUL cannot be in an identifier
        if (name.ptr[i] == close) out[o++] = close;
        out[o++] = name.ptr[i];
    }
    out[o++] = close;
    out[o] = 0;
    return (Str){out, o};
}

// MySQL: the text in hexadecimal, read as UTF-8 text whatever the session's escapes are.
static Str mysql_hex_literal(Arena *arena, Str text) {
    static const char digits[] = "0123456789ABCDEF";
    char *out = arena_push(arena, text.len * 2 + 16, 1);
    usize o = (usize)snprintf(out, 16, "_utf8mb4 X'");
    for (usize i = 0; i < text.len; i++) {
        u8 c = (u8)text.ptr[i];
        if (!c) continue;
        out[o++] = digits[c >> 4];
        out[o++] = digits[c & 15];
    }
    out[o++] = '\'';
    out[o] = 0;
    return (Str){out, o};
}

Str sql_quote_literal(Arena *arena, SqlDialect d, Str text) {
    bool backslash = d == SQL_POSTGRES;
    if (d == SQL_MYSQL && str_find_char(text, '\\') != STR_NPOS)
        return mysql_hex_literal(arena, text);
    usize extra = 0;
    for (usize i = 0; i < text.len; i++)
        extra += text.ptr[i] == '\'' || (backslash && text.ptr[i] == '\\');
    char *out = arena_push(arena, text.len + extra + 4, 1);
    usize o = 0;
    if (d == SQL_POSTGRES) out[o++] = 'E';
    if (d == SQL_SQLSERVER) out[o++] = 'N';
    out[o++] = '\'';
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (!c) continue;
        if (c == '\'' || (backslash && c == '\\')) out[o++] = c;
        out[o++] = c;
    }
    out[o++] = '\'';
    out[o] = 0;
    return (Str){out, o};
}

Str sql_qualified(Arena *arena, SqlDialect d, Str schema, Str name) {
    ArenaMark scratch = scratch_begin(arena);
    Str a = sql_quote_ident(scratch.arena, d, schema), b = sql_quote_ident(scratch.arena, d, name);
    Str out = str_fmt(arena, "%.*s.%.*s", STR_ARG(a), STR_ARG(b));
    scratch_end(scratch);
    return out;
}

Str sql_bind(Arena *arena, SqlDialect d, Str sql, const Str *values, const bool *nulls, u32 count) {
    // Built as bytes, not with str_fmt: a value may hold a NUL, which "%.*s" would stop at.
    ArenaMark scratch = scratch_begin(arena);
    ByteBuf b = {0};
    u32 from = 0;
    for (u32 at = 0;;) {
        SqlToken t = sql_token(d, sql, at);
        if (t.kind == SQLT_END) break;
        at = t.end;
        if (t.kind != SQLT_PARAM) continue;
        u32 n = 0;
        for (u32 k = t.start + 1; k < t.end && n <= count; k++)
            n = n * 10 + (u32)(sql.ptr[k] - '0');
        if (n < 1 || n > count) continue;
        Str v =
            nulls && nulls[n - 1] ? S("NULL") : sql_quote_literal(scratch.arena, d, values[n - 1]);
        array_append(&b, (const u8 *)sql.ptr + from, t.start - from);
        array_append(&b, (const u8 *)v.ptr, v.len);
        from = t.end;
    }
    array_append(&b, (const u8 *)sql.ptr + from, sql.len - from);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    scratch_end(scratch);
    return out;
}

bool sql_fragment_ok(SqlDialect d, Str fragment, const char **why) {
    i32 depth = 0;
    for (u32 at = 0;;) {
        SqlToken t = sql_token(d, fragment, at);
        if (t.kind == SQLT_END) break;
        if (t.kind == SQLT_UNTERMINATED) {
            *why = "a quote or a comment is not closed";
            return false;
        }
        if (is_punct(fragment, t, ';')) {
            *why = "a filter cannot hold ';'";
            return false;
        }
        // SQL Server's GO alone on a line would end the batch the fragment goes into.
        if (d == SQL_SQLSERVER && sql_is_word(fragment, t, "GO")) {
            *why = "a filter cannot hold GO";
            return false;
        }
        if (is_punct(fragment, t, '(')) depth++;
        if (is_punct(fragment, t, ')') && --depth < 0) {
            *why = "a ')' closes more than was opened";
            return false;
        }
        at = t.end;
    }
    if (depth != 0) {
        *why = "a '(' is not closed";
        return false;
    }
    return true;
}

u32 sql_position_offset(Str statement, u32 position) {
    if (position <= 1) return 0;
    u32 chars = 1;
    for (u32 i = 0; i < statement.len; i++) {
        // A character starts at every byte that is not a continuation byte.
        if (((u8)statement.ptr[i] & 0xC0) != 0x80) {
            if (chars == position) return i;
            chars++;
        }
    }
    return (u32)statement.len;
}
