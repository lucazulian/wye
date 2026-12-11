#include "db/catalog.h"

#include "db/sql.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const k_cat_group_names[GROUP_COUNT] = {
    "tables", "views",  "materialized views", "foreign tables", "sequences", "functions",
    "keys",   "indexes"};

static char *dup_str(Str s) {
    char *p = malloc(s.len + 1);
    ASSERT(p);
    if (s.len) memcpy(p, s.ptr, s.len); // a NULL cell has no bytes to point at
    p[s.len] = 0;
    return p;
}

static CatNode *node_new(Catalog *c, CatNode *parent, CatKind kind, Str name) {
    CatNode *n = calloc(1, sizeof *n);
    ASSERT(n);
    n->kind = kind;
    n->parent = parent;
    n->serial = ++c->next_serial;
    n->name = dup_str(name);
    n->estimate = -1;
    map_put(&c->by_serial, n->serial, (u64)(uintptr_t)n);
    if (parent) array_push(&parent->children, n);
    return n;
}

static void node_free(Catalog *c, CatNode *n) {
    for (usize i = 0; i < n->children.len; i++) node_free(c, n->children.items[i]);
    array_free(&n->children);
    map_remove(&c->by_serial, n->serial);
    free(n->name);
    free(n->detail);
    free(n->comment);
    free(n->def);
    free(n->error);
    free(n);
}

void catalog_init(Catalog *c, const char *source_name, const char *database) {
    memset(c, 0, sizeof *c);
    snprintf(c->database, sizeof c->database, "%s", database ? database : "");
    c->root = node_new(c, NULL, CAT_ROOT, str_from_cstr(source_name));
}

static void free_columns(Catalog *c) {
    for (usize i = 0; i < c->columns.len; i++) {
        CatColumnInfo *ci = &c->columns.items[i];
        free(ci->schema);
        free(ci->table);
        free(ci->column);
        free(ci->type);
    }
    array_free(&c->columns);
    c->columns_loaded = c->columns_loading = c->columns_failed = false;
}

void catalog_free(Catalog *c) {
    if (c->root) node_free(c, c->root);
    c->root = NULL;
    map_free(&c->by_serial);
    free_columns(c);
}

static void drop_children(Catalog *c, CatNode *n) {
    for (usize i = 0; i < n->children.len; i++) node_free(c, n->children.items[i]);
    array_clear(&n->children);
}

void catalog_clear(Catalog *c, CatNode *n) {
    drop_children(c, n);
    n->loaded = false;
    n->loading = 0;
    free(n->error);
    n->error = NULL;
    if (n == c->root) free_columns(c);
}

CatNode *catalog_find(Catalog *c, u64 serial) {
    u64 v;
    return map_get(&c->by_serial, serial, &v) ? (CatNode *)(uintptr_t)v : NULL;
}

bool catalog_is_relation(CatKind k) {
    return k == CAT_TABLE || k == CAT_PARTITIONED || k == CAT_VIEW || k == CAT_MATVIEW ||
           k == CAT_FOREIGN || k == CAT_SEQUENCE;
}

u32 catalog_loads(const CatNode *n, CatQuery out[3]) {
    if (n->loaded || n->loading) return 0;
    switch (n->kind) {
    case CAT_ROOT:
        out[0] = CQ_DATABASES;
        return 1;
    case CAT_DATABASE:
        if (!n->current) return 0; // another database needs a connection of its own
        out[0] = CQ_SCHEMAS;
        return 1;
    case CAT_SCHEMA:
        out[0] = CQ_RELATIONS;
        out[1] = CQ_FUNCTIONS;
        return 2;
    case CAT_TABLE:
    case CAT_PARTITIONED:
    case CAT_FOREIGN:
        out[0] = CQ_COLUMNS;
        out[1] = CQ_CONSTRAINTS;
        out[2] = CQ_INDEXES;
        return 3;
    case CAT_VIEW:
    case CAT_MATVIEW:
        out[0] = CQ_COLUMNS;
        return 1;
    default:
        return 0;
    }
}

