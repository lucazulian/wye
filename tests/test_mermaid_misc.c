#include "test.h"

#include "text/mermaid.h"

#include <math.h>
#include <string.h>

// Draws a diagram with the metrics of a small font; the scene is in `a`.
static bool draw(Arena *a, const char *source, MermaidScene *s) {
    MermaidMetrics m = {8, 16, 24};
    return mermaid_draw(a, str_from_cstr(source), m, s);
}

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

// The middle of a text, as to x.
static f32 text_x(const MermaidItem *t) {
    if (t->align == MERMAID_CENTER) return t->x;
    if (t->align == MERMAID_RIGHT) return t->x - t->w * 0.5f;
    return t->x + t->w * 0.5f;
}

// Filled triangles in a tone: the heads of arrows.
static u32 heads(const MermaidScene *s, u8 tone) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        n += it->kind == MERMAID_ITEM_POLYGON && it->count == 3 && it->fill.tone == tone;
    }
    return n;
}

// Every item inside the scene's size, and no coordinate that is not a number.
static bool inside(const MermaidScene *s) {
    const f32 e = 1.5f;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (!isfinite(it->x) || !isfinite(it->y) || !isfinite(it->w) || !isfinite(it->h))
            return false;
        if (it->kind == MERMAID_ITEM_RECT) {
            if (it->x < -e || it->y < -e || it->x + it->w > s->width + e ||
                it->y + it->h > s->height + e)
                return false;
        } else if (it->kind == MERMAID_ITEM_TEXT) {
            f32 x = text_x(it) - it->w * 0.5f;
            if (x < -e || it->y < -e || x + it->w > s->width + e || it->y + it->h > s->height + e)
                return false;
        } else {
            for (u32 k = 0; k < it->count; k++) {
                MermaidPoint p = s->points[it->first + k];
                if (!isfinite(p.x) || !isfinite(p.y) || p.x < -e - it->stroke_w ||
                    p.y < -e - it->stroke_w || p.x > s->width + e + it->stroke_w ||
                    p.y > s->height + e + it->stroke_w)
                    return false;
            }
        }
    }
    return true;
}

// The box a text covers.
static void text_box(const MermaidItem *t, f32 *x0, f32 *y0, f32 *x1, f32 *y1) {
    *x0 = text_x(t) - t->w * 0.5f, *x1 = *x0 + t->w, *y0 = t->y, *y1 = t->y + t->h;
}

// No two texts of the scene on top of each other.
static bool texts_apart(const MermaidScene *s) {
    for (u32 i = 0; i < s->item_count; i++) {
        if (s->items[i].kind != MERMAID_ITEM_TEXT) continue;
        f32 a0, b0, a1, b1;
        text_box(&s->items[i], &a0, &b0, &a1, &b1);
        for (u32 k = i + 1; k < s->item_count; k++) {
            if (s->items[k].kind != MERMAID_ITEM_TEXT) continue;
            f32 c0, d0, c1, d1;
            text_box(&s->items[k], &c0, &d0, &c1, &d1);
            if (a0 < c1 - 0.5f && c0 < a1 - 0.5f && b0 < d1 - 0.5f && d0 < b1 - 0.5f) return false;
        }
    }
    return true;
}

// Whether a text lies inside a rectangle, `pad` in from its sides.
static bool text_in(const MermaidItem *t, const MermaidItem *r, f32 pad) {
    f32 x0, y0, x1, y1;
    text_box(t, &x0, &y0, &x1, &y1);
    return x0 >= r->x + pad - 0.01f && x1 <= r->x + r->w - pad + 0.01f &&
           y0 >= r->y + pad - 0.01f && y1 <= r->y + r->h - pad + 0.01f;
}

static bool rects_apart(const MermaidItem *a, const MermaidItem *b, f32 gap) {
    return a->x + a->w + gap <= b->x + 0.01f || b->x + b->w + gap <= a->x + 0.01f ||
           a->y + a->h + gap <= b->y + 0.01f || b->y + b->h + gap <= a->y + 0.01f;
}

// The rectangles filled with this paint, at most `cap`; their count.
static u32 rects_of(const MermaidScene *s, u8 tone, f32 alpha, const MermaidItem **out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == tone &&
            (alpha < 0 || fabsf(it->fill.alpha - alpha) < 0.001f))
            out[n++] = it;
    }
    return n;
}

// Every text in exactly one of the boxes, `pad` in from its sides, and the boxes `gap` apart.
static bool texts_in_boxes(const MermaidScene *s, const MermaidItem **boxes, u32 n, f32 pad,
                           f32 gap) {
    for (u32 i = 0; i < n; i++)
        for (u32 k = i + 1; k < n; k++)
            if (!rects_apart(boxes[i], boxes[k], gap)) return false;
    for (u32 i = 0; i < s->item_count; i++) {
        if (s->items[i].kind != MERMAID_ITEM_TEXT) continue;
        u32 in = 0;
        for (u32 k = 0; k < n; k++) in += text_in(&s->items[i], boxes[k], pad);
        if (in != 1) return false;
    }
    return true;
}

// The rectangle that is drawn last with this tone as its fill and at least this size.
static const MermaidItem *rect_filled(const MermaidScene *s, u8 tone, u32 nth) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == tone && nth-- == 0) return it;
    }
    return NULL;
}

// --- kanban ---------------------------------------------------------------------------------

static const char *k_board = "kanban\n"
                             "  Todo\n"
                             "    [Create Documentation]\n"
                             "    docs[Create Blog]\n"
                             "  id1[In progress]\n"
                             "    id6[Create renderer]\n"
                             "  id11[Done]\n"
                             "    id4[Parsing tests]@{ ticket: MC-2038, assigned: 'K.Sveidqvist', "
                             "priority: 'Very High' }\n"
                             "    id5[define getData]@{ priority: 'High' }\n"
                             "    id7[Low one]@{ priority: 'Low' }\n";

TEST(mermaid_kanban_columns_side_by_side_and_cards_under_them) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_board, &s));
    CHECK(!strcmp(s.kind, "kanban"));
    const MermaidItem *todo = text_item(&s, "Todo"), *prog = text_item(&s, "In progress"),
                      *done = text_item(&s, "Done");
    CHECK(todo && prog && done);
    if (todo && prog && done) {
        CHECK(text_x(todo) < text_x(prog));
        CHECK(text_x(prog) < text_x(done));
        CHECK_EQ(todo->y, done->y);
        CHECK(todo->font & MERMAID_BOLD);
        const MermaidItem *doc = text_item(&s, "Create Documentation"),
                          *blog = text_item(&s, "Create Blog"),
                          *render = text_item(&s, "Create renderer");
        CHECK(doc && blog && render);
        if (doc && blog && render) {
            CHECK(doc->y > todo->y);
            CHECK(blog->y > doc->y);
            CHECK(fabsf(text_x(doc) - text_x(todo)) < 200);
            CHECK(text_x(render) > text_x(todo) && text_x(render) < text_x(done));
        }
    }
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_kanban_cards_lie_in_their_columns_apart) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_board, &s));
    const MermaidItem *cols[8], *cards[16];
    u32 nc = 0, nk = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT) continue;
        if (it->fill.tone == MERMAID_TONE_SERIES && nc < 8) cols[nc++] = it;
        if (it->fill.tone == MERMAID_TONE_PAGE && it->stroke_w > 0 && nk < 16) cards[nk++] = it;
    }
    CHECK_EQ(nc, 3);
    CHECK_EQ(nk, 6);
    for (u32 i = 0; i + 1 < nc; i++) {
        CHECK(cols[i]->x + cols[i]->w + 4 <= cols[i + 1]->x);
        CHECK_EQ(cols[i]->y, cols[i + 1]->y);
        CHECK_EQ(cols[i]->h, cols[i + 1]->h);
    }
    // Each card in one column, under its title, apart from the others and in order.
    for (u32 k = 0; k < nk; k++) {
        u32 in = 0;
        for (u32 i = 0; i < nc; i++)
            if (cards[k]->x >= cols[i]->x + 4 &&
                cards[k]->x + cards[k]->w <= cols[i]->x + cols[i]->w - 4 &&
                cards[k]->y >= cols[i]->y + 32 &&
                cards[k]->y + cards[k]->h <= cols[i]->y + cols[i]->h - 4)
                in++;
        CHECK_EQ(in, 1);
        for (u32 j = k + 1; j < nk; j++) CHECK(rects_apart(cards[k], cards[j], 4));
        if (k && cards[k]->x == cards[k - 1]->x) CHECK(cards[k]->y > cards[k - 1]->y);
    }
    // Every text of a card in its card, a little in from its sides; titles above the cards.
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *t = &s.items[i];
        if (t->kind != MERMAID_ITEM_TEXT || (t->font & MERMAID_BOLD)) continue;
        u32 in = 0;
        for (u32 k = 0; k < nk; k++) in += text_in(t, cards[k], 4);
        CHECK_EQ(in, 1);
    }
    // A stripe runs down the left edge of its card.
    const MermaidItem *stripe = rect_filled(&s, MERMAID_TONE_BAD, 0);
    bool on_card = false;
    for (u32 k = 0; stripe && k < nk; k++)
        on_card |= stripe->x == cards[k]->x && stripe->y == cards[k]->y && stripe->h == cards[k]->h;
    CHECK(on_card);
    CHECK(texts_apart(&s));
    arena_free(a);
}

TEST(mermaid_kanban_wrapping_keeps_lines_full_and_cuts_long_words) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "kanban\n"
               "  Todo\n"
               "    c[alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu]\n"
               "    w[Supercalifragilisticexpialidocious_and_then_some_more_letters]\n"
               "    e[]\n",
               &s));
    const MermaidItem *cards[4];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 4; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_PAGE &&
            s.items[i].stroke_w > 0)
            cards[n++] = &s.items[i];
    CHECK_EQ(n, 3);
    const MermaidItem *lines[16];
    u32 count = 0;
    for (u32 i = 0; i < s.item_count && count < 16; i++)
        if (s.items[i].kind == MERMAID_ITEM_TEXT && s.items[i].align == MERMAID_LEFT)
            lines[count++] = &s.items[i];
    CHECK(count >= 6);
    // The lines of the first card, in order down it, each as full as the next word allows.
    Str words = S("alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu");
    usize at = 0;
    u32 k = 0;
    for (; k < count && lines[k]->x == lines[0]->x && at < words.len; k++) {
        CHECK(str_eq(lines[k]->text, str_sub(words, at, MIN(words.len, at + lines[k]->text.len))));
        if (k) CHECK_EQ(lines[k]->y, lines[k - 1]->y + 16);
        at += lines[k]->text.len;
        if (at < words.len) {
            CHECK(words.ptr[at] == ' ');
            usize next = at + 1;
            while (next < words.len && words.ptr[next] != ' ') next++;
            CHECK((f32)(next - at + lines[k]->text.len) * 8 > cards[0]->w - 16);
            at++;
        }
    }
    CHECK_EQ(at, words.len);
    CHECK(k >= 3);
    // The long word in pieces that fit, which put together give it back.
    Str word = S("Supercalifragilisticexpialidocious_and_then_some_more_letters");
    usize got = 0;
    for (; k < count && got < word.len; k++) {
        CHECK(lines[k]->w <= cards[1]->w - 16);
        CHECK(str_eq(lines[k]->text, str_sub(word, got, MIN(word.len, got + lines[k]->text.len))));
        got += lines[k]->text.len;
    }
    CHECK_EQ(got, word.len);
    for (u32 i = 0; i < count; i++) {
        u32 in = 0;
        for (u32 c = 0; c < n; c++) in += text_in(lines[i], cards[c], 4);
        CHECK_EQ(in, 1);
    }
    // A card with no text keeps an id's place: as tall as a card of one line.
    CHECK_EQ(cards[2]->h, 32);
    CHECK(texts_apart(&s));
    arena_free(a);
}

TEST(mermaid_kanban_column_widths_and_heights) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Narrow texts: the narrowest column; an empty column as tall as the others.
    CHECK(draw(a, "kanban\n  A\n    x[a]\n    y[b]@{ ticket: T }\n  B\n", &s));
    const MermaidItem *cols[2];
    CHECK_EQ(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 2), 2);
    CHECK_EQ(cols[0]->w, 16 * 8);
    CHECK_EQ(cols[1]->h, cols[0]->h);
    // Two cards of 32 and 48, with 8 between them and after a head of 32, and 8 below.
    CHECK_EQ(cols[0]->h, 32 + 32 + 8 + 48 + 8 + 8);
    CHECK(cols[1]->x >= cols[0]->x + cols[0]->w + 8);
    const MermaidItem *title = text_item(&s, "A");
    CHECK(title && title->y == 8 && text_x(title) == cols[0]->x + cols[0]->w * 0.5f);
    // A long ticket and assignee widen the column, and stay apart.
    CHECK(
        draw(a, "kanban\n  A\n    x[a]@{ ticket: 'T-12345', assigned: \"Somebody Long\" }\n", &s));
    CHECK_EQ(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 2), 1);
    CHECK_EQ(cols[0]->w, 7 * 8 + 13 * 8 + 2 * 8 + 2 * 8 + 2 * 8);
    CHECK(texts_apart(&s));
    CHECK(text_item(&s, "Somebody Long") != NULL);
    const MermaidItem *ticket = text_item(&s, "T-12345");
    CHECK(ticket && ticket->x == cols[0]->x + 16 && ticket->font == 0);
    // An assignee alone, at the right.
    CHECK(draw(a, "kanban\n  A\n    x[a]@{ assigned: ann }\n", &s));
    const MermaidItem *ann = text_item(&s, "ann"), *card = rect_filled(&s, MERMAID_TONE_PAGE, 0);
    CHECK(ann && card && ann->align == MERMAID_RIGHT && ann->x == card->x + card->w - 8);
    CHECK(card && card->h == 48 && card->stroke_w == 1);
    // A very long title: the widest column.
    CHECK(draw(a, "kanban\n  A very long title for a column that goes on and on\n", &s));
    CHECK_EQ(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 2), 1);
    CHECK_EQ(cols[0]->w, 30 * 8);
    arena_free(a);
}

TEST(mermaid_kanban_priorities_quotes_and_limits) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "kanban\n  accTitle: board\n  title\n    a[x]@{ priority: 'Low' }\n"
               "    b[y]@{ priority: \"Very Low\", assigned: \"'odd'\" }\n"
               "    c(round)\n    d[]\n",
               &s));
    CHECK(text_item(&s, "title") != NULL); // a column, not the diagram's title
    CHECK(text_item(&s, "board") == NULL);
    CHECK(text_item(&s, "'odd'") != NULL);
    CHECK(text_item(&s, "round") != NULL);
    CHECK(text_item(&s, "d") != NULL); // empty brackets: the id is shown
    u32 low = 0, very_low = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_EDGE) continue;
        low += it->fill.alpha == 1;
        very_low += it->fill.alpha < 1;
        CHECK(it->w == 4 && it->radius == 2);
    }
    CHECK(low == 1 && very_low == 1);
    CHECK(!draw(a, "kanban\n  A\n    a[x]@{ : v }\n", &s));
    CHECK(!draw(a, "kanban\n  A\n    a(\n", &s));
    CHECK(!draw(a, "kanban\n  accTitle: only\n", &s));
    CHECK(draw(a, "kanban\n  A\n    a[x]@{ ticket: T,, }\n", &s));
    // 64 columns are drawn, not 65; 400 cards, not 401.
    char *text = arena_push(a, 64 * 1024, 1);
    usize n = (usize)snprintf(text, 64 * 1024, "kanban\n");
    for (u32 i = 0; i < 64; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, " c%u\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, " c64\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "kanban\n A\n");
    for (u32 i = 0; i < 400; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "  k%u\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "  k400\n");
    CHECK(!draw(a, text, &s));
    arena_free(a);
}

TEST(mermaid_kanban_card_metadata_and_priority) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_board, &s));
    const MermaidItem *ticket = text_item(&s, "MC-2038"), *who = text_item(&s, "K.Sveidqvist"),
                      *card = text_item(&s, "Parsing tests");
    CHECK(ticket && who && card);
    if (ticket && who && card) {
        CHECK(ticket->y == who->y);
        CHECK(ticket->y > card->y);
        CHECK(text_x(ticket) < text_x(who));
        CHECK(ticket->fill.tone == MERMAID_TONE_DIM);
    }
    // One stripe per priority, in its tone.
    CHECK(rect_filled(&s, MERMAID_TONE_BAD, 0) != NULL);
    CHECK(rect_filled(&s, MERMAID_TONE_BAD, 1) == NULL);
    CHECK(rect_filled(&s, MERMAID_TONE_WARN, 0) != NULL);
    u32 stripes = 0;
    for (u32 i = 0; i < s.item_count; i++)
        stripes +=
            s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_EDGE;
    CHECK_EQ(stripes, 1);
    const MermaidItem *stripe = rect_filled(&s, MERMAID_TONE_BAD, 0);
    if (stripe && card) {
        CHECK(stripe->x < card->x);
        CHECK(stripe->w < 8);
    }
    arena_free(a);
}

