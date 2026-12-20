#include "test.h"

#include "base/array.h"
#include "text/mermaid.h"
#include "text/mermaid_draw.h"

#include <math.h>
#include <string.h>

static const MermaidMetrics k_metrics = {8, 16, 24};

static bool draw(Arena *a, const char *text, MermaidScene *s) {
    return mermaid_draw(a, str_from_cstr(text), k_metrics, s);
}

// The first text item that says `text`, or NULL.
static const MermaidItem *text_item(const MermaidScene *s, const char *text) {
    for (u32 i = 0; i < s->item_count; i++)
        if (s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, str_from_cstr(text)))
            return &s->items[i];
    return NULL;
}

static u32 count_kind(const MermaidScene *s, u8 kind) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) n += s->items[i].kind == kind;
    return n;
}

static bool graph(Arena *a, const char *text, MermaidGraph *g) {
    return mermaid_parse(a, str_from_cstr(text), g);
}

// --- the source and its words -------------------------------------------------------------------

TEST(mermaid_draw_words_rests_and_splits) {
    CHECK(mermaid_word(S("end"), "end", NULL));
    CHECK(mermaid_word(S("end x"), "end", NULL));
    CHECK(!mermaid_word(S("endpoint"), "end", NULL));
    CHECK(mermaid_word(S("title:x"), "title", ":"));
    CHECK(!mermaid_word(S("title:x"), "title", NULL));
    CHECK(!mermaid_word(S("en"), "end", NULL));
    CHECK_STR(mermaid_rest(S("title   Hello  "), 5), S("Hello"));
    CHECK_STR(mermaid_rest(S("ab"), 5), S(""));
    Str l, r;
    CHECK(mermaid_split(S(" a : b : c "), S(":"), &l, &r));
    CHECK_STR(l, S("a"));
    CHECK_STR(r, S("b : c"));
    CHECK(!mermaid_split(S("abc"), S(":"), &l, &r));
}

TEST(mermaid_draw_numbers_read_and_written) {
    f64 v = 0;
    CHECK(mermaid_number(S(" 12 "), &v) && v == 12);
    CHECK(mermaid_number(S("-3.5"), &v) && v == -3.5);
    CHECK(mermaid_number(S("1e3"), &v) && v == 1000);
    CHECK(mermaid_number(S(".5"), &v) && v == 0.5);
    CHECK(!mermaid_number(S(""), &v));
    CHECK(!mermaid_number(S("."), &v));
    CHECK(!mermaid_number(S("12px"), &v));
    CHECK(!mermaid_number(S("inf"), &v));
    CHECK(!mermaid_number(S("0x10"), &v));
    CHECK(!mermaid_number(S("1e999"), &v));
    CHECK(!mermaid_number(S("1-2"), &v));
    Arena *a = arena_new(0);
    CHECK_STR(mermaid_number_text(a, 12.5, 2), S("12.5"));
    CHECK_STR(mermaid_number_text(a, 12, 2), S("12"));
    CHECK_STR(mermaid_number_text(a, 1.006, 2), S("1.01"));
    CHECK_STR(mermaid_number_text(a, -0.001, 2), S("0"));
    CHECK_STR(mermaid_number_text(a, 100, 0), S("100"));
    arena_free(a);
}

TEST(mermaid_draw_common_lines) {
    Str title = {0};
    CHECK(mermaid_common_line(S("accTitle: x"), NULL));
    CHECK(mermaid_common_line(S("accDescr: x"), NULL));
    CHECK(mermaid_common_line(S("accDescr {"), NULL));
    CHECK(mermaid_common_line(S("title My chart"), &title));
    CHECK_STR(title, S("My chart"));
    CHECK(!mermaid_common_line(S("titles x"), &title));
    CHECK(!mermaid_common_line(S("A --> B"), &title));
}

