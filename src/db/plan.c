#include "db/plan.h"

#include "base/array.h"
#include "base/json.h"
#include "db/sql.h"

#include <math.h>
#include <string.h>

// --- the statement -----------------------------------------------------------------------

bool plan_explain_sql(Arena *arena, Str statement, bool analyze, bool rollback, Str *out,
                      const char **why) {
    // The server takes no NUL byte, and one would cut short what is built around the statement.
    if (memchr(statement.ptr, 0, statement.len)) {
        *why = "the statement holds a NUL byte";
        return false;
    }
    bool first = true, explain = false; // mutate: ignore (set at the first word, or none)
    i32 depth = 0;
    for (u32 at = 0;;) {
        SqlToken t = sql_token(SQL_POSTGRES, statement, at);
        if (t.kind == SQLT_END) break;
        if (t.kind == SQLT_UNTERMINATED) {
            *why = "a string or a comment is not closed";
            return false;
        }
        if (first && t.kind != SQLT_SPACE && t.kind != SQLT_COMMENT) {
            explain = sql_is_word(statement, t, "EXPLAIN");
            first = false;
        }
        // An open parenthesis would hold the ';' put after the statement, and what follows it.
        if (t.kind == SQLT_PUNCT && statement.ptr[t.start] == '(') depth++;
        if (t.kind == SQLT_PUNCT && statement.ptr[t.start] == ')' && --depth < 0) break;
        at = t.end;
    }
    if (depth != 0) {
        *why = "the parentheses do not match";
        return false;
    }
    // One statement, without its ';': a second one would run outside the EXPLAIN, and after a
    // COMMIT of its own outside the transaction that takes its changes back.
    SqlRange only;
    u32 count = sql_split(SQL_POSTGRES, statement, &only, 1);
    if (count != 1) {
        *why = count ? "more than one statement: explain them one at a time" : "no statement here";
        return false;
    }
    statement = str_sub(statement, only.start, only.end);
    if (explain) {
        *why = "the statement is already an EXPLAIN: run it as it is";
        return false;
    }
    const char *options = analyze ? "ANALYZE, BUFFERS, FORMAT JSON" : "FORMAT JSON";
    // The statement may end in a line comment: what follows starts on a line of its own.
    if (rollback)
        *out =
            str_fmt(arena, "BEGIN;\nEXPLAIN (%s) %.*s\n;\nROLLBACK", options, STR_ARG(statement));
    else
        *out = str_fmt(arena, "EXPLAIN (%s) %.*s", options, STR_ARG(statement));
    return true;
}

// --- reading -----------------------------------------------------------------------------

typedef struct Build {
    Arena *arena;
    Plan *plan;
    u32 next;
} Build;

// Nodes under `v`, itself included; stops counting past the limit.
static u32 count_nodes(const JsonValue *v, u32 limit) {
    u32 n = 1;
    const JsonValue *plans = json_get(v, "Plans");
    for (u32 i = 0; plans && plans->type == JSON_ARRAY && i < plans->item_count; i++) {
        if (n > limit) break;
        if (plans->items[i]->type != JSON_OBJECT) continue;
        // The limit only stops the count early: past it the plan is refused.
        n += count_nodes(plans->items[i], limit - n); // mutate: ignore (see above)
    }
    return n;
}

// A number that cannot be negative: a count, a time, a cost.
static f64 amount(const JsonValue *v, const char *key) {
    f64 n = json_num(json_get(v, key), 0);
    return n > 0 ? n : 0; // mutate: ignore (0 either way)
}

static Str text(const JsonValue *v, const char *key) {
    return json_str(json_get(v, key), S(""));
}

