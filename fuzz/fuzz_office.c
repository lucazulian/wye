// Documents made into text, on arbitrary bytes: office_kind and office_text never crash, and
// text that comes out is valid UTF-8 within OFFICE_TEXT_MAX and the last note. The same bytes
// read as a spreadsheet's cells (office_book) and as CSV (office_csv) keep within max_cells
// and give cells that are not blank. The first byte
// chooses where the rest goes: as the file itself, as the XML of a Word, Excel, PowerPoint or
// OpenDocument file's main part, as an RTF document's body, as the entries of a ZIP archive,
// or as changes to a compound file holding a Word, Excel or PowerPoint 97-2003 stream.
#include "cfb_writer.h"
#include "zip_writer.h"

#include "office/office.h"
#include "office/sheet.h"
#include "base/utf8.h"

#include <stdio.h>

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

static void check_book(bool ok, const OfficeBook *book, Str error) {
    if (!ok) {
        ASSERT(error.len);
        return;
    }
    for (u32 s = 0; s < book->count; s++) {
        const OfficeSheet *sheet = &book->sheets[s];
        ASSERT(sheet->count <= 64);
        for (usize i = 0; i < sheet->count; i++) {
            ASSERT(str_trim(sheet->cells[i].text).len);
            ASSERT(sheet->cells[i].row <= sheet->max_row);
        }
    }
}

static void check(Arena *a, Str bytes) {
    OfficeKind kind = office_kind(bytes);
    (void)office_kind_name(kind);
    Str text, error;
    if (office_text(a, bytes, &text, &error)) {
        ASSERT(kind != OFFICE_NONE);
        ASSERT(utf8_valid(text) && text.len <= OFFICE_TEXT_MAX + 128);
    } else {
        ASSERT(error.len);
    }
    OfficeBook book;
    check_book(office_book(a, bytes, 64, &book, &error), &book, error);
    check_book(office_csv(a, bytes, 64, &book, &error), &book, error);
}

static const char *const k_main[][3] = {
    {"word/document.xml",
     "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml", "word"},
    {"xl/workbook.xml",
     "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml", "xl"},
    {"ppt/presentation.xml",
     "application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml", "ppt"},
};

// An Office Open XML package whose main part, and the parts it names, are the input.
static void ooxml(Arena *a, u32 which, Str xml) {
    const char *const *m = k_main[which % 3];
    ZipWriter w = {0};
    zw_add(&w, "[Content_Types].xml",
           str_fmt(a, "<Types><Override PartName=\"/%s\" ContentType=\"%s\"/></Types>", m[0], m[1]),
           false);
    zw_add(&w, "_rels/.rels",
           str_fmt(a,
                   "<Relationships><Relationship Id=\"r\" Type=\"x/officeDocument\" "
                   "Target=\"%s\"/></Relationships>",
                   m[0]),
           false);
    Str rels = S("<Relationships>"
                 "<Relationship Id=\"rId1\" Type=\"x/worksheet\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId2\" Type=\"x/slide\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId3\" Type=\"x/styles\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId4\" Type=\"x/sharedStrings\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId5\" Type=\"x/numbering\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId6\" Type=\"x/footnotes\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId7\" Type=\"x/comments\" Target=\"part.xml\"/>"
                 "<Relationship Id=\"rId8\" Type=\"x/hyperlink\" Target=\"http://x\" "
                 "TargetMode=\"External\"/></Relationships>");
    zw_add(&w, str_cstr(a, str_fmt(a, "%s/_rels/%s.rels", m[2], m[0] + strlen(m[2]) + 1)), rels,
           false);
    zw_add(&w, m[0], xml, true);
    zw_add(&w, str_cstr(a, str_fmt(a, "%s/part.xml", m[2])), xml, true);
    zw_add(&w, str_cstr(a, str_fmt(a, "%s/_rels/part.xml.rels", m[2])), rels, false);
    check(a, zw_finish(&w));
    zw_free(&w);
}

static void odf(Arena *a, u32 which, Str xml) {
    const char *mimes[] = {
        "application/vnd.oasis.opendocument.text", "application/vnd.oasis.opendocument.spreadsheet",
        "application/vnd.oasis.opendocument.presentation", "application/epub+zip"};
    ZipWriter w = {0};
    zw_add(&w, "mimetype", str_from_cstr(mimes[which % 4]), false);
    zw_add(&w, "content.xml", xml, true);
    zw_add(&w, "styles.xml", xml, true);
    zw_add(&w, "META-INF/container.xml",
           S("<container><rootfile full-path=\"content.xml\"/></container>"), false);
    check(a, zw_finish(&w));
    zw_free(&w);
}

// Entries cut from the input at its zero bytes: text, bytes, and documents inside.
static void archive(Arena *a, Str in) {
    ZipWriter w = {0};
    u32 n = 0;
    for (usize start = 0, i = 0; i <= in.len && n < 16; i++) {
        if (i < in.len && in.ptr[i]) continue;
        char name[16];
        snprintf(name, sizeof name, "e%u%s", n, n % 3 ? ".txt" : "");
        zw_add(&w, name, str_sub(in, start, i), n % 2);
        start = i + 1;
        n++;
    }
    check(a, zw_finish(&w));
    zw_free(&w);
}

// A compound file of Word, Excel or PowerPoint streams made of the input, then changed by it.
static void compound(Arena *a, u32 which, Str in) {
    CfbWriter c = {0};
    usize half = in.len / 2;
    Str one = str_sub(in, 0, half), two = str_sub(in, half, in.len);
    if (which % 3 == 0) {
        cfbw_add(&c, "WordDocument", one);
        cfbw_add(&c, "1Table", two);
        cfbw_add(&c, "0Table", two);
    } else if (which % 3 == 1) {
        cfbw_add(&c, "Workbook", in);
    } else {
        cfbw_add(&c, "PowerPoint Document", one);
        cfbw_add(&c, "Current User", two);
    }
    Str file = cfbw_finish(&c);
    check(a, file);
    // The same with bytes of its header and directory changed.
    for (usize i = 0; i + 1 < MIN(in.len, 16); i += 2)
        c.out.items[((u8)in.ptr[i] * 5u + i) % MIN(c.out.len, 2048)] ^= (u8)in.ptr[i + 1];
    check(a, file);
    cfbw_free(&c);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (!size) return 0;
    Arena *a = arena_new(0);
    Str in = str_dup(a, (Str){(const char *)data + 1, size - 1});
    u32 mode = data[0] % 6, which = data[0] / 6;
    if (mode == 0)
        check(a, in);
    else if (mode == 1)
        ooxml(a, which, in);
    else if (mode == 2)
        odf(a, which, in);
    else if (mode == 3)
        check(a, str_fmt(a, "{\\rtf1\\ansi %.*s}", STR_ARG(in)));
    else if (mode == 4)
        archive(a, in);
    else
        compound(a, which, in);
    arena_free(a);
    return 0;
}
