// Query plans: the EXPLAIN statement, reading the server's JSON, what is worked out from it,
// and two plans lined up.
#include "test.h"

#include "base/array.h"
#include "db/plan.h"

#include <string.h>

// A join of orders and users, analyzed: the scan of orders takes most of the time, returns a
// hundred times the rows planned and throws away nearly all it reads.
static const char *const k_analyzed =
    "[{\"Plan\": {\"Node Type\": \"Hash Join\", \"Join Type\": \"Inner\","
    "  \"Startup Cost\": 1.5, \"Total Cost\": 250.0, \"Plan Rows\": 120, \"Plan Width\": 40,"
    "  \"Actual Startup Time\": 2.0, \"Actual Total Time\": 12.0, \"Actual Rows\": 100,"
    "  \"Actual Loops\": 1, \"Hash Cond\": \"(o.user_id = u.id)\","
    "  \"Shared Hit Blocks\": 900, \"Shared Read Blocks\": 100,"
    "  \"Plans\": ["
    "   {\"Node Type\": \"Seq Scan\", \"Parent Relationship\": \"Outer\","
    "    \"Relation Name\": \"orders\", \"Schema\": \"public\", \"Alias\": \"o\","
    "    \"Startup Cost\": 0.0, \"Total Cost\": 200.0, \"Plan Rows\": 50,"
    "    \"Actual Startup Time\": 0.1, \"Actual Total Time\": 8.0, \"Actual Rows\": 5000,"
    "    \"Actual Loops\": 1, \"Filter\": \"(total > 10)\", \"Rows Removed by Filter\": 95000,"
    "    \"Shared Hit Blocks\": 800, \"Shared Read Blocks\": 100},"
    "   {\"Node Type\": \"Hash\", \"Parent Relationship\": \"Inner\","
    "    \"Startup Cost\": 30.0, \"Total Cost\": 30.0, \"Plan Rows\": 10,"
    "    \"Actual Startup Time\": 2.0, \"Actual Total Time\": 2.0, \"Actual Rows\": 10,"
    "    \"Actual Loops\": 1, \"Hash Batches\": 1,"
    "    \"Plans\": ["
    "     {\"Node Type\": \"Index Scan\", \"Parent Relationship\": \"Outer\","
    "      \"Index Name\": \"users_pkey\", \"Relation Name\": \"users\", \"Alias\": \"u\","
    "      \"Startup Cost\": 0.25, \"Total Cost\": 20.0, \"Plan Rows\": 10,"
    "      \"Actual Startup Time\": 0.5, \"Actual Total Time\": 1.5, \"Actual Rows\": 10,"
    "      \"Actual Loops\": 1, \"Index Cond\": \"(id < 11)\"}]}]},"
    " \"Planning Time\": 0.25, \"Triggers\": [], \"Execution Time\": 12.5}]";

// The same query once orders has an index: no ANALYZE.
static const char *const k_estimated =
    "[{\"Plan\": {\"Node Type\": \"Hash Join\", \"Join Type\": \"Left\","
    "  \"Startup Cost\": 1.5, \"Total Cost\": 80.0, \"Plan Rows\": 120,"
    "  \"Plans\": ["
    "   {\"Node Type\": \"Index Scan\", \"Index Name\": \"orders_total_idx\","
    "    \"Relation Name\": \"orders\", \"Alias\": \"o\","
    "    \"Startup Cost\": 0.0, \"Total Cost\": 40.0, \"Plan Rows\": 5000},"
    "   {\"Node Type\": \"Hash\", \"Startup Cost\": 30.0, \"Total Cost\": 30.0, \"Plan Rows\": 10,"
    "    \"Plans\": ["
    "     {\"Node Type\": \"Index Scan\", \"Index Name\": \"users_pkey\","
    "      \"Relation Name\": \"users\", \"Alias\": \"u\","
    "      \"Startup Cost\": 0.25, \"Total Cost\": 20.0, \"Plan Rows\": 10}]}]}}]";

static bool parse(Arena *arena, const char *json, Plan *plan) {
    Str error = S("");
    bool ok = plan_parse(arena, str_from_cstr(json), plan, &error);
    if (!ok) CHECK(error.len > 0);
    return ok;
}

static bool near(f64 a, f64 b) {
    f64 d = a - b;
    return d < 1e-9 && d > -1e-9;
}

// The details of a node as "label: value" lines, findings as "! sentence".
static Str details_text(Arena *arena, const Plan *plan, u32 node) {
    PlanDetail *d;
    u32 n = plan_node_details(arena, plan, node, &d);
    Str out = S("");
    for (u32 i = 0; i < n; i++)
        out = d[i].finding ? str_fmt(arena, "%.*s! %.*s\n", STR_ARG(out), STR_ARG(d[i].value))
                           : str_fmt(arena, "%.*s%.*s: %.*s\n", STR_ARG(out), STR_ARG(d[i].label),
                                     STR_ARG(d[i].value));
    return out;
}

TEST(plan_parse_reads_an_analyzed_plan) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(arena, k_analyzed, &plan));
    CHECK_EQ(plan.count, 4);
    CHECK(plan.analyzed && plan.buffers);
    CHECK(near(plan.planning_ms, 0.25) && near(plan.execution_ms, 12.5));
    CHECK(near(plan.total_cost, 250.0));
    const PlanNode *join = &plan.nodes[0], *scan = &plan.nodes[1], *hash = &plan.nodes[2],
                   *index = &plan.nodes[3];
    CHECK_STR(join->type, S("Hash Join"));
    CHECK_STR(join->join_type, S("Inner"));
    CHECK_STR(join->hash_cond, S("(o.user_id = u.id)"));
    CHECK(near(join->startup_cost, 1.5) && near(join->plan_width, 40));
    CHECK(near(join->actual_startup_ms, 2.0));
    CHECK(near(join->shared_hit, 900) && near(join->shared_read, 100));
    CHECK_STR(scan->relation, S("orders"));
    CHECK_STR(scan->schema, S("public"));
    CHECK_STR(scan->alias, S("o"));
    CHECK_STR(scan->relationship, S("Outer"));
    CHECK_STR(scan->filter, S("(total > 10)"));
    CHECK(near(scan->removed_by_filter, 95000));
    CHECK_STR(index->index, S("users_pkey"));
    CHECK_STR(index->index_cond, S("(id < 11)"));
    CHECK(near(hash->hash_batches, 1));
    // The tree, in preorder.
    CHECK_EQ(join->parent, PLAN_NONE);
    CHECK_EQ(join->depth, 0);
    CHECK_EQ(join->child_count, 2);
    CHECK_EQ(join->end, 4);
    CHECK_EQ(scan->parent, 0);
    CHECK_EQ(scan->depth, 1);
    CHECK_EQ(scan->child_count, 0);
    CHECK_EQ(scan->end, 2);
    CHECK_EQ(hash->parent, 0);
    CHECK_EQ(hash->end, 4);
    CHECK_EQ(index->parent, 2);
    CHECK_EQ(index->depth, 2);
    arena_free(arena);
}

