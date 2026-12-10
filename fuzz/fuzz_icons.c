// Icons on arbitrary bytes: an icon theme's drawings and its JSON come from
// outside. The bytes are read as a whole SVG file, as elements inside an
// <svg>, and as the data of a <path>; svg_check and svg_render never crash,
// and drawing is deterministic. The same bytes as an icon theme load or fail
// cleanly, and whatever loads answers for any name.
#include "base/arena.h"
#include "base/svg.h"
#include "workspace/icon_theme.h"

#include <stdlib.h>
#include <string.h>

static void draw(Str svg, int size) {
    usize n = (usize)size * (usize)size;
    u8 *a = malloc(n), *b = malloc(n);
    ASSERT(a && b);
    svg_render(svg, size, a);
    svg_render(svg, size, b);
    ASSERT(memcmp(a, b, n) == 0);
    free(a);
    free(b);
}

static void try_svg(Str svg) {
    ArenaMark scratch = scratch_begin(NULL);
    Str why = {0};
    bool ok = svg_check(svg, scratch.arena, &why);
    ASSERT(ok == (why.len == 0));
    draw(svg, 16);
    if (ok) draw(svg, 48);
    scratch_end(scratch);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str in = {(const char *)data, size};
    ArenaMark scratch = scratch_begin(NULL);

    try_svg(in);
    Str inside =
        str_fmt(scratch.arena,
                "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#000\">%.*s</svg>", STR_ARG(in));
    try_svg(inside);
    Str path = str_fmt(scratch.arena,
                       "<svg viewBox=\"-2 -2 20 20\"><path stroke=\"#000\" d=\"%.*s\"/></svg>",
                       STR_ARG(in));
    try_svg(path);

    Str why = {0};
    IconTheme *t = icon_theme_load(in, "/nonexistent-folder", scratch.arena, &why);
    ASSERT(t || why.len);
    static const char *const names[] = {"main.rs",   "Makefile", "a.d.ts", ".env",
                                        "README-it", "x",        ""};
    for (usize i = 0; i < sizeof names / sizeof names[0]; i++) {
        Str name = str_from_cstr(names[i]);
        IconPick file = icon_theme_pick(t, name, false, false);
        IconPick dir = icon_theme_pick(t, name, true, i & 1);
        ASSERT(file.kind.len && dir.kind.len);
        ASSERT(!file.svg.len && !dir.svg.len); // no drawing could be read
    }
    icon_theme_free(t);
    scratch_end(scratch);
    return 0;
}
