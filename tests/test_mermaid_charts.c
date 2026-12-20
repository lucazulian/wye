#include "test.h"

#include "base/utf8.h"
#include "text/mermaid.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const MermaidMetrics k_metrics = {8, 16, 24};

static bool draw(Arena *a, const char *text, MermaidScene *s) {
    return mermaid_draw(a, str_from_cstr(text), k_metrics, s);
}

// Whether a diagram is refused, in an arena of its own.
static bool refused(const char *text) {
    Arena *a = arena_new(0);
    MermaidScene s;
    bool ok = draw(a, text, &s);
    arena_free(a);
    return !ok;
}

// The first text item that says `text`, or NULL.
static const MermaidItem *text_item(const MermaidScene *s, const char *text) {
    for (u32 i = 0; i < s->item_count; i++)
        if (s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, str_from_cstr(text)))
            return &s->items[i];
    return NULL;
}

static u32 text_count(const MermaidScene *s, const char *text) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++)
        n += s->items[i].kind == MERMAID_ITEM_TEXT && str_eq(s->items[i].text, str_from_cstr(text));
    return n;
}

// The middle of a text's box.
static f32 text_x(const MermaidItem *it) {
    return it->align == MERMAID_CENTER  ? it->x
           : it->align == MERMAID_RIGHT ? it->x - it->w * 0.5f
                                        : it->x + it->w * 0.5f;
}

static f32 text_y(const MermaidItem *it) {
    return it->y + it->h * 0.5f;
}

// The items of a kind whose fill has a tone (and a series, for MERMAID_TONE_SERIES), in order.
static u32 filled(const MermaidScene *s, u8 kind, u8 tone, i32 series, const MermaidItem **out,
                  u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != kind || it->fill.tone != tone) continue;
        if (series >= 0 && it->fill.series != series) continue;
        out[n++] = it;
    }
    return n;
}

// Every item inside the picture, at finite coordinates.
static bool inside(const MermaidScene *s) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (!isfinite(it->x) || !isfinite(it->y) || !isfinite(it->w) || !isfinite(it->h))
            return false;
        if (it->kind == MERMAID_ITEM_RECT &&
            (it->x < -1 || it->y < -1 || it->x + it->w > s->width + 1 ||
             it->y + it->h > s->height + 1))
            return false;
        if (it->kind == MERMAID_ITEM_TEXT) {
            f32 x = it->align == MERMAID_CENTER  ? it->x - it->w * 0.5f
                    : it->align == MERMAID_RIGHT ? it->x - it->w
                                                 : it->x;
            if (x < -1 || x + it->w > s->width + 1 || it->y < -1 || it->y + it->h > s->height + 1)
                return false;
        }
        for (u32 k = 0; k < it->count; k++) {
            MermaidPoint p = s->points[it->first + k];
            f32 slack = it->stroke_w + 1;
            if (!isfinite(p.x) || !isfinite(p.y) || p.x < -slack || p.y < -slack ||
                p.x > s->width + slack || p.y > s->height + slack)
                return false;
        }
    }
    return true;
}

static bool near(f32 a, f32 b, f32 tolerance) {
    return fabsf(a - b) <= tolerance;
}

// The box of an item's points: left, top, right, bottom.
static void bounds(const MermaidScene *s, const MermaidItem *it, f32 out[4]) {
    out[0] = out[1] = 1e9f, out[2] = out[3] = -1e9f;
    for (u32 k = 0; k < it->count; k++) {
        MermaidPoint q = s->points[it->first + k];
        out[0] = fminf(out[0], q.x), out[1] = fminf(out[1], q.y);
        out[2] = fmaxf(out[2], q.x), out[3] = fmaxf(out[3], q.y);
    }
}

// --- pie ------------------------------------------------------------------------------------

TEST(mermaid_pie_draws_slices_percentages_and_a_legend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "pie title Pets adopted\n  \"Dogs\" : 386\n  \"Cats\" : 85\n  \"Rats\" : 15\n",
               &s));
    CHECK_STR(str_from_cstr(s.kind), S("pie"));
    CHECK(text_item(&s, "Pets adopted") && text_item(&s, "Dogs") && text_item(&s, "Cats"));
    // Whole percentages of the total, rounded as toFixed(0) rounds them.
    CHECK(text_item(&s, "79%") && text_item(&s, "17%") && text_item(&s, "3%"));
    // The percentages are on the slices' colors: they take the page's, not the text's.
    CHECK_EQ(text_item(&s, "79%")->fill.tone, MERMAID_TONE_PAGE);
    CHECK_EQ(text_item(&s, "Rats")->fill.tone, MERMAID_TONE_TEXT);
    CHECK(!text_item(&s, "Dogs [386]"));
    // The legend is to the right of the slices.
    const MermaidItem *wedge[1];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, wedge, 1), 1);
    CHECK(text_x(text_item(&s, "Rats")) > text_x(text_item(&s, "79%")) + 16 * 8);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_pie_slices_go_clockwise_from_the_top_in_the_order_written) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "pie\n\"A\" : 1\n\"B\" : 3\n", &s));
    const MermaidItem *first[1], *second[1];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, first, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, second, 1), 1);
    MermaidPoint c = s.points[first[0]->first], p0 = s.points[first[0]->first + 1];
    MermaidPoint p1 = s.points[first[0]->first + first[0]->count - 1];
    // A starts straight up and ends a quarter turn later, at the right.
    CHECK(near(p0.x, c.x, 0.5f) && p0.y < c.y - 50);
    CHECK(near(p1.y, c.y, 0.5f) && p1.x > c.x + 50);
    // B goes on from there, round to the top.
    MermaidPoint q0 = s.points[second[0]->first + 1];
    MermaidPoint q1 = s.points[second[0]->first + second[0]->count - 1];
    CHECK(near(q0.x, p1.x, 0.5f) && near(q0.y, p1.y, 0.5f));
    CHECK(near(q1.x, p0.x, 0.5f) && near(q1.y, p0.y, 0.5f));
    // The percentages sit inside their slices: A's at the upper right, B's at the lower left.
    const MermaidItem *pa = text_item(&s, "25%"), *pb = text_item(&s, "75%");
    CHECK(pa && pb && text_x(pa) > c.x && text_y(pa) < c.y && text_x(pb) < c.x && text_y(pb) > c.y);
    // Three quarters of the way out, half way round their slice.
    f32 r = c.y - p0.y, d = 0.75f * r * sqrtf(0.5f);
    CHECK(pa && near(text_x(pa), c.x + d, 0.5f) && near(text_y(pa), c.y - d, 0.5f));
    CHECK(pb && near(text_x(pb), c.x - d, 0.5f) && near(text_y(pb), c.y + d, 0.5f));
    arena_free(a);
}

TEST(mermaid_pie_show_data_puts_values_in_the_legend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "pie showData title Key elements\n\"Calcium\" : 42.96\n\"Iron\" : 5\n", &s));
    CHECK(text_item(&s, "Key elements"));
    CHECK(text_item(&s, "Calcium [42.96]") && text_item(&s, "Iron [5]"));
    CHECK(draw(a, "pie showData\ntitle Other\n'Single' : 7\n", &s));
    CHECK(text_item(&s, "Other") && text_item(&s, "Single [7]") && text_item(&s, "100%"));
    arena_free(a);
}

TEST(mermaid_pie_leaves_tiny_slices_out_of_the_disc_but_in_the_legend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "pie\n\"Big\" : 1000\n\"Tiny\" : 1\n\"Zero\" : 0\n", &s));
    CHECK(text_item(&s, "Tiny") && text_item(&s, "Zero") && text_item(&s, "100%"));
    CHECK(!text_item(&s, "0%"));
    const MermaidItem *w[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, w, 4), 0);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, w, 4), 1);
    // A slice of 1% is drawn, and the others share the full turn without the tiny ones.
    CHECK(draw(a, "pie\n\"A\" : 99\n\"B\" : 1\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, w, 4), 1);
    CHECK(text_item(&s, "1%") && text_item(&s, "99%"));
    CHECK(draw(a, "pie\n\"Big\" : 100\n\"Tiny\" : 0.5\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, w, 4), 1);
    // Big is the whole disc: no point of it at the centre, where a wedge has its tip.
    f32 x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (u32 k = 0; k < w[0]->count; k++) {
        MermaidPoint q = s.points[w[0]->first + k];
        x0 = fminf(x0, q.x), x1 = fmaxf(x1, q.x), y0 = fminf(y0, q.y), y1 = fmaxf(y1, q.y);
    }
    bool tip = false;
    for (u32 k = 0; k < w[0]->count; k++) {
        MermaidPoint q = s.points[w[0]->first + k];
        tip |= near(q.x, (x0 + x1) * 0.5f, 1) && near(q.y, (y0 + y1) * 0.5f, 1);
    }
    CHECK(!tip && x1 - x0 > 100);
    // Just under 1% is left out.
    CHECK(draw(a, "pie\n\"A\" : 99.005\n\"B\" : 0.995\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, w, 4), 0);
    CHECK(draw(a, "pie\n\"A\" : 0\n\"B\" : 0\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, w, 4), 0);
    CHECK(text_item(&s, "A") && text_item(&s, "B"));
    arena_free(a);
}

// The pie is ringed by a thin circle, as thick as a line is tall divided by 13, at least 1.
TEST(mermaid_pie_is_ringed_by_a_thin_circle) {
    Arena *a = arena_new(0);
    const f32 heights[] = {6, 18, 19.5f, 32}, widths[] = {1, 1, 2, 2};
    for (u32 i = 0; i < ARRAY_LEN(heights); i++) {
        MermaidScene s;
        CHECK(mermaid_draw(a, S("pie\n\"A\" : 1\n"), (MermaidMetrics){8, heights[i], 24}, &s));
        const MermaidItem *ring = NULL;
        for (u32 k = 0; k < s.item_count && !ring; k++)
            if (s.items[k].kind == MERMAID_ITEM_POLYGON &&
                s.items[k].stroke.tone == MERMAID_TONE_DIM)
                ring = &s.items[k];
        CHECK(ring && near(ring->stroke_w, widths[i], 0.01f));
        // Around the disc, its line just outside the slices'.
        const MermaidItem *disc;
        CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, &disc, 1), 1);
        if (!ring) continue;
        f32 rb[4], db[4];
        bounds(&s, ring, rb);
        bounds(&s, disc, db);
        CHECK(near(rb[0] + rb[2], db[0] + db[2], 0.01f) &&
              near(rb[1] + rb[3], db[1] + db[3], 0.01f));
        CHECK(near(rb[2] - rb[0], db[2] - db[0] + 2 * widths[i], 0.01f));
    }
    arena_free(a);
}

TEST(mermaid_pie_keeps_the_first_value_of_a_label_given_twice) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "pie\n\"A\" : 1\n\"A\" : 7\n\"B\" : 1\n", &s));
    CHECK_EQ(text_count(&s, "50%"), 2);
    CHECK_EQ(text_count(&s, "A"), 1);
    CHECK(draw(a, "pie\n\"\" : 1\n\"B\" : 1\n", &s));
    CHECK_EQ(text_count(&s, "50%"), 2);
    arena_free(a);
}

TEST(mermaid_pie_refuses_what_mermaid_refuses) {
    CHECK(refused("pie\n\"A\" : -1\n"));
    CHECK(refused("pie\n\"A\" : abc\n"));
    CHECK(refused("pie\nA : 1\n"));
    CHECK(refused("pie\n\"A\" 1\n"));
    CHECK(refused("pie\n\"A\" : 1e3\n"));
    CHECK(refused("pie\n\"A\" : 01\n"));
    CHECK(refused("pie\n\"A\" : 1.\n"));
    CHECK(refused("pie\n\"A : 1\n"));
    CHECK(refused("pie\n"));
    CHECK(refused("pie sideways\n\"A\" : 1\n"));
    CHECK(refused("pie\n\"A\" : 1\nslice\n"));
    CHECK(!refused("pie\n\"A\" : 0.5\n\"B\" : 10\n"));
    CHECK(!refused("pie\naccTitle: x\naccDescr: y\n\"A\" : 0\n"));
    CHECK(refused("pie\n\"A\" :\n"));
    CHECK(refused("pie\n\":1\n"));
    CHECK(refused("pie\naba : 1\n"));
    CHECK(refused("pie\n\"A\" 12\n"));
    CHECK(refused("pie\n\"A\" : 1.5x\n"));
    CHECK(refused("pie\n\"A\" : .5\n"));
    CHECK(!refused("pie\n\"A\":1\n"));
    CHECK(!refused("pie\n'A' : 1.05\n"));
    CHECK(!refused("pie\n\"A\" : -0\n"));
    CHECK(!refused("pie showData title Pets\n\"A\" : 1\n"));
    CHECK(refused("pie\naccTitle: only\n"));
    // At most 200 slices.
    char text[4096] = "pie\n";
    for (int i = 0; i < 200; i++) snprintf(text + strlen(text), 16, "\"s%d\" : 1\n", i);
    CHECK(!refused(text));
    strcat(text, "\"one more\" : 1\n");
    CHECK(refused(text));
}

// --- packet ---------------------------------------------------------------------------------

TEST(mermaid_packet_lays_fields_in_rows_of_32_bits) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "packet-beta\ntitle TCP\n0-15: \"Source Port\"\n16-31: \"Destination Port\"\n"
               "32-63: \"Sequence Number\"\n",
               &s));
    CHECK_STR(str_from_cstr(s.kind), S("packet"));
    const MermaidItem *src = text_item(&s, "Source Port"), *dst = text_item(&s, "Destination Port");
    const MermaidItem *seq = text_item(&s, "Sequence Number");
    CHECK(src && dst && seq);
    CHECK(near(text_y(src), text_y(dst), 0.1f) && text_y(seq) > text_y(src) + 16);
    CHECK(text_x(dst) > text_x(src));
    const MermaidItem *boxes[8];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_NODE, -1, boxes, 8), 3);
    CHECK(near(boxes[0]->w, boxes[1]->w, 0.1f) && near(boxes[2]->w, 2 * boxes[0]->w + 12, 12));
    CHECK(near(boxes[2]->x, boxes[0]->x, 0.1f));
    // Bit numbers over each field: its first at its left, its last at its right.
    const MermaidItem *b0 = text_item(&s, "0"), *b15 = text_item(&s, "15"),
                      *b63 = text_item(&s, "63");
    CHECK(b0 && b15 && b63 && text_item(&s, "16") && text_item(&s, "31") && text_item(&s, "32"));
    CHECK(b0->align == MERMAID_LEFT && b15->align == MERMAID_RIGHT && b0->y < boxes[0]->y);
    // The title goes under the rows.
    CHECK(text_y(text_item(&s, "TCP")) > text_y(seq));
    CHECK(inside(&s));
    arena_free(a);
}