TEST(plan_parse_works_out_own_time_share_and_flags) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(arena, k_analyzed, &plan));
    const PlanNode *join = &plan.nodes[0], *scan = &plan.nodes[1], *hash = &plan.nodes[2],
                   *index = &plan.nodes[3];
    CHECK(near(join->time_ms, 12.0) && near(join->self_ms, 2.0));
    CHECK(near(scan->self_ms, 8.0) && near(hash->self_ms, 0.5) && near(index->self_ms, 1.5));
    CHECK(near(join->self_cost, 20.0) && near(hash->self_cost, 10.0));
    CHECK(near(scan->share, 8.0 / 12.0) && near(join->share, 2.0 / 12.0));
    CHECK_EQ(plan.slowest, 1);
    CHECK(join->executed && scan->executed);
    CHECK(near(scan->rows, 5000));
    // 5000 rows where 50 were planned.
    CHECK(near(scan->estimate_factor, 100) && scan->underestimated);
    // 100 rows where 120 were planned.
    CHECK(near(join->estimate_factor, 1.2) && !join->underestimated);
    CHECK_EQ(scan->flags, PLAN_SLOW | PLAN_MISESTIMATE | PLAN_FILTER);
    CHECK_EQ(join->flags, 0);
    CHECK_EQ(hash->flags, 0);
    CHECK_EQ(index->flags, 0);
    arena_free(arena);
}

TEST(plan_parse_reads_a_plan_without_analyze) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(arena, k_estimated, &plan));
    CHECK(!plan.analyzed && !plan.buffers);
    CHECK(near(plan.execution_ms, 0) && near(plan.planning_ms, 0));
    const PlanNode *join = &plan.nodes[0], *scan = &plan.nodes[1];
    CHECK(!join->executed && near(join->estimate_factor, 0) && !join->underestimated);
    CHECK(near(join->self_cost, 10.0) && near(scan->self_cost, 40.0));
    // Shares are of the cost, and nothing is slow when nothing ran.
    CHECK(near(scan->share, 0.5) && near(join->share, 0.125));
    CHECK_EQ(plan.slowest, 1);
    CHECK_EQ(scan->flags, 0);
    arena_free(arena);
}

TEST(plan_parse_takes_the_object_without_its_array) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(arena, "{\"Plan\": {\"Node Type\": \"Result\", \"Total Cost\": 0.01}}", &plan));
    CHECK_EQ(plan.count, 1);
    CHECK_STR(plan.nodes[0].type, S("Result"));
    CHECK_EQ(plan.slowest, 0);
    arena_free(arena);
}

TEST(plan_parse_multiplies_loops_and_divides_workers) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    // An inner scan run a thousand times, 0.01 ms and 2 rows each.
    CHECK(
        parse(arena,
              "[{\"Plan\": {\"Node Type\": \"Nested Loop\", \"Actual Total Time\": 15.0,"
              " \"Actual Rows\": 2000, \"Actual Loops\": 1, \"Plans\": ["
              " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Actual Total Time\": 3.0,"
              "  \"Actual Rows\": 1000, \"Actual Loops\": 1},"
              " {\"Node Type\": \"Index Scan\", \"Relation Name\": \"b\","
              "  \"Actual Total Time\": 0.01, \"Actual Rows\": 2, \"Actual Loops\": 1000}]}}]",
              &plan));
    CHECK(near(plan.nodes[2].time_ms, 10.0) && near(plan.nodes[2].rows, 2000));
    CHECK(near(plan.nodes[0].self_ms, 2.0));
    // Without "Execution Time" the root's clock stands for it.
    CHECK(near(plan.execution_ms, 15.0));
    // Under a Gather with two workers the three processes run side by side: their loops are
    // one stretch of time, not three.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Gather\", \"Workers Launched\": 2,"
                " \"Actual Total Time\": 40.0, \"Actual Rows\": 300, \"Actual Loops\": 1,"
                " \"Plans\": [{\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\","
                "  \"Actual Total Time\": 30.0, \"Actual Rows\": 100, \"Actual Loops\": 3,"
                "  \"Plans\": [{\"Node Type\": \"Result\", \"Actual Total Time\": 6.0,"
                "   \"Actual Rows\": 100, \"Actual Loops\": 3}]}]}}]",
                &plan));
    CHECK(near(plan.nodes[0].time_ms, 40.0));
    CHECK(near(plan.nodes[1].time_ms, 30.0) && near(plan.nodes[1].rows, 300));
    CHECK(near(plan.nodes[2].time_ms, 6.0));
    CHECK(near(plan.nodes[0].self_ms, 10.0) && near(plan.nodes[1].self_ms, 24.0));
    arena_free(arena);
}

TEST(plan_parse_a_node_never_spends_less_than_nothing) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(
        arena,
        "[{\"Plan\": {\"Node Type\": \"Limit\", \"Total Cost\": 5, \"Actual Total Time\": 1.0,"
        " \"Actual Rows\": 1, \"Actual Loops\": 1, \"Plans\": ["
        " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Total Cost\": 9,"
        "  \"Actual Total Time\": 4.0, \"Actual Rows\": 1, \"Actual Loops\": 1}]}}]",
        &plan));
    CHECK(near(plan.nodes[0].self_ms, 0) && near(plan.nodes[0].self_cost, 0));
    // The share is of the root's clock, and never more than the whole.
    CHECK(near(plan.nodes[1].share, 1.0));
    CHECK_EQ(plan.slowest, 1);
    arena_free(arena);
}

TEST(plan_parse_marks_what_never_ran_and_what_went_to_disk) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Sort\", \"Sort Key\": [\"a.x\", \"a.y DESC\"],"
                " \"Sort Method\": \"external merge\", \"Sort Space Used\": 2048,"
                " \"Sort Space Type\": \"Disk\", \"Actual Total Time\": 10.0, \"Actual Rows\": 5,"
                " \"Actual Loops\": 1, \"Temp Read Blocks\": 7, \"Temp Written Blocks\": 9,"
                " \"Shared Dirtied Blocks\": 3, \"Shared Written Blocks\": 4,"
                " \"Plans\": ["
                " {\"Node Type\": \"Hash\", \"Hash Batches\": 4, \"Actual Total Time\": 9.5,"
                "  \"Actual Rows\": 5, \"Actual Loops\": 1},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\", \"Plan Rows\": 500,"
                "  \"Actual Total Time\": 0.0, \"Actual Rows\": 0, \"Actual Loops\": 0}]}}]",
                &plan));
    const PlanNode *sort = &plan.nodes[0], *hash = &plan.nodes[1], *never = &plan.nodes[2];
    CHECK_STR(sort->sort_key, S("a.x, a.y DESC"));
    CHECK_STR(sort->sort_method, S("external merge"));
    CHECK(near(sort->sort_space_kb, 2048));
    CHECK(near(sort->temp_read, 7) && near(sort->temp_written, 9));
    CHECK(near(sort->shared_dirtied, 3) && near(sort->shared_written, 4));
    CHECK_EQ(sort->flags, PLAN_DISK);
    CHECK_EQ(hash->flags, PLAN_DISK | PLAN_SLOW);
    // A node that never ran has no estimate to be wrong about.
    CHECK(!never->executed && near(never->estimate_factor, 0));
    CHECK_EQ(never->flags, 0);
    arena_free(arena);
}

