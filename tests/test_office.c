#include "test.h"
#include "cfb_writer.h"
#include "zip_writer.h"

#include "office/office.h"
#include "office/office_parts.h"
#include "office/sheet.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define W_NS                                                                                       \
    "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "                    \
    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "             \
    "xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\""
#define REL_NS "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"

static const char k_root_rels[] =
    "<?xml version=\"1.0\"?><Relationships "
    "xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"" REL_NS "officeDocument\" Target=\"%s\"/>"
    "</Relationships>";

static const char k_types[] =
    "<?xml version=\"1.0\"?><Types "
    "xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
    "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
    "<Override PartName=\"/%s\" ContentType=\"%s\"/></Types>";

// An Office Open XML package: its main part, the part's content type, then pairs of name and
// content for the other parts. NULL ends the list.
static Str ooxml(Arena *a, ZipWriter *w, const char *main, const char *type, ...) {
    *w = (ZipWriter){0};
    zw_add(w, "[Content_Types].xml", str_fmt(a, k_types, main, type), true);
    zw_add(w, "_rels/.rels", str_fmt(a, k_root_rels, main), true);
    va_list ap;
    va_start(ap, type);
    for (const char *name; (name = va_arg(ap, const char *));)
        zw_add(w, name, str_from_cstr(va_arg(ap, const char *)), true);
    va_end(ap);
    return zw_finish(w);
}

#define DOCX_TYPE "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"
#define XLSX_TYPE "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"
#define PPTX_TYPE                                                                                  \
    "application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml"

static Str text_of(Arena *a, Str bytes) {
    Str text = S(""), error = S("");
    bool ok = office_text(a, bytes, &text, &error);
    if (!ok) fprintf(stderr, "    office_text: %.*s\n", STR_ARG(error));
    return text;
}

static Str read_fixture(Arena *a, const char *name) {
    Str data = S("");
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, WYE_TEST_DATA_DIR "/office/%s", name)), &data));
    return data;
}

// --- Word -----------------------------------------------------------------------------------

static const char k_docx_rels[] =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"" REL_NS "styles\" Target=\"styles.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"" REL_NS "numbering\" Target=\"numbering.xml\"/>"
    "<Relationship Id=\"rId3\" Type=\"" REL_NS
    "hyperlink\" Target=\"https://example.com/a?b=1&amp;c=2\" "
    "TargetMode=\"External\"/>"
    "<Relationship Id=\"rId4\" Type=\"" REL_NS "footnotes\" Target=\"footnotes.xml\"/>"
    "<Relationship Id=\"rId5\" Type=\"" REL_NS "endnotes\" Target=\"/word/endnotes.xml\"/>"
    "%s</Relationships>";

static const char k_docx_styles[] =
    "<w:styles " W_NS ">"
    "<w:style w:type=\"paragraph\" w:styleId=\"Title\"><w:name w:val=\"Title\"/></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"MyHead\"><w:name w:val=\"Mine\"/>"
    "<w:basedOn w:val=\"Heading2\"/></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"Outline\"><w:name w:val=\"Outline\"/>"
    "<w:pPr><w:outlineLvl w:val=\"2\"/></w:pPr></w:style>"
    "<w:style w:type=\"paragraph\" w:styleId=\"ListBullet\"><w:name w:val=\"List Bullet\"/>"
    "<w:pPr><w:numPr><w:numId w:val=\"2\"/></w:numPr></w:pPr></w:style>"
    "</w:styles>";

static const char k_docx_numbering[] =
    "<w:numbering " W_NS ">"
    "<w:abstractNum w:abstractNumId=\"10\">"
    "<w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"decimal\"/></w:lvl>"
    "<w:lvl w:ilvl=\"1\"><w:start w:val=\"1\"/><w:numFmt w:val=\"lowerLetter\"/></w:lvl>"
    "</w:abstractNum>"
    "<w:abstractNum w:abstractNumId=\"20\">"
    "<w:lvl w:ilvl=\"0\"><w:numFmt w:val=\"bullet\"/></w:lvl>"
    "<w:lvl w:ilvl=\"1\"><w:numFmt w:val=\"bullet\"/></w:lvl></w:abstractNum>"
    "<w:num w:numId=\"1\"><w:abstractNumId w:val=\"10\"/></w:num>"
    "<w:num w:numId=\"2\"><w:abstractNumId w:val=\"20\"/></w:num>"
    "</w:numbering>";

static const char k_docx_footnotes[] =
    "<w:footnotes " W_NS ">"
    "<w:footnote w:type=\"separator\" w:id=\"-1\"><w:p><w:r><w:separator/></w:r></w:p></w:footnote>"
    "<w:footnote w:id=\"1\"><w:p><w:r><w:footnoteRef/></w:r><w:r><w:t xml:space=\"preserve\"> "
    "A footnote.</w:t></w:r></w:p></w:footnote></w:footnotes>";

static const char k_docx_endnotes[] =
    "<w:endnotes " W_NS "><w:endnote w:id=\"1\"><w:p><w:r><w:t>An endnote,</w:t></w:r></w:p>"
    "<w:p><w:r><w:t>in two paragraphs.</w:t></w:r></w:p></w:endnote></w:endnotes>";

static const char k_docx_comments[] =
    "<w:comments " W_NS "><w:comment w:id=\"0\" w:author=\"Ada\"><w:p><w:r><w:t>Check this.</w:t>"
    "</w:r></w:p></w:comment></w:comments>";

static Str docx(Arena *a, ZipWriter *w, const char *body) {
    Str doc = str_fmt(a,
                      "<?xml version=\"1.0\"?><w:document " W_NS "><w:body>%s"
                      "<w:sectPr><w:pgSz w:w=\"12240\"/></w:sectPr></w:body></w:document>",
                      body);
    return ooxml(a, w, "word/document.xml", DOCX_TYPE, "word/document.xml", str_cstr(a, doc),
                 "word/_rels/document.xml.rels",
                 str_cstr(a, str_fmt(a, k_docx_rels,
                                     strstr(body, "commentReference")
                                         ? "<Relationship Id=\"rId6\" Type=\"" REL_NS
                                           "comments\" Target=\"./comments.xml\"/>"
                                         : "")),
                 "word/styles.xml", k_docx_styles, "word/numbering.xml", k_docx_numbering,
                 "word/footnotes.xml", k_docx_footnotes, "word/endnotes.xml", k_docx_endnotes,
                 "word/comments.xml", k_docx_comments, NULL);
}

#define P(text) "<w:p><w:r><w:t>" text "</w:t></w:r></w:p>"
#define PS(style, text)                                                                            \
    "<w:p><w:pPr><w:pStyle w:val=\"" style "\"/></w:pPr><w:r><w:t>" text "</w:t></w:r></w:p>"
#define LI(num, level, text)                                                                       \
    "<w:p><w:pPr><w:numPr><w:ilvl w:val=\"" level "\"/><w:numId w:val=\"" num                      \
    "\"/></w:numPr></w:pPr><w:r><w:t>" text "</w:t></w:r></w:p>"

