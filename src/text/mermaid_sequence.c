// Sequence diagrams (sequenceDiagram): participants side by side, each with a lifeline down
// the page, and the messages between them one row each, in the order written.
//
// Understood, as Mermaid 11 writes it (keywords in any case, statements on lines or split by
// ';'): participant and actor, with "as Label" and the @{ "type": ..., "alias": ... } of the
// participant types boundary, control, entity, database, collections and queue; create and
// destroy; box [color] [title] ... end around participants; the messages ->, -->, ->>, -->>,
// <<->>, <<-->>, -x, --x, -) and --), with + and - for activations, and messages to oneself;
// activate and deactivate; notes left of, right of and over one or two participants; the
// blocks loop, alt/else, opt, par/and (and par_over), critical/option and break, nested, and
// rect with a color; autonumber, with a start and a step, and autonumber off; title, accTitle
// and accDescr; <br> in labels. link, links, properties and details lines (menus of links,
// which a picture has no use for) are passed over.
//
// Not understood, so refused: the half arrows and the central connections ("()") of Mermaid
// 11.12, and anything not listed above. Mermaid's errors are refused too: deactivating a
// participant that is not active, a created participant that is not the receiver of the next
// message, else outside alt and the like, an end without a block.
//
// Layout, as Mermaid's: the heads of the participants on top and again at the bottom, dashed
// lifelines between them, a row per message with its label above the arrow, the columns far
// enough apart for the widest label between two participants. Activations are narrow bars on
// the lifeline, nested ones shifted to the right. Blocks are frames with a tab that names
// them and their condition in brackets beside it. A created participant's head is drawn at
// the row of its first message; a destroyed one's lifeline stops at the row of its last, with
// its head there. Boundary, control, entity, database, collections and queue are drawn as
// small symbols of their own: a circle with a bar beside it, a circle with an arrowhead on top,
// a circle on a line, a cylinder, two cards one behind the other, a cylinder on its side.
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

#define MAX_ACTORS 64
#define MAX_EVENTS 4096
#define MAX_DEPTH 32  // blocks inside one another
#define MAX_ACTIVE 16 // activations of one participant at once

typedef enum Shape {
    SHAPE_BOX,
    SHAPE_ACTOR,
    SHAPE_BOUNDARY,
    SHAPE_CONTROL,
    SHAPE_ENTITY,
    SHAPE_DATABASE,
    SHAPE_COLLECTIONS,
    SHAPE_QUEUE,
} Shape;

static const char *const k_shape_names[] = {"participant", "actor",    "boundary",    "control",
                                            "entity",      "database", "collections", "queue"};

typedef struct Actor {
    Str id, label;
    u8 shape;
    i32 group;      // its box, or -1
    i32 born, dies; // the message where its head is drawn and where it ends, or -1
    // From which event on the next message creates or destroys it, or -1.
    i32 create_from, destroy_from;
    f32 x, w, head_h;
    // While laid out: the activations open, from where they start.
    u32 depth;
    f32 open[MAX_ACTIVE];
} Actor;

typedef struct Group {
    Str title;
    bool has_color, transparent;
    u32 rgb;
    f32 alpha;
} Group;

typedef enum EventKind {
    EV_MESSAGE,
    EV_NOTE,
    EV_ACTIVATE,
    EV_DEACTIVATE,
    EV_BLOCK,
    EV_ELSE,
    EV_END,
    EV_AUTONUMBER,
} EventKind;

typedef enum Block { B_LOOP, B_ALT, B_OPT, B_PAR, B_CRITICAL, B_BREAK, B_RECT } Block;
static const char *const k_blocks[] = {"loop", "alt", "opt", "par", "critical", "break", "rect"};

typedef enum Side { SIDE_LEFT, SIDE_RIGHT, SIDE_OVER } Side;

typedef struct Event {
    u8 kind;
    u8 dash, start_mark, end_mark; // a message
    u8 block;                      // a block
    u8 side;                       // a note
    bool activate, deactivate;     // a message's + and -
    bool numbers;                  // autonumber: on or off
    bool has_start;                // autonumber: a start and a step written
    u32 from, to;
    Str text;
    u32 rgb; // rect
    f32 alpha;
    f64 start, step;
} Event;

typedef struct Diagram {
    Arena *arena;
    Actor actors[MAX_ACTORS];
    Group groups[MAX_ACTORS];
    Event *events;
    u32 actor_count, group_count, event_count;
    Str title;
} Diagram;

// --- reading --------------------------------------------------------------------------------

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool blank(char c) {
    return c == ' ' || c == '\t';
}

// True when `line` starts with `word` in any case, followed by its end or a blank.
static bool keyword(Str line, const char *word) {
    usize n = strlen(word);
    if (line.len < n) return false;
    for (usize i = 0; i < n; i++)
        if (lower(line.ptr[i]) != word[i]) return false;
    return line.len == n || blank(line.ptr[n]);
}

// The participant with this id, made at the end of the list when it is not there yet.
static i32 actor_of(Diagram *d, Str id) {
    for (u32 i = 0; i < d->actor_count; i++)
        if (str_eq(d->actors[i].id, id)) return (i32)i;
    if (!id.len || d->actor_count >= MAX_ACTORS) return -1;
    d->actors[d->actor_count] = (Actor){.id = id,
                                        .label = mermaid_label(d->arena, id),
                                        .group = -1,
                                        .born = -1,
                                        .dies = -1,
                                        .create_from = -1,
                                        .destroy_from = -1};
    return (i32)d->actor_count++;
}

static i32 find_actor(const Diagram *d, Str id) {
    for (u32 i = 0; i < d->actor_count; i++)
        if (str_eq(d->actors[i].id, id)) return (i32)i;
    return -1;
}

static Event *add_event(Diagram *d, u8 kind) {
    if (d->event_count >= MAX_EVENTS) return NULL;
    Event *e = &d->events[d->event_count++];
    *e = (Event){.kind = kind};
    return e;
}

// The position of " as " (in any case) in a declaration, or STR_NPOS.
static usize find_as(Str s) {
    for (usize i = 1; i + 2 <= s.len; i++)
        if (blank(s.ptr[i - 1]) && lower(s.ptr[i]) == 'a' && lower(s.ptr[i + 1]) == 's' &&
            (i + 2 == s.len || blank(s.ptr[i + 2])))
            return i - 1;
    return STR_NPOS;
}

// One "key": "value" of a participant's @{...}; quotes optional.
static Str unquote(Str s) {
    s = str_trim(s);
    if (s.len >= 2 && (s.ptr[0] == '"' || s.ptr[0] == '\'') && s.ptr[s.len - 1] == s.ptr[0])
        s = str_trim(str_sub(s, 1, s.len - 1));
    return s;
}