static const char *const k_queries[CQ_COUNT] = {
    [CQ_DATABASES] = "SELECT datname FROM pg_database WHERE NOT datistemplate AND datallowconn "
                     "ORDER BY 1",
    [CQ_SCHEMAS] = "SELECT oid, nspname FROM pg_namespace WHERE $1 OR (nspname NOT LIKE "
                   "'pg\\_%' AND nspname <> 'information_schema') ORDER BY 2",
    [CQ_RELATIONS] = "SELECT c.oid, c.relname, c.relkind, c.reltuples, "
                     "obj_description(c.oid, 'pg_class') FROM pg_class c "
                     "WHERE c.relnamespace = $1 AND c.relkind IN ('r','p','v','m','f','S') "
                     "ORDER BY 2",
    [CQ_FUNCTIONS] = "SELECT p.oid, p.proname, pg_get_function_identity_arguments(p.oid), "
                     "p.prokind FROM pg_proc p WHERE p.pronamespace = $1 ORDER BY 2, 3",
    [CQ_COLUMNS] = "SELECT a.attnum, a.attname, format_type(a.atttypid, a.atttypmod), "
                   "a.attnotnull, pg_get_expr(d.adbin, d.adrelid), "
                   "col_description(a.attrelid, a.attnum) FROM pg_attribute a "
                   "LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum "
                   "WHERE a.attrelid = $1 AND a.attnum > 0 AND NOT a.attisdropped "
                   "ORDER BY a.attnum",
    [CQ_CONSTRAINTS] = "SELECT conname, contype, pg_get_constraintdef(oid), conkey, "
                       "confrelid::regclass::text FROM pg_constraint WHERE conrelid = $1 "
                       "ORDER BY conname",
    [CQ_INDEXES] = "SELECT i.relname, pg_get_indexdef(x.indexrelid), x.indisunique, "
                   "x.indisprimary FROM pg_index x JOIN pg_class i ON i.oid = x.indexrelid "
                   "WHERE x.indrelid = $1 ORDER BY 1",
    [CQ_COMPLETION] = "SELECT n.nspname, c.relname, a.attname, "
                      "format_type(a.atttypid, a.atttypmod) FROM pg_attribute a "
                      "JOIN pg_class c ON c.oid = a.attrelid "
                      "JOIN pg_namespace n ON n.oid = c.relnamespace "
                      "WHERE c.relkind IN ('r','p','v','m','f') AND a.attnum > 0 "
                      "AND NOT a.attisdropped AND ($1 OR (n.nspname NOT LIKE 'pg\\_%' "
                      "AND n.nspname <> 'information_schema')) ORDER BY 1, 2, a.attnum "
                      "LIMIT 200000",
};

void catalog_query(const Catalog *c, const CatNode *n, CatQuery q, Arena *arena, PgQuery *out) {
    memset(out, 0, sizeof *out);
    out->sql = str_from_cstr(k_queries[q]);
    Str *params = arena_alloc_n(arena, Str, 1);
    switch (q) {
    case CQ_SCHEMAS:
    case CQ_COMPLETION:
        params[0] = c->system_schemas ? S("true") : S("false");
        out->param_count = 1;
        break;
    case CQ_DATABASES:
        break;
    default:
        params[0] = str_fmt(arena, "%u", n->oid);
        out->param_count = 1;
        break;
    }
    out->params = params;
}

static void set_str(char **dst, Str s, bool is_null) {
    free(*dst);
    *dst = is_null ? NULL : dup_str(s);
}

void catalog_begin(Catalog *c, CatNode *n, CatQuery q) {
    switch (q) {
    case CQ_DATABASES:
    case CQ_SCHEMAS:
    case CQ_RELATIONS:
    case CQ_COLUMNS:
        // The first query of a node replaces what it showed.
        drop_children(c, n);
        break;
    case CQ_COMPLETION:
        free_columns(c);
        c->columns_loading = true;
        break;
    default:
        break;
    }
    if (q != CQ_COMPLETION) n->loading++;
}

