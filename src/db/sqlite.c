#include "db/sqlite.h"

#include "base/array.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SQLITE_MAX_COLUMNS 4096
#define MARKER_PREFIX "@@wye-"

// --- values ----------------------------------------------------------------------------

typedef struct Cursor {
    Str s;
    usize at;
} Cursor;

static bool peek_is(const Cursor *c, char ch) {
    return c->at < c->s.len && c->s.ptr[c->at] == ch;
}

static bool take_word(Cursor *c, const char *word) {
    usize n = strlen(word);
    if (c->s.len - c->at < n) return false;
    for (usize i = 0; i < n; i++) {
        char ch = c->s.ptr[c->at + i];
        if ((ch | 0x20) != word[i]) return false;
    }
    c->at += n;
    return true;
}

// 'text' with '' for a quote. The bytes go to out.
static bool quoted(Cursor *c, ByteBuf *out) {
    if (!peek_is(c, '\'')) return false;
    c->at++;
    for (;;) {
        const char *q = memchr(c->s.ptr + c->at, '\'', c->s.len - c->at);
        if (!q) return false;
        usize end = (usize)(q - c->s.ptr);
        array_append(out, (const u8 *)c->s.ptr + c->at, end - c->at);
        c->at = end + 1;
        if (!peek_is(c, '\'')) return true;
        array_push(out, '\'');
        c->at++;
    }
}

static int hex_digit(char ch) {
    return ch >= '0' && ch <= '9'   ? ch - '0'
           : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
           : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                    : -1;
}

static bool hex_number(Str s, usize at, usize digits, u32 *out) {
    if (at + digits > s.len) return false;
    u32 v = 0;
    for (usize i = 0; i < digits; i++) {
        int d = hex_digit(s.ptr[at + i]);
        if (d < 0) return false;
        v = v << 4 | (u32)d;
    }
    *out = v;
    return true;
}

// utf8_encode writes U+FFFD for a surrogate or a number past U+10FFFF.
static void put_code_point(ByteBuf *out, u32 cp) {
    u8 buf[4];
    u32 n = utf8_encode(cp, buf);
    array_append(out, buf, n);
}

// The escapes of SQLite's unistr(): \\, \uXXXX, \UXXXXXXXX, \+XXXXXX, \XXXX. A backslash
// before anything else is itself, as the program writes it.
static void unistr_decode(Str raw, ByteBuf *out) {
    for (usize i = 0; i < raw.len; i++) {
        char ch = raw.ptr[i];
        u32 cp;
        if (ch != '\\' || i + 1 >= raw.len) {
            array_push(out, (u8)ch);
        } else if (raw.ptr[i + 1] == '\\') {
            array_push(out, '\\');
            i++;
        } else if (raw.ptr[i + 1] == 'u' && hex_number(raw, i + 2, 4, &cp)) {
            put_code_point(out, cp);
            i += 5;
        } else if (raw.ptr[i + 1] == 'U' && hex_number(raw, i + 2, 8, &cp)) {
            put_code_point(out, cp);
            i += 9;
        } else if (raw.ptr[i + 1] == '+' && hex_number(raw, i + 2, 6, &cp)) {
            put_code_point(out, cp);
            i += 7;
        } else if (hex_number(raw, i + 1, 4, &cp)) {
            put_code_point(out, cp);
            i += 4;
        } else {
            array_push(out, '\\');
        }
    }
}

static void skip_space(Cursor *c) {
    while (peek_is(c, ' ')) c->at++;
}

