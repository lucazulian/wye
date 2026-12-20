#include "base/regex.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/utf8.h"

// Limits that keep hostile patterns from exhausting memory or the stack.
enum {
    MAX_REPEAT = 1000,
    MAX_PROGRAM = 100000,
    MAX_GROUPS = 1000,
    MAX_DEPTH = 200,
};

#define UNSET ((usize) - 1)
#define NO_MAX UINT32_MAX
#define CP_MAX 0x10FFFFu

typedef enum Op {
    OP_CHAR,  // x: code point (lower-cased when the regex ignores case)
    OP_ANY,   // any code point except \n
    OP_CLASS, // x: class index
    OP_MATCH,
    // Everything below consumes no input and is resolved by add_thread.
    OP_JMP,   // x: target
    OP_SPLIT, // x: preferred target, y: fallback target
    OP_SAVE,  // x: capture slot
    OP_BOL,
    OP_EOL,
    OP_WORD_BOUNDARY,
    OP_NOT_WORD_BOUNDARY,
} Op;

typedef struct Inst {
    u8 op;
    u32 x, y;
} Inst;

typedef struct Range {
    u32 lo, hi;
} Range;

typedef struct Class {
    u32 first, count; // slice of Regex.ranges
    bool negated;
} Class;

struct Regex {
    Array(Inst) prog;
    Array(Range) ranges;
    Array(Class) classes;
    u32 group_count;
    bool icase;
};

// ---------------------------------------------------------------- parser

typedef enum NodeKind {
    NODE_EMPTY,
    NODE_CHAR,
    NODE_ANY,
    NODE_CLASS,
    NODE_ASSERT, // value: the assertion opcode
    NODE_CAT,
    NODE_ALT,
    NODE_GROUP, // value: capture index
    NODE_REPEAT,
} NodeKind;

typedef struct Node Node;
struct Node {
    NodeKind kind;
    u32 value;
    u32 min, max; // NODE_REPEAT
    bool greedy;
    Node *child; // first child
    Node *next;  // sibling in a CAT or ALT
};

typedef struct Parser {
    Str src;
    usize pos;
    Arena *arena;
    Regex *re;
    u32 depth;
    const char *error;
} Parser;

static Node *parse_alt(Parser *p);

static Node *node_new(Parser *p, NodeKind kind) {
    Node *n = arena_alloc(p->arena, Node);
    n->kind = kind;
    return n;
}

static void fail(Parser *p, const char *msg) {
    if (!p->error) p->error = msg;
}

static bool at_end(const Parser *p) {
    return p->pos >= p->src.len;
}

static char peek(const Parser *p) {
    return at_end(p) ? '\0' : p->src.ptr[p->pos];
}

static bool eat(Parser *p, char c) {
    if (at_end(p) || p->src.ptr[p->pos] != c) return false;
    p->pos++;
    return true;
}

static u32 next_cp(Parser *p) {
    u32 cp = 0;
    p->pos += utf8_decode((const u8 *)p->src.ptr + p->pos, p->src.len - p->pos, &cp, NULL);
    return cp;
}

static bool is_alpha(u32 c) {
    return (c | 0x20) >= 'a' && (c | 0x20) <= 'z';
}

static bool is_digit(u32 c) {
    return c >= '0' && c <= '9';
}

static void add_range(Parser *p, u32 lo, u32 hi) {
    Range r = {lo, hi};
    array_push(&p->re->ranges, r);
}

