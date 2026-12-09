#include "test.h"

#include "platform/os.h"
#include "ui/layout.h"
#include "workspace/config.h"
#include "workspace/project.h"

#include <stdio.h>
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

TEST(project_scan_added_folders) {
    Arena *a = arena_new(0);
    const char *tmp = getenv("TMPDIR");
    char *base =
        str_cstr(a, str_fmt(a, "%s/wye-mounts-%d", tmp && *tmp ? tmp : "/tmp", (int)getpid()));
    const char *dirs[] = {"",     "/app",   "/app/lib", "/app/src",
                          "/lib", "/lib/x", "/other",   "/other/lib"};
    for (usize i = 0; i < ARRAY_LEN(dirs); i++)
        mkdir(str_cstr(a, str_fmt(a, "%s%s", base, dirs[i])), 0755);
    write_file(a, base, "app/src/main.c", "x");
    write_file(a, base, "lib/.gitignore", "x/\n");
    write_file(a, base, "lib/x/hidden.c", "x");
    write_file(a, base, "lib/util.c", "x");
    write_file(a, base, "other/lib/b.c", "x");
    char *root = str_cstr(a, str_fmt(a, "%s/app", base));
    char *folders[] = {str_cstr(a, str_fmt(a, "%s/lib", base)),
                       str_cstr(a, str_fmt(a, "%s/missing", base)),
                       str_cstr(a, str_fmt(a, "%s/other/lib", base))};
    ProjectSnapshot *snap = project_scan_folders(root, folders, 3);
    CHECK(snap != NULL);
    if (!snap) return;
    // "lib" is taken by the project's own folder: the added ones get " 2" and " 3".
    // The project folder is a row of its own (an empty path), its entries one level down.
    static const char *expected[] = {
        "",      "lib",      "src", "src/main.c", "lib 2", "lib 2/.gitignore", "lib 2/util.c",
        "lib 3", "lib 3/b.c"};
    CHECK_EQ(snap->count, ARRAY_LEN(expected));
    for (u32 i = 0; i < snap->count && i < ARRAY_LEN(expected); i++)
        CHECK_STR(snap->entries[i].path, str_from_cstr(expected[i]));
    CHECK_EQ(snap->mount_count, 2);
    if (snap->count < ARRAY_LEN(expected)) return;
    CHECK(snap->entries[0].is_dir && snap->entries[0].depth == 0 && !snap->entries[0].mount);
    CHECK_STR(snap->entries[0].name, S("app"));
    CHECK(snap->entries[3].mount == 0 && snap->entries[3].depth == 2);
    CHECK(snap->entries[4].mount == 1 && snap->entries[4].depth == 0 && snap->entries[4].is_dir);
    CHECK(snap->entries[6].mount == 1 && snap->entries[6].depth == 1);
    CHECK_STR(snap->entries[6].name, S("util.c"));
    CHECK_EQ(snap->entries[8].mount, 2);
    CHECK_EQ(snap->file_count, 4);

    // Paths go both ways, through the mounts.
    CHECK_STR(project_abs_path(snap, root, a, S("lib 2/util.c")),
              str_fmt(a, "%s/lib/util.c", base));
    CHECK_STR(project_abs_path(snap, root, a, S("lib 2")), str_fmt(a, "%s/lib", base));
    CHECK_STR(project_abs_path(snap, root, a, S("lib/y.c")), str_fmt(a, "%s/app/lib/y.c", base));
    CHECK_STR(project_abs_path(snap, root, a, S("lib 22/y.c")),
              str_fmt(a, "%s/app/lib 22/y.c", base));
    CHECK_STR(project_abs_path(NULL, root, a, S("lib 2/util.c")),
              str_fmt(a, "%s/app/lib 2/util.c", base));
    CHECK_STR(project_rel_path(snap, root, a, str_fmt(a, "%s/other/lib/b.c", base)),
              S("lib 3/b.c"));
    CHECK_STR(project_rel_path(snap, root, a, str_fmt(a, "%s/app/src/main.c", base)),
              S("src/main.c"));
    CHECK_STR(project_rel_path(snap, root, a, S("/elsewhere/c.c")), S("/elsewhere/c.c"));
    CHECK_STR(project_rel_path(snap, root, a, str_fmt(a, "%s/libx/c.c", base)),
              str_fmt(a, "%s/libx/c.c", base));
    project_snapshot_free(snap);

    char *cmd = str_cstr(a, str_fmt(a, "rm -rf '%s'", base));
    CHECK_EQ(system(cmd), 0);
    arena_free(a);
}