// An array of strings as "a, b"; a string as it is.
static Str joined(Arena *arena, const JsonValue *v, const char *key) {
    const JsonValue *a = json_get(v, key);
    if (!a || a->type != JSON_ARRAY) return json_str(a, S(""));
    Str out = S("");
    for (u32 i = 0; i < a->item_count; i++) {
        Str one = json_str(a->items[i], S(""));
        out = out.len ? str_fmt(arena, "%.*s, %.*s", STR_ARG(out), STR_ARG(one)) : one;
    }
    return out;
}

// `workers` is how many processes share the loops of this node: 1, or under a Gather the
// workers it launched and the leader.
static u32 fill(Build *b, const JsonValue *v, u32 parent, u32 depth, f64 workers, bool limited) {
    Plan *plan = b->plan;
    u32 at = b->next++;
    PlanNode *n = &plan->nodes[at];
    n->parent = parent;
    n->depth = depth;
    n->limited = limited;
    n->type = text(v, "Node Type");
    if (!n->type.len) n->type = S("?");
    n->relation = text(v, "Relation Name");
    n->schema = text(v, "Schema");
    n->alias = text(v, "Alias");
    n->index = text(v, "Index Name");
    n->join_type = text(v, "Join Type");
    n->strategy = text(v, "Strategy");
    n->relationship = text(v, "Parent Relationship");
    n->subplan = text(v, "Subplan Name");
    n->cte = text(v, "CTE Name");
    n->function = text(v, "Function Name");
    n->filter = text(v, "Filter");
    n->index_cond = text(v, "Index Cond");
    n->recheck_cond = text(v, "Recheck Cond");
    n->hash_cond = text(v, "Hash Cond");
    n->merge_cond = text(v, "Merge Cond");
    n->join_filter = text(v, "Join Filter");
    n->sort_key = joined(b->arena, v, "Sort Key");
    n->group_key = joined(b->arena, v, "Group Key");
    n->sort_method = text(v, "Sort Method");
    n->sort_space_type = text(v, "Sort Space Type");
    n->startup_cost = amount(v, "Startup Cost");
    n->total_cost = amount(v, "Total Cost");
    n->plan_rows = amount(v, "Plan Rows");
    n->plan_width = amount(v, "Plan Width");
    n->actual_startup_ms = amount(v, "Actual Startup Time");
    n->actual_total_ms = amount(v, "Actual Total Time");
    n->actual_rows = amount(v, "Actual Rows");
    n->loops = amount(v, "Actual Loops");
    n->removed_by_filter = amount(v, "Rows Removed by Filter");
    n->removed_by_join = amount(v, "Rows Removed by Join Filter");
    n->removed_by_recheck = amount(v, "Rows Removed by Index Recheck");
    n->sort_space_kb = amount(v, "Sort Space Used");
    n->hash_batches = amount(v, "Hash Batches");
    n->workers_launched = amount(v, "Workers Launched");
    n->shared_hit = amount(v, "Shared Hit Blocks");
    n->shared_read = amount(v, "Shared Read Blocks");
    n->shared_dirtied = amount(v, "Shared Dirtied Blocks");
    n->shared_written = amount(v, "Shared Written Blocks");
    n->temp_read = amount(v, "Temp Read Blocks");
    n->temp_written = amount(v, "Temp Written Blocks");
    if (json_get(v, "Actual Loops")) plan->analyzed = true;
    if (json_get(v, "Shared Hit Blocks")) plan->buffers = true;

    f64 below = n->workers_launched > 0 ? n->workers_launched + 1 : workers;
    f64 child_ms = 0, child_cost = 0;
    const JsonValue *plans = json_get(v, "Plans");
    for (u32 i = 0; plans && plans->type == JSON_ARRAY && i < plans->item_count; i++) {
        if (plans->items[i]->type != JSON_OBJECT) continue;
        u32 child =
            fill(b, plans->items[i], at, depth + 1, below, limited || str_eq(n->type, S("Limit")));
        child_ms += plan->nodes[child].time_ms;
        child_cost += plan->nodes[child].total_cost;
        n->child_count++;
    }
    n->end = b->next;

    n->executed = n->loops > 0;
    n->time_ms = n->actual_total_ms * n->loops / workers;
    n->rows = n->actual_rows * n->loops;
    // A parent's clock can read less than its children's: workers add up, and a subplan's
    // time is counted where it is used. A node never spends less than nothing.
    n->self_ms = MAX(n->time_ms - child_ms, 0);
    n->self_cost = MAX(n->total_cost - child_cost, 0);
    if (n->executed) {
        f64 planned = MAX(n->plan_rows, 1), came = MAX(n->actual_rows, 1);
        n->underestimated = came > planned;
        n->estimate_factor = n->underestimated ? came / planned : planned / came;
    }
    return at;
}