TEST(mermaid_kanban_wraps_long_cards_and_equal_columns) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "kanban\n"
               "  A\n"
               "    c[one two three four five six seven eight nine ten eleven twelve thirteen "
               "fourteen fifteen]\n"
               "  B\n"
               "    d[x]\n",
               &s));
    // Wrapped between words, every line inside the card.
    u32 lines = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_TEXT || it->align != MERMAID_LEFT) continue;
        lines++;
        CHECK(it->text.ptr[0] != ' ' && it->text.ptr[it->text.len - 1] != ' ');
        CHECK(it->w <= 30 * 8);
    }
    CHECK(lines >= 4); // three lines of c, one of d
    CHECK(text_item(&s, "x") != NULL);
    CHECK(text_count(&s, "B") == 1);
    // The columns are as tall as each other.
    const MermaidItem *col_a = NULL, *col_b = NULL;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_SERIES) continue;
        if (!col_a)
            col_a = it;
        else
            col_b = it;
    }
    CHECK(col_a && col_b);
    if (col_a && col_b) {
        CHECK_EQ(col_a->h, col_b->h);
        CHECK_EQ(col_a->w, col_b->w);
        CHECK(col_a->fill.series != col_b->fill.series);
    }
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_kanban_exact_sizes_texts_and_strokes) {
    Arena *a = arena_new(0);
    MermaidScene s;
    const MermaidItem *cols[3], *cards[4];
    // The second column's title and the second card are the widest: each widens the columns.
    CHECK(draw(a, "kanban\n  A\n    x[a]\n  A title of 24 letters...\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 3) == 2 && cols[0]->w == 24 * 8 + 16);
    CHECK(draw(a, "kanban\n  A\n    x[a]\n    y[A card of 22 letters..]\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 3) == 1 && cols[0]->w == 22 * 8 + 32);
    // Cards 8 in from the column, 12 from each other (half a line, rounded) and columns 12
    // apart (half a gap).
    CHECK(draw(a, "kanban\n  A\n    x[a]\n    y[b]\n  B\n    z[c]\n", &s));
    CHECK_EQ(rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4), 3);
    CHECK_EQ(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 3), 2);
    if (rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4) == 3) {
        CHECK(cards[0]->x == cols[0]->x + 8 && cards[0]->w == 128 - 16);
        CHECK(cards[1]->y == cards[0]->y + cards[0]->h + 8);
        CHECK(cols[1]->x == cols[0]->x + 128 + 12);
        CHECK(fabsf(cards[0]->radius - 5 * 0.6f) < 0.001f && cols[0]->radius == 5);
    }
    // A ticket on a card's first line alone, the metadata read with or without spaces.
    CHECK(draw(a, "kanban\n  A\n    x[Card]@{ticket:'T<br>2',assigned:bo}\n", &s));
    CHECK(text_item(&s, "T") && text_item(&s, "bo") && text_item(&s, "Card"));
    CHECK(text_item(&s, "bo") && text_item(&s, "bo")->font == 0);
    CHECK(text_item(&s, "Card") && text_item(&s, "Card")->font == 0);
    CHECK(draw(a, "kanban\n  A\n    Card@{ticket: ''}\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4) == 1 && cards[0]->h == 32);
    CHECK(text_item(&s, "Card") && !text_item(&s, "''"));
    CHECK(draw(a, "kanban\n  A\n    x@{ ticket: \"'\" }\n", &s));
    CHECK(text_item(&s, "'") != NULL);
    // Only a ticket: no room between it and an assignee.
    CHECK(draw(a, "kanban\n  A\n    x[a]@{ ticket: 'A ticket of 20 chars' }\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 3) == 1 && cols[0]->w == 20 * 8 + 32);
    // A text exactly as wide as the room keeps one line; a letter more wraps.
    CHECK(draw(a, "kanban\n  A\n    x[abcdefghijklm opqrstuvwxyz]\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4) == 1 && cards[0]->h == 32);
    CHECK(draw(a, "kanban\n  A\n    x[abcdefghijklm opqrstuvwxyz!]\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4) == 1 && cards[0]->h == 48);
    CHECK(text_item(&s, "abcdefghijklm") && text_item(&s, "opqrstuvwxyz!"));
    // An empty line of a text keeps its room; spaces before a line are not drawn.
    CHECK(draw(a, "kanban\n  A\n    x[\"one<br><br>  two\"]\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4) == 1 && cards[0]->h == 3 * 16 + 16);
    CHECK(text_item(&s, "one") && text_item(&s, "two"));
    // ((round)) is read as a circle's text, not as (round) in brackets.
    CHECK(draw(a, "kanban\n  A\n    x((round))\n", &s));
    CHECK(text_item(&s, "round") != NULL);
    // Thick lines with a large font: thin is a thirteenth of a line.
    MermaidMetrics big = {40, 90, 24};
    CHECK(mermaid_draw(a, str_from_cstr("kanban\n  A\n    x[a]@{ priority: 'High' }\n"), big, &s));
    CHECK(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 3) == 1 && cols[0]->stroke_w == 7);
    CHECK(rects_of(&s, MERMAID_TONE_PAGE, -1, cards, 4) == 1 && cards[0]->stroke_w == 7);
    CHECK(cols[0]->radius == 27 && cols[0]->w == 16 * 40);
    CHECK(cards[0]->y == 180 && cards[0]->h == 90 + 80);
    const MermaidItem *stripe = rect_filled(&s, MERMAID_TONE_WARN, 0);
    CHECK(stripe && stripe->w == 18 && stripe->radius == 9 && stripe->stroke_w == 0);
    MermaidMetrics tiny = {4, 8, 4};
    CHECK(mermaid_draw(a, str_from_cstr("kanban\n  A\n    x[a]@{ priority: 'High' }\n  B\n"), tiny,
                       &s));
    stripe = rect_filled(&s, MERMAID_TONE_WARN, 0);
    CHECK(stripe && stripe->w == 3);
    CHECK(rects_of(&s, MERMAID_TONE_SERIES, -1, cols, 3) == 2 && cols[0]->stroke_w == 1);
    CHECK(cols[1]->x == cols[0]->x + cols[0]->w + 4);
    // Metadata on a later column, or a card whose metadata does not end the line.
    CHECK(!draw(a, "kanban\n  A\n    a\n  B@{ ticket: 1 }\n", &s));
    CHECK(!draw(a, "kanban\n  A\n    a@{ ticket: 1 } x\n", &s));
    CHECK(!draw(a, "kanban\n  A\n    @{ ticket: 1 }\n", &s));
    arena_free(a);
}

TEST(mermaid_kanban_refuses_what_is_malformed) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(!draw(a, "kanban\n", &s));
    CHECK(!draw(a, "kanban\n  Todo\n    a[open\n", &s));
    CHECK(!draw(a, "kanban\n  Todo@{ ticket: 1 }\n    a\n", &s));
    CHECK(!draw(a, "kanban\n  Todo\n    a[x]@{ ticket }\n", &s));
    CHECK(!draw(a, "kanban\n  Todo\n    a[x]@{ ticket: 'open }\n", &s));
    CHECK(!draw(a, "kanban extra\n  Todo\n", &s));
    // Refused even with a title to show.
    CHECK(!draw(a, "---\ntitle: T\n---\nkanban extra\n  Todo\n", &s));
    CHECK(!draw(a, "---\ntitle: T\n---\nkanban\n  accTitle: x\n", &s));
    CHECK(!draw(a, "---\ntitle: T\n---\nkanban\n  Todo\n    a[x\n", &s));
    // Keys not known and an unknown priority are passed over.
    CHECK(draw(a, "kanban\n  Todo\n    a[x]@{ icon: 'x', priority: 'Urgent' }\n", &s));
    CHECK(rect_filled(&s, MERMAID_TONE_BAD, 0) == NULL);
    arena_free(a);
}

// --- mindmap --------------------------------------------------------------------------------

TEST(mermaid_mindmap_branches_on_both_sides_of_the_root) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "mindmap\n"
               "  root((mindmap))\n"
               "    Origins\n"
               "      Long history\n"
               "      ::icon(fa fa-book)\n"
               "      Popularisation\n"
               "        British popular psychology author Tony Buzan\n"
               "    Research\n"
               "      On effectiveness<br/>and features\n"
               "    Tools\n"
               "      Pen and paper\n"
               "    Uses\n"
               "      Creative techniques\n",
               &s));
    CHECK(!strcmp(s.kind, "mindmap"));
    const MermaidItem *root = text_item(&s, "mindmap"), *origins = text_item(&s, "Origins"),
                      *research = text_item(&s, "Research"), *tools = text_item(&s, "Tools"),
                      *uses = text_item(&s, "Uses"), *history = text_item(&s, "Long history");
    CHECK(root && origins && research && tools && uses && history);
    if (root && origins && research && tools && uses && history) {
        CHECK(root->font & MERMAID_BOLD);
        u32 right = (text_x(origins) > text_x(root)) + (text_x(research) > text_x(root)) +
                    (text_x(tools) > text_x(root)) + (text_x(uses) > text_x(root));
        CHECK(right >= 1 && right <= 3);
        // The first child is on the right; a grandchild further out than its parent.
        CHECK(text_x(origins) > text_x(root));
        CHECK(text_x(history) > text_x(origins));
    }
    CHECK(text_item(&s, "On effectiveness") && text_item(&s, "and features"));
    CHECK(text_count(&s, "fa fa-book") == 0);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_mindmap_nodes_lie_apart_and_hold_their_texts) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "mindmap\n"
               "  root((Root))\n"
               "    A[First]\n"
               "      A1(one)\n"
               "      A2[two words here]\n"
               "        A21\n"
               "    B(Second)\n"
               "      B1\n"
               "      B2\n"
               "      B3\n"
               "    C[Third]\n"
               "    D[Fourth<br>line]\n",
               &s));
    const MermaidItem *boxes[16];
    u32 n = rects_of(&s, MERMAID_TONE_SERIES, 0.3f, boxes, 16);
    n += rects_of(&s, MERMAID_TONE_EDGE, 0.3f, boxes + n, 16 - n);
    CHECK_EQ(n, 11);
    CHECK(texts_in_boxes(&s, boxes, n, 4, 6));
    CHECK(texts_apart(&s));
    // Every link starts at its parent and ends at the side of its child that faces it.
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count != 24) continue;
        MermaidPoint p0 = s.points[it->first], p1 = s.points[it->first + 23];
        u32 starts = 0, ends = 0;
        for (u32 k = 0; k < n; k++) {
            const MermaidItem *b = boxes[k];
            starts += p0.x >= b->x - 0.5f && p0.x <= b->x + b->w + 0.5f &&
                      fabsf(p0.y - (b->y + b->h * 0.5f)) < 0.5f;
            ends += (fabsf(p1.x - b->x) < 0.5f || fabsf(p1.x - b->x - b->w) < 0.5f) &&
                    fabsf(p1.y - (b->y + b->h * 0.5f)) < 0.5f;
        }
        CHECK_EQ(starts, 1);
        CHECK_EQ(ends, 1);
    }
    CHECK(inside(&s));
    arena_free(a);
}

// The links of a mind map, in the order drawn (that of the children).
static u32 mind_links(const MermaidScene *s, const MermaidItem **out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++)
        if (s->items[i].kind == MERMAID_ITEM_LINE && s->items[i].count == 24)
            out[n++] = &s->items[i];
    return n;
}

// The rectangle drawn with a stroke that holds a text: a node's outline.
static const MermaidItem *outline_of(const MermaidScene *s, const MermaidItem *t) {
    const MermaidItem *found = NULL;
    for (u32 i = 0; t && i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->fill.alpha == 0.3f && text_in(t, it, 0))
            found = it;
    }
    return found;
}

TEST(mermaid_mindmap_node_sizes_and_outlines) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(
        a, "mindmap\n  r[Root]\n    q[abcd]\n    o(abcd)\n    c((ab))\n    d[x]\n    Plain\n", &s));
    const MermaidItem *root = outline_of(&s, text_item(&s, "Root")),
                      *sq = outline_of(&s, text_item(&s, "abcd")),
                      *circle = outline_of(&s, text_item(&s, "ab")),
                      *tiny = outline_of(&s, text_item(&s, "x")),
                      *plain = outline_of(&s, text_item(&s, "Plain"));
    CHECK(root && sq && circle && tiny && plain);
    if (root && sq && circle && tiny && plain) {
        CHECK(root->w == 4 * 8 + 24 && root->h == 16 + 12.8f && root->radius == 0);
        CHECK(root->fill.tone == MERMAID_TONE_EDGE && root->stroke.tone == MERMAID_TONE_EDGE);
        CHECK(root->stroke_w == 1.5f && root->stroke.alpha == 1);
        CHECK(sq->w == 4 * 8 + 24 && sq->radius == 0 && sq->fill.tone == MERMAID_TONE_SERIES);
        CHECK(fabsf(circle->w - (sqrtf(16 * 16 + 16 * 16) + 8)) < 0.01f);
        CHECK(circle->h == circle->w && circle->radius == circle->w * 0.5f);
        CHECK(tiny->w == 2 * 8 + 24); // never narrower than two characters
        CHECK(plain->stroke_w == 0);
        CHECK(sq->fill.series == 0 && circle->fill.series == 2 && plain->fill.series == 4);
    }
    const MermaidItem *rounded = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.series == 1 &&
            s.items[i].fill.alpha == 0.3f)
            rounded = &s.items[i];
    CHECK(rounded && rounded->radius == rounded->h * 0.35f);
    // The plain node is underlined, across its width, in its branch's color.
    bool line = false;
    for (u32 i = 0; plain && i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count != 2) continue;
        MermaidPoint p0 = s.points[it->first], p1 = s.points[it->first + 1];
        line |= p0.x == plain->x && p1.x == plain->x + plain->w && p0.y == plain->y + plain->h &&
                p1.y == p0.y && it->stroke_w == 2.5f && it->stroke.series == 4 &&
                it->stroke.alpha == 1;
    }
    CHECK(line);
    // Under every node the page, so that links do not show through.
    u32 pages = 0;
    for (u32 i = 0; i < s.item_count; i++)
        pages += s.items[i].kind == MERMAID_ITEM_RECT &&
                 s.items[i].fill.tone == MERMAID_TONE_PAGE && s.items[i].stroke_w == 0;
    CHECK_EQ(pages, 6);
    CHECK(text_item(&s, "Root")->font == MERMAID_BOLD && text_item(&s, "x")->font == 0);
    arena_free(a);
}

TEST(mermaid_mindmap_hexagon_bang_and_cloud_outlines) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "mindmap\n  h{{abcd}}\n    b))ab((\n    c)ab(\n", &s));
    const MermaidItem *hex[2];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 2; i++)
        if (s.items[i].kind == MERMAID_ITEM_POLYGON && s.items[i].count == 6)
            hex[n++] = &s.items[i];
    CHECK_EQ(n, 2);
    if (n == 2) {
        CHECK(hex[0]->fill.tone == MERMAID_TONE_PAGE && hex[1]->stroke_w == 1.5f);
        const MermaidPoint *p = &s.points[hex[1]->first];
        f32 h = 16 + 16, w = 32 + 16 + 16, d = h * 0.5f;
        CHECK(fabsf(p[1].x - p[0].x - (w - 2 * d)) < 0.01f && p[0].y == p[1].y);
        CHECK(fabsf(p[2].x - p[0].x - (w - d)) < 0.01f && fabsf(p[2].y - p[0].y - d) < 0.01f);
        CHECK(p[3].x == p[1].x && fabsf(p[3].y - p[0].y - h) < 0.01f && p[4].x == p[0].x &&
              p[4].y == p[3].y);
        CHECK(fabsf(p[0].x - p[5].x - d) < 0.01f && p[5].y == p[2].y);
        const MermaidItem *t = text_item(&s, "abcd");
        CHECK(t && fabsf(t->x - (p[0].x - d + w * 0.5f)) < 0.01f &&
              fabsf(t->y - (p[2].y - 8)) < 0.01f);
    }
    // Bang and cloud: a fan from the middle, page then fill, and a closed outline whose points
    // spike out and in, or bulge.
    u32 fans = 0, rings = 0;
    MermaidPoint centres[4];
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_POLYGON && it->count == 98 && fans < 4) {
            centres[fans++] = s.points[it->first];
            CHECK(it->fill.tone == (fans % 2 ? MERMAID_TONE_PAGE : MERMAID_TONE_SERIES));
        }
        if (it->kind != MERMAID_ITEM_LINE || it->count != 97 || fans < 2 * rings + 1) continue;
        const MermaidPoint *p = &s.points[it->first];
        CHECK(fabsf(p[0].x - p[96].x) < 0.01f && fabsf(p[0].y - p[96].y) < 0.01f);
        CHECK(it->stroke_w == 1.5f && it->stroke.tone == MERMAID_TONE_SERIES);
        // Each point's distance from the middle, as a part of the radii.
        f32 cx = centres[2 * rings].x, cy = centres[2 * rings].y, rx = 26, ry = 24;
        rings++;
        const MermaidItem *t = text_item(&s, "ab");
        CHECK(t && fabsf(cy - (t->y + 8)) < 30);
        f32 r0 = hypotf((p[0].x - cx) / rx, (p[0].y - cy) / ry);
        f32 r1 = hypotf((p[1].x - cx) / rx, (p[1].y - cy) / ry);
        f32 r2 = hypotf((p[2].x - cx) / rx, (p[2].y - cy) / ry);
        if (rings == 1) { // the bang: every other point in
            CHECK(fabsf(r0 - 1) < 0.01f && fabsf(r1 - 0.82f) < 0.01f && fabsf(r2 - 1) < 0.01f);
        } else { // the cloud: between 0.88 and 1, not round
            CHECK(r0 > 0.87f && r0 < 0.89f && r2 > r0);
        }
    }
    CHECK_EQ(fans, 4);
    CHECK_EQ(rings, 2);
    arena_free(a);
}

TEST(mermaid_mindmap_layout_gaps_centres_and_sides) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "mindmap\n  R[Root]\n    A[A]\n      A1[A1]\n      A2[A2]\n      A3[A3]\n    B[B]\n"
               "    C[C]\n    D[D]\n",
               &s));
    const MermaidItem *r = outline_of(&s, text_item(&s, "Root")),
                      *na = outline_of(&s, text_item(&s, "A")),
                      *nb = outline_of(&s, text_item(&s, "B")),
                      *nc = outline_of(&s, text_item(&s, "C")),
                      *nd = outline_of(&s, text_item(&s, "D")),
                      *a1 = outline_of(&s, text_item(&s, "A1")),
                      *a2 = outline_of(&s, text_item(&s, "A2")),
                      *a3 = outline_of(&s, text_item(&s, "A3"));
    CHECK(r && na && nb && nc && nd && a1 && a2 && a3);
    if (!(r && na && nb && nc && nd && a1 && a2 && a3)) {
        arena_free(a);
        return;
    }
    f32 hgap = 38.4f, vgap = 10;
    // A (tall with its children) alone on the right; B, C and D on the left, read bottom up.
    CHECK(fabsf(na->x - (r->x + r->w + hgap)) < 0.01f);
    CHECK(fabsf(nb->x + nb->w - (r->x - hgap)) < 0.01f && nc->x + nc->w == nb->x + nb->w &&
          nd->x + nd->w == nb->x + nb->w);
    CHECK(nd->y < nc->y && nc->y < nb->y);
    CHECK(fabsf(nc->y - (nd->y + nd->h) - vgap) < 0.01f);
    CHECK(fabsf((nb->y + nb->h * 0.5f + nd->y + nd->h * 0.5f) * 0.5f - (r->y + r->h * 0.5f)) <
          0.01f);
    // A's children: one column, spaced, A centred on them.
    CHECK(fabsf(a1->x - (na->x + na->w + hgap)) < 0.01f && a2->x == a1->x && a3->x == a1->x);
    CHECK(fabsf(a2->y - (a1->y + a1->h) - vgap) < 0.01f &&
          fabsf(a3->y - (a2->y + a2->h) - vgap) < 0.01f);
    CHECK(fabsf(a2->y + a2->h * 0.5f - (na->y + na->h * 0.5f)) < 0.01f);
    CHECK(fabsf(na->y + na->h * 0.5f - (r->y + r->h * 0.5f)) < 0.01f);
    // Links: from the root's inside, from a parent's side, into the child's near side; curves
    // level at both ends, thinner further out.
    const MermaidItem *links[8];
    CHECK_EQ(mind_links(&s, links, 8), 7);
    const MermaidPoint *p = &s.points[links[0]->first]; // R-A
    CHECK(fabsf(p[0].x - (r->x + r->w * 0.85f)) < 0.01f && fabsf(p[23].x - na->x) < 0.01f);
    CHECK(fabsf(p[1].y - p[0].y) < 0.01f && fabsf(p[22].y - p[23].y) < 0.5f);
    CHECK(fabsf(p[0].y - (r->y + r->h * 0.5f)) < 0.01f &&
          fabsf(p[23].y - (na->y + na->h * 0.5f)) < 0.01f);
    CHECK(fabsf(p[12].x - (p[0].x + p[23].x) * 0.5f) < 3);
    const MermaidPoint *q = &s.points[links[1]->first]; // A-A1
    CHECK(fabsf(q[0].x - (na->x + na->w)) < 0.01f && fabsf(q[23].x - a1->x) < 0.01f);
    const MermaidPoint *l = &s.points[links[4]->first]; // R-B, to the left
    CHECK(fabsf(l[0].x - (r->x + r->w * 0.15f)) < 0.01f &&
          fabsf(l[23].x - (nb->x + nb->w)) < 0.01f);
    CHECK(links[0]->stroke_w == 4 && links[1]->stroke_w == 3 && links[4]->stroke_w == 4);
    CHECK(links[1]->stroke.series == links[0]->stroke.series && links[1]->stroke.alpha == 1);
    CHECK(links[0]->stroke.series == 0 && links[4]->stroke.series == 1);
    arena_free(a);
}

TEST(mermaid_mindmap_thin_links_deep_down_and_wrapping) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "mindmap\n  R\n    A\n      B\n        C\n          D\n            "
               "alpha beta gamma delta epsilon zeta eta theta iota kappa\n",
               &s));
    const MermaidItem *links[8];
    CHECK_EQ(mind_links(&s, links, 8), 5);
    CHECK(links[2]->stroke_w == 2 && links[3]->stroke_w == 1.2f && links[4]->stroke_w == 1.2f);
    // Wrapped at 22 characters, each line as full as the next word allows.
    const MermaidItem *l1 = text_item(&s, "alpha beta gamma delta"),
                      *l2 = text_item(&s, "epsilon zeta eta theta"),
                      *l3 = text_item(&s, "iota kappa");
    CHECK(l1 && l2 && l3 && l2->y == l1->y + 16 && l3->y == l2->y + 16 && l1->x == l3->x);
    arena_free(a);
}

TEST(mermaid_mindmap_lines_passed_over_and_limits) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "mindmap\n  accTitle: map\n  R\n    title\n    x::icon(fa fa-x)\n    :::big\n",
               &s));
    CHECK(text_item(&s, "title") && text_item(&s, "x") && !text_item(&s, "map"));
    CHECK(!draw(a, "mindmap two\n  R\n", &s));
    CHECK(!draw(a, "mindmap\n  :::big\n  R\n", &s));
    CHECK(!draw(a, "mindmap\n  accTitle: only\n", &s));
    CHECK(!draw(a, "mindmap\n  R\n    a(\n", &s));
    CHECK(draw(a, "mindmap\n  R\n    (only)\n", &s) && text_item(&s, "only"));
    // A tree 32 deep is drawn, 33 is not; 300 nodes are, 301 are not.
    char *text = arena_push(a, 64 * 1024, 1);
    usize n = (usize)snprintf(text, 64 * 1024, "mindmap\n");
    for (u32 d = 0; d < 32; d++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "%*sn\n", (int)d + 1, "");
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "%*sn\n", 33, "");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "mindmap\n R\n");
    for (u32 i = 0; i < 299; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "  n%u\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "  last\n");
    CHECK(!draw(a, text, &s));
    arena_free(a);
}

TEST(mermaid_mindmap_shapes) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "mindmap\n"
               "  r[Square]\n"
               "    c((Circle))\n"
               "    h{{Hexagon}}\n"
               "    b))Bang((\n"
               "    k)Cloud(\n"
               "    o(Rounded)\n"
               "    Plain text\n",
               &s));
    for (u32 i = 0; i < 6; i++) {
        const char *names[] = {"Square", "Circle", "Hexagon", "Bang", "Cloud", "Rounded"};
        CHECK(text_item(&s, names[i]) != NULL);
    }
    CHECK(text_item(&s, "Plain text") != NULL);
    // A circle is a rectangle rounded by half its side; the hexagon has six corners; bang and
    // cloud are fans with an outline.
    bool circle = false, hexagon = false;
    u32 fans = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->w == it->h && it->radius == it->w * 0.5f &&
            it->stroke_w > 0)
            circle = true;
        if (it->kind == MERMAID_ITEM_POLYGON && it->count == 6) hexagon = true;
        if (it->kind == MERMAID_ITEM_POLYGON && it->count > 50 && it->stroke_w == 0) fans++;
    }
    CHECK(circle);
    CHECK(hexagon);
    CHECK_EQ(fans, 4); // the page and the fill under each of the two
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_mindmap_branch_colors_and_thinner_links_away_from_root) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "mindmap\n  R\n    A\n      A1\n    B\n      B1\n", &s));
    const MermaidItem *links[4];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 4; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 24)
            links[n++] = &s.items[i];
    CHECK_EQ(n, 4);
    if (n == 4) {
        // In order: R-A, A-A1, R-B, B-B1.
        CHECK(links[0]->stroke.tone == MERMAID_TONE_SERIES);
        CHECK_EQ(links[0]->stroke.series, links[1]->stroke.series);
        CHECK(links[0]->stroke.series != links[2]->stroke.series);
        CHECK(links[0]->stroke_w > links[1]->stroke_w);
        // A on the right, B on the left.
        MermaidPoint a0 = s.points[links[0]->first], a1 = s.points[links[0]->first + 23];
        MermaidPoint b0 = s.points[links[2]->first], b1 = s.points[links[2]->first + 23];
        CHECK(a1.x > a0.x);
        CHECK(b1.x < b0.x);
    }
    arena_free(a);
}

// The outline of the node whose text is `text`, as a box; false when there is none.
static bool mind_box(const MermaidScene *s, const char *text, f32 *x0, f32 *y0, f32 *x1, f32 *y1) {
    const MermaidItem *r = outline_of(s, text_item(s, text));
    if (!r) return false;
    *x0 = r->x, *y0 = r->y, *x1 = r->x + r->w, *y1 = r->y + r->h;
    return true;
}