TEST(plan_parse_flag_thresholds) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    // Exactly a quarter of the time, exactly ten times the rows, exactly a thousand rows
    // removed and ten times those kept: each flag starts at its threshold.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Append\", \"Actual Total Time\": 8.0,"
                " \"Plan Rows\": 100, \"Actual Rows\": 100, \"Actual Loops\": 1, \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Plan Rows\": 10,"
                "  \"Actual Total Time\": 2.0, \"Actual Rows\": 100, \"Actual Loops\": 1,"
                "  \"Rows Removed by Filter\": 1000},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\", \"Plan Rows\": 990,"
                "  \"Actual Total Time\": 1.9, \"Actual Rows\": 100, \"Actual Loops\": 1,"
                "  \"Rows Removed by Filter\": 999},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"c\", \"Plan Rows\": 101,"
                "  \"Actual Total Time\": 0.5, \"Actual Rows\": 101, \"Actual Loops\": 1,"
                "  \"Rows Removed by Filter\": 1009},"
                " {\"Node Type\": \"Subquery\", \"Plan Rows\": 1, \"Hash Batches\": 1,"
                "  \"Sort Space Type\": \"Memory\","
                "  \"Actual Total Time\": 0.5, \"Actual Rows\": 1, \"Actual Loops\": 1,"
                "  \"Rows Removed by Filter\": 5000}]}}]",
                &plan));
    CHECK_EQ(plan.nodes[1].flags, PLAN_SLOW | PLAN_MISESTIMATE | PLAN_FILTER);
    // Just under each: 9.9 times the rows, 999 removed, 1.9 of 8 ms.
    CHECK_EQ(plan.nodes[2].flags, 0);
    // A thousand removed, but less than ten times what was kept.
    CHECK_EQ(plan.nodes[3].flags, 0);
    // Not a scan; one batch and a sort in memory are not the disk.
    CHECK_EQ(plan.nodes[4].flags, 0);
    // An overestimate counts as well: 990 planned, 99 came.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Plan Rows\": 990,"
                " \"Actual Total Time\": 1.0, \"Actual Rows\": 99, \"Actual Loops\": 1}}]",
                &plan));
    CHECK(near(plan.nodes[0].estimate_factor, 10) && !plan.nodes[0].underestimated);
    CHECK_EQ(plan.nodes[0].flags, PLAN_SLOW | PLAN_MISESTIMATE);
    // No rows where one was planned is not an estimate off by anything; and a filter's rows
    // count over every loop.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Plan Rows\": 0.2,"
                " \"Actual Total Time\": 1.0, \"Actual Rows\": 0, \"Actual Loops\": 500,"
                " \"Rows Removed by Filter\": 2}}]",
                &plan));
    CHECK(near(plan.nodes[0].estimate_factor, 1) && !plan.nodes[0].underestimated);
    CHECK_EQ(plan.nodes[0].flags, PLAN_SLOW | PLAN_FILTER);
    arena_free(arena);
}

TEST(plan_parse_does_not_cry_wolf) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    // A statement of half a millisecond has no slow node, whatever the shares; and a scan a
    // Limit stopped early returned fewer rows than planned without the planner being wrong.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Limit\", \"Plan Rows\": 10,"
                " \"Actual Total Time\": 1.5, \"Actual Rows\": 10, \"Actual Loops\": 1,"
                " \"Plans\": [{\"Node Type\": \"Sort\", \"Plan Rows\": 10,"
                "  \"Actual Total Time\": 0.99, \"Actual Rows\": 10, \"Actual Loops\": 1,"
                "  \"Plans\": [{\"Node Type\": \"Index Scan\", \"Relation Name\": \"a\","
                "   \"Plan Rows\": 5000, \"Actual Total Time\": 0.0, \"Actual Rows\": 10,"
                "   \"Actual Loops\": 1},"
                "  {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\","
                "   \"Plan Rows\": 1, \"Actual Total Time\": 0.0, \"Actual Rows\": 500,"
                "   \"Actual Loops\": 1}]}]}}]",
                &plan));
    CHECK(!plan.nodes[0].limited && plan.nodes[1].limited && plan.nodes[2].limited);
    // 0.99 ms is two thirds of the whole and under a millisecond.
    CHECK_EQ(plan.nodes[0].flags, 0);
    CHECK_EQ(plan.nodes[1].flags, 0);
    CHECK(near(plan.nodes[2].estimate_factor, 500));
    CHECK_EQ(plan.nodes[2].flags, 0);
    // More rows than planned is wrong under a Limit as anywhere else.
    CHECK_EQ(plan.nodes[3].flags, PLAN_MISESTIMATE);
    // The same scan without a Limit above it was overestimated.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Sort\", \"Plan Rows\": 10,"
                " \"Actual Total Time\": 1.0, \"Actual Rows\": 10, \"Actual Loops\": 1,"
                " \"Plans\": [{\"Node Type\": \"Index Scan\", \"Relation Name\": \"a\","
                "  \"Plan Rows\": 5000, \"Actual Total Time\": 0.0, \"Actual Rows\": 10,"
                "  \"Actual Loops\": 1}]}}]",
                &plan));
    CHECK(!plan.nodes[1].limited);
    CHECK_EQ(plan.nodes[1].flags, PLAN_MISESTIMATE);
    // Exactly a millisecond, and all of the time, is slow.
    CHECK_EQ(plan.nodes[0].flags, PLAN_SLOW);
    arena_free(arena);
}

TEST(plan_parse_edges_of_what_is_worked_out) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    // Two nodes with the same share: the first is the slowest. A scan that removed 999 rows
    // and kept few is under the thousand. A subplan keeps its name.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Append\", \"Actual Total Time\": 6.0,"
                " \"Actual Rows\": 2, \"Plan Rows\": 2, \"Actual Loops\": 1, \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Plan Rows\": 1,"
                "  \"Actual Total Time\": 3.0, \"Actual Rows\": 1, \"Actual Loops\": 1,"
                "  \"Rows Removed by Filter\": 999, \"Subplan Name\": \"SubPlan 1\"},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\", \"Plan Rows\": 1,"
                "  \"Actual Total Time\": 3.0, \"Actual Rows\": 1, \"Actual Loops\": 1}]}}]",
                &plan));
    CHECK_EQ(plan.slowest, 1);
    CHECK_EQ(plan.nodes[1].flags, PLAN_SLOW);
    CHECK_STR(plan.nodes[1].subplan, S("SubPlan 1"));
    // One worker and the leader are two processes.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Gather\", \"Workers Launched\": 1,"
                " \"Actual Total Time\": 40.0, \"Actual Rows\": 300, \"Actual Loops\": 1,"
                " \"Plans\": [{\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\","
                "  \"Actual Total Time\": 30.0, \"Actual Rows\": 100, \"Actual Loops\": 2}]}}]",
                &plan));
    CHECK(near(plan.nodes[1].time_ms, 30.0));
    CHECK(str_find(details_text(arena, &plan, 0), S("Workers: 1\n")) != STR_NPOS);
    arena_free(arena);
}

