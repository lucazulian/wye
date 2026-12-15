// A chip description (CMSIS-SVD) on arbitrary bytes, as they come and again inside the
// elements such a file has, so that what reads registers and fields is reached. The XML
// reader under it ends on any input; what is accepted stays within its bounds.
#include "base/arena.h"
#include "base/array.h"
#include "base/utf8.h"
#include "base/xml.h"
#include "debug/svd.h"

#include <string.h>

static void check(Str xml) {
    Arena *arena = arena_new(0);
    Svd svd;
    Str error = {0};
    if (!svd_parse(xml, arena, &svd, &error)) {
        ASSERT(error.len);
        arena_free(arena);
        return;
    }
    ASSERT(svd.peripheral_count >= 1 && svd.peripheral_count <= SVD_MAX_PERIPHERALS);
    ASSERT(utf8_valid(svd.device) && svd.device.len <= SVD_MAX_NAME);
    for (u32 i = 0; i < svd.peripheral_count; i++) {
        const SvdPeripheral *p = &svd.peripherals[i];
        ASSERT(p->name.len && p->name.len <= SVD_MAX_NAME);
        ASSERT(p->register_count <= SVD_MAX_REGISTERS);
        for (u32 k = 0; k < p->register_count; k++) {
            const SvdRegister *r = &p->registers[k];
            ASSERT(r->size == 8 || r->size == 16 || r->size == 32 || r->size == 64);
            ASSERT(r->access <= SVD_WRITE_ONLY);
            ASSERT(r->name.len <= SVD_MAX_NAME);
            ASSERT(r->field_count <= SVD_MAX_FIELDS);
            if (k) ASSERT(p->registers[k - 1].offset <= r->offset);
            for (u32 f = 0; f < r->field_count; f++) {
                const SvdField *field = &r->fields[f];
                ASSERT(field->width >= 1 && field->lsb + field->width <= r->size);
                ASSERT(field->name.len && field->name.len <= SVD_MAX_NAME);
                if (f) ASSERT(r->fields[f - 1].lsb >= field->lsb);
                u64 v = svd_field_value(field, UINT64_MAX);
                ASSERT(field->width == 64 || v == (1ull << field->width) - 1);
            }
        }
    }
    arena_free(arena);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str raw = {(const char *)data, size};
    // The reader alone: every document ends, in END or in ERROR.
    Xml x;
    xml_init(&x, raw);
    Arena *arena = arena_new(0);
    for (usize steps = 0;; steps++) {
        XmlEvent ev = xml_next(&x);
        if (ev == XML_END || ev == XML_ERROR) {
            ASSERT(ev == XML_END || x.error);
            break;
        }
        ASSERT(steps <= 2 * size + 2);
        ASSERT(x.depth <= XML_MAX_DEPTH);
        if (ev == XML_OPEN) {
            Str value;
            xml_attr(&x, arena, "derivedFrom", &value);
        }
        if (ev == XML_TEXT) xml_decode(arena, x.text);
    }
    arena_free(arena);

    check(raw);
    static const char head[] = "<device><name>F</name><peripherals><peripheral><name>P</name>"
                               "<baseAddress>0x40000000</baseAddress><registers>";
    static const char tail[] = "</registers></peripheral></peripherals></device>";
    ByteBuf wrapped = {0};
    array_append(&wrapped, (const u8 *)head, sizeof head - 1);
    array_append(&wrapped, data, size);
    array_append(&wrapped, (const u8 *)tail, sizeof tail - 1);
    check((Str){(const char *)wrapped.items, wrapped.len});

    // And as the pieces such a file is made of, so that arrays, clusters and fields are met.
    static const char *const pieces[] = {"<register>",
                                         "</register>",
                                         "<cluster>",
                                         "</cluster>",
                                         "<fields>",
                                         "</fields>",
                                         "<field>",
                                         "</field>",
                                         "<name>",
                                         "</name>",
                                         "<dim>",
                                         "</dim>",
                                         "<dimIncrement>",
                                         "</dimIncrement>",
                                         "<dimIndex>",
                                         "</dimIndex>",
                                         "<size>",
                                         "</size>",
                                         "<access>",
                                         "</access>",
                                         "<bitOffset>",
                                         "</bitOffset>",
                                         "<bitWidth>",
                                         "</bitWidth>",
                                         "<bitRange>",
                                         "</bitRange>",
                                         "<lsb>",
                                         "</lsb>",
                                         "<msb>",
                                         "</msb>",
                                         "<addressOffset>",
                                         "</addressOffset>",
                                         "<readAction>",
                                         "</readAction>",
                                         "R%s",
                                         "0",
                                         "1",
                                         "3",
                                         "8",
                                         "0x10",
                                         "64",
                                         "4000000000",
                                         "0xffffffffffffffff",
                                         "[7:4]",
                                         "A,B,C",
                                         "0-3",
                                         "write-only",
                                         "read-only",
                                         "#101",
                                         "N",
                                         "&#x41;",
                                         "<!-- c -->",
                                         "<x/>",
                                         " ",
                                         "32"};
    array_clear(&wrapped);
    array_append(&wrapped, (const u8 *)head, sizeof head - 1);
    for (usize i = 0; i < size && wrapped.len < 8192; i++) {
        const char *piece = pieces[data[i] % ARRAY_LEN(pieces)];
        array_append(&wrapped, (const u8 *)piece, strlen(piece));
    }
    array_append(&wrapped, (const u8 *)tail, sizeof tail - 1);
    check((Str){(const char *)wrapped.items, wrapped.len});
    array_free(&wrapped);
    return 0;
}
