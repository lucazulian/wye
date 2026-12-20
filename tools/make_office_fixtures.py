#!/usr/bin/env python3
"""Writes the fixtures of the documents read for the agent (ai/office).

tests/data/office/mixed.zip: fuzz/zip_writer.h, which the unit tests build their archives
with, deflates with fixed Huffman codes only; zlib, which Python's zipfile uses, writes
dynamic ones. tests/app/fixtures/attachments: report.docx, archive.zip, long.docx, locked.docx
(a compound file as Office writes one for a document behind a password) and blob.bin. Run with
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


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    mixed()
    attachments()
