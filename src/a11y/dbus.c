#include "a11y/dbus.h"

#include "base/utf8.h"

#include <string.h>

enum {
    FIELD_PATH = 1,
    FIELD_INTERFACE,
    FIELD_MEMBER,
    FIELD_ERROR_NAME,
    FIELD_REPLY_SERIAL,
    FIELD_DESTINATION,
    FIELD_SENDER,
    FIELD_SIGNATURE,
};

#define MAX_DEPTH 32

// --- writing ---

void dbus_pad(ByteBuf *b, u32 align) {
    while (b->len % align) array_push(b, 0);
}

void dbus_put_byte(ByteBuf *b, u8 v) {
    array_push(b, v);
}

void dbus_put_i16(ByteBuf *b, i16 v) {
    dbus_pad(b, 2);
    array_push(b, (u8)v);
    array_push(b, (u8)((u16)v >> 8));
}

void dbus_put_u32(ByteBuf *b, u32 v) {
    dbus_pad(b, 4);
    for (u32 i = 0; i < 4; i++) array_push(b, (u8)(v >> (8 * i)));
}

void dbus_put_i32(ByteBuf *b, i32 v) {
    dbus_put_u32(b, (u32)v);
}

void dbus_put_bool(ByteBuf *b, bool v) {
    dbus_put_u32(b, v ? 1 : 0);
}

void dbus_put_f64(ByteBuf *b, f64 v) {
    u64 bits;
    memcpy(&bits, &v, sizeof bits);
    dbus_pad(b, 8);
    for (u32 i = 0; i < 8; i++) array_push(b, (u8)(bits >> (8 * i)));
}

void dbus_put_str(ByteBuf *b, Str s) {
    dbus_put_u32(b, (u32)s.len);
    usize at = b->len;
    array_append(b, s.ptr, s.len);
    array_push(b, 0);
    for (usize i = 0; i < s.len;) {
        u32 cp;
        bool valid;
        u32 step = utf8_decode((const u8 *)s.ptr + i, s.len - i, &cp, &valid);
        if (!valid || !cp) memset(b->items + at + i, '?', step);
        i += step;
    }
}

void dbus_put_sig(ByteBuf *b, const char *sig) {
    usize n = strlen(sig);
    array_push(b, (u8)n);
    array_append(b, sig, n + 1);
}

static void set_u32(ByteBuf *b, usize at, u32 v) {
    for (u32 i = 0; i < 4; i++) b->items[at + i] = (u8)(v >> (8 * i));
}

usize dbus_array_begin(ByteBuf *b, u32 align) {
    dbus_put_u32(b, 0);
    usize mark = b->len - 4;
    dbus_pad(b, align);
    return mark;
}

void dbus_array_end(ByteBuf *b, usize mark, u32 align) {
    usize start = ALIGN_UP(mark + 4, (usize)align);
    set_u32(b, mark, (u32)(b->len - start));
}

static void put_field(ByteBuf *b, u8 code, const char *sig, Str value) {
    if (!value.len) return;
    dbus_pad(b, 8);
    dbus_put_byte(b, code);
    dbus_put_sig(b, sig);
    if (sig[0] == 'g') {
        array_push(b, (u8)value.len);
        array_append(b, value.ptr, value.len);
        array_push(b, 0);
    } else {
        dbus_put_str(b, value);
    }
}

void dbus_encode(ByteBuf *out, const DbusMsg *m) {
    // The header is aligned from the start of the message, so it is built on its own.
    ByteBuf h = {0};
    dbus_put_byte(&h, 'l');
    dbus_put_byte(&h, m->type);
    dbus_put_byte(&h, m->flags);
    dbus_put_byte(&h, 1);
    dbus_put_u32(&h, (u32)m->body.len);
    dbus_put_u32(&h, m->serial);
    usize fields = dbus_array_begin(&h, 8);
    put_field(&h, FIELD_PATH, "o", m->path);
    put_field(&h, FIELD_INTERFACE, "s", m->interface);
    put_field(&h, FIELD_MEMBER, "s", m->member);
    put_field(&h, FIELD_ERROR_NAME, "s", m->error_name);
    if (m->reply_serial) {
        dbus_pad(&h, 8);
        dbus_put_byte(&h, FIELD_REPLY_SERIAL);
        dbus_put_sig(&h, "u");
        dbus_put_u32(&h, m->reply_serial);
    }
    put_field(&h, FIELD_DESTINATION, "s", m->destination);
    put_field(&h, FIELD_SENDER, "s", m->sender);
    put_field(&h, FIELD_SIGNATURE, "g", m->signature);
    dbus_array_end(&h, fields, 8);
    dbus_pad(&h, 8);
    array_append(out, h.items, h.len);
    array_append(out, m->body.ptr, m->body.len);
    array_free(&h);
}

