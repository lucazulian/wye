#include "debug/svd.h"

#include "base/array.h"
#include "base/utf8.h"
#include "base/xml.h"

#include <stdlib.h>
#include <string.h>

#define MAX_CLUSTER_DEPTH 4

typedef Array(SvdRegister) Registers;
typedef Array(SvdField) Fields;

// What an element gives its children when they do not say: 0 for "not said".
typedef struct Defaults {
    u8 size;
    u8 access; // SvdAccess + 1
} Defaults;

// An array of registers, clusters or fields: <dim>, <dimIncrement>, <dimIndex>.
typedef struct Dim {
    u64 count, step;
    Str index; // "A,B,C", "0-3" or empty: counted from 0
    bool present;
} Dim;

typedef struct Parser {
    Xml x;
    Arena *arena;
    u32 registers; // of the whole file so far
} Parser;

static bool is(const Xml *x, const char *name) {
    return str_eq(x->name, str_from_cstr(name));
}

// Decimal, 0x hexadecimal, or binary as "#1010" and "0b1010" (an x there is a 0).
static bool parse_number(Str s, u64 *out) {
    s = str_trim(s);
    u32 base = 10;
    if (s.len > 2 && s.ptr[0] == '0' && (s.ptr[1] == 'x' || s.ptr[1] == 'X')) {
        base = 16;
        s = str_sub(s, 2, s.len);
    } else if (s.len > 2 && s.ptr[0] == '0' && (s.ptr[1] == 'b' || s.ptr[1] == 'B')) {
        base = 2;
        s = str_sub(s, 2, s.len);
    } else if (s.len > 1 && s.ptr[0] == '#') {
        base = 2;
        s = str_sub(s, 1, s.len);
    }
    if (!s.len) return false;
    u64 v = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        u32 d;
        if (c >= '0' && c <= '9')
            d = (u32)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (u32)(c - 'a') + 10;
        else if (c >= 'A' && c <= 'F')
            d = (u32)(c - 'A') + 10;
        else if (base == 2 && (c == 'x' || c == 'X'))
            d = 0;
        else
            return false;
        if (d >= base || v > (UINT64_MAX - d) / base) return false;
        v = v * base + d;
    }
    *out = v;
    return true;
}

// A name as it can be shown: bounded, one line, valid text.
static Str clean_name(Arena *arena, Str s) {
    s = str_trim(s);
    if (s.len > SVD_MAX_NAME) s.len = SVD_MAX_NAME;
    bool valid = utf8_valid(s);
    char *out = arena_alloc_n(arena, char, s.len + 1);
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        out[i] = c < 0x20 || c == 0x7f || (c >= 0x80 && !valid) ? '?' : (char)c;
    }
    // A cut in the middle of a character leaves its first bytes: they go.
    usize len = valid ? utf8_valid_prefix((Str){out, s.len}) : s.len;
    return (Str){out, len};
}

static u8 parse_size(Str s) {
    u64 v;
    if (!parse_number(s, &v)) return 0;
    return v == 8 || v == 16 || v == 32 || v == 64 ? (u8)v : 0;
}

static u8 parse_access(Str s) {
    if (str_eq(s, S("read-only"))) return SVD_READ_ONLY + 1;
    if (str_eq(s, S("write-only")) || str_eq(s, S("writeOnce"))) return SVD_WRITE_ONLY + 1;
    if (str_eq(s, S("read-write")) || str_eq(s, S("read-writeOnce"))) return SVD_READ_WRITE + 1;
    return 0;
}

// The leaf elements every level may hold. True when `x` was one of them (and is consumed).
static bool common_leaf(Parser *p, Defaults *d, Dim *dim, bool *ok) {
    Str text;
    bool size = is(&p->x, "size"), access = is(&p->x, "access"), count = is(&p->x, "dim");
    bool step = is(&p->x, "dimIncrement"), index = is(&p->x, "dimIndex");
    if (!size && !access && !count && !step && !index) return false;
    *ok = xml_leaf(&p->x, p->arena, &text);
    if (!*ok) return true;
    u64 v;
    if (size && parse_size(text)) d->size = parse_size(text);
    if (access && parse_access(text)) d->access = parse_access(text);
    if (count && dim && parse_number(text, &v)) dim->count = v, dim->present = true;
    if (step && dim && parse_number(text, &v)) dim->step = v;
    if (index && dim) dim->index = text;
    return true;
}