TEST(mermaid_draw_labels) {
    Arena *a = arena_new(0);
    CHECK_STR(mermaid_label(a, S("  \"quoted\"  ")), S("quoted"));
    CHECK_STR(mermaid_label(a, S("a<br>b<br/>c<br />d")), S("a\nb\nc\nd"));
    CHECK_STR(mermaid_label(a, S("a <b>bold</b> c")), S("a bold c"));
    CHECK_STR(mermaid_label(a, S("#quot;x#quot; #35; &amp; &lt;&gt; &#65;&#x42;")),
              S("\"x\" # & <> AB"));
    CHECK_STR(mermaid_label(a, S("#nosuch; &#0; &#xD800;")), S("#nosuch; &#0; &#xD800;"));
    CHECK_STR(mermaid_label(a, S("#9829;")), S("\xE2\x99\xA5"));
    // Markdown strings: emphasis taken off, and \n starts a line.
    CHECK_STR(mermaid_label(a, S("\"`**Bold** and _it_\\nnext`\"")), S("Bold and it\nnext"));
    // Outside them, stars and underscores are text.
    CHECK_STR(mermaid_label(a, S("snake_case *x*")), S("snake_case *x*"));
    CHECK_STR(mermaid_label(a, S("a\tb")), S("a b"));
    CHECK_STR(mermaid_label(a, S("a < b")), S("a < b"));
    CHECK_STR(mermaid_label(a, S("a <1>")), S("a <1>"));
    // Each line is cut on its own, never inside a character.
    Str long_line = str_fmt(a, "%0200d<br>x", 1);
    Str label = mermaid_label(a, long_line);
    Str lines[4];
    CHECK_EQ(mermaid_label_lines(label, lines, 4), 2);
    CHECK_EQ(lines[0].len, MERMAID_MAX_LABEL);
    CHECK_STR(lines[1], S("x"));
    ByteBuf wide = {0};
    for (int i = 0; i < 100; i++) array_append(&wide, (const u8 *)"\xC3\xA9", 2);
    label = mermaid_label(a, (Str){(const char *)wide.items, wide.len});
    CHECK_EQ(label.len, MERMAID_MAX_LABEL);
    array_free(&wide);
    CHECK_EQ(mermaid_label_lines(S(""), lines, 4), 1);
    CHECK_EQ(mermaid_label_lines(S("a\nb\nc"), lines, 2), 2);
    arena_free(a);
}

TEST(mermaid_draw_colors_and_styles) {
    u32 rgb = 0;
    CHECK(mermaid_color(S("#f9f"), &rgb) && rgb == 0xff99ff);
    CHECK(mermaid_color(S("#123456"), &rgb) && rgb == 0x123456);
    CHECK(mermaid_color(S("rgb(1, 2, 3)"), &rgb) && rgb == 0x010203);
    CHECK(mermaid_color(S("SteelBlue"), &rgb) && rgb == 0x4682b4);
    CHECK(mermaid_color(S(" white "), &rgb) && rgb == 0xffffff);
    CHECK(!mermaid_color(S("nocolor"), &rgb));
    CHECK(!mermaid_color(S(""), &rgb));
    CHECK(!mermaid_color(S("#12"), &rgb));
    MermaidStyle st = {0};
    mermaid_style_read(S("fill:#f9f,stroke:rgb(1,2,3),stroke-width:4px,color:#fff,"
                         "stroke-dasharray: 5 5;font-weight:bold,font-style:italic,odd:1,x"),
                       &st);
    CHECK(st.has_fill && st.fill == 0xff99ff);
    CHECK(st.has_stroke && st.stroke == 0x010203);
    CHECK(st.has_width && st.stroke_w == 4);
    CHECK(st.has_color && st.color == 0xffffff);
    CHECK(st.dashed && st.bold && st.italic);
    MermaidStyle none = {0};
    mermaid_style_read(S("stroke-width:99px,stroke-dasharray:0,font-weight:300,fill:what"), &none);
    CHECK(!none.has_width && !none.dashed && !none.bold && !none.has_fill);
    mermaid_style_read(S("font-weight:700 !important"), &none);
    CHECK(none.bold);
    // Laid over items: a text takes the color and the font, a shape the rest.
    MermaidItem text = {.kind = MERMAID_ITEM_TEXT}, rect = {.kind = MERMAID_ITEM_RECT};
    MermaidItem line = {.kind = MERMAID_ITEM_LINE};
    mermaid_style_apply(&st, &text);
    mermaid_style_apply(&st, &rect);
    mermaid_style_apply(&st, &line);
    mermaid_style_apply(&st, NULL);
    CHECK(text.fill.tone == MERMAID_TONE_RGB && text.fill.rgb == 0xffffff);
    CHECK(text.font == (MERMAID_BOLD | MERMAID_ITALIC));
    CHECK(rect.fill.rgb == 0xff99ff && rect.stroke.rgb == 0x010203 && rect.stroke_w == 4);
    CHECK_EQ(rect.dash, MERMAID_DASHED);
    CHECK(line.fill.tone == MERMAID_TONE_NONE && line.stroke.rgb == 0x010203);
}

// --- the scene ----------------------------------------------------------------------------------

