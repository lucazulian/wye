#!/usr/bin/env python3
"""Writes the fixtures of the documents read for the agent (office/office).

tests/data/office/mixed.zip: fuzz/zip_writer.h, which the unit tests build their archives
with, deflates with fixed Huffman codes only; zlib, which Python's zipfile uses, writes
dynamic ones. tests/app/fixtures/attachments: report.docx, archive.zip, long.docx, locked.docx
(a compound file as Office writes one for a document behind a password) and blob.bin.
tests/app/fixtures/sheets: budget.xlsx, plan.ods, people.csv and long.csv, shown as tables. Run with
python3 -I from the repository's root; the output is the same at every run (fixed dates).
"""
import os
import zipfile

OUT = os.path.join("tests", "data", "office")
DATE = (2024, 3, 15, 12, 0, 0)


def add(z, name, data, method=zipfile.ZIP_DEFLATED):
    info = zipfile.ZipInfo(name, DATE)
    info.compress_type = method
    z.writestr(info, data, compresslevel=9)


def mixed():
    with zipfile.ZipFile(os.path.join(OUT, "mixed.zip"), "w") as z:
        add(z, "notes/", b"", zipfile.ZIP_STORED)
        long = "".join("line %04d of a long text\n" % i for i in range(2000))
        add(z, "notes/long.txt", long.encode())
        add(z, "readme.md", "# Read me\n\nCafé au lait.\n".encode())
        add(z, "picture.bin", bytes(range(256)) * 4)




ATTACH = os.path.join("tests", "app", "fixtures", "attachments")

DOCX_TYPES = """<?xml version="1.0" encoding="UTF-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="xml" ContentType="application/xml"/>
<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
</Types>"""

DOCX_RELS = """<?xml version="1.0" encoding="UTF-8"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>
</Relationships>"""

W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'


def docx(paragraphs):
    body = "".join(paragraphs)
    doc = '<?xml version="1.0" encoding="UTF-8"?><w:document %s><w:body>%s</w:body></w:document>' % (W, body)
    from io import BytesIO
    out = BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        add(z, "[Content_Types].xml", DOCX_TYPES)
        add(z, "_rels/.rels", DOCX_RELS)
        add(z, "word/document.xml", doc)
    return out.getvalue()


def para(text, style=None):
    ppr = '<w:pPr><w:outlineLvl w:val="0"/></w:pPr>' if style == "heading" else ""
    return "<w:p>%s<w:r><w:t>%s</w:t></w:r></w:p>" % (ppr, text)


