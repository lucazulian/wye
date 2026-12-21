// Word, Excel and PowerPoint files in Office Open XML (ECMA-376), read for their text.
#include "office/office_parts.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WORD_LEVELS 9 // of a numbered list

static bool is_true(Str s) {
    return str_eq(s, S("1")) || str_eq(s, S("true")) || str_eq(s, S("on"));
}

// A grid of cells collected row by row, padded to its widest row, at most OFFICE_MAX_ROWS by
// OFFICE_MAX_COLS: what is beyond is counted, for a note.
typedef struct Grid {
    Array(Str) cells;
    U32Array widths; // of each row
    u32 cols;
    u32 rows_left_out, cols_left_out;
} Grid;

static void grid_row(Grid *g) {
    if (g->widths.len >= OFFICE_MAX_ROWS) {
        g->rows_left_out++;
        return;
    }
    array_push(&g->widths, 0);
}

static void grid_cell(Grid *g, Str text) {
    if (!g->widths.len || g->rows_left_out) return;
    u32 *w = &g->widths.items[g->widths.len - 1];
    if (*w >= OFFICE_MAX_COLS) {
        g->cols_left_out = MAX(g->cols_left_out, *w + 1 - OFFICE_MAX_COLS);
        ++*w;
        return;
    }
    array_push(&g->cells, text);
    ++*w;
    g->cols = MAX(g->cols, *w);
}

static void grid_write(Grid *g, Arena *a, OfficeOut *o) {
    u32 rows = (u32)g->widths.len, cols = MIN(g->cols, (u32)OFFICE_MAX_COLS);
    if (rows && cols) {
        Str *cells = arena_alloc_n(a, Str, (usize)rows * cols);
        usize at = 0;
        for (u32 r = 0; r < rows; r++) {
            u32 kept = MIN(g->widths.items[r], (u32)OFFICE_MAX_COLS);
            for (u32 c = 0; c < kept; c++) cells[(usize)r * cols + c] = g->cells.items[at++];
            for (u32 c = kept; c < cols; c++) cells[(usize)r * cols + c] = S("");
        }
        office_table(o, cells, rows, cols);
    }
    if (g->rows_left_out)
        office_note(o, "[%u more rows of this table are left out.]", g->rows_left_out);
    if (g->cols_left_out)
        office_note(o, "[%u more columns of this table are left out.]", g->cols_left_out);
    array_free(&g->cells);
    array_free(&g->widths);
}

// --- Word -----------------------------------------------------------------------------------

typedef struct WordStyle {
    Str id, based_on, num_id;
    u32 heading; // 1 to 6, 0 for none
    i32 ilvl;    // -1 when the style does not say
} WordStyle;

typedef struct WordAbstract {
    Str id;
    bool ordered[WORD_LEVELS];
    u32 start[WORD_LEVELS];
} WordAbstract;

typedef struct WordNum {
    Str id, abstract_id;
    u32 count[WORD_LEVELS]; // items numbered so far, at each level
} WordNum;

typedef struct WordNote {
    Str key; // "f12" for footnote 12, "e3" for endnote 3
    Str text;
} WordNote;

typedef Array(WordNote) WordNotes;

typedef struct Word {
    OfficePackage *p;
    Arena *a;
    OfficeRels rels;
    Array(WordStyle) styles;
    Array(WordAbstract) abstracts;
    Array(WordNum) nums;
    Array(Str) note_refs; // keys, in the order the text refers to them
    OfficeOut *boxes;     // where the text boxes of the paragraph being read go
} Word;

static void word_blocks(Word *w, Xml *x, OfficeOut *o);
static void word_block(Word *w, Xml *x, OfficeOut *o);

static const WordStyle *word_style(const Word *w, Str id) {
    for (usize i = 0; id.len && i < w->styles.len; i++)
        if (str_eq(w->styles.items[i].id, id)) return &w->styles.items[i];
    return NULL;
}

static u32 heading_of_name(Str name) {
    char lower[16];
    if (name.len >= sizeof lower) return 0;
    for (usize i = 0; i < name.len; i++)
        lower[i] =
            (char)(name.ptr[i] >= 'A' && name.ptr[i] <= 'Z' ? name.ptr[i] + 32 : name.ptr[i]);
    Str n = {lower, name.len};
    if (str_eq(n, S("title"))) return 1;
    if (n.len == 9 && str_starts_with(n, S("heading ")) && lower[8] >= '1' && lower[8] <= '9')
        return MIN((u32)(lower[8] - '0'), 6u);
    return 0;
}

// What a paragraph's properties say, its own or a style's: pStyle, numPr, outlineLvl. A
// tracked change of them (pPrChange) holds the old ones, which are not read.
typedef struct WordProps {
    Str style, num_id;
    i32 ilvl, outline;
    bool has_num;
} WordProps;

