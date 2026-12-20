// What a SQL Server sends, built by hand for the tests and tests/fake_mssql.c: tokens of a
// reply and values as they come in a row. Not part of Wye: a client never writes these.
#ifndef WYE_TEST_TDS_SERVER_H
#define WYE_TEST_TDS_SERVER_H

#include "base/array.h"
#include "base/str.h"
#include "db/tds.h"

#include <string.h>

static inline void tw_le(ByteBuf *b, u64 v, u32 n) {
    for (u32 i = 0; i < n; i++) array_push(b, (u8)(v >> (8 * i)));
}

// UTF-16 text with its length in characters before it (1 or 2 bytes).
static inline void tw_text(ByteBuf *b, const char *s, u32 len_bytes) {
    ByteBuf t = {0};
    tds_utf8_to_utf16(&t, str_from_cstr(s));
    tw_le(b, t.len / 2, len_bytes);
    array_append(b, t.items, t.len);
    array_free(&t);
}

// A token whose length (u16) follows its type: tw_end fills it in.
static inline usize tw_begin(ByteBuf *b, u8 type) {
    array_push(b, type);
    usize at = b->len;
    tw_le(b, 0, 2);
    return at;
}
static inline void tw_end(ByteBuf *b, usize at) {
    usize len = b->len - at - 2;
    b->items[at] = (u8)len;
    b->items[at + 1] = (u8)(len >> 8);
}

static inline void tw_message(ByteBuf *b, u8 type, u32 number, u8 state, u8 severity,
                              const char *message, const char *procedure, u32 line) {
    usize at = tw_begin(b, type);
    tw_le(b, number, 4);
    array_push(b, state);
    array_push(b, severity);
    tw_text(b, message, 2);
    tw_text(b, "fake", 1);
    tw_text(b, procedure, 1);
    tw_le(b, line, 4);
    tw_end(b, at);
}

static inline void tw_loginack(ByteBuf *b) {
    usize at = tw_begin(b, TDS_TOKEN_LOGINACK);
    array_push(b, 1);
    u8 v[4] = {0x74, 0, 0, 4};
    array_append(b, v, 4);
    tw_text(b, "Microsoft SQL Server", 1);
    u8 ver[4] = {16, 0, 0x10, 0x27}; // 16.0.4135
    array_append(b, ver, 4);
    tw_end(b, at);
}

static inline void tw_env_text(ByteBuf *b, u8 env, const char *value, const char *old) {
    usize at = tw_begin(b, TDS_TOKEN_ENVCHANGE);
    array_push(b, env);
    tw_text(b, value, 1);
    tw_text(b, old, 1);
    tw_end(b, at);
}

static inline void tw_env_bytes(ByteBuf *b, u8 env, const u8 *value, u8 n, const u8 *old,
                                u8 old_n) {
    usize at = tw_begin(b, TDS_TOKEN_ENVCHANGE);
    array_push(b, env);
    array_push(b, n);
    if (n) array_append(b, value, n);
    array_push(b, old_n);
    if (old_n) array_append(b, old, old_n);
    tw_end(b, at);
}

static inline void tw_done(ByteBuf *b, u8 type, u16 status, u64 rows) {
    array_push(b, type);
    tw_le(b, status, 2);
    tw_le(b, 0xC1, 2); // SELECT
    tw_le(b, rows, 8);
}

// Latin1_General_CI_AS (LCID 0x0409, code page 1252).
static const u8 k_tw_collation[5] = {0x09, 0x04, 0xD0, 0x00, 0x00};

typedef struct TwColumn {
    u8 type;
    u32 max_len; // as TYPE_INFO says it; 0xFFFF for (max)
    u8 precision, scale;
    const char *name;
} TwColumn;

static inline void tw_metadata(ByteBuf *b, const TwColumn *cols, u32 n) {
    array_push(b, TDS_TOKEN_COLMETADATA);
    tw_le(b, n, 2);
    for (u32 i = 0; i < n; i++) {
        const TwColumn *c = &cols[i];
        tw_le(b, 0, 4);
        tw_le(b, 0x09, 2); // nullable, updatable unknown
        array_push(b, c->type);
        switch (c->type) {
        case 0x30:
        case 0x32:
        case 0x34:
        case 0x38:
        case 0x3A:
        case 0x3B:
        case 0x3C:
        case 0x3D:
        case 0x3E:
        case 0x7A:
        case 0x7F:
        case 0x28:
            break;
        case 0x29:
        case 0x2A:
        case 0x2B:
            array_push(b, c->scale);
            break;
        case 0x6A:
        case 0x6C:
            array_push(b, (u8)c->max_len);
            array_push(b, c->precision);
            array_push(b, c->scale);
            break;
        case 0xA5:
        case 0xAD:
            tw_le(b, c->max_len, 2);
            break;
        case 0xA7:
        case 0xAF:
        case 0xE7:
        case 0xEF:
            tw_le(b, c->max_len, 2);
            array_append(b, k_tw_collation, 5);
            break;
        case 0xF1:
            array_push(b, 0);
            break;
        case 0x62:
            tw_le(b, 8016, 4);
            break;
        default: // the types with a one-byte length
            array_push(b, (u8)c->max_len);
            break;
        }
        tw_text(b, c->name, 1);
    }
}