def cfb(streams):
    """A compound file whose streams are all 4096 bytes or more, so no mini stream is needed."""
    import struct
    sectors = []
    starts = []
    for _, data in streams:
        data = data + b"\0" * (-len(data) % 512)
        starts.append(len(sectors))
        sectors += [data[i:i + 512] for i in range(0, len(data), 512)]
    dir_sector = len(sectors)
    entries = [("Root Entry", 5, 1, 0xFFFFFFFF, 0xFFFFFFFE, 0)]
    for i, (name, data) in enumerate(streams):
        right = i + 2 if i + 1 < len(streams) else 0xFFFFFFFF
        entries.append((name, 2, 0xFFFFFFFF, right, starts[i], len(data)))
    raw = b""
    for name, kind, child, right, start, size in entries:
        n = (name + "\0").encode("utf-16-le")
        raw += n + b"\0" * (64 - len(n)) + struct.pack("<HBBIII", len(n), kind, 1, 0xFFFFFFFF, right, child)
        raw += b"\0" * 36 + struct.pack("<III", start, size, 0)
    raw += b"\0" * (-len(raw) % 512)
    sectors += [raw[i:i + 512] for i in range(0, len(raw), 512)]
    fat_sector = len(sectors)
    fat = []
    for i, (_, data) in enumerate(streams):
        count = (len(data) + 511) // 512
        fat += [starts[i] + k + 1 for k in range(count - 1)] + [0xFFFFFFFE]
    fat += [0xFFFFFFFE] * ((len(raw) // 512) - 1 and 1) if len(raw) > 512 else [0xFFFFFFFE]
    fat.append(0xFFFFFFFD)
    fat += [0xFFFFFFFF] * (128 - len(fat))
    sectors.append(struct.pack("<128I", *fat))
    header = b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1" + b"\0" * 16 + struct.pack("<HHHHH", 0x3E, 3, 0xFFFE, 9, 6)
    header += b"\0" * 10 + struct.pack("<IIIIIIII", 1, dir_sector, 0, 4096, 0xFFFFFFFE, 0, 0xFFFFFFFE, 0)
    header += struct.pack("<I", fat_sector) + b"\xff" * (4 * 108)
    return header + b"".join(sectors)


def attachments():
    report = docx([para("Quarterly report", "heading"), para("Sales grew by 12% in the third quarter."),
                   para("Caffè e tè.")])
    with open(os.path.join(ATTACH, "report.docx"), "wb") as f:
        f.write(report)
    with zipfile.ZipFile(os.path.join(ATTACH, "archive.zip"), "w") as z:
        add(z, "notes.txt", "Remember the milk.\n")
        add(z, "report.docx", report, zipfile.ZIP_STORED)
        add(z, "logo.bin", bytes(range(256)))
    # A text that is too long to go in a message: by path.
    long = [para("Line %04d of a long report, with some words to make it long." % i) for i in range(1500)]
    with open(os.path.join(ATTACH, "long.docx"), "wb") as f:
        f.write(docx(long))
    # What Office writes for a file kept behind a password: a compound file of its encryption.
    with open(os.path.join(ATTACH, "locked.docx"), "wb") as f:
        f.write(cfb([("EncryptionInfo", b"\4\0\4\0" + b"\0" * 4092), ("EncryptedPackage", b"\1" * 4096)]))
    with open(os.path.join(ATTACH, "blob.bin"), "wb") as f:
        f.write(b"\0\1\2\3binary bytes\xff\xfe")


SHEETS = os.path.join("tests", "app", "fixtures", "sheets")
REL = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
SML = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"'


def xlsx_sheet(rows):
    """rows: (row number, [(column letter, attributes, inner XML)])."""
    out = []
    for r, cells in rows:
        cs = "".join('<c r="%s%d"%s>%s</c>' % (c, r, attrs, inner) for c, attrs, inner in cells)
        out.append('<row r="%d">%s</row>' % (r, cs))
    return '<?xml version="1.0" encoding="UTF-8"?><worksheet %s><sheetData>%s</sheetData></worksheet>' % (
        SML, "".join(out))


def budget():
    types = """<?xml version="1.0" encoding="UTF-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="xml" ContentType="application/xml"/>
<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>
</Types>"""
    root = """<?xml version="1.0" encoding="UTF-8"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Id="rId1" Type="%sofficeDocument" Target="xl/workbook.xml"/>
</Relationships>""" % REL
    workbook = ('<?xml version="1.0" encoding="UTF-8"?><workbook %s xmlns:r="%s"><sheets>'
                '<sheet name="Costs" sheetId="1" r:id="rId1"/><sheet name="Notes" sheetId="2" r:id="rId2"/>'
                '<sheet name="Draft" sheetId="3" state="hidden" r:id="rId3"/></sheets></workbook>') % (SML, REL[:-1])
    rels = ('<?xml version="1.0" encoding="UTF-8"?><Relationships '
            'xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId1" Type="%sworksheet" Target="worksheets/sheet1.xml"/>'
            '<Relationship Id="rId2" Type="%sworksheet" Target="worksheets/sheet2.xml"/>'
            '<Relationship Id="rId3" Type="%sworksheet" Target="worksheets/sheet3.xml"/>'
            '<Relationship Id="rId4" Type="%ssharedStrings" Target="sharedStrings.xml"/>'
            '<Relationship Id="rId5" Type="%sstyles" Target="styles.xml"/></Relationships>') % ((REL,) * 5)
    strings = ["Item", "Amount", "Date", "Rent", "Food", "Total"]
    sst = '<?xml version="1.0" encoding="UTF-8"?><sst %s>%s</sst>' % (
        SML, "".join("<si><t>%s</t></si>" % t for t in strings))
    styles = ('<?xml version="1.0" encoding="UTF-8"?><styleSheet %s><cellXfs>'
              '<xf numFmtId="0"/><xf numFmtId="14"/></cellXfs></styleSheet>') % SML

    def s(i):
        return (' t="s"', "<v>%d</v>" % i)

    costs = xlsx_sheet([
        (1, [("A",) + s(0), ("B",) + s(1), ("C",) + s(2)]),
        (2, [("A",) + s(3), ("B", "", "<v>1200</v>"), ("C", ' s="1"', "<v>45366</v>")]),
        (3, [("A",) + s(4), ("B", "", "<v>350.5</v>"), ("C", ' s="1"', "<v>45367</v>")]),
        (4, [("A",) + s(5), ("B", "", "<f>SUM(B2:B3)</f><v>1550.5</v>")]),
    ])
    notes = xlsx_sheet([
        (1, [("A", ' t="inlineStr"', "<is><t>Prices include VAT</t></is>")]),
        (3, [("A", ' t="inlineStr"', "<is><t>Updated monthly</t></is>")]),
    ])
    draft = xlsx_sheet([(2, [("B", ' t="inlineStr"', "<is><t>not yet</t></is>")])])
    with zipfile.ZipFile(os.path.join(SHEETS, "budget.xlsx"), "w") as z:
        add(z, "[Content_Types].xml", types)
        add(z, "_rels/.rels", root)
        add(z, "xl/workbook.xml", workbook)
        add(z, "xl/_rels/workbook.xml.rels", rels)
        add(z, "xl/sharedStrings.xml", sst)
        add(z, "xl/styles.xml", styles)
        add(z, "xl/worksheets/sheet1.xml", costs)
        add(z, "xl/worksheets/sheet2.xml", notes)
        add(z, "xl/worksheets/sheet3.xml", draft)


def plan():
    ns = ('xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" '
          'xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0" '
          'xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"')

    def cell(text, attrs='office:value-type="string"'):
        return "<table:table-cell %s><text:p>%s</text:p></table:table-cell>" % (attrs, text)

    rows = [
        cell("Task") + cell("Done"),
        cell("Write") + cell("TRUE", 'office:value-type="boolean" office:boolean-value="true"'),
        cell("Test") + cell("FALSE", 'office:value-type="boolean" office:boolean-value="false"'),
    ]
    body = "".join("<table:table-row>%s</table:table-row>" % r for r in rows)
    body += ('<table:table-row table:number-rows-repeated="1048573"><table:table-cell '
             'table:number-columns-repeated="1024"/></table:table-row>')
    content = ('<?xml version="1.0" encoding="UTF-8"?><office:document-content %s><office:body>'
               '<office:spreadsheet><table:table table:name="Plan">%s</table:table>'
               '</office:spreadsheet></office:body></office:document-content>') % (ns, body)
    with zipfile.ZipFile(os.path.join(SHEETS, "plan.ods"), "w") as z:
        add(z, "mimetype", "application/vnd.oasis.opendocument.spreadsheet", zipfile.ZIP_STORED)
        add(z, "content.xml", content)


def spreadsheets():
    os.makedirs(SHEETS, exist_ok=True)
    budget()
    plan()
    with open(os.path.join(SHEETS, "people.csv"), "w", newline="") as f:
        f.write('name,city,age\nAda,"London, UK",36\nLinus,Helsinki,54\n')
    with open(os.path.join(SHEETS, "long.csv"), "w", newline="") as f:
        f.write("n,square\n" + "".join("%d,%d\n" % (i, i * i) for i in range(1, 1501)))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    mixed()
    attachments()
    spreadsheets()