// Every bit has the same width, a box ends a small gap before the next, and the numbers sit
// just over their box.
TEST(mermaid_packet_gives_every_bit_the_same_width) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "packet-beta\ntitle T\n0-7: \"a\"\n8: \"b\"\n9-31: \"c\"\n32-39: \"d\"\n", &s));
    const MermaidItem *box[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_NODE, -1, box, 4), 4);
    f32 bit = box[2]->x - box[1]->x, gap = bit - box[1]->w;
    CHECK(bit >= 3 * k_metrics.cell_w && gap > 0 && gap < bit * 0.5f);
    CHECK(near(box[1]->x - box[0]->x, 8 * bit, 0.01f) && near(box[0]->w, 8 * bit - gap, 0.01f));
    CHECK(near(box[2]->w, 23 * bit - gap, 0.01f));
    CHECK(near(box[3]->x, box[0]->x, 0.01f) && near(box[3]->w, box[0]->w, 0.01f));
    CHECK(box[0]->h > k_metrics.line_h && box[3]->y > box[0]->y + box[0]->h + k_metrics.line_h);
    for (u32 i = 0; i < 4; i++) CHECK(near(box[i]->y, box[i < 3 ? 0 : 3]->y, 0.01f));
    const MermaidItem *la = text_item(&s, "a");
    CHECK(la && near(text_x(la), box[0]->x + box[0]->w * 0.5f, 0.5f) &&
          near(text_y(la), box[0]->y + box[0]->h * 0.5f, 0.5f));
    const MermaidItem *n0 = text_item(&s, "0"), *n7 = text_item(&s, "7"), *n8 = text_item(&s, "8");
    CHECK(n0 && n7 && n8);
    if (n0 && n7 && n8) {
        CHECK(near(n0->x, box[0]->x, 0.01f) && near(n7->x, box[0]->x + box[0]->w, 0.01f));
        CHECK(near(n8->x, box[1]->x + box[1]->w * 0.5f, 0.01f));
        CHECK(near(n0->y + k_metrics.line_h, box[0]->y, 0.01f) && near(n8->y, n0->y, 0.01f));
    }
    const MermaidItem *t = text_item(&s, "T");
    CHECK(t && near(text_x(t), box[0]->x + 16 * bit, 0.5f) && t->y > box[3]->y + box[3]->h);
    // Boxes are drawn with a line as thick as a line of text is tall divided by 13, at least 1.
    const f32 heights[] = {6, 19.5f}, widths[] = {1, 2};
    for (u32 i = 0; i < 2; i++) {
        CHECK(mermaid_draw(a, S("packet\n0-7: \"a\"\n"), (MermaidMetrics){8, heights[i], 24}, &s));
        CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_NODE, -1, box, 1), 1);
        CHECK(near(box[0]->stroke_w, widths[i], 0.01f));
    }
    arena_free(a);
}

TEST(mermaid_packet_counts_relative_fields_and_single_bits) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "packet\n0-7: \"a\"\n+8: \"b\"\n16: \"Flag\"\n+1: 'c'\n", &s));
    CHECK(text_item(&s, "8") && text_item(&s, "15") && text_item(&s, "16") && text_item(&s, "17"));
    CHECK_EQ(text_item(&s, "16")->align, MERMAID_CENTER);
    CHECK(text_item(&s, "c"));
    arena_free(a);
}

TEST(mermaid_packet_splits_a_field_across_rows) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "packet-beta\n0-15: \"a\"\n16-47: \"Long\"\n", &s));
    CHECK_EQ(text_count(&s, "Long"), 2);
    CHECK(text_item(&s, "31") && text_item(&s, "32") && text_item(&s, "47"));
    const MermaidItem *boxes[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_NODE, -1, boxes, 4), 3);
    CHECK(boxes[2]->y > boxes[1]->y && near(boxes[1]->w, boxes[2]->w, 0.1f));
    arena_free(a);
}

TEST(mermaid_packet_refuses_gaps_overlaps_and_malformed_fields) {
    CHECK(refused("packet-beta\n0-7: \"a\"\n9-10: \"b\"\n"));
    CHECK(refused("packet-beta\n0-7: \"a\"\n7-10: \"b\"\n"));
    CHECK(refused("packet-beta\n1-7: \"a\"\n"));
    CHECK(refused("packet-beta\n5-3: \"a\"\n"));
    CHECK(refused("packet-beta\n+0: \"a\"\n"));
    CHECK(refused("packet-beta\n0-7: \"a\"\n+0: \"b\"\n"));
    // The last bit drawn is 32 * 1024 - 1.
    CHECK(refused("packet-beta\n0-32768: \"a\"\n"));
    CHECK(!refused("packet-beta\n0-32767: \"a\"\n"));
    CHECK(refused("packet-beta\n00-3: \"a\"\n"));
    CHECK(refused("packet-beta\n0-3: a\n"));
    CHECK(refused("packet-beta\n0-3 \"a\"\n"));
    CHECK(refused("packet-beta\n0-3: \"a\"b\"\n"));
    CHECK(refused("packet-beta\n0-99999999: \"a\"\n"));
    CHECK(refused("packet-beta\ntitle only\n"));
    CHECK(!refused("packet-beta\n+3: \"a\"\n"));
    CHECK(refused("packet-beta\n-3: \"a\"\n"));
    CHECK(refused("packet-beta\n0-3: \"a\"\n+x: \"b\"\n"));
    CHECK(refused("packet-beta\n0-3x: \"a\"\n"));
    CHECK(refused("packet-beta\n0-x: \"a\"\n"));
    CHECK(refused("packet-beta\nx-3: \"a\"\n"));
    CHECK(refused("packet-beta extra\n0: \"a\"\n"));
    // At most 512 fields.
    char text[8192] = "packet-beta\n";
    for (int i = 0; i < 512; i++) strcat(text, "+1: \"f\"\n");
    CHECK(!refused(text));
    strcat(text, "+1: \"f\"\n");
    CHECK(refused(text));
    CHECK(refused("packet-beta\n+4294967297: \"a\"\n"));
    CHECK(refused("packet-beta\n0: \"\n"));
    CHECK(refused("packet-beta\n0: \"a'\n"));
    CHECK(!refused("packet-beta\n0: \"\"\n1: 'b'\n"));
}

// --- quadrant -------------------------------------------------------------------------------

static const char *k_quadrant = "quadrantChart\n"
                                "  title Reach and engagement\n"
                                "  x-axis Low Reach --> High Reach\n"
                                "  y-axis Low Engagement --> High Engagement\n"
                                "  quadrant-1 We should expand\n"
                                "  quadrant-2 Need to promote\n"
                                "  quadrant-3 Re-evaluate\n"
                                "  quadrant-4 May be improved\n"
                                "  Campaign A: [0.3, 0.6]\n"
                                "  Campaign B: [0.45, 0.23]\n";

TEST(mermaid_quadrant_places_quadrants_axes_and_points) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_quadrant, &s));
    CHECK_STR(str_from_cstr(s.kind), S("quadrant"));
    const MermaidItem *q1 = text_item(&s, "We should expand"),
                      *q2 = text_item(&s, "Need to promote");
    const MermaidItem *q3 = text_item(&s, "Re-evaluate"), *q4 = text_item(&s, "May be improved");
    CHECK(q1 && q2 && q3 && q4);
    CHECK(text_x(q1) > text_x(q2) && near(text_y(q1), text_y(q2), 0.1f));
    CHECK(text_y(q3) > text_y(q2) && text_x(q4) > text_x(q3) && near(text_x(q4), text_x(q1), 0.1f));
    // With points, a quadrant's text is at its top.
    const MermaidItem *frame[8];
    u32 quads = filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_EDGE, -1, frame, 8);
    CHECK_EQ(quads, 6); // the four quadrants, then the two points
    const MermaidItem *top_right = frame[0];
    CHECK(text_y(q1) < top_right->y + top_right->h * 0.3f);
    // The points, by their coordinates in the square of the quadrants.
    f32 x0 = frame[1]->x, y0 = frame[1]->y, size = frame[1]->w * 2;
    const MermaidItem *ca = text_item(&s, "Campaign A");
    CHECK(ca && near(text_x(ca), x0 + 0.3f * size, 0.5f) && text_y(ca) > y0 + 0.4f * size);
    // The x-axis labels are under the square, centred on its halves; the y-axis ones left of it.
    const MermaidItem *xl = text_item(&s, "Low Reach"), *xh = text_item(&s, "High Reach");
    CHECK(xl && xh && near(text_x(xl), x0 + size * 0.25f, 0.5f) && text_y(xl) > y0 + size);
    CHECK(near(text_x(xh), x0 + size * 0.75f, 0.5f));
    const MermaidItem *yl = text_item(&s, "Low Engagement"), *yh = text_item(&s, "High Engagement");
    CHECK(yl && yh && yl->x <= x0 && yl->align == MERMAID_RIGHT && text_y(yh) < text_y(yl));
    CHECK(near(text_y(yl), y0 + size * 0.75f, 0.5f) && near(text_y(yh), y0 + size * 0.25f, 0.5f));
    CHECK(inside(&s));
    arena_free(a);
}

// The square is framed and cut in four by two thin lines; a point is a circle of 5 pixels at
// its coordinates, its name under it.
TEST(mermaid_quadrant_frames_the_square_and_places_points_by_their_coordinates) {
    Arena *a = arena_new(0);
    MermaidScene s;
    const f32 heights[] = {16, 19.5f}, thin[] = {1, 2};
    for (u32 h = 0; h < 2; h++) {
        CHECK(mermaid_draw(a,
                           S("quadrantChart\n  quadrant-1 X\n  x-axis A\n  P: [0.2, 0.3]\n"
                             "  Q: [0.9, 0.6] radius: 0\n"),
                           (MermaidMetrics){8, heights[h], 24}, &s));
        const MermaidItem *quad[6], *border = NULL, *grid[2];
        CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_EDGE, -1, quad, 6), 5);
        f32 x0 = quad[1]->x, y0 = quad[1]->y, size = quad[1]->w * 2, half = size * 0.5f;
        u32 lines = 0;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_NONE &&
                it->stroke.tone == MERMAID_TONE_EDGE)
                border = it;
            if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_GRID && lines < 2)
                grid[lines++] = it;
        }
        CHECK(border && near(border->x, x0, 0.01f) && near(border->y, y0, 0.01f) &&
              near(border->w, size, 0.01f) && near(border->h, size, 0.01f) &&
              near(border->stroke_w, 2 * thin[h], 0.01f));
        CHECK_EQ(lines, 2);
        for (u32 i = 0; i < lines; i++) {
            MermaidPoint p0 = s.points[grid[i]->first], p1 = s.points[grid[i]->first + 1];
            bool vertical = near(p0.x, x0 + half, 0.01f) && near(p1.x, x0 + half, 0.01f) &&
                            near(p0.y, y0, 0.01f) && near(p1.y, y0 + size, 0.01f);
            bool horizontal = near(p0.y, y0 + half, 0.01f) && near(p1.y, y0 + half, 0.01f) &&
                              near(p0.x, x0, 0.01f) && near(p1.x, x0 + size, 0.01f);
            CHECK(grid[i]->stroke_w == thin[h] && (i == 0 ? vertical : horizontal));
        }
        // Only P has a circle: Q's radius is 0.
        const MermaidItem *dot = quad[4];
        f32 r = h == 0 ? 5 : 6;
        CHECK(near(dot->w, 2 * r, 0.01f) && near(dot->radius, r, 0.01f));
        CHECK(near(dot->x + r, x0 + 0.2f * size, 0.01f) &&
              near(dot->y + r, y0 + 0.7f * size, 0.01f));
        const MermaidItem *pn = text_item(&s, "P"), *qn = text_item(&s, "Q");
        CHECK(pn && near(text_x(pn), x0 + 0.2f * size, 0.5f) && pn->y > dot->y + dot->h);
        CHECK(pn && pn->y < dot->y + dot->h + heights[h]);
        CHECK(qn && near(text_x(qn), x0 + 0.9f * size, 0.5f) && qn->y > y0 + 0.4f * size);
        CHECK(qn && qn->y < y0 + 0.4f * size + heights[h]);
        // A lone x label starts at the left of the square, under it as there are points; a
        // quadrant's text is half a line under the top of its quadrant.
        const MermaidItem *xa = text_item(&s, "A"), *qx = text_item(&s, "X");
        CHECK(xa && near(xa->x, x0, 0.01f) && xa->align == MERMAID_LEFT && xa->y > y0 + size);
        CHECK(qx && near(qx->y, quad[0]->y + roundf(heights[h] * 0.5f), 0.01f));
    }
    // Without points the lone x label is over the square.
    CHECK(draw(a, "quadrantChart\n  x-axis A\n", &s));
    const MermaidItem *quad[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_EDGE, -1, quad, 4), 4);
    const MermaidItem *xa = text_item(&s, "A");
    CHECK(xa && near(xa->x, quad[1]->x, 0.01f) && xa->y + xa->h <= quad[1]->y);
    arena_free(a);
}