TEST(mermaid_mindmap_wrapping_sizes_and_order_exactly) {
    Arena *a = arena_new(0);
    MermaidScene s;
    f32 x0, y0, x1, y1;
    // 22 characters on a line; one more wraps between words; a longer word is cut.
    CHECK(draw(a, "mindmap\n  r[abcdefghij klmnopqrstu]\n", &s));
    CHECK(mind_box(&s, "abcdefghij klmnopqrstu", &x0, &y0, &x1, &y1));
    CHECK(fabsf(x1 - x0 - (176 + 24)) < 0.01f && fabsf(y1 - y0 - 28.8f) < 0.01f);
    CHECK(draw(a, "mindmap\n  r[abcdefghij klmnopqrstuv]\n", &s));
    CHECK(text_item(&s, "abcdefghij") && text_item(&s, "klmnopqrstuv"));
    CHECK(mind_box(&s, "klmnopqrstuv", &x0, &y0, &x1, &y1));
    CHECK(fabsf(x1 - x0 - (96 + 24)) < 0.01f && fabsf(y1 - y0 - 44.8f) < 0.01f);
    CHECK(draw(a, "mindmap\n  r[abcdefghijklmnopqrstuvwxyz1234 x]\n", &s));
    CHECK(text_item(&s, "abcdefghijklmnopqrstuv") && text_item(&s, "wxyz1234 x"));
    // An empty line keeps its room; spaces before a line are not drawn.
    CHECK(draw(a, "mindmap\n  r[\"one<br><br>  two\"]\n", &s));
    CHECK(text_item(&s, "one") && text_item(&s, "two"));
    CHECK(mind_box(&s, "one", &x0, &y0, &x1, &y1) && fabsf(y1 - y0 - (48 + 12.8f)) < 0.01f);
    CHECK(draw(a, "mindmap\n  r[\"ab<br>abcdefgh\"]\n", &s));
    CHECK(mind_box(&s, "ab", &x0, &y0, &x1, &y1) && fabsf(x1 - x0 - (64 + 24)) < 0.01f);
    const MermaidItem *t = text_item(&s, "abcdefgh"), *u = text_item(&s, "ab");
    CHECK(t && u && fabsf(t->y - u->y - 16) < 0.01f && fabsf(t->x - u->x) < 0.01f);
    // A bang and a cloud are 1.25 times their text and four cells wide, and 1.4 times it and
    // 1.6 lines tall.
    CHECK(draw(a, "mindmap\n  b))abcd((\n", &s));
    const MermaidItem *ring = NULL, *fan = NULL;
    u32 hexes = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_LINE && it->count == 97) ring = it;
        if (it->kind == MERMAID_ITEM_POLYGON && it->count == 98) fan = it;
        hexes += it->kind == MERMAID_ITEM_POLYGON && it->count == 6;
    }
    CHECK(ring && fan && hexes == 0);
    if (ring && fan) {
        const MermaidPoint *p = &s.points[ring->first], c = s.points[fan->first];
        CHECK(fabsf(p[24].x - c.x - 36) < 0.01f && fabsf(p[24].y - c.y) < 0.01f);
        CHECK(fabsf(p[48].y - c.y - 24) < 0.01f && fabsf(p[72].x - c.x + 36) < 0.01f);
        CHECK(fabsf(p[0].y - c.y + 24) < 0.01f && fabsf(p[96].y - p[0].y) < 0.01f);
        CHECK(fabsf(s.points[fan->first + 25].x - c.x - 36) < 0.01f);
    }
    CHECK(draw(a, "mindmap\n  c)abcd(\n", &s));
    ring = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 97) ring = &s.items[i];
    CHECK(ring != NULL);
    if (ring) {
        const MermaidPoint *p = &s.points[ring->first];
        // At a quarter turn the bumps are at sin(4.5 * 90°): 0.88 + 0.12 * 0.707.
        f32 r = 0.88f + 0.12f * 0.70710678f;
        CHECK(fabsf(p[24].x - p[72].x - 72 * r) < 0.05f);
        CHECK(fabsf(p[48].y - p[0].y - (24 * 0.88f + 24)) < 0.05f);
    }
    // A hexagon draws no rectangle, its underlay no outline; a node's corners are 0.3 line.
    CHECK(draw(a, "mindmap\n  h{{abcd}}\n    Plain\n", &s));
    const MermaidItem *rects[4];
    CHECK_EQ(rects_of(&s, MERMAID_TONE_EDGE, -1, rects, 4), 0);
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_POLYGON && s.items[i].fill.tone == MERMAID_TONE_PAGE)
            CHECK(s.items[i].stroke_w == 0);
    const MermaidItem *plain = outline_of(&s, text_item(&s, "Plain"));
    CHECK(plain && plain->radius == 5);
    // Three children alike: two on the right, one on the left; six: three a side, the left
    // ones read bottom up.
    CHECK(draw(a, "mindmap\n  R\n    A\n    B\n    C\n", &s));
    f32 rx0 = 0, ry0 = 0, rx1 = 0, ry1 = 0, ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0, bx0 = 0, by0 = 0,
        bx1 = 0, by1 = 0, cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
    CHECK(mind_box(&s, "R", &rx0, &ry0, &rx1, &ry1) && mind_box(&s, "A", &ax0, &ay0, &ax1, &ay1) &&
          mind_box(&s, "B", &bx0, &by0, &bx1, &by1) && mind_box(&s, "C", &cx0, &cy0, &cx1, &cy1));
    CHECK(ax0 > rx1 && bx0 > rx1 && cx1 < rx0 && by0 > ay1);
    CHECK(draw(a, "mindmap\n  R\n    A\n    B\n    C\n    D\n    E\n    F\n", &s));
    f32 dx0 = 0, dy0 = 0, dx1 = 0, dy1 = 0, ex0 = 0, ey0 = 0, ex1 = 0, ey1 = 0, fx0 = 0, fy0 = 0,
        fx1 = 0, fy1 = 0;
    CHECK(mind_box(&s, "R", &rx0, &ry0, &rx1, &ry1) && mind_box(&s, "C", &cx0, &cy0, &cx1, &cy1) &&
          mind_box(&s, "D", &dx0, &dy0, &dx1, &dy1) && mind_box(&s, "E", &ex0, &ey0, &ex1, &ey1) &&
          mind_box(&s, "F", &fx0, &fy0, &fx1, &fy1));
    CHECK(cx0 > rx1 && dx1 < rx0 && ex1 < rx0 && fx1 < rx0);
    CHECK(fy0 < ey0 && ey0 < dy0);
    // A subtree is as tall as its children and the gaps between them: A (with two children)
    // and B under X, 10 apart.
    CHECK(draw(a, "mindmap\n  R\n    X\n      A\n        a1\n        a2\n      B\n", &s));
    CHECK(mind_box(&s, "A", &ax0, &ay0, &ax1, &ay1) && mind_box(&s, "B", &bx0, &by0, &bx1, &by1));
    f32 extent_a = 2 * 28.8f + 10;
    CHECK(fabsf((by0 + by1) * 0.5f - (ay0 + ay1) * 0.5f - (extent_a * 0.5f + 10 + 14.4f)) < 0.01f);
    // The gap between a parent and its children is four cells when the gap is small.
    MermaidMetrics close = {8, 16, 4};
    CHECK(mermaid_draw(a, str_from_cstr("mindmap\n  R\n    A\n"), close, &s));
    CHECK(mind_box(&s, "R", &rx0, &ry0, &rx1, &ry1) && mind_box(&s, "A", &ax0, &ay0, &ax1, &ay1));
    CHECK(fabsf(ax0 - rx1 - 32) < 0.01f);
    // Links go from parent to child without overshooting either end; thin is a thirteenth of
    // a line.
    MermaidMetrics big = {40, 90, 24};
    CHECK(mermaid_draw(a, str_from_cstr("mindmap\n  R\n    A\n      B\n"), big, &s));
    const MermaidItem *links[4];
    CHECK_EQ(mind_links(&s, links, 4), 2);
    if (mind_links(&s, links, 4) == 2) {
        CHECK(links[0]->stroke_w == 7 * 4 && links[1]->stroke_w == 7 * 3);
        for (u32 k = 0; k < 2; k++) {
            const MermaidPoint *p = &s.points[links[k]->first];
            for (u32 i = 1; i < 24; i++) CHECK(p[i].x >= p[i - 1].x - 0.01f);
        }
    }
    MermaidMetrics tiny = {4, 8, 4};
    CHECK(mermaid_draw(a, str_from_cstr("mindmap\n  R\n    A\n"), tiny, &s));
    CHECK(mind_links(&s, links, 4) == 1 && links[0]->stroke_w == 4);
    // Decorations: before the root, not closed, or with something after them.
    CHECK(!draw(a, "mindmap\n  ::icon(fa)\n  root\n", &s));
    CHECK(!draw(a, "mindmap\n  root\n  ::icon(fa\n", &s));
    CHECK(!draw(a, "mindmap\n  a[x ::icon(b]\n", &s));
    CHECK(!draw(a, "mindmap\n  a(c]\n", &s));
    CHECK(draw(a, "mindmap\n  r()\n", &s)); // an empty text
    CHECK(!draw(a, "---\ntitle: T\n---\nmindmap extra\n  root\n", &s));
    CHECK(!draw(a, "---\ntitle: T\n---\nmindmap\n  accTitle: x\n", &s));
    CHECK(!draw(a, "---\ntitle: T\n---\nmindmap\n  a(c]\n", &s));
    CHECK(draw(a, "mindmap\n  root\n    ::icon(fa fa-book)\n    a ::icon(x) :::big\n", &s));
    CHECK(text_item(&s, "a") != NULL);
    arena_free(a);
}

TEST(mermaid_mindmap_refuses_what_is_malformed) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(!draw(a, "mindmap\n", &s));
    CHECK(!draw(a, "mindmap\n  a\n  b\n", &s));         // two roots
    CHECK(!draw(a, "mindmap\n  ::icon(x)\n  a\n", &s)); // an icon before any node
    CHECK(!draw(a, "mindmap\n  a\n    b[open\n", &s));  // brackets that do not close
    CHECK(!draw(a, "mindmap\n  a\n    b::icon(open\n", &s));
    CHECK(draw(a, "mindmap\n  a\n    b\n    :::urgent large\n    c[C]:::big\n", &s));
    CHECK(text_item(&s, "C") != NULL);
    CHECK(text_count(&s, "urgent large") == 0);
    // A tree deeper than the limit.
    char deep[2048];
    usize n = 0;
    n += (usize)snprintf(deep + n, sizeof deep - n, "mindmap\n");
    for (u32 d = 0; d < 40; d++)
        n += (usize)snprintf(deep + n, sizeof deep - n, "%*sn%u\n", (int)d + 1, "", d);
    CHECK(!draw(a, deep, &s));
    arena_free(a);
}

// --- block ----------------------------------------------------------------------------------

TEST(mermaid_block_grid_with_columns_spans_and_spaces) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "block-beta\n"
               "  columns 3\n"
               "  a[\"A\"] b:2\n"
               "  c space d\n",
               &s));
    CHECK(!strcmp(s.kind, "block"));
    const MermaidItem *ta = text_item(&s, "A"), *tb = text_item(&s, "b"), *tc = text_item(&s, "c"),
                      *td = text_item(&s, "d");
    CHECK(ta && tb && tc && td);
    if (ta && tb && tc && td) {
        CHECK_EQ(ta->y, tb->y);
        CHECK(tc->y > ta->y);
        CHECK_EQ(tc->y, td->y);
        CHECK_EQ(text_x(ta), text_x(tc));
        // b spans the last two columns: its middle is where the space and d meet.
        CHECK(text_x(tb) > text_x(ta));
        CHECK(text_x(td) > text_x(tb));
        f32 cell = text_x(td) - text_x(tc);
        CHECK(fabsf((text_x(tb) - text_x(ta)) - cell * 0.75f) < 2);
    }
    // Three blocks of a cell and one of two: their fills.
    u32 nodes = 0;
    f32 wide = 0, narrow = 1e9f;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_NODE) continue;
        nodes++;
        wide = MAX(wide, it->w), narrow = MIN(narrow, it->w);
    }
    CHECK_EQ(nodes, 4);
    CHECK(wide > narrow * 2);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_block_blocks_lie_apart_and_hold_their_texts) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "block-beta\n"
               "  columns 4\n"
               "  a[\"First block\"] b:2 c\n"
               "  d e:3\n"
               "  f space:2 g[\"Last one<br>two lines\"]\n",
               &s));
    const MermaidItem *boxes[16];
    u32 n = rects_of(&s, MERMAID_TONE_NODE, -1, boxes, 16);
    CHECK_EQ(n, 7);
    CHECK(texts_in_boxes(&s, boxes, n, 4, 4));
    // The rows and the columns line up: a, d and f start together, as do c and g.
    const MermaidItem *ta = text_item(&s, "First block"), *td = text_item(&s, "d"),
                      *tc = text_item(&s, "c"), *tg = text_item(&s, "Last one");
    CHECK(ta && td && tc && tg);
    for (u32 i = 1; i < n; i++) CHECK_EQ(boxes[i]->h, boxes[0]->h);
    f32 cell = 0;
    for (u32 i = 0; i < n; i++)
        if (cell == 0 || boxes[i]->w < cell) cell = boxes[i]->w;
    for (u32 i = 0; i < n; i++) {
        f32 spans = (boxes[i]->w + 8) / (cell + 8);
        CHECK(fabsf(spans - roundf(spans)) < 0.01f);
    }
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_block_auto_columns_and_nested_blocks) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "block\n  a b c\n", &s));
    const MermaidItem *ta = text_item(&s, "a"), *tc = text_item(&s, "c");
    CHECK(ta && tc && ta->y == tc->y && text_x(tc) > text_x(ta));
    CHECK(draw(a,
               "block-beta\n"
               "  columns 1\n"
               "  top\n"
               "  block:inner:1\n"
               "    columns 2\n"
               "    x y\n"
               "    z\n"
               "  end\n"
               "  bottom\n",
               &s));
    const MermaidItem *top = text_item(&s, "top"), *x = text_item(&s, "x"), *y = text_item(&s, "y"),
                      *z = text_item(&s, "z"), *bottom = text_item(&s, "bottom");
    CHECK(top && x && y && z && bottom);
    if (top && x && y && z && bottom) {
        CHECK(x->y > top->y && x->y == y->y && z->y > x->y && bottom->y > z->y);
        CHECK(text_x(y) > text_x(x));
        CHECK_EQ(text_x(z), text_x(x));
    }
    const MermaidItem *group = rect_filled(&s, MERMAID_TONE_GROUP, 0);
    CHECK(group != NULL);
    if (group && x && z) {
        CHECK(group->x < x->x - x->w * 0.5f);
        CHECK(group->y < x->y && group->y + group->h > z->y + z->h);
    }
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_block_shapes_arrows_and_links) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "block-beta\n"
               "  columns 4\n"
               "  d{\"Choice\"} h{{Hex}} p[/Lean/] t[/Trap\\]\n"
               "  c((Round)) cy[(Store)] arrow<[\"go\"]>(right) both<[\"\"]>(x)\n"
               "  d --> h\n"
               "  h -- \"label\" --> p\n"
               "  p -.-> t\n"
               "  c <--> cy\n",
               &s));
    CHECK(text_item(&s, "Choice") && text_item(&s, "Hex") && text_item(&s, "Lean"));
    CHECK(text_item(&s, "Trap") && text_item(&s, "Round") && text_item(&s, "Store"));
    CHECK(text_item(&s, "go") && text_item(&s, "label"));
    // Heads: three single arrows and the two of <-->; the block arrows' heads are in NODE.
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 5);
    CHECK_EQ(heads(&s, MERMAID_TONE_NODE), 3);
    bool dashed = false;
    for (u32 i = 0; i < s.item_count; i++)
        dashed |= s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].dash == MERMAID_DASHED;
    CHECK(dashed);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_block_links_meet_the_edges_of_their_blocks) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "block-beta\n  a space b\n  a --> b\n", &s));
    const MermaidItem *ta = text_item(&s, "a"), *tb = text_item(&s, "b"), *line = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE) line = &s.items[i];
    CHECK(ta && tb && line);
    if (ta && tb && line) {
        MermaidPoint p0 = s.points[line->first], p1 = s.points[line->first + line->count - 1];
        CHECK(p0.x > text_x(ta) + 8 && p1.x < text_x(tb) - 8);
        CHECK(fabsf(p0.y - p1.y) < 0.01f);
    }
    // A link to an id not written yet adds a block.
    CHECK(draw(a, "block-beta\n  a\n  a --> fresh\n", &s));
    CHECK(text_item(&s, "fresh") != NULL);
    // A label written against its dashes, and one between bars.
    CHECK(draw(a, "block-beta\n  a b c\n  a--\"tight\"-->b\n  b -->|barred| c\n", &s));
    CHECK(text_item(&s, "tight") != NULL);
    CHECK(text_item(&s, "barred") != NULL);
    arena_free(a);
}

TEST(mermaid_block_styles_and_classes) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "block-beta\n"
               "  a b c\n"
               "  style a fill:#ff0000,stroke:#00ff00\n"
               "  classDef blue fill:#0000ff\n"
               "  class b,c blue\n",
               &s));
    u32 red = 0, blue = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->fill.tone != MERMAID_TONE_RGB) continue;
        red += it->fill.rgb == 0xff0000 && it->stroke.rgb == 0x00ff00;
        blue += it->fill.rgb == 0x0000ff;
    }
    CHECK_EQ(red, 1);
    CHECK_EQ(blue, 2);
    arena_free(a);
}

TEST(mermaid_block_cell_sizes_from_the_widest) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "block-beta\n  columns 2\n  a[\"abcdef\"] b\n  c:2\n  d((\"x\"))\n", &s));
    const MermaidItem *r[6];
    u32 n = rects_of(&s, MERMAID_TONE_NODE, -1, r, 6);
    CHECK_EQ(n, 4);
    // Cells as wide as "abcdef" wants (6 characters and padding) and as tall as the circle.
    f32 cw = 6 * 8 + 24, ch = sqrtf(8 * 8 + 16 * 16) + 16;
    CHECK(fabsf(r[0]->w - cw) < 0.01f && r[1]->w == r[0]->w && fabsf(r[0]->h - ch) < 0.01f);
    CHECK(r[1]->x == r[0]->x + cw + 8 && r[1]->y == r[0]->y);
    CHECK(fabsf(r[2]->w - (2 * cw + 8)) < 0.01f && fabsf(r[2]->y - (r[0]->y + ch + 8)) < 0.01f);
    // The circle: as wide as its cell is tall, in the middle of it.
    CHECK(fabsf(r[3]->w - ch) < 0.01f && r[3]->radius == r[3]->w * 0.5f);
    CHECK(fabsf(r[3]->x + r[3]->w * 0.5f - (r[0]->x + cw * 0.5f)) < 0.01f);
    CHECK(r[0]->radius == 3.2f && r[0]->stroke_w == 1.25f &&
          r[0]->stroke.tone == MERMAID_TONE_EDGE);
    // Under each block the page.
    const MermaidItem *pages[6];
    CHECK_EQ(rects_of(&s, MERMAID_TONE_PAGE, -1, pages, 6), 4);
    CHECK(pages[0]->x == r[0]->x && pages[0]->w == r[0]->w && pages[0]->stroke_w == 0);
    const MermaidItem *t = text_item(&s, "abcdef");
    CHECK(t && t->x == r[0]->x + cw * 0.5f && t->y == r[0]->y + ch * 0.5f - 8);
    // A span wider than the columns is cut to them; a space keeps its room at an edge.
    CHECK(draw(a, "block-beta\n  columns 2\n  a:5\n  space b\n", &s));
    n = rects_of(&s, MERMAID_TONE_NODE, -1, r, 6);
    CHECK(n == 2 && r[0]->w == 2 * r[1]->w + 8 && r[1]->x == r[0]->x + r[1]->w + 8);
    CHECK(s.width == r[0]->w);
    arena_free(a);
}

TEST(mermaid_block_shape_outlines) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(
        draw(a,
             "block-beta\n  columns 1\n  a>\"abcd\"]\n  b[/\"abcd\"/]\n  c[\\\"abcd\"\\]\n"
             "  d[/\"abcd\"\\]\n  e[\\\"abcd\"/]\n  f{\"abcd\"}\n  g{{\"abcd\"}}\n  h[[\"abcd\"]]\n"
             "  i[(\"abcd\")]\n  j(((\"abcd\")))\n  k(\"abcd\")\n  l([\"abcd\"])\n",
             &s));
    // The polygons drawn with an outline, in order: their corners against the cell.
    const MermaidItem *poly[12];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 12; i++)
        if (s.items[i].kind == MERMAID_ITEM_POLYGON && s.items[i].stroke_w > 0)
            poly[n++] = &s.items[i];
    CHECK_EQ(n, 8); // a to g, and the cylinder
    f32 w = 0, h = 0, x = 0, y0 = 0;
    if (n == 8) {
        const MermaidPoint *p = &s.points[poly[1]->first]; // b: leaning right
        w = p[1].x - p[3].x, h = p[2].y - p[0].y, x = p[3].x;
        f32 d = h * 0.3f;
        CHECK(fabsf(p[0].x - (x + d)) < 0.01f && fabsf(p[2].x - (x + w - d)) < 0.01f);
        const MermaidPoint *q = &s.points[poly[2]->first]; // c: leaning left
        CHECK(q[0].x == x && fabsf(q[1].x - (x + w - d)) < 0.01f && q[2].x == x + w &&
              fabsf(q[3].x - (x + d)) < 0.01f);
        const MermaidPoint *t = &s.points[poly[3]->first]; // d: wider at the bottom
        CHECK(fabsf(t[0].x - (x + d)) < 0.01f && fabsf(t[1].x - (x + w - d)) < 0.01f &&
              t[2].x == x + w && t[3].x == x);
        const MermaidPoint *u = &s.points[poly[4]->first]; // e: wider at the top
        CHECK(u[0].x == x && u[1].x == x + w && fabsf(u[2].x - (x + w - d)) < 0.01f &&
              fabsf(u[3].x - (x + d)) < 0.01f);
        const MermaidPoint *v = &s.points[poly[0]->first]; // a: the notch on the left
        CHECK(poly[0]->count == 5 && v[0].x == x + w && v[3].y == v[0].y + h * 0.5f &&
              fabsf(v[3].x - (x + h * 0.25f)) < 0.01f);
        const MermaidPoint *dm = &s.points[poly[5]->first]; // f: a diamond
        CHECK(poly[5]->count == 4 && fabsf(dm[0].x - (x + w * 0.5f)) < 0.01f && dm[1].x == x + w &&
              dm[3].x == x);
        const MermaidPoint *hx = &s.points[poly[6]->first]; // g: a hexagon
        y0 = hx[0].y;
        CHECK(poly[6]->count == 6 && fabsf(hx[0].x - (x + h * 0.5f)) < 0.01f && hx[2].x == x + w &&
              hx[5].x == x && fabsf(hx[2].y - (y0 + h * 0.5f)) < 0.01f);
        CHECK(poly[7]->count == 50); // the cylinder's outline
    }
    // The subroutine's two inner lines, a cell in from its sides.
    u32 inner = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count != 2 || it->stroke_w == 0) continue;
        MermaidPoint p0 = s.points[it->first], p1 = s.points[it->first + 1];
        inner += p0.x == p1.x &&
                 (fabsf(p0.x - (x + 8)) < 0.01f || fabsf(p0.x - (x + w - 8)) < 0.01f) &&
                 fabsf(p1.y - p0.y - h) < 0.01f;
    }
    CHECK_EQ(inner, 2);
    // Round, stadium and the two circles of the double one.
    const MermaidItem *r[8];
    u32 k = rects_of(&s, MERMAID_TONE_NODE, -1, r, 8);
    CHECK_EQ(k, 4);
    if (k == 4) {
        CHECK(r[0]->radius == 3.2f);                   // h: the subroutine's box
        CHECK(r[1]->radius == r[1]->w * 0.5f);         // j's outer circle
        CHECK(r[2]->radius == 8);                      // k: round
        CHECK(fabsf(r[3]->radius - h * 0.5f) < 0.01f); // l: stadium
    }
    bool second = false;
    for (u32 i = 0; k == 4 && i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        second |= it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_NONE &&
                  it->w == r[1]->w - 8 && it->x == r[1]->x + 4;
    }
    CHECK(second);
    CHECK(texts_apart(&s));
    arena_free(a);
}

