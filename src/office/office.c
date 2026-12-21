#include "office/office.h"
#include "office/html_text.h"
#include "office/office_parts.h"

#include "base/utf8.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define MIMETYPE_MAX 256 // bytes of an OpenDocument or EPUB file's "mimetype" entry
#define NESTED_MIN KB(1) // room a document inside an archive needs to be worth reading

// --- the Markdown being written -------------------------------------------------------------

void office_put(OfficeOut *o, Str s) {
    if (o->cut) return;
    if (o->max && s.len > o->max - o->text.len) {
        // Cut on a character's first byte, so what is kept stays valid UTF-8.
        usize keep = o->max - o->text.len;
        while (keep && !utf8_is_boundary((u8)s.ptr[keep])) keep--;
        s.len = keep;
        o->cut = true;
    }
    array_append(&o->text, (const u8 *)s.ptr, s.len);
}

void office_block(OfficeOut *o, Str block, bool list_item) {
    // A list item keeps its indentation; only what ends it is trimmed.
    while (block.len && strchr(" \t\r\n", block.ptr[block.len - 1])) block.len--;
    if (!list_item) block = str_trim(block);
    if (!block.len) return;
    if (o->text.len) office_put(o, list_item && o->list_item ? S("\n") : S("\n\n"));
    office_put(o, block);
    o->list_item = list_item;
}

void office_note(OfficeOut *o, const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    usize len = (usize)MAX(n, 0);
    office_block(o, (Str){buf, MIN(len, sizeof buf - 1)}, false);
}

// A cell's text on one line, with what would end the cell escaped.
static void put_cell(OfficeOut *o, Str cell) {
    cell = str_trim(cell);
    usize from = 0;
    for (usize i = 0; i <= cell.len; i++) {
        bool end = i == cell.len;
        char c = end ? 0 : cell.ptr[i];
        if (!end && c != '|' && c != '\n' && c != '\r') continue;
        office_put(o, str_sub(cell, from, i));
        from = i + 1;
        if (c == '|') office_put(o, S("\\|"));
        if (c == '\n') office_put(o, S("<br>"));
    }
}

void office_table(OfficeOut *o, const Str *cells, u32 rows, u32 cols) {
    if (!rows || !cols) return;
    if (o->text.len) office_put(o, S("\n\n"));
    for (u32 r = 0; r < rows; r++) {
        if (r) office_put(o, S("\n"));
        office_put(o, S("|"));
        for (u32 c = 0; c < cols; c++) {
            office_put(o, S(" "));
            put_cell(o, cells[(usize)r * cols + c]);
            office_put(o, S(" |"));
        }
        if (r) continue;
        office_put(o, S("\n|"));
        for (u32 c = 0; c < cols; c++) office_put(o, S(" --- |"));
    }
    o->list_item = false;
}

void office_add_cell(OfficeCells *c, u32 row, u32 col, Str text) {
    if (!str_trim(text).len) return;
    c->any = true;
    c->max_row = MAX(c->max_row, row);
    if (c->items.len >= c->max) {
        c->too_many = true;
        return;
    }
    array_push(&c->items, ((OfficeCell){row, col, text}));
}

Str office_out_str(Arena *arena, const OfficeOut *o) {
    return str_dup(arena, (Str){(const char *)o->text.items, o->text.len});
}

void office_out_free(OfficeOut *o) {
    array_free(&o->text);
}

Str office_joined(Arena *arena, const OfficeOut *o, const char *between) {
    Str t = str_trim((Str){(const char *)o->text.items, o->text.len});
    usize n = strlen(between);
    char *out = arena_push(arena, t.len * (n + 1) + 1, 1);
    usize len = 0;
    for (usize i = 0; i < t.len; i++) {
        if (t.ptr[i] != '\n') {
            out[len++] = t.ptr[i];
            continue;
        }
        while (i + 1 < t.len && t.ptr[i + 1] == '\n') i++;
        memcpy(out + len, between, n);
        len += n;
    }
    return (Str){out, len};
}

u32 office_u32(Str s) {
    u32 v = 0;
    for (usize i = 0; i < s.len && s.ptr[i] >= '0' && s.ptr[i] <= '9' && v < 100000000; i++)
        v = v * 10 + (u32)(s.ptr[i] - '0');
    return v;
}

void office_buf_put(ByteBuf *b, Str s) {
    array_append(b, (const u8 *)s.ptr, s.len);
}

