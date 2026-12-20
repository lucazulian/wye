#include "test.h"

#include "base/png.h"
#include "base/utf8.h"
#include "base/svg.h"
#include "platform/os.h"
#include "text/markdown.h"
#include "text/markdown_cells.h"
#include "text/md_math.h"
#include "text/mermaid.h"

#include <stdlib.h>

static Str plain(Arena *a, MdSpans s) {
    Str out = S("");
    for (u32 i = 0; i < s.count; i++)
        out = str_concat(a, out, s.items[i].line_break ? S("/") : s.items[i].text);
    return out;
}

// One line per block, to compare whole documents at a glance.
static Str dump(Arena *a, const char *text) {
    MdBlocks b = {0};
    markdown_parse(a, str_from_cstr(text), &b);
    Str out = S("");
    for (usize i = 0; i < b.len; i++) {
        const MdBlock *k = &b.items[i];
        static const char names[] = "phcrtm";
        out = str_fmt(a, "%.*s%c%u q%u i%u%s%s%.*s%s %.*s%.*s\n", STR_ARG(out), names[k->kind],
                      k->level, k->quote, k->indent, k->tight ? "t" : "", k->marker.len ? " " : "",
                      STR_ARG(k->marker),
                      k->task < 0 ? ""
                      : k->task   ? "[x]"
                                  : "[ ]",
                      STR_ARG(plain(a, k->text)), STR_ARG(k->code));
    }
    array_free(&b);
    return out;
}

TEST(markdown_blocks) {
    Arena *a = arena_new(0);
    CHECK_STR(dump(a, "# One #\n\nTwo\n===\ntext\nmore  \nline\n\n---\n"),
              S("h1 q0 i0 One\nh1 q0 i0 Two\np0 q0 i0 text more/line\nr0 q0 i0 \n"));
    CHECK_STR(dump(a, "- a\n- b\n  - c\n\n    d\n1. e\n2) f\n"),
              S("p0 q0 i1 • a\np0 q0 i1 • b\np0 q0 i2 • c\np0 q0 i2 d\np0 q0 i1t 1. e\n"
                "p0 q0 i1t 2. f\n"));
    CHECK_STR(dump(a, "- [ ] todo\n- [x] done\n"), S("p0 q0 i1 •[ ] todo\np0 q0 i1t •[x] done\n"));
    CHECK_STR(dump(a, "> quote\nlazy\n> > deep\n\n```c\nint  x;\n\n# no\n```\n    code\n"),
              S("p0 q1 i0 quote lazy\np0 q2 i0 deep\nc0 q0 i0 int  x;\n\n# no\nc0 q0 i0 code\n"));
    CHECK_STR(dump(a, "---\ntitle: x\n---\nhi\n<!-- a\n\nb -->\n<p align=center>\nyes</p>\n"),
              S("p0 q0 i0 hi\np0 q0 i0  yes\n"));
    arena_free(a);
}

TEST(markdown_inline) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    markdown_parse(a,
                   S("a **bold *both*** `co*de` ~~no~~ snake_case_x 2 * 3 \\*lit\\* &amp;\n\n"
                     "[text *i*](u(r)l \"t\") [ref] ![alt](p.png) <https://x.y> https://z.w/a, "
                     "<img src=\"l.svg\" width=\"96\">\n\n[Ref]: there\n"),
                   &b);
    CHECK_EQ(b.len, 2);
    MdSpans s = b.items[0].text;
    CHECK_STR(plain(a, s), S("a bold both co*de no snake_case_x 2 * 3 *lit* &"));
    CHECK_EQ(s.items[1].flags, MD_BOLD);
    CHECK_EQ(s.items[2].flags, MD_BOLD | MD_ITALIC);
    CHECK_EQ(s.items[4].flags, MD_CODE);
    CHECK_EQ(s.items[6].flags, MD_STRIKE);
    s = b.items[1].text;
    CHECK_STR(s.items[0].href, S("u(r)l"));
    CHECK_EQ(s.items[1].flags, MD_ITALIC);
    CHECK_STR(s.items[3].href, S("there"));
    CHECK(s.items[5].image);
    CHECK_STR(s.items[5].src, S("p.png"));
    CHECK_STR(s.items[7].href, S("https://x.y"));
    CHECK_STR(s.items[9].href, S("https://z.w/a"));
    CHECK_STR(s.items[s.count - 1].src, S("l.svg"));
    CHECK_EQ(s.items[s.count - 1].width, 96);
    array_free(&b);
    arena_free(a);
}

TEST(markdown_tables_and_slugs) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    markdown_parse(a, S("| A | B |\n| :-: | --: |\n| `x|y` | z |\n| one |\n\n## Using it, now!\n"),
                   &b);
    CHECK_EQ(b.len, 2);
    CHECK_EQ(b.items[0].rows, 3);
    CHECK_EQ(b.items[0].columns, 2);
    CHECK_EQ(b.items[0].aligns[0], MD_CENTER);
    CHECK_EQ(b.items[0].aligns[1], MD_RIGHT);
    CHECK_STR(plain(a, b.items[0].cells[2]), S("x|y"));
    CHECK_EQ(b.items[0].cells[5].count, 0);
    CHECK_STR(markdown_slug(a, b.items[1].text), S("using-it-now"));
    array_free(&b);
    arena_free(a);
}

// The rows of a text on a grid, one per line; "+" and "_" before a row that
// goes on from the one before, after a space or with nothing between.
static Str cells(Arena *a, const char *text, u32 cols) {
    MdCells c = {0};
    markdown_cells(a, str_from_cstr(text), cols, &c);
    Str out = S("");
    for (usize i = 0; i < c.rows.len; i++) {
        const MdCellRow *r = &c.rows.items[i];
        CHECK(markdown_cells_width(r->text) <= cols);
        out = str_fmt(a, "%.*s%s%.*s\n", STR_ARG(out),
                      r->join == MDC_AFTER_SPACE ? "+"
                      : r->join == MDC_JOINED    ? "_"
                                                 : "",
                      STR_ARG(r->text));
    }
    markdown_cells_free(&c);
    return out;
}

TEST(markdown_cells_wraps_and_marks) {
    Arena *a = arena_new(0);
    CHECK_STR(cells(a, "# Title\n\nOne two three four five six.\n\n---\n", 12),
              S("Title\n\nOne two\n+three four\n+five six.\n\n────────────\n"));
    CHECK_STR(cells(a, "- one\n- two words here\n  1. deep\n  10. deeper still\n- [x] done\n", 12),
              S("• one\n• two words\n+  here\n  1. deep\n  10. deeper\n+      still\n☑ done\n"));
    CHECK_STR(cells(a, "> quoted text that wraps\n>\n> more\n\nout\n", 12),
              S("│ quoted\n+│ text that\n+│ wraps\n│ \n│ more\n\nout\n"));
    // A word longer than the grid is cut, wide characters counted as two cells.
    CHECK_STR(cells(a, "abcdefghijkl 日本語日本語", 8), S("abcdefgh\n_ijkl\n+日本語日\n_本語\n"));
    CHECK_STR(cells(a, "a  \nb<br>c ![shot](s.png)", 20), S("a\nb\nc [shot]\n"));
    arena_free(a);
}

TEST(markdown_cells_runs) {
    Arena *a = arena_new(0);
    MdCells c = {0};
    markdown_cells(a, S("## Head\n\nplain **bold and** `code` [link](https://x.y) ~~no~~\n"), 80,
                   &c);
    CHECK_EQ(c.rows.len, 3);
    const MdCellRow *r = &c.rows.items[0];
    CHECK_EQ(r->run_count, 1);
    CHECK_EQ(r->runs[0].flags, MD_BOLD | MDC_HEADING);
    r = &c.rows.items[2];
    CHECK_STR(r->text, S("plain bold and code link no"));
    CHECK_EQ(r->run_count, 4);
    CHECK_STR(str_sub(r->text, r->runs[0].from, r->runs[0].to), S("bold and"));
    CHECK_EQ(r->runs[0].flags, MD_BOLD);
    CHECK_EQ(r->runs[1].flags, MD_CODE);
    CHECK_STR(str_sub(r->text, r->runs[2].from, r->runs[2].to), S("link"));
    CHECK_EQ(r->runs[2].flags, MDC_LINK);
    CHECK_STR(r->runs[2].href, S("https://x.y"));
    CHECK_EQ(r->runs[3].flags, MD_STRIKE);
    markdown_cells_free(&c);
    // An image alone in its paragraph is a row of its own kind.
    markdown_cells(a, S("![a shot](build/s.png)\n\ntext ![inline](i.png)\n"), 80, &c);
    CHECK_EQ(c.rows.len, 3);
    CHECK_EQ(c.rows.items[0].kind, MDC_IMAGE);
    CHECK_STR(c.rows.items[0].src, S("build/s.png"));
    CHECK_STR(c.rows.items[0].text, S("[a shot]"));
    CHECK_EQ(c.rows.items[2].kind, MDC_TEXT);
    markdown_cells_free(&c);
    arena_free(a);
}

