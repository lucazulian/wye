// A Markdown file as it reads: laid out in proportional fonts, following the
// text as it is typed and the cursor of the editor beside it.
#include "app/app.h"

#include "base/grapheme.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "text/markdown.h"
#include "text/mermaid.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define LAYOUT_EVERY_NS 150000000ull // at most this often while typing
#define MAX_CODE_BYTES KB(200)       // longer code blocks are not colored
#define MAX_TEXT_BYTES MB(4)

// --- fonts ------------------------------------------------------------------------

enum { F_BODY, F_H1, F_H2, F_H3, F_CODE, F_COUNT };
static const f32 k_sizes[F_COUNT] = {1.12f, 2.0f, 1.55f, 1.28f, 0.98f}; // of the editor's font
typedef struct MdFonts {
    FontSet *fonts[F_COUNT];
    f32 px; // the size of the text they were made for
} MdFonts;

static const char *const k_text_fonts[] = {
#ifdef __APPLE__
    "/System/Library/Fonts/HelveticaNeue.ttc",
    "/System/Library/Fonts/Helvetica.ttc",
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
#endif
};

static void md_fonts_drop(void *block) {
    MdFonts *mf = block;
    for (int i = 0; i < F_COUNT; i++) {
        fontset_free(mf->fonts[i]);
        mf->fonts[i] = NULL;
    }
}

static MdFonts *md_fonts(App *app) {
    return app_font_part(app, FONT_PART_MARKDOWN, sizeof(MdFonts), md_fonts_drop);
}

static void need_fonts(App *app) {
    MdFonts *mf = md_fonts(app);
    f32 size = app->settings.font_size * app->win->scale;
    if (mf->fonts[0] && size == mf->px) return;
    md_fonts_drop(mf);
    mf->px = size;
    const char *mono[16], *text[20];
    u32 nm = app_font_paths(app, mono, ARRAY_LEN(mono)), nt = 0;
    for (usize i = 0; i < ARRAY_LEN(k_text_fonts); i++) text[nt++] = k_text_fonts[i];
    for (u32 i = 0; i < nm; i++) text[nt++] = mono[i]; // emoji, CJK and symbols
    for (int i = 0; i < F_COUNT; i++)
        mf->fonts[i] = fontset_new_shared(app->win->fonts, i == F_CODE ? mono : text,
                                          i == F_CODE ? nm : nt, roundf(size * k_sizes[i]));
}

// --- layout -------------------------------------------------------------------------

typedef enum Tone { T_TEXT, T_DIM, T_LINK, T_CODE_BG, T_LINE, T_QUOTE, T_ACCENT, T_SYNTAX } Tone;
// O_SHAPE: a node of a diagram, in its MermaidShape.
typedef enum OpKindMd { O_TEXT, O_RECT, O_IMAGE, O_CHECK, O_SHAPE } OpKindMd;

// Something to draw, in the coordinates of the page.
typedef struct Op {
    OpKindMd kind;
    u8 font, style, tone, syntax, shape;
    bool strike, checked;
    f32 x, y, w, h; // text: y is the baseline
    Str text;       // text, or the path of an image
    Str href;
    u32 row; // checkboxes: the source line
    // Text: what a copy puts between the text before and this one, as the page was
    // written: line ends, or else a space or a tab.
    u8 newlines, before;
} Op;

enum { GAP_NONE, GAP_SPACE, GAP_TAB };

// A place in the text of the page: a text op and a byte in it.
typedef struct Spot {
    u32 op, at;
} Spot;

typedef struct Mark {
    u32 row; // a block's source line and where it is on the page
    f32 y;
    Str slug; // headings
} Mark;

struct MarkdownView {
    Arena *arena;
    Array(Op) ops;
    Array(Mark) marks;
    f32 height, width;
    f64 scroll, target;
    usize edits;
    f32 font_px;
    u32 images;
    u32 diagrams; // flowcharts drawn in this layout
    u64 laid_out_ns;
    bool valid;
    u32 follow_head; // cursor of the editor being followed
    u32 start_row;   // where to open; UINT32_MAX once there
    f64 start;       // the scroll position that gave
    // What the next text op is preceded by in a copy (see Op).
    u8 pend_newlines, pend_before;
    // The selection, in ops of this layout: laying out again drops it.
    bool has_sel, selecting;
    Spot anchor, head;
};

typedef struct Flow {
    App *app;
    MarkdownView *v;
    f32 x, w;   // the column
    f32 pen;    // on the current line
    usize line; // first op of the current line
    f32 y;      // top of the current line
    f32 line_h, ascent;
    MdAlign align;
    Str dir; // folder of the document, for its images
} Flow;

static Op *add_op(MarkdownView *v, OpKindMd kind, f32 x, f32 y, f32 w, f32 h) {
    Op op = {.kind = kind, .x = x, .y = y, .w = w, .h = h};
    if (kind == O_TEXT) {
        op.newlines = v->pend_newlines;
        op.before = v->pend_newlines ? GAP_NONE : v->pend_before;
        v->pend_newlines = v->pend_before = GAP_NONE;
    }
    array_push(&v->ops, op);
    return &array_last(&v->ops);
}

// Ends a line: its pieces sit on a common baseline.
static void end_line(Flow *f, u8 font) {
    FontMetrics m = fontset_metrics(md_fonts(f->app)->fonts[font]);
    f32 h = MAX(f->line_h, m.line_height), ascent = MAX(f->ascent, m.baseline);
    f32 shift = f->align == MD_CENTER  ? (f->w - f->pen) * 0.5f
                : f->align == MD_RIGHT ? f->w - f->pen
                                       : 0;
    for (usize i = f->line; i < f->v->ops.len; i++) {
        Op *op = &f->v->ops.items[i];
        op->x += MAX(roundf(shift), 0);
        if (op->kind == O_TEXT)
            op->y = f->y + ascent;
        else if (op->kind == O_IMAGE)
            op->y = f->y + ascent - op->h;
        else // the background of inline code, just before its text
            op->y = f->y + ascent - m.baseline + roundf(m.line_height * 0.08f);
    }
    f->y += h;
    f->pen = f->line_h = f->ascent = 0;
    f->line = f->v->ops.len;
}

