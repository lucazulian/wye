#include "test.h"

#include "text/mermaid.h"

#include <math.h>
#include <string.h>

// Sequence diagrams, user journeys, timelines and git graphs, drawn through mermaid_draw.

static const MermaidMetrics k_m = {8, 16, 24};

static bool draw(Arena *arena, const char *source, MermaidScene *s) {
    return mermaid_draw(arena, str_from_cstr(source), k_m, s);
}

// The n-th text item that reads `text`, or NULL.
static const MermaidItem *text_n(const MermaidScene *s, const char *text, u32 n) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_TEXT && str_eq(it->text, str_from_cstr(text)) && !n--)
            return it;
    }
    return NULL;
}

static const MermaidItem *text_of(const MermaidScene *s, const char *text) {
    return text_n(s, text, 0);
}

static u32 count_texts(const MermaidScene *s, const char *text) {
    u32 n = 0;
    while (text_n(s, text, n)) n++;
    return n;
}

static u32 count_kind(const MermaidScene *s, u8 kind, u8 tone) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        u8 t = kind == MERMAID_ITEM_LINE ? it->stroke.tone : it->fill.tone;
        n += it->kind == kind && (tone == MERMAID_TONE_NONE || t == tone);
    }
    return n;
}

// The level line (two points at one y) whose y is closest below `y`.
static const MermaidItem *line_below(const MermaidScene *s, f32 y) {
    const MermaidItem *best = NULL;
    f32 best_y = 1e9f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count != 2) continue;
        MermaidPoint a = s->points[it->first], b = s->points[it->first + 1];
        if (fabsf(a.y - b.y) > 0.01f || a.y <= y || a.y >= best_y) continue;
        best = it, best_y = a.y;
    }
    return best;
}

static bool refused(const char *source) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    bool ok = draw(arena, source, &s);
    arena_free(arena);
    return !ok;
}

// What an item covers.
typedef struct Box {
    f32 x0, y0, x1, y1;
} Box;

static Box box_of(const MermaidScene *s, const MermaidItem *it) {
    if (it->kind == MERMAID_ITEM_RECT) return (Box){it->x, it->y, it->x + it->w, it->y + it->h};
    if (it->kind == MERMAID_ITEM_TEXT) {
        f32 x = it->align == MERMAID_CENTER  ? it->x - it->w * 0.5f
                : it->align == MERMAID_RIGHT ? it->x - it->w
                                             : it->x;
        return (Box){x, it->y, x + it->w, it->y + it->h};
    }
    Box b = {1e9f, 1e9f, -1e9f, -1e9f};
    for (u32 k = 0; k < it->count; k++) {
        MermaidPoint q = s->points[it->first + k];
        b.x0 = MIN(b.x0, q.x), b.y0 = MIN(b.y0, q.y), b.x1 = MAX(b.x1, q.x), b.y1 = MAX(b.y1, q.y);
    }
    return b;
}

static bool box_in(Box in, Box out) {
    return in.x0 >= out.x0 - 0.5f && in.y0 >= out.y0 - 0.5f && in.x1 <= out.x1 + 0.5f &&
           in.y1 <= out.y1 + 0.5f;
}

static bool boxes_apart(Box a, Box b) {
    return a.x1 <= b.x0 + 0.5f || b.x1 <= a.x0 + 0.5f || a.y1 <= b.y0 + 0.5f || b.y1 <= a.y0 + 0.5f;
}

// No two texts of the picture overlap.
static bool texts_apart(const MermaidScene *s) {
    for (u32 i = 0; i < s->item_count; i++) {
        if (s->items[i].kind != MERMAID_ITEM_TEXT) continue;
        for (u32 k = 0; k < i; k++)
            if (s->items[k].kind == MERMAID_ITEM_TEXT &&
                !boxes_apart(box_of(s, &s->items[i]), box_of(s, &s->items[k])))
                return false;
    }
    return true;
}

// The smallest rectangle filled with `tone` around a text, or NULL.
static const MermaidItem *rect_around(const MermaidScene *s, const MermaidItem *text, u8 tone) {
    const MermaidItem *best = NULL;
    for (u32 i = 0; text && i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != tone ||
            !box_in(box_of(s, text), box_of(s, it)))
            continue;
        if (!best || it->w * it->h < best->w * best->h) best = it;
    }
    return best;
}

static f32 center_x(Box b) {
    return (b.x0 + b.x1) * 0.5f;
}

static f32 center_y(Box b) {
    return (b.y0 + b.y1) * 0.5f;
}

// --- sequence ---------------------------------------------------------------------------------

TEST(mermaid_sequence_a_message_goes_from_one_lifeline_to_the_other) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "sequenceDiagram\n  Alice->>Bob: Hello Bob\n", &s));
    CHECK(!strcmp(s.kind, "sequence"));
    // Each participant's head is drawn on top and again at the bottom.
    CHECK_EQ(count_texts(&s, "Alice"), 2);
    CHECK_EQ(count_texts(&s, "Bob"), 2);
    const MermaidItem *alice = text_of(&s, "Alice"), *bob = text_of(&s, "Bob"),
                      *label = text_of(&s, "Hello Bob"), *alice_low = text_n(&s, "Alice", 1);
    CHECK(alice && bob && label && alice_low);
    if (alice && bob && label && alice_low) {
        CHECK(alice->x < bob->x);
        CHECK(label->x > alice->x && label->x < bob->x);
        CHECK(label->y > alice->y && label->y < alice_low->y);
        // The arrow under its label, from Alice's lifeline toward Bob's.
        const MermaidItem *arrow = line_below(&s, label->y + label->h * 0.5f);
        CHECK(arrow != NULL);
        if (arrow) {
            MermaidPoint a = s.points[arrow->first], b = s.points[arrow->first + 1];
            CHECK(fabsf(a.x - alice->x) < 0.5f);
            CHECK(b.x > bob->x - k_m.line_h && b.x <= bob->x);
            CHECK(a.y < alice_low->y);
            CHECK_EQ(arrow->dash, MERMAID_DASH_NONE);
        }
        // A filled head at its end.
        CHECK_EQ(count_kind(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_TEXT), 1);
    }
    arena_free(arena);
}

TEST(mermaid_sequence_participants_come_in_the_order_they_appear) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "sequenceDiagram\n participant C\n B->>A: x\n A->>C: y\n", &s));
    const MermaidItem *a = text_of(&s, "A"), *b = text_of(&s, "B"), *c = text_of(&s, "C");
    CHECK(a && b && c);
    if (a && b && c) CHECK(c->x < b->x && b->x < a->x);
    arena_free(arena);
}

TEST(mermaid_sequence_an_alias_is_shown_instead_of_the_id) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n participant A as Alice<br>Smith\n actor B as Bob\n"
               " participant C@{ \"type\": \"boundary\", \"alias\": \"Public API\" }\n A->>B: hi\n",
               &s));
    CHECK_EQ(count_texts(&s, "Alice"), 2);
    CHECK_EQ(count_texts(&s, "Smith"), 2);
    CHECK_EQ(count_texts(&s, "Bob"), 2);
    CHECK_EQ(count_texts(&s, "Public API"), 2);
    CHECK(!text_of(&s, "A") && !text_of(&s, "C"));
    arena_free(arena);
}

TEST(mermaid_sequence_a_wide_label_pushes_the_columns_apart) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    const char *label = "a message with a rather long label that is wider than any head";
    Str source = str_fmt(arena, "sequenceDiagram\n A->>B: x\n B->>C: %s\n", label);
    CHECK(mermaid_draw(arena, source, k_m, &s));
    const MermaidItem *a = text_of(&s, "A"), *b = text_of(&s, "B"), *c = text_of(&s, "C"),
                      *l = text_of(&s, label);
    CHECK(a && b && c && l);
    if (a && b && c && l) {
        CHECK(c->x - b->x >= l->w);
        CHECK(b->x - a->x < l->w);
        CHECK(l->x - l->w * 0.5f > b->x && l->x + l->w * 0.5f < c->x);
    }
    arena_free(arena);
}

TEST(mermaid_sequence_every_arrow_has_its_line_and_its_end) {
    static const struct {
        const char *arrow;
        u8 dash;
        u32 polygons, lines; // filled heads; lines beside the arrow's own
    } k_cases[] = {
        {"->", MERMAID_DASH_NONE, 0, 0},    {"-->", MERMAID_DASHED, 0, 0},
        {"->>", MERMAID_DASH_NONE, 1, 0},   {"-->>", MERMAID_DASHED, 1, 0},
        {"<<->>", MERMAID_DASH_NONE, 2, 0}, {"<<-->>", MERMAID_DASHED, 2, 0},
        {"-x", MERMAID_DASH_NONE, 0, 2},    {"--x", MERMAID_DASHED, 0, 2},
        {"-)", MERMAID_DASH_NONE, 0, 1},    {"--)", MERMAID_DASHED, 0, 1},
    };
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        Arena *arena = arena_new(KB(64));
        MermaidScene s;
        Str source = str_fmt(arena, "sequenceDiagram\n A%sB: m\n", k_cases[i].arrow);
        CHECK(mermaid_draw(arena, source, k_m, &s));
        const MermaidItem *m = text_of(&s, "m");
        const MermaidItem *arrow = m ? line_below(&s, m->y + m->h * 0.5f) : NULL;
        CHECK(arrow != NULL);
        if (arrow) CHECK_EQ(arrow->dash, k_cases[i].dash);
        CHECK_EQ(count_kind(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_TEXT), k_cases[i].polygons);
        // Lines in the message's ink: the arrow, and the strokes of a cross or an open head.
        CHECK_EQ(count_kind(&s, MERMAID_ITEM_LINE, MERMAID_TONE_TEXT), 1 + k_cases[i].lines);
        arena_free(arena);
    }
}

TEST(mermaid_sequence_a_message_to_oneself_is_a_loop) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "sequenceDiagram\n A->>A: think\n A->>B: go\n", &s));
    const MermaidItem *loop = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 4) loop = &s.items[i];
    const MermaidItem *a = text_of(&s, "A"), *think = text_of(&s, "think");
    CHECK(loop && a && think);
    if (loop && a && think) {
        MermaidPoint p0 = s.points[loop->first], p1 = s.points[loop->first + 1],
                     p3 = s.points[loop->first + 3];
        CHECK(fabsf(p0.x - a->x) < 0.5f);
        CHECK(p1.x > p0.x);
        CHECK(p3.y > p0.y);
        CHECK(think->y < p0.y);
        CHECK(think->x > a->x);
    }
    arena_free(arena);
}

// The activation bars: rectangles of the group's tone, narrower than a head.
static u32 count_bars(const MermaidScene *s) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_GROUP &&
             it->w < k_m.cell_w * 2;
    }
    return n;
}

TEST(mermaid_sequence_activations_are_bars_on_the_lifeline) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n A->>+B: one\n B->>+B: two\n B-->>-A: three\n"
               " activate A\n A->>B: four\n deactivate A\n B-->>-A: five\n",
               &s));
    CHECK_EQ(count_bars(&s), 3);
    const MermaidItem *b = text_of(&s, "B");
    const MermaidItem *inner = NULL, *outer = NULL;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_GROUP) continue;
        if (b && fabsf(it->x + it->w * 0.5f - b->x) < 0.5f)
            outer = it;
        else if (b && it->x + it->w * 0.5f > b->x)
            inner = it;
    }
    // The nested one is shifted to the right, within the outer one's run.
    CHECK(outer && inner);
    if (outer && inner) CHECK(inner->y >= outer->y && inner->y + inner->h <= outer->y + outer->h);
    arena_free(arena);
}

TEST(mermaid_sequence_deactivating_what_is_not_active_is_refused) {
    CHECK(refused("sequenceDiagram\n A->>B: x\n deactivate B\n"));
    CHECK(refused("sequenceDiagram\n A->>-B: x\n"));
    CHECK(!refused("sequenceDiagram\n A->>+B: x\n deactivate B\n"));
}

TEST(mermaid_sequence_notes_go_beside_or_over_their_participants) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n participant A\n participant B\n participant C\n"
               " Note right of A: r\n Note left of C: l\n Note over A,C: o\n Note over B: b\n",
               &s));
    const MermaidItem *a = text_of(&s, "A"), *b = text_of(&s, "B"), *c = text_of(&s, "C"),
                      *r = text_of(&s, "r"), *l = text_of(&s, "l"), *o = text_of(&s, "o"),
                      *bo = text_of(&s, "b");
    CHECK(a && b && c && r && l && o && bo);
    if (a && b && c && r && l && o && bo) {
        CHECK(r->x > a->x && r->x < b->x);
        CHECK(l->x < c->x && l->x > b->x);
        CHECK(fabsf(o->x - (a->x + c->x) * 0.5f) < 1);
        CHECK(fabsf(bo->x - b->x) < 1);
        CHECK(r->y < l->y && l->y < o->y && o->y < bo->y);
    }
    CHECK_EQ(count_kind(&s, MERMAID_ITEM_RECT, MERMAID_TONE_NOTE), 4);
    // The note over A and C is as wide as the room between them.
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_NOTE && o && a && c &&
            it->y < o->y && it->y + it->h > o->y)
            CHECK(it->x < a->x && it->x + it->w > c->x);
    }
    CHECK(refused("sequenceDiagram\n Note sideways of A: x\n"));
    CHECK(refused("sequenceDiagram\n Note right of A,B: x\n"));
    CHECK(refused("sequenceDiagram\n Note right A: x\n"));
    arena_free(arena);
}

TEST(mermaid_sequence_blocks_are_frames_with_their_keyword_and_condition) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n loop Every minute\n  A->>B: ping\n  alt is ok\n"
               "   B->>A: pong\n  else is down\n   B->>A: error\n  end\n end\n"
               " opt maybe\n A->>B: o\n end\n par one\n A->>B: p\n and two\n A->>B: q\n end\n"
               " critical c\n A->>B: r\n option d\n A->>B: s\n end\n break b\n A->>B: t\n end\n",
               &s));
    static const char *const k_words[] = {"loop", "alt", "opt", "par", "critical", "break"};
    for (u32 i = 0; i < ARRAY_LEN(k_words); i++) {
        const MermaidItem *w = text_of(&s, k_words[i]);
        CHECK(w != NULL);
        if (w) CHECK(w->font & MERMAID_BOLD);
    }
    static const char *const k_conditions[] = {
        "[Every minute]", "[is ok]", "[is down]", "[maybe]", "[one]", "[two]", "[c]", "[d]", "[b]"};
    for (u32 i = 0; i < ARRAY_LEN(k_conditions); i++) CHECK(text_of(&s, k_conditions[i]) != NULL);
    // The inner frame inside the outer one.
    const MermaidItem *frames[2] = {NULL, NULL};
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 2; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_NONE &&
            it->stroke.tone == MERMAID_TONE_DIM)
            frames[n++] = it;
    }
    CHECK_EQ(n, 2);
    if (n == 2) {
        const MermaidItem *inner = frames[0]->w < frames[1]->w ? frames[0] : frames[1];
        const MermaidItem *outer = inner == frames[0] ? frames[1] : frames[0];
        CHECK(inner->x > outer->x && inner->x + inner->w < outer->x + outer->w);
        CHECK(inner->y > outer->y && inner->y + inner->h < outer->y + outer->h);
        const MermaidItem *ping = text_of(&s, "ping"), *t = text_of(&s, "t");
        if (ping && t) {
            CHECK(ping->y > outer->y && ping->y < inner->y);
            CHECK(t->y > outer->y + outer->h);
        }
    }
    arena_free(arena);
}