// The inside of @{ ... }: its type and alias. False for what is not pairs of key and value or
// names a type there is not.
static bool read_config(Str body, u8 *shape, Str *alias) {
    usize at = 0;
    while (at < body.len) {
        usize end = at;
        bool quoted = false;
        while (end < body.len && (quoted || body.ptr[end] != ',')) {
            if (body.ptr[end] == '"') quoted = !quoted;
            end++;
        }
        Str pair = str_trim(str_sub(body, at, end)), key, value;
        at = end + 1;
        if (!pair.len) continue;
        if (!mermaid_split(pair, S(":"), &key, &value)) return false;
        key = unquote(key);
        value = unquote(value);
        if (str_eq(key, S("type"))) {
            bool known = false;
            for (u32 k = 0; k < ARRAY_LEN(k_shape_names); k++)
                if (str_eq(value, str_from_cstr(k_shape_names[k]))) *shape = (u8)k, known = true;
            if (!known) return false;
        } else if (str_eq(key, S("alias"))) {
            *alias = value;
        }
    }
    return true;
}

// participant / actor, after the keyword: "Id", "Id as Label", "Id@{...}", "Id@{...} as Label".
static bool read_participant(Diagram *d, Str rest, u8 shape, bool create, i32 group) {
    Str id = rest, label = {0}, alias = {0};
    usize as = find_as(rest);
    if (as != STR_NPOS) {
        id = str_trim(str_sub(rest, 0, as));
        label = str_trim(str_sub(rest, as + 4, rest.len));
        if (!label.len) return false;
    }
    usize config = str_find(id, S("@{"));
    if (config != STR_NPOS) {
        if (id.ptr[id.len - 1] != '}') return false;
        if (!read_config(str_sub(id, config + 2, id.len - 1), &shape, &alias)) return false;
        id = str_trim(str_sub(id, 0, config));
    }
    if (!id.len) return false;
    i32 known = find_actor(d, id);
    // A participant is declared once inside a box, and created only when it is not there yet.
    if (known >= 0 && (create || group >= 0)) return false;
    i32 a = actor_of(d, id);
    if (a < 0) return false;
    Actor *actor = &d->actors[a];
    actor->shape = shape;
    if (label.len)
        actor->label = mermaid_label(d->arena, label);
    else if (alias.len)
        actor->label = mermaid_label(d->arena, alias);
    if (group >= 0) actor->group = group;
    if (create) actor->create_from = (i32)d->event_count;
    return true;
}

typedef struct Arrow {
    const char *token;
    u8 dash, start_mark, end_mark;
} Arrow;

// Longest first, so that "-->>" is not read as "-->" and a ">".
static const Arrow k_arrows[] = {
    {"<<-->>", MERMAID_DASHED, MERMAID_MARK_ARROW, MERMAID_MARK_ARROW},
    {"<<->>", MERMAID_DASH_NONE, MERMAID_MARK_ARROW, MERMAID_MARK_ARROW},
    {"-->>", MERMAID_DASHED, MERMAID_MARK_NONE, MERMAID_MARK_ARROW},
    {"->>", MERMAID_DASH_NONE, MERMAID_MARK_NONE, MERMAID_MARK_ARROW},
    {"--x", MERMAID_DASHED, MERMAID_MARK_NONE, MERMAID_MARK_CROSS},
    {"-x", MERMAID_DASH_NONE, MERMAID_MARK_NONE, MERMAID_MARK_CROSS},
    {"--)", MERMAID_DASHED, MERMAID_MARK_NONE, MERMAID_MARK_OPEN},
    {"-)", MERMAID_DASH_NONE, MERMAID_MARK_NONE, MERMAID_MARK_OPEN},
    {"-->", MERMAID_DASHED, MERMAID_MARK_NONE, MERMAID_MARK_NONE},
    {"->", MERMAID_DASH_NONE, MERMAID_MARK_NONE, MERMAID_MARK_NONE},
};

// A message: "From->>To: text", with + or - before To. False when the line is none.
static bool read_message(Diagram *d, Str line) {
    usize colon = str_find_char(line, ':');
    if (colon == STR_NPOS) return false;
    Str head = str_sub(line, 0, colon);
    for (usize i = 1; i < head.len; i++) {
        if (head.ptr[i] != '-' && head.ptr[i] != '<') continue;
        for (u32 k = 0; k < ARRAY_LEN(k_arrows); k++) {
            Str token = str_from_cstr(k_arrows[k].token);
            if (!str_starts_with(str_sub(head, i, head.len), token)) continue;
            Str from = str_trim(str_sub(head, 0, i));
            Str to = str_trim(str_sub(head, i + token.len, head.len));
            bool activate = to.len && to.ptr[0] == '+', deactivate = to.len && to.ptr[0] == '-';
            if (activate || deactivate) to = str_trim(str_sub(to, 1, to.len));
            i32 a = actor_of(d, from), b = actor_of(d, to);
            if (a < 0 || b < 0) return false;
            Event *e = add_event(d, EV_MESSAGE);
            if (!e) return false;
            Str text = mermaid_rest(line, colon + 1);
            if (str_starts_with(text, S("wrap:")))
                text = mermaid_rest(text, 5);
            else if (str_starts_with(text, S("nowrap:")))
                text = mermaid_rest(text, 7);
            e->from = (u32)a, e->to = (u32)b;
            e->dash = k_arrows[k].dash;
            e->start_mark = k_arrows[k].start_mark;
            e->end_mark = k_arrows[k].end_mark;
            e->activate = activate, e->deactivate = deactivate;
            e->text = mermaid_label(d->arena, text);
            return true;
        }
    }
    return false;
}

// "Note right of A: text", "Note left of A: text", "Note over A: text", "Note over A,B: text".
static bool read_note(Diagram *d, Str line) {
    Str rest = mermaid_rest(line, 4), where, text;
    if (!mermaid_split(rest, S(":"), &where, &text)) return false;
    u8 side;
    if (keyword(where, "over")) {
        side = SIDE_OVER;
        where = mermaid_rest(where, 4);
    } else if (keyword(where, "left") || keyword(where, "right")) {
        side = lower(where.ptr[0]) == 'l' ? SIDE_LEFT : SIDE_RIGHT;
        where = mermaid_rest(where, side == SIDE_LEFT ? 4 : 5);
        if (!keyword(where, "of")) return false;
        where = mermaid_rest(where, 2);
    } else {
        return false;
    }
    Str first = where, second = {0};
    if (side == SIDE_OVER)
        mermaid_split(where, S(","), &first, &second);
    else if (str_find_char(where, ',') != STR_NPOS)
        return false;
    i32 a = actor_of(d, first), b = second.len ? actor_of(d, second) : a;
    if (a < 0 || b < 0) return false;
    Event *e = add_event(d, EV_NOTE);
    if (!e) return false;
    e->side = side, e->from = (u32)a, e->to = (u32)b;
    e->text = mermaid_label(d->arena, text);
    return true;
}