static void word_props(Word *w, Xml *x, WordProps *pr) {
    u32 depth = x->depth;
    for (XmlEvent ev; (ev = xml_next(x)) != XML_END && ev != XML_ERROR;) {
        if (ev == XML_CLOSE && x->depth < depth) return;
        if (ev != XML_OPEN) continue;
        Str val = office_attr(x, w->a, "w:val");
        if (office_is(x, "pPrChange") || office_is(x, "rPr")) {
            xml_skip(x);
        } else if (office_is(x, "pStyle")) {
            pr->style = val;
        } else if (office_is(x, "numId")) {
            pr->num_id = val;
            pr->has_num = true;
        } else if (office_is(x, "ilvl")) {
            pr->ilvl = (i32)MIN(office_u32(val), WORD_LEVELS - 1u);
        } else if (office_is(x, "outlineLvl")) {
            pr->outline = (i32)office_u32(val);
        }
    }
}

static void word_read_styles(Word *w, Str part) {
    Str xml;
    if (!part.len || !zip_find(&w->p->zip, part) || !office_part(w->p, part, &xml)) return;
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN || !office_is(&x, "style")) continue;
        WordStyle s = {.id = office_attr(&x, w->a, "w:styleId"), .ilvl = -1};
        u32 depth = x.depth;
        while (office_next_child(&x, depth)) {
            if (office_is(&x, "name")) {
                s.heading = MAX(s.heading, heading_of_name(office_attr(&x, w->a, "w:val")));
            } else if (office_is(&x, "basedOn")) {
                s.based_on = office_attr(&x, w->a, "w:val");
            } else if (office_is(&x, "pPr")) {
                WordProps pr = {.ilvl = -1, .outline = -1};
                word_props(w, &x, &pr);
                if (pr.has_num) s.num_id = pr.num_id;
                s.ilvl = pr.ilvl;
                if (!s.heading && pr.outline >= 0 && pr.outline < 6)
                    s.heading = (u32)pr.outline + 1;
            }
        }
        array_push(&w->styles, s);
    }
}

static void word_read_numbering(Word *w, Str part) {
    Str xml;
    if (!part.len || !zip_find(&w->p->zip, part) || !office_part(w->p, part, &xml)) return;
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if (office_is(&x, "abstractNum")) {
            WordAbstract ab = {.id = office_attr(&x, w->a, "w:abstractNumId")};
            for (u32 i = 0; i < WORD_LEVELS; i++) ab.start[i] = 1;
            u32 depth = x.depth;
            while (office_next_child(&x, depth)) {
                if (!office_is(&x, "lvl")) continue;
                u32 level = office_u32(office_attr(&x, w->a, "w:ilvl"));
                u32 lvl_depth = x.depth;
                while (office_next_child(&x, lvl_depth)) {
                    if (level >= WORD_LEVELS) continue;
                    Str val = office_attr(&x, w->a, "w:val");
                    if (office_is(&x, "numFmt"))
                        ab.ordered[level] =
                            val.len && !str_eq(val, S("bullet")) && !str_eq(val, S("none"));
                    else if (office_is(&x, "start"))
                        ab.start[level] = office_u32(val);
                }
            }
            array_push(&w->abstracts, ab);
        } else if (office_is(&x, "num")) {
            WordNum n = {.id = office_attr(&x, w->a, "w:numId")};
            u32 depth = x.depth;
            while (office_next_child(&x, depth))
                if (office_is(&x, "abstractNumId")) n.abstract_id = office_attr(&x, w->a, "w:val");
            array_push(&w->nums, n);
        }
    }
}

// The number of a list item: 0 for a bullet.
static u32 word_number(Word *w, Str num_id, u32 level) {
    WordNum *num = NULL;
    for (usize i = 0; i < w->nums.len && !num; i++)
        if (str_eq(w->nums.items[i].id, num_id)) num = &w->nums.items[i];
    if (!num) return 0;
    const WordAbstract *ab = NULL;
    for (usize i = 0; i < w->abstracts.len && !ab; i++)
        if (str_eq(w->abstracts.items[i].id, num->abstract_id)) ab = &w->abstracts.items[i];
    // An item restarts the numbering of the levels below it.
    for (u32 l = level + 1; l < WORD_LEVELS; l++) num->count[l] = 0;
    u32 n = num->count[level]++;
    if (!ab || !ab->ordered[level]) return 0;
    return ab->start[level] + n;
}

static void word_children(Word *w, Xml *x, ByteBuf *text);

