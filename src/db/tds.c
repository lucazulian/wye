#include "db/tds.h"

#include "base/secret.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- reading bytes -----------------------------------------------------------------------

// A cursor over bytes that may stop short: `out` when they ran out (the rest may come later),
// `bad` when what is there cannot be right.
typedef struct Rd {
    const u8 *p;
    usize n, at;
    bool out, bad;
} Rd;

static bool rd_has(Rd *r, usize k) {
    if (r->out || r->bad) return false;
    if (r->n - r->at < k) {
        r->out = true;
        return false;
    }
    return true;
}

static const u8 *rd_bytes(Rd *r, usize k) {
    if (!rd_has(r, k)) return NULL;
    const u8 *p = r->p + r->at;
    r->at += k;
    return p;
}

static u64 le(const u8 *p, u32 n) {
    u64 v = 0;
    for (u32 i = n; i-- > 0;) v = v << 8 | p[i];
    return v;
}

static u8 rd_u8(Rd *r) {
    const u8 *p = rd_bytes(r, 1);
    if (!p) return 0; // mutate: ignore (a short read is seen in r->out, not in the value)
    return p[0];
}
static u16 rd_u16(Rd *r) {
    const u8 *p = rd_bytes(r, 2);
    if (!p) return 0; // mutate: ignore (a short read is seen in r->out)
    return (u16)le(p, 2);
}
static u32 rd_u32(Rd *r) {
    const u8 *p = rd_bytes(r, 4);
    if (!p) return 0; // mutate: ignore (a short read is seen in r->out)
    return (u32)le(p, 4);
}
static u64 rd_u64(Rd *r) {
    const u8 *p = rd_bytes(r, 8);
    if (!p) return 0; // mutate: ignore (a short read is seen in r->out)
    return le(p, 8);  // mutate: ignore (le(p, 9) shifts the ninth byte out, and -O2 drops its read)
}

// UTF-16 text of `chars` characters.
static Str rd_text(Rd *r, usize chars, Arena *arena) {
    const u8 *p = rd_bytes(r, chars * 2);
    return p ? tds_utf16_to_utf8(arena, (Str){(const char *)p, chars * 2}) : S("");
}
static Str rd_b_varchar(Rd *r, Arena *arena) {
    return rd_text(r, rd_u8(r), arena);
}
static Str rd_us_varchar(Rd *r, Arena *arena) {
    return rd_text(r, rd_u16(r), arena);
}

static void put_le(ByteBuf *b, u64 v, u32 n) {
    for (u32 i = 0; i < n; i++) array_push(b, (u8)(v >> (8 * i)));
}

// --- packets -----------------------------------------------------------------------------

void tds_packets(ByteBuf *out, u8 type, const void *payload, usize len, u32 packet_size) {
    if (packet_size < 512 || packet_size > TDS_MAX_PACKET_SIZE) packet_size = TDS_PACKET_SIZE;
    usize room = packet_size - TDS_HEADER;
    const u8 *p = payload;
    u8 number = 1;
    usize done = 0;
    do {
        usize n = MIN(room, len - done);
        bool last = done + n == len;
        u8 h[TDS_HEADER] = {type,
                            last ? TDS_STATUS_EOM : 0,
                            (u8)((n + TDS_HEADER) >> 8),
                            (u8)(n + TDS_HEADER),
                            0,
                            0,
                            number++,
                            0};
        array_append(out, h, TDS_HEADER);
        if (n) array_append(out, p + done, n);
        done += n;
    } while (done < len);
}

void tds_parser_feed(TdsParser *p, const void *data, usize len) {
    if (p->at && p->at == p->buf.len) {
        array_clear(&p->buf);
        p->at = 0;
    } else if (p->at > KB(64) && p->at > p->buf.len / 2) {
        memmove(p->buf.items, p->buf.items + p->at, p->buf.len - p->at);
        p->buf.len -= p->at;
        p->at = 0;
    }
    array_append(&p->buf, (const u8 *)data, len);
}

int tds_parser_next(TdsParser *p, TdsPacket *out) {
    usize avail = p->buf.len - p->at;
    if (avail < TDS_HEADER) return 0;
    const u8 *h = p->buf.items + p->at;
    usize len = (usize)h[2] << 8 | h[3];
    if (len < TDS_HEADER || len > TDS_MAX_PACKET_SIZE) return -1;
    if (avail < len) return 0;
    out->type = h[0];
    out->status = h[1];
    out->payload = (Str){(const char *)h + TDS_HEADER, len - TDS_HEADER};
    p->at += len;
    return 1;
}

void tds_parser_free(TdsParser *p) {
    array_free(&p->buf); // mutate: ignore (a leak; LeakSanitizer finds it on Linux, not macOS)
    p->at = 0;
}

// --- PRELOGIN and LOGIN7 -----------------------------------------------------------------

enum { PL_VERSION = 0, PL_ENCRYPTION = 1, PL_INSTOPT = 2, PL_THREADID = 3, PL_MARS = 4 };

void tds_prelogin(ByteBuf *out, u8 encryption) {
    // Options, then their data: VERSION (6), ENCRYPTION (1), INSTOPT (1, ""), THREADID (4),
    // MARS (1, off).
    static const u8 lens[] = {6, 1, 1, 4, 1};
    usize data = ARRAY_LEN(lens) * 5 + 1;
    for (usize i = 0; i < ARRAY_LEN(lens); i++) {
        u8 o[5] = {(u8)i, (u8)(data >> 8), (u8)data, 0, lens[i]};
        array_append(out, o, 5);
        data += lens[i];
    }
    array_push(out, 0xFF);
    u8 version[6] = {0, 1, 0, 0, 0, 0}; // mutate: ignore (the client's version, informative)
    array_append(out, version, 6);
    array_push(out, encryption);
    array_push(out, 0);
    put_le(out, 0, 4);
    array_push(out, 0);
}

bool tds_decode_prelogin(Str payload, u8 *encryption, u32 *version) {
    const u8 *p = (const u8 *)payload.ptr;
    bool have_encryption = false;
    *version = 0;
    for (usize at = 0;; at += 5) {
        if (at >= payload.len) return false;
        if (p[at] == 0xFF) break;
        if (at + 5 > payload.len) return false;
        usize off = (usize)p[at + 1] << 8 | p[at + 2];
        usize len = (usize)p[at + 3] << 8 | p[at + 4];
        if (off > payload.len || len > payload.len - off) return false;
        if (p[at] == PL_ENCRYPTION) {
            if (len != 1) return false;
            *encryption = p[off];
            have_encryption = true;
        } else if (p[at] == PL_VERSION && len >= 4) {
            *version =
                (u32)p[off] << 24 | (u32)p[off + 1] << 16 | (u32)p[off + 2] << 8 | p[off + 3];
        }
    }
    return have_encryption && *encryption <= TDS_ENCRYPT_REQ;
}

void tds_scramble(u8 *bytes, usize n) {
    for (usize i = 0; i < n; i++) bytes[i] = (u8)(((bytes[i] << 4) | (bytes[i] >> 4)) ^ 0xA5);
}

void tds_unscramble(u8 *bytes, usize n) {
    for (usize i = 0; i < n; i++) {
        u8 b = bytes[i] ^ 0xA5;
        bytes[i] = (u8)((b << 4) | (b >> 4));
    }
}

Str tds_utf16_to_utf8(Arena *arena, Str utf16) {
    const u8 *p = (const u8 *)utf16.ptr;
    usize units = utf16.len / 2;
    u8 *out = arena_push(arena, units * 3 + 4, 1);
    usize o = 0;
    for (usize i = 0; i < units; i++) {
        u32 cp = (u32)le(p + 2 * i, 2);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < units) {
            u32 lo = (u32)le(p + 2 * i + 2, 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i++;
            } else {
                cp = 0xFFFD;
            }
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        o += utf8_encode(cp, out + o);
    }
    if (utf16.len % 2) o += utf8_encode(0xFFFD, out + o);
    return (Str){(const char *)out, o};
}

void tds_utf8_to_utf16(ByteBuf *out, Str utf8) {
    const u8 *p = (const u8 *)utf8.ptr;
    for (usize at = 0; at < utf8.len;) {
        u32 cp;
        bool valid;
        u32 n = utf8_decode(p + at, utf8.len - at, &cp, &valid);
        if (!valid) cp = 0xFFFD;
        at += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            put_le(out, 0xD800 + (cp >> 10), 2);
            put_le(out, 0xDC00 + (cp & 0x3FF), 2);
        } else {
            put_le(out, cp, 2);
        }
    }
}

