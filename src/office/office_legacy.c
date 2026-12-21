// The binary files of Office 97-2003 and RTF, read for their text.
//
// Word, Excel and PowerPoint 97-2003 files are compound files ([MS-CFB]): a small FAT file
// system of streams in one file. A Word document's text is its piece table ([MS-DOC] 2.4.1);
// a workbook's cells are BIFF8 records ([MS-XLS]); a presentation's text is in the text atoms
// of its slides, found through its persist directory ([MS-PPT]). RTF is read as its groups and
// control words.
#include "office/office_parts.h"
#include "text/encoding.h"

#include "base/utf8.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u16 le16(const u8 *p) {
    return (u16)(p[0] | p[1] << 8);
}

static u32 le32(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static bool fail(Str *error, const char *why) {
    *error = str_from_cstr(why);
    return false;
}

// --- compound files -------------------------------------------------------------------------

#define CFB_FREE 0xffffffffu
#define CFB_END 0xfffffffeu
#define CFB_HEADER 512
#define CFB_DIR_ENTRY 128
#define CFB_HEADER_DIFAT 109

typedef struct Cfb {
    Str data;
    u32 shift; // of a sector's size: 9 or 12
    u32 *fat;  // next sector of each sector
    u32 fat_len;
    u32 *mini_fat;
    u32 mini_len;
    Str mini;      // the mini stream, which holds the small streams
    u32 cutoff;    // streams smaller than this are in the mini stream
    const u8 *dir; // the directory's entries, read whole
    u32 dir_count;
} Cfb;

static usize sector_size(const Cfb *c) {
    return (usize)1 << c->shift;
}

static const u8 *sector(const Cfb *c, u32 n) {
    usize at = ((usize)n + 1) << c->shift;
    if (n >= CFB_END - 16 || at > c->data.len || c->data.len - at < sector_size(c)) return NULL;
    return (const u8 *)c->data.ptr + at;
}

// A chain of sectors through a FAT, copied into one buffer of at most max bytes. False when
// the chain leaves the file, loops, or ends before max.
static bool read_chain(Arena *a, const Cfb *c, const u32 *fat, u32 fat_len, u32 start, usize unit,
                       Str base, usize max, Str *out) {
    u8 *buf = arena_push(a, max ? max : 1, 1);
    usize len = 0;
    u32 n = start, steps = 0;
    while (len < max) {
        if (n >= fat_len || steps++ > fat_len) return false;
        const u8 *from;
        if (base.ptr) {
            usize at = (usize)n * unit;
            if (at > base.len || base.len - at < unit) return false;
            from = (const u8 *)base.ptr + at;
        } else {
            from = sector(c, n);
            if (!from) return false;
        }
        usize take = MIN(unit, max - len);
        memcpy(buf + len, from, take);
        len += take;
        n = fat[n];
    }
    *out = (Str){(const char *)buf, len};
    return true;
}

static bool cfb_open(Cfb *c, Arena *a, Str data) {
    const u8 *h = (const u8 *)data.ptr;
    *c = (Cfb){.data = data};
    if (data.len < CFB_HEADER || memcmp(h, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8)) return false;
    c->shift = le16(h + 0x1e);
    if ((c->shift != 9 && c->shift != 12) || le16(h + 0x20) != 6) return false;
    c->cutoff = le32(h + 0x38);
    u32 fat_sectors = le32(h + 0x2c), difat_sector = le32(h + 0x44), difat_count = le32(h + 0x48);
    usize per_sector = sector_size(c) / 4;
    usize most = data.len >> c->shift; // sectors there can be
    if (fat_sectors > most || difat_count > most) return false;
    // The sectors of the FAT: 109 in the header, the rest in a chain of DIFAT sectors.
    u32 *fat_at = arena_alloc_n(a, u32, fat_sectors ? fat_sectors : 1);
    u32 found = 0;
    for (u32 i = 0; i < CFB_HEADER_DIFAT && found < fat_sectors; i++)
        fat_at[found++] = le32(h + 0x4c + i * 4);
    for (u32 d = 0, n = difat_sector; d < difat_count && found < fat_sectors; d++) {
        const u8 *s = sector(c, n);
        if (!s) return false;
        for (usize i = 0; i + 1 < per_sector && found < fat_sectors; i++)
            fat_at[found++] = le32(s + i * 4);
        n = le32(s + (per_sector - 1) * 4);
    }
    if (found < fat_sectors) return false;
    c->fat_len = (u32)MIN((usize)fat_sectors * per_sector, most);
    c->fat = arena_alloc_n(a, u32, c->fat_len ? c->fat_len : 1);
    for (u32 i = 0; i < fat_sectors; i++) {
        const u8 *s = sector(c, fat_at[i]);
        if (!s) return false;
        for (usize k = 0; k < per_sector && i * per_sector + k < c->fat_len; k++)
            c->fat[i * per_sector + k] = le32(s + k * 4);
    }
    // The directory: a chain of sectors, as long as it goes.
    u32 dir_sectors = 0;
    for (u32 n = le32(h + 0x30); n < c->fat_len && dir_sectors <= c->fat_len; n = c->fat[n])
        dir_sectors++;
    if (!dir_sectors || dir_sectors > c->fat_len) return false;
    Str dir;
    if (!read_chain(a, c, c->fat, c->fat_len, le32(h + 0x30), sector_size(c), (Str){0},
                    (usize)dir_sectors << c->shift, &dir))
        return false;
    c->dir = (const u8 *)dir.ptr;
    c->dir_count = (u32)(dir.len / CFB_DIR_ENTRY);
    // The mini FAT, and the mini stream: the root entry's stream.
    u32 mini_sectors = le32(h + 0x40);
    if (mini_sectors > most) return false;
    if (mini_sectors) {
        Str mf;
        if (!read_chain(a, c, c->fat, c->fat_len, le32(h + 0x3c), sector_size(c), (Str){0},
                        (usize)mini_sectors << c->shift, &mf))
            return false;
        c->mini_fat = (u32 *)arena_alloc_n(a, u32, mf.len / 4);
        c->mini_len = (u32)(mf.len / 4);
        for (u32 i = 0; i < c->mini_len; i++) c->mini_fat[i] = le32((const u8 *)mf.ptr + i * 4);
        const u8 *root = c->dir;
        u64 size = le32(root + 0x78);
        if (size > data.len || !read_chain(a, c, c->fat, c->fat_len, le32(root + 0x74),
                                           sector_size(c), (Str){0}, (usize)size, &c->mini))
            return false;
    }
    return true;
}

static bool entry_named(const u8 *e, const char *name) {
    usize n = strlen(name), len = le16(e + 0x40);
    if (len != (n + 1) * 2 || len > 64) return false;
    for (usize i = 0; i < n; i++)
        if (le16(e + i * 2) != (u8)name[i]) return false;
    return true;
}

// A stream directly in the root storage, by name: the tree of the root's children is walked,
// so a stream of the same name inside an embedded object is not taken for it.
static const u8 *cfb_find(const Cfb *c, const char *name) {
    if (!c->dir_count) return NULL;
    u32 stack[64], top = 0, visits = 0;
    u32 first = le32(c->dir + 0x4c);
    if (first < c->dir_count) stack[top++] = first;
    while (top && visits++ < c->dir_count) {
        u32 i = stack[--top];
        const u8 *e = c->dir + (usize)i * CFB_DIR_ENTRY;
        if (e[0x42] == 2 && entry_named(e, name)) return e;
        u32 left = le32(e + 0x44), right = le32(e + 0x48);
        if (left < c->dir_count && top < ARRAY_LEN(stack)) stack[top++] = left;
        if (right < c->dir_count && top < ARRAY_LEN(stack)) stack[top++] = right;
    }
    return NULL;
}

static bool cfb_stream(const Cfb *c, Arena *a, const char *name, Str *out) {
    const u8 *e = cfb_find(c, name);
    if (!e) return false;
    u64 size = le32(e + 0x78);
    if (size > OFFICE_PART_MAX || size > c->data.len) return false;
    u32 start = le32(e + 0x74);
    if (size < c->cutoff)
        return read_chain(a, c, c->mini_fat, c->mini_len, start, 64, c->mini, (usize)size, out);
    return read_chain(a, c, c->fat, c->fat_len, start, sector_size(c), (Str){0}, (usize)size, out);
}

OfficeKind office_cfb_kind(Str bytes) {
    ArenaMark scratch = scratch_begin(NULL);
    Cfb c;
    OfficeKind kind = OFFICE_NONE;
    if (cfb_open(&c, scratch.arena, bytes)) {
        if (cfb_find(&c, "EncryptedPackage"))
            kind = OFFICE_PROTECTED;
        else if (cfb_find(&c, "WordDocument"))
            kind = OFFICE_WORD97;
        else if (cfb_find(&c, "Workbook") || cfb_find(&c, "Book"))
            kind = OFFICE_EXCEL97;
        else if (cfb_find(&c, "PowerPoint Document"))
            kind = OFFICE_POWERPOINT97;
    }
    scratch_end(scratch);
    return kind;
}

// --- text in the encodings of these files ---------------------------------------------------

static void put_utf16(ByteBuf *b, const u8 *p, usize chars) {
    ArenaMark scratch = scratch_begin(NULL);
    office_buf_put(b, encoding_decode(scratch.arena, ENCODING_UTF16LE,
                                      (Str){(const char *)p, chars * 2}, NULL));
    scratch_end(scratch);
}

static void put_cp1252(ByteBuf *b, const u8 *p, usize n) {
    ArenaMark scratch = scratch_begin(NULL);
    office_buf_put(
        b, encoding_decode(scratch.arena, ENCODING_WINDOWS_1252, (Str){(const char *)p, n}, NULL));
    scratch_end(scratch);
}

static void put_cp(ByteBuf *b, u32 cp) {
    u8 u[4];
    if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
    array_append(b, u, utf8_encode(cp, u));
}

// --- Word 97-2003 ----------------------------------------------------------------------------

#define FIB_FLAGS 0x0a
#define FIB_CCP_TEXT 0x4c
#define FIB_CCP_FTN 0x50
#define FIB_CCP_HDD 0x54
#define FIB_CCP_ATN 0x5c
#define FIB_CCP_EDN 0x60
#define FIB_CCP_TXBX 0x64
#define FIB_FC_CLX 0x1a2
#define FIB_LEN 0x1aa

typedef struct Piece {
    u32 cp, cp_end, fc;
    bool compressed; // 8-bit characters in Windows 1252, else UTF-16
} Piece;

// The characters [from, to) of the document, through its piece table, as UTF-16 code units;
// cp1252: what each byte of an 8-bit piece stands for.
static void word_chars(const Piece *pieces, u32 count, Str doc, const u32 *cp1252, u32 from, u32 to,
                       U32Array *out) {
    for (u32 i = 0; i < count; i++) {
        const Piece *p = &pieces[i];
        u32 a = MAX(from, p->cp), b = MIN(to, p->cp_end);
        for (u32 cp = a; cp < b; cp++) {
            usize at = p->compressed ? p->fc / 2 + (cp - p->cp) : p->fc + (usize)(cp - p->cp) * 2;
            if (p->compressed && at < doc.len)
                array_push(out, cp1252[(u8)doc.ptr[at]]);
            else if (!p->compressed && at + 1 < doc.len)
                array_push(out, le16((const u8 *)doc.ptr + at));
        }
    }
}

// Word's text into blocks: paragraph marks end paragraphs; a field's code (between its begin
// and separator marks) is dropped and its result kept; cells end with a cell mark and rows
// with one more, written as "a | b" lines. note_mark: what an automatically numbered note
// mark becomes, counted in *notes ("[^N]" in the text, "[^N]: " at the start of a note).
static void word_blocks97(Arena *a, const U32Array *chars, OfficeOut *o, bool note_text,
                          u32 *notes) {
    ByteBuf para = {0};
    u32 field_code = 0, depth = 0; // nested fields; field_code: depth at which code is shown
    bool cell = false;
    u16 high = 0;
    for (usize i = 0; i <= chars->len; i++) {
        u32 c = i < chars->len ? chars->items[i] : 0x0d;
        if (c >= 0xd800 && c <= 0xdbff) {
            high = (u16)c;
            continue;
        }
        if (c >= 0xdc00 && c <= 0xdfff && high)
            c = 0x10000 + ((u32)(high - 0xd800) << 10) + (c - 0xdc00);
        high = 0;
        if (c == 0x13) {
            depth++;
            if (!field_code) field_code = depth;
            continue;
        }
        if (c == 0x14 || c == 0x15) {
            if (field_code == depth) field_code = 0;
            if (c == 0x15 && depth) depth--;
            continue;
        }
        if (field_code && c != 0x0d) continue;
        switch (c) {
        case 0x0d:
        case 0x0c:
            cell = false;
            office_block(o, (Str){(const char *)para.items, para.len}, false);
            para.len = 0;
            break;
        case 0x07:
            // A cell's end, or with nothing after the last cell's, a row's.
            if (cell && para.len >= 3 && !memcmp(para.items + para.len - 3, " | ", 3)) {
                para.len -= 3;
                office_block(o, (Str){(const char *)para.items, para.len}, true);
                para.len = 0;
                cell = false;
            } else {
                office_buf_put(&para, S(" | "));
                cell = true;
            }
            break;
        case 0x0b:
            array_push(&para, '\n');
            break;
        case 0x09:
            array_push(&para, '\t');
            break;
        case 0x1e:
            array_push(&para, '-');
            break;
        case 0x02:
            ++*notes;
            office_buf_put(&para, str_fmt(a, note_text ? "[^%u]:" : "[^%u]", *notes));
            break;
        case 0x01:
        case 0x03:
        case 0x04:
        case 0x05:
        case 0x08:
        case 0x1f:
            break; // pictures, drawn objects, separators, an optional hyphen
        default:
            if (c >= 0x20) put_cp(&para, c);
        }
    }
    array_free(&para);
}

static bool word97(Arena *a, const Cfb *c, OfficeOut *o, Str *error) {
    Str doc, table;
    if (!cfb_stream(c, a, "WordDocument", &doc) || doc.len < FIB_LEN)
        return fail(error, "its WordDocument stream is missing or cut short");
    const u8 *fib = (const u8 *)doc.ptr;
    if (le16(fib) != 0xa5ec) return fail(error, "it is not a Word 97-2003 document");
    if (le16(fib + 2) < 0xc0)
        return fail(error, "it is a Word 6 or 95 document, which Wye does not read");
    u16 flags = le16(fib + FIB_FLAGS);
    if (flags & 0x0100) return fail(error, "it is protected by a password");
    if (!cfb_stream(c, a, flags & 0x0200 ? "1Table" : "0Table", &table))
        return fail(error, "its table stream is missing");
    u32 fc = le32(fib + FIB_FC_CLX), lcb = le32(fib + FIB_FC_CLX + 4);
    if (fc > table.len || lcb > table.len - fc)
        return fail(error, "its piece table is outside the file");
    // The CLX: formatting runs (0x01), then the piece table (0x02).
    const u8 *clx = (const u8 *)table.ptr + fc;
    usize at = 0;
    while (at < lcb && clx[at] == 0x01) {
        if (lcb - at < 3) return fail(error, "its piece table is malformed");
        at += 3 + le16(clx + at + 1);
    }
    if (at + 5 > lcb || clx[at] != 0x02) return fail(error, "its piece table is malformed");
    u32 plc_len = le32(clx + at + 1);
    const u8 *plc = clx + at + 5;
    if (plc_len > lcb - at - 5 || plc_len < 4 || (plc_len - 4) % 12)
        return fail(error, "its piece table is malformed");
    u32 count = (plc_len - 4) / 12;
    Piece *pieces = arena_alloc_n(a, Piece, count ? count : 1);
    for (u32 i = 0; i < count; i++) {
        const u8 *pcd = plc + (count + 1) * 4 + i * 8;
        u32 raw = le32(pcd + 2);
        pieces[i] = (Piece){le32(plc + i * 4), le32(plc + (i + 1) * 4), raw & 0x3fffffff,
                            (raw & 0x40000000) != 0};
        if (pieces[i].cp_end < pieces[i].cp || pieces[i].cp_end - pieces[i].cp > doc.len)
            return fail(error, "its piece table is malformed");
    }
    // The main text, then the notes and comments that follow it in the same character
    // positions: footnotes, headers (left out), comments, endnotes.
    u32 ccp[] = {le32(fib + FIB_CCP_TEXT), le32(fib + FIB_CCP_FTN), le32(fib + FIB_CCP_HDD),
                 le32(fib + FIB_CCP_ATN),  le32(fib + FIB_CCP_EDN), le32(fib + FIB_CCP_TXBX)};
    const char *titles[] = {NULL, NULL, NULL, "## Comments", NULL, "## Text boxes"};
    u32 cp1252[256];
    for (u32 b = 0; b < 256; b++) {
        u8 byte = (u8)b;
        Str one = encoding_decode(a, ENCODING_WINDOWS_1252, (Str){(const char *)&byte, 1}, NULL);
        bool valid;
        utf8_decode((const u8 *)one.ptr, one.len, &cp1252[b], &valid);
    }
    u32 start = 0, refs = 0, notes = 0;
    for (u32 part = 0; part < ARRAY_LEN(ccp) && !o->cut; part++) {
        if (ccp[part] > doc.len) return fail(error, "its text lengths are malformed");
        u32 from = start, to = start + ccp[part];
        start = to;
        if (part == 2 || !ccp[part]) continue;
        U32Array chars = {0};
        word_chars(pieces, count, doc, cp1252, from, to, &chars);
        if (titles[part]) office_block(o, str_from_cstr(titles[part]), false);
        word_blocks97(a, &chars, o, part != 0 && part != 5,
                      part == 0 || part == 5 ? &refs : &notes);
        array_free(&chars);
    }
    return true;
}

// --- Excel 97-2003 ---------------------------------------------------------------------------

#define BIFF_BOF 0x0809
#define BIFF_EOF 0x000a
#define BIFF_CONTINUE 0x003c
#define BIFF_FILEPASS 0x002f
#define BIFF_BOUNDSHEET 0x0085
#define BIFF_SST 0x00fc
#define BIFF_DATEMODE 0x0022
#define BIFF_FORMAT 0x041e
#define BIFF_XF 0x00e0
#define BIFF_LABELSST 0x00fd
#define BIFF_LABEL 0x0204
#define BIFF_NUMBER 0x0203
#define BIFF_RK 0x027e
#define BIFF_MULRK 0x00bd
#define BIFF_BOOLERR 0x0205
#define BIFF_FORMULA 0x0006
#define BIFF_STRING 0x0207

// A record and its CONTINUE records, read as one run of bytes that knows where each part
// starts: a string cut by a CONTINUE says again, at the cut, whether its characters are wide.
typedef struct Biff {
    Str data;        // the record's bytes, its continuations' appended
    U32Array starts; // where each continuation starts in data
    usize pos;
} Biff;

static bool biff_at_start(const Biff *b, usize at) {
    for (usize i = 0; i < b->starts.len; i++)
        if (b->starts.items[i] == at) return true;
    return false;
}

static bool biff_bytes(Biff *b, usize n, const u8 **p) {
    if (n > b->data.len - b->pos) return false;
    *p = (const u8 *)b->data.ptr + b->pos;
    b->pos += n;
    return true;
}

static bool biff_skip(Biff *b, usize n) {
    const u8 *p;
    return biff_bytes(b, n, &p);
}

// An XLUnicodeString's characters (cch of them, after its flags byte), as UTF-8.
static bool biff_chars(Biff *b, Arena *a, u32 cch, bool wide, Str *out) {
    ByteBuf buf = {0};
    for (u32 i = 0; i < cch; i++) {
        if (biff_at_start(b, b->pos)) {
            const u8 *f;
            if (!biff_bytes(b, 1, &f)) break;
            wide = *f & 1;
        }
        const u8 *p;
        if (!biff_bytes(b, wide ? 2 : 1, &p)) {
            array_free(&buf);
            return false;
        }
        if (wide)
            put_utf16(&buf, p, 1);
        else
            put_cp1252(&buf, p, 1);
    }
    *out = str_dup(a, (Str){(const char *)buf.items, buf.len});
    array_free(&buf);
    return true;
}

// A string of the SST (XLUnicodeRichExtendedString), or of a LABEL or STRING record.
static bool biff_string(Biff *b, Arena *a, bool count16, Str *out) {
    const u8 *p;
    if (!biff_bytes(b, count16 ? 3 : 2, &p)) return false;
    u32 cch = count16 ? le16(p) : p[0];
    u8 flags = p[count16 ? 2 : 1];
    u32 runs = 0, ext = 0;
    if (flags & 8) {
        if (!biff_bytes(b, 2, &p)) return false;
        runs = le16(p);
    }
    if (flags & 4) {
        if (!biff_bytes(b, 4, &p)) return false;
        ext = le32(p);
    }
    if (!biff_chars(b, a, cch, flags & 1, out)) return false;
    return biff_skip(b, (usize)runs * 4) && biff_skip(b, ext);
}

typedef struct Records {
    Str stream;
    usize pos;
} Records;

// The next record and its continuations. False at the end of the stream.
static bool next_record(Records *r, Arena *a, u16 *type, Biff *b) {
    const u8 *s = (const u8 *)r->stream.ptr;
    if (r->stream.len - r->pos < 4) return false;
    *type = le16(s + r->pos);
    usize len = le16(s + r->pos + 2);
    if (len > r->stream.len - r->pos - 4) return false;
    ByteBuf data = {0};
    array_free(&b->starts);
    array_append(&data, s + r->pos + 4, len);
    r->pos += 4 + len;
    while (*type != BIFF_CONTINUE && r->stream.len - r->pos >= 4 &&
           le16(s + r->pos) == BIFF_CONTINUE) {
        usize more = le16(s + r->pos + 2);
        if (more > r->stream.len - r->pos - 4) break;
        array_push(&b->starts, (u32)data.len);
        array_append(&data, s + r->pos + 4, more);
        r->pos += 4 + more;
    }
    b->data = str_dup(a, (Str){(const char *)data.items, data.len});
    b->pos = 0;
    array_free(&data);
    return true;
}

static f64 rk_value(u32 rk) {
    f64 v;
    if (rk & 2) {
        v = (f64)((i32)rk >> 2);
    } else {
        u64 bits = (u64)(rk & 0xfffffffcu) << 32;
        memcpy(&v, &bits, sizeof v);
    }
    return rk & 1 ? v / 100 : v;
}

// A number as the shortest text that reads back as itself.
static Str number_text(Arena *a, f64 v) {
    char buf[40];
    snprintf(buf, sizeof buf, "%.15g", v);
    if (strtod(buf, NULL) != v) snprintf(buf, sizeof buf, "%.17g", v);
    return str_dup(a, str_from_cstr(buf));
}

typedef struct Book {
    Arena *a;
    Array(Str) strings;
    U32Array xf_formats;
    U32Array date_formats; // custom formats that are dates
    U32Array other_formats;
    bool date1904;
} Book;

static Str book_number(Book *k, u16 xf, f64 v) {
    if (isnan(v) || isinf(v)) return S("");
    u32 id = xf < k->xf_formats.len ? k->xf_formats.items[xf] : 0;
    bool date = office_builtin_date(id);
    for (usize i = 0; i < k->date_formats.len; i++) date |= k->date_formats.items[i] == id;
    for (usize i = 0; i < k->other_formats.len; i++)
        if (k->other_formats.items[i] == id) date = false;
    Str d = date ? office_excel_date(k->a, v, k->date1904) : S("");
    return d.len ? d : number_text(k->a, v);
}

static Str biff_error(u8 code) {
    switch (code) {
    case 0x00:
        return S("#NULL!");
    case 0x07:
        return S("#DIV/0!");
    case 0x0f:
        return S("#VALUE!");
    case 0x17:
        return S("#REF!");
    case 0x1d:
        return S("#NAME?");
    case 0x24:
        return S("#NUM!");
    default:
        return S("#N/A");
    }
}

static void biff_sheet(Book *k, Str stream, usize at, OfficeCells *cells) {
    Records r = {stream, at};
    Biff b = {0};
    u16 type;
    u32 string_row = 0, string_col = 0;
    bool string_next = false; // the next STRING record is a formula's value
    for (u32 n = 0; next_record(&r, k->a, &type, &b); n++) {
        const u8 *p = (const u8 *)b.data.ptr;
        usize len = b.data.len;
        if (type == BIFF_EOF || (type == BIFF_BOF && n)) break;
        if (len < 6 && type != BIFF_STRING) continue;
        u32 row = len >= 6 ? le16(p) : 0, col = len >= 6 ? le16(p + 2) : 0;
        u16 xf = len >= 6 ? le16(p + 4) : 0;
        if (type == BIFF_LABELSST && len >= 10) {
            u32 i = le32(p + 6);
            if (i < k->strings.len) office_add_cell(cells, row, col, k->strings.items[i]);
        } else if (type == BIFF_LABEL) {
            Str s;
            b.pos = 6;
            if (biff_string(&b, k->a, true, &s)) office_add_cell(cells, row, col, s);
        } else if (type == BIFF_NUMBER && len >= 14) {
            f64 v;
            memcpy(&v, p + 6, sizeof v);
            office_add_cell(cells, row, col, book_number(k, xf, v));
        } else if (type == BIFF_RK && len >= 10) {
            office_add_cell(cells, row, col, book_number(k, xf, rk_value(le32(p + 6))));
        } else if (type == BIFF_MULRK) {
            for (usize i = 0; 4 + i * 6 + 6 <= len - 2; i++)
                office_add_cell(cells, row, col + (u32)i,
                                book_number(k, le16(p + 4 + i * 6), rk_value(le32(p + 6 + i * 6))));
        } else if (type == BIFF_BOOLERR && len >= 8) {
            office_add_cell(cells, row, col,
                            p[7]   ? biff_error(p[6])
                            : p[6] ? S("TRUE")
                                   : S("FALSE"));
        } else if (type == BIFF_FORMULA && len >= 14) {
            const u8 *v = p + 6;
            if (le16(v + 6) != 0xffff) {
                f64 d;
                memcpy(&d, v, sizeof d);
                office_add_cell(cells, row, col, book_number(k, xf, d));
            } else if (v[0] == 0) {
                string_next = true, string_row = row, string_col = col;
            } else if (v[0] == 1) {
                office_add_cell(cells, row, col, v[2] ? S("TRUE") : S("FALSE"));
            } else if (v[0] == 2) {
                office_add_cell(cells, row, col, biff_error(v[2]));
            }
        } else if (type == BIFF_STRING && string_next) {
            Str s;
            b.pos = 0;
            if (biff_string(&b, k->a, true, &s)) office_add_cell(cells, string_row, string_col, s);
            string_next = false;
        }
    }
    array_free(&b.starts);
}

typedef struct Sheet97 {
    Str name;
    u32 at;
    u8 state, kind;
} Sheet97;
typedef Array(Sheet97) Sheets97;

// The workbook's globals: its strings, its formats and the list of its sheets.
static bool excel97_open(Book *k, const Cfb *c, Str *stream, Sheets97 *sheets, Str *error) {
    Arena *a = k->a;
    if (!cfb_stream(c, a, "Workbook", stream)) {
        if (cfb_find(c, "Book"))
            return fail(error, "it is an Excel 5 or 95 workbook, which Wye does not read");
        return fail(error, "its Workbook stream is missing");
    }
    Records r = {*stream, 0};
    Biff b = {0};
    u16 type;
    bool ok = true;
    for (u32 n = 0; ok && next_record(&r, a, &type, &b); n++) {
        const u8 *p = (const u8 *)b.data.ptr;
        usize len = b.data.len;
        if (n == 0 && (type != BIFF_BOF || len < 4 || le16(p) != 0x0600)) {
            ok = fail(error, "it is not a BIFF8 workbook (Excel 97-2003)");
        } else if (type == BIFF_FILEPASS) {
            ok = fail(error, "it is protected by a password");
        } else if (type == BIFF_EOF) {
            break;
        } else if (type == BIFF_DATEMODE && len >= 2) {
            k->date1904 = le16(p) == 1;
        } else if (type == BIFF_XF && len >= 4) {
            array_push(&k->xf_formats, le16(p + 2));
        } else if (type == BIFF_FORMAT && len >= 2) {
            Str code;
            b.pos = 2;
            u16 id = le16(p);
            if (biff_string(&b, a, true, &code))
                array_push(office_format_is_date(code) ? &k->date_formats : &k->other_formats, id);
        } else if (type == BIFF_BOUNDSHEET && len >= 8) {
            Str name = S("");
            b.pos = 6;
            biff_string(&b, a, false, &name);
            array_push(sheets, ((Sheet97){name, le32(p), p[4] & 3, p[5]}));
        } else if (type == BIFF_SST && len >= 8) {
            u32 unique = le32(p + 4);
            b.pos = 8;
            for (u32 i = 0; i < unique && i < 4000000; i++) {
                Str s;
                if (!biff_string(&b, a, true, &s)) break;
                array_push(&k->strings, s);
            }
        }
    }
    array_free(&b.starts);
    return ok;
}

// A sheet's cells, or why it has none.
static Str excel97_read(Book *k, Str stream, const Sheet97 *s, OfficeCells *cells) {
    if (s->kind == 2) return S("a chart");
    if (s->kind != 0 || s->at >= stream.len) return S("not a worksheet");
    biff_sheet(k, stream, s->at, cells);
    return S("");
}

static void book_free(Book *k) {
    array_free(&k->strings);
    array_free(&k->xf_formats);
    array_free(&k->date_formats);
    array_free(&k->other_formats);
}

static bool excel97(Arena *a, const Cfb *c, OfficeOut *o, Str *error) {
    Book k = {.a = a};
    Sheets97 sheets = {0};
    Str stream;
    bool ok = excel97_open(&k, c, &stream, &sheets, error);
    for (usize i = 0; ok && i < sheets.len && !o->cut; i++) {
        const Sheet97 *s = &sheets.items[i];
        office_block(o,
                     str_fmt(a, "## Sheet: %.*s%s", STR_ARG(s->name), s->state ? " (hidden)" : ""),
                     false);
        OfficeCells cells = {.max = OFFICE_TEXT_MAX_CELLS};
        Str absent = excel97_read(&k, stream, s, &cells);
        if (absent.len)
            office_block(o, str_fmt(a, "(%.*s)", STR_ARG(absent)), false);
        else
            office_sheet(a, o, &cells);
        array_free(&cells.items);
    }
    array_free(&sheets);
    book_free(&k);
    return ok;
}

bool office_excel97_book(Arena *arena, Str bytes, usize max_cells, OfficeSheets *book, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    Cfb c;
    Book k = {.a = scratch.arena};
    Sheets97 sheets = {0};
    Str stream;
    bool ok = cfb_open(&c, scratch.arena, bytes)
                  ? excel97_open(&k, &c, &stream, &sheets, error)
                  : fail(error, "it is not a well-formed compound file");
    for (usize i = 0; ok && i < sheets.len; i++) {
        const Sheet97 *s = &sheets.items[i];
        OfficeCells cells = {.max = max_cells};
        Str absent = excel97_read(&k, stream, s, &cells);
        office_sheets_add(book, s->name, s->state != 0, absent, &cells);
        array_free(&cells.items); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    array_free(&sheets);  // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    book_free(&k);        // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    return ok;
}

// --- PowerPoint 97-2003 ----------------------------------------------------------------------

#define PPT_DOCUMENT 0x03e8
#define PPT_SLIDE 0x03ee
#define PPT_SLIDE_ATOM 0x03ef
#define PPT_NOTES 0x03f0
#define PPT_SLIDE_PERSIST 0x03f3
#define PPT_SLIDE_LIST 0x0ff0
#define PPT_USER_EDIT 0x0ff5
#define PPT_TEXT_HEADER 0x0f9f
#define PPT_TEXT_CHARS 0x0fa0
#define PPT_TEXT_BYTES 0x0fa8
#define PPT_PERSIST_DIR 0x1772
#define PPT_DEPTH 32
#define PPT_PERSIST_MAX 65536

typedef struct PptText {
    u32 type; // of its TextHeaderAtom: 0 title, 6 centred title, others body
    Str text;
} PptText;

typedef Array(PptText) PptTexts;

static Str ppt_atom_text(Arena *a, u16 type, const u8 *p, usize len) {
    ByteBuf b = {0};
    if (type == PPT_TEXT_CHARS)
        put_utf16(&b, p, len / 2);
    else
        put_cp1252(&b, p, len);
    // A paragraph ends with '\r', a line inside one with '\v'.
    for (usize i = 0; i < b.len; i++)
        if (b.items[i] == '\r' || b.items[i] == 0x0b) b.items[i] = '\n';
    Str s = str_dup(a, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

// The text atoms of the records in [at, end), at any depth, each with the type of the text
// header before it.
static void ppt_texts(Arena *a, Str s, usize at, usize end, u32 depth, u32 *header, PptTexts *out) {
    const u8 *d = (const u8 *)s.ptr;
    while (end - at >= 8 && depth < PPT_DEPTH) {
        u16 ver = le16(d + at) & 0xf, type = le16(d + at + 2);
        u32 len = le32(d + at + 4);
        if (len > end - at - 8) return;
        if (ver == 0xf) {
            ppt_texts(a, s, at + 8, at + 8 + len, depth + 1, header, out);
        } else if (type == PPT_TEXT_HEADER && len >= 4) {
            *header = le32(d + at + 8);
        } else if (type == PPT_TEXT_CHARS || type == PPT_TEXT_BYTES) {
            array_push(out, ((PptText){*header, ppt_atom_text(a, type, d + at + 8, len)}));
        }
        at += 8 + len;
    }
}

static bool record_at(Str s, usize at, u16 type, usize *end) {
    const u8 *d = (const u8 *)s.ptr;
    if (at > s.len || s.len - at < 8 || le16(d + at + 2) != type) return false;
    u32 len = le32(d + at + 4);
    if (len > s.len - at - 8) return false;
    *end = at + 8 + len;
    return true;
}

typedef struct Persist {
    u32 *offsets; // by persist id; 0 for none
} Persist;

// The persist directory: the newest edit's, then the older ones' for the ids it leaves out.
static bool ppt_persist(Arena *a, Str s, u32 edit, Persist *p, u32 *doc_id) {
    const u8 *d = (const u8 *)s.ptr;
    p->offsets = arena_alloc_n(a, u32, PPT_PERSIST_MAX);
    *doc_id = 0;
    for (u32 hops = 0; hops < 1024; hops++) {
        usize end;
        if (!record_at(s, edit, PPT_USER_EDIT, &end) || end - edit < 8 + 28) return hops > 0;
        if (!*doc_id) *doc_id = le32(d + edit + 8 + 16);
        u32 dir = le32(d + edit + 8 + 12), last = le32(d + edit + 8 + 8);
        usize dir_end;
        if (!record_at(s, dir, PPT_PERSIST_DIR, &dir_end)) return false;
        for (usize at = dir + 8; dir_end - at >= 4;) {
            u32 head = le32(d + at), first = head & 0xfffff, n = head >> 20;
            at += 4;
            for (u32 i = 0; i < n && dir_end - at >= 4; i++, at += 4)
                if (first + i < PPT_PERSIST_MAX && !p->offsets[first + i])
                    p->offsets[first + i] = le32(d + at);
        }
        if (!last || last == edit) return true;
        edit = last;
    }
    return true;
}

static bool ppt97(Arena *a, const Cfb *c, OfficeOut *o, Str *error) {
    Str s, user;
    if (!cfb_stream(c, a, "PowerPoint Document", &s))
        return fail(error, "its PowerPoint Document stream is missing");
    if (!cfb_stream(c, a, "Current User", &user) || user.len < 20)
        return fail(error, "its Current User stream is missing");
    const u8 *u = (const u8 *)user.ptr;
    if (le32(u + 12) == 0xf3d1c4dfu) return fail(error, "it is protected by a password");
    Persist p;
    u32 doc_id;
    if (!ppt_persist(a, s, le32(u + 16), &p, &doc_id) || doc_id >= PPT_PERSIST_MAX)
        return fail(error, "its persist directory is malformed");
    usize doc = p.offsets[doc_id], doc_end;
    if (!record_at(s, doc, PPT_DOCUMENT, &doc_end)) return fail(error, "its document is missing");
    // The list of slides with their placeholders' text: instance 0 of SlideListWithText.
    const u8 *d = (const u8 *)s.ptr;
    usize list = 0;
    for (usize at = doc + 8; doc_end - at >= 8;) {
        u32 len = le32(d + at + 4);
        if (len > doc_end - at - 8) break;
        if (le16(d + at + 2) == PPT_SLIDE_LIST && (le16(d + at) >> 4) == 0) list = at;
        at += 8 + len;
    }
    usize list_end = 0;
    if (!list || !record_at(s, list, PPT_SLIDE_LIST, &list_end)) return true; // no slides
    u32 slide = 0;
    for (usize at = list + 8; list_end - at >= 8;) {
        u32 len = le32(d + at + 4);
        if (len > list_end - at - 8 || le16(d + at + 2) != PPT_SLIDE_PERSIST || len < 4) {
            if (len > list_end - at - 8) break;
            at += 8 + len;
            continue;
        }
        u32 persist = le32(d + at + 8);
        // The text atoms that follow, up to the next slide.
        usize next = at + 8 + len;
        while (list_end - next >= 8 && le16(d + next + 2) != PPT_SLIDE_PERSIST &&
               le32(d + next + 4) <= list_end - next - 8)
            next += 8 + le32(d + next + 4);
        PptTexts texts = {0};
        u32 header = 4;
        ppt_texts(a, s, at + 8 + len, next, 0, &header, &texts);
        // Text boxes that are no placeholders keep their text in the slide's drawing.
        usize sl = persist < PPT_PERSIST_MAX ? p.offsets[persist] : 0, sl_end;
        u32 notes_id = 0;
        PptTexts drawn = {0};
        if (record_at(s, sl, PPT_SLIDE, &sl_end)) {
            // The slide's atom is its first record.
            usize atom = sl + 8, atom_end;
            if (record_at(s, atom, PPT_SLIDE_ATOM, &atom_end) && atom_end <= sl_end &&
                atom_end - atom >= 8 + 20)
                notes_id = le32(d + atom + 8 + 16);
            u32 h = 4;
            ppt_texts(a, s, sl + 8, sl_end, 0, &h, &drawn);
        }
        for (usize i = 0; i < drawn.len; i++) {
            bool seen = false;
            for (usize k = 0; k < texts.len && !seen; k++)
                seen = str_eq(texts.items[k].text, drawn.items[i].text);
            if (!seen) array_push(&texts, drawn.items[i]);
        }
        Str title = S("");
        OfficeOut body = {0};
        for (usize i = 0; i < texts.len; i++) {
            if ((texts.items[i].type == 0 || texts.items[i].type == 6) && !title.len)
                title = texts.items[i].text;
            else
                office_block(&body, texts.items[i].text, false);
        }
        slide++;
        Str head = str_trim(title).len ? str_fmt(a, "Slide %u: %.*s", slide, STR_ARG(title))
                                       : str_fmt(a, "Slide %u", slide);
        office_block(o, office_heading(a, 2, head), false);
        if (body.text.len) office_block(o, office_out_str(a, &body), false);
        usize nt = notes_id && notes_id < PPT_PERSIST_MAX ? p.offsets[notes_id] : 0, nt_end;
        if (record_at(s, nt, PPT_NOTES, &nt_end)) {
            PptTexts notes = {0};
            u32 h = 4;
            ppt_texts(a, s, nt + 8, nt_end, 0, &h, &notes);
            OfficeOut n = {0};
            for (usize i = 0; i < notes.len; i++)
                if (notes.items[i].type == 2) office_block(&n, notes.items[i].text, false);
            if (n.text.len)
                office_block(o, str_fmt(a, "Notes:\n\n%.*s", STR_ARG(office_out_str(a, &n))),
                             false);
            office_out_free(&n);
            array_free(&notes);
        }
        office_out_free(&body);
        array_free(&texts);
        array_free(&drawn);
        at = next;
    }
    return true;
}

bool office_legacy(Arena *arena, Str bytes, OfficeKind kind, OfficeOut *o, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    Cfb c;
    bool ok;
    if (!cfb_open(&c, scratch.arena, bytes))
        ok = fail(error, "it is not a well-formed compound file");
    else if (kind == OFFICE_WORD97)
        ok = word97(scratch.arena, &c, o, error);
    else if (kind == OFFICE_EXCEL97)
        ok = excel97(scratch.arena, &c, o, error);
    else
        ok = ppt97(scratch.arena, &c, o, error);
    scratch_end(scratch);
    return ok;
}

// --- RTF -----------------------------------------------------------------------------------

#define RTF_DEPTH 256

typedef struct RtfGroup {
    bool skip;   // a destination whose text is not the document's
    u8 uc;       // characters that stand in for a \u character
    bool note;   // inside a footnote
    bool marker; // inside \listtext or \pntext: the list item's marker as text
} RtfGroup;

typedef struct Rtf {
    Arena *a;
    OfficeOut *o;
    Encoding encoding;
    ByteBuf para, bytes; // the paragraph; bytes in the code page not yet decoded
    ByteBuf marker;
    ByteBuf note;
    u32 notes;
    i32 outline; // \outlinelevel of the paragraph, -1 for none
    u32 level;   // \ilvl
    // A table: the cells of the row being read, the rows read.
    Array(Str) cells;
    Array(Str) rows;
    u32 cols;
    bool in_table;
    Array(Str) footnotes;
} Rtf;

static ByteBuf *rtf_target(Rtf *r, const RtfGroup *g) {
    return g->note ? &r->note : g->marker ? &r->marker : &r->para;
}

static void rtf_flush_bytes(Rtf *r, const RtfGroup *g) {
    if (!r->bytes.len) return;
    office_buf_put(rtf_target(r, g),
                   encoding_decode(r->a, r->encoding,
                                   (Str){(const char *)r->bytes.items, r->bytes.len}, NULL));
    r->bytes.len = 0;
}

static void rtf_flush_table(Rtf *r) {
    if (!r->rows.len) return;
    u32 rows = (u32)(r->rows.len / MAX(r->cols, 1u));
    office_table(r->o, r->rows.items, rows, r->cols);
    array_clear(&r->rows);
    r->cols = 0;
}

static void rtf_paragraph(Rtf *r, bool in_table) {
    Str text = {(const char *)r->para.items, r->para.len};
    if (in_table) {
        // Inside a cell, a paragraph is a line of the cell.
        array_push(&r->para, '\n');
        return;
    }
    rtf_flush_table(r);
    Str marker = str_trim((Str){(const char *)r->marker.items, r->marker.len});
    if (r->outline >= 0 && r->outline < 6) {
        office_block(r->o, office_heading(r->a, (u32)r->outline + 1, text), false);
    } else if (marker.len) {
        bool number = marker.ptr[0] >= '0' && marker.ptr[0] <= '9';
        office_block(r->o, office_item(r->a, r->level, number ? office_u32(marker) : 0, text),
                     true);
    } else {
        office_block(r->o, text, false);
    }
    r->para.len = 0;
    r->marker.len = 0;
}

static void rtf_cell(Rtf *r) {
    array_push(&r->cells, str_trim(str_dup(r->a, (Str){(const char *)r->para.items, r->para.len})));
    r->para.len = 0;
}

static void rtf_row(Rtf *r) {
    if (r->cells.len) {
        if (!r->cols) r->cols = (u32)MIN(r->cells.len, (usize)OFFICE_MAX_COLS);
        // Rows of another width are fitted to the first: cut or padded.
        for (u32 i = 0; i < r->cols; i++)
            array_push(&r->rows, i < r->cells.len ? r->cells.items[i] : S(""));
    }
    array_clear(&r->cells);
    r->para.len = 0;
}

// Destinations whose text is not the document's.
static bool rtf_skipped(Str word) {
    static const char *k_skip[] = {
        "fonttbl",
        "colortbl",
        "stylesheet",
        "info",
        "pict",
        "object",
        "header",
        "headerl",
        "headerr",
        "headerf",
        "footer",
        "footerl",
        "footerr",
        "footerf",
        "fldinst",
        "listtable",
        "listoverridetable",
        "rsidtbl",
        "generator",
        "themedata",
        "colorschememapping",
        "datastore",
        "latentstyles",
        "xmlnstbl",
        "filetbl",
        "revtbl",
        "bkmkstart",
        "bkmkend",
        "expandedcolortbl",
        "mmathPr",
        "pgdsctbl",
        "upr",
        "nonshppict",
    };
    for (usize i = 0; i < ARRAY_LEN(k_skip); i++)
        if (str_eq(word, str_from_cstr(k_skip[i]))) return true;
    return false;
}

bool office_rtf(Arena *arena, Str src, OfficeOut *o, Str *error) {
    ArenaMark scratch = scratch_begin(arena);
    Rtf r = {.a = scratch.arena, .o = o, .encoding = ENCODING_WINDOWS_1252, .outline = -1};
    RtfGroup stack[RTF_DEPTH];
    u32 depth = 0;
    RtfGroup g = {.uc = 1};
    u32 skip_chars = 0; // what stands in for the last \u character, still to skip
    bool ok = true, star = false;
    for (usize i = 0; i < src.len && ok;) {
        char ch = src.ptr[i];
        if (ch == '{') {
            if (depth >= RTF_DEPTH) {
                ok = fail(error, "its groups are nested too deeply");
                break;
            }
            rtf_flush_bytes(&r, &g);
            stack[depth++] = g;
            star = false;
            skip_chars = 0; // what stands in for a \u character ends with its group
            i++;
            continue;
        }
        if (ch == '}') {
            rtf_flush_bytes(&r, &g);
            skip_chars = 0;
            bool was_note = g.note;
            if (!depth) break; // the document's end; what follows is not read
            g = stack[--depth];
            if (was_note && !g.note) {
                array_push(&r.footnotes,
                           str_trim(str_dup(r.a, (Str){(const char *)r.note.items, r.note.len})));
                r.note.len = 0;
            }
            i++;
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            i++;
            continue;
        }
        if (ch != '\\') {
            if (skip_chars) {
                skip_chars--;
            } else if (!g.skip) {
                array_push(&r.bytes, (u8)ch);
            }
            i++;
            continue;
        }
        // A control symbol, or a control word with its number.
        i++;
        if (i >= src.len) break;
        char sym = src.ptr[i];
        if (!((sym >= 'a' && sym <= 'z') || (sym >= 'A' && sym <= 'Z'))) {
            i++;
            if (sym == '*') {
                star = true;
                continue;
            }
            if (sym == '\'') {
                int hi = i < src.len ? (src.ptr[i] >= 'a'   ? src.ptr[i] - 'a' + 10
                                        : src.ptr[i] >= 'A' ? src.ptr[i] - 'A' + 10
                                                            : src.ptr[i] - '0')
                                     : -1;
                int lo = i + 1 < src.len ? (src.ptr[i + 1] >= 'a'   ? src.ptr[i + 1] - 'a' + 10
                                            : src.ptr[i + 1] >= 'A' ? src.ptr[i + 1] - 'A' + 10
                                                                    : src.ptr[i + 1] - '0')
                                         : -1;
                i += 2;
                if (skip_chars) {
                    skip_chars--;
                } else if (!g.skip && hi >= 0 && hi < 16 && lo >= 0 && lo < 16) {
                    array_push(&r.bytes, (u8)(hi * 16 + lo));
                }
                continue;
            }
            if (skip_chars) {
                skip_chars--;
                continue;
            }
            if (g.skip) continue;
            rtf_flush_bytes(&r, &g);
            ByteBuf *t = rtf_target(&r, &g);
            if (sym == '\\' || sym == '{' || sym == '}') array_push(t, (u8)sym);
            if (sym == '~') office_buf_put(t, S("\xc2\xa0"));
            if (sym == '_') array_push(t, '-');
            if (sym == '\n' || sym == '\r') rtf_paragraph(&r, r.in_table);
            continue;
        }
        usize start = i;
        while (i < src.len &&
               ((src.ptr[i] >= 'a' && src.ptr[i] <= 'z') ||
                (src.ptr[i] >= 'A' && src.ptr[i] <= 'Z')) &&
               i - start < 32)
            i++;
        Str word = str_sub(src, start, i);
        bool has_num = false, neg = false;
        i32 num = 0;
        if (i < src.len && src.ptr[i] == '-') neg = true, i++;
        while (i < src.len && src.ptr[i] >= '0' && src.ptr[i] <= '9') {
            if (num < 100000000) num = num * 10 + (src.ptr[i] - '0');
            has_num = true;
            i++;
        }
        if (neg) num = -num;
        if (i < src.len && src.ptr[i] == ' ') i++;
        // A destination: skipped when it is one of those, or unknown behind \*.
        bool first_in_group = depth && start >= 2 && src.ptr[start - 2] == '{';
        if ((star && !str_eq(word, S("footnote"))) || (first_in_group && rtf_skipped(word))) {
            star = false;
            g.skip = true;
            continue;
        }
        star = false;
        if (str_eq(word, S("uc"))) {
            g.uc = (u8)CLAMP(num, 0, 8);
            continue;
        }
        if (str_eq(word, S("u")) && has_num) {
            if (skip_chars) skip_chars = 0;
            if (!g.skip) {
                rtf_flush_bytes(&r, &g);
                u32 cp = (u32)(num < 0 ? num + 65536 : num);
                put_cp(rtf_target(&r, &g), cp);
            }
            skip_chars = g.uc;
            continue;
        }
        if (skip_chars) {
            skip_chars--;
            continue;
        }
        if (str_eq(word, S("ansicpg"))) {
            r.encoding = num == 1250    ? ENCODING_WINDOWS_1250
                         : num == 1251  ? ENCODING_WINDOWS_1251
                         : num == 10000 ? ENCODING_MAC_ROMAN
                                        : ENCODING_WINDOWS_1252;
            continue;
        }
        if (str_eq(word, S("mac"))) r.encoding = ENCODING_MAC_ROMAN;
        if (g.skip) continue;
        rtf_flush_bytes(&r, &g);
        ByteBuf *t = rtf_target(&r, &g);
        if (str_eq(word, S("footnote"))) {
            g.note = true;
            r.notes++;
            office_buf_put(&r.para, str_fmt(r.a, "[^%u]", r.notes));
        } else if (str_eq(word, S("listtext")) || str_eq(word, S("pntext"))) {
            g.marker = true;
        } else if (str_eq(word, S("par")) || str_eq(word, S("sect")) || str_eq(word, S("page"))) {
            if (g.note)
                array_push(&r.note, ' ');
            else if (!g.marker)
                rtf_paragraph(&r, r.in_table);
        } else if (str_eq(word, S("pard"))) {
            r.in_table = false;
            r.outline = -1;
            r.level = 0;
        } else if (str_eq(word, S("intbl"))) {
            r.in_table = true;
        } else if (str_eq(word, S("cell"))) {
            rtf_cell(&r);
        } else if (str_eq(word, S("row"))) {
            rtf_row(&r);
        } else if (str_eq(word, S("outlinelevel"))) {
            r.outline = num;
        } else if (str_eq(word, S("ilvl"))) {
            r.level = (u32)CLAMP(num, 0, 8);
        } else if (str_eq(word, S("line"))) {
            array_push(t, '\n');
        } else if (str_eq(word, S("tab"))) {
            array_push(t, '\t');
        } else if (str_eq(word, S("emdash"))) {
            put_cp(t, 0x2014);
        } else if (str_eq(word, S("endash"))) {
            put_cp(t, 0x2013);
        } else if (str_eq(word, S("bullet"))) {
            put_cp(t, 0x2022);
        } else if (str_eq(word, S("lquote"))) {
            put_cp(t, 0x2018);
        } else if (str_eq(word, S("rquote"))) {
            put_cp(t, 0x2019);
        } else if (str_eq(word, S("ldblquote"))) {
            put_cp(t, 0x201c);
        } else if (str_eq(word, S("rdblquote"))) {
            put_cp(t, 0x201d);
        }
    }
    if (ok) {
        rtf_flush_bytes(&r, &g);
        if (r.cells.len) rtf_row(&r);
        rtf_paragraph(&r, false);
        rtf_flush_table(&r);
        for (usize i = 0; i < r.footnotes.len; i++)
            office_block(o, str_fmt(r.a, "[^%zu]: %.*s", i + 1, STR_ARG(r.footnotes.items[i])),
                         false);
    }
    array_free(&r.para);
    array_free(&r.bytes);
    array_free(&r.marker);
    array_free(&r.note);
    array_free(&r.cells);
    array_free(&r.rows);
    array_free(&r.footnotes);
    scratch_end(scratch);
    return ok;
}