TEST(mermaid_block_link_kinds) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "block-beta\n  columns 2\n  a space\n  b c\n  a --x b\n  a ==> c\n  b --o c\n"
               "  c -. \"dots\" .-> a\n  b --- a\n",
               &s));
    const MermaidItem *lines[8];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 8; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].stroke.tone == MERMAID_TONE_DIM &&
            s.items[i].count == 2 && s.items[i].stroke_w >= 1)
            lines[n++] = &s.items[i];
    CHECK(n >= 5);
    // ==> is thick; -.-> dashed; the others plain and thin.
    u32 thick = 0, dashed = 0;
    for (u32 i = 0; i < n; i++) {
        thick += lines[i]->stroke_w == 2.5f;
        dashed += lines[i]->dash == MERMAID_DASHED;
    }
    CHECK_EQ(thick, 1);
    CHECK_EQ(dashed, 1);
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 2);
    // A cross and a hollow circle.
    bool circle = false;
    for (u32 i = 0; i < s.item_count; i++)
        circle |= s.items[i].kind == MERMAID_ITEM_RECT &&
                  s.items[i].fill.tone == MERMAID_TONE_PAGE &&
                  s.items[i].stroke.tone == MERMAID_TONE_DIM && s.items[i].radius > 0;
    CHECK(circle);
    const MermaidItem *dots = text_item(&s, "dots"), *ta = text_item(&s, "a"),
                      *tc = text_item(&s, "c");
    CHECK(dots && ta && tc && fabsf(dots->x - (ta->x + tc->x) * 0.5f) < 0.01f);
    CHECK(!draw(a, "block-beta\n  a b\n  a -- b\n", &s));
    CHECK(!draw(a, "block-beta\n  a b\n  a -->|open b\n", &s));
    CHECK(!draw(a, "block-beta\n  a b\n  a --> b[\n", &s));
    arena_free(a);
}

TEST(mermaid_block_statements_and_limits) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "block-beta\n  accTitle: t\n  columns auto;\n  a b\n  block\n    c\n  end\n"
               "  classDef red fill:#ff0000\n  class a red\n  style b fill:#00ff00\n  style b "
               "stroke:#0000ff\n"
               "  style nobody fill:#000\n  class nobody red\n",
               &s));
    u32 red = 0, styled = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        red += it->kind == MERMAID_ITEM_RECT && it->fill.rgb == 0xff0000 &&
               it->fill.tone == MERMAID_TONE_RGB;
        styled +=
            it->kind == MERMAID_ITEM_RECT && it->fill.rgb == 0x00ff00 && it->stroke.rgb == 0x0000ff;
    }
    CHECK(red == 1 && styled == 1);
    CHECK(!draw(a, "block-beta two\n  a\n", &s));
    CHECK(!draw(a, "block-beta\n  classDef\n", &s));
    CHECK(!draw(a, "block-beta\n  a\n  class a\n", &s));
    CHECK(!draw(a, "block-beta\n  a\n  style a\n", &s));
    CHECK(!draw(a, "block-beta\n  block:\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  block:g:x\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  block:g{\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  space:x\n", &s));
    CHECK(draw(a, "block-beta\n  spacey\n", &s) && text_item(&s, "spacey"));
    CHECK(!draw(a, "block-beta\n  a:65\n", &s));
    CHECK(draw(a, "block-beta\n  a:64\n", &s));
    CHECK(!draw(a, "block-beta\n  columns 65\n", &s));
    CHECK(!draw(a, "block-beta\n  columns 3x\n", &s));
    CHECK(!draw(a, "block-beta\n  a(\"open\n", &s));
    CHECK(!draw(a, "block-beta\n  a[\"x\" y]\n", &s));
    CHECK(draw(a, "block-beta\n  a[\"x\" ]\n", &s) && text_item(&s, "x"));
    CHECK(!draw(a, "block-beta\n  a<[\"x\"]>\n", &s));
    CHECK(!draw(a, "block-beta\n  a<[\"x\"]>(right\n", &s));
    char *text = arena_push(a, 64 * 1024, 1);
    usize n = (usize)snprintf(text, 64 * 1024, "block-beta\n");
    for (u32 i = 0; i < 300; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "b%u\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "last\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "block-beta\na\n");
    for (u32 i = 0; i < 300; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "a-->a\n");
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "a-->a\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "block-beta\n");
    for (u32 i = 0; i < 16; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "block\n");
    for (u32 i = 0; i < 16; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "end\n");
    CHECK(draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "block-beta\n");
    for (u32 i = 0; i < 17; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "block\n");
    for (u32 i = 0; i < 17; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "end\n");
    CHECK(!draw(a, text, &s));
    arena_free(a);
}

// The box of the nth item filled with the node's tone: a block's shape or an arrow's piece.
static bool node_box(const MermaidScene *s, u32 nth, f32 *w, f32 *h) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->fill.tone != MERMAID_TONE_NODE || it->kind == MERMAID_ITEM_TEXT || nth-- > 0)
            continue;
        if (it->kind == MERMAID_ITEM_RECT) {
            *w = it->w, *h = it->h;
            return true;
        }
        f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (u32 k = 0; k < it->count; k++) {
            MermaidPoint p = s->points[it->first + k];
            x0 = MIN(x0, p.x), y0 = MIN(y0, p.y), x1 = MAX(x1, p.x), y1 = MAX(y1, p.y);
        }
        *w = x1 - x0, *h = y1 - y0;
        return true;
    }
    return false;
}

// The closed line around an arrow block; NULL when there is none.
static const MermaidItem *arrow_outline(const MermaidScene *s) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_EDGE && it->count >= 5)
            return it;
    }
    return NULL;
}

// Whether point k of an item is (x, y) from (ox, oy).
static bool point_is(const MermaidScene *s, const MermaidItem *it, u32 k, f32 ox, f32 oy, f32 x,
                     f32 y) {
    MermaidPoint p = s->points[it->first + k];
    return fabsf(p.x - ox - x) < 0.01f && fabsf(p.y - oy - y) < 0.01f;
}

TEST(mermaid_block_natural_sizes_of_every_shape) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // One block alone is as large as its shape wants for "abcd" (32 by 16).
    static const struct {
        const char *source;
        f32 w, h;
    } k_cases[] = {
        {"a[\"abcd\"]", 56, 32},
        {"a(\"abcd\")", 56, 32},
        {"a([\"abcd\"])", 56, 32},
        {"a((\"abcd\"))", 51.7771f, 51.7771f},
        {"a(((\"abcd\")))", 51.7771f, 51.7771f},
        {"a{\"abcd\"}", 72, 48},
        {"a{{\"abcd\"}}", 88, 32},
        {"a[/\"abcd\"/]", 88, 32},
        {"a[\\\"abcd\"\\]", 88, 32},
        {"a[/\"abcd\"\\]", 88, 32},
        {"a[\\\"abcd\"/]", 88, 32},
        {"a[[\"abcd\"]]", 72, 32},
        {"a[(\"abcd\")]", 56, 44.8f},
        {"a>\"abcd\"]", 56, 32},
        {"a<[\"abcd\"]>(right)", 96, 48},
        {"a<[\"abcd\"]>(up)", 48, 72},
    };
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        char text[96];
        snprintf(text, sizeof text, "block-beta\n  %s\n", k_cases[i].source);
        f32 w = 0, h = 0;
        CHECK(draw(a, text, &s) && node_box(&s, 0, &w, &h));
        const MermaidItem *outline = arrow_outline(&s);
        if (strstr(k_cases[i].source, "<[") && outline) { // the box of the arrow's outline
            f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            for (u32 k = 0; k < outline->count; k++) {
                MermaidPoint p = s.points[outline->first + k];
                x0 = MIN(x0, p.x), y0 = MIN(y0, p.y), x1 = MAX(x1, p.x), y1 = MAX(y1, p.y);
            }
            w = x1 - x0, h = y1 - y0;
        }
        if (fabsf(w - k_cases[i].w) > 0.01f || fabsf(h - k_cases[i].h) > 0.01f) {
            CHECK(!k_cases[i].source);
            printf("    %s: %g by %g\n", k_cases[i].source, (double)w, (double)h);
        }
    }
    // The cylinder's ends are 0.4 line high at most, a fifth of a short one.
    CHECK(draw(a, "block-beta\n  a[(\"abcd\")]\n", &s));
    const MermaidItem *rim = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 25) rim = &s.items[i];
    CHECK(rim != NULL);
    if (rim) {
        const MermaidPoint *p = &s.points[rim->first];
        CHECK(fabsf(p[0].x - p[24].x - 56) < 0.01f && fabsf(p[0].y - p[24].y) < 0.01f);
        CHECK(fabsf(p[12].x - p[24].x - 28) < 0.01f && fabsf(p[12].y - p[0].y - 6.4f) < 0.01f);
    }
    arena_free(a);
}

TEST(mermaid_block_arrow_outlines) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Right: 96 by 48, a head of 24, a shaft half as thick as the arrow.
    CHECK(draw(a, "block-beta\n  a<[\"abcd\"]>(right)\n", &s));
    const MermaidItem *l = arrow_outline(&s);
    CHECK(l && l->count == 8);
    f32 o = 0.625f; // half the outline's width, around the picture
    if (l && l->count == 8) {
        const MermaidPoint want[8] = {{0, 12},  {72, 12}, {72, 0}, {96, 24},
                                      {72, 48}, {72, 36}, {0, 36}, {0, 12}};
        for (u32 k = 0; k < 8; k++) CHECK(point_is(&s, l, k, o, o, want[k].x, want[k].y));
    }
    // Its inside: the shaft and the head, filled, without outlines.
    u32 shafts = 0, heads_ = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_POLYGON || it->fill.tone != MERMAID_TONE_NODE) continue;
        CHECK(it->stroke_w == 0);
        shafts += it->count == 4, heads_ += it->count == 3;
        if (it->count == 4)
            CHECK(point_is(&s, it, 0, o, o, 0, 12) && point_is(&s, it, 1, o, o, 72, 12) &&
                  point_is(&s, it, 2, o, o, 72, 36) && point_is(&s, it, 3, o, o, 0, 36));
        if (it->count == 3)
            CHECK(point_is(&s, it, 0, o, o, 72, 0) && point_is(&s, it, 1, o, o, 96, 24) &&
                  point_is(&s, it, 2, o, o, 72, 48));
    }
    CHECK(shafts == 1 && heads_ == 1);
    // Left: the head at the start.
    CHECK(draw(a, "block-beta\n  a<[\"abcd\"]>(left)\n", &s));
    l = arrow_outline(&s);
    CHECK(l && l->count == 8);
    if (l && l->count == 8) {
        CHECK(point_is(&s, l, 0, o, o, 24, 12) && point_is(&s, l, 1, o, o, 96, 12) &&
              point_is(&s, l, 3, o, o, 24, 36));
        CHECK(point_is(&s, l, 4, o, o, 24, 48) && point_is(&s, l, 5, o, o, 0, 24) &&
              point_is(&s, l, 6, o, o, 24, 0));
    }
    u32 tri = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_POLYGON && it->count == 3 &&
            it->fill.tone == MERMAID_TONE_NODE) {
            tri++;
            CHECK(point_is(&s, it, 0, o, o, 24, 48) && point_is(&s, it, 1, o, o, 0, 24));
        }
        if (it->kind == MERMAID_ITEM_POLYGON && it->count == 4 &&
            it->fill.tone == MERMAID_TONE_NODE)
            CHECK(point_is(&s, it, 0, o, o, 24, 12) && point_is(&s, it, 2, o, o, 96, 36));
    }
    CHECK_EQ(tri, 1);
    // Both ways along x: two heads; up: along the height, centred across a wide cell.
    CHECK(draw(a, "block-beta\n  a<[\"abcd\"]>(x)\n", &s));
    l = arrow_outline(&s);
    CHECK(l && l->count == 11);
    CHECK(
        draw(a, "block-beta\n  columns 1\n  w[\"a very wide block\"]\n  a<[\"ab\"]>(down)\n", &s));
    l = arrow_outline(&s);
    const MermaidItem *wide_box = rect_filled(&s, MERMAID_TONE_NODE, 0);
    CHECK(l && l->count == 8 && wide_box);
    if (l && l->count == 8 && wide_box) {
        o = wide_box->x;
        // The cell is 160 wide and 64 tall: the arrow 0.75 times its length thick (48, rather
        // than 160), in the middle, with a head of 24.
        f32 top = 64 + 8, off = (160 - 48) * 0.5f;
        CHECK(point_is(&s, l, 0, o, o, off + 12, top));
        CHECK(point_is(&s, l, 3, o, o, off + 24, top + 64));
        CHECK(point_is(&s, l, 2, o, o, off, top + 40) &&
              point_is(&s, l, 4, o, o, off + 48, top + 40));
    }
    // x and y together: one arrow across, a narrower one along, both four-headed.
    CHECK(draw(a, "block-beta\n  a<[\"ab\"]>(x, y)\n", &s));
    u32 outlines = 0;
    for (u32 i = 0; i < s.item_count; i++)
        outlines += s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 11 &&
                    s.items[i].stroke.tone == MERMAID_TONE_EDGE;
    CHECK_EQ(outlines, 2);
    CHECK(draw(a, "block-beta\n  a<[\"ab\"]>(up, down)\n", &s));
    l = arrow_outline(&s);
    CHECK(l && l->count == 11);
    CHECK(draw(a, "block-beta\n  a<[\"ab\"]>(left,right)\n", &s));
    l = arrow_outline(&s);
    CHECK(l && l->count == 11);
    CHECK(draw(a, "block-beta\n  a<[\"ab\"]>(up)\n", &s));
    l = arrow_outline(&s);
    o = 0.625f;
    CHECK(l && l->count == 8 && point_is(&s, l, 5, o, o, 16, 0));
    CHECK(!draw(a, "block-beta\n  a<[\"ab\"]>()\n", &s));
    CHECK(!draw(a, "block-beta\n  a<[\"ab\"]>(right,)\n", &s));
    CHECK(!draw(a, "block-beta\n  a<[\"ab\"]>(right\n", &s));
    CHECK(!draw(a, "block-beta\n  a<[\"ab\"]>\n", &s));
    arena_free(a);
}

TEST(mermaid_block_composite_sizes_and_cells) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Two blocks of 32 by 32 in a composite of two columns: 8 around and between them.
    CHECK(draw(a, "block-beta\n  block:g\n    columns 2\n    a b\n  end\n", &s));
    const MermaidItem *g = rect_filled(&s, MERMAID_TONE_GROUP, 0), *r[4];
    CHECK(g && g->w == 88 && g->h == 48 && g->stroke_w == 1.25f && g->radius == 4);
    CHECK(rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 2);
    if (g && rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 2) {
        CHECK(r[0]->x == g->x + 8 && r[0]->y == g->y + 8 && r[0]->w == 32 && r[0]->h == 32);
        CHECK(r[1]->x == r[0]->x + 40);
    }
    CHECK(s.width == 88 && s.height == 48);
    // Rows: one column, two rows; a composite with nothing in it is four paddings wide.
    CHECK(draw(a, "block-beta\n  block:g\n    columns 1\n    a\n    b\n  end\n  block:e\n  end\n",
               &s));
    g = rect_filled(&s, MERMAID_TONE_GROUP, 0);
    const MermaidItem *e = rect_filled(&s, MERMAID_TONE_GROUP, 1);
    CHECK(g && g->w == 48 && g->h == 88 && e && e->w == 48 && e->x == g->x + 56);
    // A composite in a row with a block: its cell as wide as it, the block stretched to it.
    CHECK(draw(a, "block-beta\n  block:g:2\n    a b\n  end\n  c\n  d\n", &s));
    g = rect_filled(&s, MERMAID_TONE_GROUP, 0);
    CHECK(g && rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 4);
    if (g && rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 4) {
        // The root's cells: g spans two, so each is (88 - 8) / 2 = 40 wide, 48 tall.
        CHECK(g->w == 88 && g->h == 48);
        CHECK(r[2]->w == 40 && r[2]->h == 48 && r[2]->x == 96);
        CHECK(r[3]->x == 144 && s.width == 184);
        // g's blocks share its inside.
        CHECK(r[0]->w == 32 && r[0]->h == 32 && r[1]->x == g->x + 48);
    }
    // A span in a container divides the room it wants among its columns.
    CHECK(draw(a, "block-beta\n  columns 2\n  w[\"a label 16 long.\"]:2\n  b c\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 3);
    if (rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 3) {
        CHECK(r[0]->w == 16 * 8 + 24 && r[1]->w == (152 - 8) / 2 && r[2]->x == 72 + 8);
        CHECK(r[1]->y == 40);
    }
    // Auto columns: every block on one row, no room for more.
    CHECK(draw(a, "block-beta\n  columns 3\n  columns auto\n  a b c d\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 4 && r[3]->y == r[0]->y);
    CHECK(s.width == 4 * 32 + 3 * 8);
    // The empty frame of the whole keeps the blocks where they are.
    CHECK(draw(a, "block-beta\n  a\n", &s));
    CHECK(rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 1 && r[0]->x == 0 && s.width == 32);
    // A gap larger than a cell's padding: padding of 0.3 gaps.
    MermaidMetrics wide = {8, 16, 60};
    CHECK(mermaid_draw(a, str_from_cstr("block-beta\n  a b\n"), wide, &s));
    CHECK(rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 2 && r[1]->x == 32 + 18);
    // Thin lines are a thirteenth of the line height.
    MermaidMetrics big = {40, 90, 24};
    CHECK(mermaid_draw(a, str_from_cstr("block-beta\n  a b\n  a --> b\n"), big, &s));
    CHECK(rects_of(&s, MERMAID_TONE_NODE, -1, r, 4) == 2 && r[0]->stroke_w == 7);
    arena_free(a);
}

TEST(mermaid_block_parsing_details) {
    Arena *a = arena_new(0);
    MermaidScene s;
    const MermaidItem *r[8];
    // A block declared again with a shape takes its label; a chain links one to the next.
    CHECK(draw(a, "block-beta\n  a b c\n  a[\"Alpha\"]\n  a --> b --> c\n", &s));
    CHECK(text_item(&s, "Alpha") && !text_item(&s, "a"));
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 2);
    u32 from_b = 0;
    if (rects_of(&s, MERMAID_TONE_NODE, -1, r, 8) == 3)
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_DIM)
                from_b += fabsf(s.points[it->first].x - (r[1]->x + r[1]->w)) < 0.01f;
        }
    CHECK_EQ(from_b, 1);
    // A composite keeps its own look when written again with a shape.
    CHECK(draw(a, "block-beta\n  block:g\n    a\n  end\n  g[\"G\"]\n", &s));
    CHECK(rect_filled(&s, MERMAID_TONE_GROUP, 0) && !text_item(&s, "G"));
    // Of two openings as long as each other, the one that closes first.
    CHECK(draw(a, "block-beta\n  a[/\"x\"\\] b[/\"y\"/]\n", &s));
    CHECK(text_item(&s, "x") && text_item(&s, "y"));
    // Heads: a cross, a circle, not the start of an id; the second half of a labelled link
    // decides how it looks; a label between bars.
    CHECK(draw(a, "block-beta\n  a b c d\n  a --x b\n  b --o c\n  c --- xray\n", &s));
    CHECK(text_item(&s, "xray") != NULL);
    u32 crosses = 0;
    for (u32 i = 0; i < s.item_count; i++)
        crosses += s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 2 &&
                   s.items[i].stroke.tone == MERMAID_TONE_DIM;
    CHECK(crosses >= 3);
    CHECK(draw(a, "block-beta\n  a b\n  a -- \"x.y\" ==> b\n", &s));
    bool thick = false, dashed = false;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_DIM) continue;
        thick |= it->stroke_w == 2.5f;
        dashed |= it->dash != MERMAID_DASH_NONE;
    }
    CHECK(thick && !dashed && text_item(&s, "x.y"));
    CHECK(draw(a, "block-beta\n  a\n  a -->|l|bc\n", &s));
    CHECK(text_item(&s, "bc") && text_item(&s, "l"));
    CHECK(!draw(a, "block-beta\n  a b\n  a -- x b\n", &s));
    CHECK(!draw(a, "block-beta\n  a b\n  a -->|x b\n", &s));
    // A statement may end with a semicolon; spans and columns are 1 to 64, four digits at most.
    CHECK(draw(a, "block-beta\n  ab;\n", &s) && text_item(&s, "ab"));
    CHECK(!draw(a, "block-beta\n  a:00064\n", &s));
    CHECK(draw(a, "block-beta\n  columns 2\n  a:0064\n", &s));
    CHECK(!draw(a, "block-beta\n  columns 3x\n  a\n", &s));
    CHECK(!draw(a, "block-beta\n  columns 0\n  a\n", &s));
    CHECK(!draw(a, "block-beta\n  space:0 a\n", &s));
    CHECK(!draw(a, "block-beta\n  space:2x a\n", &s));
    CHECK(!draw(a, "block-beta\n  block:\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  block:g:x\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  block:g\n  end\n  block:g\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  a\n  block:a\n  end\n", &s));
    CHECK(draw(a, "block-beta\n  block\n    a\n  end\n", &s));
    // A class names a later classDef; two class lines both apply.
    CHECK(draw(a,
               "block-beta\n  a b\n  classDef one fill:#ff0000\n  classDef two fill:#00ff00\n"
               "  class a two\n  class b one\n",
               &s));
    CHECK(rects_of(&s, MERMAID_TONE_RGB, -1, r, 8) == 2);
    if (rects_of(&s, MERMAID_TONE_RGB, -1, r, 8) == 2) {
        CHECK(r[0]->fill.rgb == 0x00ff00 && r[1]->fill.rgb == 0xff0000);
    }
    const MermaidItem *t = text_item(&s, "a");
    CHECK(t && t->font == 0);
    // 64 classDefs, 300 class and style lines.
    char *text = arena_push(a, 64 * 1024, 1);
    usize n = (usize)snprintf(text, 64 * 1024, "block-beta\n  a\n");
    for (u32 i = 0; i < 64; i++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "  classDef c%u fill:#fff\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "  classDef c64 fill:#fff\n");
    CHECK(!draw(a, text, &s));
    const char *kinds[] = {"class a c0", "style a fill:#fff"};
    for (u32 k = 0; k < 2; k++) {
        n = (usize)snprintf(text, 64 * 1024, "block-beta\n  a\n");
        for (u32 i = 0; i < 300; i++)
            n += (usize)snprintf(text + n, 64 * 1024 - n, "  %s\n", kinds[k]);
        CHECK(draw(a, text, &s));
        snprintf(text + n, 64 * 1024 - n, "  %s\n", kinds[k]);
        CHECK(!draw(a, text, &s));
    }
    // A link's label halfway between the middles of its blocks, wherever they are.
    CHECK(draw(a, "block-beta\n  columns 2\n  a space\n  space b\n  a -- \"l\" --> b\n", &s));
    t = text_item(&s, "l");
    CHECK(t && rects_of(&s, MERMAID_TONE_NODE, -1, r, 8) == 2);
    if (t && rects_of(&s, MERMAID_TONE_NODE, -1, r, 8) == 2) {
        CHECK(fabsf(text_x(t) - 36) < 0.01f && fabsf(t->y + t->h * 0.5f - 36) < 0.01f);
        // The link leaves a's corner toward b's middle, and reaches b's.
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_DIM) continue;
            CHECK(fabsf(s.points[it->first].x - 32) < 0.01f &&
                  fabsf(s.points[it->first].y - 32) < 0.01f);
        }
    }
    CHECK(draw(a, "block-beta\n  columns 3\n  a space space\n  space space b\n  a --> b\n", &s));
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_DIM) continue;
        // From (16, 16) toward (96, 56): out of a by its right side, at y 16 + 16 * 40 / 80.
        CHECK(fabsf(s.points[it->first].x - 32) < 0.01f &&
              fabsf(s.points[it->first].y - 24) < 0.01f);
    }
    arena_free(a);
}