void tds_login7(ByteBuf *out, const TdsLogin *l) {
    usize start = out->len;
    put_le(out, 0, 4); // length, filled in at the end
    put_le(out, 0x74000004, 4);
    put_le(out, l->packet_size ? l->packet_size : TDS_PACKET_SIZE, 4);
    put_le(out, 7, 4); // client program version
    put_le(out, 0, 4); // process id: not told
    put_le(out, 0, 4); // connection id
    // USE_DB, INIT_DB_FATAL, SET_LANG; INIT_LANG_FATAL and ODBC (so the ANSI options are on,
    // as in every modern client); no integrated security.
    array_push(out, 0xE0);
    array_push(out, 0x03);
    array_push(out, 0x00);
    array_push(out, 0x00);
    put_le(out, 0, 4);      // time zone
    put_le(out, 0x0409, 4); // LCID
    const char *fields[] = {l->host, l->user, l->password, l->app,     l->server,
                            NULL,    "Wye",   "",          l->database};
    usize table = out->len;
    usize fixed = 94;
    // The table of offsets and lengths, then ClientID, SSPI, AtchDBFile, ChangePassword and
    // cbSSPILong, all empty.
    for (usize i = 0; i < fixed - (table - start); i++) array_push(out, 0);
    for (usize i = 0; i < ARRAY_LEN(fields); i++) {
        usize offset = out->len - start;
        ByteBuf text = {0};
        if (fields[i]) tds_utf8_to_utf16(&text, str_from_cstr(fields[i]));
        if (i == 2) tds_scramble(text.items, text.len);
        array_append(out, text.items, text.len);
        u8 *slot = out->items + table + 4 * i;
        slot[0] = (u8)offset;
        slot[1] = (u8)(offset >> 8);
        slot[2] = (u8)(text.len / 2);
        slot[3] = (u8)(text.len / 2 >> 8);
        if (text.items) crypto_wipe(text.items, text.cap);
        array_free(&text);
    }
    // The offsets of the empty fields after Database point at the end.
    usize end = out->len - start;
    for (usize slot = table + 4 * ARRAY_LEN(fields) + 6; slot + 4 <= start + fixed - 4; slot += 4) {
        out->items[slot] = (u8)end;
        out->items[slot + 1] = (u8)(end >> 8);
    }
    u32 total = (u32)(out->len - start);
    for (int i = 0; i < 4; i++) out->items[start + i] = (u8)(total >> (8 * i));
}

void tds_sql_batch(ByteBuf *out, Str sql, u64 transaction) {
    put_le(out, 22, 4);
    put_le(out, 18, 4);
    put_le(out, 2, 2); // transaction descriptor
    put_le(out, transaction, 8);
    put_le(out, 1, 4); // outstanding requests
    tds_utf8_to_utf16(out, sql);
}

// --- types -------------------------------------------------------------------------------

enum {
    T_NULL = 0x1F,
    T_INT1 = 0x30,
    T_BIT = 0x32,
    T_INT2 = 0x34,
    T_INT4 = 0x38,
    T_DATETIM4 = 0x3A,
    T_FLT4 = 0x3B,
    T_MONEY = 0x3C,
    T_DATETIME = 0x3D,
    T_FLT8 = 0x3E,
    T_MONEY4 = 0x7A,
    T_INT8 = 0x7F,
    T_GUID = 0x24,
    T_INTN = 0x26,
    T_DECIMALN = 0x6A,
    T_NUMERICN = 0x6C,
    T_BITN = 0x68,
    T_FLTN = 0x6D,
    T_MONEYN = 0x6E,
    T_DATETIMN = 0x6F,
    T_DATEN = 0x28,
    T_TIMEN = 0x29,
    T_DATETIME2N = 0x2A,
    T_DATETIMEOFFSETN = 0x2B,
    T_CHAR = 0x2F,
    T_VARCHAR = 0x27,
    T_BINARY = 0x2D,
    T_VARBINARY = 0x25,
    T_BIGVARBIN = 0xA5,
    T_BIGVARCHR = 0xA7,
    T_BIGBINARY = 0xAD,
    T_BIGCHAR = 0xAF,
    T_NVARCHAR = 0xE7,
    T_NCHAR = 0xEF,
    T_XML = 0xF1,
    T_UDT = 0xF0,
    T_TEXT = 0x23,
    T_IMAGE = 0x22,
    T_NTEXT = 0x63,
    T_VARIANT = 0x62,
};

// Bytes of a type of fixed length; -1 for the others.
static int fixed_size(u8 t) {
    switch (t) {
    case T_NULL:
        return 0;
    case T_INT1:
    case T_BIT:
        return 1;
    case T_INT2:
        return 2;
    case T_INT4:
    case T_DATETIM4:
    case T_FLT4:
    case T_MONEY4:
        return 4;
    case T_MONEY:
    case T_DATETIME:
    case T_FLT8:
    case T_INT8:
        return 8;
    default:
        return -1;
    }
}

// Types whose value has a one-byte length before it.
static bool byte_len(u8 t) {
    switch (t) {
    case T_GUID:
    case T_INTN:
    case T_DECIMALN:
    case T_NUMERICN:
    case T_BITN:
    case T_FLTN:
    case T_MONEYN:
    case T_DATETIMN:
    case T_DATEN:
    case T_TIMEN:
    case T_DATETIME2N:
    case T_DATETIMEOFFSETN:
    case T_CHAR:
    case T_VARCHAR:
    case T_BINARY:
    case T_VARBINARY:
        return true;
    default:
        return false;
    }
}

static bool short_len(u8 t) {
    return t == T_BIGVARBIN || t == T_BIGVARCHR || t == T_BIGBINARY || t == T_BIGCHAR ||
           t == T_NVARCHAR || t == T_NCHAR;
}

static bool has_collation(u8 t) {
    return t == T_BIGVARCHR || t == T_BIGCHAR || t == T_NVARCHAR || t == T_NCHAR || t == T_TEXT ||
           t == T_NTEXT;
}

// TYPE_INFO. Text, ntext and image name their table after it in COLMETADATA.
static void type_info(Rd *r, TdsColumn *c, bool in_metadata, Arena *arena) {
    c->type = rd_u8(r);
    u8 t = c->type;
    if (fixed_size(t) >= 0) {
        c->max_len = (u32)fixed_size(t);
    } else if (t == T_DATEN) {
        c->max_len = 3;
    } else if (t == T_TIMEN || t == T_DATETIME2N || t == T_DATETIMEOFFSETN) {
        c->scale = rd_u8(r);
        if (c->scale > 7) r->bad = true;
    } else if (byte_len(t)) {
        c->max_len = rd_u8(r);
        if (t == T_DECIMALN || t == T_NUMERICN) {
            c->precision = rd_u8(r);
            c->scale = rd_u8(r);
            if (c->scale > c->precision || c->precision > 38) r->bad = true;
        }
    } else if (short_len(t)) {
        c->max_len = rd_u16(r);
    } else if (t == T_TEXT || t == T_NTEXT || t == T_IMAGE || t == T_VARIANT) {
        c->max_len = rd_u32(r);
    } else if (t == T_XML) {
        c->max_len = 0xFFFF;
        if (rd_u8(r)) { // a schema collection
            rd_b_varchar(r, arena);
            rd_b_varchar(r, arena);
            rd_us_varchar(r, arena);
        }
    } else if (t == T_UDT) {
        c->max_len = rd_u16(r);
        for (int i = 0; i < 3; i++) rd_b_varchar(r, arena);
        rd_us_varchar(r, arena);
    } else {
        r->bad = true;
        return;
    }
    if (has_collation(t)) {
        const u8 *col = rd_bytes(r, 5);
        if (col) memcpy(c->collation, col, 5);
    }
    if (in_metadata && (t == T_TEXT || t == T_NTEXT || t == T_IMAGE)) {
        u8 parts = rd_u8(r);
        for (u8 i = 0; i < parts; i++) rd_us_varchar(r, arena);
    }
}

static bool is_plp(const TdsColumn *c) {
    return c->type == T_XML || c->type == T_UDT || (short_len(c->type) && c->max_len == 0xFFFF);
}