TEST(plan_parse_ignores_values_of_the_wrong_kind) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": 7, \"Relation Name\": [\"x\"], \"Total Cost\": -4,"
                " \"Plan Rows\": \"many\", \"Actual Loops\": -1, \"Actual Total Time\": -3,"
                " \"Sort Key\": \"a.x\", \"Group Key\": [\"k\", 3, \"l\"],"
                " \"Plans\": [3, \"x\", {\"Node Type\": \"Result\"}, null]},"
                " \"Planning Time\": -1, \"Execution Time\": -2}]",
                &plan));
    CHECK_EQ(plan.count, 2);
    const PlanNode *n = &plan.nodes[0];
    CHECK_STR(n->type, S("?"));
    CHECK_EQ(n->relation.len, 0);
    CHECK(near(n->total_cost, 0) && near(n->plan_rows, 0) && near(n->loops, 0));
    CHECK(near(n->time_ms, 0) && !n->executed);
    CHECK_STR(n->sort_key, S("a.x"));
    CHECK_STR(n->group_key, S("k, , l"));
    CHECK_EQ(n->child_count, 1);
    CHECK(near(plan.planning_ms, 0) && near(plan.execution_ms, 0));
    CHECK(near(n->share, 0));
    arena_free(arena);
}

TEST(plan_parse_refuses_what_is_not_a_plan) {
    Arena *arena = arena_new(KB(16));
    Plan plan;
    static const char *const k_bad[] = {"",
                                        "Seq Scan on users",
                                        "[]",
                                        "[3]",
                                        "{}",
                                        "[{\"Plan\": 3}]",
                                        "[{\"Plan\": [{}]}]",
                                        "[{\"Plans\": {}}]",
                                        "null"};
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++) {
        Str error = S("");
        CHECK(!plan_parse(arena, str_from_cstr(k_bad[i]), &plan, &error));
        CHECK(error.len > 0);
        CHECK(!plan_parse(arena, str_from_cstr(k_bad[i]), &plan, NULL));
    }
    Str error = S("");
    CHECK(!plan_parse(arena, S("[{"), &plan, &error));
    CHECK(str_starts_with(error, S("the plan is not JSON: ")));
    CHECK(!plan_parse(arena, S("[{}]"), &plan, &error));
    CHECK_STR(error, S("the answer holds no \"Plan\""));
    arena_free(arena);
}

// A root with `children` leaves.
static Str wide_plan(Arena *arena, u32 children) {
    ByteBuf b = {0};
    const char *head = "[{\"Plan\": {\"Node Type\": \"Append\", \"Plans\": [";
    array_append(&b, head, strlen(head));
    for (u32 i = 0; i < children; i++) {
        const char *leaf = i ? ",{\"Node Type\": \"Result\"}" : "{\"Node Type\": \"Result\"}";
        array_append(&b, leaf, strlen(leaf));
    }
    array_append(&b, "]}}]", 4);
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return out;
}

TEST(plan_parse_bounds_the_nodes) {
    Arena *arena = arena_new(MB(1));
    Plan plan;
    Str error = S("");
    CHECK(plan_parse(arena, wide_plan(arena, PLAN_MAX_NODES - 1), &plan, &error));
    CHECK_EQ(plan.count, PLAN_MAX_NODES);
    CHECK_EQ(plan.nodes[0].child_count, PLAN_MAX_NODES - 1);
    CHECK(!plan_parse(arena, wide_plan(arena, PLAN_MAX_NODES), &plan, &error));
    CHECK_STR(error, S("the plan has more than 4096 nodes"));
    CHECK(!plan_parse(arena, wide_plan(arena, 3 * PLAN_MAX_NODES), &plan, NULL));
    // Nested as well: a chain under one of many children.
    Str nested = S("[{\"Plan\": {\"Plans\": [{\"Plans\": [{}, {}]}, {\"Plans\": [{}]}]}}]");
    CHECK(plan_parse(arena, nested, &plan, &error));
    CHECK_EQ(plan.count, 6);
    CHECK_EQ(plan.nodes[1].end, 4);
    CHECK_EQ(plan.nodes[4].parent, 0);
    CHECK_EQ(plan.nodes[5].depth, 2);
    arena_free(arena);
}

TEST(plan_explain_sql_builds_the_statement) {
    Arena *arena = arena_new(KB(16));
    Str sql;
    const char *why = NULL;
    CHECK(plan_explain_sql(arena, S("  SELECT * FROM users;\n"), false, false, &sql, &why));
    CHECK_STR(sql, S("EXPLAIN (FORMAT JSON) SELECT * FROM users"));
    CHECK(plan_explain_sql(arena, S("SELECT 1"), true, false, &sql, &why));
    CHECK_STR(sql, S("EXPLAIN (ANALYZE, BUFFERS, FORMAT JSON) SELECT 1"));
    // A statement that writes is run inside a transaction that is taken back; a line comment
    // in it does not swallow the ROLLBACK.
    CHECK(plan_explain_sql(arena, S("DELETE FROM users -- all\nWHERE id = 1 -- one"), true, true,
                           &sql, &why));
    CHECK_STR(sql, S("BEGIN;\nEXPLAIN (ANALYZE, BUFFERS, FORMAT JSON) DELETE FROM users -- all\n"
                     "WHERE id = 1\n;\nROLLBACK"));
    CHECK(plan_explain_sql(arena, S("SELECT 1"), false, true, &sql, &why));
    CHECK_STR(sql, S("BEGIN;\nEXPLAIN (FORMAT JSON) SELECT 1\n;\nROLLBACK"));
    arena_free(arena);
}

TEST(plan_explain_sql_refuses_what_it_cannot_wrap) {
    Arena *arena = arena_new(KB(16));
    Str sql;
    const char *why = NULL;
    CHECK(!plan_explain_sql(arena, S(""), false, false, &sql, &why));
    CHECK(!strcmp(why, "no statement here"));
    CHECK(!plan_explain_sql(arena, S("  -- nothing\n /* at all */ ; "), true, false, &sql, &why));
    CHECK(!strcmp(why, "no statement here"));
    CHECK(!plan_explain_sql(arena, S("explain select 1"), true, false, &sql, &why));
    CHECK(!strcmp(why, "the statement is already an EXPLAIN: run it as it is"));
    CHECK(!plan_explain_sql(arena, S("/* why */ EXPLAIN ANALYZE select 1"), false, false, &sql,
                            &why));
    CHECK(!strcmp(why, "the statement is already an EXPLAIN: run it as it is"));
    // Only as the first word.
    CHECK(plan_explain_sql(arena, S("SELECT explain FROM t"), false, false, &sql, &why));
    CHECK(!plan_explain_sql(arena, S("SELECT 'open"), true, true, &sql, &why));
    CHECK(!strcmp(why, "a string or a comment is not closed"));
    CHECK(!plan_explain_sql(arena, S("SELECT 1 /* open"), false, false, &sql, &why));
    CHECK(!strcmp(why, "a string or a comment is not closed"));
    // A NUL byte would end the text built around the statement, inside its string.
    CHECK(!plan_explain_sql(arena, (Str){"SELECT 'a\0b'", 13}, true, true, &sql, &why));
    CHECK(!strcmp(why, "the statement holds a NUL byte"));
    // An open parenthesis would hold the ROLLBACK put after the statement.
    CHECK(!plan_explain_sql(arena, S("SELECT (1"), true, true, &sql, &why));
    CHECK(!strcmp(why, "the parentheses do not match"));
    CHECK(!plan_explain_sql(arena, S("SELECT 1) FROM (t"), true, true, &sql, &why));
    CHECK(!strcmp(why, "the parentheses do not match"));
    CHECK(plan_explain_sql(arena, S("SELECT ((1)) FROM (t) WHERE x = ')'"), false, false, &sql,
                           &why));
    // A second statement would run outside the EXPLAIN, and could end the transaction.
    CHECK(!plan_explain_sql(arena, S("DELETE FROM a; COMMIT; DELETE FROM b"), true, true, &sql,
                            &why));
    CHECK(!strcmp(why, "more than one statement: explain them one at a time"));
    arena_free(arena);
}

