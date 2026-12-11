#include "text/markdown_cells.h"

#include "base/grapheme.h"
#include "base/utf8.h"

#define MIN_COLS 8
#define MIN_COLUMN 3 // cells of a table's column, so that a wide character fits

u32 markdown_cells_width(Str text) {
    u32 cells = 0;
    for (usize at = 0; at < text.len;) {
        usize next = grapheme_next(text, at);
        cells += grapheme_width(str_sub(text, at, next));
        at = next;
    }
    return cells;
}

// A line being put together, and one that is done.
typedef struct Line {
    ByteBuf text;
    Array(MdCellRun) runs;
    u32 cells;
} Line;

typedef struct Done {
    Str text;
    MdCellRun *runs;
    u32 run_count, cells;
    u8 join;
} Done;

typedef Array(Done) Lines;

typedef struct Layout {
    Arena *arena;
    MdCells *out;
    u32 cols;
    usize first; // the row this call began at
} Layout;

static void line_put(Line *l, Str s, u8 flags, Str href) {
    if (!s.len) return;
    u32 from = (u32)l->text.len;
    array_append(&l->text, (const u8 *)s.ptr, s.len);
    l->cells += markdown_cells_width(s);
    if (!flags && !href.len) return;
    if (l->runs.len) {
        MdCellRun *last = &array_last(&l->runs);
        if (last->to == from && last->flags == flags && last->href.ptr == href.ptr &&
            last->href.len == href.len) {
            last->to = (u32)l->text.len;
            return;
        }
    }
    MdCellRun run = {from, (u32)l->text.len, flags, href};
    array_push(&l->runs, run);
}

static void line_spaces(Line *l, u32 n) {
    for (u32 i = 0; i < n; i++) array_push(&l->text, ' ');
    l->cells += n;
}

static void line_free(Line *l) {
    array_free(&l->text);
    array_free(&l->runs);
}

// Appends a finished line, its runs moved to where it lands.
static void line_put_done(Line *l, const Done *d) {
    u32 shift = (u32)l->text.len;
    array_append(&l->text, (const u8 *)d->text.ptr, d->text.len);
    l->cells += d->cells;
    for (u32 i = 0; i < d->run_count; i++) {
        MdCellRun run = d->runs[i];
        run.from += shift;
        run.to += shift;
        array_push(&l->runs, run);
    }
}

static Done line_done(Arena *arena, Line *l, u8 join) {
    Done d = {.text = str_dup(arena, (Str){(const char *)l->text.items, l->text.len}),
              .runs = arena_alloc_n(arena, MdCellRun, MAX(l->runs.len, 1)),
              .run_count = (u32)l->runs.len,
              .cells = l->cells,
              .join = join};
    if (l->runs.len) memcpy(d.runs, l->runs.items, l->runs.len * sizeof *d.runs);
    array_clear(&l->text);
    array_clear(&l->runs);
    l->cells = 0;
    return d;
}

static MdCellRow *emit(Layout *o, Line *l, u8 kind, u8 join, u32 pad) {
    Done d = line_done(o->arena, l, join);
    MdCellRow row = {.text = d.text,
                     .runs = d.runs,
                     .run_count = d.run_count,
                     .kind = kind,
                     .join = join,
                     .pad = pad};
    array_push(&o->out->rows, row);
    return &array_last(&o->out->rows);
}

static bool is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// The longest start of s that fits in `room` cells: one cluster at least.
static usize fitting(Str s, u32 room) {
    usize at = 0;
    u32 cells = 0;
    while (at < s.len) {
        usize next = grapheme_next(s, at);
        u32 w = grapheme_width(str_sub(s, at, next));
        if (at && cells + w > room) break;
        cells += w;
        at = next;
    }
    return at;
}

