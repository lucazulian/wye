#include "test.h"

#include "text/mermaid.h"
#include "text/mermaid_draw.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const MermaidMetrics k_metrics = {8, 16, 24};

static bool near(f32 a, f32 b) {
    return fabsf(a - b) < 0.01f;
}

typedef struct Drawn {
    Arena *arena;
    MermaidScene s;
    bool ok;
} Drawn;

static Drawn draw(const char *text) {
    Drawn d = {.arena = arena_new(0)};
    d.ok = mermaid_draw(d.arena, str_from_cstr(text), k_metrics, &d.s);
    return d;
}

static bool refused(const char *text) {
    Drawn d = draw(text);
    bool no = !d.ok;
    arena_free(d.arena);
    return no;
}

static const MermaidItem *text_item(const MermaidScene *s, const char *text) {
    for (u32 i = 0; i < s->item_count; i++)
        if (s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, str_from_cstr(text)))
            return &s->items[i];
    return NULL;
}

static u32 count_text(const MermaidScene *s, const char *text) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++)
        n += s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, str_from_cstr(text));
    return n;
}

// The middle of a text, as to x.
static f32 text_mid(const MermaidItem *t) {
    return t->align == MERMAID_CENTER  ? t->x
           : t->align == MERMAID_RIGHT ? t->x - t->w * 0.5f
                                       : t->x + t->w * 0.5f;
}

// The smallest rectangle painted with `tone` that holds the text, or NULL.
static const MermaidItem *rect_around(const MermaidScene *s, const MermaidItem *t, u8 tone) {
    const MermaidItem *best = NULL;
    f32 cx = text_mid(t), cy = t->y + t->h * 0.5f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != tone) continue;
        if (cx < it->x || cx > it->x + it->w || cy < it->y || cy > it->y + it->h) continue;
        if (!best || it->w * it->h < best->w * best->h) best = it;
    }
    return best;
}

static u32 count_items(const MermaidScene *s, u8 kind, u8 fill_tone, u32 points) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == kind && it->fill.tone == fill_tone && (!points || it->count == points);
    }
    return n;
}

static u32 count_dashed_lines(const MermaidScene *s) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++)
        n += s->items[i].kind == MERMAID_ITEM_LINE && s->items[i].dash == MERMAID_DASHED;
    return n;
}

static bool rgb_rect(const MermaidScene *s, u32 rgb) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_RGB &&
            it->fill.rgb == rgb)
            return true;
    }
    return false;
}

// Every item inside the picture, and no coordinate that is not a number.
static bool inside(const MermaidScene *s) {
    f32 e = 1.5f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (!isfinite(it->x) || !isfinite(it->y)) return false;
        if (it->kind == MERMAID_ITEM_RECT) {
            if (it->x < -e || it->y < -e || it->x + it->w > s->width + e ||
                it->y + it->h > s->height + e)
                return false;
        } else if (it->kind == MERMAID_ITEM_TEXT) {
            if (it->y < -e || it->y + it->h > s->height + e) return false;
        } else {
            for (u32 k = 0; k < it->count; k++) {
                MermaidPoint p = s->points[it->first + k];
                if (!isfinite(p.x) || !isfinite(p.y) || p.x < -e || p.y < -e ||
                    p.x > s->width + e || p.y > s->height + e)
                    return false;
            }
        }
    }
    return true;
}

// --- class diagrams -----------------------------------------------------------------------------

TEST(mermaid_class_classes_members_and_inheritance) {
    Drawn d = draw("classDiagram\n"
                   "    Animal <|-- Duck\n"
                   "    Animal : +int age\n"
                   "    Animal: +isMammal()\n"
                   "    class Duck{\n"
                   "        +String beakColor\n"
                   "        +swim()\n"
                   "        -quack(int times) bool\n"
                   "    }\n");
    CHECK(d.ok);
    CHECK(d.s.kind && !strcmp(d.s.kind, "class"));
    const MermaidItem *animal = text_item(&d.s, "Animal"), *duck = text_item(&d.s, "Duck");
    CHECK(animal && duck);
    CHECK_EQ(count_text(&d.s, "Animal"), 1);
    CHECK(text_item(&d.s, "+int age"));
    CHECK(text_item(&d.s, "+isMammal()"));
    CHECK(text_item(&d.s, "+String beakColor"));
    CHECK(text_item(&d.s, "-quack(int times) : bool"));
    if (animal && duck) {
        CHECK(animal->font & MERMAID_BOLD);
        CHECK(animal->y < duck->y); // the parent above
    }
    // Attributes come before methods, left aligned in the box.
    const MermaidItem *attr = text_item(&d.s, "+String beakColor"),
                      *method = text_item(&d.s, "+swim()");
    if (attr && method && duck) {
        CHECK(attr->y < method->y);
        CHECK(attr->align == MERMAID_LEFT);
        CHECK(duck->y < attr->y);
        const MermaidItem *box = rect_around(&d.s, attr, MERMAID_TONE_NODE);
        CHECK(box && box == rect_around(&d.s, duck, MERMAID_TONE_NODE));
    }
    // A hollow triangle for the inheritance, at Animal.
    CHECK_EQ(count_items(&d.s, MERMAID_ITEM_POLYGON, MERMAID_TONE_PAGE, 3), 1);
    CHECK(inside(&d.s));
    arena_free(d.arena);
}

TEST(mermaid_class_compartments_are_divided_even_when_empty) {
    Drawn d = draw("classDiagram\nclass Lonely\n");
    CHECK(d.ok);
    u32 lines = 0;
    for (u32 i = 0; i < d.s.item_count; i++) lines += d.s.items[i].kind == MERMAID_ITEM_LINE;
    CHECK_EQ(lines, 2);
    arena_free(d.arena);
}