TEST(office_word_headings_and_paragraphs) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = docx(a, &w,
                 PS("Title", "The title") PS("Heading2", "A section") PS("MyHead", "Based on it")
                     PS("Outline", "By outline")
                         P("Plain &amp; simple.") "<w:p><w:r><w:t>Two</w:t></w:r><w:r><w:t "
                                                  "xml:space=\"preserve\"> </w:t>"
                                                  "</w:r><w:r><w:t>runs</w:t><w:tab/><w:t>tab</"
                                                  "w:t><w:br/><w:t>line</w:t>"
                                                  "<w:noBreakHyphen/><w:t>x</w:t></w:r></w:p>"
                                                  "<w:p></w:p>");
    CHECK_EQ(office_kind(d), OFFICE_WORD);
    CHECK_STR(text_of(a, d), S("# The title\n\n## A section\n\n## Based on it\n\n### By outline\n\n"
                               "Plain & simple.\n\nTwo runs\ttab\nline-x"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_word_lists) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = docx(a, &w,
                 LI("1", "0", "one") LI("1", "1", "one a") LI("1", "1", "one b") LI("1", "0", "two")
                     LI("1", "1", "two a") P("between") LI("2", "0", "dot")
                         PS("ListBullet", "styled") LI("0", "0", "numbering off"));
    CHECK_STR(text_of(a, d), S("1. one\n  1. one a\n  2. one b\n2. two\n  1. two a\n\nbetween\n\n"
                               "- dot\n- styled\n\nnumbering off"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_word_tables) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = docx(
        a, &w,
        "<w:tbl><w:tblPr/><w:tblGrid><w:gridCol/></w:tblGrid>"
        "<w:tr><w:tc><w:tcPr><w:gridSpan w:val=\"2\"/></w:tcPr>" P(
            "Wide") "</w:tc>"
                    "<w:tc>" P(
                        "C") "</w:tc></w:tr>"
                             "<w:tr><w:tc><w:tcPr><w:vMerge w:val=\"restart\"/></w:tcPr>" P(
                                 "1") "</w:tc>"
                                      "<w:tc>" P("a|b") P("second") "</w:tc><w:tc>" P(
                                          "3") "</w:tc></w:tr>"
                                               "<w:tr><w:tc><w:tcPr><w:vMerge/></w:tcPr>" P(
                                                   "") "</w:tc><w:tc>" P("x") "</w:tc></w:tr></"
                                                                              "w:tbl>" P("After"));
    CHECK_STR(text_of(a, d), S("| Wide |  | C |\n| --- | --- | --- |\n| 1 | a\\|b<br>second | 3 |\n"
                               "|  | x |  |\n\nAfter"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_word_links_notes_comments) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = docx(a, &w,
                 "<w:p><w:r><w:t xml:space=\"preserve\">See </w:t></w:r>"
                 "<w:hyperlink r:id=\"rId3\"><w:r><w:t>this page</w:t></w:r></w:hyperlink>"
                 "<w:hyperlink w:anchor=\"inside\"><w:r><w:t>, here</w:t></w:r></w:hyperlink>"
                 "<w:r><w:footnoteReference w:id=\"1\"/></w:r><w:r><w:t>.</w:t></w:r>"
                 "<w:commentRangeStart w:id=\"0\"/><w:r><w:commentReference w:id=\"0\"/></w:r>"
                 "</w:p><w:p><w:r><w:t>End</w:t></w:r><w:r><w:endnoteReference w:id=\"1\"/>"
                 "</w:r></w:p>");
    CHECK_STR(text_of(a, d),
              S("See [this page](https://example.com/a?b=1&c=2), here[^1].\n\nEnd[^2]\n\n"
                "[^1]: A footnote.\n\n[^2]: An endnote, in two paragraphs.\n\n## Comments\n\n"
                "- Ada: Check this."));
    zw_free(&w);
    arena_free(a);
}

TEST(office_word_revisions_fields_and_text_boxes) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = docx(
        a, &w,
        "<w:p><w:ins w:id=\"1\"><w:r><w:t>kept </w:t></w:r></w:ins>"
        "<w:del w:id=\"2\"><w:r><w:delText>gone </w:delText></w:r></w:del>"
        "<w:r><w:t>text</w:t></w:r></w:p>"
        "<w:p><w:r><w:fldChar w:fldCharType=\"begin\"/></w:r><w:r><w:instrText> PAGE "
        "</w:instrText></w:r><w:r><w:fldChar w:fldCharType=\"separate\"/></w:r><w:r>"
        "<w:t>7</w:t></w:r><w:r><w:fldChar w:fldCharType=\"end\"/></w:r>"
        "<w:fldSimple w:instr=\"DATE\"><w:r><w:t> today</w:t></w:r></w:fldSimple></w:p>"
        "<w:p><w:r><w:t>Holder</w:t></w:r><w:r><mc:AlternateContent><mc:Choice "
        "Requires=\"wps\"><w:drawing><wps:txbx><w:txbxContent>" P(
            "In the box") "</w:txbxContent></wps:txbx></w:drawing></mc:Choice><mc:Fallback><w:pict>"
                          "<v:textbox><w:txbxContent>" P(
                              "In the box") "</w:txbxContent></v:textbox>"
                                            "</w:pict></mc:Fallback></mc:AlternateContent></w:r></"
                                            "w:p>"
                                            "<w:del><w:p><w:r><w:delText>a deleted "
                                            "paragraph</w:delText></w:r></w:p></w:del>"
                                            "<w:sdt><w:sdtPr><w:alias "
                                            "w:val=\"x\"/></w:sdtPr><w:sdtContent>" P(
                                                "In a control") "</w:sdtContent></w:sdt>");
    CHECK_STR(text_of(a, d), S("kept text\n\n7 today\n\nHolder\n\nIn the box\n\nIn a control"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_word_from_textedit) {
    // Written by macOS's TextEdit: no styles, list markers typed as text, and a table written
    // as one paragraph a cell.
    Arena *a = arena_new(0);
    Str d = read_fixture(a, "textedit.docx");
    CHECK_EQ(office_kind(d), OFFICE_WORD);
    Str t = text_of(a, d);
    CHECK(str_starts_with(t, S("Quarterly report\n\nSales grew by 12% in the third quarter.")));
    CHECK(str_find(t, S("•\tNorth: up\n\n•\tSouth: flat")) != STR_NPOS);
    CHECK(str_find(t, S("Region\n\nSales\n\nNorth")) != STR_NPOS);
    CHECK(str_ends_with(t, S("Caffè e tè: àèìòù €.")));
    arena_free(a);
}

// --- Excel ----------------------------------------------------------------------------------

static const char k_xlsx_workbook[] =
    "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
    "xmlns:r=\"" REL_NS "\"><workbookPr date1904=\"%s\"/><sheets>"
    "<sheet name=\"Data &amp; more\" sheetId=\"1\" r:id=\"rId1\"/>"
    "<sheet name=\"Secret\" sheetId=\"2\" state=\"hidden\" r:id=\"rId2\"/>"
    "<sheet name=\"Chart\" sheetId=\"3\" r:id=\"rId3\"/></sheets></workbook>";

static const char k_xlsx_rels[] =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"" REL_NS "worksheet\" Target=\"worksheets/sheet1.xml\"/>"
    "<Relationship Id=\"rId2\" Type=\"" REL_NS "worksheet\" Target=\"worksheets/sheet2.xml\"/>"
    "<Relationship Id=\"rId3\" Type=\"" REL_NS "chartsheet\" Target=\"chartsheets/c.xml\"/>"
    "<Relationship Id=\"rId4\" Type=\"" REL_NS "sharedStrings\" Target=\"sharedStrings.xml\"/>"
    "<Relationship Id=\"rId5\" Type=\"" REL_NS "styles\" Target=\"styles.xml\"/>"
    "</Relationships>";

static const char k_xlsx_strings[] =
    "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
    "<si><t>Name</t></si><si><t>When</t></si>"
    "<si><r><rPr><b/></rPr><t>Rich</t></r><r><t xml:space=\"preserve\"> text</t></r>"
    "<rPh sb=\"0\" eb=\"1\"><t>phonetic</t></rPh></si></sst>";

static const char k_xlsx_styles[] =
    "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
    "<numFmts><numFmt numFmtId=\"164\" formatCode=\"yyyy\\-mm\\-dd hh:mm\"/>"
    "<numFmt numFmtId=\"165\" formatCode=\"&quot;day&quot;0.00;[Red]0\"/></numFmts>"
    "<cellStyleXfs><xf numFmtId=\"14\"/></cellStyleXfs>"
    "<cellXfs><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/><xf numFmtId=\"164\"/>"
    "<xf numFmtId=\"165\"/><xf numFmtId=\"21\"/></cellXfs></styleSheet>";

static const char k_xlsx_sheet1[] =
    "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>"
    "<row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"C1\" t=\"s\"><v>1</v></c></row>"
    "<row r=\"2\"><c r=\"A2\" t=\"s\"><v>2</v></c><c r=\"B2\"><v>3.25</v></c>"
    "<c r=\"C2\" s=\"1\"><v>45366</v></c><c r=\"D2\" s=\"2\"><v>45366.5</v></c></row>"
    "<row r=\"4\"><c r=\"A4\" t=\"inlineStr\"><is><t>inline</t></is></c><c t=\"b\"><v>1</v></c>"
    "<c t=\"e\"><v>#DIV/0!</v></c><c r=\"D4\" t=\"str\"><f>A4&amp;\"!\"</f><v>inline!</v></c>"
    "</row><row r=\"5\"><c r=\"A5\" s=\"3\"><v>7</v></c><c r=\"B5\" s=\"4\"><v>0.75</v></c>"
    "<c r=\"C5\" s=\"1\"><v>60</v></c><c r=\"D5\"><f>1+1</f></c></row>"
    "</sheetData></worksheet>";

static const char k_xlsx_sheet2[] =
    "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>"
    "<row r=\"3\"><c r=\"C3\"><v>1</v></c><c r=\"D3\"><v>2</v></c></row>"
    "<row r=\"4\"><c r=\"D4\" s=\"1\"><v>0</v></c></row></sheetData></worksheet>";

static Str xlsx(Arena *a, ZipWriter *w, const char *date1904, const char *sheet1) {
    return ooxml(a, w, "xl/workbook.xml", XLSX_TYPE, "xl/workbook.xml",
                 str_cstr(a, str_fmt(a, k_xlsx_workbook, date1904)), "xl/_rels/workbook.xml.rels",
                 k_xlsx_rels, "xl/sharedStrings.xml", k_xlsx_strings, "xl/styles.xml",
                 k_xlsx_styles, "xl/worksheets/sheet1.xml", sheet1, "xl/worksheets/sheet2.xml",
                 k_xlsx_sheet2, NULL);
}

TEST(office_excel_sheets_cells_and_dates) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = xlsx(a, &w, "0", k_xlsx_sheet1);
    CHECK_EQ(office_kind(d), OFFICE_EXCEL);
    CHECK_STR(text_of(a, d), S("## Sheet: Data & more\n\n"
                               "| Name |  | When |  |\n| --- | --- | --- | --- |\n"
                               "| Rich text | 3.25 | 2024-03-15 | 2024-03-15 12:00:00 |\n"
                               "|  |  |  |  |\n"
                               "| inline | TRUE | #DIV/0! | inline! |\n"
                               "| 7 | 18:00:00 | 1900-02-29 |  |\n\n"
                               "## Sheet: Secret (hidden)\n\nThe cells start at C3.\n\n"
                               "| 1 | 2 |\n| --- | --- |\n|  | 00:00:00 |\n\n"
                               "## Sheet: Chart\n\n(a chart)"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_excel_dates_in_1904) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = xlsx(a, &w, "1", k_xlsx_sheet1);
    Str t = text_of(a, d);
    CHECK(str_find(t, S("| Rich text | 3.25 | 2028-03-16 | 2028-03-16 12:00:00 |")) != STR_NPOS);
    zw_free(&w);
    arena_free(a);
}

TEST(office_excel_date_serials) {
    Arena *a = arena_new(0);
    CHECK_STR(office_excel_date(a, 1, false), S("1900-01-01"));
    CHECK_STR(office_excel_date(a, 59, false), S("1900-02-28"));
    // Excel's 29 February 1900, which never was, then the days after it.
    CHECK_STR(office_excel_date(a, 60, false), S("1900-02-29"));
    CHECK_STR(office_excel_date(a, 61, false), S("1900-03-01"));
    CHECK_STR(office_excel_date(a, 45366.25, false), S("2024-03-15 06:00:00"));
    CHECK_STR(office_excel_date(a, 2958465, false), S("9999-12-31"));
    CHECK_STR(office_excel_date(a, 2958466, false), S(""));
    CHECK_STR(office_excel_date(a, -1, false), S(""));
    // A day alone, under one: a time of day.
    CHECK_STR(office_excel_date(a, 0.5, false), S("12:00:00"));
    CHECK_STR(office_excel_date(a, 0, true), S("00:00:00"));
    // Rounded to the second, up to the next day.
    CHECK_STR(office_excel_date(a, 1.999999999, false), S("1900-01-02"));
    CHECK_STR(office_excel_date(a, 1, true), S("1904-01-02"));
    arena_free(a);
}

TEST(office_number_formats_that_are_dates) {
    static const char *const k_dates[] = {
        "yyyy-mm-dd", "d/m/yy",     "h:mm",    "mm:ss.0",       "DD.MM.YYYY",
        "S",          "[$-409]mmm", "[Red]dd", "0.0 \"at\" hh",
    };
    // A letter of a date in quotes, in brackets, or after \ _ or * is text, a width or a fill.
    static const char *const k_others[] = {
        "",    "General", "0.00", "#,##0", "@",   "\"days\"", "0 \"h\"", "[Red]0",
        "[h]", "0\\d",    "0_d",  "*d0",   "\"d", "[d",       "0\\",
    };
    for (usize i = 0; i < ARRAY_LEN(k_dates); i++)
        CHECK(office_format_is_date(str_from_cstr(k_dates[i])));
    for (usize i = 0; i < ARRAY_LEN(k_others); i++)
        CHECK(!office_format_is_date(str_from_cstr(k_others[i])));
    // The built-in formats: the four runs that are dates and times, and their neighbours.
    static const u32 k_first[] = {14, 27, 45, 50}, k_last[] = {22, 36, 47, 58};
    for (usize i = 0; i < ARRAY_LEN(k_first); i++) {
        CHECK(!office_builtin_date(k_first[i] - 1));
        for (u32 id = k_first[i]; id <= k_last[i]; id++) CHECK(office_builtin_date(id));
        CHECK(!office_builtin_date(k_last[i] + 1));
    }
    CHECK(!office_builtin_date(0));
}

TEST(office_column_names) {
    Arena *a = arena_new(0);
    static const struct {
        u32 col;
        const char *name;
    } k_cases[] = {{0, "A"},   {25, "Z"},   {26, "AA"},   {27, "AB"},    {51, "AZ"},
                   {52, "BA"}, {701, "ZZ"}, {702, "AAA"}, {16383, "XFD"}};
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++)
        CHECK_STR(office_column_name(a, k_cases[i].col), str_from_cstr(k_cases[i].name));
    arena_free(a);
}

// The first sheet of a workbook made of these rows, as text.
static Str xlsx_rows_text(Arena *a, const char *rows) {
    ZipWriter w;
    Str sheet = str_fmt(a,
                        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/"
                        "2006/main\"><sheetData>%s</sheetData></worksheet>",
                        rows);
    Str text = text_of(a, xlsx(a, &w, "0", str_cstr(a, sheet)));
    zw_free(&w);
    return str_sub(text, 0, str_find(text, S("\n\n## Sheet: Secret")));
}

TEST(office_excel_cell_references_and_formats_out_of_range) {
    Arena *a = arena_new(0);
    // A reference that names no cell (row 0, a column past XFD, a row past the last, digits
    // first, small letters) is not followed: the cell comes after the one before it.
    CHECK_STR(xlsx_rows_text(a, "<row r=\"1\"><c r=\"A1\"><v>1</v></c><c r=\"A0\"><v>2</v></c>"
                                "<c r=\"1B\"><v>3</v></c><c r=\"XFE1\"><v>4</v></c>"
                                "<c r=\"B1048577\"><v>5</v></c><c r=\"H1\"><v>6</v></c>"
                                "<c r=\"b1\"><v>7</v></c></row>"),
              S("## Sheet: Data & more\n\n| 1 | 2 | 3 | 4 | 5 |  |  | 6 | 7 |\n"
                "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"));
    // The last column and the last row there are.
    CHECK_STR(xlsx_rows_text(a, "<row r=\"1\"><c r=\"XFD1\"><v>1</v></c></row>"),
              S("## Sheet: Data & more\n\nThe cells start at XFD1.\n\n| 1 |\n| --- |"));
    CHECK_STR(xlsx_rows_text(a, "<row r=\"1048576\"><c r=\"A1048576\"><v>1</v></c></row>"),
              S("## Sheet: Data & more\n\nThe cells start at A1048576.\n\n| 1 |\n| --- |"));
    // A cell format the styles do not have is no date: the number as it is.
    CHECK_STR(xlsx_rows_text(a, "<row r=\"1\"><c r=\"A1\" s=\"99\"><v>45366</v></c>"
                                "<c r=\"B1\" s=\"5\"><v>45366</v></c>"
                                "<c r=\"C1\" s=\"4\"><v>0.5</v></c></row>"),
              S("## Sheet: Data & more\n\n| 45366 | 45366 | 12:00:00 |\n| --- | --- | --- |"));
    arena_free(a);
}

TEST(office_excel_cuts_a_long_sheet) {
    Arena *a = arena_new(0);
    ByteBuf sheet = {0};
    Str head = S("<worksheet><sheetData>");
    array_append(&sheet, (const u8 *)head.ptr, head.len);
    for (int r = 1; r <= 1205; r++) {
        Str row =
            str_fmt(a, "<row r=\"%d\"><c r=\"A%d\"><v>%d</v></c><c r=\"BZ%d\"><v>x</v></c></row>",
                    r, r, r, r);
        array_append(&sheet, (const u8 *)row.ptr, row.len);
    }
    Str tail = S("</sheetData></worksheet>");
    array_append(&sheet, (const u8 *)tail.ptr, tail.len);
    array_push(&sheet, 0);
    ZipWriter w;
    Str d = xlsx(a, &w, "0", (const char *)sheet.items);
    Str t = text_of(a, d);
    CHECK(str_find(t, S("| 1000 |")) != STR_NPOS);
    CHECK(str_find(t, S("| 1001 |")) == STR_NPOS);
    CHECK(str_find(t, S("[Rows after 1000 are left out: the sheet goes on to row 1205.]")) !=
          STR_NPOS);
    CHECK(str_find(t, S("[Columns after BL are left out: the sheet goes on to BZ.]")) != STR_NPOS);
    array_free(&sheet);
    zw_free(&w);
    arena_free(a);
}

// --- PowerPoint -----------------------------------------------------------------------------

#define P_NS                                                                                       \
    "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" "                      \
    "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:r=\"" REL_NS "\""

static const char k_pptx_presentation[] =
    "<p:presentation " P_NS "><p:sldIdLst><p:sldId id=\"257\" r:id=\"rId9\"/>"
    "<p:sldId id=\"256\" r:id=\"rId8\"/></p:sldIdLst></p:presentation>";

static const char k_pptx_rels[] =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId8\" Type=\"" REL_NS "slide\" Target=\"slides/slide1.xml\"/>"
    "<Relationship Id=\"rId9\" Type=\"" REL_NS "slide\" Target=\"slides/slide2.xml\"/>"
    "</Relationships>";

#define SP(ph, body)                                                                               \
    "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"x\"/><p:cNvSpPr/><p:nvPr>" ph "</p:nvPr></p:nvSpPr>" \
    "<p:spPr/><p:txBody><a:bodyPr/>" body "</p:txBody></p:sp>"
#define AP(text) "<a:p><a:r><a:t>" text "</a:t></a:r></a:p>"

static const char k_slide1[] =
    "<p:sld " P_NS " show=\"0\"><p:cSld><p:spTree><p:nvGrpSpPr/><p:grpSpPr/>" SP(
        "<p:ph type=\"body\" idx=\"1\"/>", AP("Point") "<a:p><a:pPr "
                                                       "lvl=\"1\"/><a:r><a:t>Sub</a:t></a:r></"
                                                       "a:p>"
                                                       "<a:p><a:pPr><a:buNone/></"
                                                       "a:pPr><a:r><a:t>No "
                                                       "bullet</a:t></a:r></a:p>") SP("<p:ph "
                                                                                      "type="
                                                                                      "\"title"
                                                                                      "\"/>",
                                                                                      AP("Firs"
                                                                                         "t"))
        SP(
            "<p:ph type=\"sldNum\" idx=\"12\"/>",
            "<a:p><a:fld "
            "type=\"slidenum\"><a:t>1</a:t></a:fld></"
            "a:p>") "<p:grpSp><p:nvGrpSpPr/>" SP("", "<a:p><a:r><a:t>In "
                                                     "a</a:t></a:r><a:br/><a:r><a:t>group</a:t>"
                                                     "</a:r></a:p>") "</p:grpSp>"
                                                                     "<p:graphicFrame><p:"
                                                                     "nvGraphicFramePr/"
                                                                     "><a:graphic><a:graphicData><"
                                                                     "a:tbl><a:tblGrid/>"
                                                                     "<a:tr><a:tc><a:txBody>" AP(
                                                                         "h1") "</a:txBody></"
                                                                               "a:tc><a:tc><a:"
                                                                               "txBody>" AP("h2") "</a:txBody></a:tc></a:tr><a:tr><a:tc><a:txBody>" AP(
                                                                                   "v1") "</"
                                                                                         "a:txBody>"
                                                                                         "</a:tc>"
                                                                                         "<a:tc "
                                                                                         "hMerge="
                                                                                         "\"1\"><a:"
                                                                                         "txBody"
                                                                                         ">" AP(
                                                                                             "") "<"
                                                                                                 "/"
                                                                                                 "a"
                                                                                                 ":"
                                                                                                 "t"
                                                                                                 "x"
                                                                                                 "B"
                                                                                                 "o"
                                                                                                 "d"
                                                                                                 "y"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "a"
                                                                                                 ":"
                                                                                                 "t"
                                                                                                 "c"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "a"
                                                                                                 ":"
                                                                                                 "t"
                                                                                                 "r"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "a"
                                                                                                 ":"
                                                                                                 "t"
                                                                                                 "b"
                                                                                                 "l"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "a"
                                                                                                 ":"
                                                                                                 "g"
                                                                                                 "r"
                                                                                                 "a"
                                                                                                 "p"
                                                                                                 "h"
                                                                                                 "i"
                                                                                                 "c"
                                                                                                 "D"
                                                                                                 "a"
                                                                                                 "t"
                                                                                                 "a"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "a"
                                                                                                 ":"
                                                                                                 "g"
                                                                                                 "r"
                                                                                                 "a"
                                                                                                 "p"
                                                                                                 "h"
                                                                                                 "i"
                                                                                                 "c"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "p"
                                                                                                 ":"
                                                                                                 "g"
                                                                                                 "r"
                                                                                                 "a"
                                                                                                 "p"
                                                                                                 "h"
                                                                                                 "i"
                                                                                                 "c"
                                                                                                 "F"
                                                                                                 "r"
                                                                                                 "a"
                                                                                                 "m"
                                                                                                 "e"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "p"
                                                                                                 ":"
                                                                                                 "s"
                                                                                                 "p"
                                                                                                 "T"
                                                                                                 "r"
                                                                                                 "e"
                                                                                                 "e"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "p"
                                                                                                 ":"
                                                                                                 "c"
                                                                                                 "S"
                                                                                                 "l"
                                                                                                 "d"
                                                                                                 ">"
                                                                                                 "<"
                                                                                                 "/"
                                                                                                 "p"
                                                                                                 ":"
                                                                                                 "s"
                                                                                                 "l"
                                                                                                 "d"
                                                                                                 ">";

static const char k_slide2[] = "<p:sld " P_NS "><p:cSld><p:spTree>" SP("<p:ph type=\"ctrTitle\"/>",
                                                                       AP("Opening"))
    SP("<p:ph type=\"subTitle\" idx=\"1\"/>", AP("A subtitle"))
        SP("", "<a:p><a:pPr><a:buAutoNum "
               "type=\"arabicPeriod\"/></a:pPr><a:r><a:t>a</a:t></a:r></a:p>"
               "<a:p><a:pPr><a:buAutoNum "
               "type=\"arabicPeriod\"/></a:pPr><a:r><a:t>b</a:t></a:r></a:p>") "</p:spTree></"
                                                                               "p:cSld></p:sld>";

static const char k_slide2_rels[] =
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
    "<Relationship Id=\"rId1\" Type=\"" REL_NS "notesSlide\" Target=\"../notesSlides/n1.xml\"/>"
    "</Relationships>";

static const char k_notes[] =
    "<p:notes " P_NS "><p:cSld><p:spTree>" SP("<p:ph type=\"sldImg\"/>", "")
        SP("<p:ph type=\"body\" idx=\"1\"/>", AP("Say hello.") AP("Then go on."))
            SP("<p:ph type=\"sldNum\" idx=\"5\"/>", AP("2")) "</p:spTree></p:cSld></p:notes>";

TEST(office_powerpoint_slides_in_order_with_notes) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d =
        ooxml(a, &w, "ppt/presentation.xml", PPTX_TYPE, "ppt/presentation.xml", k_pptx_presentation,
              "ppt/_rels/presentation.xml.rels", k_pptx_rels, "ppt/slides/slide1.xml", k_slide1,
              "ppt/slides/slide2.xml", k_slide2, "ppt/slides/_rels/slide2.xml.rels", k_slide2_rels,
              "ppt/notesSlides/n1.xml", k_notes, NULL);
    CHECK_EQ(office_kind(d), OFFICE_POWERPOINT);
    CHECK_STR(text_of(a, d), S("## Slide 1: Opening\n\nA subtitle\n\n1. a\n2. b\n\nNotes:\n\n"
                               "Say hello.\n\nThen go on.\n\n"
                               "## Slide 2: First (hidden)\n\n- Point\n  - Sub\n\nNo bullet\n\n"
                               "In a\ngroup\n\n| h1 | h2 |\n| --- | --- |\n| v1 |  |"));
    zw_free(&w);
    arena_free(a);
}

#define NUMBERED(level, text)                                                                      \
    "<a:p><a:pPr lvl=\"" level "\"><a:buAutoNum type=\"arabicPeriod\"/></a:pPr><a:r><a:t>" text    \
    "</a:t></a:r></a:p>"

static const char k_slide_lists[] =
    "<p:sld " P_NS "><p:cSld><p:spTree>" SP("<p:ph type=\"title\"/>", AP("Lists"))
        SP("",
           "<a:p><a:pPr><a:buChar char=\"-\"/></a:pPr><a:r><a:t>dash</a:t></a:r></a:p>" NUMBERED(
               "0", "a") NUMBERED("1", "a1") NUMBERED("1", "a2") NUMBERED("0", "b")
               NUMBERED("1", "b1") AP("plain") NUMBERED("0", "c") NUMBERED("9", "deep"))
            SP("<p:ph type=\"body\" idx=\"1\"/>",
               AP("point") "<a:p><a:pPr><a:buNone/></a:pPr><a:r><a:t>none</a:t></a:r></a:p>" AP(
                   "  ")) "</p:spTree></p:cSld></p:sld>";

TEST(office_powerpoint_bullets_and_numbers) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = ooxml(a, &w, "ppt/presentation.xml", PPTX_TYPE, "ppt/presentation.xml",
                  k_pptx_presentation, "ppt/_rels/presentation.xml.rels", k_pptx_rels,
                  "ppt/slides/slide1.xml", k_slide1, "ppt/slides/slide2.xml", k_slide_lists, NULL);
    Str text = text_of(a, d);
    // A bullet a paragraph asks for outside a list; numbers that start again under each item
    // and after a paragraph that has none; a level past the last is the last; in a list, a
    // paragraph that refuses its bullet and an empty one are no items.
    CHECK_STR(str_sub(text, 0, str_find(text, S("\n\n## Slide 2"))),
              S("## Slide 1: Lists\n\n- dash\n1. a\n  1. a1\n  2. a2\n2. b\n  1. b1\n\nplain\n\n"
                "1. c\n                1. deep\n\n- point\n\nnone"));
    zw_free(&w);
    arena_free(a);
}