// rgba()'s opacity, or 1.
static f32 alpha_of(Str color) {
    if (!str_starts_with(color, S("rgba(")) && !str_starts_with(color, S("hsla("))) return 1;
    usize comma = STR_NPOS;
    for (usize i = 0; i < color.len; i++)
        if (color.ptr[i] == ',') comma = i;
    f64 a;
    if (comma == STR_NPOS || !mermaid_number(str_sub(color, comma + 1, color.len - 1), &a))
        return 1;
    return (f32)CLAMP(a, 0, 1);
}

// box's color and title: "Aqua Title", "rgb(1, 2, 3) Title", "transparent Title", "Title".
static void read_box(Diagram *d, Str rest, Group *g) {
    *g = (Group){0};
    Str color = {0};
    if (str_starts_with(rest, S("rgb")) || str_starts_with(rest, S("hsl"))) {
        usize close = str_find_char(rest, ')');
        if (close != STR_NPOS) color = str_sub(rest, 0, close + 1);
    } else {
        usize end = 0;
        while (end < rest.len && !blank(rest.ptr[end])) end++;
        color = str_sub(rest, 0, end);
    }
    u32 rgb;
    if (color.len && keyword(color, "transparent")) {
        g->transparent = true;
        rest = mermaid_rest(rest, color.len);
    } else if (color.len && mermaid_color(color, &rgb) && color.ptr[0] != '#') {
        g->has_color = true, g->rgb = rgb, g->alpha = alpha_of(color);
        rest = mermaid_rest(rest, color.len);
    }
    g->title = mermaid_label(d->arena, rest);
}

typedef struct Reader {
    Diagram *d;
    u8 blocks[MAX_DEPTH + 1]; // open blocks; MAX_DEPTH stands for a box
    u32 depth;
    i32 group; // the box being read, or -1
} Reader;

static bool read_statement(Reader *r, Str line) {
    Diagram *d = r->d;
    if (keyword(line, "title") ||
        (line.len > 5 && keyword(str_sub(line, 0, 5), "title") && line.ptr[5] == ':')) {
        Str t = mermaid_rest(line, 5);
        if (t.len && t.ptr[0] == ':') t = mermaid_rest(t, 1);
        d->title = mermaid_label(d->arena, t);
        return true;
    }
    if (mermaid_common_line(line, NULL)) return true;
    if (keyword(line, "end")) {
        if (!r->depth) return false;
        r->depth--;
        if (r->blocks[r->depth] == MAX_DEPTH) {
            r->group = -1;
            return true;
        }
        return add_event(d, EV_END) != NULL;
    }
    bool create = keyword(line, "create");
    Str decl = create ? mermaid_rest(line, 6) : line;
    if (keyword(decl, "participant"))
        return read_participant(d, mermaid_rest(decl, 11), SHAPE_BOX, create, r->group);
    if (keyword(decl, "actor"))
        return read_participant(d, mermaid_rest(decl, 5), SHAPE_ACTOR, create, r->group);
    if (create) return false;
    // A box holds participants and nothing else.
    if (r->group >= 0) return false;
    if (keyword(line, "box")) {
        if (r->depth || d->group_count >= MAX_ACTORS) return false;
        read_box(d, mermaid_rest(line, 3), &d->groups[d->group_count]);
        r->group = (i32)d->group_count++;
        r->blocks[r->depth++] = MAX_DEPTH;
        return true;
    }
    if (keyword(line, "destroy")) {
        i32 a = actor_of(d, mermaid_rest(line, 7));
        if (a < 0 || d->actors[a].destroy_from >= 0) return false;
        d->actors[a].destroy_from = (i32)d->event_count;
        return true;
    }
    if (keyword(line, "activate") || keyword(line, "deactivate")) {
        bool on = lower(line.ptr[0]) == 'a';
        i32 a = actor_of(d, mermaid_rest(line, on ? 8 : 10));
        Event *e = a >= 0 ? add_event(d, on ? EV_ACTIVATE : EV_DEACTIVATE) : NULL;
        if (!e) return false;
        e->from = (u32)a;
        return true;
    }
    if (keyword(line, "autonumber")) {
        Event *e = add_event(d, EV_AUTONUMBER);
        if (!e) return false;
        Str rest = mermaid_rest(line, 10);
        e->numbers = true;
        if (keyword(rest, "off")) {
            e->numbers = false;
            return mermaid_rest(rest, 3).len == 0;
        }
        if (!rest.len) return true;
        usize sp = 0;
        while (sp < rest.len && !blank(rest.ptr[sp])) sp++;
        Str first = str_sub(rest, 0, sp), second = mermaid_rest(rest, sp);
        e->has_start = true;
        e->step = 1;
        if (!mermaid_number(first, &e->start)) return false;
        if (second.len && !mermaid_number(second, &e->step)) return false;
        return fabs(e->start) < 1e9 && fabs(e->step) < 1e9;
    }
    if (keyword(line, "link") || keyword(line, "links") || keyword(line, "properties") ||
        keyword(line, "details"))
        return str_find_char(line, ':') != STR_NPOS;
    if (keyword(line, "note")) return read_note(d, line);
    // The blocks, and the parts of those that have several.
    static const struct {
        const char *word;
        u8 block;  // what it opens, or the block it must be inside
        bool part; // else, and, option
    } k_words[] = {
        {"loop", B_LOOP, false},    {"alt", B_ALT, false},        {"opt", B_OPT, false},
        {"par_over", B_PAR, false}, {"par", B_PAR, false},        {"critical", B_CRITICAL, false},
        {"break", B_BREAK, false},  {"rect", B_RECT, false},      {"else", B_ALT, true},
        {"and", B_PAR, true},       {"option", B_CRITICAL, true},
    };
    for (u32 k = 0; k < ARRAY_LEN(k_words); k++) {
        if (!keyword(line, k_words[k].word)) continue;
        Str rest = mermaid_rest(line, strlen(k_words[k].word));
        u8 block = k_words[k].block;
        if (k_words[k].part) {
            if (!r->depth || r->blocks[r->depth - 1] != block) return false;
            Event *e = add_event(d, EV_ELSE);
            if (!e) return false;
            e->text = mermaid_label(d->arena, rest);
            return true;
        }
        if (r->depth >= MAX_DEPTH) return false;
        Event *e = add_event(d, EV_BLOCK);
        if (!e) return false;
        e->block = block;
        if (block == B_RECT) {
            if (!mermaid_color(rest, &e->rgb)) return false;
            e->alpha = alpha_of(rest);
        } else {
            e->text = mermaid_label(d->arena, rest);
        }
        r->blocks[r->depth++] = block;
        return true;
    }
    return read_message(d, line);
}