TEST(mermaid_class_generics_static_and_abstract) {
    Drawn d = draw("classDiagram\n"
                   "class Square~Shape~{\n"
                   "  int id\n"
                   "  List~int~ position\n"
                   "  List~List~int~~ grid\n"
                   "  setPoints(List~int~ points)\n"
                   "  getPoints() List~int~\n"
                   "  +count()$ int\n"
                   "  +draw()*\n"
                   "  String name$\n"
                   "  ~internal()\n"
                   "}\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "Square<Shape>"));
    CHECK(text_item(&d.s, "List<int> position"));
    CHECK(text_item(&d.s, "List<List<int>> grid"));
    CHECK(text_item(&d.s, "setPoints(List<int> points)"));
    CHECK(text_item(&d.s, "getPoints() : List<int>"));
    const MermaidItem *count = text_item(&d.s, "+count() : int");
    const MermaidItem *draw_m = text_item(&d.s, "+draw()"), *name = text_item(&d.s, "String name");
    CHECK(count && (count->font & MERMAID_UNDERLINE));
    CHECK(draw_m && (draw_m->font & MERMAID_ITALIC));
    CHECK(name && (name->font & MERMAID_UNDERLINE));
    CHECK(text_item(&d.s, "~internal()")); // a visibility, not a generic
    arena_free(d.arena);
}

TEST(mermaid_class_annotations_and_labels) {
    Drawn d = draw("classDiagram\n"
                   "class Shape {\n  <<interface>>\n  draw()\n}\n"
                   "<<enumeration>> Color\n"
                   "Color : RED\n"
                   "class Animal[\"An animal\"]\n"
                   "Animal --> Shape\n");
    CHECK(d.ok);
    const MermaidItem *iface = text_item(&d.s, "«interface»"), *shape = text_item(&d.s, "Shape");
    CHECK(iface && shape);
    if (iface && shape) {
        CHECK(iface->y < shape->y);
        CHECK(fabsf(text_mid(iface) - text_mid(shape)) < 1);
    }
    CHECK(text_item(&d.s, "«enumeration»"));
    CHECK(text_item(&d.s, "RED"));
    CHECK(text_item(&d.s, "An animal"));
    CHECK(!text_item(&d.s, "Animal"));
    arena_free(d.arena);
}

TEST(mermaid_class_relations_have_their_marks) {
    struct {
        const char *rel;
        u8 kind, tone;
        u32 points, count;
        bool dashed;
    } k_cases[] = {
        {"A <|-- B", MERMAID_ITEM_POLYGON, MERMAID_TONE_PAGE, 3, 1, false},
        {"A ..|> B", MERMAID_ITEM_POLYGON, MERMAID_TONE_PAGE, 3, 1, true},
        {"A *-- B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 4, 1, false},
        {"A o-- B", MERMAID_ITEM_POLYGON, MERMAID_TONE_PAGE, 4, 1, false},
        {"A --> B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 3, 1, false},
        {"A ..> B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 3, 1, true},
        {"A <|--|> B", MERMAID_ITEM_POLYGON, MERMAID_TONE_PAGE, 3, 2, false},
        {"A *--* B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 4, 2, false},
        {"A <--> B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 3, 2, false},
        {"A ()-- B", MERMAID_ITEM_RECT, MERMAID_TONE_PAGE, 0, 1, false},
        {"A --o B", MERMAID_ITEM_POLYGON, MERMAID_TONE_PAGE, 4, 1, false},
        {"A -- B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 3, 0, false},
        {"A .. B", MERMAID_ITEM_POLYGON, MERMAID_TONE_DIM, 3, 0, true},
    };
    for (usize k = 0; k < ARRAY_LEN(k_cases); k++) {
        char text[128];
        snprintf(text, sizeof text, "classDiagram\n%s\n", k_cases[k].rel);
        Drawn d = draw(text);
        CHECK(d.ok);
        u32 marks = count_items(&d.s, k_cases[k].kind, k_cases[k].tone, k_cases[k].points);
        // The lollipop's circle is the only small page-coloured rectangle with a radius.
        if (k_cases[k].kind == MERMAID_ITEM_RECT) {
            marks = 0;
            for (u32 i = 0; i < d.s.item_count; i++) {
                const MermaidItem *it = &d.s.items[i];
                marks += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                         it->radius > 0 && it->w < 16;
            }
        }
        if (marks != k_cases[k].count) printf("    %s: %u marks\n", k_cases[k].rel, marks);
        CHECK_EQ(marks, k_cases[k].count);
        CHECK_EQ(count_dashed_lines(&d.s), k_cases[k].dashed ? 1 : 0);
        arena_free(d.arena);
    }
}

TEST(mermaid_class_cardinalities_and_labels) {
    Drawn d = draw("classDiagram\nCustomer \"1\" --> \"*\" Ticket : buys\n");
    CHECK(d.ok);
    const MermaidItem *one = text_item(&d.s, "1"), *many = text_item(&d.s, "*");
    const MermaidItem *customer = text_item(&d.s, "Customer"), *ticket = text_item(&d.s, "Ticket");
    CHECK(one && many && customer && ticket && text_item(&d.s, "buys"));
    if (one && many && customer && ticket) {
        CHECK(one->y < many->y);
        CHECK(one->y > customer->y);
        CHECK(many->y < ticket->y);
    }
    arena_free(d.arena);
}

TEST(mermaid_class_parallel_relations_are_apart) {
    Drawn d = draw("classDiagram\nA --> B : one\nA --> B : two\n");
    CHECK(d.ok);
    const MermaidItem *one = text_item(&d.s, "one"), *two = text_item(&d.s, "two");
    CHECK(one && two);
    if (one && two) CHECK(fabsf(one->y - two->y) >= 16 || fabsf(one->x - two->x) >= one->w);
    arena_free(d.arena);
}

TEST(mermaid_class_namespaces_frame_their_classes) {
    Drawn d = draw("classDiagram\n"
                   "namespace BaseShapes {\n"
                   "  class Triangle\n"
                   "  class Rectangle {\n    double width\n  }\n"
                   "}\n"
                   "Shape <|-- Triangle\n");
    CHECK(d.ok);
    const MermaidItem *title = text_item(&d.s, "BaseShapes");
    const MermaidItem *tri = text_item(&d.s, "Triangle"), *rect = text_item(&d.s, "Rectangle");
    const MermaidItem *shape = text_item(&d.s, "Shape");
    CHECK(title && tri && rect && shape);
    if (title && tri && rect && shape) {
        const MermaidItem *frame = rect_around(&d.s, title, MERMAID_TONE_GROUP);
        CHECK(frame);
        CHECK(rect_around(&d.s, tri, MERMAID_TONE_GROUP) == frame);
        CHECK(rect_around(&d.s, rect, MERMAID_TONE_GROUP) == frame);
        CHECK(!rect_around(&d.s, shape, MERMAID_TONE_GROUP));
    }
    CHECK(refused("classDiagram\nnamespace A {\nnamespace B {\nclass C\n}\n}\n"));
    CHECK(refused("classDiagram\nnamespace A {\nclass C\n"));
    CHECK(refused("classDiagram\nnamespace {\n}\n"));
    arena_free(d.arena);
}

TEST(mermaid_class_notes) {
    Drawn d = draw("classDiagram\n"
                   "note \"From Duck till Zebra\"\n"
                   "Animal <|-- Duck\n"
                   "note for Duck \"can fly\\ncan swim<br>can dive\"\n");
    CHECK(d.ok);
    const MermaidItem *free = text_item(&d.s, "From Duck till Zebra");
    CHECK(free && rect_around(&d.s, free, MERMAID_TONE_NOTE));
    CHECK(text_item(&d.s, "can fly") && text_item(&d.s, "can swim") && text_item(&d.s, "can dive"));
    CHECK_EQ(count_dashed_lines(&d.s), 1);
    CHECK(refused("classDiagram\nnote for Duck unquoted\n"));
    CHECK(refused("classDiagram\nnote for \"x\"\n"));
    arena_free(d.arena);
}

TEST(mermaid_class_directions) {
    Drawn d = draw("classDiagram\ndirection LR\nA --> B\n");
    CHECK(d.ok);
    const MermaidItem *a = text_item(&d.s, "A"), *b = text_item(&d.s, "B");
    if (a && b) CHECK(text_mid(a) < text_mid(b));
    arena_free(d.arena);
    d = draw("classDiagram\ndirection BT\nA --> B\n");
    a = text_item(&d.s, "A"), b = text_item(&d.s, "B");
    CHECK(a && b && a->y > b->y);
    arena_free(d.arena);
    d = draw("classDiagram\ndirection RL\nA --> B\n");
    a = text_item(&d.s, "A"), b = text_item(&d.s, "B");
    CHECK(a && b && text_mid(a) > text_mid(b));
    arena_free(d.arena);
    CHECK(refused("classDiagram\ndirection XY\nA --> B\n"));
}

TEST(mermaid_class_styles) {
    Drawn d = draw("classDiagram\n"
                   "class A\nclass B\nclass C:::cold\nD\n"
                   "style A fill:#ff0000,color:#0000ff\n"
                   "classDef hot fill:#00ff00\n"
                   "classDef cold fill:#0000ee\n"
                   "cssClass \"B,D\" hot\n"
                   "E:::cold\n"
                   "click A href \"https://example.com\"\n"
                   "link B \"https://example.com\"\n"
                   "callback C \"fn\"\n");
    CHECK(d.ok);
    CHECK(rgb_rect(&d.s, 0xff0000));
    CHECK(rgb_rect(&d.s, 0x00ff00));
    CHECK(rgb_rect(&d.s, 0x0000ee));
    const MermaidItem *a = text_item(&d.s, "A");
    CHECK(a && a->fill.tone == MERMAID_TONE_RGB && a->fill.rgb == 0x0000ff);
    arena_free(d.arena);
    d = draw("classDiagram\nclass A\nclassDef default fill:#123456\n");
    CHECK(rgb_rect(&d.s, 0x123456));
    arena_free(d.arena);
}

TEST(mermaid_class_backquoted_names_and_titles) {
    Drawn d =
        draw("---\ntitle: Animals\n---\nclassDiagram\nclass `Big Cat`\n`Big Cat` --> Mouse\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "Big Cat") && text_item(&d.s, "Animals"));
    arena_free(d.arena);
    d = draw("classDiagram\ntitle Shapes\naccTitle: x\nclass A { }\nclass B {}\nclass C { +x }\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "Shapes") && text_item(&d.s, "+x"));
    arena_free(d.arena);
}

TEST(mermaid_class_refuses_what_it_does_not_understand) {
    CHECK(refused("classDiagram\n"));
    CHECK(refused("classDiagram LR\nA --> B\n"));
    CHECK(refused("classDiagram\nclass A {\n+x\n"));
    CHECK(refused("classDiagram\n}\n"));
    CHECK(refused("classDiagram\nA --x B\n"));
    CHECK(refused("classDiagram\nA ?? B\n"));
    CHECK(refused("classDiagram\nA --> \n"));
    CHECK(refused("classDiagram\nA --> B extra\n"));
    CHECK(refused("classDiagram\nclass A[\"x\n"));
    CHECK(refused("classDiagram\nclass A junk\n"));
    CHECK(refused("classDiagram\nclass A~T\n"));
    CHECK(refused("classDiagram\n<<interface>>\n"));
    CHECK(refused("classDiagram\nclassDef onlyname\n"));
    CHECK(refused("classDiagram\nA \"1 --> B\n"));
}

TEST(mermaid_class_limits) {
    // More classes than a graph holds are refused, not cut.
    char *text = malloc(64 * 1024);
    usize n = (usize)snprintf(text, 64, "classDiagram\n");
    for (u32 i = 0; i < MERMAID_MAX_NODES + 2; i++) n += (usize)sprintf(text + n, "class C%u\n", i);
    CHECK(refused(text));
    n = (usize)snprintf(text, 64, "classDiagram\n");
    for (u32 i = 0; i < 40; i++) n += (usize)sprintf(text + n, "C%u --> C%u\n", i, i + 1);
    Drawn d = draw(text);
    CHECK(d.ok && inside(&d.s));
    arena_free(d.arena);
    free(text);
}

// --- state diagrams -----------------------------------------------------------------------------

// The rectangle drawn as a filled dot (a start) or a ring (an end) of `tone`.
static u32 count_dots(const MermaidScene *s, u8 fill_tone, u8 stroke_tone) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == MERMAID_ITEM_RECT && it->fill.tone == fill_tone &&
             it->stroke.tone == stroke_tone && it->radius > 0 &&
             fabsf(it->radius * 2 - it->w) < 0.01f && it->w > 0 && it->w < 24;
    }
    return n;
}

TEST(mermaid_state_states_transitions_start_and_end) {
    Drawn d = draw("stateDiagram-v2\n"
                   "    [*] --> Still\n"
                   "    Still --> [*]\n"
                   "    Still --> Moving : push\n"
                   "    Moving --> Still\n"
                   "    Moving --> Crash\n"
                   "    Crash --> [*]\n");
    CHECK(d.ok);
    CHECK(d.s.kind && !strcmp(d.s.kind, "state"));
    const MermaidItem *still = text_item(&d.s, "Still"), *moving = text_item(&d.s, "Moving");
    CHECK(still && moving && text_item(&d.s, "Crash") && text_item(&d.s, "push"));
    if (still && moving) CHECK(still->y < moving->y);
    CHECK_EQ(count_dots(&d.s, MERMAID_TONE_TEXT, MERMAID_TONE_NONE), 2); // a start, an end's eye
    CHECK_EQ(count_dots(&d.s, MERMAID_TONE_PAGE, MERMAID_TONE_TEXT), 1); // one end's ring
    CHECK(inside(&d.s));
    arena_free(d.arena);
    d = draw("stateDiagram\ns1 --> s2\n");
    CHECK(d.ok && text_item(&d.s, "s1"));
    arena_free(d.arena);
}

TEST(mermaid_state_descriptions) {
    Drawn d = draw("stateDiagram-v2\n"
                   "state \"This is a state description\" as s2\n"
                   "s3 : first line\n"
                   "s3 : second line\n"
                   "state s4\n"
                   "s2 --> s3\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "This is a state description"));
    CHECK(!text_item(&d.s, "s2"));
    const MermaidItem *name = text_item(&d.s, "s3"), *first = text_item(&d.s, "first line");
    const MermaidItem *second = text_item(&d.s, "second line");
    CHECK(name && first && second && text_item(&d.s, "s4"));
    if (name && first && second) CHECK(name->y < first->y && first->y < second->y);
    arena_free(d.arena);
}

TEST(mermaid_state_composites_frame_what_they_hold) {
    Drawn d = draw("stateDiagram-v2\n"
                   "[*] --> First\n"
                   "state First {\n"
                   "    [*] --> fir\n"
                   "    fir --> [*]\n"
                   "    state Second {\n"
                   "        [*] --> sec\n"
                   "    }\n"
                   "    fir --> Second\n"
                   "}\n"
                   "First --> Last\n");
    CHECK(d.ok);
    const MermaidItem *first = text_item(&d.s, "First"), *fir = text_item(&d.s, "fir");
    const MermaidItem *sec = text_item(&d.s, "sec"), *last = text_item(&d.s, "Last");
    CHECK(first && fir && sec && last);
    if (first && fir && sec && last) {
        CHECK(first->font & MERMAID_BOLD);
        const MermaidItem *outer = rect_around(&d.s, first, MERMAID_TONE_GROUP);
        CHECK(outer);
        if (outer) {
            CHECK(fir->y > outer->y && fir->y + fir->h < outer->y + outer->h);
            CHECK(sec->y > outer->y && sec->y + sec->h < outer->y + outer->h);
            CHECK(last->y > outer->y + outer->h);
            const MermaidItem *inner = rect_around(&d.s, sec, MERMAID_TONE_GROUP);
            CHECK(inner && inner != outer && inner->w < outer->w);
        }
    }
    // A start in each scope: the diagram's, First's and Second's.
    CHECK_EQ(count_dots(&d.s, MERMAID_TONE_TEXT, MERMAID_TONE_NONE), 4); // 3 starts, 1 end's eye
    CHECK(inside(&d.s));
    arena_free(d.arena);
}

// Whether a line ends a little before the side from x0 to x1 at y (short of an arrow's head).
static bool line_end_on(const MermaidScene *s, f32 x0, f32 x1, f32 y) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
        MermaidPoint ends[2] = {s->points[it->first], s->points[it->first + it->count - 1]};
        for (u32 k = 0; k < 2; k++)
            if (ends[k].x > x0 && ends[k].x < x1 && fabsf(ends[k].y - y) < 12) return true;
    }
    return false;
}

TEST(mermaid_state_links_attach_to_frames_and_go_inside) {
    Drawn d = draw("stateDiagram-v2\n"
                   "A --> Comp\n"
                   "state Comp {\n  inner\n  other --> inner\n}\n"
                   "B --> inner\n");
    CHECK(d.ok);
    const MermaidItem *comp = text_item(&d.s, "Comp"), *inner = text_item(&d.s, "inner");
    if (comp && inner) {
        const MermaidItem *frame = rect_around(&d.s, comp, MERMAID_TONE_GROUP);
        const MermaidItem *box = rect_around(&d.s, inner, MERMAID_TONE_NODE);
        CHECK(frame && box);
        if (frame && box) {
            // A's link stops at the frame's top (short of the arrow's head), B's at inner's box.
            CHECK(line_end_on(&d.s, frame->x, frame->x + frame->w, frame->y));
            CHECK(line_end_on(&d.s, box->x, box->x + box->w, box->y) ||
                  line_end_on(&d.s, box->x, box->x + box->w, box->y + box->h));
        }
    }
    arena_free(d.arena);
}

TEST(mermaid_state_fork_join_and_choice) {
    Drawn d = draw("stateDiagram-v2\n"
                   "state fork_state <<fork>>\n"
                   "state join_state [[join]]\n"
                   "state if_state <<choice>>\n"
                   "[*] --> fork_state\n"
                   "fork_state --> A\nfork_state --> B\n"
                   "A --> join_state\nB --> join_state\n"
                   "join_state --> if_state\n"
                   "if_state --> C : yes\nif_state --> D : no\n");
    CHECK(d.ok);
    CHECK(!text_item(&d.s, "fork_state") && !text_item(&d.s, "if_state"));
    u32 bars = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        bars += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_TEXT &&
                it->w > it->h * 4;
    }
    CHECK_EQ(bars, 2);
    CHECK_EQ(count_items(&d.s, MERMAID_ITEM_POLYGON, MERMAID_TONE_NODE, 4), 1);
    arena_free(d.arena);
    // Across, the bars stand upright.
    d = draw("stateDiagram-v2\ndirection LR\nstate f <<fork>>\n[*] --> f\nf --> A\n");
    bars = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        bars += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_TEXT &&
                it->h > it->w * 4;
    }
    CHECK_EQ(bars, 1);
    arena_free(d.arena);
    CHECK(refused("stateDiagram-v2\nstate X {\n a\n}\nstate X <<fork>>\n"));
}

TEST(mermaid_state_notes_beside_their_state) {
    Drawn d = draw("stateDiagram-v2\n"
                   "[*] --> State1\n"
                   "State1 --> State2\n"
                   "note right of State1 : Important\n"
                   "note left of State2\n"
                   "    first line\n"
                   "    second line\n"
                   "end note\n");
    CHECK(d.ok);
    const MermaidItem *s1 = text_item(&d.s, "State1"), *s2 = text_item(&d.s, "State2");
    const MermaidItem *imp = text_item(&d.s, "Important"), *first = text_item(&d.s, "first line");
    CHECK(s1 && s2 && imp && first && text_item(&d.s, "second line"));
    if (s1 && s2 && imp && first) {
        CHECK(imp->x - imp->w * 0.5f > s1->x + s1->w * 0.5f);
        CHECK(first->x + first->w * 0.5f < s2->x - s2->w * 0.5f);
        CHECK(fabsf(imp->y - s1->y) < 16);
        CHECK(rect_around(&d.s, imp, MERMAID_TONE_NOTE));
    }
    CHECK_EQ(count_dashed_lines(&d.s), 2);
    CHECK(inside(&d.s));
    arena_free(d.arena);
    // A note beside a composite state or a fork does not turn what flows down sideways.
    d = draw("stateDiagram-v2\nstate C {\n  a --> b\n}\nnote right of C : n\n"
             "state f <<fork>>\nnote left of f : m\n[*] --> f\n");
    CHECK(d.ok);
    const MermaidItem *a = text_item(&d.s, "a"), *b = text_item(&d.s, "b");
    CHECK(a && b && a->y < b->y && fabsf(text_mid(a) - text_mid(b)) < 1);
    u32 bars = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        bars += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_TEXT &&
                it->w > it->h * 4;
    }
    CHECK_EQ(bars, 1);
    arena_free(d.arena);
    CHECK(refused("stateDiagram-v2\nnote over A : x\n"));
    CHECK(refused("stateDiagram-v2\nnote right of A\nnever ended\n"));
    CHECK(refused("stateDiagram-v2\nnote right A : x\n"));
}

TEST(mermaid_state_concurrent_regions) {
    Drawn d = draw("stateDiagram-v2\n"
                   "[*] --> Active\n"
                   "state Active {\n"
                   "    [*] --> NumLockOff\n"
                   "    NumLockOff --> NumLockOn : EvNumLockPressed\n"
                   "    --\n"
                   "    [*] --> CapsLockOff\n"
                   "    CapsLockOff --> CapsLockOn : EvCapsLockPressed\n"
                   "    --\n"
                   "    [*] --> ScrollLockOff\n"
                   "}\n");
    CHECK(d.ok);
    CHECK_EQ(count_dashed_lines(&d.s), 2);
    const MermaidItem *num = text_item(&d.s, "NumLockOff"), *caps = text_item(&d.s, "CapsLockOff");
    const MermaidItem *scroll = text_item(&d.s, "ScrollLockOff");
    CHECK(num && caps && scroll);
    // Side by side, each region with its own start.
    if (num && caps && scroll)
        CHECK(text_mid(num) < text_mid(caps) && text_mid(caps) < text_mid(scroll));
    CHECK_EQ(count_dots(&d.s, MERMAID_TONE_TEXT, MERMAID_TONE_NONE), 4);
    CHECK(inside(&d.s));
    arena_free(d.arena);
    CHECK(refused("stateDiagram-v2\nA --> B\n--\n"));
}

TEST(mermaid_state_directions_inside_composites) {
    Drawn d = draw("stateDiagram-v2\n"
                   "state Outer {\n  direction LR\n  a --> b\n}\n"
                   "Outer --> After\n");
    CHECK(d.ok);
    const MermaidItem *a = text_item(&d.s, "a"), *b = text_item(&d.s, "b");
    const MermaidItem *outer = text_item(&d.s, "Outer"), *after = text_item(&d.s, "After");
    CHECK(a && b && outer && after);
    if (a && b && outer && after) {
        CHECK(text_mid(a) < text_mid(b) && fabsf(a->y - b->y) < 1);
        CHECK(outer->y < after->y);
    }
    arena_free(d.arena);
}

TEST(mermaid_state_styles) {
    Drawn d = draw("stateDiagram-v2\n"
                   "classDef bad fill:#ff0000,color:#ffffff,font-weight:bold\n"
                   "classDef good fill:#00ff00\n"
                   "[*] --> Ok:::good\n"
                   "Ok --> Fail\n"
                   "class Fail bad\n"
                   "Other:::good\n"
                   "style Ok,Other stroke:#0000ff\n");
    CHECK(d.ok);
    CHECK(rgb_rect(&d.s, 0xff0000) && rgb_rect(&d.s, 0x00ff00));
    const MermaidItem *fail = text_item(&d.s, "Fail");
    CHECK(fail && fail->fill.rgb == 0xffffff && (fail->font & MERMAID_BOLD));
    arena_free(d.arena);
}

TEST(mermaid_state_refuses_what_it_does_not_understand) {
    CHECK(refused("stateDiagram-v2\n"));
    CHECK(refused("stateDiagram-v2 LR\nA --> B\n"));
    CHECK(refused("stateDiagram-v2\n}\n"));
    CHECK(refused("stateDiagram-v2\nstate X {\nA --> B\n"));
    CHECK(refused("stateDiagram-v2\nhide empty description\n"));
    CHECK(refused("stateDiagram-v2\nA --> B junk\n"));
    CHECK(refused("stateDiagram-v2\nA --> \n"));
    CHECK(refused("stateDiagram-v2\nstate \"x\" A\n"));
    CHECK(refused("stateDiagram-v2\nstate \"x\n"));
    CHECK(refused("stateDiagram-v2\nstate A <<weird>>\n"));
    CHECK(refused("stateDiagram-v2\nA:::\n"));
    CHECK(refused("stateDiagram-v2\ndirection UP\n"));
    // Composite states nest ten deep, no more.
    char text[2048];
    usize n = (usize)snprintf(text, sizeof text, "stateDiagram-v2\n");
    for (u32 i = 0; i < 10; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "state S%u {\n", i);
    n += (usize)snprintf(text + n, sizeof text - n, "deep\n");
    for (u32 i = 0; i < 10; i++) n += (usize)snprintf(text + n, sizeof text - n, "}\n");
    Drawn d = draw(text);
    CHECK(d.ok && text_item(&d.s, "deep") && inside(&d.s));
    arena_free(d.arena);
    n = (usize)snprintf(text, sizeof text, "stateDiagram-v2\n");
    for (u32 i = 0; i < 11; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "state S%u {\n", i);
    for (u32 i = 0; i < 11; i++) n += (usize)snprintf(text + n, sizeof text - n, "}\n");
    CHECK(refused(text));
}

// --- entity-relationship diagrams ---------------------------------------------------------------

TEST(mermaid_er_entities_and_relationships) {
    Drawn d = draw("erDiagram\n"
                   "    CUSTOMER ||--o{ ORDER : places\n"
                   "    ORDER ||--|{ LINE-ITEM : contains\n"
                   "    CUSTOMER }|..|{ DELIVERY-ADDRESS : uses\n");
    CHECK(d.ok);
    CHECK(d.s.kind && !strcmp(d.s.kind, "er"));
    const MermaidItem *customer = text_item(&d.s, "CUSTOMER"), *order = text_item(&d.s, "ORDER");
    CHECK(customer && order && text_item(&d.s, "LINE-ITEM") && text_item(&d.s, "DELIVERY-ADDRESS"));
    CHECK(text_item(&d.s, "places") && text_item(&d.s, "contains") && text_item(&d.s, "uses"));
    if (customer && order) {
        CHECK(customer->y < order->y);
        CHECK(customer->font & MERMAID_BOLD);
    }
    CHECK_EQ(count_dashed_lines(&d.s), 1);
    // Zero-or-more ends with a ring.
    u32 rings = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        rings += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                 it->stroke.tone == MERMAID_TONE_DIM && it->radius > 0;
    }
    CHECK_EQ(rings, 1);
    CHECK(inside(&d.s));
    arena_free(d.arena);
}

TEST(mermaid_er_attributes_in_columns) {
    Drawn d = draw("erDiagram\n"
                   "CAR {\n"
                   "    string registrationNumber PK\n"
                   "    string make\n"
                   "    int ownerId FK, UK \"the owner\"\n"
                   "    varchar(10) code\n"
                   "    type~T~ generic\n"
                   "}\n");
    CHECK(d.ok);
    const MermaidItem *car = text_item(&d.s, "CAR"), *type = text_item(&d.s, "int");
    const MermaidItem *name = text_item(&d.s, "ownerId"), *keys = text_item(&d.s, "FK, UK");
    const MermaidItem *comment = text_item(&d.s, "the owner");
    CHECK(car && type && name && keys && comment && text_item(&d.s, "PK"));
    CHECK(text_item(&d.s, "varchar(10)") && text_item(&d.s, "type<T>"));
    if (car && type && name && keys && comment) {
        CHECK(type->x < name->x && name->x < keys->x && keys->x < comment->x);
        CHECK(fabsf(type->y - comment->y) < 1);
        CHECK(car->y < type->y);
    }
    // The columns line up from one row to the next.
    const MermaidItem *make = text_item(&d.s, "make");
    if (make && name) CHECK(fabsf(make->x - name->x) < 0.01f);
    arena_free(d.arena);
    CHECK(refused("erDiagram\nCAR {\n string make XX\n}\n"));
    CHECK(refused("erDiagram\nCAR {\n string\n}\n"));
    CHECK(refused("erDiagram\nCAR {\n string make \"unclosed\n}\n"));
    CHECK(refused("erDiagram\nCAR {\n string make\n"));
    CHECK(refused("erDiagram\nCAR {\n string make ,PK\n}\n"));
    CHECK(refused("erDiagram\nCAR {\n string make \"\n}\n"));
    CHECK(!refused("erDiagram\nCAR {\n string make \"\"\n}\n"));
}

TEST(mermaid_er_aliases_quotes_and_words) {
    Drawn d = draw("erDiagram\n"
                   "p[Person] {\n  string name\n}\n"
                   "\"big car\"[\"Car\"] {\n}\n"
                   "p one or more to zero or one \"big car\" : drives\n"
                   "p only one optionally to many(0) Dog : owns\n"
                   "p 1 to 1+ Cat : \"feeds daily\"\n"
                   "p }o--o| Fish : \"\"\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "Person") && !text_item(&d.s, "p"));
    CHECK(text_item(&d.s, "Car") && text_item(&d.s, "feeds daily"));
    CHECK(text_item(&d.s, "drives") && text_item(&d.s, "Dog") && text_item(&d.s, "Fish"));
    CHECK_EQ(count_dashed_lines(&d.s), 1);
    arena_free(d.arena);
}

TEST(mermaid_er_marks_follow_the_cardinalities) {
    // A ring is drawn for each "zero" end.
    struct {
        const char *rel;
        u32 rings;
    } k_cases[] = {{"||--||", 0},
                   {"|o--o|", 2},
                   {"}o--o{", 2},
                   {"}|--|{", 0},
                   {"o|--|o", 2},
                   {"||--o{", 1},
                   {"zero or one to only one", 1},
                   {"0+ to 1", 1}};
    for (usize k = 0; k < ARRAY_LEN(k_cases); k++) {
        char text[128];
        snprintf(text, sizeof text, "erDiagram\nA %s B : r\n", k_cases[k].rel);
        Drawn d = draw(text);
        CHECK(d.ok);
        u32 rings = 0;
        for (u32 i = 0; i < d.s.item_count; i++) {
            const MermaidItem *it = &d.s.items[i];
            rings += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                     it->stroke.tone == MERMAID_TONE_DIM && it->radius > 0;
        }
        CHECK_EQ(rings, k_cases[k].rings);
        arena_free(d.arena);
    }
}

TEST(mermaid_er_directions_and_styles) {
    Drawn d = draw("erDiagram\ndirection LR\nA ||--o{ B : has\n"
                   "style A fill:#ff0000\nclassDef c fill:#00ff00\nclass B c\nC:::c\n");
    CHECK(d.ok);
    const MermaidItem *a = text_item(&d.s, "A"), *b = text_item(&d.s, "B");
    CHECK(a && b && text_mid(a) < text_mid(b));
    CHECK(rgb_rect(&d.s, 0xff0000) && rgb_rect(&d.s, 0x00ff00));
    arena_free(d.arena);
}

TEST(mermaid_er_refuses_what_it_does_not_understand) {
    CHECK(refused("erDiagram\n"));
    CHECK(refused("erDiagram\nA -- B : x\n"));
    CHECK(refused("erDiagram\nA ||-- B : x\n"));
    CHECK(refused("erDiagram\nA ||--|| B x\n"));
    CHECK(refused("erDiagram\nA ||--|| : x\n"));
    CHECK(refused("erDiagram\nA junk\n"));
    CHECK(refused("erDiagram\nA[unclosed\n"));
    CHECK(refused("erDiagram\nA { x\n"));
    CHECK(refused("erDiagram\ndirection SIDEWAYS\n"));
}

// --- requirement diagrams -----------------------------------------------------------------------

static const char k_requirements[] = "requirementDiagram\n"
                                     "\n"
                                     "requirement test_req {\n"
                                     "id: 1\n"
                                     "text: the test text.\n"
                                     "risk: high\n"
                                     "verifymethod: test\n"
                                     "}\n"
                                     "\n"
                                     "element test_entity {\n"
                                     "type: simulation\n"
                                     "docref: reqs/test_entity\n"
                                     "}\n"
                                     "\n"
                                     "test_entity - satisfies -> test_req\n";

TEST(mermaid_requirement_boxes_and_fields) {
    Drawn d = draw(k_requirements);
    CHECK(d.ok);
    CHECK(d.s.kind && !strcmp(d.s.kind, "requirement"));
    const char *const texts[] = {"<<Requirement>>",
                                 "test_req",
                                 "Id: 1",
                                 "Text: the test text.",
                                 "Risk: High",
                                 "Verification: Test",
                                 "<<Element>>",
                                 "test_entity",
                                 "Type: simulation",
                                 "Doc Ref: reqs/test_entity",
                                 "<<satisfies>>"};
    for (usize i = 0; i < ARRAY_LEN(texts); i++) {
        if (!text_item(&d.s, texts[i])) printf("    missing %s\n", texts[i]);
        CHECK(text_item(&d.s, texts[i]));
    }
    const MermaidItem *kind = text_item(&d.s, "<<Requirement>>"),
                      *name = text_item(&d.s, "test_req");
    const MermaidItem *id = text_item(&d.s, "Id: 1"), *entity = text_item(&d.s, "test_entity");
    if (kind && name && id && entity) {
        CHECK(kind->y < name->y && name->y < id->y);
        CHECK(name->font & MERMAID_BOLD);
        CHECK(id->align == MERMAID_LEFT);
        CHECK(entity->y < name->y); // the source above
    }
    // A dashed line and an open arrow (a line of three points) at the requirement.
    CHECK_EQ(count_dashed_lines(&d.s), 1);
    u32 heads = 0;
    for (u32 i = 0; i < d.s.item_count; i++)
        heads += d.s.items[i].kind == MERMAID_ITEM_LINE && d.s.items[i].count == 3 &&
                 d.s.items[i].dash == MERMAID_DASH_NONE;
    CHECK_EQ(heads, 1);
    CHECK(inside(&d.s));
    arena_free(d.arena);
}

TEST(mermaid_requirement_relations_both_ways) {
    Drawn d = draw("requirementDiagram\n"
                   "requirement a {\nid: 1\n}\n"
                   "element b {\n}\n"
                   "a <- copies - b\n"
                   "a - traces -> c\n");
    CHECK(d.ok);
    const MermaidItem *a = text_item(&d.s, "a"), *b = text_item(&d.s, "b"),
                      *c = text_item(&d.s, "c");
    CHECK(a && b && c && text_item(&d.s, "<<copies>>") && text_item(&d.s, "<<traces>>"));
    if (a && b && c) CHECK(b->y < a->y && a->y < c->y);
    arena_free(d.arena);
    const char *const kinds[] = {"contains", "copies",  "derives", "satisfies",
                                 "verifies", "refines", "traces"};
    for (usize k = 0; k < ARRAY_LEN(kinds); k++) {
        char text[160];
        snprintf(text, sizeof text, "requirementDiagram\nx - %s -> y\n", kinds[k]);
        d = draw(text);
        char label[32];
        snprintf(label, sizeof label, "<<%s>>", kinds[k]);
        CHECK(d.ok && text_item(&d.s, label));
        arena_free(d.arena);
    }
}

TEST(mermaid_requirement_contains_has_a_circled_plus) {
    Drawn d = draw("requirementDiagram\nparent - contains -> child\n");
    CHECK(d.ok);
    CHECK_EQ(count_dashed_lines(&d.s), 0);
    u32 circles = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        circles += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                   it->radius > 0 && fabsf(it->radius * 2 - it->w) < 0.01f;
    }
    CHECK_EQ(circles, 1);
    arena_free(d.arena);
}

TEST(mermaid_requirement_kinds_cases_quotes_and_wrapping) {
    Drawn d = draw("requirementDiagram\n"
                   "functionalRequirement \"login works\" {\n"
                   "ID: \"R-2\"\n"
                   "Text: \"A user who gives the right password is let in, and one who gives a "
                   "wrong one is not, three times at most\"\n"
                   "Risk: Medium\n"
                   "VerifyMethod: Inspection\n"
                   "}\n"
                   "interfaceRequirement i {\n}\n"
                   "performanceRequirement p {\n}\n"
                   "physicalRequirement ph {\n}\n"
                   "designConstraint dc {\nrisk: LOW\nverifymethod: demonstration\n}\n"
                   "element e {\nDocRef: x\n}\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "<<Functional Requirement>>") && text_item(&d.s, "login works"));
    CHECK(text_item(&d.s, "<<Interface Requirement>>"));
    CHECK(text_item(&d.s, "<<Performance Requirement>>"));
    CHECK(text_item(&d.s, "<<Physical Requirement>>"));
    CHECK(text_item(&d.s, "<<Design Constraint>>"));
    CHECK(text_item(&d.s, "Id: R-2") && text_item(&d.s, "Risk: Medium"));
    CHECK(text_item(&d.s, "Verification: Inspection") && text_item(&d.s, "Risk: Low"));
    CHECK(text_item(&d.s, "Verification: Demonstration") && text_item(&d.s, "Doc Ref: x"));
    // The long text is wrapped, each line within about forty columns.
    u32 wrapped = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind != MERMAID_ITEM_TEXT) continue;
        CHECK(it->w <= 48 * k_metrics.cell_w);
        wrapped += str_starts_with(it->text, S("Text: A user"));
    }
    CHECK_EQ(wrapped, 1);
    arena_free(d.arena);
}

TEST(mermaid_requirement_directions_and_styles) {
    Drawn d = draw("requirementDiagram\ndirection LR\n"
                   "requirement a:::hot {\n}\n"
                   "element b {\n}\n"
                   "a - satisfies -> b\n"
                   "classDef hot fill:#ff0000\n"
                   "classDef cold fill:#0000ff\n"
                   "class b cold\n"
                   "c:::hot\n"
                   "style c stroke:#00ff00\n");
    CHECK(d.ok);
    const MermaidItem *a = text_item(&d.s, "a"), *b = text_item(&d.s, "b");
    CHECK(a && b && text_mid(a) < text_mid(b));
    CHECK(rgb_rect(&d.s, 0xff0000) && rgb_rect(&d.s, 0x0000ff));
    arena_free(d.arena);
}

TEST(mermaid_requirement_refuses_what_it_does_not_understand) {
    CHECK(refused("requirementDiagram\n"));
    CHECK(refused("requirementDiagram\nrequirement a\n"));
    CHECK(refused("requirementDiagram\nrequirement a {\nrisk: extreme\n}\n"));
    CHECK(refused("requirementDiagram\nrequirement a {\nverifymethod: guess\n}\n"));
    CHECK(refused("requirementDiagram\nrequirement a {\ndocref: x\n}\n"));
    CHECK(refused("requirementDiagram\nelement a {\nrisk: low\n}\n"));
    CHECK(refused("requirementDiagram\nrequirement a {\nid 1\n}\n"));
    CHECK(refused("requirementDiagram\nrequirement a {\nid: 1\n"));
    CHECK(refused("requirementDiagram\na - likes -> b\n"));
    CHECK(refused("requirementDiagram\na -> b\n"));
    CHECK(refused("requirementDiagram\njust words\n"));
    CHECK(refused("requirementDiagram\nrequirement {\n}\n"));
}

// --- what the four share ------------------------------------------------------------------------

// Names of every kind of character, and styles over several lines, of which the first ones
// count when a thing is named on more lines than it could show.
TEST(mermaid_graphs_names_and_joined_styles) {
    static const char *const k_heads[] = {"classDiagram\n", "stateDiagram-v2\n", "erDiagram\n",
                                          "requirementDiagram\n"};
    for (usize k = 0; k < ARRAY_LEN(k_heads); k++) {
        char text[512];
        snprintf(text, sizeof text,
                 "%sazAZ09_é\nstyle azAZ09_é fill:#ff0000\n"
                 "style azAZ09_é stroke:#00ff00\n",
                 k_heads[k]);
        if (k == 3) // a requirement is named by its definition, or by a style
            snprintf(text, sizeof text,
                     "%selement azAZ09_é {\n}\nstyle azAZ09_é fill:#ff0000\n"
                     "style azAZ09_é stroke:#00ff00\n",
                     k_heads[k]);
        Drawn d = draw(text);
        CHECK(d.ok);
        const MermaidItem *name = text_item(&d.s, "azAZ09_é");
        CHECK(name);
        bool fill = false, stroke = false;
        for (u32 i = 0; i < d.s.item_count; i++) {
            const MermaidItem *it = &d.s.items[i];
            if (it->kind != MERMAID_ITEM_RECT) continue;
            fill |= it->fill.tone == MERMAID_TONE_RGB && it->fill.rgb == 0xff0000;
            stroke |= it->stroke.tone == MERMAID_TONE_RGB && it->stroke.rgb == 0x00ff00;
        }
        if (!fill || !stroke) printf("    %s", k_heads[k]);
        CHECK(fill && stroke);
        arena_free(d.arena);
    }
    // A name stops at what no name holds.
    CHECK(refused("classDiagram\nA! --> B\n"));
    CHECK(refused("stateDiagram-v2\nA! --> B\n"));
    CHECK(refused("erDiagram\nA! ||--|| B : x\n"));
    // Styles past what could be shown are left out.
    usize cap = 64 * 1024, n = 0;
    char *text = malloc(cap);
    for (usize k = 0; k < ARRAY_LEN(k_heads); k++) {
        n = (usize)snprintf(text, cap, "%s%sA%s\n", k_heads[k], k == 3 ? "element " : "",
                            k == 3 ? " {\n}" : "");
        for (u32 i = 0; i < 400; i++)
            n += (usize)snprintf(text + n, cap - n, "style A fill:#111111\n");
        n += (usize)snprintf(text + n, cap - n, "style A fill:#222222\n");
        Drawn d = draw(text);
        CHECK(d.ok);
        CHECK(rgb_rect(&d.s, 0x111111) && !rgb_rect(&d.s, 0x222222));
        arena_free(d.arena);
    }
    free(text);
}

TEST(mermaid_state_long_descriptions_and_notes_are_cut) {
    usize cap = 64 * 1024, n = 0;
    char *text = malloc(cap);
    n = (usize)snprintf(text, cap, "stateDiagram-v2\nnote right of A\n");
    for (u32 i = 0; i < 1200; i++) n += (usize)snprintf(text + n, cap - n, "line%u\n", i);
    n += (usize)snprintf(text + n, cap - n, "end note\n");
    for (u32 i = 0; i < 1200; i++) n += (usize)snprintf(text + n, cap - n, "A : d%u\n", i);
    Drawn d = draw(text);
    CHECK(d.ok);
    CHECK(text_item(&d.s, "line0") && text_item(&d.s, "d0"));
    CHECK(!text_item(&d.s, "line1199") && !text_item(&d.s, "d1199"));
    arena_free(d.arena);
    free(text);
}

// The links that leave a box `hub` for the next layer: where each leaves it (along its side)
// and where it crosses the room (away from it), across (LR) or down the page.
typedef struct Leaving {
    f32 at[8], cross[8], far[8];
    u32 count;
} Leaving;

static Leaving leaving(const MermaidScene *s, const MermaidItem *hub, bool across) {
    Leaving out = {0};
    f32 side = across ? hub->x + hub->w : hub->y + hub->h;
    f32 lo = across ? hub->y : hub->x, hi = lo + (across ? hub->h : hub->w);
    for (u32 i = 0; i < s->item_count && out.count < 8; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 3) continue;
        MermaidPoint a = s->points[it->first], b = s->points[it->first + 1];
        MermaidPoint z = s->points[it->first + it->count - 1];
        f32 a_l = across ? a.x : a.y, a_a = across ? a.y : a.x;
        if (fabsf(a_l - side) > 1 || a_a < lo || a_a > hi) continue;
        out.at[out.count] = a_a;
        out.cross[out.count] = across ? b.x : b.y;
        out.far[out.count] = fabsf((across ? z.y : z.x) - a_a);
        out.count++;
    }
    return out;
}