// A text expression: 'x', unistr('x'), char(n, ...), replace(a, b, c). Older versions of the
// program write a newline in text as replace('a\nb', '\n', char(10)).
static bool text_expr(Cursor *c, ByteBuf *out, u32 depth) {
    if (depth > 8) return false;
    skip_space(c);
    if (peek_is(c, '\'')) return quoted(c, out);
    if (take_word(c, "unistr(")) {
        ByteBuf raw = {0};
        bool ok = quoted(c, &raw) && peek_is(c, ')');
        if (ok) {
            c->at++;
            unistr_decode((Str){(const char *)raw.items, raw.len}, out);
        }
        array_free(&raw);
        return ok;
    }
    if (take_word(c, "char(")) {
        for (;;) {
            skip_space(c);
            u32 cp = 0, digits = 0;
            while (c->at < c->s.len && c->s.ptr[c->at] >= '0' && c->s.ptr[c->at] <= '9') {
                cp = cp * 10 + (u32)(c->s.ptr[c->at++] - '0');
                if (++digits > 7) return false;
            }
            if (!digits) return false;
            put_code_point(out, cp);
            skip_space(c);
            if (peek_is(c, ')')) {
                c->at++;
                return true;
            }
            if (!peek_is(c, ',')) return false;
            c->at++;
        }
    }
    if (take_word(c, "replace(")) {
        ByteBuf parts[3] = {{0}, {0}, {0}};
        bool ok = true;
        for (u32 i = 0; i < 3 && ok; i++) {
            ok = text_expr(c, &parts[i], depth + 1);
            skip_space(c);
            ok = ok && peek_is(c, i < 2 ? ',' : ')');
            if (ok) c->at++;
        }
        if (ok) {
            // Every occurrence of the second in the first, as SQL's replace() does.
            ByteBuf *a = &parts[0], *b = &parts[1], *r = &parts[2];
            for (usize i = 0; i < a->len;) {
                if (b->len && a->len - i >= b->len && !memcmp(a->items + i, b->items, b->len)) {
                    array_append(out, r->items, r->len);
                    i += b->len;
                } else {
                    array_push(out, a->items[i++]);
                }
            }
        }
        for (u32 i = 0; i < 3; i++) array_free(&parts[i]); // mutate: ignore (leaks unseen on macOS)
        return ok;
    }
    return false;
}

Str sqlite_real_text(Arena *arena, Str literal) {
    char buf[64];
    if (!literal.len || literal.len >= sizeof buf) return str_dup(arena, literal);
    memcpy(buf, literal.ptr, literal.len);
    buf[literal.len] = 0;
    char *end;
    double v = strtod(buf, &end);
    if (*end) return str_dup(arena, literal);
    if (isinf(v)) return v > 0 ? S("Infinity") : S("-Infinity"); // mutate: ignore (never 0)
    if (v == 0) return signbit(v) ? S("-0") : S("0");
    // The fewest significant digits that read back as the same double...
    char out[64];
    int digits = 1;
    for (; digits < 17; digits++) { // mutate: ignore (17 digits always read back)
        snprintf(out, sizeof out, "%.*e", digits - 1, v);
        if (strtod(out, NULL) == v) break;
    }
    snprintf(out, sizeof out, "%.*e", digits - 1, v);
    int exp = atoi(strchr(out, 'e') + 1);
    // %g writes an exponent once there are more places before the point than digits to show;
    // PostgreSQL writes whole numbers out up to 15 places.
    if (exp >= digits && exp < 15)
        snprintf(out, sizeof out, "%.0f", v);
    else
        snprintf(out, sizeof out, "%.*g", digits, v);
    return str_dup(arena, str_from_cstr(out));
}

// A number: -12, 3.5, 1e-7, Inf, -Inf.
static bool number(Cursor *c, Arena *arena, Str *out, SqliteKind *kind) {
    usize start = c->at;
    if (peek_is(c, '-') || peek_is(c, '+')) c->at++;
    if (take_word(c, "inf")) {
        *kind = SQLITE_REAL;
        *out = c->s.ptr[start] == '-' ? S("-Infinity") : S("Infinity");
        return true;
    }
    usize digits = 0;
    bool real = false;
    while (c->at < c->s.len) {
        char ch = c->s.ptr[c->at];
        if (ch >= '0' && ch <= '9') {
            digits++;
        } else if (ch == '.' || ch == 'e' || ch == 'E') {
            real = true;
        } else if ((ch == '-' || ch == '+') && real && (c->s.ptr[c->at - 1] | 0x20) == 'e') {
        } else {
            break;
        }
        c->at++;
    }
    if (!digits) return false;
    Str lit = str_sub(c->s, start, c->at);
    *kind = real ? SQLITE_REAL : SQLITE_INTEGER;
    *out = real ? sqlite_real_text(arena, lit) : str_dup(arena, lit);
    return true;
}