// Appends the ranges of \d \w \s, or of their complement for \D \W \S. The
// sets are sorted, so the complement is the gaps between them.
static void add_perl_class(Parser *p, char name) {
    static const Range digit[] = {{'0', '9'}};
    static const Range word[] = {{'0', '9'}, {'A', 'Z'}, {'_', '_'}, {'a', 'z'}};
    static const Range space[] = {{'\t', '\r'}, {' ', ' '}};
    const Range *set = digit;
    usize n = ARRAY_LEN(digit);
    char lower = (char)(name | 0x20);
    if (lower == 'w') set = word, n = ARRAY_LEN(word);
    if (lower == 's') set = space, n = ARRAY_LEN(space);
    if (name == lower) {
        for (usize i = 0; i < n; i++) add_range(p, set[i].lo, set[i].hi);
        return;
    }
    u32 lo = 0;
    for (usize i = 0; i < n; i++) {
        if (set[i].lo > lo) add_range(p, lo, set[i].lo - 1);
        lo = set[i].hi + 1;
    }
    add_range(p, lo, CP_MAX);
}

static bool is_perl_class(u32 c) {
    return c == 'd' || c == 'w' || c == 's' || c == 'D' || c == 'W' || c == 'S';
}

// Escapes that stand for one code point. Unknown letters are rejected so that
// they stay available for future syntax.
static bool escape_literal(Parser *p, u32 c, u32 *out) {
    switch (c) {
    case 'n':
        *out = '\n';
        return true;
    case 't':
        *out = '\t';
        return true;
    case 'r':
        *out = '\r';
        return true;
    case 'f':
        *out = '\f';
        return true;
    case 'v':
        *out = '\v';
        return true;
    default:
        break;
    }
    if (is_alpha(c) || is_digit(c)) {
        fail(p, "unknown escape sequence");
        return false;
    }
    *out = c;
    return true;
}

static Node *class_node(Parser *p, u32 first, bool negated) {
    Class cls = {first, (u32)p->re->ranges.len - first, negated};
    Node *n = node_new(p, NODE_CLASS);
    n->value = (u32)p->re->classes.len;
    array_push(&p->re->classes, cls);
    return n;
}

// Called after the opening '['.
static Node *parse_class(Parser *p) {
    u32 first = (u32)p->re->ranges.len;
    bool negated = eat(p, '^');
    bool first_item = true;
    for (;; first_item = false) {
        if (at_end(p)) {
            fail(p, "missing ]");
            return NULL;
        }
        // A ']' right after the opening is a literal, as in POSIX.
        if (!first_item && eat(p, ']')) break;
        u32 lo = next_cp(p);
        if (lo == '\\') {
            if (at_end(p)) {
                fail(p, "trailing backslash");
                return NULL;
            }
            u32 c = next_cp(p);
            if (is_perl_class(c)) {
                add_perl_class(p, (char)c);
                continue;
            }
            if (!escape_literal(p, c, &lo)) return NULL;
        }
        u32 hi = lo;
        // "a-z" is a range unless the '-' is the last item ("[a-]").
        if (peek(p) == '-' && p->pos + 1 < p->src.len && p->src.ptr[p->pos + 1] != ']') {
            p->pos++;
            hi = next_cp(p);
            if (hi == '\\') {
                if (at_end(p)) {
                    fail(p, "trailing backslash");
                    return NULL;
                }
                u32 c = next_cp(p);
                if (is_perl_class(c)) {
                    fail(p, "invalid range in character class");
                    return NULL;
                }
                if (!escape_literal(p, c, &hi)) return NULL;
            }
            if (hi < lo) {
                fail(p, "invalid range in character class");
                return NULL;
            }
        }
        add_range(p, lo, hi);
    }
    return class_node(p, first, negated);
}

static Node *parse_escape(Parser *p) {
    if (at_end(p)) {
        fail(p, "trailing backslash");
        return NULL;
    }
    u32 c = next_cp(p);
    if (c == 'b' || c == 'B') {
        Node *n = node_new(p, NODE_ASSERT);
        n->value = c == 'b' ? OP_WORD_BOUNDARY : OP_NOT_WORD_BOUNDARY;
        return n;
    }
    if (is_perl_class(c)) {
        u32 first = (u32)p->re->ranges.len;
        add_perl_class(p, (char)c);
        return class_node(p, first, false);
    }
    Node *n = node_new(p, NODE_CHAR);
    if (!escape_literal(p, c, &n->value)) return NULL;
    return n;
}