static bool ends_with_scan(Str type) {
    return str_ends_with(type, S("Scan"));
}

static void mark(Plan *plan) {
    const PlanNode *root = &plan->nodes[0];
    f64 whole = plan->analyzed ? root->time_ms : root->total_cost;
    for (u32 i = 0; i < plan->count; i++) {
        PlanNode *n = &plan->nodes[i];
        f64 own = plan->analyzed ? n->self_ms : n->self_cost;
        n->share = whole > 0 ? MIN(own / whole, 1) : 0;
        if (n->share > plan->nodes[plan->slowest].share) plan->slowest = i;
        if (plan->analyzed && n->share >= 0.25 && n->self_ms >= PLAN_SLOW_MS) n->flags |= PLAN_SLOW;
        if (n->estimate_factor >= 10 && (n->underestimated || !n->limited))
            n->flags |= PLAN_MISESTIMATE;
        f64 removed = n->removed_by_filter * n->loops;
        if (n->executed && ends_with_scan(n->type) && removed >= 1000 && removed >= 10 * n->rows)
            n->flags |= PLAN_FILTER;
        if (str_eq(n->sort_space_type, S("Disk")) || n->hash_batches > 1) n->flags |= PLAN_DISK;
    }
}

bool plan_parse(Arena *arena, Str json, Plan *out, Str *error) {
    memset(out, 0, sizeof *out);
    Str json_error = S("");
    const JsonValue *v = json_parse(arena, json, &json_error);
    if (!v) {
        if (error) *error = str_fmt(arena, "the plan is not JSON: %.*s", STR_ARG(json_error));
        return false;
    }
    // EXPLAIN writes an array holding one object; the object alone is taken too.
    if (v->type == JSON_ARRAY) v = json_at(v, 0);
    const JsonValue *root = json_get(v, "Plan");
    if (!root || root->type != JSON_OBJECT) {
        if (error) *error = str_dup(arena, S("the answer holds no \"Plan\""));
        return false;
    }
    u32 count = count_nodes(root, PLAN_MAX_NODES);
    if (count > PLAN_MAX_NODES) {
        if (error) *error = str_fmt(arena, "the plan has more than %d nodes", PLAN_MAX_NODES);
        return false;
    }
    out->nodes = arena_alloc_n(arena, PlanNode, count);
    out->count = count;
    Build b = {.arena = arena, .plan = out};
    fill(&b, root, PLAN_NONE, 0, 1, false);
    ASSERT(b.next == count);
    out->planning_ms = amount(v, "Planning Time");
    out->execution_ms =
        json_get(v, "Execution Time") ? amount(v, "Execution Time") : out->nodes[0].time_ms;
    out->total_cost = out->nodes[0].total_cost;
    mark(out);
    return true;
}

// --- text --------------------------------------------------------------------------------