// --- reading ---

static bool take(DbusReader *r, u32 align, usize n) {
    if (r->bad) return false;
    usize at = ALIGN_UP(r->pos, (usize)align);
    if (at > r->len || n > r->len - at) {
        r->bad = true;
        return false;
    }
    r->pos = at;
    return true;
}

DbusReader dbus_reader(const DbusMsg *m) {
    return (DbusReader){.p = (const u8 *)m->body.ptr, .len = m->body.len, .big = m->big};
}

bool dbus_get_pad(DbusReader *r, u32 align) {
    return take(r, align, 0);
}

u8 dbus_get_byte(DbusReader *r) {
    if (!take(r, 1, 1)) return 0;
    return r->p[r->pos++];
}

static u32 get_u16(DbusReader *r) {
    if (!take(r, 2, 2)) return 0;
    const u8 *p = r->p + r->pos;
    r->pos += 2;
    return r->big ? (u32)p[0] << 8 | p[1] : (u32)p[1] << 8 | p[0];
}

u32 dbus_get_u32(DbusReader *r) {
    if (!take(r, 4, 4)) return 0;
    const u8 *p = r->p + r->pos;
    r->pos += 4;
    if (r->big) return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    return (u32)p[3] << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0];
}

i32 dbus_get_i32(DbusReader *r) {
    return (i32)dbus_get_u32(r);
}

bool dbus_get_bool(DbusReader *r) {
    return dbus_get_u32(r) != 0;
}

// `n` bytes of text and the NUL after them.
static Str get_text(DbusReader *r, usize n) {
    if (!take(r, 1, n + 1) || r->p[r->pos + n]) {
        r->bad = true;
        return (Str){0};
    }
    Str s = {(const char *)r->p + r->pos, n};
    r->pos += n + 1;
    return s;
}

Str dbus_get_str(DbusReader *r) {
    u32 n = dbus_get_u32(r);
    if (r->bad) return (Str){0};
    return get_text(r, n);
}

Str dbus_get_sig(DbusReader *r) {
    u8 n = dbus_get_byte(r);
    if (r->bad) return (Str){0};
    return get_text(r, n);
}

static u32 align_of(char c) {
    switch (c) {
    case 'y':
    case 'g':
    case 'v':
        return 1;
    case 'n':
    case 'q':
        return 2;
    case 'x':
    case 't':
    case 'd':
    case '(':
    case '{':
        return 8;
    default:
        return 4;
    }
}

// Passes over one complete type of a signature without reading anything. NULL when the
// signature is not one.
static const char *type_end(const char *s, const char *end, u32 depth) {
    if (s >= end || depth > MAX_DEPTH) return NULL;
    char c = *s++;
    if (strchr("ybnqiuxtdsogvh", c)) return s;
    if (c == 'a') return type_end(s, end, depth + 1);
    if (c != '(' && c != '{') return NULL;
    char close = c == '(' ? ')' : '}';
    u32 members = 0;
    while (s < end && *s != close) {
        s = type_end(s, end, depth + 1);
        if (!s) return NULL;
        members++;
    }
    if (s >= end || !members) return NULL;
    return s + 1;
}

static bool skip_one(DbusReader *r, const char **sig, const char *end, u32 depth) {
    const char *s = *sig;
    const char *after = type_end(s, end, depth);
    if (!after || r->bad) {
        r->bad = true;
        return false;
    }
    *sig = after;
    switch (*s) {
    case 'y':
        dbus_get_byte(r);
        break;
    case 'n':
    case 'q':
        get_u16(r);
        break;
    case 'b':
    case 'i':
    case 'u':
    case 'h':
        dbus_get_u32(r);
        break;
    case 'x':
    case 't':
    case 'd':
        if (take(r, 8, 8)) r->pos += 8;
        break;
    case 's':
    case 'o':
        dbus_get_str(r);
        break;
    case 'g':
        dbus_get_sig(r);
        break;
    case 'v': {
        Str inner = dbus_get_sig(r);
        if (r->bad || !inner.len) {
            r->bad = true;
            break;
        }
        const char *is = inner.ptr, *ie = inner.ptr + inner.len;
        if (!skip_one(r, &is, ie, depth + 1) || is != ie) r->bad = true;
        break;
    }
    case 'a': {
        // The elements are not read one by one: the length says where they end.
        u32 n = dbus_get_u32(r);
        if (take(r, align_of(s[1]), n)) r->pos += n;
        break;
    }
    default: { // a struct or a dictionary entry
        if (!take(r, 8, 0)) break;
        const char *member = s + 1;
        while (member < after - 1)
            if (!skip_one(r, &member, after - 1, depth + 1)) break;
        break;
    }
    }
    return !r->bad;
}

