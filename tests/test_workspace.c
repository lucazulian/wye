#include "test.h"

#include "platform/os.h"
#include "ui/layout.h"
#include "workspace/config.h"
#include "workspace/project.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static bool rect_is(RectF r, f32 x, f32 y, f32 w, f32 h) {
    bool ok = r.x == x && r.y == y && r.w == w && r.h == h;
    if (!ok)
        fprintf(stderr, "    rect is %g,%g %gx%g, expected %g,%g %gx%g\n", (double)r.x, (double)r.y,
                (double)r.w, (double)r.h, (double)x, (double)y, (double)w, (double)h);
    return ok;
}

TEST(layout_rows_columns_and_growth) {
    UiLayout l = {0};
    ui_layout_begin(&l, (RectF){0, 0, 1000, 600});
    u32 root = ui_open(&l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 main_row = ui_open(&l, (UiStyle){UI_ROW, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 sidebar = ui_leaf(&l, (UiStyle){UI_COLUMN, UI_PX(200), UI_GROW(1), 0, 0});
    u32 a = ui_leaf(&l, (UiStyle){UI_COLUMN, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 b = ui_leaf(&l, (UiStyle){UI_COLUMN, UI_GROW(3), UI_GROW(1), 0, 0});
    ui_close(&l);
    u32 status = ui_leaf(&l, (UiStyle){UI_ROW, UI_GROW(1), UI_PX(24), 0, 0});
    ui_close(&l);
    ui_layout_end(&l);
    CHECK(rect_is(ui_rect(&l, root), 0, 0, 1000, 600));
    CHECK(rect_is(ui_rect(&l, main_row), 0, 0, 1000, 576));
    CHECK(rect_is(ui_rect(&l, sidebar), 0, 0, 200, 576));
    CHECK(rect_is(ui_rect(&l, a), 200, 0, 200, 576)); // one share of 800
    CHECK(rect_is(ui_rect(&l, b), 400, 0, 600, 576)); // three shares
    CHECK(rect_is(ui_rect(&l, status), 0, 576, 1000, 24));

    // Padding, gaps and a box fitted to its children.
    ui_layout_begin(&l, (RectF){10, 10, 300, 100});
    u32 bar = ui_open(&l, (UiStyle){UI_ROW, UI_FIT, UI_FIT, 4, 6});
    u32 x = ui_leaf(&l, (UiStyle){UI_ROW, UI_PX(50), UI_PX(20), 0, 0});
    u32 y = ui_leaf(&l, (UiStyle){UI_ROW, UI_PX(30), UI_PX(10), 0, 0});
    ui_close(&l);
    ui_layout_end(&l);
    CHECK(rect_is(ui_rect(&l, x), 14, 14, 50, 20));
    CHECK(rect_is(ui_rect(&l, y), 70, 14, 30, 10));
    CHECK_EQ(l.nodes.items[bar].fit_w, 50 + 30 + 6 + 8);
    CHECK_EQ(l.nodes.items[bar].fit_h, 20 + 8);

    // Children that do not fit are cut at the parent's edge, never drawn outside.
    ui_layout_begin(&l, (RectF){0, 0, 100, 50});
    ui_open(&l, (UiStyle){UI_ROW, UI_GROW(1), UI_GROW(1), 0, 0});
    u32 big = ui_leaf(&l, (UiStyle){UI_ROW, UI_PX(80), UI_GROW(1), 0, 0});
    u32 over = ui_leaf(&l, (UiStyle){UI_ROW, UI_PX(80), UI_GROW(1), 0, 0});
    u32 none = ui_leaf(&l, (UiStyle){UI_ROW, UI_GROW(1), UI_GROW(1), 0, 0});
    ui_close(&l);
    ui_layout_end(&l);
    CHECK_EQ(ui_rect(&l, big).w, 80);
    CHECK_EQ(ui_rect(&l, over).w, 20);
    CHECK_EQ(ui_rect(&l, none).w, 0);
    ui_layout_free(&l);
}

static void write_file(Arena *a, const char *dir, const char *rel, const char *text) {
    os_write_file(str_cstr(a, str_fmt(a, "%s/%s", dir, rel)), str_from_cstr(text));
}

TEST(project_scan_honours_gitignore) {
    Arena *a = arena_new(0);
    const char *tmp = getenv("TMPDIR");
    char *root =
        str_cstr(a, str_fmt(a, "%s/wye-proj-%d", tmp && *tmp ? tmp : "/tmp", (int)getpid()));
    const char *dirs[] = {"", "/src", "/src/deep", "/build", "/.git", "/docs", "/src/gen"};
    for (usize i = 0; i < ARRAY_LEN(dirs); i++)
        mkdir(str_cstr(a, str_fmt(a, "%s%s", root, dirs[i])), 0755);
    write_file(a, root, ".gitignore", "build/\n*.o\n!keep.o\n");
    write_file(a, root, "README.md", "x");
    write_file(a, root, "main.o", "x");
    write_file(a, root, "keep.o", "x");
    write_file(a, root, "src/b.c", "x");
    write_file(a, root, "src/A.c", "x");
    write_file(a, root, "src/deep/z.c", "x");
    write_file(a, root, "src/.gitignore", "gen/\n");
    write_file(a, root, "src/gen/out.c", "x");
    write_file(a, root, "build/out.bin", "x");
    write_file(a, root, ".git/HEAD", "x");
    write_file(a, root, "docs/guide.md", "x");

    ProjectSnapshot *snap = project_scan(root);
    CHECK(snap != NULL);
    if (!snap) return;
    static const char *expected[] = {"docs",         "docs/guide.md",  "src",      "src/deep",
                                     "src/deep/z.c", "src/.gitignore", "src/A.c",  "src/b.c",
                                     ".gitignore",   "keep.o",         "README.md"};
    CHECK_EQ(snap->count, ARRAY_LEN(expected));
    for (u32 i = 0; i < snap->count && i < ARRAY_LEN(expected); i++)
        CHECK_STR(snap->entries[i].path, str_from_cstr(expected[i]));
    CHECK_EQ(snap->file_count, 8);
    CHECK(snap->entries[0].is_dir && snap->entries[0].depth == 0);
    CHECK_EQ(snap->entries[4].depth, 2);
    CHECK_STR(snap->entries[4].name, S("z.c"));

    // The fingerprint follows the set of paths, not their contents.
    u64 before = snap->fingerprint;
    project_snapshot_free(snap);
    write_file(a, root, "README.md", "changed");
    snap = project_scan(root);
    CHECK(snap->fingerprint == before);
    project_snapshot_free(snap);
    write_file(a, root, "new.txt", "x");
    snap = project_scan(root);
    CHECK(snap->fingerprint != before);
    project_snapshot_free(snap);

    // The root is found from any path inside the project.
    Str found = project_find_root(a, str_cstr(a, str_fmt(a, "%s/src/deep/z.c", root)));
    Str not_yet = project_find_root(a, str_cstr(a, str_fmt(a, "%s/src/new-file.c", root)));
    char real[4096];
    CHECK(realpath(root, real) != NULL);
    CHECK_STR(found, str_from_cstr(real));
    CHECK_STR(not_yet, str_from_cstr(real));
    CHECK(project_scan(str_cstr(a, str_fmt(a, "%s/missing", root))) == NULL);
    // An empty folder is a project with nothing in it.
    char *hollow = str_cstr(a, str_fmt(a, "%s/hollow", root));
    mkdir(hollow, 0755);
    snap = project_scan(hollow);
    CHECK(snap && snap->count == 0);
    project_snapshot_free(snap);

    char *cmd = str_cstr(a, str_fmt(a, "rm -rf '%s'", root));
    CHECK_EQ(system(cmd), 0);
    arena_free(a);
}

TEST(config_settings_keymap_theme) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(settings_load(&s,
                        S("{ // comments are fine\n \"font_size\": 15.5, \"soft_wrap\": true,"
                          " \"tab_width\": 99, \"theme\": \"wye-light\", \"unknown\": 1, }"),
                        a, &err));
    CHECK(s.font_size == 15.5f && s.soft_wrap);
    CHECK_EQ(s.tab_width, 16);   // clamped
    CHECK_EQ(s.indent_width, 4); // untouched
    CHECK_STR(str_from_cstr(s.theme), S("wye-light"));
    // A broken file changes nothing and says where it broke.
    Settings before = s;
    CHECK(!settings_load(&s, S("{ \"font_size\": }"), a, &err));
    CHECK(err.len > 0 && memcmp(&before, &s, sizeof s) == 0);
    CHECK(!settings_load(&s, S("[1]"), a, &err));

    Keymap km = {0};
    CHECK(keymap_load(&km,
                      S("[ {\"context\": \"editor\", \"bindings\": {\"cmd-d\": \"copy\", "
                        "\"cmd-q\": null}}, {\"bindings\": {\"f5\": \"save\"}} ]"),
                      a, &err));
    CHECK_EQ(km.len, 3);
    CHECK_STR(str_from_cstr(km.items[0].keys), S("cmd-d"));
    CHECK_STR(str_from_cstr(km.items[0].context), S("editor"));
    CHECK_STR(str_from_cstr(km.items[1].action), S("")); // unbound
    CHECK_STR(str_from_cstr(km.items[2].context), S(""));
    CHECK(!keymap_load(&km, S("{}"), a, &err));
    array_free(&km);

    ThemeSpec t;
    CHECK(theme_builtin(&t, S("wye-dark")));
    CHECK(!theme_builtin(&t, S("nope")));
    u32 text = t.colors[THEME_text];
    CHECK(theme_load(&t,
                     S("{\"name\": \"mine\", \"colors\": {\"background\": \"#102030\", "
                       "\"cursor\": \"#f00\", \"selection\": \"#11223344\", \"bogus\": \"#000\"}}"),
                     a, &err));
    CHECK_EQ(t.colors[THEME_background], 0x102030ffu);
    CHECK_EQ(t.colors[THEME_cursor], 0xff0000ffu);
    CHECK_EQ(t.colors[THEME_selection], 0x11223344u);
    CHECK_EQ(t.colors[THEME_text], text);
    CHECK_STR(str_from_cstr(t.name), S("mine"));
    ThemeSpec keep = t;
    CHECK(!theme_load(&t, S("{\"colors\": {\"text\": \"red\"}}"), a, &err));
    CHECK(memcmp(&keep, &t, sizeof t) == 0);
    CHECK_STR(str_from_cstr(theme_color_name(THEME_background)), S("background"));

    setenv("WYE_CONFIG_DIR", "/tmp/wye-cfg", 1);
    CHECK_STR(config_dir(a), S("/tmp/wye-cfg"));
    Str p1 = config_session_path(a, S("/a/b")), p2 = config_session_path(a, S("/a/c"));
    CHECK(str_starts_with(p1, S("/tmp/wye-cfg/sessions/")) && !str_eq(p1, p2));
    unsetenv("WYE_CONFIG_DIR");
    arena_free(a);
}
