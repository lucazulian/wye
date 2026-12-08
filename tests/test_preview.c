#include "test.h"

#include "base/png.h"
#include "base/svg.h"
#include "platform/os.h"
#include "text/markdown.h"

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
        static const char names[] = "phcrt";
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

TEST(png_decodes) {
    Arena *a = arena_new(0);
    Str data;
    int w = 0, h = 0;
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/docs/logo/anteprima.png", &data));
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
    svg_render(S("<svg fill=\"none\" stroke-width=\"2\"><path d=\"M4 12H20\"/></svg>"), 24, px);
    CHECK_EQ(px[11 * 24 + 10], 255);
    CHECK_EQ(px[12 * 24 + 10], 255);
    CHECK_EQ(px[14 * 24 + 10], 0);
    svg_render(S("<path d=\"garbage 1 2 \"/><path d=\""), 24, px);
}