// A creation or a destruction takes effect at the next message that involves the participant;
// only a receiver is created, and nothing reaches a participant after it is destroyed.
static bool settle_lifetimes(Diagram *d) {
    for (u32 i = 0; i < d->event_count; i++) {
        const Event *e = &d->events[i];
        if (e->kind != EV_MESSAGE) continue;
        u32 ends[2] = {e->from, e->to};
        for (u32 k = 0; k < 2; k++) {
            Actor *a = &d->actors[ends[k]];
            if (a->dies >= 0 && a->dies < (i32)i) return false;
            if (a->create_from >= 0 && a->born < 0 && (i32)i >= a->create_from) {
                if (k == 0) return false;
                a->born = (i32)i;
            }
            if (a->destroy_from >= 0 && a->dies < 0 && (i32)i >= a->destroy_from) a->dies = (i32)i;
        }
    }
    for (u32 i = 0; i < d->actor_count; i++) {
        const Actor *a = &d->actors[i];
        if ((a->create_from >= 0 && a->born < 0) || (a->destroy_from >= 0 && a->dies < 0))
            return false;
    }
    return true;
}

// The statements of one line, split at ';' except the one that ends an entity (#59;), read in
// turn.
static bool read_line(Reader *r, Str line) {
    usize start = 0;
    for (usize i = 0; i <= line.len; i++) {
        if (i < line.len && (line.ptr[i] == '#' || line.ptr[i] == '&')) {
            usize k = i + 1;
            while (k < line.len && k < i + 10 &&
                   ((line.ptr[k] >= '0' && line.ptr[k] <= '9') ||
                    (lower(line.ptr[k]) >= 'a' && lower(line.ptr[k]) <= 'z')))
                k++;
            if (k > i + 1 && k < line.len && line.ptr[k] == ';') i = k;
            continue;
        }
        if (i < line.len && line.ptr[i] != ';') continue;
        Str part = str_trim(str_sub(line, start, i));
        start = i + 1;
        if (!part.len) continue;
        if (!read_statement(r, part)) return false;
    }
    return true;
}

static bool read_diagram(Diagram *d, const MermaidSource *src) {
    if (src->head.len) return false;
    Reader r = {.d = d, .group = -1};
    for (u32 i = 0; i < src->count; i++)
        if (!read_line(&r, src->lines[i].text)) return false;
    if (r.depth) return false;
    return d->actor_count > 0 && settle_lifetimes(d);
}

// --- layout ---------------------------------------------------------------------------------

typedef struct Layout {
    MermaidScene *s;
    Diagram *d;
    MermaidMetrics m;
    f32 thin, bar_w, header_h, loop_w;
} Layout;

static MermaidSize size_of(const Layout *l, Str label) {
    return mermaid_label_size(l->m, label);
}

static bool boxed_shape(u8 shape) {
    return shape == SHAPE_BOX || shape == SHAPE_DATABASE || shape == SHAPE_COLLECTIONS ||
           shape == SHAPE_QUEUE;
}

// The size of each participant's head: a box around its label, or a symbol above it.
static void size_heads(Layout *l) {
    MermaidMetrics m = l->m;
    l->header_h = 0;
    for (u32 i = 0; i < l->d->actor_count; i++) {
        Actor *a = &l->d->actors[i];
        MermaidSize t = size_of(l, a->label);
        a->w = MAX(t.w + 3 * m.cell_w, 12 * m.cell_w);
        switch (a->shape) {
        case SHAPE_BOX:
            a->head_h = t.h + m.line_h;
            break;
        case SHAPE_DATABASE:
            a->head_h = t.h + m.line_h * 2;
            break;
        case SHAPE_COLLECTIONS:
            a->head_h = t.h + m.line_h * 1.4f;
            break;
        case SHAPE_QUEUE:
            a->head_h = t.h + m.line_h;
            a->w += m.line_h;
            break;
        default:
            a->w = MAX(t.w + m.cell_w, 3 * m.line_h);
            a->head_h = m.line_h * 2.6f + t.h;
            break;
        }
        if (a->born < 0) l->header_h = MAX(l->header_h, a->head_h);
    }
    // The boxes of one row are as high as the highest head.
    for (u32 i = 0; i < l->d->actor_count; i++) {
        Actor *a = &l->d->actors[i];
        if (a->born < 0 && boxed_shape(a->shape)) a->head_h = l->header_h;
    }
}

// Columns: each participant far enough from the one before for both heads, and from any other
// for the labels of the messages and notes between them.
static void place_columns(Layout *l) {
    Diagram *d = l->d;
    MermaidMetrics m = l->m;
    u32 n = d->actor_count;
    f32 group_pad = m.cell_w * 2;
    f32 room[MAX_ACTORS][2] = {{0}}; // the room needed to the left and right of each, alone
    // The room asked for between the middles of i and j, i < j: the most of what is asked.
    f32 *need = arena_alloc_n(d->arena, f32, (usize)n * n);
    memset(need, 0, sizeof(f32) * n * n);
    for (u32 i = 0; i + 1 < n; i++) {
        const Actor *a = &d->actors[i], *b = &d->actors[i + 1];
        f32 gap = (a->w + b->w) * 0.5f + m.gap;
        if (a->group != b->group)
            gap += (a->group >= 0 ? group_pad : 0) + (b->group >= 0 ? group_pad : 0);
        need[i * n + i + 1] = gap;
    }
    bool numbers = false;
    for (u32 k = 0; k < d->event_count; k++) {
        const Event *e = &d->events[k];
        if (e->kind == EV_AUTONUMBER) numbers = e->numbers;
        if (e->kind == EV_MESSAGE) {
            f32 w = size_of(l, e->text).w + 3 * m.cell_w + (numbers ? m.line_h * 1.5f : 0);
            if (e->from == e->to) {
                f32 self = MAX(l->loop_w, w - 2 * m.cell_w) + 2 * m.cell_w;
                room[e->from][1] = MAX(room[e->from][1], self);
                continue;
            }
            u32 i = MIN(e->from, e->to), j = MAX(e->from, e->to);
            need[i * n + j] = MAX(need[i * n + j], w);
        } else if (e->kind == EV_NOTE && e->side != SIDE_OVER) {
            f32 w = size_of(l, e->text).w + 3.5f * m.cell_w + l->bar_w;
            f32 *side = &room[e->from][e->side == SIDE_RIGHT];
            *side = MAX(*side, w);
        } else if (e->kind == EV_NOTE && e->from != e->to) {
            u32 i = MIN(e->from, e->to), j = MAX(e->from, e->to);
            need[i * n + j] = MAX(need[i * n + j], size_of(l, e->text).w + m.cell_w);
        }
    }
    for (u32 i = 0; i + 1 < n; i++)
        need[i * n + i + 1] = MAX(need[i * n + i + 1], MAX(room[i][1], room[i + 1][0]));
    // Settled from left to right: moving j and all after it keeps every need to its left.
    for (u32 j = 1; j < n; j++) {
        f32 x = d->actors[j - 1].x;
        for (u32 i = 0; i < j; i++) x = MAX(x, d->actors[i].x + need[i * n + j]);
        d->actors[j].x = x;
    }
}

