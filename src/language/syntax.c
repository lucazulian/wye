#include "language/internal.h"

#include "platform/os.h"
#include "telemetry/telemetry.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

// A tree for part of the text written in another language: a fenced code
// block in Markdown, the inline content of its paragraphs, a regular
// expression in JavaScript. A layer may cover several ranges (a "combined"
// injection) and may itself contain layers.
typedef struct Layer {
    const Language *lang;
    TSTree *tree;
    u32 start, end; // from the first range's start to the last one's end
    TSRange *ranges;
    u32 range_count;
    u32 depth;  // 1 for a layer injected into the document itself
    bool dirty; // an edit touched it since it was parsed
} Layer;

// tree-sitter's allocations, counted by what malloc gave each block. A block it freed that was
// not counted (allocated before the counting began, or freed by a caller with free) would make
// the sum fall short; it is clamped at 0 when read.
static _Atomic i64 g_ts_bytes;

static void *ts_count_malloc(size_t n) {
    void *p = malloc(n);
    atomic_fetch_add_explicit(&g_ts_bytes, (i64)os_alloc_size(p), memory_order_relaxed);
    return p;
}

static void *ts_count_calloc(size_t n, size_t size) {
    void *p = calloc(n, size);
    atomic_fetch_add_explicit(&g_ts_bytes, (i64)os_alloc_size(p), memory_order_relaxed);
    return p;
}

static void *ts_count_realloc(void *old, size_t n) {
    i64 was = (i64)os_alloc_size(old);
    void *p = realloc(old, n);
    // A failed realloc leaves the old block where it was.
    if (p || !n) // mutate: ignore (malloc does not fail in a test)
        atomic_fetch_add_explicit(&g_ts_bytes, (i64)os_alloc_size(p) - was, memory_order_relaxed);
    return p;
}

static void ts_count_free(void *p) {
    atomic_fetch_sub_explicit(&g_ts_bytes, (i64)os_alloc_size(p), memory_order_relaxed);
    free(p); // mutate: ignore (a leak: the sanitizers' leak check finds it)
}

void syntax_count_memory(void) {
    ts_set_allocator(ts_count_malloc, ts_count_calloc, ts_count_realloc, ts_count_free);
}

u64 syntax_memory(void) {
    i64 n = atomic_load_explicit(&g_ts_bytes, memory_order_relaxed);
    return n > 0 ? (u64)n : 0; // mutate: ignore (the clamp: n is not below 0 in a test)
}

typedef Array(Layer) Layers;

typedef struct Parsed {
    TSTree *root;
    Layers layers;    // sorted by start, then depth
    u32 layer_parses; // layers that had to be parsed rather than reused
    // The names the text defines, from the root language's locals query, as "KIND\x1fNAME"
    // (allocated), sorted: what (#defined? @x "KIND") looks names up in.
    Str *defined;
    u32 defined_count;
} Parsed;

// Shared by a Syntax and its background job, so the job's result can tell
// whether the Syntax it was computed for still exists.
typedef struct Alive {
    atomic_int refs;
    atomic_bool dead;
} Alive;

// The colors of the place being typed in, while the tree of the whole text is
// still being made.
typedef struct Spot {
    Parsed parsed;
    u32 start, end;
} Spot;

struct Syntax {
    Buffer *buf;
    const LanguageRegistry *reg;
    const Language *lang;
    ThreadPool *pool;
    Parsed cur;
    usize edits_applied; // entries of the buffer's edit log the trees were shifted by
    usize parsed_edits;  // entries the trees were actually parsed with
    bool has_tree;
    bool job_running;
    u64 estimate_ns; // how long a reparse has been taking lately
    u64 layer_parses;
    u64 generation;
    Alive *alive;
    TSQueryCursor *cursor; // main thread only
    Array(Spot) spots;
    usize spot_edits; // the text they are for
    bool spots_whole; // every edit the tree does not know is in one
};

#define MAX_LAYERS 6000
#define MAX_DEPTH 3
#define NODE_TEXT_MAX 512
#define MAX_DEFINED 5000
// A keystroke's reparse runs on the main thread when recent reparses have been
// quick, so the frame that shows the character already has the right colors.
// It is cut off at the budget and handed to the background, and while
// reparses are slow (a half-typed statement makes the parser recover from
// errors) they go straight to the background, so no frame pays for a failed
// attempt.
#define INLINE_BUDGET_NS 3600000ull
#define INLINE_WHEN_UNDER_NS 3200000ull

// --- reading text -------------------------------------------------------------

static const char *read_rope(void *payload, uint32_t byte, TSPoint position, uint32_t *bytes) {
    UNUSED(position);
    Str chunk = rope_chunk_at(payload, byte);
    *bytes = (uint32_t)chunk.len;
    return chunk.ptr;
}

static Str range_text(const Rope *rope, u32 start, u32 end, char *buf) {
    u32 len = rope_len(rope);
    end = MIN(end, len);
    start = MIN(start, end);
    if (end - start > NODE_TEXT_MAX) end = start + NODE_TEXT_MAX;
    u32 n = rope_read(rope, start, end, buf);
    return (Str){buf, n};
}

static Str node_text(const Rope *rope, TSNode node, char *buf) {
    return range_text(rope, ts_node_start_byte(node), ts_node_end_byte(node), buf);
}

// A capture's text, moved at both ends by the pattern's (#offset! ...) when it names it.
static Str capture_text(const Rope *rope, const PatternInfo *info, u32 capture, TSNode node,
                        char *buf) {
    i64 start = ts_node_start_byte(node), end = ts_node_end_byte(node);
    if (info->offset_capture == capture) {
        i64 a = start + info->offset_start, b = end + info->offset_end;
        // Only ever narrower or wider within reason, and never inside out.
        start = CLAMP(a, 0, end);
        end = MAX(b, start);
    }
    return range_text(rope, (u32)start, (u32)MIN(end, (i64)UINT32_MAX), buf);
}

// --- predicates ---------------------------------------------------------------

static bool capture_node(const TSQueryMatch *m, u32 capture, TSNode *node) {
    for (u16 i = 0; i < m->capture_count; i++) {
        if (m->captures[i].index == capture) {
            *node = m->captures[i].node;
            return true;
        }
    }
    return false;
}

static int key_cmp(const void *a, const void *b) {
    return str_cmp(*(const Str *)a, *(const Str *)b);
}

static Str defined_key(Str kind, Str name) {
    char *key = malloc(kind.len + name.len + 1);
    ASSERT(key);
    memcpy(key, kind.ptr, kind.len);
    key[kind.len] = '\x1f';
    memcpy(key + kind.len + 1, name.ptr, name.len);
    return (Str){key, kind.len + 1 + name.len};
}

// Whether the text defines `name` as a `kind`.
static bool is_defined(const Parsed *defs, Str kind, Str name) {
    if (!defs || !defs->defined_count) return false;
    Str key = defined_key(kind, name);
    bool found = bsearch(&key, defs->defined, defs->defined_count, sizeof(Str), key_cmp);
    free((char *)key.ptr); // mutate: ignore (a leak: the sanitizers' leak check finds it)
    return found;
}

// With defs NULL, (#defined? ...) never holds.
static bool match_passes(const Query *query, const TSQueryMatch *m, const Rope *rope,
                         const Parsed *defs) {
    const PatternInfo *info = &query->patterns[m->pattern_index];
    for (u32 i = 0; i < info->pred_count; i++) {
        const Pred *p = &info->preds[i];
        TSNode node;
        if (!capture_node(m, p->capture, &node)) continue;
        char buf[NODE_TEXT_MAX], buf2[NODE_TEXT_MAX];
        Str text = node_text(rope, node, buf);
        bool result = false;
        switch (p->kind) {
        case PRED_EQ:
        case PRED_NOT_EQ:
            if (p->with_capture) {
                TSNode other;
                result =
                    capture_node(m, p->other, &other) && str_eq(text, node_text(rope, other, buf2));
            } else {
                result = p->string_count > 0 && str_eq(text, p->strings[0]);
            }
            if (p->kind == PRED_NOT_EQ) result = !result;
            break;
        case PRED_MATCH:
        case PRED_NOT_MATCH: {
            RegexMatch rm;
            result = regex_search(p->regex, text, 0, &rm, 1);
            if (p->kind == PRED_NOT_MATCH) result = !result;
            break;
        }
        case PRED_ANY_OF:
        case PRED_NOT_ANY_OF:
            for (u32 k = 0; k < p->string_count; k++) result |= str_eq(text, p->strings[k]);
            if (p->kind == PRED_NOT_ANY_OF) result = !result;
            break;
        case PRED_DEFINED:
        case PRED_NOT_DEFINED:
            // mutate: ignore (language.c takes #defined? with exactly one string)
            result = p->string_count > 0 && is_defined(defs, p->strings[0], text);
            if (p->kind == PRED_NOT_DEFINED) result = !result;
            break; // mutate: ignore (the last case: falling out of it is the same)
        }
        if (!result) return false;
    }
    return true;
}