// One hub linked to three boxes of the next layer, in each kind and both ways: the links leave
// the hub's side at even steps, cross the room on lines of their own, the one that goes
// farthest across nearest the hub, and the middle one, which has its box straight ahead, goes
// straight.
TEST(mermaid_graphs_links_leave_a_side_spread_and_cross_apart) {
    static const char *const k_kinds[][2] = {
        {"classDiagram\n", "Hub --> %s\n"},
        {"stateDiagram-v2\n", "Hub --> %s\n"},
        {"erDiagram\n", "Hub ||--o{ %s : r\n"},
        {"requirementDiagram\n", "Hub - traces -> %s\n"},
    };
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++)
        for (u32 across = 0; across < 2; across++) {
            char text[512];
            int n = snprintf(text, sizeof text, "%sdirection %s\n", k_kinds[k][0],
                             across ? "LR" : "TB");
            const char *const targets[] = {"Xx", "Yy", "Zz"};
            for (u32 t = 0; t < 3; t++) {
                char rel[64];
                snprintf(rel, sizeof rel, k_kinds[k][1], targets[t]);
                n += snprintf(text + n, sizeof text - (usize)n, "%s", rel);
            }
            Drawn d = draw(text);
            CHECK(d.ok);
            const MermaidItem *name = text_item(&d.s, "Hub");
            const MermaidItem *hub = name ? rect_around(&d.s, name, MERMAID_TONE_NODE) : NULL;
            CHECK(hub);
            if (!hub) {
                arena_free(d.arena);
                continue;
            }
            // In an entity the node tone is only its header, which is all of it here.
            Leaving l = leaving(&d.s, hub, across);
            if (l.count != 3)
                printf("    %s %s: %u links\n", k_kinds[k][0], across ? "LR" : "TB", l.count);
            CHECK_EQ(l.count, 3);
            if (l.count == 3) {
                // Sorted by where they leave.
                for (u32 a = 0; a < 3; a++)
                    for (u32 b = a + 1; b < 3; b++)
                        if (l.at[b] < l.at[a]) {
                            f32 t;
                            t = l.at[a], l.at[a] = l.at[b], l.at[b] = t;
                            t = l.cross[a], l.cross[a] = l.cross[b], l.cross[b] = t;
                            t = l.far[a], l.far[a] = l.far[b], l.far[b] = t;
                        }
                f32 size = across ? hub->h : hub->w, lo = across ? hub->y : hub->x;
                for (u32 a = 0; a < 3; a++)
                    CHECK(fabsf(l.at[a] - (lo + size * (f32)(a + 1) / 4)) < 0.5f);
                CHECK(l.far[1] < 0.5f); // straight
                CHECK(l.far[0] > 1 && l.far[2] > 1);
                // The middle one crosses farthest from the hub, the others apart.
                CHECK(l.cross[1] > l.cross[0] + 1 && l.cross[1] > l.cross[2] + 1);
                CHECK(fabsf(l.cross[0] - l.cross[2]) > 1);
            }
            arena_free(d.arena);
        }
}