TEST(mermaid_sequence_blocks_out_of_place_are_refused) {
    CHECK(refused("sequenceDiagram\n A->>B: x\n end\n"));
    CHECK(refused("sequenceDiagram\n loop x\n A->>B: x\n"));
    CHECK(refused("sequenceDiagram\n loop x\n A->>B: x\n else y\n end\n"));
    CHECK(refused("sequenceDiagram\n alt x\n A->>B: x\n and y\n end\n"));
    CHECK(refused("sequenceDiagram\n par x\n A->>B: x\n option y\n end\n"));
    CHECK(!refused("sequenceDiagram\n par_over x\n A->>B: x\n and y\n A->>B: y\n end\n"));
    // Deeper than a picture can hold.
    Arena *arena = arena_new(KB(64));
    Str deep = S("sequenceDiagram\n");
    for (u32 i = 0; i < 40; i++) deep = str_fmt(arena, "%.*sloop l\n", STR_ARG(deep));
    deep = str_fmt(arena, "%.*sA->>B: x\n", STR_ARG(deep));
    for (u32 i = 0; i < 40; i++) deep = str_fmt(arena, "%.*send\n", STR_ARG(deep));
    MermaidScene s;
    CHECK(!mermaid_draw(arena, deep, k_m, &s));
    arena_free(arena);
}

TEST(mermaid_sequence_rect_paints_a_band_of_its_color) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "sequenceDiagram\n rect rgba(0, 0, 255, 0.25)\n A->>B: x\n end\n", &s));
    const MermaidItem *band = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_RGB)
            band = &s.items[i];
    const MermaidItem *x = text_of(&s, "x");
    CHECK(band && x);
    if (band && x) {
        CHECK_EQ(band->fill.rgb, 0x0000ff);
        CHECK(fabsf(band->fill.alpha - 0.25f) < 1e-4f);
        CHECK(x->y > band->y && x->y + x->h < band->y + band->h);
    }
    CHECK(draw(arena, "sequenceDiagram\n rect rgb(191, 223, 255)\n A->>B: x\n end\n", &s));
    CHECK(refused("sequenceDiagram\n rect nothing\n A->>B: x\n end\n"));
    CHECK(refused("sequenceDiagram\n rect\n A->>B: x\n end\n"));
    arena_free(arena);
}

TEST(mermaid_sequence_autonumber_numbers_the_messages) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n A->>B: a\n autonumber\n A->>B: b\n B->>A: c\n"
               " autonumber 10 5\n A->>B: d\n A->>B: e\n autonumber off\n A->>B: f\n"
               " autonumber 1.5 0.25\n A->>B: g\n",
               &s));
    CHECK(text_of(&s, "1") == NULL);
    // Numbers count every message, shown or not: b is the second.
    CHECK(text_of(&s, "2") != NULL);
    CHECK(text_of(&s, "3") != NULL);
    CHECK(text_of(&s, "10") != NULL);
    CHECK(text_of(&s, "15") != NULL);
    CHECK(text_of(&s, "20") == NULL);
    CHECK(text_of(&s, "1.5") != NULL);
    const MermaidItem *two = text_of(&s, "2"), *a = text_of(&s, "A");
    if (two && a) CHECK(fabsf(two->x - a->x) < 0.5f); // at the start of its arrow
    CHECK(refused("sequenceDiagram\n autonumber x\n A->>B: a\n"));
    CHECK(refused("sequenceDiagram\n autonumber off now\n A->>B: a\n"));
    arena_free(arena);
}

TEST(mermaid_sequence_a_title_is_set_above) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "sequenceDiagram\n title: Logging in\n A->>B: x\n", &s));
    const MermaidItem *t = text_of(&s, "Logging in"), *a = text_of(&s, "A");
    CHECK(t && a);
    if (t && a) CHECK(t->y < a->y);
    CHECK(
        draw(arena, "sequenceDiagram\n title Plain\n accTitle: x\n accDescr: y\n A->>B: x\n", &s));
    CHECK(text_of(&s, "Plain") != NULL);
    arena_free(arena);
}

TEST(mermaid_sequence_boxes_group_participants) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n box Aqua Front end\n participant A\n participant B\n end\n"
               " box rgb(10, 20, 30)\n participant C\n end\n box Back\n participant D\n end\n"
               " A->>D: x\n",
               &s));
    CHECK(text_of(&s, "Front end") != NULL);
    CHECK(text_of(&s, "Back") != NULL);
    u32 colored = 0, plain = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->stroke.tone != MERMAID_TONE_GRID) continue;
        if (it->fill.tone == MERMAID_TONE_RGB) {
            colored++;
            CHECK(it->fill.rgb == 0x00ffff || it->fill.rgb == 0x0a141e);
        }
        if (it->fill.tone == MERMAID_TONE_GROUP) plain++;
    }
    CHECK_EQ(colored, 2);
    CHECK_EQ(plain, 1);
    // A box holds participants only, and is not inside a block.
    CHECK(refused("sequenceDiagram\n box x\n A->>B: y\n end\n"));
    CHECK(refused("sequenceDiagram\n loop x\n box y\n participant A\n end\n end\n"));
    CHECK(refused("sequenceDiagram\n box x\n participant A\n"));
    CHECK(refused("sequenceDiagram\n participant A\n box x\n participant A\n end\n"));
    arena_free(arena);
}

TEST(mermaid_sequence_a_created_participant_starts_at_its_message) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n A->>B: first\n create participant C\n B->>C: make\n"
               " C->>A: hi\n destroy C\n C->>B: bye\n A->>B: last\n",
               &s));
    const MermaidItem *a = text_of(&s, "A"), *c = text_of(&s, "C"), *make = text_of(&s, "make"),
                      *bye = text_of(&s, "bye"), *c_low = text_n(&s, "C", 1),
                      *a_low = text_n(&s, "A", 1);
    CHECK(a && c && make && bye && c_low && a_low);
    if (a && c && make && bye && c_low && a_low) {
        CHECK(c->y > make->y);    // its head on the row of the message that makes it
        CHECK(c_low->y > bye->y); // and its end on the row of the one that destroys it
        CHECK(c_low->y < a_low->y);
        CHECK(count_texts(&s, "C") == 2);
    }
    CHECK(refused("sequenceDiagram\n create participant C\n C->>A: x\n"));
    CHECK(refused("sequenceDiagram\n A->>C: x\n create participant C\n A->>C: y\n"));
    CHECK(refused("sequenceDiagram\n create participant C\n"));
    CHECK(refused("sequenceDiagram\n A->>C: x\n destroy C\n"));
    CHECK(refused("sequenceDiagram\n A->>C: x\n destroy C\n A->>C: y\n A->>C: z\n"));
    CHECK(!refused("sequenceDiagram\n create actor D as Donald\n A->>D: x\n"));
    arena_free(arena);
}

TEST(mermaid_sequence_participant_types_have_their_symbols) {
    static const char *const k_types[] = {"boundary", "control",     "entity",
                                          "database", "collections", "queue"};
    for (u32 i = 0; i < ARRAY_LEN(k_types); i++) {
        Arena *arena = arena_new(KB(64));
        MermaidScene s;
        Str source =
            str_fmt(arena, "sequenceDiagram\n participant X@{ \"type\" : \"%s\" }\n X->>Y: m\n",
                    k_types[i]);
        CHECK(mermaid_draw(arena, source, k_m, &s));
        CHECK_EQ(count_texts(&s, "X"), 2);
        arena_free(arena);
    }
    CHECK(refused("sequenceDiagram\n participant X@{ \"type\": \"blob\" }\n X->>Y: m\n"));
    CHECK(refused("sequenceDiagram\n participant X@{ \"type\" }\n X->>Y: m\n"));
    CHECK(refused("sequenceDiagram\n participant X@{ \"type\": \"queue\" \n X->>Y: m\n"));
}

TEST(mermaid_sequence_statements_split_at_semicolons_and_keywords_take_any_case) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n PARTICIPANT A; Participant B\n A->>B: one; B->>A: two#59; three\n"
               " NOTE Right Of A: n\n LOOP l\n A->>B: x\n END\n",
               &s));
    CHECK(text_of(&s, "one") != NULL);
    CHECK(text_of(&s, "two; three") != NULL);
    CHECK(text_of(&s, "n") != NULL);
    arena_free(arena);
}

TEST(mermaid_sequence_links_are_passed_over) {
    CHECK(!refused("sequenceDiagram\n A->>B: x\n link A: Dash @ https://example.com\n"
                   " links A: {\"Wiki\": \"https://example.com\"}\n"));
}

TEST(mermaid_sequence_what_is_not_understood_is_refused) {
    CHECK(refused("sequenceDiagram LR\n A->>B: x\n"));
    CHECK(refused("sequenceDiagram\n"));
    CHECK(refused("sequenceDiagram\n A->>B\n"));
    CHECK(refused("sequenceDiagram\n A-|\\B: half\n"));
    CHECK(refused("sequenceDiagram\n A->>: x\n"));
    CHECK(refused("sequenceDiagram\n ->>B: x\n"));
    CHECK(refused("sequenceDiagram\n participant A as\n"));
    CHECK(refused("sequenceDiagram\n hello there\n"));
    CHECK(refused("sequenceDiagram\n destroy A\n destroy A\n A->>B: x\n"));
}

// The arrow under a message's label: its two ends, from where it leaves to where it points
// (the tip of its head, when it has one).
static bool arrow_of(const MermaidScene *s, const char *label, MermaidPoint *from,
                     MermaidPoint *to) {
    const MermaidItem *l = text_of(s, label);
    const MermaidItem *line = l ? line_below(s, l->y + l->h * 0.5f) : NULL;
    if (!line) return false;
    *from = s->points[line->first];
    *to = s->points[line->first + 1];
    // A head's tip is the first point of a polygon of the message's ink on the same row.
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_POLYGON || it->fill.tone != MERMAID_TONE_TEXT) continue;
        MermaidPoint tip = s->points[it->first];
        if (fabsf(tip.y - to->y) < 0.01f && fabsf(tip.x - to->x) < k_m.line_h) *to = tip;
    }
    return true;
}