// --- parsing ------------------------------------------------------------------

static void parsed_free(Parsed *p) {
    if (p->root) ts_tree_delete(p->root);
    // mutate: ignore (a leak: the sanitizers' leak check finds it)
    for (u32 i = 0; i < p->defined_count; i++) free((char *)p->defined[i].ptr);
    free(p->defined); // mutate: ignore (a leak: the sanitizers' leak check finds it)
    for (usize i = 0; i < p->layers.len; i++) {
        ts_tree_delete(p->layers.items[i].tree);
        free(p->layers.items[i].ranges);
    }
    array_free(&p->layers);
    *p = (Parsed){0};
}

// A private copy for a background job: trees are reference counted inside
// tree-sitter, so this is cheap. The defined names are left out: the job only
// reuses the trees, and collects the names of its own parse.
static void parsed_copy(Parsed *dst, const Parsed *src) {
    *dst = (Parsed){0};
    dst->root = src->root ? ts_tree_copy(src->root) : NULL;
    for (usize i = 0; i < src->layers.len; i++) {
        Layer l = src->layers.items[i];
        l.tree = ts_tree_copy(l.tree);
        TSRange *ranges = malloc(l.range_count * sizeof(TSRange));
        ASSERT(ranges);
        memcpy(ranges, l.ranges, l.range_count * sizeof(TSRange));
        l.ranges = ranges;
        array_push(&dst->layers, l);
    }
}

static int layer_cmp(const void *a_, const void *b_) {
    const Layer *a = a_, *b = b_;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    return a->depth < b->depth ? -1 : a->depth > b->depth;
}

static int range_cmp(const void *a, const void *b) {
    u32 x = ((const TSRange *)a)->start_byte, y = ((const TSRange *)b)->start_byte;
    return x < y ? -1 : x > y;
}

