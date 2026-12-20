// Kanban boards ("kanban"): columns side by side, each with its cards stacked under its title.
//
// Understood: a column is a line as little indented as the first one, a card a line indented
// more, under the last column. Both are written `id[Text]`, `[Text]` or a bare `id` (the
// other brackets of a mindmap, `(...)`, `((...))`, `{{...}}`, `))...((`, `)...(`, are taken
// too, for their text). A card may end with `@{ key: value, ... }`: `ticket`, `assigned` and
// `priority` ('Very High', 'High', 'Low', 'Very Low') are shown, `icon`, `label` and keys not
// known are passed over. accTitle and accDescr lines are passed over; the title shown is the
// front matter's (a line `title ...` is a column, as in Mermaid). Refused: metadata on a
// column or written wrongly, brackets that do not close, more than 64 columns or 400 cards.
// Not done: the links of ticketBaseUrl (the ticket is plain text), cards nested under cards
// (they are shown as cards of the column), classes; a card's text is cut after 12 lines.
//
// Layout as Mermaid's: every column as wide as the widest card wants (within bounds), cards
// in a column one under the other, columns as tall as the tallest, a card's text wrapped, its
// ticket at the bottom left, its assignee at the bottom right, its priority a stripe down its
// left edge.
#include "text/mermaid_draw.h"

#include "base/grapheme.h"

#include <math.h>

#define MAX_COLUMNS 64
#define MAX_CARDS 400
#define MAX_LINES 12 // lines of a card's text shown

typedef struct Card {
    Str label, ticket, assigned;
    u8 priority; // Priority
    u32 column;
} Card;

typedef enum Priority {
    PRIORITY_NONE,
    PRIORITY_VERY_HIGH,
    PRIORITY_HIGH,
    PRIORITY_LOW,
    PRIORITY_VERY_LOW
} Priority;

typedef struct Board {
    Str titles[MAX_COLUMNS];
    u32 column_count;
    Card cards[MAX_CARDS];
    u32 card_count;
} Board;

// The lines of a label wrapped at `max_w` pixels, between words; a word wider than that is
// cut between characters. The lines point into the label.
static u32 wrap_label(MermaidMetrics m, Str label, f32 max_w, Str *out, u32 cap) {
    Str lines[32];
    u32 n = mermaid_label_lines(label, lines, 32), count = 0;
    for (u32 i = 0; i < n && count < cap; i++) {
        Str line = lines[i];
        usize at = 0;
        while (at < line.len && line.ptr[at] == ' ') at++;
        if (at >= line.len) {
            out[count++] = (Str){line.ptr, 0};
            continue;
        }
        while (at < line.len && count < cap) {
            usize best = at, end = at;
            while (end < line.len) {
                usize word_end = end;
                while (word_end < line.len && line.ptr[word_end] == ' ') word_end++;
                while (word_end < line.len && line.ptr[word_end] != ' ') word_end++;
                if (mermaid_text_width(m, str_sub(line, at, word_end)) > max_w) break;
                best = end = word_end;
            }
            if (best == at) {
                // One word alone is too wide: as many of its characters as fit, one at least.
                do {
                    usize next = grapheme_next(line, best);
                    if (next <= best) break; // mutate: ignore: grapheme_next always moves on
                    if (best > at && mermaid_text_width(m, str_sub(line, at, next)) > max_w) break;
                    best = next;
                } while (best < line.len && line.ptr[best] != ' ');
            }
            out[count++] = str_sub(line, at, best);
            at = best;
            while (at < line.len && line.ptr[at] == ' ') at++;
        }
    }
    return count;
}

// The text of a column or a card: `id`, `id[Text]`, `[Text]` and the other brackets. False
// when the brackets do not close at its end.
static bool read_node(Arena *arena, Str text, Str *label) {
    static const struct {
        const char *open, *close;
    } k_brackets[] = {{"((", "))"}, {"))", "(("}, {"{{", "}}"}, {"(", ")"}, {")", "("}, {"[", "]"}};
    usize at = 0;
    while (at < text.len && str_find_char(S("[({)"), text.ptr[at]) == STR_NPOS) at++;
    if (at == text.len) {
        if (!text.len) return false;
        *label = mermaid_label(arena, text);
        return true;
    }
    Str rest = str_sub(text, at, text.len);
    for (usize k = 0; k < ARRAY_LEN(k_brackets); k++) {
        Str open = str_from_cstr(k_brackets[k].open), close = str_from_cstr(k_brackets[k].close);
        if (!str_starts_with(rest, open) || !str_ends_with(rest, close)) continue;
        // Never true: no opener shares a character with its closer.
        if (rest.len < open.len + close.len) continue; // mutate: ignore: see above
        Str inner = str_sub(rest, open.len, rest.len - close.len);
        *label = mermaid_label(arena, inner);
        if (!label->len) *label = mermaid_label(arena, str_sub(text, 0, at));
        return true;
    }
    return false;
}