TEST(mermaid_block_refuses_what_is_malformed) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(!draw(a, "block-beta\n", &s));
    CHECK(!draw(a, "block-beta\n  a\n  end\n", &s));
    CHECK(!draw(a, "block-beta\n  block:g\n    a\n", &s));
    CHECK(!draw(a, "block-beta\n  a[\"open\n", &s));
    CHECK(!draw(a, "block-beta\n  x<[\"a\"]>(sideways)\n", &s));
    CHECK(!draw(a, "block-beta\n  columns zero\n", &s));
    CHECK(!draw(a, "block-beta\n  a:0\n", &s));
    CHECK(!draw(a, "block-beta\n  a - b\n", &s));
    CHECK(!draw(a, "block-beta\n  block:g\n  end\n  block:g\n  end\n", &s));
    arena_free(a);
}

// --- architecture ---------------------------------------------------------------------------

static const char *k_arch = "architecture-beta\n"
                            "    group api(cloud)[API]\n"
                            "\n"
                            "    service db(database)[Database] in api\n"
                            "    service disk1(disk)[Storage] in api\n"
                            "    service disk2(disk)[Storage2] in api\n"
                            "    service server(server)[Server] in api\n"
                            "\n"
                            "    db:L -- R:server\n"
                            "    disk1:T -- B:server\n"
                            "    disk2:T -- B:db\n";

TEST(mermaid_architecture_places_services_by_the_sides_of_edges) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_arch, &s));
    CHECK(!strcmp(s.kind, "architecture"));
    const MermaidItem *db = text_item(&s, "Database"), *server = text_item(&s, "Server"),
                      *disk1 = text_item(&s, "Storage"), *disk2 = text_item(&s, "Storage2");
    CHECK(db && server && disk1 && disk2);
    if (db && server && disk1 && disk2) {
        CHECK(text_x(server) < text_x(db));
        CHECK_EQ(server->y, db->y);
        CHECK(disk1->y > server->y);
        CHECK(fabsf(text_x(disk1) - text_x(server)) < 1);
        CHECK(disk2->y > db->y && fabsf(text_x(disk2) - text_x(db)) < 1);
    }
    // The group's dashed frame holds the four.
    const MermaidItem *frame = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].dash == MERMAID_DASHED)
            frame = &s.items[i];
    CHECK(frame != NULL);
    if (frame && server && disk2) {
        CHECK(frame->x < text_x(server) - 28 && frame->x + frame->w > text_x(disk2) + 28);
        CHECK(frame->y + frame->h > disk2->y + disk2->h);
    }
    CHECK(text_item(&s, "API") != NULL);
    // Three edges, each a line, with no heads.
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 0);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_architecture_services_lie_apart_with_titles_under_them) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "architecture-beta\n"
               "  group g(cloud)[Group]\n"
               "  service a(server)[Alpha] in g\n"
               "  service b(database)[Beta] in g\n"
               "  service c(disk)[Gamma]\n"
               "  service d(internet)[Delta]\n"
               "  service e(cloud)[Epsilon]\n"
               "  a:R -- L:b\n"
               "  b:B -- T:c\n"
               "  c:L -- R:d\n"
               "  d:T -- B:a\n"
               "  e:L -- R:a\n",
               &s));
    const MermaidItem *icons[8];
    u32 n = rects_of(&s, MERMAID_TONE_EDGE, 1, icons, 8);
    CHECK_EQ(n, 6);
    // Five services, and the group's small icon in its head, which is left out.
    u32 big = 0;
    for (u32 i = 0; i < n; i++)
        if (icons[i]->w > 30) icons[big++] = icons[i];
    n = big;
    CHECK_EQ(n, 5);
    for (u32 i = 0; i < n; i++)
        for (u32 k = i + 1; k < n; k++) CHECK(rects_apart(icons[i], icons[k], 16));
    const char *names[] = {"Alpha", "Beta", "Gamma", "Delta", "Epsilon"};
    for (u32 i = 0; i < 5; i++) {
        const MermaidItem *t = text_item(&s, names[i]);
        CHECK(t != NULL);
        u32 under = 0;
        for (u32 k = 0; t && k < n; k++)
            under += fabsf(text_x(t) - (icons[k]->x + icons[k]->w * 0.5f)) < 0.5f &&
                     t->y >= icons[k]->y + icons[k]->h && t->y < icons[k]->y + icons[k]->h + 16;
        CHECK_EQ(under, 1);
    }
    // Edges join the sides they name: a's right to b's left, level.
    const MermaidItem *ta = text_item(&s, "Alpha"), *tb = text_item(&s, "Beta");
    bool level = false;
    for (u32 i = 0; ta && tb && i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_LINE || it->count != 2) continue;
        MermaidPoint p0 = s.points[it->first], p1 = s.points[it->first + 1];
        level |= fabsf(p0.y - p1.y) < 0.01f && fabsf(p0.x - (text_x(ta) + 28)) < 0.5f &&
                 fabsf(p1.x - (text_x(tb) - 28)) < 0.5f;
    }
    CHECK(level);
    CHECK(texts_apart(&s));
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_architecture_edges_arrows_titles_and_turns) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "architecture-beta\n"
               "  service a(internet)[A]\n"
               "  service b(server)[B]\n"
               "  service c(logos:aws-lambda)[C]\n"
               "  junction j\n"
               "  a:R --> L:b\n"
               "  b:B <-[calls]-> T:c\n"
               "  a:B -- L:j\n",
               &s));
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 3);
    CHECK(text_item(&s, "calls") != NULL);
    CHECK(text_item(&s, "?") != NULL); // an icon not built in
    // a:B -- L:j goes down from a, then right into j: one turn.
    u32 turned = 0;
    for (u32 i = 0; i < s.item_count; i++)
        turned += s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 3;
    CHECK(turned >= 1);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_architecture_groups_nest_and_edges_meet_frames) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "architecture-beta\n"
               "  group outer[Outer]\n"
               "  group inner(cloud)[Inner] in outer\n"
               "  service x(server)[X] in inner\n"
               "  service y(disk)[Y] in outer\n"
               "  service z(\"txt\")[Z]\n"
               "  x:R -- L:y\n"
               "  y{group}:R --> L:z\n",
               &s));
    const MermaidItem *frames[2];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 2; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].dash == MERMAID_DASHED)
            frames[n++] = &s.items[i];
    CHECK_EQ(n, 2);
    if (n == 2) {
        const MermaidItem *o = frames[0], *in = frames[1];
        CHECK(o->x < in->x && o->y < in->y && o->x + o->w > in->x + in->w);
        // The edge with {group} starts on the outer frame's right side.
        bool on_frame = false;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE) continue;
            on_frame |= fabsf(s.points[it->first].x - (o->x + o->w)) < 0.5f;
        }
        CHECK(on_frame);
    }
    CHECK(text_item(&s, "txt") != NULL);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_architecture_unjoined_services_side_by_side) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, "architecture\n  service a[A]\n  service b[B]\n  service c[C]\n  b:L -- R:c\n",
               &s));
    const MermaidItem *ta = text_item(&s, "A"), *tb = text_item(&s, "B"), *tc = text_item(&s, "C");
    CHECK(ta && tb && tc);
    if (ta && tb && tc) {
        CHECK(text_x(ta) < text_x(tc) && text_x(tc) < text_x(tb));
        CHECK(ta->y == tb->y && tb->y == tc->y);
    }
    // A cell taken pushes further: both to the right of a.
    CHECK(draw(a,
               "architecture-beta\n  service a[A]\n  service b[B]\n  service c[C]\n"
               "  a:R -- L:b\n  a:R -- L:c\n",
               &s));
    tb = text_item(&s, "B"), tc = text_item(&s, "C");
    CHECK(tb && tc && text_x(tc) > text_x(tb) + 1);
    arena_free(a);
}

// The icons of services: the squares filled with the edge's tone, larger than a group's.
static u32 arch_icons(const MermaidScene *s, const MermaidItem **out, u32 cap) {
    const MermaidItem *all[64];
    u32 n = rects_of(s, MERMAID_TONE_EDGE, 1, all, 64), k = 0;
    for (u32 i = 0; i < n && k < cap; i++)
        if (all[i]->w > 30) out[k++] = all[i];
    return k;
}

// The line whose first point is (x, y); NULL when there is none.
static const MermaidItem *line_from(const MermaidScene *s, f32 x, f32 y) {
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->kind != MERMAID_ITEM_LINE) continue;
        MermaidPoint p = s->points[it->first];
        if (fabsf(p.x - x) < 0.01f && fabsf(p.y - y) < 0.01f) return it;
    }
    return NULL;
}

static bool point_at(const MermaidScene *s, const MermaidItem *line, u32 k, f32 x, f32 y) {
    if (!line || k >= line->count) return false;
    MermaidPoint p = s->points[line->first + k];
    return fabsf(p.x - x) < 0.01f && fabsf(p.y - y) < 0.01f;
}

// The items painted in the page's tone that lie inside a rectangle: an icon's pictogram.
static u32 page_items_in(const MermaidScene *s, const MermaidItem *r) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count; i++) {
        const MermaidItem *it = &s->items[i];
        if (it->fill.tone != MERMAID_TONE_PAGE && it->stroke.tone != MERMAID_TONE_PAGE) continue;
        if (it->kind == MERMAID_ITEM_TEXT) continue;
        f32 x0 = it->x, y0 = it->y, x1 = it->x + it->w, y1 = it->y + it->h;
        if (it->kind != MERMAID_ITEM_RECT) {
            x0 = y0 = 1e9f, x1 = y1 = -1e9f;
            for (u32 k = 0; k < it->count; k++) {
                MermaidPoint p = s->points[it->first + k];
                x0 = MIN(x0, p.x), y0 = MIN(y0, p.y), x1 = MAX(x1, p.x), y1 = MAX(y1, p.y);
            }
        }
        n += x0 >= r->x + r->w * 0.15f && y0 >= r->y + r->h * 0.15f && x1 <= r->x + r->w * 0.85f &&
             y1 <= r->y + r->h * 0.85f;
    }
    return n;
}

TEST(mermaid_architecture_cells_icons_and_titles_measure) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Icons of 3.5 lines (56), a column of the widest (56) and 1.5 gaps (36) apart; a row of
    // the icon, the titles (a line and 0.4) and two lines apart.
    CHECK(draw(a,
               "architecture-beta\n  service a(server)[A]\n  service b(server)[B]\n"
               "  service c(server)[C]\n  a:R -- L:b\n  a:B -- T:c\n",
               &s));
    const MermaidItem *ic[4];
    CHECK_EQ(arch_icons(&s, ic, 4), 3);
    const MermaidItem *ta = text_item(&s, "A");
    if (arch_icons(&s, ic, 4) == 3 && ta) {
        CHECK(fabsf(ic[0]->w - 56) < 0.01f && fabsf(ic[0]->h - 56) < 0.01f);
        CHECK(fabsf(ic[0]->radius - 7) < 0.01f);
        CHECK(fabsf(ic[1]->x - ic[0]->x - 92) < 0.01f && fabsf(ic[1]->y - ic[0]->y) < 0.01f);
        CHECK(fabsf(ic[2]->y - ic[0]->y - 110.4f) < 0.01f && fabsf(ic[2]->x - ic[0]->x) < 0.01f);
        // The title 0.3 line under its icon, centred.
        CHECK(fabsf(ta->y - (ic[0]->y + 56 + 4.8f)) < 0.01f);
        CHECK(fabsf(text_x(ta) - (ic[0]->x + 28)) < 0.01f);
        // a's right to b's left, level; a's bottom, under its title, to c's top.
        CHECK(line_from(&s, ic[0]->x + 56, ic[0]->y + 28) != NULL);
        const MermaidItem *down = line_from(&s, ic[0]->x + 28, ic[0]->y + 56 + 22.4f);
        CHECK(point_at(&s, down, 1, ic[2]->x + 28, ic[2]->y));
    }
    // A wide title widens every column; a title of an edge adds its width and two cells, and
    // its height to the rows.
    CHECK(draw(a,
               "architecture-beta\n  service a(server)[A title of 120 px]\n  service b(server)\n"
               "  service c(server)\n  a:R -[calls]- L:b\n  a:B -- T:c\n",
               &s));
    if (arch_icons(&s, ic, 4) == 3) {
        CHECK(fabsf(ic[1]->x - ic[0]->x - (136 + 36 + 56)) < 0.01f);
        CHECK(fabsf(ic[2]->y - ic[0]->y - (56 + 22.4f + 32 + 16)) < 0.01f);
    }
    // Groups add their frames' padding (0.8 line) on both sides and their heads (1.5 lines).
    CHECK(draw(a,
               "architecture-beta\n  group g[G]\n  service a(server)[A] in g\n"
               "  service b(server)[B] in g\n  service c(server)[C] in g\n"
               "  a:R -- L:b\n  a:B -- T:c\n",
               &s));
    if (arch_icons(&s, ic, 4) == 3) {
        CHECK(fabsf(ic[1]->x - ic[0]->x - (92 + 26)) < 0.01f);
        CHECK(fabsf(ic[2]->y - ic[0]->y - (110.4f + 50)) < 0.01f);
    }
    // Two big gaps widen the steps.
    MermaidMetrics wide = {8, 16, 40};
    CHECK(mermaid_draw(a,
                       str_from_cstr("architecture-beta\n  service a(server)[A]\n"
                                     "  service b(server)[B]\n  service c(server)[C]\n"
                                     "  a:R -- L:b\n  a:B -- T:c\n"),
                       wide, &s));
    if (arch_icons(&s, ic, 4) == 3) {
        CHECK(fabsf(ic[1]->x - ic[0]->x - (56 + 60)) < 0.01f);
        CHECK(fabsf(ic[2]->y - ic[0]->y - (56 + 22.4f + 40)) < 0.01f);
    }
    arena_free(a);
}

TEST(mermaid_architecture_group_frames_heads_and_icons) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "architecture-beta\n  group g(cloud)[G<br>second line]\n"
               "  service a(server)[A] in g\n",
               &s));
    const MermaidItem *frame = NULL, *ic[2];
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].dash == MERMAID_DASHED)
            frame = &s.items[i];
    CHECK(frame && arch_icons(&s, ic, 2) == 1);
    const MermaidItem *title = text_item(&s, "G");
    CHECK(title && title->font == MERMAID_BOLD && title->align == MERMAID_LEFT);
    CHECK(!text_item(&s, "second line")); // the head holds one line, and is as wide
    if (frame && title && arch_icons(&s, ic, 2) == 1) {
        // The frame: 13 around the icon and its title, and a head of 24 above.
        CHECK(fabsf(frame->x - (ic[0]->x - 13)) < 0.01f);
        CHECK(fabsf(frame->w - (56 + 26)) < 0.01f);
        CHECK(fabsf(frame->y - (ic[0]->y - 13 - 24)) < 0.01f);
        CHECK(fabsf(frame->h - (56 + 22.4f + 26 + 24)) < 0.01f);
        CHECK(fabsf(frame->radius - 3.2f) < 0.01f);
        CHECK(frame->stroke.tone == MERMAID_TONE_DIM && fabsf(frame->stroke.alpha - 0.8f) < 0.01f);
        // The group's icon in the corner of the head, the title after it.
        const MermaidItem *small = NULL;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_EDGE && it->w < 30)
                small = it;
        }
        CHECK(small != NULL);
        if (small) {
            CHECK(fabsf(small->x - (frame->x + 6.5f)) < 0.01f);
            CHECK(fabsf(small->y - (frame->y + 6.5f)) < 0.01f);
            CHECK(fabsf(small->w - 19.2f) < 0.01f);
            CHECK(page_items_in(&s, small) == 4); // a cloud: three discs and a base
            CHECK(fabsf(title->x - (small->x + 19.2f + 4.8f)) < 0.01f);
            CHECK(fabsf(title->y - (small->y + 1.6f)) < 0.01f);
        }
    }
    // A long title widens the frame; without an icon it starts at the corner.
    CHECK(draw(a,
               "architecture-beta\n  group g[A group title of 192 px.]\n"
               "  service a(server)[A] in g\n",
               &s));
    frame = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].dash == MERMAID_DASHED)
            frame = &s.items[i];
    title = text_item(&s, "A group title of 192 px.");
    CHECK(frame && title);
    if (frame && title) {
        CHECK(fabsf(frame->w - (192 + 24 + 26)) < 0.01f);
        CHECK(fabsf(title->x - (frame->x + 6.5f)) < 0.01f);
    }
    // A group in a group: the outer frame 13 around the inner one, its head above.
    CHECK(draw(a,
               "architecture-beta\n  group o[O]\n  group i[I] in o\n  service a(server)[A] in i\n"
               "  service b(server)[B] in o\n  a:R -- L:b\n",
               &s));
    const MermaidItem *frames[2];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 2; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].dash == MERMAID_DASHED)
            frames[n++] = &s.items[i];
    CHECK_EQ(n, 2);
    if (n == 2) {
        CHECK(fabsf(frames[1]->x - frames[0]->x - 13) < 0.01f);
        CHECK(fabsf(frames[1]->y - frames[0]->y - 37) < 0.01f);
        CHECK(fabsf(frames[0]->y + frames[0]->h - (frames[1]->y + frames[1]->h + 13)) < 0.01f);
    }
    arena_free(a);
}