static bool value(Cursor *c, Arena *arena, Str *out, bool *null, SqliteKind *kind) {
    *null = false;
    if (take_word(c, "null")) {
        *null = true;
        *kind = SQLITE_NULL;
        *out = (Str){0};
        return true;
    }
    if ((peek_is(c, 'X') || peek_is(c, 'x')) && c->at + 1 < c->s.len &&
        c->s.ptr[c->at + 1] == '\'') {
        c->at++;
        ByteBuf raw = {0};
        bool ok = quoted(c, &raw) && raw.len % 2 == 0;
        for (usize i = 0; ok && i < raw.len; i++) ok = hex_digit((char)raw.items[i]) >= 0;
        if (ok) {
            char *t = arena_alloc_n(arena, char, raw.len + 2);
            t[0] = '\\';
            t[1] = 'x';
            for (usize i = 0; i < raw.len; i++) t[2 + i] = (char)(raw.items[i] | 0x20);
            *out = (Str){t, raw.len + 2};
            *kind = SQLITE_BLOB;
        }
        array_free(&raw);
        return ok;
    }
    char ch = c->at < c->s.len ? c->s.ptr[c->at] : 0;
    if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == 'I' || ch == 'i')
        return number(c, arena, out, kind);
    ByteBuf text = {0};
    bool ok = text_expr(c, &text, 0);
    if (ok) {
        *out = str_dup(arena, (Str){(const char *)text.items, text.len});
        *kind = SQLITE_TEXT;
    }
    array_free(&text);
    return ok;
}

bool sqlite_parse_row(Str line, Arena *arena, Str *cells, bool *nulls, SqliteKind *kinds, u32 max,
                      u32 *count) {
    Cursor c = {line, 0};
    *count = 0;
    for (;;) {
        if (*count >= max) return false;
        if (!value(&c, arena, &cells[*count], &nulls[*count], &kinds[*count])) return false;
        (*count)++;
        if (c.at == line.len) return true;
        if (!peek_is(&c, ',')) return false;
        c.at++;
    }
}

// --- the session -----------------------------------------------------------------------

typedef struct SqReq {
    u64 id;
    Arena *text; // the query's text, which the script's steps point into
    DbScript script;
    const char *why; // the script could not be made
} SqReq;

typedef struct Sqlite {
    bool read_only;
    usize max_result_bytes;
    PgState state;
    ByteBuf out;
    ByteBuf in;
    usize head;      // in: where the next record starts
    usize scan;      // in: how far the search for its end has looked
    bool scan_quote; // that search is inside a quoted string
    ByteBuf err;     // stderr since the last marker
    DbResults res;
    char nonce[17];
    u64 sent_seq, seen_seq;
    char version[64];

    Array(SqReq) queue;
    SqReq cur;
    bool has_cur;
    u32 step;     // of cur's script, the one running
    bool rolling; // the ROLLBACK after an error is running
    bool begun;   // an atomic script's BEGIN went through
    u64 started_ns;

    // What the running statement wrote.
    Arena *names_arena;
    Str *names;
    u32 ncols;
    bool header, cols_sent;
    u64 changes;
    bool changes_seen;
} Sqlite;

static void reset_statement(Sqlite *s) {
    if (s->names_arena) arena_free(s->names_arena);
    s->names_arena = NULL;
    s->names = NULL;
    s->ncols = 0;
    s->header = s->cols_sent = false;
    s->changes = 0;
    s->changes_seen = false;
}

