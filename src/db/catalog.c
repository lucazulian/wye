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

// The queries of each dialect give the same columns, in the same order, as PostgreSQL's:
// catalog_rows reads them all alike. PostgreSQL finds objects by oid; the others by name,
// $1 the schema and $2 the table, and {schema} (SQLite) is the schema as a quoted name.
static const char *const k_queries[SQL_DIALECT_COUNT][CQ_COUNT] = {
    [SQL_POSTGRES] =
        {
            [CQ_DATABASES] = "SELECT datname FROM pg_database WHERE NOT datistemplate AND "
                             "datallowconn ORDER BY 1",
            [CQ_SCHEMAS] = "SELECT oid, nspname FROM pg_namespace WHERE $1 OR (nspname NOT "
                           "LIKE 'pg\\_%' AND nspname <> 'information_schema') ORDER BY 2",
            [CQ_RELATIONS] = "SELECT c.oid, c.relname, c.relkind, c.reltuples, "
                             "obj_description(c.oid, 'pg_class') FROM pg_class c "
                             "WHERE c.relnamespace = $1 AND c.relkind IN "
                             "('r','p','v','m','f','S') ORDER BY 2",
            [CQ_FUNCTIONS] = "SELECT p.oid, p.proname, pg_get_function_identity_arguments(p.oid), "
                             "p.prokind FROM pg_proc p WHERE p.pronamespace = $1 ORDER BY 2, 3",
            [CQ_COLUMNS] = "SELECT a.attnum, a.attname, format_type(a.atttypid, a.atttypmod), "
                           "a.attnotnull, pg_get_expr(d.adbin, d.adrelid), "
                           "col_description(a.attrelid, a.attnum) FROM pg_attribute a "
                           "LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND "
                           "d.adnum = a.attnum WHERE a.attrelid = $1 AND a.attnum > 0 AND "
                           "NOT a.attisdropped ORDER BY a.attnum",
            [CQ_CONSTRAINTS] = "SELECT conname, contype, pg_get_constraintdef(oid), conkey, "
                               "confrelid::regclass::text FROM pg_constraint WHERE "
                               "conrelid = $1 ORDER BY conname",
            [CQ_INDEXES] = "SELECT i.relname, pg_get_indexdef(x.indexrelid), x.indisunique, "
                           "x.indisprimary FROM pg_index x JOIN pg_class i ON "
                           "i.oid = x.indexrelid WHERE x.indrelid = $1 ORDER BY 1",
            [CQ_COMPLETION] = "SELECT n.nspname, c.relname, a.attname, "
                              "format_type(a.atttypid, a.atttypmod) FROM pg_attribute a "
                              "JOIN pg_class c ON c.oid = a.attrelid "
                              "JOIN pg_namespace n ON n.oid = c.relnamespace "
                              "WHERE c.relkind IN ('r','p','v','m','f') AND a.attnum > 0 "
                              "AND NOT a.attisdropped AND ($1 OR (n.nspname NOT LIKE 'pg\\_%' "
                              "AND n.nspname <> 'information_schema')) ORDER BY 1, 2, a.attnum "
                              "LIMIT 200000",
        },
    // A MySQL database is what the others call a schema: the tree shows the one connected to,
    // and every database of the server as its schemas.
    [SQL_MYSQL] =
        {
            [CQ_DATABASES] = "SELECT COALESCE(DATABASE(), @@hostname), 't'",
            [CQ_SCHEMAS] = "SELECT 0, SCHEMA_NAME FROM information_schema.SCHEMATA WHERE "
                           "$1 = 'true' OR SCHEMA_NAME NOT IN ('mysql', 'information_schema', "
                           "'performance_schema', 'sys') ORDER BY 2",
            [CQ_RELATIONS] = "SELECT 0, TABLE_NAME, CASE TABLE_TYPE WHEN 'VIEW' THEN 'v' "
                             "WHEN 'SYSTEM VIEW' THEN 'v' WHEN 'SEQUENCE' THEN 'S' ELSE 'r' END, "
                             "TABLE_ROWS, CASE WHEN TABLE_TYPE LIKE '%VIEW' THEN NULL ELSE "
                             "NULLIF(TABLE_COMMENT, '') END FROM information_schema.TABLES "
                             "WHERE TABLE_SCHEMA = $1 ORDER BY 2",
            [CQ_FUNCTIONS] = "SELECT 0, r.ROUTINE_NAME, COALESCE((SELECT GROUP_CONCAT("
                             "CONCAT(COALESCE(p.PARAMETER_NAME, ''), ' ', p.DTD_IDENTIFIER) "
                             "ORDER BY p.ORDINAL_POSITION SEPARATOR ', ') FROM "
                             "information_schema.PARAMETERS p WHERE p.SPECIFIC_SCHEMA = "
                             "r.ROUTINE_SCHEMA AND p.SPECIFIC_NAME = r.SPECIFIC_NAME AND "
                             "p.ORDINAL_POSITION > 0), ''), CASE r.ROUTINE_TYPE WHEN "
                             "'PROCEDURE' THEN 'p' ELSE 'f' END FROM information_schema.ROUTINES "
                             "r WHERE r.ROUTINE_SCHEMA = $1 ORDER BY 2, 3",
            [CQ_COLUMNS] = "SELECT ORDINAL_POSITION, COLUMN_NAME, COLUMN_TYPE, CASE IS_NULLABLE "
                           "WHEN 'NO' THEN 't' ELSE 'f' END, COLUMN_DEFAULT, "
                           "NULLIF(COLUMN_COMMENT, '') FROM information_schema.COLUMNS WHERE "
                           "TABLE_SCHEMA = $1 AND TABLE_NAME = $2 ORDER BY ORDINAL_POSITION",
            [CQ_CONSTRAINTS] =
                "SELECT tc.CONSTRAINT_NAME, CASE tc.CONSTRAINT_TYPE WHEN 'PRIMARY KEY' THEN 'p' "
                "WHEN 'FOREIGN KEY' THEN 'f' WHEN 'UNIQUE' THEN 'u' ELSE 'c' END, "
                "CONCAT(tc.CONSTRAINT_TYPE, COALESCE(CONCAT(' (', GROUP_CONCAT(k.COLUMN_NAME "
                "ORDER BY k.ORDINAL_POSITION SEPARATOR ', '), ')'), ''), COALESCE(CONCAT("
                "' REFERENCES ', MAX(k.REFERENCED_TABLE_NAME), ' (', GROUP_CONCAT("
                "k.REFERENCED_COLUMN_NAME ORDER BY k.ORDINAL_POSITION SEPARATOR ', '), ')'), "
                "'')), CONCAT('{', GROUP_CONCAT(c.ORDINAL_POSITION ORDER BY k.ORDINAL_POSITION), "
                "'}'), MAX(k.REFERENCED_TABLE_NAME) FROM information_schema.TABLE_CONSTRAINTS tc "
                "LEFT JOIN information_schema.KEY_COLUMN_USAGE k ON k.CONSTRAINT_SCHEMA = "
                "tc.CONSTRAINT_SCHEMA AND k.CONSTRAINT_NAME = tc.CONSTRAINT_NAME AND "
                "k.TABLE_SCHEMA = tc.TABLE_SCHEMA AND k.TABLE_NAME = tc.TABLE_NAME "
                "LEFT JOIN information_schema.COLUMNS c ON c.TABLE_SCHEMA = k.TABLE_SCHEMA AND "
                "c.TABLE_NAME = k.TABLE_NAME AND c.COLUMN_NAME = k.COLUMN_NAME "
                "WHERE tc.TABLE_SCHEMA = $1 AND tc.TABLE_NAME = $2 "
                "GROUP BY tc.CONSTRAINT_NAME, tc.CONSTRAINT_TYPE ORDER BY 1",
            [CQ_INDEXES] = "SELECT INDEX_NAME, CONCAT(CASE WHEN MAX(NON_UNIQUE) = 0 THEN "
                           "'UNIQUE ' ELSE '' END, 'INDEX ', INDEX_NAME, ' (', GROUP_CONCAT("
                           "COLUMN_NAME ORDER BY SEQ_IN_INDEX SEPARATOR ', '), ') USING ', "
                           "MAX(INDEX_TYPE)), CASE WHEN MAX(NON_UNIQUE) = 0 THEN 't' ELSE 'f' "
                           "END, CASE WHEN INDEX_NAME = 'PRIMARY' THEN 't' ELSE 'f' END FROM "
                           "information_schema.STATISTICS WHERE TABLE_SCHEMA = $1 AND "
                           "TABLE_NAME = $2 GROUP BY INDEX_NAME ORDER BY 1",
            [CQ_COMPLETION] = "SELECT TABLE_SCHEMA, TABLE_NAME, COLUMN_NAME, COLUMN_TYPE FROM "
                              "information_schema.COLUMNS WHERE $1 = 'true' OR TABLE_SCHEMA NOT "
                              "IN ('mysql', 'information_schema', 'performance_schema', 'sys') "
                              "ORDER BY 1, 2, ORDINAL_POSITION LIMIT 200000",
        },
    [SQL_SQLSERVER] =
        {
            [CQ_DATABASES] = "SELECT name, CASE WHEN name = DB_NAME() THEN 't' ELSE 'f' END "
                             "FROM sys.databases WHERE HAS_DBACCESS(name) = 1 ORDER BY 1",
            [CQ_SCHEMAS] = "SELECT schema_id, name FROM sys.schemas WHERE $1 = 'true' OR "
                           "(name NOT IN ('sys', 'INFORMATION_SCHEMA', 'guest') AND name NOT "
                           "LIKE 'db[_]%') ORDER BY 2",
            [CQ_RELATIONS] = "SELECT o.object_id, o.name, CASE o.type WHEN 'V' THEN 'v' WHEN "
                             "'SO' THEN 'S' ELSE 'r' END, (SELECT SUM(p.rows) FROM "
                             "sys.partitions p WHERE p.object_id = o.object_id AND p.index_id "
                             "IN (0, 1)), CAST(ep.value AS nvarchar(4000)) FROM sys.objects o "
                             "LEFT JOIN sys.extended_properties ep ON ep.class = 1 AND "
                             "ep.major_id = o.object_id AND ep.minor_id = 0 AND ep.name = "
                             "'MS_Description' WHERE o.schema_id = SCHEMA_ID($1) AND o.type IN "
                             "('U', 'V', 'SO') ORDER BY 2",
            [CQ_FUNCTIONS] = "SELECT o.object_id, o.name, COALESCE(STUFF((SELECT ', ' + p.name "
                             "+ ' ' + TYPE_NAME(p.user_type_id) FROM sys.parameters p WHERE "
                             "p.object_id = o.object_id AND p.parameter_id > 0 ORDER BY "
                             "p.parameter_id FOR XML PATH('')), 1, 2, ''), ''), CASE WHEN "
                             "o.type IN ('P', 'PC') THEN 'p' WHEN o.type = 'AF' THEN 'a' ELSE "
                             "'f' END FROM sys.objects o WHERE o.schema_id = SCHEMA_ID($1) AND "
                             "o.type IN ('P', 'PC', 'FN', 'IF', 'TF', 'FS', 'FT', 'AF') "
                             "ORDER BY 2, 3",
            [CQ_COLUMNS] =
                "SELECT c.column_id, c.name, TYPE_NAME(c.user_type_id) + CASE WHEN "
                "TYPE_NAME(c.user_type_id) IN ('varchar', 'char', 'varbinary', 'binary') THEN "
                "'(' + CASE WHEN c.max_length = -1 THEN 'max' ELSE CAST(c.max_length AS "
                "varchar(10)) END + ')' WHEN TYPE_NAME(c.user_type_id) IN ('nvarchar', 'nchar') "
                "THEN '(' + CASE WHEN c.max_length = -1 THEN 'max' ELSE CAST(c.max_length / 2 "
                "AS varchar(10)) END + ')' WHEN TYPE_NAME(c.user_type_id) IN ('decimal', "
                "'numeric') THEN '(' + CAST(c.precision AS varchar(10)) + ',' + CAST(c.scale "
                "AS varchar(10)) + ')' WHEN TYPE_NAME(c.user_type_id) IN ('datetime2', 'time', "
                "'datetimeoffset') THEN '(' + CAST(c.scale AS varchar(10)) + ')' ELSE '' END, "
                "CASE WHEN c.is_nullable = 0 THEN 't' ELSE 'f' END, "
                "OBJECT_DEFINITION(c.default_object_id), CAST(ep.value AS nvarchar(4000)) FROM "
                "sys.columns c LEFT JOIN sys.extended_properties ep ON ep.class = 1 AND "
                "ep.major_id = c.object_id AND ep.minor_id = c.column_id AND ep.name = "
                "'MS_Description' WHERE c.object_id = OBJECT_ID(QUOTENAME($1) + '.' + "
                "QUOTENAME($2)) ORDER BY c.column_id",
            [CQ_CONSTRAINTS] =
                "SELECT k.name, CASE k.type WHEN 'PK' THEN 'p' ELSE 'u' END, CASE k.type WHEN "
                "'PK' THEN 'PRIMARY KEY' ELSE 'UNIQUE' END + ' (' + STUFF((SELECT ', ' + "
                "QUOTENAME(c.name) FROM sys.index_columns ic JOIN sys.columns c ON c.object_id "
                "= ic.object_id AND c.column_id = ic.column_id WHERE ic.object_id = "
                "k.parent_object_id AND ic.index_id = k.unique_index_id ORDER BY ic.key_ordinal "
                "FOR XML PATH('')), 1, 2, '') + ')', '{' + STUFF((SELECT ',' + "
                "CAST(ic.column_id AS varchar(10)) FROM sys.index_columns ic WHERE "
                "ic.object_id = k.parent_object_id AND ic.index_id = k.unique_index_id ORDER BY "
                "ic.key_ordinal FOR XML PATH('')), 1, 1, '') + '}', NULL FROM "
                "sys.key_constraints k WHERE k.parent_object_id = OBJECT_ID(QUOTENAME($1) + '.' "
                "+ QUOTENAME($2)) UNION ALL SELECT f.name, 'f', 'FOREIGN KEY (' + STUFF((SELECT "
                "', ' + QUOTENAME(COL_NAME(fc.parent_object_id, fc.parent_column_id)) FROM "
                "sys.foreign_key_columns fc WHERE fc.constraint_object_id = f.object_id ORDER BY "
                "fc.constraint_column_id FOR XML PATH('')), 1, 2, '') + ') REFERENCES ' + "
                "QUOTENAME(OBJECT_SCHEMA_NAME(f.referenced_object_id)) + '.' + "
                "QUOTENAME(OBJECT_NAME(f.referenced_object_id)) + ' (' + STUFF((SELECT ', ' + "
                "QUOTENAME(COL_NAME(fc.referenced_object_id, fc.referenced_column_id)) FROM "
                "sys.foreign_key_columns fc WHERE fc.constraint_object_id = f.object_id ORDER BY "
                "fc.constraint_column_id FOR XML PATH('')), 1, 2, '') + ')', NULL, "
                "OBJECT_NAME(f.referenced_object_id) FROM sys.foreign_keys f WHERE "
                "f.parent_object_id = OBJECT_ID(QUOTENAME($1) + '.' + QUOTENAME($2)) UNION ALL "
                "SELECT cc.name, 'c', 'CHECK ' + cc.definition, NULL, NULL FROM "
                "sys.check_constraints cc WHERE cc.parent_object_id = OBJECT_ID(QUOTENAME($1) + "
                "'.' + QUOTENAME($2)) ORDER BY 1",
            [CQ_INDEXES] =
                "SELECT i.name, 'CREATE ' + CASE WHEN i.is_unique = 1 THEN 'UNIQUE ' ELSE '' END "
                "+ i.type_desc + ' INDEX ' + QUOTENAME(i.name) + ' ON ' + QUOTENAME($1) + '.' + "
                "QUOTENAME($2) + ' (' + STUFF((SELECT ', ' + QUOTENAME(c.name) + CASE WHEN "
                "ic.is_descending_key = 1 THEN ' DESC' ELSE '' END FROM sys.index_columns ic "
                "JOIN sys.columns c ON c.object_id = ic.object_id AND c.column_id = "
                "ic.column_id WHERE ic.object_id = i.object_id AND ic.index_id = i.index_id AND "
                "ic.is_included_column = 0 ORDER BY ic.key_ordinal FOR XML PATH('')), 1, 2, '') "
                "+ ')', CASE WHEN i.is_unique = 1 THEN 't' ELSE 'f' END, CASE WHEN "
                "i.is_primary_key = 1 THEN 't' ELSE 'f' END FROM sys.indexes i WHERE "
                "i.object_id = OBJECT_ID(QUOTENAME($1) + '.' + QUOTENAME($2)) AND i.type > 0 "
                "ORDER BY 1",
            [CQ_COMPLETION] = "SELECT TOP 200000 s.name, o.name, c.name, "
                              "TYPE_NAME(c.user_type_id) FROM sys.columns c JOIN sys.objects o "
                              "ON o.object_id = c.object_id JOIN sys.schemas s ON s.schema_id = "
                              "o.schema_id WHERE o.type IN ('U', 'V') AND ($1 = 'true' OR "
                              "s.name NOT IN ('sys', 'INFORMATION_SCHEMA')) ORDER BY 1, 2, "
                              "c.column_id",
        },
    // SQLite's schemas are the files it has open: "main", "temp" and those attached. The
    // database is the file, by its name.
    [SQL_SQLITE] =
        {
            [CQ_DATABASES] = "SELECT $1, 't'",
            [CQ_SCHEMAS] = "SELECT 0, name FROM pragma_database_list WHERE $1 = 'true' OR "
                           "name <> 'temp' ORDER BY seq",
            [CQ_RELATIONS] = "SELECT 0, name, CASE type WHEN 'view' THEN 'v' ELSE 'r' END, "
                             "NULL, NULL FROM {schema}.sqlite_master WHERE type IN ('table', "
                             "'view') AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' ORDER BY 2",
            // SQLite keeps no functions in the database.
            [CQ_FUNCTIONS] = "SELECT 0, '', '', 'f' WHERE 0",
            [CQ_COLUMNS] = "SELECT cid + 1, name, type, CASE WHEN \"notnull\" THEN 't' ELSE "
                           "'f' END, dflt_value, NULL FROM pragma_table_info($2, $1) ORDER BY cid",
            [CQ_CONSTRAINTS] =
                "SELECT 'primary key', 'p', 'PRIMARY KEY (' || group_concat(name, ', ') || ')', "
                "'{' || group_concat(cid + 1) || '}', NULL FROM (SELECT name, cid FROM "
                "pragma_table_info($2, $1) WHERE pk > 0 ORDER BY pk) GROUP BY 1 UNION ALL SELECT "
                "'foreign key ' || id, 'f', 'FOREIGN KEY (' || group_concat(\"from\", ', ') || "
                "') REFERENCES ' || \"table\" || ' (' || group_concat(\"to\", ', ') || ')', "
                "NULL, \"table\" FROM pragma_foreign_key_list($2, $1) GROUP BY id",
            [CQ_INDEXES] = "SELECT il.name, m.sql, CASE WHEN il.\"unique\" THEN 't' ELSE 'f' "
                           "END, CASE WHEN il.origin = 'pk' THEN 't' ELSE 'f' END FROM "
                           "pragma_index_list($2, $1) il LEFT JOIN {schema}.sqlite_master m ON "
                           "m.type = 'index' AND m.name = il.name ORDER BY 1",
            [CQ_COMPLETION] = "SELECT 'main', m.name, p.name, p.type FROM sqlite_master m JOIN "
                              "pragma_table_info(m.name) p WHERE m.type IN ('table', 'view') "
                              "AND m.name NOT LIKE 'sqlite\\_%' ESCAPE '\\' ORDER BY 1, 2, p.cid "
                              "LIMIT 200000",
        },
};