TEST(mermaid_quadrant_reads_point_styles_and_classes) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "quadrantChart\n"
               "  Point A: [0.9, 0.0] radius: 12, color: #ff3300, stroke-color: #10f0f0, "
               "stroke-width: 5px\n"
               "  Point B:::cls: [0.5, 0.5]\n"
               "  Point C:::cls: [0.1, 1] radius: 3\n"
               "  classDef cls color: #109060, radius : 10\n",
               &s));
    const MermaidItem *rgb[4];
    u32 n = filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_RGB, -1, rgb, 4);
    CHECK_EQ(n, 3);
    // Drawn last written first, so that the first is on top.
    CHECK_EQ(rgb[0]->fill.rgb, 0x109060);
    CHECK(near(rgb[0]->radius, 3, 0.01f));
    CHECK(near(rgb[1]->radius, 10, 0.01f) && rgb[1]->fill.rgb == 0x109060);
    CHECK(near(rgb[2]->radius, 12, 0.01f) && rgb[2]->fill.rgb == 0xff3300);
    CHECK(rgb[2]->stroke.rgb == 0x10f0f0 && near(rgb[2]->stroke_w, 5, 0.01f));
    CHECK(draw(a, "quadrantChart\n  P: [0.5, 0.5] color: #abc\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_RGB, -1, rgb, 4), 1);
    CHECK_EQ(rgb[0]->fill.rgb, 0xaabbcc);
    CHECK(draw(a, "quadrantChart\n  P: [0.5, 0.5] color: fff, stroke-color: #ABCDEF\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_RGB, -1, rgb, 4), 1);
    CHECK_EQ(rgb[0]->fill.rgb, 0xffffff);
    CHECK_EQ(rgb[0]->stroke.rgb, 0xabcdef);
    // A class gives a point the strokes it does not have.
    CHECK(draw(a,
               "quadrantChart\n"
               "  D:::k: [0.2, 0.2] stroke-color: #111111, stroke-width: 2px\n"
               "  E:::k: [0.8, 0.8]\n"
               "  classDef k color: #222222, stroke-color: #333333, stroke-width: 4px\n",
               &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_RGB, -1, rgb, 4), 2);
    CHECK(rgb[0]->stroke.rgb == 0x333333 && near(rgb[0]->stroke_w, 4, 0.01f));
    CHECK(rgb[1]->stroke.rgb == 0x111111 && near(rgb[1]->stroke_w, 2, 0.01f));
    // A radius and a width are taken up to 200 and 50 pixels, of four digits at most.
    CHECK(draw(a, "quadrantChart\n  P: [0.5, 0.5] radius: 1000, stroke-width: 9999px\n", &s));
    const MermaidItem *edge[8];
    u32 count = filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_EDGE, -1, edge, 8);
    CHECK(count > 0 && near(edge[count - 1]->radius, 200, 0.01f) &&
          near(edge[count - 1]->stroke_w, 50, 0.01f));
    CHECK(refused("quadrantChart\n  P: [0.5, 0.5] radius: 10000\n"));
    CHECK(refused("quadrantChart\n  P: [0.5, 0.5] stroke-width: 10000px\n"));
    arena_free(a);
}

TEST(mermaid_quadrant_without_points_centres_texts_and_puts_the_x_axis_on_top) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "quadrantChart\n  x-axis Urgent -->\n  y-axis Important\n  quadrant-1 Do\n"
               "  quadrant-3 Drop\n",
               &s));
    const MermaidItem *quads[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_EDGE, -1, quads, 4), 4);
    const MermaidItem *d = text_item(&s, "Do");
    CHECK(d && near(text_y(d), quads[0]->y + quads[0]->h * 0.5f, 0.5f));
    const MermaidItem *x = text_item(&s, "Urgent \xe2\x9f\xb6");
    CHECK(x && x->y < quads[0]->y && x->align == MERMAID_LEFT);
    const MermaidItem *y = text_item(&s, "Important");
    CHECK(y && text_y(y) > quads[2]->y + quads[2]->h * 0.5f);
    arena_free(a);
}

TEST(mermaid_quadrant_refuses_bad_points_and_styles) {
    CHECK(refused("quadrantChart\n  A: [1.2, 0.5]\n"));
    CHECK(refused("quadrantChart\n  A: [0.5]\n"));
    CHECK(refused("quadrantChart\n  A: [.5, 0.5]\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] size: 3\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] radius: 2.5\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] color: red\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] stroke-width: 5\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] stroke-width: px\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] radius: \n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] color: #\n"));
    CHECK(refused("quadrantChart\n  A: [0.5, 0.5] stroke-color: #12345\n"));
    CHECK(refused("quadrantChart\n  [0.5, 0.5]\n"));
    CHECK(refused("quadrantChart\n  quadrant-5 nope\n"));
    CHECK(refused("quadrantChart\n  classDef\n"));
    CHECK(refused("quadrantChart\n  A::: : [0.5, 0.5]\n"));
    CHECK(refused("quadrantChart\n  x-axis\n"));
    CHECK(refused("quadrantChart sideways\n"));
    CHECK(!refused("quadrantChart\n  title Empty\n"));
    CHECK(!refused("quadrantChart\n  \"Quoted, name\": [0, 1]\n"));
}

// --- radar ----------------------------------------------------------------------------------

TEST(mermaid_radar_draws_axes_curves_and_a_legend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "radar-beta\n  title Grades\n  axis m[\"Math\"], s[\"Science\"], e[\"English\"]\n"
               "  axis h[\"History\"]\n  curve a[\"Alice\"]{85, 90, 80, 70}\n"
               "  curve b[\"Bob\"]{h: 80, e: 85, s: 75, m: 70}\n  max 100\n",
               &s));
    CHECK_STR(str_from_cstr(s.kind), S("radar"));
    const MermaidItem *math = text_item(&s, "Math"), *sci = text_item(&s, "Science");
    const MermaidItem *eng = text_item(&s, "English"), *his = text_item(&s, "History");
    CHECK(math && sci && eng && his && text_item(&s, "Grades"));
    // The first axis points up, the others go clockwise.
    CHECK(text_y(math) < text_y(sci) && text_x(sci) > text_x(math) && text_y(eng) > text_y(sci));
    CHECK(text_x(his) < text_x(math) && sci->align == MERMAID_LEFT && his->align == MERMAID_RIGHT);
    CHECK(text_item(&s, "Alice") && text_item(&s, "Bob"));
    // Each curve is a translucent fill and an outline in its series color.
    const MermaidItem *fill[2];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, fill, 2), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, fill, 2), 1);
    // The legend is at the top right.
    CHECK(text_x(text_item(&s, "Alice")) > text_x(math) &&
          text_y(text_item(&s, "Alice")) < text_y(sci));
    CHECK(inside(&s));
    arena_free(a);
}

// The farthest point of a curve's fill from its middle (the fill's first point).
static f32 reach(const MermaidScene *s, const MermaidItem *fill) {
    MermaidPoint c = s->points[fill->first];
    f32 far = 0;
    for (u32 k = 1; k < fill->count; k++) {
        MermaidPoint p = s->points[fill->first + k];
        far = MAX(far, hypotf(p.x - c.x, p.y - c.y));
    }
    return far;
}

TEST(mermaid_radar_scales_between_min_and_max_and_clips) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(
        draw(a,
             "radar-beta\naxis a, b, c\ncurve x{10, 10, 10}\ncurve y{5, 5, 5}\ncurve z{50, 0, 0}\n"
             "max 10\ngraticule polygon\n",
             &s));
    const MermaidItem *x[1], *y[1], *z[1];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, x, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, y, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 2, z, 1), 1);
    CHECK(near(reach(&s, y[0]) * 2, reach(&s, x[0]), 0.5f));
    CHECK(near(reach(&s, z[0]), reach(&s, x[0]), 0.5f));
    // With a minimum, values are measured from it.
    CHECK(draw(a,
               "radar-beta\naxis a, b, c\ncurve x{10, 10, 10}\ncurve y{6, 6, 6}\nmax 10, min 2\n"
               "graticule polygon\n",
               &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, x, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, y, 1), 1);
    CHECK(near(reach(&s, y[0]) * 2, reach(&s, x[0]), 0.5f));
    // Without max, the largest value is the edge.
    CHECK(draw(a,
               "radar-beta\naxis a, b, c\ncurve x{4, 2, 2}\ncurve y{2, 2, 2}\ngraticule polygon\n",
               &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, x, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, y, 1), 1);
    CHECK(near(reach(&s, y[0]) * 2, reach(&s, x[0]), 0.5f));
    arena_free(a);
}

TEST(mermaid_radar_named_values_go_to_their_axes) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "radar-beta\naxis a, b, c\ncurve p{1, 2, 3}\ncurve q{c: 3, a: 1, b: 2}\nmax 4\n",
               &s));
    const MermaidItem *p[1], *q[1];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, p, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 1, q, 1), 1);
    CHECK_EQ(p[0]->count, q[0]->count);
    bool same = p[0]->count == q[0]->count;
    for (u32 i = 0; same && i < p[0]->count; i++) {
        MermaidPoint u = s.points[p[0]->first + i], v = s.points[q[0]->first + i];
        same = near(u.x, v.x, 0.01f) && near(u.y, v.y, 0.01f);
    }
    CHECK(same);
    arena_free(a);
}

// With circles, a curve goes round through its points in cubic pieces of tension 0.17, as
// Mermaid's closed round curve does: halfway between two axes of a square it is at 0.6275 of the
// radius across and up.
TEST(mermaid_radar_rounds_curves_through_their_points) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "radar-beta\naxis a, b, c, d\ncurve x{1, 1, 1, 1}\nmax 1\n", &s));
    const MermaidItem *fill[1], *line = NULL;
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, fill, 1), 1);
    for (u32 i = 0; i < s.item_count && !line; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].stroke.tone == MERMAID_TONE_SERIES)
            line = &s.items[i];
    CHECK(line && line->count == 4 * 12 + 1);
    if (line && line->count == 4 * 12 + 1) {
        MermaidPoint c = s.points[fill[0]->first];
        f32 r = reach(&s, fill[0]);
        MermaidPoint top = s.points[line->first], half = s.points[line->first + 6];
        MermaidPoint right = s.points[line->first + 12], last = s.points[line->first + 48];
        CHECK(near(top.x, c.x, 0.01f) && near(top.y, c.y - r, 0.01f));
        CHECK(near(half.x - c.x, 0.6275f * r, 0.5f) && near(c.y - half.y, 0.6275f * r, 0.5f));
        CHECK(near(right.x, c.x + r, 0.01f) && near(right.y, c.y, 0.01f));
        CHECK(near(last.x, top.x, 0.01f) && near(last.y, top.y, 0.01f));
    }
    // Uneven: each piece's handles go along the line from the point before to the point after,
    // 0.17 of its length, so the middle of a piece is (p1 + 3 c1 + 3 c2 + p2) / 8.
    CHECK(draw(a, "radar-beta\naxis a, b, c, d, e\ncurve x{1, 5, 2, 4, 3}\nmax 5\n", &s));
    line = NULL;
    for (u32 i = 0; i < s.item_count && !line; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].stroke.tone == MERMAID_TONE_SERIES)
            line = &s.items[i];
    CHECK(line && line->count == 5 * 12 + 1);
    for (u32 k = 0; line && line->count == 5 * 12 + 1 && k < 5; k++) {
        const MermaidPoint *v = s.points + line->first;
        MermaidPoint p0 = v[(k + 4) % 5 * 12], p1 = v[k * 12], p2 = v[(k + 1) % 5 * 12],
                     p3 = v[(k + 2) % 5 * 12], mid = v[k * 12 + 6];
        f32 x = (p1.x + 3 * (p1.x + (p2.x - p0.x) * 0.17f) + 3 * (p2.x - (p3.x - p1.x) * 0.17f) +
                 p2.x) /
                8;
        f32 y = (p1.y + 3 * (p1.y + (p2.y - p0.y) * 0.17f) + 3 * (p2.y - (p3.y - p1.y) * 0.17f) +
                 p2.y) /
                8;
        CHECK(near(mid.x, x, 0.01f) && near(mid.y, y, 0.01f));
    }
    // A value of max reaches the outer ring; with a minimum, it still does.
    const char *sources[] = {
        "radar-beta\naxis a, b, c, d\ncurve x{10, 10, 10, 10}\nmax 10\n",
        "radar-beta\naxis a, b, c, d\ncurve x{10, 10, 10, 10}\nmax 10, min 4\n"};
    for (u32 k = 0; k < 2; k++) {
        CHECK(draw(a, sources[k], &s));
        CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, fill, 1), 1);
        const MermaidItem *rings[8];
        u32 n = filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_GROUP, -1, rings, 8);
        f32 outer = 0;
        for (u32 i = 0; i < n; i++) {
            f32 x0 = 1e9f, x1 = -1e9f;
            for (u32 q = 0; q < rings[i]->count; q++) {
                x0 = fminf(x0, s.points[rings[i]->first + q].x);
                x1 = fmaxf(x1, s.points[rings[i]->first + q].x);
            }
            outer = fmaxf(outer, (x1 - x0) * 0.5f);
        }
        CHECK(n > 0 && near(reach(&s, fill[0]), outer, 0.5f));
    }
    arena_free(a);
}

