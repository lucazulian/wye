// Git graphs (gitGraph): the commits of a repository's branches, and the merges and
// cherry-picks between them, in the order they were made.
//
// Understood, as Mermaid 11 writes it (keywords in any case): "gitGraph", with "LR:", "TB:"
// or "BT:"; commit with id:, msg:, tag: (several) and type: NORMAL, REVERSE or HIGHLIGHT;
// branch, with order:; checkout and switch; merge, with id:, tag: and type:; cherry-pick with
// id:, tag: and parent:; branch names bare or quoted; title, accTitle and accDescr. msg: is
// read and not shown, as in Mermaid's picture. Refused as Mermaid refuses them: a branch made
// twice, a checkout or merge of a branch there is not, a merge of the current branch, of a
// branch with no commits or into one with none, of two branches with the same head, an id
// used twice, a cherry-pick of a commit that is not there or is on the current branch, onto
// a branch with no commits, of a merge without the parent: of one of its parents. The
// configuration of the front matter (mainBranchName, showBranches, showCommitLabel,
// rotateCommitLabel, parallelCommits...) is not read: the main branch is "main", branches and
// commit labels are shown, labels are level (Mermaid tilts them by default), and every commit
// has a step of time of its own. Commits without an id: get one of Mermaid's form, its number
// and seven hex digits, which here are made from the number (Mermaid's are random).
//
// Layout, as Mermaid's: a lane per branch, in the color of its place, main first, then the
// branches without order: as they come, then those with one by its value; each commit a step
// along time, on its branch's lane, its id under it and its tags as labels over it (top to
// bottom, both on its left, the tags further out). A commit on another lane than its parent is
// reached by a line that leaves the parent across the lanes and turns along the child's; a merge's
// line from the merged branch runs along that branch's lane and turns into the merge. Merges are
// double circles, REVERSE commits are crossed, HIGHLIGHT ones are squares, cherry-picks carry a
// cherry.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_COMMITS 300
#define MAX_BRANCHES 32
#define MAX_TAGS 8

typedef enum CommitType { C_NORMAL, C_REVERSE, C_HIGHLIGHT, C_MERGE, C_CHERRY } CommitType;

typedef struct Commit {
    Str id;
    Str tags[MAX_TAGS];
    u32 tag_count;
    u8 type, look; // what it is (C_MERGE, C_CHERRY...), and how it is drawn
    u32 branch;
    i32 parents[2];
} Commit;

typedef struct Branch {
    Str name;
    i32 head; // its last commit, or -1
    bool has_order;
    f64 order;
    u32 lane; // its place among the lanes
} Branch;

typedef struct Graph {
    Commit commits[MAX_COMMITS];
    Branch branches[MAX_BRANCHES];
    u32 commit_count, branch_count, current;
    Str title;
    u8 direction; // 0 LR, 1 TB, 2 BT
} Graph;

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool blank(char c) {
    return c == ' ' || c == '\t';
}

static bool same_word(Str s, const char *word) {
    usize n = strlen(word);
    if (s.len != n) return false;
    for (usize i = 0; i < n; i++)
        if (lower(s.ptr[i]) != word[i]) return false;
    return true;
}

// The first word of a statement and what follows it.
static Str first_word(Str line, Str *rest) {
    usize end = 0;
    while (end < line.len && !blank(line.ptr[end])) end++; // mutate: ignore: str_sub clamps
    *rest = mermaid_rest(line, end);
    return str_sub(line, 0, end);
}

// A name or value: quoted ("..."), or up to the next blank. Its end in *end.
static bool read_value(Str s, Str *value, usize *end) {
    if (!s.len) return false;
    if (s.ptr[0] == '"') {
        usize close = str_find_char(str_sub(s, 1, s.len), '"');
        if (close == STR_NPOS) return false;
        *value = str_sub(s, 1, close + 1);
        *end = close + 2;
        return true;
    }
    usize n = 0;
    while (n < s.len && !blank(s.ptr[n])) n++;
    *value = str_sub(s, 0, n);
    *end = n;
    return n > 0; // mutate: ignore: s is trimmed and not empty: n is at least 1
}

typedef struct Options {
    Str id, parent, tags[MAX_TAGS];
    u32 tag_count;
    bool has_id, has_type, has_order, has_parent;
    u8 type;
    f64 order;
} Options;