// One element inside a paragraph, read to its end.
static void word_inline(Word *w, Xml *x, ByteBuf *text) {
    if (office_is(x, "t")) {
        office_buf_put(text, office_inner_text(x, w->a));
    } else if (office_is(x, "tab")) {
        office_buf_put(text, S("\t"));
    } else if (office_is(x, "br") || office_is(x, "cr")) {
        office_buf_put(text, S("\n"));
    } else if (office_is(x, "noBreakHyphen")) {
        office_buf_put(text, S("-"));
    } else if (office_is(x, "del") || office_is(x, "moveFrom") || office_is(x, "delText") ||
               office_is(x, "instrText") || office_is(x, "delInstrText") || office_is(x, "rPr") ||
               office_is(x, "pPr") || office_is(x, "Fallback") || office_is(x, "vanish")) {
        // Deleted text, a field's code (its result is kept), what is shown instead of what
        // an Office that knows better shows, and properties.
        xml_skip(x);
    } else if (office_is(x, "hyperlink")) {
        const OfficeRel *rel = office_rel(&w->rels, office_attr(x, w->a, "r:id"));
        ByteBuf inner = {0};
        word_children(w, x, &inner);
        Str label = {(const char *)inner.items, inner.len};
        office_buf_put(text, office_link(w->a, label, rel && rel->external ? rel->target : S("")));
        array_free(&inner);
    } else if (office_is(x, "footnoteReference") || office_is(x, "endnoteReference")) {
        Str key = str_fmt(w->a, "%c%.*s", office_is(x, "footnoteReference") ? 'f' : 'e',
                          STR_ARG(office_attr(x, w->a, "w:id")));
        array_push(&w->note_refs, key);
        office_buf_put(text, str_fmt(w->a, "[^%zu]", w->note_refs.len));
        xml_skip(x);
    } else if (office_is(x, "txbxContent") || office_is(x, "p") || office_is(x, "tbl")) {
        // A text box's paragraphs follow the paragraph that holds it.
        if (office_is(x, "txbxContent"))
            word_blocks(w, x, w->boxes);
        else
            word_block(w, x, w->boxes);
    } else {
        word_children(w, x, text);
    }
}

static void word_children(Word *w, Xml *x, ByteBuf *text) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) word_inline(w, x, text);
}

static void word_paragraph(Word *w, Xml *x, OfficeOut *o) {
    ByteBuf text = {0};
    WordProps pr = {.ilvl = -1, .outline = -1};
    OfficeOut boxes = {0}, *outer = w->boxes;
    w->boxes = &boxes;
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "pPr"))
            word_props(w, x, &pr);
        else
            word_inline(w, x, &text);
    }
    w->boxes = outer;
    // What the paragraph does not say, its style says, or the style it is based on.
    u32 heading = pr.outline >= 0 && pr.outline < 6 ? (u32)pr.outline + 1 : 0;
    Str num_id = pr.num_id;
    i32 ilvl = pr.ilvl;
    const WordStyle *s = word_style(w, pr.style);
    for (u32 hops = 0; s && hops < 16; hops++, s = word_style(w, s->based_on)) {
        if (!heading) heading = s->heading;
        if (!pr.has_num && s->num_id.len && !num_id.len) num_id = s->num_id;
        if (ilvl < 0) ilvl = s->ilvl;
    }
    Str body = {(const char *)text.items, text.len};
    if (heading) {
        office_block(o, office_heading(w->a, heading, body), false);
    } else if (num_id.len && !str_eq(num_id, S("0"))) {
        u32 level = (u32)MAX(ilvl, 0);
        office_block(o, office_item(w->a, level, word_number(w, num_id, level), body), true);
    } else {
        office_block(o, body, false);
    }
    if (boxes.text.len) office_block(o, office_out_str(w->a, &boxes), false);
    office_out_free(&boxes);
    array_free(&text);
}

static void word_rows(Word *w, Xml *x, Grid *g);

static void word_cells(Word *w, Xml *x, Grid *g) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "trPr") || office_is(x, "tblPrEx") || office_is(x, "sdtPr")) continue;
        if (!office_is(x, "tc")) {
            word_cells(w, x, g); // a cell inside a content control or custom XML
            continue;
        }
        OfficeOut cell = {0};
        u32 span = 1;
        bool merged = false; // the continuation of a cell merged with the one above
        u32 tc = x->depth;
        while (office_next_child(x, tc)) {
            if (!office_is(x, "tcPr")) {
                word_block(w, x, &cell);
                continue;
            }
            u32 pr = x->depth;
            while (office_next_child(x, pr)) {
                Str val = office_attr(x, w->a, "w:val");
                if (office_is(x, "gridSpan"))
                    span = CLAMP(office_u32(val), 1u, (u32)OFFICE_MAX_COLS);
                if (office_is(x, "vMerge")) merged = !str_eq(val, S("restart"));
            }
        }
        grid_cell(g, merged ? S("") : office_joined(w->a, &cell, "\n"));
        for (u32 i = 1; i < span; i++) grid_cell(g, S(""));
        office_out_free(&cell);
    }
}

static void word_rows(Word *w, Xml *x, Grid *g) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "tblPr") || office_is(x, "tblGrid") || office_is(x, "sdtPr")) continue;
        if (office_is(x, "tr")) {
            grid_row(g);
            word_cells(w, x, g);
        } else {
            word_rows(w, x, g);
        }
    }
}

static void word_table(Word *w, Xml *x, OfficeOut *o) {
    Grid g = {0};
    word_rows(w, x, &g);
    grid_write(&g, w->a, o);
}

// One element of a body, a cell, a text box or a note, read to its end.
static void word_block(Word *w, Xml *x, OfficeOut *o) {
    if (office_is(x, "p"))
        word_paragraph(w, x, o);
    else if (office_is(x, "tbl"))
        word_table(w, x, o);
    else if (office_is(x, "del") || office_is(x, "moveFrom") || office_is(x, "sectPr") ||
             office_is(x, "sdtPr") || office_is(x, "Fallback"))
        xml_skip(x);
    else
        word_blocks(w, x, o); // content controls, insertions, custom XML: what they hold
}