// Axes are spokes from the middle to the outer ring, the first straight up; the rings' corners
// are on them; a name is just beyond its spoke, on the side it points to.
TEST(mermaid_radar_puts_spokes_rings_and_names_on_the_axes) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "radar-beta\naxis t, r, b, l\ncurve x{2, 2, 2, 2}\nmax 2\n"
               "graticule polygon, ticks 2, showLegend false\n",
               &s));
    const MermaidItem *fill[1], *rings[2], *spoke[4], *outline = NULL;
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, fill, 1), 1);
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_GROUP, -1, rings, 2), 2);
    u32 spokes = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_DIM && spokes < 4)
            spoke[spokes++] = it;
        if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_SERIES) outline = it;
    }
    CHECK_EQ(spokes, 4);
    CHECK(outline && near(outline->stroke_w, 2, 0.01f));
    MermaidPoint c = s.points[fill[0]->first];
    f32 radius = reach(&s, fill[0]);
    const f32 dx[4] = {0, 1, 0, -1}, dy[4] = {-1, 0, 1, 0};
    for (u32 i = 0; i < 4 && spokes == 4; i++) {
        MermaidPoint p0 = s.points[spoke[i]->first], p1 = s.points[spoke[i]->first + 1];
        CHECK(near(p0.x, c.x, 0.01f) && near(p0.y, c.y, 0.01f));
        CHECK(near(p1.x, c.x + dx[i] * radius, 0.01f) && near(p1.y, c.y + dy[i] * radius, 0.01f));
        for (u32 k = 0; k < 2; k++) {
            MermaidPoint q = s.points[rings[k]->first + i];
            f32 d = radius / (f32)(k + 1);
            CHECK(near(q.x, c.x + dx[i] * d, 0.01f) && near(q.y, c.y + dy[i] * d, 0.01f));
        }
    }
    f32 d = radius * 1.05f + k_metrics.cell_w * 0.5f;
    const MermaidItem *t = text_item(&s, "t"), *r = text_item(&s, "r"), *b = text_item(&s, "b"),
                      *l = text_item(&s, "l");
    CHECK(t && t->align == MERMAID_CENTER && near(t->x, c.x, 0.01f) &&
          near(t->y + t->h, c.y - d, 0.01f));
    CHECK(r && r->align == MERMAID_LEFT && near(r->x, c.x + d, 0.01f) &&
          near(text_y(r), c.y, 0.01f));
    CHECK(b && b->align == MERMAID_CENTER && near(b->y, c.y + d, 0.01f));
    CHECK(l && l->align == MERMAID_RIGHT && near(l->x, c.x - d, 0.01f));
    arena_free(a);
}

TEST(mermaid_radar_options_change_the_graticule_and_the_legend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Circles: one ring per tick, each an ellipse of 64 points.
    CHECK(draw(a, "radar-beta\naxis a, b, c\ncurve x[\"Ex\"]{1, 2, 3}\nticks 3\nshowLegend false\n",
               &s));
    CHECK(!text_item(&s, "Ex"));
    const MermaidItem *rings[40];
    u32 n = filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_GROUP, -1, rings, 40);
    CHECK_EQ(n, 3);
    CHECK_EQ(rings[0]->count, 64);
    // Polygons: one per tick, as many corners as axes.
    CHECK(draw(a, "radar-beta\naxis a, b, c, d\ncurve x{1, 2, 3, 4}\nticks 2, graticule polygon\n",
               &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_GROUP, -1, rings, 40), 2);
    CHECK_EQ(rings[0]->count, 4);
    CHECK(text_item(&s, "x"));
    // More than 32 ticks are taken as 32.
    CHECK(draw(a, "radar-beta\naxis a, b, c\nticks 100\n", &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_GROUP, -1, rings, 40), 32);
    // The last of each option wins.
    CHECK(draw(a,
               "radar-beta\naxis a, b, c\ncurve x[\"Ex\"]{1, 2, 3}\nshowLegend false, showLegend "
               "true, graticule polygon, graticule circle, ticks 2\n",
               &s));
    CHECK(text_item(&s, "Ex"));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_GROUP, -1, rings, 40), 2);
    CHECK_EQ(rings[0]->count, 64);
    CHECK(refused("radar-beta\naxis a, b\nmax x\n"));
    CHECK(refused("radar-beta\naxis a, b\nmin\n"));
    CHECK(refused("radar-beta\naxis a, b\nticks 3 4\n"));
    arena_free(a);
}

TEST(mermaid_radar_reads_curves_over_several_lines) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "radar-beta:\naxis a, b, c\ncurve one{\n  1,\n  2,\n  3\n}, two{a: 3, b 2, c: 1}\n",
               &s));
    CHECK(text_item(&s, "one") && text_item(&s, "two"));
    // A curve without one value per axis is not drawn, as in Mermaid, but keeps its legend.
    CHECK(draw(a, "radar-beta\naxis a, b, c\ncurve short{1, 2}\n", &s));
    const MermaidItem *fill[1];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_SERIES, 0, fill, 1), 0);
    CHECK(text_item(&s, "short"));
    arena_free(a);
}

TEST(mermaid_radar_refuses_what_it_does_not_understand) {
    CHECK(refused("radar-beta\ncurve x{1, 2}\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{1,\n2\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{a: 1}\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{-1, 2}\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{1, 2\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x[Unquoted]{1, 2}\n"));
    CHECK(refused("radar-beta\naxis a, b\nshowLegend maybe\n"));
    CHECK(refused("radar-beta\naxis a, b\ngraticule square\n"));
    CHECK(refused("radar-beta\naxis a, b\nscale 3\n"));
    CHECK(refused("radar-beta\naxis a,\n"));
    CHECK(refused("radar-beta\naxis -a\n"));
    CHECK(refused("radar-beta extra\naxis a\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{.5, 2}\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve {1, 2}\n"));
    CHECK(refused("radar-beta\naxis a\ncurve x{a: 1, 2}\n"));
    // At most 64 axes, each curve with a value for each.
    char text[2048] = "radar-beta\naxis a0", values[512] = "1";
    for (int i = 1; i < 64; i++) {
        snprintf(text + strlen(text), 16, ", a%d", i);
        strcat(values, ", 1");
    }
    snprintf(text + strlen(text), 600, "\ncurve x{%s}\ncurve y{%s}\n", values, values);
    CHECK(!refused(text));
    char *curves = strstr(text, "\ncurve");
    memmove(curves + 5, curves, strlen(curves) + 1);
    memcpy(curves, ", a64", 5);
    CHECK(refused(text));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{1, 2}, {1, 2}\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{1., 2}\n"));
    CHECK(refused("radar-beta\naxis a, b\ncurve x{1.2.3, 2}\n"));
    CHECK(refused("radar-beta\naxis a[\"A, b\n"));
    CHECK(refused("radar-beta\naxis a[\"A\", b\n"));
    CHECK(!refused("radar-beta\naxis a-b, c_d\ncurve x{1.5, 2}\nmax 3.5\n"));
}

// --- xychart --------------------------------------------------------------------------------

TEST(mermaid_xychart_draws_bars_in_proportion_and_categories_under_them) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "xychart-beta\n  title \"Sales Revenue\"\n  x-axis [jan, feb, \"mar ch\"]\n"
               "  y-axis \"Revenue (in $)\"\n  bar [10, 20, 40]\n",
               &s));
    CHECK_STR(str_from_cstr(s.kind), S("xychart"));
    CHECK(text_item(&s, "Sales Revenue") && text_item(&s, "Revenue (in $)"));
    CHECK(text_item(&s, "mar ch") && text_item(&s, "jan"));
    const MermaidItem *bar[8];
    u32 n = filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, bar, 8);
    CHECK_EQ(n, 3);
    CHECK(near(bar[1]->h, 2 * bar[0]->h, 0.6f) && near(bar[2]->h, 4 * bar[0]->h, 1.2f));
    // They stand on one line, 0, and are centred over their categories.
    CHECK(near(bar[0]->y + bar[0]->h, bar[2]->y + bar[2]->h, 0.5f));
    CHECK(near(text_x(text_item(&s, "feb")), bar[1]->x + bar[1]->w * 0.5f, 0.5f));
    CHECK(text_y(text_item(&s, "jan")) > bar[0]->y + bar[0]->h);
    // The value axis has round ticks.
    CHECK(text_item(&s, "0") && text_item(&s, "20") && text_item(&s, "40"));
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_xychart_lines_series_and_a_legend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(
        a,
        "xychart-beta\nx-axis [a, b, c, d]\nbar \"Plan\" [4, 3, 2, 1]\nbar \"Done\" [1, 2, 3, 4]\n"
        "line \"Trend\" [1, 2, 3, 5]\n",
        &s));
    CHECK(text_item(&s, "Plan") && text_item(&s, "Done") && text_item(&s, "Trend"));
    const MermaidItem *plan[8], *done[8];
    // Bars of two series stand side by side; each series has its color, and a legend square.
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, plan, 8), 5);
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 1, done, 8), 5);
    CHECK(near(plan[0]->x + plan[0]->w, done[0]->x, 0.5f));
    const MermaidItem *line = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].stroke.tone == MERMAID_TONE_SERIES &&
            s.items[i].count == 4)
            line = &s.items[i];
    CHECK(line != NULL);
    if (line) {
        MermaidPoint p0 = s.points[line->first], p3 = s.points[line->first + 3];
        CHECK(p3.y < p0.y && p3.x > p0.x);
    }
    // The legend is to the right of the plot.
    CHECK(text_item(&s, "Plan")->x > done[3]->x + done[3]->w);
    arena_free(a);
}

// One grid line across the plot and one tick mark at each value tick, its number left of the
// mark; bars from 0 to their value, a line through the values at the middles of the places.
TEST(mermaid_xychart_puts_values_on_the_grid) {
    Arena *a = arena_new(0);
    MermaidScene s;
    for (u32 horizontal = 0; horizontal < 2; horizontal++) {
        CHECK(draw(a,
                   horizontal ? "xychart-beta horizontal\nx-axis [a, b, c]\ny-axis 0 --> 10\n"
                                "bar [2, 4, 6]\nline [1, 5, 9]\n"
                              : "xychart-beta\nx-axis [a, b, c]\ny-axis 0 --> 10\n"
                                "bar [2, 4, 6]\nline [1, 5, 9]\n",
                   &s));
        // Ticks every 2: 0, 2, ..., 10.
        const MermaidItem *grid[8], *marks[16], *line = NULL;
        u32 grids = 0, dims = 0;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE) continue;
            if (it->stroke.tone == MERMAID_TONE_GRID && grids < 8) grid[grids++] = it;
            if (it->stroke.tone == MERMAID_TONE_DIM && dims < 16) marks[dims++] = it;
            if (it->stroke.tone == MERMAID_TONE_SERIES) line = it;
        }
        CHECK_EQ(grids, 6);
        CHECK_EQ(dims, 8); // six marks, then the two axes
        if (grids != 6 || dims != 8 || !line) {
            CHECK(line != NULL);
            continue;
        }
        // The value of a tick at its grid line: positions along the value axis.
        f32 at[6];
        for (u32 i = 0; i < 6; i++) {
            MermaidPoint g0 = s.points[grid[i]->first], g1 = s.points[grid[i]->first + 1];
            MermaidPoint m0 = s.points[marks[i]->first], m1 = s.points[marks[i]->first + 1];
            at[i] = horizontal ? g0.x : g0.y;
            CHECK(horizontal ? near(g1.x, g0.x, 0.01f) && g1.y > g0.y
                             : near(g1.y, g0.y, 0.01f) && g1.x > g0.x);
            // The mark ends where the grid line starts, half a cell long.
            CHECK(near(m1.x, g0.x, 0.01f) && near(m1.y, g0.y, 0.01f));
            CHECK(near(fabsf(m1.x - m0.x) + fabsf(m1.y - m0.y), k_metrics.cell_w * 0.5f, 0.01f));
            char number[8];
            snprintf(number, sizeof number, "%u", 2 * i);
            const MermaidItem *t = text_item(&s, number);
            CHECK(t != NULL);
            if (!t) continue;
            if (horizontal)
                CHECK(t->align == MERMAID_CENTER && near(t->x, at[i], 0.01f) && t->y + t->h < g0.y);
            else
                CHECK(t->align == MERMAID_RIGHT && near(text_y(t), at[i], 0.01f) && t->x < m0.x);
        }
        f32 unit = (at[5] - at[0]) / 10; // per 1 of value, negative upward
        const MermaidItem *bar[8];
        CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, bar, 8), 3);
        CHECK_EQ(line->count, 3);
        for (u32 k = 0; k < 3; k++) {
            f32 from = horizontal ? bar[k]->x : bar[k]->y + bar[k]->h;
            f32 size = horizontal ? bar[k]->w : bar[k]->h;
            CHECK(near(from, at[0], 0.01f) && near(size, fabsf(unit) * 2 * (f32)(k + 1), 0.01f));
            MermaidPoint p = s.points[line->first + k];
            f32 middle = horizontal ? bar[k]->y + bar[k]->h * 0.5f : bar[k]->x + bar[k]->w * 0.5f;
            f32 value = at[0] + unit * (f32)(1 + 4 * k);
            CHECK(horizontal ? near(p.y, middle, 0.01f) && near(p.x, value, 0.01f)
                             : near(p.x, middle, 0.01f) && near(p.y, value, 0.01f));
        }
    }
    // A line of one value is a dot, twice as wide as the line would be thick.
    CHECK(draw(a, "xychart-beta\nx-axis [a]\nline [5]\n", &s));
    const MermaidItem *dot[2];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, dot, 2), 1);
    CHECK(near(dot[0]->w, 4, 0.01f) && near(dot[0]->radius, 2, 0.01f));
    arena_free(a);
}