// Names used in Markdown code fences that differ from the language's name.
static const Language *resolve_injected(const LanguageRegistry *reg, Str name) {
    char lower[40];
    usize n = MIN(name.len, sizeof lower - 1);
    for (usize i = 0; i < n; i++) {
        char c = name.ptr[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    Str key = {lower, n};
    const Language *lang = registry_find(reg, key);
    if (!lang) {
        // "py", "h", "md": try the name as a file extension.
        char path[48];
        int len = snprintf(path, sizeof path, "x.%.*s", STR_ARG(key));
        lang = registry_for_path(reg, (Str){path, (usize)len});
    }
    return lang && lang->ts ? lang : NULL;
}

static bool past_deadline(TSParseState *state) {
    u64 deadline = *(const u64 *)state->payload;
    return deadline != 0 && os_now_ns() > deadline;
}

typedef struct ParseCtx {
    const LanguageRegistry *reg;
    const Rope *rope;
    const Parsed *old; // may be NULL
    TSParser *parser;
    u64 deadline;
    bool timed_out;
    Parsed *out;
} ParseCtx;

// An injection found by a query, before it is parsed.
typedef struct Candidate {
    const Language *lang;
    u32 pattern; // for combined injections: which pattern gathered it
    bool combined;
    Array(TSRange) ranges;
} Candidate;

// The layer of the previous parse that covered the same place, if any.
static const Layer *find_old_layer(const Parsed *old, const Language *lang, u32 start, u32 depth) {
    if (!old) return NULL;
    usize lo = 0, hi = old->layers.len;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        if (old->layers.items[mid].start < start)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (usize i = lo; i < old->layers.len && old->layers.items[i].start == start; i++) {
        const Layer *l = &old->layers.items[i];
        if (l->lang == lang && l->depth == depth) return l;
    }
    return NULL;
}

static void find_injections(ParseCtx *ctx, const Language *lang, const TSTree *tree, u32 start,
                            u32 end, u32 depth);

// Turns a candidate into a layer: reused as is when nothing touched it,
// reparsed from its old tree when something did, parsed fresh otherwise.
static void add_layer(ParseCtx *ctx, Candidate *c, u32 depth) {
    if (c->ranges.len == 0 || ctx->out->layers.len >= MAX_LAYERS || ctx->timed_out) {
        array_free(&c->ranges);
        return;
    }
    qsort(c->ranges.items, c->ranges.len, sizeof(TSRange), range_cmp);
    Layer layer = {.lang = c->lang, .depth = depth};
    layer.start = c->ranges.items[0].start_byte;
    layer.end = array_last(&c->ranges).end_byte;
    layer.range_count = (u32)c->ranges.len;
    layer.ranges = c->ranges.items; // ownership moves to the layer
    memset(&c->ranges, 0, sizeof c->ranges);

    const Layer *old = find_old_layer(ctx->old, layer.lang, layer.start, depth);
    bool same_extent = old && old->end == layer.end && old->range_count == layer.range_count;
    for (u32 i = 0; same_extent && i < layer.range_count; i++)
        same_extent = old->ranges[i].start_byte == layer.ranges[i].start_byte &&
                      old->ranges[i].end_byte == layer.ranges[i].end_byte;
    if (old && !old->dirty && same_extent) {
        layer.tree = ts_tree_copy(old->tree);
    } else {
        TSInput input = {(void *)ctx->rope, read_rope, TSInputEncodingUTF8, NULL};
        TSParseOptions options = {&ctx->deadline, past_deadline};
        if (ts_parser_set_language(ctx->parser, layer.lang->ts) &&
            ts_parser_set_included_ranges(ctx->parser, layer.ranges, layer.range_count)) {
            ts_parser_reset(ctx->parser);
            layer.tree =
                ts_parser_parse_with_options(ctx->parser, old ? old->tree : NULL, input, options);
        }
        if (!layer.tree) {
            if (ctx->deadline && os_now_ns() > ctx->deadline) ctx->timed_out = true;
            free(layer.ranges);
            return;
        }
        ctx->out->layer_parses++;
    }
    array_push(&ctx->out->layers, layer);
    // The layer may hold injections of its own. (layer is a copy: the array
    // may move while children are added, the tree does not.)
    if (depth < MAX_DEPTH)
        find_injections(ctx, layer.lang, layer.tree, layer.start, layer.end, depth + 1);
}

static void find_injections(ParseCtx *ctx, const Language *lang, const TSTree *tree, u32 start,
                            u32 end, u32 depth) {
    const Query *query = &lang->injections;
    if (!query->q || ctx->timed_out) return;
    TSQueryCursor *cursor = ts_query_cursor_new();
    ts_query_cursor_set_byte_range(cursor, start, end);
    ts_query_cursor_exec(cursor, query->q, ts_tree_root_node(tree));
    Array(Candidate) combined = {0};
    TSQueryMatch m;
    while (ts_query_cursor_next_match(cursor, &m)) {
        if (ctx->deadline && os_now_ns() > ctx->deadline) {
            ctx->timed_out = true;
            break;
        }
        if (!match_passes(query, &m, ctx->rope, NULL)) continue;
        const PatternInfo *info = &query->patterns[m.pattern_index];
        Str name = info->injection_language;
        char buf[NODE_TEXT_MAX];
        TSNode name_node;
        if (!name.len && capture_node(&m, query->cap_language, &name_node))
            name = str_trim(node_text(ctx->rope, name_node, buf));
        const Language *inner = name.len ? resolve_injected(ctx->reg, name) : NULL;
        if (!inner) continue;
        for (u16 i = 0; i < m.capture_count; i++) {
            if (m.captures[i].index != query->cap_content) continue;
            TSNode n = m.captures[i].node;
            TSRange range = {ts_node_start_point(n), ts_node_end_point(n), ts_node_start_byte(n),
                             ts_node_end_byte(n)};
            if (range.end_byte <= range.start_byte) continue;
            if (!info->injection_combined) {
                Candidate one = {.lang = inner};
                array_push(&one.ranges, range);
                add_layer(ctx, &one, depth);
                continue;
            }
            // Combined: every match of this pattern goes into one tree.
            Candidate *target = NULL;
            for (usize k = 0; k < combined.len; k++)
                if (combined.items[k].pattern == m.pattern_index && combined.items[k].lang == inner)
                    target = &combined.items[k];
            if (!target) {
                Candidate fresh = {.lang = inner, .pattern = m.pattern_index, .combined = true};
                array_push(&combined, fresh);
                target = &array_last(&combined);
            }
            array_push(&target->ranges, range);
        }
    }
    ts_query_cursor_delete(cursor);
    for (usize k = 0; k < combined.len; k++) add_layer(ctx, &combined.items[k], depth);
    array_free(&combined);
}

// Collects the names the tree defines, by the @definition.KIND captures of the language's
// locals query. Thread-safe like parse_all: its own cursor, the rope snapshot.
static void collect_defined(const Language *lang, const TSTree *tree, const Rope *rope,
                            Parsed *out) {
    const Query *query = &lang->locals;
    if (!query->q || !tree) return;
    TSQueryCursor *cursor = ts_query_cursor_new();
    ts_query_cursor_exec(cursor, query->q, ts_tree_root_node(tree));
    Array(Str) keys = {0};
    TSQueryMatch m;
    while (keys.len < MAX_DEFINED && ts_query_cursor_next_match(cursor, &m)) {
        if (!match_passes(query, &m, rope, NULL)) continue;
        for (u16 i = 0; i < m.capture_count; i++) {
            u32 len;
            const char *n = ts_query_capture_name_for_id(query->q, m.captures[i].index, &len);
            Str capture = {n, len};
            if (!str_starts_with(capture, S("definition."))) continue;
            char buf[NODE_TEXT_MAX];
            Str name = node_text(rope, m.captures[i].node, buf);
            if (!name.len) continue;
            array_push(&keys, defined_key(str_sub(capture, 11, capture.len), name));
        }
    }
    ts_query_cursor_delete(cursor); // mutate: ignore (a leak: the sanitizers' leak check finds it)
    if (keys.len) qsort(keys.items, keys.len, sizeof(Str), key_cmp);
    out->defined = keys.items;
    out->defined_count = (u32)keys.len;
}

// Parses the text, then every injected range. Thread-safe: it only reads the
// rope snapshot, the old trees and the (immutable) languages. With a deadline
// (0 for none) it gives up when time runs out and returns false with *out empty.
static bool parse_all(const LanguageRegistry *reg, const Language *lang, const Rope *rope,
                      const Parsed *old, u64 deadline, Parsed *out) {
    *out = (Parsed){0};
    ParseCtx ctx = {.reg = reg, .rope = rope, .old = old, .deadline = deadline, .out = out};
    ctx.parser = ts_parser_new();
    TSInput input = {(void *)rope, read_rope, TSInputEncodingUTF8, NULL};
    TSParseOptions options = {&ctx.deadline, past_deadline};
    if (ts_parser_set_language(ctx.parser, lang->ts)) {
        out->root =
            ts_parser_parse_with_options(ctx.parser, old ? old->root : NULL, input, options);
        if (!out->root && deadline) ctx.timed_out = true;
        if (out->root) find_injections(&ctx, lang, out->root, 0, UINT32_MAX, 1);
        if (out->root) collect_defined(lang, out->root, rope, out);
        if (out->layers.len) qsort(out->layers.items, out->layers.len, sizeof(Layer), layer_cmp);
    }
    ts_parser_delete(ctx.parser);
    if (ctx.timed_out) parsed_free(out);
    return !ctx.timed_out;
}

static u32 shift_offset(u32 offset, const TextEdit *e) {
    if (offset <= e->start) return offset;
    if (offset >= e->start + e->old_len) return offset - e->old_len + e->new_len;
    return e->start + MIN(offset - e->start, e->new_len);
}

// Tells the trees about an edit, so node positions follow the text until the
// next parse and unchanged parts can be reused by it.
static void apply_edit(Parsed *p, const TextEdit *e) {
    TSInputEdit edit;
    edit.start_byte = e->start;
    edit.old_end_byte = e->start + e->old_len;
    edit.new_end_byte = e->start + e->new_len;
    edit.start_point = (TSPoint){e->row, e->col};
    edit.old_end_point = e->old_lines ? (TSPoint){e->row + e->old_lines, e->old_tail}
                                      : (TSPoint){e->row, e->col + e->old_len};
    edit.new_end_point = e->new_lines ? (TSPoint){e->row + e->new_lines, e->new_tail}
                                      : (TSPoint){e->row, e->col + e->new_len};
    if (p->root) ts_tree_edit(p->root, &edit);
    for (usize i = 0; i < p->layers.len; i++) {
        Layer *l = &p->layers.items[i];
        // An edit at either edge counts: it may extend the layer.
        if (e->start <= l->end && e->start + e->old_len >= l->start) l->dirty = true;
        ts_tree_edit(l->tree, &edit);
        l->start = shift_offset(l->start, e);
        l->end = shift_offset(l->end, e);
        for (u32 r = 0; r < l->range_count; r++) {
            l->ranges[r].start_byte = shift_offset(l->ranges[r].start_byte, e);
            l->ranges[r].end_byte = shift_offset(l->ranges[r].end_byte, e);
        }
    }
}

static void apply_log(Syntax *syn, Parsed *p, usize from) {
    usize count;
    const TextEdit *edits = buf_text_edits(syn->buf, from, &count);
    for (usize i = 0; i < count; i++) apply_edit(p, &edits[i]);
}

typedef struct ParseJob {
    Syntax *syn;
    Alive *alive;
    const LanguageRegistry *reg;
    const Language *lang;
    ThreadPool *pool;
    Rope rope;
    Parsed old;
    bool had_old;
    usize edit_index;
    Parsed result;
    u64 duration_ns;
} ParseJob;

static void alive_release(Alive *a) {
    if (atomic_fetch_sub(&a->refs, 1) == 1) free(a);
}

static void note_duration(Syntax *syn, u64 ns) {
    syn->estimate_ns = syn->estimate_ns ? (syn->estimate_ns + ns) / 2 : ns;
}

// Main thread: install the tree the job produced.
static void job_done(void *arg) {
    ParseJob *job = arg;
    bool dead = atomic_load(&job->alive->dead);
    Syntax *syn = job->syn;
    if (!dead) {
        syn->job_running = false;
        if (job->had_old) note_duration(syn, job->duration_ns);
    }
    // A direct parse may have overtaken this one.
    if (dead || !job->result.root || (syn->has_tree && job->edit_index < syn->parsed_edits)) {
        parsed_free(&job->result);
    } else {
        // Edits made while the job ran: shift the new tree by them. The next
        // syntax_update reparses for them.
        apply_log(syn, &job->result, job->edit_index);
        parsed_free(&syn->cur);
        syn->cur = job->result;
        syn->layer_parses += job->result.layer_parses;
        syn->has_tree = true;
        syn->parsed_edits = job->edit_index;
        syn->edits_applied = buf_text_edit_count(syn->buf);
        syn->generation++;
    }
    rope_free(&job->rope);
    parsed_free(&job->old);
    alive_release(job->alive);
    free(job);
}

static void job_work(void *arg) {
    ParseJob *job = arg;
    u64 start = os_now_ns();
    if (!atomic_load(&job->alive->dead))
        parse_all(job->reg, job->lang, &job->rope, job->had_old ? &job->old : NULL, 0,
                  &job->result);
    job->duration_ns = os_now_ns() - start;
    if (tel_metrics_on() && job->lang) {
        char name[TEL_NAME_MAX];
        Str lang = language_name(job->lang);
        snprintf(name, sizeof name, "parse %.*s", (int)MIN(lang.len, 40), lang.ptr);
        tel_record_ms(TEL_SYNTAX, name, (f64)job->duration_ns / 1e6);
    }
    pool_post_main(job->pool, job_done, job);
}

static void start_job(Syntax *syn) {
    ParseJob *job = calloc(1, sizeof *job);
    ASSERT(job);
    job->syn = syn;
    job->alive = syn->alive;
    atomic_fetch_add(&syn->alive->refs, 1);
    job->reg = syn->reg;
    job->lang = syn->lang;
    job->pool = syn->pool;
    // Snapshots: the job never sees the live buffer or the live trees.
    job->rope = rope_clone(buf_text(syn->buf));
    job->had_old = syn->has_tree;
    if (syn->has_tree) parsed_copy(&job->old, &syn->cur);
    job->edit_index = buf_text_edit_count(syn->buf);
    syn->job_running = true;
    pool_submit_named(syn->pool, "Syntax", job_work, job);
}

static void install(Syntax *syn, Parsed *fresh, usize edit_index) {
    parsed_free(&syn->cur);
    syn->cur = *fresh;
    syn->layer_parses += fresh->layer_parses;
    syn->has_tree = fresh->root != NULL;
    syn->parsed_edits = edit_index;
    syn->generation++;
}

// Brings the tree up to date with the text: on the spot when reparses have
// been quick lately, in the background otherwise. The first parse of a file
// always goes to the background.
static void reparse(Syntax *syn) {
    usize n = buf_text_edit_count(syn->buf);
    if (syn->has_tree && syn->estimate_ns < INLINE_WHEN_UNDER_NS) {
        Parsed fresh;
        u64 start = os_now_ns();
        if (parse_all(syn->reg, syn->lang, buf_text(syn->buf), &syn->cur, start + INLINE_BUDGET_NS,
                      &fresh) &&
            fresh.root) {
            note_duration(syn, os_now_ns() - start);
            install(syn, &fresh, n);
            return;
        }
        // Too slow for a frame: stay in the background until jobs report
        // quick reparses again.
        syn->estimate_ns = 2 * INLINE_BUDGET_NS;
    }
    start_job(syn);
}

// --- spots --------------------------------------------------------------------
//
// Reparsing a very large file takes longer than a frame, so it happens in the
// background. The place where the text changed is parsed at once, on its own:
// the nodes around the edit, and for each large node that holds them only its
// beginning and its end ("namespace x {" and "}", "[" and "]"). What lies
// between is left out with tree-sitter's included ranges, so a piece of a few
// kilobytes is read in the context it has in the file.

#define SPOT_BUDGET_NS 2000000ull
#define SPOT_NODE KB(6)  // larger nodes are opened rather than taken whole
#define SPOT_LEAF KB(32) // unless there is nothing in them to open
#define SPOT_EDGE KB(1)  // of a large node's beginning or end
#define SPOT_AROUND 600  // at least this much before and after the edit
#define SPOT_MAX KB(64)  // of everything together
#define MAX_SPOTS 16

typedef struct Span {
    u32 start, end;
} Span;
typedef Array(Span) Spans;

static u32 node_size(TSNode n) {
    return ts_node_end_byte(n) - ts_node_start_byte(n);
}

static bool is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Takes in the white space around a span, up to a line break on each side:
// words must not run together across a gap, and indentation must be seen.
static void add_span(Spans *spans, const Rope *rope, u32 start, u32 end) {
    u32 len = rope_len(rope);
    end = MIN(end, len);
    if (end <= start) return;
    char buf[256];
    u32 from = start > sizeof buf ? start - (u32)sizeof buf : 0;
    u32 n = rope_read(rope, from, start, buf);
    while (n > 0 && is_blank(buf[n - 1])) {
        start--;
        if (buf[--n] == '\n') break;
    }
    n = rope_read(rope, end, MIN(len, end + (u32)sizeof buf), buf);
    for (u32 i = 0; i < n && is_blank(buf[i]); i++) {
        end++;
        if (buf[i] == '\n') break;
    }
    Span s = {start, end};
    array_push(spans, s);
}

static int span_cmp(const void *a, const void *b) {
    u32 x = ((const Span *)a)->start, y = ((const Span *)b)->start;
    return x < y ? -1 : x > y;
}

// The beginning and the end of a node, when [start, end) is all that is
// wanted of its inside.
static void add_edges(Spans *spans, const Rope *rope, TSNode node, u32 start, u32 end) {
    u32 a = ts_node_start_byte(node), b = ts_node_end_byte(node);
    u32 count = ts_node_child_count(node);
    if (start > a && start - a <= SPOT_EDGE) {
        add_span(spans, rope, a, start);
    } else if (start > a && count) {
        // What is on its first line: "#ifndef NAME", "class A {".
        u32 row = ts_node_start_point(node).row, upto = a;
        for (u32 i = 0; i < count && i < 16; i++) {
            TSNode c = ts_node_child(node, i);
            if (i && (ts_node_start_point(c).row != row || ts_node_end_byte(c) - a > SPOT_EDGE))
                break;
            if (node_size(c) <= SPOT_EDGE) upto = ts_node_end_byte(c);
        }
        add_span(spans, rope, a, MIN(upto, start));
    }
    if (b > end && b - end <= SPOT_EDGE) {
        add_span(spans, rope, end, b);
    } else if (b > end && count) {
        TSNode c = ts_node_child(node, count - 1);

        if (node_size(c) <= SPOT_EDGE)
            add_span(spans, rope, MAX(ts_node_start_byte(c), end), ts_node_end_byte(c));
    }
}

// Chooses what to read for an edit at [start, end]; the part to color goes to
// *out. False when no small piece of the text holds it.
static bool choose_spans(const Rope *rope, TSNode node, u32 start, u32 end, Spans *spans,
                         Span *out) {
    for (u32 depth = 0; depth < 200; depth++) {
        // The children that touch the edit.
        TSNode first = ts_node_first_child_for_byte(node, start ? start - 1 : 0);
        TSNode inside = {0}, prev = {0}, next = {0};
        u32 from = start, to = end, n = 0, large = 0;
        TSNode c = first;
        for (; !ts_node_is_null(c) && ts_node_start_byte(c) <= end; c = ts_node_next_sibling(c)) {
            if (++n > 256) return false;
            u32 a = ts_node_start_byte(c), b = ts_node_end_byte(c);
            bool leaf = ts_node_child_count(c) == 0;
            if (b - a > (leaf ? SPOT_LEAF : SPOT_NODE)) {
                // One that only ends or begins here can be left out.
                if (b <= start || a >= end) continue;
                if (leaf) return false;
                large++;
                inside = c;
                continue;
            }
            from = MIN(from, a);
            to = MAX(to, b);
        }
        next = c;
        if (large > 1) return false;
        if (large == 1) {
            u32 a = ts_node_start_byte(inside), b = ts_node_end_byte(inside);
            if (start < a || end > b) return false;
            add_edges(spans, rope, node, a, b);
            node = inside;
            continue;
        }
        // Some of what comes before and after, for the parser to find its feet.
        prev = ts_node_is_null(first) ? ts_node_child(node, ts_node_child_count(node) - 1)
                                      : ts_node_prev_named_sibling(first);
        for (u32 i = 0; i < 8 && !ts_node_is_null(prev); i++) {
            if (ts_node_start_byte(prev) > from || start - ts_node_start_byte(prev) > 2 * SPOT_NODE)
                break;
            from = ts_node_start_byte(prev);
            if (start - from >= SPOT_AROUND) break;
            prev = ts_node_prev_named_sibling(prev);
        }
        if (!ts_node_is_null(next) && !ts_node_is_named(next))
            next = ts_node_next_named_sibling(next);
        for (u32 i = 0; i < 8 && !ts_node_is_null(next); i++) {
            if (ts_node_end_byte(next) > end + 2 * SPOT_NODE) break;
            to = MAX(to, ts_node_end_byte(next));
            if (to - end >= SPOT_AROUND) break;
            next = ts_node_next_named_sibling(next);
        }
        // An unfinished statement can leave the rest of the file in an error with
        // nothing in it. The lines that follow are then taken as they are.
        u32 limit = ts_node_end_byte(node);
        if (to - end < SPOT_AROUND && limit > to && limit - to > SPOT_EDGE &&
            ts_node_is_error(node)) {
            u32 row = rope_offset_to_point(rope, MIN(end + SPOT_AROUND, rope_len(rope))).row;
            to = MAX(to, MIN(rope_line_end(rope, row), limit));
        }
        add_edges(spans, rope, node, from, to);
        add_span(spans, rope, from, to);
        *out = array_last(spans);
        return true;
    }
    return false;
}

static bool parse_spot(Syntax *syn, u32 start, u32 end, u64 deadline) {
    const Rope *rope = buf_text(syn->buf);
    Spans spans = {0};
    Spot spot = {0};
    Span part;
    bool ok = choose_spans(rope, ts_tree_root_node(syn->cur.root), start, end, &spans, &part);
    u32 total = 0;
    for (usize i = 0; i < spans.len; i++) total += spans.items[i].end - spans.items[i].start;
    ok = ok && total <= SPOT_MAX;
    if (ok) {
        qsort(spans.items, spans.len, sizeof(Span), span_cmp);
        Array(TSRange) ranges = {0};
        for (usize i = 0; i < spans.len; i++) {
            Span s = spans.items[i];
            bool joins = ranges.len && array_last(&ranges).end_byte >= s.start;
            if (joins && array_last(&ranges).end_byte >= s.end) continue;
            TextPoint b = rope_offset_to_point(rope, s.end);
            if (joins) {
                array_last(&ranges).end_byte = s.end;
                array_last(&ranges).end_point = (TSPoint){b.row, b.col};
                continue;
            }
            TextPoint a = rope_offset_to_point(rope, s.start);
            TSRange range = {{a.row, a.col}, {b.row, b.col}, s.start, s.end};
            array_push(&ranges, range);
        }
        ParseCtx ctx = {.reg = syn->reg, .rope = rope, .deadline = deadline, .out = &spot.parsed};
        ctx.parser = ts_parser_new();
        TSInput input = {(void *)rope, read_rope, TSInputEncodingUTF8, NULL};
        TSParseOptions options = {&ctx.deadline, past_deadline};
        if (ts_parser_set_language(ctx.parser, syn->lang->ts) &&
            ts_parser_set_included_ranges(ctx.parser, ranges.items, (u32)ranges.len))
            spot.parsed.root = ts_parser_parse_with_options(ctx.parser, NULL, input, options);
        if (spot.parsed.root)
            find_injections(&ctx, syn->lang, spot.parsed.root, part.start, part.end, 1);
        if (spot.parsed.layers.len)
            qsort(spot.parsed.layers.items, spot.parsed.layers.len, sizeof(Layer), layer_cmp);
        ts_parser_delete(ctx.parser);
        array_free(&ranges);
        ok = spot.parsed.root && !ctx.timed_out;
        spot.start = part.start;
        spot.end = part.end;
    }
    array_free(&spans);
    if (ok)
        array_push(&syn->spots, spot);
    else
        parsed_free(&spot.parsed);
    return ok;
}

static void drop_spots(Syntax *syn) {
    for (usize i = 0; i < syn->spots.len; i++) parsed_free(&syn->spots.items[i].parsed);
    array_clear(&syn->spots);
    syn->spots_whole = false;
}

// Parses the surroundings of every edit the tree has not been parsed with.
static void update_spots(Syntax *syn) {
    usize n = buf_text_edit_count(syn->buf), count;
    if (syn->spot_edits == n) return;
    drop_spots(syn);
    syn->spot_edits = n;
    const TextEdit *edits = buf_text_edits(syn->buf, syn->parsed_edits, &count);
    if (count > 2000) return;
    // Where the edits are now; those close to each other count as one.
    Span at[MAX_SPOTS];
    u32 len = 0;
    for (usize i = 0; i < count; i++) {
        const TextEdit *e = &edits[i];
        Span s = {e->start, e->start + e->new_len};
        u32 kept = 0;
        for (u32 k = 0; k < len; k++) {
            Span o = {shift_offset(at[k].start, e), shift_offset(at[k].end, e)};
            if (o.start <= s.end + 200 && s.start <= o.end + 200)
                s = (Span){MIN(s.start, o.start), MAX(s.end, o.end)};
            else
                at[kept++] = o;
        }
        len = kept;
        if (len == MAX_SPOTS) return;
        at[len++] = s;
    }
    u64 deadline = os_now_ns() + SPOT_BUDGET_NS;
    syn->spots_whole = true;
    for (u32 i = 0; i < len; i++)
        if (!parse_spot(syn, at[i].start, at[i].end, deadline)) syn->spots_whole = false;
}

// --- lifecycle ----------------------------------------------------------------

Syntax *syntax_new(Buffer *buf, const LanguageRegistry *reg, const Language *lang,
                   ThreadPool *pool) {
    Syntax *syn = calloc(1, sizeof *syn);
    ASSERT(syn);
    syn->buf = buf;
    syn->reg = reg;
    syn->lang = lang && lang->ts ? lang : NULL;
    syn->pool = pool;
    syn->alive = calloc(1, sizeof(Alive));
    ASSERT(syn->alive);
    atomic_init(&syn->alive->refs, 1);
    syn->cursor = ts_query_cursor_new();
    ts_query_cursor_set_match_limit(syn->cursor, 256);
    syn->edits_applied = buf_text_edit_count(buf);
    syn->parsed_edits = (usize)-1; // nothing parsed yet
    syntax_update(syn);
    return syn;
}

void syntax_free(Syntax *syn) {
    if (!syn) return;
    atomic_store(&syn->alive->dead, true);
    alive_release(syn->alive);
    parsed_free(&syn->cur);
    ts_query_cursor_delete(syn->cursor);
    drop_spots(syn);
    array_free(&syn->spots);
    free(syn);
}

const Language *syntax_language(const Syntax *syn) {
    return syn->lang;
}

const Language *syntax_language_at(const Syntax *syn, u32 offset,
                                   bool (*accept)(const Language *lang)) {
    const Language *best = syn->lang;
    u32 best_depth = 0;
    for (usize i = 0; i < syn->cur.layers.len; i++) {
        const Layer *l = &syn->cur.layers.items[i];
        if (l->start > offset) break; // sorted by start
        if (offset > l->end || l->depth <= best_depth || !l->lang) continue;
        if (accept && !accept(l->lang)) continue;
        for (u32 r = 0; r < l->range_count; r++) {
            if (offset < l->ranges[r].start_byte || offset > l->ranges[r].end_byte) continue;
            best = l->lang;
            best_depth = l->depth;
            break;
        }
    }
    return best;
}

static void follow_edits(Syntax *syn) {
    usize n = buf_text_edit_count(syn->buf);
    if (syn->edits_applied != n) {
        apply_log(syn, &syn->cur, syn->edits_applied);
        syn->edits_applied = n;
    }
}

void syntax_update(Syntax *syn) {
    if (!syn->lang) return;
    follow_edits(syn);
    if (!syntax_is_stale(syn)) return;
    if (!syn->pool)
        syntax_parse_now(syn);
    else if (!syn->job_running)
        reparse(syn);
    if (syn->has_tree && syntax_is_stale(syn)) update_spots(syn);
}

void syntax_parse_now(Syntax *syn) {
    if (!syn->lang) return;
    follow_edits(syn);
    usize n = buf_text_edit_count(syn->buf);
    if (syn->has_tree && syn->parsed_edits == n) return;
    Parsed fresh;
    parse_all(syn->reg, syn->lang, buf_text(syn->buf), syn->has_tree ? &syn->cur : NULL, 0, &fresh);
    install(syn, &fresh, n);
}

bool syntax_is_stale(const Syntax *syn) {
    return syn->lang && (!syn->has_tree || syn->parsed_edits != buf_text_edit_count(syn->buf));
}

bool syntax_colors_are_current(const Syntax *syn) {
    return !syntax_is_stale(syn) ||
           (syn->spots_whole && syn->spot_edits == buf_text_edit_count(syn->buf));
}

u64 syntax_generation(const Syntax *syn) {
    return syn->generation;
}

u32 syntax_layer_count(const Syntax *syn) {
    return (u32)syn->cur.layers.len;
}

u64 syntax_layer_parses(const Syntax *syn) {
    return syn->layer_parses;
}

// --- queries ------------------------------------------------------------------

static bool layer_contains(const Layer *l, u32 offset) {
    if (offset < l->start || offset >= l->end) return false;
    for (u32 r = 0; r < l->range_count; r++)
        if (offset >= l->ranges[r].start_byte && offset < l->ranges[r].end_byte) return true;
    return false;
}

typedef struct Paint {
    u32 start, end;
    u32 pattern;
    u8 style;
} Paint;

static int paint_cmp(const void *a_, const void *b_) {
    const Paint *a = a_, *b = b_;
    if (a->start != b->start) return a->start < b->start ? -1 : 1;
    if (a->end != b->end) return a->end > b->end ? -1 : 1; // outer nodes first
    return a->pattern < b->pattern ? -1 : a->pattern > b->pattern;
}

// Paints the highlights of one tree into styles, which covers [start, end).
// With ranges, only bytes inside them are touched: the gaps of a combined
// layer belong to the language around it.
static void highlight_tree(const Syntax *syn, const Language *lang, const TSTree *tree, u32 start,
                           u32 end, u8 *styles, const TSRange *ranges, u32 range_count,
                           const Parsed *defs) {
    const Query *query = &lang->highlights;
    if (!query->q || !tree) return;
    const Rope *rope = buf_text(syn->buf);
    Array(Paint) paints = {0};
    ts_query_cursor_set_byte_range(syn->cursor, start, end);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(tree));
    TSQueryMatch m;
    while (ts_query_cursor_next_match(syn->cursor, &m)) {
        if (!match_passes(query, &m, rope, defs)) continue;
        for (u16 i = 0; i < m.capture_count; i++) {
            TSNode n = m.captures[i].node;
            Paint p = {ts_node_start_byte(n), ts_node_end_byte(n), m.pattern_index,
                       query->capture_style[m.captures[i].index]};
            if (p.style != STYLE_IGNORED && p.end > start && p.start < end) array_push(&paints, p);
        }
    }
    // Painted in this order, an inner node covers the one around it and, on
    // the same node, a later pattern covers an earlier one.
    if (paints.len) qsort(paints.items, paints.len, sizeof(Paint), paint_cmp);
    for (usize i = 0; i < paints.len; i++) {
        u32 a = MAX(paints.items[i].start, start), b = MIN(paints.items[i].end, end);
        if (!ranges) {
            memset(styles + (a - start), paints.items[i].style, b - a);
            continue;
        }
        for (u32 r = 0; r < range_count; r++) {
            u32 ra = MAX(a, ranges[r].start_byte), rb = MIN(b, ranges[r].end_byte);
            if (rb > ra) memset(styles + (ra - start), paints.items[i].style, rb - ra);
        }
    }
    array_free(&paints);
}

// defs: the names of the whole text, which a spot's part of it does not have.
static void highlight_parsed(const Syntax *syn, const Parsed *parsed, const Parsed *defs, u32 start,
                             u32 end, u8 *styles) {
    memset(styles, SYN_none, end - start);
    // mutate: ignore (the range count is not read without ranges)
    highlight_tree(syn, syn->lang, parsed->root, start, end, styles, NULL, 0, defs);
    // Layers are sorted by start then depth, so a layer is painted after the
    // one it is nested in.
    for (usize i = 0; i < parsed->layers.len; i++) {
        const Layer *l = &parsed->layers.items[i];
        if (l->start >= end) break;
        u32 a = MAX(l->start, start), b = MIN(l->end, end);
        if (b > a)
            highlight_tree(syn, l->lang, l->tree, a, b, styles + (a - start), l->ranges,
                           l->range_count, NULL);
    }
}

void syntax_highlight(const Syntax *syn, u32 start, u32 end, u8 *styles) {
    if (end <= start) return;
    memset(styles, SYN_none, end - start);
    if (!syn->lang || !syn->has_tree) return;
    highlight_parsed(syn, &syn->cur, &syn->cur, start, end, styles);
    if (!syntax_is_stale(syn) || syn->spot_edits != buf_text_edit_count(syn->buf)) return;
    for (usize i = 0; i < syn->spots.len; i++) {
        const Spot *spot = &syn->spots.items[i];
        u32 a = MAX(spot->start, start), b = MIN(spot->end, end);
        // mutate: ignore (an empty range paints nothing)
        if (b > a) highlight_parsed(syn, &spot->parsed, &syn->cur, a, b, styles + (a - start));
    }
}

// Calls fn for the root tree and for every layer that contains offset.
typedef void (*TreeFn)(const Syntax *syn, const Language *lang, const TSTree *tree, void *ctx);

static void each_tree_at(const Syntax *syn, u32 offset, TreeFn fn, void *ctx) {
    if (!syn->lang || !syn->has_tree) return;
    fn(syn, syn->lang, syn->cur.root, ctx);
    for (usize i = 0; i < syn->cur.layers.len; i++) {
        const Layer *l = &syn->cur.layers.items[i];
        if (l->start > offset) break;
        if (offset <= l->end) fn(syn, l->lang, l->tree, ctx);
    }
}

// The innermost tree whose text includes the byte at offset.
static const TSTree *tree_at(const Syntax *syn, u32 offset) {
    const TSTree *best = syn->cur.root;
    u32 best_depth = 0;
    for (usize i = 0; i < syn->cur.layers.len; i++) {
        const Layer *l = &syn->cur.layers.items[i];
        if (l->start > offset) break;
        if (l->depth >= best_depth && layer_contains(l, offset)) {
            best = l->tree;
            best_depth = l->depth;
        }
    }
    return best;
}

typedef struct FoldCtx {
    u32 row, line_start, line_end;
    u32 best_end_row;
    u32 best_end_byte;
    bool found;
} FoldCtx;

static void fold_in_tree(const Syntax *syn, const Language *lang, const TSTree *tree, void *ctx_) {
    FoldCtx *ctx = ctx_;
    const Query *query = &lang->folds;
    if (!query->q) return;
    ts_query_cursor_set_byte_range(syn->cursor, ctx->line_start, ctx->line_end + 1);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(tree));
    TSQueryMatch m;
    while (ts_query_cursor_next_match(syn->cursor, &m)) {
        TSNode n;
        if (!capture_node(&m, query->cap_fold, &n)) continue;
        TSPoint s = ts_node_start_point(n), e = ts_node_end_point(n);
        if (s.row != ctx->row || e.row <= ctx->row) continue;
        // A node that ends at column 0 does not really reach that row.
        u32 end_row = e.column == 0 ? e.row - 1 : e.row;
        if (end_row > ctx->best_end_row || !ctx->found) {
            ctx->best_end_row = end_row;
            ctx->best_end_byte = ts_node_end_byte(n);
            ctx->found = end_row > ctx->row;
        }
    }
}