// "key: value key: value": the keys a statement allows are in `allowed` (id, msg, tag, type,
// order, parent). False for any other, and for a value that is not one.
static bool read_options(Str s, const char *const *allowed, u32 allowed_count, Options *o) {
    while ((s = str_trim(s)).len) {
        usize colon = str_find_char(s, ':');
        if (colon == STR_NPOS) return false;
        Str key = str_trim(str_sub(s, 0, colon)), value;
        bool ok = false;
        for (u32 k = 0; k < allowed_count; k++) ok |= same_word(key, allowed[k]);
        if (!ok) return false;
        usize end;
        if (!read_value(mermaid_rest(s, colon + 1), &value, &end)) return false;
        Str after = mermaid_rest(s, colon + 1);
        s = str_sub(after, end, after.len);
        if (same_word(key, "id")) {
            o->id = value, o->has_id = true;
        } else if (same_word(key, "tag")) {
            if (o->tag_count >= MAX_TAGS) return false;
            o->tags[o->tag_count++] = value;
        } else if (same_word(key, "parent")) {
            o->parent = value, o->has_parent = true;
        } else if (same_word(key, "type")) {
            if (same_word(value, "normal"))
                o->type = C_NORMAL;
            else if (same_word(value, "reverse"))
                o->type = C_REVERSE;
            else if (same_word(value, "highlight"))
                o->type = C_HIGHLIGHT;
            else
                return false;
            o->has_type = true;
        } else if (same_word(key, "order")) {
            if (!mermaid_number(value, &o->order) || o->order < 0 || o->order > 1e6) return false;
            o->has_order = true;
        }
    }
    return true;
}

static i32 find_branch(const Graph *g, Str name) {
    for (u32 i = 0; i < g->branch_count; i++)
        if (str_eq(g->branches[i].name, name)) return (i32)i;
    return -1;
}

static i32 find_commit(const Graph *g, Str id) {
    for (u32 i = 0; i < g->commit_count; i++) // mutate: ignore: one more is an empty id
        if (str_eq(g->commits[i].id, id)) return (i32)i;
    return -1;
}

// A new commit on the current branch, which becomes its head. NULL when the id is taken or
// there are too many.
static Commit *add_commit(Arena *arena, Graph *g, const Options *o, u8 type) {
    if (g->commit_count >= MAX_COMMITS) return NULL;
    Str id = o->has_id ? mermaid_label(arena, o->id) : (Str){0};
    if (!id.len) {
        // Mermaid's form, a number and seven hex digits; the digits come from the number.
        u32 n = g->commit_count;
        id = str_fmt(arena, "%u-%07x", n,
                     (u32)(hash_u64(n + 1) & 0xfffffff)); // mutate: ignore: any digits do
    }
    if (find_commit(g, id) >= 0) return NULL;
    Branch *b = &g->branches[g->current];
    Commit *c = &g->commits[g->commit_count];
    *c = (Commit){.id = id,
                  .type = type,
                  .look = o->has_type ? o->type : type,
                  .branch = g->current,
                  .parents = {b->head, -1}};
    for (u32 i = 0; i < o->tag_count; i++)
        c->tags[c->tag_count++] = mermaid_label(arena, o->tags[i]);
    b->head = (i32)g->commit_count++;
    return c;
}