static Str one_line(Arena *arena, Str text) {
    char *s = arena_push(arena, text.len + 1, 1);
    for (usize i = 0; i < text.len; i++)
        s[i] =
            text.ptr[i] == '\n' || text.ptr[i] == '\r' || text.ptr[i] == '\t' ? ' ' : text.ptr[i];
    return str_trim((Str){s, text.len});
}

Str office_heading(Arena *arena, u32 level, Str text) {
    level = CLAMP(level, 1u, 6u);
    return str_fmt(arena, "%.*s %.*s", (int)level, "######", STR_ARG(one_line(arena, text)));
}

Str office_item(Arena *arena, u32 level, u32 number, Str text) {
    level = MIN(level, 8u);
    Str marker = number ? str_fmt(arena, "%u. ", number) : S("- ");
    return str_fmt(arena, "%.*s%.*s%.*s", (int)level * 2, "                ", STR_ARG(marker),
                   STR_ARG(str_trim(text)));
}

Str office_link(Arena *arena, Str text, Str url) {
    if (!url.len || !str_trim(text).len) return text;
    return str_fmt(arena, "[%.*s](%.*s)", STR_ARG(text), STR_ARG(url));
}

// --- XML by local names -----------------------------------------------------------------------

Str office_local(Str name) {
    for (usize i = name.len; i-- > 0;)
        if (name.ptr[i] == ':') return str_sub(name, i + 1, name.len);
    return name;
}

bool office_is(const Xml *x, const char *local) {
    return str_eq(office_local(x->name), str_from_cstr(local));
}

Str office_attr(const Xml *x, Arena *arena, const char *name) {
    Str value;
    return xml_attr(x, arena, name, &value) ? value : S("");
}

Str office_xml_text(const Xml *x, Arena *arena) {
    return x->cdata ? str_dup(arena, x->text) : xml_decode(arena, x->text);
}

Str office_inner_text(Xml *x, Arena *arena) {
    ByteBuf buf = {0};
    u32 depth = x->depth;
    for (XmlEvent ev; (ev = xml_next(x)) != XML_END && ev != XML_ERROR;) {
        if (ev == XML_CLOSE && x->depth < depth) break;
        if (ev != XML_TEXT) continue;
        Str t = office_xml_text(x, arena);
        array_append(&buf, (const u8 *)t.ptr, t.len);
    }
    Str text = str_dup(arena, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return text;
}

bool office_next_child(Xml *x, u32 depth) {
    for (;;) {
        XmlEvent ev = xml_next(x);
        if (ev == XML_END || ev == XML_ERROR) return false;
        if (ev == XML_CLOSE && x->depth < depth) return false;
        if (ev == XML_OPEN && x->depth == depth + 1) return true;
    }
}

// --- packages -------------------------------------------------------------------------------

bool office_part(OfficePackage *p, Str name, Str *bytes) {
    const ZipEntry *e = zip_find(&p->zip, name);
    Str why;
    if (!e) {
        p->error = str_fmt(p->arena, "its part %.*s is missing", STR_ARG(name));
        return false;
    }
    if (!zip_read(&p->zip, e, p->arena, OFFICE_PART_MAX, bytes, &why)) {
        p->error =
            str_fmt(p->arena, "its part %.*s cannot be read: %.*s", STR_ARG(name), STR_ARG(why));
        return false;
    }
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool office_xml_ok(OfficePackage *p, const Xml *x, Str part) {
    if (!x->error) return true;
    p->error =
        str_fmt(p->arena, "its part %.*s is not well-formed XML: %s", STR_ARG(part), x->error);
    return false;
}

Str office_resolve(Arena *arena, Str from_part, Str target) {
    // The folder of the part that names the target, unless the target starts from the root.
    usize dir = from_part.len;
    while (dir && from_part.ptr[dir - 1] != '/') dir--;
    bool rooted = target.len && target.ptr[0] == '/';
    usize cap = dir + target.len + 1;
    char *out = arena_push(arena, cap, 1);
    usize len = 0;
    if (!rooted) {
        memcpy(out, from_part.ptr, dir);
        len = dir;
    }
    // Segment by segment: "." stays, ".." goes up, "%20" is a space.
    for (usize i = rooted; i <= target.len;) {
        usize end = i;
        while (end < target.len && target.ptr[end] != '/') end++;
        Str seg = str_sub(target, i, end);
        if (str_eq(seg, S(".."))) {
            if (len) len--;
            while (len && out[len - 1] != '/') len--;
        } else if (seg.len && !str_eq(seg, S("."))) {
            for (usize k = 0; k < seg.len; k++) {
                bool escape = seg.ptr[k] == '%' && k + 2 < seg.len &&
                              hex_digit(seg.ptr[k + 1]) >= 0 && hex_digit(seg.ptr[k + 2]) >= 0;
                if (escape) {
                    out[len++] = (char)(hex_digit(seg.ptr[k + 1]) * 16 + hex_digit(seg.ptr[k + 2]));
                    k += 2;
                } else {
                    out[len++] = seg.ptr[k];
                }
            }
            if (end < target.len) out[len++] = '/';
        }
        i = end + 1;
    }
    return (Str){out, len};
}

OfficeRels office_rels(OfficePackage *p, Str part) {
    OfficeRels rels = {0};
    usize slash = part.len;
    while (slash && part.ptr[slash - 1] != '/') slash--;
    Str name = str_fmt(p->arena, "%.*s_rels/%.*s.rels", (int)slash, part.ptr,
                       STR_ARG(str_sub(part, slash, part.len)));
    const ZipEntry *e = zip_find(&p->zip, name);
    Str xml, why;
    if (!e || !zip_read(&p->zip, e, p->arena, OFFICE_PART_MAX, &xml, &why)) return rels;
    Array(OfficeRel) list = {0};
    Xml x;
    xml_init(&x, xml);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN || !office_is(&x, "Relationship")) continue;
        OfficeRel r = {
            .id = office_attr(&x, p->arena, "Id"),
            .type = office_attr(&x, p->arena, "Type"),
            .target = office_attr(&x, p->arena, "Target"),
            .external = str_eq(office_attr(&x, p->arena, "TargetMode"), S("External")),
        };
        if (!r.external) r.target = office_resolve(p->arena, part, r.target);
        array_push(&list, r);
    }
    if (list.len) {
        rels.items = arena_alloc_n(p->arena, OfficeRel, list.len);
        memcpy(rels.items, list.items, list.len * sizeof *list.items);
        rels.count = (u32)list.len;
    }
    array_free(&list);
    return rels;
}