static void *sq_open(const DbSessionOptions *o, char *password, usize password_len) {
    Sqlite *s = calloc(1, sizeof *s);
    ASSERT(s);
    // SQLite has no password; whatever came is wiped all the same.
    if (password) memset(password, 0, password_len);
    s->read_only = o->read_only;
    s->max_result_bytes = o->max_result_bytes ? o->max_result_bytes : MB(256);
    db_results_init(&s->res, o->max_result_bytes);
    u8 r[8];
    os_random(r, sizeof r);
    for (u32 i = 0; i < 8; i++) snprintf(s->nonce + 2 * i, 3, "%02x", r[i]);
    s->state = PG_STARTING;
    return s;
}

static void free_req(SqReq *r) {
    db_script_free(&r->script);
    if (r->text) arena_free(r->text);
    r->text = NULL;
}

static void sq_free(void *p) {
    Sqlite *s = p;
    if (s->has_cur) free_req(&s->cur);
    for (usize i = 0; i < s->queue.len; i++) free_req(&s->queue.items[i]);
    array_free(&s->queue);
    array_free(&s->out);
    array_free(&s->in);
    array_free(&s->err);
    db_results_free(&s->res);
    reset_statement(s);
    free(s);
}

static void put(Sqlite *s, Str text) {
    array_append(&s->out, (const u8 *)text.ptr, text.len);
}

static void send_marker(Sqlite *s) {
    char line[64];
    snprintf(line, sizeof line, ".print " MARKER_PREFIX "%s-%llu\n", s->nonce,
             (unsigned long long)++s->sent_seq);
    put(s, str_from_cstr(line));
}

static void sq_start(void *p) {
    Sqlite *s = p;
    put(s, S(".mode quote\n.headers on\n.changes on\n.timeout 5000\nselect sqlite_version();\n"));
    send_marker(s);
}

static void fail_requests(Sqlite *s, const char *why) {
    if (s->has_cur) {
        PgEvent *e = db_results_push(&s->res, PG_EV_ERROR, s->cur.id);
        e->text = str_dup(e->arena, str_from_cstr(why));
        db_results_done(&s->res, s->cur.id, os_now_ns() - s->started_ns);
        free_req(&s->cur);
        s->has_cur = false;
    }
    for (usize i = 0; i < s->queue.len; i++) {
        PgEvent *e = db_results_push(&s->res, PG_EV_ERROR, s->queue.items[i].id);
        e->text = str_dup(e->arena, str_from_cstr(why));
        db_results_done(&s->res, s->queue.items[i].id, 0);
        free_req(&s->queue.items[i]);
    }
    array_clear(&s->queue);
}

static void end_session(Sqlite *s, const char *why) {
    if (s->state == PG_FAILED || s->state == PG_CLOSED) return;
    bool started = s->state != PG_STARTING;
    fail_requests(s, why);
    PgEvent *e = db_results_push(&s->res, started ? PG_EV_LOST : PG_EV_FAILED, 0);
    e->text = str_dup(e->arena, str_from_cstr(why));
    s->state = started ? PG_CLOSED : PG_FAILED;
    array_clear(&s->out);
}

// The first line of what the program wrote on stderr, cleaned of control characters.
static void first_err_line(const Sqlite *s, char *out, usize cap) {
    usize n = 0;
    for (usize i = 0; i < s->err.len && s->err.items[i] != '\n' && n + 1 < cap; i++) {
        u8 ch = s->err.items[i];
        out[n++] = ch < 0x20 ? ' ' : (char)ch;
    }
    out[n] = 0;
}

static void sq_eof(void *p, const char *why) {
    Sqlite *s = p;
    char line[256], msg[512];
    first_err_line(s, line, sizeof line);
    if (line[0])
        snprintf(msg, sizeof msg, "%s: %s", why, line);
    else
        snprintf(msg, sizeof msg, "%s", why);
    end_session(s, msg);
}