// --- what is drawn --------------------------------------------------------------------------

typedef struct Frame {
    f32 x0, x1, y0, y1;
    u8 block;
    Str text;
    u32 rgb;
    f32 alpha;
    u32 first_part, part_count; // its else/and/option lines in Layout's parts
} Frame;

typedef struct Part {
    f32 y;
    Str text;
} Part;

typedef struct Message {
    f32 x0, x1, y;
    const Event *e;
    Str number;
} Message;

typedef struct Note {
    f32 x, y, w, h;
    Str text;
} Note;

typedef struct Bar {
    f32 x, y0, y1;
} Bar;

typedef struct Open {
    u32 frame;
    f32 x0, x1;
    bool any;
} Open;

typedef struct Drawing {
    Frame *frames;
    Part *parts;
    Message *messages;
    Note *notes;
    Bar *bars;
    u32 frame_count, part_count, message_count, note_count, bar_count;
    f32 *born_y, *end_y; // per participant: the top of its head and where its lifeline stops
    f32 bottom;          // the top of the heads at the bottom
    Open open[MAX_DEPTH];
    u32 depth;
} Drawing;

static void touch(Drawing *g, f32 x0, f32 x1) {
    if (!g->depth) return;
    Open *o = &g->open[g->depth - 1];
    if (!o->any) o->x0 = x0, o->x1 = x1, o->any = true;
    o->x0 = MIN(o->x0, x0), o->x1 = MAX(o->x1, x1);
}

// Where a message leaves or reaches a participant, coming from the side `dir` (-1 left, 1 right):
// the edge of its innermost activation bar, or its lifeline.
static f32 edge_x(const Layout *l, const Actor *a, f32 dir) {
    if (!a->depth) return a->x;
    return a->x + (f32)(a->depth - 1) * l->bar_w * 0.5f + dir * l->bar_w * 0.5f;
}

static void open_bar(Actor *a, f32 y) {
    if (a->depth < MAX_ACTIVE) a->open[a->depth] = y;
    a->depth++;
}

static bool close_bar(const Layout *l, Drawing *g, Actor *a, f32 y) {
    if (!a->depth) return false;
    a->depth--;
    if (a->depth >= MAX_ACTIVE) return true;
    f32 y0 = a->open[a->depth];
    g->bars[g->bar_count++] =
        (Bar){a->x + (f32)a->depth * l->bar_w * 0.5f, y0, MAX(y, y0 + l->m.line_h * 0.5f)};
    return true;
}

static Str number_text(Arena *arena, f64 v) {
    return mermaid_number_text(arena, v, 2);
}

