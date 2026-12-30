#include "test.h"

#include "base/array.h"
#include "base/svg.h"
#include "platform/os.h"
#include "workspace/icon_theme.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static u32 area(Str svg, int size) {
    u8 *px = malloc((usize)size * (usize)size);
    svg_render(svg, size, px);
    u32 sum = 0;
    for (int i = 0; i < size * size; i++) sum += px[i];
    free(px);
    return (sum + 127) / 255;
}

static u8 pixel(Str svg, int size, int x, int y) {
    u8 *px = malloc((usize)size * (usize)size);
    svg_render(svg, size, px);
    u8 v = px[y * size + x];
    free(px);
    return v;
}

TEST(svg_view_box) {
    // A 16-unit drawing fills a 32-pixel icon as a 24-unit one does.
    Str half = S("<svg viewBox=\"0 0 16 16\"><path d=\"M0 0H8V16H0Z\"/></svg>");
    CHECK_EQ(area(half, 32), 512);
    CHECK_EQ(pixel(half, 32, 15, 10), 255);
    CHECK_EQ(pixel(half, 32, 16, 10), 0);
    // An offset view box moves the drawing.
    Str moved = S("<svg viewBox=\"8 0 16 16\"><path d=\"M8 0H16V16H8Z\"/></svg>");
    CHECK_EQ(pixel(moved, 32, 2, 10), 255);
    CHECK_EQ(pixel(moved, 32, 17, 10), 0);
    // width and height when there is no view box; a wide box is centred.
    CHECK_EQ(
        area(S("<svg width=\"10\" height=\"10\"><rect width=\"10\" height=\"10\"/></svg>"), 20),
        400);
    Str wide = S("<svg viewBox=\"0 0 20 10\"><rect width=\"20\" height=\"10\"/></svg>");
    CHECK_EQ(area(wide, 20), 200);
    CHECK_EQ(pixel(wide, 20, 10, 2), 0);
    CHECK_EQ(pixel(wide, 20, 10, 10), 255);
}

TEST(svg_shapes_and_styles) {
    // Shapes other than paths.
    CHECK_EQ(area(S("<svg viewBox=\"0 0 24 24\"><rect x=\"2\" y=\"2\" width=\"20\" "
                    "height=\"10\"/></svg>"),
                  24),
             200);
    u32 circle =
        area(S("<svg viewBox=\"0 0 24 24\"><circle cx=\"12\" cy=\"12\" r=\"10\"/></svg>"), 24);
    CHECK(circle > 308 && circle < 318);
    CHECK_EQ(
        area(S("<svg viewBox=\"0 0 24 24\"><polygon points=\"0,0 10,0 10,10 0,10\"/></svg>"), 24),
        100);
    // A line is stroked, not filled, with the width the file gives.
    Str line = S("<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" "
                 "stroke-width=\"2\"><line x1=\"4\" y1=\"12\" x2=\"20\" y2=\"12\"/></svg>");
    CHECK_EQ(pixel(line, 24, 10, 11), 255);
    CHECK_EQ(pixel(line, 24, 10, 12), 255);
    CHECK_EQ(pixel(line, 24, 10, 14), 0);
    // fill="none" alone draws nothing; style="" wins over attributes; a group passes its
    // style on.
    CHECK_EQ(area(S("<svg viewBox=\"0 0 24 24\" fill=\"none\"><rect width=\"9\" "
                    "height=\"9\"/></svg>"),
                  24),
             0);
    CHECK_EQ(area(S("<svg viewBox=\"0 0 24 24\"><rect fill=\"#000\" style=\"fill: none\" "
                    "width=\"9\" height=\"9\"/></svg>"),
                  24),
             0);
    CHECK_EQ(area(S("<svg viewBox=\"0 0 24 24\" fill=\"none\"><g fill=\"red\"><rect width=\"4\" "
                    "height=\"4\"/></g><rect width=\"9\" height=\"9\"/></svg>"),
                  24),
             16);
    // Even-odd leaves the inner square empty although both go the same way.
    Str frame = S("<svg viewBox=\"0 0 24 24\"><path fill-rule=\"evenodd\" "
                  "d=\"M2 2h20v20H2zM8 8h8v8H8z\"/></svg>");
    CHECK_EQ(pixel(frame, 24, 12, 12), 0);
    CHECK_EQ(pixel(frame, 24, 4, 4), 255);
    // Exponents, and what is not drawn: <defs>, clip paths, display none, opacity 0.
    CHECK_EQ(area(S("<svg viewBox=\"0 0 24 24\"><rect width=\"1e1\" height=\"10\"/></svg>"), 24),
             100);
    CHECK_EQ(area(S("<svg viewBox=\"0 0 24 24\"><defs><clipPath id=\"c\"><rect width=\"24\" "
                    "height=\"24\"/></clipPath></defs><rect width=\"2\" height=\"2\" "
                    "clip-path=\"url(#c)\"/><rect display=\"none\" width=\"9\" height=\"9\"/>"
                    "<rect opacity=\"0\" width=\"9\" height=\"9\"/></svg>"),
                  24),
             4);
}