TEST(mermaid_xychart_horizontal_puts_categories_down_the_left) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "xychart-beta horizontal\nx-axis [one, two]\nbar [5, 10]\n", &s));
    const MermaidItem *bars[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, bars, 4), 2);
    CHECK(near(bars[1]->w, 2 * bars[0]->w, 0.6f) && bars[1]->y > bars[0]->y);
    CHECK(near(bars[0]->x, bars[1]->x, 0.1f));
    const MermaidItem *one = text_item(&s, "one");
    CHECK(one && one->align == MERMAID_RIGHT && one->x <= bars[0]->x);
    arena_free(a);
}

TEST(mermaid_xychart_negative_values_hang_below_zero) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "xychart\nx-axis [a, b]\nbar [-5, 10]\n", &s));
    const MermaidItem *bars[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, bars, 4), 2);
    CHECK(near(bars[0]->y, bars[1]->y + bars[1]->h, 0.5f));
    CHECK(near(bars[1]->h, 2 * bars[0]->h, 0.6f));
    CHECK(text_item(&s, "-5") || text_item(&s, "-4"));
    arena_free(a);
}

TEST(mermaid_xychart_ranges_and_dropped_values) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // A given range: the bars rise from its bottom, values over it are clipped to its top.
    CHECK(draw(a,
               "xychart-beta\nx-axis \"Month\" [a, b]\ny-axis \"Rev\" 4000 --> 11000\nbar [7500, "
               "12000, 99]\n",
               &s));
    const MermaidItem *bars[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, bars, 4), 2);
    CHECK(near(bars[1]->h, 2 * bars[0]->h, 0.6f));
    CHECK(text_item(&s, "4000") && text_item(&s, "11000") && text_item(&s, "Month"));
    // Without an x-axis the values go from 1 to their count; a numeric range spreads them.
    CHECK(draw(a, "xychart-beta\nline [1, 4, 2]\n", &s));
    CHECK(text_item(&s, "1") && text_item(&s, "3"));
    CHECK(draw(a, "xychart-beta\nx-axis Years 2000 --> 2020\nline [1, 4, 2]\n", &s));
    CHECK(text_item(&s, "Years") && text_item(&s, "2000") && text_item(&s, "2020"));
    CHECK(draw(a, "xychart-beta\nX-AXIS [a]\nBAR [1]; \n", &s));
    arena_free(a);
}

TEST(mermaid_xychart_refuses_what_it_does_not_understand) {
    CHECK(refused("xychart-beta\nx-axis [a, b]\n"));
    CHECK(refused("xychart-beta\nbar [1, x]\n"));
    CHECK(refused("xychart-beta\nbar [1, 2,]\n"));
    CHECK(refused("xychart-beta\nbar 1, 2\n"));
    CHECK(refused("xychart-beta\nbar [1]\nbar 1, 2\n"));
    CHECK(refused("xychart-beta\nbar [1]\npoints [1]\n"));
    CHECK(refused("xychart-beta\nbar []\n"));
    CHECK(refused("xychart-beta\nx-axis [a, , b]\nbar [1]\n"));
    CHECK(refused("xychart-beta\ny-axis [a]\nbar [1]\n"));
    CHECK(refused("xychart-beta\nx-axis a --> b\nbar [1]\n"));
    CHECK(refused("xychart-beta\npie [1]\n"));
    CHECK(refused("xychart-beta diagonal\nbar [1]\n"));
    CHECK(!refused("xychart-beta vertical\nbar [1 \"one\", 2]\n"));
    CHECK(refused("xychart-beta horizontally\nbar [1]\n"));
    CHECK(refused("xychart-beta\nbar [\n"));
    CHECK(refused("xychart-beta\nbar [1]\nbar []\n"));
    CHECK(!refused("xychart-beta\naccTitle: Sales\naccDescr: by month\nbar [1]\n"));
    CHECK(refused("xychart-beta\nbar ]\n"));
    CHECK(refused("xychart-beta\nbar [1 \"]\n"));
    CHECK(!refused("xychart-beta\nbar [1 \"\", 2]\n"));
    // At most 500 categories and 500 values.
    char many[4096] = "xychart-beta\nx-axis [c0";
    for (int i = 1; i <= 500; i++) snprintf(many + strlen(many), 16, ", c%d", i);
    strcat(many, "]\nbar [1]\n");
    CHECK(refused(many));
    char values[4096] = "xychart-beta\nbar [1";
    for (int i = 1; i <= 500; i++) strcat(values, ", 1");
    strcat(values, "]\n");
    CHECK(refused(values));
    CHECK(!refused("xychart-beta\nx-axis[a, b]\nbar[1, 2]\nline\"L\"[1, 2]\n"));
}

// The value axis has d3's ticks: steps of 1, 2 or 5 times a power of ten, about six here.
TEST(mermaid_xychart_value_ticks_are_round_steps) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 0 --> 30\nbar [1, 2]\n", &s));
    CHECK(text_item(&s, "5") && text_item(&s, "25") && !text_item(&s, "20.5"));
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 0 --> 80\nbar [1, 2]\n", &s));
    CHECK(text_item(&s, "10") && text_item(&s, "70") && !text_item(&s, "20.5"));
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 0 --> 45\nbar [1, 2]\n", &s));
    CHECK(text_item(&s, "10") && text_item(&s, "40") && !text_item(&s, "36"));
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 0 --> 0.5\nbar [0.1, 0.2]\n", &s));
    CHECK(text_item(&s, "0.1") && text_item(&s, "0.5"));
    // Seven ticks wanted: steps of 150 are taken as 200.
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 0 --> 1050\nbar [1, 2]\n", &s));
    CHECK(text_item(&s, "200") && text_item(&s, "1000") && !text_item(&s, "100"));
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 0 --> 0.000005\nbar [0, 0]\n", &s));
    CHECK(text_item(&s, "0.000001") && text_item(&s, "0.000005"));
    CHECK(draw(a, "xychart-beta\nx-axis [p, q]\ny-axis 5 --> 5\nbar [5, 5]\n", &s));
    CHECK(text_item(&s, "5") && !text_item(&s, "0"));
    arena_free(a);
}

// Categories are spread over at least 70 cells across (18 lines down when horizontal), each
// with room for the widest label and a cell (1.6 lines when horizontal).
TEST(mermaid_xychart_categories_have_room_for_their_labels) {
    Arena *a = arena_new(0);
    MermaidScene s;
    char text[2048];
    for (u32 k = 0; k < 4; k++) {
        bool horizontal = k & 1, many = k & 2;
        u32 count = many ? 30 : 2;
        snprintf(text, sizeof text, "xychart-beta%s\nx-axis [", horizontal ? " horizontal" : "");
        for (u32 i = 0; i < count; i++)
            snprintf(text + strlen(text), 32, "%scategory-long-%02u", i ? ", " : "", i);
        strcat(text, "]\nline [1]\n");
        CHECK(draw(a, text, &s));
        const MermaidItem *c0 = text_item(&s, "category-long-00");
        const MermaidItem *c1 = text_item(&s, "category-long-01");
        CHECK(c0 && c1);
        if (!c0 || !c1) continue;
        f32 step = horizontal ? text_y(c1) - text_y(c0) : text_x(c1) - text_x(c0);
        f32 want =
            horizontal ? (many ? 16 * 1.6f : 16 * 18 / 2.0f) : (many ? 16 * 8 + 16 : 8 * 70 / 2);
        CHECK(near(step, want, 0.01f));
    }
    arena_free(a);
}

// Without a range, the values axis takes in every value of every series, and 0 when there are
// bars; without an x-axis, the values are spread over 1 to their count.
TEST(mermaid_xychart_finds_its_ranges) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "xychart-beta\nline [10, 12]\nline [11, 50]\n", &s));
    CHECK(text_item(&s, "50") && !text_item(&s, "0"));
    CHECK(draw(a, "xychart-beta\nbar [5, 6]\n", &s));
    CHECK(text_item(&s, "0") && text_item(&s, "6"));
    CHECK(draw(a, "xychart-beta\nbar [1, 2, 3]\n", &s));
    const MermaidItem *b[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, b, 4), 3);
    CHECK(b[0]->x < b[1]->x && b[1]->x < b[2]->x);
    CHECK(text_item(&s, "1") && text_item(&s, "3"));
    arena_free(a);
}

TEST(mermaid_xychart_reads_quoted_and_unquoted_axis_titles) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "xychart-beta\nx-axis \"Q [x], y\" [a, b]\ny-axis Revenue 5 --> 10\nbar [6, 7]\n",
               &s));
    CHECK(text_item(&s, "Q [x], y") && text_item(&s, "Revenue"));
    CHECK(text_item(&s, "5") && text_item(&s, "10") && !text_item(&s, "0"));
    CHECK(draw(a, "xychart-beta\nx-axis\"Months\" [a]\ny-axis\"Money\" 0 --> 10\nbar [6]\n", &s));
    CHECK(text_item(&s, "Months") && text_item(&s, "Money"));
    CHECK(draw(a, "xychart-beta\ntitle\"Sales\"\nbar [6]\n", &s));
    CHECK(text_item(&s, "Sales"));
    CHECK(draw(a, "xychart-beta\nx-axis [a]\ny-axis \"Rev\"5 --> 10\nbar [6]\n", &s));
    CHECK(text_item(&s, "Rev") && text_item(&s, "5") && !text_item(&s, "0"));
    CHECK(draw(a, "xychart-beta\nx-axis [a]\ny-axis Rev\t5 --> 10\nbar [6]\n", &s));
    CHECK(text_item(&s, "Rev") && text_item(&s, "5") && !text_item(&s, "0"));
    arena_free(a);
}

// --- treemap --------------------------------------------------------------------------------

TEST(mermaid_treemap_nests_leaves_in_sections_by_value) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(
        draw(a,
             "treemap-beta\n\"Section 1\"\n    \"Leaf 1.1\": 12\n    \"Section 1.2\"\n"
             "      \"Leaf 1.2.1\": 12\n\"Section 2\"\n    \"Leaf 2.1\": 20\n    \"Leaf 2.2\": 4\n",
             &s));
    CHECK_STR(str_from_cstr(s.kind), S("treemap"));
    const MermaidItem *l11 = text_item(&s, "Leaf 1.1"), *l21 = text_item(&s, "Leaf 2.1");
    CHECK(l11 && l21 && text_item(&s, "Section 1") && text_item(&s, "Section 1.2"));
    CHECK(text_item(&s, "Section 2") && text_item(&s, "24") && text_item(&s, "20"));
    // Leaves are boxes with a thick outline; their areas follow their values.
    const MermaidItem *leaves[8];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 8; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].stroke.tone == MERMAID_TONE_SERIES &&
            s.items[i].stroke.alpha == 1)
            leaves[n++] = &s.items[i];
    CHECK_EQ(n, 4);
    f32 area[4];
    for (u32 i = 0; i < n && i < 4; i++) area[i] = leaves[i]->w * leaves[i]->h;
    // In the order d3 lists them, breadth first: 1.1 (12), 2.1 (20), 2.2 (4), 1.2.1 (12).
    CHECK(area[1] > area[2] * 3 && area[1] < area[2] * 7);
    // A leaf's box is inside its section's.
    const MermaidItem *sections[4];
    u32 k = 0;
    for (u32 i = 0; i < s.item_count && k < 4; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].stroke.tone == MERMAID_TONE_SERIES &&
            s.items[i].stroke.alpha < 1)
            sections[k++] = &s.items[i];
    CHECK_EQ(k, 3);
    for (u32 i = 0; i < n && i < 4; i++) {
        bool held = false;
        for (u32 j = 0; j < k; j++)
            held |= leaves[i]->x >= sections[j]->x && leaves[i]->y >= sections[j]->y &&
                    leaves[i]->x + leaves[i]->w <= sections[j]->x + sections[j]->w &&
                    leaves[i]->y + leaves[i]->h <= sections[j]->y + sections[j]->h;
        CHECK(held);
    }
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_treemap_reads_classes_and_values_with_commas) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "treemap\n\"Big\": 1,000 :::hot\n\"Small\", 250\nclassDef hot "
               "fill:#ff0000,color:#0000ff;\n",
               &s));
    CHECK(text_item(&s, "1,000") && text_item(&s, "250"));
    const MermaidItem *red[2];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_RGB, -1, red, 2), 1);
    CHECK_EQ(red[0]->fill.rgb, 0xff0000);
    const MermaidItem *big = text_item(&s, "Big");
    CHECK(big && big->fill.tone == MERMAID_TONE_RGB && big->fill.rgb == 0x0000ff);
    // What is indented under a leaf belongs to the leaf's section.
    CHECK(draw(a, "treemap-beta\n\"S\"\n  \"L\": 1\n    \"M\": 1\n", &s));
    CHECK(text_item(&s, "M") && text_item(&s, "S"));
    arena_free(a);
}

