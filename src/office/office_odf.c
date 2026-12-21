// OpenDocument text, spreadsheets and presentations (ODF 1.2 and later), read for their text
// from content.xml, with the list and table styles of content.xml and styles.xml.
#include "office/office_parts.h"

#include <string.h>

#define LIST_LEVELS 10

typedef struct OdfListStyle {
    Str name;
    u16 numbered; // bit l - 1: level l is numbered rather than bulleted
} OdfListStyle;

typedef struct Odf {
    OfficePackage *p;
    Arena *a;
    OfficeKind kind;
    Array(OdfListStyle) list_styles;
    Array(Str) hidden_tables; // table styles that do not display their table
    Array(Str) notes;         // the text of each note, in order
    Array(Str) comments;
    OfficeOut *boxes; // where the text boxes of the paragraph being read go
    u32 slide;
} Odf;

static void odf_blocks(Odf *d, Xml *x, OfficeOut *o, u32 level, Str list_style);
static void odf_block(Odf *d, Xml *x, OfficeOut *o, u32 level, Str list_style);

// Text as ODF lays it out: a run of white space is one space, and none at a line's start.
static void put_collapsed(ByteBuf *b, Str s) {
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            array_push(b, (u8)c);
            continue;
        }
        u8 last = b->len ? b->items[b->len - 1] : '\n';
        if (last != ' ' && last != '\n' && last != '\t') array_push(b, ' ');
    }
}

static void odf_read_styles(Odf *d, Str xml) {
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if (office_is(&x, "list-style")) {
            OdfListStyle s = {.name = office_attr(&x, d->a, "style:name")};
            u32 depth = x.depth;
            while (office_next_child(&x, depth)) {
                u32 level = office_u32(office_attr(&x, d->a, "text:level"));
                if (office_is(&x, "list-level-style-number") && level >= 1 && level <= LIST_LEVELS)
                    s.numbered |= (u16)(1u << (level - 1));
            }
            array_push(&d->list_styles, s);
        } else if (office_is(&x, "style") &&
                   str_eq(office_attr(&x, d->a, "style:family"), S("table"))) {
            Str name = office_attr(&x, d->a, "style:name");
            u32 depth = x.depth;
            while (office_next_child(&x, depth))
                if (office_is(&x, "table-properties") &&
                    str_eq(office_attr(&x, d->a, "table:display"), S("false")))
                    array_push(&d->hidden_tables, name);
        }
    }
}

static bool numbered(const Odf *d, Str style, u32 level) {
    for (usize i = 0; i < d->list_styles.len; i++)
        if (str_eq(d->list_styles.items[i].name, style))
            return level < LIST_LEVELS && (d->list_styles.items[i].numbered >> level & 1u);
    return false;
}

static void odf_inline(Odf *d, Xml *x, ByteBuf *text);

static void odf_children(Odf *d, Xml *x, ByteBuf *text) {
    u32 depth = x->depth;
    for (XmlEvent ev; (ev = xml_next(x)) != XML_END && ev != XML_ERROR;) {
        if (ev == XML_CLOSE && x->depth < depth) return;
        if (ev == XML_TEXT) put_collapsed(text, office_xml_text(x, d->a));
        if (ev == XML_OPEN) odf_inline(d, x, text);
    }
}

// A comment (office:annotation): its author and paragraphs, kept for the end.
static void odf_comment(Odf *d, Xml *x) {
    Str author = S("");
    OfficeOut body = {0};
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "creator"))
            author = str_trim(office_inner_text(x, d->a));
        else if (office_is(x, "p") || office_is(x, "list"))
            odf_block(d, x, &body, 0, S(""));
    }
    Str text = office_joined(d->a, &body, " ");
    array_push(&d->comments,
               author.len ? str_fmt(d->a, "%.*s: %.*s", STR_ARG(author), STR_ARG(text)) : text);
    office_out_free(&body);
}