Str plan_node_title(Arena *arena, const PlanNode *n) {
    ByteBuf b = {0};
#define PUT(s) array_append(&b, (s).ptr, (s).len)
    if (n->subplan.len) {
        PUT(n->subplan);
        PUT(S(": "));
    }
    // As the text format names joins: "Hash Left Join", and plain "Hash Join" when inner.
    Str join = S(" Join");
    if (n->join_type.len && !str_eq(n->join_type, S("Inner")) && str_ends_with(n->type, join)) {
        PUT(str_sub(n->type, 0, n->type.len - join.len));
        PUT(S(" "));
        PUT(n->join_type);
        PUT(join);
    } else {
        PUT(n->type);
    }
    if (n->index.len) {
        PUT(S(" using "));
        PUT(n->index);
    }
    Str on = n->relation.len ? n->relation : n->cte.len ? n->cte : n->function;
    if (on.len) {
        PUT(S(" on "));
        PUT(on);
        if (n->alias.len && !str_eq(n->alias, on)) {
            PUT(S(" "));
            PUT(n->alias);
        }
    }
#undef PUT
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b); // mutate: ignore (a leak, which the tests' sanitizers do not report here)
    return out;
}

Str plan_format_ms(Arena *arena, f64 ms) {
    if (!(ms > 0)) return str_dup(arena, S("0 ms"));
    if (ms >= 60000) return str_fmt(arena, "%.1f min", ms / 60000.0);
    if (ms >= 1000) return str_fmt(arena, "%.2f s", ms / 1000);
    if (ms >= 100) return str_fmt(arena, "%.0f ms", ms);
    if (ms >= 10) return str_fmt(arena, "%.1f ms", ms);
    return str_fmt(arena, "%.2f ms", ms);
}

Str plan_format_count(Arena *arena, f64 count) {
    if (!(count > 0)) return str_dup(arena, S("0")); // mutate: ignore (0 prints as "0" below)
    static const char k_units[] = {'k', 'M', 'G', 'T'};
    if (count < 10000) return str_fmt(arena, "%.0f", count);
    f64 scaled = count / 1000;
    u32 unit = 0;
    // 999.95 would print as "1000.0": it goes to the next unit.
    while (scaled >= 999.95 && unit + 1 < ARRAY_LEN(k_units)) {
        scaled /= 1000;
        unit++;
    }
    return str_fmt(arena, "%.1f%c", scaled, k_units[unit]);
}

Str plan_format_delta(Arena *arena, f64 before, f64 after) {
    if (!(before > 0)) return S("");
    f64 percent = round((after - before) / before * 100);
    if (percent == 0) return str_dup(arena, S("same"));
    if (percent > 99999) percent = 99999; // mutate: ignore (a cap: 99999 either way)
    // Only what takes nothing at all is 100% less.
    if (percent <= -100 && after > 0) percent = -99; // mutate: ignore (-99 stays -99)
    return str_fmt(arena, "%+.0f%%", percent);
}

// --- one node ----------------------------------------------------------------------------

typedef Array(PlanDetail) Details;

static void detail(Details *d, const char *label, Str value) {
    if (value.len) array_push(d, ((PlanDetail){str_from_cstr(label), value, false}));
}

static void finding(Details *d, Str sentence) {
    array_push(d, ((PlanDetail){S(""), sentence, true}));
}

