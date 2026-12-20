#include "db/session.h"

#include <string.h>

static const char *const k_ssl_names[] = {"disable", "allow",     "prefer",
                                          "require", "verify-ca", "verify-full"};

bool db_ssl_mode_parse(Str text, DbSslMode *out) {
    for (u32 i = 0; i < ARRAY_LEN(k_ssl_names); i++) {
        if (str_eq(text, str_from_cstr(k_ssl_names[i]))) {
            *out = (DbSslMode)i;
            return true;
        }
    }
    return false;
}

const char *db_ssl_mode_name(DbSslMode mode) {
    return (u32)mode < ARRAY_LEN(k_ssl_names) ? k_ssl_names[mode] : "?";
}

// --- results ---------------------------------------------------------------------------

void db_results_init(DbResults *r, usize max_result_bytes) {
    memset(r, 0, sizeof *r);
    r->cap = max_result_bytes ? max_result_bytes : MB(256);
}

static void drop_page(DbResults *r) {
    if (r->page_arena) arena_free(r->page_arena);
    r->page_arena = NULL;
    array_clear(&r->cells);
    array_clear(&r->nulls);
    r->page_rows = 0;
    r->page_bytes = 0;
}

void db_results_free(DbResults *r) {
    for (usize i = r->head; i < r->events.len; i++) pg_event_free(&r->events.items[i]);
    array_free(&r->events);
    drop_page(r);
    array_free(&r->cells);
    array_free(&r->nulls);
}

PgEvent *db_results_push(DbResults *r, PgEventKind kind, u64 request) {
    PgEvent e = {0};
    e.kind = kind;
    e.request = request;
    e.arena = arena_new(KB(4));
    array_push(&r->events, e);
    return &r->events.items[r->events.len - 1];
}

bool db_results_next(DbResults *r, PgEvent *out) {
    if (r->head >= r->events.len) {
        array_clear(&r->events);
        r->head = 0;
        return false;
    }
    *out = r->events.items[r->head++];
    return true;
}

void db_results_columns(DbResults *r, u64 request, u32 statement, const Str *names,
                        const u32 *types, u32 count) {
    drop_page(r);
    r->request = request;
    r->statement = statement;
    r->cols = count;
    r->open = true;
    r->dropping = r->truncated = false;
    r->bytes = 0;
    r->rows = 0;
    PgEvent *e = db_results_push(r, PG_EV_COLUMNS, request);
    e->statement = statement;
    e->column_count = count;
    e->columns = arena_alloc_n(e->arena, PgColumn, count ? count : 1);
    for (u32 i = 0; i < count; i++) {
        e->columns[i].name = str_dup(e->arena, str_sub(names[i], 0, 1024));
        e->columns[i].type_oid = types && types[i] ? types[i] : DB_OID_TEXT;
        e->columns[i].type_size = -1;
        e->columns[i].type_mod = -1;
    }
}

static void flush_page(DbResults *r) {
    if (!r->page_rows) {
        drop_page(r);
        return;
    }
    PgPage *page = arena_alloc(r->page_arena, PgPage);
    page->arena = r->page_arena;
    page->rows = r->page_rows;
    page->cols = r->cols;
    page->bytes = r->page_bytes;
    usize n = r->cells.len;
    page->cells = arena_alloc_n(r->page_arena, Str, n ? n : 1);
    page->nulls = arena_alloc_n(r->page_arena, bool, n ? n : 1);
    if (n) {
        memcpy(page->cells, r->cells.items, n * sizeof(Str));
        memcpy(page->nulls, r->nulls.items, n * sizeof(bool));
    }
    PgEvent *e = db_results_push(r, PG_EV_ROWS, r->request);
    e->page = page;
    e->statement = r->statement;
    r->page_arena = NULL; // the page's now
    array_clear(&r->cells);
    array_clear(&r->nulls);
    r->page_rows = 0;
    r->page_bytes = 0;
}