// One element inside a paragraph, read to its end.
static void odf_inline(Odf *d, Xml *x, ByteBuf *text) {
    if (office_is(x, "s")) {
        u32 n = CLAMP(office_u32(office_attr(x, d->a, "text:c")), 1u, 1000u);
        for (u32 i = 0; i < n; i++) array_push(text, ' ');
    } else if (office_is(x, "tab")) {
        office_buf_put(text, S("\t"));
    } else if (office_is(x, "line-break")) {
        office_buf_put(text, S("\n"));
    } else if (office_is(x, "a")) {
        Str href = office_attr(x, d->a, "xlink:href");
        ByteBuf inner = {0};
        odf_children(d, x, &inner);
        office_buf_put(text, office_link(d->a, (Str){(const char *)inner.items, inner.len},
                                         str_starts_with(href, S("#")) ? S("") : href));
        array_free(&inner);
    } else if (office_is(x, "note")) {
        OfficeOut body = {0};
        u32 depth = x->depth;
        while (office_next_child(x, depth))
            if (office_is(x, "note-body")) odf_blocks(d, x, &body, 0, S(""));
        array_push(&d->notes, office_joined(d->a, &body, " "));
        office_buf_put(text, str_fmt(d->a, "[^%zu]", d->notes.len));
        office_out_free(&body);
    } else if (office_is(x, "annotation")) {
        odf_comment(d, x);
    } else if (office_is(x, "annotation-end") || office_is(x, "change") ||
               office_is(x, "change-start") || office_is(x, "change-end") ||
               office_is(x, "soft-page-break") || office_is(x, "bookmark") ||
               office_is(x, "bookmark-start") || office_is(x, "bookmark-end") ||
               office_is(x, "reference-mark")) {
        xml_skip(x);
    } else if (office_is(x, "frame") || office_is(x, "custom-shape") || office_is(x, "g")) {
        // A text box's paragraphs follow the paragraph that holds it.
        odf_blocks(d, x, d->boxes, 0, S(""));
    } else {
        odf_children(d, x, text); // spans, fields: their text
    }
}

// What a paragraph is to a list: none of it, an item (with its marker), or an item's second
// paragraph (under it, without one).
typedef enum OdfItem { ITEM_NONE, ITEM_FIRST, ITEM_MORE } OdfItem;

static void odf_paragraph(Odf *d, Xml *x, OfficeOut *o, u32 heading, u32 level, u32 number,
                          OdfItem item) {
    ByteBuf text = {0};
    OfficeOut boxes = {0}, *outer = d->boxes;
    d->boxes = &boxes;
    odf_children(d, x, &text);
    d->boxes = outer;
    Str body = {(const char *)text.items, text.len};
    if (heading)
        office_block(o, office_heading(d->a, heading, body), false);
    else if (item == ITEM_FIRST)
        office_block(o, office_item(d->a, level, number, body), true);
    else if (item == ITEM_MORE)
        office_block(o,
                     str_fmt(d->a, "%.*s%.*s", (int)level * 2 + 2, "                      ",
                             STR_ARG(str_trim(body))),
                     true);
    else
        office_block(o, body, false);
    if (boxes.text.len) office_block(o, office_out_str(d->a, &boxes), false);
    office_out_free(&boxes);
    array_free(&text);
}

// A list, at level (0 for the outermost), in the style it names or the one of its list.
static void odf_list(Odf *d, Xml *x, OfficeOut *o, u32 level, Str style) {
    Str own = office_attr(x, d->a, "text:style-name");
    if (own.len) style = own;
    level = MIN(level, LIST_LEVELS - 1u);
    bool ordered = numbered(d, style, level);
    u32 number = 0;
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        bool header = office_is(x, "list-header");
        if (!header && !office_is(x, "list-item")) continue;
        Str start = office_attr(x, d->a, "text:start-value");
        if (start.len) number = office_u32(start) - 1;
        if (!header) number++;
        bool first = !header;
        u32 item = x->depth;
        while (office_next_child(x, item)) {
            if (office_is(x, "list")) {
                odf_list(d, x, o, level + 1, style);
            } else if (office_is(x, "p") || office_is(x, "h")) {
                odf_paragraph(d, x, o, 0, level, ordered ? number : 0,
                              first ? ITEM_FIRST : ITEM_MORE);
                first = false;
            } else {
                odf_block(d, x, o, level + 1, style);
            }
        }
    }
}