// The bytes of a value in a row, without what says their length; PLP chunks are joined.
static void raw_value(Rd *r, const TdsColumn *c, Arena *arena, Str *raw, bool *null) {
    *null = false;
    *raw = (Str){0};
    u8 t = c->type;
    usize len;
    if (fixed_size(t) >= 0) {
        len = (usize)fixed_size(t);
        *null = t == T_NULL;
    } else if (is_plp(c)) {
        u64 total = rd_u64(r);
        if (total == ~0ull) {
            *null = true;
            return;
        }
        ByteBuf joined = {0};
        for (;;) {
            u32 chunk = rd_u32(r);
            if (r->out || r->bad || !chunk) break;
            const u8 *p = rd_bytes(r, chunk);
            if (!p) break;
            if (joined.len + chunk > TDS_MAX_TOKEN_BYTES) {
                r->bad = true;
                break;
            }
            array_append(&joined, p, chunk);
        }
        if (total != ~1ull && !r->out && !r->bad && total != joined.len) r->bad = true;
        if (!r->out && !r->bad) {
            u8 *copy = arena_push(arena, joined.len + 1, 1);
            if (joined.len) memcpy(copy, joined.items, joined.len);
            *raw = (Str){(const char *)copy, joined.len};
        }
        array_free(&joined);
        return;
    } else if (byte_len(t)) {
        len = rd_u8(r);
        // Zero is NULL, except for the old char types, which say so with 0xFF... never sent
        // to a TDS 7.4 client; zero stays NULL for them too.
        *null = len == 0;
    } else if (short_len(t)) {
        len = rd_u16(r);
        if (len == 0xFFFF) {
            *null = true;
            return;
        }
    } else if (t == T_TEXT || t == T_NTEXT || t == T_IMAGE) {
        u8 ptr = rd_u8(r);
        if (!ptr) {
            *null = true;
            return;
        }
        rd_bytes(r, ptr + 8u); // text pointer and timestamp
        len = rd_u32(r);
    } else if (t == T_VARIANT) {
        len = rd_u32(r);
        *null = len == 0;
    } else {
        r->bad = true;
        return;
    }
    if (len > TDS_MAX_TOKEN_BYTES) {
        r->bad = true;
        return;
    }
    const u8 *p = rd_bytes(r, len);
    if (p) *raw = (Str){(const char *)p, len};
}

// --- values as text ----------------------------------------------------------------------

static Str shortest_double(Arena *a, double v) {
    char b[40];
    for (int p = 1; p <= 17; p++) {
        snprintf(b, sizeof b, "%.*g", p, v);
        if (strtod(b, NULL) == v) break;
    }
    return str_dup(a, str_from_cstr(b));
}

static Str shortest_float(Arena *a, float v) {
    char b[40];
    for (int p = 1; p <= 9; p++) {
        snprintf(b, sizeof b, "%.*g", p, (double)v);
        if ((float)strtod(b, NULL) == v) break;
    }
    return str_dup(a, str_from_cstr(b));
}

static Str fixed_point(Arena *a, bool negative, u64 magnitude, u32 decimals) {
    char digits[32];
    int n =
        snprintf(digits, sizeof digits, "%0*llu", (int)decimals + 1, (unsigned long long)magnitude);
    return str_fmt(a, "%s%.*s%s%s", negative ? "-" : "", n - (int)decimals, digits,
                   decimals ? "." : "", digits + n - decimals);
}

static Str money(Arena *a, i64 v) {
    bool negative = v < 0;
    u64 m = negative ? (u64)0 - (u64)v : (u64)v;
    return fixed_point(a, negative, m, 4);
}

// A magnitude of up to 128 bits, little-endian, as decimal digits with `scale` decimals.
static Str decimal(Arena *a, bool negative, const u8 *p, usize n, u32 scale) {
    u32 words[4] = {0};
    for (usize i = 0; i < n; i++) words[i / 4] |= (u32)p[i] << (8 * (i % 4));
    char digits[48];
    int count = 0;
    for (;;) {
        u64 rem = 0;
        bool any = false;
        for (int w = 3; w >= 0; w--) {
            u64 cur = rem << 32 | words[w];
            words[w] = (u32)(cur / 10);
            rem = cur % 10;
            any |= words[w] != 0;
        }
        digits[count++] = (char)('0' + rem);
        if (!any) break;
    }
    while (count <= (int)scale) digits[count++] = '0';
    char out[64];
    int o = 0;
    if (negative) out[o++] = '-';
    for (int i = count - 1; i >= 0; i--) {
        out[o++] = digits[i];
        if (i == (int)scale && scale) out[o++] = '.';
    }
    return str_dup(a, (Str){out, (usize)o});
}

// A day counted from 1970-01-01 as a civil date (Howard Hinnant's days_from_civil, reversed).
static void civil(i64 days, i64 *y, u32 *m, u32 *d) {
    days += 719468;
    i64 era = (days >= 0 ? days : days - 146096) / 146097;
    u32 doe = (u32)(days - era * 146097);
    u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    *y = (i64)yoe + era * 400;
    u32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u32 mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    if (*m <= 2) (*y)++;
}

#define DAYS_1900 (-25567)  // 1900-01-01, from 1970-01-01
#define DAYS_0001 (-719162) // 0001-01-01
#define DAYS_MAX 3652058    // 9999-12-31, counted from 0001-01-01

static Str date_text(Arena *a, i64 days) {
    i64 y;
    u32 m, d;
    civil(days, &y, &m, &d);
    return str_fmt(a, "%04lld-%02u-%02u", (long long)y, m, d);
}

static const u64 k_pow10[] = {1, 10, 100, 1000, 10000, 100000, 1000000, 10000000};

// A time of day in units of 10^-scale s.
static Str time_text(Arena *a, u64 units, u32 scale) {
    u64 secs = units / k_pow10[scale];
    u64 frac = units % k_pow10[scale];
    Str t = str_fmt(a, "%02llu:%02llu:%02llu", (unsigned long long)(secs / 3600),
                    (unsigned long long)(secs / 60 % 60), (unsigned long long)(secs % 60));
    if (scale) t = str_fmt(a, "%.*s.%0*llu", STR_ARG(t), (int)scale, (unsigned long long)frac);
    return t;
}

static u32 time_bytes(u32 scale) {
    return scale <= 2 ? 3 : scale <= 4 ? 4 : 5;
}

static Str hex(Arena *a, Str raw) {
    static const char k_hex[] = "0123456789abcdef";
    char *out = arena_push(a, raw.len * 2 + 2, 1);
    out[0] = '\\';
    out[1] = 'x';
    for (usize i = 0; i < raw.len; i++) {
        out[2 + 2 * i] = k_hex[(u8)raw.ptr[i] >> 4];
        out[3 + 2 * i] = k_hex[(u8)raw.ptr[i] & 15];
    }
    return (Str){out, raw.len * 2 + 2};
}

static const u16 k_cp1252[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
                                 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};

typedef enum CodePage { CP_1252, CP_UTF8, CP_OTHER } CodePage;

// The code page of a collation: UTF-8 when it says so; 1252 for the SQL collations of code
// page 1252 and the Windows collations of the languages written with it.
static CodePage code_page(const u8 collation[5]) {
    u32 info = (u32)le(collation, 4);
    u32 lcid = info & 0xFFFFF;
    u8 sort = collation[4];
    if (info & (1u << 26)) return CP_UTF8;
    if (!lcid && !sort) return CP_1252;
    if (sort) {
        static const u8 k_sorts[] = {51, 52, 53, 54, 55, 58, 59, 60, 61, 183, 184, 185, 186};
        for (usize i = 0; i < sizeof k_sorts; i++)
            if (sort == k_sorts[i]) return CP_1252;
        return CP_OTHER;
    }
    static const u16 k_langs[] = {0x03, 0x06, 0x07, 0x09, 0x0A, 0x0B, 0x0C, 0x0F, 0x10,
                                  0x13, 0x14, 0x16, 0x1D, 0x21, 0x2D, 0x36, 0x3E, 0x56};
    for (usize i = 0; i < ARRAY_LEN(k_langs); i++)
        if ((lcid & 0x3FF) == k_langs[i]) return CP_1252;
    return CP_OTHER;
}

static Str single_byte_text(Arena *a, Str raw, const u8 collation[5]) {
    CodePage cp = code_page(collation);
    if (cp == CP_UTF8) return utf8_sanitize(a, raw);
    u8 *out = arena_push(a, raw.len * 3 + 1, 1);
    usize o = 0;
    for (usize i = 0; i < raw.len; i++) {
        u8 b = (u8)raw.ptr[i];
        u32 c = b < 0x80 ? b : cp != CP_1252 ? 0xFFFD : b < 0xA0 ? k_cp1252[b - 0x80] : b;
        o += utf8_encode(c, out + o);
    }
    return (Str){(const char *)out, o};
}