// Breaks spans into lines of at most `room` cells. Lines break at spaces; a
// word longer than a line is cut.
static void flow(Arena *arena, MdSpans spans, u8 base, u32 room, Lines *out) {
    Line cur = {0};
    usize begun = out->len;
    u8 join = MDC_NEW_LINE;
    bool space = false;
    u8 space_flags = 0;
    Str space_href = {0};
    for (u32 i = 0; i < spans.count; i++) {
        const MdSpan *sp = &spans.items[i];
        if (sp->line_break) {
            array_push(out, line_done(arena, &cur, join));
            join = MDC_NEW_LINE;
            space = false;
            continue;
        }
        Str text = sp->text, href = sp->href;
        u8 flags = base | sp->flags;
        if (sp->image) {
            text = str_fmt(arena, "[%.*s]", STR_ARG(text.len ? text : S("image")));
            flags |= MDC_DIM | MD_ITALIC;
            if (!href.len) href = sp->src;
        }
        if (href.len) flags |= MDC_LINK;
        for (usize at = 0; at < text.len;) {
            if (is_blank(text.ptr[at])) {
                space = true;
                space_flags = flags;
                space_href = href;
                at++;
                continue;
            }
            usize end = at;
            while (end < text.len && !is_blank(text.ptr[end])) end++;
            Str word = str_sub(text, at, end);
            at = end;
            if (cur.cells && cur.cells + (space ? 1 : 0) + markdown_cells_width(word) > room) {
                array_push(out, line_done(arena, &cur, join));
                join = space ? MDC_AFTER_SPACE : MDC_JOINED;
            } else if (space && cur.cells) {
                // Between two words of one kind the space is of that kind too.
                bool same = space_flags == flags && space_href.ptr == href.ptr;
                line_put(&cur, S(" "), same ? flags : 0, same ? href : (Str){0});
            }
            space = false;
            // Longer than a whole line: the line was ended above, so it starts one.
            // fitting stops where the room ends, so a long word is measured once over, not
            // again from each cut; what it takes whole is measured to tell a word that fits
            // from one wide character alone.
            for (;;) {
                usize cut = fitting(word, room);
                if (cut == word.len && markdown_cells_width(word) <= room) break;
                line_put(&cur, str_sub(word, 0, cut), flags, href);
                word = str_sub(word, cut, word.len);
                array_push(out, line_done(arena, &cur, join));
                join = MDC_JOINED;
            }
            line_put(&cur, word, flags, href);
        }
    }
    if (cur.cells || out->len == begun) array_push(out, line_done(arena, &cur, join));
    line_free(&cur);
}

// What every row of a block begins with: a bar for each quote it is in, then
// the indentation of its list item.
static void put_prefix(Line *l, u32 bars, u32 indent) {
    for (u32 i = 0; i < bars; i++) line_put(l, S("\xe2\x94\x82 "), MDC_DIM, (Str){0});
    line_spaces(l, indent);
}

typedef struct Frame {
    u32 bars, indent;
    Str marker; // what the block's first row has in its indentation; empty once put
    u32 marker_at;
} Frame;

static u32 frame_room(const Layout *o, const Frame *f) {
    return o->cols - f->bars * 2 - f->indent;
}

static void frame_begin(Line *l, Frame *f) {
    if (f->marker.len) {
        put_prefix(l, f->bars, f->marker_at);
        line_put(l, f->marker, MDC_DIM, (Str){0});
        line_spaces(l, 1);
        f->marker = (Str){0};
    } else {
        put_prefix(l, f->bars, f->indent);
    }
}

static void emit_lines(Layout *o, Frame *f, const Lines *lines, u8 kind) {
    Line l = {0};
    for (usize i = 0; i < lines->len; i++) {
        frame_begin(&l, f);
        u32 pad = (u32)l.text.len;
        line_put_done(&l, &lines->items[i]);
        emit(o, &l, kind, lines->items[i].join, pad);
    }
    line_free(&l);
}

static void emit_spans(Layout *o, Frame *f, MdSpans spans, u8 base, u8 kind) {
    Lines lines = {0};
    // The marker hangs in the indentation: the first line is as wide as the others.
    flow(o->arena, spans, base, frame_room(o, f), &lines);
    emit_lines(o, f, &lines, kind);
    array_free(&lines);
}

static void emit_code(Layout *o, Frame *f, const MdBlock *b) {
    Str code = b->code;
    MdCellCode block = {code, b->language};
    array_push(&o->out->codes, block);
    u32 index = (u32)o->out->codes.len - 1, room = frame_room(o, f);
    while (code.len && code.ptr[code.len - 1] == '\n') code.len--;
    Line l = {0};
    usize at = 0;
    do {
        usize eol = at;
        while (eol < code.len && code.ptr[eol] != '\n') eol++;
        u8 join = MDC_NEW_LINE;
        do {
            Str rest = str_sub(code, at, eol);
            // All of it when it fits: fitting stops only where the room ends.
            usize cut = fitting(rest, room);
            frame_begin(&l, f);
            u32 pad = (u32)l.text.len;
            array_append(&l.text, (const u8 *)rest.ptr, cut);
            MdCellRow *row = emit(o, &l, MDC_CODE, join, pad);
            row->code = index;
            row->code_at = (u32)at;
            at += cut;
            join = MDC_JOINED;
        } while (at < eol);
        at = eol + 1;
    } while (at <= code.len && code.len);
    line_free(&l);
}