static CatNode *group_of(Catalog *c, CatNode *n, CatGroup g) {
    for (usize i = 0; i < n->children.len; i++)
        if (n->children.items[i]->kind == CAT_GROUP && n->children.items[i]->group == g)
            return n->children.items[i];
    CatNode *grp = node_new(c, n, CAT_GROUP, str_from_cstr(k_cat_group_names[g]));
    grp->group = (u8)g;
    grp->loaded = true;
    return grp;
}

static u32 parse_u32(Str s) {
    u32 v = 0;
    for (usize i = 0; i < s.len && i < 10; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return 0;
        v = v * 10 + (u32)(s.ptr[i] - '0');
    }
    return v;
}

static bool schema_shown(const Catalog *c, Str name) {
    if (!c->schema_count) return true;
    for (u32 i = 0; i < c->schema_count; i++)
        if (str_eq(str_from_cstr(c->schemas[i]), name)) return true;
    return false;
}

void catalog_rows(Catalog *c, CatNode *n, CatQuery q, const PgPage *page) {
    for (u32 r = 0; r < page->rows; r++) {
        const Str *cell = page->cells + (usize)r * page->cols;
        const bool *null = page->nulls + (usize)r * page->cols;
        switch (q) {
        case CQ_DATABASES: {
            if (page->cols < 1) return;
            CatNode *d = node_new(c, n, CAT_DATABASE, cell[0]);
            d->current = str_eq(cell[0], str_from_cstr(c->database));
            if (!d->current) d->loaded = true; // nothing to open
            break;
        }
        case CQ_SCHEMAS: {
            if (page->cols < 2 || !schema_shown(c, cell[1])) break;
            CatNode *s = node_new(c, n, CAT_SCHEMA, cell[1]);
            s->oid = parse_u32(cell[0]);
            break;
        }
        case CQ_RELATIONS: {
            if (page->cols < 5 || !cell[2].len) break;
            char kind = cell[2].ptr[0];
            CatKind k = kind == 'r'   ? CAT_TABLE
                        : kind == 'p' ? CAT_PARTITIONED
                        : kind == 'v' ? CAT_VIEW
                        : kind == 'm' ? CAT_MATVIEW
                        : kind == 'f' ? CAT_FOREIGN
                                      : CAT_SEQUENCE;
            CatGroup g = k == CAT_TABLE || k == CAT_PARTITIONED ? GROUP_TABLES
                         : k == CAT_VIEW                        ? GROUP_VIEWS
                         : k == CAT_MATVIEW                     ? GROUP_MATVIEWS
                         : k == CAT_FOREIGN                     ? GROUP_FOREIGN
                                                                : GROUP_SEQUENCES;
            CatNode *o = node_new(c, group_of(c, n, g), k, cell[1]);
            o->oid = parse_u32(cell[0]);
            o->code = kind;
            char num[64];
            snprintf(num, sizeof num, "%.*s", (int)MIN(cell[3].len, 63), cell[3].ptr);
            o->estimate = null[3] ? -1 : strtod(num, NULL);
            set_str(&o->comment, cell[4], null[4]);
            if (k == CAT_SEQUENCE) o->loaded = true;
            break;
        }
        case CQ_FUNCTIONS: {
            if (page->cols < 4 || !cell[3].len) break;
            char kind = cell[3].ptr[0];
            CatKind k = kind == 'p' ? CAT_PROCEDURE : kind == 'a' ? CAT_AGGREGATE : CAT_FUNCTION;
            CatNode *f = node_new(c, group_of(c, n, GROUP_FUNCTIONS), k, cell[1]);
            f->oid = parse_u32(cell[0]);
            f->code = kind;
            set_str(&f->detail, cell[2], null[2]);
            f->loaded = true;
            break;
        }
        case CQ_COLUMNS: {
            if (page->cols < 6) break;
            CatNode *col = node_new(c, n, CAT_COLUMN, cell[1]);
            col->attnum = (u16)parse_u32(cell[0]);
            set_str(&col->detail, cell[2], null[2]);
            col->not_null = cell[3].len && cell[3].ptr[0] == 't';
            set_str(&col->def, cell[4], null[4]);
            set_str(&col->comment, cell[5], null[5]);
            col->loaded = true;
            break;
        }
        case CQ_CONSTRAINTS: {
            if (page->cols < 5 || !cell[1].len) break;
            CatNode *k = node_new(c, group_of(c, n, GROUP_KEYS), CAT_KEY, cell[0]);
            k->code = cell[1].ptr[0];
            set_str(&k->detail, cell[2], null[2]);
            k->loaded = true;
            if (k->code == 'p' && !null[3]) {
                // conkey is "{1,3}": mark those columns as the primary key, in that order.
                Str keys = cell[3];
                u32 v = 0;
                bool in_num = false;
                for (usize i = 0; i <= keys.len; i++) {
                    char ch = i < keys.len ? keys.ptr[i] : ',';
                    if (ch >= '0' && ch <= '9') {
                        v = v * 10 + (u32)(ch - '0');
                        in_num = true;
                    } else if (in_num) {
                        for (usize m = 0; m < n->children.len; m++)
                            if (n->children.items[m]->kind == CAT_COLUMN &&
                                n->children.items[m]->attnum == v)
                                n->children.items[m]->primary = true;
                        v = 0;
                        in_num = false;
                    }
                }
            }
            break;
        }
        case CQ_INDEXES: {
            if (page->cols < 4) break;
            CatNode *x = node_new(c, group_of(c, n, GROUP_INDEXES), CAT_INDEX, cell[0]);
            set_str(&x->detail, cell[1], null[1]);
            x->unique = cell[2].len && cell[2].ptr[0] == 't';
            x->primary = cell[3].len && cell[3].ptr[0] == 't';
            x->loaded = true;
            break;
        }
        case CQ_COMPLETION: {
            if (page->cols < 4) break;
            CatColumnInfo ci = {dup_str(cell[0]), dup_str(cell[1]), dup_str(cell[2]),
                                dup_str(null[3] ? S("") : cell[3])};
            array_push(&c->columns, ci);
            break;
        }
        default:
            break;
        }
    }
}