// A cell's value as the file holds it, by its type; "" for text, which is in its paragraphs.
static Str odf_value(Odf *d, const Xml *x) {
    Str type = office_attr(x, d->a, "office:value-type");
    if (str_eq(type, S("float")) || str_eq(type, S("percentage")))
        return office_attr(x, d->a, "office:value");
    if (str_eq(type, S("currency"))) {
        Str v = office_attr(x, d->a, "office:value"), cur = office_attr(x, d->a, "office:currency");
        return cur.len ? str_fmt(d->a, "%.*s %.*s", STR_ARG(v), STR_ARG(cur)) : v;
    }
    if (str_eq(type, S("date"))) return office_attr(x, d->a, "office:date-value");
    if (str_eq(type, S("boolean")))
        return str_eq(office_attr(x, d->a, "office:boolean-value"), S("true")) ? S("TRUE")
                                                                               : S("FALSE");
    if (str_eq(type, S("time"))) {
        // PT12H30M05S, an ISO 8601 duration, as 12:30:05.
        Str v = office_attr(x, d->a, "office:time-value");
        u32 h = 0, m = 0, s = 0, n = 0;
        bool time = false;
        for (usize i = 0; i < v.len; i++) {
            char c = v.ptr[i];
            if (c >= '0' && c <= '9') {
                n = n < 100000 ? n * 10 + (u32)(c - '0') : n;
                continue;
            }
            if (c == 'T') time = true;
            if (c == 'D') h += n * 24;
            if (c == 'H' && time) h += n;
            if (c == 'M' && time) m = n;
            if (c == 'S' && time) s = n;
            if (c == '.') {
                while (i + 1 < v.len && v.ptr[i + 1] >= '0' && v.ptr[i + 1] <= '9') i++;
                continue;
            }
            n = 0;
        }
        return str_fmt(d->a, "%02u:%02u:%02u", h, m, s);
    }
    return S("");
}

typedef struct OdfRow {
    Array(Str) cells;
    u32 empty_cells; // empty cells met and not yet written: they count only before a full one
} OdfRow;

static void row_add(OdfRow *r, Str text, u32 repeat) {
    if (!str_trim(text).len) {
        r->empty_cells = MIN(r->empty_cells + repeat, (u32)OFFICE_MAX_COLS + 1);
        return;
    }
    for (; r->empty_cells; r->empty_cells--) array_push(&r->cells, S(""));
    for (u32 i = 0; i < MIN(repeat, (u32)OFFICE_MAX_COLS + 1); i++) array_push(&r->cells, text);
}

typedef struct OdfTable {
    Array(Str) cells;
    U32Array widths;
    u32 cols;
    u32 empty_rows;
    u32 rows_left_out, cols_left_out;
} OdfTable;

static void table_row(OdfTable *t, OdfRow *r, u32 repeat) {
    if (!r->cells.len) {
        t->empty_rows = MIN(t->empty_rows + repeat, (u32)OFFICE_MAX_ROWS + 1);
        return;
    }
    u32 copies = t->empty_rows + MIN(repeat, (u32)OFFICE_MAX_ROWS + 1);
    for (u32 i = 0; i < copies; i++) {
        bool blank = i < t->empty_rows;
        if (t->widths.len >= OFFICE_MAX_ROWS) {
            t->rows_left_out += copies - i;
            break;
        }
        u32 width = blank ? 0 : (u32)MIN(r->cells.len, (usize)OFFICE_MAX_COLS);
        if (!blank && r->cells.len > OFFICE_MAX_COLS)
            t->cols_left_out = MAX(t->cols_left_out, (u32)r->cells.len - OFFICE_MAX_COLS);
        array_push(&t->widths, width);
        if (!blank) array_append(&t->cells, r->cells.items, width);
        t->cols = MAX(t->cols, width);
    }
    t->empty_rows = 0;
}

static void odf_rows(Odf *d, Xml *x, OdfTable *t) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "table-header-rows") || office_is(x, "table-rows") ||
            office_is(x, "table-row-group")) {
            odf_rows(d, x, t);
            continue;
        }
        if (!office_is(x, "table-row")) continue;
        u32 repeat = MAX(office_u32(office_attr(x, d->a, "table:number-rows-repeated")), 1u);
        OdfRow row = {0};
        u32 tr = x->depth;
        while (office_next_child(x, tr)) {
            if (!office_is(x, "table-cell") && !office_is(x, "covered-table-cell")) continue;
            u32 n = MAX(office_u32(office_attr(x, d->a, "table:number-columns-repeated")), 1u);
            Str value = odf_value(d, x);
            OfficeOut cell = {0};
            odf_blocks(d, x, &cell, 0, S(""));
            row_add(&row, value.len ? value : office_joined(d->a, &cell, "\n"), n);
            office_out_free(&cell);
        }
        table_row(t, &row, repeat);
        array_free(&row.cells);
    }
}

static bool hidden_table(const Odf *d, Str style) {
    for (usize i = 0; style.len && i < d->hidden_tables.len; i++)
        if (str_eq(d->hidden_tables.items[i], style)) return true;
    return false;
}