static void word_blocks(Word *w, Xml *x, OfficeOut *o) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) word_block(w, x, o);
}

// The notes or comments of a part: each element named `what`, keyed by prefix and id.
static void word_notes(Word *w, Str part, const char *what, char prefix, WordNotes *out) {
    Str xml;
    if (!part.len || !zip_find(&w->p->zip, part) || !office_part(w->p, part, &xml)) return;
    Xml x;
    xml_init(&x, xml);
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN || !office_is(&x, what)) continue;
        Str id = office_attr(&x, w->a, "w:id"), author = office_attr(&x, w->a, "w:author");
        OfficeOut text = {0};
        word_blocks(w, &x, &text);
        Str body = office_joined(w->a, &text, " ");
        if (prefix == 'c')
            body = author.len ? str_fmt(w->a, "%.*s: %.*s", STR_ARG(author), STR_ARG(body)) : body;
        array_push(out, ((WordNote){str_fmt(w->a, "%c%.*s", prefix, STR_ARG(id)), body}));
        office_out_free(&text);
    }
}

static Str rel_target(const OfficeRels *rels, const char *type) {
    const OfficeRel *r = office_rel_of_type(rels, type);
    return r && !r->external ? r->target : S("");
}

bool office_word(OfficePackage *p, Str main_part, OfficeOut *o) {
    Word w = {.p = p, .a = p->arena, .rels = office_rels(p, main_part)};
    Str xml;
    if (!office_part(p, main_part, &xml)) return false;
    word_read_styles(&w, rel_target(&w.rels, "styles"));
    word_read_numbering(&w, rel_target(&w.rels, "numbering"));
    Xml x;
    xml_init(&x, xml);
    // A run of spaces alone between two others is text.
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;)
        if (ev == XML_OPEN && office_is(&x, "body")) word_blocks(&w, &x, o);
    bool ok = office_xml_ok(p, &x, main_part);
    if (ok && w.note_refs.len) {
        WordNotes notes = {0};
        word_notes(&w, rel_target(&w.rels, "footnotes"), "footnote", 'f', &notes);
        word_notes(&w, rel_target(&w.rels, "endnotes"), "endnote", 'e', &notes);
        for (usize i = 0; i < w.note_refs.len; i++)
            for (usize k = 0; k < notes.len; k++)
                if (str_eq(notes.items[k].key, w.note_refs.items[i])) {
                    office_block(o,
                                 str_fmt(w.a, "[^%zu]: %.*s", i + 1, STR_ARG(notes.items[k].text)),
                                 false);
                    break;
                }
        array_free(&notes);
    }
    WordNotes comments = {0};
    if (ok) word_notes(&w, rel_target(&w.rels, "comments"), "comment", 'c', &comments);
    if (comments.len) office_block(o, S("## Comments"), false);
    for (usize i = 0; i < comments.len; i++)
        office_block(o, office_item(w.a, 0, 0, comments.items[i].text), true);
    array_free(&comments);
    array_free(&w.styles);
    array_free(&w.abstracts);
    array_free(&w.nums);
    array_free(&w.note_refs);
    return ok;
}

// --- Excel ----------------------------------------------------------------------------------

typedef struct Excel {
    OfficePackage *p;
    Arena *a;
    Array(Str) strings;
    U32Array xf_formats;                 // the number format of each cell format, by index
    U32Array custom_dates, custom_other; // number formats of the workbook's own
    bool date1904;
} Excel;

// Whether a number format writes a date or a time: a day, month, year, hour or second code
// outside quoted text, brackets ([Red], [$-409]) and escaped characters.
bool office_format_is_date(Str code) {
    for (usize i = 0; i < code.len; i++) {
        char c = code.ptr[i];
        if (c == '"') {
            while (++i < code.len && code.ptr[i] != '"') {
            }
        } else if (c == '[') {
            while (++i < code.len && code.ptr[i] != ']') {
            }
        } else if (c == '\\' || c == '_' || c == '*') {
            i++;
        } else if (strchr("dDmMyYhHsS", c)) {
            return true;
        }
    }
    return false;
}

static bool excel_is_date(const Excel *e, u32 xf) {
    if (xf >= e->xf_formats.len) return false;
    u32 id = e->xf_formats.items[xf];
    for (usize i = 0; i < e->custom_dates.len; i++)
        if (e->custom_dates.items[i] == id) return true;
    for (usize i = 0; i < e->custom_other.len; i++)
        if (e->custom_other.items[i] == id) return false;
    return office_builtin_date(id);
}

bool office_builtin_date(u32 id) {
    // The built-in formats that are dates and times, in every language.
    return (id >= 14 && id <= 22) || (id >= 27 && id <= 36) || (id >= 45 && id <= 47) ||
           (id >= 50 && id <= 58);
}