TEST(mermaid_treemap_refuses_malformed_rows) {
    CHECK(refused("treemap-beta\nLeaf: 3\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": -3\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": x\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": 3 extra\n"));
    CHECK(refused("treemap-beta\n\"Leaf\" :::\n"));
    CHECK(refused("treemap-beta\n\"Leaf\n"));
    CHECK(refused("treemap-beta\ntitle Nothing\n"));
    CHECK(!refused("treemap-beta\n'Single': 1.5\n"));
    CHECK(refused("treemap-beta\n\"Leaf\":\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": _\n"));
    CHECK(refused("treemap-beta\n\"A\": 1\n\"Leaf\":\n"));
    CHECK(refused("treemap-beta\n\"A\": 1\nLeaf: 2\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": 1 :::9a\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": 1 :::a-b\n"));
    CHECK(refused("treemap-beta\n\"Leaf\": 1 :::\n"));
    CHECK(!refused("treemap-beta\n\"Leaf\": 1 :::azAZ_09\n"));
}

// d3's squarify, which keeps rows near the golden ratio, puts 6 in a column of its own, 5 over
// 2 in the next, then 1 (with a ratio of 1.5 or 1.72 the rows break elsewhere).
TEST(mermaid_treemap_rows_follow_the_golden_ratio) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "treemap-beta\n\"A\": 6\n\"B\": 5\n\"C\": 2\n\"D\": 1\n", &s));
    const MermaidItem *ta = text_item(&s, "A"), *tb = text_item(&s, "B");
    const MermaidItem *tc = text_item(&s, "C"), *td = text_item(&s, "D");
    CHECK(ta && tb && tc && td);
    if (ta && tb && tc && td) {
        CHECK(near(text_x(tb), text_x(tc), 0.5f) && text_y(tb) < text_y(tc));
        CHECK(text_x(ta) < text_x(tb) && text_x(tb) < text_x(td));
        CHECK(near(text_y(ta), text_y(td), 0.5f));
    }
    arena_free(a);
}

// A section's children sit inside its padding, under its header, with padding between them.
TEST(mermaid_treemap_pads_sections_and_cuts_long_names) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "treemap-beta\n\"S\"\n  \"A\": 1 :::undefined\n  \"B\": 1\n", &s));
    const MermaidItem *section = NULL, *leaves[2];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->stroke.tone != MERMAID_TONE_SERIES) continue;
        if (it->stroke.alpha < 1 && !section) section = it;
        if (it->stroke.alpha == 1 && n < 2) leaves[n++] = it;
    }
    CHECK(section && n == 2);
    if (section && n == 2) {
        const MermaidItem *l = leaves[0]->x < leaves[1]->x ? leaves[0] : leaves[1];
        const MermaidItem *r = l == leaves[0] ? leaves[1] : leaves[0];
        CHECK(near(l->x - section->x, 10, 0.01f) && near(l->y - section->y, 24 + 10, 0.01f));
        CHECK(near(section->x + section->w - (r->x + r->w), 10, 0.01f));
        CHECK(near(section->y + section->h - (l->y + l->h), 10, 0.01f));
        CHECK(near(r->x - (l->x + l->w), 10, 0.01f) && near(l->w, r->w, 0.01f));
    }
    // A name too long for its box is cut at a character, with an ellipsis.
    CHECK(draw(a,
               "treemap-beta\n\"Big\": 50\n\"\u00e9t\u00e9 \u00e9t\u00e9 \u00e9t\u00e9 "
               "\u00e9t\u00e9 \u00e9t\u00e9\": 5\n",
               &s));
    bool cut = false;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_TEXT && str_ends_with(s.items[i].text, S("\u2026")))
            cut = utf8_valid(s.items[i].text) && str_starts_with(s.items[i].text, S("\u00e9t"));
    CHECK(cut);
    arena_free(a);
}

TEST(mermaid_treemap_reads_values_as_parse_float_does) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "treemap-beta\n\"A\": 1.5.5\n\"B\": .5.5\n\"C\": 1_000\n\"D\": 5.\n", &s));
    CHECK(text_item(&s, "1.5") && text_item(&s, "0.5") && text_item(&s, "1") && text_item(&s, "5"));
    arena_free(a);
}

// --- sankey ---------------------------------------------------------------------------------

TEST(mermaid_sankey_puts_nodes_in_columns_and_flows_between_them) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "sankey-beta\nA,B,10\nA,C,30\nB,D,10\nC,D,5\n", &s));
    CHECK_STR(str_from_cstr(s.kind), S("sankey"));
    // Each node is labelled with its name and its value under it.
    const MermaidItem *na = text_item(&s, "A"), *nb = text_item(&s, "B"), *nd = text_item(&s, "D");
    CHECK(na && nb && nd && text_item(&s, "40") && text_item(&s, "15"));
    CHECK(text_x(na) < text_x(nb) && text_x(nb) < text_x(nd));
    CHECK(na->align == MERMAID_LEFT && nd->align == MERMAID_RIGHT);
    // Bars as tall as their larger side: A carries 40, B 10.
    const MermaidItem *bars[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 0, bars, 4), 1);
    const MermaidItem *ba = bars[0];
    CHECK_EQ(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, 1, bars, 4), 1);
    CHECK(near(ba->h, 4 * bars[0]->h, 1));
    // One band per flow, in the color of its source.
    const MermaidItem *bands[8];
    CHECK_EQ(filled(&s, MERMAID_ITEM_STRIP, MERMAID_TONE_SERIES, 0, bands, 8), 2);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_sankey_reads_quoted_fields_and_justifies_sinks) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "sankey\n\"Coal, imported\",Power,5.5\n\"Say \"\"hi\"\"\",Power,1\nPower,Homes,4\n"
               "Coal  ,Waste,2\n",
               &s));
    CHECK(text_item(&s, "Coal, imported") && text_item(&s, "Say \"hi\"") && text_item(&s, "6.5"));
    // Waste leads nowhere, so it goes to the last column with Homes.
    const MermaidItem *waste = text_item(&s, "Waste"), *homes = text_item(&s, "Homes");
    CHECK(waste && homes && near(waste->x, homes->x, 0.1f));
    CHECK(text_item(&s, "Coal"));
    arena_free(a);
}

// The bar of node i, which is drawn in the i-th series color.
static const MermaidItem *sankey_node(const MermaidScene *s, i32 i) {
    const MermaidItem *bar[1];
    return filled(s, MERMAID_ITEM_RECT, MERMAID_TONE_SERIES, i, bar, 1) ? bar[0] : NULL;
}

TEST(mermaid_sankey_moves_nodes_level_with_their_links_and_keeps_them_apart) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Each target is level with its only source.
    CHECK(draw(a, "sankey-beta\nA,X,10\nC,Y,2\n", &s));
    const MermaidItem *na = sankey_node(&s, 0), *nx = sankey_node(&s, 1);
    const MermaidItem *nc = sankey_node(&s, 2), *ny = sankey_node(&s, 3);
    CHECK(na && nx && nc && ny);
    if (na && nx && nc && ny) {
        CHECK(near(na->y, nx->y, 1) && near(na->h, nx->h, 0.5f));
        CHECK(near(nc->y, ny->y, 1) && near(nc->h, ny->h, 0.5f));
        CHECK(nc->y > na->y + na->h);
    }
    // Six sources of one target, stacked without touching, inside the picture.
    CHECK(draw(a, "sankey-beta\nS0,T,9\nS1,T,1\nS2,T,1\nS3,T,4\nS4,T,1\nS5,T,2\n", &s));
    const MermaidItem *src[6];
    u32 n = 0;
    for (i32 i = 0; i < 7; i++)
        if (i != 1 && sankey_node(&s, i)) src[n++] = sankey_node(&s, i);
    CHECK_EQ(n, 6);
    for (u32 i = 0; i < n; i++)
        for (u32 j = 0; j < n; j++)
            if (i != j && src[i]->y < src[j]->y) CHECK(src[i]->y + src[i]->h + 26.5f < src[j]->y);
    CHECK(inside(&s));
    // Four targets pulled toward one source are pushed apart again, a gap of 1.7 lines between
    // two, inside the picture.
    CHECK(draw(a, "sankey-beta\nA,X,5\nA,Y,5\nA,W,5\nA,U,5\nB,V,1\n", &s));
    const MermaidItem *col[5];
    n = 0;
    for (i32 i = 1; i < 7; i++)
        if (i != 5 && sankey_node(&s, i)) col[n++] = sankey_node(&s, i);
    CHECK_EQ(n, 5);
    for (u32 i = 0; i < n; i++)
        for (u32 j = 0; j < n; j++)
            if (i != j && col[i]->y < col[j]->y) CHECK(col[i]->y + col[i]->h + 26.5f < col[j]->y);
    CHECK(inside(&s));
    // Bands are stacked on their nodes in the order of the nodes at their other ends.
    CHECK(draw(a, "sankey-beta\nP,T,2\nQ,T,1\n", &s));
    const MermaidItem *strips[2], *t = sankey_node(&s, 1);
    u32 count = 0;
    for (u32 i = 0; i < s.item_count && count < 2; i++)
        if (s.items[i].kind == MERMAID_ITEM_STRIP) strips[count++] = &s.items[i];
    CHECK(count == 2 && t);
    if (count == 2 && t) {
        MermaidPoint p_end = s.points[strips[0]->first + strips[0]->count - 2];
        MermaidPoint q_end = s.points[strips[1]->first + strips[1]->count - 2];
        MermaidPoint p_bottom = s.points[strips[0]->first + strips[0]->count - 1];
        CHECK(near(p_end.y, t->y, 0.01f) && near(q_end.y, p_bottom.y, 0.01f));
    }
    arena_free(a);
}

// The fullest column spans 20 lines, its nodes 1.7 lines apart; the columns at least 80 cells
// across; a node's bands stacked down it in the order of the nodes at their other ends.
TEST(mermaid_sankey_scales_columns_to_the_picture) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "sankey-beta\nA,Y,1\nA,X,3\nB,X,0\n", &s));
    const MermaidItem *na = sankey_node(&s, 0), *ny = sankey_node(&s, 1), *nx = sankey_node(&s, 2),
                      *nb = sankey_node(&s, 3);
    CHECK(na && nx && ny && nb);
    if (!na || !nx || !ny || !nb) {
        arena_free(a);
        return;
    }
    f32 gap = roundf(16 * 1.7f);
    CHECK(near(nx->h + ny->h + gap, 20 * 16, 0.01f));
    CHECK(near(na->h, nx->h + ny->h, 0.01f) && near(nx->h, 3 * ny->h, 0.01f));
    CHECK(near(nx->x + nx->w - na->x, 80 * 8, 0.01f) && near(nb->x, na->x, 0.01f));
    // X ends above Y: its band leaves A at the top, Y's under it.
    CHECK(nx->y < ny->y);
    const MermaidItem *strip[3];
    u32 count = 0;
    for (u32 i = 0; i < s.item_count && count < 3; i++)
        if (s.items[i].kind == MERMAID_ITEM_STRIP) strip[count++] = &s.items[i];
    CHECK_EQ(count, 3);
    if (count == 3) {
        const MermaidPoint *to_y = s.points + strip[0]->first, *to_x = s.points + strip[1]->first;
        CHECK(near(to_x[0].y, na->y, 0.01f) && near(to_x[1].y, na->y + nx->h, 0.01f));
        CHECK(near(to_y[0].y, na->y + nx->h, 0.01f) && near(to_y[1].y, na->y + na->h, 0.01f));
    }
    arena_free(a);
}

// A label goes on the right of a node left of the middle or in it, on the left of the others.
TEST(mermaid_sankey_labels_face_the_middle) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "sankey-beta\nA,B,1\nB,C,1\nC,D,1\nD,E,1\n", &s));
    const char *names[] = {"A", "B", "C", "D", "E"};
    const u8 aligns[] = {MERMAID_LEFT, MERMAID_LEFT, MERMAID_LEFT, MERMAID_RIGHT, MERMAID_RIGHT};
    for (u32 i = 0; i < 5; i++) {
        const MermaidItem *it = text_item(&s, names[i]);
        CHECK(it && it->align == aligns[i]);
    }
    CHECK(draw(a, "sankey-beta\nA,B,1\n", &s));
    CHECK(text_item(&s, "A")->align == MERMAID_LEFT && text_item(&s, "B")->align == MERMAID_RIGHT);
    arena_free(a);
}

TEST(mermaid_sankey_refuses_circles_and_malformed_lines) {
    CHECK(refused("sankey-beta\nA,B,1\nB,A,1\n"));
    CHECK(refused("sankey-beta\nA,B,1\nB,C,1\nC,A,1\n"));
    CHECK(refused("sankey-beta\nA,A,1\n"));
    CHECK(refused("sankey-beta\nA,B,1\nC,C,1\n"));
    CHECK(refused("sankey-beta\nA,B,1\nC,D,-1\n"));
    CHECK(refused("sankey-beta\nA,B,1\nC,D,1e16\n"));
    CHECK(refused("sankey-beta\nA,B,1\nC,,1\n"));
    CHECK(refused("sankey-beta\nA,B,1\nC,D\n"));
    // At most 200 nodes and 600 flows.
    char text[16384] = "sankey-beta\n";
    for (int i = 0; i < 199; i++) snprintf(text + strlen(text), 32, "n%d,n%d,1\n", i, i + 1);
    CHECK(!refused(text));
    strcat(text, "n0,n200,1\n");
    CHECK(refused(text));
    strcpy(text, "sankey-beta\n");
    for (int i = 0; i < 600; i++) snprintf(text + strlen(text), 32, "a%d,b%d,1\n", i % 30, i / 30);
    CHECK(!refused(text));
    strcat(text, "a0,b29,1\n");
    CHECK(refused(text));
    CHECK(refused("sankey-beta\nA,B,-1\n"));
    CHECK(refused("sankey-beta\nA,B\n"));
    CHECK(refused("sankey-beta\nA,B,1,2\n"));
    CHECK(refused("sankey-beta\nA,B,x\n"));
    CHECK(refused("sankey-beta\n\"A,B,1\n"));
    CHECK(refused("sankey-beta\n,B,1\n"));
    CHECK(refused("sankey-beta\n"));
    CHECK(!refused("sankey-beta\n\nA,B,0\n"));
}

// --- gantt ----------------------------------------------------------------------------------