TEST(mermaid_sequence_heads_lifelines_rows_notes_and_frames_are_laid_out_like_mermaids) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n participant A as Alpha\n participant B as Beta Long Name\n"
               " participant C\n A->>B: one\n B->>+C: two\n C-->>-B: three\n"
               " Note right of A: n1\n Note left of C: n2\n loop again\n  A->>C: four\n end\n"
               " alt yes\n  B->>A: five\n else no\n  B->>A: six\n end\n B->>B: self\n",
               &s));
    CHECK(texts_apart(&s));
    static const char *const k_names[] = {"Alpha", "Beta Long Name", "C"};
    Box top[3], bottom[3];
    f32 x[3];
    bool all = true;
    for (u32 i = 0; i < 3; i++) {
        const MermaidItem *t = rect_around(&s, text_of(&s, k_names[i]), MERMAID_TONE_NODE),
                          *b = rect_around(&s, text_n(&s, k_names[i], 1), MERMAID_TONE_NODE);
        all &= t && b;
        if (!t || !b) continue;
        top[i] = box_of(&s, t), bottom[i] = box_of(&s, b);
        x[i] = center_x(top[i]);
        CHECK(t->w >= text_of(&s, k_names[i])->w + 3 * k_m.cell_w);
    }
    CHECK(all);
    if (!all) {
        arena_free(arena);
        return;
    }
    // Heads on one row at the top and again at the bottom, as high as one another.
    for (u32 i = 0; i < 3; i++) {
        CHECK(top[i].y0 == top[0].y0 && top[i].y1 == top[0].y1);
        CHECK(bottom[i].y0 == bottom[0].y0 && bottom[i].y1 == bottom[0].y1);
        CHECK(fabsf(center_x(bottom[i]) - x[i]) < 0.01f);
        if (i) CHECK(top[i].x0 > top[i - 1].x1);
    }
    CHECK(fabsf((top[0].y1 - top[0].y0) - (bottom[0].y1 - bottom[0].y0)) < 0.01f);
    // A dashed lifeline from each head down to its mirror.
    Box lines[8];
    u32 lifelines = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_GRID) continue;
        CHECK(it->dash == MERMAID_DASHED);
        if (lifelines < 8) lines[lifelines] = box_of(&s, it);
        lifelines++;
    }
    CHECK_EQ(lifelines, 3);
    for (u32 i = 0; i < 3 && lifelines == 3; i++) {
        CHECK(fabsf(lines[i].x0 - x[i]) < 0.01f && lines[i].x0 == lines[i].x1);
        CHECK(fabsf(lines[i].y0 - top[i].y1) < 0.01f && fabsf(lines[i].y1 - bottom[i].y0) < 0.01f);
    }
    // Messages from lifeline to lifeline, or to the edge of an activation bar, a row each,
    // with their labels centred above them.
    static const char *const k_msgs[] = {"one", "two", "three", "four", "five", "six"};
    static const u32 k_from[] = {0, 1, 2, 0, 1, 1}, k_to[] = {1, 2, 1, 2, 0, 0};
    f32 bar = k_m.cell_w * 1.25f, last_y = top[0].y1;
    MermaidPoint ends[6][2];
    for (u32 i = 0; i < 6; i++) {
        MermaidPoint from, to;
        CHECK(arrow_of(&s, k_msgs[i], &from, &to));
        ends[i][0] = from, ends[i][1] = to;
        f32 want_from = x[k_from[i]], want_to = x[k_to[i]];
        if (i == 1) want_to -= bar * 0.5f;   // into C's bar
        if (i == 2) want_from -= bar * 0.5f; // out of it
        CHECK(fabsf(from.x - want_from) < 0.01f);
        CHECK(fabsf(to.x - want_to) < 0.01f);
        CHECK(from.y > last_y);
        last_y = from.y;
        Box l = box_of(&s, text_of(&s, k_msgs[i]));
        CHECK(l.y1 <= from.y && l.y1 > from.y - k_m.line_h);
        CHECK(fabsf(center_x(l) - (from.x + to.x) * 0.5f) < 0.5f);
    }
    CHECK(bottom[0].y0 > last_y);
    // C's activation bar runs from "two" to "three".
    CHECK_EQ(count_bars(&s), 1);
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_GROUP) continue;
        CHECK(fabsf(it->x + it->w * 0.5f - x[2]) < 0.01f && fabsf(it->w - bar) < 0.01f);
        CHECK(fabsf(it->y - ends[1][0].y) < 0.01f && fabsf(it->y + it->h - ends[2][0].y) < 0.01f);
    }
    // Notes beside their participant, between it and the next lifeline, under the row above.
    Box n1 = box_of(&s, rect_around(&s, text_of(&s, "n1"), MERMAID_TONE_NOTE)),
        n2 = box_of(&s, rect_around(&s, text_of(&s, "n2"), MERMAID_TONE_NOTE));
    CHECK(n1.x0 > x[0] && n1.x1 < x[1] && n1.y0 > ends[2][0].y);
    CHECK(n2.x1 < x[2] && n2.x0 > x[1] && n2.y0 > n1.y1);
    // The loop: a frame around its message, spanning the participants it touches, its tab at
    // the corner and its condition inside.
    const MermaidItem *frames[4];
    u32 nf = 0;
    for (u32 i = 0; i < s.item_count && nf < 4; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_NONE &&
            s.items[i].stroke.tone == MERMAID_TONE_DIM)
            frames[nf++] = &s.items[i];
    CHECK_EQ(nf, 2);
    if (nf == 2) {
        Box loop = box_of(&s, frames[0]), alt = box_of(&s, frames[1]);
        CHECK(loop.x0 < x[0] && loop.x0 > top[0].x0 - k_m.gap && loop.x1 > x[2]);
        CHECK(loop.y0 > n2.y1 && loop.y0 < ends[3][0].y && loop.y1 > ends[3][0].y);
        CHECK(box_in(box_of(&s, text_of(&s, "loop")), loop));
        CHECK(box_in(box_of(&s, text_of(&s, "[again]")), loop));
        CHECK(box_of(&s, text_of(&s, "[again]")).y1 < box_of(&s, text_of(&s, "four")).y0);
        const MermaidItem *tab = NULL;
        for (u32 i = 0; i < s.item_count; i++)
            if (s.items[i].kind == MERMAID_ITEM_POLYGON &&
                s.items[i].fill.tone == MERMAID_TONE_NODE && !tab)
                tab = &s.items[i];
        CHECK(tab != NULL);
        if (tab) {
            Box t = box_of(&s, tab);
            CHECK(fabsf(t.x0 - loop.x0) < 0.01f && fabsf(t.y0 - loop.y0) < 0.01f);
            CHECK(box_in(box_of(&s, text_of(&s, "loop")), t));
            CHECK(box_of(&s, text_of(&s, "[again]")).x0 > t.x1);
        }
        // The alt: two parts split by a dashed line across the frame.
        CHECK(alt.y0 > loop.y1 && alt.x0 < x[0] && alt.x1 > x[1] && alt.x1 < x[2]);
        Box sep = {0, 0, 0, 0};
        u32 seps = 0;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_DIM &&
                it->dash == MERMAID_DASHED)
                sep = box_of(&s, it), seps++;
        }
        CHECK_EQ(seps, 1);
        CHECK(fabsf(sep.x0 - alt.x0) < 0.01f && fabsf(sep.x1 - alt.x1) < 0.01f);
        CHECK(sep.y0 > ends[4][0].y && sep.y0 < box_of(&s, text_of(&s, "[no]")).y0);
        CHECK(box_of(&s, text_of(&s, "[no]")).y1 < box_of(&s, text_of(&s, "six")).y0);
        CHECK(alt.y1 > ends[5][0].y);
        // The message to oneself after the alt, a loop of its own width.
        const MermaidItem *self = NULL;
        for (u32 i = 0; i < s.item_count; i++)
            if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 4) self = &s.items[i];
        CHECK(self != NULL);
        if (self) {
            Box b = box_of(&s, self);
            CHECK(fabsf(b.x0 - x[1]) < 0.01f && fabsf(b.x1 - x[1] - 4 * k_m.cell_w) < 0.01f);
            CHECK(b.y0 > alt.y1);
            CHECK(box_of(&s, text_of(&s, "self")).x0 > x[1]);
        }
    }
    arena_free(arena);
}

TEST(mermaid_sequence_symbols_sit_in_their_column_above_their_label) {
    static const char *const k_heads[] = {"actor X",
                                          "participant X@{\"type\":\"boundary\"}",
                                          "participant X@{\"type\":\"control\"}",
                                          "participant X@{\"type\":\"entity\"}",
                                          "participant X@{\"type\":\"database\"}",
                                          "participant X@{\"type\":\"collections\"}",
                                          "participant X@{\"type\":\"queue\"}"};
    for (u32 k = 0; k < ARRAY_LEN(k_heads); k++) {
        Arena *arena = arena_new(KB(64));
        MermaidScene s;
        Str source =
            str_fmt(arena, "sequenceDiagram\n %s\n participant Y\n X->>Y: m\n", k_heads[k]);
        CHECK(mermaid_draw(arena, source, k_m, &s));
        const MermaidItem *label = text_of(&s, "X"), *y = text_of(&s, "Y");
        CHECK(label && y);
        if (!label || !y) {
            arena_free(arena);
            continue;
        }
        Box l = box_of(&s, label);
        f32 cx = center_x(l);
        // Everything of the head, the label's column wide, above the lifeline, from the top.
        f32 lifeline_top = 1e9f;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_GRID &&
                fabsf(box_of(&s, it).x0 - cx) < 0.01f)
                lifeline_top = box_of(&s, it).y0;
        }
        bool symbol_above = k < 4;
        CHECK(lifeline_top > l.y1 - 0.5f);
        if (symbol_above) CHECK(lifeline_top < l.y1 + k_m.line_h);
        u32 shapes = 0, around = 0;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_TEXT || it->stroke.tone == MERMAID_TONE_GRID) continue;
            Box b = box_of(&s, it);
            if (b.y0 > lifeline_top || fabsf(center_x(b) - cx) > 12 * k_m.cell_w) continue;
            if (b.x1 > center_x(box_of(&s, y)) - k_m.cell_w) continue;
            shapes++;
            CHECK(b.y0 >= -0.5f);
            if (symbol_above) CHECK(b.y1 <= l.y0 + 0.5f);
            around += box_in(l, b);
        }
        CHECK(shapes >= 2);
        // A database, collections and a queue hold their label.
        CHECK(symbol_above ? around == 0 : around > 0);
        arena_free(arena);
    }
}

TEST(mermaid_sequence_boxes_frame_their_heads_under_their_title) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n box hsla(120, 100%, 50%, 0.5) Front\n participant A\n"
               " participant B\n end\n box transparent Aqua\n participant C\n end\n"
               " participant D\n A->>D: x\n",
               &s));
    CHECK(texts_apart(&s));
    const MermaidItem *front = NULL, *clear = NULL;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->stroke.tone != MERMAID_TONE_GRID) continue;
        if (it->fill.tone == MERMAID_TONE_RGB) front = it;
        if (it->fill.tone == MERMAID_TONE_NONE) clear = it;
    }
    CHECK(front && clear);
    if (front && clear) {
        CHECK_EQ(front->fill.rgb, 0x00ff00);
        CHECK(fabsf(front->fill.alpha - 0.5f) < 1e-4f);
        Box f = box_of(&s, front), c = box_of(&s, clear);
        // Both heads of each member inside, the title above them, D outside every box.
        static const char *const k_in_front[] = {"A", "B"};
        for (u32 k = 0; k < 2; k++)
            for (u32 n = 0; n < 2; n++) {
                const MermaidItem *head =
                    rect_around(&s, text_n(&s, k_in_front[k], n), MERMAID_TONE_NODE);
                CHECK(head && box_in(box_of(&s, head), f));
            }
        const MermaidItem *ch = rect_around(&s, text_n(&s, "C", 1), MERMAID_TONE_NODE);
        CHECK(ch && box_in(box_of(&s, ch), c) && !box_in(box_of(&s, ch), f));
        Box title = box_of(&s, text_of(&s, "Front")), a = box_of(&s, text_of(&s, "A"));
        CHECK(box_in(title, f) && title.y1 <= a.y0 && (text_of(&s, "Front")->font & MERMAID_BOLD));
        CHECK(text_of(&s, "Aqua") != NULL);
        Box d = box_of(&s, text_of(&s, "D"));
        CHECK(d.x0 > c.x1 && f.x1 < c.x0);
        // Heads in different boxes are kept apart by the boxes' margins.
        Box b = box_of(&s, text_of(&s, "B")), cc = box_of(&s, text_of(&s, "C"));
        CHECK(center_x(cc) - center_x(b) > center_x(b) - center_x(a));
    }
    arena_free(arena);
}

TEST(mermaid_sequence_numbers_sit_in_circles_at_the_start_of_their_arrows) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "sequenceDiagram\n autonumber 98\n A->>B: x\n B->>A: y\n B->>B: z\n", &s));
    CHECK(texts_apart(&s));
    static const char *const k_numbers[] = {"98", "99", "100"};
    static const char *const k_labels[] = {"x", "y", "z"};
    f32 last = 0;
    for (u32 i = 0; i < 3; i++) {
        const MermaidItem *n = text_of(&s, k_numbers[i]);
        CHECK(n != NULL);
        if (!n) continue;
        CHECK(n->fill.tone == MERMAID_TONE_PAGE && (n->font & MERMAID_BOLD));
        const MermaidItem *circle = rect_around(&s, n, MERMAID_TONE_EDGE);
        CHECK(circle != NULL);
        if (!circle) continue;
        Box c = box_of(&s, circle);
        CHECK(fabsf(circle->w - circle->h) < 0.01f && circle->radius * 2 >= circle->w - 0.01f);
        CHECK(circle->w >= k_m.line_h);
        CHECK(c.y0 > last);
        last = c.y0;
        const MermaidItem *l = text_of(&s, k_labels[i]);
        if (l) CHECK(fabsf(center_y(c) - (l->y + l->h + k_m.line_h * 0.25f)) < 0.5f);
        if (l && i == 2) CHECK(box_of(&s, l).x0 >= c.x1); // beside the circle, on a loop
    }
    arena_free(arena);
}

TEST(mermaid_sequence_created_and_destroyed_heads_stop_their_arrows) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n participant A\n create participant B\n A->>B: make\n"
               " destroy B\n B->>A: gone\n create actor C\n A->>C: again\n destroy A\n"
               " A->>C: last\n",
               &s));
    MermaidPoint from, to;
    const MermaidItem *b = rect_around(&s, text_of(&s, "B"), MERMAID_TONE_NODE),
                      *b_end = rect_around(&s, text_n(&s, "B", 1), MERMAID_TONE_NODE),
                      *a_end = rect_around(&s, text_n(&s, "A", 1), MERMAID_TONE_NODE);
    CHECK(b && b_end && a_end);
    if (b && b_end && a_end) {
        CHECK(arrow_of(&s, "make", &from, &to));
        CHECK(fabsf(to.x - b->x) < 0.01f);                    // at the edge of the new head
        CHECK(fabsf(center_y(box_of(&s, b)) - to.y) < 0.01f); // which is on its row
        CHECK(arrow_of(&s, "gone", &from, &to));
        CHECK(fabsf(from.x - b_end->x) < 0.01f &&
              fabsf(center_y(box_of(&s, b_end)) - from.y) < 0.01f);
        CHECK(arrow_of(&s, "last", &from, &to));
        CHECK(fabsf(from.x - (a_end->x + a_end->w)) < 0.01f);
        CHECK(fabsf(center_y(box_of(&s, a_end)) - from.y) < 0.01f);
        // A lifeline runs between the two heads of its participant only.
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_GRID) continue;
            Box l = box_of(&s, it);
            if (fabsf(l.x0 - center_x(box_of(&s, b))) > 0.01f) continue;
            CHECK(fabsf(l.y0 - (b->y + b->h)) < 0.01f && fabsf(l.y1 - b_end->y) < 0.01f);
        }
    }
    // The stick figure made on its row: its label under it, the arrow at its middle.
    const MermaidItem *c = text_of(&s, "C");
    CHECK(c && arrow_of(&s, "again", &from, &to));
    if (c) CHECK(c->y > to.y);
    arena_free(arena);
}

TEST(mermaid_sequence_details_of_statements) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "sequenceDiagram\n participant A\n participant B\n participant C\n"
               " A->>B: wrap:wrapped\n B->>A: nowrap:kept\n loop\n end\n A->>B: x\n"
               " activate B\n B->>A: y\n deactivate B\n Note over C: a wider note than C\n"
               " rect rgb(1, 2, 3)\n B->>C: z\n end\n",
               &s));
    CHECK(text_of(&s, "wrapped") && text_of(&s, "kept"));
    // An empty block spans every participant.
    const MermaidItem *loop = NULL, *band = NULL;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_NONE &&
            it->stroke.tone == MERMAID_TONE_DIM)
            loop = it;
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_RGB) band = it;
    }
    Box a = box_of(&s, text_of(&s, "A")), b = box_of(&s, text_of(&s, "B")),
        c = box_of(&s, text_of(&s, "C"));
    CHECK(loop && band);
    if (loop) CHECK(loop->x < center_x(a) && loop->x + loop->w > center_x(c));
    // A band spans the participants its messages join, and no more.
    if (band)
        CHECK(band->x < center_x(b) && band->x > center_x(a) && band->x + band->w > center_x(c));
    // activate starts a bar at the message before it; deactivate ends it at the last.
    MermaidPoint fx, tx, fy, ty;
    CHECK(arrow_of(&s, "x", &fx, &tx) && arrow_of(&s, "y", &fy, &ty));
    CHECK_EQ(count_bars(&s), 1);
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_GROUP ||
            it->w > k_m.cell_w * 2)
            continue;
        CHECK(fabsf(it->y - tx.y) < 0.01f && fabsf(it->y + it->h - fy.y) < 0.01f);
        CHECK(fabsf(fy.x - (center_x(b) - it->w * 0.5f)) < 0.01f);
    }
    // A note over one participant is centred on it, as wide as its text needs.
    const MermaidItem *note =
        rect_around(&s, text_of(&s, "a wider note than C"), MERMAID_TONE_NOTE);
    CHECK(note != NULL);
    if (note) {
        CHECK(fabsf(note->x + note->w * 0.5f - center_x(c)) < 0.01f);
        CHECK(note->w >= text_of(&s, "a wider note than C")->w + 2 * k_m.cell_w - 0.01f);
    }
    CHECK(draw(arena, "sequenceDiagram\n title:Colon\n A->>B: x\n", &s));
    CHECK(text_of(&s, "Colon") != NULL);
    arena_free(arena);
}

