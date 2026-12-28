// The two parsers behind the previews, on arbitrary bytes: they end, stay in
// bounds, and Markdown text stays valid UTF-8.
#include "base/arena.h"
#include "base/png.h"
#include "base/utf8.h"
#include "text/md_math.h"
#include "text/mermaid.h"
#include "text/markdown.h"
#include "text/markdown_cells.h"

#include <math.h>
#include <stdlib.h>

static void check_spans(MdSpans s) {
    for (u32 i = 0; i < s.count; i++) {
        ASSERT(utf8_valid(s.items[i].text) && utf8_valid(s.items[i].href));
        ASSERT(str_find_char(s.items[i].text, '\n') == STR_NPOS || s.items[i].image);
    }
}

// A diagram drawn: every item inside the picture, at numbers that are numbers, its texts valid.
static void check_scene(Arena *a, Str source) {
    MermaidScene s;
    Str acc_title, acc_descr;
    mermaid_accessibility(a, source, &acc_title, &acc_descr);
    if (!mermaid_draw(a, source, (MermaidMetrics){8, 16, 24}, &s)) return;
    ASSERT(s.kind && s.item_count > 0 && s.item_count <= MERMAID_MAX_ITEMS);
    ASSERT(isfinite(s.width) && isfinite(s.height) && s.width >= 0 && s.height >= 0);
    for (u32 i = 0; i < s.item_count; i++) {
        const MermaidItem *it = &s.items[i];
        ASSERT(isfinite(it->x) && isfinite(it->y) && isfinite(it->w) && isfinite(it->h));
        ASSERT(it->first + it->count <= s.point_count);
        if (it->kind == MERMAID_ITEM_TEXT) ASSERT(utf8_valid(it->text) && it->text.len);
        if (it->kind == MERMAID_ITEM_RECT)
            ASSERT(it->x >= -1 && it->y >= -1 && it->x + it->w <= s.width + 1 &&
                   it->y + it->h <= s.height + 1);
        for (u32 k = 0; k < it->count; k++) {
            MermaidPoint p = s.points[it->first + k];
            ASSERT(isfinite(p.x) && isfinite(p.y));
            ASSERT(p.x >= -it->stroke_w - 1 && p.y >= -it->stroke_w - 1);
            ASSERT(p.x <= s.width + it->stroke_w + 1 && p.y <= s.height + it->stroke_w + 1);
        }
    }
}

// The first word of every kind of diagram, so that random bytes reach each reader.
static const char *const k_kinds[] = {
    "graph TD",
    "flowchart LR",
    "sequenceDiagram",
    "classDiagram",
    "stateDiagram-v2",
    "erDiagram",
    "requirementDiagram",
    "C4Context",
    "C4Deployment",
    "pie showData",
    "gantt",
    "xychart-beta",
    "quadrantChart",
    "sankey-beta",
    "radar-beta",
    "treemap-beta",
    "packet-beta",
    "journey",
    "timeline",
    "gitGraph",
    "mindmap",
    "kanban",
    "block-beta",
    "architecture-beta",
};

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
    // A formula as text, and a flowchart read and laid out: text that is valid, a picture
    // that holds its nodes and whose links join nodes that exist.
    ASSERT(utf8_valid(md_math_text(a, text)));
    MermaidGraph graph;
    if (mermaid_parse(a, text, &graph)) {
        ASSERT(graph.node_count > 0 && graph.node_count <= MERMAID_MAX_NODES);
        ASSERT(graph.edge_count <= MERMAID_MAX_EDGES);
        mermaid_layout(&graph, 8, 16, 24);
        for (u32 i = 0; i < graph.node_count; i++) {
            const MermaidNode *n = &graph.nodes[i];
            ASSERT(utf8_valid(n->label) && n->label.len <= MERMAID_MAX_LABEL);
            ASSERT(n->x >= 0 && n->y >= 0 && n->w > 0 && n->h > 0);
            ASSERT(n->x + n->w <= graph.width + 1 && n->y + n->h <= graph.height + 1);
        }
        for (u32 i = 0; i < graph.edge_count; i++) {
            ASSERT(graph.edges[i].from < graph.node_count && graph.edges[i].to < graph.node_count);
            ASSERT(utf8_valid(graph.edges[i].label));
        }
    }
    check_scene(a, text);
    const char *kind = k_kinds[(text.len ? (u8)text.ptr[0] : 0) % ARRAY_LEN(k_kinds)];
    check_scene(a, str_fmt(a, "%s\n%.*s", kind, STR_ARG(text)));
    // The same on a grid: rows that fit it, with their runs inside them.
    u32 cols = 8 + (u32)(text.len * 7 % 90);
    MdCells cells = {0};
    markdown_cells(a, text, cols, &cells);
    for (usize i = 0; i < cells.rows.len; i++) {
        const MdCellRow *r = &cells.rows.items[i];
        ASSERT(utf8_valid(r->text) && str_find_char(r->text, '\n') == STR_NPOS);
        ASSERT(markdown_cells_width(r->text) <= cols && r->pad <= r->text.len);
        u32 at = 0;
        for (u32 k = 0; k < r->run_count; k++) {
            ASSERT(r->runs[k].from >= at && r->runs[k].to > r->runs[k].from);
            at = r->runs[k].to;
        }
        ASSERT(at <= r->text.len);
        if (r->kind != MDC_CODE) continue;
        Str code = cells.codes.items[r->code].text;
        ASSERT(r->code < cells.codes.len && r->code_at + (r->text.len - r->pad) <= code.len);
    }
    ASSERT(utf8_valid(markdown_cells_text(a, &cells)));
    markdown_cells_free(&cells);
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