// The name of element `i` of an array: "%s" replaced by its index, which is added at the
// end when the name has no place for it.
static Str indexed(Arena *arena, Str name, const Dim *dim, u64 i) {
    Str index = {0};
    if (dim->index.len) {
        usize comma = str_find_char(dim->index, ','), dash = str_find_char(dim->index, '-');
        u64 from, to;
        if (comma == STR_NPOS && dash != STR_NPOS && dash > 0 &&
            parse_number(str_sub(dim->index, 0, dash), &from) &&
            parse_number(str_sub(dim->index, dash + 1, dim->index.len), &to) && from <= to &&
            i <= to - from) {
            index = str_fmt(arena, "%llu", (unsigned long long)(from + i));
        } else {
            Str rest = dim->index;
            for (u64 k = 0; rest.len; k++) {
                usize end = str_find_char(rest, ',');
                Str item = str_trim(str_sub(rest, 0, end == STR_NPOS ? rest.len : end));
                if (k == i) {
                    index = item;
                    break;
                }
                rest = end == STR_NPOS ? S("") : str_sub(rest, end + 1, rest.len);
            }
        }
    }
    if (!index.len) index = str_fmt(arena, "%llu", (unsigned long long)i);
    usize at = str_find(name, S("%s"));
    Str out = at == STR_NPOS ? str_fmt(arena, "%.*s%.*s", STR_ARG(name), STR_ARG(index))
                             : str_fmt(arena, "%.*s%.*s%.*s", STR_ARG(str_sub(name, 0, at)),
                                       STR_ARG(index), STR_ARG(str_sub(name, at + 2, name.len)));
    return clean_name(arena, out);
}

// --- fields ---------------------------------------------------------------------------

static bool parse_field(Parser *p, Fields *out) {
    Str name = {0}, text;
    u64 lsb = 0, width = 0, msb = 0, v;
    bool has_offset = false, has_width = false, has_lsb = false, has_msb = false;
    Dim dim = {0};
    Defaults unused = {0};
    u32 depth = p->x.depth;
    for (;;) {
        XmlEvent ev = xml_next(&p->x);
        if (ev == XML_END || ev == XML_ERROR) return false;
        if (ev == XML_CLOSE && p->x.depth < depth) break;
        if (ev != XML_OPEN) continue;
        bool ok = true;
        if (common_leaf(p, &unused, &dim, &ok)) {
            if (!ok) return false;
            continue;
        }
        bool n = is(&p->x, "name"), offset = is(&p->x, "bitOffset"), w = is(&p->x, "bitWidth");
        bool l = is(&p->x, "lsb"), m = is(&p->x, "msb"), range = is(&p->x, "bitRange");
        if (!n && !offset && !w && !l && !m && !range) {
            if (!xml_skip(&p->x)) return false;
            continue;
        }
        if (!xml_leaf(&p->x, p->arena, &text)) return false;
        if (n) name = text;
        if (offset && parse_number(text, &v)) lsb = v, has_offset = true;
        if (w && parse_number(text, &v)) width = v, has_width = true;
        if (l && parse_number(text, &v)) lsb = v, has_lsb = true;
        if (m && parse_number(text, &v)) msb = v, has_msb = true;
        // "[msb:lsb]"
        usize colon = str_find_char(text, ':');
        if (range && text.len > 2 && text.ptr[0] == '[' && text.ptr[text.len - 1] == ']' &&
            colon != STR_NPOS) {
            u64 hi, lo;
            if (parse_number(str_sub(text, 1, colon), &hi) &&
                parse_number(str_sub(text, colon + 1, text.len - 1), &lo))
                msb = hi, lsb = lo, has_lsb = has_msb = true;
        }
    }
    if (has_lsb && has_msb && msb >= lsb && msb < 64)
        width = msb - lsb + 1;
    else if (!(has_offset && has_width))
        return true; // it does not say where it is: left out
    if (!name.len || !width || lsb >= 64 || width > 64 - lsb) return true;
    u64 count = dim.present ? dim.count : 1, step = dim.step ? dim.step : width;
    for (u64 i = 0; i < count && out->len < SVD_MAX_FIELDS; i++) {
        if (step && i > (63 - lsb) / step) break;
        u64 at = lsb + i * step;
        if (at >= 64 || width > 64 - at) break;
        SvdField f = {.name = dim.present ? indexed(p->arena, name, &dim, i)
                                          : clean_name(p->arena, name),
                      .lsb = (u8)at,
                      .width = (u8)width};
        array_push(out, f);
    }
    return true;
}