static void protocol_error(Sqlite *s, const char *what) {
    char why[200];
    snprintf(why, sizeof why, "the sqlite3 program wrote what Wye cannot read: %s", what);
    end_session(s, why);
}

// The error the program wrote on stderr: "Parse error near line 3: no such table: t" and
// lines of context, or "Runtime error near line 3: UNIQUE constraint failed: t.a (19)".
static void parse_error(Arena *arena, Str text, PgNotice *n) {
    memset(n, 0, sizeof *n);
    n->severity = S("ERROR");
    usize nl = 0;
    while (nl < text.len && text.ptr[nl] != '\n') nl++;
    Str first = str_sub(text, 0, nl);
    Str rest = str_trim(str_sub(text, nl, text.len));
    usize at = str_find(first, S("error near line "));
    if (at != STR_NPOS) {
        usize colon = str_find(str_sub(first, at, first.len), S(": "));
        if (colon != STR_NPOS) first = str_sub(first, at + colon + 2, first.len);
    } else if (str_starts_with(first, S("Error: "))) {
        first = str_sub(first, 7, first.len);
    }
    // A result code at the end: " (19)".
    if (first.len > 3 && first.ptr[first.len - 1] == ')') {
        usize open = first.len - 1;
        while (open > 0 && first.ptr[open - 1] >= '0' && first.ptr[open - 1] <= '9') open--;
        if (open >= 2 && open < first.len - 1 && first.ptr[open - 1] == '(' &&
            first.ptr[open - 2] == ' ') {
            n->code = str_dup(arena, str_sub(first, open, first.len - 1));
            first = str_sub(first, 0, open - 2);
        }
    }
    n->message = str_dup(arena, first.len ? first : S("the statement failed"));
    if (rest.len) n->detail = str_dup(arena, rest);
}

static bool is_dot_command(Str sql) {
    for (u32 at = 0; at < sql.len;) {
        SqlToken t = sql_token(SQL_SQLITE, sql, at);
        if (t.kind != SQLT_SPACE && t.kind != SQLT_COMMENT)
            return sql.ptr[t.start] == '.' || sql.ptr[t.start] == '#';
        at = t.end > at ? t.end : at + 1;
    }
    return false;
}

static void start_next(Sqlite *s);

static void finish_request(Sqlite *s) {
    db_results_done(&s->res, s->cur.id, os_now_ns() - s->started_ns);
    free_req(&s->cur);
    s->has_cur = false;
    s->state = PG_IDLE;
    start_next(s);
}

static void send_text(Sqlite *s, Str sql) {
    reset_statement(s);
    // On a line of its own, so that a "--" comment at the end cannot swallow it.
    put(s, sql);
    put(s, S("\n;\n"));
    send_marker(s);
}

static void error_event(Sqlite *s, const DbStep *step, const PgNotice *n);

// The step to run now, or the end of the request.
static void run_step(Sqlite *s) {
    DbScript *sc = &s->cur.script;
    if (s->step >= sc->count) {
        finish_request(s);
        return;
    }
    const DbStep *step = &sc->steps[s->step];
    if (!step->control && (is_dot_command(step->sql) || memchr(step->sql.ptr, 0, step->sql.len))) {
        PgNotice n = {.severity = S("ERROR"),
                      .message = S("only SQL is sent to the sqlite3 program: its dot-commands "
                                   "(\".tables\", \".shell\"...) are not run")};
        error_event(s, step, &n);
        return;
    }
    send_text(s, step->sql);
}

// A statement failed: the request stops there, rolled back when it is atomic.
static void error_event(Sqlite *s, const DbStep *step, const PgNotice *n) {
    db_results_error(&s->res, s->cur.id, step->statement, n);
    if (s->cur.script.atomic && s->begun) {
        s->rolling = true;
        send_text(s, S(DB_SCRIPT_ROLLBACK));
        return;
    }
    finish_request(s);
}