u32 plan_node_details(Arena *arena, const Plan *plan, u32 node, PlanDetail **out) {
    *out = NULL;
    if (node >= plan->count) return 0;
    const PlanNode *n = &plan->nodes[node];
    Details d = {0};
#define COUNT(v) STR_ARG(plan_format_count(arena, (v)))
#define MS(v) STR_ARG(plan_format_ms(arena, (v)))
    detail(&d, "Relation",
           n->schema.len && n->relation.len
               ? str_fmt(arena, "%.*s.%.*s", STR_ARG(n->schema), STR_ARG(n->relation))
               : n->relation);
    detail(&d, "Index", n->index);
    detail(&d, "Join", n->join_type);
    detail(&d, "Strategy", n->strategy);
    detail(&d, "Role", n->relationship);
    detail(&d, "Index cond", n->index_cond);
    detail(&d, "Recheck cond", n->recheck_cond);
    detail(&d, "Filter", n->filter);
    detail(&d, "Hash cond", n->hash_cond);
    detail(&d, "Merge cond", n->merge_cond);
    detail(&d, "Join filter", n->join_filter);
    detail(&d, "Sort key", n->sort_key);
    if (n->sort_method.len && n->sort_space_type.len)
        detail(&d, "Sort",
               str_fmt(arena, "%.*s, %.0f kB in %.*s", STR_ARG(n->sort_method), n->sort_space_kb,
                       STR_ARG(n->sort_space_type)));
    else
        detail(&d, "Sort", n->sort_method);
    detail(&d, "Group key", n->group_key);
    detail(&d, "Cost", str_fmt(arena, "%.2f to %.2f", n->startup_cost, n->total_cost));
    detail(&d, "Planned",
           str_fmt(arena, "%.*s row%s of %.0f bytes", COUNT(n->plan_rows),
                   n->plan_rows == 1 ? "" : "s", n->plan_width));
    if (n->executed) {
        detail(&d, "Time",
               str_fmt(arena, "%.*s in itself, %.*s with its children", MS(n->self_ms),
                       MS(n->time_ms)));
        detail(&d, "Rows",
               str_fmt(arena, "%.*s in %.*s loop%s", COUNT(n->rows), COUNT(n->loops),
                       n->loops == 1 ? "" : "s"));
        if (n->removed_by_filter > 0)
            detail(&d, "Removed by filter",
                   plan_format_count(arena, n->removed_by_filter * n->loops));
        if (n->removed_by_join > 0)
            detail(&d, "Removed by join filter",
                   plan_format_count(arena, n->removed_by_join * n->loops));
        if (n->removed_by_recheck > 0)
            detail(&d, "Removed by recheck",
                   plan_format_count(arena, n->removed_by_recheck * n->loops));
    } else if (plan->analyzed) {
        detail(&d, "Time", str_dup(arena, S("never executed")));
    }
    if (n->shared_hit + n->shared_read + n->shared_dirtied + n->shared_written > 0)
        detail(&d, "Buffers",
               str_fmt(arena, "%.*s hit, %.*s read, %.*s dirtied, %.*s written",
                       COUNT(n->shared_hit), COUNT(n->shared_read), COUNT(n->shared_dirtied),
                       COUNT(n->shared_written)));
    if (n->temp_read + n->temp_written > 0)
        detail(
            &d, "Temp blocks",
            str_fmt(arena, "%.*s read, %.*s written", COUNT(n->temp_read), COUNT(n->temp_written)));
    if (n->workers_launched > 0)
        detail(&d, "Workers", plan_format_count(arena, n->workers_launched));

    if (n->flags & PLAN_SLOW)
        finding(&d,
                str_fmt(arena, "%.0f%% of the time is spent in this node itself.", n->share * 100));
    if (n->flags & PLAN_MISESTIMATE)
        finding(&d, str_fmt(arena,
                            "%.0f times %s rows than planned (%.*s planned, %.*s came, per "
                            "loop): the table's statistics may be old, or the condition hard "
                            "to estimate.",
                            MIN(n->estimate_factor, 1e9), n->underestimated ? "more" : "fewer",
                            COUNT(n->plan_rows), COUNT(n->actual_rows)));
    if (n->flags & PLAN_FILTER)
        finding(&d, str_fmt(arena,
                            "The filter read %.*s rows to keep %.*s: an index on the filtered "
                            "columns may help.",
                            COUNT(n->removed_by_filter * n->loops + n->rows), COUNT(n->rows)));
    if (n->flags & PLAN_DISK) {
        if (n->hash_batches > 1)
            finding(&d, str_fmt(arena,
                                "The hash did not fit in work_mem: it was split in %.0f "
                                "batches on disk.",
                                MIN(n->hash_batches, 1e9)));
        else
            finding(&d, str_fmt(arena, "The sort did not fit in work_mem: it used %.0f kB on disk.",
                                MIN(n->sort_space_kb, 1e12)));
    }
#undef COUNT
#undef MS
    // Never empty: every node has a cost.
    *out = arena_alloc_n(arena, PlanDetail, d.len);
    memcpy(*out, d.items, d.len * sizeof **out);
    u32 count = (u32)d.len;
    array_free(&d); // mutate: ignore (a leak, which the tests' sanitizers do not report here)
    return count;
}