TEST(mermaid_draw_finish_moves_the_picture_to_the_origin_and_sets_a_title) {
    Arena *a = arena_new(0);
    MermaidScene s = {.arena = a, .m = k_metrics};
    mermaid_rect(&s, -50, -20, 30, 10, mermaid_paint(MERMAID_TONE_NODE),
                 mermaid_paint(MERMAID_TONE_EDGE), 1, 0);
    mermaid_segment(&s, 0, 0, 10, 40, mermaid_paint(MERMAID_TONE_DIM), 2, 0);
    mermaid_finish(&s, S("A title wider than all of it"));
    CHECK_EQ(s.item_count, 3);
    // The title is centred above, and the picture is centred under it when narrower.
    const MermaidItem *title = text_item(&s, "A title wider than all of it");
    CHECK(title && title->font == MERMAID_BOLD && title->align == MERMAID_CENTER);
    f32 title_w = 28 * 8;
    CHECK_EQ((i64)s.width, (i64)title_w);
    CHECK_EQ((i64)s.height, (i64)(32 + 61));
    CHECK(s.items[0].y == 32);
    CHECK(fabsf(s.items[0].x - (title_w - 61) * 0.5f) < 0.01f);
    // Without a title nothing is above.
    MermaidScene t = {.arena = a, .m = k_metrics};
    mermaid_rect(&t, 5, 7, 10, 10, mermaid_paint(MERMAID_TONE_NODE), mermaid_paint(0), 0, 0);
    mermaid_text(&t, 20, 7, S("ab"), MERMAID_RIGHT, 0, mermaid_paint(MERMAID_TONE_TEXT));
    mermaid_finish(&t, (Str){0});
    // The text reaches further left than the rectangle.
    CHECK(t.items[0].x == 1 && t.items[0].y == 0);
    CHECK_EQ((i64)t.width, 16);
    CHECK_EQ((i64)t.height, 16);
    // An empty scene is empty.
    MermaidScene e = {.arena = a, .m = k_metrics};
    mermaid_finish(&e, (Str){0});
    CHECK(e.width == 0 && e.height == 0);
    arena_free(a);
}

TEST(mermaid_draw_builders_refuse_what_cannot_be_drawn_and_stop_when_full) {
    Arena *a = arena_new(0);
    MermaidScene s = {.arena = a, .m = k_metrics};
    MermaidPoint p[3] = {{0, 0}, {1, 0}, {0, 1}};
    CHECK(!mermaid_polygon(&s, p, 2, mermaid_paint(1), mermaid_paint(0), 0));
    CHECK(!mermaid_strip(&s, p, 3, mermaid_paint(1)));
    CHECK(!mermaid_line(&s, p, 0, mermaid_paint(1), 1, 0));
    CHECK(!mermaid_text(&s, 0, 0, S(""), 0, 0, mermaid_paint(1)));
    CHECK_EQ(s.item_count, 0);
    CHECK(!s.full);
    for (u32 i = 0; i < MERMAID_MAX_ITEMS; i++)
        CHECK(mermaid_rect(&s, 0, 0, 1, 1, mermaid_paint(1), mermaid_paint(0), 0, 0) != NULL);
    CHECK(!s.full);
    CHECK(!mermaid_rect(&s, 0, 0, 1, 1, mermaid_paint(1), mermaid_paint(0), 0, 0));
    CHECK(s.full);
    arena_free(a);
}

TEST(mermaid_draw_wedges_ellipses_and_curves) {
    Arena *a = arena_new(0);
    MermaidScene s = {.arena = a, .m = k_metrics};
    // A quarter: from the centre, along the arc from the top to the right.
    mermaid_wedge(&s, 100, 100, 50, 0, 3.14159265f / 2, mermaid_series(3, 1), mermaid_paint(0), 0);
    CHECK_EQ(s.item_count, 1);
    const MermaidItem *w = &s.items[0];
    CHECK_EQ(w->kind, MERMAID_ITEM_POLYGON);
    CHECK(s.points[w->first].x == 100 && s.points[w->first].y == 100);
    MermaidPoint first = s.points[w->first + 1], last = s.points[w->first + w->count - 1];
    CHECK(fabsf(first.x - 100) < 0.01f && fabsf(first.y - 50) < 0.01f);
    CHECK(fabsf(last.x - 150) < 0.01f && fabsf(last.y - 100) < 0.01f);
    CHECK_EQ(w->fill.series, 3);
    // A whole turn is a disc.
    mermaid_wedge(&s, 0, 0, 10, 0, 7, mermaid_paint(1), mermaid_paint(0), 0);
    CHECK_EQ(s.items[1].count, 64);
    MermaidPoint curve[5];
    mermaid_bezier((MermaidPoint){0, 0}, (MermaidPoint){0, 10}, (MermaidPoint){10, 10},
                   (MermaidPoint){10, 0}, curve, 5);
    CHECK(curve[0].x == 0 && curve[0].y == 0 && curve[4].x == 10 && curve[4].y == 0);
    CHECK(fabsf(curve[2].x - 5) < 0.01f && fabsf(curve[2].y - 7.5f) < 0.01f);
    CHECK_EQ(mermaid_series(13, 0.5f).series, 1);
    arena_free(a);
}