static void put_aligned(Line *l, const Done *d, u32 width, MdAlign align, bool last) {
    u32 used = d ? d->cells : 0, spare = width > used ? width - used : 0;
    if (last && !used) return; // nothing to push to the right
    u32 before = align == MD_RIGHT ? spare : align == MD_CENTER ? spare / 2 : 0;
    line_spaces(l, before);
    if (d) line_put_done(l, d);
    if (!last) line_spaces(l, spare - before);
}

static u32 spans_width(MdSpans spans) {
    u32 cells = 0;
    for (u32 i = 0; i < spans.count; i++) {
        const MdSpan *sp = &spans.items[i];
        cells += markdown_cells_width(sp->text) + (sp->image ? 2 : 0);
    }
    return cells;
}

// A table too wide for its borders: each row as a list of "Header: cell".
static void emit_records(Layout *o, Frame *f, const MdBlock *b) {
    Line l = {0};
    for (u32 r = 1; r < b->rows; r++) {
        if (r > 1) {
            frame_begin(&l, f);
            emit(o, &l, MDC_TEXT, MDC_NEW_LINE, (u32)l.text.len);
        }
        for (u32 c = 0; c < b->columns; c++) {
            MdSpans head = b->cells[c], cell = b->cells[r * b->columns + c];
            MdSpans both = {arena_alloc_n(o->arena, MdSpan, head.count + cell.count + 2), 0};
            for (u32 k = 0; k < head.count; k++) {
                both.items[both.count] = head.items[k];
                both.items[both.count++].flags |= MD_BOLD;
            }
            both.items[both.count++] = (MdSpan){.text = S(":"), .flags = MD_BOLD};
            both.items[both.count++] = (MdSpan){.text = S(" ")};
            for (u32 k = 0; k < cell.count; k++) both.items[both.count++] = cell.items[k];
            emit_spans(o, f, both, 0, MDC_TEXT);
        }
    }
    line_free(&l);
}

static void emit_table(Layout *o, Frame *f, const MdBlock *b) {
    u32 columns = b->columns, room = frame_room(o, f);
    if (!columns || !b->rows) return;
    // Between two columns: a space, a bar, a space.
    if (columns > UINT32_MAX / 8 || room < columns * MIN_COLUMN + (columns - 1) * 3) {
        emit_records(o, f, b);
        return;
    }
    u32 *width = arena_alloc_n(o->arena, u32, columns);
    u32 inner = room - (columns - 1) * 3, total = 0;
    for (u32 c = 0; c < columns; c++) {
        for (u32 r = 0; r < b->rows; r++)
            width[c] = MAX(width[c], spans_width(b->cells[r * columns + c]));
        width[c] = CLAMP(width[c], MIN_COLUMN, inner);
        total += width[c];
    }
    // The widest columns give way first.
    while (total > inner) {
        u32 widest = 0;
        for (u32 c = 1; c < columns; c++)
            if (width[c] > width[widest]) widest = c;
        width[widest]--;
        total--;
    }
    Line l = {0};
    Lines *cells = arena_alloc_n(o->arena, Lines, columns);
    for (u32 r = 0; r < b->rows; r++) {
        usize height = 0;
        for (u32 c = 0; c < columns; c++) {
            array_clear(&cells[c]);
            flow(o->arena, b->cells[r * columns + c], r ? 0 : MD_BOLD, width[c], &cells[c]);
            height = MAX(height, cells[c].len);
        }
        for (usize k = 0; k < height; k++) {
            frame_begin(&l, f);
            u32 pad = (u32)l.text.len;
            for (u32 c = 0; c < columns; c++) {
                if (c) line_put(&l, S(" \xe2\x94\x82 "), MDC_DIM, (Str){0});
                put_aligned(&l, k < cells[c].len ? &cells[c].items[k] : NULL, width[c],
                            b->aligns ? b->aligns[c] : MD_LEFT, c + 1 == columns);
            }
            emit(o, &l, MDC_TEXT, MDC_NEW_LINE, pad);
        }
        if (r) continue;
        frame_begin(&l, f);
        u32 pad = (u32)l.text.len;
        for (u32 c = 0; c < columns; c++) {
            if (c) line_put(&l, S("\xe2\x94\x80\xe2\x94\xbc\xe2\x94\x80"), MDC_DIM, (Str){0});
            for (u32 k = 0; k < width[c]; k++) line_put(&l, S("\xe2\x94\x80"), MDC_DIM, (Str){0});
        }
        emit(o, &l, MDC_TEXT, MDC_NEW_LINE, pad);
    }
    for (u32 c = 0; c < columns; c++) array_free(&cells[c]);
    line_free(&l);
}