TEST(markdown_cells_code) {
    Arena *a = arena_new(0);
    MdCells c = {0};
    markdown_cells(a, S("- item\n\n  ```c\n  int x = 1234567;\n\n  y();\n  ```\n"), 12, &c);
    CHECK_EQ(c.codes.len, 1);
    CHECK_STR(c.codes.items[0].language, S("c"));
    CHECK_STR(markdown_cells_text(a, &c), S("• item\n\n  int x = 1234567;\n  \n  y();"));
    CHECK_EQ(c.rows.len, 6);
    const MdCellRow *r = &c.rows.items[3];
    CHECK_EQ(r->kind, MDC_CODE);
    CHECK_EQ(r->join, MDC_JOINED);
    CHECK_STR(r->text, S("  34567;"));
    CHECK_EQ(r->pad, 2);
    CHECK_STR(str_sub(c.codes.items[r->code].text, r->code_at, r->code_at + 6), S("34567;"));
    markdown_cells_free(&c);
    // Wrapped prose is whole again in a copy, its indentation said once.
    markdown_cells(a, S("1. one two three four five\n"), 12, &c);
    CHECK_EQ(c.rows.len, 3);
    CHECK_STR(markdown_cells_text(a, &c), S("1. one two three four five"));
    markdown_cells_free(&c);
    arena_free(a);
}

TEST(markdown_cells_tables) {
    Arena *a = arena_new(0);
    const char *table = "| Name | Count |\n| --- | --: |\n| alpha | 1 |\n| a longer one | 22 |\n";
    CHECK_STR(cells(a, table, 40), S("Name         │ Count\n"
                                     "─────────────┼──────\n"
                                     "alpha        │     1\n"
                                     "a longer one │    22\n"));
    // Too narrow: the widest column gives way, and its cells wrap.
    CHECK_STR(cells(a, table, 16), S("Name     │ Count\n"
                                     "─────────┼──────\n"
                                     "alpha    │     1\n"
                                     "a longer │    22\n"
                                     "one      │ \n"));
    // No room for the borders: a row is a list of its cells.
    CHECK_STR(cells(a, "| A | B | C |\n| - | - | - |\n| 1 | 2 | 3 |\n| 4 | 5 | 6 |\n", 8),
              S("A: 1\nB: 2\nC: 3\n\nA: 4\nB: 5\nC: 6\n"));
    arena_free(a);
}

TEST(png_decodes) {
    Arena *a = arena_new(0);
    Str data;
    int w = 0, h = 0;
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/tests/data/preview/picture.png", &data));
    u8 *px = png_decode(data, &w, &h);
    CHECK(px != NULL && w > 100 && h > 100);
    free(px);
    for (usize cut = 0; cut < MIN(data.len, 400); cut += 7) // cut short, it is refused
        CHECK(png_decode(str_sub(data, 0, cut), &w, &h) == NULL);
    // Every kind, written by tests/data/png/make.py: the same picture each time.
    static const char *names[] = {"gray1",  "gray8", "gray16", "rgb8",  "rgba8",
                                  "rgba8i", "pal2",  "graya8", "rgb16i"};
    for (usize i = 0; i < ARRAY_LEN(names); i++) {
        char *path = str_cstr(a, str_fmt(a, WYE_TEST_DATA_DIR "/png/%s.png", names[i]));
        px = os_read_file(a, path, &data) ? png_decode(data, &w, &h) : NULL;
        if (!px || w != 13 || h != 9) {
            test_fail(__FILE__, __LINE__, "%s does not decode", names[i]);
            free(px);
            continue;
        }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (px[(y * w + x) * 4] != ((x / 3 + y / 2) % 2 ? 255 : 0)) {
                    test_fail(__FILE__, __LINE__, "%s: wrong pixel at %d,%d", names[i], x, y);
                    y = h;
                    break;
                }
        free(px);
    }
    arena_free(a);
}

TEST(svg_icons) {
    u8 px[24 * 24];
    // A square with a square hole, the hole drawn the other way round.
    svg_render(S("<svg><path d=\"M2 2h20v20H2zM8 8v8h8V8z\"/></svg>"), 24, px);
    CHECK_EQ(px[4 * 24 + 4], 255);
    CHECK_EQ(px[12 * 24 + 12], 0);
    CHECK_EQ(px[0], 0);
    // A circle of two arcs, with the flags run together.
    svg_render(S("<svg><path d=\"M2 12a10 10 0 1120 0 10 10 0 01-20 0\"/></svg>"), 24, px);
    u32 area = 0;
    for (int i = 0; i < 24 * 24; i++) area += px[i];
    CHECK(area / 255 > 308 && area / 255 < 318); // pi * 10 * 10
    // A line two units wide.
    svg_render(
        S("<svg fill=\"none\" stroke=\"#000\" stroke-width=\"2\"><path d=\"M4 12H20\"/></svg>"), 24,
        px);
    CHECK_EQ(px[11 * 24 + 10], 255);
    CHECK_EQ(px[12 * 24 + 10], 255);
    CHECK_EQ(px[14 * 24 + 10], 0);
    svg_render(S("<path d=\"garbage 1 2 \"/><path d=\""), 24, px);
}

// --- footnotes, formulas, diagrams -----------------------------------------------------------

TEST(markdown_footnotes_are_numbered_and_shown_at_the_end) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    markdown_parse(a,
                   S("Water boils[^b] and freezes[^f]. Again[^b].\n\n"
                     "[^f]: At 0 degrees.\n    Under one atmosphere.\n"
                     "[^b]: At *100* degrees.\n[^unused]: Never marked.\n\nAfter.\n"),
                   &b);
    // The paragraph, "After.", a rule, then the two notes that were marked.
    CHECK_EQ(b.len, 5);
    CHECK_STR(plain(a, b.items[0].text), S("Water boils[1] and freezes[2]. Again[1]."));
    const MdSpan *mark = &b.items[0].text.items[1];
    CHECK_STR(mark->text, S("[1]"));
    CHECK(mark->flags & MD_FOOTNOTE);
    CHECK_STR(mark->href, S("#fn-1"));
    CHECK_STR(b.items[0].text.items[3].href, S("#fn-2"));
    CHECK_STR(plain(a, b.items[1].text), S("After."));
    CHECK_EQ(b.items[2].kind, MD_RULE);
    // In the order of their numbers, not of where they are written.
    CHECK_STR(b.items[3].marker, S("1."));
    CHECK_STR(b.items[3].anchor, S("fn-1"));
    CHECK_STR(plain(a, b.items[3].text), S("At 100 degrees."));
    CHECK(b.items[3].text.items[1].flags & MD_ITALIC);
    CHECK_STR(b.items[4].marker, S("2."));
    CHECK_STR(b.items[4].anchor, S("fn-2"));
    CHECK_STR(plain(a, b.items[4].text), S("At 0 degrees. Under one atmosphere."));
    CHECK_EQ(b.items[4].indent, 1);
    array_free(&b);
    arena_free(a);
}

TEST(markdown_footnote_mark_without_a_note_stays_text) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    markdown_parse(a, S("See[^nowhere] and [^] and [^a.\n\n[^a]: here\n\n    not its text\n"), &b);
    // No mark was used: no rule, no notes; the line after a blank one is not the note's.
    CHECK_EQ(b.len, 2);
    CHECK_STR(plain(a, b.items[0].text), S("See[^nowhere] and [^] and [^a."));
    CHECK_STR(b.items[0].anchor, S(""));
    array_free(&b);
    // A note that marks another: that one follows it.
    MdBlocks c = {0};
    markdown_parse(a, S("One[^x].\n\n[^x]: first[^y]\n[^y]: second\n"), &c);
    CHECK_EQ(c.len, 4);
    CHECK_STR(plain(a, c.items[2].text), S("first[2]"));
    CHECK_STR(plain(a, c.items[3].text), S("second"));
    CHECK_STR(c.items[3].anchor, S("fn-2"));
    // Ids are compared without regard to case, and a fenced block defines nothing.
    MdBlocks d = {0};
    markdown_parse(a, S("A[^Note].\n\n[^note]: yes\n\n```\n[^z]: code\n```\n\nB[^z].\n"), &d);
    CHECK_STR(plain(a, d.items[0].text), S("A[1]."));
    CHECK_STR(plain(a, d.items[2].text), S("B[^z]."));
    array_free(&c);
    array_free(&d);
    arena_free(a);
}