void catalog_end(Catalog *c, CatNode *n, CatQuery q, const char *error) {
    if (q == CQ_COMPLETION) {
        c->columns_loading = false;
        c->columns_loaded = !error;
        c->columns_failed = error != NULL;
        return;
    }
    if (n->loading) n->loading--;
    if (error) {
        free(n->error);
        n->error = dup_str(str_from_cstr(error));
    }
    if (!n->loading) n->loaded = !n->error;
}

// The schema node above an object, and the object's own name.
bool catalog_object_name(const CatNode *n, const char **schema, const char **name) {
    if (!catalog_is_relation(n->kind) && n->kind != CAT_FUNCTION && n->kind != CAT_PROCEDURE &&
        n->kind != CAT_AGGREGATE)
        return false;
    const CatNode *p = n->parent;
    while (p && p->kind != CAT_SCHEMA) p = p->parent;
    if (!p) return false;
    *schema = p->name;
    *name = n->name;
    return true;
}

// --- DDL -------------------------------------------------------------------------------

bool catalog_ddl_query(const CatNode *n, Arena *arena, PgQuery *out) {
    memset(out, 0, sizeof *out);
    switch (n->kind) {
    case CAT_VIEW:
    case CAT_MATVIEW:
        out->sql = S("SELECT pg_get_viewdef($1::oid, true)");
        break;
    case CAT_FUNCTION:
    case CAT_PROCEDURE:
        out->sql = S("SELECT pg_get_functiondef($1::oid)");
        break;
    default:
        return false;
    }
    Str *params = arena_alloc_n(arena, Str, 1);
    params[0] = str_fmt(arena, "%u", n->oid);
    out->params = params;
    out->param_count = 1;
    return true;
}