bool syntax_fold_at(const Syntax *syn, u32 row, u32 *end_row) {
    if (!syn->lang || !syn->has_tree) return false;
    const Rope *rope = buf_text(syn->buf);
    FoldCtx ctx = {.row = row};
    ctx.line_start = rope_line_start(rope, row);
    ctx.line_end = rope_line_end(rope, row);
    each_tree_at(syn, ctx.line_start, fold_in_tree, &ctx);
    if (!ctx.found) return false;
    // When the block's last line is only its closing bracket, keep that line
    // visible: "{ ... }" folds to its first and last lines.
    u32 last_start = rope_line_start(rope, ctx.best_end_row);
    u32 node_end = MIN(ctx.best_end_byte, rope_len(rope));
    char tail[16];
    if (node_end > last_start && node_end - last_start <= sizeof tail) {
        u32 n = rope_read(rope, last_start, node_end, tail);
        Str t = str_trim((Str){tail, n});
        bool closer = t.len >= 1 && t.len <= 2;
        for (usize i = 0; i < t.len; i++)
            closer &= t.ptr[i] == '}' || t.ptr[i] == ']' || t.ptr[i] == ')';
        if (closer) ctx.best_end_row--;
    }
    if (ctx.best_end_row <= row) return false;
    *end_row = ctx.best_end_row;
    return true;
}