static Str label(const KeycastSettings *s, u32 mods, const char *key) {
    static char out[64];
    keycast_label(s, mods, str_from_cstr(key), out, sizeof out);
    return str_from_cstr(out);
}

TEST(keycast_labels_as_keycastr) {
    KeycastSettings s;
    keycast_settings_default(&s);
    CHECK(!s.show && s.mode == KEYCAST_COMMANDS && s.font_size == 16);
    // Commands only by default: plain typing and Shift alone are not shown.
    CHECK_STR(label(&s, KC_CMD | KC_SHIFT, "p"), S("\xe2\x87\xa7\xe2\x8c\x98P")); // ⇧⌘P
    CHECK_STR(label(&s, KC_CTRL | KC_ALT | KC_CMD, "k"), S("⌃⌥⌘K"));
    CHECK_STR(label(&s, 0, "a"), S(""));
    CHECK_STR(label(&s, KC_SHIFT, "a"), S(""));
    CHECK_STR(label(&s, KC_CMD, "enter"), S("⌘↩"));
    CHECK_STR(label(&s, KC_CTRL, "f5"), S("⌃F5"));
    CHECK_STR(label(&s, KC_CMD, "/"), S("⌘/"));
    s.mode = KEYCAST_MODIFIED;
    CHECK_STR(label(&s, KC_SHIFT, "a"), S("⇧A"));
    CHECK_STR(label(&s, KC_ALT, "left"), S("⌥⇠"));
    CHECK_STR(label(&s, 0, "a"), S(""));
    s.mode = KEYCAST_ALL;
    CHECK_STR(label(&s, 0, "a"), S("a"));
    CHECK_STR(label(&s, 0, "space"), S("␣"));
    CHECK_STR(label(&s, KC_SHIFT, "tab"), S("⇤"));
    CHECK_STR(label(&s, 0, "escape"), S("⎋"));
    // Words outside macOS.
    s.mac = false;
    CHECK_STR(label(&s, KC_CTRL | KC_SHIFT, "p"), S("Ctrl+Shift+P"));
    CHECK_STR(label(&s, KC_SHIFT, "tab"), S("Shift+Tab"));
    CHECK_STR(label(&s, 0, "enter"), S("Enter"));
}

TEST(keycast_bubbles_group_and_fade) {
    KeycastSettings s;
    keycast_settings_default(&s);
    s.mode = KEYCAST_ALL;
    Keycast k = {0};
    const u64 ms = 1000000;
    u64 t = 1000 * ms;
    // Typing within half a second fills one bubble.
    CHECK(keycast_key(&k, &s, t, 0, S("h")));
    CHECK(keycast_key(&k, &s, t + 100 * ms, 0, S("i")));
    CHECK_EQ(k.count, 1);
    CHECK_STR(str_from_cstr(k.bubbles[0].text), S("hi"));
    // A command starts its own bubble, and so does a pause.
    CHECK(keycast_key(&k, &s, t + 200 * ms, KC_CMD, S("s")));
    CHECK_EQ(k.count, 2);
    CHECK(keycast_tick(&k, &s, t + 800 * ms));
    CHECK(keycast_key(&k, &s, t + 900 * ms, 0, S("x")));
    CHECK_EQ(k.count, 3);
    CHECK_STR(str_from_cstr(k.bubbles[2].text), S("x"));
    // Two seconds after its last key a bubble fades out in 0.2 s.
    CHECK(keycast_alpha(&k, &s, 0, t + 2000 * ms) == 1);
    f32 half = keycast_alpha(&k, &s, 0, t + 2200 * ms);
    CHECK(half > 0.4f && half < 0.6f);
    CHECK(keycast_tick(&k, &s, t + 2400 * ms));
    CHECK_EQ(k.count, 2); // "hi" has gone, "⌘S" goes with it a little later
    CHECK(keycast_tick(&k, &s, t + 2500 * ms));
    CHECK_EQ(k.count, 1);
    CHECK(!keycast_tick(&k, &s, t + 3200 * ms));
    // A key after everything faded opens a new bubble.
    CHECK(keycast_key(&k, &s, t + 3300 * ms, 0, S("y")));
    CHECK_EQ(k.count, 1);
    CHECK_STR(str_from_cstr(k.bubbles[0].text), S("y"));
    // No more than the maximum: the oldest go.
    for (u32 i = 0; i < KEYCAST_MAX_BUBBLES + 3; i++)
        keycast_key(&k, &s, t + 3400 * ms + i, KC_CTRL, S("c"));
    CHECK_EQ(k.count, KEYCAST_MAX_BUBBLES);
    // Clicks only when asked for.
    CHECK(!keycast_click(&k, &s, t, 0, 1));
    s.mouse = true;
    CHECK(keycast_click(&k, &s, t, KC_CMD, 1));
}