// --- OpenDocument ---------------------------------------------------------------------------

#define ODF_NS                                                                                     \
    "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "                           \
    "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "                               \
    "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "                             \
    "xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" "                             \
    "xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" "                            \
    "xmlns:xlink=\"http://www.w3.org/1999/xlink\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "  \
    "xmlns:presentation=\"urn:oasis:names:tc:opendocument:xmlns:presentation:1.0\""

static Str odf(Arena *a, ZipWriter *w, const char *mime, const char *styles, const char *body) {
    *w = (ZipWriter){0};
    if (mime) zw_add(w, "mimetype", str_from_cstr(mime), false);
    zw_add(w, "content.xml",
           str_fmt(a,
                   "<?xml version=\"1.0\"?><office:document-content " ODF_NS
                   "><office:automatic-styles>%s</office:automatic-styles><office:body>%s"
                   "</office:body></office:document-content>",
                   styles, body),
           true);
    zw_add(w, "META-INF/manifest.xml",
           str_fmt(a,
                   "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:"
                   "manifest:1.0\"><manifest:file-entry manifest:full-path=\"/\" "
                   "manifest:media-type=\"%s\"/></manifest:manifest>",
                   mime ? mime : "application/vnd.oasis.opendocument.text"),
           true);
    return zw_finish(w);
}