const OfficeRel *office_rel(const OfficeRels *r, Str id) {
    for (u32 i = 0; i < r->count; i++)
        if (id.len && str_eq(r->items[i].id, id)) return &r->items[i];
    return NULL;
}

const OfficeRel *office_rel_of_type(const OfficeRels *r, const char *suffix) {
    usize n = strlen(suffix);
    for (u32 i = 0; i < r->count; i++) {
        Str t = r->items[i].type;
        if (t.len > n && t.ptr[t.len - n - 1] == '/' && !memcmp(t.ptr + t.len - n, suffix, n))
            return &r->items[i];
    }
    return NULL;
}

// --- what a file is -------------------------------------------------------------------------

static bool contains(Str s, const char *what) {
    return str_find(s, str_from_cstr(what)) != STR_NPOS;
}

static OfficeKind odf_kind(Str mime) {
    mime = str_trim(mime);
    if (str_starts_with(mime, S("application/vnd.oasis.opendocument.text"))) return OFFICE_ODT;
    if (str_starts_with(mime, S("application/vnd.oasis.opendocument.spreadsheet")))
        return OFFICE_ODS;
    if (str_starts_with(mime, S("application/vnd.oasis.opendocument.presentation")))
        return OFFICE_ODP;
    if (str_eq(mime, S("application/epub+zip"))) return OFFICE_EPUB;
    return OFFICE_NONE;
}

// The kind of an Office Open XML package, from the content type of the part its package
// relationship names as the office document; that part's name goes in *main.
static OfficeKind ooxml_kind(OfficePackage *p, Str *main) {
    OfficeRels root = office_rels(p, S(""));
    const OfficeRel *doc = office_rel_of_type(&root, "officeDocument");
    Str types;
    if (!doc || doc->external || !office_part(p, S("[Content_Types].xml"), &types))
        return OFFICE_NONE;
    *main = doc->target;
    Xml x;
    xml_init(&x, types);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN || !office_is(&x, "Override")) continue;
        Str name = office_attr(&x, p->arena, "PartName");
        if (str_starts_with(name, S("/"))) name = str_sub(name, 1, name.len);
        if (!str_eq(name, *main)) continue;
        Str type = office_attr(&x, p->arena, "ContentType");
        if (contains(type, "wordprocessingml.") || contains(type, "ms-word.")) return OFFICE_WORD;
        if (contains(type, "spreadsheetml.") || contains(type, "ms-excel.")) return OFFICE_EXCEL;
        if (contains(type, "presentationml.") || contains(type, "ms-powerpoint."))
            return OFFICE_POWERPOINT;
    }
    return OFFICE_NONE;
}

