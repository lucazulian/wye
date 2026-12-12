// db/plan: a query plan, as PostgreSQL's EXPLAIN (FORMAT JSON) writes it. Headless.
//
// plan_explain_sql builds the EXPLAIN statement for a statement of a console; plan_parse reads
// the server's answer into a tree of nodes in preorder, and works out what the answer leaves to
// the reader: the time and the cost a node spends itself rather than in its children, its share
// of the whole, how far the planner's row estimate was from what happened, and the few things
// worth pointing at (PlanFlag). plan_compare lines up the nodes of two plans of the same query,
// before and after a change, so that each node can be shown next to what it was.
//
// The answer comes from a server, so it is hostile: plan_parse fails on anything that is not a
// plan, never asserts on it, and bounds the nodes it reads (PLAN_MAX_NODES).
//
// Times are milliseconds. What EXPLAIN gives per loop (rows, time) is kept per loop in the
// fields named after it; the derived fields (time_ms, rows) are over all loops.
#ifndef WYE_PLAN_H
#define WYE_PLAN_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define PLAN_MAX_NODES 4096
#define PLAN_NONE 0xffffffffu
// A node that takes less than this is not slow, whatever its share of a quick statement.
#define PLAN_SLOW_MS 1.0
// Two plans are lined up only while the product of their node counts is at most this.
#define PLAN_COMPARE_CELLS (1u << 20)

typedef enum PlanFlag {
    // A quarter or more of the whole, and at least PLAN_SLOW_MS, is spent in this node itself.
    PLAN_SLOW = 1 << 0,
    // The rows are ten times or more off the estimate. Fewer rows than planned do not count
    // under a Limit, which stops its input early.
    PLAN_MISESTIMATE = 1 << 1,
    PLAN_FILTER = 1 << 2, // a scan read far more rows than its filter kept
    PLAN_DISK = 1 << 3,   // a sort or a hash that did not fit in work_mem
} PlanFlag;

typedef struct PlanNode {
    Str type; // "Seq Scan", "Hash Join"...
    Str relation, schema, alias, index, join_type, strategy;
    Str relationship; // to its parent: "Outer", "Inner", "InitPlan", "SubPlan"...
    Str subplan, cte, function;
    Str filter, index_cond, recheck_cond, hash_cond, merge_cond, join_filter;
    Str sort_key, group_key; // the keys, joined with ", "
    Str sort_method, sort_space_type;
    f64 startup_cost, total_cost, plan_rows, plan_width;
    // With ANALYZE, per loop.
    f64 actual_startup_ms, actual_total_ms, actual_rows, loops;
    f64 removed_by_filter, removed_by_join, removed_by_recheck;
    f64 sort_space_kb, hash_batches, workers_launched;
    // With BUFFERS, in blocks, children included.
    f64 shared_hit, shared_read, shared_dirtied, shared_written, temp_read, temp_written;
    // The tree, in preorder: a node's descendants are nodes[i + 1 .. end).
    u32 parent, depth, child_count, end;
    // Worked out.
    bool limited;        // under a Limit: it may have been stopped before its last row
    bool executed;       // ran at least once (always false without ANALYZE)
    f64 time_ms;         // over all loops, children included
    f64 self_ms;         // without its children
    f64 self_cost;       // total_cost without its children's
    f64 rows;            // over all loops
    f64 estimate_factor; // how many times off the estimate, 1 or more; 0 when not executed
    bool underestimated; // more rows came than were planned
    f64 share;           // of the whole plan's time (its cost without ANALYZE), 0 to 1
    u32 flags;           // PlanFlag
} PlanNode;

typedef struct Plan {
    PlanNode *nodes; // at least one
    u32 count;
    bool analyzed, buffers;
    f64 planning_ms;  // 0 when the server did not say
    f64 execution_ms; // "Execution Time", else the root's time
    f64 total_cost;
    u32 slowest; // the node with the largest share
} Plan;

// The statement to send for the plan of `statement`: EXPLAIN (FORMAT JSON), with ANALYZE and
// BUFFERS when `analyze`, which runs the statement. With `rollback` it is wrapped in BEGIN and
// ROLLBACK, for a statement that writes: the result is then the second statement's. False,
// with the reason, on a statement that is empty, already an EXPLAIN, or has a string or a
// comment left open (which would swallow what is put after it).
bool plan_explain_sql(Arena *arena, Str statement, bool analyze, bool rollback, Str *out,
                      const char **why);

// Reads the JSON of EXPLAIN (FORMAT JSON). The plan and its strings live in the arena. False
// with a message when the text is not a plan.
bool plan_parse(Arena *arena, Str json, Plan *out, Str *error);

// What a node is, on one line: "Index Scan using users_pkey on users u".
Str plan_node_title(Arena *arena, const PlanNode *n);
// "0.52 ms", "12.3 ms", "480 ms", "2.31 s", "4.2 min".
Str plan_format_ms(Arena *arena, f64 ms);
// "950", "12.3k", "4.1M", "2.0G": a count of rows or blocks.
Str plan_format_count(Arena *arena, f64 count);
// How `after` stands to `before`: "-97%", "+12%", "same"; "" when there is nothing to compare.
Str plan_format_delta(Arena *arena, f64 before, f64 after);

typedef struct PlanDetail {
    Str label, value;
    bool finding; // what a flag means, in a sentence; label is empty
} PlanDetail;

// What there is to say about one node, a line each and only what the plan gives: what it
// reads, its conditions, its numbers, and last what its flags mean. Returns how many.
u32 plan_node_details(Arena *arena, const Plan *plan, u32 node, PlanDetail **out);

typedef struct PlanDiff {
    u32 *before_of; // for each node of `after`, its node in `before`, or PLAN_NONE
    u32 *after_of;  // for each node of `before`, its node in `after`, or PLAN_NONE
    u32 matched;    // pairs
    u32 changed;    // pairs whose node type or index differs
    u32 added;      // nodes of `after` alone
    u32 removed;    // nodes of `before` alone
} PlanDiff;

// Lines up two plans. Nodes pair in preorder without crossing: two nodes of the same type on
// the same relation and index, or else two nodes on the same relation (a scan that changed
// kind). Plans too large for PLAN_COMPARE_CELLS are not lined up: every node is alone.
void plan_compare(Arena *arena, const Plan *before, const Plan *after, PlanDiff *out);

// The plan as indented text, a node per line with its numbers and flags; with `diff` (and the
// plan it was computed against as `before`), what each node was. For the clipboard and tests.
Str plan_text(Arena *arena, const Plan *plan, const Plan *before, const PlanDiff *diff);

#endif