// Two links between the same two boxes have their labels one under the other.
TEST(mermaid_graphs_labels_of_links_between_the_same_boxes_are_apart) {
    static const char *const k_texts[] = {
        "classDiagram\n%sA --> B : one\nA --> B : two\n",
        "stateDiagram-v2\n%sA --> B : one\nA --> B : two\n",
        "erDiagram\n%sA ||--o{ B : one\nA ||--o{ B : two\n",
    };
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++)
        for (u32 across = 0; across < 2; across++) {
            char text[256];
            snprintf(text, sizeof text, k_texts[k], across ? "direction LR\n" : "");
            Drawn d = draw(text);
            CHECK(d.ok);
            const MermaidItem *one = text_item(&d.s, "one"), *two = text_item(&d.s, "two");
            CHECK(one && two);
            if (one && two && k == 1 && !across) {
                // A state's go side by side down the page, two columns apart.
                CHECK(near(one->y, two->y));
                CHECK(near(fabsf(two->x - one->x), (one->w + two->w) * 0.5f + 16));
            } else if (one && two) {
                CHECK(fabsf(one->y - two->y) >= 16);
                // Down the page they cross the room 1.1 lines apart.
                if (!across) CHECK(fabsf(fabsf(one->y - two->y) - 17.6f) < 0.5f);
            }
            arena_free(d.arena);
        }
}

// --- boxes and links measured ------------------------------------------------------------------

static const MermaidItem *node_rect(const MermaidScene *s, const char *name) {
    const MermaidItem *t = text_item(s, name);
    return t ? rect_around(s, t, MERMAID_TONE_NODE) : NULL;
}

static bool has_segment(const MermaidScene *s, f32 x0, f32 y0, f32 x1, f32 y1) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count != 2) continue;
        MermaidPoint a = s->points[it->first], b = s->points[it->first + 1];
        if (near(a.x, x0) && near(a.y, y0) && near(b.x, x1) && near(b.y, y1)) return true;
    }
    return false;
}

// A requirement's box is as wide as its widest text plus its margins, as tall as its lines,
// and each text sits where its line is.
TEST(mermaid_requirement_box_is_measured_from_its_texts) {
    Drawn d = draw("requirementDiagram\nrequirement r {\nid: 1\ntext: abc\n}\n");
    CHECK(d.ok);
    const MermaidItem *box = node_rect(&d.s, "r");
    const MermaidItem *kind = text_item(&d.s, "<<Requirement>>"), *name = text_item(&d.s, "r");
    const MermaidItem *id = text_item(&d.s, "Id: 1"), *text = text_item(&d.s, "Text: abc");
    CHECK(box && kind && name && id && text);
    if (box && kind && name && id && text) {
        // 15 columns of kind, margins of 1.2 columns; a head of two lines and its margins.
        f32 pad_x = 9.6f, pad_y = 5.6f, head = 32 + 2 * pad_y;
        CHECK(near(box->w, 120 + 2 * pad_x) && box->radius == 0);
        CHECK(near(box->h, head + 32 + 2 * pad_y));
        CHECK(near(kind->x, box->x + box->w * 0.5f) && near(kind->y, box->y + pad_y));
        CHECK(near(name->x, kind->x) && near(name->y, box->y + pad_y + 16));
        CHECK(near(id->x, box->x + pad_x) && near(id->y, box->y + head + pad_y));
        CHECK(near(text->x, id->x) && near(text->y, id->y + 16));
        CHECK(has_segment(&d.s, box->x, box->y + head, box->x + box->w, box->y + head));
    }
    arena_free(d.arena);
    // A name defined nowhere: its name alone, in a box at least eight columns wide.
    d = draw("requirementDiagram\na - traces -> b\n");
    CHECK(d.ok);
    box = node_rect(&d.s, "a");
    name = text_item(&d.s, "a");
    CHECK(box && name);
    if (box && name) {
        CHECK(near(box->w, 64 + 2 * 9.6f) && near(box->h, 16 + 2 * 5.6f));
        CHECK(near(name->y, box->y + 5.6f));
    }
    arena_free(d.arena);
    // Defined again, a requirement has the fields of its last definition.
    d = draw("requirementDiagram\nrequirement r {\nid: 1\n}\nrequirement r {\n}\n");
    CHECK(d.ok);
    box = node_rect(&d.s, "r");
    CHECK(!text_item(&d.s, "Id: 1") && box && near(box->h, 32 + 2 * 5.6f));
    arena_free(d.arena);
}

TEST(mermaid_requirement_fields_wrap_at_forty_columns) {
    // "Text:", a space and 34 columns are 40: one line; 35 are two.
    char text[256];
    for (u32 cols = 34; cols <= 35; cols++) {
        char word[64];
        memset(word, 'w', cols);
        word[cols] = 0;
        snprintf(text, sizeof text, "requirementDiagram\nrequirement r {\ntext: %s\n}\n", word);
        Drawn d = draw(text);
        CHECK(d.ok);
        char one[80];
        snprintf(one, sizeof one, "Text: %s", word);
        CHECK(cols == 34 ? text_item(&d.s, one) != NULL : text_item(&d.s, word) != NULL);
        arena_free(d.arena);
    }
    // A break in the text starts a line with no space before it.
    Drawn d = draw("requirementDiagram\nrequirement r {\ntext: a<br>b c\n}\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "Text: a") && text_item(&d.s, "b c"));
    arena_free(d.arena);
}

TEST(mermaid_requirement_names_and_their_styles) {
    Drawn d = draw("requirementDiagram\n"
                   "classDef z_9 fill:#ff0000\n"
                   "classDef my-style fill:#00ff00\n"
                   "a:::z_9 - traces -> b:::my-style\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "a") && text_item(&d.s, "b"));
    CHECK(rgb_rect(&d.s, 0xff0000) && rgb_rect(&d.s, 0x00ff00));
    arena_free(d.arena);
    d = draw("requirementDiagram\nx <- copies - y\n");
    CHECK(d.ok && text_item(&d.s, "x") && text_item(&d.s, "y"));
    arena_free(d.arena);
    CHECK(refused("requirementDiagram\na - likes -> b:::s\n"));
    CHECK(refused("requirementDiagram\n- traces -> b:::s\n"));
    CHECK(refused("requirementDiagram\nrequirement \"\" {\n}\n"));
    CHECK(refused("requirementDiagram\nelement a {\n}\nelement b {\n}\nrequirement \"\" {\n}\n"));
    CHECK(refused("requirementDiagram\nelement e {\n}\na -> b\n"));
    // A name in quotes is the same name without them; a quote alone is a name.
    d = draw("requirementDiagram\nrequirement \"ab\" {\n}\nab - traces -> c\nelement \" {\n}\n");
    CHECK(d.ok && count_text(&d.s, "ab") == 1 && text_item(&d.s, "\""));
    arena_free(d.arena);
    CHECK(refused("requirementDiagram\nelement e {\n}\nb:::\n"));
    CHECK(refused("requirementDiagram\nelement e {\n}\nb:::x!y\n"));
    CHECK(refused("requirementDiagram junk\nelement e {\n}\n"));
    // Six fields at most.
    char six[256] = "requirementDiagram\nrequirement r {\n", seven[256];
    for (u32 i = 0; i < 6; i++) strcat(six, "id: 1\n");
    snprintf(seven, sizeof seven, "%sid: 1\n}\n", six);
    strcat(six, "}\n");
    CHECK(!refused(six));
    CHECK(refused(seven));
}

// A relation drawn straight is a dashed line; a `contains` starts with its circled plus
// against the container, the line after it.
TEST(mermaid_requirement_contains_across_has_its_plus_against_the_container) {
    Drawn d = draw("requirementDiagram\ndirection LR\nparent - contains -> child\n");
    CHECK(d.ok);
    const MermaidItem *parent = node_rect(&d.s, "parent"), *circle = NULL;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->radius > 0 && near(it->radius * 2, it->w))
            circle = it;
    }
    CHECK(parent && circle);
    if (parent && circle) {
        f32 r = 6.4f, cx = parent->x + parent->w + r, cy = parent->y + parent->h * 0.5f;
        CHECK(near(circle->x, cx - r) && near(circle->y, cy - r));
        CHECK(has_segment(&d.s, cx - r, cy, cx + r, cy));
        CHECK(has_segment(&d.s, cx, cy - r, cx, cy + r));
    }
    arena_free(d.arena);
}

TEST(mermaid_requirement_relations_are_drawn_from_their_ends) {
    Drawn d = draw("requirementDiagram\na - satisfies -> b\n");
    CHECK(d.ok);
    CHECK_EQ(count_dashed_lines(&d.s), 1);
    arena_free(d.arena);
    d = draw("requirementDiagram\nparent - contains -> child\n");
    CHECK(d.ok);
    const MermaidItem *parent = node_rect(&d.s, "parent"), *circle = NULL;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->radius > 0 && near(it->radius * 2, it->w))
            circle = it;
    }
    CHECK(parent && circle);
    if (parent && circle) {
        f32 r = 6.4f, cx = parent->x + parent->w * 0.5f, cy = parent->y + parent->h + r;
        CHECK(near(circle->w, 2 * r) && near(circle->h, 2 * r));
        CHECK(near(circle->x, cx - r) && near(circle->y, cy - r));
        CHECK(has_segment(&d.s, cx - r, cy, cx + r, cy));
        CHECK(has_segment(&d.s, cx, cy - r, cx, cy + r));
        bool after = false;
        for (u32 i = 0; i < d.s.item_count; i++) {
            const MermaidItem *it = &d.s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->count >= 2 &&
                near(d.s.points[it->first].x, cx))
                after |= near(d.s.points[it->first].y, cy + r) &&
                         d.s.points[it->first + 1].y > cy + r + 1;
        }
        CHECK(after);
    }
    arena_free(d.arena);
}

// Lines are thicker on a larger page: a twentieth of a line, rounded, at least one.
TEST(mermaid_graphs_lines_grow_with_the_text) {
    static const char *const k_texts[] = {
        "classDiagram\nA --> B\n",
        "stateDiagram-v2\nA --> B\n",
        "erDiagram\nA ||--o{ B : r\n",
        "requirementDiagram\nA - traces -> B\n",
    };
    MermaidMetrics big = {10, 20, 30};
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++) {
        Arena *arena = arena_new(0);
        MermaidScene s;
        CHECK(mermaid_draw(arena, str_from_cstr(k_texts[k]), big, &s));
        f32 widest = 0;
        for (u32 i = 0; i < s.item_count; i++)
            if (s.items[i].kind == MERMAID_ITEM_LINE) widest = MAX(widest, s.items[i].stroke_w);
        if (!near(widest, 2)) printf("    %s: %g\n", k_texts[k], (double)widest);
        CHECK(near(widest, 2));
        arena_free(arena);
        // A line of 19 pixels is not yet thick enough for two.
        arena = arena_new(0);
        CHECK(mermaid_draw(arena, str_from_cstr(k_texts[k]), (MermaidMetrics){8, 19, 24}, &s));
        widest = 0;
        for (u32 i = 0; i < s.item_count; i++)
            if (s.items[i].kind == MERMAID_ITEM_LINE) widest = MAX(widest, s.items[i].stroke_w);
        CHECK(near(widest, 1));
        arena_free(arena);
    }
}

// --- what the four share, measured --------------------------------------------------------------

static const char *const k_heads4[] = {"classDiagram\n", "stateDiagram-v2\n", "erDiagram\n",
                                       "requirementDiagram\n"};

// A link from `a` to `b` in each kind, with `label` where the kind has one of its own.
static int write_link(char *out, usize cap, usize kind, const char *a, const char *b,
                      const char *label) {
    switch (kind) {
    case 0:
        return snprintf(out, cap, "%s --> %s : %s\n", a, b, label);
    case 1:
        return snprintf(out, cap, "%s --> %s : %s\n", a, b, label);
    case 2:
        return snprintf(out, cap, "%s ||--o{ %s : %s\n", a, b, label);
    default:
        return snprintf(out, cap, "%s - satisfies -> %s\n", a, b);
    }
}