static void put_word(Flow *f, Str word, const MdSpan *s, u8 font, u8 style, u8 tone) {
    FontSet *fs = md_fonts(f->app)->fonts[font];
    FontMetrics m = fontset_metrics(fs);
    f32 w = fontset_shape_styled(fs, word, style)->width;
    // Spaces are not drawn where a line ends or starts, but a copy has one there.
    if (f->pen > 0 && f->pen + w > f->w) {
        if (str_trim(word).len == 0) {
            f->v->pend_before = MAX(f->v->pend_before, GAP_SPACE);
            return;
        }
        end_line(f, font);
    }
    if (f->pen == 0 && str_trim(word).len == 0) {
        f->v->pend_before = MAX(f->v->pend_before, GAP_SPACE);
        return;
    }
    bool code = s->flags & MD_CODE;
    if (w > f->w && word.len > 1) { // wider than the column: cut it
        usize cut = 0;
        for (usize next; (next = grapheme_next(word, cut)) < word.len; cut = next)
            if (cut && fontset_shape_styled(fs, str_sub(word, 0, next), style)->width > f->w) break;
        if (cut && cut < word.len) {
            put_word(f, str_sub(word, 0, cut), s, font, style, tone);
            put_word(f, str_sub(word, cut, word.len), s, font, style, tone);
            return;
        }
    }
    if (code)
        add_op(f->v, O_RECT, f->x + f->pen, 0, w, roundf(m.line_height * 0.84f))->tone = T_CODE_BG;
    Op *op = add_op(f->v, O_TEXT, f->x + f->pen, 0, w, m.line_height);
    op->font = font;
    op->style = style;
    op->tone = tone;
    op->text = word;
    op->href = s->href;
    op->strike = s->flags & MD_STRIKE;
    f->pen += w;
    f->line_h = MAX(f->line_h, m.line_height);
    f->ascent = MAX(f->ascent, m.baseline);
}

// Only files below the project or beside the document; nothing is fetched
// from the network, which would tell others what is being read.
static void put_image(Flow *f, const MdSpan *s, u8 font) {
    App *app = f->app;
    const Image *im = NULL;
    const char *file = NULL; // in the view's arena: the cache may let the image itself go
    if (s->src.len && str_find(s->src, S("://")) == STR_NPOS &&
        !str_starts_with(s->src, S("data:"))) {
        Str path = s->src.ptr[0] == '/'
                       ? str_fmt(f->v->arena, "%s%.*s", app->root, STR_ARG(s->src))
                       : str_fmt(f->v->arena, "%.*s/%.*s", STR_ARG(f->dir), STR_ARG(s->src));
        usize query = str_find_char(path, '?');
        if (query != STR_NPOS) path = str_sub(path, 0, query);
        file = str_cstr(f->v->arena, path);
        im = image_get(app, file);
    }
    if (!im || im->state != IMAGE_READY) {
        MdSpan alt = *s;
        alt.text = str_fmt(f->v->arena, "[%.*s]", STR_ARG(s->text.len ? s->text : S("image")));
        for (usize i = 0; i < alt.text.len; i++)
            if (alt.text.ptr[i] == '\n') ((char *)alt.text.ptr)[i] = ' ';
        put_word(f, alt.text, &alt, font, FONT_ITALIC, T_DIM);
        return;
    }
    f32 w = s->width ? (f32)s->width : (f32)im->w / (f32)MAX(im->density, 1);
    w = MIN(roundf(w * app->win->scale), f->w);
    f32 h = roundf(w * (f32)im->h / (f32)im->w);
    if (f->pen > 0 && f->pen + w > f->w) end_line(f, font);
    Op *op = add_op(f->v, O_IMAGE, f->x + f->pen, 0, w, h);
    op->text = str_from_cstr(file);
    op->href = s->href;
    f->pen += w;
    f->line_h = MAX(f->line_h, h + px(app, 6));
    f->ascent = MAX(f->ascent, h);
}

static bool breaks_anywhere(Str s, usize i) { // CJK has no spaces
    u32 cp;
    utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, NULL);
    return cp >= 0x2E80 && cp < 0xFE00;
}

static void flow_spans(Flow *f, MdSpans spans, u8 font, u8 base_style, u8 base_tone) {
    f->line = f->v->ops.len;
    f->pen = f->line_h = f->ascent = 0;
    for (u32 i = 0; i < spans.count; i++) {
        const MdSpan *s = &spans.items[i];
        if (s->line_break) {
            end_line(f, font);
            f->v->pend_newlines = MAX(f->v->pend_newlines, 1);
            continue;
        }
        if (s->image) {
            put_image(f, s, font);
            continue;
        }
        // A formula is set in italics, as its letters are in print.
        u8 style = base_style | (s->flags & MD_BOLD ? FONT_BOLD : 0) |
                   (s->flags & (MD_ITALIC | MD_MATH) ? FONT_ITALIC : 0);
        u8 tone = s->href.len ? T_LINK : base_tone;
        u8 face = s->flags & MD_CODE && font == F_BODY ? F_CODE : font;
        for (usize at = 0; at < s->text.len;) {
            usize end = at;
            if (s->text.ptr[at] == ' ') {
                while (end < s->text.len && s->text.ptr[end] == ' ') end++;
            } else if (breaks_anywhere(s->text, at)) {
                end = grapheme_next(s->text, at);
            } else {
                while (end < s->text.len && s->text.ptr[end] != ' ' &&
                       (end == at || !breaks_anywhere(s->text, end)))
                    end = grapheme_next(s->text, end);
            }
            put_word(f, str_sub(s->text, at, end), s, face, style, tone);
            at = end;
        }
    }
    if (f->pen > 0 || spans.count == 0) end_line(f, font);
}