static Node *parse_group(Parser *p) {
    bool capture = true;
    if (eat(p, '?')) {
        if (!eat(p, ':')) {
            fail(p, "unsupported group syntax");
            return NULL;
        }
        capture = false;
    }
    u32 index = 0;
    if (capture) {
        if (p->re->group_count >= MAX_GROUPS) {
            fail(p, "too many capture groups");
            return NULL;
        }
        index = ++p->re->group_count;
    }
    if (++p->depth > MAX_DEPTH) {
        fail(p, "pattern nested too deeply");
        return NULL;
    }
    Node *body = parse_alt(p);
    p->depth--;
    if (!body) return NULL;
    if (!eat(p, ')')) {
        fail(p, "missing )");
        return NULL;
    }
    if (!capture) return body;
    Node *n = node_new(p, NODE_GROUP);
    n->value = index;
    n->child = body;
    return n;
}

static Node *parse_atom(Parser *p) {
    char c = peek(p);
    if (c == '*' || c == '+' || c == '?') {
        fail(p, "nothing to repeat");
        return NULL;
    }
    if (c == '(') return p->pos++, parse_group(p);
    if (c == '[') return p->pos++, parse_class(p);
    if (c == '\\') return p->pos++, parse_escape(p);
    if (c == '.') return p->pos++, node_new(p, NODE_ANY);
    if (c == '^' || c == '$') {
        p->pos++;
        Node *n = node_new(p, NODE_ASSERT);
        n->value = c == '^' ? OP_BOL : OP_EOL;
        return n;
    }
    Node *n = node_new(p, NODE_CHAR);
    n->value = next_cp(p);
    return n;
}

static bool parse_number(Parser *p, u32 *out) {
    if (!is_digit((u8)peek(p))) return false;
    u32 v = 0;
    while (is_digit((u8)peek(p))) {
        // Saturate: anything above the limit is rejected by the caller.
        if (v <= MAX_REPEAT) v = v * 10 + (u32)(peek(p) - '0');
        p->pos++;
    }
    *out = v;
    return true;
}

// Parses "{n}", "{n,}" or "{n,m}" at the cursor. Anything else leaves the
// cursor alone so the brace is taken as a literal, as Perl does.
static bool parse_counts(Parser *p, u32 *min, u32 *max) {
    usize start = p->pos;
    p->pos++;
    if (parse_number(p, min)) {
        *max = *min;
        if (eat(p, ',') && !parse_number(p, max)) *max = NO_MAX;
        if (eat(p, '}')) return true;
    }
    p->pos = start;
    return false;
}

static Node *parse_repeat(Parser *p) {
    Node *atom = parse_atom(p);
    u32 stacked = 0;
    while (atom && !at_end(p)) {
        char c = peek(p);
        u32 min = 0, max = NO_MAX;
        if (c == '*') {
            p->pos++;
        } else if (c == '+') {
            p->pos++;
            min = 1;
        } else if (c == '?') {
            p->pos++;
            max = 1;
        } else if (c != '{' || !parse_counts(p, &min, &max)) {
            break;
        }
        if (min > MAX_REPEAT || (max != NO_MAX && max > MAX_REPEAT)) {
            fail(p, "repeat count too large");
            return NULL;
        }
        if (max < min) {
            fail(p, "repeat counts out of order");
            return NULL;
        }
        bool greedy = !eat(p, '?');
        // Each stacked quantifier ("a{2}{3}") nests the tree one level deeper.
        if (++stacked + p->depth > MAX_DEPTH) {
            fail(p, "pattern nested too deeply");
            return NULL;
        }
        // The compiler relies on every node but EMPTY emitting an instruction
        // (that bounds its work by the program size), so fold these away.
        if (max == 0 || atom->kind == NODE_EMPTY) {
            atom = node_new(p, NODE_EMPTY);
            continue;
        }
        Node *n = node_new(p, NODE_REPEAT);
        n->min = min;
        n->max = max;
        n->greedy = greedy;
        n->child = atom;
        atom = n;
    }
    return atom;
}

