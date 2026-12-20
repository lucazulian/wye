// The XML reader, and the chip descriptions (CMSIS-SVD) read with it.
#include "test.h"

#include "base/array.h"
#include "base/xml.h"
#include "debug/svd.h"

// --- XML -----------------------------------------------------------------------------

// The document as a line of events: "<a", ">a", "'text'".
static Str events(Arena *a, const char *src) {
    Xml x;
    xml_init(&x, str_from_cstr(src));
    Str out = S("");
    for (int guard = 0; guard < 1000; guard++) {
        XmlEvent ev = xml_next(&x);
        if (ev == XML_END) return out;
        if (ev == XML_ERROR) return str_fmt(a, "%.*s !%s", STR_ARG(out), x.error);
        if (ev == XML_OPEN) out = str_fmt(a, "%.*s <%.*s", STR_ARG(out), STR_ARG(x.name));
        if (ev == XML_CLOSE) out = str_fmt(a, "%.*s >%.*s", STR_ARG(out), STR_ARG(x.name));
        if (ev == XML_TEXT) out = str_fmt(a, "%.*s '%.*s'", STR_ARG(out), STR_ARG(x.text));
    }
    return S("endless");
}

TEST(xml_reads_elements_and_text) {
    Arena *a = arena_new(0);
    CHECK_STR(events(a, "<a><b>one</b><c/> two <d x='1'>3</d></a>"),
              S(" <a <b 'one' >b <c >c ' two ' <d '3' >d >a"));
    // What is around the document: a declaration, a document type, comments, instructions.
    CHECK_STR(events(a, "\xef\xbb\xbf<?xml version=\"1.0\"?>\n<!DOCTYPE a [ <!ENTITY e \"x\"> ]>\n"
                        "<!-- a <comment> -->\n<a><?pi <x> ?>t<!-- - -->u</a>\n"),
              S(" <a 't' 'u' >a"));
    CHECK_STR(events(a, "<a><![CDATA[<raw> & ]]></a>"), S(" <a '<raw> & ' >a"));
    CHECK_STR(events(a, ""), S(""));
    CHECK_STR(events(a, "  \n "), S(""));
    arena_free(a);
}

TEST(xml_refuses_what_does_not_nest) {
    Arena *a = arena_new(0);
    CHECK(str_find(events(a, "<a><b></a></b>"), S("!")) != STR_NPOS);
    CHECK(str_find(events(a, "</a>"), S("!")) != STR_NPOS);
    CHECK(str_find(events(a, "<a"), S("!")) != STR_NPOS);
    CHECK(str_find(events(a, "<a x='1>"), S("!")) != STR_NPOS);
    CHECK(str_find(events(a, "<a><!-- never closed"), S("!")) != STR_NPOS);
    CHECK(str_find(events(a, "<a><![CDATA[ never closed"), S("!")) != STR_NPOS);
    CHECK(str_find(events(a, "<>"), S("!")) != STR_NPOS);
    // Deeper than any such file.
    ByteBuf deep = {0};
    for (int i = 0; i < XML_MAX_DEPTH + 1; i++) array_append(&deep, (const u8 *)"<a>", 3);
    array_push(&deep, 0);
    CHECK(str_find(events(a, (const char *)deep.items), S("!")) != STR_NPOS);
    array_free(&deep);
    arena_free(a);
}