static void start_next(Sqlite *s) {
    if (s->has_cur || !s->queue.len || s->state != PG_IDLE) return;
    s->cur = s->queue.items[0];
    array_remove(&s->queue, 0);
    s->has_cur = true;
    s->state = PG_BUSY;
    s->step = 0;
    s->rolling = s->begun = false;
    s->started_ns = os_now_ns();
    if (s->cur.why) {
        PgNotice n = {.severity = S("ERROR"), .message = str_from_cstr(s->cur.why)};
        db_results_error(&s->res, s->cur.id, 0, &n);
        finish_request(s);
        return;
    }
    run_step(s);
}

static void sq_run(void *p, u64 id, const PgQuery *q) {
    Sqlite *s = p;
    if (s->state == PG_FAILED || s->state == PG_CLOSED) {
        PgEvent *e = db_results_push(&s->res, PG_EV_ERROR, id);
        e->text = S("not connected");
        db_results_done(&s->res, id, 0);
        return;
    }
    // The steps point into the copy of the text, which lives as long as the request.
    SqReq r = {.id = id, .text = arena_new(0)};
    PgQuery copy = *q;
    copy.sql = str_dup(r.text, q->sql);
    if (!db_script_make(&r.script, SQL_SQLITE, &copy, "BEGIN", "COMMIT", &r.why))
        r.script.count = 0;
    array_push(&s->queue, r);
    start_next(s);
}

static void sq_noop(void *p, u64 id) {
    UNUSED(p);
    UNUSED(id);
}

// --- what the program writes -----------------------------------------------------------

static u32 type_of(SqliteKind k) {
    switch (k) {
    case SQLITE_INTEGER:
        return DB_OID_INT8;
    case SQLITE_REAL:
        return DB_OID_FLOAT8;
    case SQLITE_BLOB:
        return DB_OID_BYTEA;
    default:
        return DB_OID_TEXT;
    }
}

static void send_columns(Sqlite *s, const SqliteKind *kinds) {
    if (s->cols_sent) return;
    u32 *types = calloc(s->ncols ? s->ncols : 1, sizeof *types);
    ASSERT(types);
    for (u32 i = 0; i < s->ncols; i++) types[i] = kinds ? type_of(kinds[i]) : DB_OID_TEXT;
    const DbStep *step = &s->cur.script.steps[s->step];
    db_results_columns(&s->res, s->cur.id, step->statement, s->names, types, s->ncols);
    free(types);
    s->cols_sent = true;
}

static bool quiet_step(const Sqlite *s) {
    return s->state == PG_STARTING || s->rolling || s->cur.script.steps[s->step].control;
}