// --- comparing ---------------------------------------------------------------------------

static bool same_place(const PlanNode *a, const PlanNode *b) {
    return str_eq(a->relation, b->relation) && str_eq(a->alias, b->alias) &&
           str_eq(a->cte, b->cte) && str_eq(a->function, b->function);
}

// How well two nodes pair: 0 not at all.
static u32 affinity(const PlanNode *a, const PlanNode *b) {
    if (!same_place(a, b)) return 0;
    if (str_eq(a->type, b->type) && str_eq(a->index, b->index)) return 3;
    // The same table read another way; nodes that read no table pair only by type.
    return a->relation.len || a->cte.len || a->function.len ? 2 : 0;
}

void plan_compare(Arena *arena, const Plan *before, const Plan *after, PlanDiff *out) {
    u32 n = before->count, m = after->count;
    memset(out, 0, sizeof *out);
    // A plan has at least one node.
    out->after_of = arena_alloc_n(arena, u32, n);
    out->before_of = arena_alloc_n(arena, u32, m);
    // One entry too many would be written inside the arena, where no test looks.
    for (u32 i = 0; i < n; i++) out->after_of[i] = PLAN_NONE;  // mutate: ignore (see above)
    for (u32 j = 0; j < m; j++) out->before_of[j] = PLAN_NONE; // mutate: ignore (see above)
    if ((u64)n * m <= PLAN_COMPARE_CELLS) {
        // The best pairing of the two preorders that keeps their order: best[i][j] is the
        // score of the nodes from i and from j on.
        ArenaMark scratch = scratch_begin(arena);
        u32 width = m + 1;
        u32 *best = arena_alloc_n(scratch.arena, u32, (usize)(n + 1) * width);
        for (u32 i = n; i-- > 0;)
            for (u32 j = m; j-- > 0;) {
                u32 skip = MAX(best[(usize)(i + 1) * width + j], best[(usize)i * width + j + 1]);
                u32 pair = affinity(&before->nodes[i], &after->nodes[j]);
                if (pair) pair += best[(usize)(i + 1) * width + j + 1];
                best[(usize)i * width + j] = MAX(skip, pair);
            }
        for (u32 i = 0, j = 0; i < n && j < m;) {
            u32 here = best[(usize)i * width + j];
            u32 pair = affinity(&before->nodes[i], &after->nodes[j]);
            if (pair && here == pair + best[(usize)(i + 1) * width + j + 1]) {
                out->after_of[i] = j;
                out->before_of[j] = i;
                out->matched++;
                if (pair < 3) out->changed++;
                i++;
                j++;
            } else if (here == best[(usize)(i + 1) * width + j]) {
                i++;
            } else {
                j++;
            }
        }
        scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing else)
    }
    out->removed = n - out->matched;
    out->added = m - out->matched;
}

// --- the plan as text --------------------------------------------------------------------

static void put(ByteBuf *b, Str s) {
    array_append(b, s.ptr, s.len);
}

static void put_flags(ByteBuf *b, Arena *arena, const PlanNode *n) {
    if (n->flags & PLAN_SLOW) put(b, S("  [slow]"));
    if (n->flags & PLAN_MISESTIMATE)
        put(b, str_fmt(arena, "  [estimate %s x%.0f]", n->underestimated ? "under" : "over",
                       MIN(n->estimate_factor, 1e9)));
    if (n->flags & PLAN_FILTER) put(b, S("  [filter]"));
    if (n->flags & PLAN_DISK) put(b, S("  [disk]"));
}