TEST(mermaid_sequence_heads_notes_and_boxes_make_their_room) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    // The boxes of a row are as high as the highest.
    CHECK(draw(arena, "sequenceDiagram\n participant A as one<br>two\n participant B\n", &s));
    const MermaidItem *ha = rect_around(&s, text_of(&s, "one"), MERMAID_TONE_NODE),
                      *hb = rect_around(&s, text_of(&s, "B"), MERMAID_TONE_NODE);
    CHECK(ha && hb);
    if (ha && hb) CHECK(fabsf(ha->h - hb->h) < 0.01f && fabsf(ha->y - hb->y) < 0.01f);
    // A note beside a participant pushes the next one away; so does the first box.
    const char *k_sources[] = {"sequenceDiagram\n participant A\n participant B\n Note right of A: "
                               "a much longer note than both heads\n",
                               "sequenceDiagram\n participant A\n participant B\n Note left of B: "
                               "a much longer note than both heads\n"};
    for (u32 k = 0; k < 2; k++) {
        CHECK(draw(arena, k_sources[k], &s));
        const MermaidItem *note = rect_around(&s, text_of(&s, "a much longer note than both heads"),
                                              MERMAID_TONE_NOTE),
                          *a = rect_around(&s, text_of(&s, "A"), MERMAID_TONE_NODE),
                          *b = rect_around(&s, text_of(&s, "B"), MERMAID_TONE_NODE);
        CHECK(note && a && b);
        if (note && a && b) {
            f32 ax = a->x + a->w * 0.5f, bx = b->x + b->w * 0.5f;
            CHECK(note->x > ax && note->x + note->w < bx);
        }
    }
    // A note over two participants pushes them apart.
    CHECK(
        draw(arena, "sequenceDiagram\n Note over A,B: a note far wider than the two heads\n", &s));
    const MermaidItem *over = text_of(&s, "a note far wider than the two heads"),
                      *oa = rect_around(&s, text_of(&s, "A"), MERMAID_TONE_NODE),
                      *ob = rect_around(&s, text_of(&s, "B"), MERMAID_TONE_NODE);
    CHECK(over && oa && ob);
    if (over && oa && ob) CHECK(ob->x - oa->x >= box_of(&s, over).x1 - box_of(&s, over).x0);
    CHECK(draw(arena, "sequenceDiagram\n box Front\n participant A\n end\n participant B\n", &s));
    const MermaidItem *b = rect_around(&s, text_of(&s, "B"), MERMAID_TONE_NODE),
                      *box = rect_around(&s, text_of(&s, "Front"), MERMAID_TONE_GROUP);
    CHECK(b && box);
    if (b && box) CHECK(b->x - (box->x + box->w) >= k_m.gap - 0.01f);
    CHECK(draw(arena, "sequenceDiagram\n participant A\n box Back\n participant B\n end\n", &s));
    const MermaidItem *a = rect_around(&s, text_of(&s, "A"), MERMAID_TONE_NODE);
    box = rect_around(&s, text_of(&s, "Back"), MERMAID_TONE_GROUP);
    CHECK(a && box);
    if (a && box) CHECK(box->x - (a->x + a->w) >= k_m.gap - 0.01f);
    // An entity's letters are not a statement of their own.
    CHECK(draw(arena, "sequenceDiagram\n A->>B: &Zeta; and &#90; ok\n", &s));
    CHECK(refused("sequenceDiagram\n A->>B: x\n create loop x\n"));
    arena_free(arena);
}

TEST(mermaid_sequence_frames_loops_and_numbers_have_their_room_and_bounds) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    // A frame holds its widest part's label; a long message to oneself keeps clear of the next
    // lifeline.
    CHECK(draw(
        arena,
        "sequenceDiagram\n participant A\n participant B\n alt x\n A->>B: m\n else y\n A->>B: o\n"
        " else when everything else has failed\n A->>B: n\n end\n"
        " A->>A: a long message to oneself\n",
        &s));
    const MermaidItem *part = text_of(&s, "[when everything else has failed]"), *frame = NULL,
                      *self = text_of(&s, "a long message to oneself"),
                      *b = rect_around(&s, text_of(&s, "B"), MERMAID_TONE_NODE);
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_NONE &&
            s.items[i].stroke.tone == MERMAID_TONE_DIM)
            frame = &s.items[i];
    CHECK(part && frame && self && b);
    if (part && frame) CHECK(box_in(box_of(&s, part), box_of(&s, frame)));
    if (self && b) CHECK(box_of(&s, self).x1 < b->x + b->w * 0.5f);
    // Two statements split at a ';' that ends no entity.
    CHECK(draw(arena, "sequenceDiagram\n A->>B: x&;B->>A: y\n", &s));
    CHECK(text_of(&s, "y") != NULL);
    // Numbers and nesting within bounds.
    CHECK(refused("sequenceDiagram\n autonumber 1e10\n A->>B: x\n"));
    CHECK(refused("sequenceDiagram\n autonumber 1 1e10\n A->>B: x\n"));
    CHECK(refused("sequenceDiagram\n autonumber 1e9\n A->>B: x\n"));
    CHECK(refused("sequenceDiagram\n autonumber 1 1e9\n A->>B: x\n"));
    CHECK(!refused("sequenceDiagram\n autonumber 999999999 999999999\n A->>B: x\n"));
    Str nested = S("sequenceDiagram\n"), ends = {0};
    for (u32 i = 0; i < 32; i++) {
        nested = str_fmt(arena, "%.*sloop x\n", STR_ARG(nested));
        ends = str_fmt(arena, "%.*send\n", STR_ARG(ends));
    }
    CHECK(mermaid_draw(arena, str_fmt(arena, "%.*sA->>B: x\n%.*s", STR_ARG(nested), STR_ARG(ends)),
                       k_m, &s));
    CHECK(!mermaid_draw(
        arena, str_fmt(arena, "%.*sloop x\nA->>B: x\nend\n%.*s", STR_ARG(nested), STR_ARG(ends)),
        k_m, &s));
    // One block too deep, even with an end missing.
    CHECK(!mermaid_draw(
        arena, str_fmt(arena, "%.*sloop x\nA->>B: x\n%.*s", STR_ARG(nested), STR_ARG(ends)), k_m,
        &s));
    arena_free(arena);
}

TEST(mermaid_sequence_too_many_messages_are_refused) {
    Arena *arena = arena_new(MB(1));
    Str source = S("sequenceDiagram\n");
    // Short statements, so that the source stays within what is read.
    for (u32 i = 0; i < 4096; i++) source = str_fmt(arena, "%.*sA-)B:m;", STR_ARG(source));
    MermaidScene s;
    CHECK(mermaid_draw(arena, source, k_m, &s));
    CHECK_EQ(count_texts(&s, "m"), 4096); // every statement of the line, not the first few
    // A block opened when there is no room left for it is refused too.
    CHECK(!mermaid_draw(arena, str_fmt(arena, "%.*sloop x", STR_ARG(source)), k_m, &s));
    source = str_fmt(arena, "%.*sA-)B:m;", STR_ARG(source));
    CHECK(!mermaid_draw(arena, source, k_m, &s));
    arena_free(arena);
}

TEST(mermaid_sequence_too_many_participants_are_refused) {
    Arena *arena = arena_new(KB(64));
    Str source = S("sequenceDiagram\n");
    for (u32 i = 0; i < 65; i++)
        source = str_fmt(arena, "%.*sparticipant P%u\n", STR_ARG(source), i);
    MermaidScene s;
    CHECK(!mermaid_draw(arena, source, k_m, &s));
    arena_free(arena);
}

// --- journey ----------------------------------------------------------------------------------

// The faces: ellipses (polygons of many points) filled with the note's tone.
static u32 faces(const MermaidScene *s, f32 *ys, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_POLYGON || it->fill.tone != MERMAID_TONE_NOTE) continue;
        f32 y = 0;
        for (u32 k = 0; k < it->count; k++) y += s->points[it->first + k].y;
        ys[n++] = y / (f32)it->count;
    }
    return n;
}

TEST(mermaid_journey_tasks_sections_and_faces) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "journey\n title My day\n section Go to work\n  Make tea: 5: Me\n"
               "  Do work: 1: Me, Cat\n section Go home\n  Go downstairs: 3: Me\n",
               &s));
    CHECK(!strcmp(s.kind, "journey"));
    const MermaidItem *title = text_of(&s, "My day"), *work = text_of(&s, "Go to work"),
                      *home = text_of(&s, "Go home"), *tea = text_of(&s, "Make tea"),
                      *task = text_of(&s, "Do work"), *down = text_of(&s, "Go downstairs");
    CHECK(title && work && home && tea && task && down);
    if (title && work && home && tea && task && down) {
        CHECK(title->y < work->y && work->y < tea->y);
        CHECK(tea->x < task->x && task->x < down->x);
        CHECK(work->x < home->x);
        CHECK(work->x > tea->x && work->x < task->x); // the band over both of its tasks
        CHECK(home->x == down->x);
    }
    f32 ys[8];
    CHECK_EQ(faces(&s, ys, 8), 3);
    // The better the score, the higher the face.
    CHECK(ys[0] < ys[2] && ys[2] < ys[1]);
    // The actors in the legend, and a dot per actor of each task in their colors.
    CHECK(text_of(&s, "Me") && text_of(&s, "Cat"));
    u32 dots = 0;
    for (u32 i = 0; i < s.item_count; i++)
        dots += s.items[i].kind == MERMAID_ITEM_RECT &&
                s.items[i].fill.tone == MERMAID_TONE_SERIES && s.items[i].radius > 0 &&
                s.items[i].w < k_m.line_h;
    CHECK_EQ(dots, 2 + 4);
    arena_free(arena);
}

// The items of one kind and fill, in the order drawn.
static u32 items_of(const MermaidScene *s, u8 kind, u8 fill, const MermaidItem **out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++)
        if (s->items[i].kind == kind && s->items[i].fill.tone == fill) out[n++] = &s->items[i];
    return n;
}

TEST(mermaid_journey_cards_bands_faces_and_dots_are_laid_out_like_mermaids) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "journey\n section Morning\n  One: 1: Ann\n  Two: 2: Ann, Bob\n"
               " section Evening\n  Three: 3: Bob\n  Four: 4\n  Five: 5: Ann\n",
               &s));
    CHECK(texts_apart(&s));
    static const char *const k_tasks[] = {"One", "Two", "Three", "Four", "Five"};
    Box cards[5];
    bool all = true;
    for (u32 i = 0; i < 5; i++) {
        const MermaidItem *card = rect_around(&s, text_of(&s, k_tasks[i]), MERMAID_TONE_SERIES);
        all &= card != NULL;
        if (card) cards[i] = box_of(&s, card);
    }
    CHECK(all);
    if (!all) {
        arena_free(arena);
        return;
    }
    // Cards in a row, all of one size, one step apart.
    f32 step = cards[1].x0 - cards[0].x0;
    CHECK(step > cards[0].x1 - cards[0].x0);
    for (u32 i = 1; i < 5; i++) {
        CHECK(fabsf(cards[i].x0 - cards[i - 1].x0 - step) < 0.01f);
        CHECK(cards[i].y0 == cards[0].y0 && cards[i].y1 == cards[0].y1);
        CHECK(fabsf((cards[i].x1 - cards[i].x0) - (cards[0].x1 - cards[0].x0)) < 0.01f);
    }
    // Each band spans the cards of its section, over them, with its name inside.
    const MermaidItem *morning = rect_around(&s, text_of(&s, "Morning"), MERMAID_TONE_SERIES),
                      *evening = rect_around(&s, text_of(&s, "Evening"), MERMAID_TONE_SERIES);
    CHECK(morning && evening);
    if (morning && evening) {
        Box m = box_of(&s, morning), e = box_of(&s, evening);
        CHECK(fabsf(m.x0 - cards[0].x0) < 0.01f && fabsf(m.x1 - cards[1].x1) < 0.01f);
        CHECK(fabsf(e.x0 - cards[2].x0) < 0.01f && fabsf(e.x1 - cards[4].x1) < 0.01f);
        CHECK(m.y1 < cards[0].y0 && m.y0 == e.y0);
        CHECK(morning->fill.series != evening->fill.series);
        CHECK(morning->fill.alpha > 0.3f);
    }
    // A face under each card, lower the worse the score, by equal steps.
    const MermaidItem *faces[8];
    CHECK_EQ(items_of(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_NOTE, faces, 8), 5);
    f32 face_y[5];
    for (u32 i = 0; i < 5; i++) {
        Box f = box_of(&s, faces[i]);
        face_y[i] = center_y(f);
        CHECK(fabsf(center_x(f) - center_x(cards[i])) < 0.5f);
        CHECK(f.y0 > cards[i].y1);
        CHECK(fabsf((f.x1 - f.x0) - (f.y1 - f.y0)) < 0.5f); // round
    }
    for (u32 i = 1; i < 5; i++) {
        CHECK(face_y[i] < face_y[i - 1]);
        CHECK(fabsf((face_y[i - 1] - face_y[i]) - (face_y[0] - face_y[1])) < 0.5f);
    }
    // Two eyes and a mouth inside each face.
    const MermaidItem *eyes[16];
    CHECK_EQ(items_of(&s, MERMAID_ITEM_RECT, MERMAID_TONE_TEXT, eyes, 16), 10);
    for (u32 i = 0; i < 10; i++) {
        Box f = box_of(&s, faces[i / 2]), e = box_of(&s, eyes[i]);
        CHECK(box_in(e, f));
        CHECK(center_y(e) < center_y(f));
        CHECK((i % 2 == 0) == (center_x(e) < center_x(f)));
    }
    u32 mouths = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_TEXT) continue;
        Box b = box_of(&s, it), f = box_of(&s, faces[mouths < 5 ? mouths : 4]);
        CHECK(box_in(b, f));
        CHECK(b.y0 > center_y(f));
        CHECK(b.x1 - b.x0 > (f.x1 - f.x0) * 0.4f);
        mouths++;
    }
    CHECK_EQ(mouths, 5);
    // A dashed line from each card down to its face.
    u32 dashed = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->dash != MERMAID_DASHED) continue;
        MermaidPoint a = s.points[it->first], b = s.points[it->first + 1];
        CHECK(fabsf(a.x - center_x(cards[dashed])) < 0.5f && a.x == b.x);
        CHECK(fabsf(a.y - cards[dashed].y1) < 0.5f);
        CHECK(fabsf(b.y - box_of(&s, faces[dashed]).y0) < 1);
        dashed++;
    }
    CHECK_EQ(dashed, 5);
    // The legend: a dot and a name per actor, left of the cards; on each card, a dot per actor
    // of the task, on its top edge, in the actor's color.
    const MermaidItem *ann = text_of(&s, "Ann"), *bob = text_of(&s, "Bob");
    CHECK(ann && bob);
    const MermaidItem *dots[16];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 16; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_SERIES &&
            s.items[i].fill.alpha == 1)
            dots[n++] = &s.items[i];
    CHECK_EQ(n, 2 + 5);
    if (ann && bob && n == 7) {
        Box da = box_of(&s, dots[0]), db = box_of(&s, dots[1]), ta = box_of(&s, ann),
            tb = box_of(&s, bob);
        CHECK(da.x1 < ta.x0 && fabsf(center_y(da) - center_y(ta)) < 0.5f);
        CHECK(db.x1 < tb.x0 && fabsf(center_y(db) - center_y(tb)) < 0.5f);
        CHECK(tb.y0 >= ta.y1);
        CHECK(ta.x1 < cards[0].x0 && tb.x1 < cards[0].x0);
        CHECK(dots[0]->fill.series != dots[1]->fill.series);
        // One: Ann; Two: Ann, Bob; Three: Bob; Five: Ann.
        static const u32 k_card[5] = {0, 1, 1, 2, 4}, k_who[5] = {0, 0, 1, 1, 0};
        for (u32 k = 0; k < 5; k++) {
            Box d = box_of(&s, dots[2 + k]), c = cards[k_card[k]];
            CHECK(fabsf(center_y(d) - c.y0) < 0.5f);
            CHECK(d.x0 > c.x0 && d.x1 < c.x1);
            CHECK_EQ(dots[2 + k]->fill.series, dots[k_who[k]]->fill.series);
        }
        CHECK(box_of(&s, dots[4]).x0 >= box_of(&s, dots[3]).x1);
    }
    // The arrow along the bottom, under the faces, from the first card to past the last.
    const MermaidItem *axis = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].stroke.tone == MERMAID_TONE_DIM &&
            s.items[i].dash == MERMAID_DASH_NONE)
            axis = &s.items[i];
    CHECK(axis != NULL);
    if (axis) {
        Box a = box_of(&s, axis);
        CHECK(a.y0 > box_of(&s, faces[0]).y1);
        CHECK(fabsf(a.x0 - cards[0].x0) < 0.5f && a.x1 > cards[4].x1);
    }
    const MermaidItem *head[2];
    CHECK_EQ(items_of(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, head, 2), 1);
    arena_free(arena);
}