static Priority priority_of(Str value) {
    if (str_eq(value, S("Very High"))) return PRIORITY_VERY_HIGH;
    if (str_eq(value, S("High"))) return PRIORITY_HIGH;
    if (str_eq(value, S("Low"))) return PRIORITY_LOW;
    if (str_eq(value, S("Very Low"))) return PRIORITY_VERY_LOW;
    return PRIORITY_NONE;
}

// A value of the metadata, its quotes taken off.
static Str unquote(Str v) {
    v = str_trim(v);
    if (v.len >= 2 && (v.ptr[0] == '\'' || v.ptr[0] == '"') && v.ptr[v.len - 1] == v.ptr[0])
        v = str_trim(str_sub(v, 1, v.len - 1));
    return v;
}

// The first line of a label: a ticket or an assignee is shown on one.
static Str first_line(Str label) {
    usize nl = str_find_char(label, '\n');
    return nl == STR_NPOS ? label : str_sub(label, 0, nl);
}

// `key: value, key: 'value'` into the card. False when a piece has no colon or a quote does
// not close.
static bool read_metadata(Arena *arena, Str body, Card *card) {
    usize at = 0;
    while (at < body.len) { // mutate: ignore: at the end, an empty piece is passed over
        usize end = at;
        char quote = 0;
        while (end < body.len && (quote || body.ptr[end] != ',')) {
            char c = body.ptr[end];
            if (quote && c == quote)
                quote = 0;
            else if (!quote && (c == '\'' || c == '"'))
                quote = c;
            end++;
        }
        if (quote) return false;
        Str piece = str_trim(str_sub(body, at, end)), key, value;
        at = end + 1;
        if (!piece.len) continue;
        if (!mermaid_split(piece, S(":"), &key, &value) || !key.len) return false;
        value = unquote(value);
        if (str_eq(key, S("ticket")))
            card->ticket = first_line(mermaid_label(arena, value));
        else if (str_eq(key, S("assigned")))
            card->assigned = first_line(mermaid_label(arena, value));
        else if (str_eq(key, S("priority")))
            card->priority = (u8)priority_of(value);
    }
    return true;
}

static bool read_board(Arena *arena, const MermaidSource *src, Board *b) {
    if (src->head.len) return false;
    u32 column_indent = 0; // mutate: ignore: set by the first column before it is used
    for (u32 i = 0; i < src->count; i++) {
        Str line = src->lines[i].text;
        // There is no title statement: a line "title" is a node, as in Mermaid.
        if (mermaid_word(line, "accTitle", ":") || mermaid_word(line, "accDescr", ":{")) continue;
        bool is_column = !b->column_count || src->lines[i].indent <= column_indent;
        Str node = line, meta = {0};
        usize at = str_find(line, S("@{"));
        if (at != STR_NPOS) {
            if (line.ptr[line.len - 1] != '}' || is_column) return false;
            node = str_trim(str_sub(line, 0, at));
            meta = str_sub(line, at + 2, line.len - 1);
        }
        Str label;
        if (!read_node(arena, node, &label)) return false;
        if (is_column) {
            if (b->column_count >= MAX_COLUMNS) return false;
            if (!b->column_count) column_indent = src->lines[i].indent;
            b->titles[b->column_count++] = label;
            continue;
        }
        if (b->card_count >= MAX_CARDS) return false;
        Card *card = &b->cards[b->card_count++];
        *card = (Card){.label = label, .column = b->column_count - 1};
        if (meta.ptr && !read_metadata(arena, meta, card)) return false;
    }
    return b->column_count > 0;
}

static MermaidPaint priority_paint(u8 priority) {
    switch (priority) {
    case PRIORITY_VERY_HIGH:
        return mermaid_paint(MERMAID_TONE_BAD);
    case PRIORITY_HIGH:
        return mermaid_paint(MERMAID_TONE_WARN);
    case PRIORITY_LOW:
        return mermaid_paint(MERMAID_TONE_EDGE);
    default:
        return mermaid_paint_alpha(MERMAID_TONE_EDGE, 0.45f);
    }
}