// The image a paragraph is, when it is nothing else.
static const MdSpan *lone_image(const MdBlock *b) {
    const MdSpan *image = NULL;
    for (u32 i = 0; i < b->text.count; i++) {
        const MdSpan *sp = &b->text.items[i];
        if (sp->image && !image && sp->src.len)
            image = sp;
        else if (sp->image || sp->line_break || str_trim(sp->text).len)
            return NULL;
    }
    return b->kind == MD_PARAGRAPH ? image : NULL;
}

void markdown_cells(Arena *arena, Str text, u32 cols, MdCells *out) {
    Layout o = {arena, out, MAX(cols, MIN_COLS), out->rows.len};
    MdBlocks blocks = {0};
    markdown_parse(arena, utf8_sanitize(arena, text), &blocks);
    // Where the text of each level of list begins, as its last mark left it.
    u32 text_at[8] = {0};
    u32 before_bars = 0;
    Line l = {0};
    for (usize i = 0; i < blocks.len; i++) {
        const MdBlock *b = &blocks.items[i];
        Frame f = {.bars = MIN((u32)b->quote, o.cols / 8)};
        u32 most = (o.cols - f.bars * 2) / 2; // of indentation: half the row is for text
        u32 depth = MIN((u32)b->indent, (u32)ARRAY_LEN(text_at) - 1);
        Str marker = b->task > 0 ? S("\xe2\x98\x91") : b->task == 0 ? S("\xe2\x98\x90") : b->marker;
        if (b->marker.len && depth) {
            u32 base = depth > 1 ? text_at[depth - 1] : 0, w = markdown_cells_width(marker);
            if (base + w + 1 <= most) {
                f.marker = marker;
                f.marker_at = base;
                text_at[depth] = base + w + 1;
            } else {
                text_at[depth] = MIN(base, most);
            }
            for (u32 d = depth + 1; d < ARRAY_LEN(text_at); d++) text_at[d] = text_at[depth];
        }
        f.indent = MIN(depth ? text_at[depth] : 0, most);
        if (out->rows.len > o.first && !b->tight) {
            put_prefix(&l, MIN(f.bars, before_bars), 0);
            emit(&o, &l, MDC_TEXT, MDC_NEW_LINE, (u32)l.text.len);
        }
        before_bars = f.bars;
        const MdSpan *image = lone_image(b);
        switch (b->kind) {
        case MD_CODE_BLOCK:
            emit_code(&o, &f, b);
            break;
        case MD_RULE: {
            frame_begin(&l, &f);
            u32 pad = (u32)l.text.len;
            for (u32 k = 0; k < frame_room(&o, &f); k++)
                line_put(&l, S("\xe2\x94\x80"), MDC_DIM, (Str){0});
            emit(&o, &l, MDC_TEXT, MDC_NEW_LINE, pad);
            break;
        }
        case MD_TABLE:
            emit_table(&o, &f, b);
            break;
        case MD_HEADING:
            emit_spans(&o, &f, b->text, MD_BOLD | MDC_HEADING, MDC_TEXT);
            break;
        default: {
            usize row = out->rows.len;
            emit_spans(&o, &f, b->text, 0, image ? MDC_IMAGE : MDC_TEXT);
            for (; image && row < out->rows.len; row++) out->rows.items[row].src = image->src;
            break;
        }
        }
    }
    line_free(&l);
    array_free(&blocks);
}

void markdown_cells_free(MdCells *cells) {
    array_free(&cells->rows);
    array_free(&cells->codes);
}

Str markdown_cells_text(Arena *arena, const MdCells *cells) {
    ByteBuf out = {0};
    for (usize i = 0; i < cells->rows.len; i++) {
        const MdCellRow *row = &cells->rows.items[i];
        Str text = row->text;
        if (i && row->join == MDC_NEW_LINE) array_push(&out, '\n');
        if (i && row->join == MDC_AFTER_SPACE) array_push(&out, ' ');
        if (i && row->join != MDC_NEW_LINE) text = str_sub(text, MIN(row->pad, text.len), text.len);
        array_append(&out, (const u8 *)text.ptr, text.len);
    }
    Str result = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return result;
}