TEST(mermaid_journey_long_names_are_wrapped_and_scores_held_to_the_scale) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "---\ntitle: From the front\n---\njourney\n"
               " Walk the whole way to the station in the rain: 9: Ann\n Short<br>one: 5\n"
               " Low: 0: Ann\n Bottom: 1\n",
               &s));
    CHECK(text_of(&s, "From the front") != NULL);
    // Lines of at most 22 columns, words kept whole and in order.
    CHECK(text_of(&s, "Walk the whole way to") != NULL);
    CHECK(text_of(&s, "the station in the") != NULL);
    CHECK(text_of(&s, "rain") != NULL);
    CHECK(text_of(&s, "Short") && text_of(&s, "one"));
    const MermaidItem *a = text_of(&s, "Walk the whole way to"),
                      *b = text_of(&s, "the station in the"), *c = text_of(&s, "rain");
    if (a && b && c) CHECK(a->y < b->y && b->y < c->y && a->x == b->x);
    const MermaidItem *card = rect_around(&s, a, MERMAID_TONE_NODE);
    CHECK(card != NULL);
    if (card && b && c)
        CHECK(box_in(box_of(&s, b), box_of(&s, card)) && box_in(box_of(&s, c), box_of(&s, card)));
    // One actor for the two tasks that name her.
    CHECK_EQ(count_texts(&s, "Ann"), 1);
    const MermaidItem *faces[4];
    CHECK_EQ(items_of(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_NOTE, faces, 4), 4);
    CHECK(fabsf(box_of(&s, faces[0]).y0 - box_of(&s, faces[1]).y0) < 0.01f);
    CHECK(fabsf(box_of(&s, faces[2]).y0 - box_of(&s, faces[3]).y0) < 0.01f);
    CHECK(texts_apart(&s));
    arena_free(arena);
}

TEST(mermaid_journey_every_card_is_as_wide_as_the_widest_and_takes_its_sections_color) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "journey\n section First\n a: 3\n A much wider task: 4\n", &s));
    const MermaidItem *a = rect_around(&s, text_of(&s, "a"), MERMAID_TONE_SERIES);
    const MermaidItem *wide = text_of(&s, "A much wider task");
    CHECK(a && wide);
    if (a && wide) {
        CHECK_EQ(a->fill.series, 0);
        CHECK(a->stroke.tone == MERMAID_TONE_SERIES && a->stroke.series == 0 &&
              a->stroke.alpha == 1);
        CHECK(a->w > box_of(&s, wide).x1 - box_of(&s, wide).x0);
    }
    // A section's name is wrapped to its cards; every actor's name keeps clear of them.
    CHECK(draw(
        arena,
        "journey\n section A section name far wider than any card\n a: 3: Al, Someone long\n", &s));
    const MermaidItem *band = rect_around(&s, text_of(&s, "a"), MERMAID_TONE_SERIES),
                      *who = text_of(&s, "Someone long");
    CHECK(band && who && !text_of(&s, "A section name far wider than any card"));
    if (band && who) CHECK(box_of(&s, who).x1 < band->x);
    arena_free(arena);
}

TEST(mermaid_journey_limits) {
    Arena *arena = arena_new(KB(256));
    MermaidScene s;
    Str many = S("journey\n");
    for (u32 i = 0; i < 33; i++) many = str_fmt(arena, "%.*sT%u: 3: P%u\n", STR_ARG(many), i, i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("journey\n");
    for (u32 i = 0; i < 32; i++) many = str_fmt(arena, "%.*sT%u: 3: P%u\n", STR_ARG(many), i, i);
    CHECK(mermaid_draw(arena, many, k_m, &s));
    many = S("journey\n");
    for (u32 i = 0; i < 201; i++) many = str_fmt(arena, "%.*sT: 3\n", STR_ARG(many));
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("journey\n");
    for (u32 i = 0; i < 65; i++) many = str_fmt(arena, "%.*ssection S\n", STR_ARG(many));
    many = str_fmt(arena, "%.*sT: 3\n", STR_ARG(many));
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    arena_free(arena);
}

TEST(mermaid_journey_a_face_smiles_or_frowns_by_its_score) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    // At 3 the mouth is a straight segment; else a curve of many points.
    CHECK(draw(arena, "journey\n Meh: 3\n", &s));
    u32 curves = 0;
    for (u32 i = 0; i < s.item_count; i++)
        curves += s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 12;
    CHECK_EQ(curves, 0);
    f32 smile_mid = 0, smile_end = 0, frown_mid = 0, frown_end = 0;
    for (u32 pass = 0; pass < 2; pass++) {
        CHECK(draw(arena, pass ? "journey\n Bad: 1\n" : "journey\n Good: 4.5\n", &s));
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->count != 12) continue;
            f32 mid = s.points[it->first + 6].y, end = s.points[it->first].y;
            if (pass)
                frown_mid = mid, frown_end = end;
            else
                smile_mid = mid, smile_end = end;
        }
    }
    CHECK(smile_mid > smile_end); // the middle lower than the ends: a smile
    CHECK(frown_mid < frown_end);
    arena_free(arena);
}

TEST(mermaid_journey_what_is_not_understood_is_refused) {
    CHECK(refused("journey\n"));
    CHECK(refused("journey\n title only\n"));
    CHECK(refused("journey LR\n Task: 3\n"));
    CHECK(refused("journey\n Task\n"));
    CHECK(refused("journey\n Task: high: Me\n"));
    CHECK(refused("journey\n : 3: Me\n"));
    CHECK(!refused("journey\n Task: 3:\n"));
    // A line not understood among good ones.
    CHECK(refused("journey\n Good: 3\n Task\n"));
    CHECK(refused("journey\n Good: 3\n : 3: Me\n"));
    CHECK(refused("journey\n Good: 3\n Task: high: Me\n"));
    CHECK(!refused("journey\n Task: 9: Me\n")); // held to the scale
}

// --- timeline ---------------------------------------------------------------------------------

TEST(mermaid_timeline_periods_in_a_row_and_their_events_below) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "timeline\n title Social media\n 2002 : LinkedIn\n 2004 : Facebook : Google\n"
               "      : Flickr\n 2005 : Lunch at 12:30\n 2006\n",
               &s));
    CHECK(!strcmp(s.kind, "timeline"));
    const MermaidItem *p2002 = text_of(&s, "2002"), *p2004 = text_of(&s, "2004"),
                      *p2006 = text_of(&s, "2006"), *fb = text_of(&s, "Facebook"),
                      *google = text_of(&s, "Google"), *flickr = text_of(&s, "Flickr"),
                      *li = text_of(&s, "LinkedIn");
    CHECK(p2002 && p2004 && p2006 && fb && google && flickr && li);
    CHECK(text_of(&s, "Lunch at 12:30") != NULL);
    if (p2002 && p2004 && p2006 && fb && google && flickr && li) {
        CHECK(p2002->x < p2004->x && p2004->x < p2006->x);
        CHECK(p2002->y == p2004->y);
        CHECK(fb->x == p2004->x && google->x == p2004->x && flickr->x == p2004->x);
        CHECK(p2004->y < fb->y && fb->y < google->y && google->y < flickr->y);
        CHECK(li->y == fb->y);
    }
    // Each period a color of its own when there are no sections.
    u32 series[4] = {0};
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->stroke.tone == MERMAID_TONE_SERIES &&
            it->stroke.series < 4)
            series[it->stroke.series]++;
    }
    for (u32 k = 0; k < 4; k++) CHECK(series[k] > 0);
    arena_free(arena);
}

TEST(mermaid_timeline_sections_color_their_periods) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "timeline\n section Early\n 2002 : a\n 2003 : b\n section Late\n 2010 : c\n",
               &s));
    const MermaidItem *early = text_of(&s, "Early"), *late = text_of(&s, "Late"),
                      *p2002 = text_of(&s, "2002"), *p2003 = text_of(&s, "2003"),
                      *p2010 = text_of(&s, "2010");
    CHECK(early && late && p2002 && p2003 && p2010);
    if (early && late && p2002 && p2003 && p2010) {
        CHECK(early->y < p2002->y);
        CHECK(fabsf(early->x - (p2002->x + p2003->x) * 0.5f) < 0.5f);
        CHECK(late->x == p2010->x);
    }
    u32 first = 0, second = 0, other = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->stroke.tone != MERMAID_TONE_SERIES) continue;
        if (it->stroke.series == 0)
            first++;
        else if (it->stroke.series == 1)
            second++;
        else
            other++;
    }
    CHECK_EQ(first, 1 + 2 + 2); // its header, its periods, their events
    CHECK_EQ(second, 1 + 1 + 1);
    CHECK_EQ(other, 0);
    arena_free(arena);
}

TEST(mermaid_timeline_top_to_bottom_puts_events_to_the_right) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "timeline TD\n 2002 : a : b\n 2004 : c\n", &s));
    const MermaidItem *p2002 = text_of(&s, "2002"), *p2004 = text_of(&s, "2004"),
                      *a = text_of(&s, "a"), *b = text_of(&s, "b");
    CHECK(p2002 && p2004 && a && b);
    if (p2002 && p2004 && a && b) {
        CHECK(p2002->y < p2004->y && p2002->x == p2004->x);
        CHECK(p2002->x < a->x && a->x < b->x);
        CHECK(fabsf(a->y - p2002->y) < 0.5f);
    }
    CHECK(draw(arena, "timeline LR\n 2002 : a\n", &s));
    arena_free(arena);
}

// The box of a series' tone around a text, and that box.
static Box series_box(const MermaidScene *s, const char *text, const MermaidItem **item) {
    const MermaidItem *it = rect_around(s, text_of(s, text), MERMAID_TONE_SERIES);
    if (item) *item = it;
    return it ? box_of(s, it) : (Box){0, 0, 0, 0};
}

// The one level or upright line of the dim tone that is not dashed: the axis.
static const MermaidItem *axis_of(const MermaidScene *s) {
    const MermaidItem *axis = NULL;
    for (u32 i = 0; i < s->item_count; i++)
        if (s->items[i].kind == MERMAID_ITEM_LINE && s->items[i].stroke.tone == MERMAID_TONE_DIM &&
            s->items[i].dash == MERMAID_DASH_NONE)
            axis = &s->items[i];
    return axis;
}

static u32 dashed_lines(const MermaidScene *s, Box *out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++)
        if (s->items[i].kind == MERMAID_ITEM_LINE && s->items[i].dash == MERMAID_DASHED)
            out[n++] = box_of(s, &s->items[i]);
    return n;
}