TEST(office_odt_text) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d =
        odf(a, &w, "application/vnd.oasis.opendocument.text",
            "<text:list-style style:name=\"L1\"><text:list-level-style-number text:level=\"1\"/>"
            "<text:list-level-style-bullet text:level=\"2\"/></text:list-style>",
            "<office:text><text:sequence-decls><text:sequence-decl text:name=\"x\"/>"
            "</text:sequence-decls>"
            "<text:tracked-changes><text:changed-region><text:deletion><text:p>removed"
            "</text:p></text:deletion></text:changed-region></text:tracked-changes>"
            "<text:h text:outline-level=\"2\">A  heading</text:h>"
            "<text:p>Some\n   <text:span>spaced</text:span> <text:span>words</text:span>"
            "<text:s text:c=\"3\"/>x<text:tab/>y<text:line-break/>z, "
            "<text:a xlink:href=\"https://example.org/\">a link</text:a>"
            "<text:note text:note-class=\"footnote\"><text:note-citation>1"
            "</text:note-citation><text:note-body><text:p>The note.</text:p></text:note-body>"
            "</text:note><office:annotation><dc:creator>Bo</dc:creator><text:p>Hm.</text:p>"
            "</office:annotation>.</text:p>"
            "<text:list text:style-name=\"L1\"><text:list-item><text:p>first</text:p>"
            "<text:list><text:list-item><text:p>inner</text:p></text:list-item></text:list>"
            "</text:list-item><text:list-item><text:p>second</text:p><text:p>more</text:p>"
            "</text:list-item></text:list>"
            "<text:p>A box: <draw:frame><draw:text-box><text:p>boxed</text:p></draw:text-box>"
            "</draw:frame></text:p>"
            "<table:table table:name=\"T\"><table:table-column table:number-columns-repeated="
            "\"3\"/><table:table-row><table:table-cell><text:p>a</text:p></table:table-cell>"
            "<table:table-cell table:number-columns-repeated=\"2\"><text:p>b</text:p>"
            "</table:table-cell></table:table-row></table:table>"
            "</office:text>");
    CHECK_EQ(office_kind(d), OFFICE_ODT);
    CHECK_STR(text_of(a, d), S("## A heading\n\nSome spaced words   x\ty\nz, "
                               "[a link](https://example.org/)[^1].\n\n"
                               "1. first\n  - inner\n2. second\n  more\n\nA box:\n\nboxed\n\n"
                               "| a | b | b |\n| --- | --- | --- |\n\n[^1]: The note.\n\n"
                               "## Comments\n\n- Bo: Hm."));
    zw_free(&w);
    arena_free(a);
}

TEST(office_ods_values_and_repeats) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = odf(a, &w, "application/vnd.oasis.opendocument.spreadsheet",
                "<style:style style:name=\"ta2\" style:family=\"table\"><style:table-properties "
                "table:display=\"false\"/></style:style>",
                "<office:spreadsheet><table:table table:name=\"Main\">"
                "<table:table-row><table:table-cell office:value-type=\"string\"><text:p>Kind"
                "</text:p></table:table-cell><table:table-cell office:value-type=\"string\">"
                "<text:p>Value</text:p></table:table-cell><table:table-cell "
                "table:number-columns-repeated=\"16382\"/></table:table-row>"
                "<table:table-row table:number-rows-repeated=\"2\"><table:table-cell/>"
                "</table:table-row>"
                "<table:table-row><table:table-cell office:value-type=\"float\" office:value="
                "\"1.5\"><text:p>1,50</text:p></table:table-cell><table:table-cell "
                "office:value-type=\"percentage\" office:value=\"0.125\"><text:p>12.5%</text:p>"
                "</table:table-cell><table:table-cell office:value-type=\"currency\" "
                "office:currency=\"EUR\" office:value=\"3\"><text:p>3 €</text:p></table:table-cell>"
                "</table:table-row><table:table-row><table:table-cell office:value-type=\"date\" "
                "office:date-value=\"2024-03-15\"><text:p>15/03/24</text:p></table:table-cell>"
                "<table:table-cell office:value-type=\"time\" office:time-value=\"PT13H05M09S\">"
                "<text:p>1:05 PM</text:p></table:table-cell><table:table-cell "
                "office:value-type=\"boolean\" office:boolean-value=\"true\"><text:p>TRUE</text:p>"
                "</table:table-cell></table:table-row>"
                "<table:table-row table:number-rows-repeated=\"1048570\"><table:table-cell "
                "table:number-columns-repeated=\"16384\"/></table:table-row></table:table>"
                "<table:table table:name=\"Hidden\" table:style-name=\"ta2\"><table:table-row>"
                "<table:covered-table-cell/></table:table-row></table:table>"
                "</office:spreadsheet>");
    CHECK_EQ(office_kind(d), OFFICE_ODS);
    CHECK_STR(text_of(a, d), S("## Sheet: Main\n\n| Kind | Value |  |\n| --- | --- | --- |\n"
                               "|  |  |  |\n|  |  |  |\n| 1.5 | 0.125 | 3 EUR |\n"
                               "| 2024-03-15 | 13:05:09 | TRUE |\n\n"
                               "## Sheet: Hidden (hidden)\n\n(empty)"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_odp_slides) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d =
        odf(a, &w, "application/vnd.oasis.opendocument.presentation", "",
            "<office:presentation><draw:page draw:name=\"page1\">"
            "<draw:frame presentation:class=\"outline\"><draw:text-box><text:list>"
            "<text:list-item><text:p>Point</text:p></text:list-item></text:list>"
            "</draw:text-box></draw:frame>"
            "<draw:frame presentation:class=\"title\"><draw:text-box><text:p>Hello</text:p>"
            "</draw:text-box></draw:frame>"
            "<draw:frame presentation:class=\"page-number\"><draw:text-box><text:p>1</text:p>"
            "</draw:text-box></draw:frame>"
            "<presentation:notes><draw:page-thumbnail/><draw:frame presentation:class=\"notes\">"
            "<draw:text-box><text:p>Speak.</text:p></draw:text-box></draw:frame>"
            "</presentation:notes></draw:page><draw:page draw:name=\"page2\"><draw:custom-shape>"
            "<text:p>Shape text</text:p></draw:custom-shape></draw:page>"
            "</office:presentation>");
    CHECK_EQ(office_kind(d), OFFICE_ODP);
    CHECK_STR(text_of(a, d), S("## Slide 1: Hello\n\n- Point\n\nNotes:\n\nSpeak.\n\n## Slide 2\n\n"
                               "Shape text"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_odf_told_by_its_manifest_without_mimetype) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = odf(a, &w, NULL, "", "<office:text><text:p>hi</text:p></office:text>");
    CHECK_EQ(office_kind(d), OFFICE_ODT);
    CHECK_STR(text_of(a, d), S("hi"));
    zw_free(&w);
    arena_free(a);
}

TEST(office_odt_from_textedit) {
    Arena *a = arena_new(0);
    Str d = read_fixture(a, "textedit.odt");
    CHECK_EQ(office_kind(d), OFFICE_ODT);
    Str t = text_of(a, d);
    CHECK(str_starts_with(t, S("Quarterly report\n\nSales grew by 12% in the third quarter.")));
    CHECK(str_find(t, S("| Region | Sales |")) != STR_NPOS);
    arena_free(a);
}

// --- EPUB -----------------------------------------------------------------------------------

TEST(office_epub_chapters_in_spine_order) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add(&w, "mimetype", S("application/epub+zip"), false);
    zw_add(&w, "META-INF/container.xml",
           S("<container><rootfiles><rootfile full-path=\"OEBPS/book.opf\" "
             "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"),
           true);
    zw_add(&w, "OEBPS/book.opf",
           S("<package><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>A "
             "Book</dc:title></metadata><manifest><item id=\"c1\" href=\"text/one.xhtml\" "
             "media-type=\"application/xhtml+xml\"/><item id=\"c2\" href=\"text/two%20b.xhtml\" "
             "media-type=\"application/xhtml+xml\"/></manifest><spine><itemref idref=\"c2\"/>"
             "<itemref idref=\"c1\"/></spine></package>"),
           true);
    zw_add(&w, "OEBPS/text/one.xhtml",
           S("<html><body><h1>One</h1><p>First chapter.</p></body></html>"), true);
    zw_add(&w, "OEBPS/text/two b.xhtml", S("<html><body><p>Second, read first.</p></body></html>"),
           true);
    Str d = zw_finish(&w);
    CHECK_EQ(office_kind(d), OFFICE_EPUB);
    CHECK_STR(text_of(a, d), S("# A Book\n\nSecond, read first.\n\n# One\n\nFirst chapter."));
    zw_free(&w);
    arena_free(a);
}

// --- archives -------------------------------------------------------------------------------