TEST(mermaid_architecture_routes_have_at_most_two_turns) {
    Arena *a = arena_new(0);
    MermaidScene s;
    const MermaidItem *ic[4];
    // b first, at (0, 0), a above it, c right of b: a:R -- L:c goes right, down, right.
    CHECK(draw(a,
               "architecture-beta\n  service b(server)\n  service a(server)\n"
               "  service c(server)\n  a:B -- T:b\n  b:R -- L:c\n  a:R -- L:c\n  a:R -- R:c\n",
               &s));
    if (arch_icons(&s, ic, 4) == 3) {
        f32 ax = ic[1]->x + 56, ay = ic[1]->y + 28, cx = ic[2]->x, cy = ic[2]->y + 28;
        const MermaidItem *l = NULL;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->count == 4 && point_at(&s, it, 0, ax, ay) &&
                point_at(&s, it, 3, cx, cy))
                l = it;
        }
        CHECK(point_at(&s, l, 1, (ax + cx) * 0.5f, ay));
        CHECK(point_at(&s, l, 2, (ax + cx) * 0.5f, cy));
        // Both by the right: out past the farther one by the padding.
        l = NULL;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->count == 4 && point_at(&s, it, 3, cx + 56, cy))
                l = it;
        }
        CHECK(point_at(&s, l, 0, ax, ay));
        CHECK(point_at(&s, l, 1, cx + 56 + 13, ay));
        CHECK(point_at(&s, l, 2, cx + 56 + 13, cy));
    }
    // b first, a left of it, c below b: a:B -- T:c goes down, right, down, and both by the
    // bottom go below the lower one.
    CHECK(draw(a,
               "architecture-beta\n  service b(server)\n  service a(server)\n"
               "  service c(server)\n  a:R -- L:b\n  b:B -- T:c\n  a:B -- T:c\n  a:B -- B:c\n",
               &s));
    if (arch_icons(&s, ic, 4) == 3) {
        f32 ax = ic[1]->x + 28, ay = ic[1]->y + 56, cx = ic[2]->x + 28, cy = ic[2]->y;
        const MermaidItem *l = NULL;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->count == 4 && point_at(&s, it, 3, cx, cy) &&
                point_at(&s, it, 0, ax, ay))
                l = it;
        }
        CHECK(point_at(&s, l, 1, ax, (ay + cy) * 0.5f));
        CHECK(point_at(&s, l, 2, cx, (ay + cy) * 0.5f));
        l = NULL;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind == MERMAID_ITEM_LINE && it->count == 4 && point_at(&s, it, 3, cx, cy + 56))
                l = it;
        }
        CHECK(point_at(&s, l, 1, ax, cy + 56 + 13));
        CHECK(point_at(&s, l, 2, cx, cy + 56 + 13));
    }
    // One turn: right then down into a top, down then right into a left.
    CHECK(
        draw(a, "architecture-beta\n  service a(server)\n  service c(server)\n  a:R -- T:c\n", &s));
    if (arch_icons(&s, ic, 4) == 2) {
        CHECK(fabsf(ic[1]->x - ic[0]->x - 92) < 0.01f && fabsf(ic[1]->y - ic[0]->y - 88) < 0.01f);
        const MermaidItem *l = line_from(&s, ic[0]->x + 56, ic[0]->y + 28);
        CHECK(l && l->count == 3);
        CHECK(point_at(&s, l, 1, ic[1]->x + 28, ic[0]->y + 28));
        CHECK(point_at(&s, l, 2, ic[1]->x + 28, ic[1]->y));
    }
    CHECK(
        draw(a, "architecture-beta\n  service a(server)\n  service c(server)\n  a:B -- L:c\n", &s));
    if (arch_icons(&s, ic, 4) == 2) {
        const MermaidItem *l = line_from(&s, ic[0]->x + 28, ic[0]->y + 56);
        CHECK(l && l->count == 3);
        CHECK(point_at(&s, l, 1, ic[0]->x + 28, ic[1]->y + 28));
        CHECK(point_at(&s, l, 2, ic[1]->x, ic[1]->y + 28));
    }
    // Leftward and upward: b left of a, c above a.
    CHECK(draw(a,
               "architecture-beta\n  service a(server)\n  service b(server)\n"
               "  service c(server)\n  a:L -- R:b\n  a:T -- B:c\n",
               &s));
    if (arch_icons(&s, ic, 4) == 3) {
        CHECK(fabsf(ic[0]->x - ic[1]->x - 92) < 0.01f && fabsf(ic[0]->y - ic[1]->y) < 0.01f);
        CHECK(fabsf(ic[0]->y - ic[2]->y - 88) < 0.01f && fabsf(ic[0]->x - ic[2]->x) < 0.01f);
        const MermaidItem *l = line_from(&s, ic[0]->x, ic[0]->y + 28);
        CHECK(point_at(&s, l, 1, ic[1]->x + 56, ic[1]->y + 28));
        l = line_from(&s, ic[0]->x + 28, ic[0]->y);
        CHECK(point_at(&s, l, 1, ic[2]->x + 28, ic[2]->y + 56));
    }
    arena_free(a);
}

TEST(mermaid_architecture_junctions_titles_and_pictograms) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "architecture-beta\n  service a(server)[A]\n  junction j\n  service b(disk)[B]\n"
               "  a:R -[a long title]- L:j\n  j:B -- T:b\n",
               &s));
    const MermaidItem *ic[4], *disc = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_DIM)
            disc = &s.items[i];
    CHECK(disc && fabsf(disc->w - 8) < 0.01f && fabsf(disc->radius - 4) < 0.01f);
    CHECK_EQ(arch_icons(&s, ic, 4), 2);
    if (disc && arch_icons(&s, ic, 4) == 2) {
        f32 jx = disc->x + 4, jy = disc->y + 4;
        // Edges meet a junction at its middle.
        const MermaidItem *in = line_from(&s, ic[0]->x + 56, ic[0]->y + 28);
        CHECK(in && point_at(&s, in, in->count - 1, jx, jy));
        CHECK(line_from(&s, jx, jy) != NULL);
        // The edge's title on its patch, at the middle of its longest piece.
        const MermaidItem *t = text_item(&s, "a long title");
        CHECK(t && fabsf(text_x(t) - (ic[0]->x + 56 + jx) * 0.5f) < 0.01f);
        CHECK(t && fabsf(t->y + t->h * 0.5f - jy) < 0.01f);
    }
    // Each built-in icon has its own pictogram, in the page's tone; an unknown one a mark.
    const char *icons[] = {"server", "database", "disk", "internet", "cloud"};
    const u32 parts[] = {6, 5, 3, 5, 4};
    for (u32 k = 0; k < 5; k++) {
        char text[96];
        snprintf(text, sizeof text, "architecture-beta\n  service a(%s)[A]\n", icons[k]);
        CHECK(draw(a, text, &s));
        CHECK(!text_item(&s, "?"));
        CHECK(arch_icons(&s, ic, 4) == 1 && page_items_in(&s, ic[0]) == parts[k]);
    }
    CHECK(draw(a, "architecture-beta\n  service a(aws:lambda)[A]\n", &s));
    const MermaidItem *mark = text_item(&s, "?");
    CHECK(mark && mark->font == MERMAID_BOLD && mark->fill.tone == MERMAID_TONE_PAGE);
    CHECK(arch_icons(&s, ic, 4) == 1 && mark && fabsf(mark->y - (ic[0]->y + 20)) < 0.01f);
    // No icon, or a text: a square of the node's tone, the text in it.
    CHECK(draw(a, "architecture-beta\n  service a(\"db 1\")[A]\n  service b[B]\n", &s));
    const MermaidItem *sq[4];
    CHECK_EQ(rects_of(&s, MERMAID_TONE_NODE, -1, sq, 4), 2);
    const MermaidItem *t = text_item(&s, "db 1");
    CHECK(t && rects_of(&s, MERMAID_TONE_NODE, -1, sq, 4) == 2 && text_in(t, sq[0], 4));
    CHECK(sq[0]->stroke.tone == MERMAID_TONE_EDGE && fabsf(sq[0]->stroke_w - 1.25f) < 0.01f);
    arena_free(a);
}

TEST(mermaid_architecture_ids_declarations_and_titles) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Ids hold letters, digits, `_`, `-` and anything not ASCII; an edge's dashes end them.
    CHECK(draw(a,
               "architecture-beta\n  service my-db_2(database)[D]\n  service zé9(server)[Z]\n"
               "  service Zz(server)[Y]\n  my-db_2:R--L:zé9\n  Zz:L <--> R:my-db_2\n",
               &s));
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 2);
    CHECK(draw(a, "architecture-beta\n  service a[A]\n  service b[B]\n  a:R-[t]-L:b\n", &s));
    CHECK(text_item(&s, "t") != NULL);
    // A title line is the picture's; the front matter's comes first.
    CHECK(draw(a, "architecture-beta\n  title Shown\n  service a[A]\n", &s));
    CHECK(text_item(&s, "Shown") != NULL);
    CHECK(draw(a, "---\ntitle: Front\n---\narchitecture-beta\n  title Line\n  service a[A]\n", &s));
    CHECK(text_item(&s, "Front") && !text_item(&s, "Line"));
    // Declarations with spaces and tabs before `in`; a junction in a group.
    CHECK(draw(a,
               "architecture-beta\n  group g[G]\n  service a[A]\tin g\n  junction j in g\n"
               "  a:R -- L:j\n",
               &s));
    CHECK(draw(a, "architecture-beta\n  service a(server)[ A <b>bold</b> ]\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]x\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A] inside g\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service (server)[A]\n", &s));
    CHECK(!draw(a, "architecture-beta\n  group g[G]\n  service g[A]\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  group a[G]\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a(server\n", &s) || text_item(&s, "a") == NULL);
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  a:R -- L:a extra\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:R -[t- L:b\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:R -[t]x L:b\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:R -- L\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:R -- Lb\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:R --\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a R -- L:b\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:\n", &s));
    CHECK(!draw(a, "architecture-beta junk\n  service a[A]\n", &s));
    // Groups nest 16 deep, services and edges stop at 200 and 300.
    char text[16384];
    usize n = (usize)snprintf(text, sizeof text, "architecture-beta\n  group g0[G]\n");
    for (u32 i = 1; i < 16; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "  group g%u[G] in g%u\n", i, i - 1);
    snprintf(text + n, sizeof text - n, "  service a[A] in g15\n");
    CHECK(draw(a, text, &s));
    n += (usize)snprintf(text + n, sizeof text - n, "  group g16[G] in g15\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, sizeof text, "architecture-beta\n");
    for (u32 i = 0; i < 200; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "  service s%u\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, sizeof text - n, "  service s200\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, sizeof text, "architecture-beta\n  service a\n  service b\n");
    for (u32 i = 0; i < 300; i++) n += (usize)snprintf(text + n, sizeof text - n, "  a:R--L:b\n");
    CHECK(draw(a, text, &s));
    snprintf(text + n, sizeof text - n, "  a:R--L:b\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, sizeof text, "architecture-beta\n");
    for (u32 i = 0; i < 64; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "  group g%u\n", i);
    snprintf(text + n, sizeof text - n, "  service a in g63\n");
    CHECK(draw(a, text, &s));
    snprintf(text + n, sizeof text - n, "  group g64\n  service a in g63\n");
    CHECK(!draw(a, text, &s));
    arena_free(a);
}

// The dashed frames of groups, in the order they are drawn; their count.
static u32 arch_frames(const MermaidScene *s, const MermaidItem **out, u32 cap) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++)
        if (s->items[i].kind == MERMAID_ITEM_RECT && s->items[i].dash == MERMAID_DASHED)
            out[n++] = &s->items[i];
    return n;
}

TEST(mermaid_architecture_placement_frames_and_ends_in_detail) {
    Arena *a = arena_new(0);
    MermaidScene s;
    const MermaidItem *ic[6], *fr[3];
    // Sets not joined: one step apart, each from its leftmost service; a cell taken by
    // another set does not push.
    CHECK(draw(a,
               "architecture-beta\n  service a(server)\n  service b(server)\n  service c(server)\n "
               " service d(server)\n"
               "  service e(server)\n  a:L -- R:b\n  c:R -- L:d\n",
               &s));
    CHECK_EQ(arch_icons(&s, ic, 6), 5);
    if (arch_icons(&s, ic, 6) == 5) {
        // b is left of a; then c and d; then e.
        CHECK(ic[1]->x == ic[0]->x - 92 && ic[2]->x == ic[0]->x + 92);
        CHECK(ic[3]->x == ic[2]->x + 92 && ic[4]->x == ic[3]->x + 92);
        CHECK(ic[4]->y == ic[0]->y);
    }
    // The widest title of any service, and the widest of any edge, make the steps.
    CHECK(
        draw(a,
             "architecture-beta\n  service a[A]\n  service b[A title of 120 px]\n"
             "  service c(server)\n  a:R -- L:c\n  b:R -[x]- L:c\n  a:B -[a title, 112 px]- T:b\n",
             &s));
    if (arch_icons(&s, ic, 6) == 3) {
        CHECK(ic[2]->x - ic[0]->x == 136 + 36 + 112 + 16);
        CHECK(fabsf(ic[1]->y - ic[0]->y - (56 + 22.4f + 32 + 16)) < 0.01f);
    }
    // With a small gap, four cells between columns.
    MermaidMetrics close = {8, 16, 4};
    CHECK(mermaid_draw(
        a,
        str_from_cstr(
            "architecture-beta\n  service a(server)\n  service b(server)\n  a:R -- L:b\n"),
        close, &s));
    CHECK(arch_icons(&s, ic, 6) == 2 && ic[1]->x - ic[0]->x == 56 + 32);
    // A frame holds its services, their titles, and its groups: a padding round the lot.
    CHECK(draw(a,
               "architecture-beta\n  group o[O]\n  group i[I] in o\n"
               "  service l(server)[A wide title of 160.] in o\n"
               "  service r(server) in i\n  l:R -- L:r\n",
               &s));
    CHECK(arch_frames(&s, fr, 3) == 2 && arch_icons(&s, ic, 6) == 2);
    if (arch_frames(&s, fr, 3) == 2 && arch_icons(&s, ic, 6) == 2) {
        CHECK(fr[0]->x == ic[0]->x + 28 - 80 - 13 && fr[0]->x == 0);
        CHECK(fr[0]->x + fr[0]->w == fr[1]->x + fr[1]->w + 13);
        CHECK(fr[1]->x == ic[1]->x - 13 && fr[1]->y == ic[1]->y - 37);
    }
    // Ends on a group's frame by every side.
    CHECK(
        draw(a,
             "architecture-beta\n  group g[G]\n  service s(server) in g\n  service l\n  service r\n"
             "  service t\n  service b(server)\n  s{group}:L -- R:l\n  s{group}:R -- L:r\n"
             "  s{group}:T -- B:t\n  s{group}:B -- T:b\n",
             &s));
    CHECK(arch_frames(&s, fr, 3) == 1);
    if (arch_frames(&s, fr, 3) == 1) {
        const MermaidItem *g = fr[0];
        u32 on = 0;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_DIM) continue;
            MermaidPoint p = s.points[it->first];
            CHECK(it->stroke_w == 1.5f && it->count == 2);
            on += fabsf(p.x - g->x) < 0.01f || fabsf(p.x - (g->x + g->w)) < 0.01f ||
                  fabsf(p.y - g->y) < 0.01f || fabsf(p.y - (g->y + g->h)) < 0.01f;
        }
        CHECK_EQ(on, 4);
    }
    // Both by the left, or both by the top: out past the nearer one by the padding.
    CHECK(draw(a,
               "architecture-beta\n  service b(server)\n  service a(server)\n  service c(server)\n "
               " a:B -- T:b\n"
               "  b:R -- L:c\n  a:L -- L:c\n",
               &s));
    if (arch_icons(&s, ic, 6) == 3) {
        const MermaidItem *l = line_from(&s, ic[1]->x, ic[1]->y + 28);
        CHECK(l && l->count == 4 && point_at(&s, l, 1, ic[1]->x - 13, ic[1]->y + 28));
    }
    CHECK(draw(a,
               "architecture-beta\n  service b(server)\n  service a(server)\n  service c(server)\n "
               " a:R -- L:b\n"
               "  b:B -- T:c\n  a:T -- T:c\n",
               &s));
    if (arch_icons(&s, ic, 6) == 3) {
        const MermaidItem *l = line_from(&s, ic[1]->x + 28, ic[1]->y);
        CHECK(l && l->count == 4 && point_at(&s, l, 1, ic[1]->x + 28, ic[1]->y - 13));
    }
    // A title on a route with turns: at the middle of its longest piece.
    CHECK(draw(a,
               "architecture-beta\n  service b(server)\n  service a(server)\n  service c(server)\n "
               " a:B -- T:b\n"
               "  b:R -- L:c\n  a:R -[t]- L:c\n",
               &s));
    const MermaidItem *t = text_item(&s, "t");
    if (t && arch_icons(&s, ic, 6) == 3) {
        CHECK(fabsf(text_x(t) - (ic[1]->x + 56 + (ic[2]->x - ic[1]->x - 56) * 0.5f)) < 0.01f);
        CHECK(fabsf(t->y + 8 - (ic[1]->y + 28 + ic[2]->y + 28) * 0.5f) < 0.01f);
    }
    // Junctions draw no icon; with a large font, thick lines and a large disc.
    MermaidMetrics big = {8, 90, 24};
    CHECK(
        mermaid_draw(a,
                     str_from_cstr("architecture-beta\n  group g[G]\n  service a(server)[A] in g\n"
                                   "  junction j\n  a:R -- L:j\n"),
                     big, &s));
    CHECK(arch_icons(&s, ic, 6) == 1 && arch_frames(&s, fr, 3) == 1 && fr[0]->stroke_w == 7);
    const MermaidItem *disc = rect_filled(&s, MERMAID_TONE_DIM, 0);
    CHECK(disc && fabsf(disc->w - 45) < 0.01f);
    MermaidMetrics tiny = {4, 4, 4};
    CHECK(mermaid_draw(a, str_from_cstr("architecture-beta\n  junction j\n"), tiny, &s));
    disc = rect_filled(&s, MERMAID_TONE_DIM, 0);
    CHECK(disc && disc->w == 4 && disc->stroke_w == 0);
    // Texts are plain; the mark of an unknown icon is in its middle; a quote alone is no text.
    CHECK(draw(a, "architecture-beta\n  service a(\"t\")[A]\n  service b(\")[B]\n", &s));
    t = text_item(&s, "A");
    const MermaidItem *ti = text_item(&s, "t"), *mark = text_item(&s, "?");
    CHECK(t && t->font == 0 && ti && ti->font == 0 && mark);
    if (mark && arch_icons(&s, ic, 6) == 1) {
        CHECK(fabsf(text_x(mark) - (ic[0]->x + 28)) < 0.01f && ic[0]->stroke_w == 0);
    }
    // Ids: letters at either end of the alphabet, digits, and bytes above ASCII.
    CHECK(draw(
        a, "architecture-beta\n  service aAzZ09\n  service \xd0\x80\n  aAzZ09:R -- L:\xd0\x80\n",
        &s));
    CHECK(!draw(a, "architecture-beta\n  service b(server)\n  service a\x7f\n", &s));
    // What is refused stays refused after a service that is fine.
    const char *bad[] = {
        "  service a[A]x\n",
        "  service a(server)[A\n",
        "  service a in nowhere\n",
        "  service a in b\n",
        "  b:\n",
        "  b:Q -- L:b\n",
        "  b:R -- L\n",
        "  b:R -[t- L:b\n",
        "  b:R -- Lb\n",
        "  b:R -[t]x L:b\n",
        "  b R -- L:b\n",
        "  b:R -- L:b x\n",
        "  service (x)\n",
        "  group g[G\n",
    };
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) {
        char text[128];
        snprintf(text, sizeof text, "architecture-beta\n  service b\n%s", bad[i]);
        if (draw(a, text, &s)) {
            CHECK(!bad[i]);
            printf("    drawn: %s", bad[i]);
        }
    }
    CHECK(!draw(a, "---\ntitle: T\n---\narchitecture-beta\n  group g[G]\n", &s));
    char text[4096];
    usize n = (usize)snprintf(text, sizeof text, "architecture-beta\n  service b\n  group g0\n");
    for (u32 i = 1; i < 17; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "  group g%u in g%u\n", i, i - 1);
    CHECK(!draw(a, text, &s));
    arena_free(a);
}

TEST(mermaid_architecture_refuses_what_is_malformed) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(!draw(a, "architecture-beta\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  a:R -- L:b\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service a[B]\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A] in nowhere\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:X -- L:b\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A]\n  service b\n  a:R -> L:b\n", &s));
    CHECK(!draw(a, "architecture-beta\n  service a[A\n", &s));
    CHECK(!draw(a, "architecture-beta\n  server a[A]\n", &s));
    CHECK(!draw(a, "architecture-beta\n  group g[G]\n", &s)); // nothing to draw
    arena_free(a);
}

// --- C4 -------------------------------------------------------------------------------------

static const char *k_context =
    "C4Context\n"
    "  title System Context diagram for Internet Banking System\n"
    "  Enterprise_Boundary(b0, \"BankBoundary0\") {\n"
    "    Person(customerA, \"Banking Customer A\", \"A customer of the bank, with personal bank "
    "accounts.\")\n"
    "    Person_Ext(customerC, \"Banking Customer C\", \"desc\")\n"
    "    System(SystemAA, \"Internet Banking System\", \"Allows customers to view information.\")\n"
    "    System_Boundary(b2, \"BankBoundary2\") {\n"
    "      System(SystemA, \"Banking System A\")\n"
    "      SystemDb(SystemD, \"Banking System D Database\")\n"
    "    }\n"
    "    SystemQueue_Ext(SystemG, \"Queue G\", $descr=\"Named description\")\n"
    "  }\n"
    "  BiRel(customerA, SystemAA, \"Uses\")\n"
    "  Rel(SystemAA, SystemA, \"Sends e-mails\", \"SMTP\")\n"
    "  Rel_Back(SystemD, SystemG, \"Reads\")\n"
    "  UpdateElementStyle(customerA, $fontColor=\"red\", $bgColor=\"grey\", $borderColor=\"red\")\n"
    "  UpdateRelStyle(SystemAA, SystemA, $textColor=\"blue\", $lineColor=\"blue\", "
    "$offsetY=\"-10\")\n";

TEST(mermaid_c4_elements_texts_and_title) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_context, &s));
    CHECK(!strcmp(s.kind, "c4"));
    CHECK(text_item(&s, "System Context diagram for Internet Banking System") != NULL);
    const MermaidItem *label = text_item(&s, "Banking Customer A"),
                      *kind = text_item(&s, "<<person>>");
    CHECK(label && kind);
    if (label && kind) {
        CHECK(label->font & MERMAID_BOLD);
        CHECK(kind->y < label->y);
        CHECK(label->fill.tone == MERMAID_TONE_RGB && label->fill.rgb == 0xff0000);
    }
    CHECK(text_item(&s, "<<external_person>>") != NULL);
    CHECK(text_item(&s, "<<system_db>>") != NULL);
    CHECK(text_item(&s, "<<external_system_queue>>") != NULL);
    CHECK(text_item(&s, "Named description") != NULL);
    CHECK(text_item(&s, "[SMTP]") != NULL);
    CHECK(text_item(&s, "[ENTERPRISE]") != NULL);
    CHECK(text_item(&s, "[SYSTEM]") != NULL);
    // The description is wrapped inside the box.
    CHECK(text_item(&s, "A customer of the bank,") != NULL);
    // The person's box is grey as its style says.
    bool grey = false;
    for (u32 i = 0; i < s.item_count; i++)
        grey |= s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_RGB &&
                s.items[i].fill.rgb == 0x808080 && s.items[i].stroke.rgb == 0xff0000;
    CHECK(grey);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_c4_boundaries_hold_their_elements) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_context, &s));
    const MermaidItem *outer = NULL, *inner = NULL;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind != MERMAID_ITEM_RECT || it->dash != MERMAID_DASHED) continue;
        if (!outer)
            outer = it;
        else
            inner = it;
    }
    CHECK(outer && inner);
    const MermaidItem *a_label = text_item(&s, "Banking System A"),
                      *top = text_item(&s, "BankBoundary2"),
                      *aa = text_item(&s, "Internet Banking System");
    CHECK(a_label && top && aa);
    if (outer && inner && a_label && top && aa) {
        CHECK(inner->x > outer->x && inner->y > outer->y);
        CHECK(inner->x + inner->w < outer->x + outer->w);
        CHECK(inner->y + inner->h < outer->y + outer->h);
        CHECK(a_label->y > inner->y && a_label->y < inner->y + inner->h);
        CHECK(text_x(a_label) > inner->x && text_x(a_label) < inner->x + inner->w);
        CHECK(top->align == MERMAID_LEFT && top->y < a_label->y);
        // The elements of b0 come before its boundaries: above them.
        CHECK(aa->y < inner->y);
    }
    arena_free(a);
}