TEST(plan_node_title_names_the_node) {
    Arena *arena = arena_new(KB(16));
    PlanNode n = {.type = S("Seq Scan"), .relation = S("users"), .alias = S("u")};
    CHECK_STR(plan_node_title(arena, &n), S("Seq Scan on users u"));
    n.alias = S("users");
    CHECK_STR(plan_node_title(arena, &n), S("Seq Scan on users"));
    n = (PlanNode){.type = S("Index Scan"), .index = S("users_pkey"), .relation = S("users")};
    CHECK_STR(plan_node_title(arena, &n), S("Index Scan using users_pkey on users"));
    n = (PlanNode){.type = S("Hash Join"), .join_type = S("Inner")};
    CHECK_STR(plan_node_title(arena, &n), S("Hash Join"));
    n.join_type = S("Left");
    CHECK_STR(plan_node_title(arena, &n), S("Hash Left Join"));
    // A join type on a node that is not a join is left alone.
    n = (PlanNode){.type = S("Nested Loop"), .join_type = S("Semi")};
    CHECK_STR(plan_node_title(arena, &n), S("Nested Loop"));
    n = (PlanNode){.type = S("CTE Scan"), .cte = S("recent"), .alias = S("r")};
    CHECK_STR(plan_node_title(arena, &n), S("CTE Scan on recent r"));
    n = (PlanNode){.type = S("Function Scan"), .function = S("generate_series")};
    CHECK_STR(plan_node_title(arena, &n), S("Function Scan on generate_series"));
    n = (PlanNode){.type = S("Seq Scan"), .relation = S("t"), .subplan = S("SubPlan 1")};
    CHECK_STR(plan_node_title(arena, &n), S("SubPlan 1: Seq Scan on t"));
    n = (PlanNode){.type = S("Result"), .alias = S("x")};
    CHECK_STR(plan_node_title(arena, &n), S("Result"));
    arena_free(arena);
}

TEST(plan_format_numbers) {
    Arena *a = arena_new(KB(16));
    CHECK_STR(plan_format_ms(a, 0), S("0 ms"));
    CHECK_STR(plan_format_ms(a, -3), S("0 ms"));
    CHECK_STR(plan_format_ms(a, 0.004), S("0.00 ms"));
    CHECK_STR(plan_format_ms(a, 0.52), S("0.52 ms"));
    CHECK_STR(plan_format_ms(a, 9.99), S("9.99 ms"));
    CHECK_STR(plan_format_ms(a, 10), S("10.0 ms"));
    CHECK_STR(plan_format_ms(a, 99.9), S("99.9 ms"));
    CHECK_STR(plan_format_ms(a, 100), S("100 ms"));
    CHECK_STR(plan_format_ms(a, 999), S("999 ms"));
    CHECK_STR(plan_format_ms(a, 1000), S("1.00 s"));
    CHECK_STR(plan_format_ms(a, 2310), S("2.31 s"));
    CHECK_STR(plan_format_ms(a, 59999), S("60.00 s"));
    CHECK_STR(plan_format_ms(a, 60000), S("1.0 min"));
    CHECK_STR(plan_format_ms(a, 252000), S("4.2 min"));
    CHECK_STR(plan_format_count(a, 0), S("0"));
    CHECK_STR(plan_format_count(a, -1), S("0"));
    CHECK_STR(plan_format_count(a, 950), S("950"));
    CHECK_STR(plan_format_count(a, 9999), S("9999"));
    CHECK_STR(plan_format_count(a, 10000), S("10.0k"));
    CHECK_STR(plan_format_count(a, 12340), S("12.3k"));
    CHECK_STR(plan_format_count(a, 999940), S("999.9k"));
    CHECK_STR(plan_format_count(a, 999950), S("1.0M"));
    CHECK_STR(plan_format_count(a, 4100000), S("4.1M"));
    CHECK_STR(plan_format_count(a, 2e9), S("2.0G"));
    CHECK_STR(plan_format_count(a, 3e12), S("3.0T"));
    CHECK_STR(plan_format_count(a, 5e16), S("50000.0T"));
    CHECK_STR(plan_format_delta(a, 480, 12), S("-98%"));
    CHECK_STR(plan_format_delta(a, 100, 112), S("+12%"));
    CHECK_STR(plan_format_delta(a, 100, 100.4), S("same"));
    CHECK_STR(plan_format_delta(a, 100, 0), S("-100%"));
    // Only nothing at all is 100% less.
    CHECK_STR(plan_format_delta(a, 481, 0.5), S("-99%"));
    CHECK_STR(plan_format_delta(a, 100, 1.4), S("-99%"));
    CHECK_STR(plan_format_delta(a, 100, 1.6), S("-98%"));
    CHECK_STR(plan_format_delta(a, 0, 5), S(""));
    CHECK_STR(plan_format_delta(a, -1, 5), S(""));
    CHECK_STR(plan_format_delta(a, 1, 999.99), S("+99899%"));
    CHECK_STR(plan_format_delta(a, 1, 1000.99), S("+99999%"));
    CHECK_STR(plan_format_delta(a, 1, 1e9), S("+99999%"));
    arena_free(a);
}