TEST(mermaid_draw_links_stop_short_of_marks_with_a_body) {
    Arena *a = arena_new(0);
    MermaidScene s = {.arena = a, .m = k_metrics};
    MermaidPoint p[2] = {{0, 0}, {100, 0}};
    mermaid_link(&s, p, 2, MERMAID_MARK_DIAMOND, MERMAID_MARK_ARROW, mermaid_paint(3), 1, 0);
    // The arrow, the diamond, then the line between them.
    CHECK_EQ(s.item_count, 3);
    const MermaidItem *line = &s.items[2];
    CHECK_EQ(line->kind, MERMAID_ITEM_LINE);
    MermaidPoint from = s.points[line->first], to = s.points[line->first + 1];
    CHECK(from.x > 10 && from.x < 20);
    CHECK(to.x > 90 && to.x < 100);
    // Marks without a body leave the line whole; a line of one point is nothing.
    MermaidScene t = {.arena = a, .m = k_metrics};
    mermaid_link(&t, p, 2, MERMAID_MARK_ONE_MANY, MERMAID_MARK_CROSS, mermaid_paint(3), 1, 0);
    const MermaidItem *whole = &t.items[t.item_count - 1];
    CHECK(t.points[whole->first].x == 0 && t.points[whole->first + 1].x == 100);
    mermaid_link(&t, p, 1, 0, 0, mermaid_paint(3), 1, 0);
    u32 before = t.item_count;
    static const u8 marks[] = {
        MERMAID_MARK_OPEN,         MERMAID_MARK_HALF,     MERMAID_MARK_TRIANGLE,
        MERMAID_MARK_DIAMOND_OPEN, MERMAID_MARK_CIRCLE,   MERMAID_MARK_DOT,
        MERMAID_MARK_ONE,          MERMAID_MARK_ZERO_ONE, MERMAID_MARK_ZERO_MANY};
    for (usize i = 0; i < ARRAY_LEN(marks); i++)
        mermaid_link(&t, p, 2, MERMAID_MARK_NONE, marks[i], mermaid_paint(3), 1, 0);
    CHECK(t.item_count > before + ARRAY_LEN(marks));
    arena_free(a);
}

TEST(mermaid_draw_label_patches_and_blocks) {
    Arena *a = arena_new(0);
    MermaidScene s = {.arena = a, .m = k_metrics};
    MermaidSize size = mermaid_label_size(k_metrics, S("ab\nabcd"));
    CHECK(size.w == 32 && size.h == 32);
    mermaid_label_patch(&s, 100, 100, S("ab\nabcd"), mermaid_paint(MERMAID_TONE_DIM));
    CHECK_EQ(s.item_count, 3);
    CHECK_EQ(s.items[0].kind, MERMAID_ITEM_RECT);
    CHECK_EQ(s.items[0].fill.tone, MERMAID_TONE_PAGE);
    CHECK(s.items[1].y == 84 && s.items[2].y == 100);
    mermaid_label_patch(&s, 0, 0, S(""), mermaid_paint(MERMAID_TONE_DIM));
    CHECK_EQ(s.item_count, 3);
    // Wide characters take two columns.
    CHECK(mermaid_text_width(k_metrics, S("\xE6\xBC\xA2")) == 16);
    arena_free(a);
}

// --- which kind, and the source around it -------------------------------------------------------

TEST(mermaid_draw_finds_the_kind_past_front_matter_directives_and_comments) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "---\n"
               "title: \"Front title\"\n"
               "config:\n"
               "  title: not this\n"
               "---\n"
               "%%{init: {'theme': 'dark'}}%%\n"
               "%%{init: {\n"
               "  'x': 1 }}%%\n"
               "%% a comment\n"
               "\n"
               "flowchart LR\n"
               "  accDescr {\n"
               "    long\n"
               "  }\n"
               "  A --> B\n",
               &s));
    CHECK(!strcmp(s.kind, "flowchart"));
    CHECK(text_item(&s, "Front title") != NULL);
    CHECK(text_item(&s, "not this") == NULL);
    CHECK(text_item(&s, "A") && text_item(&s, "B"));
    CHECK(s.width > 0 && s.height > 0);
    // Not a diagram, an unknown kind, nothing at all, or metrics that measure nothing.
    CHECK(!draw(a, "", &s));
    CHECK(!draw(a, "%% only\n", &s));
    CHECK(!draw(a, "nosuchDiagram\n  a\n", &s));
    CHECK(!draw(a, "zenuml\n  a\n", &s));
    CHECK(!mermaid_draw(a, S("graph TD\nA-->B"), (MermaidMetrics){0, 16, 24}, &s));
    CHECK(!mermaid_draw(a, S("graph TD\nA-->B"), (MermaidMetrics){8, 16, -1}, &s));
    CHECK(!mermaid_draw(a, S("graph TD\nA\xff-->B"), k_metrics, &s));
    arena_free(a);
}