// The bars of default tasks (and of active, done or crit ones), in the order drawn.
static u32 bars(const MermaidScene *s, const MermaidItem **out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->stroke_w <= 0) continue;
        if (it->fill.tone == MERMAID_TONE_NODE || it->fill.tone == MERMAID_TONE_WARN ||
            it->fill.tone == MERMAID_TONE_GOOD || it->fill.tone == MERMAID_TONE_BAD)
            out[n++] = it;
    }
    return n;
}

TEST(mermaid_gantt_schedules_tasks_in_rows_with_sections) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "gantt\n  title A Gantt Diagram\n  dateFormat YYYY-MM-DD\n  section Section\n"
               "    A task :a1, 2014-01-01, 30d\n    Another task :after a1, 20d\n"
               "  section Another\n    Task in Another :2014-01-12, 12d\n    another task :24d\n",
               &s));
    CHECK_STR(str_from_cstr(s.kind), S("gantt"));
    CHECK(text_item(&s, "A Gantt Diagram") && text_item(&s, "Section") && text_item(&s, "Another"));
    CHECK(text_item(&s, "A task") && text_item(&s, "another task"));
    const MermaidItem *b[8];
    CHECK_EQ(bars(&s, b, 8), 4);
    // One row each, in the order written; lengths in proportion to the days.
    CHECK(b[1]->y > b[0]->y && b[2]->y > b[1]->y && b[3]->y > b[2]->y);
    CHECK(near(b[1]->x, b[0]->x + b[0]->w, 1));
    CHECK(near(b[0]->w * 20, b[1]->w * 30, 30));
    CHECK(near(b[3]->x, b[2]->x + b[2]->w, 1) && near(b[2]->w * 24, b[3]->w * 12, 24));
    CHECK(near(b[2]->x - b[0]->x, b[0]->w * 11 / 30, 1));
    // Section names left of the bars, on their rows; dates under the rows.
    const MermaidItem *sec = text_item(&s, "Section");
    CHECK(sec->x < b[0]->x && text_y(sec) > b[0]->y && text_y(sec) < b[1]->y + b[1]->h);
    CHECK(text_item(&s, "2014-01-05") || text_item(&s, "2014-01-12") ||
          text_item(&s, "2014-01-01"));
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_gantt_places_task_names_inside_or_beside_their_bars) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "gantt\nLong :a, 2024-01-01, 40d\nA name too long for its bar :2024-01-02, 1d\n"
               "End name that runs off :2024-02-09, 1d\n",
               &s));
    const MermaidItem *b[4];
    CHECK_EQ(bars(&s, b, 4), 3);
    const MermaidItem *in = text_item(&s, "Long"),
                      *right = text_item(&s, "A name too long for its bar");
    const MermaidItem *left = text_item(&s, "End name that runs off");
    CHECK(in && in->align == MERMAID_CENTER && near(in->x, b[0]->x + b[0]->w * 0.5f, 0.5f));
    CHECK(right && right->align == MERMAID_LEFT && right->x > b[1]->x + b[1]->w);
    CHECK(left && left->align == MERMAID_RIGHT && left->x < b[2]->x);
    arena_free(a);
}

TEST(mermaid_gantt_after_until_and_forward_references) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(
        draw(a,
             "gantt\nFirst :a, 2024-01-01, 2d\nSecond :b, 2024-01-05, 1d\nLate :c, after a b, 1d\n"
             "Until :d, 2024-01-01, until b c\nEarly :e, after f, 1d\nLater :f, 2024-01-10, 2d\n",
             &s));
    const MermaidItem *b[8];
    CHECK_EQ(bars(&s, b, 8), 6);
    f32 day = b[1]->w;
    CHECK(near(b[2]->x, b[1]->x + day, 1));     // after the later end of a and b
    CHECK(near(b[3]->x + b[3]->w, b[1]->x, 1)); // until the earlier start of b and c
    CHECK(near(b[4]->x, b[5]->x + b[5]->w, 1)); // after a task further down
    CHECK(near(b[0]->w, 2 * day, 1));
    arena_free(a);
}

TEST(mermaid_gantt_excluded_days_push_the_end_out) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // 2024-01-05 is a Friday: three days from it end on Wednesday the 10th, two later.
    CHECK(
        draw(a,
             "gantt\nexcludes weekends\nPlain :a, 2024-01-05, 3d\nRef :b, 2024-01-05, 2024-01-10\n"
             "Short :c, 2024-01-05, 1d\n",
             &s));
    const MermaidItem *b[4];
    CHECK_EQ(bars(&s, b, 4), 3);
    // Drawn to the end before the excluded days it ran into: the bar stops at Monday's end.
    CHECK(b[0]->w > b[2]->w * 2.5f);
    CHECK(near(b[0]->x, b[1]->x, 0.5f));
    // The excluded days are shaded.
    const MermaidItem *shade[8];
    CHECK(filled(&s, MERMAID_ITEM_RECT, MERMAID_TONE_GRID, -1, shade, 8) >= 1);
    // A task after it starts where its end was pushed.
    CHECK(draw(a,
               "gantt\nexcludes weekends\nPlain :a, 2024-01-05, 3d\nNext :after a, 1d\n"
               "Mark :m, 2024-01-10, 1d\n",
               &s));
    CHECK_EQ(bars(&s, b, 4), 3);
    CHECK(near(b[1]->x, b[2]->x, 0.5f));
    // Saturday as a weekday name, and dates, may be excluded on their own; includes win.
    CHECK(draw(a,
               "gantt\nexcludes saturday, 2024-01-07\nincludes 2024-01-06\nA :a, 2024-01-05, 3d\n"
               "B :b, 2024-01-05, 2024-01-09\n",
               &s));
    CHECK_EQ(bars(&s, b, 4), 2);
    CHECK(near(b[0]->x + b[0]->w, b[1]->x + b[1]->w, 0.5f));
    arena_free(a);
}

TEST(mermaid_gantt_weekend_friday_moves_the_weekend) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // From Thursday 2024-01-04, two days: Friday and Saturday are the weekend, so Monday.
    CHECK(draw(a,
               "gantt\nexcludes weekends\nweekend friday\nA :a, 2024-01-04, 2d\n"
               "B :b, 2024-01-04, 2024-01-08\n",
               &s));
    const MermaidItem *b[4];
    CHECK_EQ(bars(&s, b, 4), 2);
    CHECK(draw(a,
               "gantt\nexcludes weekends\nweekend friday\nA :a, 2024-01-04, 2d\nNext :after a, 1d\n"
               "M :m, 2024-01-08, 1d\n",
               &s));
    CHECK_EQ(bars(&s, b, 4), 3);
    CHECK(near(b[1]->x, b[2]->x, 0.5f));
    arena_free(a);
}

TEST(mermaid_gantt_milestones_states_and_vert_markers) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "gantt\nDone :done, d1, 2024-01-01, 2d\nActive :active, 2024-01-03, 2d\n"
               "Crit :crit, done, 2024-01-05, 2d\nShip :milestone, m1, 2024-01-07, 0d\n"
               "Freeze :vert, v1, 2024-01-04, 0d\n",
               &s));
    const MermaidItem *b[8];
    CHECK_EQ(bars(&s, b, 8), 3);
    CHECK_EQ(b[0]->fill.tone, MERMAID_TONE_GOOD);
    CHECK_EQ(b[1]->fill.tone, MERMAID_TONE_WARN);
    CHECK(b[2]->fill.tone == MERMAID_TONE_GOOD && b[2]->stroke.tone == MERMAID_TONE_BAD);
    // The milestone is a diamond on its own row; the vert marker takes no row.
    const MermaidItem *diamond[4];
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_NODE, -1, diamond, 4), 1);
    MermaidPoint top = s.points[diamond[0]->first];
    CHECK(top.y > b[2]->y && near(top.x, b[2]->x + b[2]->w, 1));
    const MermaidItem *freeze = text_item(&s, "Freeze");
    CHECK(freeze && freeze->y > top.y + 16 && near(freeze->x, b[1]->x + b[1]->w * 0.5f, 1));
    // Milestones on the first and the last day stay over the axis, outline and all.
    CHECK(draw(a,
               "gantt\nStart :milestone, 2024-01-01, 0d\nWork :2024-01-01, 3d\n"
               "Release :milestone, 2024-01-04, 0d\n",
               &s));
    CHECK_EQ(filled(&s, MERMAID_ITEM_POLYGON, MERMAID_TONE_NODE, -1, diamond, 4), 2);
    const MermaidItem *axis = NULL;
    for (u32 i = 0; i < s.item_count && !axis; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].stroke.tone == MERMAID_TONE_DIM)
            axis = &s.items[i];
    CHECK(axis != NULL);
    for (u32 k = 0; axis && k < 2; k++) {
        f32 x0 = s.points[axis->first].x, x1 = s.points[axis->first + 1].x;
        for (u32 q = 0; q < diamond[k]->count; q++) {
            f32 x = s.points[diamond[k]->first + q].x;
            CHECK(x - diamond[k]->stroke_w * 0.5f >= x0 && x + diamond[k]->stroke_w * 0.5f <= x1);
        }
    }
    CHECK_EQ(bars(&s, b, 8), 1);
    CHECK(axis && b[0]->x > s.points[axis->first].x);
    arena_free(a);
}

TEST(mermaid_gantt_reads_date_formats_and_axis_formats) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "gantt\ndateFormat HH:mm\naxisFormat %H:%M\ntickInterval 1hour\n"
               "Morning :m, 08:00, 2h\nNoon :12:00, 30m\n",
               &s));
    CHECK(text_item(&s, "08:00") && text_item(&s, "09:00") && text_item(&s, "12:00"));
    CHECK(!text_item(&s, "08:30"));
    const MermaidItem *b[4];
    CHECK_EQ(bars(&s, b, 4), 2);
    CHECK(near(b[0]->w, 4 * b[1]->w, 1));
    CHECK(
        draw(a, "gantt\ndateFormat DD/MM/YYYY\naxisFormat %d %b\nA :01/02/2024, 03/02/2024\n", &s));
    CHECK(text_item(&s, "01 Feb") && text_item(&s, "03 Feb"));
    CHECK(draw(a, "gantt\ndateFormat X\naxisFormat %Y\nA :0, 31536000\n", &s));
    CHECK(text_item(&s, "1970") && text_item(&s, "1971"));
    CHECK(draw(a,
               "gantt\ndateFormat MMM D YYYY h:mm A\naxisFormat %e %B %I %p\n"
               "A :Jan 5 2024 1:00 PM, 1d\n",
               &s));
    CHECK(text_item(&s, " 5 January 01 PM") || text_item(&s, " 6 January 12 AM"));
    CHECK(draw(
        a, "gantt\ndateFormat YYYY-MM-DD hh:mm A\nA :2024-01-05 12:00 PM, 2024-01-05 11:00 PM\n",
        &s));
    // Each date is written back with its format and compared with the text.
    const MermaidItem *bar[4];
    CHECK(draw(a,
               "gantt\ndateFormat D MMMM YY hh:mm a\nA :5 March 24 12:00 pm, 5 March 24 06:00 pm\n",
               &s));
    CHECK(draw(a, "gantt\ndateFormat X\nA :86400, 1d\nB :-86400, 1d\n", &s));
    CHECK_EQ(bars(&s, bar, 4), 2);
    CHECK(bar[1]->x < bar[0]->x);
    CHECK(refused("gantt\ndateFormat X\nA :86400.5, 1d\n"));
    CHECK(refused("gantt\ndateFormat D MMMM YY\nA :5 March 2024, 1d\n"));
    CHECK(refused("gantt\ndateFormat YYYY-MM-DD\nA :2024-02-30, 1d\n"));
    CHECK(refused("gantt\ndateFormat YYYY-MM-DD HH:mm\nA :2024-02-03 24:00, 1d\n"));
    CHECK(refused("gantt\ndateFormat YYYY-MM-DD HH:mm\nA :2024-02-03 8:00, 1d\n"));
    CHECK(refused("gantt\ndateFormat YYYY-MM-DD\nA :2024-13-01, 1d\n"));
    // Seconds are read; a date the format does not read is read as JavaScript reads ISO dates.
    CHECK(draw(a,
               "gantt\ndateFormat DD.MM.YYYY HH:mm:ss\nA :05.01.2024 10:30:30, 1d\n"
               "B :2024-01-05T10:30:30, 1d\nC :2024-01-05, 1d\nD :05.01.2024 00:00:00, 1d\n",
               &s));
    CHECK_EQ(bars(&s, bar, 4), 4);
    CHECK(near(bar[0]->x, bar[1]->x, 0.01f) && near(bar[2]->x, bar[3]->x, 0.01f));
    CHECK(bar[2]->x < bar[0]->x);
    CHECK(!refused("gantt\nDATEFORMAT DD.MM.YYYY\nA :2024-01-05T23:59, 1d\nB :05.01.2024, 1d\n"));
    CHECK(refused("gantt\ndateFormat DD.MM.YYYY\nA :2024-01-05T24:00, 1d\n"));
    CHECK(refused("gantt\ndateFormat DD.MM.YYYY\nA :2024-01-05T10:60, 1d\n"));
    CHECK(refused("gantt\ndateFormat DD.MM.YYYY\nA :2024-01-05T10:30:60, 1d\n"));
    CHECK(refused("gantt\ndateFormat DD.MM.YYYY\nA :2024-02-30, 1d\n"));
    CHECK(!refused("gantt\ndateFormat DD.MM.YYYY\nA :2024-01-31T10:30:59.500, 1d\n"));
    CHECK(refused("gantt\ndateFormat DD.MM.YYYY\nA :2024-01-05T10:30Zx, 1d\n"));
    // Fields the format leaves out are those of 1970-01-01; YY is 1969 to 2068, as in dayjs.
    CHECK(draw(a,
               "gantt\ndateFormat YY-MM-DD\nA :68-01-01, 1d\nB :2068-01-01, 1d\nC :69-01-01, 1d\n"
               "D :1969-01-01, 1d\n",
               &s));
    CHECK_EQ(bars(&s, bar, 4), 4);
    CHECK(near(bar[0]->x, bar[1]->x, 0.01f) && near(bar[2]->x, bar[3]->x, 0.01f));
    CHECK(draw(a,
               "gantt\ndateFormat M/D/YYYY\nA :3/15/2024, 1d\nB :2024-03-15, 1d\nC :3/5/2024, 1d\n"
               "D :2024-03-05, 1d\n",
               &s));
    CHECK_EQ(bars(&s, bar, 4), 4);
    CHECK(near(bar[0]->x, bar[1]->x, 0.01f) && near(bar[2]->x, bar[3]->x, 0.01f));
    CHECK(draw(a, "gantt\ndateFormat YYYY-MM\nA :2024-03, 1d\nB :2024-03-01, 1d\n", &s));
    CHECK_EQ(bars(&s, bar, 4), 2);
    CHECK(near(bar[0]->x, bar[1]->x, 0.01f));
    CHECK(!refused("gantt\ndateFormat YYYY-MM-DD HH:mm:ss.SS\nA :2024-03-01 10:30:15.25, 1d\n"));
    CHECK(!refused("gantt\ndateFormat YYYY\nA :2024, 1d\n"));
    // A format without the day starts on the first (MM/YYYY is no ISO date either).
    CHECK(!refused("gantt\ndateFormat MM/YYYY\nA :03/2024, 1d\n"));
    // Text in brackets is written as it is; am and pm turn at noon.
    CHECK(!refused("gantt\ndateFormat [On] YYYY-MM-DD\nA :On 2024-01-02, 1d\n"));
    CHECK(!refused("gantt\ndateFormat YYYY-MM-DD hh:mm a\nA :2024-01-01 11:30 am, 1d\n"));
    arena_free(a);
}