typedef struct IndentCtx {
    u32 offset;
    u32 best_len;
    u32 row;
    bool found;
} IndentCtx;

static void indent_in_tree(const Syntax *syn, const Language *lang, const TSTree *tree,
                           void *ctx_) {
    IndentCtx *ctx = ctx_;
    const Query *query = &lang->indents;
    if (!query->q) return;
    ts_query_cursor_set_byte_range(syn->cursor, ctx->offset > 0 ? ctx->offset - 1 : 0,
                                   ctx->offset + 1);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(tree));
    TSQueryMatch m;
    while (ts_query_cursor_next_match(syn->cursor, &m)) {
        TSNode n;
        if (!capture_node(&m, query->cap_indent, &n)) continue;
        if (!match_passes(query, &m, buf_text(syn->buf), NULL)) continue;
        u32 s = ts_node_start_byte(n), e = ts_node_end_byte(n);
        // Strictly inside: after the opener and before the closer.
        if (!(s < ctx->offset && ctx->offset < e)) continue;
        if (!ctx->found || e - s < ctx->best_len) {
            ctx->found = true;
            ctx->best_len = e - s;
            ctx->row = ts_node_start_point(n).row;
        }
    }
}

bool syntax_indent_parent(const Syntax *syn, u32 offset, u32 *row) {
    IndentCtx ctx = {.offset = offset};
    each_tree_at(syn, offset, indent_in_tree, &ctx);
    if (ctx.found) *row = ctx.row;
    return ctx.found;
}