static Str int_text(Arena *a, const u8 *p, usize n, bool is_unsigned) {
    u64 v = le(p, (u32)n);
    if (is_unsigned) return str_fmt(a, "%llu", (unsigned long long)v);
    u32 shift = (u32)(64 - 8 * n);
    i64 s = (i64)(v << shift) >> shift;
    return str_fmt(a, "%lld", (long long)s);
}

static bool datetime_text(Arena *a, const u8 *p, usize n, Str *out) {
    if (n == 8) {
        i64 days = (i32)(u32)le(p, 4);
        u64 ticks = le(p + 4, 4);
        if (ticks >= 25920000) return false;
        u64 ms = (ticks * 20 + 3) / 6; // 1/300 s, rounded to the millisecond as SQL Server does
        Str t = time_text(a, ms, 3);
        *out = str_fmt(a, "%.*s %.*s", STR_ARG(date_text(a, days + DAYS_1900)), STR_ARG(t));
        return true;
    }
    if (n == 4) {
        u64 days = le(p, 2), minutes = le(p + 2, 2);
        if (minutes >= 1440) return false;
        *out = str_fmt(a, "%.*s %.*s", STR_ARG(date_text(a, (i64)days + DAYS_1900)),
                       STR_ARG(time_text(a, minutes * 60, 0)));
        return true;
    }
    return false;
}

static bool variant_text(Arena *a, Str raw, Str *out) {
    Rd r = {(const u8 *)raw.ptr, raw.len, 0, false, false};
    TdsColumn c = {0};
    c.type = rd_u8(&r);
    u8 props = rd_u8(&r);
    usize props_at = r.at;
    if (fixed_size(c.type) >= 0) {
        if (props) return false;
    } else if (c.type == T_DECIMALN || c.type == T_NUMERICN) {
        c.precision = rd_u8(&r);
        c.scale = rd_u8(&r);
    } else if (c.type == T_TIMEN || c.type == T_DATETIME2N || c.type == T_DATETIMEOFFSETN) {
        c.scale = rd_u8(&r);
    } else if (short_len(c.type)) {
        c.max_len = rd_u16(&r);
        if (has_collation(c.type)) {
            const u8 *col = rd_bytes(&r, 5);
            if (col) memcpy(c.collation, col, 5);
        }
    } else if (c.type != T_GUID && c.type != T_DATEN && c.type != T_INTN && c.type != T_BITN &&
               c.type != T_FLTN && c.type != T_MONEYN && c.type != T_DATETIMN) {
        return false;
    }
    if (r.out || r.bad || r.at - props_at != props || c.scale > 7 || c.precision > 38) return false;
    if (c.type == T_DECIMALN || c.type == T_NUMERICN) c.max_len = (u32)(raw.len - r.at);
    if (c.max_len == 0xFFFF) return false;
    return tds_value_text(&c, (Str){raw.ptr + r.at, raw.len - r.at}, a, out);
}

bool tds_value_text(const TdsColumn *c, Str raw, Arena *a, Str *out) {
    const u8 *p = (const u8 *)raw.ptr;
    usize n = raw.len;
    switch (c->type) {
    case T_INT1:
    case T_INT2:
    case T_INT4:
    case T_INT8:
    case T_INTN:
        if (n != 1 && n != 2 && n != 4 && n != 8) return false;
        *out = int_text(a, p, n, n == 1);
        return true;
    case T_BIT:
    case T_BITN:
        if (n != 1) return false;
        *out = p[0] ? S("true") : S("false");
        return true;
    case T_FLT4:
    case T_FLT8:
    case T_FLTN:
        if (n == 4) {
            u32 bits = (u32)le(p, 4);
            float f;
            memcpy(&f, &bits, 4);
            *out = shortest_float(a, f);
        } else if (n == 8) {
            u64 bits = le(p, 8);
            double d;
            memcpy(&d, &bits, 8);
            *out = shortest_double(a, d);
        } else {
            return false;
        }
        return true;
    case T_MONEY:
    case T_MONEY4:
    case T_MONEYN:
        if (n == 8) // the high half first
            *out = money(a, (i64)(le(p, 4) << 32 | le(p + 4, 4)));
        else if (n == 4)
            *out = money(a, (i32)(u32)le(p, 4));
        else
            return false;
        return true;
    case T_DATETIME:
    case T_DATETIM4:
    case T_DATETIMN:
        return datetime_text(a, p, n, out);
    case T_DECIMALN:
    case T_NUMERICN:
        if (n != 5 && n != 9 && n != 13 && n != 17) return false;
        if (p[0] > 1) return false;
        *out = decimal(a, p[0] == 0, p + 1, n - 1, c->scale);
        return true;
    case T_DATEN:
        if (n != 3 || le(p, 3) > DAYS_MAX) return false;
        *out = date_text(a, (i64)le(p, 3) + DAYS_0001);
        return true;
    case T_TIMEN:
    case T_DATETIME2N:
    case T_DATETIMEOFFSETN: {
        u32 tb = time_bytes(c->scale);
        usize want = tb + (c->type == T_TIMEN ? 0 : 3) + (c->type == T_DATETIMEOFFSETN ? 2 : 0);
        if (c->scale > 7 || n != want) return false;
        u64 units = le(p, tb);
        u64 per_day = 86400 * k_pow10[c->scale];
        if (units >= per_day) return false;
        if (c->type == T_TIMEN) {
            *out = time_text(a, units, c->scale);
            return true;
        }
        i64 days = (i64)le(p + tb, 3);
        if (days > DAYS_MAX) return false;
        Str zone = S("");
        if (c->type == T_DATETIMEOFFSETN) {
            i16 offset = (i16)(u16)le(p + tb + 3, 2);
            if (offset < -840 || offset > 840) return false;
            // Stored in UTC: shown as the local time of its offset.
            i64 local = days * (i64)per_day + (i64)units + offset * 60 * (i64)k_pow10[c->scale];
            if (local < 0) local += (i64)per_day; // before 0001-01-01: as SQL Server, keep it
            days = local / (i64)per_day;
            units = (u64)(local % (i64)per_day);
            u32 abs_off = (u32)(offset < 0 ? -offset : offset);
            zone = str_fmt(a, " %c%02u:%02u", offset < 0 ? '-' : '+', abs_off / 60, abs_off % 60);
        }
        *out = str_fmt(a, "%.*s %.*s%.*s", STR_ARG(date_text(a, days + DAYS_0001)),
                       STR_ARG(time_text(a, units, c->scale)), STR_ARG(zone));
        return true;
    }
    case T_GUID:
        if (n != 16) return false;
        *out = str_fmt(a, "%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", (u32)le(p, 4),
                       (u32)le(p + 4, 2), (u32)le(p + 6, 2), p[8], p[9], p[10], p[11], p[12], p[13],
                       p[14], p[15]);
        return true;
    case T_BINARY:
    case T_VARBINARY:
    case T_BIGBINARY:
    case T_BIGVARBIN:
    case T_IMAGE:
    case T_UDT:
        *out = hex(a, raw);
        return true;
    case T_CHAR:
    case T_VARCHAR:
    case T_BIGCHAR:
    case T_BIGVARCHR:
    case T_TEXT:
        *out = single_byte_text(a, raw, c->collation);
        return true;
    case T_NCHAR:
    case T_NVARCHAR:
    case T_NTEXT:
    case T_XML:
        *out = tds_utf16_to_utf8(a, raw);
        return true;
    case T_VARIANT:
        return variant_text(a, raw, out);
    case T_NULL:
        *out = S("");
        return true;
    default:
        return false;
    }
}