bool mermaid_draw_kanban(MermaidScene *s, const MermaidSource *src) {
    Board *b = arena_push_zero(s->arena, sizeof *b, _Alignof(Board));
    if (!read_board(s->arena, src, b)) return false;
    MermaidMetrics m = s->m;
    f32 thin = MAX(1, roundf(m.line_h / 13));
    f32 pad = roundf(m.cell_w), card_pad = roundf(m.cell_w);
    // Every column as wide as its widest text wants, between 16 and 30 characters.
    f32 want = 0; // mutate: ignore: a column is at least 16 cells
    for (u32 i = 0; i < b->column_count; i++)
        want = MAX(want, mermaid_label_size(m, b->titles[i]).w);
    for (u32 i = 0; i < b->card_count; i++) {
        const Card *c = &b->cards[i];
        f32 meta = mermaid_text_width(m, c->ticket) + mermaid_text_width(m, c->assigned) +
                   (c->ticket.len && c->assigned.len ? 2 * m.cell_w : 0);
        want = MAX(want, MAX(mermaid_label_size(m, c->label).w, meta) + 2 * card_pad);
    }
    f32 col_w = CLAMP(want + 2 * pad, 16 * m.cell_w, 30 * m.cell_w);
    f32 card_w = col_w - 2 * pad, text_w = card_w - 2 * card_pad;
    f32 col_gap = roundf(MAX(m.gap * 0.5f, m.cell_w)), card_gap = roundf(m.line_h * 0.5f);
    f32 head_h = m.line_h * 2;

    // The height of every card, and of the tallest column.
    f32 *card_h = arena_alloc_n(s->arena, f32, MAX(b->card_count, 1u));
    f32 *col_h = arena_alloc_n(s->arena, f32, b->column_count);
    for (u32 i = 0; i < b->column_count; i++) col_h[i] = head_h;
    for (u32 i = 0; i < b->card_count; i++) {
        const Card *c = &b->cards[i];
        Str lines[MAX_LINES];
        u32 n = wrap_label(m, c->label, text_w, lines, MAX_LINES);
        bool meta = c->ticket.len || c->assigned.len;
        card_h[i] = (f32)(MAX(n, 1u) + (meta ? 1 : 0)) * m.line_h + 2 * card_pad;
        col_h[c->column] += card_h[i] + card_gap;
    }
    f32 tallest = 0; // mutate: ignore: every column is at least its head
    for (u32 i = 0; i < b->column_count; i++) tallest = MAX(tallest, col_h[i]);
    tallest += pad;

    MermaidPaint none = mermaid_paint(MERMAID_TONE_NONE), text = mermaid_paint(MERMAID_TONE_TEXT),
                 dim = mermaid_paint(MERMAID_TONE_DIM), page = mermaid_paint(MERMAID_TONE_PAGE);
    f32 radius = roundf(m.line_h * 0.3f);
    for (u32 i = 0; i < b->column_count; i++) {
        f32 x = (f32)i * (col_w + col_gap);
        mermaid_rect(s, x, 0, col_w, tallest, mermaid_series(i, 0.16f), mermaid_series(i, 0.5f),
                     thin, radius);
        mermaid_label_at(s, x + col_w * 0.5f, head_h * 0.5f, b->titles[i], MERMAID_CENTER,
                         MERMAID_BOLD, text);
    }
    f32 *next_y = arena_alloc_n(s->arena, f32, b->column_count);
    for (u32 i = 0; i < b->column_count; i++) next_y[i] = head_h;
    for (u32 i = 0; i < b->card_count; i++) {
        const Card *c = &b->cards[i];
        f32 x = (f32)c->column * (col_w + col_gap) + pad, y = next_y[c->column];
        next_y[c->column] += card_h[i] + card_gap;
        mermaid_rect(s, x, y, card_w, card_h[i], page, mermaid_paint_alpha(MERMAID_TONE_DIM, 0.5f),
                     thin, radius * 0.6f);
        if (c->priority != PRIORITY_NONE) {
            f32 stripe = MAX(3, roundf(m.cell_w * 0.45f));
            mermaid_rect(s, x, y, stripe, card_h[i], priority_paint(c->priority), none, 0,
                         stripe * 0.5f);
        }
        Str lines[MAX_LINES];
        u32 n = wrap_label(m, c->label, text_w, lines, MAX_LINES);
        for (u32 k = 0; k < n; k++)
            mermaid_text(s, x + card_pad, y + card_pad + (f32)k * m.line_h, lines[k], MERMAID_LEFT,
                         0, text);
        f32 meta_y = y + card_h[i] - card_pad - m.line_h;
        mermaid_text(s, x + card_pad, meta_y, c->ticket, MERMAID_LEFT, 0, dim);
        mermaid_text(s, x + card_w - card_pad, meta_y, c->assigned, MERMAID_RIGHT, 0, dim);
    }
    mermaid_finish(s, src->title);
    return true;
}