Str catalog_ddl_wrap(const CatNode *n, Str definition, Arena *arena) {
    const char *schema, *name;
    if ((n->kind != CAT_VIEW && n->kind != CAT_MATVIEW) || !catalog_object_name(n, &schema, &name))
        return str_dup(arena, definition); // a function's definition is whole already
    Str q = sql_qualified(arena, str_from_cstr(schema), str_from_cstr(name));
    Str body = str_trim(definition);
    if (body.len && body.ptr[body.len - 1] == ';') body.len--;
    return str_fmt(arena, "CREATE %s %.*s AS\n%.*s;\n",
                   n->kind == CAT_MATVIEW ? "MATERIALIZED VIEW" : "OR REPLACE VIEW", STR_ARG(q),
                   STR_ARG(body));
}

static const CatNode *table_group(const CatNode *t, CatGroup g) {
    for (usize i = 0; i < t->children.len; i++)
        if (t->children.items[i]->kind == CAT_GROUP && t->children.items[i]->group == g)
            return t->children.items[i];
    return NULL;
}

Str catalog_table_ddl(const CatNode *t, Arena *arena) {
    const char *schema, *name;
    if (!catalog_object_name(t, &schema, &name)) return S("");
    ArenaMark scratch = scratch_begin(arena);
    Str q = sql_qualified(scratch.arena, str_from_cstr(schema), str_from_cstr(name));
    ByteBuf out = {0};
#define PUT(s)                                                                                     \
    do {                                                                                           \
        Str s_ = (s);                                                                              \
        array_append(&out, (const u8 *)s_.ptr, s_.len);                                            \
    } while (0)
    PUT(str_fmt(scratch.arena, "CREATE %sTABLE %.*s (\n", t->kind == CAT_FOREIGN ? "FOREIGN " : "",
                STR_ARG(q)));
    bool first = true;
    for (usize i = 0; i < t->children.len; i++) {
        const CatNode *col = t->children.items[i];
        if (col->kind != CAT_COLUMN) continue;
        Str id = sql_quote_ident(scratch.arena, str_from_cstr(col->name));
        PUT(str_fmt(scratch.arena, "%s    %.*s %s", first ? "" : ",\n", STR_ARG(id),
                    col->detail ? col->detail : "text"));
        if (col->def) PUT(str_fmt(scratch.arena, " DEFAULT %s", col->def));
        if (col->not_null) PUT(S(" NOT NULL"));
        first = false;
    }
    const CatNode *keys = table_group(t, GROUP_KEYS);
    for (usize i = 0; keys && i < keys->children.len; i++) {
        const CatNode *k = keys->children.items[i];
        // NOT NULL constraints (PostgreSQL 18) are already on their columns.
        if (k->code == 'n') continue;
        Str id = sql_quote_ident(scratch.arena, str_from_cstr(k->name));
        PUT(str_fmt(scratch.arena, "%s    CONSTRAINT %.*s %s", first ? "" : ",\n", STR_ARG(id),
                    k->detail ? k->detail : ""));
        first = false;
    }
    PUT(S("\n);\n"));
    // Indexes, except those a constraint made (they carry its name).
    const CatNode *indexes = table_group(t, GROUP_INDEXES);
    for (usize i = 0; indexes && i < indexes->children.len; i++) {
        const CatNode *x = indexes->children.items[i];
        bool of_constraint = false;
        for (usize k = 0; keys && k < keys->children.len; k++)
            if (!strcmp(keys->children.items[k]->name, x->name)) of_constraint = true;
        if (of_constraint || !x->detail) continue;
        PUT(str_fmt(scratch.arena, "%s;\n", x->detail));
    }
    if (t->comment)
        PUT(str_fmt(scratch.arena, "COMMENT ON TABLE %.*s IS %.*s;\n", STR_ARG(q),
                    STR_ARG(sql_quote_literal(scratch.arena, str_from_cstr(t->comment)))));
    for (usize i = 0; i < t->children.len; i++) {
        const CatNode *col = t->children.items[i];
        if (col->kind != CAT_COLUMN || !col->comment) continue;
        Str id = sql_quote_ident(scratch.arena, str_from_cstr(col->name));
        PUT(str_fmt(scratch.arena, "COMMENT ON COLUMN %.*s.%.*s IS %.*s;\n", STR_ARG(q),
                    STR_ARG(id),
                    STR_ARG(sql_quote_literal(scratch.arena, str_from_cstr(col->comment)))));
    }
#undef PUT
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
    return result;
}