TEST(plan_node_details_say_what_the_plan_gives) {
    Arena *arena = arena_new(KB(64));
    Plan plan;
    CHECK(parse(arena, k_analyzed, &plan));
    CHECK_STR(details_text(arena, &plan, 0),
              S("Join: Inner\n"
                "Hash cond: (o.user_id = u.id)\n"
                "Cost: 1.50 to 250.00\n"
                "Planned: 120 rows of 40 bytes\n"
                "Time: 2.00 ms in itself, 12.0 ms with its children\n"
                "Rows: 100 in 1 loop\n"
                "Buffers: 900 hit, 100 read, 0 dirtied, 0 written\n"));
    CHECK_STR(details_text(arena, &plan, 1),
              S("Relation: public.orders\n"
                "Role: Outer\n"
                "Filter: (total > 10)\n"
                "Cost: 0.00 to 200.00\n"
                "Planned: 50 rows of 0 bytes\n"
                "Time: 8.00 ms in itself, 8.00 ms with its children\n"
                "Rows: 5000 in 1 loop\n"
                "Removed by filter: 95.0k\n"
                "Buffers: 800 hit, 100 read, 0 dirtied, 0 written\n"
                "! 67% of the time is spent in this node itself.\n"
                "! 100 times more rows than planned (50 planned, 5000 came, per loop): the "
                "table's statistics may be old, or the condition hard to estimate.\n"
                "! The filter read 100.0k rows to keep 5000: an index on the filtered columns "
                "may help.\n"));
    CHECK_STR(details_text(arena, &plan, 3),
              S("Relation: users\n"
                "Index: users_pkey\n"
                "Role: Outer\n"
                "Index cond: (id < 11)\n"
                "Cost: 0.25 to 20.00\n"
                "Planned: 10 rows of 0 bytes\n"
                "Time: 1.50 ms in itself, 1.50 ms with its children\n"
                "Rows: 10 in 1 loop\n"));
    // No node there, nothing to say.
    PlanDetail *d = (PlanDetail *)&plan;
    CHECK_EQ(plan_node_details(arena, &plan, 4, &d), 0);
    CHECK(d == NULL);
    // Without ANALYZE: what was planned, and no times.
    CHECK(parse(arena, k_estimated, &plan));
    CHECK_STR(details_text(arena, &plan, 1), S("Relation: orders\n"
                                               "Index: orders_total_idx\n"
                                               "Cost: 0.00 to 40.00\n"
                                               "Planned: 5000 rows of 0 bytes\n"));
    arena_free(arena);
}

TEST(plan_node_details_of_sorts_hashes_and_loops) {
    Arena *arena = arena_new(KB(64));
    Plan plan;
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Sort\", \"Sort Key\": [\"a.x\", \"a.y DESC\"],"
                " \"Sort Method\": \"external merge\", \"Sort Space Used\": 2048,"
                " \"Sort Space Type\": \"Disk\", \"Actual Total Time\": 10.0, \"Actual Rows\": 5,"
                " \"Plan Rows\": 1, \"Actual Loops\": 1, \"Temp Read Blocks\": 7,"
                " \"Temp Written Blocks\": 9,"
                " \"Plans\": ["
                " {\"Node Type\": \"Hash\", \"Hash Batches\": 4, \"Actual Total Time\": 3.0,"
                "  \"Actual Rows\": 5, \"Plan Rows\": 600, \"Actual Loops\": 1,"
                "  \"Strategy\": \"Hashed\", \"Group Key\": [\"k\"],"
                "  \"Recheck Cond\": \"(r)\", \"Merge Cond\": \"(m)\", \"Join Filter\": \"(j)\","
                "  \"Rows Removed by Join Filter\": 3, \"Rows Removed by Index Recheck\": 4,"
                "  \"Sort Method\": \"quicksort\"},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\", \"Plan Rows\": 500,"
                "  \"Shared Written Blocks\": 2, \"Temp Written Blocks\": 1,"
                "  \"Actual Total Time\": 0.0, \"Actual Rows\": 0, \"Actual Loops\": 0},"
                " {\"Node Type\": \"Index Scan\", \"Relation Name\": \"c\", \"Plan Rows\": 1,"
                "  \"Actual Total Time\": 0.001, \"Actual Rows\": 2, \"Actual Loops\": 1000,"
                "  \"Rows Removed by Filter\": 3, \"Workers Launched\": 2}]}}]",
                &plan));
    CHECK_STR(details_text(arena, &plan, 0),
              S("Sort key: a.x, a.y DESC\n"
                "Sort: external merge, 2048 kB in Disk\n"
                "Cost: 0.00 to 0.00\n"
                "Planned: 1 row of 0 bytes\n"
                "Time: 6.00 ms in itself, 10.0 ms with its children\n"
                "Rows: 5 in 1 loop\n"
                "Temp blocks: 7 read, 9 written\n"
                "! 60% of the time is spent in this node itself.\n"
                "! The sort did not fit in work_mem: it used 2048 kB on disk.\n"));
    CHECK_STR(details_text(arena, &plan, 1),
              S("Strategy: Hashed\n"
                "Recheck cond: (r)\n"
                "Merge cond: (m)\n"
                "Join filter: (j)\n"
                "Sort: quicksort\n"
                "Group key: k\n"
                "Cost: 0.00 to 0.00\n"
                "Planned: 600 rows of 0 bytes\n"
                "Time: 3.00 ms in itself, 3.00 ms with its children\n"
                "Rows: 5 in 1 loop\n"
                "Removed by join filter: 3\n"
                "Removed by recheck: 4\n"
                "! 30% of the time is spent in this node itself.\n"
                "! 120 times fewer rows than planned (600 planned, 5 came, per loop): the "
                "table's statistics may be old, or the condition hard to estimate.\n"
                "! The hash did not fit in work_mem: it was split in 4 batches on disk.\n"));
    CHECK_STR(details_text(arena, &plan, 2), S("Relation: b\n"
                                               "Cost: 0.00 to 0.00\n"
                                               "Planned: 500 rows of 0 bytes\n"
                                               "Time: never executed\n"
                                               "Buffers: 0 hit, 0 read, 0 dirtied, 2 written\n"
                                               "Temp blocks: 0 read, 1 written\n"));
    // Rows and what the filter removed are over every loop.
    CHECK_STR(details_text(arena, &plan, 3),
              S("Relation: c\n"
                "Cost: 0.00 to 0.00\n"
                "Planned: 1 row of 0 bytes\n"
                "Time: 1.00 ms in itself, 1.00 ms with its children\n"
                "Rows: 2000 in 1000 loops\n"
                "Removed by filter: 3000\n"
                "Workers: 2\n"));
    arena_free(arena);
}

TEST(plan_node_details_edges) {
    Arena *arena = arena_new(KB(64));
    Plan plan;
    // A single row removed, a single block, over two loops; a sort on disk whose node also
    // says one hash batch is a sort, not a hash.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Sort\", \"Sort Space Type\": \"Disk\","
                " \"Sort Space Used\": 64, \"Hash Batches\": 1, \"Plan Rows\": 4,"
                " \"Actual Total Time\": 0.5, \"Actual Rows\": 2, \"Actual Loops\": 2,"
                " \"Rows Removed by Filter\": 1, \"Rows Removed by Join Filter\": 1,"
                " \"Rows Removed by Index Recheck\": 1, \"Shared Read Blocks\": 1,"
                " \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Plan Rows\": 30,"
                "  \"Actual Total Time\": 0.1, \"Actual Rows\": 30, \"Actual Loops\": 2,"
                "  \"Rows Removed by Filter\": 2000, \"Shared Dirtied Blocks\": 1}]}}]",
                &plan));
    CHECK_STR(details_text(arena, &plan, 0),
              S("Cost: 0.00 to 0.00\n"
                "Planned: 4 rows of 0 bytes\n"
                "Time: 0.80 ms in itself, 1.00 ms with its children\n"
                "Rows: 4 in 2 loops\n"
                "Removed by filter: 2\n"
                "Removed by join filter: 2\n"
                "Removed by recheck: 2\n"
                "Buffers: 0 hit, 1 read, 0 dirtied, 0 written\n"
                "! The sort did not fit in work_mem: it used 64 kB on disk.\n"));
    CHECK_STR(details_text(arena, &plan, 1),
              S("Relation: a\n"
                "Cost: 0.00 to 0.00\n"
                "Planned: 30 rows of 0 bytes\n"
                "Time: 0.20 ms in itself, 0.20 ms with its children\n"
                "Rows: 60 in 2 loops\n"
                "Removed by filter: 4000\n"
                "Buffers: 0 hit, 0 read, 1 dirtied, 0 written\n"
                "! The filter read 4060 rows to keep 60: an index on the filtered columns may "
                "help.\n"));
    arena_free(arena);
}