TEST(mermaid_c4_elements_lie_apart_and_hold_their_texts) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "C4Container\n"
               "  Person(u, \"User\", \"Someone who uses the system every day\")\n"
               "  Container(w, \"Web\", \"Go\", \"Serves pages\")\n"
               "  Container_Ext(x, \"Other\")\n"
               "  Component(c, \"Part\", \"C\", \"Does one thing\")\n"
               "  Component_Ext(d, \"Far part\")\n"
               "  System(s, \"System\")\n",
               &s));
    const MermaidItem *boxes[8];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 8; i++) {
        const MermaidItem *it = &s.items[i];
        if (it->kind == MERMAID_ITEM_RECT && it->stroke_w > 0) boxes[n++] = it;
    }
    CHECK_EQ(n, 6);
    CHECK(texts_in_boxes(&s, boxes, n, 4, 24));
    CHECK(texts_apart(&s));
    // Darker for people and systems, lighter for containers, lightest for components; the
    // external ones grey.
    CHECK(boxes[0]->fill.tone == MERMAID_TONE_EDGE && boxes[1]->fill.tone == MERMAID_TONE_EDGE);
    CHECK(boxes[0]->fill.alpha > boxes[1]->fill.alpha);
    CHECK(boxes[1]->fill.alpha > boxes[3]->fill.alpha);
    CHECK(boxes[2]->fill.tone == MERMAID_TONE_DIM && boxes[4]->fill.tone == MERMAID_TONE_DIM);
    CHECK(boxes[5]->fill.alpha > boxes[1]->fill.alpha);
    // Light text on the dark boxes, the text's color on the light ones.
    const MermaidItem *user = text_item(&s, "User"), *part = text_item(&s, "Part");
    CHECK(user && user->fill.tone == MERMAID_TONE_PAGE);
    CHECK(part && part->fill.tone == MERMAID_TONE_TEXT);
    // All as wide; rows of four.
    for (u32 i = 1; i < n; i++) CHECK_EQ(boxes[i]->w, boxes[0]->w);
    CHECK(boxes[3]->y == boxes[0]->y && boxes[4]->y > boxes[0]->y + boxes[0]->h);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_c4_relations_arrows_colors_and_labels) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a, k_context, &s));
    // BiRel two heads, Rel one, Rel_Back one: four, one of them blue.
    u32 dim = heads(&s, MERMAID_TONE_DIM), blue = 0;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        blue += it->kind == MERMAID_ITEM_LINE && it->stroke.tone == MERMAID_TONE_RGB &&
                it->stroke.rgb == 0x0000ff;
    }
    CHECK_EQ(dim, 3);
    CHECK_EQ(heads(&s, MERMAID_TONE_RGB), 1);
    CHECK_EQ(blue, 1);
    const MermaidItem *uses = text_item(&s, "Uses"), *mail = text_item(&s, "Sends e-mails"),
                      *smtp = text_item(&s, "[SMTP]");
    CHECK(uses && mail && smtp);
    if (mail && smtp) {
        CHECK(mail->fill.rgb == 0x0000ff && smtp->y > mail->y);
    }
    arena_free(a);
}

TEST(mermaid_c4_rows_follow_the_layout_config) {
    Arena *a = arena_new(0);
    MermaidScene s;
    const char *five =
        "C4Container\n"
        "  Container(a, \"A\", \"Go\")\n  Container(b, \"B\")\n  Container(c, \"C\")\n"
        "  ContainerDb(d, \"D\")\n  Component(e, \"E\")\n";
    CHECK(draw(a, five, &s));
    const MermaidItem *ta = text_item(&s, "A"), *td = text_item(&s, "D"), *te = text_item(&s, "E");
    CHECK(ta && td && te);
    if (ta && td && te) {
        CHECK(fabsf(ta->y - td->y) < 16); // the cylinder's top pushes its text down a little
        CHECK(te->y > td->y + 32);
        CHECK_EQ(text_x(te), text_x(ta));
    }
    CHECK(text_item(&s, "[Go]") != NULL);
    char buf[512];
    snprintf(buf, sizeof buf, "%sUpdateLayoutConfig($c4ShapeInRow=\"2\", $c4BoundaryInRow=\"1\")\n",
             five);
    CHECK(draw(a, buf, &s));
    const MermaidItem *tb = text_item(&s, "B"), *tc = text_item(&s, "C");
    ta = text_item(&s, "A");
    CHECK(ta && tb && tc && ta->y == tb->y && tc->y > ta->y);
    arena_free(a);
}

TEST(mermaid_c4_deployment_nodes_and_dynamic) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "C4Deployment\n"
               "  Deployment_Node(mob, \"Customer's mobile device\", \"Apple iOS or Android\")\n"
               "  {\n"
               "    Container(app, \"Mobile App\", \"Xamarin\")\n"
               "  }\n"
               "  Node(dc, \"Data center\") {\n"
               "    Node_L(srv, \"Server\", \"Ubuntu\") {\n"
               "      ContainerDb(db, \"Database\", \"Oracle\")\n"
               "    }\n"
               "  }\n"
               "  Rel(app, db, \"Reads\", \"JDBC\")\n",
               &s));
    CHECK(text_item(&s, "[Apple iOS or Android]") != NULL);
    CHECK(text_item(&s, "[Ubuntu]") != NULL);
    CHECK(text_item(&s, "Mobile App") != NULL);
    CHECK(draw(a,
               "C4Dynamic\n"
               "  Container(c1, \"SPA\")\n  Component(c2, \"Sign In\")\n"
               "  RelIndex(1, c1, c2, \"Submits credentials to\", \"JSON/HTTPS\")\n"
               "  LAYOUT_TOP_DOWN()\n  SHOW_LEGEND()\n",
               &s));
    CHECK(text_item(&s, "Submits credentials to") != NULL);
    CHECK(text_item(&s, "1") == NULL);
    CHECK(inside(&s));
    arena_free(a);
}

// The boxes of C4 elements and the frames of boundaries, in the order drawn.
static u32 c4_boxes(const MermaidScene *s, const MermaidItem **out, u32 cap, bool frames) {
    u32 n = 0;
    for (u32 i = 0; i < s->item_count && n < cap; i++) {
        const MermaidItem *it = &s->items[i];
        bool frame = it->dash == MERMAID_DASHED;
        if ((it->kind == MERMAID_ITEM_RECT || it->kind == MERMAID_ITEM_POLYGON) &&
            it->stroke_w > 0 && frame == frames)
            out[n++] = it;
    }
    return n;
}

TEST(mermaid_c4_sizes_rows_and_gaps) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "C4Component\n"
               "  System(s, \"S\")\n"
               "  Container(c, \"C\", \"Go\", \"Does\")\n"
               "  Person(p, \"P\")\n"
               "  System(t, \"T\")\n"
               "  System(u, \"U\")\n",
               &s));
    const MermaidItem *b[6];
    CHECK_EQ(c4_boxes(&s, b, 6, false), 5);
    CHECK(b[0]->w == 216 && b[0]->h == 64); // two lines and the padding, at least 4 lines
    CHECK(b[1]->h == 5 * 16 + 20);          // <<container>>, C, [Go], a gap, Does
    CHECK(fabsf(b[2]->h - (2 * 16 + 20 + 35.2f)) < 0.01f); // room for the head
    CHECK(b[1]->x == b[0]->x + 216 + 48 && b[1]->y == b[0]->y);
    CHECK(b[4]->x == b[0]->x && b[4]->y == b[0]->y + b[1]->h + 48); // under the tallest
    CHECK(b[0]->radius == 3 && b[0]->stroke_w == 1);
    const MermaidItem *st = text_item(&s, "<<system>>"), *l = text_item(&s, "S");
    CHECK(st && l && st->y == b[0]->y + 10 && l->y == st->y + 16 && st->font == MERMAID_ITALIC);
    CHECK(l && l->x == b[0]->x + 108);
    const MermaidItem *go = text_item(&s, "[Go]"), *does = text_item(&s, "Does");
    CHECK(go && does && go->font == MERMAID_ITALIC && does->y == go->y + 32 && does->font == 0);
    const MermaidItem *pl = text_item(&s, "<<person>>");
    CHECK(pl && fabsf(pl->y - (b[2]->y + 10 + 35.2f)) < 0.01f);
    // The person's head is a disc in the text's color over the box.
    bool head = false;
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        head |= it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                it->w == 14.4f && it->radius == 7.2f && it->y == b[2]->y + 10;
    }
    CHECK(head);
    CHECK(inside(&s));
    arena_free(a);
}

TEST(mermaid_c4_boundaries_pad_and_rows) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "C4Context\n"
               "  System(top, \"Top\")\n"
               "  Boundary(b1, \"One\", \"kind\")\n"
               "  {\n"
               "    System(x, \"X\")\n"
               "  }\n"
               "  Boundary(b2, \"Two\") {\n"
               "  } System(late, \"Late\")\n"
               "  Boundary(b3, \"Three\") {\n"
               "  };\n"
               "  UpdateLayoutConfig(\"4\", \"2\")\n",
               &s));
    const MermaidItem *f[4], *e[4];
    CHECK_EQ(c4_boxes(&s, f, 4, true), 3);
    CHECK_EQ(c4_boxes(&s, e, 4, false), 3);
    // Elements first, both in the first row; the boundaries under them, two to a row.
    CHECK(e[0]->y == e[2]->y && e[0]->x < e[2]->x); // top and late
    CHECK(f[0]->y == e[0]->y + 64 + 48 && f[1]->y == f[0]->y && f[2]->y > f[0]->y + f[0]->h);
    CHECK(f[1]->x == f[0]->x + f[0]->w + 48 && f[2]->x == f[0]->x);
    // The inside: the head (label, [type]) and padding around the element.
    CHECK(e[1]->x == f[0]->x + 10 && e[1]->y == f[0]->y + 2 * 16 + 15);
    CHECK(f[0]->w == 216 + 20 && f[0]->h == 2 * 16 + 15 + 64 + 10);
    CHECK(f[1]->w == 12 * 8 + 20 && f[1]->h == 2 * 16 + 15 + 10);
    const MermaidItem *one = text_item(&s, "One"), *kind = text_item(&s, "[kind]");
    CHECK(one && kind && one->x == f[0]->x + 10 && one->y == f[0]->y + 7.5f &&
          kind->y == one->y + 16);
    CHECK(kind && kind->fill.tone == MERMAID_TONE_DIM && one->fill.tone == MERMAID_TONE_TEXT);
    CHECK(text_item(&s, "[system]") != NULL); // a Boundary's type when none is given
    CHECK(f[0]->radius == 4.8f && f[0]->fill.tone == MERMAID_TONE_NONE);
    // A layout of one boundary to a row stacks them.
    CHECK(draw(a,
               "C4Context\n  Boundary(b1, \"One\") {\n  }\n  Boundary(b2, \"Two\") {\n  }\n"
               "  UpdateLayoutConfig($c4BoundaryInRow=\"1\", $c4ShapeInRow=\"x\")\n",
               &s));
    CHECK_EQ(c4_boxes(&s, f, 4, true), 2);
    CHECK(f[1]->x == f[0]->x && f[1]->y == f[0]->y + f[0]->h + 48);
    CHECK(!draw(a, "C4Context\n  System(a, \"A\")\n  UpdateLayoutConfig(1, 2, 3)\n", &s));
    arena_free(a);
}

TEST(mermaid_c4_relations_meet_the_box_edges) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "C4Context\n"
               "  System(a, \"A\")\n  System(b, \"B\")\n  System(c, \"C\")\n  System(d, \"D\")\n"
               "  System(e, \"E\")\n"
               "  Rel(a, b, \"ab\")\n"
               "  Rel_Back(a, e, \"ae\", $techn=\"T\")\n"
               "  Rel(c, c, \"self\")\n"
               "  Rel(b, d, \"\")\n"
               "  UpdateRelStyle(a, b, $offsetX=\"5\", $offsetY=\"-7\", $textColor=\"red\")\n",
               &s));
    const MermaidItem *bx[6];
    CHECK_EQ(c4_boxes(&s, bx, 6, false), 5);
    const MermaidItem *lines[4];
    u32 n = 0;
    for (u32 i = 0; i < s.item_count && n < 4; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 2) lines[n++] = &s.items[i];
    CHECK_EQ(n, 3); // the relation to itself is not drawn
    if (n == 3) {
        // a to b: level, from a's right edge to b's left, shortened under the arrow head.
        MermaidPoint p0 = s.points[lines[0]->first], p1 = s.points[lines[0]->first + 1];
        CHECK(p0.x == bx[0]->x + 216 && p0.y == bx[0]->y + 32 && p1.x < bx[1]->x &&
              p1.x > bx[1]->x - 10);
        // a to e, the arrow at a: from a's bottom edge.
        MermaidPoint q0 = s.points[lines[1]->first], q1 = s.points[lines[1]->first + 1];
        CHECK(q1.y == bx[4]->y && q0.y > bx[0]->y + 64 && q0.y < bx[0]->y + 74);
    }
    CHECK_EQ(heads(&s, MERMAID_TONE_DIM), 3);
    const MermaidItem *ab = text_item(&s, "ab"), *ae = text_item(&s, "ae"),
                      *tt = text_item(&s, "[T]");
    CHECK(ab && ab->fill.rgb == 0xff0000 && ab->fill.tone == MERMAID_TONE_RGB);
    CHECK(ab && fabsf(ab->x - ((bx[0]->x + 216 + bx[1]->x) * 0.5f + 5)) < 0.01f);
    CHECK(ab && fabsf(ab->y - (bx[0]->y + 32 - 7 - 8)) < 0.01f);
    CHECK(ae && tt && tt->y == ae->y + 16 && tt->font == MERMAID_ITALIC &&
          tt->fill.tone == MERMAID_TONE_DIM);
    // The labels sit on a patch of the page.
    bool patch = false;
    for (u32 i = 0; ab && i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        patch |= it->kind == MERMAID_ITEM_RECT && it->fill.tone == MERMAID_TONE_PAGE &&
                 it->fill.alpha < 1 && text_in(ab, it, 0);
    }
    CHECK(patch);
    arena_free(a);
}

TEST(mermaid_c4_arguments_by_name_place_and_count) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(draw(a,
               "C4Container\n"
               "  Person(p, \"P\", $descr=\"Named\", $sprite=\"x\", $tags=\"t\", $link=\"l\")\n"
               "  Container(c, \"C\", \"T\", \"D\", \"sprite\", \"tags\", \"link\")\n"
               "  Container(c2, $label=\"Late label\", $techn=\"Rust\")\n"
               "  ContainerQueue(q, \"Q\")\n"
               "  System_Boundary(sb, \"SB\", \"tags\", \"link\") {\n  }\n"
               "  Container_Boundary(cb, \"CB\") {\n  }\n"
               "  Node_R(n, \"N\", \"Linux\", \"A node\") {\n  }\n"
               "  Rel(p, c, \"one, two\")\n"
               "  RelIndex(1, p, q, \"first\")\n"
               "  UpdateElementStyle(sb, $bgColor=\"#00ff00\", $fontColor=\"blue\", "
               "$borderColor=\"#123456\")\n"
               "  SHOW_LEGEND()\n  LAYOUT_LEFT_RIGHT\n  AddElementTag(\"v1\", $bgColor=\"red\")\n",
               &s));
    CHECK(text_item(&s, "Named") && text_item(&s, "D") && text_item(&s, "[T]"));
    CHECK(text_item(&s, "Late label") && text_item(&s, "[Rust]"));
    CHECK(text_item(&s, "one, two") && text_item(&s, "first"));
    CHECK(text_item(&s, "sprite") == NULL && text_item(&s, "x") == NULL);
    CHECK(text_item(&s, "[CONTAINER]") && text_item(&s, "[SYSTEM]") && text_item(&s, "[Linux]"));
    const MermaidItem *node = text_item(&s, "A node"), *sb = text_item(&s, "SB");
    CHECK(node && node->font == MERMAID_ITALIC);
    CHECK(sb && sb->fill.tone == MERMAID_TONE_RGB && sb->fill.rgb == 0x0000ff);
    bool green = false;
    for (u32 i = 0; i < s.item_count; i++)
        green |= s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.rgb == 0x00ff00 &&
                 s.items[i].stroke.rgb == 0x123456 && s.items[i].dash == MERMAID_DASHED;
    CHECK(green);
    // The queue lies on its side: its rim is upright, at the right end.
    CHECK(text_item(&s, "<<container_queue>>") != NULL);
    // More arguments than a statement has.
    CHECK(!draw(a, "C4Container\n  Container(c, \"C\", \"T\", \"D\", \"s\", \"t\", \"l\", \"x\")\n",
                &s));
    CHECK(!draw(a, "C4Context\n  System_Boundary(b, \"B\", \"t\", \"l\", \"x\") {\n  }\n", &s));
    CHECK(!draw(a,
                "C4Context\n  System(a, \"A\")\n  Rel(a, a, \"1\", \"2\", \"3\", \"4\", \"5\", "
                "\"6\", \"7\")\n",
                &s));
    CHECK(!draw(a, "C4Context\n  System(a, \"A\")\n  UpdateRelStyle(a, a, 1, 2, 3, 4, 5)\n", &s));
    CHECK(!draw(a, "C4Context\n  System(a, \"A\", $=\"x\")\n", &s));
    CHECK(!draw(a, "C4Context\n  System(a, \"A\", $descr)\n", &s));
    CHECK(!draw(a, "C4Context\n  System(, \"A\")\n", &s));
    CHECK(!draw(a, "C4Context\n  System(a, \"A\") trailing\n", &s));
    CHECK(!draw(a, "C4Context more\n  System(a, \"A\")\n", &s));
    CHECK(!draw(a, "C4Context\n  {\n", &s));
    CHECK(!draw(a, "C4Context\n  Rel(a, b) {\n", &s));
    CHECK(draw(a, "C4Context\n  System(a, \"A\")\n  Rel(a, a, \"x\")\n", &s));
    CHECK(!draw(a, "C4Context\n  System()\n  Boundary(b, \"B\")\n", &s));
    arena_free(a);
}

TEST(mermaid_c4_limits) {
    Arena *a = arena_new(0);
    MermaidScene s;
    char *text = arena_push(a, 64 * 1024, 1);
    usize n = (usize)snprintf(text, 64 * 1024, "C4Context\n");
    for (u32 i = 0; i < 300; i++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "System(e%u,x)\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "System(last,x)\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "C4Context\nSystem(a,x)\n");
    for (u32 i = 0; i < 300; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "Rel(a,a,x)\n");
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "Rel(a,a,x)\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "C4Context\n");
    for (u32 i = 0; i < 16; i++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "Boundary(b%u,x) {\n", i);
    for (u32 i = 0; i < 16; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "}\n");
    CHECK(draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "C4Context\n");
    for (u32 i = 0; i < 17; i++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "Boundary(b%u,x) {\n", i);
    for (u32 i = 0; i < 17; i++) n += (usize)snprintf(text + n, 64 * 1024 - n, "}\n");
    CHECK(!draw(a, text, &s));
    // 300 boundaries; more than 300 style statements.
    n = (usize)snprintf(text, 64 * 1024, "C4Context\n");
    for (u32 i = 0; i < 300; i++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "Boundary(b%u,x)\n", i);
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "Boundary(last,x)\n");
    CHECK(!draw(a, text, &s));
    n = (usize)snprintf(text, 64 * 1024, "C4Context\nSystem(a,x)\n");
    for (u32 i = 0; i < 300; i++)
        n += (usize)snprintf(text + n, 64 * 1024 - n, "UpdateLayoutConfig()\n");
    CHECK(draw(a, text, &s));
    snprintf(text + n, 64 * 1024 - n, "UpdateLayoutConfig()\n");
    CHECK(!draw(a, text, &s));
    arena_free(a);
}

// The element boxes (rectangles and cylinders with an outline, not dashed), in order.
static const MermaidItem *c4_box(const MermaidScene *s, u32 nth) {
    const MermaidItem *boxes[32];
    u32 n = c4_boxes(s, boxes, 32, false);
    return nth < n ? boxes[nth] : NULL;
}

// The left, top, right and bottom of an item.
static void c4_extent(const MermaidScene *s, const MermaidItem *it, f32 *x0, f32 *y0, f32 *x1,
                      f32 *y1) {
    if (it->kind == MERMAID_ITEM_RECT) {
        *x0 = it->x, *y0 = it->y, *x1 = it->x + it->w, *y1 = it->y + it->h;
        return;
    }
    *x0 = *y0 = 1e9f, *x1 = *y1 = -1e9f;
    for (u32 k = 0; k < it->count; k++) {
        MermaidPoint p = s->points[it->first + k];
        *x0 = MIN(*x0, p.x), *y0 = MIN(*y0, p.y), *x1 = MAX(*x1, p.x), *y1 = MAX(*y1, p.y);
    }
}