TEST(office_zip_lists_and_reads_its_text) {
    Arena *a = arena_new(0);
    ZipWriter inner;
    Str word = docx(a, &inner, P("Inside a document."));
    ZipWriter nested = {0};
    zw_add(&nested, "deep.txt", S("not read"), false);
    Str nested_zip = zw_finish(&nested);
    ZipWriter w = {0};
    zw_add(&w, "docs/", S(""), false);
    zw_add(&w, "docs/readme.md", S("# Hi\n\n```c\nx\n```\n"), true);
    zw_add(&w, "docs/report.docx", word, false);
    zw_add(&w, "bin/blob", S("\x01\x02\x00\x03"), true);
    zw_add(&w, "bin/inner.zip", nested_zip, false);
    zw_add_with(&w, "secret.txt", S("hidden"), 0, 1);
    zw_add(&w, "empty.txt", S(""), false);
    zw_add(&w, "no-newline.txt", S("last"), false);
    Str d = zw_finish(&w);
    CHECK_EQ(office_kind(d), OFFICE_ZIP);
    Str t = text_of(a, d);
    Str want = str_fmt(a,
                       "A ZIP archive of 7 files and 1 folder.\n\n"
                       "| Path | Size | Date |\n| --- | --- | --- |\n"
                       "| docs/ |  | 2024-03-15 12:00 |\n"
                       "| docs/readme.md | 17 | 2024-03-15 12:00 |\n"
                       "| docs/report.docx | %zu | 2024-03-15 12:00 |\n"
                       "| bin/blob | 4 | 2024-03-15 12:00 |\n"
                       "| bin/inner.zip | %zu | 2024-03-15 12:00 |\n"
                       "| secret.txt (encrypted) | 6 | 2024-03-15 12:00 |\n"
                       "| empty.txt | 0 | 2024-03-15 12:00 |\n"
                       "| no-newline.txt | 4 | 2024-03-15 12:00 |\n\n"
                       "## docs/readme.md\n\n````\n# Hi\n\n```c\nx\n```\n````\n\n"
                       "## docs/report.docx (Word document)\n\nInside a document.\n\n"
                       "## no-newline.txt\n\n```\nlast\n```",
                       word.len, nested_zip.len);
    CHECK_STR(t, want);
    zw_free(&nested);
    zw_free(&inner);
    zw_free(&w);
    arena_free(a);
}

TEST(office_zip_made_by_zlib) {
    Arena *a = arena_new(0);
    Str t = text_of(a, read_fixture(a, "mixed.zip"));
    CHECK(str_starts_with(t, S("A ZIP archive of 3 files and 1 folder.")));
    CHECK(str_find(t, S("## readme.md\n\n```\n# Read me\n\nCafé au lait.\n```")) != STR_NPOS);
    CHECK(str_find(t, S("line 1999 of a long text")) != STR_NPOS);
    CHECK(str_find(t, S("## picture.bin")) == STR_NPOS);
    arena_free(a);
}

TEST(office_text_is_cut_with_a_note) {
    Arena *a = arena_new(0);
    usize n = OFFICE_TEXT_MAX + 1000;
    char *big = arena_push(a, n, 1);
    for (usize i = 0; i < n; i++) big[i] = i % 64 == 63 ? '\n' : (char)('a' + i % 26);
    // A two-byte character where the cut falls keeps the text valid UTF-8.
    memcpy(big + 100, "\xc3\xa9", 2);
    ZipWriter w = {0};
    zw_add(&w, "big.txt", (Str){big, n}, true);
    zw_add(&w, "after.txt", S("never"), true);
    Str t = text_of(a, zw_finish(&w));
    CHECK(t.len <= OFFICE_TEXT_MAX + 200);
    CHECK(utf8_valid(t));
    CHECK(str_ends_with(t, S("[The text stops here: the rest is left out, past 1024 KB.]")));
    CHECK(str_find(t, S("never")) == STR_NPOS);
    zw_free(&w);
    arena_free(a);
}

// --- Office 97-2003 and RTF ------------------------------------------------------------------

static void le16_put(ByteBuf *b, u32 v) {
    array_push(b, (u8)v);
    array_push(b, (u8)(v >> 8));
}

static void le32_put(ByteBuf *b, u32 v) {
    le16_put(b, v & 0xffff);
    le16_put(b, v >> 16);
}

static void put32_at(ByteBuf *b, usize at, u32 v) {
    b->items[at] = (u8)v, b->items[at + 1] = (u8)(v >> 8);
    b->items[at + 2] = (u8)(v >> 16), b->items[at + 3] = (u8)(v >> 24);
}

// A Word 97 document whose text is `ascii`, its first `split` characters in an 8-bit piece and
// the rest in a UTF-16 one; ccp: the lengths of the main text, footnotes, headers, comments,
// endnotes and text boxes. flags: the FIB's, with the table stream's bit set.
static Str doc97(CfbWriter *c, ByteBuf *word, ByteBuf *table, Str ascii, u32 split,
                 const u32 ccp[6], u16 flags, usize pad) {
    *c = (CfbWriter){0};
    *word = (ByteBuf){0};
    *table = (ByteBuf){0};
    for (u32 i = 0; i < 0x200; i++) array_push(word, 0);
    word->items[0] = 0xec, word->items[1] = 0xa5, word->items[2] = 0xc1;
    flags |= 0x0200;
    word->items[0x0a] = (u8)flags, word->items[0x0b] = (u8)(flags >> 8);
    u32 ccp_at[6] = {0x4c, 0x50, 0x54, 0x5c, 0x60, 0x64};
    for (u32 i = 0; i < 6; i++) put32_at(word, ccp_at[i], ccp[i]);
    u32 wide_fc = (u32)word->len;
    for (usize i = split; i < ascii.len; i++) le16_put(word, (u8)ascii.ptr[i]);
    u32 narrow_fc = (u32)word->len;
    for (usize i = 0; i < split; i++) array_push(word, (u8)ascii.ptr[i]);
    for (usize i = 0; i < pad; i++) array_push(word, 0);
    // The CLX: one formatting run, then the piece table of two pieces.
    array_push(table, 0x01);
    le16_put(table, 2);
    le16_put(table, 0);
    array_push(table, 0x02);
    le32_put(table, 4 * 3 + 8 * 2);
    le32_put(table, 0);
    le32_put(table, split);
    le32_put(table, (u32)ascii.len);
    le16_put(table, 0);
    le32_put(table, (narrow_fc * 2) | 0x40000000u);
    le16_put(table, 0);
    le16_put(table, 0);
    le32_put(table, wide_fc);
    le16_put(table, 0);
    put32_at(word, 0x1a2, 0);
    put32_at(word, 0x1a6, (u32)table->len);
    cfbw_add(c, "WordDocument", (Str){(const char *)word->items, word->len});
    cfbw_add(c, "1Table", (Str){(const char *)table->items, table->len});
    return cfbw_finish(c);
}

TEST(office_word97_text_fields_tables_notes) {
    Arena *a = arena_new(0);
    Str main = S("Title\rHello \x13 PAGE \x14"
                 "5\x15 world.\x02\rab\x07"
                 "b\x07\x07"
                 "c\x07"
                 "d\x07\x07Last line\x0b"
                 "broken\x1e"
                 "x\x01\r");
    Str notes = S("\x02 A note.\r");
    Str comments = S("Remember.\r");
    Str all = str_fmt(a, "%.*s%.*s%.*s", STR_ARG(main), STR_ARG(notes), STR_ARG(comments));
    u32 ccp[6] = {(u32)main.len, (u32)notes.len, 0, (u32)comments.len, 0, 0};
    for (int pad = 0; pad < 2; pad++) {
        CfbWriter c;
        ByteBuf word, table;
        // Small, in the mini stream; then large enough for sectors of its own.
        Str d = doc97(&c, &word, &table, all, 9, ccp, 0, pad ? 5000 : 0);
        CHECK_EQ(office_kind(d), OFFICE_WORD97);
        CHECK_STR(text_of(a, d), S("Title\n\nHello 5 world.[^1]\n\nab | b\nc | d\n\n"
                                   "Last line\nbroken-x\n\n[^1]: A note.\n\n## Comments\n\n"
                                   "Remember."));
        cfbw_free(&c);
        array_free(&word);
        array_free(&table);
    }
    arena_free(a);
}

TEST(office_word97_refuses_what_it_does_not_read) {
    Arena *a = arena_new(0);
    u32 ccp[6] = {3};
    CfbWriter c;
    ByteBuf word, table;
    Str text, error = S("");
    Str d = doc97(&c, &word, &table, S("ab\r"), 1, ccp, 0x0100, 0);
    CHECK(!office_text(a, d, &text, &error));
    CHECK_STR(error, S("it is protected by a password"));
    cfbw_free(&c);
    array_free(&word);
    array_free(&table);
    // The main text said to be longer than the document.
    ccp[0] = 100000;
    d = doc97(&c, &word, &table, S("ab\r"), 1, ccp, 0, 0);
    CHECK(!office_text(a, d, &text, &error));
    CHECK_STR(error, S("its text lengths are malformed"));
    cfbw_free(&c);
    array_free(&word);
    array_free(&table);
    // A compound file with no stream it knows is no document.
    c = (CfbWriter){0};
    cfbw_add(&c, "Other", S("x"));
    CHECK_EQ(office_kind(cfbw_finish(&c)), OFFICE_NONE);
    cfbw_free(&c);
    // One with an encrypted package is an Office Open XML file behind a password.
    c = (CfbWriter){0};
    cfbw_add(&c, "EncryptionInfo", S("x"));
    cfbw_add(&c, "EncryptedPackage", S("y"));
    d = cfbw_finish(&c);
    CHECK_EQ(office_kind(d), OFFICE_PROTECTED);
    CHECK(!office_text(a, d, &text, &error));
    CHECK_STR(error, S("it is protected by a password"));
    cfbw_free(&c);
    arena_free(a);
}

TEST(office_word97_from_textedit) {
    Arena *a = arena_new(0);
    Str d = read_fixture(a, "textedit.doc");
    CHECK_EQ(office_kind(d), OFFICE_WORD97);
    Str t = text_of(a, d);
    CHECK(str_starts_with(t, S("Quarterly report\n\nSales grew by 12% in the third quarter.")));
    CHECK(str_find(t, S("Region | Sales\nNorth | 120\nSouth | 95")) != STR_NPOS);
    CHECK(str_ends_with(t, S("Caffè e tè: àèìòù €.")));
    arena_free(a);
}

static void biff(ByteBuf *b, u16 type, const ByteBuf *data) {
    le16_put(b, type);
    le16_put(b, (u32)data->len);
    array_append(b, data->items, data->len);
}

static void biff_bytes(ByteBuf *b, u16 type, const char *bytes, usize n) {
    le16_put(b, type);
    le16_put(b, (u32)n);
    array_append(b, (const u8 *)bytes, n);
}

static void cell_head(ByteBuf *r, u32 row, u32 col, u32 xf) {
    r->len = 0;
    le16_put(r, row);
    le16_put(r, col);
    le16_put(r, xf);
}

static void f64_put(ByteBuf *b, f64 v) {
    u8 raw[8];
    memcpy(raw, &v, 8);
    array_append(b, raw, 8);
}