// The rows, from the top down: where every message, note, frame and bar goes.
static bool lay_rows(Layout *l, Drawing *g) {
    Diagram *d = l->d;
    MermaidMetrics m = l->m;
    u32 n = d->event_count;
    g->frames = arena_alloc_n(d->arena, Frame, n + 1);
    g->parts = arena_alloc_n(d->arena, Part, n + 1);
    g->messages = arena_alloc_n(d->arena, Message, n + 1);
    g->notes = arena_alloc_n(d->arena, Note, n + 1);
    g->bars = arena_alloc_n(d->arena, Bar, n + MAX_ACTORS * MAX_ACTIVE + 1);
    g->born_y = arena_alloc_n(d->arena, f32, d->actor_count);
    g->end_y = arena_alloc_n(d->arena, f32, d->actor_count);
    for (u32 i = 0; i < d->actor_count; i++) g->born_y[i] = 0, g->end_y[i] = -1;
    f32 y = l->header_h + m.gap * 0.6f, last_arrow = y;
    bool numbers = false;
    f64 number = 1, step = 1;
    for (u32 k = 0; k < n; k++) {
        const Event *e = &d->events[k];
        switch (e->kind) {
        case EV_AUTONUMBER:
            numbers = e->numbers;
            if (e->has_start) number = e->start, step = e->step;
            break;
        case EV_ACTIVATE:
            open_bar(&d->actors[e->from], last_arrow);
            break;
        case EV_DEACTIVATE:
            if (!close_bar(l, g, &d->actors[e->from], last_arrow)) return false;
            break;
        case EV_MESSAGE: {
            Actor *a = &d->actors[e->from], *b = &d->actors[e->to];
            MermaidSize t = size_of(l, e->text);
            bool self = e->from == e->to;
            f32 arrow = y + t.h + m.line_h * 0.3f;
            f32 head = 0; // half the head drawn on this row, if any
            if (b->born == (i32)k) head = MAX(head, b->head_h * 0.5f);
            if (a->dies == (i32)k || b->dies == (i32)k)
                head = MAX(head, MAX(a->dies == (i32)k ? a->head_h : 0,
                                     b->dies == (i32)k ? b->head_h : 0) *
                                     0.5f);
            arrow = MAX(arrow, y + head + m.line_h * 0.25f);
            if (b->born == (i32)k) g->born_y[e->to] = arrow - b->head_h * 0.5f;
            Message *msg = &g->messages[g->message_count++];
            msg->e = e;
            msg->y = arrow;
            if (numbers) msg->number = number_text(d->arena, number);
            number += step;
            if (self) {
                msg->x0 = msg->x1 = edge_x(l, a, 1);
                touch(g, a->x, msg->x0 + MAX(l->loop_w, t.w + m.cell_w) + m.cell_w);
                y = arrow + m.line_h * 1.2f + m.gap * 0.6f;
            } else {
                f32 dir = b->x > a->x ? 1 : -1;
                if (e->activate) open_bar(b, arrow);
                msg->x0 = edge_x(l, a, dir);
                msg->x1 = edge_x(l, b, -dir);
                // A head drawn on this row is where the arrow stops.
                if (b->born == (i32)k || b->dies == (i32)k) msg->x1 = b->x - dir * b->w * 0.5f;
                if (a->dies == (i32)k) msg->x0 = a->x + dir * a->w * 0.5f;
                touch(g, MIN(a->x, b->x), MAX(a->x, b->x));
                y = arrow + MAX(m.gap * 0.6f, head + m.line_h * 0.25f);
            }
            if (self && e->activate) open_bar(b, arrow + m.line_h * 1.2f);
            if (e->deactivate && !close_bar(l, g, a, arrow)) return false;
            if (a->dies == (i32)k) g->end_y[e->from] = arrow - a->head_h * 0.5f;
            if (b->dies == (i32)k) g->end_y[e->to] = arrow - b->head_h * 0.5f;
            last_arrow = self ? arrow + m.line_h * 1.2f : arrow;
            break;
        }
        case EV_NOTE: {
            const Actor *a = &d->actors[e->from], *b = &d->actors[e->to];
            MermaidSize t = size_of(l, e->text);
            f32 w = t.w + 2 * m.cell_w, h = t.h + m.line_h * 0.6f, x;
            if (e->side == SIDE_RIGHT) {
                x = edge_x(l, a, 1) + m.cell_w * 0.5f;
            } else if (e->side == SIDE_LEFT) {
                x = edge_x(l, a, -1) - m.cell_w * 0.5f - w;
            } else {
                f32 x0 = MIN(a->x, b->x), x1 = MAX(a->x, b->x);
                if (e->from != e->to) x0 -= m.cell_w * 3, x1 += m.cell_w * 3;
                w = MAX(w, x1 - x0);
                x = (x0 + x1 - w) * 0.5f;
            }
            y += m.line_h * 0.2f;
            g->notes[g->note_count++] = (Note){x, y, w, h, e->text};
            touch(g, x, x + w);
            y += h + m.gap * 0.5f;
            break;
        }
        case EV_BLOCK: {
            Frame *f = &g->frames[g->frame_count];
            *f = (Frame){.block = e->block,
                         .text = e->text,
                         .rgb = e->rgb,
                         .alpha = e->alpha,
                         .first_part = g->part_count};
            y += m.line_h * 0.4f;
            f->y0 = y;
            if (e->block != B_RECT)
                y += MAX(m.line_h * 1.3f, size_of(l, e->text).h) + m.line_h * 0.4f;
            else
                y += m.line_h * 0.4f;
            g->open[g->depth++] = (Open){g->frame_count++, 0, 0, false};
            break;
        }
        case EV_ELSE: {
            y += m.line_h * 0.3f;
            g->parts[g->part_count++] = (Part){y, e->text};
            g->frames[g->open[g->depth - 1].frame].part_count++;
            y += MAX(m.line_h, size_of(l, e->text).h) + m.line_h * 0.5f;
            break;
        }
        case EV_END: {
            Open o = g->open[--g->depth];
            Frame *f = &g->frames[o.frame];
            if (!o.any) {
                // An empty block spans every participant.
                const Actor *first = &d->actors[0], *last = &d->actors[d->actor_count - 1];
                o.x0 = first->x, o.x1 = last->x;
            }
            f32 margin = m.cell_w * 1.5f;
            f->x0 = o.x0 - margin, f->x1 = o.x1 + margin;
            // Wide enough for its tab and condition, and for those of its parts.
            f32 need = size_of(l, str_from_cstr(k_blocks[f->block])).w + size_of(l, f->text).w +
                       m.cell_w * 7;
            for (u32 p = 0; p < f->part_count; p++)
                need = MAX(need, size_of(l, g->parts[f->first_part + p].text).w + m.cell_w * 4);
            if (f->x1 - f->x0 < need) {
                f32 grow = (need - (f->x1 - f->x0)) * 0.5f;
                f->x0 -= grow, f->x1 += grow;
            }
            y += m.line_h * 0.4f;
            f->y1 = y;
            y += m.line_h * 0.4f;
            touch(g, f->x0, f->x1);
            break;
        }
        }
    }
    // Activations still open run to the end.
    for (u32 i = 0; i < d->actor_count; i++)
        while (d->actors[i].depth) close_bar(l, g, &d->actors[i], y);
    g->bottom = y + m.gap * 0.4f;
    for (u32 i = 0; i < d->actor_count; i++)
        if (g->end_y[i] < 0) g->end_y[i] = g->bottom;
    return true;
}

// --- painting -------------------------------------------------------------------------------