TEST(mermaid_c4_element_shapes_measure) {
    Arena *a = arena_new(0);
    MermaidScene s;
    f32 x0, y0, x1, y1;
    // 27 cells wide; two lines and the padding (10) above and below, four lines at least;
    // a person has room for a head, a database for its top.
    static const struct {
        const char *source;
        f32 h;
    } k_cases[] = {
        {"System(s, \"S\")", 64},
        {"System(s, \"S\", \"D\")", 4 * 16 + 20},
        {"Person(s, \"S\")", 2 * 16 + 20 + 35.2f},
        {"SystemDb(s, \"S\", \"D\")", 4 * 16 + 20 + 12.8f},
        {"SystemQueue(s, \"S\", \"D\")", 4 * 16 + 20},
        {"Container(s, \"S\", \"T\", \"D\")", 5 * 16 + 20},
        {"System(s, \"S<br><br>x\")", 4 * 16 + 20},
    };
    for (u32 i = 0; i < ARRAY_LEN(k_cases); i++) {
        char text[96];
        snprintf(text, sizeof text, "C4Context\n  %s\n", k_cases[i].source);
        CHECK(draw(a, text, &s));
        const MermaidItem *b = c4_box(&s, 0);
        CHECK(b != NULL);
        if (!b) continue;
        c4_extent(&s, b, &x0, &y0, &x1, &y1);
        CHECK(fabsf(x1 - x0 - 216) < 0.01f);
        if (fabsf(y1 - y0 - k_cases[i].h) > 0.01f) {
            CHECK(!k_cases[i].source);
            printf("    %s: %g tall\n", k_cases[i].source, (double)(y1 - y0));
        }
    }
    // The texts start a padding (and the room above) from the top, a line apart.
    CHECK(draw(a, "C4Context\n  Person(p, \"Name\", \"Does\")\n", &s));
    const MermaidItem *b = c4_box(&s, 0), *st = text_item(&s, "<<person>>"),
                      *name = text_item(&s, "Name"), *does = text_item(&s, "Does");
    CHECK(b && st && name && does);
    if (b && st && name && does) {
        CHECK(fabsf(st->y - (b->y + 10 + 35.2f)) < 0.01f && fabsf(name->y - st->y - 16) < 0.01f);
        CHECK(fabsf(does->y - name->y - 32) < 0.01f);
        CHECK(st->font == MERMAID_ITALIC && name->font == MERMAID_BOLD && does->font == 0);
        CHECK(fabsf(text_x(name) - (b->x + 108)) < 0.01f && b->radius == 3);
        // The head: 0.45 line around, a padding down; the shoulders under it.
        const MermaidItem *head = NULL, *shoulders = NULL;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->fill.tone != MERMAID_TONE_PAGE || it->stroke_w > 0) continue;
            if (it->kind == MERMAID_ITEM_RECT && it->w < 20) head = it;
            if (it->kind == MERMAID_ITEM_POLYGON && it->count == 18) shoulders = it;
        }
        CHECK(head && shoulders);
        if (head && shoulders) {
            CHECK(fabsf(head->w - 14.4f) < 0.01f && fabsf(head->y - (b->y + 10)) < 0.01f);
            CHECK(fabsf(head->x + 7.2f - (b->x + 108)) < 0.01f && head->radius == 7.2f);
            const MermaidPoint *p = &s.points[shoulders->first];
            f32 sy = b->y + 10 + 14.4f + 13.6f;
            CHECK(fabsf(p[0].x - (b->x + 108)) < 0.01f && fabsf(p[0].y - sy) < 0.01f);
            CHECK(fabsf(p[1].x - (b->x + 108 - 12.96f)) < 0.01f && fabsf(p[1].y - sy) < 0.01f);
            CHECK(fabsf(p[9].x - (b->x + 108)) < 0.01f && fabsf(p[9].y - (sy - 11.2f)) < 0.01f);
            CHECK(fabsf(p[17].x - (b->x + 108 + 12.96f)) < 0.01f);
        }
    }
    // A database stands, its ends 0.4 line high at most; a queue lies, its ends 0.6 line.
    CHECK(draw(a, "C4Context\n  SystemDb(d, \"D\")\n", &s));
    b = c4_box(&s, 0);
    const MermaidItem *rim = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 25) rim = &s.items[i];
    CHECK(b && b->kind == MERMAID_ITEM_POLYGON && b->count == 50 && rim);
    if (b && rim && b->count == 50) {
        c4_extent(&s, b, &x0, &y0, &x1, &y1);
        const MermaidPoint *p = &s.points[b->first], *q = &s.points[rim->first];
        CHECK(fabsf(p[0].x - x0) < 0.01f && fabsf(p[0].y - (y1 - 6.4f)) < 0.01f);
        CHECK(fabsf(p[12].x - (x0 + 108)) < 0.01f && fabsf(p[12].y - y1) < 0.01f);
        CHECK(fabsf(p[37].x - (x0 + 108)) < 0.01f && fabsf(p[37].y - y0) < 0.01f);
        CHECK(fabsf(q[0].x - x1) < 0.01f && fabsf(q[0].y - (y0 + 6.4f)) < 0.01f);
        CHECK(fabsf(q[12].y - (y0 + 12.8f)) < 0.01f && fabsf(q[24].x - x0) < 0.01f);
        CHECK(rim->stroke_w == 1 && b->stroke_w == 1);
    }
    CHECK(draw(a, "C4Context\n  SystemQueue(q, \"Q\")\n", &s));
    b = c4_box(&s, 0);
    rim = NULL;
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_LINE && s.items[i].count == 25) rim = &s.items[i];
    CHECK(b && b->count == 50 && rim);
    if (b && rim && b->count == 50) {
        c4_extent(&s, b, &x0, &y0, &x1, &y1);
        const MermaidPoint *p = &s.points[b->first], *q = &s.points[rim->first];
        CHECK(fabsf(p[0].x - (x0 + 9.6f)) < 0.01f && fabsf(p[0].y - y0) < 0.01f);
        CHECK(fabsf(p[12].x - x0) < 0.01f && fabsf(p[12].y - (y0 + 32)) < 0.01f);
        CHECK(fabsf(p[37].x - x1) < 0.01f && fabsf(p[37].y - (y0 + 32)) < 0.01f);
        CHECK(fabsf(q[0].x - (x1 - 9.6f)) < 0.01f && fabsf(q[0].y - y1) < 0.01f);
        CHECK(fabsf(q[12].x - (x1 - 19.2f)) < 0.01f && fabsf(q[12].y - (y0 + 32)) < 0.01f);
    }
    // The page under every shape, without an outline.
    u32 pages = 0;
    for (u32 i = 0; i < s.item_count; i++)
        pages += s.items[i].fill.tone == MERMAID_TONE_PAGE && s.items[i].count == 50 &&
                 s.items[i].stroke_w == 0;
    CHECK_EQ(pages, 1);
    // Thick lines with a large font.
    MermaidMetrics big = {8, 90, 24};
    CHECK(mermaid_draw(a, str_from_cstr("C4Context\n  System(s, \"S\")\n"), big, &s));
    CHECK(c4_box(&s, 0) && c4_box(&s, 0)->stroke_w == 7);
    arena_free(a);
}

TEST(mermaid_c4_texts_wrap_colors_and_labels) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // 196 pixels of text: 24 characters on a line.
    CHECK(draw(a, "C4Context\n  System(s, \"abcdefghijk mnopqrstuvwx\")\n", &s));
    CHECK(text_item(&s, "abcdefghijk mnopqrstuvwx") != NULL);
    CHECK(draw(a, "C4Context\n  System(s, \"abcdefghijkl mnopqrstuvwx\")\n", &s));
    CHECK(text_item(&s, "abcdefghijkl") && text_item(&s, "mnopqrstuvwx"));
    CHECK(draw(a, "C4Context\n  System(s, \"abcdefghijklmnopqrstuvwxyz1234\")\n", &s));
    CHECK(text_item(&s, "abcdefghijklmnopqrstuvwx") && text_item(&s, "yz1234"));
    // Every line of a label, a technology and a description.
    CHECK(draw(a, "C4Container\n  Container(c, \"L1<br>L2\", \"T1<br>T2\", \"D1<br>  D2\")\n", &s));
    const char *lines[] = {"L1", "L2", "[T1", "T2]", "D1", "D2"};
    for (u32 i = 0; i < 6; i++) CHECK(text_item(&s, lines[i]) != NULL);
    CHECK(text_item(&s, "T2]") && text_item(&s, "T2]")->font == MERMAID_ITALIC);
    // A boundary's label, type and description, every line.
    CHECK(draw(a,
               "C4Deployment\n  Deployment_Node(n, \"N1<br>N2\", \"Y1<br>Y2\", \"E1<br>E2\") {\n"
               "    Container(c, \"C\")\n  }\n",
               &s));
    const char *head[] = {"N1", "N2", "[Y1", "Y2]", "E1", "E2"};
    for (u32 i = 0; i < 6; i++) CHECK(text_item(&s, head[i]) != NULL);
    // Colors: the font and the border, each alone, for an element and a boundary.
    CHECK(draw(a,
               "C4Context\n  Boundary(b, \"B\") {\n    System(s, \"S\")\n  }\n"
               "  UpdateElementStyle(s, $fontColor=\"#ff0000\")\n"
               "  UpdateBoundaryStyle(b, $borderColor=\"#00ff00\", $fontColor=\"#0000ff\")\n",
               &s));
    const MermaidItem *t = text_item(&s, "S"), *bt = text_item(&s, "B");
    CHECK(t && t->fill.tone == MERMAID_TONE_RGB && t->fill.rgb == 0xff0000);
    CHECK(bt && bt->fill.tone == MERMAID_TONE_RGB && bt->fill.rgb == 0x0000ff);
    const MermaidItem *frames[2];
    CHECK(c4_boxes(&s, frames, 2, true) == 1 && frames[0]->stroke.rgb == 0x00ff00);
    CHECK(c4_box(&s, 0) && c4_box(&s, 0)->stroke.tone == MERMAID_TONE_EDGE);
    CHECK(draw(a,
               "C4Context\n  System(s, \"S\")\n  UpdateElementStyle(s, $borderColor=\"#00ff00\")\n",
               &s));
    CHECK(c4_box(&s, 0) && c4_box(&s, 0)->stroke.rgb == 0x00ff00);
    t = text_item(&s, "S");
    CHECK(t && t->fill.tone == MERMAID_TONE_PAGE);
    // Quotes are taken off, and blanks inside them; an empty description shows nothing.
    CHECK(draw(a, "C4Context\n  System(s, \" S \", \"\")\n", &s));
    CHECK(text_item(&s, "S") && !text_item(&s, "\"\""));
    CHECK(draw(a, "C4Context\n  System(s, \"a)b\")\n", &s));
    CHECK(text_item(&s, "a)b") != NULL);
    // A relation's label on a patch of the page, half a cell wider each side, moved by its
    // offsets, at most 1000.
    CHECK(draw(a,
               "C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n  Rel(a, b, \"uses\", \"T\")\n",
               &s));
    const MermaidItem *patch = NULL, *uses = text_item(&s, "uses");
    for (u32 i = 0; i < s.item_count; i++)
        if (s.items[i].kind == MERMAID_ITEM_RECT && s.items[i].fill.tone == MERMAID_TONE_PAGE &&
            fabsf(s.items[i].fill.alpha - 0.85f) < 0.01f)
            patch = &s.items[i];
    CHECK(patch && uses);
    if (patch && uses) {
        CHECK(patch->w == 32 + 8 && patch->h == 32 && patch->radius == 2);
        CHECK(fabsf(patch->x + 20 - (216 + 24)) < 0.01f);
        CHECK(fabsf(uses->y - patch->y) < 0.01f && uses->font == 0);
        CHECK(text_item(&s, "[T]") && text_item(&s, "[T]")->font == MERMAID_ITALIC);
    }
    CHECK(draw(a,
               "C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n  Rel(a, b, \"uses\")\n"
               "  UpdateRelStyle(a, b, $offsetX=\"5000\", $offsetY=\"-20\")\n",
               &s));
    uses = text_item(&s, "uses");
    const MermaidItem *ba = c4_box(&s, 0);
    CHECK(uses && ba && fabsf(text_x(uses) - ba->x - (240 + 1000)) < 0.01f);
    CHECK(uses && ba && fabsf(uses->y + 8 - (ba->y + 32 - 20)) < 0.01f);
    CHECK(draw(a,
               "C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n  Rel(a, b, \"uses\")\n"
               "  UpdateRelStyle(a, b, $offsetX=\"oops\")\n",
               &s));
    uses = text_item(&s, "uses");
    ba = c4_box(&s, 0);
    CHECK(uses && ba && fabsf(text_x(uses) - ba->x - 240) < 0.01f);
    // A relation with nothing to say has no patch.
    CHECK(draw(a, "C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n  Rel(a, b, \"\")\n", &s));
    for (u32 i = 0; i < s.item_count; i++)
        CHECK(!(s.items[i].fill.tone == MERMAID_TONE_PAGE && s.items[i].fill.alpha < 0.9f &&
                s.items[i].fill.alpha > 0.8f));
    arena_free(a);
}

TEST(mermaid_c4_layout_steps_and_boundaries) {
    Arena *a = arena_new(0);
    MermaidScene s;
    // Elements 48 apart (six cells, or 1.7 gaps), four in a row; then boundaries, two a row.
    CHECK(draw(a,
               "C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n  System(c, \"C\")\n"
               "  System(d, \"D\")\n  System(e, \"E\")\n",
               &s));
    const MermaidItem *bx[5];
    CHECK(c4_boxes(&s, bx, 5, false) == 5);
    if (c4_boxes(&s, bx, 5, false) == 5) {
        CHECK(bx[1]->x - bx[0]->x == 216 + 48 && bx[3]->y == bx[0]->y);
        CHECK(bx[4]->x == bx[0]->x && bx[4]->y - bx[0]->y == 64 + 48);
    }
    MermaidMetrics wide = {8, 16, 40};
    CHECK(mermaid_draw(a,
                       str_from_cstr("C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n"
                                     "  UpdateLayoutConfig($c4ShapeInRow=\"1\")\n"),
                       wide, &s));
    CHECK(c4_boxes(&s, bx, 5, false) == 2 && bx[1]->y - bx[0]->y == 64 + 68);
    CHECK(mermaid_draw(a, str_from_cstr("C4Context\n  System(a, \"A\")\n  System(b, \"B\")\n"),
                       wide, &s));
    CHECK(c4_boxes(&s, bx, 5, false) == 2 && bx[1]->x - bx[0]->x == 216 + 68);
    // Three boundaries: two in a row, the third under them; a long label widens its frame.
    CHECK(draw(a,
               "C4Context\n  System(top, \"T\")\n"
               "  Boundary(b1, \"A boundary label that is long, 48 characters..\") {\n"
               "    System(a, \"A\")\n  }\n"
               "  Boundary(b2, \"B\") {\n    System(b, \"B\")\n  }\n"
               "  Boundary(b3, \"An empty one, 20 ch.\") {\n  }\n",
               &s));
    const MermaidItem *fr[3];
    CHECK(c4_boxes(&s, fr, 3, true) == 3);
    CHECK(c4_boxes(&s, bx, 5, false) == 3);
    if (c4_boxes(&s, fr, 3, true) == 3 && c4_boxes(&s, bx, 5, false) == 3) {
        // b1: its label wrapped to what it holds; a head of three lines (with [system]) and
        // 15; inside, A, a padding from the sides and the bottom.
        CHECK(fr[0]->w == 216 + 20);
        CHECK(fr[0]->y == bx[0]->y + 64 + 48);
        CHECK(fabsf(bx[1]->y - (fr[0]->y + 3 * 16 + 15)) < 0.01f && bx[1]->x == fr[0]->x + 10);
        CHECK(fabsf(fr[0]->h - (3 * 16 + 15 + 64 + 10)) < 0.01f);
        CHECK(fr[1]->x == fr[0]->x + fr[0]->w + 48 && fr[1]->y == fr[0]->y);
        CHECK(fr[1]->w == 216 + 20);
        // b3, empty: as wide as its label, under the taller of the row.
        CHECK(fr[2]->x == fr[0]->x && fr[2]->y == fr[0]->y + fr[0]->h + 48);
        CHECK(fr[2]->w == 160 + 20 && fabsf(fr[2]->h - (2 * 16 + 15 + 10)) < 0.01f);
        CHECK(fr[0]->radius == 4.8f && fr[0]->stroke.tone == MERMAID_TONE_DIM);
        const MermaidItem *label = text_item(&s, "B");
        CHECK(label && label->align == MERMAID_LEFT);
    }
    // Boundaries in a boundary: the inner frame inside, a padding in and under the head.
    CHECK(draw(a,
               "C4Context\n  System(x, \"X\")\n  Enterprise_Boundary(o, \"O\") {\n"
               "    System_Boundary(i, \"I\") {\n      System(s, \"S\")\n    }\n  }\n"
               "  Rel(o, x, \"r\")\n",
               &s));
    CHECK(c4_boxes(&s, fr, 3, true) == 2);
    if (c4_boxes(&s, fr, 3, true) == 2) {
        CHECK(fr[1]->x == fr[0]->x + 10 && fabsf(fr[1]->y - (fr[0]->y + 2 * 16 + 15)) < 0.01f);
        CHECK(fabsf(fr[0]->h - (2 * 16 + 15 + fr[1]->h + 10)) < 0.01f);
        // A relation from a boundary leaves its frame.
        bool on_frame = false;
        for (u32 i = 0; i < s.item_count; i++) {
            const MermaidItem *it = &s.items[i];
            if (it->kind != MERMAID_ITEM_LINE || it->stroke.tone != MERMAID_TONE_DIM) continue;
            MermaidPoint p = s.points[it->first];
            on_frame |= fabsf(p.y - fr[0]->y) < 0.01f;
        }
        CHECK(on_frame);
    }
    // Shapes in a row: 16 at most, a number or the default.
    char text[4096];
    usize n = (usize)snprintf(text, sizeof text, "C4Context\n");
    for (u32 i = 0; i < 17; i++)
        n += (usize)snprintf(text + n, sizeof text - n, "  System(s%u, \"S\")\n", i);
    snprintf(text + n, sizeof text - n, "  UpdateLayoutConfig($c4ShapeInRow=\"40\")\n");
    CHECK(draw(a, text, &s));
    const MermaidItem *many[17];
    CHECK(c4_boxes(&s, many, 17, false) == 17 && many[15]->y == many[0]->y &&
          many[16]->y > many[0]->y);
    snprintf(text + n, sizeof text - n, "  UpdateLayoutConfig($c4ShapeInRow=\"x\")\n");
    CHECK(draw(a, text, &s));
    CHECK(c4_boxes(&s, many, 17, false) == 17 && many[3]->y == many[0]->y &&
          many[4]->y > many[0]->y);
    // The title of the front matter, before a title line; nothing to draw is refused even
    // with a title.
    CHECK(draw(a, "---\ntitle: Front\n---\nC4Context\n  title Line\n  System(s, \"S\")\n", &s));
    CHECK(text_item(&s, "Front") && !text_item(&s, "Line"));
    CHECK(!draw(a, "---\ntitle: T\n---\nC4Context\n", &s));
    CHECK(!draw(a, "---\ntitle: T\n---\nC4Context extra\n  System(s, \"S\")\n", &s));
    CHECK(!draw(a, "---\ntitle: T\n---\nC4Context\n  System(s, \"S\") x\n", &s));
    CHECK(!draw(a, "C4Context\n  Boundary(b, \"B\") {\n  }\n  {\n  }\n", &s));
    CHECK(!draw(a, "C4Context\n  System(s, \"S\")\n  {\n  }\n", &s));
    CHECK(!draw(a, "C4Context\n  System(s, \"S)\n", &s));
    CHECK(!draw(a, "C4Context\n  System(s, \"S\"\n", &s));
    CHECK(!draw(a, "C4Context\n  System\n", &s));
    CHECK(!draw(a, "C4Context\n  System(s, \"S\") {\n  }\n", &s));
    CHECK(!draw(a, "C4Context\n  Boundary(b, \"B\")\n  Boundary(b, \"B\")\n", &s));
    CHECK(!draw(a,
                "C4Context\n  System(s, \"S\")\n"
                "  UpdateElementStyle(s, \"#f00\", \"#0f0\", \"#00f\", x, y, z, w, v, u, t)\n",
                &s));
    arena_free(a);
}

TEST(mermaid_c4_refuses_what_is_malformed) {
    Arena *a = arena_new(0);
    MermaidScene s;
    CHECK(!draw(a, "C4Context\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A\")\n  Rel(a, nobody, \"x\")\n", &s));
    CHECK(!draw(a, "C4Context\n  Boundary(b, \"B\") {\n  Person(a, \"A\")\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A\")\n  }\n", &s));
    CHECK(!draw(a, "C4Context\n  Persona(a, \"A\")\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A)\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A\")\n  Person(a, \"B\")\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A\", \"d\", \"s\", \"t\", \"l\", \"extra\")\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A\") {\n  }\n", &s));
    CHECK(
        !draw(a, "C4Context\n  Person(a, \"A\")\n  UpdateElementStyle(b, $bgColor=\"red\")\n", &s));
    CHECK(!draw(a, "C4Context\n  Person(a, \"A\")\n  UpdateRelStyle(a, a, $lineColor=\"red\")\n",
                &s));
    arena_free(a);
}

TEST(mermaid_accessibility_reads_the_title_and_the_description) {
    Arena *a = arena_new(0);
    Str title, descr;
    mermaid_accessibility(a,
                          S("flowchart LR\n  accTitle: Build steps\n  accDescr: From source to "
                            "binary\n  A --> B\n"),
                          &title, &descr);
    CHECK_STR(title, S("Build steps"));
    CHECK_STR(descr, S("From source to binary"));
    arena_free(a);
}

TEST(mermaid_accessibility_joins_the_lines_of_a_block) {
    Arena *a = arena_new(0);
    Str title, descr;
    mermaid_accessibility(a, S("pie\naccDescr {\n  Two parts:\n  one and two\n}\n\"a\": 1\n"),
                          &title, &descr);
    CHECK_STR(title, S(""));
    CHECK_STR(descr, S("Two parts: one and two"));
    mermaid_accessibility(a, S("pie\naccDescr { all on one line }\naccTitle: After\n"), &title,
                          &descr);
    CHECK_STR(title, S("After"));
    CHECK_STR(descr, S("all on one line"));
    arena_free(a);
}

TEST(mermaid_accessibility_is_empty_without_the_lines) {
    Arena *a = arena_new(0);
    Str title = S("x"), descr = S("x");
    mermaid_accessibility(a, S("flowchart LR\n  accTitle\n  accTitles: no\n  A --> B\n"), &title,
                          &descr);
    CHECK_STR(title, S(""));
    CHECK_STR(descr, S(""));
    mermaid_accessibility(a, S("accDescr {\n never closed"), &title, &descr);
    CHECK_STR(descr, S("never closed"));
    arena_free(a);
}