// An OpenDocument file says what it is in its first entry, "mimetype"; one written without
// it, in its manifest's entry for "/".
static OfficeKind manifest_kind(OfficePackage *p) {
    const ZipEntry *e = zip_find(&p->zip, S("mimetype"));
    Str mime, why;
    if (e && zip_read(&p->zip, e, p->arena, MIMETYPE_MAX, &mime, &why)) return odf_kind(mime);
    Str manifest;
    if (!zip_find(&p->zip, S("META-INF/manifest.xml")) ||
        !office_part(p, S("META-INF/manifest.xml"), &manifest))
        return OFFICE_NONE;
    Xml x;
    xml_init(&x, manifest);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;)
        if (ev == XML_OPEN && office_is(&x, "file-entry") &&
            str_eq(office_attr(&x, p->arena, "manifest:full-path"), S("/")))
            return odf_kind(office_attr(&x, p->arena, "manifest:media-type"));
    return OFFICE_NONE;
}

OfficeKind office_package_kind(OfficePackage *p, Str *main) {
    OfficeKind kind =
        zip_find(&p->zip, S("[Content_Types].xml")) ? ooxml_kind(p, main) : manifest_kind(p);
    return kind ? kind : OFFICE_ZIP;
}

OfficeKind office_kind(Str bytes) {
    if (str_starts_with(bytes, S("{\\rtf"))) return OFFICE_RTF;
    OfficeKind cfb = office_cfb_kind(bytes);
    if (cfb) return cfb;
    if (!zip_is(bytes)) return OFFICE_NONE;
    ArenaMark scratch = scratch_begin(NULL);
    OfficePackage p = {.arena = scratch.arena};
    Str main;
    // An archive that does not open is still one: office_text says what is wrong with it.
    OfficeKind kind =
        zip_open(&p.zip, p.arena, bytes, &p.error) ? office_package_kind(&p, &main) : OFFICE_ZIP;
    scratch_end(scratch);
    return kind;
}

const char *office_kind_name(OfficeKind kind) {
    switch (kind) {
    case OFFICE_NONE:
        break;
    case OFFICE_WORD:
        return "Word document";
    case OFFICE_EXCEL:
        return "Excel workbook";
    case OFFICE_POWERPOINT:
        return "PowerPoint presentation";
    case OFFICE_ODT:
        return "OpenDocument text";
    case OFFICE_ODS:
        return "OpenDocument spreadsheet";
    case OFFICE_ODP:
        return "OpenDocument presentation";
    case OFFICE_EPUB:
        return "EPUB book";
    case OFFICE_ZIP:
        return "ZIP archive";
    case OFFICE_WORD97:
        return "Word 97-2003 document";
    case OFFICE_EXCEL97:
        return "Excel 97-2003 workbook";
    case OFFICE_POWERPOINT97:
        return "PowerPoint 97-2003 presentation";
    case OFFICE_RTF:
        return "RTF document";
    case OFFICE_PROTECTED:
        return "Office document protected by a password";
    }
    return "file";
}

// --- EPUB -----------------------------------------------------------------------------------