TEST(mermaid_timeline_left_to_right_is_laid_out_like_mermaids) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "timeline\n title T\n section A\n 2001 : e1 : e2\n 2002\n section Empty\n"
               " section B\n 2003 : e3\n : e4\n 2000 : e5 :\n",
               &s));
    CHECK(texts_apart(&s));
    const MermaidItem *items[16];
    Box p1 = series_box(&s, "2001", &items[0]), p2 = series_box(&s, "2002", &items[1]),
        p3 = series_box(&s, "2003", &items[2]), p0 = series_box(&s, "2000", &items[3]),
        sa = series_box(&s, "A", &items[4]), se = series_box(&s, "Empty", &items[5]),
        sb = series_box(&s, "B", &items[6]), e1 = series_box(&s, "e1", &items[7]),
        e2 = series_box(&s, "e2", &items[8]), e3 = series_box(&s, "e3", &items[9]),
        e4 = series_box(&s, "e4", &items[10]), e5 = series_box(&s, "e5", &items[11]);
    bool all = true;
    for (u32 i = 0; i < 12; i++) all &= items[i] != NULL;
    CHECK(all);
    if (!all) {
        arena_free(arena);
        return;
    }
    f32 w = p1.x1 - p1.x0, step = p2.x0 - p1.x0;
    // Periods in a row, one slot apart, the empty section taking a slot of its own.
    CHECK(step > w);
    CHECK(p2.y0 == p1.y0 && p3.y0 == p1.y0 && p0.y0 == p1.y0);
    CHECK(fabsf(p3.x0 - p1.x0 - 3 * step) < 0.01f);
    CHECK(fabsf(p0.x0 - p1.x0 - 4 * step) < 0.01f);
    CHECK(fabsf((se.x0 - p1.x0) - 2 * step) < 0.01f && fabsf((se.x1 - se.x0) - w) < 0.01f);
    // Sections over their periods, as wide as them.
    CHECK(fabsf(sa.x0 - p1.x0) < 0.01f && fabsf(sa.x1 - p2.x1) < 0.01f);
    CHECK(fabsf(sb.x0 - p3.x0) < 0.01f && fabsf(sb.x1 - p0.x1) < 0.01f);
    CHECK(sa.y1 < p1.y0 && se.y0 == sa.y0 && sb.y1 == sa.y1);
    // Events stacked under their period, as wide as it, an empty one left out.
    CHECK(e1.x0 == p1.x0 && e2.x0 == p1.x0 && fabsf((e1.x1 - e1.x0) - w) < 0.01f);
    CHECK(e1.y0 > p1.y1 && e2.y0 > e1.y1);
    CHECK(e3.x0 == p3.x0 && e4.x0 == p3.x0 && e4.y0 > e3.y1 && e3.y0 == e1.y0);
    CHECK(e5.x0 == p0.x0 && e5.y0 == e1.y0);
    CHECK_EQ(count_texts(&s, ""), 0);
    // The arrow of time between the periods and their events, across all of them.
    const MermaidItem *axis = axis_of(&s);
    CHECK(axis != NULL);
    if (axis) {
        Box a = box_of(&s, axis);
        CHECK(a.y0 > p1.y1 && a.y1 < e1.y0);
        CHECK(a.x0 < p1.x0 && a.x1 > p0.x1);
    }
    // A dashed line from each period down to its last event.
    Box dash[8];
    CHECK_EQ(dashed_lines(&s, dash, 8), 3);
    CHECK(fabsf(dash[0].x0 - center_x(p1)) < 0.5f && fabsf(dash[0].y0 - p1.y1) < 0.5f &&
          fabsf(dash[0].y1 - e2.y0) < 0.5f);
    CHECK(fabsf(dash[1].x0 - center_x(p3)) < 0.5f && fabsf(dash[1].y1 - e4.y0) < 0.5f);
    // The colors of the sections, shared by their periods and events, fainter further down.
    u32 a = items[4]->fill.series, e = items[5]->fill.series, b = items[6]->fill.series;
    CHECK(a != e && e != b && a != b);
    CHECK(items[0]->fill.series == a && items[1]->fill.series == a && items[7]->fill.series == a);
    CHECK(items[2]->fill.series == b && items[3]->fill.series == b && items[11]->fill.series == b);
    CHECK(items[4]->fill.alpha > items[0]->fill.alpha &&
          items[0]->fill.alpha > items[7]->fill.alpha);
    CHECK(text_of(&s, "A")->font & MERMAID_BOLD);
    CHECK(text_of(&s, "2001")->font & MERMAID_BOLD);
    CHECK(!(text_of(&s, "e1")->font & MERMAID_BOLD));
    arena_free(arena);
}

TEST(mermaid_timeline_top_to_bottom_is_laid_out_in_rows) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "timeline TD\n section A\n 2001 : e1 : two<br>lines\n 2002 : e3\n section B\n"
               " 2003\n",
               &s));
    CHECK(texts_apart(&s));
    const MermaidItem *items[8];
    Box p1 = series_box(&s, "2001", &items[0]), p2 = series_box(&s, "2002", &items[1]),
        p3 = series_box(&s, "2003", &items[2]), sa = series_box(&s, "A", &items[3]),
        sb = series_box(&s, "B", &items[4]), e1 = series_box(&s, "e1", &items[5]),
        e2 = series_box(&s, "two", &items[6]), e3 = series_box(&s, "e3", &items[7]);
    bool all = true;
    for (u32 i = 0; i < 8; i++) all &= items[i] != NULL;
    CHECK(all);
    if (all) {
        f32 w = p1.x1 - p1.x0;
        // Sections on the left, beside their periods; a period per row.
        CHECK(sa.x1 < p1.x0 && sb.x0 == sa.x0 && fabsf((sa.x1 - sa.x0) - w) < 0.01f);
        CHECK(fabsf(sa.y0 - p1.y0) < 0.01f || sa.y0 < p1.y0);
        CHECK(sa.y1 >= p2.y1 && sa.y1 < p3.y0 && sb.y0 <= p3.y0 && sb.y1 >= p3.y1);
        CHECK(p1.x0 == p2.x0 && p2.x0 == p3.x0 && p1.y1 < p2.y0 && p2.y1 < p3.y0);
        // Events to the right, in a row, centred on their period.
        CHECK(e1.x0 > p1.x1 && e2.x0 > e1.x1 && fabsf(e3.x0 - e1.x0) < 0.01f);
        CHECK(fabsf(center_y(e1) - center_y(p1)) < 0.5f &&
              fabsf(center_y(e2) - center_y(p1)) < 0.5f);
        CHECK(fabsf(center_y(e3) - center_y(p2)) < 0.5f);
        CHECK(e2.y1 - e2.y0 > e1.y1 - e1.y0);
        CHECK(e2.y1 <= p2.y0); // the row is as high as its highest event
        const MermaidItem *axis = axis_of(&s);
        CHECK(axis != NULL);
        if (axis) {
            Box a = box_of(&s, axis);
            CHECK(a.x0 > p1.x1 && a.x1 < e1.x0 && a.x0 == a.x1);
            CHECK(a.y0 < p1.y0 && a.y1 > p3.y1);
        }
        Box dash[4];
        CHECK_EQ(dashed_lines(&s, dash, 4), 2);
        CHECK(fabsf(dash[0].x0 - p1.x1) < 0.5f && fabsf(dash[0].x1 - e2.x0) < 0.5f &&
              fabsf(dash[0].y0 - center_y(p1)) < 0.5f);
    }
    arena_free(arena);
}

TEST(mermaid_timeline_texts_are_wrapped_and_periods_outside_sections_are_plain) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "timeline\n 1999 : a rather long event that goes on and on\n section A\n 2001 : y\n",
               &s));
    CHECK(text_of(&s, "a rather long event") != NULL);
    CHECK(text_of(&s, "that goes on and on") != NULL);
    const MermaidItem *plain = rect_around(&s, text_of(&s, "1999"), MERMAID_TONE_NODE),
                      *event =
                          rect_around(&s, text_of(&s, "that goes on and on"), MERMAID_TONE_NODE),
                      *y = rect_around(&s, text_of(&s, "y"), MERMAID_TONE_SERIES);
    CHECK(plain && event && y);
    if (plain && event && y) {
        CHECK(fabsf(plain->w - y->w) < 0.01f);
        CHECK(fabsf(event->w - y->w) < 0.01f);
        CHECK(event->w >= mermaid_text_width(k_m, S("that goes on and on")) + 2 * k_m.cell_w);
        CHECK(event->w < mermaid_text_width(k_m, S("that goes on and on")) + 4 * k_m.cell_w);
    }
    arena_free(arena);
}

// The lines of a picture's texts that lie in one box, top to bottom, joined with '\n'.
static Str lines_in(Arena *arena, const MermaidScene *s, Box b) {
    Str out = {0};
    f32 last = -1e9f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_TEXT || !box_in(box_of(s, it), b) || it->y <= last) continue;
        out = out.len ? str_fmt(arena, "%.*s\n%.*s", STR_ARG(out), STR_ARG(it->text)) : it->text;
        last = it->y;
    }
    return out;
}

TEST(mermaid_timeline_and_mermaid_journey_wrap_words_and_keep_lines) {
    // Columns: 22 at most per line; a <br> keeps its line, blanks between words count once.
    static const struct {
        const char *in, *out;
    } k_cases[] = {
        {"aaaaaaaaaaaaaaaaaaaa<br>bbbbbbbbbbbbbbbbbbbb",
         "aaaaaaaaaaaaaaaaaaaa\nbbbbbbbbbbbbbbbbbbbb"},
        {"one   two    three", "one two three"},
        {"aaaaaaaaaa bbbbbbbbbbb", "aaaaaaaaaa bbbbbbbbbbb"},
        {"aaaaaaaaaa bbbbbbbbbbbb", "aaaaaaaaaa\nbbbbbbbbbbbb"},
        {"x<br>y z", "x\ny z"},
        {"averyveryveryverylongwordindeed is here", "averyveryveryverylongwordindeed\nis here"},
    };
    for (u32 k = 0; k < ARRAY_LEN(k_cases); k++) {
        for (u32 kind = 0; kind < 3; kind++) {
            Arena *arena = arena_new(KB(64));
            MermaidScene s;
            Str source = kind == 0   ? str_fmt(arena, "timeline\n 2001 : %s\n", k_cases[k].in)
                         : kind == 1 ? str_fmt(arena, "timeline\n %s : e\n", k_cases[k].in)
                                     : str_fmt(arena, "journey\n %s: 3\n", k_cases[k].in);
            CHECK(mermaid_draw(arena, source, k_m, &s));
            Str first = {0};
            usize nl = str_find_char(str_from_cstr(k_cases[k].out), '\n');
            first = str_sub(str_from_cstr(k_cases[k].out), 0, nl == STR_NPOS ? 999 : nl);
            const MermaidItem *t = text_of(&s, str_cstr(arena, first));
            const MermaidItem *box =
                rect_around(&s, t, kind == 2 ? MERMAID_TONE_NODE : MERMAID_TONE_SERIES);
            CHECK(box != NULL);
            if (box) CHECK_STR(lines_in(arena, &s, box_of(&s, box)), str_from_cstr(k_cases[k].out));
            // An event's box is as high as its lines, and no blank line starts it.
            u32 lines = 1;
            for (const char *c = k_cases[k].out; *c; c++) lines += *c == '\n';
            if (box && kind == 0) CHECK(fabsf(box->h - (f32)lines * 16 - 16 * 0.6f) < 0.01f);
            if (box && kind == 2) CHECK(fabsf(box->h - (f32)lines * 16 - 16 * 1.4f) < 0.01f);
            arena_free(arena);
        }
    }
}

TEST(mermaid_timeline_titles_names_and_slots) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "timeline\n title Our history\n 2001: e1\n", &s));
    const MermaidItem *title = text_of(&s, "Our history"), *e1 = text_of(&s, "e1");
    CHECK(title && e1 && text_of(&s, "2001"));
    if (title && e1) CHECK(title->y < e1->y && (title->font & MERMAID_BOLD));
    CHECK(draw(arena, "---\ntitle: Front\n---\ntimeline\n 2001 : e\n", &s));
    CHECK(text_of(&s, "Front") != NULL);
    // A period before any section is plain and takes the first slot; the section after it
    // starts at the next, and a long section name is wrapped.
    CHECK(draw(arena,
               "timeline\n 1999 : x\n section A rather long name for a section here\n 2001 : y\n"
               " 2002 : one<br>two<br>three<br>four<br>five<br>six<br>seven<br>eight<br>nine\n"
               " 2003\n",
               &s));
    Box p99 = series_box(&s, "1999", NULL), p01 = series_box(&s, "2001", NULL),
        p02 = series_box(&s, "2002", NULL), p03 = series_box(&s, "2003", NULL);
    const MermaidItem *plain = rect_around(&s, text_of(&s, "1999"), MERMAID_TONE_NODE);
    CHECK(plain != NULL);
    const MermaidItem *sec =
        rect_around(&s, text_of(&s, "A rather long name for"), MERMAID_TONE_SERIES);
    CHECK(sec && text_of(&s, "a section here"));
    if (plain && sec) {
        Box p = box_of(&s, plain), b = box_of(&s, sec);
        f32 step = p01.x0 - p.x0;
        CHECK(step > 0 && fabsf((p02.x0 - p01.x0) - step) < 0.01f);
        CHECK(fabsf((p03.x0 - p02.x0) - step) < 0.01f); // a tall event does not widen a slot
        CHECK(fabsf(b.x0 - p01.x0) < 0.01f && fabsf(b.x1 - p03.x1) < 0.01f);
        CHECK(b.x0 > p.x1);
        (void)p99;
    }
    arena_free(arena);
}

TEST(mermaid_timeline_every_text_sizes_the_boxes) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    // The widest text is the second event of the second period: every box takes its width.
    CHECK(draw(arena,
               "timeline\n title T\n section S\n 2001 : a\n"
               " 2002 : b : a rather wider event\n",
               &s));
    CHECK(!text_of(&s, "title T"));
    Box p1 = series_box(&s, "2001", NULL), p2 = series_box(&s, "2002", NULL);
    const MermaidItem *wide = text_of(&s, "a rather wider event");
    CHECK(wide != NULL);
    if (wide) {
        f32 w = box_of(&s, wide).x1 - box_of(&s, wide).x0;
        CHECK(p1.x1 - p1.x0 > w && fabsf((p1.x1 - p1.x0) - (p2.x1 - p2.x0)) < 0.01f);
    }
    // The second section's name is the widest text here.
    CHECK(draw(arena, "timeline\n section S\n 2001 : a\n section A section named long\n", &s));
    const MermaidItem *named = text_of(&s, "A section named long");
    p1 = series_box(&s, "2001", NULL);
    CHECK(named && p1.x1 - p1.x0 > box_of(&s, named).x1 - box_of(&s, named).x0);
    // Down the page, a row grows with the tallest event of its period, the second here.
    CHECK(draw(arena, "timeline TD\n section S\n 2001 : a\n 2002 : b : c<br>d<br>e<br>f\n 2003\n",
               &s));
    Box r1 = series_box(&s, "2001", NULL), tall = series_box(&s, "c", NULL),
        r3 = series_box(&s, "2003", NULL);
    CHECK(tall.y0 > r1.y1 && tall.y1 < r3.y0 && tall.y1 - tall.y0 > 3 * (r1.y1 - r1.y0) / 2);
    arena_free(arena);
}

