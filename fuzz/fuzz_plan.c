// A query plan from a server: on raw bytes, and on JSON assembled from the keys EXPLAIN uses
// with values of any type. Reading never crashes; a plan that was read is a tree in preorder
// whose numbers are sane, compares with itself node for node, and prints. The EXPLAIN statement
// is built on the same bytes, as a statement of a console.
#include "base/arena.h"
#include "base/array.h"
#include "db/plan.h"
#include "db/sql.h"

#include <stdio.h>
#include <string.h>

typedef struct Bytes {
    const u8 *p;
    usize n, at;
} Bytes;

static u8 next(Bytes *b) {
    return b->at < b->n ? b->p[b->at++] : 0;
}

static const char *const k_keys[] = {
    "Node Type",          "Relation Name",      "Alias",
    "Index Name",         "Join Type",          "Parent Relationship",
    "Subplan Name",       "CTE Name",           "Filter",
    "Sort Key",           "Sort Space Type",    "Startup Cost",
    "Total Cost",         "Plan Rows",          "Actual Total Time",
    "Actual Rows",        "Actual Loops",       "Rows Removed by Filter",
    "Hash Batches",       "Workers Launched",   "Shared Hit Blocks",
    "Shared Read Blocks", "Temp Written Blocks"};
static const char *const k_values[] = {
    "\"Seq Scan\"", "\"Hash Join\"",  "\"Gather\"", "\"users\"", "\"Disk\"",
    "\"Left\"",     "\"\"",           "0",          "1",         "3",
    "0.25",         "1000",           "1e300",      "-5",        "null",
    "true",         "[\"a\", \"b\"]", "{}",         "[1]"};

static void put(ByteBuf *out, const char *s) {
    array_append(out, s, strlen(s));
}

// A node with keys and values chosen by the bytes, and children while the bytes ask for them.
static void node(Bytes *b, ByteBuf *out, u32 depth) {
    put(out, "{");
    u32 members = next(b) % 12;
    for (u32 i = 0; i < members; i++) {
        put(out, "\"");
        put(out, k_keys[next(b) % ARRAY_LEN(k_keys)]);
        put(out, "\": ");
        put(out, k_values[next(b) % ARRAY_LEN(k_values)]);
        put(out, ", ");
    }
    put(out, "\"Plans\": [");
    u32 children = depth < 40 && b->at < b->n ? next(b) % 4 : 0;
    for (u32 i = 0; i < children; i++) {
        if (i) put(out, ", ");
        node(b, out, depth + 1);
    }
    put(out, "]}");
}

static void check(Arena *arena, Str text) {
    Plan plan;
    Str error = S("");
    if (!plan_parse(arena, text, &plan, &error)) {
        ASSERT(error.len > 0);
        return;
    }
    ASSERT(plan.count >= 1 && plan.count <= PLAN_MAX_NODES && plan.slowest < plan.count);
    ASSERT(plan.nodes[0].parent == PLAN_NONE && plan.nodes[0].end == plan.count);
    for (u32 i = 0; i < plan.count; i++) {
        const PlanNode *n = &plan.nodes[i];
        ASSERT(n->end > i && n->end <= plan.count);
        if (i) {
            ASSERT(n->parent < i && plan.nodes[n->parent].end >= n->end);
            ASSERT(n->depth == plan.nodes[n->parent].depth + 1);
        }
        ASSERT(n->self_ms >= 0 && n->self_ms <= n->time_ms);
        ASSERT(n->self_cost >= 0 && n->share >= 0 && n->share <= 1);
        ASSERT(n->share <= plan.nodes[plan.slowest].share);
        ASSERT(!n->executed || n->estimate_factor >= 1);
        ASSERT(plan_node_title(arena, n).len > 0);
    }
    PlanDiff diff;
    plan_compare(arena, &plan, &plan, &diff);
    if ((u64)plan.count * plan.count <= PLAN_COMPARE_CELLS) {
        ASSERT(diff.matched == plan.count && !diff.added && !diff.removed && !diff.changed);
        for (u32 i = 0; i < plan.count; i++) ASSERT(diff.before_of[i] == i);
    }
    ASSERT(plan_text(arena, &plan, &plan, &diff).len > 0);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (size > (usize)1 << 16) return 0;
    Str text = {(const char *)data, size};
    Arena *arena = arena_new(KB(64));
    Str sql;
    const char *why = NULL;
    if (plan_explain_sql(arena, text, size & 1, size & 2, &sql, &why)) {
        // What is sent is one statement, or three with the transaction around it.
        SqlRange ranges[8];
        ASSERT(sql_split(SQL_POSTGRES, sql, ranges, 8) == ((size & 2) ? 3u : 1u));
    } else {
        ASSERT(why != NULL);
    }
    check(arena, text);

    Bytes b = {data, size, 0};
    ByteBuf json = {0};
    put(&json, "[{\"Plan\": ");
    node(&b, &json, 0);
    if (next(&b) & 1) put(&json, ", \"Planning Time\": 0.5, \"Execution Time\": 12.5");
    put(&json, "}]");
    check(arena, (Str){(const char *)json.items, json.len});
    array_free(&json);
    arena_free(arena);
    return 0;
}