static Str xls97(Arena *a, CfbWriter *c, ByteBuf *s, bool encrypted) {
    *c = (CfbWriter){0};
    *s = (ByteBuf){0};
    ByteBuf r = {0};
    biff_bytes(s, 0x0809, "\x00\x06\x05\x00\x00\x00\x00\x00", 8);
    if (encrypted) biff_bytes(s, 0x002f, "\x00\x00", 2);
    biff_bytes(s, 0x041e, "\xa4\x00\x0a\x00\x00yyyy-mm-dd", 15);
    u16 formats[] = {0, 14, 164};
    for (int i = 0; i < 3; i++) {
        r.len = 0;
        le16_put(&r, 0);
        le16_put(&r, formats[i]);
        for (int k = 0; k < 16; k++) array_push(&r, 0);
        biff(s, 0x00e0, &r);
    }
    usize sheets[3];
    const char *names[] = {"Sheet1", "Hidden", "Chart1"};
    u8 state[] = {0, 1, 0}, kind[] = {0, 0, 2};
    for (int i = 0; i < 3; i++) {
        sheets[i] = s->len + 4;
        r.len = 0;
        le32_put(&r, 0);
        array_push(&r, state[i]);
        array_push(&r, kind[i]);
        array_push(&r, (u8)strlen(names[i]));
        array_push(&r, 0);
        array_append(&r, (const u8 *)names[i], strlen(names[i]));
        biff(s, 0x0085, &r);
    }
    // The SST: "Name", "Café" in 8 bits, then a wide string cut by a CONTINUE that goes on in
    // 8 bits.
    r.len = 0;
    le32_put(&r, 3);
    le32_put(&r, 3);
    array_append(&r, (const u8 *)"\x04\x00\x00Name", 7);
    array_append(&r,
                 (const u8 *)"\x04\x00\x00"
                             "Caf\xe9",
                 7);
    array_append(&r, (const u8 *)"\x05\x00\x01\x13\x27\x20\x00", 7); // ✓ and a space
    biff(s, 0x00fc, &r);
    biff_bytes(s, 0x003c, "\x00ok!", 4);
    biff_bytes(s, 0x000a, "", 0);
    // Sheet1.
    put32_at(s, sheets[0], (u32)s->len);
    biff_bytes(s, 0x0809, "\x00\x06\x10\x00\x00\x00\x00\x00", 8);
    cell_head(&r, 0, 0, 0);
    le32_put(&r, 0);
    biff(s, 0x00fd, &r);
    cell_head(&r, 0, 1, 0);
    le32_put(&r, 1);
    biff(s, 0x00fd, &r);
    cell_head(&r, 1, 0, 0);
    f64_put(&r, 3.5);
    biff(s, 0x0203, &r);
    cell_head(&r, 1, 1, 1);
    le32_put(&r, (45366u << 2) | 2);
    biff(s, 0x027e, &r);
    cell_head(&r, 2, 0, 0);
    r.len -= 2; // MULRK: row, first column, then (xf, rk) pairs, then the last column
    le16_put(&r, 0);
    le32_put(&r, (700u << 2) | 3); // 7, as 700 hundredths
    le16_put(&r, 0);
    le32_put(&r, 0x3ff40000u); // 1.25, as the high half of a double
    le16_put(&r, 1);
    biff(s, 0x00bd, &r);
    cell_head(&r, 3, 0, 0);
    array_push(&r, 1);
    array_push(&r, 0);
    biff(s, 0x0205, &r);
    cell_head(&r, 3, 1, 0);
    array_push(&r, 0x07);
    array_push(&r, 1);
    biff(s, 0x0205, &r);
    cell_head(&r, 4, 0, 0);
    array_append(&r, (const u8 *)"\x00\x00\x00\x00\x00\x00\xff\xff", 8);
    for (int k = 0; k < 8; k++) array_push(&r, 0);
    biff(s, 0x0006, &r);
    biff_bytes(s, 0x0207,
               "\x0c\x00\x00"
               "formula text",
               15);
    cell_head(&r, 4, 1, 2);
    f64_put(&r, 45366);
    for (int k = 0; k < 8; k++) array_push(&r, 0);
    biff(s, 0x0006, &r);
    cell_head(&r, 5, 0, 0);
    array_append(&r, (const u8 *)"\x07\x00\x00label \xe9", 10);
    biff(s, 0x0204, &r);
    cell_head(&r, 5, 1, 0);
    le32_put(&r, 2);
    biff(s, 0x00fd, &r);
    biff_bytes(s, 0x000a, "", 0);
    // Hidden.
    put32_at(s, sheets[1], (u32)s->len);
    biff_bytes(s, 0x0809, "\x00\x06\x10\x00\x00\x00\x00\x00", 8);
    cell_head(&r, 0, 0, 0);
    f64_put(&r, 0.1);
    biff(s, 0x0203, &r);
    // Formulas whose last value was an error, then a boolean.
    for (u8 result = 2; result >= 1; result--) {
        cell_head(&r, 0, 3 - result, 0);
        u8 value[8] = {result, 0, result == 2 ? 0x17 : 1, 0, 0, 0, 0xff, 0xff};
        array_append(&r, value, 8);
        for (int k = 0; k < 8; k++) array_push(&r, 0);
        biff(s, 0x0006, &r);
    }
    biff_bytes(s, 0x000a, "", 0);
    put32_at(s, sheets[2], (u32)s->len);
    biff_bytes(s, 0x0809, "\x00\x06\x20\x00\x00\x00\x00\x00", 8);
    biff_bytes(s, 0x000a, "", 0);
    array_free(&r);
    (void)a;
    cfbw_add(c, "Workbook", (Str){(const char *)s->items, s->len});
    return cfbw_finish(c);
}

TEST(office_excel97_cells_strings_and_dates) {
    Arena *a = arena_new(0);
    CfbWriter c;
    ByteBuf s;
    Str d = xls97(a, &c, &s, false);
    CHECK_EQ(office_kind(d), OFFICE_EXCEL97);
    CHECK_STR(text_of(a, d),
              S("## Sheet: Sheet1\n\n| Name | Café |\n| --- | --- |\n"
                "| 3.5 | 2024-03-15 |\n| 7 | 1.25 |\n| TRUE | #DIV/0! |\n"
                "| formula text | 2024-03-15 |\n| label é | ✓ ok! |\n\n"
                "## Sheet: Hidden (hidden)\n\n| 0.1 | #REF! | TRUE |\n| --- | --- | --- |\n\n"
                "## Sheet: Chart1\n\n(a chart)"));
    cfbw_free(&c);
    array_free(&s);
    Str text, error = S("");
    d = xls97(a, &c, &s, true);
    CHECK(!office_text(a, d, &text, &error));
    CHECK_STR(error, S("it is protected by a password"));
    cfbw_free(&c);
    array_free(&s);
    arena_free(a);
}

static void ppt_rec(ByteBuf *b, u16 ver_inst, u16 type, const void *data, u32 len) {
    le16_put(b, ver_inst);
    le16_put(b, type);
    le32_put(b, len);
    array_append(b, (const u8 *)data, len);
}

static void ppt_utf16(ByteBuf *b, u16 type, const char *ascii) {
    ByteBuf t = {0};
    for (const char *p = ascii; *p; p++) le16_put(&t, (u8)*p);
    ppt_rec(b, 0, type, t.items, (u32)t.len);
    array_free(&t);
}

// A container of what is in inner.
static void ppt_box(ByteBuf *b, u16 inst, u16 type, const ByteBuf *inner) {
    ppt_rec(b, (u16)(0xf | inst << 4), type, inner->items, (u32)inner->len);
}

static Str ppt97(CfbWriter *c, ByteBuf *s, ByteBuf *user) {
    *c = (CfbWriter){0};
    *s = (ByteBuf){0};
    *user = (ByteBuf){0};
    ByteBuf list = {0}, doc = {0}, slide = {0}, drawing = {0}, notes = {0}, ntext = {0};
    u32 persist = 2, header;
    // The slide list: the slide's persist id, then its placeholders' text.
    ppt_rec(&list, 0, 0x03f3, &persist, 4);
    header = 0;
    ppt_rec(&list, 0, 0x0f9f, &header, 4);
    ppt_utf16(&list, 0x0fa0, "The title");
    header = 1;
    ppt_rec(&list, 0, 0x0f9f, &header, 4);
    ppt_rec(&list, 0, 0x0fa8, "Body\rsecond\vline", 16);
    ppt_box(&doc, 0, 0x0ff0, &list);
    usize doc_at = s->len;
    ppt_box(s, 0, 0x03e8, &doc);
    // The slide: its atom names its notes (persist 3); its drawing has a text box.
    u8 atom[24] = {0};
    atom[16] = 3;
    ppt_rec(&slide, 2, 0x03ef, atom, 24);
    header = 4;
    ppt_rec(&drawing, 0, 0x0f9f, &header, 4);
    ppt_utf16(&drawing, 0x0fa0, "A text box");
    header = 0;
    ppt_rec(&drawing, 0, 0x0f9f, &header, 4);
    ppt_utf16(&drawing, 0x0fa0, "The title"); // a placeholder's text again: not twice
    array_append(&drawing, (const u8 *)"\0\0\0\0\0\0\0", 7); // less than a record: ignored
    ppt_box(&slide, 0, 0xf00d, &drawing);
    usize slide_at = s->len;
    ppt_box(s, 0, 0x03ee, &slide);
    header = 2;
    ppt_rec(&ntext, 0, 0x0f9f, &header, 4);
    ppt_utf16(&ntext, 0x0fa0, "Speak slowly.");
    ppt_box(&notes, 0, 0xf00d, &ntext);
    usize notes_at = s->len;
    ppt_box(s, 0, 0x03f0, &notes);
    // Two edits: the first saved the notes, persist id 3, and the slide as id 2; the second,
    // which names the first, the document and the slide again, ids 1 and 2.
    usize old_dir_at = s->len;
    u32 old_dir[3] = {2u | 2u << 20, (u32)slide_at, (u32)notes_at};
    ppt_rec(s, 0, 0x1772, old_dir, sizeof old_dir);
    usize old_edit_at = s->len;
    u32 old_edit[7] = {0, 0, 0, (u32)old_dir_at, 1, 4, 0};
    ppt_rec(s, 0, 0x0ff5, old_edit, sizeof old_edit);
    usize dir_at = s->len;
    u32 dir[3] = {1u | 2u << 20, (u32)doc_at, (u32)slide_at};
    ppt_rec(s, 0, 0x1772, dir, sizeof dir);
    usize edit_at = s->len;
    u32 edit[7] = {0, 0, (u32)old_edit_at, (u32)dir_at, 1, 4, 0};
    ppt_rec(s, 0, 0x0ff5, edit, sizeof edit);
    u32 cu[3] = {20, 0xe391c05fu, (u32)edit_at};
    ppt_rec(user, 0, 0x0ff6, cu, sizeof cu);
    cfbw_add(c, "PowerPoint Document", (Str){(const char *)s->items, s->len});
    cfbw_add(c, "Current User", (Str){(const char *)user->items, user->len});
    array_free(&list);
    array_free(&doc);
    array_free(&slide);
    array_free(&drawing);
    array_free(&notes);
    array_free(&ntext);
    return cfbw_finish(c);
}

TEST(office_powerpoint97_slides_and_notes) {
    Arena *a = arena_new(0);
    CfbWriter c;
    ByteBuf s, user;
    Str d = ppt97(&c, &s, &user);
    CHECK_EQ(office_kind(d), OFFICE_POWERPOINT97);
    CHECK_STR(text_of(a, d), S("## Slide 1: The title\n\nBody\nsecond\nline\n\nA text box\n\n"
                               "Notes:\n\nSpeak slowly."));
    cfbw_free(&c);
    array_free(&s);
    array_free(&user);
    arena_free(a);
}