// The text of a rich string (<si> or <is>): every <t>, not the phonetic guides (<rPh>).
static Str excel_rich(Excel *e, Xml *x) {
    ByteBuf buf = {0};
    u32 depth = x->depth;
    for (XmlEvent ev; (ev = xml_next(x)) != XML_END && ev != XML_ERROR;) {
        if (ev == XML_CLOSE && x->depth < depth) break;
        if (ev != XML_OPEN) continue;
        if (office_is(x, "rPh"))
            xml_skip(x);
        else if (office_is(x, "t"))
            office_buf_put(&buf, office_inner_text(x, e->a));
    }
    Str s = str_dup(e->a, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return s;
}

static void excel_read_strings(Excel *e, Str part) {
    Str xml;
    if (!part.len || !zip_find(&e->p->zip, part) || !office_part(e->p, part, &xml)) return;
    Xml x;
    xml_init(&x, xml);
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;)
        if (ev == XML_OPEN && office_is(&x, "si")) array_push(&e->strings, excel_rich(e, &x));
}

static void excel_read_styles(Excel *e, Str part) {
    Str xml;
    if (!part.len || !zip_find(&e->p->zip, part) || !office_part(e->p, part, &xml)) return;
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if (office_is(&x, "numFmt")) {
            u32 id = office_u32(office_attr(&x, e->a, "numFmtId"));
            if (office_format_is_date(office_attr(&x, e->a, "formatCode")))
                array_push(&e->custom_dates, id);
            else
                array_push(&e->custom_other, id);
        } else if (office_is(&x, "cellXfs")) {
            // Only these are what a cell's s="N" points to; cellStyleXfs are the styles'.
            u32 depth = x.depth;
            while (office_next_child(&x, depth))
                if (office_is(&x, "xf"))
                    array_push(&e->xf_formats, office_u32(office_attr(&x, e->a, "numFmtId")));
        }
    }
}

// "B12" into column 1 and row 11; false when it is not a cell reference.
static bool cell_ref(Str ref, u32 *col, u32 *row) {
    usize i = 0;
    u32 c = 0, r = 0;
    for (; i < ref.len && ref.ptr[i] >= 'A' && ref.ptr[i] <= 'Z' && c <= 16384; i++)
        c = c * 26 + (u32)(ref.ptr[i] - 'A' + 1);
    usize digits = i;
    for (; i < ref.len && ref.ptr[i] >= '0' && ref.ptr[i] <= '9' && r <= 1048576; i++)
        r = r * 10 + (u32)(ref.ptr[i] - '0');
    if (!c || c > 16384 || !r || r > 1048576 || digits == i || i != ref.len) return false;
    *col = c - 1;
    *row = r - 1;
    return true;
}

Str office_column_name(Arena *a, u32 col) {
    char buf[8];
    usize n = 0;
    for (u32 c = col + 1; c && n < sizeof buf; c = (c - 1) / 26)
        buf[n++] = (char)('A' + (c - 1) % 26);
    char *out = arena_push(a, n, 1);
    for (usize i = 0; i < n; i++) out[i] = buf[n - 1 - i];
    return (Str){out, n};
}

void office_sheet(Arena *a, OfficeOut *o, const OfficeCells *sheet) {
    const OfficeCell *cells = sheet->items.items;
    usize count = sheet->items.len;
    u32 max_row = sheet->max_row;
    if (!sheet->any) office_block(o, S("(empty)"), false);
    if (!count) return;
    u32 top = UINT32_MAX, left = UINT32_MAX, bottom = 0, right = 0;
    for (usize i = 0; i < count; i++) {
        top = MIN(top, cells[i].row);
        left = MIN(left, cells[i].col);
        bottom = MAX(bottom, cells[i].row);
        right = MAX(right, cells[i].col);
    }
    u32 rows = MIN(bottom - top + 1, (u32)OFFICE_MAX_ROWS);
    u32 cols = MIN(right - left + 1, (u32)OFFICE_MAX_COLS);
    Str *grid = arena_alloc_n(a, Str, (usize)rows * cols);
    for (usize i = 0; i < (usize)rows * cols; i++) grid[i] = S("");
    for (usize i = 0; i < count; i++) {
        const OfficeCell *c = &cells[i];
        if (c->row - top < rows && c->col - left < cols)
            grid[(usize)(c->row - top) * cols + (c->col - left)] = c->text;
    }
    if (top || left)
        office_block(
            o,
            str_fmt(a, "The cells start at %.*s%u.", STR_ARG(office_column_name(a, left)), top + 1),
            false);
    office_table(o, grid, rows, cols);
    if (bottom - top + 1 > rows || sheet->too_many)
        office_note(o, "[Rows after %u are left out: the sheet goes on to row %u.]", top + rows,
                    max_row + 1);
    if (right - left + 1 > cols)
        office_note(o, "[Columns after %.*s are left out: the sheet goes on to %.*s.]",
                    STR_ARG(office_column_name(a, left + cols - 1)),
                    STR_ARG(office_column_name(a, right)));
}