TEST(markdown_formulas_in_a_line_and_on_their_own) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    markdown_parse(a,
                   S("Euler: $e^{i\\pi} + 1 = 0$ and $$a \\leq b$$.\n\n"
                     "It costs $5 and $10, or 3 $ each.\n\n"
                     "$$\n\\frac{a}{b}\n= c\n$$\n\n"
                     "$$ x^2 $$\n\n```math\n\\alpha + \\beta\n```\n\n`$x$` stays code.\n"),
                   &b);
    CHECK_EQ(b.len, 6);
    CHECK_STR(plain(a, b.items[0].text), S("Euler: e^(iπ) + 1 = 0 and a ≤ b."));
    CHECK(b.items[0].text.items[1].flags & MD_MATH);
    CHECK(!(b.items[0].text.items[0].flags & MD_MATH));
    // Prices are not formulas.
    CHECK_STR(plain(a, b.items[1].text), S("It costs $5 and $10, or 3 $ each."));
    CHECK_EQ(b.items[1].text.count, 1);
    CHECK_EQ(b.items[2].kind, MD_MATH_BLOCK);
    CHECK_STR(plain(a, b.items[2].text), S("a/b = c"));
    CHECK_EQ(b.items[3].kind, MD_MATH_BLOCK);
    CHECK_STR(plain(a, b.items[3].text), S("x²"));
    CHECK_EQ(b.items[4].kind, MD_MATH_BLOCK);
    CHECK_STR(plain(a, b.items[4].text), S("α + β"));
    CHECK_STR(plain(a, b.items[5].text), S("$x$ stays code."));
    array_free(&b);
    // A formula left open runs to the end of the document, and breaks nothing.
    MdBlocks c = {0};
    markdown_parse(a, S("$$\nx + y\n"), &c);
    CHECK_EQ(c.len, 1);
    CHECK_STR(plain(a, c.items[0].text), S("x + y"));
    array_free(&c);
    arena_free(a);
}

static Str math(Arena *a, const char *latex) {
    return md_math_text(a, str_from_cstr(latex));
}

TEST(md_math_symbols_fractions_and_roots) {
    Arena *a = arena_new(0);
    CHECK_STR(math(a, "\\alpha + \\beta \\leq \\Gamma"), S("α + β ≤ Γ"));
    CHECK_STR(math(a, "a \\times b \\neq \\infty"), S("a × b ≠ ∞"));
    CHECK_STR(math(a, "\\frac{a}{b}"), S("a/b"));
    CHECK_STR(math(a, "\\frac{a+1}{b}"), S("(a+1)/b"));
    CHECK_STR(math(a, "\\frac{1}{x^2 + 1}"), S("1/(x² + 1)"));
    CHECK_STR(math(a, "\\frac ab"), S("a/b"));
    CHECK_STR(math(a, "\\sqrt{x}"), S("√x"));
    CHECK_STR(math(a, "\\sqrt{x+1}"), S("√(x+1)"));
    CHECK_STR(math(a, "\\sqrt[3]{x}"), S("√x"));
    CHECK_STR(math(a, "x \\in \\mathbb{R}"), S("x ∈ ℝ"));
    CHECK_STR(math(a, "\\mathbb{X}"), S("X"));
    CHECK_STR(math(a, "\\text{if } x \\to 0"), S("if  x → 0"));
    CHECK_STR(math(a, "\\sin x + \\log y"), S("sin x + log y"));
    CHECK_STR(math(a, "\\left( a \\right)"), S("( a )"));
    CHECK_STR(math(a, "a\\,b\\;c\\quad d\\!e"), S("a b c   de"));
    CHECK_STR(math(a, "50\\% \\{x\\}"), S("50% {x}"));
    CHECK_STR(math(a, "  a\n  b\t c  "), S("a   b  c"));
    arena_free(a);
}

TEST(md_math_powers_and_indices) {
    Arena *a = arena_new(0);
    CHECK_STR(math(a, "x^2 + y^{10}"), S("x² + y¹⁰"));
    CHECK_STR(math(a, "a_1 + a_{n}"), S("a₁ + aₙ"));
    CHECK_STR(math(a, "e^{-x}"), S("e⁻ˣ"));
    // No such characters: the sign stays, with brackets round more than one character.
    CHECK_STR(math(a, "x^q"), S("x^q"));
    CHECK_STR(math(a, "x^{pq}"), S("x^(pq)"));
    CHECK_STR(math(a, "a_{ij}^{2}"), S("aᵢⱼ²"));
    CHECK_STR(math(a, "x_\\alpha"), S("x_α"));
    CHECK_STR(math(a, "\\sum_{i=1}^{n} i"), S("∑ᵢ₌₁ⁿ i"));
    // Nothing to raise or lower: nothing is added.
    CHECK_STR(math(a, "x^"), S("x"));
    CHECK_STR(math(a, "x_{}"), S("x"));
    arena_free(a);
}

TEST(md_math_of_what_is_broken_or_too_much) {
    Arena *a = arena_new(0);
    CHECK_STR(math(a, ""), S(""));
    // Nothing written at all, from a formula of only what shows nothing.
    CHECK_STR(math(a, "\\left\\right{}"), S(""));
    CHECK_STR(md_math_text(a, (Str){0}), S(""));
    CHECK_STR(math(a, "\\"), S(""));
    CHECK_STR(math(a, "\\frac{a"), S("a/"));
    // A backslash at the end of a line: the line break is a blank, as any other.
    CHECK_STR(math(a, "a \\\nb"), S("a  b"));
    CHECK_STR(math(a, "a\\\tb"), S("a b"));
    CHECK_STR(math(a, "a } b { c"), S("a  b  c"));
    CHECK_STR(math(a, "\\unknowncommand{x}"), S("unknowncommandx"));
    CHECK_STR(math(a, "caf\xC3\xA9^\xC3\xA9"), S("caf\xC3\xA9^\xC3\xA9"));
    // Braces deeper than can be followed: what is inside the deepest is left out.
    ByteBuf deep = {0};
    for (int i = 0; i < 200; i++) array_push(&deep, '{');
    array_push(&deep, 'x');
    for (int i = 0; i < 200; i++) array_push(&deep, '}');
    Str out = md_math_text(a, (Str){(const char *)deep.items, deep.len});
    CHECK_STR(out, S(""));
    array_free(&deep);
    // A formula longer than is read is cut, and the cut does not split a character.
    ByteBuf big = {0};
    for (usize i = 0; i < MD_MATH_MAX; i++) array_append(&big, (const u8 *)"\xC3\xA9", 2);
    out = md_math_text(a, (Str){(const char *)big.items, big.len});
    CHECK(out.len <= MD_MATH_MAX && out.len >= MD_MATH_MAX - 1);
    CHECK(utf8_valid(out));
    array_free(&big);
    arena_free(a);
}

static bool flowchart(Arena *a, const char *text, MermaidGraph *g) {
    return mermaid_parse(a, str_from_cstr(text), g);
}

TEST(mermaid_flowchart_nodes_and_links) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(flowchart(a,
                    "graph TD\n"
                    "    A[Start] --> B{Is it?}\n"
                    "    B -->|yes| C(Do it)\n"
                    "    B -- no --> D((End))\n"
                    "    C -.-> D; D --- E\n"
                    "    E ==> A %% and round again\n",
                    &g));
    CHECK(!g.across);
    CHECK_EQ(g.node_count, 5);
    CHECK_EQ(g.edge_count, 6);
    CHECK_STR(g.nodes[0].id, S("A"));
    CHECK_STR(g.nodes[0].label, S("Start"));
    CHECK_EQ(g.nodes[0].shape, MERMAID_BOX);
    CHECK_STR(g.nodes[1].label, S("Is it?"));
    CHECK_EQ(g.nodes[1].shape, MERMAID_DIAMOND);
    CHECK_EQ(g.nodes[2].shape, MERMAID_ROUND);
    CHECK_EQ(g.nodes[3].shape, MERMAID_CIRCLE);
    CHECK_STR(g.nodes[3].label, S("End"));
    // A node that is only named is a box with its id for a label.
    CHECK_STR(g.nodes[4].label, S("E"));
    CHECK_EQ(g.nodes[4].shape, MERMAID_BOX);
    CHECK(g.edges[0].from == 0 && g.edges[0].to == 1 && g.edges[0].head == MERMAID_END_ARROW);
    CHECK_STR(g.edges[0].label, S(""));
    CHECK_STR(g.edges[1].label, S("yes"));
    CHECK_STR(g.edges[2].label, S("no"));
    CHECK(g.edges[2].from == 1 && g.edges[2].to == 3 && g.edges[2].head == MERMAID_END_ARROW);
    CHECK_EQ(g.edges[3].line, MERMAID_DOTTED);
    CHECK_EQ(g.edges[3].head, MERMAID_END_ARROW);
    CHECK(g.edges[4].from == 3 && g.edges[4].to == 4 && g.edges[4].head == MERMAID_END_NONE);
    CHECK_EQ(g.edges[4].line, MERMAID_SOLID);
    CHECK_EQ(g.edges[5].line, MERMAID_THICK);
    CHECK(g.edges[5].from == 4 && g.edges[5].to == 0);
    arena_free(a);
}

