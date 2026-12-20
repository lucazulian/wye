// db/catalog: what a database holds, as a tree filled lazily from introspection queries.
// Headless.
//
// The tree of a data source: databases, then in the connected one its schemas, in a schema
// groups of tables, views, materialized views, foreign tables, sequences and functions, and in
// a table its columns, keys and indexes. A node that opens says which queries fill it
// (catalog_loads); the caller runs them on the source's connection and hands the rows back
// (catalog_rows), then says it is over (catalog_end). Nodes are found again by serial, so a
// result that arrives after a refresh threw its node away is simply dropped.
//
// Every value goes into the queries as a parameter, and every identifier Wye writes into SQL
// (DDL, table pages) is quoted.
#ifndef WYE_CATALOG_H
#define WYE_CATALOG_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/map.h"
#include "base/str.h"
#include "db/pg.h"
#include "db/sql.h"

typedef enum CatKind {
    CAT_ROOT, // the data source
    CAT_DATABASE,
    CAT_SCHEMA,
    CAT_GROUP, // of a schema's objects, or of a table's keys and indexes
    CAT_TABLE,
    CAT_PARTITIONED,
    CAT_VIEW,
    CAT_MATVIEW,
    CAT_FOREIGN,
    CAT_SEQUENCE,
    CAT_FUNCTION,
    CAT_PROCEDURE,
    CAT_AGGREGATE,
    CAT_COLUMN,
    CAT_KEY,
    CAT_INDEX,
} CatKind;

typedef enum CatGroup {
    GROUP_TABLES,
    GROUP_VIEWS,
    GROUP_MATVIEWS,
    GROUP_FOREIGN,
    GROUP_SEQUENCES,
    GROUP_FUNCTIONS,
    GROUP_KEYS,
    GROUP_INDEXES,
    GROUP_COUNT
} CatGroup;
extern const char *const k_cat_group_names[GROUP_COUNT]; // "tables", "views"...

typedef enum CatQuery {
    CQ_DATABASES,
    CQ_SCHEMAS,
    CQ_RELATIONS,
    CQ_FUNCTIONS,
    CQ_COLUMNS,
    CQ_CONSTRAINTS,
    CQ_INDEXES,
    CQ_COMPLETION, // every column of every visible table, for completion
    CQ_COUNT
} CatQuery;

typedef struct CatNode CatNode;
typedef Array(CatNode *) CatNodes;

struct CatNode {
    CatKind kind;
    u64 serial;
    CatNode *parent;
    CatNodes children;
    char *name;    // owned
    char *detail;  // a column's type, a function's arguments, a key's or index's definition
    char *comment; // the object's comment; may be NULL
    char *def;     // a column's default; may be NULL
    u32 oid;
    u16 attnum;
    char code;    // relkind, prokind or contype as the catalog writes it
    u8 group;     // CatGroup, for CAT_GROUP
    f64 estimate; // pg_class.reltuples: -1 when never analysed
    bool not_null, primary, unique, current;
    bool expanded, loaded;
    u32 loading; // queries still on their way
    char *error; // owned; why it could not be loaded
};

typedef struct CatColumnInfo {
    char *schema, *table, *column, *type;
} CatColumnInfo;

typedef struct Catalog {
    CatNode *root;
    Map by_serial;
    u64 next_serial;
    bool system_schemas;  // pg_catalog and information_schema are listed too
    char schemas[16][64]; // only these, when any
    u32 schema_count;
    char database[128]; // the one connected to
    SqlDialect dialect; // of the server: its catalog queries and how names are quoted
    // For completion: every column of every visible table, loaded once per connection.
    Array(CatColumnInfo) columns;
    bool columns_loaded, columns_loading;
    bool columns_failed; // asked once and refused: not again until the catalog is refreshed
} Catalog;

void catalog_init(Catalog *c, const char *source_name, const char *database);
void catalog_free(Catalog *c);
// Throws away everything below a node (the root: everything), as a refresh does.
void catalog_clear(Catalog *c, CatNode *n);
CatNode *catalog_find(Catalog *c, u64 serial);
// The queries that fill a node, in order; 0 when it has nothing to load (or is loaded).
u32 catalog_loads(const CatNode *n, CatQuery out[3]);
// The query, its text and parameters in the arena.
void catalog_query(const Catalog *c, const CatNode *n, CatQuery q, Arena *arena, PgQuery *out);
// Before the rows of a query: drops what that query fills.
void catalog_begin(Catalog *c, CatNode *n, CatQuery q);
void catalog_rows(Catalog *c, CatNode *n, CatQuery q, const PgPage *page);
// error: NULL on success.
void catalog_end(Catalog *c, CatNode *n, CatQuery q, const char *error);
bool catalog_is_relation(CatKind k);
// The schema and name an object is known by; false for nodes that are not objects.
bool catalog_object_name(const CatNode *n, const char **schema, const char **name);

// DDL: a query whose answer holds the definition (in the cell of catalog_ddl_column; wrap it
// with catalog_ddl_wrap), for views and functions, and for tables where the server writes
// their statement (MySQL, SQLite). False for the tables of PostgreSQL and SQL Server: their
// CREATE TABLE is assembled from a loaded table node with catalog_table_ddl.
bool catalog_ddl_query(const Catalog *c, const CatNode *n, Arena *arena, PgQuery *out);
u32 catalog_ddl_column(const Catalog *c, const CatNode *n);
Str catalog_ddl_wrap(const Catalog *c, const CatNode *n, Str definition, Arena *arena);
Str catalog_table_ddl(const Catalog *c, const CatNode *table, Arena *arena);

// A page of a table's rows: keyset paging on the primary key when it has one and the page
// follows another (after: the key values of the last row, in key order), OFFSET otherwise;
// LIMIT, or OFFSET ... FETCH for SQL Server.
// where and order_by are fragments typed by the person (already checked), may be empty.
typedef struct TablePage {
    SqlDialect dialect;
    const char *schema, *table;
    Str where, order_by;
    const char *const *key_columns; // the primary key, in order; may be NULL
    u32 key_count;
    const Str *after; // key_count values, or NULL for the first page
    u64 offset;       // when there is no key
    u32 limit;
} TablePage;
void catalog_table_query(const TablePage *p, Arena *arena, PgQuery *out);
// The exact count, run only when asked.
void catalog_count_query(SqlDialect d, const char *schema, const char *table, Str where,
                         Arena *arena, PgQuery *out);

#endif