static bool read_statement(Arena *arena, Graph *g, Str line) {
    Str rest, word = first_word(line, &rest);
    Options o = {0};
    if (same_word(word, "commit")) {
        static const char *const k_keys[] = {"id", "msg", "tag", "type"};
        return read_options(rest, k_keys, ARRAY_LEN(k_keys), &o) &&
               add_commit(arena, g, &o, C_NORMAL);
    }
    if (same_word(word, "branch")) {
        static const char *const k_keys[] = {"order"};
        Str name;
        usize end;
        if (!read_value(rest, &name, &end) || !name.len) return false;
        if (!read_options(str_sub(rest, end, rest.len), k_keys, 1, &o)) return false;
        if (find_branch(g, name) >= 0 || g->branch_count >= MAX_BRANCHES) return false;
        g->branches[g->branch_count] = (Branch){.name = name,
                                                .head = g->branches[g->current].head,
                                                .has_order = o.has_order,
                                                .order = o.order};
        g->current = g->branch_count++;
        return true;
    }
    if (same_word(word, "checkout") || same_word(word, "switch")) {
        Str name;
        usize end;
        if (!read_value(rest, &name, &end) || mermaid_rest(rest, end).len) return false;
        i32 b = find_branch(g, name);
        if (b < 0) return false;
        g->current = (u32)b;
        return true;
    }
    if (same_word(word, "merge")) {
        static const char *const k_keys[] = {"id", "tag", "type"};
        Str name;
        usize end;
        if (!read_value(rest, &name, &end)) return false;
        if (!read_options(str_sub(rest, end, rest.len), k_keys, ARRAY_LEN(k_keys), &o))
            return false;
        i32 b = find_branch(g, name);
        if (b < 0 || (u32)b == g->current) return false;
        i32 theirs = g->branches[b].head, ours = g->branches[g->current].head;
        if (theirs < 0 || ours < 0 || theirs == ours) return false;
        Commit *c = add_commit(arena, g, &o, C_MERGE);
        if (!c) return false;
        c->parents[1] = theirs;
        return true;
    }
    if (same_word(word, "cherry-pick")) {
        static const char *const k_keys[] = {"id", "tag", "parent"};
        if (!read_options(rest, k_keys, ARRAY_LEN(k_keys), &o) || !o.has_id) return false;
        i32 source = find_commit(g, o.id);
        if (source < 0 || g->branches[g->current].head < 0) return false;
        const Commit *from = &g->commits[source];
        if (from->branch == g->current) return false;
        if (from->type == C_MERGE) {
            if (!o.has_parent) return false;
            i32 parent = find_commit(g, o.parent);
            if (parent < 0 || (parent != from->parents[0] && parent != from->parents[1]))
                return false;
        }
        Options mine = {.tag_count = o.tag_count};
        memcpy(mine.tags, o.tags, sizeof o.tags);
        if (!mine.tag_count) {
            mine.tags[0] = from->type == C_MERGE
                               ? str_fmt(arena, "cherry-pick:%.*s|parent:%.*s", STR_ARG(from->id),
                                         STR_ARG(o.parent))
                               : str_fmt(arena, "cherry-pick:%.*s", STR_ARG(from->id));
            mine.tag_count = 1;
        }
        Commit *c = add_commit(arena, g, &mine, C_CHERRY);
        if (!c) return false;
        c->parents[1] = source;
        return true;
    }
    return false;
}

static bool read_graph(Arena *arena, const MermaidSource *src, Graph *g) {
    g->branches[0] = (Branch){.name = S("main"), .head = -1};
    g->branch_count = 1;
    Str head = src->head;
    if (!head.len || str_eq(head, S("LR")))
        g->direction = 0;
    else if (str_eq(head, S("TB")))
        g->direction = 1;
    else if (str_eq(head, S("BT")))
        g->direction = 2;
    else
        return false;
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text, title = {0};
        if (mermaid_common_line(line, &title)) {
            if (title.len) g->title = mermaid_label(arena, title);
            continue;
        }
        if (!read_statement(arena, g, line)) return false;
    }
    return true;
}

// Lanes in Mermaid's order: the branches without order: as they came (main, made first, is
// one), then those with one by its value, those of equal value as they came.
static void order_lanes(Graph *g) {
    u32 order[MAX_BRANCHES], n = 0;
    for (u32 i = 0; i < g->branch_count; i++)
        if (!g->branches[i].has_order) order[n++] = i;
    u32 first_ordered = n;
    for (u32 i = 0; i < g->branch_count; i++) {
        if (!g->branches[i].has_order) continue;
        u32 k = n++;
        while (k > first_ordered && g->branches[order[k - 1]].order > g->branches[i].order) {
            order[k] = order[k - 1];
            k--;
        }
        order[k] = i;
    }
    for (u32 i = 0; i < n; i++) g->branches[order[i]].lane = i;
}

// --- layout ---------------------------------------------------------------------------------

typedef struct Place {
    Graph *g;
    MermaidScene *s;
    MermaidMetrics m;
    f32 r, thin, lane_gap;
    f32 *time; // where each commit is along time
} Place;

// A point from time and lane to the page.
static MermaidPoint to_page(const Place *p, f32 t, f32 lane) {
    switch (p->g->direction) {
    case 1:
        return (MermaidPoint){lane, t};
    case 2:
        return (MermaidPoint){lane, -t};
    default:
        return (MermaidPoint){t, lane};
    }
}

static f32 lane_at(const Place *p, u32 branch) {
    return (f32)p->g->branches[branch].lane * p->lane_gap;
}