TEST(mermaid_flowchart_chains_quotes_and_what_is_passed_over) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(flowchart(a,
                    "flowchart LR\n"
                    "  subgraph one [The first]\n"
                    "    a1[\"A ] in quotes\"] --> a2([Round]) --> a3\n"
                    "  end\n"
                    "  style a1 fill:#f9f\n"
                    "  classDef big font-size:20px\n"
                    "  a3 -. maybe .-> a1\n"
                    "  a2 == surely ==> a3\n"
                    "  x[one<br/>two]\n",
                    &g));
    CHECK(g.across);
    CHECK_EQ(g.node_count, 4);
    CHECK_EQ(g.edge_count, 4);
    CHECK_STR(g.nodes[0].label, S("A ] in quotes"));
    CHECK_EQ(g.nodes[1].shape, MERMAID_STADIUM);
    CHECK(g.edges[1].from == 1 && g.edges[1].to == 2);
    CHECK_STR(g.edges[2].label, S("maybe"));
    CHECK_EQ(g.edges[2].line, MERMAID_DOTTED);
    CHECK_STR(g.edges[3].label, S("surely"));
    CHECK_EQ(g.edges[3].line, MERMAID_THICK);
    CHECK_STR(g.nodes[3].label, S("one\ntwo"));
    arena_free(a);
}

TEST(mermaid_refuses_what_it_does_not_understand) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    static const char *const refused[] = {
        "",
        "sequenceDiagram\n  A->>B: hi\n",
        "graph XY\n  A --> B\n",
        "graph TD\n",
        "A --> B\n",
        "graph TD\n  A -->\n",
        "graph TD\n  A[open --> B\n",
        "graph TD\n  A -->|open B\n",
        "graph TD\n  --> B\n",
        "graph TD\n  A > B\n",
        "graph TD\n  A[\"open] --> B\n",
        "graphTD\n  A --> B\n",
    };
    for (usize i = 0; i < ARRAY_LEN(refused); i++) CHECK(!flowchart(a, refused[i], &g));
    // More nodes, or more links, than are kept.
    ByteBuf many = {0};
    array_append(&many, (const u8 *)"graph TD\n", 9);
    for (int i = 0; i <= MERMAID_MAX_NODES; i++) {
        Str line = str_fmt(a, "n%d\n", i);
        array_append(&many, (const u8 *)line.ptr, line.len);
    }
    CHECK(!mermaid_parse(a, (Str){(const char *)many.items, many.len}, &g));
    many.len = 9;
    for (int i = 0; i <= MERMAID_MAX_EDGES; i++) array_append(&many, (const u8 *)"a --> b\n", 8);
    CHECK(!mermaid_parse(a, (Str){(const char *)many.items, many.len}, &g));
    many.len = 9;
    for (int i = 0; i < MERMAID_MAX_EDGES; i++) array_append(&many, (const u8 *)"a --> b\n", 8);
    CHECK(mermaid_parse(a, (Str){(const char *)many.items, many.len}, &g));
    CHECK_EQ(g.edge_count, MERMAID_MAX_EDGES);
    array_free(&many);
    // Without a direction it runs down; a label longer than is shown is cut.
    CHECK(flowchart(a, "graph\n  A[x] --> B\n", &g));
    CHECK(!g.across);
    Str label = str_fmt(a, "graph TD\n  A[%0300d]\n", 7);
    CHECK(mermaid_parse(a, label, &g));
    CHECK_EQ(g.nodes[0].label.len, MERMAID_MAX_LABEL);
    arena_free(a);
}