TEST(mermaid_timeline_limits) {
    Arena *arena = arena_new(KB(256));
    MermaidScene s;
    Str many = S("timeline\n");
    for (u32 i = 0; i < 100; i++) many = str_fmt(arena, "%.*s%u : e\n", STR_ARG(many), i);
    CHECK(mermaid_draw(arena, many, k_m, &s));
    // More periods than that are refused, however many lines follow the one too many.
    for (u32 i = 100; i < 103; i++) many = str_fmt(arena, "%.*s%u : e\n", STR_ARG(many), i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("timeline\n 2000");
    for (u32 i = 0; i < 51; i++) many = str_fmt(arena, "%.*s : e%u", STR_ARG(many), i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("timeline\n 2000\n");
    for (u32 i = 0; i < 51; i++) many = str_fmt(arena, "%.*s : e%u\n", STR_ARG(many), i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("timeline\n");
    for (u32 i = 0; i < 33; i++) many = str_fmt(arena, "%.*ssection S%u\n", STR_ARG(many), i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    arena_free(arena);
}

TEST(mermaid_timeline_what_is_not_understood_is_refused) {
    CHECK(refused("timeline\n"));
    CHECK(refused("timeline RL\n 2002 : a\n"));
    CHECK(refused("timeline\n : orphan\n"));
    CHECK(refused("timeline\n : x\n 2002 : a\n"));
    CHECK(refused("timeline\n  : 2002\n"));
    CHECK(!refused("timeline\n section Only\n"));
}

// --- gitGraph ---------------------------------------------------------------------------------

// The commits: filled circles and squares of a series, larger than a dot.
static u32 commits(const MermaidScene *s) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_SERIES &&
             it->fill.alpha == 1 && fabsf(it->w - k_m.line_h * 1.2f) < 0.01f;
    }
    return n;
}

TEST(mermaid_gitgraph_commits_go_along_their_branch_lanes) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph\n commit id: \"one\"\n branch develop\n commit id: \"two\"\n"
               " checkout main\n commit id: \"three\"\n merge develop id: \"four\"\n",
               &s));
    CHECK(!strcmp(s.kind, "gitgraph"));
    CHECK_EQ(commits(&s), 4);
    const MermaidItem *one = text_of(&s, "one"), *two = text_of(&s, "two"),
                      *three = text_of(&s, "three"), *four = text_of(&s, "four"),
                      *main = text_of(&s, "main"), *develop = text_of(&s, "develop");
    CHECK(one && two && three && four && main && develop);
    if (one && two && three && four && main && develop) {
        CHECK(one->x < two->x && two->x < three->x && three->x < four->x);
        CHECK(one->y == three->y && three->y == four->y);
        CHECK(two->y > one->y);
        CHECK(main->x < one->x && develop->y > main->y);
        CHECK(fabsf((develop->y - main->y) - (two->y - one->y)) < 0.5f);
    }
    arena_free(arena);
}

TEST(mermaid_gitgraph_commits_without_an_id_get_one_of_mermaids_form) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "gitGraph\n commit\n commit\n", &s));
    u32 ids = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_TEXT || it->text.len != 9 || it->text.ptr[1] != '-') continue;
        CHECK(it->text.ptr[0] == '0' + (char)ids);
        ids++;
    }
    CHECK_EQ(ids, 2);
    arena_free(arena);
}

TEST(mermaid_gitgraph_tags_and_types) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(
        draw(arena,
             "gitGraph\n commit id: \"a\" tag: \"v1\" tag: \"stable\"\n"
             " commit id: \"b\" type: REVERSE msg: \"hidden\"\n commit id: \"c\" type: highlight\n",
             &s));
    const MermaidItem *a = text_of(&s, "a"), *v1 = text_of(&s, "v1"),
                      *stable = text_of(&s, "stable");
    CHECK(a && v1 && stable);
    if (a && v1 && stable) {
        CHECK(v1->y < a->y && stable->y < v1->y); // over the commit, stacked
        CHECK(v1->x == a->x);
    }
    CHECK(text_of(&s, "hidden") == NULL);
    // The highlighted commit is a square.
    u32 squares = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        squares += it->kind == MERMAID_ITEM_RECT && it->stroke.tone == MERMAID_TONE_SERIES &&
                   it->radius == 0 && it->fill.tone == MERMAID_TONE_PAGE;
    }
    CHECK_EQ(squares, 1);
    arena_free(arena);
}

TEST(mermaid_gitgraph_ordered_branches_keep_their_order_and_a_title_is_shown) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph\n title History\n commit\n branch one order: 1\n branch two order: 2\n"
               " branch tie order: 1\n branch none\n",
               &s));
    const MermaidItem *main = text_of(&s, "main"), *one = text_of(&s, "one"),
                      *two = text_of(&s, "two"), *tie = text_of(&s, "tie"),
                      *none = text_of(&s, "none"), *title = text_of(&s, "History");
    CHECK(main && one && two && tie && none && title);
    if (main && one && two && tie && none && title) {
        CHECK(main->y < none->y && none->y < one->y && one->y < tie->y && tie->y < two->y);
        CHECK(title->y < main->y);
    }
    arena_free(arena);
}

TEST(mermaid_gitgraph_lanes_follow_their_order) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph\n commit\n branch late order: 2\n branch early order: 1\n"
               " branch plain\n branch \"cherry-pick\"\n commit\n",
               &s));
    const MermaidItem *main = text_of(&s, "main"), *late = text_of(&s, "late"),
                      *early = text_of(&s, "early"), *plain = text_of(&s, "plain"),
                      *quoted = text_of(&s, "cherry-pick");
    CHECK(main && late && early && plain && quoted);
    if (main && late && early && plain && quoted) {
        CHECK(main->y < plain->y && plain->y < quoted->y);
        CHECK(quoted->y < early->y && early->y < late->y);
    }
    arena_free(arena);
}

TEST(mermaid_gitgraph_cherry_pick_tags_its_source) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n"
               " checkout main\n cherry-pick id: \"b\"\n",
               &s));
    CHECK(text_of(&s, "cherry-pick:b") != NULL);
    CHECK(draw(arena,
               "gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n checkout main\n"
               " commit id: \"c\"\n merge dev id: \"m\"\n checkout dev\n"
               " cherry-pick id: \"m\" parent: \"c\" tag: \"picked\"\n",
               &s));
    CHECK(text_of(&s, "picked") != NULL);
    arena_free(arena);
}

TEST(mermaid_gitgraph_top_to_bottom_and_bottom_to_top) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    const char *body = " commit id: \"x\"\n branch dev\n commit id: \"y\"\n";
    CHECK(mermaid_draw(arena, str_fmt(arena, "gitGraph TB:\n%s", body), k_m, &s));
    const MermaidItem *x = text_of(&s, "x"), *y = text_of(&s, "y");
    CHECK(x && y);
    if (x && y) CHECK(x->y < y->y && x->x < y->x);
    CHECK(mermaid_draw(arena, str_fmt(arena, "gitGraph BT:\n%s", body), k_m, &s));
    x = text_of(&s, "x"), y = text_of(&s, "y");
    CHECK(x && y);
    if (x && y) CHECK(x->y > y->y && x->x < y->x);
    CHECK(mermaid_draw(arena, str_fmt(arena, "gitGraph LR:\n%s", body), k_m, &s));
    CHECK(mermaid_draw(arena, str_fmt(arena, "gitGraph:\n%s", body), k_m, &s));
    arena_free(arena);
}

// The commit whose label is `id`: the circle (or square) of a series nearest the label, on
// the side `side` says (0 above it, 1 right of it).
static const MermaidItem *commit_of(const MermaidScene *s, const char *id, int side) {
    const MermaidItem *label = text_of(s, id), *best = NULL;
    if (!label) return NULL;
    Box l = box_of(s, label);
    f32 best_d = 1e9f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        bool body =
            it->kind == MERMAID_ITEM_RECT &&
            ((it->fill.tone == MERMAID_TONE_SERIES && it->fill.alpha == 1) ||
             (it->fill.tone == MERMAID_TONE_PAGE && it->stroke.tone == MERMAID_TONE_SERIES));
        if (!body) continue;
        Box b = box_of(s, it);
        bool placed = side == 0 ? fabsf(center_x(b) - center_x(l)) < 0.5f && b.y1 < l.y0
                                : fabsf(center_y(b) - center_y(l)) < 0.5f && b.x0 > l.x1;
        f32 d = side == 0 ? l.y0 - b.y1 : b.x0 - l.x1;
        if (placed && d < best_d) best = it, best_d = d;
    }
    return best;
}

// The links: lines of a series, thicker than the lanes.
static u32 links_of(const MermaidScene *s, const MermaidItem **out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_SERIES &&
            it->dash == MERMAID_DASH_NONE)
            out[n++] = it;
    }
    return n;
}

static bool near_point(MermaidPoint a, f32 x, f32 y) {
    return fabsf(a.x - x) < 0.5f && fabsf(a.y - y) < 0.5f;
}

TEST(mermaid_gitgraph_tags_make_room_and_point_at_their_commit) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    // A card per tag, its point under it toward the commit.
    CHECK(draw(arena, "gitGraph\n commit id: \"a\" tag: \"v1\"\n commit id: \"b\"\n", &s));
    const MermaidItem *cards[4], *tips[4], *a = commit_of(&s, "a", 0);
    CHECK_EQ(items_of(&s, MERMAID_ITEM_RECT, MERMAID_TONE_NOTE, cards, 4), 1);
    CHECK_EQ(items_of(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_NOTE, tips, 4), 1);
    CHECK(a != NULL);
    if (a) {
        Box card = box_of(&s, cards[0]), tip = box_of(&s, tips[0]), ca = box_of(&s, a);
        CHECK(tip.y0 >= card.y1 - 0.01f && tip.y1 > card.y1 && tip.y1 <= ca.y0);
        CHECK(fabsf(center_x(tip) - center_x(ca)) < 0.5f);
    }
    // A wide tag, on the first commit or the second, pushes the two apart.
    f32 plain = 0, wide_first = 0, wide_second = 0;
    const char *k_sources[] = {
        "gitGraph\n commit id: \"a\"\n commit id: \"b\"\n",
        "gitGraph\n commit id: \"a\" tag: \"t\" tag: \"a-long-tag-name\"\n commit id: \"b\"\n",
        "gitGraph\n commit id: \"a\"\n commit id: \"b\" tag: \"a-long-tag-name\"\n"};
    f32 *steps[] = {&plain, &wide_first, &wide_second};
    for (u32 k = 0; k < 3; k++) {
        CHECK(draw(arena, k_sources[k], &s));
        const MermaidItem *ca = commit_of(&s, "a", 0), *cb = commit_of(&s, "b", 0);
        CHECK(ca && cb && texts_apart(&s));
        if (ca && cb) *steps[k] = center_x(box_of(&s, cb)) - center_x(box_of(&s, ca));
    }
    CHECK(wide_first > plain && fabsf(wide_first - wide_second) < 0.01f);
    // Down the page, long branch names keep their lanes apart, and long tags clear of the lane
    // to their left.
    CHECK(draw(arena,
               "gitGraph TB:\n commit id: \"a\"\n branch a-branch-with-a-long-name\n"
               " commit id: \"b\" tag: \"first-long-tag\" tag: \"second-long-tag\"\n"
               " branch another-long-branch-name\n commit\n",
               &s));
    CHECK(texts_apart(&s));
    const MermaidItem *ta = commit_of(&s, "a", 1);
    CHECK(ta != NULL);
    if (ta) CHECK(box_of(&s, text_of(&s, "second-long-tag")).x0 > box_of(&s, ta).x1);
    CHECK(draw(arena,
               "gitGraph TB:\n commit\n branch a-branch-with-a-long-name\n commit\n"
               " branch another-long-branch-name\n commit\n",
               &s));
    CHECK(texts_apart(&s));
    // A cherry-pick is linked to its commit on its branch and to the commit it copies.
    CHECK(draw(arena,
               "gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n checkout main\n"
               " cherry-pick id: \"b\"\n",
               &s));
    const MermaidItem *links[4];
    CHECK_EQ(links_of(&s, links, 4), 3);
    arena_free(arena);
}

TEST(mermaid_gitgraph_left_to_right_is_laid_out_like_mermaids) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n"
               " commit id: \"c\" tag: \"t1\"\n checkout main\n commit id: \"d\"\n"
               " merge dev id: \"m\"\n",
               &s));
    CHECK(texts_apart(&s));
    static const char *const k_ids[] = {"a", "b", "c", "d", "m"};
    Box c[5];
    const MermaidItem *ci[5];
    bool all = true;
    for (u32 i = 0; i < 5; i++) {
        ci[i] = commit_of(&s, k_ids[i], 0);
        all &= ci[i] != NULL;
        if (ci[i]) c[i] = box_of(&s, ci[i]);
    }
    CHECK(all);
    if (!all) {
        arena_free(arena);
        return;
    }
    // Each commit a step along time, on the lane of its branch.
    for (u32 i = 1; i < 5; i++) CHECK(c[i].x0 > c[i - 1].x1);
    CHECK(c[0].y0 == c[3].y0 && c[3].y0 == c[4].y0 && c[1].y0 == c[2].y0);
    CHECK(c[1].y0 > c[0].y1);
    CHECK(ci[1]->fill.series != ci[0]->fill.series && ci[2]->fill.series == ci[1]->fill.series);
    // Branch names at the start of their lanes, the lanes dashed along all of time.
    Box main = box_of(&s, text_of(&s, "main")), dev = box_of(&s, text_of(&s, "dev"));
    CHECK(main.x1 < c[0].x0 && fabsf(center_y(main) - center_y(c[0])) < 0.5f);
    CHECK(fabsf(center_x(main) - center_x(dev)) < 0.5f &&
          fabsf(center_y(dev) - center_y(c[1])) < 0.5f);
    CHECK(rect_around(&s, text_of(&s, "main"), MERMAID_TONE_SERIES) != NULL);
    Box lanes[4];
    CHECK_EQ(dashed_lines(&s, lanes, 4), 2);
    CHECK(fabsf(lanes[0].y0 - center_y(c[0])) < 0.5f && fabsf(lanes[1].y0 - center_y(c[1])) < 0.5f);
    CHECK(lanes[0].x0 <= main.x1 + k_m.cell_w && lanes[0].x1 > c[4].x1);
    // Links: along a lane, or across and then along the child's lane, or (a merge) along the
    // merged lane and then across into the merge.
    const MermaidItem *links[8];
    CHECK_EQ(links_of(&s, links, 8), 5);
    f32 x[5], y[5];
    for (u32 i = 0; i < 5; i++) x[i] = center_x(c[i]), y[i] = center_y(c[i]);
    // a -> b: leaves a downward, arrives at b level, in dev's color.
    const MermaidItem *ab = links[0];
    MermaidPoint p0 = s.points[ab->first], p1 = s.points[ab->first + 1],
                 pn = s.points[ab->first + ab->count - 1], pm = s.points[ab->first + ab->count - 2];
    CHECK(near_point(p0, x[0], y[0]) && near_point(pn, x[1], y[1]));
    CHECK(fabsf(p1.x - x[0]) < 0.5f && p1.y > y[0]);
    CHECK(fabsf(pm.y - y[1]) < 0.5f && pm.x < x[1]);
    CHECK_EQ(ab->stroke.series, ci[1]->fill.series);
    // The corner is rounded: no point at the sharp corner.
    for (u32 k = 0; k < ab->count; k++) CHECK(!near_point(s.points[ab->first + k], x[0], y[1]));
    // b -> c and a -> d: straight.
    CHECK_EQ(links[1]->count, 2);
    CHECK_EQ(links[2]->count, 2);
    CHECK(near_point(s.points[links[2]->first], x[0], y[0]) &&
          near_point(s.points[links[2]->first + 1], x[3], y[3]));
    // d -> m straight, then c -> m: along dev's lane, then up into m, in dev's color.
    const MermaidItem *cm = links[4];
    p0 = s.points[cm->first], p1 = s.points[cm->first + 1];
    pn = s.points[cm->first + cm->count - 1], pm = s.points[cm->first + cm->count - 2];
    CHECK(near_point(p0, x[2], y[2]) && near_point(pn, x[4], y[4]));
    CHECK(fabsf(p1.y - y[2]) < 0.5f && p1.x > x[2]);
    CHECK(fabsf(pm.x - x[4]) < 0.5f && pm.y > y[4]);
    CHECK_EQ(cm->stroke.series, ci[1]->fill.series);
    // The tag over its commit, the id under it on a patch.
    Box t = box_of(&s, text_of(&s, "t1"));
    CHECK(t.y1 < c[2].y0 && fabsf(center_x(t) - x[2]) < 0.5f);
    CHECK(rect_around(&s, text_of(&s, "t1"), MERMAID_TONE_NOTE) != NULL);
    CHECK(rect_around(&s, text_of(&s, "c"), MERMAID_TONE_GROUP) != NULL);
    arena_free(arena);
}