void markdown_code_styles(App *app, Str language, Str code, u8 *styles) {
    static const char *const alias[][2] = {
        {"sh", "bash"},    {"shell", "bash"},    {"zsh", "bash"},  {"js", "javascript"},
        {"jsonc", "json"}, {"ts", "typescript"}, {"py", "python"}, {"rs", "rust"},
        {"yml", "yaml"},   {"c++", "cpp"},       {"ex", "elixir"}, {"erl", "erlang"}};
    Str name = language;
    for (usize i = 0; i < ARRAY_LEN(alias); i++)
        if (str_eq(name, str_from_cstr(alias[i][0]))) name = str_from_cstr(alias[i][1]);
    const Language *lang = name.len ? registry_find(app->languages, name) : NULL;
    if (lang && language_has_grammar(lang) && code.len && code.len <= MAX_CODE_BYTES) {
        Buffer *buf = buf_new(1, code);
        Syntax *syn = syntax_new(buf, app->languages, lang, NULL);
        syntax_parse_now(syn);
        syntax_highlight(syn, 0, (u32)code.len, styles);
        syntax_free(syn);
        buf_free(buf);
    }
}

static void layout_code(Flow *f, const MdBlock *b) {
    App *app = f->app;
    FontMetrics m = fontset_metrics(md_fonts(f->app)->fonts[F_CODE]);
    f32 pad = px(app, 12), y = f->y + pad;
    u8 *styles = arena_push_zero(f->v->arena, b->code.len + 1, 1);
    markdown_code_styles(app, b->language, b->code, styles);
    usize background = f->v->ops.len;
    add_op(f->v, O_RECT, f->x, f->y, f->w, 0)->tone = T_CODE_BG;
    f32 room = f->w - 2 * pad;
    usize at = 0;
    do {
        // A line, in runs of one color, wrapped where the box ends.
        usize eol =
            at + MIN(str_find_char(str_sub(b->code, at, b->code.len), '\n'), b->code.len - at);
        f32 pen = 0;
        while (at < eol) {
            usize end = at + 1;
            f32 w = 0;
            while (end < eol && styles[end] == styles[at]) end++;
            while (end < eol && !utf8_is_boundary((u8)b->code.ptr[end])) end++;
            Str run = str_sub(b->code, at, end);
            u32 style = theme_font_style(styles[at]);
            w = fontset_shape_styled(md_fonts(f->app)->fonts[F_CODE], run, style)->width;
            if (pen + w > room) {
                usize cut = 0;
                f32 fits = 0;
                for (usize next; cut < run.len; cut = next) {
                    next = grapheme_next(run, cut);
                    f32 wider = fontset_shape_styled(md_fonts(f->app)->fonts[F_CODE],
                                                     str_sub(run, 0, next), style)
                                    ->width;
                    if (pen + wider > room) break;
                    fits = wider;
                }
                if (cut == 0 && pen == 0) cut = grapheme_next(run, 0);
                run = str_sub(run, 0, cut);
                w = fits;
            }
            if (run.len) {
                Op *op = add_op(f->v, O_TEXT, f->x + pad + pen, y + m.baseline, w, m.line_height);
                op->font = F_CODE;
                op->style = (u8)style;
                op->tone = T_SYNTAX;
                op->syntax = styles[at];
                op->text = run;
            }
            pen += w;
            at += run.len;
            if (at < end) {
                y += m.line_height;
                pen = 0;
            }
        }
        y += m.line_height;
        at = eol + 1;
        if (f->v->pend_newlines < 200) f->v->pend_newlines++;
    } while (at <= b->code.len);
    f->v->ops.items[background].h = y + pad - f->y;
    f->y = y + pad;
}

// A piece of a link of a diagram, from (x0, y0) to (x1, y1), which is level or upright: one
// bar, or a row of dashes for a dotted link.
static void diagram_piece(Flow *f, f32 x0, f32 y0, f32 x1, f32 y1, f32 thick, bool dotted) {
    App *app = f->app;
    bool level = fabsf(y1 - y0) < 0.5f;
    f32 from = level ? MIN(x0, x1) : MIN(y0, y1), to = level ? MAX(x0, x1) : MAX(y0, y1);
    f32 dash = dotted ? px(app, 4) : to - from, step = dotted ? px(app, 8) : to - from + 1;
    for (f32 at = from; at < to; at += MAX(step, 1)) {
        f32 len = MIN(dash, to - at);
        Op *op = level ? add_op(f->v, O_RECT, roundf(at), roundf(y0 - thick * 0.5f), len, thick)
                       : add_op(f->v, O_RECT, roundf(x0 - thick * 0.5f), roundf(at), thick, len);
        op->tone = T_DIM;
    }
}