static int field_order(const void *a, const void *b) {
    const SvdField *x = a, *y = b;
    if (x->lsb != y->lsb) return x->lsb > y->lsb ? -1 : 1;
    return 0;
}

// --- registers and clusters -----------------------------------------------------------

static bool parse_registers(Parser *p, Defaults inherited, Registers *out, u32 nesting);

// Adds the registers of an array or a cluster, placed and named. `inner` holds them as
// they are inside one element: offsets from its start, names without its own.
static void expand(Parser *p, Registers *out, const SvdRegister *inner, usize inner_count, Str name,
                   u64 offset, const Dim *dim, bool cluster) {
    u64 count = dim->present ? dim->count : 1;
    for (u64 i = 0; i < count; i++) {
        if (dim->step && i > (UINT64_MAX - offset) / dim->step) break;
        u64 start = offset + i * dim->step;
        Str own = dim->present ? indexed(p->arena, name, dim, i) : clean_name(p->arena, name);
        for (usize k = 0; k < inner_count; k++) {
            if (out->len >= SVD_MAX_REGISTERS || p->registers >= SVD_MAX_ALL_REGISTERS) return;
            SvdRegister r = inner[k];
            if (r.offset > UINT64_MAX - start) continue;
            r.offset += start;
            r.name = cluster ? clean_name(p->arena, str_fmt(p->arena, "%.*s_%.*s", STR_ARG(own),
                                                            STR_ARG(r.name)))
                             : own;
            array_push(out, r);
            p->registers++;
        }
    }
}

static bool parse_register(Parser *p, Defaults d, Registers *out) {
    Str name = {0}, text;
    u64 offset = 0, v;
    bool has_offset = false, read_action = false;
    Dim dim = {0};
    Fields fields = {0};
    u32 depth = p->x.depth;
    bool ok = true;
    while (ok) {
        XmlEvent ev = xml_next(&p->x);
        if (ev == XML_END || ev == XML_ERROR) ok = false;
        if (!ok || (ev == XML_CLOSE && p->x.depth < depth)) break;
        if (ev != XML_OPEN) continue;
        if (common_leaf(p, &d, &dim, &ok)) continue;
        if (is(&p->x, "fields")) {
            u32 inside = p->x.depth;
            while (ok) {
                ev = xml_next(&p->x);
                if (ev == XML_END || ev == XML_ERROR) ok = false;
                if (!ok || (ev == XML_CLOSE && p->x.depth < inside)) break;
                if (ev != XML_OPEN) continue;
                ok = is(&p->x, "field") ? parse_field(p, &fields) : xml_skip(&p->x);
            }
            continue;
        }
        bool n = is(&p->x, "name"), at = is(&p->x, "addressOffset");
        bool action = is(&p->x, "readAction");
        if (!n && !at && !action) {
            ok = xml_skip(&p->x);
            continue;
        }
        ok = xml_leaf(&p->x, p->arena, &text);
        if (n) name = text;
        if (at && parse_number(text, &v)) offset = v, has_offset = true;
        read_action |= action;
    }
    if (ok && name.len && has_offset) {
        SvdRegister r = {.offset = 0,
                         .size = d.size ? d.size : 32,
                         .access = d.access ? (u8)(d.access - 1) : SVD_READ_WRITE,
                         .read_action = read_action};
        // The fields that fit the register, the highest bits first.
        usize kept = 0;
        for (usize i = 0; i < fields.len; i++)
            if (fields.items[i].lsb + fields.items[i].width <= r.size)
                fields.items[kept++] = fields.items[i];
        if (kept) qsort(fields.items, kept, sizeof *fields.items, field_order);
        r.field_count = (u32)kept;
        r.fields = arena_alloc_n(p->arena, SvdField, kept ? kept : 1);
        if (kept) memcpy(r.fields, fields.items, kept * sizeof *fields.items);
        if (!dim.step) dim.step = r.size / 8;
        expand(p, out, &r, 1, name, offset, &dim, false);
    }
    array_free(&fields);
    return ok;
}