// The schema an object's node is in, and the object's own name; the schema node itself.
static void node_names(const CatNode *n, Str *schema, Str *table) {
    const char *s = n->name, *t = n->name;
    if (n->kind != CAT_SCHEMA) catalog_object_name(n, &s, &t);
    *schema = str_from_cstr(s);
    *table = str_from_cstr(t);
}

// The text with {schema} replaced by the quoted name.
static Str with_schema(Arena *arena, SqlDialect d, const char *text, Str schema) {
    Str t = str_from_cstr(text);
    const char *mark = strstr(text, "{schema}");
    if (!mark) return t;
    usize at = (usize)(mark - text);
    Str id = sql_quote_ident(arena, d, schema);
    Str rest = str_sub(t, at + 8, t.len);
    return str_fmt(arena, "%.*s%.*s%.*s", (int)at, text, STR_ARG(id), STR_ARG(rest));
}

// The name of a file without its folders.
static Str base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return str_from_cstr(slash ? slash + 1 : path);
}

void catalog_query(const Catalog *c, const CatNode *n, CatQuery q, Arena *arena, PgQuery *out) {
    memset(out, 0, sizeof *out);
    SqlDialect d = c->dialect;
    Str *params = arena_alloc_n(arena, Str, 2);
    out->params = params;
    Str schema, table;
    node_names(n, &schema, &table);
    out->sql = with_schema(arena, d, k_queries[d][q], schema);
    switch (q) {
    case CQ_SCHEMAS:
    case CQ_COMPLETION:
        params[0] = c->system_schemas ? S("true") : S("false");
        out->param_count = 1;
        return;
    case CQ_DATABASES:
        if (d == SQL_SQLITE) {
            params[0] = str_dup(arena, base_name(c->database));
            out->param_count = 1;
        }
        return;
    default:
        break;
    }
    if (d == SQL_POSTGRES) {
        params[0] = str_fmt(arena, "%u", n->oid);
        out->param_count = 1;
        return;
    }
    params[0] = str_dup(arena, schema);
    params[1] = str_dup(arena, table);
    out->param_count = q == CQ_RELATIONS || q == CQ_FUNCTIONS ? 1 : 2;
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
    // Before the first group that comes after it, whatever order the rows came in.
    usize at = n->children.len - 1;
    while (at > 0 && n->children.items[at - 1]->kind == CAT_GROUP &&
           n->children.items[at - 1]->group > g) {
        n->children.items[at] = n->children.items[at - 1];
        at--;
    }
    n->children.items[at] = grp;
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
            // PostgreSQL's by name; the others say which one is connected to.
            d->current = page->cols > 1 ? cell[1].len && cell[1].ptr[0] == 't'
                                        : str_eq(cell[0], str_from_cstr(c->database));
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

// MySQL's SHOW CREATE writes the whole statement (in its second column, the third for
// routines), SQLite keeps the statement that made each object, SQL Server the text of views
// and routines; PostgreSQL rebuilds views and functions. Tables of PostgreSQL and SQL Server
// are written from the catalog instead (catalog_table_ddl).
bool catalog_ddl_query(const Catalog *c, const CatNode *n, Arena *arena, PgQuery *out) {
    memset(out, 0, sizeof *out);
    bool table = n->kind == CAT_TABLE || n->kind == CAT_PARTITIONED || n->kind == CAT_FOREIGN;
    bool view = n->kind == CAT_VIEW || n->kind == CAT_MATVIEW;
    bool routine = n->kind == CAT_FUNCTION || n->kind == CAT_PROCEDURE;
    if (!table && !view && !routine) return false;
    Str schema, name;
    node_names(n, &schema, &name);
    Str *params = arena_alloc_n(arena, Str, 2);
    out->params = params;
    switch (c->dialect) {
    case SQL_POSTGRES:
        if (table) return false;
        out->sql = view ? S("SELECT pg_get_viewdef($1::oid, true)")
                        : S("SELECT pg_get_functiondef($1::oid)");
        params[0] = str_fmt(arena, "%u", n->oid);
        out->param_count = 1;
        return true;
    case SQL_MYSQL:
        out->sql = str_fmt(arena, "SHOW CREATE %s %.*s",
                           table                      ? "TABLE"
                           : view                     ? "VIEW"
                           : n->kind == CAT_PROCEDURE ? "PROCEDURE"
                                                      : "FUNCTION",
                           STR_ARG(sql_qualified(arena, c->dialect, schema, name)));
        return true;
    case SQL_SQLITE:
        out->sql = with_schema(arena, c->dialect,
                               "SELECT sql FROM {schema}.sqlite_master WHERE name = $1", schema);
        params[0] = str_dup(arena, name);
        out->param_count = 1;
        return true;
    case SQL_SQLSERVER:
        if (table) return false;
        out->sql = S("SELECT OBJECT_DEFINITION(OBJECT_ID(QUOTENAME($1) + '.' + QUOTENAME($2)))");
        params[0] = str_dup(arena, schema);
        params[1] = str_dup(arena, name);
        out->param_count = 2;
        return true;
    default:
        return false;
    }
}

u32 catalog_ddl_column(const Catalog *c, const CatNode *n) {
    if (c->dialect != SQL_MYSQL) return 0;
    return n->kind == CAT_FUNCTION || n->kind == CAT_PROCEDURE ? 2 : 1;
}

Str catalog_ddl_wrap(const Catalog *c, const CatNode *n, Str definition, Arena *arena) {
    const char *schema, *name;
    Str body = str_trim(definition);
    if (c->dialect != SQL_POSTGRES) // the whole statement already
        return str_fmt(arena, "%.*s%s\n", STR_ARG(body),
                       body.len && body.ptr[body.len - 1] == ';' ? "" : ";");
    if ((n->kind != CAT_VIEW && n->kind != CAT_MATVIEW) || !catalog_object_name(n, &schema, &name))
        return str_dup(arena, definition); // a function's definition is whole already
    Str q = sql_qualified(arena, c->dialect, str_from_cstr(schema), str_from_cstr(name));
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

Str catalog_table_ddl(const Catalog *c, const CatNode *t, Arena *arena) {
    SqlDialect d = c->dialect;
    const char *schema, *name;
    if (!catalog_object_name(t, &schema, &name)) return S("");
    ArenaMark scratch = scratch_begin(arena);
    Str q = sql_qualified(scratch.arena, d, str_from_cstr(schema), str_from_cstr(name));
    ByteBuf out = {0};
#define PUT(s)                                                                                     \
    do {                                                                                           \
        Str s_ = (s);                                                                              \
        array_append(&out, (const u8 *)s_.ptr, s_.len);                                            \
    } while (0)
    PUT(str_fmt(scratch.arena, "CREATE %sTABLE %.*s (\n",
                t->kind == CAT_FOREIGN && d == SQL_POSTGRES ? "FOREIGN " : "", STR_ARG(q)));
    bool first = true;
    for (usize i = 0; i < t->children.len; i++) {
        const CatNode *col = t->children.items[i];
        if (col->kind != CAT_COLUMN) continue;
        Str id = sql_quote_ident(scratch.arena, d, str_from_cstr(col->name));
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
        Str id = sql_quote_ident(scratch.arena, d, str_from_cstr(k->name));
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
    // Comments are PostgreSQL's statement; SQL Server keeps them as extended properties.
    if (t->comment && d == SQL_POSTGRES)
        PUT(str_fmt(scratch.arena, "COMMENT ON TABLE %.*s IS %.*s;\n", STR_ARG(q),
                    STR_ARG(sql_quote_literal(scratch.arena, d, str_from_cstr(t->comment)))));
    for (usize i = 0; i < t->children.len; i++) {
        const CatNode *col = t->children.items[i];
        if (col->kind != CAT_COLUMN || !col->comment || d != SQL_POSTGRES) continue;
        Str id = sql_quote_ident(scratch.arena, d, str_from_cstr(col->name));
        PUT(str_fmt(scratch.arena, "COMMENT ON COLUMN %.*s.%.*s IS %.*s;\n", STR_ARG(q),
                    STR_ARG(id),
                    STR_ARG(sql_quote_literal(scratch.arena, d, str_from_cstr(col->comment)))));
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
    SqlDialect d = p->dialect;
    Str q = sql_qualified(scratch.arena, d, str_from_cstr(p->schema), str_from_cstr(p->table));
    // Fragments are put on lines of their own, so a "--" comment in one ends with its line
    // instead of swallowing the LIMIT.
    bool keyset = p->key_count && !p->order_by.len;
    Str keys = S("");
    for (u32 i = 0; keyset && i < p->key_count; i++) {
        Str id = sql_quote_ident(scratch.arena, d, str_from_cstr(p->key_columns[i]));
        keys = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(keys), i ? ", " : "", STR_ARG(id));
    }
    Str where = p->where.len ? str_fmt(scratch.arena, "(\n%.*s\n)", STR_ARG(p->where)) : S("");
    if (keyset && p->after) {
        Str cond = S("");
        if (d == SQL_SQLSERVER) {
            // No row values: (a > $1) OR (a = $1 AND b > $2)...
            for (u32 i = 0; i < p->key_count; i++) {
                Str one = S("");
                for (u32 k = 0; k <= i; k++) {
                    Str id = sql_quote_ident(scratch.arena, d, str_from_cstr(p->key_columns[k]));
                    one = str_fmt(scratch.arena, "%.*s%s%.*s %s $%u", STR_ARG(one),
                                  k ? " AND " : "", STR_ARG(id), k == i ? ">" : "=", k + 1);
                }
                cond = str_fmt(scratch.arena, "%.*s%s(%.*s)", STR_ARG(cond), i ? " OR " : "",
                               STR_ARG(one));
            }
            cond = str_fmt(scratch.arena, "(%.*s)", STR_ARG(cond));
        } else {
            Str values = S("");
            for (u32 i = 0; i < p->key_count; i++)
                values = str_fmt(scratch.arena, "%.*s%s$%u", STR_ARG(values), i ? ", " : "", i + 1);
            cond = str_fmt(scratch.arena, "(%.*s) > (%.*s)", STR_ARG(keys), STR_ARG(values));
        }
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
    u64 offset = keyset ? 0 : p->offset;
    if (d == SQL_SQLSERVER) {
        // OFFSET ... FETCH needs an ORDER BY; with none, the order is the server's.
        if (!order.len) order = S(" ORDER BY (SELECT NULL)");
        out->sql = str_fmt(arena,
                           "SELECT * FROM %.*s%s%.*s%.*s OFFSET %llu ROWS FETCH NEXT %u "
                           "ROWS ONLY",
                           STR_ARG(q), where.len ? " WHERE " : "", STR_ARG(where), STR_ARG(order),
                           (unsigned long long)offset, p->limit);
    } else {
        Str off =
            offset ? str_fmt(scratch.arena, " OFFSET %llu", (unsigned long long)offset) : S("");
        out->sql = str_fmt(arena, "SELECT * FROM %.*s%s%.*s%.*s LIMIT %u%.*s", STR_ARG(q),
                           where.len ? " WHERE " : "", STR_ARG(where), STR_ARG(order), p->limit,
                           STR_ARG(off));
    }
    scratch_end(scratch);
}

void catalog_count_query(SqlDialect d, const char *schema, const char *table, Str where,
                         Arena *arena, PgQuery *out) {
    memset(out, 0, sizeof *out);
    ArenaMark scratch = scratch_begin(arena);
    Str q = sql_qualified(scratch.arena, d, str_from_cstr(schema), str_from_cstr(table));
    out->sql = where.len ? str_fmt(arena, "SELECT count(*) FROM %.*s WHERE (\n%.*s\n)", STR_ARG(q),
                                   STR_ARG(where))
                         : str_fmt(arena, "SELECT count(*) FROM %.*s", STR_ARG(q));
    scratch_end(scratch);
}