static bool enclosing_in_tree(const TSTree *tree, u32 start, u32 end, u32 *ns, u32 *ne) {
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree), start, end);
    while (!ts_node_is_null(node)) {
        u32 s = ts_node_start_byte(node), e = ts_node_end_byte(node);
        if (s <= start && e >= end && (s < start || e > end)) {
            *ns = s;
            *ne = e;
            return true;
        }
        node = ts_node_parent(node);
    }
    return false;
}

bool syntax_enclosing(const Syntax *syn, u32 start, u32 end, u32 *node_start, u32 *node_end) {
    if (!syn->lang || !syn->has_tree) return false;
    // Innermost first: the deepest layer that holds the whole range, then the
    // layers around it, then the document.
    for (u32 depth = MAX_DEPTH; depth >= 1; depth--) {
        for (usize i = 0; i < syn->cur.layers.len; i++) {
            const Layer *l = &syn->cur.layers.items[i];
            if (l->start > start) break;
            if (l->depth == depth && l->end >= end &&
                enclosing_in_tree(l->tree, start, end, node_start, node_end))
                return true;
        }
    }
    return enclosing_in_tree(syn->cur.root, start, end, node_start, node_end);
}

BracketResult syntax_bracket_pair(const Syntax *syn, u32 offset, u32 *open, u32 *close) {
    if (!syn->lang || !syn->has_tree || syntax_is_stale(syn)) return BRACKET_UNKNOWN;
    const TSTree *tree = tree_at(syn, offset);
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree), offset, offset + 1);
    if (ts_node_is_null(node)) return BRACKET_UNKNOWN;
    // A bracket of the language is a one-byte anonymous token. Anything else
    // at this place (string content, a comment) only looks like one.
    if (ts_node_is_named(node) || ts_node_end_byte(node) - ts_node_start_byte(node) != 1 ||
        ts_node_start_byte(node) != offset)
        return ts_node_is_error(node) ? BRACKET_UNKNOWN : BRACKET_NONE;
    const char *type = ts_node_type(node);
    static const char *const pairs[] = {"(", ")", "[", "]", "{", "}"};
    int which = -1;
    for (int i = 0; i < 6; i++)
        if (!strcmp(type, pairs[i])) which = i;
    if (which < 0) return BRACKET_NONE;
    TSNode parent = ts_node_parent(node);
    if (ts_node_is_null(parent) || ts_node_is_error(parent)) return BRACKET_UNKNOWN;
    bool is_open = which % 2 == 0;
    const char *partner = pairs[which ^ 1];
    u32 count = ts_node_child_count(parent);
    // The partner is the matching token of the same node: the last closer
    // after an opener, the first opener before a closer.
    for (u32 k = 0; k < count; k++) {
        TSNode child = ts_node_child(parent, is_open ? count - 1 - k : k);
        u32 at = ts_node_start_byte(child);
        if (is_open ? at <= offset : at >= offset) break;
        if (!ts_node_is_named(child) && !strcmp(ts_node_type(child), partner)) {
            *open = is_open ? offset : at;
            *close = is_open ? at : offset;
            return BRACKET_FOUND;
        }
    }
    return BRACKET_UNKNOWN;
}