static bool parse_cluster(Parser *p, Defaults d, Registers *out, u32 nesting) {
    Str name = {0}, text;
    u64 offset = 0, v;
    Dim dim = {0};
    Registers inner = {0};
    u32 depth = p->x.depth;
    bool ok = true;
    while (ok) {
        XmlEvent ev = xml_next(&p->x);
        if (ev == XML_END || ev == XML_ERROR) ok = false;
        if (!ok || (ev == XML_CLOSE && p->x.depth < depth)) break;
        if (ev != XML_OPEN) continue;
        if (common_leaf(p, &d, &dim, &ok)) continue;
        if (is(&p->x, "register")) {
            ok = parse_register(p, d, &inner);
        } else if (is(&p->x, "cluster") && nesting < MAX_CLUSTER_DEPTH) {
            ok = parse_cluster(p, d, &inner, nesting + 1);
        } else if (is(&p->x, "name") || is(&p->x, "addressOffset")) {
            bool n = is(&p->x, "name");
            ok = xml_leaf(&p->x, p->arena, &text);
            if (n) name = text;
            if (!n && parse_number(text, &v)) offset = v;
        } else {
            ok = xml_skip(&p->x);
        }
    }
    // What was counted while reading the inside is counted again as it is written out.
    p->registers -= (u32)MIN(inner.len, (usize)p->registers);
    if (ok && name.len) expand(p, out, inner.items, inner.len, name, offset, &dim, true);
    array_free(&inner);
    return ok;
}

// The children of <registers>: registers and clusters.
static bool parse_registers(Parser *p, Defaults inherited, Registers *out, u32 nesting) {
    u32 depth = p->x.depth;
    for (;;) {
        XmlEvent ev = xml_next(&p->x);
        if (ev == XML_END || ev == XML_ERROR) return false;
        if (ev == XML_CLOSE && p->x.depth < depth) return true;
        if (ev != XML_OPEN) continue;
        bool ok = is(&p->x, "register")  ? parse_register(p, inherited, out)
                  : is(&p->x, "cluster") ? parse_cluster(p, inherited, out, nesting)
                                         : xml_skip(&p->x);
        if (!ok) return false;
    }
}

static int register_order(const void *a, const void *b) {
    const SvdRegister *x = a, *y = b;
    if (x->offset != y->offset) return x->offset < y->offset ? -1 : 1;
    usize n = MIN(x->name.len, y->name.len);
    int c = n ? memcmp(x->name.ptr, y->name.ptr, n) : 0;
    return c ? c : (x->name.len > y->name.len) - (x->name.len < y->name.len);
}

// --- peripherals ----------------------------------------------------------------------

typedef struct Peripheral {
    SvdPeripheral p;
    Str derived; // the name of the one it takes its registers from; may be empty
} Peripheral;
typedef Array(Peripheral) Peripherals;

static bool parse_peripheral(Parser *p, Defaults d, Peripherals *out) {
    Peripheral per = {0};
    Str text;
    u64 v;
    bool has_base = false;
    if (xml_attr(&p->x, p->arena, "derivedFrom", &text)) per.derived = clean_name(p->arena, text);
    Registers regs = {0};
    u32 depth = p->x.depth;
    bool ok = true;
    while (ok) {
        XmlEvent ev = xml_next(&p->x);
        if (ev == XML_END || ev == XML_ERROR) ok = false;
        if (!ok || (ev == XML_CLOSE && p->x.depth < depth)) break;
        if (ev != XML_OPEN) continue;
        if (common_leaf(p, &d, NULL, &ok)) continue;
        if (is(&p->x, "registers")) {
            ok = parse_registers(p, d, &regs, 0);
        } else if (is(&p->x, "name") || is(&p->x, "baseAddress")) {
            bool n = is(&p->x, "name");
            ok = xml_leaf(&p->x, p->arena, &text);
            if (n) per.p.name = clean_name(p->arena, text);
            if (!n && parse_number(text, &v)) per.p.base = v, has_base = true;
        } else {
            ok = xml_skip(&p->x);
        }
    }
    if (ok && per.p.name.len && has_base && out->len < SVD_MAX_PERIPHERALS) {
        if (regs.len) qsort(regs.items, regs.len, sizeof *regs.items, register_order);
        per.p.register_count = (u32)regs.len;
        per.p.registers = arena_alloc_n(p->arena, SvdRegister, regs.len ? regs.len : 1);
        if (regs.len) memcpy(per.p.registers, regs.items, regs.len * sizeof *regs.items);
        array_push(out, per);
    }
    array_free(&regs);
    return ok;
}