// A flowchart written in Mermaid, drawn: its nodes in their shapes, its links in three
// straight pieces with an arrow, the labels in the font of code. False when the block is
// not a flowchart this understands: it then shows as the code it is.
static bool layout_diagram(Flow *f, const MdBlock *b) {
    App *app = f->app;
    MarkdownView *v = f->v;
    MermaidGraph g;
    if (!mermaid_parse(v->arena, b->code, &g)) return false;
    FontMetrics m = fontset_metrics(md_fonts(f->app)->fonts[F_CODE]);
    mermaid_layout(&g, m.space_width, m.line_height, px(app, 30));
    f32 pad = px(app, 14), thin = MAX(1, roundf(px(app, 1.25f)));
    // Centred in the column when it is narrower.
    f32 x0 = f->x + MAX(pad, roundf((f->w - g.width) * 0.5f)), y0 = f->y + pad;
    add_op(v, O_RECT, f->x, f->y, f->w, g.height + 2 * pad)->tone = T_CODE_BG;
    for (u32 i = 0; i < g.edge_count; i++) {
        const MermaidEdge *e = &g.edges[i];
        f32 thick = e->line == MERMAID_THICK ? thin * 2.5f : thin;
        u32 last = 1; // the last piece that has a length
        for (u32 k = 0; k + 1 < MERMAID_POINTS; k++) {
            diagram_piece(f, x0 + e->px[k], y0 + e->py[k], x0 + e->px[k + 1], y0 + e->py[k + 1],
                          thick, e->line == MERMAID_DOTTED);
            if (e->px[k] != e->px[k + 1] || e->py[k] != e->py[k + 1]) last = k + 1;
        }
        if (e->arrow) {
            // A head of bars that get shorter towards the node, along the last piece.
            f32 tx = x0 + e->px[last], ty = y0 + e->py[last];
            bool level = fabsf(e->py[last] - e->py[last - 1]) < 0.5f;
            f32 way = level ? (e->px[last] >= e->px[last - 1] ? 1.0f : -1.0f)
                            : (e->py[last] >= e->py[last - 1] ? 1.0f : -1.0f);
            u32 steps = (u32)MAX(px(app, 6), 3);
            for (u32 k = 0; k < steps; k++) {
                f32 half = (f32)(k + 1) * 0.55f, back = (f32)(k + 1) * way;
                Op *op = level ? add_op(v, O_RECT, roundf(tx - back - (way > 0 ? 0 : 1)),
                                        roundf(ty - half), 1, roundf(half * 2))
                               : add_op(v, O_RECT, roundf(tx - half),
                                        roundf(ty - back - (way > 0 ? 0 : 1)), roundf(half * 2), 1);
                op->tone = T_DIM;
            }
        }
    }
    for (u32 i = 0; i < g.node_count; i++) {
        const MermaidNode *n = &g.nodes[i];
        add_op(v, O_SHAPE, roundf(x0 + n->x), roundf(y0 + n->y), roundf(n->w), roundf(n->h))
            ->shape = n->shape;
        f32 w = text_width(md_fonts(f->app)->fonts[F_CODE], n->label);
        v->pend_newlines = 1;
        Op *op = add_op(v, O_TEXT, roundf(x0 + n->x + (n->w - w) * 0.5f),
                        roundf(y0 + n->y + (n->h - m.line_height) * 0.5f + m.baseline), w,
                        m.line_height);
        op->font = F_CODE;
        op->text = n->label;
    }
    // The labels of links last, each over a patch of the background so that it reads.
    for (u32 i = 0; i < g.edge_count; i++) {
        const MermaidEdge *e = &g.edges[i];
        if (!e->label.len) continue;
        f32 w = text_width(md_fonts(f->app)->fonts[F_CODE], e->label);
        f32 lx = roundf(x0 + e->label_x - w * 0.5f), ly = roundf(y0 + e->label_y);
        add_op(v, O_RECT, lx - px(app, 3), ly - roundf(m.line_height * 0.5f), w + px(app, 6),
               m.line_height)
            ->tone = T_CODE_BG;
        v->pend_newlines = 1;
        Op *op =
            add_op(v, O_TEXT, lx, ly - roundf(m.line_height * 0.5f) + m.baseline, w, m.line_height);
        op->font = F_CODE;
        op->tone = T_DIM;
        op->text = e->label;
    }
    v->diagrams++;
    f->y += g.height + 2 * pad;
    return true;
}

static f32 natural_width(App *app, MdSpans s, u8 style) {
    f32 w = 0;
    for (u32 i = 0; i < s.count; i++)
        w +=
            fontset_shape_styled(md_fonts(app)->fonts[s.items[i].flags & MD_CODE ? F_CODE : F_BODY],
                                 s.items[i].text, s.items[i].flags & MD_BOLD ? FONT_BOLD : style)
                ->width;
    return ceilf(w) + 1;
}

static void layout_table(Flow *f, const MdBlock *b) {
    App *app = f->app;
    f32 pad = px(app, UI_PANEL_PAD), line = ui_hair(app);
    f32 *widths = arena_alloc_n(f->v->arena, f32, b->columns);
    f32 total = 0, room = f->w - (f32)b->columns * 2 * pad;
    for (u32 c = 0; c < b->columns; c++) {
        for (u32 r = 0; r < b->rows; r++)
            widths[c] = MAX(widths[c],
                            natural_width(f->app, b->cells[r * b->columns + c], r ? 0 : FONT_BOLD));
        total += widths[c];
    }
    if (total > room) {
        // Narrow columns keep their width; the wide ones share what is left.
        f32 share = room / (f32)b->columns, left = room, wide = 0;
        for (u32 c = 0; c < b->columns; c++) {
            if (widths[c] <= share)
                left -= widths[c];
            else
                wide += widths[c];
        }
        for (u32 c = 0; c < b->columns; c++)
            if (widths[c] > share) widths[c] = MAX(floorf(widths[c] * left / wide), px(app, 30));
        total = 0;
        for (u32 c = 0; c < b->columns; c++) total += widths[c];
    }
    f32 x = f->x, w = f->w, table_w = total + (f32)b->columns * 2 * pad;
    add_op(f->v, O_RECT, x, f->y, table_w, line)->tone = T_LINE;
    for (u32 r = 0; r < b->rows; r++) {
        f32 top = f->y, bottom = top, cx = x;
        usize background = f->v->ops.len;
        if (r == 0) add_op(f->v, O_RECT, x, top, table_w, 0)->tone = T_CODE_BG;
        if (r) f->v->pend_newlines = 1;
        for (u32 c = 0; c < b->columns; c++) {
            if (c) {
                f->v->pend_newlines = 0;
                f->v->pend_before = GAP_TAB;
            }
            f->x = cx + pad;
            f->w = widths[c];
            f->y = top + px(app, 5);
            f->align = b->aligns[c];
            flow_spans(f, b->cells[r * b->columns + c], F_BODY, r ? FONT_REGULAR : FONT_BOLD,
                       T_TEXT);
            bottom = MAX(bottom, f->y + px(app, 5));
            cx += widths[c] + 2 * pad;
        }
        if (r == 0) f->v->ops.items[background].h = bottom - top;
        add_op(f->v, O_RECT, x, bottom, table_w, line)->tone = T_LINE;
        f->y = bottom;
    }
    for (u32 c = 0, i = 0; c <= b->columns; c++) {
        f32 cx = x;
        for (i = 0; i < c; i++) cx += widths[i] + 2 * pad;
        add_op(f->v, O_RECT, cx, f->v->marks.len ? array_last(&f->v->marks).y : 0, line,
               f->y - array_last(&f->v->marks).y + line)
            ->tone = T_LINE;
    }
    f->x = x;
    f->w = w;
    f->align = MD_LEFT;
}

static Str folder_of(const OpenDoc *od, const App *app) {
    Str path = str_from_cstr(od->path ? od->path : app->root);
    usize slash = path.len;
    while (od->path && slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, 0, od->path && slash ? slash - 1 : path.len);
}