static void on_row(Sqlite *s, Str line) {
    if (s->state != PG_STARTING && !s->has_cur) {
        protocol_error(s, "a row outside of any statement");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str *cells = arena_alloc_n(scratch.arena, Str, SQLITE_MAX_COLUMNS);
    bool *nulls = arena_alloc_n(scratch.arena, bool, SQLITE_MAX_COLUMNS);
    SqliteKind *kinds = arena_alloc_n(scratch.arena, SqliteKind, SQLITE_MAX_COLUMNS);
    u32 n;
    if (!sqlite_parse_row(line, scratch.arena, cells, nulls, kinds, SQLITE_MAX_COLUMNS, &n)) {
        scratch_end(scratch);
        protocol_error(s, "a line that is not a row of values");
        return;
    }
    if (!s->header) {
        // The header: the columns' names, as quoted text.
        s->header = true;
        s->ncols = n;
        s->names_arena = arena_new(0);
        s->names = arena_alloc_n(s->names_arena, Str, n);
        for (u32 i = 0; i < n; i++) s->names[i] = str_dup(s->names_arena, cells[i]);
    } else if (n != s->ncols) {
        scratch_end(scratch);
        protocol_error(s, "a row with another number of values than its header");
        return;
    } else if (s->state == PG_STARTING) {
        if (n && !nulls[0])
            snprintf(s->version, sizeof s->version, "%.*s", (int)MIN(cells[0].len, 63),
                     cells[0].ptr);
    } else if (!quiet_step(s)) {
        send_columns(s, kinds);
        db_results_row(&s->res, cells, nulls);
    }
    scratch_end(scratch);
}

static void on_changes(Sqlite *s, Str line) {
    // "changes: 4   total_changes: 9"
    u64 v = 0;
    usize i = 9;
    while (i < line.len && line.ptr[i] == ' ') i++;
    usize digits = 0;
    while (i < line.len && line.ptr[i] >= '0' && line.ptr[i] <= '9' && digits < 19) {
        v = v * 10 + (u64)(line.ptr[i++] - '0');
        digits++;
    }
    if (!digits) {
        protocol_error(s, "a count of changes that is not a number");
        return;
    }
    s->changes = v;
    s->changes_seen = true;
}

static void complete_step(Sqlite *s, const DbStep *step) {
    ArenaMark scratch = scratch_begin(NULL);
    SqlInfo info = sql_classify(SQL_SQLITE, step->sql);
    const char *verb = info.verb[0] ? info.verb : "";
    bool counts = !strcmp(verb, "INSERT") || !strcmp(verb, "UPDATE") || !strcmp(verb, "DELETE") ||
                  !strcmp(verb, "REPLACE");
    Str tag;
    u64 rows;
    if (s->header) {
        send_columns(s, NULL);
        rows = db_results_rows(&s->res);
        bool select = !strcmp(verb, "SELECT") || !strcmp(verb, "WITH") || !strcmp(verb, "VALUES");
        tag = str_fmt(scratch.arena, "%s %llu", select ? "SELECT" : verb, (unsigned long long)rows);
    } else if (counts) {
        // The count of a statement that does not change rows is the previous one's: only these
        // four are read.
        rows = s->changes_seen ? s->changes : 0;
        tag = str_fmt(scratch.arena, "%s%s %llu", verb, !strcmp(verb, "INSERT") ? " 0" : "",
                      (unsigned long long)rows);
    } else {
        bool select = !strcmp(verb, "SELECT") || !strcmp(verb, "WITH") || !strcmp(verb, "VALUES");
        rows = 0;
        tag = select ? S("SELECT 0") : str_from_cstr(verb);
    }
    db_results_complete(&s->res, s->cur.id, step->statement, tag, rows,
                        os_now_ns() - s->started_ns);
    scratch_end(scratch);
}

static void on_marker(Sqlite *s, Str line) {
    Str rest = str_sub(line, strlen(MARKER_PREFIX), line.len);
    char want[64];
    snprintf(want, sizeof want, "%s-%llu", s->nonce, (unsigned long long)(s->seen_seq + 1));
    if (!str_eq(rest, str_from_cstr(want)) || s->seen_seq + 1 > s->sent_seq) {
        protocol_error(s, "a marker out of turn");
        return;
    }
    s->seen_seq++;
    bool failed = s->err.len > 0;
    PgNotice n;
    ArenaMark scratch = scratch_begin(NULL);
    if (failed) parse_error(scratch.arena, (Str){(const char *)s->err.items, s->err.len}, &n);
    array_clear(&s->err);
    if (s->state == PG_STARTING) {
        if (failed) {
            char why[400];
            snprintf(why, sizeof why, "cannot open the database: %.*s", STR_ARG(n.message));
            end_session(s, why);
        } else {
            s->state = PG_IDLE;
            PgEvent *e = db_results_push(&s->res, PG_EV_CONNECTED, 0);
            e->text = str_fmt(e->arena, "SQLite %s", s->version);
            start_next(s);
        }
        scratch_end(scratch);
        return;
    }
    if (!s->has_cur) {
        scratch_end(scratch);
        protocol_error(s, "a marker outside of any request");
        return;
    }
    if (s->rolling) {
        reset_statement(s);
        finish_request(s);
        scratch_end(scratch);
        return;
    }
    const DbStep *step = &s->cur.script.steps[s->step];
    if (failed) {
        reset_statement(s);
        error_event(s, step, &n);
        scratch_end(scratch);
        return;
    }
    if (step->control)
        s->begun = true;
    else
        complete_step(s, step);
    reset_statement(s);
    s->step++;
    run_step(s);
    scratch_end(scratch);
}

static void on_record(Sqlite *s, Str line) {
    if (str_starts_with(line, S(MARKER_PREFIX)))
        on_marker(s, line);
    else if (str_starts_with(line, S("changes: ")))
        on_changes(s, line);
    else
        on_row(s, line);
}

static void sq_feed(void *p, const void *data, usize len) {
    Sqlite *s = p;
    if (s->state == PG_FAILED || s->state == PG_CLOSED) return;
    array_append(&s->in, (const u8 *)data, len);
    // A record ends at a newline outside a quoted string; one may span many reads.
    while (s->state != PG_FAILED && s->state != PG_CLOSED) {
        usize i = MAX(s->scan, s->head);
        for (; i < s->in.len; i++) {
            u8 ch = s->in.items[i];
            if (ch == '\'')
                s->scan_quote = !s->scan_quote;
            else if (ch == '\n' && !s->scan_quote)
                break;
        }
        if (i == s->in.len) {
            s->scan = i;
            if (s->in.len - s->head > s->max_result_bytes + MB(1))
                protocol_error(s, "a row larger than max_result_mb");
            break;
        }
        Str line = {(const char *)s->in.items + s->head, i - s->head};
        s->head = s->scan = i + 1;
        on_record(s, line);
    }
    if (s->head > KB(64) && s->head * 2 > s->in.len) {
        memmove(s->in.items, s->in.items + s->head, s->in.len - s->head);
        s->in.len -= s->head;
        s->scan -= MIN(s->scan, s->head);
        s->head = 0;
    }
}

static void sq_feed_err(void *p, const void *data, usize len) {
    Sqlite *s = p;
    if (s->err.len + len > KB(64)) len = s->err.len < KB(64) ? KB(64) - s->err.len : 0;
    array_append(&s->err, (const u8 *)data, len);
}

static Str sq_out(void *p) {
    Sqlite *s = p;
    return (Str){(const char *)s->out.items, s->out.len};
}

static void sq_sent(void *p, usize n) {
    Sqlite *s = p;
    n = MIN(n, s->out.len);
    if (!n) return; // nothing sent, and nothing may be allocated yet
    memmove(s->out.items, s->out.items + n, s->out.len - n);
    s->out.len -= n;
}

static PgState sq_state(const void *p) {
    return ((const Sqlite *)p)->state;
}

static bool sq_next_event(void *p, PgEvent *out) {
    return db_results_next(&((Sqlite *)p)->res, out);
}

static void sq_tick(void *p, u64 now_ns) {
    UNUSED(p);
    UNUSED(now_ns);
}

static u64 sq_deadline(const void *p) {
    UNUSED(p);
    return 0;
}

static Str sq_parameter(const void *p, const char *name) {
    const Sqlite *s = p;
    if (!strcmp(name, "server_version")) return str_from_cstr(s->version);
    if (!strcmp(name, "default_transaction_read_only")) return s->read_only ? S("on") : S("off");
    return S("");
}

static void sq_terminate(void *p) {
    Sqlite *s = p;
    if (s->state == PG_FAILED || s->state == PG_CLOSED) return;
    put(s, S(".quit\n"));
}

const DbSessionOps k_sqlite_session = {
    .open = sq_open,
    .free = sq_free,
    .start = sq_start,
    .feed = sq_feed,
    .feed_err = sq_feed_err,
    .out = sq_out,
    .sent = sq_sent,
    .eof = sq_eof,
    .state = sq_state,
    .next_event = sq_next_event,
    .run = sq_run,
    .fetch = sq_noop,
    .finish = sq_noop,
    .tick = sq_tick,
    .deadline = sq_deadline,
    .parameter = sq_parameter,
    .terminate = sq_terminate,
};