// The room between layers is 1.6 gaps, widened across the page for the widest label, up to 24
// columns.
TEST(mermaid_graphs_room_between_layers_holds_the_labels) {
    const char *const labels[] = {"abcdefghij", "abcdefghijabcdefghijabcdefghij"};
    for (usize k = 0; k < 4; k++)
        for (u32 across = 0; across < 2; across++)
            for (u32 l = 0; l < 4; l++) {
                char text[256];
                int n = snprintf(text, sizeof text, "%sdirection %s\n", k_heads4[k],
                                 across ? "LR" : "TB");
                // Also after a link with a shorter label.
                if (l >= 2 && k < 3)
                    n += write_link(text + n, sizeof text - (usize)n, k, "A", "C", "a");
                else if (l >= 2)
                    n += snprintf(text + n, sizeof text - (usize)n, "A - copies -> C\n");
                write_link(text + n, sizeof text - (usize)n, k, "A", "B", labels[l % 2]);
                Drawn d = draw(text);
                CHECK(d.ok);
                const MermaidItem *a = node_rect(&d.s, "A"), *b = node_rect(&d.s, "B");
                CHECK(a && b);
                if (!a || !b) {
                    arena_free(d.arena);
                    continue;
                }
                f32 room = across ? b->x - (a->x + a->w) : b->y - (a->y + a->h);
                // Columns of the label: 10 or 24 at most; a requirement's is its kind's.
                f32 cols = k == 3 ? 13 : l % 2 ? 24 : 10;
                f32 want = !across  ? 36
                           : k == 1 ? MAX(24, (cols * 8 + 16 + 24) / 1.6f)
                                    : MAX(36, (cols * 8 + 16 + 40) / 1.6f);
                if (!near(room, want * 1.6f))
                    printf("    %s%s %u: %g, not %g\n", k_heads4[k], across ? "LR" : "TB", l,
                           (double)room, (double)(want * 1.6f));
                CHECK(fabsf(room - want * 1.6f) < 0.05f);
                arena_free(d.arena);
            }
}

static u32 count_rgb_rects(const MermaidScene *s, u32 rgb) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_RGB &&
             it->fill.rgb == rgb;
    }
    return n;
}

// The style named `default` is every box's; names in lists, separated by commas, each count;
// four styles a box at most; 64 named styles at most; a title is shown.
TEST(mermaid_graphs_style_names_lists_and_titles) {
    for (usize k = 0; k < 4; k++) {
        char text[1024];
        // A class diagram's `class` declares a class: it gives styles with `cssClass`.
        const char *give = k == 0 ? "cssClass" : "class";
        int n = snprintf(text, sizeof text, "---\ntitle: The title\n---\n%s", k_heads4[k]);
        n += write_link(text + n, sizeof text - (usize)n, k, "Xx", "Yy", "r");
        n += snprintf(text + n, sizeof text - (usize)n,
                      "classDef default fill:#123456\n"
                      "classDef aa,bb fill:#ff0000\n"
                      "%s Xx,Yy bb\n",
                      give);
        Drawn d = draw(text);
        CHECK(d.ok);
        if (!d.ok) printf("    %s", text);
        CHECK(text_item(&d.s, "The title") && !text_item(&d.s, "Xx,Yy"));
        CHECK_EQ(count_rgb_rects(&d.s, 0xff0000), 2);
        arena_free(d.arena);
        n = snprintf(text, sizeof text, "%s", k_heads4[k]);
        n += write_link(text + n, sizeof text - (usize)n, k, "Xx", "Yy", "r");
        n += snprintf(text + n, sizeof text - (usize)n, "classDef default fill:#123456\n");
        d = draw(text);
        CHECK(d.ok);
        CHECK_EQ(count_rgb_rects(&d.s, 0x123456), 2);
        arena_free(d.arena);
        // Four named styles count, a fifth does not.
        for (u32 count = 4; count <= 5; count++) {
            n = snprintf(text, sizeof text, "%s", k_heads4[k]);
            n += write_link(text + n, sizeof text - (usize)n, k, "Xx", "Yy", "r");
            n += snprintf(text + n, sizeof text - (usize)n, "classDef s%u fill:#00ff00\n", count);
            for (u32 i = 1; i <= count; i++)
                n += snprintf(text + n, sizeof text - (usize)n, "%s Xx s%u\n", give, i);
            d = draw(text);
            CHECK(d.ok);
            CHECK_EQ(count_rgb_rects(&d.s, 0x00ff00), count == 4 ? 1 : 0);
            arena_free(d.arena);
        }
    }
    // 64 named styles, and not 65.
    usize cap = 8192;
    char *text = malloc(cap);
    for (usize k = 0; k < 4; k++)
        for (u32 count = 64; count <= 65; count++) {
            int n = snprintf(text, cap, "%s", k_heads4[k]);
            n += write_link(text + n, cap - (usize)n, k, "Xx", "Yy", "r");
            for (u32 i = 0; i < count; i++)
                n += snprintf(text + n, cap - (usize)n, "classDef s%u fill:#00ff00\n", i);
            CHECK(refused(text) == (count == 65));
        }
    free(text);
}

// --- class diagrams, measured -------------------------------------------------------------------

// The last point of a line that ends near (x, y), and the one before it; false when none does.
static bool line_ending_at(const MermaidScene *s, f32 x, f32 y, MermaidPoint *before) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
        MermaidPoint z = s->points[it->first + it->count - 1];
        MermaidPoint a = s->points[it->first];
        if (fabsf(z.x - x) < 0.01f && fabsf(z.y - y) < 0.01f) {
            *before = s->points[it->first + it->count - 2];
            return true;
        }
        if (fabsf(a.x - x) < 0.01f && fabsf(a.y - y) < 0.01f) {
            *before = s->points[it->first + 1];
            return true;
        }
    }
    return false;
}

TEST(mermaid_class_box_is_measured_from_its_members) {
    Drawn d = draw("classDiagram\nclass A {\n+int x\n+go()\n}\n<<interface>> A\nnote \"x\"\n");
    CHECK(d.ok);
    const MermaidItem *box = node_rect(&d.s, "A"), *name = text_item(&d.s, "A");
    const MermaidItem *tag = text_item(&d.s, "«interface»"), *x = text_item(&d.s, "+int x");
    const MermaidItem *go = text_item(&d.s, "+go()");
    CHECK(box && name && tag && x && go);
    if (box && name && tag && x && go) {
        // 11 columns of annotation and margins of 1.2 columns; compartments of their lines
        // and 0.3 lines above and below.
        f32 pad_x = 9.6f, pad_y = 4.8f, head = 32 + 2 * pad_y, part = 16 + 2 * pad_y;
        CHECK(near(box->w, 88 + 2 * pad_x) && near(box->h, head + 2 * part));
        CHECK(near(tag->y, box->y + pad_y) && near(name->y, box->y + pad_y + 16));
        CHECK(near(tag->x, box->x + box->w * 0.5f) && near(name->x, tag->x));
        CHECK(has_segment(&d.s, box->x, box->y + head, box->x + box->w, box->y + head));
        f32 methods = box->y + head + part;
        CHECK(has_segment(&d.s, box->x, methods, box->x + box->w, methods));
        CHECK(near(x->x, box->x + pad_x) && near(x->y, box->y + head + pad_y));
        CHECK(near(go->x, box->x + pad_x) && near(go->y, methods + pad_y));
    }
    const MermaidItem *note_text = text_item(&d.s, "x");
    const MermaidItem *note = note_text ? rect_around(&d.s, note_text, MERMAID_TONE_NOTE) : NULL;
    CHECK(note && near(note->w, 32 + 2 * 9.6f) && near(note->h, 16 + 2 * 4.8f));
    arena_free(d.arena);
    // Two annotations, the second the widest text; two attributes and one method.
    d = draw("classDiagram\nclass A {\n+a\n+b\n+go()\n}\n<<x>> A\n<<abcdefghijklmnop>> A\n");
    box = node_rect(&d.s, "A");
    CHECK(d.ok && box);
    if (box) {
        f32 pad_y = 4.8f, head = 3 * 16 + 2 * pad_y;
        CHECK(near(box->w, 18 * 8 + 2 * 9.6f));
        CHECK(near(box->h, head + (2 * 16 + 2 * pad_y) + (16 + 2 * pad_y)));
        f32 methods = box->y + head + 2 * 16 + 2 * pad_y;
        CHECK(has_segment(&d.s, box->x, methods, box->x + box->w, methods));
    }
    arena_free(d.arena);
    // At least six columns wide.
    d = draw("classDiagram\nclass A\n");
    box = node_rect(&d.s, "A");
    CHECK(d.ok && box && near(box->w, 48 + 2 * 9.6f));
    arena_free(d.arena);
}

// A cardinality sits beside its end, past the mark: to the left of a link going down from it,
// below one going across.
TEST(mermaid_class_cardinalities_sit_beside_their_ends) {
    Drawn d = draw("classDiagram\nA \"1\" --> \"2\" B\n");
    CHECK(d.ok);
    const MermaidItem *a = node_rect(&d.s, "A"), *b = node_rect(&d.s, "B");
    const MermaidItem *one = text_item(&d.s, "1"), *two = text_item(&d.s, "2");
    CHECK(a && b && one && two);
    if (a && b && one && two) {
        // Half the text's width and 0.6 columns to the side, half the first piece along.
        CHECK(near(one->x, a->x + a->w * 0.5f - 8.8f) && near(one->y + 8, a->y + a->h + 14.4f));
        CHECK(near(two->x, b->x + b->w * 0.5f + 8.8f) && near(two->y + 8, b->y - 14.4f));
    }
    arena_free(d.arena);
    d = draw("classDiagram\ndirection LR\nA \"1\" --> \"2\" B\n");
    CHECK(d.ok);
    a = node_rect(&d.s, "A"), b = node_rect(&d.s, "B");
    one = text_item(&d.s, "1"), two = text_item(&d.s, "2");
    CHECK(a && b && one && two);
    if (a && b && one && two) {
        // Half the text's height and 2 pixels to the side, half the first piece along.
        CHECK(near(one->y, a->y + a->h * 0.5f + 2) && near(one->x, a->x + a->w + 14.4f));
        CHECK(near(two->y, b->y + b->h * 0.5f - 18) && near(two->x, b->x - 14.4f));
    }
    arena_free(d.arena);
}

// A link into a namespace goes on to its class: into the middle of its side, from the room it
// came through.
TEST(mermaid_class_links_into_namespaces_reach_their_class) {
    for (u32 across = 0; across < 2; across++)
        for (u32 out = 0; out < 2; out++) {
            char text[256];
            snprintf(text, sizeof text, "classDiagram\ndirection %s\n%s", across ? "LR" : "TB",
                     out ? "namespace N {\nclass A\nclass C\n}\nA -- B\n"
                         : "namespace N {\nclass A\nclass C\n}\nB -- A\n");
            Drawn d = draw(text);
            CHECK(d.ok);
            const MermaidItem *a = node_rect(&d.s, "A"), *c = node_rect(&d.s, "C");
            const MermaidItem *title = text_item(&d.s, "N");
            const MermaidItem *frame = title ? rect_around(&d.s, title, MERMAID_TONE_GROUP) : NULL;
            CHECK(a && c && frame);
            if (!a || !c || !frame) {
                arena_free(d.arena);
                continue;
            }
            // Both classes in the frame, apart.
            CHECK(a->x >= frame->x && a->x + a->w <= frame->x + frame->w);
            CHECK(c->x >= frame->x && c->y + c->h <= frame->y + frame->h);
            CHECK(a->x + a->w <= c->x || c->x + c->w <= a->x || a->y + a->h <= c->y ||
                  c->y + c->h <= a->y);
            // B is before the namespace, or after it.
            f32 side_l = across ? (out ? a->x + a->w : a->x) : (out ? a->y + a->h : a->y);
            f32 mid = across ? a->y + a->h * 0.5f : a->x + a->w * 0.5f;
            MermaidPoint before;
            bool found = across ? line_ending_at(&d.s, side_l, mid, &before)
                                : line_ending_at(&d.s, mid, side_l, &before);
            if (!found) printf("    %s\n", text);
            CHECK(found);
            if (found) CHECK(near(across ? before.y : before.x, mid));
            // Out of the namespace, the link goes on in upright pieces to B.
            const MermaidItem *b = node_rect(&d.s, "B");
            for (u32 i = 0; out && b && i < d.s.item_count; i++) {
                const MermaidItem *it = &d.s.items[i];
                if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
                const MermaidPoint *p = &d.s.points[it->first];
                if (!near(p[0].x, across ? side_l : mid) || !near(p[0].y, across ? mid : side_l))
                    continue;
                for (u32 k = 1; k < it->count; k++)
                    CHECK(near(p[k].x, p[k - 1].x) || near(p[k].y, p[k - 1].y));
                MermaidPoint z = p[it->count - 1];
                CHECK(across ? near(z.x, b->x) : near(z.y, b->y));
            }
            arena_free(d.arena);
        }
    // A class outside, and two namespaces: each frame holds its own classes, apart.
    Drawn d = draw("classDiagram\nX\nnamespace N {\nclass A\nclass B\n}\nnamespace M {\nclass "
                   "C\n}\n");
    CHECK(d.ok);
    const MermaidItem *n = text_item(&d.s, "N"), *mm = text_item(&d.s, "M");
    const MermaidItem *fn = n ? rect_around(&d.s, n, MERMAID_TONE_GROUP) : NULL;
    const MermaidItem *fm = mm ? rect_around(&d.s, mm, MERMAID_TONE_GROUP) : NULL;
    const MermaidItem *c = node_rect(&d.s, "C"), *b = node_rect(&d.s, "B");
    CHECK(fn && fm && c && b);
    if (fn && fm && c && b) {
        CHECK(fn->x + fn->w <= fm->x || fm->x + fm->w <= fn->x);
        CHECK(c->x >= fm->x && c->x + c->w <= fm->x + fm->w && c->y >= fm->y);
        CHECK(b->x >= fn->x && b->x + b->w <= fn->x + fn->w && b->y >= fn->y);
    }
    arena_free(d.arena);
    // The first class named, in a namespace.
    d = draw("classDiagram\nnamespace N {\nclass A\n}\nB --> A\n");
    CHECK(d.ok);
    const MermaidItem *a = node_rect(&d.s, "A");
    n = text_item(&d.s, "N");
    fn = n ? rect_around(&d.s, n, MERMAID_TONE_GROUP) : NULL;
    CHECK(a && fn && a->y > fn->y && a->y + a->h < fn->y + fn->h);
    arena_free(d.arena);
}

TEST(mermaid_class_reads_names_and_refuses_broken_lines) {
    Drawn d = draw("classDiagram\n`Big One`-->D\nC : shift >>\nC : (open\nC : shut) x(\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "Big One") && text_item(&d.s, "D") && text_item(&d.s, "shift >>"));
    CHECK(text_item(&d.s, "(open") && text_item(&d.s, "shut) x("));
    arena_free(d.arena);
    CHECK(refused("classDiagram junk\nA\n"));
    CHECK(refused("classDiagram\nB\nA \"1 --> C\n"));
    CHECK(refused("classDiagram\nA\nnote for \"x\"\n"));
    CHECK(refused("classDiagram\nA\n}\n"));
    CHECK(refused("classDiagram\nA\nclassDef x\n"));
    CHECK(refused("classDiagram\nA\nstyle A\n"));
    CHECK(refused("classDiagram\nA\nnote for A x\n"));
    CHECK(refused("classDiagram\nA\ncssClass x\n"));
    // 256 relations at most.
    usize cap = 8192;
    char *text = malloc(cap);
    for (u32 count = 256; count <= 257; count++) {
        int n = snprintf(text, cap, "classDiagram\n");
        for (u32 i = 0; i < count; i++) n += snprintf(text + n, cap - (usize)n, "A --> B\n");
        CHECK(refused(text) == (count == 257));
    }
    // 128 classes at most, also when a style names one more.
    for (u32 extra = 0; extra <= 1; extra++) {
        int n = snprintf(text, cap, "classDiagram\n");
        for (u32 i = 0; i < 128; i++) n += snprintf(text + n, cap - (usize)n, "C%u\n", i);
        if (extra) snprintf(text + n, cap - (usize)n, "style Z fill:#ff0000\n");
        CHECK(refused(text) == (extra == 1));
    }
    free(text);
}

// --- state diagrams, measured -------------------------------------------------------------------

// The tip of an arrow, as the first point of a polygon of three, at (x, y).
static bool arrow_at(const MermaidScene *s, f32 x, f32 y) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_POLYGON || it->count != 3) continue;
        MermaidPoint p = s->points[it->first];
        if (near(p.x, x) && near(p.y, y)) return true;
    }
    return false;
}