TEST(mermaid_layout_puts_each_node_a_layer_after_those_that_lead_to_it) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(flowchart(a, "graph TD\n A --> B\n A --> C\n B --> D\n C --> D\n D --> A\n E\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    // A, then B and C, then D; the link back from D does not push A down. E stands alone.
    CHECK_EQ(g.nodes[0].rank, 0);
    CHECK_EQ(g.nodes[1].rank, 1);
    CHECK_EQ(g.nodes[2].rank, 1);
    CHECK_EQ(g.nodes[3].rank, 2);
    CHECK_EQ(g.nodes[4].rank, 0);
    CHECK(g.nodes[1].y > g.nodes[0].y + g.nodes[0].h);
    CHECK(g.nodes[3].y > g.nodes[1].y + g.nodes[1].h);
    CHECK(g.nodes[1].y == g.nodes[2].y);
    // Side by side in a layer, without touching.
    CHECK(g.nodes[2].x >= g.nodes[1].x + g.nodes[1].w + 24);
    CHECK(g.nodes[4].x >= g.nodes[0].x + g.nodes[0].w + 24);
    // Nothing outside the picture, which is as large as what it holds.
    for (u32 i = 0; i < g.node_count; i++) {
        CHECK(g.nodes[i].x >= 0 && g.nodes[i].y >= 0);
        CHECK(g.nodes[i].x + g.nodes[i].w <= g.width && g.nodes[i].y + g.nodes[i].h <= g.height);
    }
    // A link down: out of the bottom of one, into the top of the other, in three pieces
    // that are straight.
    const MermaidEdge *e = &g.edges[0];
    CHECK(e->py[0] == g.nodes[0].y + g.nodes[0].h);
    CHECK(e->py[3] == g.nodes[1].y);
    CHECK(e->px[0] == e->px[1] && e->py[1] == e->py[2] && e->px[2] == e->px[3]);
    CHECK(e->py[1] > e->py[0] && e->py[1] < e->py[3]);
    // The link back: up out of D, round beyond every node of the layers between, into A from
    // the room under A's layer.
    const MermaidEdge *back = &g.edges[4];
    CHECK(back->py[0] == g.nodes[3].y);
    CHECK(back->py[1] < g.nodes[3].y);
    f32 round = back->px[2];
    for (u32 i = 0; i < g.node_count; i++)
        if (g.nodes[i].rank <= 2) CHECK(round > g.nodes[i].x + g.nodes[i].w);
    CHECK(back->px[2] == back->px[3] && round <= g.width);
    CHECK(back->py[4] > g.nodes[0].y + g.nodes[0].h && back->py[4] < g.nodes[1].y);
    // A quarter of the way along A, off the link that leaves A forward from its middle.
    CHECK(back->px[5] == g.nodes[0].x + g.nodes[0].w * 0.75f);
    CHECK(back->py[5] == g.nodes[0].y + g.nodes[0].h);
    arena_free(a);
}

TEST(mermaid_layout_across_and_of_shapes) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(flowchart(a, "graph LR\n A[one] --> B{two} --> C((three))\n A --> A\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK(g.nodes[1].x > g.nodes[0].x + g.nodes[0].w);
    CHECK(g.nodes[2].x > g.nodes[1].x + g.nodes[1].w);
    // A link across: out of the right side, into the left one.
    CHECK(g.edges[0].px[0] == g.nodes[0].x + g.nodes[0].w);
    CHECK(g.edges[0].px[3] == g.nodes[1].x);
    CHECK(g.edges[0].py[0] == g.edges[0].py[1] && g.edges[0].px[1] == g.edges[0].px[2]);
    // A box is as wide as its label and the room around it; a diamond wider and taller; a
    // circle as wide as it is tall.
    CHECK(g.nodes[0].w == 3 * 8 + 2 * 12);
    CHECK(g.nodes[0].h == 16 + 2 * 16 * 0.45f);
    CHECK(g.nodes[1].w > g.nodes[0].w && g.nodes[1].h > g.nodes[0].h);
    CHECK(g.nodes[2].w == g.nodes[2].h);
    // A node linked to itself stays in its layer; the link leaves into the room after it.
    CHECK_EQ(g.nodes[0].rank, 0);
    CHECK(g.edges[2].px[1] > g.nodes[0].x + g.nodes[0].w);
    CHECK(g.edges[2].px[1] <= g.width);
    // A label sits in the middle of the middle piece.
    CHECK(g.edges[0].label_x == (g.edges[0].px[1] + g.edges[0].px[2]) / 2);
    CHECK(g.edges[0].label_y == (g.edges[0].py[1] + g.edges[0].py[2]) / 2);
    arena_free(a);
}

TEST(mermaid_layout_takes_a_link_over_a_layer_round_the_side) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // A to C is over the layer of B: straight down it would cross B.
    CHECK(flowchart(a, "graph TD\n A --> B\n B --> C\n A --> C\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[2].rank, 2);
    const MermaidEdge *over = &g.edges[2];
    // Down out of A into the room under it, round beyond B, into C from the room above C.
    CHECK(over->py[0] == g.nodes[0].y + g.nodes[0].h);
    CHECK(over->px[2] > g.nodes[1].x + g.nodes[1].w);
    CHECK(over->py[3] < g.nodes[2].y && over->py[3] > g.nodes[1].y + g.nodes[1].h);
    CHECK(over->py[5] == g.nodes[2].y);
    // The link to the next layer is still straight down.
    CHECK(g.edges[0].px[0] == g.edges[0].px[3]);
    arena_free(a);
}

TEST(mermaid_layout_orders_a_layer_by_what_leads_to_it) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // Written as D before C under the second root: placed under what leads to each.
    CHECK(flowchart(a, "graph TD\n A --> X\n B --> Y\n B --> D\n A --> C\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    // Layer 1 is X, Y, D, C as written; C (under A, the first root) goes before Y and D.
    CHECK(g.nodes[g.edges[3].to].x < g.nodes[g.edges[1].to].x);
    CHECK(g.nodes[g.edges[0].to].x < g.nodes[g.edges[1].to].x);
    arena_free(a);
}

// The formula's text held in memory of exactly its size: a byte read past the end is caught.
static Str math_exact(Arena *a, const char *latex) {
    usize n = strlen(latex);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, latex, n);
    Str out = md_math_text(a, (Str){copy, n});
    free(copy);
    return out;
}

TEST(md_math_reads_nothing_past_the_end) {
    Arena *a = arena_new(0);
    static const char *const ends[] = {
        "\\",        "x^",           "x_\\",           "\\sqrt",   "\\sqrt[",     "\\sqrt[3",
        "\\frac{a}", "\\mathbb",     "x^\\alpha",      "\\text{a", "{",           "x^{\xC3\xA9",
        "\\pi",      "\\sum_{i=1}^", "\\left(\\right", "a~",       "x^\\\xC3\xA9"};
    for (usize i = 0; i < ARRAY_LEN(ends); i++) CHECK(utf8_valid(math_exact(a, ends[i])));
    CHECK_STR(math_exact(a, "x^\\alpha"), S("x^α"));
    CHECK_STR(math_exact(a, "\\pi"), S("π"));
    arena_free(a);
}

TEST(md_math_backslash_before_a_character_of_several_bytes) {
    Arena *a = arena_new(0);
    // The argument is the whole character, never its first byte with the rest left behind.
    CHECK_STR(math(a, "\\frac\\\xC3\xA9"), S("\xC3\xA9/"));
    CHECK_STR(math(a, "\\frac\\\xC3\xA9{b}"), S("\xC3\xA9/b"));
    CHECK_STR(math(a, "\\sqrt\\\xE2\x82\xAC+1"), S("√\xE2\x82\xAC+1"));
    CHECK_STR(math(a, "x^\\\xC3\xA9y"), S("x^\xC3\xA9y"));
    CHECK_STR(math(a, "\\mathbb\\\xC3\xA9R"), S("\xC3\xA9R"));
    // The input a fuzzer found, with its bytes that are no text replaced as the preview does.
    static const u8 found[] = {0x5c, 0x66, 0x72, 0x61, 0x63, 0x5c, 0xff, 0x5c, 0xff, 0x01, 0x5c,
                               0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36, 0x5c, 0x5c, 0x5c,
                               0x66, 0x72, 0x61, 0x63, 0x5c, 0x5c, 0x5c, 0x61, 0x63, 0x5c, 0x5c,
                               0x5c, 0xab, 0x5c, 0x5c, 0x5c, 0xa3, 0xbd, 0xa3, 0xa3, 0x5c, 0x24,
                               0x5c, 0x5c, 0xab, 0xa3, 0xa3, 0xa3, 0x5c, 0x24, 0x24, 0x24};
    Str text = utf8_sanitize(a, (Str){(const char *)found, sizeof(found)});
    CHECK(utf8_valid(md_math_text(a, text)));
    arena_free(a);
}

TEST(md_math_where_a_command_ends) {
    Arena *a = arena_new(0);
    // A command is its letters, from a to z and from A to Z: what follows is not part of it.
    CHECK_STR(math(a, "\\zeta"), S("ζ"));
    CHECK_STR(math(a, "\\piA"), S("piA"));
    CHECK_STR(math(a, "\\piZ"), S("piZ"));
    CHECK_STR(math(a, "\\pi9"), S("π9"));
    // An argument that is a command, or a backslash before a sign.
    CHECK_STR(math(a, "x^\\{"), S("x^{"));
    CHECK_STR(math(a, "x^\\%y"), S("x^%y"));
    CHECK_STR(math(a, "\\sqrt\\pi"), S("√π"));
    CHECK_STR(math(a, "\\sqrt\\pi x"), S("√π x"));
    // Every name of a fraction, and of the commands that keep their argument.
    CHECK_STR(math(a, "\\dfrac{a}{b} + \\tfrac 12"), S("a/b + 1/2"));
    CHECK_STR(math(a, "\\mathrm{d}x + \\operatorname{tr}A"), S("dx + trA"));
    CHECK_STR(math(a, "a\\vec x"), S("ax"));
    CHECK_STR(math(a, "\\mathbb{N} \\subset \\mathbb{Z}"), S("ℕ ⊂ ℤ"));
    // A root's index is only an index in square brackets right after it.
    CHECK_STR(math(a, "\\sqrt{a]b}"), S("√(a]b)"));
    CHECK_STR(math(a, "\\frac{\xC3\xA9}{b}"), S("\xC3\xA9/b"));
    // What has no raised form in part keeps the sign and its brackets, whole.
    CHECK_STR(math(a, "x^{2q}"), S("x^(2q)"));
    CHECK_STR(math(a, "a~b"), S("a b"));
    // A line break after a blank adds no other.
    CHECK_STR(math(a, "a \nb"), S("a b"));
    CHECK_STR(math(a, "a\n\nb"), S("a b"));
    arena_free(a);
}

TEST(md_math_depth_of_braces_and_of_groups_side_by_side) {
    Arena *a = arena_new(0);
    // 23 braces one inside the other are followed; at 24 the innermost is left out.
    ByteBuf b = {0};
    for (int i = 0; i < 23; i++) array_push(&b, '{');
    array_push(&b, 'x');
    for (int i = 0; i < 23; i++) array_push(&b, '}');
    CHECK_STR(md_math_text(a, (Str){(const char *)b.items, b.len}), S("x"));
    array_clear(&b);
    for (int i = 0; i < 24; i++) array_push(&b, '{');
    array_push(&b, 'x');
    for (int i = 0; i < 24; i++) array_push(&b, '}');
    CHECK_STR(md_math_text(a, (Str){(const char *)b.items, b.len}), S(""));
    // Groups side by side are each as deep as one.
    array_clear(&b);
    for (int i = 0; i < 40; i++) array_append(&b, (const u8 *)"{x}", 3);
    Str forty = md_math_text(a, (Str){(const char *)b.items, b.len});
    CHECK_EQ(forty.len, 40);
    array_free(&b);
    // A formula cut where a character is split: the cut moves back to its start.
    ByteBuf big = {0};
    array_push(&big, 'x');
    for (usize i = 0; i < MD_MATH_MAX; i++) array_append(&big, (const u8 *)"\xC3\xA9", 2);
    Str out = md_math_text(a, (Str){(const char *)big.items, big.len});
    CHECK_EQ(out.len, MD_MATH_MAX - 1);
    CHECK(utf8_valid(out));
    array_free(&big);
    arena_free(a);
}

// Every number of a laid out flowchart, to compare whole layouts at a glance.
static Str mermaid_dump(Arena *a, const MermaidGraph *g) {
    Str out = str_fmt(a, "%s %.1fx%.1f\n", g->across ? "LR" : "TD", g->width, g->height);
    for (u32 i = 0; i < g->node_count; i++) {
        const MermaidNode *n = &g->nodes[i];
        out = str_fmt(a, "%.*sn %.*s \"%.*s\" s%u r%u o%u %.1f,%.1f %.1fx%.1f\n", STR_ARG(out),
                      STR_ARG(n->id), STR_ARG(n->label), n->shape, n->rank, n->order, n->x, n->y,
                      n->w, n->h);
    }
    for (u32 i = 0; i < g->edge_count; i++) {
        const MermaidEdge *e = &g->edges[i];
        out = str_fmt(a, "%.*se %u>%u \"%.*s\" l%u%s", STR_ARG(out), e->from, e->to,
                      STR_ARG(e->label), e->line, e->head == MERMAID_END_ARROW ? " >" : "");
        for (u32 k = 0; k < MERMAID_POINTS; k++)
            out = str_fmt(a, "%.*s %.1f,%.1f", STR_ARG(out), e->px[k], e->py[k]);
        out = str_fmt(a, "%.*s @%.1f,%.1f\n", STR_ARG(out), e->label_x, e->label_y);
    }
    return out;
}

static const char k_reference_chart[] = "  A[Open] --> B{Changed?}\n"
                                        "  B -->|yes| C(Save)\n"
                                        "  B -- no --> D((Done))\n"
                                        "  A ==> D\n"
                                        "  C -.-> C\n"
                                        "  D --- A\n"
                                        "  C --> E\n"
                                        "  E --> C\n";

TEST(mermaid_layout_of_a_reference_chart_down_the_page) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(mermaid_parse(a, str_fmt(a, "graph TD\n%s", k_reference_chart), &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_STR(
        mermaid_dump(a, &g),
        S("TD 160.0x290.1\n"
          "n A \"Open\" s0 r0 o0 40.0,0.0 56.0x30.4\n"
          "n B \"Changed?\" s2 r1 o0 0.6,68.8 134.8x51.7\n"
          "n C \"Save\" s1 r2 o0 0.0,178.1 56.0x30.4\n"
          "n D \"Done\" s3 r2 o1 80.0,165.3 56.0x56.0\n"
          "n E \"E\" s0 r3 o0 48.0,259.7 40.0x30.4\n"
          "e 0>1 \"\" l0 > 68.0,30.4 68.0,49.6 68.0,49.6 68.0,68.8 68.0,68.8 68.0,68.8 @68.0,49.6\n"
          "e 1>2 \"yes\" l0 > 68.0,120.5 68.0,142.9 28.0,142.9 28.0,178.1 28.0,178.1 28.0,178.1 "
          "@48.0,142.9\n"
          "e 1>3 \"no\" l0 > 68.0,120.5 68.0,142.9 108.0,142.9 108.0,165.3 108.0,165.3 108.0,165.3 "
          "@88.0,142.9\n"
          "e 0>3 \"\" l2 > 68.0,30.4 68.0,37.6 148.0,37.6 148.0,158.1 108.0,158.1 108.0,165.3 "
          "@148.0,97.8\n"
          "e 2>2 \"\" l1 > 14.0,208.5 14.0,234.5 42.0,234.5 42.0,234.5 42.0,234.5 42.0,208.5 "
          "@28.0,234.5\n"
          "e 3>0 \"\" l0 122.0,165.3 122.0,152.1 160.0,152.1 160.0,43.6 82.0,43.6 82.0,30.4 "
          "@160.0,97.8\n"
          "e 2>4 \"\" l0 > 28.0,208.5 28.0,240.5 68.0,240.5 68.0,259.7 68.0,259.7 68.0,259.7 "
          "@48.0,240.5\n"
          "e 4>2 \"\" l0 > 78.0,259.7 78.0,246.5 42.0,246.5 42.0,246.5 42.0,246.5 42.0,208.5 "
          "@60.0,246.5\n"));
    arena_free(a);
}

TEST(mermaid_layout_of_a_reference_chart_across_the_page) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(mermaid_parse(a, str_fmt(a, "graph LR\n%s", k_reference_chart), &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_STR(
        mermaid_dump(a, &g),
        S("LR 424.4x134.4\n"
          "n A \"Open\" s0 r0 o0 0.0,40.0 56.0x30.4\n"
          "n B \"Changed?\" s2 r1 o0 94.4,29.4 134.8x51.7\n"
          "n C \"Save\" s1 r2 o0 290.0,0.0 56.0x30.4\n"
          "n D \"Done\" s3 r2 o1 290.0,54.4 56.0x56.0\n"
          "n E \"E\" s0 r3 o0 384.4,40.0 40.0x30.4\n"
          "e 0>1 \"\" l0 > 56.0,55.2 75.2,55.2 75.2,55.2 94.4,55.2 94.4,55.2 94.4,55.2 @75.2,55.2\n"
          "e 1>2 \"yes\" l0 > 229.2,55.2 259.6,55.2 259.6,15.2 290.0,15.2 290.0,15.2 290.0,15.2 "
          "@259.6,35.2\n"
          "e 1>3 \"no\" l0 > 229.2,55.2 259.6,55.2 259.6,82.4 290.0,82.4 290.0,82.4 290.0,82.4 "
          "@259.6,68.8\n"
          "e 0>3 \"\" l2 > 56.0,55.2 63.2,55.2 63.2,122.4 282.8,122.4 282.8,82.4 290.0,82.4 "
          "@173.0,122.4\n"
          "e 2>2 \"\" l1 > 346.0,7.6 359.2,7.6 359.2,22.8 359.2,22.8 359.2,22.8 346.0,22.8 "
          "@359.2,15.2\n"
          "e 3>0 \"\" l0 290.0,96.4 276.8,96.4 276.8,134.4 69.2,134.4 69.2,62.8 56.0,62.8 "
          "@173.0,134.4\n"
          "e 2>4 \"\" l0 > 346.0,15.2 365.2,15.2 365.2,55.2 384.4,55.2 384.4,55.2 384.4,55.2 "
          "@365.2,35.2\n"
          "e 4>2 \"\" l0 > 384.4,62.8 371.2,62.8 371.2,22.8 371.2,22.8 371.2,22.8 346.0,22.8 "
          "@371.2,42.8\n"));
    arena_free(a);
}

// A flowchart held in memory of exactly its size: a byte read past its end is caught.
static bool flowchart_exact(Arena *a, const char *text, MermaidGraph *g) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    // What is read is copied into the arena: the copy may go once parsed.
    Str in = str_dup(a, (Str){copy, n});
    free(copy);
    char *exact = malloc(n ? n : 1);
    memcpy(exact, in.ptr, n);
    bool ok = mermaid_parse(a, (Str){exact, n}, g);
    // Labels and ids point into the arena, not into the source.
    for (u32 i = 0; ok && i < g->node_count; i++)
        CHECK(g->nodes[i].id.ptr < exact || g->nodes[i].id.ptr >= exact + n);
    free(exact);
    return ok;
}

TEST(mermaid_reads_nothing_past_the_end_of_the_source) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    static const char *const ends[] = {
        "graph TD\nA",        "graph TD\nA ",       "graph TD\nA[x]",
        "graph TD\nA -->",    "graph TD\nA --> B",  "graph TD\nA --",
        "graph TD\nA -.",     "graph TD\nA ==",     "graph TD\nA -->|",
        "graph TD\nA -->|x|", "graph TD\nA[\"x",    "graph TD\nA((x)",
        "graph TD\nA -- x",   "graph TD\nA -.-> B", "graph",
        "flowchart LR",       "graph TD\nA --> B;", "graph TD\nA %% c",
        "graph TD\nA -->|x|B"};
    for (usize i = 0; i < ARRAY_LEN(ends); i++) flowchart_exact(a, ends[i], &g);
    CHECK(flowchart_exact(a, "graph TD\nA --> B", &g));
    CHECK_EQ(g.edge_count, 1);
    CHECK(flowchart_exact(a, "graph TD\nA -->|x|B", &g));
    CHECK_STR(g.nodes[1].id, S("B"));
    CHECK_STR(g.edges[0].label, S("x"));
    arena_free(a);
}

TEST(mermaid_ids_labels_and_what_is_refused) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // An id is letters, digits, _ and anything not ASCII, at both ends of their ranges.
    CHECK(flowchart(a, "graph TD\n  zZ9_\xC3\xA9 --> x\xC4\x80\n", &g));
    CHECK_STR(g.nodes[0].id, S("zZ9_\xC3\xA9"));
    CHECK_STR(g.nodes[1].id, S("x\xC4\x80"));
    CHECK(flowchart(a, "graph TD\n  az --> AZ\n", &g));
    CHECK_STR(g.nodes[0].id, S("az"));
    CHECK_STR(g.nodes[1].id, S("AZ"));
    CHECK(!flowchart(a, "graph TD\n  a\x7f --> b\n", &g));
    CHECK(!flowchart(a, "graph TD\n  A B\n", &g));
    // Labels: blanks around them go, quotes round them go, a lone quote stays.
    CHECK(flowchart(a, "graph TD\n  A[  x  ] -->|\"| B -->|\"x| C\n  D[\"\"]\n  E[a\tb]\n", &g));
    CHECK_STR(g.nodes[0].label, S("x"));
    CHECK_STR(g.edges[0].label, S("\""));
    CHECK_STR(g.edges[1].label, S("\"x"));
    CHECK_STR(g.nodes[3].label, S("D"));
    CHECK_STR(g.nodes[4].label, S("a b"));
    // A closing bracket just before the closing quote is the label's.
    CHECK(flowchart(a, "graph TD\n  A[\"ab]\"]\n", &g));
    CHECK_STR(g.nodes[0].label, S("ab]"));
    // <br> in its spellings starts a line; a lone < stays.
    CHECK(flowchart(a, "graph TD\n  A[a<br>b] --> B[a<br  />b] --> C[a<BR/>b]\n  D[a<b]\n", &g));
    CHECK_STR(g.nodes[0].label, S("a\nb"));
    CHECK_STR(g.nodes[1].label, S("a\nb"));
    CHECK_STR(g.nodes[2].label, S("a\nb"));
    CHECK_STR(g.nodes[3].label, S("a<b"));
    // A label after a blank, and a comment at the end of an unindented line.
    CHECK(flowchart(a, "graph TD\nA --> |yes| B %% why\n", &g));
    CHECK_STR(g.edges[0].label, S("yes"));
    CHECK_EQ(g.node_count, 2);
    // A shape that is not closed, a shape after a shape: refused, even after a node.
    CHECK(!flowchart(a, "graph TD\n  B\n  A[\"x] --> B\n", &g));
    CHECK(!flowchart(a, "graph TD\n  B\n  A[x --> B\n", &g));
    CHECK(!flowchart(a, "graph TD\n  A[x](y)\n", &g));
    // A label cut where a character is split keeps the whole characters before it.
    ByteBuf long_label = {0};
    array_append(&long_label, (const u8 *)"graph TD\n  A[x", 14);
    for (int i = 0; i < 70; i++) array_append(&long_label, (const u8 *)"\xC3\xA9", 2);
    array_append(&long_label, (const u8 *)"]\n", 2);
    CHECK(mermaid_parse(a, (Str){(const char *)long_label.items, long_label.len}, &g));
    CHECK_EQ(g.nodes[0].label.len, MERMAID_MAX_LABEL - 1);
    CHECK(utf8_valid(g.nodes[0].label));
    array_free(&long_label);
    // An id with no shape is its own label, cut as a label is.
    ByteBuf long_id = {0};
    array_append(&long_id, (const u8 *)"graph TD\n  x", 12);
    for (int i = 0; i < 70; i++) array_append(&long_id, (const u8 *)"\xC3\xA9", 2);
    CHECK(mermaid_parse(a, (Str){(const char *)long_id.items, long_id.len}, &g));
    CHECK_EQ(g.nodes[0].id.len, 141);
    CHECK_EQ(g.nodes[0].label.len, MERMAID_MAX_LABEL - 1);
    CHECK(utf8_valid(g.nodes[0].label));
    array_free(&long_id);
    // A source that is not text is refused, whatever holds the stray byte.
    CHECK(!flowchart(a, "graph TD\n  A\xEE --> B\n", &g));
    CHECK(!flowchart(a, "graph TD\n  A[x\xFF] --> B\n", &g));
    CHECK(!flowchart(a, "graph TD\n  A -->|\xC3| B\n", &g));
    arena_free(a);
}

TEST(mermaid_source_up_to_its_limit) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // A source of exactly the limit is read; one byte more is not.
    ByteBuf src = {0};
    array_append(&src, (const u8 *)"graph TD\nA\n%%", 13);
    while (src.len < MERMAID_MAX_SOURCE) array_push(&src, 'x');
    CHECK(mermaid_parse(a, (Str){(const char *)src.items, src.len}, &g));
    array_push(&src, 'x');
    CHECK(!mermaid_parse(a, (Str){(const char *)src.items, src.len}, &g));
    CHECK_EQ(g.node_count, 0);
    array_free(&src);
    arena_free(a);
}

// The parts of the node and link tables past those used, filled with values that would show
// if they were read or written.
static void poison_rest(MermaidGraph *g) {
    for (u32 i = g->node_count; i < MERMAID_MAX_NODES; i++)
        g->nodes[i] = (MermaidNode){.id = S("?"),
                                    .label = S("?"),
                                    .rank = 77,
                                    .order = 77,
                                    .x = -5,
                                    .y = -5,
                                    .w = 999,
                                    .h = 999};
    for (u32 e = g->edge_count; e < MERMAID_MAX_EDGES; e++)
        g->edges[e] = (MermaidEdge){.from = 999, .to = 999, .px = {-5}, .py = {-5}};
}

static bool poison_intact(const MermaidGraph *g) {
    for (u32 i = g->node_count; i < MERMAID_MAX_NODES; i++)
        if (g->nodes[i].rank != 77 || g->nodes[i].order != 77 || g->nodes[i].x != -5 ||
            g->nodes[i].w != 999)
            return false;
    for (u32 e = g->edge_count; e < MERMAID_MAX_EDGES; e++)
        if (g->edges[e].from != 999 || g->edges[e].px[0] != -5) return false;
    return true;
}

TEST(mermaid_layout_reads_and_writes_nothing_past_what_is_used) {
    Arena *a = arena_new(0);
    static const char *const ways[] = {"TD", "LR"};
    for (int w = 0; w < 2; w++) {
        MermaidGraph clean, poisoned;
        Str text = str_fmt(a, "graph %s\n%s  P[a]\n  Q[b]\n", ways[w], k_reference_chart);
        CHECK(mermaid_parse(a, text, &clean));
        CHECK(mermaid_parse(a, text, &poisoned));
        mermaid_layout(&clean, 8, 16, 24);
        poison_rest(&poisoned);
        mermaid_layout(&poisoned, 8, 16, 24);
        CHECK_STR(mermaid_dump(a, &poisoned), mermaid_dump(a, &clean));
        CHECK(poison_intact(&poisoned));
    }
    arena_free(a);
}

TEST(mermaid_layout_of_a_chain_written_backwards_takes_several_passes) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(flowchart(a, "graph TD\n D --> E\n C --> D\n B --> C\n A --> B\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    // D, E, C, B, A in the order of their ids.
    CHECK_EQ(g.nodes[4].rank, 0); // A
    CHECK_EQ(g.nodes[3].rank, 1); // B
    CHECK_EQ(g.nodes[2].rank, 2); // C
    CHECK_EQ(g.nodes[0].rank, 3); // D
    CHECK_EQ(g.nodes[1].rank, 4); // E
    arena_free(a);
}

TEST(mermaid_layout_finds_the_links_that_close_a_cycle) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // A node named before the one that leads to it is still after it.
    CHECK(flowchart(a, "graph TD\n A\n B --> A\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[0].rank, 1);
    CHECK_EQ(g.nodes[1].rank, 0);
    // A cycle that the first node does not reach: one of its links is left out.
    CHECK(flowchart(a, "graph TD\n X\n A --> B\n B --> A\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[1].rank, 0);
    CHECK_EQ(g.nodes[2].rank, 1);
    // The link that closes the cycle is the first link of all, from the node reached last.
    CHECK(flowchart(a, "graph TD\n A\n B\n B --> A\n A --> B\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[0].rank, 0);
    CHECK_EQ(g.nodes[1].rank, 1);
    // A node reached again after it is done is no cycle: D comes after the longer way.
    CHECK(flowchart(a, "graph TD\n A --> B\n B --> D\n A --> C\n C --> E\n E --> D\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[2].rank, 3); // D
    arena_free(a);
}

TEST(mermaid_layout_orders_a_layer_by_the_middle_of_what_leads_to_it) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // Four roots, one node under each, then Y under the third and X under the first and the
    // last: X's parents are in the middle on average, 1.5, before Y's 2, though Y comes first.
    CHECK(flowchart(a,
                    "graph TD\n P0 --> Q0\n P1 --> Q1\n P2 --> Q2\n P3 --> Q3\n"
                    " Q2 --> Y\n Q0 --> X\n Q3 --> X\n S --> T\n S --> U\n",
                    &g));
    mermaid_layout(&g, 8, 16, 24);
    const MermaidNode *x = &g.nodes[9], *y = &g.nodes[8];
    CHECK_STR(x->id, S("X"));
    CHECK_STR(y->id, S("Y"));
    CHECK_EQ(x->rank, 2);
    CHECK_EQ(x->order, 0);
    CHECK_EQ(y->order, 1);
    // Equal places keep the order they were written in: T before U.
    CHECK(g.nodes[11].order < g.nodes[12].order);
    // Nodes of the first layer follow one another a gap apart.
    CHECK(g.nodes[2].x == g.nodes[0].x + g.nodes[0].w + 24);
    arena_free(a);
}

TEST(mermaid_layout_goes_round_beyond_the_widest_node_between) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // The widest node is the one the link leaves; another, wider still, is past the link.
    CHECK(flowchart(a,
                    "graph TD\n A[a label that is quite long] --> B\n B --> C\n A --> C\n"
                    " C --> D[a label that is longer than every other one here]\n",
                    &g));
    mermaid_layout(&g, 8, 16, 24);
    const MermaidEdge *over = &g.edges[2];
    CHECK(over->px[2] > g.nodes[0].x + g.nodes[0].w);
    CHECK(over->px[2] < g.nodes[3].x + g.nodes[3].w);
    arena_free(a);
}

TEST(mermaid_layout_of_as_many_nodes_and_links_as_are_kept) {
    Arena *a = arena_new(0);
    ByteBuf src = {0};
    array_append(&src, (const u8 *)"graph TD\n", 9);
    for (int i = 0; i < MERMAID_MAX_NODES; i++) {
        Str line = str_fmt(a, "n%d --> n%d\nn%d --> n%d\n", i, (i + 1) % MERMAID_MAX_NODES, i,
                           (i + 2) % MERMAID_MAX_NODES);
        array_append(&src, (const u8 *)line.ptr, line.len);
    }
    MermaidGraph g;
    CHECK(mermaid_parse(a, (Str){(const char *)src.items, src.len}, &g));
    CHECK_EQ(g.node_count, MERMAID_MAX_NODES);
    CHECK_EQ(g.edge_count, MERMAID_MAX_EDGES);
    mermaid_layout(&g, 8, 16, 24);
    CHECK(g.width > 0 && g.height > 0);
    CHECK(g.nodes[MERMAID_MAX_NODES - 1].w > 0);
    array_free(&src);
    // Unparsed, too many: left as it is.
    MermaidGraph none = {0};
    mermaid_layout(&none, 8, 16, 24);
    CHECK(none.width == 0);
    arena_free(a);
}

TEST(mermaid_shape_opened_at_the_end_of_a_line_is_refused) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    CHECK(!flowchart(a, "graph TD\n A(\n", &g));
    CHECK(!flowchart(a, "graph TD\n A[\n", &g));
    CHECK(!flowchart(a, "graph TD\n A{\n", &g));
    arena_free(a);
}

TEST(mermaid_layout_of_the_first_node_where_it_matters) {
    Arena *a = arena_new(0);
    MermaidGraph g;
    // The first node is the only one in the deepest layer: that layer is laid out too.
    CHECK(flowchart(a, "graph TD\n Z\n A --> Z\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK(g.nodes[0].y > g.nodes[1].y + g.nodes[1].h);
    // The first node shares its layer with another: each has its own place.
    CHECK(flowchart(a, "graph TD\n X\n P --> X\n P --> Y\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[0].rank, 1);
    CHECK_EQ(g.nodes[2].rank, 1);
    CHECK(g.nodes[0].order != g.nodes[2].order);
    CHECK(g.nodes[0].x != g.nodes[2].x);
    // The first link of all decides an order: X's parent is first, so X goes first.
    CHECK(flowchart(a, "graph TD\n Y\n X\n P0\n P1\n P0 --> X\n P1 --> Y\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[1].order, 0);
    CHECK_EQ(g.nodes[0].order, 1);
    // A node linked to itself is not its own parent.
    CHECK(flowchart(a, "graph TD\n P0\n P1\n P2\n X\n Y\n P2 --> X\n P1 --> Y\n X --> X\n", &g));
    mermaid_layout(&g, 8, 16, 24);
    CHECK_EQ(g.nodes[4].order, 0); // Y
    CHECK_EQ(g.nodes[3].order, 1); // X
    arena_free(a);
}

static Str first_text(Arena *a, const char *md) {
    MdBlocks b = {0};
    markdown_parse(a, str_from_cstr(md), &b);
    Str out = b.len ? plain(a, b.items[0].text) : S("(none)");
    array_free(&b);
    return out;
}

TEST(markdown_formulas_where_they_end) {
    Arena *a = arena_new(0);
    // A dollar after a backslash does not close; a lone dollar does not close $$.
    CHECK_STR(first_text(a, "x $a \\$ b$ y"), S("x a $ b y"));
    CHECK_STR(first_text(a, "x $$a$b$$ y"), S("x a$b y"));
    // Not closed, or nothing inside: text.
    CHECK_STR(first_text(a, "costs $x"), S("costs $x"));
    CHECK_STR(first_text(a, "a $$$$ b"), S("a $$$$ b"));
    // What follows a formula or a footnote's mark is read as usual.
    CHECK_STR(first_text(a, "$x$*y*"), S("xy"));
    CHECK_STR(first_text(a, "A[^n]*y*\n\n[^n]: note"), S("A[1]y"));
    CHECK_STR(first_text(a, "A[^n]b[^n]c\n\n[^n]: note"), S("A[1]b[1]c"));
    arena_free(a);
}

TEST(markdown_formula_blocks_where_they_start_and_end) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    // On one line, with nothing between the dollars and the formula.
    markdown_parse(a, S("$$x^2$$\n\n$$ $$\n\nafter\n\n$$ab\ncd$$\n\n$$\nx\ny$$\n\npara\n"), &b);
    CHECK_EQ(b.len, 6);
    CHECK_EQ(b.items[0].kind, MD_MATH_BLOCK);
    CHECK_STR(plain(a, b.items[0].text), S("x²"));
    CHECK_EQ(b.items[1].kind, MD_MATH_BLOCK);
    CHECK_STR(plain(a, b.items[1].text), S(""));
    CHECK_STR(plain(a, b.items[2].text), S("after"));
    CHECK_STR(plain(a, b.items[3].text), S("ab cd"));
    CHECK_STR(plain(a, b.items[4].text), S("x y"));
    CHECK_STR(plain(a, b.items[5].text), S("para"));
    array_free(&b);
    // The line right after a formula is a paragraph of its own.
    MdBlocks after = {0};
    markdown_parse(a, S("$$\nx\n$$\nnext\n$$y$$\nlast\n"), &after);
    // and "$$" at the start of a line ends a paragraph, as a fence does.
    CHECK_EQ(after.len, 4);
    if (after.len == 4) {
        CHECK_STR(plain(a, after.items[1].text), S("next"));
        CHECK_EQ(after.items[2].kind, MD_MATH_BLOCK);
        CHECK_STR(plain(a, after.items[3].text), S("last"));
    }
    array_free(&after);
    // A heading right after a formula is a heading; a formula at the very end is the last block.
    MdBlocks heading = {0};
    markdown_parse(a, S("$$\nx\n$$\n# Title\n"), &heading);
    CHECK_EQ(heading.len, 2);
    if (heading.len == 2) CHECK_EQ(heading.items[1].kind, MD_HEADING);
    array_free(&heading);
    MdBlocks end = {0};
    markdown_parse(a, S("$$\nx\n$$"), &end);
    CHECK_EQ(end.len, 1);
    array_free(&end);
    // A list that a formula interrupts starts again after it.
    MdBlocks c = {0};
    markdown_parse(a, S("- a\n\n$$\nx\n$$\n- b\n"), &c);
    CHECK_EQ(c.len, 3);
    CHECK_EQ(c.items[1].kind, MD_MATH_BLOCK);
    CHECK(!c.items[2].tight);
    array_free(&c);
    arena_free(a);
}

TEST(markdown_footnote_definitions_and_their_limits) {
    Arena *a = arena_new(0);
    MdBlocks b = {0};
    // An indented first line is no note's; an empty id is no note; no blank after the colon.
    markdown_parse(a,
                   S("  indented first\n\n[^]: x\n\nA[^a].\n\n[^a]:tight\n  two spaces\n"
                     " one space\n"),
                   &b);
    CHECK_STR(plain(a, b.items[0].text), S("indented first"));
    CHECK_STR(plain(a, b.items[1].text), S("[^]: x"));
    CHECK_STR(plain(a, b.items[2].text), S("A[1]."));
    // " one space" is not the note's: it is a paragraph of its own, before the notes.
    CHECK_STR(plain(a, b.items[3].text), S("one space"));
    CHECK_EQ(b.items[4].kind, MD_RULE);
    CHECK_EQ(b.items[4].quote, 0);
    CHECK_STR(plain(a, b.items[5].text), S("tight two spaces"));
    CHECK(!b.items[5].tight);
    // The rule and the notes are on the last line of the document: the empty one after the
    // last line break.
    CHECK_EQ(b.items[4].row, 9);
    CHECK_EQ(b.items[5].row, 9);
    array_free(&b);
    // The second note is tight to the first.
    MdBlocks c = {0};
    markdown_parse(a, S("A[^x][^y]\n\n[^x]: one\n[^y]: two\n"), &c);
    CHECK(!c.items[2].tight);
    CHECK(c.items[3].tight);
    array_free(&c);
    // A thousand notes are kept; the one after is text.
    ByteBuf src = {0};
    array_append(&src, (const u8 *)"[^n1000][^n1001]\n\n", 18);
    for (int i = 1; i <= 1001; i++) {
        Str line = str_fmt(a, "[^n%d]: note %d\n", i, i);
        array_append(&src, (const u8 *)line.ptr, line.len);
    }
    MdBlocks d = {0};
    markdown_parse(a, (Str){(const char *)src.items, src.len}, &d);
    CHECK_STR(plain(a, d.items[0].text), S("[1][^n1001]"));
    CHECK_STR(plain(a, d.items[1].text), S("[^n1001]: note 1001"));
    array_free(&d);
    array_free(&src);
    arena_free(a);
}

TEST(markdown_paragraph_ends_where_another_block_starts) {
    Arena *a = arena_new(0);
    static const struct {
        const char *text;
        u8 kind;
    } k_cases[] = {
        {"text\n# heading\n", MD_HEADING},    {"text\n```\ncode\n```\n", MD_CODE_BLOCK},
        {"text\n---\n", MD_HEADING},          {"text\n***\n", MD_RULE},
        {"text\n$$\nx\n$$\n", MD_MATH_BLOCK},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        MdBlocks b = {0};
        markdown_parse(a, str_from_cstr(k_cases[i].text), &b);
        // "text\n---" underlines a heading; the others end the paragraph and start a block.
        if (k_cases[i].kind == MD_HEADING &&
            str_find(str_from_cstr(k_cases[i].text), S("---")) != STR_NPOS) {
            CHECK_EQ(b.len, 1);
        } else {
            CHECK_EQ(b.len, 2);
            if (b.len == 2) CHECK_EQ(b.items[1].kind, k_cases[i].kind);
        }
        array_free(&b);
    }
    // A quote and a comment end a paragraph too.
    MdBlocks q = {0};
    markdown_parse(a, S("text\n> quoted\n"), &q);
    CHECK_EQ(q.len, 2);
    if (q.len == 2) CHECK_EQ(q.items[1].quote, 1);
    array_free(&q);
    MdBlocks c = {0};
    markdown_parse(a, S("text\n<!-- a comment -->\nmore\n"), &c);
    CHECK_STR(plain(a, c.items[0].text), S("text"));
    array_free(&c);
    arena_free(a);
}