u32 tds_type_oid(const TdsColumn *c) {
    switch (c->type) {
    case T_INT1:
    case T_INT2:
        return DB_OID_INT2;
    case T_INT4:
        return DB_OID_INT4;
    case T_INT8:
        return DB_OID_INT8;
    case T_INTN:
        return c->max_len == 8 ? DB_OID_INT8 : c->max_len == 4 ? DB_OID_INT4 : DB_OID_INT2;
    case T_BIT:
    case T_BITN:
        return DB_OID_BOOL;
    case T_FLT4:
        return DB_OID_FLOAT4;
    case T_FLT8:
        return DB_OID_FLOAT8;
    case T_FLTN:
        return c->max_len == 4 ? DB_OID_FLOAT4 : DB_OID_FLOAT8;
    case T_MONEY:
    case T_MONEY4:
    case T_MONEYN:
        return DB_OID_MONEY;
    case T_DECIMALN:
    case T_NUMERICN:
        return DB_OID_NUMERIC;
    case T_DATEN:
        return DB_OID_DATE;
    case T_TIMEN:
        return DB_OID_TIME;
    case T_DATETIME:
    case T_DATETIM4:
    case T_DATETIMN:
    case T_DATETIME2N:
        return DB_OID_TIMESTAMP;
    case T_DATETIMEOFFSETN:
        return DB_OID_TIMESTAMPTZ;
    case T_GUID:
        return DB_OID_UUID;
    case T_BINARY:
    case T_VARBINARY:
    case T_BIGBINARY:
    case T_BIGVARBIN:
    case T_IMAGE:
    case T_UDT:
        return DB_OID_BYTEA;
    case T_XML:
        return DB_OID_XML;
    default:
        return DB_OID_TEXT;
    }
}

// --- tokens ------------------------------------------------------------------------------

static void read_row(Rd *r, const TdsColumn *cols, u32 count, bool nbc, Arena *a, TdsToken *t) {
    t->cells = arena_alloc_n(a, Str, count ? count : 1);
    t->nulls = arena_alloc_n(a, bool, count ? count : 1);
    const u8 *bitmap = nbc ? rd_bytes(r, (count + 7) / 8) : NULL;
    for (u32 i = 0; i < count && !r->out && !r->bad; i++) {
        if (bitmap && (bitmap[i / 8] >> (i % 8) & 1)) {
            t->nulls[i] = true;
            continue;
        }
        Str raw;
        raw_value(r, &cols[i], a, &raw, &t->nulls[i]);
        if (r->out || r->bad || t->nulls[i]) continue;
        if (!tds_value_text(&cols[i], raw, a, &t->cells[i])) r->bad = true;
    }
}

static void read_metadata(Rd *r, Arena *a, TdsToken *t) {
    u16 count = rd_u16(r);
    if (count == 0xFFFF) count = 0; // no metadata
    if (count > TDS_MAX_COLUMNS) {
        r->bad = true;
        return;
    }
    t->column_count = count;
    t->columns = arena_alloc_n(a, TdsColumn, count ? count : 1);
    for (u32 i = 0; i < count && !r->out && !r->bad; i++) {
        rd_u32(r); // user type
        rd_u16(r); // flags
        type_info(r, &t->columns[i], true, a);
        t->columns[i].name = rd_b_varchar(r, a);
    }
}

// The tokens that say their length: read inside it, where running out is an error.
static void read_sized(u8 type, Rd *r, Arena *a, TdsToken *t) {
    switch (type) {
    case TDS_TOKEN_ERROR:
    case TDS_TOKEN_INFO:
        t->number = rd_u32(r);
        t->state = rd_u8(r);
        t->severity = rd_u8(r);
        t->message = rd_us_varchar(r, a);
        t->server = rd_b_varchar(r, a);
        t->procedure = rd_b_varchar(r, a);
        t->line = rd_u32(r);
        break;
    case TDS_TOKEN_LOGINACK: {
        rd_u8(r); // interface
        const u8 *v = rd_bytes(r, 4);
        if (v) t->tds_version = (u32)v[0] << 24 | (u32)v[1] << 16 | (u32)v[2] << 8 | v[3];
        t->program = rd_b_varchar(r, a);
        const u8 *ver = rd_bytes(r, 4);
        if (ver) memcpy(t->version, ver, 4);
        break;
    }
    case TDS_TOKEN_ENVCHANGE: {
        t->env = rd_u8(r);
        if (t->env == TDS_ENV_DATABASE || t->env == TDS_ENV_PACKET_SIZE || t->env == 2 ||
            t->env == 3) {
            t->env_value = rd_b_varchar(r, a);
        } else if (t->env == TDS_ENV_BEGIN_TRAN || t->env == TDS_ENV_COMMIT_TRAN ||
                   t->env == TDS_ENV_ROLLBACK_TRAN || t->env == TDS_ENV_TRAN_ENDED ||
                   t->env == 11 || t->env == 12) {
            u8 n = rd_u8(r);
            const u8 *v = rd_bytes(r, n);
            if (v && n == 8)
                t->transaction = le(v, 8);
            else if (n != 0 && n != 8)
                r->bad = true;
        }
        r->at = r->n; // the old value, and the kinds not read here, are of no use
        break;
    }
    default:
        r->at = r->n;
        break;
    }
}

int tds_token(Str data, const TdsColumn *columns, u32 column_count, Arena *arena, TdsToken *out,
              usize *used) {
    memset(out, 0, sizeof *out);
    Rd r = {(const u8 *)data.ptr, data.len, 0, false, false};
    u8 type = rd_u8(&r);
    out->type = type;
    switch (type) {
    case TDS_TOKEN_COLMETADATA:
        read_metadata(&r, arena, out);
        break;
    case TDS_TOKEN_ROW:
    case TDS_TOKEN_NBCROW:
        if (!columns) return -1;
        read_row(&r, columns, column_count, type == TDS_TOKEN_NBCROW, arena, out);
        break;
    case TDS_TOKEN_DONE:
    case TDS_TOKEN_DONEPROC:
    case TDS_TOKEN_DONEINPROC:
        out->status = rd_u16(&r);
        out->command = rd_u16(&r);
        out->rows = rd_u64(&r);
        break;
    case TDS_TOKEN_RETURNSTATUS:
        out->return_status = (i32)rd_u32(&r);
        break;
    case TDS_TOKEN_RETURNVALUE: {
        rd_u16(&r); // ordinal
        rd_b_varchar(&r, arena);
        rd_u8(&r);  // status
        rd_u32(&r); // user type
        rd_u16(&r); // flags
        TdsColumn c = {0};
        type_info(&r, &c, false, arena);
        Str raw;
        bool null;
        if (!r.out && !r.bad) raw_value(&r, &c, arena, &raw, &null);
        break;
    }
    case TDS_TOKEN_FEATUREEXTACK:
        for (;;) {
            u8 feature = rd_u8(&r);
            if (r.out || feature == 0xFF) break;
            rd_bytes(&r, rd_u32(&r));
        }
        break;
    case TDS_TOKEN_SESSIONSTATE:
    case TDS_TOKEN_FEDAUTHINFO:
        rd_bytes(&r, rd_u32(&r));
        break;
    case TDS_TOKEN_ERROR:
    case TDS_TOKEN_INFO:
    case TDS_TOKEN_LOGINACK:
    case TDS_TOKEN_ENVCHANGE:
    case TDS_TOKEN_TABNAME:
    case TDS_TOKEN_COLINFO:
    case TDS_TOKEN_ORDER:
    case TDS_TOKEN_SSPI: {
        u16 len = rd_u16(&r);
        const u8 *body = rd_bytes(&r, len);
        if (!body) break;
        Rd in = {body, len, 0, false, false};
        read_sized(type, &in, arena, out);
        if (in.out || in.bad) r.bad = true;
        break;
    }
    default:
        if (data.len) return -1;
        r.out = true;
        break;
    }
    // Checks made on values that never came read zeros: running out comes first.
    if (r.out) return 0;
    if (r.bad) return -1;
    *used = r.at;
    return 1;
}

// --- the session -------------------------------------------------------------------------

typedef enum Phase {
    PHASE_PRELOGIN, // PRELOGIN sent, its answer awaited
    PHASE_TLS,      // the handshake, inside PRELOGIN packets
    PHASE_LOGIN,    // LOGIN7 sent
    PHASE_READY,
    PHASE_OVER,
} Phase;

typedef struct TdsReq {
    u64 id;
    PgQuery q; // its strings in arena
    Arena *arena;
} TdsReq;

typedef struct TdsConn {
    DbSessionOptions opt;
    char host[256], user[128], database[128], app[64];
    char *password; // wiped and freed once LOGIN7 is built
    usize password_len;
    bool had_password;
    Phase phase;
    PgState state;
    u8 asked; // the ENCRYPTION byte sent
    bool tls_want;
    ByteBuf out;
    TdsParser parser;
    ByteBuf message; // PRELOGIN's answer, gathered until its end
    ByteBuf tls_in;  // the server's handshake bytes, unwrapped
    ByteBuf stream;  // the reply's token bytes not read yet
    usize retry_at;  // a token not complete: read again once this many bytes are there
    u32 packet_size;
    u64 transaction;
    char program[64], version[32], dbname[128];
    bool login_ack, login_failed;
    char login_why[512];
    u32 login_number;
    DbResults res;
    Array(TdsReq) queue;
    // The request running.
    TdsReq cur;
    bool has_cur;
    DbScript script;
    u32 step;
    u64 started_ns;
    bool step_failed, request_failed, step_completed, rolling_back;
    bool attention, attention_acked;
    // The columns of the last COLMETADATA.
    Arena *meta;
    TdsColumn *cols;
    u32 ncols;
    bool result_open;
} TdsConn;