static void odf_table(Odf *d, Xml *x, OfficeOut *o) {
    if (d->kind == OFFICE_ODS)
        office_block(
            o,
            str_fmt(d->a, "## Sheet: %.*s%s", STR_ARG(office_attr(x, d->a, "table:name")),
                    hidden_table(d, office_attr(x, d->a, "table:style-name")) ? " (hidden)" : ""),
            false);
    OdfTable t = {0};
    odf_rows(d, x, &t);
    u32 rows = (u32)t.widths.len;
    if (rows && t.cols) {
        Str *cells = arena_alloc_n(d->a, Str, (usize)rows * t.cols);
        usize at = 0;
        for (u32 r = 0; r < rows; r++)
            for (u32 c = 0; c < t.cols; c++)
                cells[(usize)r * t.cols + c] = c < t.widths.items[r] ? t.cells.items[at++] : S("");
        office_table(o, cells, rows, t.cols);
    } else if (d->kind == OFFICE_ODS) {
        office_block(o, S("(empty)"), false);
    }
    if (t.rows_left_out)
        office_note(o, "[%u more rows of this table are left out.]", t.rows_left_out);
    if (t.cols_left_out)
        office_note(o, "[%u more columns of this table are left out.]", t.cols_left_out);
    array_free(&t.cells);
    array_free(&t.widths);
}

// The frames of a presentation's page: the title apart, notes apart.
static void odf_slide(Odf *d, Xml *x, OfficeOut *o) {
    Str title = S("");
    OfficeOut body = {0}, notes = {0};
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        Str class = office_attr(x, d->a, "presentation:class");
        if (office_is(x, "notes")) {
            u32 n = x->depth;
            while (office_next_child(x, n))
                if (str_eq(office_attr(x, d->a, "presentation:class"), S("notes")))
                    odf_blocks(d, x, &notes, 0, S(""));
        } else if (str_eq(class, S("title")) && !title.len) {
            OfficeOut t = {0};
            odf_blocks(d, x, &t, 0, S(""));
            title = office_joined(d->a, &t, " ");
            office_out_free(&t);
        } else if (str_eq(class, S("page-number")) || str_eq(class, S("footer")) ||
                   str_eq(class, S("date-time")) || str_eq(class, S("header"))) {
            continue;
        } else {
            odf_blocks(d, x, &body, 0, S(""));
        }
    }
    d->slide++;
    Str head = title.len ? str_fmt(d->a, "Slide %u: %.*s", d->slide, STR_ARG(title))
                         : str_fmt(d->a, "Slide %u", d->slide);
    office_block(o, office_heading(d->a, 2, head), false);
    if (body.text.len) office_block(o, office_out_str(d->a, &body), false);
    if (notes.text.len)
        office_block(o, str_fmt(d->a, "Notes:\n\n%.*s", STR_ARG(office_out_str(d->a, &notes))),
                     false);
    office_out_free(&body);
    office_out_free(&notes);
}

// One element of a body, a section, a cell, a frame or a note, read to its end.
static void odf_block(Odf *d, Xml *x, OfficeOut *o, u32 level, Str list_style) {
    if (office_is(x, "h")) {
        u32 outline = office_u32(office_attr(x, d->a, "text:outline-level"));
        odf_paragraph(d, x, o, MAX(outline, 1u), 0, 0, ITEM_NONE);
    } else if (office_is(x, "p")) {
        odf_paragraph(d, x, o, 0, 0, 0, ITEM_NONE);
    } else if (office_is(x, "list")) {
        odf_list(d, x, o, level, list_style);
    } else if (office_is(x, "table")) {
        odf_table(d, x, o);
    } else if (office_is(x, "page")) {
        odf_slide(d, x, o);
    } else if (office_is(x, "annotation")) {
        odf_comment(d, x);
    } else if (office_is(x, "tracked-changes") || office_is(x, "sequence-decls") ||
               office_is(x, "variable-decls") || office_is(x, "user-field-decls") ||
               office_is(x, "forms") || office_is(x, "table-of-content-source") ||
               office_is(x, "alphabetical-index-source") || office_is(x, "index-title") ||
               office_is(x, "table-column") || office_is(x, "table-columns") ||
               office_is(x, "named-expressions") || office_is(x, "database-ranges") ||
               office_is(x, "calculation-settings") || office_is(x, "image") ||
               office_is(x, "desc") || office_is(x, "title")) {
        // Deleted text, declarations, what an index is made from, pictures.
        xml_skip(x);
    } else {
        odf_blocks(d, x, o, level, list_style); // sections, frames, text boxes, indexes' bodies
    }
}

static void odf_blocks(Odf *d, Xml *x, OfficeOut *o, u32 level, Str list_style) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) odf_block(d, x, o, level, list_style);
}