#define QUOTE_PREFIX_MAX 3 // the letters before a string's quote: f'', rb'', u8"", @""
#define QUOTE_NONE UINT32_MAX

// The opening quote of a node that reads [letters]q...q, or QUOTE_NONE: a string with its
// prefix. Anything else that happens to end in a quote (an assignment, a comment) is not.
static u32 quoted_open(const Rope *rope, TSNode node, char q) {
    u32 start = ts_node_start_byte(node), end = ts_node_end_byte(node);
    char head[QUOTE_PREFIX_MAX + 6], last;
    u32 n = rope_read(rope, start, MIN(end, start + (u32)sizeof head), head);
    if (end - start < 2 || rope_read(rope, end - 1, end, &last) != 1 || last != q)
        return QUOTE_NONE;
    for (u32 i = 0; i < n && i <= QUOTE_PREFIX_MAX; i++) {
        if (head[i] == q) {
            // Nothing but quotes, such as the three that open a Python string: a delimiter,
            // not a string. Two quotes are an empty string.
            u32 quotes = 0;
            while (i + quotes < n && head[i + quotes] == q) quotes++;
            bool delimiter = start + n == end && i + quotes == n && quotes != 2;
            return delimiter ? QUOTE_NONE : start + i;
        }
        bool letter = (head[i] | 0x20) >= 'a' && (head[i] | 0x20) <= 'z';
        if (!letter && head[i] != '@' && (head[i] < '0' || head[i] > '9')) return QUOTE_NONE;
    }
    return QUOTE_NONE;
}

BracketResult syntax_quote_pair(const Syntax *syn, u32 offset, u32 *open, u32 *close) {
    if (!syn->lang || !syn->has_tree || syntax_is_stale(syn)) return BRACKET_UNKNOWN;
    const Rope *rope = buf_text(syn->buf);
    char q;
    if (rope_read(rope, offset, offset + 1, &q) != 1) return BRACKET_NONE;
    const TSTree *tree = tree_at(syn, offset);
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree), offset, offset + 1);
    // The innermost node that is quoted by this character, at either end.
    for (; !ts_node_is_null(node); node = ts_node_parent(node)) {
        if (ts_node_is_error(node)) return BRACKET_UNKNOWN;
        u32 at = quoted_open(rope, node, q), last = ts_node_end_byte(node) - 1;
        if (at == QUOTE_NONE || (offset != at && offset != last)) continue;
        *open = at;
        *close = last;
        return BRACKET_FOUND;
    }
    return BRACKET_NONE;
}

// 1 for an opening bracket token, 2 for a closing one, 0 for anything else. A bracket of
// the language is a one-byte anonymous token.
static int bracket_token(TSNode node) {
    // A named node or a type of two characters is never a one-byte bracket either way: the
    // two tests below each hide the other (mutate: ignore).
    bool one_byte = ts_node_end_byte(node) - ts_node_start_byte(node) == 1;
    if (ts_node_is_named(node) || !one_byte) return 0; // mutate: ignore
    const char *type = ts_node_type(node);
    if (!type[0] || type[1]) return 0; // mutate: ignore
    return strchr("([{", type[0]) ? 1 : strchr(")]}", type[0]) ? 2 : 0;
}

#define BRACKET_NESTING_MAX 512 // levels of the tree whose open brackets are counted

u32 syntax_bracket_depths(const Syntax *syn, u32 start, u32 end, SyntaxBracket *out, u32 cap) {
    // mutate: ignore below: when one of these holds, so does another, or nothing is found.
    if (!syn->lang || !syn->has_tree || !syn->cur.root || start >= end || !cap) // mutate: ignore
        return 0;
    // From the root, in the order of the text. open[d]: the brackets opened and not yet
    // closed among the children of the node at depth d of the tree, on the way down to the
    // current node; total is their sum. A bracket only pairs with one of the same node, so
    // what a child leaves open does not count once its node is done with. Children wholly
    // before the range are not entered: their brackets close inside them.
    TSTreeCursor cur = ts_tree_cursor_new(ts_tree_root_node(syn->cur.root));
    u32 open[BRACKET_NESTING_MAX], total = 0, n = 0;
    u32 height = 0; // how many nodes are above the current one
    for (;;) {
        TSNode node = ts_tree_cursor_current_node(&cur);
        u32 a = ts_node_start_byte(node), b = ts_node_end_byte(node);
        if (a >= end) break; // and so does everything after it
        bool counted = height <= BRACKET_NESTING_MAX;
        if (ts_node_child_count(node) == 0) {
            // A token, never the root: height is 1 or more.
            int token = bracket_token(node);
            if (token == 2 && counted && open[height - 1]) {
                open[height - 1]--;
                total--;
            }
            if (token && a >= start && n < cap) out[n++] = (SyntaxBracket){a, total};
            if (token == 1 && counted) {
                open[height - 1]++;
                total++;
            }
        } else if (b > start && ts_tree_cursor_goto_first_child(&cur)) { // mutate: ignore: >=
            // enters a node that ends where the range starts, whose brackets close in it.
            if (height < BRACKET_NESTING_MAX) open[height] = 0;
            height++;
            continue;
        }
        // The next node: a brother, or the brother of the nearest parent that has one.
        bool more = true;
        while (!ts_tree_cursor_goto_next_sibling(&cur)) {
            if (!ts_tree_cursor_goto_parent(&cur)) {
                more = false;
                break;
            }
            height--;
            // What this list left open no longer counts.
            if (height < BRACKET_NESTING_MAX) total -= open[height];
        }
        if (!more) break;
    }
    ts_tree_cursor_delete(&cur); // mutate: ignore: a leak, which ASan reports
    return n;
}