static void paint_head(Layout *l, const Actor *a, f32 top) {
    MermaidScene *s = l->s;
    MermaidMetrics m = l->m;
    MermaidPaint page = mermaid_paint(MERMAID_TONE_PAGE), fill = mermaid_paint(MERMAID_TONE_NODE),
                 edge = mermaid_paint(MERMAID_TONE_EDGE), none = mermaid_paint(MERMAID_TONE_NONE),
                 text = mermaid_paint(MERMAID_TONE_TEXT);
    f32 stroke = MAX(l->thin, 1.25f), x0 = a->x - a->w * 0.5f, w = a->w, h = a->head_h;
    MermaidSize t = size_of(l, a->label);
    f32 cx = a->x;
    switch (a->shape) {
    case SHAPE_BOX:
        mermaid_rect(s, x0, top, w, h, page, none, 0, m.line_h * 0.2f);
        mermaid_rect(s, x0, top, w, h, fill, edge, stroke, m.line_h * 0.2f);
        mermaid_label_at(s, cx, top + h * 0.5f, a->label, MERMAID_CENTER, 0, text);
        return;
    case SHAPE_DATABASE: {
        f32 cap = m.line_h * 0.8f;
        mermaid_rect(s, x0, top + cap * 0.5f, w, h - cap, page, none, 0, 0);
        mermaid_ellipse(s, x0, top + h - cap, w, cap, fill, edge, stroke);
        mermaid_rect(s, x0, top + cap * 0.5f, w, h - cap, fill, none, 0, 0);
        mermaid_segment(s, x0, top + cap * 0.5f, x0, top + h - cap * 0.5f, edge, stroke,
                        MERMAID_DASH_NONE);
        mermaid_segment(s, x0 + w, top + cap * 0.5f, x0 + w, top + h - cap * 0.5f, edge, stroke,
                        MERMAID_DASH_NONE);
        mermaid_ellipse(s, x0, top, w, cap, fill, edge, stroke);
        mermaid_label_at(s, cx, top + h * 0.5f + cap * 0.25f, a->label, MERMAID_CENTER, 0, text);
        return;
    }
    case SHAPE_COLLECTIONS: {
        f32 off = m.line_h * 0.3f;
        mermaid_rect(s, x0 + off, top, w - off, h - off, page, none, 0, 0);
        mermaid_rect(s, x0 + off, top, w - off, h - off, fill, edge, stroke, 0);
        mermaid_rect(s, x0, top + off, w - off, h - off, page, none, 0, 0);
        mermaid_rect(s, x0, top + off, w - off, h - off, fill, edge, stroke, 0);
        mermaid_label_at(s, cx - off * 0.5f, top + off + (h - off) * 0.5f, a->label, MERMAID_CENTER,
                         0, text);
        return;
    }
    case SHAPE_QUEUE: {
        f32 cap = m.line_h * 0.7f;
        mermaid_rect(s, x0 + cap * 0.5f, top, w - cap, h, page, none, 0, 0);
        mermaid_rect(s, x0 + cap * 0.5f, top, w - cap, h, fill, none, 0, 0);
        mermaid_ellipse(s, x0, top, cap, h, fill, edge, stroke);
        mermaid_segment(s, x0 + cap * 0.5f, top, x0 + w - cap * 0.5f, top, edge, stroke,
                        MERMAID_DASH_NONE);
        mermaid_segment(s, x0 + cap * 0.5f, top + h, x0 + w - cap * 0.5f, top + h, edge, stroke,
                        MERMAID_DASH_NONE);
        mermaid_ellipse(s, x0 + w - cap, top, cap, h, fill, edge, stroke);
        mermaid_label_at(s, cx - cap * 0.25f, top + h * 0.5f, a->label, MERMAID_CENTER, 0, text);
        return;
    }
    default:
        break;
    }
    // A symbol above the label.
    f32 sym = m.line_h * 2.2f, r = m.line_h * 0.75f, sy = top + m.line_h * 0.2f;
    f32 my = sy + sym * 0.5f;
    if (a->shape == SHAPE_ACTOR) {
        f32 head = sym * 0.2f;
        mermaid_ellipse(s, cx - head, sy, 2 * head, 2 * head, fill, edge, stroke);
        f32 neck = sy + 2 * head, hip = sy + sym * 0.68f;
        mermaid_segment(s, cx, neck, cx, hip, edge, stroke, MERMAID_DASH_NONE);
        mermaid_segment(s, cx - sym * 0.28f, neck + sym * 0.12f, cx + sym * 0.28f,
                        neck + sym * 0.12f, edge, stroke, MERMAID_DASH_NONE);
        MermaidPoint legs[3] = {
            {cx - sym * 0.24f, sy + sym}, {cx, hip}, {cx + sym * 0.24f, sy + sym}};
        mermaid_line(s, legs, 3, edge, stroke, MERMAID_DASH_NONE);
    } else {
        mermaid_ellipse(s, cx - r, my - r, 2 * r, 2 * r, page, none, 0);
        mermaid_ellipse(s, cx - r, my - r, 2 * r, 2 * r, fill, edge, stroke);
        if (a->shape == SHAPE_BOUNDARY) {
            f32 bx = cx - r - m.line_h * 0.6f;
            mermaid_segment(s, bx, my - r, bx, my + r, edge, stroke, MERMAID_DASH_NONE);
            mermaid_segment(s, bx, my, cx - r, my, edge, stroke, MERMAID_DASH_NONE);
        } else if (a->shape == SHAPE_CONTROL) {
            f32 k = r * 0.45f;
            MermaidPoint p[3] = {
                {cx - k, my - r - k}, {cx + k * 0.6f, my - r}, {cx - k, my - r + k}};
            mermaid_line(s, p, 3, edge, stroke, MERMAID_DASH_NONE);
        } else { // entity
            mermaid_segment(s, cx - r, my + r, cx + r, my + r, edge, stroke, MERMAID_DASH_NONE);
        }
    }
    mermaid_label_at(s, cx, sy + sym + m.line_h * 0.2f + t.h * 0.5f, a->label, MERMAID_CENTER, 0,
                     text);
}

static void paint_frames(Layout *l, Drawing *g, bool bands) {
    MermaidScene *s = l->s;
    MermaidMetrics m = l->m;
    MermaidPaint dim = mermaid_paint(MERMAID_TONE_DIM), none = mermaid_paint(MERMAID_TONE_NONE),
                 text = mermaid_paint(MERMAID_TONE_TEXT);
    for (u32 i = 0; i < g->frame_count; i++) {
        const Frame *f = &g->frames[i];
        if ((f->block == B_RECT) != bands) continue;
        if (bands) {
            MermaidPaint fill = mermaid_rgb(f->rgb);
            fill.alpha = f->alpha;
            mermaid_rect(s, f->x0, f->y0, f->x1 - f->x0, f->y1 - f->y0, fill, none, 0, 0);
            continue;
        }
        mermaid_rect(s, f->x0, f->y0, f->x1 - f->x0, f->y1 - f->y0, none, dim, l->thin, 0);
        Str word = str_from_cstr(k_blocks[f->block]);
        f32 tab_w = size_of(l, word).w + m.cell_w * 2, tab_h = m.line_h * 1.3f;
        MermaidPoint tab[5] = {{f->x0, f->y0},
                               {f->x0 + tab_w, f->y0},
                               {f->x0 + tab_w, f->y0 + tab_h * 0.6f},
                               {f->x0 + tab_w - tab_h * 0.4f, f->y0 + tab_h},
                               {f->x0, f->y0 + tab_h}};
        mermaid_polygon(s, tab, 5, mermaid_paint(MERMAID_TONE_NODE), dim, l->thin);
        mermaid_text(s, f->x0 + m.cell_w, f->y0 + (tab_h - m.line_h) * 0.5f, word, MERMAID_LEFT,
                     MERMAID_BOLD, text);
        if (f->text.len) {
            Str cond = str_fmt(s->arena, "[%.*s]", STR_ARG(f->text));
            MermaidSize t = size_of(l, cond);
            f32 cx = MAX((f->x0 + f->x1) * 0.5f, f->x0 + tab_w + m.cell_w + t.w * 0.5f);
            mermaid_label_at(s, cx, f->y0 + m.line_h * 0.15f + t.h * 0.5f, cond, MERMAID_CENTER, 0,
                             text);
        }
        for (u32 p = 0; p < f->part_count; p++) {
            const Part *part = &g->parts[f->first_part + p];
            mermaid_segment(s, f->x0, part->y, f->x1, part->y, dim, l->thin, MERMAID_DASHED);
            if (!part->text.len) continue;
            Str cond = str_fmt(s->arena, "[%.*s]", STR_ARG(part->text));
            MermaidSize t = size_of(l, cond);
            mermaid_label_at(s, (f->x0 + f->x1) * 0.5f, part->y + m.line_h * 0.15f + t.h * 0.5f,
                             cond, MERMAID_CENTER, 0, text);
        }
    }
}