// --- flowcharts: what the reader understands ------------------------------------------------

TEST(mermaid_flowchart_every_shape) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(graph(a,
                "flowchart TD\n"
                "  a[box] --> b(round) --> c{diamond} --> d((circle))\n"
                "  e([stadium]) --> f[[sub]] --> g[(cyl)] --> h(((double)))\n"
                "  i>odd] --> j{{hex}} --> k[/lean r/] --> l[\\lean l\\]\n"
                "  m[/trap\\] --> n[\\trap alt/]\n",
                &g));
    static const u8 shapes[] = {MERMAID_BOX,       MERMAID_ROUND,         MERMAID_DIAMOND,
                                MERMAID_CIRCLE,    MERMAID_STADIUM,       MERMAID_SUBROUTINE,
                                MERMAID_CYLINDER,  MERMAID_DOUBLE_CIRCLE, MERMAID_ASYMMETRIC,
                                MERMAID_HEXAGON,   MERMAID_LEAN_RIGHT,    MERMAID_LEAN_LEFT,
                                MERMAID_TRAPEZOID, MERMAID_TRAPEZOID_ALT};
    CHECK_EQ(g.node_count, ARRAY_LEN(shapes));
    for (u32 i = 0; i < g.node_count && i < ARRAY_LEN(shapes); i++)
        CHECK_EQ(g.nodes[i].shape, shapes[i]);
    CHECK_STR(g.nodes[10].label, S("lean r"));
    CHECK_STR(g.nodes[13].label, S("trap alt"));
    // Each is drawn, its label in it.
    MermaidScene s;
    CHECK(draw(a,
               "flowchart TD\n"
               "  a[box] --> b(round) --> c{diamond} --> d((circle))\n"
               "  e([stadium]) --> f[[sub]] --> g[(cyl)] --> h(((double)))\n"
               "  i>odd] --> j{{hex}} --> k[/lean r/] --> l[\\lean l\\]\n"
               "  m[/trap\\] --> n[\\trap alt/]\n",
               &s));
    CHECK(text_item(&s, "trap alt") && text_item(&s, "cyl") && text_item(&s, "odd"));
    CHECK(count_kind(&s, MERMAID_ITEM_POLYGON) > 8);
    arena_free(a);
}

TEST(mermaid_flowchart_shapes_by_name) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(graph(a,
                "flowchart LR\n"
                "  A@{ shape: diamond, label: \"Is it, then?\" } --> B@{shape: cyl}\n"
                "  C@{ shape: doc } --> D@{ label: \"Only a label\" }\n",
                &g));
    CHECK_EQ(g.nodes[0].shape, MERMAID_DIAMOND);
    CHECK_STR(g.nodes[0].label, S("Is it, then?"));
    CHECK_EQ(g.nodes[1].shape, MERMAID_CYLINDER);
    CHECK_STR(g.nodes[1].label, S("B"));
    CHECK_EQ(g.nodes[2].shape, MERMAID_BOX);
    CHECK_STR(g.nodes[3].label, S("Only a label"));
    CHECK(!graph(a, "flowchart LR\n  A@{ shape: nosuch }\n", &g));
    CHECK(!graph(a, "flowchart LR\n  A@{ shape: cyl\n", &g));
    arena_free(a);
}