static Node *parse_cat(Parser *p) {
    Node *first = NULL, *last = NULL;
    u32 count = 0;
    while (!at_end(p) && peek(p) != '|' && peek(p) != ')') {
        Node *n = parse_repeat(p);
        if (!n) return NULL;
        if (n->kind == NODE_EMPTY) continue;
        if (last)
            last->next = n;
        else
            first = n;
        last = n;
        count++;
    }
    if (count == 0) return node_new(p, NODE_EMPTY);
    if (count == 1) return first;
    Node *cat = node_new(p, NODE_CAT);
    cat->child = first;
    return cat;
}

static Node *parse_alt(Parser *p) {
    Node *first = parse_cat(p);
    if (!first) return NULL;
    if (peek(p) != '|') return first;
    // Each branch is the root of its own tree, so its sibling link is free.
    Node *alt = node_new(p, NODE_ALT);
    alt->child = first;
    for (Node *last = first; eat(p, '|');) {
        Node *branch = parse_cat(p);
        if (!branch) return NULL;
        last->next = branch;
        last = branch;
    }
    return alt;
}

// ---------------------------------------------------------------- compiler

typedef struct Compiler {
    Regex *re;
    bool too_big;
} Compiler;

static u32 emit(Compiler *c, Op op, u32 x, u32 y) {
    if (c->re->prog.len >= MAX_PROGRAM) {
        c->too_big = true;
        return 0; // patches through this index hit instruction 0, harmlessly
    }
    Inst inst = {(u8)op, x, y};
    array_push(&c->re->prog, inst);
    return (u32)c->re->prog.len - 1;
}

static u32 here(const Compiler *c) {
    return (u32)c->re->prog.len;
}

static void compile_node(Compiler *c, const Node *n);

// SPLIT whose preferred branch enters the loop body (greedy) or leaves it.
static u32 emit_split(Compiler *c, bool greedy, u32 enter, u32 leave) {
    return greedy ? emit(c, OP_SPLIT, enter, leave) : emit(c, OP_SPLIT, leave, enter);
}

static void patch_leave(Compiler *c, u32 split, bool greedy, u32 target) {
    Inst *inst = &c->re->prog.items[split];
    if (greedy)
        inst->y = target;
    else
        inst->x = target;
}

static void compile_repeat(Compiler *c, const Node *n) {
    const Node *body = n->child;
    bool unbounded = n->max == NO_MAX;
    // x{n,} ends in a x+ loop, so one mandatory copy doubles as the loop body.
    u32 plain = unbounded && n->min > 0 ? n->min - 1 : n->min;
    for (u32 i = 0; i < plain && !c->too_big; i++) compile_node(c, body);
    if (c->too_big) return;
    if (unbounded && n->min > 0) {
        u32 start = here(c);
        compile_node(c, body);
        emit_split(c, n->greedy, start, here(c) + 1);
    } else if (unbounded) {
        u32 split = emit_split(c, n->greedy, here(c) + 1, 0);
        compile_node(c, body);
        emit(c, OP_JMP, split, 0);
        patch_leave(c, split, n->greedy, here(c));
    } else {
        // x{n,m}: m-n optional copies, each of which may bail out to the end.
        // The pending splits are chained through their unpatched operand.
        u32 chain = UINT32_MAX;
        for (u32 i = n->min; i < n->max && !c->too_big; i++) {
            u32 split = emit_split(c, n->greedy, here(c) + 1, 0);
            patch_leave(c, split, n->greedy, chain);
            chain = split;
            compile_node(c, body);
        }
        if (c->too_big) return;
        while (chain != UINT32_MAX) {
            Inst *inst = &c->re->prog.items[chain];
            u32 prev = n->greedy ? inst->y : inst->x;
            patch_leave(c, chain, n->greedy, here(c));
            chain = prev;
        }
    }
}