static void forget_password(TdsConn *c) {
    if (!c->password) return;
    crypto_wipe(c->password, c->password_len);
    free(c->password);
    c->password = NULL;
    c->password_len = 0;
}

static void free_req(TdsReq *r) {
    if (r->arena) arena_free(r->arena);
    memset(r, 0, sizeof *r);
}

static void send_message(TdsConn *c, u8 type, const ByteBuf *payload) {
    tds_packets(&c->out, type, payload ? payload->items : NULL, payload ? payload->len : 0,
                c->packet_size);
}

static void fail_requests(TdsConn *c, const char *why) {
    if (c->has_cur) {
        PgNotice n = {.severity = S("ERROR"), .message = str_from_cstr(why)};
        db_results_error(&c->res, c->cur.id, 0, &n);
        db_results_done(&c->res, c->cur.id, os_now_ns() - c->started_ns);
        free_req(&c->cur);
        db_script_free(&c->script);
        c->has_cur = false;
    }
    for (usize i = 0; i < c->queue.len; i++) {
        PgNotice n = {.severity = S("ERROR"), .message = str_from_cstr(why)};
        db_results_error(&c->res, c->queue.items[i].id, 0, &n);
        db_results_done(&c->res, c->queue.items[i].id, 0);
        free_req(&c->queue.items[i]);
    }
    array_clear(&c->queue);
}

// The session is over: before it was ready (FAILED) or after (LOST).
static void end_session(TdsConn *c, const char *why, const PgNotice *notice) {
    if (c->state == PG_FAILED || c->state == PG_CLOSED) return;
    bool started = c->state != PG_STARTING;
    forget_password(c);
    fail_requests(c, why);
    PgEvent *e = db_results_push(&c->res, started ? PG_EV_LOST : PG_EV_FAILED, 0);
    e->text = str_dup(e->arena, str_sub(str_from_cstr(why), 0, 1024));
    if (notice) {
        e->notice = *notice;
        e->notice.message = e->text;
        e->notice.code = str_dup(e->arena, notice->code);
        e->notice.severity = str_dup(e->arena, notice->severity);
        e->has_notice = true;
    }
    c->state = started ? PG_CLOSED : PG_FAILED;
    c->phase = PHASE_OVER;
    c->tls_want = false;
}

static void *session_open(const DbSessionOptions *o, char *password, usize password_len) {
    TdsConn *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->opt = *o;
    snprintf(c->host, sizeof c->host, "%s", o->host ? o->host : "");
    snprintf(c->user, sizeof c->user, "%s", o->user ? o->user : "");
    snprintf(c->database, sizeof c->database, "%s", o->database ? o->database : "");
    snprintf(c->app, sizeof c->app, "%s", o->application_name ? o->application_name : "Wye");
    if (password) {
        c->password = malloc(password_len + 1);
        ASSERT(c->password);
        memcpy(c->password, password, password_len);
        c->password[password_len] = 0;
        c->password_len = password_len;
        c->had_password = password_len > 0;
        crypto_wipe(password, password_len);
    }
    c->packet_size = TDS_PACKET_SIZE;
    c->state = PG_STARTING;
    db_results_init(&c->res, o->max_result_bytes);
    return c;
}

static void session_free(void *s) {
    TdsConn *c = s;
    forget_password(c);
    if (c->has_cur) free_req(&c->cur);
    for (usize i = 0; i < c->queue.len; i++) free_req(&c->queue.items[i]);
    array_free(&c->queue);
    db_script_free(&c->script);
    db_results_free(&c->res);
    tds_parser_free(&c->parser);
    array_free(&c->out);
    array_free(&c->message);
    if (c->tls_in.items) crypto_wipe(c->tls_in.items, c->tls_in.cap);
    array_free(&c->tls_in);
    array_free(&c->stream);
    if (c->meta) arena_free(c->meta);
    free(c);
}

static void session_start(void *s) {
    TdsConn *c = s;
    // allow and prefer ask for TLS and do without when the server has none; require and the
    // verify modes insist (db.c checks the certificate as sslmode says).
    c->asked = c->opt.sslmode == DB_SSL_DISABLE ? TDS_ENCRYPT_NOT_SUP : TDS_ENCRYPT_ON;
    ByteBuf p = {0};
    tds_prelogin(&p, c->asked);
    send_message(c, TDS_PRELOGIN, &p);
    array_free(&p);
}

static void send_login(TdsConn *c) {
    ByteBuf p = {0};
    TdsLogin l = {.host = "",
                  .user = c->user,
                  .password = c->password ? c->password : "",
                  .app = c->app,
                  .server = c->host,
                  .database = c->database,
                  .packet_size = TDS_PACKET_SIZE};
    tds_login7(&p, &l);
    forget_password(c);
    send_message(c, TDS_LOGIN7, &p);
    crypto_wipe(p.items, p.len);
    array_free(&p);
    c->phase = PHASE_LOGIN;
}

static void on_prelogin(TdsConn *c) {
    u8 enc;
    u32 version;
    if (!tds_decode_prelogin((Str){(const char *)c->message.items, c->message.len}, &enc,
                             &version)) {
        end_session(c, "the server's PRELOGIN answer is malformed (it may not be SQL Server)",
                    NULL);
        return;
    }
    array_clear(&c->message);
    bool tls;
    if (c->asked == TDS_ENCRYPT_NOT_SUP) {
        if (enc == TDS_ENCRYPT_REQ) {
            end_session(c, "the server requires encryption, and sslmode is \"disable\"", NULL);
            return;
        }
        tls = false;
    } else if (enc == TDS_ENCRYPT_ON || enc == TDS_ENCRYPT_REQ) {
        tls = true;
    } else if (enc == TDS_ENCRYPT_NOT_SUP) {
        if (c->opt.sslmode >= DB_SSL_REQUIRE) {
            char why[160];
            snprintf(why, sizeof why,
                     "the server does not support encryption, and sslmode is \"%s\"",
                     db_ssl_mode_name(c->opt.sslmode));
            end_session(c, why, NULL);
            return;
        }
        tls = false;
    } else {
        end_session(c,
                    "the server would encrypt the login only, which Wye does not do: turn on "
                    "Force Encryption on the server, or use sslmode \"disable\"",
                    NULL);
        return;
    }
    if (tls) {
        c->phase = PHASE_TLS;
        c->tls_want = true;
    } else {
        send_login(c);
    }
}

// --- requests ----------------------------------------------------------------------------

static void start_next(TdsConn *c);

static void finish_request(TdsConn *c) {
    c->result_open = false;
    db_results_done(&c->res, c->cur.id, os_now_ns() - c->started_ns);
    free_req(&c->cur);
    db_script_free(&c->script);
    c->has_cur = false;
    c->attention = c->attention_acked = false;
    c->state = PG_IDLE;
    start_next(c);
}

static void send_step(TdsConn *c, Str sql) {
    ByteBuf p = {0};
    tds_sql_batch(&p, sql, c->transaction);
    send_message(c, TDS_SQL_BATCH, &p);
    array_free(&p);
    c->step_failed = false;
    c->step_completed = false;
}

static void run_step(TdsConn *c) {
    if (c->step >= c->script.count) {
        finish_request(c);
        return;
    }
    send_step(c, c->script.steps[c->step].sql);
}

static void start_next(TdsConn *c) {
    if (c->has_cur || !c->queue.len || c->state != PG_IDLE) return;
    c->cur = c->queue.items[0];
    array_remove(&c->queue, 0);
    c->has_cur = true;
    c->state = PG_BUSY;
    c->step = 0;
    c->request_failed = c->rolling_back = false;
    c->started_ns = os_now_ns();
    const char *why = NULL;
    if (!db_script_make(&c->script, SQL_SQLSERVER, &c->cur.q, "BEGIN TRANSACTION", "COMMIT",
                        &why)) {
        PgNotice n = {.severity = S("ERROR"), .message = str_from_cstr(why)};
        db_results_error(&c->res, c->cur.id, 0, &n);
        finish_request(c);
        return;
    }
    run_step(c);
}