TEST(mermaid_flowchart_ends_lengths_and_groups_of_nodes) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(graph(a,
                "graph LR\n"
                "  A <--> B\n"
                "  B o--o C\n"
                "  C x--x D\n"
                "  D --o E\n"
                "  E --x F\n"
                "  F ~~~ G\n"
                "  G ---> H\n"
                "  H -....-> I\n"
                "  I ====> J\n"
                "  J <-- both ways --> K\n"
                "  K & L --> M & N\n",
                &g));
    MermaidEdge *e = g.edges;
    CHECK(e[0].tail == MERMAID_END_ARROW && e[0].head == MERMAID_END_ARROW);
    CHECK(e[1].tail == MERMAID_END_CIRCLE && e[1].head == MERMAID_END_CIRCLE);
    CHECK(e[2].tail == MERMAID_END_CROSS && e[2].head == MERMAID_END_CROSS);
    CHECK(e[3].tail == MERMAID_END_NONE && e[3].head == MERMAID_END_CIRCLE);
    CHECK_EQ(e[4].head, MERMAID_END_CROSS);
    CHECK_EQ(e[5].line, MERMAID_INVISIBLE);
    CHECK_EQ(e[0].span, 1);
    CHECK_EQ(e[6].span, 2);
    CHECK_EQ(e[7].span, 4);
    CHECK(e[7].line == MERMAID_DOTTED);
    CHECK_EQ(e[8].span, 3);
    CHECK_EQ(e[8].line, MERMAID_THICK);
    CHECK_STR(e[9].label, S("both ways"));
    CHECK(e[9].tail == MERMAID_END_ARROW && e[9].head == MERMAID_END_ARROW && e[9].span == 1);
    // K & L --> M & N is every link between the two groups.
    CHECK_EQ(g.edge_count, 14);
    CHECK_STR(g.nodes[e[10].from].id, S("K"));
    CHECK_STR(g.nodes[e[10].to].id, S("M"));
    CHECK_STR(g.nodes[e[13].from].id, S("L"));
    CHECK_STR(g.nodes[e[13].to].id, S("N"));
    // A long link puts its node further on.
    mermaid_layout(&g, 8, 16, 24);
    u32 g_node = 0, h_node = 0;
    for (u32 i = 0; i < g.node_count; i++) {
        if (str_eq(g.nodes[i].id, S("G"))) g_node = i;
        if (str_eq(g.nodes[i].id, S("H"))) h_node = i;
    }
    CHECK_EQ(g.nodes[h_node].rank, g.nodes[g_node].rank + 2);
    // An id ending with o or x is an id when a link follows without a blank.
    CHECK(graph(a, "graph LR\n  foo-->box\n", &g));
    CHECK_STR(g.nodes[0].id, S("foo"));
    CHECK_STR(g.nodes[1].id, S("box"));
    CHECK_EQ(g.edges[0].head, MERMAID_END_ARROW);
    CHECK(graph(a, "graph LR\n  a --xb\n", &g));
    CHECK_STR(g.nodes[1].id, S("xb"));
    CHECK_EQ(g.edges[0].head, MERMAID_END_NONE);
    CHECK(!graph(a, "graph LR\n  A & --> B\n", &g));
    arena_free(a);
}

TEST(mermaid_flowchart_subgraphs) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(graph(a,
                "flowchart TB\n"
                "  c1 --> a2\n"
                "  subgraph one [The first]\n"
                "    a1 --> a2\n"
                "    subgraph inner\n"
                "      i1\n"
                "    end\n"
                "  end\n"
                "  subgraph \"Two words\"\n"
                "    b1\n"
                "  end\n"
                "  subgraph three words here\n"
                "    c2\n"
                "  end\n"
                "  subgraph four[\"Fourth\"]\n"
                "    d1\n"
                "  end\n"
                "  one --> four\n",
                &g));
    CHECK_EQ(g.cluster_count, 5);
    CHECK_STR(g.clusters[0].id, S("one"));
    CHECK_STR(g.clusters[0].title, S("The first"));
    CHECK_EQ(g.clusters[0].parent, -1);
    CHECK_STR(g.clusters[1].title, S("inner"));
    CHECK_EQ(g.clusters[1].parent, 0);
    CHECK_STR(g.clusters[2].title, S("Two words"));
    CHECK_STR(g.clusters[3].title, S("three words here"));
    CHECK_STR(g.clusters[4].id, S("four"));
    CHECK_STR(g.clusters[4].title, S("Fourth"));
    // A node is in the first subgraph that names it, even when it was named before.
    CHECK_EQ(g.nodes[0].cluster, -1);
    CHECK_EQ(g.nodes[1].cluster, 0);
    CHECK_EQ(g.nodes[2].cluster, 0);
    CHECK_EQ(g.nodes[3].cluster, 1);
    // A link to a subgraph goes to the first of its nodes.
    const MermaidEdge *last = &g.edges[g.edge_count - 1];
    CHECK_STR(g.nodes[last->from].id, S("a2"));
    CHECK_STR(g.nodes[last->to].id, S("d1"));
    // Its frame holds its nodes and has its title.
    MermaidScene s;
    CHECK(draw(a, "flowchart TB\n  subgraph one [The first]\n    a1 --> a2\n  end\n  a2 --> b\n",
               &s));
    const MermaidItem *title = text_item(&s, "The first");
    const MermaidItem *a1 = text_item(&s, "a1"), *a2 = text_item(&s, "a2"), *b = text_item(&s, "b");
    CHECK(title && a1 && a2 && b);
    const MermaidItem *frame = NULL;
    for (u32 i = 0; i < s.item_count && !frame; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_GROUP)
            frame = &s.items[i];
    CHECK(frame != NULL);
    if (frame && a1 && a2 && b && title) {
        CHECK(a1->y > frame->y && a2->y + a2->h < frame->y + frame->h);
        CHECK(b->y > frame->y + frame->h);
        CHECK(title->y >= frame->y && title->y + title->h < a1->y);
    }
    // Refused: a subgraph never closed, an end with no subgraph, a link to an empty one,
    // a subgraph without a name.
    CHECK(!graph(a, "flowchart TB\n  subgraph x\n  a\n", &g));
    CHECK(!graph(a, "flowchart TB\n  a\n  end\n", &g));
    CHECK(!graph(a, "flowchart TB\n  subgraph x\n  end\n  a --> x\n", &g));
    CHECK(!graph(a, "flowchart TB\n  subgraph\n  a\n  end\n", &g));
    CHECK(!graph(a, "flowchart TB\n  subgraph x [open\n  a\n  end\n", &g));
    arena_free(a);
}