// The line from a parent to a commit: straight along a lane, or across the lanes and then
// along the other (`across_first`), with its corner rounded.
static void paint_link(Place *p, i32 from, u32 to, bool across_first, MermaidPaint paint) {
    const Commit *a = &p->g->commits[from], *b = &p->g->commits[to];
    f32 t0 = p->time[from], t1 = p->time[to], l0 = lane_at(p, a->branch),
        l1 = lane_at(p, b->branch);
    f32 width = p->thin * 2.5f;
    if (l0 == l1) {
        MermaidPoint q[2] = {to_page(p, t0, l0), to_page(p, t1, l1)};
        mermaid_line(p->s, q, 2, paint, width, MERMAID_DASH_NONE);
        return;
    }
    f32 rc = MIN(MIN(fabsf(t1 - t0), fabsf(l1 - l0)) * 0.5f, p->m.line_h);
    f32 dt = t1 > t0 ? 1 : -1, dl = l1 > l0 ? 1 : -1; // mutate: ignore: never equal here
    // In time and lane: start, the corner's two ends and its middle handles, end.
    MermaidPoint q[16];
    u32 n = 0;
    MermaidPoint c0, c1, c2, c3;
    if (across_first) {
        c0 = (MermaidPoint){t0, l1 - dl * rc}, c1 = (MermaidPoint){t0, l1 - dl * rc * 0.45f};
        c2 = (MermaidPoint){t0 + dt * rc * 0.45f, l1}, c3 = (MermaidPoint){t0 + dt * rc, l1};
    } else {
        c0 = (MermaidPoint){t1 - dt * rc, l0}, c1 = (MermaidPoint){t1 - dt * rc * 0.45f, l0};
        c2 = (MermaidPoint){t1, l0 + dl * rc * 0.45f}, c3 = (MermaidPoint){t1, l0 + dl * rc};
    }
    q[n++] = (MermaidPoint){t0, l0};
    MermaidPoint arc[12];
    mermaid_bezier(c0, c1, c2, c3, arc, 12);
    for (u32 i = 0; i < 12; i++) q[n++] = arc[i];
    q[n++] = (MermaidPoint){t1, l1};
    for (u32 i = 0; i < n; i++) q[i] = to_page(p, q[i].x, q[i].y);
    mermaid_line(p->s, q, n, paint, width, MERMAID_DASH_NONE);
}

static void paint_commit(Place *p, const Commit *c, MermaidPoint at) {
    MermaidScene *s = p->s;
    f32 r = p->r;
    MermaidPaint color = mermaid_series(p->g->branches[c->branch].lane, 1),
                 page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    f32 halo = r + p->thin * 1.5f;
    if (c->look == C_HIGHLIGHT) {
        mermaid_rect(s, at.x - halo, at.y - halo, 2 * halo, 2 * halo, page, none, 0, 0);
        mermaid_rect(s, at.x - r, at.y - r, 2 * r, 2 * r, page, color, p->thin * 2, 0);
        f32 k = r * 0.55f;
        mermaid_rect(s, at.x - k, at.y - k, 2 * k, 2 * k, color, none, 0, 0);
        return;
    }
    mermaid_rect(s, at.x - halo, at.y - halo, 2 * halo, 2 * halo, page, none, 0, halo);
    mermaid_rect(s, at.x - r, at.y - r, 2 * r, 2 * r, color, none, 0, r);
    if (c->look == C_REVERSE) {
        f32 k = r * 0.5f;
        mermaid_segment(s, at.x - k, at.y - k, at.x + k, at.y + k, page, p->thin * 1.5f,
                        MERMAID_DASH_NONE);
        mermaid_segment(s, at.x - k, at.y + k, at.x + k, at.y - k, page, p->thin * 1.5f,
                        MERMAID_DASH_NONE);
    } else if (c->look == C_MERGE) {
        f32 k = r * 0.6f;
        mermaid_rect(s, at.x - k, at.y - k, 2 * k, 2 * k, none, page, p->thin * 1.5f, k);
    } else if (c->look == C_CHERRY) {
        // Two cherries on their stalks.
        f32 k = r * 0.22f;
        MermaidPoint left = {at.x - r * 0.35f, at.y + r * 0.3f},
                     right = {at.x + r * 0.35f, at.y + r * 0.3f},
                     top = {at.x + r * 0.05f, at.y - r * 0.55f};
        mermaid_segment(s, left.x, left.y, top.x, top.y, page, p->thin, MERMAID_DASH_NONE);
        mermaid_segment(s, right.x, right.y, top.x, top.y, page, p->thin, MERMAID_DASH_NONE);
        mermaid_rect(s, left.x - k, left.y - k, 2 * k, 2 * k, page, none, 0, k);
        mermaid_rect(s, right.x - k, right.y - k, 2 * k, 2 * k, page, none, 0, k);
    }
}