static void compile_node(Compiler *c, const Node *n) {
    if (c->too_big) return;
    switch (n->kind) {
    case NODE_EMPTY:
        break;
    case NODE_CHAR: {
        u32 cp = n->value;
        emit(c, OP_CHAR, c->re->icase ? unicode_fold(cp) : cp, 0); // mutate: ignore (y unused)
        break;
    }
    case NODE_ANY:
        emit(c, OP_ANY, 0, 0);
        break;
    case NODE_CLASS:
        emit(c, OP_CLASS, n->value, 0);
        break;
    case NODE_ASSERT:
        emit(c, (Op)n->value, 0, 0);
        break;
    case NODE_CAT:
        for (const Node *k = n->child; k; k = k->next) compile_node(c, k);
        break;
    case NODE_ALT: {
        // split L1, L2; L1: a; jmp end; L2: split ...; the jumps to the end
        // are chained through their operand until the end is known.
        u32 chain = UINT32_MAX;
        for (const Node *k = n->child; k && !c->too_big; k = k->next) {
            if (!k->next) {
                compile_node(c, k);
                break;
            }
            u32 split = emit(c, OP_SPLIT, here(c) + 1, 0);
            compile_node(c, k);
            chain = emit(c, OP_JMP, chain, 0);
            c->re->prog.items[split].y = here(c);
        }
        if (c->too_big) return;
        while (chain != UINT32_MAX) {
            u32 prev = c->re->prog.items[chain].x;
            c->re->prog.items[chain].x = here(c);
            chain = prev;
        }
        break;
    }
    case NODE_GROUP:
        emit(c, OP_SAVE, n->value * 2, 0);
        compile_node(c, n->child);
        emit(c, OP_SAVE, n->value * 2 + 1, 0);
        break;
    case NODE_REPEAT:
        compile_repeat(c, n);
        break;
    }
}

Regex *regex_compile(Str pattern, u32 flags, const char **error) {
    Regex *re = calloc(1, sizeof *re);
    ASSERT(re);
    re->icase = (flags & REGEX_ICASE) != 0;
    Arena *arena = arena_new(0);
    Parser p = {.src = pattern, .arena = arena, .re = re};
    Node *root = parse_alt(&p);
    // parse_alt only stops early at a ')' that no group is waiting for.
    if (root && !at_end(&p)) fail(&p, "unmatched )");
    const char *msg = p.error;
    if (!msg) {
        Compiler c = {.re = re};
        emit(&c, OP_SAVE, 0, 0);
        compile_node(&c, root);
        emit(&c, OP_SAVE, 1, 0);
        emit(&c, OP_MATCH, 0, 0);
        if (c.too_big) msg = "pattern too large";
    }
    arena_free(arena);
    if (msg) {
        regex_free(re);
        if (error) *error = msg;
        return NULL;
    }
    return re;
}

void regex_free(Regex *re) {
    if (!re) return;
    array_free(&re->prog);
    array_free(&re->ranges);
    array_free(&re->classes);
    free(re);
}

u32 regex_group_count(const Regex *re) {
    return re->group_count;
}

// ---------------------------------------------------------------- Pike VM

// Threads in priority order. Thread i owns caps[i * nsave .. (i + 1) * nsave).
typedef struct ThreadList {
    u32 *pcs;
    usize len;
    Array(usize) caps;
} ThreadList;

typedef struct Pending {
    u32 pc; // RESTORE_CAP: undo a capture instead of visiting an instruction
    u32 slot;
    usize old;
} Pending;

#define RESTORE_CAP UINT32_MAX