static void paint_message(Layout *l, const Message *msg) {
    MermaidScene *s = l->s;
    MermaidMetrics m = l->m;
    const Event *e = msg->e;
    MermaidPaint ink = mermaid_paint(MERMAID_TONE_TEXT), text = ink;
    MermaidSize t = size_of(l, e->text);
    f32 label_bottom = msg->y - m.line_h * 0.25f;
    f32 r = msg->number.len
                ? MAX(m.line_h * 0.55f, mermaid_text_width(m, msg->number) * 0.5f + m.cell_w * 0.3f)
                : 0;
    if (e->from == e->to) {
        f32 x = msg->x0, w = l->loop_w, h = m.line_h * 1.2f;
        MermaidPoint p[4] = {{x, msg->y}, {x + w, msg->y}, {x + w, msg->y + h}, {x, msg->y + h}};
        mermaid_link(s, p, 4, e->start_mark, e->end_mark, ink, l->thin, e->dash);
        // Beside its number, when it has one.
        mermaid_label_at(s, x + r + m.cell_w * 0.5f, label_bottom - t.h * 0.5f, e->text,
                         MERMAID_LEFT, 0, text);
    } else {
        MermaidPoint p[2] = {{msg->x0, msg->y}, {msg->x1, msg->y}};
        mermaid_link(s, p, 2, e->start_mark, e->end_mark, ink, l->thin, e->dash);
        mermaid_label_at(s, (msg->x0 + msg->x1) * 0.5f, label_bottom - t.h * 0.5f, e->text,
                         MERMAID_CENTER, 0, text);
    }
    if (msg->number.len) {
        mermaid_rect(s, msg->x0 - r, msg->y - r, 2 * r, 2 * r, mermaid_paint(MERMAID_TONE_EDGE),
                     mermaid_paint(MERMAID_TONE_NONE), 0, r);
        mermaid_text(s, msg->x0, msg->y - m.line_h * 0.5f, msg->number, MERMAID_CENTER,
                     MERMAID_BOLD, mermaid_paint(MERMAID_TONE_PAGE));
    }
}

static void paint(Layout *l, Drawing *g) {
    MermaidScene *s = l->s;
    MermaidMetrics m = l->m;
    Diagram *d = l->d;
    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), grid = mermaid_paint(MERMAID_TONE_GRID),
                 dim = mermaid_paint(MERMAID_TONE_DIM);
    // Boxes around participants, under everything.
    f32 group_top = 0;
    bool any_title = false;
    for (u32 i = 0; i < d->group_count; i++) any_title |= d->groups[i].title.len > 0;
    group_top = -(any_title ? m.line_h * 1.6f : m.cell_w);
    for (u32 gi = 0; gi < d->group_count; gi++) {
        const Group *grp = &d->groups[gi];
        f32 x0 = 0, x1 = 0, bottom = 0;
        bool any = false;
        for (u32 i = 0; i < d->actor_count; i++) {
            const Actor *a = &d->actors[i];
            if (a->group != (i32)gi) continue;
            f32 end = g->end_y[i] + a->head_h;
            if (!any) x0 = a->x - a->w * 0.5f, x1 = a->x + a->w * 0.5f, bottom = end, any = true;
            x0 = MIN(x0, a->x - a->w * 0.5f), x1 = MAX(x1, a->x + a->w * 0.5f);
            bottom = MAX(bottom, end);
        }
        if (!any) continue;
        f32 pad = m.cell_w * 1.5f;
        MermaidPaint fill = mermaid_paint(MERMAID_TONE_GROUP);
        if (grp->has_color) fill = mermaid_rgb(grp->rgb), fill.alpha = grp->alpha;
        if (grp->transparent) fill = mermaid_paint(MERMAID_TONE_NONE);
        mermaid_rect(s, x0 - pad, group_top, x1 - x0 + 2 * pad, bottom + pad - group_top, fill,
                     grid, l->thin, 0);
        if (grp->title.len)
            mermaid_label_at(s, (x0 + x1) * 0.5f, group_top + m.line_h * 0.8f, grp->title,
                             MERMAID_CENTER, MERMAID_BOLD, mermaid_paint(MERMAID_TONE_TEXT));
    }
    paint_frames(l, g, true);
    for (u32 i = 0; i < d->actor_count; i++) {
        const Actor *a = &d->actors[i];
        f32 top = g->born_y[i] + a->head_h;
        if (g->end_y[i] > top)
            mermaid_segment(s, a->x, top, a->x, g->end_y[i], grid, l->thin, MERMAID_DASHED);
    }
    for (u32 i = 0; i < g->bar_count; i++) {
        const Bar *b = &g->bars[i];
        mermaid_rect(s, b->x - l->bar_w * 0.5f, b->y0, l->bar_w, b->y1 - b->y0,
                     mermaid_paint(MERMAID_TONE_GROUP), dim, l->thin, 0);
    }
    paint_frames(l, g, false);
    for (u32 i = 0; i < g->message_count; i++) paint_message(l, &g->messages[i]);
    for (u32 i = 0; i < g->note_count; i++) {
        const Note *note = &g->notes[i];
        mermaid_rect(s, note->x, note->y, note->w, note->h, mermaid_paint(MERMAID_TONE_PAGE), none,
                     0, 0);
        mermaid_rect(s, note->x, note->y, note->w, note->h, mermaid_paint(MERMAID_TONE_NOTE), dim,
                     l->thin, 0);
        mermaid_label_at(s, note->x + note->w * 0.5f, note->y + note->h * 0.5f, note->text,
                         MERMAID_CENTER, 0, mermaid_paint(MERMAID_TONE_TEXT));
    }
    for (u32 i = 0; i < d->actor_count; i++) {
        const Actor *a = &d->actors[i];
        paint_head(l, a, g->born_y[i]);
        paint_head(l, a, g->end_y[i]);
    }
}

bool mermaid_draw_sequence(MermaidScene *s, const MermaidSource *src) {
    Diagram *d = arena_alloc(s->arena, Diagram);
    *d = (Diagram){.arena = s->arena, .title = src->title};
    d->events = arena_alloc_n(s->arena, Event, MAX_EVENTS);
    if (!read_diagram(d, src)) return false;
    MermaidMetrics m = s->m;
    Layout l = {.s = s, .d = d, .m = m};
    l.thin = MAX(1, roundf(m.line_h / 13));
    l.bar_w = m.cell_w * 1.25f;
    l.loop_w = m.cell_w * 4;
    size_heads(&l);
    place_columns(&l);
    Drawing g = {0};
    if (!lay_rows(&l, &g)) return false;
    paint(&l, &g);
    mermaid_finish(s, d->title);
    return true;
}