TEST(config_keystrokes_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(settings_load(&s, S("{\"keystrokes\": true}"), a, &err));
    CHECK(s.keystrokes.show);
    CHECK(settings_load(&s,
                        S("{\"keystrokes\": {\"show\": false, \"mode\": \"modified\", "
                          "\"position\": \"top-right\", \"margin_x\": 40, \"font_size\": 500, "
                          "\"fade_delay\": 3, \"mouse_clicks\": true, \"background\": "
                          "\"#20408080\", \"text\": \"#ff0\"}}"),
                        a, &err));
    CHECK(!s.keystrokes.show && s.keystrokes.mouse);
    CHECK_EQ(s.keystrokes.mode, KEYCAST_MODIFIED);
    CHECK_EQ(s.keystrokes.position, KEYCAST_TOP_RIGHT);
    CHECK(s.keystrokes.margin_x == 40 && s.keystrokes.margin_y == 10);
    CHECK(s.keystrokes.font_size == 96 && s.keystrokes.fade_delay == 3);
    CHECK_EQ(s.keystrokes.background, 0x20408080u);
    CHECK_EQ(s.keystrokes.text, 0xffff00ffu);
    // The font is a name or a path, as the editor's; a value that is not a string is ignored,
    // and an empty one goes back to the built-in choice.
    CHECK_EQ(s.keystrokes.font[0], 0);
    CHECK(settings_load(&s, S("{\"keystrokes\": {\"font\": \"Avenir Next\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.keystrokes.font), S("Avenir Next"));
    CHECK(settings_load(&s, S("{\"keystrokes\": {\"font\": 3}}"), a, &err));
    CHECK_STR(str_from_cstr(s.keystrokes.font), S("Avenir Next"));
    CHECK(settings_load(&s, S("{\"keystrokes\": {\"font\": \"\"}}"), a, &err));
    CHECK_EQ(s.keystrokes.font[0], 0);
    arena_free(a);
}

// The example lists every key: it must parse, and say what the defaults are.
TEST(config_settings_example_parses) {
    Arena *a = arena_new(0);
    Str json, err = {0};
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/docs/settings.example.jsonc", &json));
    Settings s;
    settings_default(&s);
    CHECK(settings_load(&s, json, a, &err));
    if (err.len) fprintf(stderr, "settings.example.jsonc: %.*s\n", STR_ARG(err));
    KeycastSettings k;
    keycast_settings_default(&k);
    CHECK(!s.keystrokes.show && s.keystrokes.mode == k.mode);
    CHECK(s.keystrokes.position == k.position && s.keystrokes.font_size == k.font_size);
    CHECK(s.keystrokes.fade_delay == k.fade_delay);
    CHECK(s.keystrokes.keystroke_delay == k.keystroke_delay);
    CHECK_EQ(s.keystrokes.background, k.background);
    CHECK_EQ(s.keystrokes.text, k.text);
    CHECK_STR(str_from_cstr(s.keystrokes.font), str_from_cstr(k.font));
    CHECK(s.remove_trailing_whitespace_on_save && s.ensure_final_newline_on_save);
    arena_free(a);
}

TEST(config_settings_breadcrumbs_sticky) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.breadcrumbs && s.sticky_scroll);
    CHECK(settings_load(&s, S("{\"breadcrumbs\": false, \"sticky_scroll\": false}"), a, &err));
    CHECK(!s.breadcrumbs && !s.sticky_scroll);
    arena_free(a);
}

TEST(config_settings_review) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK_STR(str_from_cstr(s.review.base), S("head"));
    CHECK(s.review.context == 3 && s.review.word_diff && s.review.collapse_reviewed);
    CHECK(s.review.file_list && s.review.comments && !s.review.guide);
    CHECK(!s.review.ignore_whitespace && !s.review.base_branch[0]);
    CHECK(settings_load(&s,
                        S("{\"review\": {\"base\": \"merge-base\", \"base_branch\": \"develop\","
                          " \"context\": 99, \"word_diff\": false, \"ignore_whitespace\": true,"
                          " \"guide\": true, \"comments\": false}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.review.base), S("merge-base"));
    CHECK_STR(str_from_cstr(s.review.base_branch), S("develop"));
    CHECK_EQ(s.review.context, 20);
    CHECK(!s.review.word_diff && s.review.ignore_whitespace && s.review.guide);
    CHECK(!s.review.comments && s.review.file_list);
    // Values of the wrong type keep what was there.
    CHECK(settings_load(&s, S("{\"review\": {\"base\": 7, \"context\": \"x\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.review.base), S("merge-base"));
    CHECK_EQ(s.review.context, 20);
    arena_free(a);
}

TEST(config_settings_whitespace_on_save) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(!s.remove_trailing_whitespace_on_save && !s.ensure_final_newline_on_save);
    CHECK(settings_load(&s,
                        S("{\"remove_trailing_whitespace_on_save\": true,"
                          " \"ensure_final_newline_on_save\": true}"),
                        a, &err));
    CHECK(s.remove_trailing_whitespace_on_save && s.ensure_final_newline_on_save);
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
    // Styles and icon colors, without colors.
    CHECK(theme_load(&t,
                     S("{\"styles\": {\"syn_keyword\": \"bold italic\", \"syn_title\": "
                       "\"normal\"}, \"icons\": {\"rust\": \"#123456\"}}"),
                     a, &err));
    CHECK_EQ(t.styles[THEME_syn_keyword], THEME_STYLE_SET | THEME_STYLE_BOLD | THEME_STYLE_ITALIC);
    CHECK_EQ(t.styles[THEME_syn_title], THEME_STYLE_SET);
    CHECK_EQ(t.icon_count, 1);
    CHECK_EQ(t.icons[0].color, 0x123456ffu);
    CHECK(!theme_load(&t, S("{\"styles\": {\"syn_keyword\": \"loud\"}}"), a, &err));
    CHECK(!theme_load(&t, S("{\"name\": \"x\"}"), a, &err));

    // theme_overrides: a part for every theme, and a part per theme name with the colors
    // written directly in it, as Zed does. Only the active theme's part applies.
    CHECK(theme_builtin(&t, S("wye-dark")));
    JsonValue *over = json_parse(a,
                                 S("{\"colors\": {\"cursor\": \"#010203\"},"
                                   " \"wye-dark\": {\"dim\": \"#dcdcdc\", \"cursor\": \"#0a0b0c\","
                                   " \"styles\": {\"syn_comment\": \"italic\"}},"
                                   " \"wye-light\": {\"dim\": \"#808080\"}}"),
                                 NULL);
    CHECK(theme_apply_overrides(&t, over, S("wye-dark"), a, &err));
    CHECK_EQ(t.colors[THEME_dim], 0xdcdcdcffu);
    CHECK_EQ(t.colors[THEME_cursor], 0x0a0b0cffu); // the theme's part wins
    CHECK_EQ(t.styles[THEME_syn_comment], THEME_STYLE_SET | THEME_STYLE_ITALIC);
    CHECK(theme_builtin(&t, S("wye-light")));
    CHECK(theme_apply_overrides(&t, over, S("wye-light"), a, &err));
    CHECK_EQ(t.colors[THEME_dim], 0x808080ffu);
    CHECK_EQ(t.colors[THEME_cursor], 0x010203ffu);
    // A theme without a part of its own gets only the common one.
    CHECK(theme_builtin(&t, S("wye-dark")));
    u32 dim = t.colors[THEME_dim];
    CHECK(theme_apply_overrides(&t, over, S("dusk"), a, &err));
    CHECK_EQ(t.colors[THEME_dim], dim);
    // One bad value, even in another theme's part, leaves everything as it was.
    keep = t;
    over = json_parse(a, S("{\"wye-dark\": {\"dim\": \"#111\"}, \"dusk\": {\"text\": \"red\"}}"),
                      NULL);
    CHECK(!theme_apply_overrides(&t, over, S("wye-dark"), a, &err));
    CHECK(memcmp(&keep, &t, sizeof t) == 0);

    // The look: fonts, cursor, sidebar, metrics.
    Settings look;
    settings_default(&look);
    CHECK(settings_load(&look,
                        S("{\"font\": \"JetBrains Mono\", \"font_fallbacks\": [\"Noto Sans\"],"
                          " \"ligatures\": false, \"font_features\": {\"ss01\": true},"
                          " \"line_height\": 1.6, \"ui_font\": \"Inter\", \"ui_font_size\": 12,"
                          " \"cursor\": {\"shape\": \"block\", \"blink\": false},"
                          " \"sidebar_position\": \"right\", \"line_numbers\": false,"
                          " \"ui\": {\"row_padding\": 8, \"radius\": 0}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(look.font), S("JetBrains Mono"));
    CHECK_STR(str_from_cstr(look.font_fallbacks[0]), S("Noto Sans"));
    CHECK_STR(str_from_cstr(look.font_features), S("ss01=1,calt=0,liga=0,dlig=0"));
    CHECK(look.line_height == 1.6f && look.ui_font_size == 12);
    CHECK_STR(str_from_cstr(look.ui_font), S("Inter"));
    CHECK(look.cursor_shape == CURSOR_BLOCK && !look.cursor_blink);
    CHECK(look.sidebar_right && !look.line_numbers);
    // Where each panel goes; unknown sides and panels leave the default.
    CHECK(look.panel_dock[PANEL_GIT] == DOCK_DEFAULT &&
          look.panel_dock[PANEL_TERMINAL] == DOCK_DEFAULT);
    CHECK(settings_load(&look,
                        S("{\"panel_positions\": {\"git\": \"right\", \"agent\": \"top\","
                          " \"terminal\": \"left\", \"debug\": \"down\", \"files\": \"middle\","
                          " \"nope\": \"left\"}}"),
                        a, &err));
    CHECK(look.panel_dock[PANEL_GIT] == DOCK_RIGHT && look.panel_dock[PANEL_AGENT] == DOCK_TOP);
    CHECK(look.panel_dock[PANEL_TERMINAL] == DOCK_LEFT &&
          look.panel_dock[PANEL_DEBUG] == DOCK_BOTTOM);
    CHECK(look.panel_dock[PANEL_FILES] == DOCK_DEFAULT);
    CHECK(settings_load(&look, S("{\"panel_positions\": {\"outline\": \"right\"}}"), a, &err));
    CHECK(look.panel_dock[PANEL_OUTLINE] == DOCK_RIGHT);
    // The direction of scrolling: both at once, then one turned back.
    CHECK(!look.scroll_invert_vertical && !look.scroll_invert_horizontal);
    CHECK(settings_load(&look, S("{\"scroll\": {\"invert\": true}}"), a, &err));
    CHECK(look.scroll_invert_vertical && look.scroll_invert_horizontal);
    CHECK(settings_load(&look, S("{\"scroll\": {\"invert\": true, \"invert_horizontal\": false}}"),
                        a, &err));
    CHECK(look.scroll_invert_vertical && !look.scroll_invert_horizontal);
    CHECK(look.ui_row_padding == 8 && look.ui_radius == 0);
    // Marks for blank characters: off by default, a mode by name, true for all.
    CHECK(look.show_whitespace == WHITESPACE_NONE);
    CHECK(settings_load(&look, S("{\"show_whitespace\": \"trailing\"}"), a, &err));
    CHECK(look.show_whitespace == WHITESPACE_TRAILING);
    CHECK(settings_load(&look, S("{\"show_whitespace\": \"sideways\"}"), a, &err));
    CHECK(look.show_whitespace == WHITESPACE_TRAILING);
    CHECK(settings_load(&look, S("{\"show_whitespace\": true}"), a, &err));
    CHECK(look.show_whitespace == WHITESPACE_ALL);
    CHECK(settings_load(&look, S("{\"show_whitespace\": false}"), a, &err));
    CHECK(look.show_whitespace == WHITESPACE_NONE);
    CHECK_STR(str_from_cstr(theme_color_name(THEME_background)), S("background"));

    setenv("WYE_CONFIG_DIR", "/tmp/wye-cfg", 1);
    CHECK_STR(config_dir(a), S("/tmp/wye-cfg"));
    Str p1 = config_session_path(a, S("/a/b")), p2 = config_session_path(a, S("/a/c"));
    CHECK(str_starts_with(p1, S("/tmp/wye-cfg/sessions/")) && !str_eq(p1, p2));
    unsetenv("WYE_CONFIG_DIR");
    arena_free(a);
}