typedef struct Vm {
    const Regex *re;
    Str text;
    u32 nsave;
    // visited[pc] == gen when pc was already reached at this text position;
    // bumping gen clears the set in O(1).
    u32 *visited;
    u32 gen;
    Array(Pending) stack;
} Vm;

static bool is_word_byte(u8 c) {
    return c == '_' || is_digit(c) || is_alpha(c);
}

static bool at_word_boundary(Str text, usize pos) {
    bool before = pos > 0 && is_word_byte((u8)text.ptr[pos - 1]);
    bool after = pos < text.len && is_word_byte((u8)text.ptr[pos]);
    return before != after;
}

static bool class_has(const Regex *re, const Class *cls, u32 cp) {
    const Range *r = re->ranges.items + cls->first;
    for (u32 i = 0; i < cls->count; i++)
        if (cp >= r[i].lo && cp <= r[i].hi) return true;
    return false;
}

static bool class_match(const Regex *re, u32 index, u32 cp) {
    const Class *cls = &re->classes.items[index];
    bool in = class_has(re, cls, cp);
    if (!in && re->icase) {
        // Any code point of the same case-folding class will do: [a-z] takes "K" and the
        // Kelvin sign, [Σ] takes "ς".
        // At most three code points fold to one (test utf8_case_folding), so the room and
        // its bound are not reached.
        u32 folded = unicode_fold(cp), others[4] = {0}; // mutate: ignore (see above)
        in = folded != cp && class_has(re, cls, folded);
        u32 n = MIN(unicode_fold_sources(folded, others, 4), 4u); // mutate: ignore (see above)
        // One slot more reads a 0: it differs only for a case-insensitive class holding NUL.
        for (u32 i = 0; i < n && !in; i++) // mutate: ignore
            in = others[i] != cp && class_has(re, cls, others[i]);
    }
    return in != cls->negated;
}

// Follows the empty transitions from pc at text offset pos and appends every
// consuming instruction reached to list, in priority order. caps is updated in
// place while exploring and is left unchanged on return. An explicit stack
// replaces recursion: its depth can reach the program size.
static void add_thread(Vm *vm, ThreadList *list, u32 start, usize pos, usize *caps) {
    const Inst *prog = vm->re->prog.items;
    Pending first = {start, 0, 0};
    array_push(&vm->stack, first);
    while (vm->stack.len > 0) {
        Pending e = array_pop(&vm->stack);
        if (e.pc == RESTORE_CAP) {
            caps[e.slot] = e.old;
            continue;
        }
        u32 pc = e.pc;
        while (vm->visited[pc] != vm->gen) {
            vm->visited[pc] = vm->gen;
            const Inst *inst = &prog[pc];
            bool ok = true;
            switch ((Op)inst->op) {
            case OP_JMP:
                pc = inst->x;
                continue;
            case OP_SPLIT: {
                Pending alt = {inst->y, 0, 0};
                array_push(&vm->stack, alt);
                pc = inst->x;
                continue;
            }
            case OP_SAVE:
                // Slots the caller did not ask for are not tracked at all.
                if (inst->x < vm->nsave) {
                    Pending undo = {RESTORE_CAP, inst->x, caps[inst->x]};
                    array_push(&vm->stack, undo);
                    caps[inst->x] = pos;
                }
                break;
            case OP_BOL:
                ok = pos == 0 || vm->text.ptr[pos - 1] == '\n';
                break;
            case OP_EOL:
                ok = pos == vm->text.len || vm->text.ptr[pos] == '\n';
                break;
            case OP_WORD_BOUNDARY:
                ok = at_word_boundary(vm->text, pos);
                break;
            case OP_NOT_WORD_BOUNDARY:
                ok = !at_word_boundary(vm->text, pos);
                break;
            case OP_CHAR:
            case OP_ANY:
            case OP_CLASS:
            case OP_MATCH:
                array_reserve(&list->caps, (list->len + 1) * vm->nsave);
                memcpy(list->caps.items + list->len * vm->nsave, caps, vm->nsave * sizeof *caps);
                list->pcs[list->len++] = pc;
                ok = false;
                break;
            }
            if (!ok) break;
            pc++;
        }
    }
}