void db_results_row(DbResults *r, const Str *cells, const bool *nulls) {
    if (!r->open) return;
    r->rows++;
    if (r->dropping) return;
    // A row costs something even with no column, so that rows of nothing meet the cap too.
    usize bytes = sizeof(Str);
    for (u32 i = 0; i < r->cols; i++) bytes += cells[i].len + sizeof(Str) + 1;
    if (r->bytes + bytes > r->cap) {
        r->dropping = true;
        r->truncated = true;
        return;
    }
    r->bytes += bytes;
    if (!r->page_arena) r->page_arena = arena_new(0);
    for (u32 i = 0; i < r->cols; i++) {
        bool null = nulls && nulls[i];
        array_push(&r->cells, null ? (Str){0} : str_dup(r->page_arena, cells[i]));
        array_push(&r->nulls, null);
        r->page_bytes += cells[i].len;
    }
    r->page_rows++;
    if (r->page_rows >= PG_PAGE_ROWS || r->page_bytes >= PG_PAGE_BYTES) flush_page(r);
}

u64 db_results_rows(const DbResults *r) {
    return r->open ? r->rows : 0;
}

void db_results_complete(DbResults *r, u64 request, u32 statement, Str tag, u64 rows,
                         u64 elapsed_ns) {
    flush_page(r);
    PgEvent *e = db_results_push(r, PG_EV_COMPLETE, request);
    e->text = str_dup(e->arena, str_sub(tag, 0, 256));
    e->statement = statement;
    e->rows = rows;
    e->truncated = r->open && r->truncated;
    e->elapsed_ns = elapsed_ns;
    r->open = false;
}

static void copy_notice(Arena *arena, PgNotice *dst, const PgNotice *src) {
    *dst = *src;
    Str *fields[] = {&dst->severity, &dst->code,   &dst->message, &dst->detail, &dst->hint,
                     &dst->where,    &dst->schema, &dst->table,   &dst->column, &dst->constraint};
    for (usize i = 0; i < ARRAY_LEN(fields); i++)
        *fields[i] = str_dup(arena, str_sub(*fields[i], 0, 8192));
}

void db_results_error(DbResults *r, u64 request, u32 statement, const PgNotice *notice) {
    drop_page(r);
    r->open = false;
    PgEvent *e = db_results_push(r, PG_EV_ERROR, request);
    copy_notice(e->arena, &e->notice, notice);
    e->has_notice = true;
    e->text = e->notice.message;
    e->statement = statement;
}

void db_results_notice(DbResults *r, u64 request, const PgNotice *notice) {
    PgEvent *e = db_results_push(r, PG_EV_NOTICE, request);
    copy_notice(e->arena, &e->notice, notice);
    e->has_notice = true;
    e->text = e->notice.message;
}

void db_results_done(DbResults *r, u64 request, u64 elapsed_ns) {
    drop_page(r);
    r->open = false;
    PgEvent *e = db_results_push(r, PG_EV_DONE, request);
    e->elapsed_ns = elapsed_ns;
}

// --- the statements of a request -------------------------------------------------------

#define DB_SCRIPT_MAX 4096

static bool complete(SqlDialect d, Str text) {
    for (u32 at = 0; at < text.len;) {
        SqlToken t = sql_token(d, text, at);
        if (t.kind == SQLT_UNTERMINATED) return false;
        at = t.end > at ? t.end : at + 1;
    }
    return true;
}

bool db_script_make(DbScript *out, SqlDialect d, const PgQuery *q, const char *begin,
                    const char *commit, const char **why) {
    memset(out, 0, sizeof *out);
    out->arena = arena_new(0);
    out->atomic = q->atomic;
    *why = NULL;
    Str sql = q->param_count ? sql_bind(out->arena, d, q->sql, q->params, q->nulls, q->param_count)
                             : q->sql;
    SqlRange *ranges = arena_alloc_n(out->arena, SqlRange, DB_SCRIPT_MAX);
    u32 n = sql_split_batches(d, sql, ranges, DB_SCRIPT_MAX);
    if (n > DB_SCRIPT_MAX) {
        *why = "the script has more than 4096 statements";
        return false;
    }
    out->steps = arena_alloc_n(out->arena, DbStep, n + 2);
    if (n && q->atomic) out->steps[out->count++] = (DbStep){str_from_cstr(begin), true, 0};
    for (u32 i = 0; i < n; i++) {
        Str one = str_sub(sql, ranges[i].start, ranges[i].end);
        if (!complete(d, one)) {
            *why = "a statement is not complete: a quote or a comment is left open";
            return false;
        }
        out->steps[out->count++] = (DbStep){one, false, i};
    }
    if (n && q->atomic) out->steps[out->count++] = (DbStep){str_from_cstr(commit), true, n};
    return true;
}

void db_script_free(DbScript *s) {
    if (s->arena) arena_free(s->arena);
    memset(s, 0, sizeof *s);
}