TEST(office_rtf_paragraphs_lists_tables_notes) {
    Arena *a = arena_new(0);
    Str rtf = S("{\\rtf1\\ansi\\ansicpg1252{\\fonttbl\\f0\\fswiss Helvetica;}"
                "{\\colortbl;\\red255\\green0\\blue0;}{\\*\\generator Test;}"
                "{\\info{\\title Not text}}\\pard\\outlinelevel0 Heading\\par"
                "\\pard Caf\\'e9 \\u8364? and \\uc2\\u10003 xx done\\line next\\tab tab\\par"
                "\\pard{\\listtext \\u8226 \\tab}Bullet\\par"
                "{\\listtext 2.\\tab}Numbered\\par"
                "\\pard\\intbl a\\cell b\\cell\\row\\pard\\intbl c\\cell d\\cell\\row"
                "\\pard After{\\footnote \\pard Its note.\\par}.\\par"
                "{\\field{\\*\\fldinst HYPERLINK \"x\"}{\\fldrslt shown}}\\par"
                "\\{braces\\}\\par}");
    CHECK_EQ(office_kind(rtf), OFFICE_RTF);
    CHECK_STR(text_of(a, rtf), S("# Heading\n\nCafé € and ✓ done\nnext\ttab\n\n- Bullet\n"
                                 "2. Numbered\n\n| a | b |\n| --- | --- |\n| c | d |\n\n"
                                 "After[^1].\n\nshown\n\n{braces}\n\n[^1]: Its note."));
    arena_free(a);
}

TEST(office_rtf_code_pages_levels_and_hidden_groups) {
    Arena *a = arena_new(0);
    // The bytes written \'xx are in the code page the file names; one Wye has no table for is
    // read as Windows-1252, as a file that names none.
    CHECK_STR(text_of(a, S("{\\rtf1\\ansi\\ansicpg1250 \\'e8\\par}")), S("č"));
    CHECK_STR(text_of(a, S("{\\rtf1\\ansi\\ansicpg1251 \\'e6\\par}")), S("ж"));
    CHECK_STR(text_of(a, S("{\\rtf1\\ansi\\ansicpg10000 \\'8e\\par}")), S("é"));
    CHECK_STR(text_of(a, S("{\\rtf1\\mac \\'8e\\par}")), S("é"));
    CHECK_STR(text_of(a, S("{\\rtf1\\ansi\\ansicpg932 \\'e9\\par}")), S("é"));
    CHECK_STR(text_of(a, S("{\\rtf1\\ansi \\'e9\\par}")), S("é"));
    // \uN with the characters that stand for it where Unicode is not read: one by default,
    // as many as \uc says.
    CHECK_STR(text_of(a, S("{\\rtf1 \\u233? \\uc0\\u233 x\\par}")), S("é éx"));
    // The level of a list item, the last one for any beyond it; \pard ends the list.
    CHECK_STR(text_of(a, S("{\\rtf1\\pard{\\listtext -\\tab}a\\par"
                           "\\pard\\ilvl1{\\listtext -\\tab}b\\par"
                           "\\pard\\ilvl9{\\listtext -\\tab}c\\par"
                           "\\pard\\ilvl8{\\listtext -\\tab}d\\par\\pard plain\\par}")),
              S("- a\n  - b\n                - c\n                - d\n\nplain"));
    // An outline level is a heading down to the sixth; \pard takes it away.
    CHECK_STR(text_of(a, S("{\\rtf1\\pard\\outlinelevel1 Two\\par"
                           "\\pard\\outlinelevel8 Deep\\par\\pard text\\par}")),
              S("## Two\n\nDeep\n\ntext"));
    // A group behind \* is left out unless it is a note; an unknown word alone is not.
    CHECK_STR(text_of(a, S("{\\rtf1 a{\\*\\unknown hidden}b{\\*\\footnote shown}c"
                           "{\\unknown kept}\\par}")),
              S("ab[^1]ckept\n\n[^1]: shown"));
    // A table ends at \pard; \sect and \page end a paragraph as \par does.
    CHECK_STR(text_of(a, S("{\\rtf1\\pard\\intbl a\\cell\\row\\pard b\\par}")),
              S("| a |\n| --- |\n\nb"));
    CHECK_STR(text_of(a, S("{\\rtf1 a\\par\\sect b\\page c}")), S("a\n\nb\n\nc"));
    arena_free(a);
}

TEST(office_rtf_from_textedit) {
    Arena *a = arena_new(0);
    Str t = text_of(a, read_fixture(a, "textedit.rtf"));
    CHECK(str_starts_with(t, S("Quarterly report\n\nSales grew by 12% in the third quarter.")));
    CHECK(str_find(t, S("- North: up\n- South: flat\n1. First step\n2. Second step")) != STR_NPOS);
    CHECK(str_find(t, S("| Region | Sales |\n| --- | --- |\n| North | 120 |")) != STR_NPOS);
    CHECK(str_ends_with(t, S("Caffè e tè: àèìòù €.")));
    arena_free(a);
}

TEST(office_rtf_refuses_groups_nested_too_deeply) {
    Arena *a = arena_new(0);
    ByteBuf b = {0};
    array_append(&b, (const u8 *)"{\\rtf1 ", 7);
    for (int i = 0; i < 300; i++) array_push(&b, '{');
    Str text, error = S("");
    CHECK(!office_text(a, (Str){(const char *)b.items, b.len}, &text, &error));
    CHECK_STR(error, S("its groups are nested too deeply"));
    array_free(&b);
    arena_free(a);
}

// --- what a file is, and what is wrong with it -----------------------------------------------

TEST(office_kind_by_content_not_name) {
    Arena *a = arena_new(0);
    CHECK_EQ(office_kind(S("plain text")), OFFICE_NONE);
    CHECK_EQ(office_kind(S("%PDF-1.7")), OFFICE_NONE);
    CHECK_EQ(office_kind(S("{\\rtf1\\ansi hello}")), OFFICE_RTF);
    CHECK_EQ(office_kind(S("PK\3\4 broken")), OFFICE_ZIP);
    // A package whose main part has a type no reader knows is an archive like any other.
    ZipWriter w;
    Str d = ooxml(a, &w, "x/main.xml", "application/vnd.ms-visio.drawing.main+xml", "x/main.xml",
                  "<a/>", NULL);
    CHECK_EQ(office_kind(d), OFFICE_ZIP);
    zw_free(&w);
    CHECK_STR(str_from_cstr(office_kind_name(OFFICE_WORD)), S("Word document"));
    CHECK_STR(str_from_cstr(office_kind_name(OFFICE_ZIP)), S("ZIP archive"));
    arena_free(a);
}

TEST(office_says_why_it_cannot_read) {
    Arena *a = arena_new(0);
    Str text, error = S("");
    CHECK(!office_text(a, S("PK\3\4 broken"), &text, &error));
    CHECK_STR(error, S("the archive is malformed: it has no end of central directory"));
    CHECK(!office_text(a, S("just text"), &text, &error));
    CHECK_STR(error, S("it is not a document Wye reads"));
    // The main part named but missing.
    ZipWriter w;
    Str d = ooxml(a, &w, "word/document.xml", DOCX_TYPE, NULL);
    CHECK(!office_text(a, d, &text, &error));
    CHECK_STR(error, S("its part word/document.xml is missing"));
    zw_free(&w);
    // XML that does not nest.
    d = ooxml(a, &w, "word/document.xml", DOCX_TYPE, "word/document.xml",
              "<w:document><w:body><w:p></w:body></w:document>", NULL);
    CHECK(!office_text(a, d, &text, &error));
    CHECK(str_starts_with(error, S("its part word/document.xml is not well-formed XML")));
    zw_free(&w);
    arena_free(a);
}

TEST(office_resolve_reads_escapes_and_dots) {
    Arena *a = arena_new(0);
    CHECK_STR(office_resolve(a, S("word/document.xml"), S("media/a%20b%39%4a%6b.png")),
              S("word/media/a b9Jk.png"));
    CHECK_STR(office_resolve(a, S("word/document.xml"), S("../media/%zz%4")), S("media/%zz%4"));
    CHECK_STR(office_resolve(a, S("word/document.xml"), S("x%4A%09%4z")), S("word/xJ\t%4z"));
    // A target cut from a longer text: what follows it is not part of an escape.
    CHECK_STR(office_resolve(a, S("word/document.xml"), str_sub(S("x%4a"), 0, 3)), S("word/x%4"));
    CHECK_STR(office_resolve(a, S("ppt/slides/slide1.xml"), S("/ppt/./media/x.png")),
              S("ppt/media/x.png"));
    arena_free(a);
}

TEST(office_zip_says_which_entry_it_could_not_read) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add(&w, "bad.txt", S("hello"), false);
    zw_add(&w, "good.txt", S("fine"), false);
    Str d = zw_finish(&w);
    char *bytes = arena_push(a, d.len, 1);
    memcpy(bytes, d.ptr, d.len);
    usize at = str_find((Str){bytes, d.len}, S("hello"));
    CHECK(at != STR_NPOS);
    bytes[at] = 'j'; // its CRC no longer matches
    Str t = text_of(a, (Str){bytes, d.len});
    CHECK(str_find(t, S("## bad.txt\n\n(not read: its CRC does not match)")) != STR_NPOS);
    CHECK(str_find(t, S("## good.txt\n\n```\nfine\n```")) != STR_NPOS);
    zw_free(&w);
    arena_free(a);
}

// --- spreadsheets as cells ------------------------------------------------------------------

// "A1 text; C1 text; ..." in the order the reader found them.
static Str cells_of(Arena *a, const OfficeSheet *s) {
    Str out = S("");
    for (usize i = 0; i < s->count; i++) {
        const OfficeCell *c = &s->cells[i];
        out = str_fmt(a, "%.*s%s%.*s%u %.*s", STR_ARG(out), i ? "; " : "",
                      STR_ARG(office_column_name(a, c->col)), c->row + 1, STR_ARG(c->text));
    }
    return out;
}

TEST(office_book_excel_sheets_and_cells) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = xlsx(a, &w, "0", k_xlsx_sheet1), error;
    OfficeBook book;
    CHECK(office_book(a, d, 1000, &book, &error));
    CHECK_STR(error, S(""));
    CHECK_EQ(book.count, 3);
    if (book.count == 3) {
        CHECK_STR(book.sheets[0].name, S("Data & more"));
        CHECK(!book.sheets[0].hidden && !book.sheets[0].absent.len);
        CHECK_STR(cells_of(a, &book.sheets[0]),
                  S("A1 Name; C1 When; A2 Rich text; B2 3.25; C2 2024-03-15; "
                    "D2 2024-03-15 12:00:00; A4 inline; B4 TRUE; C4 #DIV/0!; D4 inline!; A5 7; "
                    "B5 18:00:00; C5 1900-02-29"));
        CHECK_EQ(book.sheets[0].max_row, 4);
        CHECK(book.sheets[1].hidden);
        CHECK_STR(cells_of(a, &book.sheets[1]), S("C3 1; D3 2; D4 00:00:00"));
        CHECK_STR(book.sheets[2].name, S("Chart"));
        CHECK_STR(book.sheets[2].absent, S("a chart"));
        CHECK_EQ(book.sheets[2].count, 0);
    }
    zw_free(&w);
    arena_free(a);
}