static void layout(App *app, Tab *t, f32 width) {
    MarkdownView *v = t->md;
    const Rope *rope = buf_text(t->od->doc->buf);
    arena_clear(v->arena);
    array_clear(&v->ops);
    array_clear(&v->marks);
    v->width = width;
    v->font_px = md_fonts(app)->px;
    v->images = app->image_revision;
    v->edits = buf_text_edit_count(t->od->doc->buf);
    v->laid_out_ns = app->now_ns;
    v->valid = true;
    v->has_sel = v->selecting = false;
    v->pend_newlines = v->pend_before = GAP_NONE;
    v->diagrams = 0;
    MdBlocks blocks = {0};
    if (rope_len(rope) <= MAX_TEXT_BYTES)
        markdown_parse(v->arena, rope_to_str(rope, v->arena), &blocks);
    f32 margin = px(app, 28), step = px(app, 26);
    Flow f = {.app = app, .v = v, .y = margin, .dir = folder_of(t->od, app)};
    f32 column = MIN(width - 2 * margin, px(app, 860));
    FontMetrics body = fontset_metrics(md_fonts(app)->fonts[F_BODY]);
    f32 gap = roundf(body.size * 0.8f);
    u8 quote = 0;
    f32 quote_top = 0;
    for (usize i = 0; i <= blocks.len; i++) {
        const MdBlock *b = i < blocks.len ? &blocks.items[i] : NULL;
        // The bars beside a quote cover all of its blocks.
        if (quote && (!b || b->quote != quote))
            for (u8 q = 0; q < quote; q++)
                add_op(v, O_RECT, margin + (f32)q * px(app, 16), quote_top, px(app, 3),
                       f.y - quote_top)
                    ->tone = T_QUOTE;
        if (!b) break;
        if (i) f.y += b->tight ? roundf(gap * 0.25f) : b->kind == MD_HEADING ? gap * 1.8f : gap;
        v->pend_newlines = i ? (b->tight ? 1 : 2) : 0;
        v->pend_before = GAP_NONE;
        if (b->quote != quote) {
            quote = b->quote;
            quote_top = f.y;
        }
        f.x = margin + (f32)b->quote * px(app, 16) + (f32)b->indent * step;
        f.w = MAX(margin + column - f.x, px(app, 60));
        // What a link "#..." goes to: a heading by its text, a footnote by its number.
        Mark mark = {b->row, f.y,
                     b->kind == MD_HEADING ? markdown_slug(v->arena, b->text) : b->anchor};
        array_push(&v->marks, mark);
        if (b->marker.len) {
            f32 mw = text_width(md_fonts(app)->fonts[F_BODY], b->marker);
            if (b->task >= 0) {
                f32 side = roundf(body.size * 0.9f);
                Op *op = add_op(v, O_CHECK, f.x - side - px(app, 7),
                                f.y + roundf((body.line_height - side) * 0.5f), side, side);
                op->checked = b->task;
                op->row = b->row;
            } else {
                Op *op = add_op(v, O_TEXT, f.x - mw - px(app, 8), f.y + body.baseline, mw,
                                body.line_height);
                op->tone = T_DIM;
                op->text = b->marker;
                v->pend_before = GAP_SPACE;
            }
        }
        if (b->kind == MD_HEADING) {
            u8 font = b->level == 1 ? F_H1 : b->level == 2 ? F_H2 : b->level == 3 ? F_H3 : F_BODY;
            flow_spans(&f, b->text, font, FONT_BOLD, b->level == 6 ? T_DIM : T_TEXT);
            if (b->level <= 2) {
                f.y += px(app, 4);
                add_op(v, O_RECT, f.x, f.y, f.w, ui_hair(app))->tone = T_LINE;
                f.y += px(app, 1);
            }
        } else if (b->kind == MD_CODE_BLOCK) {
            if (!str_eq(b->language, S("mermaid")) || !layout_diagram(&f, b)) layout_code(&f, b);
        } else if (b->kind == MD_MATH_BLOCK) {
            // A formula on lines of its own: in the middle of the column.
            f.align = MD_CENTER;
            flow_spans(&f, b->text, F_BODY, FONT_ITALIC, T_TEXT);
            f.align = MD_LEFT;
        } else if (b->kind == MD_RULE) {
            add_op(v, O_RECT, f.x, f.y + px(app, 6), f.w, MAX(2, px(app, 2)))->tone = T_LINE;
            f.y += px(app, 14);
        } else if (b->kind == MD_TABLE) {
            layout_table(&f, b);
        } else {
            flow_spans(&f, b->text, F_BODY, FONT_REGULAR, b->quote ? T_DIM : T_TEXT);
        }
    }
    v->height = f.y + margin;
    array_free(&blocks);
}

// --- the view -------------------------------------------------------------------------

static f64 max_scroll(const Tab *t) {
    return MAX((f64)t->md->height - t->view.area.h, 0);
}

bool markdown_update(App *app, Tab *t, f64 dt, RectF area) {
    if (!t->md) {
        t->md = calloc(1, sizeof *t->md);
        ASSERT(t->md);
        t->md->arena = arena_new(0);
        t->md->follow_head = UINT32_MAX;
        t->md->start_row = UINT32_MAX;
    }
    MarkdownView *v = t->md;
    need_fonts(app);
    bool edited = v->edits != buf_text_edit_count(t->od->doc->buf);
    if (!v->valid || v->width != area.w || v->font_px != md_fonts(app)->px ||
        ((edited || v->images != app->image_revision) &&
         app->now_ns - v->laid_out_ns >= LAYOUT_EVERY_NS))
        layout(app, t, area.w);
    else if (edited)
        app->dirty = true; // come back when it is time
    // Opens at the place the text was at, and stays there while images that
    // are still loading push the page down, until it is scrolled.
    if (v->start_row != UINT32_MAX && fabs(v->target - v->start) > 1) v->start_row = UINT32_MAX;
    if (v->start_row != UINT32_MAX) {
        f64 y = 0;
        for (usize i = 1; i < v->marks.len && v->marks.items[i].row <= v->start_row; i++)
            y = v->marks.items[i].y - px(app, 12);
        v->target = v->scroll = v->start = CLAMP(y, 0, max_scroll(t));
    }
    // The block the editor's cursor is in stays in view.
    Tab *editor = app_doc_tab(app, t->od, true, false);
    u32 head = editor ? sel_head(editor_primary(editor->ed)) : UINT32_MAX;
    if (editor && head != v->follow_head) {
        u32 row = rope_offset_to_point(buf_text(t->od->doc->buf), head).row;
        f32 y = 0, next = v->height;
        for (usize i = 0; i < v->marks.len; i++) {
            if (v->marks.items[i].row <= row) {
                y = v->marks.items[i].y;
                next = i + 1 < v->marks.len ? v->marks.items[i + 1].y : v->height;
            }
        }
        if (y < v->target || next > v->target + area.h) v->target = y - area.h * 0.25;
    }
    v->follow_head = head;
    v->target = CLAMP(v->target, 0, max_scroll(t));
    f64 d = v->target - v->scroll;
    if (fabs(d) <= 0.5) {
        v->scroll = v->target;
        return false;
    }
    v->scroll += d * (1.0 - exp(-dt * 24.0));
    return true;
}