TEST(xml_gives_leaves_attributes_and_skips) {
    Arena *a = arena_new(0);
    Xml x;
    xml_init(&x,
             S("<r one=\"1 &lt; 2\" two = 'b' three><skip><deep>x</deep></skip>"
               "<leaf>  a &amp; b  </leaf><mixed>t<i>u</i>v</mixed><empty/><last>z</last></r>"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    Str v;
    CHECK(xml_attr(&x, a, "one", &v));
    CHECK_STR(v, S("1 < 2"));
    CHECK(xml_attr(&x, a, "two", &v));
    CHECK_STR(v, S("b"));
    CHECK(!xml_attr(&x, a, "on", &v));
    CHECK(!xml_attr(&x, a, "four", &v));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(xml_skip(&x));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_STR(x.name, S("leaf"));
    CHECK(xml_leaf(&x, a, &v));
    CHECK_STR(v, S("a & b"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(xml_leaf(&x, a, &v)); // the first piece of its own text, none of its children's
    CHECK_STR(v, S("t"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(xml_leaf(&x, a, &v));
    CHECK_STR(v, S(""));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_STR(x.name, S("last"));
    CHECK(xml_leaf(&x, a, &v));
    CHECK_STR(v, S("z"));
    CHECK_EQ(xml_next(&x), XML_CLOSE);
    CHECK_EQ(xml_next(&x), XML_END);
    CHECK_EQ(xml_next(&x), XML_END);
    // Cut short: neither loops, both say so.
    xml_init(&x, S("<r><a><b>"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(!xml_skip(&x));
    xml_init(&x, S("<r>text"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(!xml_leaf(&x, a, &v));
    arena_free(a);
}

TEST(xml_decodes_entities) {
    Arena *a = arena_new(0);
    CHECK_STR(xml_decode(a, S("plain")), S("plain"));
    CHECK_STR(xml_decode(a, S("&lt;&gt;&amp;&quot;&apos;")), S("<>&\"'"));
    CHECK_STR(xml_decode(a, S("&#65;&#x42;&#xe8;&#x1F600;")), S("AB\xc3\xa8\xf0\x9f\x98\x80"));
    // What it does not know stays as written; what no text can hold is replaced.
    CHECK_STR(xml_decode(a, S("&nbsp; & &; &#; &#x; &lt")), S("&nbsp; & &; &#; &#x; &lt"));
    CHECK_STR(xml_decode(a, S("&#0;&#xD800;&#x110000;&#99999999;")),
              S("\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbd"));
    CHECK_STR(xml_decode(a, S("&#999999999;")), S("&#999999999;")); // longer than any number
    arena_free(a);
}

// --- SVD -----------------------------------------------------------------------------

// The shape of the file the Pico SDK ships for the RP2040, cut down.
static const char k_chip[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<device schemaVersion=\"1.1\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema-instance\">\n"
    "  <vendor>Raspberry Pi</vendor>\n  <name>RP2040</name>\n  <width>32</width>\n"
    "  <size>32</size>\n  <access>read-write</access>\n"
    "  <cpu><name>CM0PLUS</name><endian>little</endian></cpu>\n"
    "  <peripherals>\n"
    "    <peripheral>\n      <name>UART0</name>\n      <baseAddress>0x40034000</baseAddress>\n"
    "      <addressBlock><offset>0</offset><size>0x1000</size><usage>registers</usage>"
    "</addressBlock>\n"
    "      <interrupt><name>UART0_IRQ</name><value>20</value></interrupt>\n"
    "      <registers>\n"
    "        <register>\n          <name>UARTFR</name>\n"
    "          <description>Flag Register, UARTFR</description>\n"
    "          <addressOffset>0x0018</addressOffset>\n          <access>read-only</access>\n"
    "          <resetValue>0x00000090</resetValue>\n          <fields>\n"
    "            <field><name>BUSY</name><bitRange>[3:3]</bitRange></field>\n"
    "            <field><name>TXFE</name><bitRange>[7:7]</bitRange><access>read-only</access>"
    "<enumeratedValues><enumeratedValue><name>empty</name><value>1</value></enumeratedValue>"
    "</enumeratedValues></field>\n"
    "          </fields>\n        </register>\n"
    "        <register>\n          <name>UARTDR</name>\n"
    "          <addressOffset>0x0000</addressOffset>\n"
    "          <fields>\n"
    "            <field><name>DATA</name><bitOffset>0</bitOffset><bitWidth>8</bitWidth>"
    "<readAction>modify</readAction></field>\n"
    "            <field><name>OE</name><lsb>11</lsb><msb>11</msb></field>\n"
    "          </fields>\n        </register>\n"
    "        <register><name>UARTICR</name><addressOffset>0x44</addressOffset>"
    "<access>write-only</access><size>16</size></register>\n"
    "      </registers>\n    </peripheral>\n"
    "    <peripheral derivedFrom=\"UART0\">\n      <name>UART1</name>\n"
    "      <baseAddress>0x40038000</baseAddress>\n    </peripheral>\n"
    "    <peripheral>\n      <name>SIO</name>\n      <baseAddress>0xd0000000</baseAddress>\n"
    "      <size>8</size><access>read-only</access>\n"
    "      <registers><register><name>CPUID</name><addressOffset>0</addressOffset></register>"
    "</registers>\n    </peripheral>\n"
    "  </peripherals>\n</device>\n";

static const SvdPeripheral *peripheral(const Svd *svd, const char *name) {
    for (u32 i = 0; i < svd->peripheral_count; i++)
        if (str_eq(svd->peripherals[i].name, str_from_cstr(name))) return &svd->peripherals[i];
    return NULL;
}

// The registers of a peripheral as "NAME@offset/size" words, in their order.
static Str registers(Arena *a, const SvdPeripheral *p) {
    Str out = S("");
    for (u32 i = 0; p && i < p->register_count; i++)
        out = str_fmt(a, "%.*s%s%.*s@%llx/%u", STR_ARG(out), i ? " " : "",
                      STR_ARG(p->registers[i].name), (unsigned long long)p->registers[i].offset,
                      (u32)p->registers[i].size);
    return out;
}

// The fields of a register as "NAME[msb:lsb]" words, in their order.
static Str fields(Arena *a, const SvdRegister *r) {
    Str out = S("");
    for (u32 i = 0; i < r->field_count; i++)
        out =
            str_fmt(a, "%.*s%s%.*s[%u:%u]", STR_ARG(out), i ? " " : "", STR_ARG(r->fields[i].name),
                    (u32)r->fields[i].lsb + r->fields[i].width - 1, (u32)r->fields[i].lsb);
    return out;
}

// One peripheral P at 0x1000 with these registers, parsed.
static const SvdPeripheral *one(Arena *a, const char *inside) {
    Str xml = str_fmt(a,
                      "<device><name>D</name><peripherals><peripheral><name>P</name>"
                      "<baseAddress>0x1000</baseAddress><registers>%s</registers></peripheral>"
                      "</peripherals></device>",
                      inside);
    Svd *svd = arena_alloc(a, Svd);
    Str error = S("");
    if (!svd_parse(xml, a, svd, &error)) return NULL;
    return peripheral(svd, "P");
}

TEST(svd_reads_a_chip) {
    Arena *a = arena_new(0);
    Svd svd;
    Str error = S("stale");
    CHECK(svd_parse(str_from_cstr(k_chip), a, &svd, &error));
    CHECK_STR(svd.device, S("RP2040"));
    CHECK_EQ(svd.peripheral_count, 3);
    // By name, and each one's registers by address.
    CHECK_STR(svd.peripherals[0].name, S("SIO"));
    CHECK_STR(svd.peripherals[1].name, S("UART0"));
    CHECK_STR(svd.peripherals[2].name, S("UART1"));
    const SvdPeripheral *uart = peripheral(&svd, "UART0");
    CHECK_EQ(uart->base, 0x40034000);
    CHECK_STR(registers(a, uart), S("UARTDR@0/32 UARTFR@18/32 UARTICR@44/16"));
    CHECK_EQ(uart->registers[0].access, SVD_READ_WRITE);
    CHECK_EQ(uart->registers[1].access, SVD_READ_ONLY);
    CHECK_EQ(uart->registers[2].access, SVD_WRITE_ONLY);
    CHECK(!uart->registers[0].read_action); // a field's is not the register's
    CHECK_STR(fields(a, &uart->registers[0]), S("OE[11:11] DATA[7:0]"));
    CHECK_STR(fields(a, &uart->registers[1]), S("TXFE[7:7] BUSY[3:3]"));
    CHECK_EQ(uart->registers[2].field_count, 0);
    // Derived: the same registers at another address.
    const SvdPeripheral *other = peripheral(&svd, "UART1");
    CHECK_EQ(other->base, 0x40038000);
    CHECK_STR(registers(a, other), S("UARTDR@0/32 UARTFR@18/32 UARTICR@44/16"));
    // What a peripheral says for all its registers.
    const SvdPeripheral *sio = peripheral(&svd, "SIO");
    CHECK_STR(registers(a, sio), S("CPUID@0/8"));
    CHECK_EQ(sio->registers[0].access, SVD_READ_ONLY);
    CHECK_EQ(svd_field_value(&uart->registers[0].fields[1], 0xabcd), 0xcd);
    CHECK_EQ(svd_field_value(&uart->registers[0].fields[0], 0x0800), 1);
    CHECK_EQ(svd_field_value(&uart->registers[0].fields[0], 0xf7ff), 0);
    SvdField all = {.lsb = 0, .width = 64};
    CHECK_EQ(svd_field_value(&all, UINT64_MAX), UINT64_MAX);
    arena_free(a);
}

TEST(svd_writes_out_arrays_and_clusters) {
    Arena *a = arena_new(0);
    // An array with a place for the index, with named indices, and with none.
    CHECK_STR(registers(a, one(a, "<register><dim>3</dim><dimIncrement>4</dimIncrement>"
                                  "<name>GPIO%s_CTRL</name><addressOffset>0x10</addressOffset>"
                                  "</register>")),
              S("GPIO0_CTRL@10/32 GPIO1_CTRL@14/32 GPIO2_CTRL@18/32"));
    CHECK_STR(registers(a, one(a, "<register><dim>2</dim><dimIncrement>8</dimIncrement>"
                                  "<dimIndex>A,B</dimIndex><name>PORT%s</name>"
                                  "<addressOffset>0</addressOffset></register>")),
              S("PORTA@0/32 PORTB@8/32"));
    CHECK_STR(registers(a, one(a, "<register><dim>2</dim><dimIndex>4-5</dimIndex><size>16</size>"
                                  "<name>CH</name><addressOffset>0</addressOffset></register>")),
              S("CH4@0/16 CH5@2/16"));
    // A cluster's registers carry its name and start where it does; so does each of an array
    // of clusters.
    CHECK_STR(registers(a, one(a, "<cluster><name>TIMER</name><addressOffset>0x100</addressOffset>"
                                  "<register><name>LOAD</name><addressOffset>0</addressOffset>"
                                  "</register><register><name>VALUE</name>"
                                  "<addressOffset>4</addressOffset></register></cluster>")),
              S("TIMER_LOAD@100/32 TIMER_VALUE@104/32"));
    CHECK_STR(registers(a, one(a, "<cluster><dim>2</dim><dimIncrement>0x20</dimIncrement>"
                                  "<name>CH%s</name><addressOffset>0x40</addressOffset>"
                                  "<register><name>CSR</name><addressOffset>0</addressOffset>"
                                  "</register><cluster><name>IN</name>"
                                  "<addressOffset>8</addressOffset><register><name>X</name>"
                                  "<addressOffset>4</addressOffset></register></cluster>"
                                  "</cluster>")),
              S("CH0_CSR@40/32 CH0_IN_X@4c/32 CH1_CSR@60/32 CH1_IN_X@6c/32"));
    // An array of fields.
    const SvdPeripheral *p =
        one(a, "<register><name>R</name><addressOffset>0</addressOffset><fields><field>"
               "<dim>3</dim><dimIncrement>2</dimIncrement><name>MODE%s</name>"
               "<bitOffset>4</bitOffset><bitWidth>2</bitWidth></field></fields></register>");
    CHECK(p && p->register_count == 1);
    if (p && p->register_count == 1)
        CHECK_STR(fields(a, &p->registers[0]), S("MODE2[9:8] MODE1[7:6] MODE0[5:4]"));
    arena_free(a);
}

TEST(svd_leaves_out_what_makes_no_sense) {
    Arena *a = arena_new(0);
    // Registers without a name or a place; fields without a place, or beyond their register.
    const SvdPeripheral *p =
        one(a, "<register><addressOffset>0</addressOffset></register>"
               "<register><name>NOWHERE</name></register>"
               "<register><name>BAD</name><addressOffset>zero</addressOffset></register>"
               "<register><name>R</name><addressOffset>#100</addressOffset><size>16</size><fields>"
               "<field><name>OK</name><bitRange>[15:8]</bitRange></field>"
               "<field><name>HIGH</name><bitRange>[16:16]</bitRange></field>"
               "<field><name>BACKWARDS</name><bitRange>[2:5]</bitRange></field>"
               "<field><name>PLACELESS</name></field>"
               "<field><bitOffset>0</bitOffset><bitWidth>1</bitWidth></field>"
               "<field><name>WIDE</name><bitOffset>60</bitOffset><bitWidth>9</bitWidth></field>"
               "<field><name>NONE</name><bitOffset>0</bitOffset><bitWidth>0</bitWidth></field>"
               "</fields></register>");
    CHECK_STR(registers(a, p), S("R@4/16"));
    if (p && p->register_count == 1) CHECK_STR(fields(a, &p->registers[0]), S("OK[15:8]"));
    // A size that is not one, and an access nobody knows: the defaults stay.
    p = one(a, "<register><name>R</name><addressOffset>0</addressOffset><size>12</size>"
               "<access>sometimes</access><readAction>clear</readAction></register>");
    CHECK_STR(registers(a, p), S("R@0/32"));
    if (p && p->register_count == 1) {
        CHECK_EQ(p->registers[0].access, SVD_READ_WRITE);
        CHECK(p->registers[0].read_action);
    }
    // Names are one line of valid text, and bounded.
    Str long_name = str_fmt(a,
                            "<register><name>%0200d\n\xff</name>"
                            "<addressOffset>0</addressOffset></register>",
                            7);
    p = one(a, str_cstr(a, long_name));
    CHECK(p && p->register_count == 1);
    if (p && p->register_count == 1) CHECK_EQ(p->registers[0].name.len, SVD_MAX_NAME);
    p = one(a, "<register><name>a\tb&#233;</name><addressOffset>0</addressOffset></register>");
    CHECK_STR(registers(a, p), S("a?b\xc3\xa9@0/32"));
    arena_free(a);
}

TEST(svd_bounds_arrays) {
    Arena *a = arena_new(0);
    // An array as large as the file says would be gigabytes: it is cut at the bound.
    const SvdPeripheral *p = one(a, "<register><dim>4000000000</dim><name>R%s</name>"
                                    "<addressOffset>0</addressOffset></register>");
    CHECK(p != NULL);
    if (p) CHECK_EQ(p->register_count, SVD_MAX_REGISTERS);
    // One whose addresses would wrap around stops there.
    p = one(a, "<register><dim>4</dim><dimIncrement>0x8000000000000000</dimIncrement>"
               "<name>R%s</name><addressOffset>8</addressOffset></register>");
    CHECK_STR(registers(a, p), S("R0@8/32 R1@8000000000000008/32"));
    p = one(a, "<register><name>R</name><addressOffset>0</addressOffset><fields><field>"
               "<dim>4000000000</dim><name>F%s</name><bitOffset>0</bitOffset><bitWidth>1</bitWidth>"
               "</field></fields></register>");
    CHECK(p && p->register_count == 1);
    if (p && p->register_count == 1) CHECK_EQ(p->registers[0].field_count, 32);
    arena_free(a);
}

TEST(svd_says_why_a_file_is_not_one) {
    Arena *a = arena_new(0);
    Svd svd;
    Str error = S("");
    CHECK(!svd_parse(S("not xml at all"), a, &svd, &error));
    CHECK_STR(error, S("it is not well-formed XML: there is text outside the document's element"));
    CHECK(!svd_parse(S(""), a, &svd, &error));
    CHECK_STR(error, S("it has no <device> element: it is not an SVD file"));
    CHECK(!svd_parse(S("<html><body/></html>"), a, &svd, &error));
    CHECK_STR(error, S("it has no <device> element: it is not an SVD file"));
    CHECK(!svd_parse(S("<device><name>X</name><peripherals/></device>"), a, &svd, &error));
    CHECK_STR(error, S("it describes no peripherals"));
    CHECK(!svd_parse(S("<device><peripherals><peripheral><name>P</name>"), a, &svd, &error));
    CHECK(str_starts_with(error, S("it ")));
    CHECK(!svd_parse(S("<device><peripherals></device>"), a, &svd, &error));
    CHECK(str_starts_with(error, S("it is not well-formed XML: ")));
    CHECK_EQ(svd.peripheral_count, 0);
    // A peripheral without a name or an address is left out; one of them is enough.
    CHECK(
        svd_parse(S("<device><peripherals><peripheral><name>A</name></peripheral>"
                    "<peripheral><baseAddress>4</baseAddress></peripheral>"
                    "<peripheral derivedFrom=\"NOBODY\"><name>B</name><baseAddress>8</baseAddress>"
                    "</peripheral></peripherals></device>"),
                  a, &svd, NULL));
    CHECK_EQ(svd.peripheral_count, 1);
    CHECK_STR(svd.peripherals[0].name, S("B"));
    CHECK_EQ(svd.peripherals[0].register_count, 0);
    arena_free(a);
}

// --- what mutation testing found unpinned in the XML reader ---------------------------------

// The events of a document held in a block of exactly its size, so that a read past its end
// is one the sanitizer sees.
static Str events_exact(Arena *a, const char *src) {
    usize n = strlen(src);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, src, n);
    Xml x;
    xml_init(&x, (Str){copy, n});
    Str out = S("");
    for (int guard = 0; guard < 1000; guard++) {
        XmlEvent ev = xml_next(&x);
        if (ev == XML_END) break;
        if (ev == XML_ERROR) {
            out = str_fmt(a, "%.*s !%s", STR_ARG(out), x.error);
            break;
        }
        if (ev == XML_OPEN) out = str_fmt(a, "%.*s <%.*s", STR_ARG(out), STR_ARG(x.name));
        if (ev == XML_CLOSE) out = str_fmt(a, "%.*s >%.*s", STR_ARG(out), STR_ARG(x.name));
        if (ev == XML_TEXT) out = str_fmt(a, "%.*s '%.*s'", STR_ARG(out), STR_ARG(x.text));
    }
    free(copy);
    return out;
}

static Str decode_exact(Arena *a, const char *raw) {
    usize n = strlen(raw);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, raw, n);
    Str out = xml_decode(a, (Str){copy, n});
    free(copy);
    return out;
}

TEST(xml_byte_order_mark_is_three_bytes_exactly) {
    Arena *a = arena_new(0);
    CHECK_STR(events_exact(a, "\xef\xbb\xbf"), S(""));
    CHECK_STR(events_exact(a, "\xef\xbb\xbf<a/>"), S(" <a >a"));
    // Two of its bytes and another are text, and text has no place there.
    CHECK_STR(events_exact(a, "\xef\xbbx<a/>"),
              S(" !there is text outside the document's element"));
    arena_free(a);
}

TEST(xml_names_and_blanks_are_what_xml_says) {
    Arena *a = arena_new(0);
    CHECK_STR(events_exact(a, "<a1_b-c.d:e\xc3\xa8>t</a1_b-c.d:e\xc3\xa8\t\r\n >"),
              S(" <a1_b-c.d:e\xc3\xa8 't' >a1_b-c.d:e\xc3\xa8"));
    CHECK_STR(events_exact(a, "<Zz09>t</Zz09>"), S(" <Zz09 't' >Zz09"));
    // A name ends at what is not part of one.
    CHECK_STR(events_exact(a, "<a+b>"), S(" <a !the document ends inside an element"));
    Xml x;
    Str v;
    xml_init(&x, S("<r a\t=\n'1' b\r=\r\"2\"/>"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(xml_attr(&x, a, "a", &v));
    CHECK_STR(v, S("1"));
    CHECK(xml_attr(&x, a, "b", &v));
    CHECK_STR(v, S("2"));
    arena_free(a);
}

TEST(xml_says_what_was_left_open_at_the_very_end) {
    Arena *a = arena_new(0);
    CHECK_STR(events_exact(a, "<a><!--"), S(" <a !a comment is not closed"));
    CHECK_STR(events_exact(a, "<a><![CDATA["), S(" <a !a CDATA section is not closed"));
    CHECK_STR(events_exact(a, "<a><?"), S(" <a !a processing instruction is not closed"));
    CHECK_STR(events_exact(a, "<a><!"), S(" <a !a declaration is not closed"));
    CHECK_STR(events_exact(a, "<a></"), S(" <a !a tag is not closed"));
    CHECK_STR(events_exact(a, "<a></a"), S(" <a !a tag is not closed"));
    CHECK_STR(events_exact(a, "<a"), S(" !a tag is not closed"));
    CHECK_STR(events_exact(a, "<a x='"), S(" !a tag is not closed"));
    CHECK_STR(events_exact(a, "<"), S(" !a tag has no name"));
    arena_free(a);
}

TEST(xml_attributes_are_what_follows_the_name) {
    Arena *a = arena_new(0);
    Xml x;
    xml_init(&x, S("<r><a x='1'>t</a><b y=\"2\"/><c/><d></d></r>"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_STR(x.attrs, S(""));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_STR(x.attrs, S(" x='1'"));
    CHECK_EQ(xml_next(&x), XML_TEXT);
    CHECK_EQ(xml_next(&x), XML_CLOSE);
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_STR(x.attrs, S(" y=\"2\"")); // without the slash that closes it
    CHECK_EQ(xml_next(&x), XML_CLOSE);
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_STR(x.attrs, S(""));
    arena_free(a);
}

TEST(xml_leaf_takes_cdata_as_written_and_needs_an_element) {
    Arena *a = arena_new(0);
    Xml x;
    Str v = S("before");
    xml_init(&x, S("<r><a><![CDATA[&lt; 1 ]]></a></r>"));
    // Nothing is open yet: there is no element to skip or to read.
    CHECK(!xml_skip(&x));
    CHECK(!xml_leaf(&x, a, &v));
    CHECK_STR(v, S(""));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK(xml_leaf(&x, a, &v));
    CHECK_STR(v, S("&lt; 1 "));
    arena_free(a);
}

TEST(xml_decodes_numbers_to_their_ends) {
    Arena *a = arena_new(0);
    CHECK_STR(decode_exact(a, "&#9;&#x9;&#X42;&#xf;&#xF;&#xa;&#xA;&#48;&#57;"),
              S("\t\tB\x0f\x0f\n\n09"));
    CHECK_STR(decode_exact(a, "&#x10FFFF;&#xD7FF;&#xE000;&#xDFFF;"),
              S("\xf4\x8f\xbf\xbf\xed\x9f\xbf\xee\x80\x80\xef\xbf\xbd"));
    // What is not a digit of its base ends the number, and so the entity.
    CHECK_STR(decode_exact(a, "&#1g;&#xg;&#:;&#x:;&#/;&#x`;&#x@;&#xG;"),
              S("&#1g;&#xg;&#:;&#x:;&#/;&#x`;&#x@;&#xG;"));
    // Cut short at every length.
    CHECK_STR(decode_exact(a, "&"), S("&"));
    CHECK_STR(decode_exact(a, "&#"), S("&#"));
    CHECK_STR(decode_exact(a, "&#x"), S("&#x"));
    CHECK_STR(decode_exact(a, "&#1"), S("&#1"));
    CHECK_STR(decode_exact(a, "&l"), S("&l"));
    CHECK_STR(decode_exact(a, "a&amp"), S("a&amp"));
    arena_free(a);
}

// --- what mutation testing found unpinned in the SVD reader ---------------------------------

// A register R of P, placed by this text of <addressOffset>; "" when the text is no number.
static Str placed(Arena *a, const char *offset) {
    return registers(a, one(a, str_cstr(a, str_fmt(a,
                                                   "<register><name>R</name><addressOffset>%s"
                                                   "</addressOffset></register>",
                                                   offset))));
}

TEST(svd_numbers_are_decimal_hexadecimal_or_binary) {
    Arena *a = arena_new(0);
    CHECK_STR(placed(a, "24"), S("R@18/32"));
    CHECK_STR(placed(a, "0x1F"), S("R@1f/32"));
    CHECK_STR(placed(a, "0Xa0"), S("R@a0/32"));
    CHECK_STR(placed(a, "0b1000"), S("R@8/32"));
    CHECK_STR(placed(a, "0B11"), S("R@3/32"));
    CHECK_STR(placed(a, "0b1"), S("R@1/32"));
    CHECK_STR(placed(a, "#1010"), S("R@a/32"));
    CHECK_STR(placed(a, "#1"), S("R@1/32"));
    // In binary an x is a bit that does not matter: a 0.
    CHECK_STR(placed(a, "#1x1X"), S("R@a/32"));
    CHECK_STR(placed(a, "0b1x"), S("R@2/32"));
    CHECK_STR(placed(a, "0xFFFFFFFFFFFFFFFF"), S("R@ffffffffffffffff/32"));
    CHECK_STR(placed(a, "18446744073709551615"), S("R@ffffffffffffffff/32"));
    // What is not a number of its base places nothing.
    CHECK_STR(placed(a, "1x1"), S(""));
    CHECK_STR(placed(a, "#1z"), S(""));
    CHECK_STR(placed(a, "#12"), S(""));
    CHECK_STR(placed(a, "0b2"), S(""));
    CHECK_STR(placed(a, "1a"), S(""));
    CHECK_STR(placed(a, "0xg"), S(""));
    CHECK_STR(placed(a, "0x"), S(""));
    CHECK_STR(placed(a, "0b"), S(""));
    CHECK_STR(placed(a, "#"), S(""));
    CHECK_STR(placed(a, "0x1FFFFFFFFFFFFFFFF"), S(""));
    CHECK_STR(placed(a, "18446744073709551616"), S(""));
    CHECK_STR(placed(a, "99999999999999999999"), S(""));
    arena_free(a);
}

TEST(svd_numbers_inside_other_text_may_have_blanks_around) {
    Arena *a = arena_new(0);
    const SvdPeripheral *p =
        one(a, "<register><name>R</name><addressOffset>0</addressOffset><fields>"
               "<field><name>A</name><bitRange>[ 7 : 4 ]</bitRange></field></fields></register>"
               "<register><dim>2</dim><dimIndex> 4 - 5 </dimIndex><name>CH%s</name>"
               "<addressOffset>8</addressOffset></register>");
    CHECK_STR(registers(a, p), S("R@0/32 CH4@8/32 CH5@c/32"));
    if (p && p->register_count == 3) CHECK_STR(fields(a, &p->registers[0]), S("A[7:4]"));
    arena_free(a);
}

TEST(svd_a_field_says_where_it_is_in_one_of_three_ways) {
    Arena *a = arena_new(0);
    const SvdPeripheral *p =
        one(a, "<register><name>R</name><addressOffset>0</addressOffset><size>64</size><fields>"
               "<field><name>OFFSET</name><bitOffset>1</bitOffset><bitWidth>2</bitWidth></field>"
               "<field><name>LSB</name><lsb>8</lsb><msb>11</msb></field>"
               "<field><name>RANGE</name><bitRange>[19:16]</bitRange></field>"
               "<field><name>TOP</name><lsb>63</lsb><msb>63</msb></field>"
               "<field><name>ALL</name><bitOffset>0</bitOffset><bitWidth>64</bitWidth></field>"
               // Half of a place is none.
               "<field><name>ONLY_WIDTH</name><bitWidth>2</bitWidth></field>"
               "<field><name>ONLY_OFFSET</name><bitOffset>2</bitOffset></field>"
               "<field><name>ONLY_LSB</name><lsb>2</lsb></field>"
               "<field><name>ONLY_MSB</name><msb>2</msb></field>"
               "<field><name>PAST</name><lsb>64</lsb><msb>64</msb></field>"
               "<field><name>OVER</name><bitOffset>1</bitOffset><bitWidth>64</bitWidth></field>"
               "</fields></register>");
    CHECK(p && p->register_count == 1);
    if (p && p->register_count == 1)
        CHECK_STR(fields(a, &p->registers[0]),
                  S("TOP[63:63] RANGE[19:16] LSB[11:8] OFFSET[2:1] ALL[63:0]"));
    arena_free(a);
}

TEST(svd_sizes_and_access_come_down_from_above) {
    Arena *a = arena_new(0);
    Svd svd;
    CHECK(svd_parse(S("<device><size>16</size><access>read-only</access><peripherals>"
                      "<peripheral><name>P</name><baseAddress>0</baseAddress><registers>"
                      "<register><name>A</name><addressOffset>0</addressOffset></register>"
                      "<register><name>B</name><addressOffset>2</addressOffset><size>32</size>"
                      "<access>write-only</access></register>"
                      "<register><name>C</name><addressOffset>8</addressOffset><size>8</size>"
                      "<access>writeOnce</access></register>"
                      "<register><name>D</name><addressOffset>9</addressOffset><size>64</size>"
                      "<access>read-writeOnce</access></register>"
                      "<register><dim>2</dim><name>E%s</name><addressOffset>32</addressOffset>"
                      "</register></registers></peripheral>"
                      "<peripheral><name>Q</name><baseAddress>0x100</baseAddress><size>8</size>"
                      "<access>read-write</access><registers>"
                      "<register><name>A</name><addressOffset>0</addressOffset></register>"
                      "</registers></peripheral></peripherals></device>"),
                    a, &svd, NULL));
    const SvdPeripheral *p = peripheral(&svd, "P"), *q = peripheral(&svd, "Q");
    // An array without a step has its elements one after another, each of its size.
    CHECK_STR(registers(a, p), S("A@0/16 B@2/32 C@8/8 D@9/64 E0@20/16 E1@22/16"));
    if (p && p->register_count == 6) {
        CHECK_EQ(p->registers[0].access, SVD_READ_ONLY);
        CHECK_EQ(p->registers[1].access, SVD_WRITE_ONLY);
        CHECK_EQ(p->registers[2].access, SVD_WRITE_ONLY);
        CHECK_EQ(p->registers[3].access, SVD_READ_WRITE);
        CHECK(!p->registers[0].read_action);
    }
    CHECK_STR(registers(a, q), S("A@0/8"));
    if (q && q->register_count == 1) CHECK_EQ(q->registers[0].access, SVD_READ_WRITE);
    arena_free(a);
}

TEST(svd_orders_registers_and_peripherals) {
    Arena *a = arena_new(0);
    // At one address, by name; a name that begins another comes first, whichever was written
    // first.
    CHECK_STR(placed(a, "4</addressOffset></register><register><name>AB</name><addressOffset>4"
                        "</addressOffset></register><register><name>A</name><addressOffset>4"
                        "</addressOffset></register><register><name>Z</name><addressOffset>0"),
              S("Z@0/32 A@4/32 AB@4/32 R@4/32"));
    CHECK_STR(placed(a, "4</addressOffset></register><register><name>A</name><addressOffset>4"
                        "</addressOffset></register><register><name>AB</name><addressOffset>4"),
              S("A@4/32 AB@4/32 R@4/32"));
    Svd svd;
    const char *per = "<peripheral><name>%s</name><baseAddress>%d</baseAddress></peripheral>";
    Str xml = S("<device><peripherals>");
    const char *names[] = {"UART0", "UART", "ADC", "UART", "UART1"};
    int bases[] = {5, 9, 7, 3, 1};
    for (int i = 0; i < 5; i++)
        xml = str_fmt(a, "%.*s%s", STR_ARG(xml), str_cstr(a, str_fmt(a, per, names[i], bases[i])));
    xml = str_fmt(a, "%.*s</peripherals></device>", STR_ARG(xml));
    CHECK(svd_parse(xml, a, &svd, NULL));
    CHECK_EQ(svd.peripheral_count, 5);
    if (svd.peripheral_count == 5) {
        const char *want[] = {"ADC", "UART", "UART", "UART0", "UART1"};
        u64 at[] = {7, 3, 9, 5, 1};
        for (int i = 0; i < 5; i++) {
            CHECK_STR(svd.peripherals[i].name, str_from_cstr(want[i]));
            CHECK_EQ(svd.peripherals[i].base, at[i]);
        }
    }
    arena_free(a);
}

TEST(svd_derived_peripheral_is_found_by_its_trimmed_name) {
    Arena *a = arena_new(0);
    Svd svd;
    CHECK(svd_parse(S("<device><peripherals><peripheral><name>UART0</name>"
                      "<baseAddress>0</baseAddress><registers><register><name>DR</name>"
                      "<addressOffset>0</addressOffset></register></registers></peripheral>"
                      "<peripheral derivedFrom=' UART0 '><name>UART1</name>"
                      "<baseAddress>0x100</baseAddress></peripheral></peripherals></device>"),
                    a, &svd, NULL));
    CHECK_STR(registers(a, peripheral(&svd, "UART1")), S("DR@0/32"));
    arena_free(a);
}

TEST(svd_clusters_nest_so_deep_and_no_deeper) {
    Arena *a = arena_new(0);
    // Five clusters one in another are read; what a sixth holds is left out.
    Str deep = S("<register><name>R</name><addressOffset>0</addressOffset></register>");
    for (int i = 6; i >= 1; i--)
        deep = str_fmt(a,
                       "<cluster><name>C%d</name><addressOffset>0</addressOffset>"
                       "<register><name>R%d</name><addressOffset>%d</addressOffset></register>"
                       "%.*s</cluster>",
                       i, i, i * 4, STR_ARG(deep));
    CHECK_STR(registers(a, one(a, str_cstr(a, deep))),
              S("C1_R1@4/32 C1_C2_R2@8/32 C1_C2_C3_R3@c/32 C1_C2_C3_C4_R4@10/32 "
                "C1_C2_C3_C4_C5_R5@14/32"));
    arena_free(a);
}

TEST(svd_counts_the_registers_of_the_whole_file) {
    Arena *a = arena_new(0);
    // Sixty peripherals of 4096 registers each, half of them inside a cluster, are more than a
    // file may hold: the count stops at the bound, and a cluster's are counted once.
    Str xml = S("<device><peripherals>");
    for (int i = 0; i < 60; i++)
        xml = str_fmt(a,
                      "%.*s<peripheral><name>P%02d</name><baseAddress>%d</baseAddress><registers>"
                      "<register><dim>2048</dim><name>R%%s</name><addressOffset>0</addressOffset>"
                      "</register><cluster><name>C</name><addressOffset>0x10000</addressOffset>"
                      "<register><dim>2048</dim><name>R%%s</name><addressOffset>0</addressOffset>"
                      "</register></cluster></registers></peripheral>",
                      STR_ARG(xml), i, i);
    xml = str_fmt(a, "%.*s</peripherals></device>", STR_ARG(xml));
    Svd svd;
    CHECK(svd_parse(xml, a, &svd, NULL));
    u64 total = 0;
    for (u32 i = 0; i < svd.peripheral_count; i++) total += svd.peripherals[i].register_count;
    CHECK_EQ(total, SVD_MAX_ALL_REGISTERS);
    CHECK_EQ(svd.peripherals[0].register_count, 4096);
    arena_free(a);
}

TEST(svd_cut_anywhere_ends_and_is_refused) {
    Arena *a = arena_new(0);
    usize whole = strlen(k_chip);
    Svd svd;
    Str error;
    // The closing tag of the device is the last thing but a line end: without it, no file.
    usize last = whole;
    while (last > 0 && k_chip[last - 1] != '<') last--;
    for (usize n = 0; n + 1 < last; n++) {
        error = S("");
        if (svd_parse((Str){k_chip, n}, a, &svd, &error)) {
            test_fail(__FILE__, __LINE__, "cut at %u it is still taken", (u32)n);
            break;
        }
        CHECK(error.len > 0);
    }
    CHECK(svd_parse((Str){k_chip, whole}, a, &svd, &error));
    arena_free(a);
}

TEST(svd_field_value_takes_its_bits) {
    SvdField low = {.lsb = 0, .width = 63}, all = {.lsb = 0, .width = 64};
    SvdField top = {.lsb = 63, .width = 1}, mid = {.lsb = 4, .width = 8};
    CHECK(svd_field_value(&low, UINT64_MAX) == UINT64_MAX >> 1);
    CHECK(svd_field_value(&all, UINT64_MAX) == UINT64_MAX);
    CHECK(svd_field_value(&top, 1ull << 63) == 1);
    CHECK(svd_field_value(&mid, 0xabcd) == 0xbc);
}

TEST(xml_keeps_blank_text_when_asked) {
    Xml x;
    xml_init(&x, S(" <a><b> </b>\n<c/></a> \n"));
    x.keep_space = true;
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_EQ(xml_next(&x), XML_TEXT);
    CHECK_STR(x.text, S(" "));
    CHECK_EQ(xml_next(&x), XML_CLOSE);
    CHECK_EQ(xml_next(&x), XML_TEXT);
    CHECK_STR(x.text, S("\n"));
    CHECK_EQ(xml_next(&x), XML_OPEN);
    CHECK_EQ(xml_next(&x), XML_CLOSE);
    CHECK_EQ(xml_next(&x), XML_CLOSE);
    // Outside the document's element, white space is still nothing.
    CHECK_EQ(xml_next(&x), XML_END);
}