static const MermaidItem *frame_of(const MermaidScene *s, const char *name) {
    const MermaidItem *t = text_item(s, name);
    return t ? rect_around(s, t, MERMAID_TONE_GROUP) : NULL;
}

TEST(mermaid_state_boxes_are_measured_from_their_texts) {
    Drawn d = draw("stateDiagram-v2\nA\nB : abcdefghij\nC --> [*]\nstate K <<choice>>\n");
    CHECK(d.ok);
    const MermaidItem *a = node_rect(&d.s, "A"), *b = node_rect(&d.s, "B");
    const MermaidItem *name = text_item(&d.s, "B"), *desc = text_item(&d.s, "abcdefghij");
    CHECK(a && b && name && desc);
    if (a && b && name && desc) {
        // Six columns at least, margins of 1.5 columns and 0.4 lines.
        CHECK(near(a->w, 48 + 24) && near(a->h, 16 + 12.8f));
        CHECK(near(b->w, 80 + 24) && near(b->h, 2 * (16 + 12.8f)));
        CHECK(near(name->y, b->y + 6.4f) && near(desc->y, b->y + 28.8f + 6.4f));
        CHECK(near(desc->x, b->x + b->w * 0.5f));
        CHECK(has_segment(&d.s, b->x, b->y + 28.8f, b->x + b->w, b->y + 28.8f));
    }
    // The end: a ring and, inside it, a dot a little more than half as wide.
    const MermaidItem *ring = NULL, *dot = NULL;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->radius <= 0) continue;
        if (it->fill.tone == MERMAID_TONE_PAGE && it->stroke.tone == MERMAID_TONE_TEXT) ring = it;
    }
    for (u32 i = 0; ring && i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_TEXT &&
            it->x > ring->x && it->x < ring->x + ring->w && it->y > ring->y &&
            it->y < ring->y + ring->h)
            dot = it;
    }
    CHECK(ring && dot);
    if (ring && dot) {
        f32 w = 16 * 0.9f * 1.15f;
        CHECK(near(ring->w, w) && near(dot->w, w * 0.56f) && near(dot->h, w * 0.56f));
        CHECK(near(dot->x, ring->x + w * 0.22f) && near(dot->y, ring->y + w * 0.22f));
        CHECK(near(dot->radius, w * 0.28f));
    }
    // A choice: a diamond, its corners at the middles of its sides.
    const MermaidItem *diamond = NULL;
    for (u32 i = 0; i < d.s.item_count; i++)
        if (d.s.items[i].kind == MERMAID_ITEM_POLYGON && d.s.items[i].count == 4 &&
            d.s.items[i].fill.tone == MERMAID_TONE_NODE)
            diamond = &d.s.items[i];
    CHECK(diamond);
    if (diamond) {
        const MermaidPoint *p = &d.s.points[diamond->first];
        f32 size = 16 * 1.7f;
        CHECK(near(p[1].x - p[3].x, size) && near(p[2].y - p[0].y, size));
        CHECK(near(p[0].x, p[2].x) && near(p[1].y, p[3].y));
        CHECK(near(p[0].x, p[3].x + size * 0.5f) && near(p[1].y, p[0].y + size * 0.5f));
    }
    arena_free(d.arena);
}

TEST(mermaid_state_frames_are_measured_from_what_they_hold) {
    Drawn d = draw("stateDiagram-v2\nstate C {\nA\n}\n");
    CHECK(d.ok);
    const MermaidItem *frame = frame_of(&d.s, "C"), *a = node_rect(&d.s, "A");
    const MermaidItem *title = text_item(&d.s, "C");
    CHECK(frame && a && title);
    if (frame && a && title) {
        // 0.6 gaps at the sides and below; above, the name, half a line and half a gap.
        CHECK(near(frame->w, 72 + 2 * 14.4f) && near(frame->h, 28.8f + 36 + 14.4f));
        CHECK(near(a->x, frame->x + 14.4f) && near(a->y, frame->y + 36));
        CHECK(near(frame->radius, 5.6f));
        CHECK(has_segment(&d.s, frame->x, frame->y + 24, frame->x + frame->w, frame->y + 24));
        CHECK(near(title->y, frame->y + 4));
    }
    arena_free(d.arena);
    // A wide name: what the frame holds is in its middle.
    d = draw("stateDiagram-v2\nstate LongCompositeName {\nA\n}\n");
    frame = frame_of(&d.s, "LongCompositeName"), a = node_rect(&d.s, "A");
    CHECK(d.ok && frame && a);
    if (frame && a) CHECK(near(a->x + a->w * 0.5f, frame->x + frame->w * 0.5f));
    arena_free(d.arena);
    // Regions: the dashed line half way between them.
    d = draw("stateDiagram-v2\nstate C {\nA\n--\nB\n}\n");
    CHECK(d.ok);
    frame = frame_of(&d.s, "C"), a = node_rect(&d.s, "A");
    const MermaidItem *b = node_rect(&d.s, "B");
    CHECK(frame && a && b);
    if (frame && a && b) {
        f32 mid = (a->x + a->w + 9.6f + b->x - 9.6f) * 0.5f;
        CHECK(has_segment(&d.s, mid, frame->y + 24, mid, frame->y + frame->h));
    }
    arena_free(d.arena);
    // A long label inside a frame stays in it, the second link's as the first's.
    d = draw("stateDiagram-v2\nstate C {\nA --> B\nA --> D : a very long label on this link\n}\n");
    CHECK(d.ok);
    frame = frame_of(&d.s, "C");
    const MermaidItem *label = text_item(&d.s, "a very long label on this link");
    CHECK(frame && label);
    if (frame && label)
        CHECK(label->x - label->w * 0.5f >= frame->x &&
              label->x + label->w * 0.5f <= frame->x + frame->w);
    arena_free(d.arena);
    // Outside frames, a long label stays in the picture, and the link under it with it.
    d = draw("stateDiagram-v2\nA --> B : a very long label on this link\n");
    CHECK(d.ok);
    label = text_item(&d.s, "a very long label on this link");
    a = node_rect(&d.s, "A");
    CHECK(label && a && label->x - label->w * 0.5f >= 0);
    if (a) CHECK(arrow_at(&d.s, a->x + a->w * 0.5f, a->y + a->h + 57.6f));
    arena_free(d.arena);
}

// A link to a state in a composite state goes into the frame and on to the state's side,
// one from a state in it out of it from the state's side; either way up the page.
TEST(mermaid_state_links_reach_states_inside_frames_both_ways) {
    for (u32 up = 0; up < 2; up++)
        for (u32 out = 0; out < 2; out++) {
            char text[256];
            snprintf(text, sizeof text, "stateDiagram-v2\n%sstate C {\nA\n}\n%s\n",
                     up ? "direction BT\n" : "", out ? "A --> B" : "B --> A");
            Drawn d = draw(text);
            CHECK(d.ok);
            const MermaidItem *a = node_rect(&d.s, "A"), *b = node_rect(&d.s, "B");
            CHECK(a && b);
            if (!a || !b) {
                arena_free(d.arena);
                continue;
            }
            f32 x = a->x + a->w * 0.5f;
            if (out) {
                // Out of A's side toward B, then on to B's.
                f32 y = up ? a->y : a->y + a->h;
                bool from_a = false;
                for (u32 i = 0; i < d.s.item_count; i++) {
                    const MermaidItem *it = &d.s.items[i];
                    from_a |= it->kind == MERMAID_ITEM_LINE && it->count >= 2 &&
                              near(d.s.points[it->first].x, x) && near(d.s.points[it->first].y, y);
                }
                CHECK(from_a);
                CHECK(arrow_at(&d.s, b->x + b->w * 0.5f, up ? b->y + b->h : b->y));
            } else {
                CHECK(arrow_at(&d.s, x, up ? a->y + a->h : a->y));
            }
            arena_free(d.arena);
        }
}

// A link to a state in a composite state goes into the frame and on to the state's side.
TEST(mermaid_state_links_reach_states_inside_frames) {
    for (u32 across = 0; across < 2; across++) {
        Drawn d = draw(across ? "stateDiagram-v2\ndirection LR\nstate C {\nB\n}\nX --> B\n"
                              : "stateDiagram-v2\nstate C {\nB\n}\nX --> B\n");
        CHECK(d.ok);
        const MermaidItem *b = node_rect(&d.s, "B");
        CHECK(b);
        if (b)
            CHECK(across ? arrow_at(&d.s, b->x, b->y + b->h * 0.5f)
                         : arrow_at(&d.s, b->x + b->w * 0.5f, b->y));
        arena_free(d.arena);
    }
    // Inside a composite state, to one nested deeper: the link stays in the outer frame.
    Drawn d = draw("stateDiagram-v2\nX --> C\nstate C {\nA\nstate Y {\nB\n}\nA --> B\n}\n");
    CHECK(d.ok);
    const MermaidItem *c = frame_of(&d.s, "C"), *a = node_rect(&d.s, "A"),
                      *b = node_rect(&d.s, "B");
    CHECK(c && a && b);
    if (c && a && b) {
        CHECK(arrow_at(&d.s, b->x + b->w * 0.5f, b->y));
        bool inside_c = false;
        for (u32 i = 0; i < d.s.item_count; i++) {
            const MermaidItem *it = &d.s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->count < 3) continue;
            MermaidPoint p = d.s.points[it->first];
            if (!near(p.x, a->x + a->w * 0.5f) || !near(p.y, a->y + a->h)) continue;
            inside_c = true;
            for (u32 k = 0; k < it->count; k++) {
                MermaidPoint q = d.s.points[it->first + k];
                inside_c &= q.x >= c->x && q.x <= c->x + c->w && q.y >= c->y && q.y <= c->y + c->h;
            }
        }
        CHECK(inside_c);
    }
    arena_free(d.arena);
    // A state with a note, below another: where the note's group is.
    d = draw("stateDiagram-v2\nnote right of A : n\nB --> A\n");
    CHECK(d.ok);
    a = node_rect(&d.s, "A"), b = node_rect(&d.s, "B");
    const MermaidItem *note_text = text_item(&d.s, "n");
    const MermaidItem *note = note_text ? rect_around(&d.s, note_text, MERMAID_TONE_NOTE) : NULL;
    CHECK(a && b && note);
    if (a && b && note) {
        CHECK(a->y > b->y + b->h && note->x > a->x + a->w);
        CHECK(note->y < a->y + a->h && a->y < note->y + note->h);
    }
    arena_free(d.arena);
}

TEST(mermaid_state_reads_ends_styles_and_refuses_broken_lines) {
    Drawn d =
        draw("stateDiagram-v2\n[*] --> A\n[*] --> B\nA-->C\nC --> e-f\nclassDef red fill:#ff0000\n"
             "classDef blue fill:#0000ff\nclassDef green fill:#00ff00\nstate C:::green\n"
             "A:::blue --> D:::red : go\n");
    CHECK(d.ok);
    CHECK_EQ(count_dots(&d.s, MERMAID_TONE_TEXT, MERMAID_TONE_NONE), 1);
    CHECK(text_item(&d.s, "C") && text_item(&d.s, "D") && text_item(&d.s, "go"));
    CHECK(text_item(&d.s, "e-f"));
    CHECK(rgb_rect(&d.s, 0xff0000) && rgb_rect(&d.s, 0x0000ff) && rgb_rect(&d.s, 0x00ff00));
    arena_free(d.arena);
    d = draw("stateDiagram-v2\nA:::c\nclassDef c fill:#ff0000\n");
    CHECK(d.ok && rgb_rect(&d.s, 0xff0000));
    arena_free(d.arena);
    CHECK(refused("stateDiagram-v2 junk\nA\n"));
    CHECK(refused("stateDiagram-v2\nA\nstyle A\n"));
    CHECK(refused("stateDiagram-v2\nstate A:::\n"));
    // 96 scopes at most: the diagram's and those of 95 regions.
    usize cap = 4096;
    char *text = malloc(cap);
    for (u32 count = 93; count <= 94; count++) {
        int n = snprintf(text, cap, "stateDiagram-v2\nstate C {\nA\n");
        for (u32 i = 0; i < count; i++) n += snprintf(text + n, cap - (usize)n, "--\nR%u\n", i);
        snprintf(text + n, cap - (usize)n, "}\n");
        CHECK(refused(text) == (count == 94));
    }
    free(text);
}

// As many states as there is room for, and composite states, and not one more.
TEST(mermaid_state_limits_are_reached_exactly) {
    usize cap = 16384;
    char *text = malloc(cap);
    // 95 composite states of one state each: 96 scopes.
    for (u32 count = 95; count <= 96; count++) {
        int n = snprintf(text, cap, "stateDiagram-v2\n");
        for (u32 i = 0; i < count; i++)
            n += snprintf(text + n, cap - (usize)n, "state C%u {\nS%u\n}\n", i, i);
        CHECK(refused(text) == (count == 96));
    }
    // Composite states, then one divided in two: its regions need two scopes more.
    for (u32 count = 92; count <= 94; count++) {
        int n = snprintf(text, cap, "stateDiagram-v2\n");
        for (u32 i = 0; i < count; i++)
            n += snprintf(text + n, cap - (usize)n, "state C%u {\nS%u\n}\n", i, i);
        snprintf(text + n, cap - (usize)n, "state D {\nA\n--\nB\n}\n");
        CHECK(refused(text) == (count > 92));
    }
    // Two composite states of 127 states each: 256 boxes.
    for (u32 extra = 0; extra <= 1; extra++) {
        int n = snprintf(text, cap, "stateDiagram-v2\n");
        for (u32 c = 0; c < 2; c++) {
            n += snprintf(text + n, cap - (usize)n, "state C%u {\n", c);
            for (u32 i = 0; i < 127; i++) n += snprintf(text + n, cap - (usize)n, "S%u_%u\n", c, i);
            n += snprintf(text + n, cap - (usize)n, "}\n");
        }
        if (extra) snprintf(text + n, cap - (usize)n, "Z\n");
        CHECK(refused(text) == (extra == 1));
    }
    free(text);
}

// --- entity-relationship diagrams, measured -----------------------------------------------------