// An attribute named without a value, found by fuzz_icons: its value has no bytes and no
// pointer, which reading a number from it must not step from.
TEST(svg_attribute_without_a_value) {
    Arena *a = arena_new(0);
    Str in = S("<s<\nopacity\n/\n");
    Str wrapped[] = {
        in,
        str_fmt(a, "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#000\">%.*s</svg>",
                STR_ARG(in)),
        S("<svg viewBox=\"0 0 24 24\"><rect opacity width=\"9\" height=\"9\"/></svg>"),
    };
    u8 pixels[16 * 16];
    for (usize i = 0; i < ARRAY_LEN(wrapped); i++) {
        Str why = {0};
        bool ok = svg_check(wrapped[i], a, &why);
        CHECK_EQ(ok, why.len == 0);
        svg_render(wrapped[i], 16, pixels);
    }
    arena_free(a);
}

// A viewBox so small that the scale is infinite, and an arc whose end points nearly meet: both
// gave coordinates that are not numbers, which the rasteriser turned into integers.
TEST(svg_degenerate_numbers_draw_nothing_wrong) {
    char zeros[321], svg[2048];
    memset(zeros, '0', 320);
    zeros[320] = 0;
    snprintf(svg, sizeof svg,
             "<svg viewBox=\"0 0 0.%s1 0.%s1\"><path d=\"M1 1L5 9L9 1Z\"/>"
             "<path stroke=\"#000\" d=\"M1 1L5 9\"/></svg>",
             zeros, zeros);
    CHECK_EQ(area(str_from_cstr(svg), 16), 0);
    snprintf(svg, sizeof svg,
             "<svg viewBox=\"0 0 16 16\"><path d=\"M0 0A1 1 0 0 0 1e-200 0\"/>"
             "<path stroke=\"#000\" d=\"M0 0A1 1 0 0 0 0.%s1 0\"/></svg>",
             zeros);
    CHECK(area(str_from_cstr(svg), 16) <= 16);
}