static int peripheral_order(const void *a, const void *b) {
    const SvdPeripheral *x = a, *y = b;
    usize n = MIN(x->name.len, y->name.len);
    int c = n ? memcmp(x->name.ptr, y->name.ptr, n) : 0;
    if (c) return c;
    if (x->name.len != y->name.len) return x->name.len < y->name.len ? -1 : 1;
    return (x->base > y->base) - (x->base < y->base);
}

static bool parse_device(Parser *p, Svd *out, Peripherals *all) {
    Defaults d = {0};
    Str text;
    u32 depth = p->x.depth;
    for (;;) {
        XmlEvent ev = xml_next(&p->x);
        if (ev == XML_END || ev == XML_ERROR) return false;
        if (ev == XML_CLOSE && p->x.depth < depth) return true;
        if (ev != XML_OPEN) continue;
        bool ok = true;
        if (common_leaf(p, &d, NULL, &ok)) {
            if (!ok) return false;
        } else if (is(&p->x, "name")) {
            if (!xml_leaf(&p->x, p->arena, &text)) return false;
            out->device = clean_name(p->arena, text);
        } else if (is(&p->x, "peripherals")) {
            u32 inside = p->x.depth;
            for (;;) {
                ev = xml_next(&p->x);
                if (ev == XML_END || ev == XML_ERROR) return false;
                if (ev == XML_CLOSE && p->x.depth < inside) break;
                if (ev != XML_OPEN) continue;
                ok = is(&p->x, "peripheral") ? parse_peripheral(p, d, all) : xml_skip(&p->x);
                if (!ok) return false;
            }
        } else if (!xml_skip(&p->x)) {
            return false;
        }
    }
}

bool svd_parse(Str xml, Arena *arena, Svd *out, Str *error) {
    Str none;
    if (!error) error = &none;
    *out = (Svd){0};
    if (xml.len > SVD_MAX_FILE) {
        *error = S("the file is too large to be a chip's description");
        return false;
    }
    Parser p = {.arena = arena};
    xml_init(&p.x, xml);
    Peripherals all = {0};
    bool found = false, ok = true;
    while (ok && !found) {
        XmlEvent ev = xml_next(&p.x);
        if (ev == XML_END || ev == XML_ERROR) break;
        if (ev != XML_OPEN) continue;
        if (is(&p.x, "device")) {
            found = true;
            ok = parse_device(&p, out, &all);
        } else {
            ok = xml_skip(&p.x);
        }
    }
    if (p.x.error) {
        *error = str_fmt(arena, "it is not well-formed XML: %s", p.x.error);
        ok = false;
    } else if (!found) {
        *error = S("it has no <device> element: it is not an SVD file");
        ok = false;
    } else if (!ok) {
        *error = S("it ends before its <device> element does");
    } else if (!all.len) {
        *error = S("it describes no peripherals");
        ok = false;
    }
    if (ok) {
        // A peripheral without registers of its own has those of the one it is derived from.
        for (usize i = 0; i < all.len; i++) {
            Peripheral *per = &all.items[i];
            if (!per->derived.len || per->p.register_count) continue;
            for (usize k = 0; k < all.len; k++) {
                const Peripheral *from = &all.items[k];
                if (k == i || from->derived.len || !str_eq(from->p.name, per->derived)) continue;
                per->p.registers = from->p.registers;
                per->p.register_count = from->p.register_count;
                break;
            }
        }
        out->peripheral_count = (u32)all.len;
        out->peripherals = arena_alloc_n(arena, SvdPeripheral, all.len);
        for (usize i = 0; i < all.len; i++) out->peripherals[i] = all.items[i].p;
        if (all.len) qsort(out->peripherals, all.len, sizeof *out->peripherals, peripheral_order);
    }
    array_free(&all);
    return ok;
}

u64 svd_field_value(const SvdField *f, u64 register_value) {
    u64 mask = f->width >= 64 ? UINT64_MAX : (1ull << f->width) - 1;
    return (register_value >> f->lsb) & mask;
}