static bool epub(OfficePackage *p, OfficeOut *o) {
    Str container, opf;
    if (!office_part(p, S("META-INF/container.xml"), &container)) return false;
    Str opf_name = S("");
    Xml x;
    xml_init(&x, container);
    for (XmlEvent ev; !opf_name.len && (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;)
        if (ev == XML_OPEN && office_is(&x, "rootfile"))
            opf_name = office_resolve(p->arena, S(""), office_attr(&x, p->arena, "full-path"));
    if (!office_part(p, opf_name, &opf)) return false;
    // The manifest names the files, the spine says their order.
    Array(Str) ids = {0}, hrefs = {0}, spine = {0};
    Str title = S("");
    xml_init(&x, opf);
    for (XmlEvent ev; (ev = xml_next(&x)) != XML_END && ev != XML_ERROR;) {
        if (ev != XML_OPEN) continue;
        if (office_is(&x, "title") && !title.len) {
            title = office_inner_text(&x, p->arena);
        } else if (office_is(&x, "item")) {
            array_push(&ids, office_attr(&x, p->arena, "id"));
            array_push(&hrefs,
                       office_resolve(p->arena, opf_name, office_attr(&x, p->arena, "href")));
        } else if (office_is(&x, "itemref")) {
            array_push(&spine, office_attr(&x, p->arena, "idref"));
        }
    }
    if (title.len) office_block(o, office_heading(p->arena, 1, title), false);
    for (usize i = 0; i < spine.len && !o->cut; i++) {
        for (usize k = 0; k < ids.len; k++) {
            Str html;
            if (!str_eq(ids.items[k], spine.items[i])) continue;
            // A chapter that cannot be read is left out, and said so; the others still go.
            if (!office_part(p, hrefs.items[k], &html))
                office_note(o, "[%.*s is left out: %.*s]", STR_ARG(hrefs.items[k]),
                            STR_ARG(p->error));
            else
                office_block(o, html_to_text(p->arena, html, NULL), false);
            break;
        }
    }
    array_free(&ids);
    array_free(&hrefs);
    array_free(&spine);
    return true;
}

// --- any other archive ----------------------------------------------------------------------

static bool convert(Arena *arena, Str bytes, OfficeKind kind, OfficeOut *o, bool nested,
                    Str *error);

Str office_fence(Arena *arena, Str text) {
    usize run = 0, longest = 0;
    for (usize i = 0; i < text.len; i++) {
        run = text.ptr[i] == '`' ? run + 1 : 0;
        longest = MAX(longest, run);
    }
    usize n = MAX(longest + 1, 3u);
    char *f = arena_push(arena, n, 1);
    memset(f, '`', n);
    return (Str){f, n};
}

static void archive_entry(OfficePackage *p, const ZipEntry *e, OfficeOut *o, bool nested) {
    Arena *a = p->arena;
    Str name = utf8_sanitize(a, e->name), bytes, why;
    if (zip_entry_is_dir(e) || zip_entry_encrypted(e) || !e->size) return;
    if (!zip_read(&p->zip, e, a, OFFICE_PART_MAX, &bytes, &why)) {
        office_block(o, str_fmt(a, "## %.*s\n\n(not read: %.*s)", STR_ARG(name), STR_ARG(why)),
                     false);
        return;
    }
    OfficeKind kind = office_kind(bytes);
    if (kind != OFFICE_NONE && !(nested && kind == OFFICE_ZIP)) {
        if (kind == OFFICE_ZIP) return; // an archive inside an archive is only listed
        office_block(o, str_fmt(a, "## %.*s (%s)", STR_ARG(name), office_kind_name(kind)), false);
        usize room = o->max ? o->max - o->text.len : 0;
        if (o->max && room < NESTED_MIN) {
            o->cut = true;
            return;
        }
        OfficeOut inner = {.max = room};
        if (convert(a, bytes, kind, &inner, true, &why))
            office_block(o, office_out_str(a, &inner), false);
        else
            office_block(o, str_fmt(a, "(not read: %.*s)", STR_ARG(why)), false);
        office_out_free(&inner);
        return;
    }
    if (!utf8_valid(bytes) || memchr(bytes.ptr, 0, bytes.len)) return; // listed only
    Str fence = office_fence(a, bytes);
    office_block(o,
                 str_fmt(a, "## %.*s\n\n%.*s\n%.*s%s%.*s", STR_ARG(name), STR_ARG(fence),
                         STR_ARG(bytes), bytes.ptr[bytes.len - 1] == '\n' ? "" : "\n",
                         STR_ARG(fence)),
                 false);
}

static void archive(OfficePackage *p, OfficeOut *o, bool nested) {
    Arena *a = p->arena;
    u32 files = 0;
    for (u32 i = 0; i < p->zip.count; i++) files += !zip_entry_is_dir(&p->zip.entries[i]);
    office_block(o,
                 str_fmt(a, "A ZIP archive of %u file%s and %u folder%s.", files,
                         files == 1 ? "" : "s", p->zip.count - files,
                         p->zip.count - files == 1 ? "" : "s"),
                 false);
    u32 rows = MIN(p->zip.count, (u32)OFFICE_MAX_ROWS);
    if (rows) {
        Str *cells = arena_alloc_n(a, Str, ((usize)rows + 1) * 3);
        cells[0] = S("Path"), cells[1] = S("Size"), cells[2] = S("Date");
        for (u32 i = 0; i < rows; i++) {
            const ZipEntry *e = &p->zip.entries[i];
            Str *row = cells + (i + 1) * 3;
            row[0] = utf8_sanitize(a, e->name);
            if (zip_entry_encrypted(e)) row[0] = str_fmt(a, "%.*s (encrypted)", STR_ARG(row[0]));
            row[1] = zip_entry_is_dir(e) ? S("") : str_fmt(a, "%llu", (unsigned long long)e->size);
            row[2] = zip_entry_time(a, e);
        }
        office_table(o, cells, rows + 1, 3);
    }
    if (rows < p->zip.count)
        office_note(o, "[The listing stops at %u entries of %u.]", rows, p->zip.count);
    for (u32 i = 0; i < p->zip.count && !o->cut; i++) {
        if (o->max && o->text.len >= o->max) {
            o->cut = true;
            break;
        }
        ArenaMark mark = arena_mark(a);
        OfficeOut entry = {.max = o->max ? o->max - o->text.len : 0};
        archive_entry(p, &p->zip.entries[i], &entry, nested);
        if (entry.text.len)
            office_block(o, (Str){(const char *)entry.text.items, entry.text.len}, false);
        o->cut |= entry.cut;
        office_out_free(&entry);
        arena_reset_to(mark);
    }
}

// --- the whole -------------------------------------------------------------------------------

static bool convert(Arena *arena, Str bytes, OfficeKind kind, OfficeOut *o, bool nested,
                    Str *error) {
    switch (kind) {
    case OFFICE_NONE:
        *error = S("it is not a document Wye reads");
        return false;
    case OFFICE_PROTECTED:
        *error = S("it is protected by a password");
        return false;
    case OFFICE_RTF:
        return office_rtf(arena, bytes, o, error);
    case OFFICE_WORD97:
    case OFFICE_EXCEL97:
    case OFFICE_POWERPOINT97:
        return office_legacy(arena, bytes, kind, o, error);
    default:
        break;
    }
    ArenaMark scratch = scratch_begin(arena);
    OfficePackage p = {.arena = scratch.arena};
    Str main = S("");
    bool ok = zip_open(&p.zip, p.arena, bytes, &p.error);
    if (!ok) {
        *error = str_fmt(arena, "the archive is malformed: %.*s", STR_ARG(p.error));
        scratch_end(scratch);
        return false;
    }
    OfficeKind found = office_package_kind(&p, &main);
    switch (found) {
    case OFFICE_WORD:
        ok = office_word(&p, main, o);
        break;
    case OFFICE_EXCEL:
        ok = office_excel(&p, main, o);
        break;
    case OFFICE_POWERPOINT:
        ok = office_powerpoint(&p, main, o);
        break;
    case OFFICE_ODT:
    case OFFICE_ODS:
    case OFFICE_ODP:
        ok = office_odf(&p, found, o);
        break;
    case OFFICE_EPUB:
        ok = epub(&p, o);
        break;
    default:
        archive(&p, o, nested);
        break;
    }
    if (!ok) *error = str_dup(arena, p.error);
    scratch_end(scratch);
    return ok;
}

bool office_text(Arena *arena, Str bytes, Str *text, Str *error) {
    *text = S("");
    if (bytes.len > OFFICE_FILE_MAX) {
        *error = str_fmt(arena, "it is larger than %u MB", (u32)(OFFICE_FILE_MAX >> 20));
        return false;
    }
    OfficeOut o = {.max = OFFICE_TEXT_MAX};
    bool ok = convert(arena, bytes, office_kind(bytes), &o, false, error);
    if (ok && o.cut) {
        // Past the bound, so that it is always there.
        o.cut = false;
        o.max = 0;
        office_note(&o, "[The text stops here: the rest is left out, past %u KB.]",
                    (u32)(OFFICE_TEXT_MAX / 1024));
    }
    if (ok) *text = office_out_str(arena, &o);
    office_out_free(&o);
    return ok;
}