TEST(svg_check_refuses) {
    Arena *a = arena_new(0);
    Str why = {0};
    CHECK(svg_check(S("<?xml version=\"1.0\"?><!-- a comment -->\n<svg xmlns=\"http://www.w3.org/"
                      "2000/svg\" width=\"16\" height=\"16\" viewBox=\"0 0 16 16\" fill=\"none\">"
                      "<title>Rust</title><path d=\"M2 2L14 14\" stroke=\"black\" "
                      "stroke-width=\"1.2\" stroke-linecap=\"round\"/></svg>"),
                    a, &why));
    CHECK_STR(why, S(""));
    struct {
        const char *svg, *why;
    } cases[] = {
        {"<path d=\"M0 0H9V9Z\"/>", "is not an SVG file"},
        {"<svg><rect width=\"9\" height=\"9\"/></svg>", "has no usable viewBox, width or height"},
        {"<svg viewBox=\"0 0 24 0\"><rect width=\"9\" height=\"9\"/></svg>",
         "has no usable viewBox, width or height"},
        {"<svg viewBox=\"0 0 24 24\"></svg>", "draws nothing"},
        {"<svg viewBox=\"0 0 24 24\" fill=\"none\"><path d=\"M0 0H9V9Z\"/></svg>", "draws nothing"},
        {"<svg viewBox=\"0 0 24 24\"><image href=\"x.png\"/><rect width=\"9\" height=\"9\"/>"
         "</svg>",
         "uses <image>, which an icon cannot have"},
        {"<svg viewBox=\"0 0 24 24\"><style>path{fill:red}</style><path d=\"M0 0H9V9Z\"/></svg>",
         "uses <style>, which an icon cannot have"},
        {"<svg viewBox=\"0 0 24 24\"><g transform=\"scale(2)\"><path d=\"M0 0H9V9Z\"/></g></svg>",
         "uses transform, which an icon cannot have"},
        {"<svg viewBox=\"0 0 24 24\"><path d=\"M0 0H9 # V9Z\"/></svg>",
         "has path data that cannot be read"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        why = (Str){0};
        CHECK(!svg_check(str_from_cstr(cases[i].svg), a, &why));
        CHECK_STR(why, str_from_cstr(cases[i].why));
    }
    // Too large, and too detailed.
    char *big = calloc(SVG_MAX_BYTES + 2, 1);
    memset(big, ' ', SVG_MAX_BYTES + 1);
    const char *start = "<svg viewBox=\"0 0 9 9\"><rect width=\"9\" height=\"9\"/>";
    memcpy(big, start, strlen(start));
    CHECK(!svg_check(str_from_cstr(big), a, &why));
    CHECK_STR(why, S("is larger than 32 KB"));
    free(big);
    ByteBuf many = {0};
    const char *head = "<svg viewBox=\"0 0 24 24\"><path d=\"M0 0", *curve = "C1 1 2 2 3 3",
               *tail = "\"/></svg>";
    array_append(&many, (const u8 *)head, strlen(head));
    for (int i = 0; i < 800; i++) array_append(&many, (const u8 *)curve, strlen(curve));
    array_append(&many, (const u8 *)tail, strlen(tail));
    CHECK(!svg_check((Str){(const char *)many.items, many.len}, a, &why));
    CHECK_STR(why, S("is too detailed"));
    // svg_render still draws it, cut short, without taking long.
    CHECK(area((Str){(const char *)many.items, many.len}, 64) < 64 * 64);
    array_free(&many);
    arena_free(a);
}

TEST(icon_theme_builtin_rules) {
    struct {
        const char *name, *kind;
    } cases[] = {
        {"main.rs", "rust"},          {"MAIN.RS", "rust"},     {"Makefile", "build"},
        {"package.json", "npm"},      {"data.json", "json"},   {"Dockerfile.dev", "docker"},
        {"README.it", "text"},        {"LICENSE-MIT", "text"}, {".env", "settings"},
        {".whatever", "settings"},    {"notes", "file"},       {"a.tar.gz", "archive"},
        {"types.d.ts", "typescript"}, {"Cargo.lock", "lock"},  {"", "file"},
        {"default.po", "text"},       {"default.pot", "text"}, {"DEFAULT.PO", "text"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        IconPick p = icon_theme_pick(NULL, str_from_cstr(cases[i].name), false, false);
        CHECK_STR(p.kind, str_from_cstr(cases[i].kind));
        CHECK_EQ(p.svg.len, 0);
    }
    CHECK_STR(icon_theme_pick(NULL, S("src"), true, false).kind, S("folder"));
    CHECK_STR(icon_theme_pick(NULL, S("src"), true, true).kind, S("folder_open"));
    CHECK(icon_theme_name_ok(S("My Icons-2.0_b")));
    CHECK(!icon_theme_name_ok(S("")));
    CHECK(!icon_theme_name_ok(S("../up")));
    CHECK(!icon_theme_name_ok(S("a/b")));
    CHECK(!icon_theme_name_ok(S(".hidden")));
}

// Caddy's configuration, by its name, a name with something added, or a name ending in it.
TEST(icon_theme_caddyfile) {
    CHECK_STR(icon_theme_pick(NULL, S("Caddyfile"), false, false).kind, S("settings"));
    CHECK_STR(icon_theme_pick(NULL, S("Caddyfile.prod"), false, false).kind, S("settings"));
    CHECK_STR(icon_theme_pick(NULL, S("zitadel.Caddyfile"), false, false).kind, S("settings"));
}

static void write_file(const char *dir, const char *name, const char *text) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    CHECK(os_write_file(path, str_from_cstr(text)));
}

static const char k_square[] =
    "<svg viewBox=\"0 0 16 16\"><rect width=\"16\" height=\"16\"/></svg>";
static const char k_dot[] = "<svg viewBox=\"0 0 16 16\"><circle cx=\"8\" cy=\"8\" r=\"2\"/></svg>";

TEST(icon_theme_load) {
    char dir[] = "/tmp/wye-test-icons-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    char sub[600];
    snprintf(sub, sizeof sub, "%s/icons", dir);
    mkdir(sub, 0755);
    write_file(dir, "icons/crab.svg", k_square);
    write_file(dir, "icons/dot.svg", k_dot);
    write_file(dir, "icons/bad.svg", "<svg viewBox=\"0 0 9 9\"><image href=\"x\"/></svg>");
    Arena *a = arena_new(0);
    Str why = {0};
    IconTheme *t = icon_theme_load(
        S("// a comment\n{\n"
          "  \"file_stems\": { \"Procfile\": \"process\" },\n"
          "  \"file_suffixes\": { \"RS\": \"crab\", \"d.ts\": \"types\", \"json\": \"dot\" },\n"
          "  \"file_icons\": { \"crab\": { \"path\": \"./icons/crab.svg\" },\n"
          "                   \"process\": { \"path\": \"icons/dot.svg\" },\n"
          "                   \"ui_branch\": { \"path\": \"icons/dot.svg\" } },\n"
          "  \"directory_icons\": { \"collapsed\": \"icons/crab.svg\" },\n"
          "  \"named_directory_icons\": { \"Src\": { \"collapsed\": \"icons/dot.svg\",\n"
          "                                        \"expanded\": \"icons/dot.svg\" } },\n"
          "}"),
        dir, a, &why);
    CHECK(t != NULL);
    CHECK_STR(why, S(""));
    IconPick p = icon_theme_pick(t, S("main.rs"), false, false);
    CHECK_STR(p.kind, S("crab"));
    CHECK_STR(p.svg, str_from_cstr(k_square));
    // Its own rules first, the built-in ones after; a kind it does not draw stays Wye's.
    CHECK_STR(icon_theme_pick(t, S("Procfile"), false, false).svg, str_from_cstr(k_dot));
    CHECK_STR(icon_theme_pick(t, S("index.d.ts"), false, false).kind, S("types"));
    CHECK_STR(icon_theme_pick(t, S("index.ts"), false, false).kind, S("typescript"));
    CHECK_STR(icon_theme_pick(t, S("package.json"), false, false).kind, S("npm"));
    p = icon_theme_pick(t, S("data.json"), false, false);
    CHECK_STR(p.kind, S("dot"));
    CHECK_EQ(p.svg.len, 0); // "dot" is a kind it names but does not draw
    CHECK_STR(icon_theme_pick(t, S("main.c"), false, false).kind, S("c"));
    // Folders: by name, ignoring case, then the theme's folder, then Wye's open folder.
    CHECK_STR(icon_theme_pick(t, S("src"), true, false).svg, str_from_cstr(k_dot));
    CHECK_STR(icon_theme_pick(t, S("lib"), true, false).svg, str_from_cstr(k_square));
    CHECK_STR(icon_theme_pick(t, S("lib"), true, true).kind, S("folder_open"));
    CHECK_EQ(icon_theme_pick(t, S("lib"), true, true).svg.len, 0);
    CHECK_STR(icon_theme_svg(t, S("ui_branch")), str_from_cstr(k_dot));
    icon_theme_free(t);

    // A drawing that does not pass is left out and named; the rest stays.
    t = icon_theme_load(S("{\"file_icons\": {\"a\": {\"path\": \"icons/bad.svg\"},"
                          " \"b\": {\"path\": \"icons/crab.svg\"}}}"),
                        dir, a, &why);
    CHECK(t != NULL);
    CHECK_STR(why, S("icons/bad.svg uses <image>, which an icon cannot have"));
    CHECK_EQ(icon_theme_svg(t, S("a")).len, 0);
    CHECK_STR(icon_theme_svg(t, S("b")), str_from_cstr(k_square));
    icon_theme_free(t);
    // Paths stay in the folder, links included.
    char link[600];
    snprintf(link, sizeof link, "%s/icons/out.svg", dir);
    CHECK(symlink("/etc/hosts", link) == 0);
    const char *escapes[] = {"../x.svg", "/etc/hosts", "icons/../../x.svg", "icons/out.svg",
                             "icons/missing.svg"};
    for (usize i = 0; i < ARRAY_LEN(escapes); i++) {
        Str json = str_fmt(a, "{\"file_icons\": {\"a\": {\"path\": \"%s\"}}}", escapes[i]);
        t = icon_theme_load(json, dir, a, &why);
        CHECK(t != NULL);
        CHECK(why.len > 0);
        CHECK_EQ(icon_theme_svg(t, S("a")).len, 0);
        icon_theme_free(t);
    }
    // A file that is not an icon theme.
    const char *wrong[] = {"",
                           "[]",
                           "{\"file_suffixes\": []}",
                           "{\"file_suffixes\": {\"rs\": 3}}",
                           "{\"file_suffixes\": {\"rs\": \"a/b\"}}",
                           "{\"file_icons\": {\"a\": {\"no\": 1}}}",
                           "{\"named_directory_icons\": {\"src\": \"x.svg\"}}"};
    for (usize i = 0; i < ARRAY_LEN(wrong); i++) {
        why = (Str){0};
        CHECK(icon_theme_load(str_from_cstr(wrong[i]), dir, a, &why) == NULL);
        CHECK(why.len > 0);
    }
    unlink(link);
    char path[600];
    const char *files[] = {"icons/crab.svg", "icons/dot.svg", "icons/bad.svg"};
    for (usize i = 0; i < ARRAY_LEN(files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, files[i]);
        unlink(path);
    }
    rmdir(sub);
    rmdir(dir);
    arena_free(a);
}