TEST(mermaid_flowchart_styles_and_classes) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(graph(a,
                "flowchart LR\n"
                "  A:::hot --> B --> C\n"
                "  classDef hot fill:#f00,color:#fff\n"
                "  classDef cold,frozen stroke:#00f\n"
                "  classDef default stroke-width:2px\n"
                "  class B,C cold\n"
                "  style C fill:#0f0\n"
                "  style C stroke-dasharray:3\n"
                "  style nosuch fill:#000\n"
                "  class nosuch hot\n"
                "  linkStyle 0 stroke:#ff0,stroke-width:3px\n"
                "  linkStyle default color:#123456\n"
                "  click A callback\n",
                &g));
    CHECK(g.nodes[0].style.has_fill && g.nodes[0].style.fill == 0xff0000);
    CHECK(g.nodes[0].style.has_color && g.nodes[0].style.color == 0xffffff);
    CHECK(g.nodes[0].style.has_width && g.nodes[0].style.stroke_w == 2);
    CHECK(!g.nodes[1].style.has_fill && g.nodes[1].style.stroke == 0x0000ff);
    CHECK(g.nodes[2].style.fill == 0x00ff00 && g.nodes[2].style.dashed);
    CHECK(g.edges[0].style.stroke == 0xffff00 && g.edges[0].style.stroke_w == 3);
    CHECK(g.edges[0].style.color == 0x123456 && g.edges[1].style.color == 0x123456);
    CHECK(!g.edges[1].style.has_stroke);
    CHECK(!graph(a, "flowchart LR\n  A --> B\n  linkStyle x stroke:#f00\n", &g));
    CHECK(!graph(a, "flowchart LR\n  A --> B\n  linkStyle 1.5 stroke:#f00\n", &g));
    CHECK(!graph(a, "flowchart LR\n  A:::\n", &g));
    // The colors reach the picture.
    MermaidScene s;
    CHECK(draw(a, "flowchart LR\n  A --> B\n  style A fill:#abcdef,color:#010203\n", &s));
    bool filled = false;
    for (u32 i = 0; i < s.item_count; i++)
        filled |= s.items[i].kind == MERMAID_ITEM_RECT &&
                  s.items[i].fill.tone == MERMAID_TONE_RGB && s.items[i].fill.rgb == 0xabcdef;
    CHECK(filled);
    const MermaidItem *label = text_item(&s, "A");
    CHECK(label && label->fill.tone == MERMAID_TONE_RGB && label->fill.rgb == 0x010203);
    arena_free(a);
}

TEST(mermaid_flowchart_bottom_to_top_and_right_to_left) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(graph(a, "graph BT\n  A --> B\n", &g));
    CHECK(g.reversed && !g.across);
    mermaid_layout(&g, 8, 16, 24);
    CHECK(g.nodes[0].y > g.nodes[1].y);
    // The link still leaves A and reaches B.
    CHECK(fabsf(g.edges[0].py[0] - g.nodes[0].y) < 0.01f);
    CHECK(fabsf(g.edges[0].py[MERMAID_POINTS - 1] - (g.nodes[1].y + g.nodes[1].h)) < 0.01f);
    CHECK(graph(a, "graph RL\n  A --> B\n", &g));
    CHECK(g.reversed && g.across);
    mermaid_layout(&g, 8, 16, 24);
    CHECK(g.nodes[0].x > g.nodes[1].x);
    CHECK(g.nodes[1].x >= 0 && g.nodes[0].x + g.nodes[0].w <= g.width + 0.01f);
    CHECK(graph(a, "graph LR\n  A --> B\n", &g));
    CHECK(!g.reversed);
    arena_free(a);
}