TEST(mermaid_er_entity_is_measured_from_its_columns) {
    Drawn d = draw("erDiagram\nLONGENTITYNAME {\nint a\nint b\n}\n");
    CHECK(d.ok);
    const MermaidItem *head = node_rect(&d.s, "LONGENTITYNAME");
    const MermaidItem *name = text_item(&d.s, "LONGENTITYNAME");
    const MermaidItem *a = text_item(&d.s, "a"), *b = text_item(&d.s, "b");
    const MermaidItem *outline = NULL, *rows[2] = {NULL, NULL};
    u32 row_count = 0;
    for (u32 i = 0; i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind != MERMAID_ITEM_RECT) continue;
        if (it->fill.tone == MERMAID_TONE_NONE) outline = it;
        if (it->fill.tone == MERMAID_TONE_GROUP && row_count < 2) rows[row_count++] = it;
    }
    CHECK(head && name && a && b && outline && row_count == 2);
    if (head && name && a && b && outline && row_count == 2) {
        // The name and two columns of margins at each side; rows of a line and 0.35 more.
        f32 x = head->x, y = head->y, row_h = 16 + 5.6f;
        CHECK(near(head->w, 112 + 32) && near(head->h, 16 + 11.2f));
        CHECK(near(outline->w, head->w) && near(outline->h, head->h + 2 * row_h));
        CHECK(near(outline->stroke_w, 1.25f) && outline->stroke.tone == MERMAID_TONE_EDGE);
        CHECK(near(name->x, x + head->w * 0.5f) && near(name->y, y + 5.6f));
        // The type's column, then the name's, which takes what is left.
        CHECK(near(a->x, x + 40 + 8) && near(a->y, y + head->h + 2.8f));
        CHECK(near(b->x, a->x) && near(b->y, a->y + row_h));
        CHECK(near(rows[0]->fill.alpha, 0.5f) && near(rows[1]->fill.alpha, 1));
        CHECK(near(rows[1]->y, rows[0]->y + row_h));
        CHECK(has_segment(&d.s, x + 40, y + head->h, x + 40, y + outline->h));
        CHECK(!has_segment(&d.s, x + head->w, y + head->h, x + head->w, y + outline->h));
        CHECK(!has_segment(&d.s, x + 64, y + head->h, x + 64, y + outline->h));
        CHECK(has_segment(&d.s, x, y + head->h, x + head->w, y + head->h));
        CHECK(near(head->stroke_w, 0) && near(head->radius, 0) && near(outline->radius, 0));
        // Under it all, the page: the links behind the box do not show through.
        const MermaidItem *page = rect_around(&d.s, name, MERMAID_TONE_PAGE);
        CHECK(page && near(page->x, x) && near(page->y, y) && near(page->w, outline->w));
        CHECK(page && near(page->h, outline->h) && near(page->stroke_w, 0) &&
              near(page->radius, 0));
    }
    arena_free(d.arena);
    // Rows painted in turn, one for each attribute; no line on the box's left side.
    d = draw("erDiagram\nE {\nint a\nint b\nint c\n}\nF {\nint d\n}\n");
    head = node_rect(&d.s, "E");
    CHECK(d.ok && head);
    CHECK_EQ(count_items(&d.s, MERMAID_ITEM_RECT, MERMAID_TONE_GROUP, 0), 4);
    f32 alpha[3] = {0, 0, 0};
    u32 seen = 0;
    for (u32 i = 0; head && i < d.s.item_count && seen < 3; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_GROUP &&
            near(it->x, head->x))
            alpha[seen++] = it->fill.alpha;
    }
    CHECK(seen == 3 && near(alpha[0], 0.5f) && near(alpha[1], 1) && near(alpha[2], 0.5f));
    if (head)
        CHECK(!has_segment(&d.s, head->x, head->y + head->h, head->x,
                           head->y + head->h + 3 * (16 + 5.6f)));
    arena_free(d.arena);
    // Keys and no comment: the keys' column takes what is left, and no line ends it.
    d = draw("erDiagram\nLONGENTITYNAME {\nint a PK\n}\n");
    head = node_rect(&d.s, "LONGENTITYNAME");
    CHECK(d.ok && head);
    if (d.ok && head) {
        f32 x = head->x, y0 = head->y + head->h, y1 = y0 + 16 + 5.6f;
        CHECK(has_segment(&d.s, x + 40, y0, x + 40, y1) &&
              has_segment(&d.s, x + 64, y0, x + 64, y1));
        CHECK(!has_segment(&d.s, x + 96, y0, x + 96, y1));
        CHECK(near(text_item(&d.s, "PK")->x, x + 64 + 8));
    }
    arena_free(d.arena);
    // At least ten columns wide; one box for each entity.
    d = draw("erDiagram\nA ||--o{ B : r\n");
    head = node_rect(&d.s, "A");
    CHECK(d.ok && head && near(head->w, 80));
    CHECK_EQ(count_items(&d.s, MERMAID_ITEM_RECT, MERMAID_TONE_NODE, 0), 2);
    arena_free(d.arena);
}

TEST(mermaid_er_reads_names_and_refuses_broken_ones) {
    Drawn d = draw("erDiagram\n\"big car\" ||--|| B : r\np[Person]||--|| B : s\n");
    CHECK(d.ok);
    CHECK(text_item(&d.s, "big car") && text_item(&d.s, "Person") && text_item(&d.s, "B"));
    CHECK(text_item(&d.s, "r") && text_item(&d.s, "s"));
    arena_free(d.arena);
    CHECK(refused("erDiagram junk\nA\n"));
    CHECK(refused("erDiagram\nX\n\"\" ||--|| B : r\n"));
    CHECK(refused("erDiagram\nX\n\"A ||--|| B : r\n"));
    CHECK(refused("erDiagram\nX\nY\n||--|| B : r\n"));
    CHECK(refused("erDiagram\nX\nA[] ||--|| B : r\n"));
    CHECK(refused("erDiagram\nX\nA::: ||--|| B : r\n"));
    CHECK(refused("erDiagram\nX\nA:::\n"));
    // 128 entities at most.
    usize cap = 4096;
    char *text = malloc(cap);
    for (u32 count = 128; count <= 129; count++) {
        int n = snprintf(text, cap, "erDiagram\n");
        for (u32 i = 0; i < count; i++) n += snprintf(text + n, cap - (usize)n, "E%u\n", i);
        CHECK(refused(text) == (count == 129));
    }
    free(text);
}

// The ends of the links that reach a box `hub` from the layer before: where each is along
// the side it reaches (an arrow may stop a line short of the side, but not to one side).
static u32 arriving(const MermaidScene *s, const MermaidItem *hub, bool across, f32 *at) {
    f32 side = across ? hub->x : hub->y;
    f32 lo = across ? hub->y : hub->x, hi = lo + (across ? hub->h : hub->w);
    u32 count = 0;
    for (u32 i = 0; i < s->item_count && count < 8; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 3) continue;
        // The link, not a mark at its end: it starts a layer before.
        MermaidPoint a = s->points[it->first], z = s->points[it->first + it->count - 1];
        f32 z_l = across ? z.x : z.y, z_a = across ? z.y : z.x;
        if ((across ? a.x : a.y) > side - 20) continue;
        if (z_l < side - 20 || z_l > side + 0.5f || z_a <= lo || z_a >= hi) continue;
        at[count++] = z_a;
    }
    for (u32 a = 0; a < count; a++)
        for (u32 b = a + 1; b < count; b++)
            if (at[b] < at[a]) {
                f32 t = at[a];
                at[a] = at[b], at[b] = t;
            }
    return count;
}

// Three links into one box reach its side at even steps; three that leave one for the next
// layer cross the room a fifth of a gap apart, around its middle.
TEST(mermaid_graphs_links_reach_a_side_spread_and_cross_at_even_steps) {
    static const char *const k_kinds[][3] = {
        {"classDiagram\n", "%s --> Hub\n", "Hub --> %s\n"},
        {"stateDiagram-v2\n", "%s --> Hub\n", "Hub --> %s\n"},
        {"erDiagram\n", "%s ||--o{ Hub : r\n", "Hub ||--o{ %s : r\n"},
        {"requirementDiagram\n", "%s - traces -> Hub\n", "Hub - traces -> %s\n"},
    };
    const char *const others[] = {"Xx", "Yy", "Zz"};
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++)
        for (u32 across = 0; across < 2; across++)
            for (u32 out = 0; out < 2; out++) {
                char text[512];
                int n = snprintf(text, sizeof text, "%sdirection %s\n", k_kinds[k][0],
                                 across ? "LR" : "TB");
                for (u32 t = 0; t < 3; t++) {
                    char rel[64];
                    snprintf(rel, sizeof rel, k_kinds[k][1 + out], others[t]);
                    n += snprintf(text + n, sizeof text - (usize)n, "%s", rel);
                }
                Drawn d = draw(text);
                CHECK(d.ok);
                const MermaidItem *hub = node_rect(&d.s, "Hub"), *mid = node_rect(&d.s, "Yy");
                CHECK(hub && mid);
                if (!hub || !mid) {
                    arena_free(d.arena);
                    continue;
                }
                f32 size = across ? hub->h : hub->w, lo = across ? hub->y : hub->x;
                if (!out) {
                    f32 at[8];
                    u32 count = arriving(&d.s, hub, across, at);
                    CHECK_EQ(count, 3);
                    for (u32 a = 0; a < 3 && count == 3; a++)
                        CHECK(fabsf(at[a] - (lo + size * (f32)(a + 1) / 4)) < 0.5f);
                } else {
                    Leaving l = leaving(&d.s, hub, across);
                    CHECK_EQ(l.count, 3);
                    if (l.count == 3) {
                        f32 c[3] = {l.cross[0], l.cross[1], l.cross[2]};
                        for (u32 a = 0; a < 3; a++)
                            for (u32 b = a + 1; b < 3; b++)
                                if (c[b] < c[a]) {
                                    f32 t = c[a];
                                    c[a] = c[b], c[b] = t;
                                }
                        // 0.8 gaps shared by the two steps, 1.1 lines at most.
                        f32 room_mid = across ? (hub->x + hub->w + mid->x) * 0.5f
                                              : (hub->y + hub->h + mid->y) * 0.5f;
                        CHECK(near(c[1] - c[0], 9.6f) && near(c[2] - c[1], 9.6f));
                        CHECK(fabsf(c[1] - room_mid) < 0.05f);
                    }
                }
                arena_free(d.arena);
            }
}

// A label is at the middle of its link's longest piece between rooms: on the room between two
// boxes one after the other, on the long piece of a link that goes round a box.
TEST(mermaid_graphs_labels_sit_in_the_middle_of_their_link) {
    static const char *const k_texts[] = {
        "classDiagram\n%sA --> B : one\n",
        "stateDiagram-v2\n%sA --> B : one\n",
        "erDiagram\n%sA ||--o{ B : one\n",
        "requirementDiagram\n%sA - traces -> B\n",
    };
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++)
        for (u32 across = 0; across < 2; across++) {
            char text[256];
            snprintf(text, sizeof text, k_texts[k], across ? "direction LR\n" : "");
            Drawn d = draw(text);
            CHECK(d.ok);
            const MermaidItem *a = node_rect(&d.s, "A"), *b = node_rect(&d.s, "B");
            const MermaidItem *label = text_item(&d.s, k == 3 ? "<<traces>>" : "one");
            CHECK(a && b && label);
            if (a && b && label) {
                f32 cx = label->x, cy = label->y + label->h * 0.5f;
                if (across)
                    CHECK(near(cx, (a->x + a->w + b->x) * 0.5f) && near(cy, a->y + a->h * 0.5f));
                else
                    CHECK(near(cx, a->x + a->w * 0.5f) && near(cy, (a->y + a->h + b->y) * 0.5f));
            }
            arena_free(d.arena);
        }
    // Round a box: the label on the longest of the pieces between the rooms.
    Drawn d = draw("classDiagram\nA -- B\nB -- C\nA -- C : lbl\n");
    CHECK(d.ok);
    const MermaidItem *label = text_item(&d.s, "lbl"), *line = NULL;
    for (u32 i = 0; i < d.s.item_count; i++)
        if (d.s.items[i].kind == MERMAID_ITEM_LINE && d.s.items[i].count >= 5) line = &d.s.items[i];
    CHECK(label && line);
    if (label && line) {
        const MermaidPoint *p = &d.s.points[line->first];
        u32 best = 1;
        f32 best_len = -1;
        for (u32 c = 1; c + 2 < line->count; c++) {
            f32 len = fabsf(p[c + 1].x - p[c].x) + fabsf(p[c + 1].y - p[c].y);
            if (len > best_len) best_len = len, best = c;
        }
        CHECK(near(label->x, (p[best].x + p[best + 1].x) * 0.5f));
        CHECK(near(label->y + 8, (p[best].y + p[best + 1].y) * 0.5f));
    }
    arena_free(d.arena);
}

// Across the page, the labels of two links between the same boxes are 1.1 lines apart beyond
// what their links are, around the boxes' middle.
TEST(mermaid_graphs_labels_of_parallel_links_across_are_around_the_middle) {
    static const char *const k_texts[] = {
        "classDiagram\ndirection LR\nA --> B : one\nA --> B : two\n",
        "stateDiagram-v2\ndirection LR\nA --> B : one\nA --> B : two\n",
        "erDiagram\ndirection LR\nA ||--o{ B : one\nA ||--o{ B : two\n",
        "requirementDiagram\ndirection LR\nA - traces -> B\nA - copies -> B\n",
    };
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++) {
        Drawn d = draw(k_texts[k]);
        CHECK(d.ok);
        const MermaidItem *a = node_rect(&d.s, "A");
        const MermaidItem *one = text_item(&d.s, k == 3 ? "<<traces>>" : "one"),
                          *two = text_item(&d.s, k == 3 ? "<<copies>>" : "two");
        CHECK(a && one && two);
        if (a && one && two) {
            CHECK(near((one->y + two->y) * 0.5f + 8, a->y + a->h * 0.5f));
            CHECK(near(fabsf(two->y - one->y), a->h / 3 + 17.6f));
        }
        arena_free(d.arena);
    }
}

// Down the page, the labels of two links between the same boxes that go round another are
// 1.1 lines apart.
TEST(mermaid_graphs_labels_of_parallel_links_round_a_box_are_apart) {
    static const char *const k_texts[] = {
        "classDiagram\nA -- C : one\nA -- C : two\nA -- B\nB -- C\n",
        "stateDiagram-v2\nA --> C : one\nA --> C : two\nA --> B\nB --> C\n",
        "erDiagram\nA ||--o{ C : one\nA ||--o{ C : two\nA ||--o{ B : x\nB ||--o{ C : y\n",
    };
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++) {
        Drawn d = draw(k_texts[k]);
        CHECK(d.ok);
        const MermaidItem *one = text_item(&d.s, "one"), *two = text_item(&d.s, "two");
        CHECK(one && two);
        if (one && two && k == 1)
            CHECK(near(one->y, two->y) &&
                  near(fabsf(two->x - one->x), (one->w + two->w) * 0.5f + 16));
        else if (one && two)
            CHECK(near(fabsf(two->y - one->y), 17.6f));
        arena_free(d.arena);
    }
}

TEST(mermaid_state_notes_are_measured_from_their_text) {
    Drawn d = draw("stateDiagram-v2\nnote right of A : n\nnote left of A : a longer note\n");
    CHECK(d.ok);
    const MermaidItem *n = text_item(&d.s, "n"), *longer = text_item(&d.s, "a longer note");
    const MermaidItem *small = n ? rect_around(&d.s, n, MERMAID_TONE_NOTE) : NULL;
    const MermaidItem *big = longer ? rect_around(&d.s, longer, MERMAID_TONE_NOTE) : NULL;
    CHECK(small && big);
    // Four columns at least, margins of 1.5 columns and 0.4 lines.
    if (small) CHECK(near(small->w, 32 + 24) && near(small->h, 16 + 12.8f));
    if (big) CHECK(near(big->w, 104 + 24) && near(big->h, 16 + 12.8f));
    arena_free(d.arena);
}

// A box with a link coming in and two going out: those going out share their side alone.
TEST(mermaid_graphs_sides_are_spread_one_at_a_time) {
    static const char *const k_texts[] = {
        "classDiagram\nUp --> Hub\nHub --> Xx\nHub --> Yy\n",
        "stateDiagram-v2\nUp --> Hub\nHub --> Xx\nHub --> Yy\n",
        "erDiagram\nUp ||--o{ Hub : r\nHub ||--o{ Xx : r\nHub ||--o{ Yy : r\n",
        "requirementDiagram\nUp - traces -> Hub\nHub - traces -> Xx\nHub - traces -> Yy\n",
    };
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++) {
        Drawn d = draw(k_texts[k]);
        CHECK(d.ok);
        const MermaidItem *hub = node_rect(&d.s, "Hub");
        CHECK(hub);
        if (hub) {
            Leaving l = leaving(&d.s, hub, false);
            CHECK_EQ(l.count, 2);
            if (l.count == 2) {
                f32 lo = MIN(l.at[0], l.at[1]), hi = MAX(l.at[0], l.at[1]);
                CHECK(fabsf(lo - (hub->x + hub->w / 3)) < 0.5f);
                CHECK(fabsf(hi - (hub->x + hub->w * 2 / 3)) < 0.5f);
            }
            f32 at[8];
            CHECK(arriving(&d.s, hub, false, at) == 1 &&
                  fabsf(at[0] - (hub->x + hub->w / 2)) < 0.5f);
        }
        arena_free(d.arena);
    }
}

// 256 links at most, between the same two boxes too.
TEST(mermaid_graphs_links_up_to_the_limit) {
    static const char *const k_kinds[][2] = {
        {"stateDiagram-v2\n", "A --> B\n"},
        {"erDiagram\n", "A ||--o{ B : r\n"},
        {"requirementDiagram\n", "A - traces -> B\n"},
    };
    usize cap = 8192;
    char *text = malloc(cap);
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++)
        for (u32 count = 256; count <= 257; count++) {
            int n = snprintf(text, cap, "%s", k_kinds[k][0]);
            for (u32 i = 0; i < count; i++)
                n += snprintf(text + n, cap - (usize)n, "%s", k_kinds[k][1]);
            CHECK(refused(text) == (count == 257));
        }
    free(text);
}