bool dbus_skip(DbusReader *r, Str signature) {
    if (!signature.len) return !r->bad; // nothing to pass over, and no pointer to add to
    const char *s = signature.ptr, *end = signature.ptr + signature.len;
    while (s < end)
        if (!skip_one(r, &s, end, 0)) return false;
    return !r->bad;
}

int dbus_decode(Str data, DbusMsg *m, usize *used) {
    *m = (DbusMsg){0};
    *used = 0;
    const u8 *p = (const u8 *)data.ptr;
    if (data.len >= 1 && p[0] != 'l' && p[0] != 'B') return -1;
    if (data.len >= 4 && (p[1] == 0 || p[3] != 1)) return -1;
    if (data.len < 16) return 0;
    DbusReader r = {.p = p, .len = 16, .pos = 4, .big = p[0] == 'B'};
    u32 body_len = dbus_get_u32(&r);
    m->serial = dbus_get_u32(&r);
    u32 fields_len = dbus_get_u32(&r);
    if (body_len > DBUS_MAX_MESSAGE || fields_len > DBUS_MAX_MESSAGE) return -1;
    usize fields_end = 16 + (usize)fields_len;
    usize total = ALIGN_UP(fields_end, (usize)8) + body_len;
    if (total > DBUS_MAX_MESSAGE || !m->serial) return -1;
    if (data.len < total) return 0;
    m->type = p[1];
    m->flags = p[2];
    m->big = r.big;
    r.len = fields_end;
    while (r.pos < fields_end) {
        if (!take(&r, 8, 1)) return -1;
        u8 code = dbus_get_byte(&r);
        Str sig = dbus_get_sig(&r);
        if (r.bad) return -1;
        Str *text = code == FIELD_PATH          ? &m->path
                    : code == FIELD_INTERFACE   ? &m->interface
                    : code == FIELD_MEMBER      ? &m->member
                    : code == FIELD_ERROR_NAME  ? &m->error_name
                    : code == FIELD_DESTINATION ? &m->destination
                    : code == FIELD_SENDER      ? &m->sender
                                                : NULL;
        if (text) {
            if (!str_eq(sig, code == FIELD_PATH ? S("o") : S("s"))) return -1;
            *text = dbus_get_str(&r);
        } else if (code == FIELD_REPLY_SERIAL) {
            if (!str_eq(sig, S("u"))) return -1;
            m->reply_serial = dbus_get_u32(&r);
        } else if (code == FIELD_SIGNATURE) {
            if (!str_eq(sig, S("g"))) return -1;
            m->signature = dbus_get_sig(&r);
        } else {
            dbus_skip(&r, sig);
        }
        if (r.bad) return -1;
    }
    m->body = (Str){data.ptr + (total - body_len), body_len};
    *used = total;
    return 1;
}

// --- addresses ---

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool unescape(Str s, char *out, usize cap) {
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c == '%') {
            if (i + 2 >= s.len) return false;
            int hi = hex_digit(s.ptr[i + 1]), lo = hex_digit(s.ptr[i + 2]);
            if (hi < 0 || lo < 0) return false;
            c = (char)(hi * 16 + lo);
            i += 2;
        }
        if (!c || n + 1 >= cap) return false;
        out[n++] = c;
    }
    out[n] = 0;
    return n > 0;
}

bool dbus_address_path(Str address, char *out, usize cap) {
    while (address.len) {
        usize semi = str_find_char(address, ';');
        Str one = str_sub(address, 0, MIN(semi, address.len));
        address = semi >= address.len ? (Str){0} : str_sub(address, semi + 1, address.len);
        if (!str_starts_with(one, S("unix:"))) continue;
        Str rest = str_sub(one, 5, one.len);
        while (rest.len) {
            usize comma = str_find_char(rest, ',');
            Str pair = str_sub(rest, 0, MIN(comma, rest.len));
            rest = comma >= rest.len ? (Str){0} : str_sub(rest, comma + 1, rest.len);
            if (str_starts_with(pair, S("path=")) && unescape(str_sub(pair, 5, pair.len), out, cap))
                return true;
        }
    }
    return false;
}