TEST(mermaid_flowchart_statements_and_labels) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // A semicolon in quotes is the label's; outside, it ends a statement.
    CHECK(graph(a, "graph TD;A[\"a;b\"]-->B;B-->C\n", &g));
    CHECK_STR(g.nodes[0].label, S("a;b"));
    CHECK_EQ(g.edge_count, 2);
    CHECK(graph(a, "flowchart-elk TD\n  A[\"`**Bold**`\"] --> B[\"#quot;q#quot;\"]\n", &g));
    CHECK_STR(g.nodes[0].label, S("Bold"));
    CHECK_STR(g.nodes[1].label, S("\"q\""));
    // Two lines of label make a taller node.
    CHECK(graph(a, "graph TD\n  A[one] --> B[one<br>two]\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ((i64)(g.nodes[1].h - g.nodes[0].h), 16);
    CHECK(graph(a, "graph TD\n  accTitle: x\n  accDescr: y\n  direction LR\n  A\n", &g));
    CHECK_EQ(g.node_count, 1);
    arena_free(a);
}

typedef struct LabelBox {
    f32 x0, y0, x1, y1;
} LabelBox;

static bool boxes_overlap(LabelBox a, LabelBox b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

// Labels of links that go both ways between two layers, and of a link back over a layer,
// lie on no node and on no other label, down the page and across it.
TEST(mermaid_flowchart_labels_of_links_lie_on_no_node_and_no_other_label) {
    Arena *a = arena_new(0);
    const char *charts[] = {
        ("flowchart TD\n  Still -->|push| Moving\n  Moving -->|stop| Still\n  Moving --> Crash\n"
         "  Crash -->|retry with a long label| Still\n"),
        "flowchart LR\n  A[Start] -->|go on| B{Check}\n  B -->|yes| C[Done]\n  B -->|no| A\n",
        "flowchart BT\n  A -->|one| B\n  B -->|two| A\n",
        "flowchart RL\n  A -->|one| B\n  B -->|two| A\n",
    };
    for (u32 c = 0; c < ARRAY_LEN(charts); c++) {
        MermaidGraph g;
        CHECK(mermaid_parse(a, str_from_cstr(charts[c]), &g));
        mermaid_layout(&g, 8, 16, 24);
        LabelBox nodes[8], labels[8];
        u32 label_count = 0;
        for (u32 i = 0; i < g.node_count; i++) {
            const MermaidNode *nd = &g.nodes[i];
            nodes[i] = (LabelBox){nd->x, nd->y, nd->x + nd->w, nd->y + nd->h};
        }
        for (u32 e = 0; e < g.edge_count; e++) {
            const MermaidEdge *ed = &g.edges[e];
            if (!ed->label.len) continue;
            CHECK(ed->label_w > 0 && ed->label_h > 0);
            LabelBox box = {ed->label_x - ed->label_w * 0.5f, ed->label_y - ed->label_h * 0.5f,
                            ed->label_x + ed->label_w * 0.5f, ed->label_y + ed->label_h * 0.5f};
            for (u32 i = 0; i < g.node_count; i++) CHECK(!boxes_overlap(box, nodes[i]));
            for (u32 l = 0; l < label_count; l++) CHECK(!boxes_overlap(box, labels[l]));
            // The picture holds the label.
            CHECK(box.x1 <= g.width + 0.01f && box.y1 <= g.height + 0.01f);
            labels[label_count++] = box;
        }
    }
    arena_free(a);
}

// A label that goes beyond the nodes widens the picture, even on the first link; one beside a
// link that goes round starts a quarter of a gap past its line, and the next link that goes
// round passes half a gap beyond that label.
TEST(mermaid_flowchart_labels_beside_links_and_the_size_they_take) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(mermaid_parse(a, S("graph TD\n  A -->|a label much wider than both| B\n"), &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK(g.width > g.nodes[0].x + g.nodes[0].w);
    CHECK(fabsf(g.width - (g.edges[0].label_x + g.edges[0].label_w * 0.5f)) < 0.01f);
    CHECK(mermaid_parse(a, S("graph LR\n  A -->|one<br>two<br>three<br>four| B\n"), &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK(fabsf(g.height - (g.edges[0].label_y + g.edges[0].label_h * 0.5f)) < 0.01f);
    CHECK(g.height > g.nodes[0].y + g.nodes[0].h);
    CHECK(mermaid_parse(a,
                        S("graph TD\n  Still -->|push| Moving\n  Moving -->|stop| Still\n"
                          "  Moving --> Crash\n  Crash -->|retry| Still\n"),
                        &g));
    mermaid_layout(&g, 8, 16, 24);
    const MermaidEdge *stop = &g.edges[1], *retry = &g.edges[3];
    f32 stop_left = stop->label_x - stop->label_w * 0.5f;
    CHECK(fabsf(stop_left - (stop->px[2] + 24 * 0.25f)) < 0.01f);
    CHECK(fabsf(retry->px[2] - (stop_left + stop->label_w + 24 * 0.5f)) < 0.01f);
    CHECK(fabsf(retry->label_x - retry->label_w * 0.5f - (retry->px[2] + 24 * 0.25f)) < 0.01f);
    arena_free(a);
}