static i64 days_from_civil(i64 y, u32 m, u32 d) {
    y -= m <= 2;
    i64 era = (y >= 0 ? y : y - 399) / 400;
    i64 yoe = y - era * 400;
    i64 doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(i64 z, i64 *y, u32 *m, u32 *d) {
    z += 719468;
    i64 era = (z >= 0 ? z : z - 146096) / 146097;
    i64 doe = z - era * 146097;
    i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    i64 mp = (5 * doy + 2) / 153;
    *d = (u32)(doy - (153 * mp + 2) / 5 + 1);
    *m = (u32)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}

Str office_excel_date(Arena *arena, f64 serial, bool date1904) {
    // Before the first day, or after 9999-12-31: no date, the number as it is.
    if (!(serial >= 0 && serial < 2958466)) return S("");
    i64 days = (i64)floor(serial);
    i64 secs = (i64)llround((serial - (f64)days) * 86400.0);
    if (secs >= 86400) days++, secs -= 86400;
    Str time = str_fmt(arena, "%02d:%02d:%02d", (int)(secs / 3600), (int)(secs / 60 % 60),
                       (int)(secs % 60));
    if (days == 0) return time;
    i64 y;
    u32 m, d;
    if (date1904) {
        civil_from_days(days_from_civil(1904, 1, 1) + days, &y, &m, &d);
    } else if (days == 60) {
        // Lotus 1-2-3 thought 1900 a leap year, and Excel keeps its 29 February.
        y = 1900, m = 2, d = 29;
    } else {
        civil_from_days(days_from_civil(1899, 12, 31) + days - (days > 60), &y, &m, &d);
    }
    Str date = str_fmt(arena, "%04d-%02u-%02u", (int)y, m, d);
    return secs ? str_fmt(arena, "%.*s %.*s", STR_ARG(date), STR_ARG(time)) : date;
}

static Str excel_value(Excel *e, Str type, u32 xf, Str v, Str inline_text) {
    if (str_eq(type, S("s"))) {
        u32 i = office_u32(v);
        return v.len && i < e->strings.len ? e->strings.items[i] : S("");
    }
    if (str_eq(type, S("inlineStr"))) return inline_text;
    if (str_eq(type, S("b"))) return !v.len ? v : str_eq(v, S("1")) ? S("TRUE") : S("FALSE");
    if (str_eq(type, S("str")) || str_eq(type, S("e")) || str_eq(type, S("d"))) return v;
    if (v.len && excel_is_date(e, xf)) {
        char *end;
        const char *c = str_cstr(e->a, v);
        f64 serial = strtod(c, &end);
        Str date = *end ? S("") : office_excel_date(e->a, serial, e->date1904);
        if (date.len) return date;
    }
    return v;
}

// The cells of a worksheet's part.
static bool excel_cells(Excel *e, Str part, OfficeCells *cells) {
    Str xml;
    if (!office_part(e->p, part, &xml)) return false;
    u32 row = 0, next_col = 0, rows_seen = 0;
    Xml x;
    xml_init(&x, xml);
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if (office_is(&x, "row")) {
            Str r = office_attr(&x, e->a, "r");
            row = r.len && office_u32(r) ? office_u32(r) - 1 : (rows_seen ? row + 1 : 0);
            rows_seen++;
            next_col = 0;
            continue;
        }
        if (!office_is(&x, "c")) continue;
        u32 col = next_col, at_row = row;
        Str ref = office_attr(&x, e->a, "r");
        if (ref.len && !cell_ref(ref, &col, &at_row)) col = next_col, at_row = row;
        next_col = col + 1;
        Str type = office_attr(&x, e->a, "t"), v = S(""), inline_text = S("");
        u32 xf = office_u32(office_attr(&x, e->a, "s"));
        u32 depth = x.depth;
        while (office_next_child(&x, depth)) {
            if (office_is(&x, "v"))
                v = office_inner_text(&x, e->a);
            else if (office_is(&x, "is"))
                inline_text = excel_rich(e, &x);
        }
        office_add_cell(cells, at_row, col, excel_value(e, type, xf, v, inline_text));
    }
    return office_xml_ok(e->p, &x, part);
}

typedef struct ExcelSheet {
    Str name, id;
    bool hidden;
} ExcelSheet;
typedef Array(ExcelSheet) ExcelSheets;

// The workbook: its strings, its formats and the list of its sheets.
static bool excel_open(Excel *e, Str main_part, OfficeRels *rels, ExcelSheets *sheets) {
    *rels = office_rels(e->p, main_part);
    Str xml;
    if (!office_part(e->p, main_part, &xml)) return false;
    excel_read_strings(e, rel_target(rels, "sharedStrings"));
    excel_read_styles(e, rel_target(rels, "styles"));
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if (office_is(&x, "workbookPr"))
            e->date1904 = is_true(office_attr(&x, e->a, "date1904"));
        else if (office_is(&x, "sheet"))
            array_push(sheets,
                       ((ExcelSheet){office_attr(&x, e->a, "name"), office_attr(&x, e->a, "r:id"),
                                     office_attr(&x, e->a, "state").len &&
                                         !str_eq(office_attr(&x, e->a, "state"), S("visible"))}));
    }
    return office_xml_ok(e->p, &x, main_part);
}