// Lines of the page's tone: the marks drawn on a commit.
static u32 page_lines_in(const MermaidScene *s, Box b) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_PAGE &&
             box_in(box_of(s, it), b);
    }
    return n;
}

TEST(mermaid_gitgraph_merges_reverts_and_cherry_picks_have_their_marks) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n checkout main\n"
               " commit id: \"r\" type: REVERSE\n merge dev id: \"m\"\n checkout dev\n"
               " commit id: \"x\"\n checkout main\n merge dev id: \"n\" type: REVERSE\n"
               " cherry-pick id: \"x\"\n commit id: \"z\"\n",
               &s));
    const MermaidItem *r = commit_of(&s, "r", 0), *m = commit_of(&s, "m", 0),
                      *n = commit_of(&s, "n", 0), *a = commit_of(&s, "a", 0),
                      *z = commit_of(&s, "z", 0);
    CHECK(r && m && n && a && z);
    if (r && m && n && a && z) {
        CHECK_EQ(page_lines_in(&s, box_of(&s, r)), 2); // crossed
        CHECK_EQ(page_lines_in(&s, box_of(&s, n)), 2); // a merge drawn as its type says
        CHECK_EQ(page_lines_in(&s, box_of(&s, a)), 0);
        // A merge is a double circle: a ring of the page inside it.
        u32 rings = 0;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            rings += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_NONE &&
                     it->stroke.tone == MERMAID_TONE_PAGE &&
                     box_in(box_of(&s, it), box_of(&s, m)) && it->w < m->w;
        }
        CHECK_EQ(rings, 1);
        // The cherry-pick: two cherries on stalks, and the tag naming its source.
        const MermaidItem *tag = text_of(&s, "cherry-pick:x");
        CHECK(tag != NULL);
        if (tag) {
            const MermaidItem *pick = NULL;
            Box t = box_of(&s, tag);
            for (u32 i = 0; i < s.item_count; i++) {
                const MermaidItem *it = &s.items[i];
                Box b = box_of(&s, it);
                if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_SERIES &&
                    it->fill.alpha == 1 && fabsf(center_x(b) - center_x(t)) < 0.5f && b.y0 > t.y1)
                    pick = it;
            }
            CHECK(pick != NULL);
            if (pick) {
                Box b = box_of(&s, pick);
                CHECK_EQ(page_lines_in(&s, b), 2);
                u32 cherries = 0;
                for (u32 i = 0; i < s.item_count; i++) {
                    const MermaidItem *it = &s.items[i];
                    cherries += it->kind == MERMAID_ITEM_RECT &&
                                it->fill.tone == MERMAID_TONE_PAGE && box_in(box_of(&s, it), b) &&
                                it->w < b.x1 - b.x0;
                }
                CHECK_EQ(cherries, 2);
                CHECK(box_of(&s, z).x0 > b.x1);
            }
        }
    }
    arena_free(arena);
}

TEST(mermaid_gitgraph_top_to_bottom_puts_labels_and_tags_on_the_left) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena,
               "gitGraph TB:\n commit id: \"a\" tag: \"one\" tag: \"two\"\n branch dev\n"
               " commit id: \"b\"\n checkout main\n merge dev id: \"m\"\n",
               &s));
    CHECK(texts_apart(&s));
    const MermaidItem *a = commit_of(&s, "a", 1), *b = commit_of(&s, "b", 1),
                      *m = commit_of(&s, "m", 1);
    CHECK(a && b && m);
    if (a && b && m) {
        Box ca = box_of(&s, a), cb = box_of(&s, b), cm = box_of(&s, m);
        CHECK(cb.y0 > ca.y1 && cm.y0 > cb.y1);
        CHECK(fabsf(ca.x0 - cm.x0) < 0.01f && cb.x0 > ca.x1);
        // Tags left of the id, the second further out, pointing right at the commit.
        Box one = box_of(&s, text_of(&s, "one")), two = box_of(&s, text_of(&s, "two")),
            id = box_of(&s, text_of(&s, "a"));
        CHECK(one.x1 < id.x0 && two.x1 < one.x0);
        CHECK(fabsf(center_y(one) - center_y(ca)) < 0.5f);
        // The labels of one lane clear of the lane to their left.
        CHECK(box_of(&s, text_of(&s, "b")).x0 > ca.x1);
        CHECK(box_of(&s, text_of(&s, "two")).x0 >= -0.5f);
        // Branch names above their lanes.
        Box main = box_of(&s, text_of(&s, "main")), dev = box_of(&s, text_of(&s, "dev"));
        CHECK(main.y1 < ca.y0 && fabsf(center_x(main) - center_x(ca)) < 0.5f);
        CHECK(fabsf(center_x(dev) - center_x(cb)) < 0.5f && fabsf(dev.y0 - main.y0) < 0.01f);
        // a -> b goes right first, then down; b -> m down dev's lane first, then left.
        const MermaidItem *links[4];
        CHECK_EQ(links_of(&s, links, 4), 3);
        MermaidPoint p1 = s.points[links[0]->first + 1];
        CHECK(fabsf(p1.y - center_y(ca)) < 0.5f && p1.x > center_x(ca));
        p1 = s.points[links[2]->first + 1];
        CHECK(fabsf(p1.x - center_x(cb)) < 0.5f && p1.y > center_y(cb));
    }
    CHECK(draw(arena, "gitGraph BT:\n commit id: \"a\"\n commit id: \"b\"\n", &s));
    const MermaidItem *ba = commit_of(&s, "a", 1), *bb = commit_of(&s, "b", 1);
    CHECK(ba && bb);
    if (ba && bb) {
        CHECK(box_of(&s, bb).y1 < box_of(&s, ba).y0);
        CHECK(box_of(&s, text_of(&s, "main")).y0 > box_of(&s, ba).y1); // the name at the bottom
    }
    arena_free(arena);
}

TEST(mermaid_gitgraph_ids_made_up_differ_and_stay_the_same) {
    Arena *arena = arena_new(KB(64));
    MermaidScene s;
    CHECK(draw(arena, "gitGraph\n commit\n commit\n commit\n", &s));
    Str ids[3];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 3; i++)
        if (s.items[i].kind == MERMAID_ITEM_TEXT && s.items[i].text.len == 9)
            ids[n++] = str_dup(arena, s.items[i].text);
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK(!str_eq(str_sub(ids[0], 2, 9), str_sub(ids[1], 2, 9)));
        CHECK(!str_eq(str_sub(ids[1], 2, 9), str_sub(ids[2], 2, 9)));
        CHECK(draw(arena, "gitGraph\n commit\n commit\n commit\n", &s));
        CHECK(text_of(&s, str_cstr(arena, ids[2])) != NULL);
        // An id is a commit's own: one written cannot take one already made up.
        CHECK(refused(str_cstr(
            arena, str_fmt(arena, "gitGraph\n commit\n commit id: \"%.*s\"\n", STR_ARG(ids[0])))));
    }
    arena_free(arena);
}

TEST(mermaid_gitgraph_limits) {
    Arena *arena = arena_new(KB(256));
    MermaidScene s;
    Str many = S("gitGraph\n");
    for (u32 i = 0; i < 301; i++) many = str_fmt(arena, "%.*scommit\n", STR_ARG(many));
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("gitGraph\n");
    for (u32 i = 0; i < 32; i++) many = str_fmt(arena, "%.*sbranch b%u\n", STR_ARG(many), i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    many = S("gitGraph\n commit");
    for (u32 i = 0; i < 9; i++) many = str_fmt(arena, "%.*s tag: \"t%u\"", STR_ARG(many), i);
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    CHECK(refused("gitGraph\n branch b order: 1000001\n"));
    // A cherry-pick past the most commits.
    many = S("gitGraph\n");
    for (u32 i = 0; i < 299; i++) many = str_fmt(arena, "%.*scommit\n", STR_ARG(many));
    many = str_fmt(arena, "%.*sbranch dev\ncommit id: \"last\"\n", STR_ARG(many));
    CHECK(mermaid_draw(arena, many, k_m, &s));
    many = str_fmt(arena, "%.*scheckout main\ncherry-pick id: \"last\"\n", STR_ARG(many));
    CHECK(!mermaid_draw(arena, many, k_m, &s));
    CHECK(!refused("gitGraph\n branch b order: 1000000\n"));
    arena_free(arena);
}

TEST(mermaid_gitgraph_mermaids_errors_are_refused) {
    CHECK(refused("gitGraph RL:\n commit\n"));
    CHECK(refused("gitGraph\n checkout nowhere\n"));
    CHECK(refused("gitGraph\n commit\n branch dev\n branch dev\n"));
    CHECK(refused("gitGraph\n commit\n branch main\n"));
    CHECK(refused("gitGraph\n commit\n branch dev order: -1\n"));
    CHECK(refused("gitGraph\n commit\n branch dev order: x\n"));
    CHECK(refused("gitGraph\n commit\n branch dev colour: 1\n"));
    CHECK(
        refused("gitGraph\n commit\n branch dev\n commit\n checkout main\n merge dev colour: 1\n"));
    CHECK(refused("gitGraph\n commit\n merge main\n"));
    CHECK(refused("gitGraph\n commit\n merge nowhere\n"));
    CHECK(refused("gitGraph\n commit\n branch dev\n checkout main\n merge dev\n"));
    CHECK(refused("gitGraph\n branch dev\n commit\n checkout main\n merge dev\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n commit id: \"a\"\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n cherry-pick id: \"a\"\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n branch dev\n cherry-pick id: \"zz\"\n"));
    CHECK(refused("gitGraph\n branch dev\n commit id: \"a\"\n checkout main\n"
                  " cherry-pick id: \"a\"\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n checkout main\n"
                  " commit\n merge dev id: \"m\"\n checkout dev\n cherry-pick id: \"m\"\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n checkout main\n"
                  " commit\n merge dev id: \"m\"\n checkout dev\n"
                  " cherry-pick id: \"m\" parent: \"zz\"\n"));
    CHECK(refused("gitGraph\n commit type: SIDEWAYS\n"));
    CHECK(refused("gitGraph\n commit colour: \"red\"\n"));
    CHECK(refused("gitGraph\n commit id: \"open\n"));
    CHECK(refused("gitGraph\n commit id:\n"));
    CHECK(refused("gitGraph\n branch dev order: -1\n"));
    CHECK(refused("gitGraph\n push\n"));
    CHECK(!refused("gitGraph\n commit\n switch main\n"));
    CHECK(refused("gitGraph\n xommit\n"));
    CHECK(refused("gitGraph\n commit foo\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"x\n"));
    CHECK(refused("gitGraph\n commit\n branch dev\n checkout main extra\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n branch dev\n commit\n checkout main\n"
                  " merge dev id: \"a\"\n"));
    CHECK(refused("gitGraph\n commit id: \"a\"\n branch dev\n cherry-pick tag: \"x\"\n"));
    // The parent of a cherry-picked merge is one of its two parents.
    static const char *const k_merge =
        "gitGraph\n commit id: \"a\"\n branch dev\n commit id: \"b\"\n checkout main\n"
        " commit id: \"c\"\n merge dev id: \"m\"\n checkout dev\n";
    Arena *arena = arena_new(KB(64));
    CHECK(!refused(
        str_cstr(arena, str_fmt(arena, "%scherry-pick id: \"m\" parent: \"b\"\n", k_merge))));
    CHECK(!refused(
        str_cstr(arena, str_fmt(arena, "%scherry-pick id: \"m\" parent: \"c\"\n", k_merge))));
    CHECK(refused(
        str_cstr(arena, str_fmt(arena, "%scherry-pick id: \"m\" parent: \"a\"\n", k_merge))));
    // Keywords in any case.
    CHECK(!refused("gitGraph\n COMMIT type: NORMAL\n BRANCH dev\n Commit\n CHECKOUT main\n"
                   " Merge dev TYPE: Highlight\n"));
    arena_free(arena);
}

// A commit's label hides a link that passes under it: an opaque box of the page's color lies
// on every link, under the label's text.
TEST(mermaid_gitgraph_labels_hide_the_links_under_them) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "gitGraph\n  commit id: \"first\"\n  branch develop\n  commit id: \"second\"\n"
               "  checkout main\n  merge develop id: \"third\"\n",
               &s));
    const char *ids[] = {"first", "second", "third"};
    for (u32 k = 0; k < ARRAY_LEN(ids); k++) {
        const MermaidItem *label = text_of(&s, ids[k]);
        CHECK(label != NULL);
        if (!label) continue;
        u32 text_index = (u32)(label - s.items), last_link = 0, page_box = 0;
        for (u32 i = 0; i < text_index; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE || it->kind == MERMAID_ITEM_STRIP) last_link = i;
            if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                it->x <= label->x && it->x + it->w >= label->x && it->y <= label->y &&
                it->y + it->h >= label->y)
                page_box = i;
        }
        CHECK(page_box > last_link);
    }
    arena_free(a);
}