// Values, with what comes before them in a row.
static inline void tw_null_byte(ByteBuf *b) {
    array_push(b, 0);
}
static inline void tw_intn(ByteBuf *b, i64 v, u8 size) {
    array_push(b, size);
    tw_le(b, (u64)v, size);
}
static inline void tw_bytes_n(ByteBuf *b, const void *p, u8 n) {
    array_push(b, n);
    array_append(b, (const u8 *)p, n);
}
static inline void tw_float8(ByteBuf *b, double d) {
    u64 bits;
    memcpy(&bits, &d, 8);
    array_push(b, 8);
    tw_le(b, bits, 8);
}
static inline void tw_float4(ByteBuf *b, float f) {
    u32 bits;
    memcpy(&bits, &f, 4);
    array_push(b, 4);
    tw_le(b, bits, 4);
}
// money: the high 32 bits first, then the low ones.
static inline void tw_money8(ByteBuf *b, i64 v) {
    array_push(b, 8);
    tw_le(b, (u64)v >> 32, 4);
    tw_le(b, (u64)v & 0xFFFFFFFFu, 4);
}
static inline void tw_money4(ByteBuf *b, i32 v) {
    array_push(b, 4);
    tw_le(b, (u32)v, 4);
}
// decimal: sign (1 positive), then the magnitude in `bytes` (4, 8, 12 or 16), little-endian.
static inline void tw_decimal(ByteBuf *b, bool negative, u64 lo, u64 hi, u8 bytes) {
    array_push(b, (u8)(bytes + 1));
    array_push(b, negative ? 0 : 1);
    tw_le(b, lo, MIN(bytes, 8));
    if (bytes > 8) tw_le(b, hi, bytes - 8u);
}
static inline void tw_datetime(ByteBuf *b, i32 days_since_1900, u32 ticks) {
    array_push(b, 8);
    tw_le(b, (u32)days_since_1900, 4);
    tw_le(b, ticks, 4);
}
static inline void tw_smalldatetime(ByteBuf *b, u16 days_since_1900, u16 minutes) {
    array_push(b, 4);
    tw_le(b, days_since_1900, 2);
    tw_le(b, minutes, 2);
}
static inline u32 tw_time_bytes(u8 scale) {
    return scale <= 2 ? 3 : scale <= 4 ? 4 : 5;
}
static inline void tw_date(ByteBuf *b, u32 days_since_0001) {
    array_push(b, 3);
    tw_le(b, days_since_0001, 3);
}
static inline void tw_time(ByteBuf *b, u64 units, u8 scale) {
    array_push(b, (u8)tw_time_bytes(scale));
    tw_le(b, units, tw_time_bytes(scale));
}
static inline void tw_datetime2(ByteBuf *b, u32 days_since_0001, u64 units, u8 scale) {
    array_push(b, (u8)(tw_time_bytes(scale) + 3));
    tw_le(b, units, tw_time_bytes(scale));
    tw_le(b, days_since_0001, 3);
}
// datetimeoffset: the time and date in UTC, then the offset in minutes.
static inline void tw_datetimeoffset(ByteBuf *b, u32 days, u64 units, u8 scale, i16 offset) {
    array_push(b, (u8)(tw_time_bytes(scale) + 5));
    tw_le(b, units, tw_time_bytes(scale));
    tw_le(b, days, 3);
    tw_le(b, (u16)offset, 2);
}
// nvarchar(n) and varbinary(n): a two-byte length; 0xFFFF is NULL.
static inline void tw_nvarchar(ByteBuf *b, const char *s) {
    if (!s) {
        tw_le(b, 0xFFFF, 2);
        return;
    }
    ByteBuf t = {0};
    tds_utf8_to_utf16(&t, str_from_cstr(s));
    tw_le(b, t.len, 2);
    array_append(b, t.items, t.len);
    array_free(&t);
}
static inline void tw_short_bytes(ByteBuf *b, const void *p, u16 n) {
    tw_le(b, n, 2);
    array_append(b, (const u8 *)p, n);
}
// A (max) value as PLP: its total length, then chunks of at most `chunk` bytes, then 0.
static inline void tw_plp(ByteBuf *b, const void *p, usize n, usize chunk) {
    tw_le(b, n, 8);
    for (usize at = 0; at < n; at += chunk) {
        usize k = MIN(chunk, n - at);
        tw_le(b, k, 4);
        array_append(b, (const u8 *)p + at, k);
    }
    tw_le(b, 0, 4);
}
static inline void tw_plp_null(ByteBuf *b) {
    tw_le(b, ~0ull, 8);
}

#endif
