#include "db/sql.h"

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

SqlToken sql_token(Str text, u32 at) {
    const u8 *p = (const u8 *)text.ptr;
    u32 n = (u32)text.len;
    if (at >= n) return (SqlToken){SQLT_END, n, n};
    u8 c = p[at];
    u32 i = at;
    if (is_space(c)) {
        while (i < n && is_space(p[i])) i++;
        return (SqlToken){SQLT_SPACE, at, i};
    }
    if (c == '-' && i + 1 < n && p[i + 1] == '-') {
        // To the end of the line as the server sees it: a carriage return ends one too.
        while (i < n && p[i] != '\n' && p[i] != '\r') i++;
        return (SqlToken){SQLT_COMMENT, at, i};
    }
    if (c == '/' && i + 1 < n && p[i + 1] == '*') {
        u32 depth = 0;
        while (i + 1 < n) {
            if (p[i] == '/' && p[i + 1] == '*') {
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
    if (c == '\'') return quoted(text, at, 1, '\'', false, SQLT_STRING);
    if (c == '"') return quoted(text, at, 1, '"', false, SQLT_QUOTED_ID);
    // Prefixed strings: E'..' takes backslash escapes; B'..', X'..', N'..' and U&'..' do not.
    if (i + 1 < n && p[i + 1] == '\'') {
        if (c == 'E' || c == 'e') return quoted(text, at, 2, '\'', true, SQLT_STRING);
        if (strchr("BbXxNn", c)) return quoted(text, at, 2, '\'', false, SQLT_STRING);
    }
    if ((c == 'U' || c == 'u') && i + 2 < n && p[i + 1] == '&') {
        if (p[i + 2] == '\'') return quoted(text, at, 3, '\'', false, SQLT_STRING);
        if (p[i + 2] == '"') return quoted(text, at, 3, '"', false, SQLT_QUOTED_ID);
    }
    if (c == '$') {
        u32 tag = dollar_tag(text, at);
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
        while (
            i < n && is_op_char(p[i]) &&
            !(i + 1 < n && ((p[i] == '-' && p[i + 1] == '-') || (p[i] == '/' && p[i + 1] == '*'))))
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

// The statements of a script, into out when there is room. A ';' ends a statement only outside
// parentheses and outside the body of a function written BEGIN ATOMIC ... END, whose statements
// have their own.
static u32 split(Str text, Piece *out, u32 max) {
    u32 count = 0, at = 0;
    i32 depth = 0;
    u32 atomic = 0, cases = 0;
    bool open = false;
    Piece cur = {{0, 0}, 0};
    SqlToken prev = {SQLT_END, 0, 0}; // the token before, within the statement
    for (;;) {
        SqlToken t = sql_token(text, at);
        bool ends = t.kind == SQLT_END || (is_punct(text, t, ';') && depth <= 0 && atomic == 0);
        if (ends) {
            if (open) {
                cur.stop = t.kind == SQLT_END ? cur.range.end : t.start;
                if (count < max) out[count] = cur;
                count++;
            }
            if (t.kind == SQLT_END) break;
            open = false;
            depth = 0;
            prev = (SqlToken){SQLT_END, 0, 0};
            at = t.end;
            continue;
        }
        if (significant(t)) {
            if (!open) {
                open = true;
                cur.range.start = t.start;
            }
            cur.range.end = t.end;
            if (is_punct(text, t, '(')) depth++;
            if (is_punct(text, t, ')')) depth--;
            if (sql_is_word(text, t, "ATOMIC") && sql_is_word(text, prev, "BEGIN")) atomic++;
            if (atomic && sql_is_word(text, t, "CASE")) cases++;
            if (atomic && sql_is_word(text, t, "END")) {
                if (cases)
                    cases--;
                else
                    atomic--;
            }
            prev = t;
        }
        at = t.end;
    }
    return count;
}

u32 sql_split(Str text, SqlRange *out, u32 max) {
    u32 n = split(text, NULL, 0);
    if (!out || !max || !n) return n;
    Piece *all = malloc(sizeof(Piece) * n);
    if (!all) return 0;
    split(text, all, n);
    for (u32 k = 0; k < n && k < max; k++) out[k] = all[k].range;
    free(all);
    return n;
}

bool sql_statement_at(Str text, u32 offset, SqlRange *out) {
    u32 n = split(text, NULL, 0);
    if (!n) return false;
    Piece *all = malloc(sizeof(Piece) * n);
    if (!all) return false;
    split(text, all, n);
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
    Str text;
    u32 at;
} Walker;

static SqlToken next_sig(Walker *w) {
    for (;;) {
        SqlToken t = sql_token(w->text, w->at);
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
static bool has_where(Str text, SqlToken verb) {
    Walker w = {text, verb.end};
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

static SqlInfo classify_from(Str text, u32 at, int nesting);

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
    SqlInfo inner = classify_from(text, rest, nesting + 1);
    snprintf(inner.verb, sizeof inner.verb, "EXPLAIN");
    if (inner.kind == SQL_EMPTY) inner.kind = SQL_READ;
    return inner;
}

static SqlInfo classify_from(Str text, u32 at, int nesting) {
    SqlInfo info = {0};
    Walker w = {text, at};
    SqlToken first = next_sig(&w);
    if (first.kind == SQLT_END) return info;
    // A statement in parentheses is what is inside: (SELECT 1) UNION (SELECT 2).
    while (is_punct(text, first, '(')) first = next_sig(&w);
    upper_word(text, first, info.verb, sizeof info.verb);
    info.kind = SQL_WRITE;
    if (first.kind != SQLT_WORD || nesting > 4) return info;
    if (sql_is_word(text, first, "EXPLAIN")) return classify_explain(text, &w, nesting);
    static const char *const reads[] = {"SELECT", "VALUES", "TABLE", "SHOW", "WITH"};
    static const char *const session[] = {
        "BEGIN",     "START",   "COMMIT", "END",     "ROLLBACK", "ABORT",
        "SAVEPOINT", "RELEASE", "SET",    "RESET",   "DISCARD",  "DEALLOCATE",
        "FETCH",     "MOVE",    "CLOSE",  "DECLARE", "PREPARE",
    };
    bool read = false, sess = false;
    for (usize i = 0; i < ARRAY_LEN(reads); i++) read |= sql_is_word(text, first, reads[i]);
    for (usize i = 0; i < ARRAY_LEN(session); i++) sess |= sql_is_word(text, first, session[i]);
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
        !has_where(text, first)) {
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
            if (sql_is_word(text, t, "INSERT") || sql_is_word(text, t, "MERGE")) writes = true;
            if ((sql_is_word(text, t, "UPDATE") || sql_is_word(text, t, "DELETE")) &&
                !sql_is_word(text, prev, "FOR") && !sql_is_word(text, prev, "KEY") &&
                !sql_is_word(text, prev, "ON") && !sql_is_word(text, prev, "DO"))
                writes = true;
            if (sql_is_word(text, prev, "FOR") &&
                (sql_is_word(text, t, "UPDATE") || sql_is_word(text, t, "SHARE") ||
                 sql_is_word(text, t, "NO") || sql_is_word(text, t, "KEY")))
                writes = true; // row locks need a transaction that may write
        }
        if (sess && (word_contains(text, t, "read_only") ||
                     (sql_is_word(text, prev, "READ") && sql_is_word(text, t, "WRITE"))))
            writes = true;
        if (sess && sql_is_word(text, first, "PREPARE") && sql_is_word(text, prev, "AS")) {
            // PREPARE does not run its statement, but EXECUTE will: judge it now.
            SqlInfo inner = classify_from(text, t.start, nesting + 1);
            if (inner.kind == SQL_WRITE) writes = true;
        }
        if (sess && sql_is_word(text, first, "DECLARE") && sql_is_word(text, prev, "FOR") &&
            depth == 0) {
            SqlInfo inner = classify_from(text, t.start, nesting + 1);
            if (inner.kind == SQL_WRITE) writes = true;
        }
        if (starts && !info.dangerous &&
            (sql_is_word(text, t, "UPDATE") || sql_is_word(text, t, "DELETE")) &&
            !has_where(text, t)) {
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

SqlInfo sql_classify(Str statement) {
    return classify_from(statement, 0, 0);
}

// --- quoting ---------------------------------------------------------------------------

Str sql_quote_ident(Arena *arena, Str name) {
    usize extra = 0;
    for (usize i = 0; i < name.len; i++) extra += name.ptr[i] == '"';
    char *out = arena_push(arena, name.len + extra + 3, 1);
    usize o = 0;
    out[o++] = '"';
    for (usize i = 0; i < name.len; i++) {
        if (!name.ptr[i]) continue; // a NUL cannot be in an identifier
        if (name.ptr[i] == '"') out[o++] = '"';
        out[o++] = name.ptr[i];
    }
    out[o++] = '"';
    out[o] = 0;
    return (Str){out, o};
}

Str sql_quote_literal(Arena *arena, Str text) {
    usize extra = 0;
    for (usize i = 0; i < text.len; i++) extra += text.ptr[i] == '\'' || text.ptr[i] == '\\';
    char *out = arena_push(arena, text.len + extra + 4, 1);
    usize o = 0;
    out[o++] = 'E';
    out[o++] = '\'';
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (!c) continue;
        if (c == '\'' || c == '\\') out[o++] = c;
        out[o++] = c;
    }
    out[o++] = '\'';
    out[o] = 0;
    return (Str){out, o};
}

Str sql_qualified(Arena *arena, Str schema, Str name) {
    ArenaMark scratch = scratch_begin(arena);
    Str a = sql_quote_ident(scratch.arena, schema), b = sql_quote_ident(scratch.arena, name);
    Str out = str_fmt(arena, "%.*s.%.*s", STR_ARG(a), STR_ARG(b));
    scratch_end(scratch);
    return out;
}

bool sql_fragment_ok(Str fragment, const char **why) {
    i32 depth = 0;
    for (u32 at = 0;;) {
        SqlToken t = sql_token(fragment, at);
        if (t.kind == SQLT_END) break;
        if (t.kind == SQLT_UNTERMINATED) {
            *why = "a quote or a comment is not closed";
            return false;
        }
        if (is_punct(fragment, t, ';')) {
            *why = "a filter cannot hold ';'";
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