static void session_run(void *s, u64 id, const PgQuery *q) {
    TdsConn *c = s;
    TdsReq r = {.id = id, .arena = arena_new(0)};
    r.q = *q;
    r.q.sql = str_dup(r.arena, q->sql);
    if (q->param_count) {
        Str *values = arena_alloc_n(r.arena, Str, q->param_count);
        bool *nulls = arena_alloc_n(r.arena, bool, q->param_count);
        for (u32 i = 0; i < q->param_count; i++) {
            nulls[i] = q->nulls && q->nulls[i];
            values[i] = nulls[i] ? (Str){0} : str_dup(r.arena, q->params[i]);
        }
        r.q.params = values;
        r.q.nulls = nulls;
    }
    if (c->state == PG_FAILED || c->state == PG_CLOSED) {
        PgNotice n = {.severity = S("ERROR"), .message = S("the connection is closed")};
        db_results_error(&c->res, id, 0, &n);
        db_results_done(&c->res, id, 0);
        free_req(&r);
        return;
    }
    array_push(&c->queue, r);
    start_next(c);
}

// The servers that send every row have no portal to fetch from or close.
static void session_fetch(void *s, u64 id) {
    UNUSED(s);
    UNUSED(id);
}

static void session_finish(void *s, u64 id) {
    UNUSED(s);
    UNUSED(id);
}

static void session_cancel(void *s) {
    TdsConn *c = s;
    if (c->state != PG_BUSY || c->attention) return;
    c->attention = true;
    send_message(c, TDS_ATTENTION, NULL);
}

// --- the reply ---------------------------------------------------------------------------

static const DbStep *cur_step(const TdsConn *c) {
    return c->step < c->script.count ? &c->script.steps[c->step] : NULL;
}

static void complete_result(TdsConn *c, u32 statement) {
    if (!c->result_open) return;
    u64 rows = db_results_rows(&c->res);
    char tag[32];
    snprintf(tag, sizeof tag, "SELECT %llu", (unsigned long long)rows);
    db_results_complete(&c->res, c->cur.id, statement, str_from_cstr(tag), rows,
                        os_now_ns() - c->started_ns);
    c->result_open = false;
}

static void notice_of(const TdsToken *t, Arena *a, PgNotice *n) {
    memset(n, 0, sizeof *n);
    n->severity = t->severity >= 11 ? S("ERROR") : S("INFO");
    n->code = str_fmt(a, "%u", t->number);
    n->message = t->message;
    if (t->procedure.len)
        n->where = str_fmt(a, "procedure %.*s, line %u", STR_ARG(t->procedure), t->line);
    else if (t->line)
        n->where = str_fmt(a, "line %u", t->line);
    n->detail = t->state || t->severity
                    ? str_fmt(a, "Msg %u, Level %u, State %u", t->number, t->severity, t->state)
                    : S("");
}

static void on_env(TdsConn *c, const TdsToken *t) {
    switch (t->env) {
    case TDS_ENV_DATABASE:
        snprintf(c->dbname, sizeof c->dbname, "%.*s", (int)MIN(t->env_value.len, 127),
                 t->env_value.ptr);
        break;
    case TDS_ENV_PACKET_SIZE: {
        char num[16];
        snprintf(num, sizeof num, "%.*s", (int)MIN(t->env_value.len, 15), t->env_value.ptr);
        long v = strtol(num, NULL, 10);
        if (v >= 512 && v <= TDS_MAX_PACKET_SIZE) c->packet_size = (u32)v;
        break;
    }
    case TDS_ENV_BEGIN_TRAN:
        c->transaction = t->transaction;
        break;
    case TDS_ENV_COMMIT_TRAN:
    case TDS_ENV_ROLLBACK_TRAN:
    case TDS_ENV_TRAN_ENDED:
        c->transaction = 0;
        break;
    default:
        break;
    }
}

static bool keep_columns(TdsConn *c, const TdsToken *t) {
    if (c->meta) arena_free(c->meta);
    c->meta = arena_new(0);
    c->ncols = t->column_count;
    c->cols = arena_alloc_n(c->meta, TdsColumn, c->ncols ? c->ncols : 1);
    for (u32 i = 0; i < c->ncols; i++) {
        c->cols[i] = t->columns[i];
        c->cols[i].name = str_dup(c->meta, t->columns[i].name);
    }
    return true;
}

static void on_login_token(TdsConn *c, const TdsToken *t) {
    switch (t->type) {
    case TDS_TOKEN_LOGINACK:
        c->login_ack = true;
        snprintf(c->program, sizeof c->program, "%.*s", (int)MIN(t->program.len, 63),
                 t->program.ptr);
        snprintf(c->version, sizeof c->version, "%u.%u.%u", t->version[0], t->version[1],
                 (u32)t->version[2] << 8 | t->version[3]);
        break;
    case TDS_TOKEN_ENVCHANGE:
        on_env(c, t);
        break;
    case TDS_TOKEN_ERROR:
        if (!c->login_failed) {
            c->login_failed = true;
            c->login_number = t->number;
            snprintf(c->login_why, sizeof c->login_why, "%.*s", (int)MIN(t->message.len, 500),
                     t->message.ptr);
        }
        break;
    default:
        break;
    }
}

static void on_login_end(TdsConn *c) {
    if (c->login_failed || !c->login_ack) {
        if (c->login_number == 18456 && !c->had_password)
            db_results_push(&c->res, PG_EV_NEED_PASSWORD, 0);
        char code[16];
        snprintf(code, sizeof code, "%u", c->login_number);
        PgNotice n = {.severity = S("ERROR"), .code = str_from_cstr(code)};
        end_session(c, c->login_failed ? c->login_why : "the server did not acknowledge the login",
                    c->login_failed ? &n : NULL);
        return;
    }
    c->phase = PHASE_READY;
    c->state = PG_IDLE;
    PgEvent *e = db_results_push(&c->res, PG_EV_CONNECTED, 0);
    e->text = str_fmt(e->arena, "%s %s", c->program[0] ? c->program : "SQL Server", c->version);
    start_next(c);
}

static void on_busy_token(TdsConn *c, TdsToken *t, Arena *a) {
    const DbStep *step = cur_step(c);
    u32 statement = step ? step->statement : 0;
    bool quiet = !step || step->control || c->rolling_back;
    if (t->type == TDS_TOKEN_ENVCHANGE) {
        on_env(c, t);
        return;
    }
    if (c->attention) {
        // Everything up to the server's acknowledgement is let go.
        if ((t->type == TDS_TOKEN_DONE || t->type == TDS_TOKEN_DONEPROC ||
             t->type == TDS_TOKEN_DONEINPROC) &&
            (t->status & TDS_DONE_ATTN))
            c->attention_acked = true;
        if (t->type == TDS_TOKEN_COLMETADATA) keep_columns(c, t);
        return;
    }
    switch (t->type) {
    case TDS_TOKEN_COLMETADATA:
        complete_result(c, statement);
        keep_columns(c, t);
        if (c->ncols && !quiet && !c->step_failed) {
            Str *names = arena_alloc_n(a, Str, c->ncols);
            u32 *types = arena_alloc_n(a, u32, c->ncols);
            for (u32 i = 0; i < c->ncols; i++) {
                names[i] = c->cols[i].name;
                types[i] = tds_type_oid(&c->cols[i]);
            }
            db_results_columns(&c->res, c->cur.id, statement, names, types, c->ncols);
            c->result_open = true;
        }
        break;
    case TDS_TOKEN_ROW:
    case TDS_TOKEN_NBCROW:
        if (c->result_open) db_results_row(&c->res, t->cells, t->nulls);
        break;
    case TDS_TOKEN_DONE:
    case TDS_TOKEN_DONEINPROC:
    case TDS_TOKEN_DONEPROC:
        if (c->result_open) {
            complete_result(c, statement);
            c->step_completed = true;
        } else if (t->type != TDS_TOKEN_DONEPROC && (t->status & TDS_DONE_COUNT) && !quiet &&
                   !c->step_failed) {
            SqlInfo info = sql_classify(SQL_SQLSERVER, step->sql);
            Str tag = str_fmt(a, "%s %llu", info.verb[0] ? info.verb : "ROWS",
                              (unsigned long long)t->rows);
            db_results_complete(&c->res, c->cur.id, statement, tag, t->rows,
                                os_now_ns() - c->started_ns);
            c->step_completed = true;
        }
        break;
    case TDS_TOKEN_ERROR:
    case TDS_TOKEN_INFO: {
        PgNotice n;
        notice_of(t, a, &n);
        if (t->severity >= 11 && !c->step_failed) {
            if (c->result_open) c->result_open = false;
            db_results_error(&c->res, c->cur.id, statement, &n);
            c->step_failed = true;
        } else {
            db_results_notice(&c->res, c->cur.id, &n);
        }
        break;
    }
    default:
        break;
    }
}