Str plan_text(Arena *arena, const Plan *plan, const Plan *before, const PlanDiff *diff) {
    ArenaMark scratch = scratch_begin(arena);
    Arena *tmp = scratch.arena;
    ByteBuf b = {0};
    if (plan->analyzed)
        put(&b, str_fmt(tmp, "plan analyzed  execution %.*s  planning %.*s",
                        STR_ARG(plan_format_ms(tmp, plan->execution_ms)),
                        STR_ARG(plan_format_ms(tmp, plan->planning_ms))));
    else
        put(&b, str_fmt(tmp, "plan estimated  cost %.2f", plan->total_cost));
    if (diff && before) {
        Str delta = plan->analyzed && before->analyzed
                        ? plan_format_delta(tmp, before->execution_ms, plan->execution_ms)
                        : plan_format_delta(tmp, before->total_cost, plan->total_cost);
        if (plan->analyzed && before->analyzed)
            put(&b, str_fmt(tmp, "  was %.*s (%.*s)",
                            STR_ARG(plan_format_ms(tmp, before->execution_ms)), STR_ARG(delta)));
        else
            put(&b, str_fmt(tmp, "  was cost %.2f (%.*s)", before->total_cost, STR_ARG(delta)));
        put(&b, str_fmt(tmp, "  matched %u changed %u added %u removed %u", diff->matched,
                        diff->changed, diff->added, diff->removed));
    }
    put(&b, S("\n"));
    for (u32 i = 0; i < plan->count; i++) {
        const PlanNode *n = &plan->nodes[i];
        for (u32 k = 0; k < n->depth; k++) put(&b, S("  "));
        put(&b, plan_node_title(tmp, n));
        if (plan->analyzed && n->executed)
            put(&b, str_fmt(tmp, "  self %.*s  total %.*s  rows %.*s (est %.*s)  loops %.0f",
                            STR_ARG(plan_format_ms(tmp, n->self_ms)),
                            STR_ARG(plan_format_ms(tmp, n->time_ms)),
                            STR_ARG(plan_format_count(tmp, n->rows)),
                            STR_ARG(plan_format_count(tmp, n->plan_rows * n->loops)), n->loops));
        else if (plan->analyzed)
            put(&b, S("  never executed"));
        else
            put(&b, str_fmt(tmp, "  cost %.2f  rows %.*s", n->total_cost,
                            STR_ARG(plan_format_count(tmp, n->plan_rows))));
        put_flags(&b, tmp, n);
        if (diff && before) {
            u32 was = diff->before_of[i];
            if (was == PLAN_NONE) {
                put(&b, S("  | new"));
            } else {
                const PlanNode *o = &before->nodes[was];
                put(&b, S("  | was "));
                if (!str_eq(o->type, n->type) || !str_eq(o->index, n->index)) {
                    put(&b, plan_node_title(tmp, o));
                    put(&b, S(", "));
                }
                if (plan->analyzed && before->analyzed)
                    put(&b,
                        str_fmt(tmp, "self %.*s (%.*s)", STR_ARG(plan_format_ms(tmp, o->self_ms)),
                                STR_ARG(plan_format_delta(tmp, o->self_ms, n->self_ms))));
                else
                    put(&b, str_fmt(tmp, "cost %.2f (%.*s)", o->total_cost,
                                    STR_ARG(plan_format_delta(tmp, o->total_cost, n->total_cost))));
            }
        }
        put(&b, S("\n"));
    }
    for (u32 i = 0; diff && before && i < before->count; i++) {
        if (diff->after_of[i] != PLAN_NONE) continue;
        put(&b, S("gone: "));
        put(&b, plan_node_title(tmp, &before->nodes[i]));
        put(&b, S("\n"));
    }
    Str out = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);       // mutate: ignore (a leak the tests' sanitizers do not report here)
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing else)
    return out;
}