// A tag's label: a card with a point toward its commit, its middle at (cx, cy).
static void paint_tag(Place *p, Str tag, f32 cx, f32 cy, bool point_down) {
    MermaidScene *s = p->s;
    MermaidMetrics m = p->m;
    f32 w = mermaid_text_width(m, tag) + m.cell_w, h = m.line_h * 1.1f, k = h * 0.35f;
    MermaidPaint fill = mermaid_paint(MERMAID_TONE_NOTE), edge = mermaid_paint(MERMAID_TONE_DIM);
    f32 x0 = cx - w * 0.5f, y0 = cy - h * 0.5f;
    mermaid_rect(s, x0, y0, w, h, fill, edge, p->thin, m.line_h * 0.15f);
    MermaidPoint tip[3];
    if (point_down) {
        tip[0] = (MermaidPoint){cx, y0 + h + k};
        tip[1] = (MermaidPoint){cx - k, y0 + h};
        tip[2] = (MermaidPoint){cx + k, y0 + h};
    } else { // points right, toward a commit beside it
        tip[0] = (MermaidPoint){x0 + w + k, cy};
        tip[1] = (MermaidPoint){x0 + w, cy - k};
        tip[2] = (MermaidPoint){x0 + w, cy + k};
    }
    mermaid_polygon(s, tip, 3, fill, mermaid_paint(MERMAID_TONE_NONE), 0);
    mermaid_text(s, cx, cy - m.line_h * 0.5f, tag, MERMAID_CENTER, 0,
                 mermaid_paint(MERMAID_TONE_TEXT));
}

// The room a commit's tags take: stacked over it left to right (the widest), side by side
// beside it down the page (all of them).
static f32 tags_room(MermaidMetrics m, const Commit *c, bool across) {
    f32 w = 0;
    for (u32 i = 0; i < c->tag_count; i++) {
        f32 tw = mermaid_text_width(m, c->tags[i]) + m.cell_w;
        w = across ? MAX(w, tw) : w + tw + m.cell_w * 1.5f;
    }
    return c->tag_count && across ? w + m.cell_w : w;
}