bool regex_search(const Regex *re, Str text, usize from, RegexMatch *groups, u32 max_groups) {
    if (from > text.len) return false;
    if (!groups) max_groups = 0;
    usize ninst = re->prog.len;
    // Track only the groups the caller wants, but always the whole match.
    u32 ngroups = CLAMP(max_groups, 1, re->group_count + 1);
    Vm vm = {.re = re, .text = text, .nsave = ngroups * 2, .gen = 1};
    vm.visited = calloc(ninst, sizeof *vm.visited);
    ThreadList lists[2] = {{0}, {0}};
    lists[0].pcs = malloc(ninst * sizeof(u32));
    lists[1].pcs = malloc(ninst * sizeof(u32));
    usize *scratch = malloc(vm.nsave * 2 * sizeof *scratch);
    ASSERT(vm.visited && lists[0].pcs && lists[1].pcs && scratch);
    usize *fresh = scratch, *best = scratch + vm.nsave;
    ThreadList *clist = &lists[0], *nlist = &lists[1];
    const Inst *prog = re->prog.items;
    bool matched = false;

    for (usize pos = from;;) {
        // Until something matched, a new attempt starts at every position,
        // behind the threads that started earlier: leftmost wins.
        if (!matched) {
            for (u32 i = 0; i < vm.nsave; i++) fresh[i] = UNSET;
            add_thread(&vm, clist, 0, pos, fresh);
        }
        if (clist->len == 0 && matched) break;
        u32 cp = 0;
        // At the end there is nothing to decode, and an empty text may have no pointer.
        usize n =
            pos < text.len ? utf8_decode((const u8 *)text.ptr + pos, text.len - pos, &cp, NULL) : 0;
        u32 folded = re->icase ? unicode_fold(cp) : cp;
        vm.gen++;
        nlist->len = 0;
        for (usize i = 0; i < clist->len; i++) {
            const Inst *inst = &prog[clist->pcs[i]];
            usize *caps = clist->caps.items + i * vm.nsave;
            bool step = false;
            switch ((Op)inst->op) {
            case OP_CHAR:
                step = n > 0 && folded == inst->x;
                break;
            case OP_ANY:
                step = n > 0 && cp != '\n';
                break;
            case OP_CLASS:
                step = n > 0 && class_match(re, inst->x, cp);
                break;
            case OP_MATCH:
                memcpy(best, caps, vm.nsave * sizeof *caps);
                matched = true;
                break;
            default:
                ASSERT(!"non-consuming instruction in thread list");
            }
            // A match beats every lower-priority thread; higher-priority
            // ones already moved to nlist and may still extend it.
            if (inst->op == OP_MATCH) break;
            if (step) add_thread(&vm, nlist, clist->pcs[i] + 1, pos + n, caps);
        }
        ThreadList *tmp = clist;
        clist = nlist;
        nlist = tmp;
        if (n == 0) break;
        pos += n;
    }

    if (matched) {
        for (u32 i = 0; i < max_groups; i++) {
            bool tracked = i < ngroups;
            groups[i].start = tracked ? best[i * 2] : UNSET;
            groups[i].end = tracked ? best[i * 2 + 1] : UNSET;
            // A group left half-open by a discarded iteration counts as unset.
            if (groups[i].start == UNSET || groups[i].end == UNSET)
                groups[i].start = groups[i].end = UNSET;
        }
    }
    free(vm.visited);
    free(lists[0].pcs);
    free(lists[1].pcs);
    array_free(&lists[0].caps);
    array_free(&lists[1].caps);
    array_free(&vm.stack);
    free(scratch);
    return matched;
}