// A sheet's cells, or why it has none in *absent.
static bool excel_read(Excel *e, const OfficeRels *rels, const ExcelSheet *s, OfficeCells *cells,
                       Str *absent) {
    const OfficeRel *rel = office_rel(rels, s->id);
    Str type = rel ? rel->type : S("");
    *absent = !rel || rel->external                   ? S("missing")
              : str_ends_with(type, S("/chartsheet")) ? S("a chart")
              : !str_ends_with(type, S("/worksheet")) ? S("not a worksheet")
                                                      : S("");
    return absent->len || excel_cells(e, rel->target, cells);
}

static void excel_free(Excel *e) {
    array_free(&e->strings);
    array_free(&e->xf_formats);
    array_free(&e->custom_dates);
    array_free(&e->custom_other);
}

bool office_excel(OfficePackage *p, Str main_part, OfficeOut *o) {
    Excel e = {.p = p, .a = p->arena};
    OfficeRels rels;
    ExcelSheets sheets = {0};
    bool ok = excel_open(&e, main_part, &rels, &sheets);
    for (usize i = 0; ok && i < sheets.len && !o->cut; i++) {
        const ExcelSheet *s = &sheets.items[i];
        office_block(
            o, str_fmt(e.a, "## Sheet: %.*s%s", STR_ARG(s->name), s->hidden ? " (hidden)" : ""),
            false);
        OfficeCells cells = {.max = OFFICE_TEXT_MAX_CELLS};
        Str absent;
        ok = excel_read(&e, &rels, s, &cells, &absent);
        if (ok && absent.len)
            office_block(o, str_fmt(e.a, "(%.*s)", STR_ARG(absent)), false);
        else if (ok)
            office_sheet(e.a, o, &cells);
        array_free(&cells.items);
    }
    array_free(&sheets);
    excel_free(&e);
    return ok;
}

bool office_excel_book(OfficePackage *p, Str main_part, usize max_cells, OfficeSheets *book) {
    Excel e = {.p = p, .a = p->arena};
    OfficeRels rels;
    ExcelSheets sheets = {0};
    bool ok = excel_open(&e, main_part, &rels, &sheets);
    for (usize i = 0; ok && i < sheets.len; i++) {
        const ExcelSheet *s = &sheets.items[i];
        OfficeCells cells = {.max = max_cells};
        Str absent;
        ok = excel_read(&e, &rels, s, &cells, &absent);
        if (ok) office_sheets_add(book, s->name, s->hidden, absent, &cells);
        array_free(&cells.items); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    array_free(&sheets); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    excel_free(&e);      // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return ok;
}

// --- PowerPoint -----------------------------------------------------------------------------

typedef struct Slide {
    OfficePackage *p;
    Arena *a;
    bool notes; // a notes page: its body is the speaker's text, not a list
    Str title;
    OfficeOut body;
} Slide;

// What a placeholder's type says of its text: a title, boilerplate left out (date, footer,
// slide number, the picture of the slide on a notes page), or a list.
typedef enum PlaceKind { PLACE_NONE, PLACE_TITLE, PLACE_SKIP, PLACE_LIST } PlaceKind;

static PlaceKind place_kind(Str type, bool placeholder) {
    if (!placeholder) return PLACE_NONE;
    if (str_eq(type, S("title")) || str_eq(type, S("ctrTitle"))) return PLACE_TITLE;
    if (str_eq(type, S("dt")) || str_eq(type, S("ftr")) || str_eq(type, S("sldNum")) ||
        str_eq(type, S("hdr")) || str_eq(type, S("sldImg")))
        return PLACE_SKIP;
    if (str_eq(type, S("subTitle"))) return PLACE_NONE;
    return PLACE_LIST; // body, obj, or a placeholder of no type: content
}

// The paragraphs of a text body (<p:txBody>, <a:txBody>), as blocks.
static void slide_text(Slide *s, Xml *x, OfficeOut *o, bool list) {
    u32 depth = x->depth, numbers[9] = {0};
    while (office_next_child(x, depth)) {
        if (!office_is(x, "p")) continue;
        ByteBuf text = {0};
        u32 level = 0;
        bool bullet = list, numbered = false;
        u32 p = x->depth;
        while (office_next_child(x, p)) {
            if (office_is(x, "pPr")) {
                level = MIN(office_u32(office_attr(x, s->a, "lvl")), 8u);
                u32 pr = x->depth;
                while (office_next_child(x, pr)) {
                    if (office_is(x, "buNone")) bullet = false;
                    if (office_is(x, "buChar")) bullet = true;
                    if (office_is(x, "buAutoNum")) bullet = numbered = true;
                }
            } else if (office_is(x, "r") || office_is(x, "fld")) {
                u32 r = x->depth;
                while (office_next_child(x, r))
                    if (office_is(x, "t")) office_buf_put(&text, office_inner_text(x, s->a));
            } else if (office_is(x, "br")) {
                office_buf_put(&text, S("\n"));
            }
        }
        Str t = {(const char *)text.items, text.len};
        for (u32 l = level + 1; l < 9; l++) numbers[l] = 0;
        if (!numbered) numbers[level] = 0;
        if (str_trim(t).len && bullet)
            office_block(o, office_item(s->a, level, numbered ? ++numbers[level] : 0, t), true);
        else
            office_block(o, t, false);
        array_free(&text);
    }
}

static void slide_table(Slide *s, Xml *x, OfficeOut *o) {
    Grid g = {0};
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (!office_is(x, "tr")) continue;
        grid_row(&g);
        u32 tr = x->depth;
        while (office_next_child(x, tr)) {
            if (!office_is(x, "tc")) continue;
            bool merged =
                is_true(office_attr(x, s->a, "hMerge")) || is_true(office_attr(x, s->a, "vMerge"));
            OfficeOut cell = {0};
            u32 tc = x->depth;
            while (office_next_child(x, tc))
                if (office_is(x, "txBody")) slide_text(s, x, &cell, false);
            grid_cell(&g, merged ? S("") : office_joined(s->a, &cell, "\n"));
            office_out_free(&cell);
        }
    }
    grid_write(&g, s->a, o);
}