// The axis labels are written with d3's directives; ISO weeks cross the years as ISO counts them.
// Without tickInterval, the ticks are d3's for about ten: weeks from Sunday, every other day
// of the month, days.
TEST(mermaid_gantt_chooses_ticks_as_d3_does) {
    Arena *a = arena_new(0);
    MermaidScene s;
    static const char *const k_cases[][3] = {
        {"2024-01-01", "2024-03-01", "01-07 01-14 01-21 01-28 02-04 02-11 02-18 02-25"},
        {"2024-01-01", "2024-01-21",
         "01-01 01-03 01-05 01-07 01-09 01-11 01-13 01-15 01-17 01-19 01-21"},
        {"2024-01-30", "2024-02-08", "01-30 01-31 02-01 02-02 02-03 02-04 02-05 02-06 02-07 02-08"},
    };
    char text[128];
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        snprintf(text, sizeof text, "gantt\naxisFormat %%m-%%d\nA :%s, %s\n", k_cases[i][0],
                 k_cases[i][1]);
        CHECK(draw(a, text, &s));
        char labels[256] = "";
        for (u32 k = 0; k < s.item_count; k++)
            if (s.items[k].kind == MERMAID_ITEM_TEXT && !str_eq(s.items[k].text, S("A")))
                snprintf(labels + strlen(labels), sizeof labels - strlen(labels), "%s%.*s",
                         labels[0] ? " " : "", STR_ARG(s.items[k].text));
        CHECK_STR(str_from_cstr(labels), str_from_cstr(k_cases[i][2]));
    }
    // With tickInterval, d3's interval and its every(): days of the month, weeks counted from
    // 1970, hours of the day.
    static const char *const k_given[][3] = {
        {"2day", "2024-01-01, 2024-01-09", "01-01 00|01-03 00|01-05 00|01-07 00|01-09 00"},
        {"1month", "2024-01-01, 2024-04-02", "01-01 00|02-01 00|03-01 00|04-01 00"},
        {"2week", "2024-01-01, 2024-03-01", "01-14 00|01-28 00|02-11 00|02-25 00"},
        {"6hour", "2024-01-01, 2024-01-02", "01-01 00|01-01 06|01-01 12|01-01 18|01-02 00"},
    };
    // The last day of a 400-year cycle, and days before 1970, are written as they are.
    CHECK(draw(a, "gantt\naxisFormat %Y-%m-%d\ntickInterval 1day\nA :2000-02-28, 2d\n", &s));
    CHECK(text_item(&s, "2000-02-28") && text_item(&s, "2000-02-29") &&
          text_item(&s, "2000-03-01"));
    CHECK(draw(a, "gantt\naxisFormat %Y-%m-%d\ntickInterval 1day\nA :1969-12-30, 2d\n", &s));
    CHECK(text_item(&s, "1969-12-30") && text_item(&s, "1969-12-31") &&
          text_item(&s, "1970-01-01"));
    for (u32 i = 0; i < ARRAY_LEN(k_given); i++) {
        snprintf(text, sizeof text, "gantt\naxisFormat %%m-%%d %%H\ntickInterval %s\nA :%s\n",
                 k_given[i][0], k_given[i][1]);
        CHECK(draw(a, text, &s));
        char labels[256] = "";
        for (u32 k = 0; k < s.item_count; k++)
            if (s.items[k].kind == MERMAID_ITEM_TEXT && !str_eq(s.items[k].text, S("A")))
                snprintf(labels + strlen(labels), sizeof labels - strlen(labels), "%s%.*s",
                         labels[0] ? "|" : "", STR_ARG(s.items[k].text));
        CHECK_STR(str_from_cstr(labels), str_from_cstr(k_given[i][2]));
    }
    arena_free(a);
}

TEST(mermaid_gantt_axis_formats_write_every_directive) {
    Arena *a = arena_new(0);
    MermaidScene s;
    static const char *const k_cases[][3] = {
        {"monday", "2024-01-01", "Mon Monday Jan January 01  1 001 01 00 01 01 1 1 24 2024 1 %"},
        {"monday", "2024-12-30", "Mon Monday Dec December 30 30 365 12 52 53 01 1 1 24 2024 4 %"},
        {"sunday", "2021-01-03", "Sun Sunday Jan January 03  3 003 01 01 00 53 0 7 21 2021 1 %"},
        {"monday", "2020-12-28", "Mon Monday Dec December 28 28 363 12 52 52 53 1 1 20 2020 4 %"},
    };
    char text[256];
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        snprintf(text, sizeof text,
                 "gantt\naxisFormat %%a %%A %%b %%B %%d %%e %%j %%m %%U %%W %%V %%w %%u %%y %%Y "
                 "%%q %%%%\ntickInterval 1week\nweekday %s\nA :%s, 2d\n",
                 k_cases[i][0], k_cases[i][1]);
        CHECK(draw(a, text, &s));
        CHECK(text_item(&s, k_cases[i][2]));
    }
    CHECK(draw(a,
               "gantt\ndateFormat YYYY-MM-DD HH:mm\naxisFormat %H %I %p %M %S %L %Q %s %f\n"
               "tickInterval 1hour\nA :2024-01-01 11:00, 2h\n",
               &s));
    CHECK(text_item(&s, "11 11 AM 00 00 000 1704106800000 1704106800 000000"));
    CHECK(text_item(&s, "12 12 PM 00 00 000 1704110400000 1704110400 000000"));
    CHECK(text_item(&s, "13 01 PM 00 00 000 1704114000000 1704114000 000000"));
    arena_free(a);
}

TEST(mermaid_gantt_tick_intervals_and_weekdays) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Weekly ticks fall on the weekday asked for: 2024-01-01 is a Monday.
    CHECK(draw(a, "gantt\ntickInterval 1week\nweekday monday\nA :2024-01-01, 21d\n", &s));
    CHECK(text_item(&s, "2024-01-01") && text_item(&s, "2024-01-08") &&
          text_item(&s, "2024-01-22"));
    CHECK(draw(a, "gantt\ntickInterval 1week\nA :2024-01-01, 21d\n", &s));
    CHECK(text_item(&s, "2024-01-07") && !text_item(&s, "2024-01-08"));
    CHECK(draw(a, "gantt\ntickInterval 1month\nA :2024-01-15, 70d\n", &s));
    CHECK(text_item(&s, "2024-02-01") && text_item(&s, "2024-03-01") &&
          !text_item(&s, "2024-01-15"));
    // A malformed interval is passed over for the automatic one.
    CHECK(draw(a, "gantt\ntickInterval 0day\nA :2024-01-01, 3d\n", &s));
    CHECK(text_item(&s, "2024-01-02"));
    // Automatic ticks over years.
    CHECK(draw(a, "gantt\naxisFormat %Y\nA :2000-01-01, 2030-01-01\n", &s));
    CHECK(text_item(&s, "2000") && text_item(&s, "2010") && text_item(&s, "2030"));
    arena_free(a);
}

TEST(mermaid_gantt_durations_and_inclusive_end_dates) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // A month after January 31 is February 29 in a leap year, as dayjs adds months.
    CHECK(draw(a,
               "gantt\nMonth :2024-01-31, 1M\nDates :2024-01-31, 2024-02-29\nWeek :2024-01-31, 1w\n"
               "Days :2024-01-31, 6.5d\nYear :2024-01-31, 1y\n",
               &s));
    const MermaidItem *b[8];
    CHECK_EQ(bars(&s, b, 8), 5);
    CHECK(near(b[0]->w, b[1]->w, 0.5f) && near(b[2]->w, b[3]->w, 0.5f));
    CHECK(near(b[4]->w * 7, b[2]->w * 366, 366));
    // 2000 is a leap year and 1900 is not; dates before 1970 count back from it.
    CHECK(draw(a, "gantt\nA :2000-01-31, 1M\nB :2000-01-31, 2000-02-29\nC :2000-01-31, 29d\n", &s));
    CHECK_EQ(bars(&s, b, 8), 3);
    CHECK(near(b[0]->w, b[1]->w, 0.01f) && near(b[0]->w, b[2]->w, 0.01f));
    CHECK(draw(a, "gantt\nA :1900-01-31, 1M\nB :1900-01-31, 1900-02-28\nC :1900-01-31, 28d\n", &s));
    CHECK_EQ(bars(&s, b, 8), 3);
    CHECK(near(b[0]->w, b[1]->w, 0.01f) && near(b[0]->w, b[2]->w, 0.01f));
    CHECK(draw(a, "gantt\nA :1969-12-31, 1d\nB :1969-12-31, 1970-01-01\nC :1969-12-30, 2d\n", &s));
    CHECK_EQ(bars(&s, b, 8), 3);
    CHECK(near(b[0]->w, b[1]->w, 0.01f) && near(b[0]->w * 2, b[2]->w, 0.01f));
    // Fractions: days and weeks rounded to whole days, hours and less exact.
    CHECK(draw(a,
               "gantt\nA :2024-01-01, 1.5d\nB :2024-01-01, 2d\nC :2024-01-01, 0.5h\n"
               "D :2024-01-01, 30m\nE :2024-01-01, 1.5w\nF :2024-01-01, 11d\n",
               &s));
    CHECK_EQ(bars(&s, b, 8), 6);
    CHECK(near(b[0]->w, b[1]->w, 0.01f) && near(b[4]->w, b[5]->w, 0.01f));
    CHECK(near(b[2]->x + b[2]->w, b[3]->x + b[3]->w, 0.01f));
    CHECK(refused("gantt\nA :2024-01-01, 1.d\n"));
    CHECK(draw(a, "gantt\nA :2024-01-01, 2d\nB :3d\n", &s));
    CHECK_EQ(bars(&s, b, 8), 2);
    CHECK(near(b[1]->x, b[0]->x + b[0]->w, 1) && near(b[1]->w, b[0]->w * 1.5f, 1));
    CHECK(refused("gantt\nA :2024-01-01, 1.5\n"));
    CHECK(refused("gantt\nA :2024-01-01, 1.5x\n"));
    CHECK(draw(a, "gantt\ninclusiveEndDates\nA :2024-01-01, 2024-01-02\nB :2024-01-01, 2d\n", &s));
    CHECK_EQ(bars(&s, b, 8), 2);
    CHECK(near(b[0]->w, b[1]->w, 0.5f));
    arena_free(a);
}

TEST(mermaid_gantt_draws_a_top_axis_and_passes_over_clicks) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(
        draw(a,
             "gantt\ntopAxis\ntodayMarker off\nA :a, 2024-01-01, 10d\nclick a href \"https://x\"\n"
             "accDescription words\n",
             &s));
    CHECK_EQ(text_count(&s, "2024-01-05"), 2);
    arena_free(a);
}

TEST(mermaid_gantt_refuses_what_mermaid_could_not_schedule) {
    CHECK(refused("gantt\nA :1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, after nothing\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, after nothing, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, until nothing\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, soon\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-02-30, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, b, 2024-01-01, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, 1d;\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, 1x\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, 99999y\n"));
    CHECK(refused("gantt\nA :crit\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA task without data\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\n : 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA : \n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, \n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :, 2024-01-01, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01, 1d #\n"));
    CHECK(refused("gantt\nsection Only\n"));
    CHECK(refused("gantt\nexcludes monday tuesday wednesday thursday friday saturday sunday\n"
                  "A :a, 2024-01-01, 3d\n"));
    CHECK(!refused("gantt\nDATEFORMAT YYYY-MM-DD\nA :a, 2024-01-01T10:00, 1d\n"));
    CHECK(!refused("gantt\nA :a, 2024-12-01T10:00, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01T10x30, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01T10:3, 1d\n"));
    CHECK(refused("gantt\nZ :2024-01-01, 1d\nA :a, 2024-01-01T10:30:00.5, 1d\n"));
}