// Every link is drawn in upright pieces, whatever its boxes and their sides hold. A mark at an
// end is a short line of its own, which is left out.
TEST(mermaid_graphs_links_are_drawn_in_upright_pieces) {
    static const char *const k_heads[] = {"classDiagram\n", "stateDiagram-v2\n", "erDiagram\n",
                                          "requirementDiagram\n"};
    static const char *const k_links[] = {"%s --> %s\n", "%s --> %s\n", "%s ||--o{ %s : r\n",
                                          "%s - traces -> %s\n"};
    static const char *const k_shapes[][2] = {
        {"Up", "Hub"}, {"Hub", "Xx"}, {"Hub", "Yy"}, {"Hub", "Zz"}, {"Xx", "Zz"},
        {"Up", "Zz"},  {"Zz", "Up"},  {"Yy", "Hub"}, {"Up", "Hub"},
    };
    for (usize k = 0; k < 4; k++)
        for (u32 way = 0; way < 4; way++) {
            static const char *const k_ways[] = {"TB", "LR", "BT", "RL"};
            char text[1024];
            int n = snprintf(text, sizeof text, "%sdirection %s\n", k_heads[k], k_ways[way]);
            for (usize s = 0; s < ARRAY_LEN(k_shapes); s++)
                n += snprintf(text + n, sizeof text - (usize)n, k_links[k], k_shapes[s][0],
                              k_shapes[s][1]);
            Drawn d = draw(text);
            CHECK(d.ok);
            u32 links = 0;
            for (u32 i = 0; i < d.s.item_count; i++) {
                const MermaidItem *it = &d.s.items[i];
                if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
                const MermaidPoint *p = &d.s.points[it->first];
                f32 length = 0;
                for (u32 c = 1; c < it->count; c++)
                    length += fabsf(p[c].x - p[c - 1].x) + fabsf(p[c].y - p[c - 1].y);
                if (length < 2 * 16) continue;
                links++;
                bool upright = true;
                for (u32 c = 1; c < it->count; c++)
                    upright &=
                        fabsf(p[c].x - p[c - 1].x) < 0.01f || fabsf(p[c].y - p[c - 1].y) < 0.01f;
                if (!upright) printf("    %s%s: a slanted piece\n", k_heads[k], k_ways[way]);
                CHECK(upright);
            }
            CHECK(links >= ARRAY_LEN(k_shapes));
            arena_free(d.arena);
        }
}

TEST(mermaid_requirement_style_names_hold_every_letter_and_digit) {
    Drawn d =
        draw("requirementDiagram\nclassDef aAzZ09_ fill:#ff0000\na:::aAzZ09_ - traces -> b\n");
    CHECK(d.ok && rgb_rect(&d.s, 0xff0000));
    arena_free(d.arena);
}

// Words are matched in any case, each letter of them.
TEST(mermaid_requirement_words_are_matched_letter_by_letter) {
    Drawn d = draw("requirementDiagram\nrequirement r {\nrisk: HIGH\nverifymethod: ANALYSIS\n}\n");
    CHECK(d.ok && text_item(&d.s, "Risk: High") && text_item(&d.s, "Verification: Analysis"));
    arena_free(d.arena);
    CHECK(refused("requirementDiagram\nrequirement r {\nxd: 1\n}\n"));
    CHECK(refused("requirementDiagram\nrequirement r {\nix: 1\n}\n"));
    CHECK(refused("requirementDiagram\nrequirement r {\nrisk: xigh\n}\n"));
}

// A name may hold letters of any script, whose bytes are all 0x80 or more, but no control
// character. A requirement's name is anything but blanks; a style's name follows the rule.
TEST(mermaid_graphs_names_hold_letters_of_any_script) {
    for (usize k = 0; k < 3; k++) {
        char text[256];
        int n = snprintf(text, sizeof text, "%s", k_heads4[k]);
        write_link(text + n, sizeof text - (usize)n, k, "\xc3\x80x", "B", "go");
        Drawn d = draw(text);
        CHECK(d.ok && text_item(&d.s, "\xc3\x80x"));
        arena_free(d.arena);
        write_link(text + n, sizeof text - (usize)n, k, "A\x7f", "B", "go");
        CHECK(refused(text));
    }
    Drawn d = draw("requirementDiagram\nA - satisfies -> B\nclassDef \xc3\x80 fill:#00ff00\n"
                   "A:::\xc3\x80\n");
    CHECK(d.ok && rgb_rect(&d.s, 0x00ff00));
    arena_free(d.arena);
    CHECK(refused("requirementDiagram\nA - satisfies -> B\nA:::a\x7f\n"));
}

// A thing's styles are joined up to 4096 bytes: past that, what comes is left out.
TEST(mermaid_graphs_styles_are_joined_up_to_a_limit) {
    static char text[8192];
    for (usize k = 0; k < 4; k++) {
        for (u32 filler = 4083; filler <= 4084; filler++) {
            int n = snprintf(text, sizeof text, "%s", k_heads4[k]);
            n += write_link(text + n, sizeof text - (usize)n, k, "A", "B", "go");
            n += snprintf(text + n, sizeof text - (usize)n, "style A x:");
            for (u32 i = 2; i < filler; i++) text[n++] = 'a';
            snprintf(text + n, sizeof text - (usize)n, "\nstyle A fill:#00ff00\n");
            Drawn d = draw(text);
            CHECK(d.ok);
            // 4083 bytes and 12 more are joined; 4084 and 12 are not.
            CHECK_EQ(rgb_rect(&d.s, 0x00ff00), filler == 4083);
            arena_free(d.arena);
        }
    }
}

// Whether the three links between `hub` and the layer before (`out`: after) keep their order:
// the one from the leftmost box reaches the hub's side leftmost, and so on, so that none
// crosses another by the hub.
static bool links_keep_their_order(const MermaidScene *s, const MermaidItem *hub, bool across,
                                   bool out) {
    f32 side = across ? (out ? hub->x + hub->w : hub->x) : (out ? hub->y + hub->h : hub->y);
    f32 lo = across ? hub->y : hub->x, hi = lo + (across ? hub->h : hub->w);
    f32 far[8], near_hub[8];
    u32 count = 0;
    for (u32 i = 0; i < s->item_count && count < 8; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 3) continue;
        MermaidPoint a = s->points[it->first], z = s->points[it->first + it->count - 1];
        MermaidPoint at_hub = out ? a : z, other = out ? z : a;
        f32 l = across ? at_hub.x : at_hub.y, along = across ? at_hub.y : at_hub.x;
        if (fabsf(l - side) > 20 || along <= lo || along >= hi) continue;
        if (fabsf((across ? other.x : other.y) - side) < 20) continue; // a mark
        far[count] = across ? other.y : other.x, near_hub[count++] = along;
    }
    if (count != 3) return false;
    for (u32 a = 0; a < count; a++)
        for (u32 b = 0; b < count; b++)
            if (far[a] < far[b] - 0.5f && near_hub[a] >= near_hub[b]) return false;
    return true;
}

// Links between a box and three others keep the order of the others along its side, whichever
// order they are written in.
TEST(mermaid_graphs_links_reach_a_side_in_the_order_of_their_other_ends) {
    static const char *const k_kinds[][4] = {
        {"classDiagram\n", "class %s\n", "%s --> Hub\n", "Hub --> %s\n"},
        {"stateDiagram-v2\n", "%s\n", "%s --> Hub\n", "Hub --> %s\n"},
        {"erDiagram\n", "%s\n", "%s ||--o{ Hub : r\n", "Hub ||--o{ %s : r\n"},
        {"requirementDiagram\n", "element %s {\n}\n", "%s - traces -> Hub\n",
         "Hub - traces -> %s\n"},
    };
    const char *const others[] = {"Xx", "Yy", "Zz"};
    for (usize k = 0; k < ARRAY_LEN(k_kinds); k++)
        for (u32 across = 0; across < 2; across++)
            for (u32 out = 0; out < 2; out++)
                for (u32 reverse = 0; reverse < 2; reverse++) {
                    char text[512];
                    int n = snprintf(text, sizeof text, "%sdirection %s\n", k_kinds[k][0],
                                     across ? "LR" : "TB");
                    for (u32 t = 0; t < 3; t++)
                        n += snprintf(text + n, sizeof text - (usize)n, k_kinds[k][1], others[t]);
                    for (u32 t = 0; t < 3; t++)
                        n += snprintf(text + n, sizeof text - (usize)n, k_kinds[k][2 + out],
                                      others[reverse ? 2 - t : t]);
                    Drawn d = draw(text);
                    const MermaidItem *hub = node_rect(&d.s, "Hub");
                    CHECK(d.ok && hub);
                    if (hub && !links_keep_their_order(&d.s, hub, across, out))
                        printf("    %s\n", text);
                    CHECK(hub && links_keep_their_order(&d.s, hub, across, out));
                    arena_free(d.arena);
                }
}

// A link between two boxes one above the other is one straight line.
TEST(mermaid_graphs_a_straight_link_is_drawn) {
    for (usize k = 0; k < 4; k++) {
        char text[128];
        int n = snprintf(text, sizeof text, "%s", k_heads4[k]);
        write_link(text + n, sizeof text - (usize)n, k, "A", "B", "go");
        Drawn d = draw(text);
        const MermaidItem *a = node_rect(&d.s, "A"), *b = node_rect(&d.s, "B");
        CHECK(d.ok && a && b);
        bool found = false;
        for (u32 i = 0; a && b && i < d.s.item_count; i++) {
            const MermaidItem *it = &d.s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
            MermaidPoint p = d.s.points[it->first], q = d.s.points[it->first + it->count - 1];
            f32 mid = a->x + a->w * 0.5f;
            bool upright = true;
            for (u32 c = 0; c < it->count; c++) upright &= near(d.s.points[it->first + c].x, mid);
            found |= upright && p.y < a->y + a->h + 12 && q.y > b->y - 12;
        }
        CHECK(found);
        arena_free(d.arena);
    }
}

// The end a transition reaches is the scope's own, below what leaves for it.
TEST(mermaid_state_a_transition_to_the_end_reaches_it) {
    Drawn d = draw("stateDiagram-v2\nA --> B\nB --> [*]\n");
    const MermaidItem *b = node_rect(&d.s, "B");
    CHECK(d.ok && b);
    bool down = false;
    for (u32 i = 0; b && i < d.s.item_count; i++) {
        const MermaidItem *it = &d.s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
        MermaidPoint p = d.s.points[it->first], q = d.s.points[it->first + it->count - 1];
        down |= near(p.y, b->y + b->h) && q.y > b->y + b->h + 20;
    }
    CHECK(down);
    arena_free(d.arena);
}

// A frame holds the labels of the links inside it, even one wider than what it holds.
TEST(mermaid_state_frames_hold_the_labels_inside_them) {
    Drawn d = draw("stateDiagram-v2\nstate C {\nA --> B : a label wider than both states\n}\n");
    const MermaidItem *frame = frame_of(&d.s, "C");
    const MermaidItem *label = text_item(&d.s, "a label wider than both states");
    CHECK(d.ok && frame && label);
    if (frame && label) {
        CHECK(label->x - label->w * 0.5f >= frame->x);
        CHECK(label->x + label->w * 0.5f <= frame->x + frame->w);
    }
    arena_free(d.arena);
}

// The names a `class` line lists may have blanks around them.
TEST(mermaid_requirement_listed_names_are_trimmed) {
    Drawn d = draw("requirementDiagram\nA - satisfies -> B\nclassDef green fill:#00ff00\n"
                   "class A,\tB green\n");
    CHECK(d.ok && count_rgb_rects(&d.s, 0x00ff00) == 2);
    CHECK_EQ(count_text(&d.s, "B"), 1);
    arena_free(d.arena);
}

static bool rects_overlap(f32 ax, f32 ay, f32 aw, f32 ah, f32 bx, f32 by, f32 bw, f32 bh) {
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

// A link there and one back between two states, down the page: each label beside the other,
// clear of the states and of the other label.
TEST(mermaid_state_labels_of_links_there_and_back_are_clear) {
    for (u32 across = 0; across < 2; across++) {
        char text[256];
        snprintf(text, sizeof text,
                 "stateDiagram-v2\ndirection %s\n[*] --> Still\nStill --> Moving : push\n"
                 "Moving --> Still : stop\nMoving --> Crash\nCrash --> [*]\n",
                 across ? "LR" : "TB");
        Drawn d = draw(text);
        CHECK(d.ok);
        const char *const labels[] = {"push", "stop"}, *const states[] = {"Still", "Moving",
                                                                          "Crash"};
        const MermaidItem *l[2] = {text_item(&d.s, "push"), text_item(&d.s, "stop")};
        CHECK(l[0] && l[1]);
        if (!l[0] || !l[1]) {
            arena_free(d.arena);
            continue;
        }
        f32 lx[2], ly[2], lw[2], lh = 16;
        for (u32 i = 0; i < 2; i++)
            lx[i] = l[i]->x - l[i]->w * 0.5f, ly[i] = l[i]->y, lw[i] = l[i]->w;
        CHECK(!rects_overlap(lx[0], ly[0], lw[0], lh, lx[1], ly[1], lw[1], lh));
        for (u32 i = 0; i < 2; i++)
            for (u32 k = 0; k < 3; k++) {
                const MermaidItem *b = node_rect(&d.s, states[k]);
                CHECK(b);
                if (b && rects_overlap(lx[i], ly[i], lw[i], lh, b->x, b->y, b->w, b->h)) {
                    printf("    %s: %s over %s\n", across ? "LR" : "TB", labels[i], states[k]);
                    CHECK(false);
                }
            }
        arena_free(d.arena);
    }
}

// The upright line between the bottom of `a` and the top of `b`, going down or up: its x, or
// a negative number.
static f32 upright_between(const MermaidScene *s, const MermaidItem *a, const MermaidItem *b,
                           bool down) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count < 2) continue;
        MermaidPoint p = s->points[it->first], q = s->points[it->first + it->count - 1];
        bool upright = true;
        for (u32 c = 0; c < it->count; c++) upright &= near(s->points[it->first + c].x, p.x);
        MermaidPoint top = down ? p : q, bottom = down ? q : p;
        if (upright && (down ? p.y < q.y : p.y > q.y) && fabsf(top.y - (a->y + a->h)) < 12 &&
            fabsf(bottom.y - b->y) < 12)
            return p.x;
    }
    return -1;
}

// Down the page, a link back to the state before crosses the room straight, beside the one
// there, and each label lies over its own link, around the middle of the two, two columns
// apart, whichever is written first; three links between two states have three labels in a row.
TEST(mermaid_state_links_there_and_back_cross_the_room_side_by_side) {
    static const char *const k_texts[] = {
        "stateDiagram-v2\nStill --> Moving : push\nMoving --> Still : stop\n",
        "stateDiagram-v2\nMoving --> Still : stop\nStill --> Moving : push\n",
    };
    for (usize k = 0; k < ARRAY_LEN(k_texts); k++) {
        Drawn d = draw(k_texts[k]);
        const MermaidItem *a = node_rect(&d.s, "Still"), *b = node_rect(&d.s, "Moving");
        const MermaidItem *push = text_item(&d.s, "push"), *stop = text_item(&d.s, "stop");
        CHECK(d.ok && a && b && push && stop);
        if (a && b && push && stop) {
            bool down = a->y < b->y; // which of the two the layout put first
            const MermaidItem *top = down ? a : b, *under = down ? b : a;
            f32 there = upright_between(&d.s, top, under, down);
            f32 back = upright_between(&d.s, top, under, !down);
            CHECK(there > 0 && back > 0);
            CHECK(fabsf(push->x - there) < push->w * 0.5f &&
                  fabsf(stop->x - back) < stop->w * 0.5f);
            CHECK(near((push->x + stop->x) * 0.5f, (there + back) * 0.5f));
            CHECK(near(push->y, stop->y));
            CHECK(near(fabsf(stop->x - push->x), (push->w + stop->w) * 0.5f + 16));
        }
        arena_free(d.arena);
    }
    Drawn d = draw("stateDiagram-v2\nA --> B : one\nA --> B : two\nA --> B : three\n");
    const MermaidItem *t[3] = {text_item(&d.s, "one"), text_item(&d.s, "two"),
                               text_item(&d.s, "three")};
    CHECK(d.ok && t[0] && t[1] && t[2]);
    if (t[0] && t[1] && t[2]) {
        CHECK(near(t[0]->y, t[1]->y) && near(t[1]->y, t[2]->y));
        CHECK(near(t[1]->x - t[0]->x, (t[0]->w + t[1]->w) * 0.5f + 16));
        CHECK(near(t[2]->x - t[1]->x, (t[1]->w + t[2]->w) * 0.5f + 16));
    }
    arena_free(d.arena);
}