// The shapes of a shape tree or a group, in the order of the file.
static void slide_shapes(Slide *s, Xml *x) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "grpSp") || office_is(x, "AlternateContent") || office_is(x, "Choice")) {
            slide_shapes(s, x);
        } else if (office_is(x, "sp")) {
            Str type = S("");
            bool placeholder = false;
            OfficeOut text = {0};
            u32 sp = x->depth;
            PlaceKind kind = PLACE_NONE;
            while (office_next_child(x, sp)) {
                if (office_is(x, "nvSpPr")) {
                    u32 nv = x->depth;
                    for (XmlEvent ev; (ev = xml_next(x)) != XML_END && ev != XML_ERROR;) {
                        if (ev == XML_CLOSE && x->depth < nv) break;
                        if (ev == XML_OPEN && office_is(x, "ph")) {
                            placeholder = true;
                            type = office_attr(x, s->a, "type");
                        }
                    }
                    kind = place_kind(type, placeholder);
                    if (kind == PLACE_LIST && s->notes) kind = PLACE_NONE;
                } else if (office_is(x, "txBody")) {
                    slide_text(s, x, &text, kind == PLACE_LIST);
                }
            }
            Str t = office_out_str(s->a, &text);
            if (kind == PLACE_TITLE && !s->title.len)
                s->title = t;
            else if (kind != PLACE_SKIP)
                office_block(&s->body, t, false);
            office_out_free(&text);
        } else if (office_is(x, "graphicFrame")) {
            for (XmlEvent ev; (ev = xml_next(x)) != XML_END && ev != XML_ERROR;) {
                if (ev == XML_CLOSE && x->depth < depth + 1) break;
                if (ev == XML_OPEN && office_is(x, "tbl")) slide_table(s, x, &s->body);
            }
        }
    }
}

// A slide's or a notes page's shapes: title apart, the rest in s->body. *hidden: show="0".
static bool slide_read(Slide *s, Str part, bool *hidden) {
    Str xml;
    if (!office_part(s->p, part, &xml)) return false;
    Xml x;
    xml_init(&x, xml);
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if ((office_is(&x, "sld") || office_is(&x, "notes")) && hidden)
            *hidden = str_eq(office_attr(&x, s->a, "show"), S("0")) ||
                      str_eq(office_attr(&x, s->a, "show"), S("false"));
        if (office_is(&x, "spTree")) slide_shapes(s, &x);
    }
    return office_xml_ok(s->p, &x, part);
}

bool office_powerpoint(OfficePackage *p, Str main_part, OfficeOut *o) {
    Arena *a = p->arena;
    OfficeRels rels = office_rels(p, main_part);
    Str xml;
    if (!office_part(p, main_part, &xml)) return false;
    Array(Str) ids = {0};
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;)
        if (ev == XML_OPEN && office_is(&x, "sldId")) array_push(&ids, office_attr(&x, a, "r:id"));
    bool ok = office_xml_ok(p, &x, main_part);
    for (usize i = 0; ok && i < ids.len && !o->cut; i++) {
        const OfficeRel *rel = office_rel(&rels, ids.items[i]);
        if (!rel || rel->external) continue;
        Slide s = {.p = p, .a = a};
        bool hidden = false;
        ok = slide_read(&s, rel->target, &hidden);
        Str title = s.title.len ? str_fmt(a, ": %.*s", STR_ARG(s.title)) : S("");
        office_block(o,
                     office_heading(a, 2,
                                    str_fmt(a, "Slide %zu%.*s%s", i + 1, STR_ARG(title),
                                            hidden ? " (hidden)" : "")),
                     false);
        if (s.body.text.len) office_block(o, office_out_str(a, &s.body), false);
        office_out_free(&s.body);
        // The speaker's notes: the notes page's body placeholder.
        OfficeRels slide_rels = office_rels(p, rel->target);
        const OfficeRel *notes = office_rel_of_type(&slide_rels, "notesSlide");
        if (ok && notes && !notes->external) {
            Slide n = {.p = p, .a = a, .notes = true};
            ok = slide_read(&n, notes->target, NULL);
            Str text = office_out_str(a, &n.body);
            if (str_trim(text).len)
                office_block(o, str_fmt(a, "Notes:\n\n%.*s", STR_ARG(text)), false);
            office_out_free(&n.body);
        }
    }
    array_free(&ids);
    return ok;
}