void markdown_toggle(App *app, Tab *t) {
    EditorView *view = &t->view;
    DisplayMap *dm = editor_display(t->ed);
    const Rope *rope = buf_text(t->od->doc->buf);
    if (t->kind == TAB_TEXT) {
        u32 top = view->line_h > 0 ? (u32)(view->scroll_y / view->line_h + 0.5) : 0;
        markdown_view_free(t);
        t->kind = TAB_MARKDOWN;
        markdown_update(app, t, 0, view->area); // makes the view
        t->md->start_row =
            rope_offset_to_point(rope, dmap_point_to_offset(dm, (DisplayPoint){top, 0})).row;
    } else {
        MarkdownView *v = t->md;
        t->kind = TAB_TEXT;
        view->seen_revision = editor_revision(t->ed); // the cursor stays where it was
        // If the page was scrolled meanwhile, the text goes to the same block.
        if (v && fabs(v->target - v->start) > 1 && view->line_h > 0) {
            u32 row = 0;
            for (usize i = 0; i < v->marks.len && v->marks.items[i].y <= v->target + px(app, 30);
                 i++)
                row = v->marks.items[i].row;
            view->target_y = view->scroll_y =
                (f64)dmap_buffer_row_to_display(dm, MIN(row, rope_line_count(rope) - 1)) *
                view->line_h;
        }
        markdown_view_free(t);
    }
    app->dirty = true;
}

void markdown_scroll(Tab *t, f64 by, bool smooth) {
    if (!t->md) return;
    t->md->target = CLAMP(t->md->target + by, 0, max_scroll(t));
    if (!smooth) t->md->scroll = t->md->target;
}

static Color tone_color(const Op *op) {
    switch (op->tone) {
    case T_DIM:
        return g_theme.inlay;
    case T_LINK:
        return g_theme.accent;
    case T_CODE_BG:
        return g_theme.line_highlight;
    case T_LINE:
    case T_QUOTE:
        return g_theme.panel_border;
    case T_SYNTAX:
        return theme_syntax(op->syntax);
    default:
        return g_theme.text;
    }
}

// --- selection ------------------------------------------------------------------------

static bool spot_before(Spot a, Spot b) {
    return a.op < b.op || (a.op == b.op && a.at < b.at);
}

// How far into a text op a byte is, in pixels.
static f32 op_prefix_width(App *app, const Op *op, u32 at) {
    if (at == 0) return 0;
    if (at >= op->text.len) return op->w;
    return fontset_shape_styled(md_fonts(app)->fonts[op->font], str_sub(op->text, 0, at), op->style)
        ->width;
}

// The place in the text nearest to a point of the page. False when the page has no text.
static bool spot_at(App *app, const MarkdownView *v, f32 x, f32 y, Spot *out) {
    f32 best = 0;
    bool found = false;
    for (usize i = 0; i < v->ops.len; i++) {
        const Op *op = &v->ops.items[i];
        if (op->kind != O_TEXT) continue;
        FontMetrics m = fontset_metrics(md_fonts(app)->fonts[op->font]);
        f32 top = op->y - m.baseline, bottom = top + m.line_height;
        f32 dy = y < top ? top - y : y >= bottom ? y - bottom + 1 : 0;
        f32 dx = x < op->x ? op->x - x : x > op->x + op->w ? x - op->x - op->w : 0;
        // The line first, then the place along it.
        f32 cost = dy * 4096 + dx;
        if (found && cost >= best) continue;
        best = cost;
        found = true;
        out->op = (u32)i;
    }
    if (!found) return false;
    const Op *op = &v->ops.items[out->op];
    out->at = 0;
    f32 before = 0;
    for (usize at = 0; at < op->text.len;) {
        usize next = grapheme_next(op->text, at);
        f32 after = op_prefix_width(app, op, (u32)next);
        if (x < op->x + (before + after) * 0.5f) break;
        out->at = (u32)next;
        before = after;
        at = next;
    }
    return true;
}

// The selection in page order; false when there is none.
static bool selection(const MarkdownView *v, Spot *from, Spot *to) {
    if (!v->has_sel || (v->anchor.op == v->head.op && v->anchor.at == v->head.at)) return false;
    bool forward = spot_before(v->anchor, v->head);
    *from = forward ? v->anchor : v->head;
    *to = forward ? v->head : v->anchor;
    return true;
}

bool markdown_has_selection(const Tab *t) {
    Spot from, to;
    return t->md && selection(t->md, &from, &to);
}

void markdown_select_all(Tab *t) {
    MarkdownView *v = t->md;
    if (!v) return;
    v->has_sel = false;
    for (usize i = 0; i < v->ops.len; i++) {
        if (v->ops.items[i].kind != O_TEXT) continue;
        if (!v->has_sel) v->anchor = (Spot){(u32)i, 0};
        v->has_sel = true;
        v->head = (Spot){(u32)i, (u32)v->ops.items[i].text.len};
    }
}