bool mermaid_draw_gitgraph(MermaidScene *s, const MermaidSource *src) {
    Graph *g = arena_alloc(s->arena, Graph);
    g->title = src->title;
    if (!read_graph(s->arena, src, g)) return false;
    order_lanes(g);
    MermaidMetrics m = s->m;
    Place p = {.g = g, .s = s, .m = m};
    p.r = m.line_h * 0.6f;
    p.thin = MAX(1, roundf(m.line_h / 13));
    p.time = arena_alloc_n(s->arena, f32, g->commit_count + 1);
    bool across = g->direction == 0;
    f32 r = p.r, tag_h = m.line_h * 1.4f;
    u32 most_tags = 0;
    f32 widest_label = 0, widest_tags = 0, widest_branch = 0;
    for (u32 i = 0; i < g->commit_count; i++) {
        most_tags = MAX(most_tags, g->commits[i].tag_count);
        widest_label = MAX(widest_label, mermaid_text_width(m, g->commits[i].id));
        widest_tags = MAX(widest_tags, tags_room(m, &g->commits[i], across));
    }
    for (u32 i = 0; i < g->branch_count; i++)
        widest_branch =
            MAX(widest_branch, mermaid_text_width(m, g->branches[i].name) + 2 * m.cell_w);
    // Left to right, each commit far enough from the last for both their labels and tags;
    // down the page, a step of time is the height of a label.
    f32 t = 0;
    for (u32 i = 0; i < g->commit_count; i++) {
        if (i) {
            f32 step = r * 5;
            if (across) {
                const Commit *a = &g->commits[i - 1], *b = &g->commits[i];
                f32 la = MAX(mermaid_text_width(m, a->id), tags_room(m, a, true));
                f32 lb = MAX(mermaid_text_width(m, b->id), tags_room(m, b, true));
                step = MAX(step, (la + lb) * 0.5f + m.cell_w * 2);
            } else {
                step = MAX(step, m.line_h * 2.2f);
            }
            t += step;
        }
        p.time[i] = t;
    }
    f32 end_t = t + r * 4;
    p.lane_gap = across ? 2 * r + m.line_h * 2.2f + (f32)most_tags * tag_h + m.line_h * 0.6f
                        : MAX(widest_label + widest_tags + 2 * r + m.cell_w * 4,
                              widest_branch + m.cell_w * 2);

    // The lanes and the branches' names at their start.
    f32 label_t = across ? -(widest_branch * 0.5f + r * 2) : -(m.line_h * 1.5f + r);
    for (u32 i = 0; i < g->branch_count; i++) {
        const Branch *b = &g->branches[i];
        f32 lane = (f32)b->lane * p.lane_gap;
        MermaidPaint color = mermaid_series(b->lane, 1);
        MermaidPoint q0 = to_page(&p, across ? label_t + widest_branch * 0.5f : label_t, lane),
                     q1 = to_page(&p, end_t, lane);
        mermaid_segment(s, q0.x, q0.y, q1.x, q1.y, mermaid_series(b->lane, 0.6f), p.thin,
                        MERMAID_DASHED);
        MermaidPoint at = to_page(&p, label_t, lane);
        f32 w = mermaid_text_width(m, b->name) + 2 * m.cell_w, h = m.line_h * 1.3f;
        mermaid_rect(s, at.x - w * 0.5f, at.y - h * 0.5f, w, h, mermaid_series(b->lane, 0.35f),
                     color, p.thin, m.line_h * 0.25f);
        mermaid_text(s, at.x, at.y - m.line_h * 0.5f, b->name, MERMAID_CENTER, MERMAID_BOLD,
                     mermaid_paint(MERMAID_TONE_TEXT));
    }
    // The links, under the commits.
    for (u32 i = 0; i < g->commit_count; i++) {
        const Commit *c = &g->commits[i];
        for (u32 k = 0; k < 2; k++) {
            i32 parent = c->parents[k];
            if (parent < 0) continue;
            bool merged = c->type == C_MERGE && k == 1;
            u32 color = g->branches[merged ? g->commits[parent].branch : c->branch].lane;
            paint_link(&p, parent, i, !merged, mermaid_series(color, 1));
        }
    }
    // A label's box is the page under a tint, so that a link that passes under it is hidden.
    MermaidPaint text = mermaid_paint(MERMAID_TONE_TEXT),
                 label_fill = mermaid_paint(MERMAID_TONE_GROUP),
                 page = mermaid_paint(MERMAID_TONE_PAGE), none = mermaid_paint(MERMAID_TONE_NONE);
    for (u32 i = 0; i < g->commit_count; i++) {
        const Commit *c = &g->commits[i];
        MermaidPoint at = to_page(&p, p.time[i], lane_at(&p, c->branch));
        paint_commit(&p, c, at);
        f32 w = mermaid_text_width(m, c->id), pad = m.cell_w * 0.5f;
        if (across) {
            f32 top = at.y + r + m.line_h * 0.3f;
            mermaid_rect(s, at.x - w * 0.5f - pad, top, w + 2 * pad, m.line_h, page, none, 0, 2);
            mermaid_rect(s, at.x - w * 0.5f - pad, top, w + 2 * pad, m.line_h, label_fill, none, 0,
                         2);
            mermaid_text(s, at.x, top, c->id, MERMAID_CENTER, 0, text);
            for (u32 k = 0; k < c->tag_count; k++)
                paint_tag(&p, c->tags[k], at.x, at.y - r - m.line_h - (f32)k * tag_h, true);
        } else {
            f32 right = at.x - r - m.cell_w;
            mermaid_rect(s, right - w - pad, at.y - m.line_h * 0.5f, w + 2 * pad, m.line_h, page,
                         none, 0, 2);
            mermaid_rect(s, right - w - pad, at.y - m.line_h * 0.5f, w + 2 * pad, m.line_h,
                         label_fill, none, 0, 2);
            mermaid_text(s, right, at.y - m.line_h * 0.5f, c->id, MERMAID_RIGHT, 0, text);
            // The tags further left, clear of the links that leave the commit sideways.
            f32 x = right - w - pad - m.cell_w * 1.5f;
            for (u32 k = 0; k < c->tag_count; k++) {
                f32 tw = mermaid_text_width(m, c->tags[k]) + m.cell_w;
                paint_tag(&p, c->tags[k], x - tw * 0.5f, at.y, false);
                x -= tw + m.cell_w * 1.5f;
            }
        }
    }
    mermaid_finish(s, g->title);
    return true;
}