TEST(office_book_keeps_up_to_max_cells_and_says_so) {
    Arena *a = arena_new(0);
    ByteBuf sheet = {0};
    Str head = S("<worksheet><sheetData>");
    array_append(&sheet, (const u8 *)head.ptr, head.len);
    for (int r = 1; r <= 1205; r++) {
        Str row = str_fmt(a, "<row r=\"%d\"><c r=\"A%d\"><v>%d</v></c></row>", r, r, r);
        array_append(&sheet, (const u8 *)row.ptr, row.len);
    }
    Str tail = S("</sheetData></worksheet>");
    array_append(&sheet, (const u8 *)tail.ptr, tail.len);
    array_push(&sheet, 0);
    ZipWriter w;
    Str d = xlsx(a, &w, "0", (const char *)sheet.items), error;
    OfficeBook book;
    // More rows than the agent's text takes.
    CHECK(office_book(a, d, 100000, &book, &error));
    CHECK(book.count && book.sheets[0].count == 1205 && !book.sheets[0].too_many);
    CHECK(office_book(a, d, 1000, &book, &error));
    CHECK(book.count && book.sheets[0].count == 1000 && book.sheets[0].too_many);
    CHECK(book.count && book.sheets[0].max_row == 1204);
    array_free(&sheet);
    zw_free(&w);
    arena_free(a);
}

TEST(office_book_ods_by_place) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = odf(a, &w, "application/vnd.oasis.opendocument.spreadsheet",
                "<style:style style:name=\"ta2\" style:family=\"table\"><style:table-properties "
                "table:display=\"false\"/></style:style>",
                "<office:spreadsheet><table:table table:name=\"Main\">"
                "<table:table-column table:number-columns-repeated=\"3\"/>"
                "<table:table-row><table:table-cell office:value-type=\"string\"><text:p>Kind"
                "</text:p></table:table-cell><table:table-cell "
                "table:number-columns-repeated=\"16383\"/></table:table-row>"
                "<table:table-row table:number-rows-repeated=\"2\"><table:table-cell/>"
                "</table:table-row>"
                "<table:table-header-rows><table:table-row table:number-rows-repeated=\"2\">"
                "<table:table-cell/><table:table-cell office:value-type=\"float\" "
                "office:value=\"1.5\" table:number-columns-repeated=\"2\"><text:p>1,50</text:p>"
                "</table:table-cell></table:table-row></table:table-header-rows>"
                "<table:table-row table:number-rows-repeated=\"1048570\"><table:table-cell "
                "table:number-columns-repeated=\"16384\"/></table:table-row></table:table>"
                "<table:table table:name=\"Hidden\" table:style-name=\"ta2\"><table:table-row>"
                "<table:covered-table-cell/></table:table-row></table:table>"
                "</office:spreadsheet>");
    Str error;
    OfficeBook book;
    CHECK(office_book(a, d, 1000, &book, &error));
    CHECK_EQ(book.count, 2);
    if (book.count == 2) {
        CHECK_STR(book.sheets[0].name, S("Main"));
        CHECK_STR(cells_of(a, &book.sheets[0]), S("A1 Kind; B4 1.5; C4 1.5; B5 1.5; C5 1.5"));
        CHECK_EQ(book.sheets[0].max_row, 4);
        CHECK(book.sheets[1].hidden && book.sheets[1].count == 0);
    }
    // A cell repeated past what is kept: cut, and the last row still known.
    CHECK(office_book(a, d, 3, &book, &error));
    CHECK(book.count && book.sheets[0].count == 3 && book.sheets[0].too_many);
    CHECK(book.count && book.sheets[0].max_row == 4);
    zw_free(&w);
    arena_free(a);
}

// Rows inside groups, a covered cell that takes its column, spans with a space between them, a
// table hidden by a style of styles.xml, and the rows a cut leaves out still counted.
TEST(office_book_ods_groups_and_cuts) {
    Arena *a = arena_new(0);
    ZipWriter w = {0};
    zw_add(&w, "mimetype", S("application/vnd.oasis.opendocument.spreadsheet"), false);
    zw_add(&w, "styles.xml",
           S("<office:document-styles " ODF_NS "><office:styles><style:style style:name=\"off\" "
             "style:family=\"table\"><style:table-properties table:display=\"false\"/>"
             "</style:style></office:styles></office:document-styles>"),
           true);
    zw_add(&w, "content.xml",
           S("<office:document-content " ODF_NS "><office:body><office:spreadsheet>"
             "<table:table table:name=\"T\" table:style-name=\"off\">"
             "<table:table-row-group><table:table-row><table:covered-table-cell/>"
             "<table:table-cell><text:p><text:span>a</text:span> <text:span>b</text:span>"
             "</text:p></table:table-cell></table:table-row></table:table-row-group>"
             "<table:table-rows><table:table-row><table:table-cell><text:p>x</text:p>"
             "</table:table-cell></table:table-row></table:table-rows>"
             "<table:table-row table:number-rows-repeated=\"5\"><table:table-cell "
             "table:number-columns-repeated=\"4\"><text:p>y</text:p></table:table-cell>"
             "</table:table-row></table:table></office:spreadsheet></office:body>"
             "</office:document-content>"),
           true);
    zw_add(&w, "META-INF/manifest.xml",
           S("<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:"
             "manifest:1.0\"><manifest:file-entry manifest:full-path=\"/\" manifest:media-type="
             "\"application/vnd.oasis.opendocument.spreadsheet\"/></manifest:manifest>"),
           true);
    Str d = zw_finish(&w), error;
    OfficeBook book;
    CHECK(office_book(a, d, 1000, &book, &error));
    CHECK(book.count == 1 && book.sheets[0].hidden);
    if (book.count == 1) {
        CHECK_STR(cells_of(a, &book.sheets[0]),
                  S("B1 a b; A2 x; A3 y; B3 y; C3 y; D3 y; A4 y; B4 y; C4 y; D4 y; A5 y; B5 y; "
                    "C5 y; D5 y; A6 y; B6 y; C6 y; D6 y; A7 y; B7 y; C7 y; D7 y"));
        CHECK_EQ(book.sheets[0].max_row, 6);
    }
    // Cut inside the line of four, and inside the five rows: the last row is still known.
    CHECK(office_book(a, d, 5, &book, &error));
    CHECK(book.count && book.sheets[0].count == 5 && book.sheets[0].too_many);
    CHECK(book.count && book.sheets[0].max_row == 6);
    CHECK(office_book(a, d, 2, &book, &error));
    CHECK(book.count && book.sheets[0].count == 2 && book.sheets[0].too_many);
    CHECK(book.count && book.sheets[0].max_row == 6);
    zw_free(&w);

    // One line longer than what is kept is cut, and says so.
    d = odf(a, &w, "application/vnd.oasis.opendocument.spreadsheet", "",
            "<office:spreadsheet><table:table table:name=\"L\"><table:table-row><table:table-cell "
            "table:number-columns-repeated=\"3\"><text:p>z</text:p></table:table-cell>"
            "</table:table-row></table:table></office:spreadsheet>");
    CHECK(office_book(a, d, 2, &book, &error));
    CHECK(book.count && book.sheets[0].count == 2 && book.sheets[0].too_many);
    zw_free(&w);

    // A spreadsheet without its content.
    w = (ZipWriter){0};
    zw_add(&w, "mimetype", S("application/vnd.oasis.opendocument.spreadsheet"), false);
    d = zw_finish(&w);
    CHECK(!office_book(a, d, 1000, &book, &error));
    CHECK(str_starts_with(error, S("the file is malformed")));
    zw_free(&w);
    arena_free(a);
}

TEST(office_book_excel97) {
    Arena *a = arena_new(0);
    CfbWriter c;
    ByteBuf s;
    Str d = xls97(a, &c, &s, false), error;
    OfficeBook book;
    CHECK(office_book(a, d, 1000, &book, &error));
    CHECK_EQ(book.count, 3);
    if (book.count == 3) {
        CHECK_STR(book.sheets[0].name, S("Sheet1"));
        CHECK(str_starts_with(cells_of(a, &book.sheets[0]), S("A1 Name; B1 Café; A2 3.5; ")));
        CHECK(book.sheets[1].hidden && book.sheets[1].count == 3);
        CHECK_STR(book.sheets[2].absent, S("a chart"));
    }
    cfbw_free(&c);
    array_free(&s);
    d = xls97(a, &c, &s, true);
    CHECK(!office_book(a, d, 1000, &book, &error));
    CHECK_STR(error, S("it is protected by a password"));
    cfbw_free(&c);
    array_free(&s);
    arena_free(a);
}

TEST(office_book_refuses_what_is_not_a_spreadsheet) {
    Arena *a = arena_new(0);
    ZipWriter w;
    Str d = docx(a, &w, "<w:p><w:r><w:t>words</w:t></w:r></w:p>"), error;
    OfficeBook book;
    CHECK(!office_book(a, d, 1000, &book, &error));
    CHECK_STR(error, S("it is not a spreadsheet Wye reads"));
    CHECK(!office_book(a, S("a,b\n1,2\n"), 1000, &book, &error));
    CHECK_STR(error, S("it is not a spreadsheet Wye reads"));
    zw_free(&w);
    arena_free(a);
}

// The size is looked at before a byte is read, so a short buffer stands for a huge file.
TEST(office_book_and_csv_refuse_a_file_too_large) {
    Arena *a = arena_new(0);
    OfficeBook book;
    Str error, huge = {"PK", (usize)OFFICE_FILE_MAX + 1};
    CHECK(!office_book(a, huge, 1000, &book, &error));
    CHECK_STR(error, S("it is larger than 200 MB"));
    CHECK_EQ(book.count, 0);
    error = S("");
    CHECK(!office_csv(a, huge, 1000, &book, &error));
    CHECK_STR(error, S("it is larger than 200 MB"));
    arena_free(a);
}

TEST(office_csv_records_as_rows) {
    Arena *a = arena_new(0);
    OfficeBook book;
    Str error;
    CHECK(office_csv(a, S("\xEF\xBB\xBFname,note\r\nAda,\"one, \"\"two\"\"\nthree\"\n\n,4,extra\n"),
                     1000, &book, &error));
    CHECK_EQ(book.count, 1);
    if (book.count == 1) {
        CHECK_STR(book.sheets[0].name, S(""));
        CHECK(!book.sheets[0].hidden);
        CHECK_STR(error, S(""));
        CHECK_STR(cells_of(a, &book.sheets[0]),
                  S("A1 name; B1 note; A2 Ada; B2 one, \"two\"\nthree; B4 4; C4 extra"));
        CHECK_EQ(book.sheets[0].max_row, 3);
    }
    // Semicolons when the first line has more of them.
    CHECK(office_csv(a, S("a;b;c,d\n1;2\n"), 1000, &book, &error));
    CHECK(book.count && str_eq(cells_of(a, &book.sheets[0]), S("A1 a; B1 b; C1 c,d; A2 1; B2 2")));
    CHECK(office_csv(a, S("1,2,3\n4,5,6\n"), 4, &book, &error));
    CHECK(book.count && book.sheets[0].count == 4 && book.sheets[0].too_many &&
          book.sheets[0].max_row == 1);
    CHECK(office_csv(a, S(""), 1000, &book, &error));
    CHECK(book.count == 1 && book.sheets[0].count == 0);
    CHECK(!office_csv(a, S("a,b\n\"open,\n\n"), 1000, &book, &error));
    CHECK_STR(error, S("line 2: a quoted field is not closed"));
    CHECK(!office_csv(a, S("a\n\"x\"y\n"), 1000, &book, &error));
    CHECK_STR(error, S("line 2: a quoted field goes on after its closing quote"));
    arena_free(a);
}