TEST(plan_compare_weighs_two_changed_scans_over_one_kept) {
    Arena *arena = arena_new(KB(64));
    Plan before, after;
    // c moved to the front and a and b are now read by index: pairing a and b, which changed,
    // says more than pairing c alone, which did not.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\"},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"c\"}]}}]",
                &before));
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"c\", \"Plans\": ["
                " {\"Node Type\": \"Index Scan\", \"Relation Name\": \"a\"},"
                " {\"Node Type\": \"Index Scan\", \"Relation Name\": \"b\"}]}}]",
                &after));
    PlanDiff d;
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 2);
    CHECK_EQ(d.changed, 2);
    CHECK_EQ(d.before_of[0], PLAN_NONE);
    CHECK_EQ(d.before_of[1], 0);
    CHECK_EQ(d.before_of[2], 1);
    // A scan through another index is named with what it was.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Index Scan\", \"Relation Name\": \"t\","
                " \"Index Name\": \"t_a\", \"Total Cost\": 4}}]",
                &before));
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Index Scan\", \"Relation Name\": \"t\","
                " \"Index Name\": \"t_b\", \"Total Cost\": 2}}]",
                &after));
    plan_compare(arena, &before, &after, &d);
    CHECK_STR(plan_text(arena, &after, &before, &d),
              S("plan estimated  cost 2.00  was cost 4.00 (-50%)"
                "  matched 1 changed 1 added 0 removed 0\n"
                "Index Scan using t_b on t  cost 2.00  rows 0"
                "  | was Index Scan using t_a on t, cost 4.00 (-50%)\n"));
    arena_free(arena);
}

TEST(plan_compare_pairs_a_scan_that_changed_kind) {
    Arena *arena = arena_new(KB(64));
    Plan before, after;
    CHECK(parse(arena, k_analyzed, &before));
    CHECK(parse(arena, k_estimated, &after));
    PlanDiff d;
    plan_compare(arena, &before, &after, &d);
    // Join, scan of orders (now by index), hash, scan of users: each with what it was.
    CHECK_EQ(d.matched, 4);
    CHECK_EQ(d.changed, 1);
    CHECK_EQ(d.added, 0);
    CHECK_EQ(d.removed, 0);
    for (u32 i = 0; i < 4; i++) {
        CHECK_EQ(d.before_of[i], i);
        CHECK_EQ(d.after_of[i], i);
    }
    arena_free(arena);
}

TEST(plan_compare_tells_new_nodes_from_gone_ones) {
    Arena *arena = arena_new(KB(64));
    Plan before, after;
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Sort\", \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\"}]}}]",
                &before));
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Limit\", \"Plans\": ["
                " {\"Node Type\": \"Index Only Scan\", \"Relation Name\": \"a\","
                "  \"Index Name\": \"a_x\"},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"b\"}]}}]",
                &after));
    PlanDiff d;
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 1);
    CHECK_EQ(d.changed, 1);
    CHECK_EQ(d.added, 2);
    CHECK_EQ(d.removed, 1);
    CHECK_EQ(d.before_of[0], PLAN_NONE); // Limit is new
    CHECK_EQ(d.before_of[1], 1);         // the scan of a
    CHECK_EQ(d.before_of[2], PLAN_NONE);
    CHECK_EQ(d.after_of[0], PLAN_NONE); // Sort is gone
    CHECK_EQ(d.after_of[1], 1);
    // The other way round, the same pairs.
    plan_compare(arena, &after, &before, &d);
    CHECK_EQ(d.matched, 1);
    CHECK_EQ(d.added, 1);
    CHECK_EQ(d.removed, 2);
    CHECK_EQ(d.after_of[1], 1);
    arena_free(arena);
}

TEST(plan_compare_prefers_the_same_node_and_keeps_the_order) {
    Arena *arena = arena_new(KB(64));
    Plan before, after;
    // Two scans of the same table under different aliases: each pairs with its own alias, and
    // a scan of another table with nothing. Nodes that read no table pair only by type.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Nested Loop\", \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"t\", \"Alias\": \"x\"},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"t\", \"Alias\": \"y\"}]}}]",
                &before));
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Merge Join\", \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"t\", \"Alias\": \"y\"},"
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"u\", \"Alias\": \"y\"},"
                " {\"Node Type\": \"Index Scan\", \"Relation Name\": \"t\", \"Alias\": \"x\","
                "  \"Index Name\": \"t_i\"}]}}]",
                &after));
    PlanDiff d;
    plan_compare(arena, &before, &after, &d);
    // x and y swapped places: pairs do not cross, and the exact pair (y) wins over the scan
    // that changed kind (x).
    CHECK_EQ(d.matched, 1);
    CHECK_EQ(d.changed, 0);
    CHECK_EQ(d.before_of[0], PLAN_NONE);
    CHECK_EQ(d.before_of[1], 2);
    CHECK_EQ(d.before_of[2], PLAN_NONE);
    CHECK_EQ(d.before_of[3], PLAN_NONE);
    CHECK_EQ(d.after_of[2], 1);
    CHECK_EQ(d.added, 3);
    CHECK_EQ(d.removed, 2);
    // The same scan through another index is a change; through a CTE or a function of another
    // name it is another node.
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Index Scan\", \"Relation Name\": \"t\","
                " \"Index Name\": \"t_a\"}}]",
                &before));
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Index Scan\", \"Relation Name\": \"t\","
                " \"Index Name\": \"t_b\"}}]",
                &after));
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 1);
    CHECK_EQ(d.changed, 1);
    CHECK(
        parse(arena, "[{\"Plan\": {\"Node Type\": \"CTE Scan\", \"CTE Name\": \"a\"}}]", &before));
    CHECK(parse(arena, "[{\"Plan\": {\"Node Type\": \"CTE Scan\", \"CTE Name\": \"b\"}}]", &after));
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 0);
    CHECK(parse(arena, "[{\"Plan\": {\"Node Type\": \"Function Scan\", \"Function Name\": \"f\"}}]",
                &before));
    CHECK(parse(arena, "[{\"Plan\": {\"Node Type\": \"Function Scan\", \"Function Name\": \"g\"}}]",
                &after));
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 0);
    // A CTE read another way is still that CTE.
    CHECK(parse(arena, "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"CTE Name\": \"a\"}}]", &after));
    CHECK(
        parse(arena, "[{\"Plan\": {\"Node Type\": \"CTE Scan\", \"CTE Name\": \"a\"}}]", &before));
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 1);
    CHECK_EQ(d.changed, 1);
    CHECK(parse(arena, "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Function Name\": \"f\"}}]",
                &after));
    CHECK(parse(arena, "[{\"Plan\": {\"Node Type\": \"Function Scan\", \"Function Name\": \"f\"}}]",
                &before));
    plan_compare(arena, &before, &after, &d);
    CHECK_EQ(d.matched, 1);
    arena_free(arena);
}