static int outline_cmp(const void *a, const void *b) {
    u32 x = ((const OutlineItem *)a)->offset, y = ((const OutlineItem *)b)->offset;
    return x < y ? -1 : x > y;
}

void syntax_cells(const Syntax *syn, Arena *arena, CodeCells *out) {
    if (!syn->lang || !syn->has_tree || !syn->lang->cells.q) return;
    const Query *query = &syn->lang->cells;
    const Rope *rope = buf_text(syn->buf);
    Array(u32) markers = {0};
    ts_query_cursor_set_byte_range(syn->cursor, 0, UINT32_MAX);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(syn->cur.root));
    TSQueryMatch m;
    while (markers.len < 5000 && ts_query_cursor_next_match(syn->cursor, &m)) {
        TSNode cell;
        if (!capture_node(&m, query->cap_cell, &cell) || !match_passes(query, &m, rope, NULL))
            continue;
        // The tree may lag behind the text: cells_build looks at the line itself.
        if (ts_node_start_point(cell).column == 0) array_push(&markers, ts_node_start_byte(cell));
    }
    cells_build(rope, markers.items, markers.len, arena, out);
    array_free(&markers);
}

// The cells as items of the outline: what is above the first marker is not one.
static void outline_cells(const Syntax *syn, Arena *arena, Outline *out) {
    CodeCells cells = {0};
    syntax_cells(syn, arena, &cells);
    u32 number = 0;
    for (usize i = 0; i < cells.len; i++) {
        const CodeCell *c = &cells.items[i];
        number++;
        if (!c->marked) continue;
        OutlineItem it = {.name = c->title.len ? str_fmt(arena, "%%%% %.*s", STR_ARG(c->title))
                                               : str_fmt(arena, "%%%% %u", number),
                          .offset = c->offset,
                          .end = c->end,
                          .row = c->row};
        array_push(out, it);
    }
    array_free(&cells);
}

void syntax_outline(const Syntax *syn, Arena *arena, Outline *out) {
    if (!syn->lang || !syn->has_tree || !syn->lang->outline.q) return;
    const Query *query = &syn->lang->outline;
    const Rope *rope = buf_text(syn->buf);
    Array(u32) ends = {0};
    ts_query_cursor_set_byte_range(syn->cursor, 0, UINT32_MAX);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(syn->cur.root));
    TSQueryMatch m;
    usize first = out->len;
    while (out->len - first < 5000 && ts_query_cursor_next_match(syn->cursor, &m)) {
        TSNode item, name;
        if (!capture_node(&m, query->cap_item, &item) || !capture_node(&m, query->cap_name, &name))
            continue;
        if (!match_passes(query, &m, rope, NULL)) continue;
        char buf[NODE_TEXT_MAX];
        Str text = str_trim(
            capture_text(rope, &query->patterns[m.pattern_index], query->cap_name, name, buf));
        usize nl = str_find_char(text, '\n');
        if (nl != STR_NPOS) text = str_sub(text, 0, nl);
        if (text.len > 120) text = str_sub(text, 0, 120);
        OutlineItem it = {.name = str_dup(arena, text),
                          .offset = ts_node_start_byte(item),
                          .end = ts_node_end_byte(item),
                          .row = ts_node_start_point(item).row};
        array_push(out, it);
    }
    outline_cells(syn, arena, out);
    usize count = out->len - first;
    if (count) qsort(out->items + first, count, sizeof(OutlineItem), outline_cmp);
    for (usize i = first; i < out->len; i++) {
        OutlineItem *it = &out->items[i];
        while (ends.len && array_last(&ends) <= it->offset) ends.len--;
        it->depth = (u32)ends.len;
        array_push(&ends, it->end);
    }
    array_free(&ends);
}

u32 outline_enclosing(const OutlineItem *items, usize count, u32 offset, u32 *out, u32 max) {
    // Items are sorted by start, and nested ones come after the one around them: walking in
    // order, each item that contains the offset is inside the previous one that did.
    u32 n = 0;
    for (usize i = 0; i < count && items[i].offset <= offset; i++) {
        if (offset >= items[i].end) continue;
        while (n && items[out[n - 1]].end <= items[i].offset) n--; // a sibling, not a child
        if (n < max) out[n++] = (u32)i;
    }
    return n;
}

char *syntax_sexp(const Syntax *syn) {
    if (!syn->has_tree) return NULL;
    return ts_node_string(ts_tree_root_node(syn->cur.root));
}

char *language_sexp(const Language *lang, Str text) {
    if (!lang->ts) return NULL;
    Rope rope = rope_from_str(text);
    TSParser *parser = ts_parser_new();
    ts_parser_set_language(parser, lang->ts);
    TSInput input = {&rope, read_rope, TSInputEncodingUTF8, NULL};
    TSTree *tree = ts_parser_parse(parser, NULL, input);
    char *s = tree ? ts_node_string(ts_tree_root_node(tree)) : NULL;
    if (tree) ts_tree_delete(tree);
    ts_parser_delete(parser);
    rope_free(&rope);
    return s;
}

static int runnable_cmp(const void *a, const void *b) {
    u32 x = ((const Runnable *)a)->row, y = ((const Runnable *)b)->row;
    return x < y ? -1 : x > y;
}

void syntax_runnables(const Syntax *syn, Arena *arena, Runnables *out) {
    if (!syn->lang || !syn->has_tree || !syn->lang->runnables.q) return;
    const Query *query = &syn->lang->runnables;
    const Rope *rope = buf_text(syn->buf);
    ts_query_cursor_set_byte_range(syn->cursor, 0, UINT32_MAX);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(syn->cur.root));
    TSQueryMatch m;
    usize first = out->len;
    while (out->len - first < 5000 && ts_query_cursor_next_match(syn->cursor, &m)) {
        TSNode item, name;
        if (!capture_node(&m, query->cap_item, &item) || !capture_node(&m, query->cap_name, &name))
            continue;
        Str command = query->patterns[m.pattern_index].run_command;
        if (!command.len || !match_passes(query, &m, rope, NULL)) continue;
        char buf[NODE_TEXT_MAX];
        Str text = str_trim(node_text(rope, name, buf));
        if (!text.len || text.len > 200 || str_find_char(text, '\n') != STR_NPOS) continue;
        const PatternInfo *info = &query->patterns[m.pattern_index];
        Runnable r = {.name = str_dup(arena, text),
                      .command = command,
                      .results = info->run_results,
                      .debug = info->debug_config,
                      .coverage = info->run_coverage,
                      .row = ts_node_start_point(item).row};
        TSNode parent;
        if (capture_node(&m, query->cap_parent, &parent)) {
            Str p = str_trim(node_text(rope, parent, buf));
            if (p.len <= 200 && str_find_char(p, '\n') == STR_NPOS) r.parent = str_dup(arena, p);
        }
        array_push(out, r);
    }
    usize count = out->len - first;
    if (count > 1) qsort(out->items + first, count, sizeof(Runnable), runnable_cmp);
    // The first of a row stays: `a b: c` runs a.
    usize kept = first;
    for (usize i = first; i < out->len; i++)
        if (kept == first || out->items[kept - 1].row != out->items[i].row)
            out->items[kept++] = out->items[i];
    out->len = kept;
}