// A reply ended (its last packet came).
static void on_reply_end(TdsConn *c) {
    if (c->phase == PHASE_LOGIN) {
        on_login_end(c);
        return;
    }
    if (!c->has_cur) return; // nothing was asked: an acknowledgement come late
    if (c->attention) {
        if (!c->attention_acked) return; // the acknowledgement is in a reply of its own
        PgNotice n = {.severity = S("ERROR"), .message = S("cancelled at the person's request")};
        c->result_open = false;
        db_results_error(&c->res, c->cur.id, cur_step(c) ? cur_step(c)->statement : 0, &n);
        finish_request(c);
        return;
    }
    const DbStep *step = cur_step(c);
    complete_result(c, step ? step->statement : 0);
    if (c->rolling_back) {
        finish_request(c);
        return;
    }
    if (c->step_failed) {
        if (c->script.atomic && c->transaction) {
            c->rolling_back = true;
            send_step(c, S(DB_SCRIPT_ROLLBACK));
            return;
        }
        finish_request(c);
        return;
    }
    if (step && !step->control && !c->step_completed) {
        SqlInfo info = sql_classify(SQL_SQLSERVER, step->sql);
        db_results_complete(&c->res, c->cur.id, step->statement, str_from_cstr(info.verb), 0,
                            os_now_ns() - c->started_ns);
    }
    c->step++;
    run_step(c);
}

// Reads the tokens there are; false when the stream is malformed (the session has ended).
static bool read_tokens(TdsConn *c, bool end) {
    usize at = 0;
    bool ok = true;
    for (;;) {
        usize avail = c->stream.len - at;
        if (!avail) break;
        if (!end && avail < c->retry_at) break;
        ArenaMark scratch = scratch_begin(NULL);
        TdsToken t;
        usize used = 0;
        int r = tds_token((Str){(const char *)c->stream.items + at, avail}, c->cols, c->ncols,
                          scratch.arena, &t, &used);
        if (r <= 0) {
            scratch_end(scratch);
            if (r < 0 || end || avail > TDS_MAX_TOKEN_BYTES) {
                end_session(c,
                            r < 0 ? "the server sent a reply that is malformed"
                            : end ? "the server's reply ended in the middle of a token"
                                  : "a row is larger than 256 MB",
                            NULL);
                ok = false;
                break;
            }
            c->retry_at = avail * 2;
            break;
        }
        c->retry_at = 0;
        at += used;
        if (c->phase == PHASE_LOGIN)
            on_login_token(c, &t);
        else if (t.type == TDS_TOKEN_COLMETADATA && !c->has_cur)
            keep_columns(c, &t);
        else if (c->has_cur)
            on_busy_token(c, &t, scratch.arena);
        scratch_end(scratch);
        if (c->phase == PHASE_OVER) {
            ok = false;
            break;
        }
    }
    if (!ok) {
        array_clear(&c->stream);
        return false;
    }
    if (at) {
        memmove(c->stream.items, c->stream.items + at, c->stream.len - at);
        c->stream.len -= at;
    }
    return true;
}

static void session_feed(void *s, const void *data, usize len) {
    TdsConn *c = s;
    if (c->phase == PHASE_OVER) return;
    tds_parser_feed(&c->parser, data, len);
    for (;;) {
        TdsPacket p;
        int r = tds_parser_next(&c->parser, &p);
        if (r == 0) break;
        if (r < 0) {
            end_session(c, "the server sent a malformed packet", NULL);
            return;
        }
        switch (c->phase) {
        case PHASE_PRELOGIN:
            if (p.type != TDS_REPLY && p.type != TDS_PRELOGIN) {
                end_session(c, "the server did not answer PRELOGIN (it may not be SQL Server)",
                            NULL);
                return;
            }
            array_append(&c->message, (const u8 *)p.payload.ptr, p.payload.len);
            if (c->message.len > KB(64)) {
                end_session(c, "the server's PRELOGIN answer is too long", NULL);
                return;
            }
            if (p.status & TDS_STATUS_EOM) on_prelogin(c);
            break;
        case PHASE_TLS:
            array_append(&c->tls_in, (const u8 *)p.payload.ptr, p.payload.len);
            break;
        case PHASE_LOGIN:
        case PHASE_READY:
            if (p.type != TDS_REPLY) {
                end_session(c, "the server sent a packet that is not a reply", NULL);
                return;
            }
            array_append(&c->stream, (const u8 *)p.payload.ptr, p.payload.len);
            if (!read_tokens(c, p.status & TDS_STATUS_EOM)) return;
            if (p.status & TDS_STATUS_EOM) {
                c->retry_at = 0;
                on_reply_end(c);
            }
            break;
        case PHASE_OVER:
            return;
        }
        if (c->phase == PHASE_OVER) return;
    }
}

static Str session_out(void *s) {
    TdsConn *c = s;
    return (Str){(const char *)c->out.items, c->out.len};
}

static void session_sent(void *s, usize n) {
    TdsConn *c = s;
    ASSERT(n <= c->out.len);
    if (!n) return; // nothing sent, and nothing may be allocated yet
    memmove(c->out.items, c->out.items + n, c->out.len - n);
    c->out.len -= n;
}

static void session_eof(void *s, const char *why) {
    end_session(s, why, NULL);
}

static PgState session_state(const void *s) {
    return ((const TdsConn *)s)->state;
}

static bool session_next_event(void *s, PgEvent *out) {
    return db_results_next(&((TdsConn *)s)->res, out);
}

static void session_tick(void *s, u64 now_ns) {
    UNUSED(s);
    UNUSED(now_ns);
}

static u64 session_deadline(const void *s) {
    UNUSED(s);
    return 0;
}

static Str session_parameter(const void *s, const char *name) {
    const TdsConn *c = s;
    if (!strcmp(name, "server_version")) return str_from_cstr(c->version);
    if (!strcmp(name, "database")) return str_from_cstr(c->dbname);
    return S("");
}

// TDS has no message that ends a session: the socket is closed.
static void session_terminate(void *s) {
    TdsConn *c = s;
    if (c->state != PG_FAILED) c->state = PG_CLOSED;
    c->phase = PHASE_OVER;
}

static DbTlsWant session_tls_wanted(const void *s) {
    return ((const TdsConn *)s)->tls_want ? DB_TLS_WRAPPED : DB_TLS_NONE;
}

static void session_tls_out(void *s, const void *data, usize len) {
    TdsConn *c = s;
    tds_packets(&c->out, TDS_PRELOGIN, data, len, c->packet_size);
}

static usize session_tls_in(void *s, void *buf, usize cap) {
    TdsConn *c = s;
    usize n = MIN(cap, c->tls_in.len);
    if (!n) return 0;
    memcpy(buf, c->tls_in.items, n);
    memmove(c->tls_in.items, c->tls_in.items + n, c->tls_in.len - n);
    c->tls_in.len -= n;
    return n;
}

static void session_tls_done(void *s, bool ok, const char *why) {
    TdsConn *c = s;
    c->tls_want = false;
    if (!ok) {
        end_session(c, why && *why ? why : "TLS failed", NULL);
        return;
    }
    if (c->tls_in.len) {
        end_session(c, "TLS: the server sent more than the handshake", NULL);
        return;
    }
    send_login(c);
}

const DbSessionOps k_tds_session = {
    .open = session_open,
    .free = session_free,
    .start = session_start,
    .feed = session_feed,
    .out = session_out,
    .sent = session_sent,
    .eof = session_eof,
    .state = session_state,
    .next_event = session_next_event,
    .run = session_run,
    .fetch = session_fetch,
    .finish = session_finish,
    .tick = session_tick,
    .deadline = session_deadline,
    .parameter = session_parameter,
    .terminate = session_terminate,
    .tls_wanted = session_tls_wanted,
    .tls_out = session_tls_out,
    .tls_in = session_tls_in,
    .tls_done = session_tls_done,
    .cancel = session_cancel,
};
