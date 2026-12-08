// The two parsers behind the previews, on arbitrary bytes: they end, stay in
// bounds, and Markdown text stays valid UTF-8.
#include "base/arena.h"
#include "base/png.h"
#include "base/utf8.h"
#include "text/markdown.h"

#include <stdlib.h>

static void check_spans(MdSpans s) {
    for (u32 i = 0; i < s.count; i++) {
        ASSERT(utf8_valid(s.items[i].text) && utf8_valid(s.items[i].href));
        ASSERT(str_find_char(s.items[i].text, '\n') == STR_NPOS || s.items[i].image);
    }
}

static void check_markdown(Str text) {
    Arena *a = arena_new(0);
    text = utf8_sanitize(a, text);
    u32 rows = 1;
    for (usize i = 0; i < text.len; i++) rows += text.ptr[i] == '\n';
    MdBlocks blocks = {0};
    markdown_parse(a, text, &blocks);
    for (usize i = 0; i < blocks.len; i++) {
        const MdBlock *b = &blocks.items[i];
        ASSERT(b->row < rows && utf8_valid(b->code) && utf8_valid(b->marker));
        check_spans(b->text);
        for (u32 k = 0; k < b->rows * b->columns; k++) check_spans(b->cells[k]);
        if (b->kind == MD_HEADING) ASSERT(utf8_valid(markdown_slug(a, b->text)));
    }
    array_free(&blocks);
    arena_free(a);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str s = {(const char *)data, size};
    check_markdown(s);
    // Random bytes rarely look like Markdown: also build some from its parts.
    static const char *parts[] = {
        "# ",   "- ",  "1. ", "> ",   "\n",         "\n\n",     "    ",        "```",
        "`",    "*",   "**",  "_",    "~~",         "[a]",      "(b)",         "![",
        "]",    "|",   "---", "x ",   "é",          "[ ] ",     "\t",          "<br>",
        "<!--", "-->", "\\",  "&lt;", "http://a.b", "[a]: c\n", "| - | - |\n", "word"};
    char text[2048];
    usize n = 0;
    for (usize i = 0; i < size && n < sizeof text - 16; i++) {
        const char *p = parts[data[i] % ARRAY_LEN(parts)];
        memcpy(text + n, p, strlen(p));
        n += strlen(p);
    }
    check_markdown((Str){text, n});
    // A small image around the input: the header comes from its first bytes.
    if (size > 8) {
        u8 *png = calloc(1, size + 80);
        static const u8 types[] = {0, 2, 3, 4, 6}, depths[] = {1, 2, 4, 8, 16};
        usize at = 8;
        memcpy(png, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16);
        png[19] = (u8)(data[0] % 20 + 1), png[23] = (u8)(data[1] % 20 + 1);
        png[24] = depths[data[2] % 5], png[25] = types[data[3] % 5], png[28] = data[4] & 1;
        at = 33;
        memcpy(png + at, "\0\0\0\6PLTEabcdef\0\0\0\0", 18);
        at += 18;
        png[at + 2] = (u8)(size >> 8), png[at + 3] = (u8)size;
        memcpy(png + at + 4, "IDAT", 4);
        memcpy(png + at + 8, data, size);
        int w, h;
        free(png_decode((Str){(char *)png, at + 12 + size}, &w, &h));
        free(png_decode(s, &w, &h));
        free(png);
    }
    return 0;
}