bool office_odf(OfficePackage *p, OfficeKind kind, OfficeOut *o) {
    Odf d = {.p = p, .a = p->arena, .kind = kind};
    Str content, styles;
    if (!office_part(p, S("content.xml"), &content)) return false;
    if (zip_find(&p->zip, S("styles.xml")) && office_part(p, S("styles.xml"), &styles))
        odf_read_styles(&d, styles);
    odf_read_styles(&d, content);
    Xml x;
    xml_init(&x, content);
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;)
        if (ev == XML_OPEN && office_is(&x, "body")) odf_blocks(&d, &x, o, 0, S(""));
    bool ok = office_xml_ok(p, &x, S("content.xml"));
    for (usize i = 0; ok && i < d.notes.len; i++)
        office_block(o, str_fmt(d.a, "[^%zu]: %.*s", i + 1, STR_ARG(d.notes.items[i])), false);
    if (ok && d.comments.len) office_block(o, S("## Comments"), false);
    for (usize i = 0; ok && i < d.comments.len; i++)
        office_block(o, office_item(d.a, 0, 0, d.comments.items[i]), true);
    array_free(&d.list_styles);
    array_free(&d.hidden_tables);
    array_free(&d.notes);
    array_free(&d.comments);
    return ok;
}

// --- spreadsheets as cells ------------------------------------------------------------------

// As far as a spreadsheet goes: repetitions past these are rows and columns that do not exist.
#define ODS_MAX_ROWS 1048576u
#define ODS_MAX_COLS 16384u

// The rows of a table by their place, from *row: a repeated row that holds something adds its
// cells at each row it repeats to, a repeated cell at each column, until cells are too many.
typedef Array(OfficeCell) CellLine;

static void ods_rows(Odf *d, Xml *x, u32 *row, OfficeCells *cells, CellLine *line) {
    u32 depth = x->depth;
    while (office_next_child(x, depth)) {
        if (office_is(x, "table-header-rows") || office_is(x, "table-rows") ||
            office_is(x, "table-row-group")) {
            ods_rows(d, x, row, cells, line);
            continue; // mutate: ignore (a group is not a row: the next line skips it too)
        }
        if (!office_is(x, "table-row")) continue;
        u32 repeat = MAX(office_u32(office_attr(x, d->a, "table:number-rows-repeated")), 1u);
        u32 first = *row;
        *row = (u32)MIN((u64)first + repeat, (u64)ODS_MAX_ROWS);
        array_clear(line);
        u32 col = 0, tr = x->depth;
        while (office_next_child(x, tr)) {
            if (!office_is(x, "table-cell") && !office_is(x, "covered-table-cell")) continue;
            u32 n = MAX(office_u32(office_attr(x, d->a, "table:number-columns-repeated")), 1u);
            Str value = odf_value(d, x);
            OfficeOut cell = {0};
            odf_blocks(d, x, &cell, 0, S(""));
            Str text = value.len ? value : office_joined(d->a, &cell, "\n");
            office_out_free(&cell); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
            u32 end = (u32)MIN((u64)col + n, (u64)ODS_MAX_COLS);
            for (u32 c = col; str_trim(text).len && c < end && line->len <= cells->max; c++)
                array_push(line, ((OfficeCell){.col = c, .text = text}));
            col = end;
        }
        if (!line->len) continue;
        cells->max_row = MAX(cells->max_row, *row - 1);
        for (u32 r = first; r < *row && !cells->too_many; r++)
            for (usize i = 0; i < line->len && !cells->too_many; i++)
                office_add_cell(cells, r, line->items[i].col, line->items[i].text);
    }
}

bool office_ods_book(OfficePackage *p, usize max_cells, OfficeSheets *book) {
    Odf d = {.p = p, .a = p->arena, .kind = OFFICE_ODS};
    Str content, styles;
    if (!office_part(p, S("content.xml"), &content)) return false;
    if (zip_find(&p->zip, S("styles.xml")) && office_part(p, S("styles.xml"), &styles))
        odf_read_styles(&d, styles);
    odf_read_styles(&d, content);
    CellLine line = {0};
    Xml x;
    xml_init(&x, content);
    x.keep_space = true;
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN || !office_is(&x, "table")) continue;
        Str name = office_attr(&x, d.a, "table:name");
        bool hidden = hidden_table(&d, office_attr(&x, d.a, "table:style-name"));
        OfficeCells cells = {.max = max_cells};
        u32 row = 0;
        ods_rows(&d, &x, &row, &cells, &line);
        office_sheets_add(book, name, hidden, S(""), &cells);
        array_free(&cells.items); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    bool ok = office_xml_ok(p, &x, S("content.xml"));
    array_free(&line);            // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&d.list_styles);   // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&d.hidden_tables); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&d.notes);         // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&d.comments);      // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return ok;
}