// --- table pages -----------------------------------------------------------------------

void catalog_table_query(const TablePage *p, Arena *arena, PgQuery *out) {
    memset(out, 0, sizeof *out);
    ArenaMark scratch = scratch_begin(arena);
    Str q = sql_qualified(scratch.arena, str_from_cstr(p->schema), str_from_cstr(p->table));
    // Fragments are put on lines of their own, so a "--" comment in one ends with its line
    // instead of swallowing the LIMIT.
    bool keyset = p->key_count && !p->order_by.len;
    Str keys = S("");
    for (u32 i = 0; keyset && i < p->key_count; i++) {
        Str id = sql_quote_ident(scratch.arena, str_from_cstr(p->key_columns[i]));
        keys = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(keys), i ? ", " : "", STR_ARG(id));
    }
    Str where = p->where.len ? str_fmt(scratch.arena, "(\n%.*s\n)", STR_ARG(p->where)) : S("");
    if (keyset && p->after) {
        Str values = S("");
        for (u32 i = 0; i < p->key_count; i++)
            values = str_fmt(scratch.arena, "%.*s%s$%u", STR_ARG(values), i ? ", " : "", i + 1);
        Str cond = str_fmt(scratch.arena, "(%.*s) > (%.*s)", STR_ARG(keys), STR_ARG(values));
        where = where.len ? str_fmt(scratch.arena, "%.*s AND %.*s", STR_ARG(where), STR_ARG(cond))
                          : cond;
        Str *params = arena_alloc_n(arena, Str, p->key_count);
        for (u32 i = 0; i < p->key_count; i++) params[i] = str_dup(arena, p->after[i]);
        out->params = params;
        out->param_count = p->key_count;
    }
    Str order = p->order_by.len ? str_fmt(scratch.arena, "\nORDER BY\n%.*s\n", STR_ARG(p->order_by))
                : keyset        ? str_fmt(scratch.arena, " ORDER BY %.*s", STR_ARG(keys))
                                : S("");
    Str offset = !keyset && p->offset
                     ? str_fmt(scratch.arena, " OFFSET %llu", (unsigned long long)p->offset)
                     : S("");
    out->sql = str_fmt(arena, "SELECT * FROM %.*s%s%.*s%.*s LIMIT %u%.*s", STR_ARG(q),
                       where.len ? " WHERE " : "", STR_ARG(where), STR_ARG(order), p->limit,
                       STR_ARG(offset));
    scratch_end(scratch);
}

void catalog_count_query(const char *schema, const char *table, Str where, Arena *arena,
                         PgQuery *out) {
    memset(out, 0, sizeof *out);
    ArenaMark scratch = scratch_begin(arena);
    Str q = sql_qualified(scratch.arena, str_from_cstr(schema), str_from_cstr(table));
    out->sql = where.len ? str_fmt(arena, "SELECT count(*) FROM %.*s WHERE (\n%.*s\n)", STR_ARG(q),
                                   STR_ARG(where))
                         : str_fmt(arena, "SELECT count(*) FROM %.*s", STR_ARG(q));
    scratch_end(scratch);
}