// The selected text as it would be typed: words of a paragraph on one line, a line per
// list item and per line of code, an empty line between blocks, tabs between table cells.
Str markdown_selected_text(const Tab *t, Arena *arena) {
    const MarkdownView *v = t->md;
    Spot from, to;
    if (!v || !selection(v, &from, &to)) return (Str){0};
    ByteBuf out = {0};
    for (u32 i = from.op; i <= to.op && i < v->ops.len; i++) {
        const Op *op = &v->ops.items[i];
        if (op->kind != O_TEXT) continue;
        u32 start = i == from.op ? MIN(from.at, (u32)op->text.len) : 0;
        u32 end = i == to.op ? MIN(to.at, (u32)op->text.len) : (u32)op->text.len;
        if (i != from.op) {
            for (u8 n = 0; n < op->newlines; n++) array_push(&out, '\n');
            if (op->before == GAP_SPACE) array_push(&out, ' ');
            if (op->before == GAP_TAB) array_push(&out, '\t');
        }
        for (u32 k = start; k < end; k++) array_push(&out, (u8)op->text.ptr[k]);
    }
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

Str markdown_page_text(const Tab *t, Arena *arena) {
    const MarkdownView *v = t->md;
    if (!v) return S("");
    ByteBuf out = {0};
    for (usize i = 0; i < v->ops.len; i++) {
        const Op *op = &v->ops.items[i];
        if (op->kind != O_TEXT) continue;
        if (out.len) {
            for (u8 n = 0; n < op->newlines; n++) array_push(&out, '\n');
            if (op->before == GAP_SPACE) array_push(&out, ' ');
            if (op->before == GAP_TAB) array_push(&out, '\t');
        }
        array_append(&out, (const u8 *)op->text.ptr, op->text.len);
    }
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

u32 markdown_diagrams(const Tab *t) {
    return t->md ? t->md->diagrams : 0;
}

bool markdown_copy(Tab *t) {
    ArenaMark scratch = scratch_begin(NULL);
    Str text = markdown_selected_text(t, scratch.arena);
    bool ok = text.len && clipboard_set(text);
    scratch_end(scratch);
    return ok;
}

void markdown_draw(App *app, Tab *t, RectF area) {
    MarkdownView *v = t->md;
    if (!v || !md_fonts(app)->fonts[0]) return;
    Renderer *r = app->win->renderer;
    for (int i = 0; i < F_COUNT; i++) fontset_begin_frame(md_fonts(app)->fonts[i]);
    f32 dy = area.y - (f32)floor(v->scroll), line = ui_hair(app);
    Spot sel_from = {0}, sel_to = {0};
    bool selected = selection(v, &sel_from, &sel_to);
    for (usize i = 0; i < v->ops.len; i++) {
        const Op *op = &v->ops.items[i];
        f32 y = op->y + dy, x = op->x + area.x;
        f32 top = op->kind == O_TEXT ? y - op->h : y;
        if (top > area.y + area.h || top + 2 * op->h + 2 < area.y) continue;
        Color color = tone_color(op);
        if (op->kind == O_TEXT) {
            if (selected && i >= sel_from.op && i <= sel_to.op) {
                FontMetrics m = fontset_metrics(md_fonts(app)->fonts[op->font]);
                f32 x0 = op_prefix_width(app, op, i == sel_from.op ? sel_from.at : 0);
                f32 x1 = i == sel_to.op ? op_prefix_width(app, op, sel_to.at) : op->w;
                if (x1 > x0)
                    gfx_rect(r, (RectF){x + x0, y - m.baseline, x1 - x0, m.line_height},
                             g_theme.selection);
            }
            draw_text_styled(r, md_fonts(app)->fonts[op->font], op->text, x, y, color, area.x,
                             area.x + area.w, op->style);
            if (op->href.len) gfx_rect(r, (RectF){x, y + px(app, 2), op->w, line}, color);
            if (op->strike) gfx_rect(r, (RectF){x, y - roundf(op->h * 0.2f), op->w, line}, color);
        } else if (op->kind == O_IMAGE) {
            const Image *im = image_get(app, op->text.ptr);
            gfx_image(r, im->texture, (RectF){x, y, op->w, op->h});
        } else if (op->kind == O_SHAPE) {
            Color fill = color_alpha(g_theme.accent, 0.14f), edge = g_theme.accent;
            RectF box = {x, y, op->w, op->h};
            if (op->shape == MERMAID_DIAMOND) {
                // Rows of bars from the points to the middle: the outline, then the inside.
                f32 half_h = op->h * 0.5f, rows = MAX(half_h, 1);
                for (int pass = 0; pass < 2; pass++) {
                    f32 inset = pass ? line * 1.5f : 0;
                    for (f32 k = 0; k < op->h; k += 1) {
                        f32 away = fabsf(k + 0.5f - half_h) / rows;
                        f32 half_w = op->w * 0.5f * (1 - away) - inset * 1.4f;
                        if (half_w <= 0 || k < inset || k > op->h - inset) continue;
                        gfx_rect(r, (RectF){x + op->w * 0.5f - half_w, y + k, half_w * 2, 1},
                                 pass ? g_theme.background : edge);
                        if (pass)
                            gfx_rect(r, (RectF){x + op->w * 0.5f - half_w, y + k, half_w * 2, 1},
                                     fill);
                    }
                }
            } else {
                f32 radius = op->shape == MERMAID_BOX ? px(app, 3) : MIN(op->w, op->h) * 0.5f;
                gfx_rect_styled(r, box, g_theme.background, radius, 0, g_theme.background);
                gfx_rect_styled(r, box, fill, radius, MAX(line, roundf(px(app, 1.25f))), edge);
            }
        } else if (op->kind == O_CHECK) {
            gfx_rect_styled(
                r, (RectF){x, y, op->w, op->h}, op->checked ? g_theme.accent : g_theme.background,
                px(app, UI_RADIUS_MARK), line, op->checked ? g_theme.accent : g_theme.inlay);
            if (op->checked) {
                f32 in = roundf(op->w * 0.3f);
                gfx_rect_styled(r, (RectF){x + in, y + in, op->w - 2 * in, op->h - 2 * in},
                                g_theme.background, px(app, UI_RADIUS_MARK), 0, g_theme.background);
            }
        } else {
            gfx_rect_styled(r, (RectF){x, y, op->w, op->h}, color,
                            op->tone == T_CODE_BG ? px(app, 4) : 0, 0, color);
        }
    }
    f64 max = max_scroll(t);
    f32 alpha = app_scrollbar_alpha(app, t);
    if (max > 0 && alpha > 0) {
        f32 thumb = MAX(px(app, 24), area.h * area.h / v->height), w = px(app, 8);
        Color c = color_alpha(g_theme.scrollbar, alpha);
        gfx_rect_styled(r,
                        (RectF){area.x + area.w - w - px(app, 3),
                                area.y + (area.h - thumb) * (f32)(v->scroll / max), w, thumb},
                        c, w * 0.5f, 0, c);
    }
}

static void follow_link(App *app, Tab *t, Str href) {
    if (href.ptr[0] == '#') {
        Str slug = str_sub(href, 1, href.len);
        for (usize i = 0; i < t->md->marks.len; i++)
            if (str_eq(t->md->marks.items[i].slug, slug)) t->md->target = t->md->marks.items[i].y;
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    if (str_find(href, S("://")) != STR_NPOS || str_starts_with(href, S("mailto:"))) {
        window_open_url(app->win->window, str_cstr(scratch.arena, href));
    } else {
        href = str_sub(href, 0, MIN(str_find_char(href, '#'), href.len));
        Str path = href.ptr[0] == '/' ? str_fmt(scratch.arena, "%s%.*s", app->root, STR_ARG(href))
                                      : str_fmt(scratch.arena, "%.*s/%.*s",
                                                STR_ARG(folder_of(t->od, app)), STR_ARG(href));
        char *z = str_cstr(scratch.arena, path);
        if (os_file_info(z).exists && !os_file_info(z).is_dir) {
            // A Markdown file opens the way this one is shown.
            Tab *opened = app_open_path(app, z);
            if (opened && opened->kind == TAB_TEXT && preview_available_for(opened))
                markdown_toggle(app, opened);
        } else {
            app_set_status(app, "%.*s does not exist", STR_ARG(href));
        }
    }
    scratch_end(scratch);
}

// Writes the other mark between the brackets of the source line.
static void toggle_task(App *app, Tab *t, u32 row, bool checked) {
    const Rope *rope = buf_text(t->od->doc->buf);
    ArenaMark scratch = scratch_begin(NULL);
    u32 start = rope_line_start(rope, row);
    Rope part = rope_slice(rope, start, rope_line_end(rope, row));
    Str line = rope_to_str(&part, scratch.arena);
    rope_free(&part);
    for (usize i = 0; i + 2 < line.len; i++) {
        if (line.ptr[i] != '[' || line.ptr[i + 2] != ']') continue;
        u32 at = start + (u32)i + 1;
        Replacement edit = {at, at + 1, checked ? S(" ") : S("x")};
        editor_apply(t->ed, &edit, 1);
        t->md->valid = false;
        break;
    }
    scratch_end(scratch);
    app->dirty = true;
}

// What is under a point of the window: a checkbox, a link, or nothing.
static const Op *op_under(const Tab *t, f32 x, f32 y) {
    f32 px_ = x - t->view.area.x, py = y - t->view.area.y + (f32)t->md->scroll;
    for (usize i = 0; i < t->md->ops.len; i++) {
        const Op *op = &t->md->ops.items[i];
        f32 top = op->kind == O_TEXT ? op->y - op->h * 0.8f : op->y;
        if (!rect_contains((RectF){op->x, top, op->w, op->h}, px_, py)) continue;
        if (op->kind == O_CHECK || op->href.len) return op;
    }
    return NULL;
}

// The button goes down: a checkbox is ticked at once; anywhere else a selection starts
// (a word with two clicks, a line with three, up to here with Shift). A link is followed
// when the button comes up without having selected anything.
void markdown_mouse_down(App *app, Tab *t, f32 x, f32 y, u32 clicks, bool extend) {
    MarkdownView *v = t->md;
    if (!v) return;
    bool current = v->edits == buf_text_edit_count(t->od->doc->buf);
    const Op *under = current ? op_under(t, x, y) : NULL;
    if (under && under->kind == O_CHECK) {
        toggle_task(app, t, under->row, under->checked);
        return;
    }
    Spot spot;
    if (!spot_at(app, v, x - t->view.area.x, y - t->view.area.y + (f32)v->scroll, &spot)) return;
    v->selecting = true;
    if (extend && v->has_sel) {
        v->head = spot;
    } else if (clicks >= 2) {
        // Words are laid out one by one; a line is what shares their baseline.
        u32 first = spot.op, last = spot.op;
        f32 base = v->ops.items[spot.op].y;
        for (u32 i = spot.op; clicks >= 3 && i-- > 0;) {
            const Op *op = &v->ops.items[i];
            if (op->kind != O_TEXT) continue;
            if (op->y != base) break;
            first = i;
        }
        for (u32 i = spot.op + 1; clicks >= 3 && i < v->ops.len; i++) {
            const Op *op = &v->ops.items[i];
            if (op->kind != O_TEXT) continue;
            if (op->y != base) break;
            last = i;
        }
        v->anchor = (Spot){first, 0};
        v->head = (Spot){last, (u32)v->ops.items[last].text.len};
        v->selecting = false; // a drag after it would shrink it to the pointer
    } else {
        v->anchor = v->head = spot;
    }
    v->has_sel = true;
    app->dirty = true;
}

void markdown_mouse_drag(Tab *t, f32 x, f32 y) {
    MarkdownView *v = t->md;
    if (!v || !v->selecting) return;
    // Past the top or the bottom the page follows.
    RectF area = t->view.area;
    if (y < area.y) markdown_scroll(t, y - area.y, false);
    if (y > area.y + area.h) markdown_scroll(t, y - area.y - area.h, false);
    Spot spot;
    if (spot_at(t->od->app, v, x - area.x, y - area.y + (f32)v->scroll, &spot)) v->head = spot;
}

void markdown_mouse_up(App *app, Tab *t, f32 x, f32 y) {
    MarkdownView *v = t->md;
    if (!v || !v->selecting) return;
    v->selecting = false;
    Spot from, to;
    if (selection(v, &from, &to)) return;
    v->has_sel = false;
    if (v->edits != buf_text_edit_count(t->od->doc->buf)) return;
    const Op *under = op_under(t, x, y);
    if (under && under->href.len) {
        ArenaMark scratch = scratch_begin(NULL);
        follow_link(app, t, str_dup(scratch.arena, under->href)); // the page may be laid out anew
        scratch_end(scratch);
    }
}

void markdown_view_free(Tab *t) {
    if (!t->md) return;
    arena_free(t->md->arena);
    array_free(&t->md->ops);
    array_free(&t->md->marks);
    free(t->md);
    t->md = NULL;
}