TEST(plan_compare_leaves_very_large_plans_alone) {
    Arena *arena = arena_new(MB(1));
    Plan big, small;
    // 1024 nodes against 1024 is the most that is lined up; one more node is too many.
    CHECK(plan_parse(arena, wide_plan(arena, 1023), &big, NULL));
    PlanDiff d;
    plan_compare(arena, &big, &big, &d);
    CHECK_EQ(d.matched, 1024);
    CHECK(plan_parse(arena, wide_plan(arena, 1024), &small, NULL));
    plan_compare(arena, &big, &small, &d);
    CHECK_EQ(d.matched, 0);
    CHECK_EQ(d.removed, 1024);
    CHECK_EQ(d.added, 1025);
    CHECK_EQ(d.before_of[0], PLAN_NONE);
    CHECK_EQ(d.after_of[1023], PLAN_NONE);
    arena_free(arena);
}

TEST(plan_text_prints_the_tree) {
    Arena *arena = arena_new(KB(64));
    Plan before, after;
    CHECK(parse(arena, k_analyzed, &before));
    CHECK_STR(plan_text(arena, &before, NULL, NULL),
              S("plan analyzed  execution 12.5 ms  planning 0.25 ms\n"
                "Hash Join  self 2.00 ms  total 12.0 ms  rows 100 (est 120)  loops 1\n"
                "  Seq Scan on orders o  self 8.00 ms  total 8.00 ms  rows 5000 (est 50)  loops 1"
                "  [slow]  [estimate under x100]  [filter]\n"
                "  Hash  self 0.50 ms  total 2.00 ms  rows 10 (est 10)  loops 1\n"
                "    Index Scan using users_pkey on users u  self 1.50 ms  total 1.50 ms"
                "  rows 10 (est 10)  loops 1\n"));
    CHECK(parse(arena, k_estimated, &after));
    PlanDiff d;
    plan_compare(arena, &before, &after, &d);
    CHECK_STR(plan_text(arena, &after, &before, &d),
              S("plan estimated  cost 80.00  was cost 250.00 (-68%)"
                "  matched 4 changed 1 added 0 removed 0\n"
                "Hash Left Join  cost 80.00  rows 120  | was cost 250.00 (-68%)\n"
                "  Index Scan using orders_total_idx on orders o  cost 40.00  rows 5000"
                "  | was Seq Scan on orders o, cost 200.00 (-80%)\n"
                "  Hash  cost 30.00  rows 10  | was cost 30.00 (same)\n"
                "    Index Scan using users_pkey on users u  cost 20.00  rows 10"
                "  | was cost 20.00 (same)\n"));
    // Without the diff, or without the plan it was made against, nothing is compared.
    CHECK_STR(plan_text(arena, &after, &before, NULL), plan_text(arena, &after, NULL, NULL));
    CHECK_STR(plan_text(arena, &after, NULL, &d), plan_text(arena, &after, NULL, NULL));
    arena_free(arena);
}

TEST(plan_text_compares_two_analyzed_plans) {
    Arena *arena = arena_new(KB(64));
    Plan before, after;
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Sort\", \"Sort Space Type\": \"Disk\","
                " \"Actual Total Time\": 480.0, \"Actual Rows\": 20000, \"Plan Rows\": 20000,"
                " \"Actual Loops\": 1, \"Plans\": ["
                " {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\", \"Plan Rows\": 20000,"
                "  \"Actual Total Time\": 400.0, \"Actual Rows\": 20000, \"Actual Loops\": 1}]},"
                " \"Execution Time\": 481.0}]",
                &before));
    CHECK(
        parse(arena,
              "[{\"Plan\": {\"Node Type\": \"Limit\", \"Actual Total Time\": 12.0,"
              " \"Actual Rows\": 10, \"Plan Rows\": 10, \"Actual Loops\": 1, \"Plans\": ["
              " {\"Node Type\": \"Index Scan\", \"Relation Name\": \"a\", \"Index Name\": \"a_x\","
              "  \"Plan Rows\": 10, \"Actual Total Time\": 11.0, \"Actual Rows\": 10,"
              "  \"Actual Loops\": 2},"
              " {\"Node Type\": \"Result\", \"Actual Loops\": 0}]},"
              " \"Planning Time\": 1.0, \"Execution Time\": 12.25}]",
              &after));
    PlanDiff d;
    plan_compare(arena, &before, &after, &d);
    CHECK_STR(plan_text(arena, &after, &before, &d),
              S("plan analyzed  execution 12.2 ms  planning 1.00 ms  was 481 ms (-97%)"
                "  matched 1 changed 1 added 2 removed 1\n"
                "Limit  self 0 ms  total 12.0 ms  rows 10 (est 10)  loops 1  | new\n"
                "  Index Scan using a_x on a  self 22.0 ms  total 22.0 ms  rows 20 (est 20)"
                "  loops 2  [slow]  | was Seq Scan on a, self 400 ms (-95%)\n"
                "  Result  never executed  | new\n"
                "gone: Sort\n"));
    CHECK_STR(plan_text(arena, &before, NULL, NULL),
              S("plan analyzed  execution 481 ms  planning 0 ms\n"
                "Sort  self 80.0 ms  total 480 ms  rows 20.0k (est 20.0k)  loops 1  [disk]\n"
                "  Seq Scan on a  self 400 ms  total 400 ms  rows 20.0k (est 20.0k)  loops 1"
                "  [slow]\n"));
    // An analyzed plan against an estimated one compares costs.
    Plan estimated;
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\","
                " \"Total Cost\": 50, \"Plan Rows\": 3}}]",
                &estimated));
    CHECK(parse(arena,
                "[{\"Plan\": {\"Node Type\": \"Seq Scan\", \"Relation Name\": \"a\","
                " \"Total Cost\": 100, \"Plan Rows\": 9, \"Actual Total Time\": 1.0,"
                " \"Actual Rows\": 1, \"Actual Loops\": 1}}]",
                &after));
    plan_compare(arena, &estimated, &after, &d);
    CHECK_STR(plan_text(arena, &after, &estimated, &d),
              S("plan analyzed  execution 1.00 ms  planning 0 ms  was cost 50.00 (+100%)"
                "  matched 1 changed 0 added 0 removed 0\n"
                "Seq Scan on a  self 1.00 ms  total 1.00 ms  rows 1 (est 9)  loops 1  [slow]"
                "  | was cost 50.00 (+100%)\n"));
    arena_free(arena);
}
