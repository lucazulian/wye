#include "test.h"

#include "platform/os.h"
#include "ui/layout.h"
#include "workspace/config.h"
#include "workspace/keymap.h"
#include "workspace/project.h"
#include "workspace/settings_schema.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <math.h>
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
    test_temp_path(root);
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

TEST(project_split_location_takes_line_and_column) {
    u32 line, col;
    CHECK_STR(project_split_location(S("config/runtime.exs:556"), &line, &col),
              S("config/runtime.exs"));
    CHECK_EQ(line, 556);
    CHECK_EQ(col, 0);
    CHECK_STR(project_split_location(S("src/a.c:12:7"), &line, &col), S("src/a.c"));
    CHECK_EQ(line, 12);
    CHECK_EQ(col, 7);
    // While the number is typed the path stays the same.
    CHECK_STR(project_split_location(S("src/a.c:"), &line, &col), S("src/a.c"));
    CHECK_EQ(line, 0);
    CHECK_STR(project_split_location(S("src/a.c:12:"), &line, &col), S("src/a.c"));
    CHECK_EQ(line, 12);
    CHECK_EQ(col, 0);
}

TEST(project_split_location_leaves_other_text_whole) {
    u32 line, col;
    CHECK_STR(project_split_location(S("runtime"), &line, &col), S("runtime"));
    CHECK_EQ(line, 0);
    CHECK_STR(project_split_location(S("a1.c"), &line, &col), S("a1.c"));
    CHECK_STR(project_split_location(S(":12"), &line, &col), S(":12"));
    CHECK_EQ(line, 0);
    CHECK_STR(project_split_location(S("a:b"), &line, &col), S("a:b"));
    CHECK_STR(project_split_location(S("a:1234567890"), &line, &col), S("a:1234567890"));
    CHECK_EQ(line, 0);
    CHECK_STR(project_split_location(S("a:1:2:3"), &line, &col), S("a:1"));
    CHECK_EQ(line, 2);
    CHECK_EQ(col, 3);
    CHECK_STR(project_split_location(S(""), &line, &col), S(""));
}

TEST(project_scan_added_folders) {
    Arena *a = arena_new(0);
    const char *tmp = getenv("TMPDIR");
    char *base =
        str_cstr(a, str_fmt(a, "%s/wye-mounts-%d", tmp && *tmp ? tmp : "/tmp", (int)getpid()));
    test_temp_path(base);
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
    ProjectSnapshot *snap =
        project_scan_folders(root, folders, 3, S(PROJECT_DEFAULT_EXCLUSIONS), S(""));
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

TEST(project_scan_exclusions) {
    Arena *a = arena_new(0);
    const char *tmp = getenv("TMPDIR");
    char *base =
        str_cstr(a, str_fmt(a, "%s/wye-exclude-%d", tmp && *tmp ? tmp : "/tmp", (int)getpid()));
    test_temp_path(base);
    const char *dirs[] = {"",         "/app",         "/app/.git", "/app/.jj",
                          "/app/src", "/app/src/.hg", "/app/out",  "/app/src/out",
                          "/extra",   "/extra/.svn"};
    for (usize i = 0; i < ARRAY_LEN(dirs); i++)
        mkdir(str_cstr(a, str_fmt(a, "%s%s", base, dirs[i])), 0755);
    write_file(a, base, "app/.git/HEAD", "x");
    write_file(a, base, "app/.jj/repo", "x");
    write_file(a, base, "app/.DS_Store", "x");
    write_file(a, base, "app/src/.hg/store", "x");
    write_file(a, base, "app/src/Thumbs.db", "x");
    write_file(a, base, "app/src/main.c", "x");
    write_file(a, base, "app/out/a.bin", "x");
    write_file(a, base, "app/src/out/b.bin", "x");
    // A .gitignore cannot bring back what the exclusions leave out.
    write_file(a, base, "app/.gitignore", "!.jj/\n!out/\n");
    write_file(a, base, "extra/.svn/entries", "x");
    write_file(a, base, "extra/e.c", "x");
    char *root = str_cstr(a, str_fmt(a, "%s/app", base));
    char *folders[] = {str_cstr(a, str_fmt(a, "%s/extra", base))};

    // The default list: version control folders and system files, at any depth.
    ProjectSnapshot *snap = project_scan(root);
    CHECK(snap != NULL);
    if (!snap) return;
    static const char *defaults[] = {"out",           "out/a.bin",  "src",       "src/out",
                                     "src/out/b.bin", "src/main.c", ".gitignore"};
    CHECK_EQ(snap->count, ARRAY_LEN(defaults));
    for (u32 i = 0; i < snap->count && i < ARRAY_LEN(defaults); i++)
        CHECK_STR(snap->entries[i].path, str_from_cstr(defaults[i]));
    project_snapshot_free(snap);

    // A list of one's own replaces the default; it applies to added folders as well.
    snap = project_scan_folders(root, folders, 1, S("/out\n.svn\n**/.git\n"), S(""));
    CHECK(snap != NULL);
    if (!snap) return;
    static const char *own[] = {"",           ".jj",           ".jj/repo",  "src",
                                "src/.hg",    "src/.hg/store", "src/out",   "src/out/b.bin",
                                "src/main.c", "src/Thumbs.db", ".DS_Store", ".gitignore",
                                "extra",      "extra/e.c"};
    CHECK_EQ(snap->count, ARRAY_LEN(own));
    for (u32 i = 0; i < snap->count && i < ARRAY_LEN(own); i++)
        CHECK_STR(snap->entries[i].path, str_from_cstr(own[i]));
    project_snapshot_free(snap);

    // An empty list hides nothing but what .gitignore says.
    snap = project_scan_folders(root, NULL, 0, S(""), S(""));
    CHECK(snap != NULL);
    if (!snap) return;
    bool git = false, store = false;
    for (u32 i = 0; i < snap->count; i++) {
        git |= str_eq(snap->entries[i].path, S(".git/HEAD"));
        store |= str_eq(snap->entries[i].path, S(".DS_Store"));
    }
    CHECK(git && store);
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

TEST(config_storage_limit) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    CHECK(s.storage.limit_mb == 50);
    Str err = S("");
    CHECK(settings_load(&s, S("{\"storage\": {\"limit_mb\": 200}}"), a, &err));
    CHECK(s.storage.limit_mb == 200);
    CHECK(settings_load(&s, S("{\"storage\": {\"limit_mb\": \"many\"}}"), a, &err));
    CHECK(s.storage.limit_mb == 200);
    CHECK(settings_load(&s, S("{\"storage\": 3}"), a, &err));
    CHECK(s.storage.limit_mb == 200);
    CHECK(settings_load(&s, S("{\"storage\": {\"limit_mb\": 1e9}}"), a, &err));
    CHECK(s.storage.limit_mb == 1000000);
    CHECK(settings_load(&s, S("{\"storage\": {\"limit_mb\": -1}}"), a, &err));
    CHECK(s.storage.limit_mb == 0);
    s.storage.limit_mb = 1.5f;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK(back.storage.limit_mb == 1.5f);
    array_free(&out);
    arena_free(a);
}

TEST(config_updates_settings) {
    Arena *a = arena_new(0);
    Settings s;
    Str err;
    settings_default(&s);
    CHECK_EQ(s.updates.channel, UPDATES_STABLE);
    CHECK_STR(str_from_cstr(s.updates.api), S(""));
    CHECK(settings_load(&s, S("{\"updates\": {\"channel\": \"unstable\"}}"), a, &err));
    CHECK_EQ(s.updates.channel, UPDATES_UNSTABLE);
    CHECK(settings_load(&s, S("{\"updates\": {\"channel\": \"off\"}}"), a, &err));
    CHECK_EQ(s.updates.channel, UPDATES_OFF);
    // A word that is not a channel, or no word at all, keeps the one there was.
    CHECK(settings_load(&s, S("{\"updates\": {\"channel\": \"nightly\"}}"), a, &err));
    CHECK_EQ(s.updates.channel, UPDATES_OFF);
    CHECK(settings_load(&s, S("{\"updates\": {\"channel\": true}}"), a, &err));
    CHECK_EQ(s.updates.channel, UPDATES_OFF);
    CHECK(settings_load(&s, S("{\"updates\": \"stable\"}"), a, &err));
    CHECK_EQ(s.updates.channel, UPDATES_OFF);
    CHECK(settings_load(&s, S("{\"updates\": {\"channel\": \"stable\"}}"), a, &err));
    CHECK_EQ(s.updates.channel, UPDATES_STABLE);
    // The repository: https anywhere, plain http on this machine alone, no final slash.
    CHECK(settings_load(
        &s, S("{\"updates\": {\"api\": \" https://git.example.com/api/v3/repos/me/wye/ \"}}"), a,
        &err));
    CHECK_STR(str_from_cstr(s.updates.api), S("https://git.example.com/api/v3/repos/me/wye"));
    CHECK(settings_load(&s, S("{\"updates\": {\"api\": \"http://example.com/repos/me/wye\"}}"), a,
                        &err));
    CHECK_STR(str_from_cstr(s.updates.api), S("https://git.example.com/api/v3/repos/me/wye"));
    CHECK(settings_load(&s, S("{\"updates\": {\"api\": 3}}"), a, &err));
    CHECK_STR(str_from_cstr(s.updates.api), S("https://git.example.com/api/v3/repos/me/wye"));
    CHECK(settings_load(&s, S("{\"updates\": {\"api\": \"http://127.0.0.1:8080/repos/a/b\"}}"), a,
                        &err));
    CHECK_STR(str_from_cstr(s.updates.api), S("http://127.0.0.1:8080/repos/a/b"));
    usize most = sizeof s.updates.api - 1;
    char fits[300] = "https://";
    memset(fits + 8, 'a', sizeof fits - 8);
    CHECK(settings_load(&s, str_fmt(a, "{\"updates\": {\"api\": \"%.*s\"}}", (int)most, fits), a,
                        &err));
    CHECK_STR(str_from_cstr(s.updates.api), ((Str){fits, most}));
    CHECK(settings_load(&s, str_fmt(a, "{\"updates\": {\"api\": \"%.*s\"}}", (int)most + 1, fits),
                        a, &err));
    CHECK_STR(str_from_cstr(s.updates.api), ((Str){fits, most}));
    CHECK(settings_load(&s, S("{\"updates\": {\"api\": \"\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.updates.api), S(""));
    // What is written is read back the same.
    s.updates.channel = UPDATES_UNSTABLE;
    snprintf(s.updates.api, sizeof s.updates.api, "https://e.example/repos/me/wye");
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK_EQ(back.updates.channel, UPDATES_UNSTABLE);
    CHECK_STR(str_from_cstr(back.updates.api), S("https://e.example/repos/me/wye"));
    array_free(&out);
    arena_free(a);
}

TEST(config_telemetry_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    // Off unless asked for; the status bar button and hang reports are ready for when it is.
    CHECK(!s.telemetry.metrics && !s.telemetry.diagnostics);
    CHECK(s.telemetry.status_bar);
    CHECK_EQ(s.telemetry.hang_ms, 2000);
    CHECK(settings_load(&s, S("{\"telemetry\": true}"), a, &err));
    CHECK(s.telemetry.metrics && s.telemetry.diagnostics);
    CHECK(settings_load(&s,
                        S("{\"telemetry\": {\"diagnostics\": false, \"hang_ms\": 5, "
                          "\"status_bar\": false}}"),
                        a, &err));
    CHECK(s.telemetry.metrics && !s.telemetry.diagnostics && !s.telemetry.status_bar);
    CHECK_EQ(s.telemetry.hang_ms, 100); // clamped
    CHECK(settings_load(&s, S("{\"telemetry\": {\"hang_ms\": 0}}"), a, &err));
    CHECK_EQ(s.telemetry.hang_ms, 0); // no hang reports
    CHECK(
        settings_load(&s, S("{\"telemetry\": {\"hang_ms\": 99999999, \"metrics\": 1}}"), a, &err));
    CHECK_EQ(s.telemetry.hang_ms, 600000);
    CHECK(s.telemetry.metrics); // a value that is not a boolean is ignored
    arena_free(a);
}

TEST(config_accessibility_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    // A screen reader is followed when one runs; everything is announced; Tab indents.
    CHECK_EQ(s.accessibility.screen_reader, SCREEN_READER_AUTO);
    CHECK(!s.accessibility.tab_moves_focus);
    for (u32 i = 0; i < ANNOUNCE_COUNT; i++) CHECK(s.accessibility.announce[i]);
    CHECK(settings_load(&s,
                        S("{\"accessibility\": {\"screen_reader\": \"on\", \"tab_moves_focus\": "
                          "true, \"announce\": {\"save\": false, \"agent\": false}}}"),
                        a, &err));
    CHECK_EQ(s.accessibility.screen_reader, SCREEN_READER_ON);
    CHECK(s.accessibility.tab_moves_focus);
    CHECK(!s.accessibility.announce[ANNOUNCE_SAVE] && !s.accessibility.announce[ANNOUNCE_AGENT]);
    CHECK(s.accessibility.announce[ANNOUNCE_FIND] && s.accessibility.announce[ANNOUNCE_TASKS]);
    CHECK(settings_load(&s, S("{\"accessibility\": {\"screen_reader\": \"off\"}}"), a, &err));
    CHECK_EQ(s.accessibility.screen_reader, SCREEN_READER_OFF);
    CHECK(s.accessibility.tab_moves_focus); // a key that is not there keeps its value
    // A word that is no mode, a value of the wrong type and a section that is no object are
    // ignored.
    CHECK(settings_load(&s,
                        S("{\"accessibility\": {\"screen_reader\": \"loud\", \"announce\": "
                          "{\"find\": \"no\"}}}"),
                        a, &err));
    CHECK_EQ(s.accessibility.screen_reader, SCREEN_READER_OFF);
    CHECK(s.accessibility.announce[ANNOUNCE_FIND]);
    CHECK(settings_load(&s, S("{\"accessibility\": \"on\"}"), a, &err));
    CHECK_EQ(s.accessibility.screen_reader, SCREEN_READER_OFF);
    CHECK(settings_load(&s, S("{\"accessibility\": {\"announce\": true}}"), a, &err));
    CHECK(!s.accessibility.announce[ANNOUNCE_SAVE]);
    arena_free(a);
}

TEST(config_accessibility_sounds) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    // Sounds follow the screen reader, at half volume, every one of them.
    CHECK_EQ(s.accessibility.sounds, SOUNDS_AUTO);
    CHECK_EQ(s.accessibility.sound_volume, 50);
    for (u32 i = 0; i < LINE_SOUND_COUNT; i++) CHECK(s.accessibility.sound[i]);
    CHECK_STR(str_from_cstr(k_line_sound_names[LINE_SOUND_ERROR]), S("error"));
    CHECK_STR(str_from_cstr(k_line_sound_names[LINE_SOUND_WARNING]), S("warning"));
    CHECK_STR(str_from_cstr(k_line_sound_names[LINE_SOUND_BREAKPOINT]), S("breakpoint"));
    CHECK_STR(str_from_cstr(k_line_sound_names[LINE_SOUND_FOLD]), S("fold"));
    CHECK(settings_load(&s,
                        S("{\"accessibility\": {\"sounds\": {\"play\": \"on\", \"volume\": 80, "
                          "\"warning\": false, \"fold\": false}}}"),
                        a, &err));
    CHECK_EQ(s.accessibility.sounds, SOUNDS_ON);
    CHECK_EQ(s.accessibility.sound_volume, 80);
    CHECK(s.accessibility.sound[LINE_SOUND_ERROR] && s.accessibility.sound[LINE_SOUND_BREAKPOINT]);
    CHECK(!s.accessibility.sound[LINE_SOUND_WARNING] && !s.accessibility.sound[LINE_SOUND_FOLD]);
    CHECK(settings_load(&s, S("{\"accessibility\": {\"sounds\": {\"play\": \"off\"}}}"), a, &err));
    CHECK_EQ(s.accessibility.sounds, SOUNDS_OFF);
    CHECK_EQ(s.accessibility.sound_volume, 80); // a key that is not there keeps its value
    // A volume out of range is brought into it; a word that is no mode, a volume that is no
    // number and a section that is no object are ignored.
    CHECK(settings_load(&s, S("{\"accessibility\": {\"sounds\": {\"volume\": 900}}}"), a, &err));
    CHECK_EQ(s.accessibility.sound_volume, 100);
    CHECK(settings_load(&s, S("{\"accessibility\": {\"sounds\": {\"volume\": -3}}}"), a, &err));
    CHECK_EQ(s.accessibility.sound_volume, 0);
    CHECK(settings_load(&s,
                        S("{\"accessibility\": {\"sounds\": {\"play\": \"loud\", \"volume\": "
                          "\"high\", \"error\": 1}}}"),
                        a, &err));
    CHECK_EQ(s.accessibility.sounds, SOUNDS_OFF);
    CHECK_EQ(s.accessibility.sound_volume, 0);
    CHECK(s.accessibility.sound[LINE_SOUND_ERROR]);
    CHECK(settings_load(&s, S("{\"accessibility\": {\"sounds\": true}}"), a, &err));
    CHECK_EQ(s.accessibility.sounds, SOUNDS_OFF);
    arena_free(a);
}

TEST(config_zen_mode_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    // Zen mode does not take the full screen: the window stays where it is unless asked.
    CHECK(s.zen.hide_tab_bar && s.zen.hide_status_bar && s.zen.hide_line_numbers);
    CHECK(s.zen.center_layout && !s.zen.full_screen);
    CHECK_EQ(s.zen.max_width, 100);
    CHECK(settings_load(&s,
                        S("{\"zen_mode\": {\"hide_tab_bar\": false, \"hide_status_bar\": false, "
                          "\"hide_line_numbers\": false, \"center_layout\": false, "
                          "\"max_width\": 80, \"full_screen\": true}}"),
                        a, &err));
    CHECK(!s.zen.hide_tab_bar && !s.zen.hide_status_bar && !s.zen.hide_line_numbers);
    CHECK(!s.zen.center_layout && s.zen.full_screen);
    CHECK_EQ(s.zen.max_width, 80);
    CHECK(settings_load(&s, S("{\"zen_mode\": {\"max_width\": 3}}"), a, &err));
    CHECK_EQ(s.zen.max_width, ZEN_MAX_WIDTH_MIN); // clamped
    CHECK(settings_load(&s, S("{\"zen_mode\": {\"max_width\": 100000}}"), a, &err));
    CHECK_EQ(s.zen.max_width, ZEN_MAX_WIDTH_MAX);
    CHECK(settings_load(&s, S("{\"zen_mode\": {\"max_width\": \"wide\", \"full_screen\": 1}}"), a,
                        &err));
    CHECK_EQ(s.zen.max_width, ZEN_MAX_WIDTH_MAX); // a value of the wrong type is ignored
    CHECK(s.zen.full_screen);
    CHECK(settings_load(&s, S("{\"zen_mode\": true}"), a, &err)); // not an object: ignored
    CHECK(s.zen.full_screen && !s.zen.center_layout);
    CHECK(settings_load(&s, S("{\"font_size\": 13}"), a, &err)); // none: kept
    CHECK(s.zen.full_screen && !s.zen.center_layout);
    arena_free(a);
}

TEST(config_base_keymap) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_EQ(s.base_keymap, BASE_KEYMAP_WYE);
    CHECK(settings_load(&s, S("{\"base_keymap\": \"jetbrains\"}"), a, &err));
    CHECK_EQ(s.base_keymap, BASE_KEYMAP_JETBRAINS);
    CHECK(settings_load(&s, S("{\"base_keymap\": \"emacs\"}"), a, &err));
    CHECK_EQ(s.base_keymap, BASE_KEYMAP_JETBRAINS); // an unknown name is ignored
    CHECK(settings_load(&s, S("{\"base_keymap\": \"sublime\"}"), a, &err));
    CHECK_EQ(s.base_keymap, BASE_KEYMAP_SUBLIME);
    CHECK(settings_load(&s, S("{\"base_keymap\": \"vscode\"}"), a, &err));
    CHECK_EQ(s.base_keymap, BASE_KEYMAP_VSCODE);
    CHECK(settings_load(&s, S("{\"base_keymap\": \"wye\"}"), a, &err));
    CHECK_EQ(s.base_keymap, BASE_KEYMAP_WYE);
    // The names the setting takes after "wye" are the keymaps there are, in their order.
    CHECK_EQ(keymap_base_count(), 3);
    CHECK_STR(str_from_cstr(keymap_base_name(BASE_KEYMAP_VSCODE - 1)), S("vscode"));
    CHECK_STR(str_from_cstr(keymap_base_name(BASE_KEYMAP_JETBRAINS - 1)), S("jetbrains"));
    CHECK_STR(str_from_cstr(keymap_base_name(BASE_KEYMAP_SUBLIME - 1)), S("sublime"));
    arena_free(a);
}

TEST(config_modal_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_EQ(s.modal_editing, MODAL_EDITING_OFF);
    CHECK(!s.modal.start_in_insert && !s.modal.smartcase_find && !s.modal.literal_search);
    CHECK(!s.modal.substitute_global && !s.modal.relative_numbers_in_normal);
    CHECK_EQ(s.modal.system_clipboard, MODAL_CLIPBOARD_SETTING_ALWAYS);
    CHECK_EQ(s.modal.highlight_yank_ms, 200);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_NORMAL], CURSOR_BLOCK);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_INSERT], CURSOR_BAR);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_VISUAL], CURSOR_BLOCK);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_REPLACE], CURSOR_UNDERLINE);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_OPERATOR], CURSOR_UNDERLINE);
    CHECK(s.modal.ctrl_keys);
    CHECK(settings_load(&s,
                        S("{\"modal_editing\": \"helix\", \"modal\": {\"default_mode\": "
                          "\"insert\", \"system_clipboard\": \"on_yank\", \"smartcase_find\": "
                          "true, \"search\": \"literal\", \"substitute_global\": true, "
                          "\"relative_numbers_in_normal\": true, \"highlight_yank_ms\": 500, "
                          "\"cursor\": {\"normal\": \"hollow\", \"insert\": \"underline\"}, "
                          "\"ctrl_keys\": false}}"),
                        a, &err));
    CHECK_EQ(s.modal_editing, MODAL_EDITING_HELIX);
    CHECK(s.modal.start_in_insert && s.modal.smartcase_find && s.modal.literal_search);
    CHECK(s.modal.substitute_global && s.modal.relative_numbers_in_normal);
    CHECK_EQ(s.modal.system_clipboard, MODAL_CLIPBOARD_SETTING_ON_YANK);
    CHECK_EQ(s.modal.highlight_yank_ms, 500);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_NORMAL], CURSOR_HOLLOW);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_INSERT], CURSOR_UNDERLINE);
    CHECK_EQ(s.modal.cursor[MODAL_CURSOR_VISUAL], CURSOR_BLOCK); // not named: kept
    CHECK(!s.modal.ctrl_keys);
    CHECK(settings_load(&s, S("{\"modal\": {\"highlight_yank_ms\": 99999}}"), a, &err));
    CHECK_EQ(s.modal.highlight_yank_ms, MODAL_YANK_MS_MAX); // clamped
    CHECK(settings_load(&s,
                        S("{\"modal_editing\": \"emacs\", \"modal\": {\"default_mode\": "
                          "\"visual\", \"search\": 3, \"system_clipboard\": \"never\"}}"),
                        a, &err));
    CHECK_EQ(s.modal_editing, MODAL_EDITING_HELIX); // an unknown name is ignored
    CHECK(s.modal.start_in_insert && s.modal.literal_search);
    CHECK_EQ(s.modal.system_clipboard, MODAL_CLIPBOARD_SETTING_NEVER);
    CHECK(settings_load(&s, S("{\"modal_editing\": \"vim\", \"modal\": true}"), a, &err));
    CHECK_EQ(s.modal_editing, MODAL_EDITING_VIM);
    CHECK(s.modal.start_in_insert); // "modal" not an object: kept
    arena_free(a);
}

TEST(config_record_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_EQ(s.record.fps, 30);
    CHECK(s.record.audio && s.record.cursor && s.record.button);
    CHECK_EQ(s.record.encoder, RECORD_ENCODER_AUTO);
    CHECK(!s.record.device[0] && !s.record.folder[0] && !s.record.ffmpeg[0]);
    CHECK(settings_load(&s,
                        S("{\"record\": {\"fps\": 24, \"audio\": false, \"cursor\": false, "
                          "\"button\": false, \"encoder\": \"ffmpeg\", \"device\": \"USB Mic\", "
                          "\"folder\": \"/tmp/videos\", \"ffmpeg\": \"/opt/ffmpeg\"}}"),
                        a, &err));
    CHECK_EQ(s.record.fps, 24);
    CHECK(!s.record.audio && !s.record.cursor && !s.record.button);
    CHECK_EQ(s.record.encoder, RECORD_ENCODER_FFMPEG);
    CHECK_STR(str_from_cstr(s.record.device), S("USB Mic"));
    CHECK_STR(str_from_cstr(s.record.folder), S("/tmp/videos"));
    CHECK_STR(str_from_cstr(s.record.ffmpeg), S("/opt/ffmpeg"));
    CHECK(settings_load(&s, S("{\"record\": {\"fps\": 1}}"), a, &err));
    CHECK_EQ(s.record.fps, RECORD_SETTING_FPS_MIN); // clamped
    CHECK(settings_load(&s, S("{\"record\": {\"fps\": 1000, \"encoder\": \"gpu\"}}"), a, &err));
    CHECK_EQ(s.record.fps, RECORD_SETTING_FPS_MAX);
    CHECK_EQ(s.record.encoder, RECORD_ENCODER_FFMPEG); // an unknown name is ignored
    CHECK(settings_load(&s, S("{\"record\": {\"encoder\": \"auto\", \"device\": 3}}"), a, &err));
    CHECK_EQ(s.record.encoder, RECORD_ENCODER_AUTO);
    CHECK_STR(str_from_cstr(s.record.device), S("USB Mic"));    // the wrong type: kept
    CHECK(settings_load(&s, S("{\"record\": true}"), a, &err)); // not an object: ignored
    CHECK_EQ(s.record.fps, RECORD_SETTING_FPS_MAX);
    arena_free(a);
}

TEST(config_local_history_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(s.local_history.enabled && s.local_history.keep_undo);
    CHECK_EQ(s.local_history.max_age_days, 30);
    CHECK_EQ(s.local_history.max_size_mb, 512);
    CHECK_EQ(s.local_history.undo_max_kb, 8192);
    CHECK(settings_load(&s, S("{\"local_history\": false}"), a, &err));
    CHECK(!s.local_history.enabled && !s.local_history.keep_undo);
    CHECK(settings_load(&s,
                        S("{\"local_history\": {\"enabled\": true, \"max_age_days\": 0, "
                          "\"max_size_mb\": 999999999, \"undo_max_kb\": 1}}"),
                        a, &err));
    CHECK(s.local_history.enabled && !s.local_history.keep_undo);
    CHECK_EQ(s.local_history.max_age_days, 1);     // clamped
    CHECK_EQ(s.local_history.max_size_mb, 100000); // clamped
    CHECK_EQ(s.local_history.undo_max_kb, 16);     // clamped
    CHECK(settings_load(&s,
                        S("{\"local_history\": {\"keep_undo\": true, \"max_age_days\": 99999, "
                          "\"undo_max_kb\": 99999999, \"max_size_mb\": \"big\"}}"),
                        a, &err));
    CHECK(s.local_history.keep_undo);
    CHECK_EQ(s.local_history.max_age_days, 3650);
    CHECK_EQ(s.local_history.undo_max_kb, 1048576);
    CHECK_EQ(s.local_history.max_size_mb, 100000); // a value that is not a number is ignored
    CHECK(settings_load(&s, S("{\"local_history\": {\"max_size_mb\": 0}}"), a, &err));
    CHECK_EQ(s.local_history.max_size_mb, 1); // clamped
    arena_free(a);
}

TEST(config_icon_theme_setting) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_STR(str_from_cstr(s.icon_theme), S("wye"));
    CHECK(settings_load(&s, S("{\"icon_theme\": \"My Icons\"}"), a, &err));
    CHECK_STR(str_from_cstr(s.icon_theme), S("My Icons"));
    // A name, never a path; anything else keeps what was there.
    CHECK(settings_load(&s, S("{\"icon_theme\": \"../../etc/x\"}"), a, &err));
    CHECK_STR(str_from_cstr(s.icon_theme), S("My Icons"));
    CHECK(settings_load(&s, S("{\"icon_theme\": 3}"), a, &err));
    CHECK_STR(str_from_cstr(s.icon_theme), S("My Icons"));
    arena_free(a);
}

TEST(config_kubernetes_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(!s.kubernetes.kubectl[0] && !s.kubernetes.context[0]);
    CHECK(!s.kubernetes.system_namespaces);
    CHECK(settings_load(&s,
                        S("{\"kubernetes\": {\"kubectl\": \" /opt/k8s/kubectl \", \"context\": "
                          "\"kind-dev\", \"system_namespaces\": true}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.kubernetes.kubectl), S("/opt/k8s/kubectl"));
    CHECK_STR(str_from_cstr(s.kubernetes.context), S("kind-dev"));
    CHECK(s.kubernetes.system_namespaces);
    // A value of the wrong type leaves the previous one.
    CHECK(settings_load(&s, S("{\"kubernetes\": {\"kubectl\": 3, \"context\": \"\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.kubernetes.kubectl), S("/opt/k8s/kubectl"));
    CHECK(!s.kubernetes.context[0]);
    // Written and read again, the same.
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings again;
    settings_default(&again);
    CHECK(settings_load(&again, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK_STR(str_from_cstr(again.kubernetes.kubectl), S("/opt/k8s/kubectl"));
    CHECK_EQ(again.kubernetes.system_namespaces, true);
    array_free(&out);
    arena_free(a);
}

TEST(config_podman_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(!s.podman.program[0] && !s.podman.host[0] && !s.podman.host_refused);
    CHECK(settings_load(&s,
                        S("{\"podman\": {\"program\": \" /opt/podman/bin/podman \", \"host\": "
                          "\"unix:///run/user/501/podman/podman.sock\"}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.podman.program), S("/opt/podman/bin/podman"));
    CHECK_STR(str_from_cstr(s.podman.host), S("unix:///run/user/501/podman/podman.sock"));
    // A host over the network is refused and the previous one kept.
    CHECK(
        settings_load(&s, S("{\"podman\": {\"host\": \"ssh://core@localhost:52000\"}}"), a, &err));
    CHECK(s.podman.host_refused);
    CHECK_STR(str_from_cstr(s.podman.host), S("unix:///run/user/501/podman/podman.sock"));
    // A value of the wrong type leaves the previous one.
    CHECK(settings_load(&s, S("{\"podman\": {\"program\": 3}}"), a, &err));
    CHECK_STR(str_from_cstr(s.podman.program), S("/opt/podman/bin/podman"));
    // Written and read again, the same.
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings again;
    settings_default(&again);
    CHECK(settings_load(&again, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK_STR(str_from_cstr(again.podman.program), S("/opt/podman/bin/podman"));
    CHECK_STR(str_from_cstr(again.podman.host), S("unix:///run/user/501/podman/podman.sock"));
    array_free(&out);
    arena_free(a);
}

TEST(config_containers_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(!s.containers.host[0] && s.containers.stats && s.containers.show_stopped);
    CHECK_EQ(s.containers.stats_interval_ms, 2000);
    CHECK_EQ(s.containers.actions, CONTAINER_ACTIONS_ALL);
    CHECK_EQ(s.containers.mask_count, 8);
    CHECK_STR(str_from_cstr(s.containers.mask_env[0]), S("PASSWORD"));
    CHECK(settings_load(&s,
                        S("{\"containers\": {\"host\": \"unix:///tmp/d.sock\", \"stats\": false, "
                          "\"stats_interval_ms\": 5, \"actions\": \"project\", "
                          "\"show_stopped\": false, \"mask_env\": [\"PIN\", 3, \"\"]}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.containers.host), S("unix:///tmp/d.sock"));
    CHECK(!s.containers.stats && !s.containers.show_stopped && !s.containers.host_refused);
    CHECK_EQ(s.containers.stats_interval_ms, 1000); // clamped
    CHECK_EQ(s.containers.actions, CONTAINER_ACTIONS_PROJECT);
    CHECK_EQ(s.containers.mask_count, 1);
    CHECK_STR(str_from_cstr(s.containers.mask_env[0]), S("PIN"));
    // A host over the network is refused and the previous one kept; an unknown "actions" is
    // the most careful one.
    CHECK(settings_load(&s,
                        S("{\"containers\": {\"host\": \"tcp://10.0.0.1:2375\", "
                          "\"stats_interval_ms\": 999999, \"actions\": \"some\"}}"),
                        a, &err));
    CHECK(s.containers.host_refused);
    CHECK_STR(str_from_cstr(s.containers.host), S("unix:///tmp/d.sock"));
    CHECK_EQ(s.containers.stats_interval_ms, 30000);
    CHECK_EQ(s.containers.actions, CONTAINER_ACTIONS_NONE);
    CHECK(settings_load(&s, S("{\"containers\": {\"host\": \"\"}}"), a, &err));
    CHECK(!s.containers.host[0] && !s.containers.host_refused);
    arena_free(a);
}

TEST(config_python_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_EQ(s.python.interpreter[0], 0);
    CHECK(s.python.activate_in_terminal);
    CHECK(settings_load(&s,
                        S("{\"python\": {\"interpreter\": \" .venv/bin/python \", "
                          "\"activate_in_terminal\": false}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    CHECK(!s.python.activate_in_terminal);
    // Of the wrong type, an option, or with a control character: the previous value stays.
    CHECK(settings_load(&s, S("{\"python\": {\"interpreter\": 3}}"), a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    CHECK(settings_load(&s, S("{\"python\": {\"interpreter\": \"-c\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    CHECK(settings_load(&s, S("{\"python\": {\"interpreter\": \"a\\u0001b\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    CHECK(settings_load(&s, S("{\"python\": {\"interpreter\": \"a\\u007fb\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    CHECK(settings_load(&s, S("{\"python\": \"x\"}"), a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    CHECK(!s.python.activate_in_terminal);
    // One that does not fit stays out; one that just fits is kept.
    char *big = arena_alloc_n(a, char, 1100);
    memset(big, 'p', 1099);
    big[1024] = 0;
    CHECK(settings_load(&s, str_fmt(a, "{\"python\": {\"interpreter\": \"%s\"}}", big), a, &err));
    CHECK_STR(str_from_cstr(s.python.interpreter), S(".venv/bin/python"));
    big[1023] = 0;
    CHECK(settings_load(&s, str_fmt(a, "{\"python\": {\"interpreter\": \"%s\"}}", big), a, &err));
    CHECK_EQ(strlen(s.python.interpreter), 1023);
    // Empty goes back to detecting.
    CHECK(settings_load(
        &s, S("{\"python\": {\"interpreter\": \"\", \"activate_in_terminal\": true}}"), a, &err));
    CHECK_EQ(s.python.interpreter[0], 0);
    CHECK(s.python.activate_in_terminal);
    arena_free(a);
}

TEST(config_python_inspections_and_snippet_tab) {
    Arena *a = arena_new(0);
    Settings s, back;
    settings_default(&s);
    Str err = {0};
    CHECK(s.python.inspect_unused_import && s.python.inspect_undefined_name && s.snippets_tab);
    CHECK(settings_load(&s,
                        S("{\"python\": {\"inspections\": {\"unused_import\": false, "
                          "\"undefined_name\": false, \"redeclared\": 3}}, "
                          "\"snippets\": {\"expand_with_tab\": false}}"),
                        a, &err));
    CHECK(!s.python.inspect_unused_import && !s.python.inspect_undefined_name);
    CHECK(s.python.inspect_redeclared && s.python.inspect_mutable_default); // not a boolean: kept
    CHECK(!s.snippets_tab);
    s.python.inspect_none_comparison = false;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK(!back.python.inspect_unused_import && !back.python.inspect_none_comparison);
    CHECK(back.python.inspect_unused_variable && back.python.inspect_shadowed_builtin);
    CHECK(!back.snippets_tab);
    array_free(&out);
    arena_free(a);
}

TEST(config_http_client_and_remote_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_EQ(s.http_client.timeout_ms, 30000);
    CHECK_EQ(s.http_client.max_response_mb, 16);
    CHECK_EQ(s.http_client.environment[0], 0);
    CHECK_STR(str_from_cstr(s.remote.ssh), S("ssh"));
    CHECK_STR(str_from_cstr(s.remote.docker), S("docker"));
    CHECK_STR(str_from_cstr(s.remote.host_command), S("wye-host"));
    CHECK(s.remote.servers);
    CHECK(settings_load(&s,
                        S("{\"http_client\": {\"timeout_ms\": 5, \"max_response_mb\": 4096, "
                          "\"environment\": \" dev \"}, \"remote\": {\"ssh\": "
                          "\"/opt/bin/ssh\", \"docker\": \"podman\", \"host_command\": "
                          "\"~/bin/wye-host\", \"servers\": false}}"),
                        a, &err));
    CHECK_EQ(s.http_client.timeout_ms, 1000);      // clamped
    CHECK_EQ(s.http_client.max_response_mb, 1024); // clamped
    CHECK_STR(str_from_cstr(s.http_client.environment), S("dev"));
    CHECK_STR(str_from_cstr(s.remote.ssh), S("/opt/bin/ssh"));
    CHECK_STR(str_from_cstr(s.remote.docker), S("podman"));
    CHECK_STR(str_from_cstr(s.remote.host_command), S("~/bin/wye-host"));
    CHECK(!s.remote.servers);
    // An empty program, one that reads as an option, or one of the wrong type keeps the
    // previous value.
    CHECK(settings_load(&s,
                        S("{\"remote\": {\"ssh\": \"\", \"docker\": \"-oops\", "
                          "\"host_command\": 3}, \"http_client\": {\"timeout_ms\": 9999999}}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.remote.ssh), S("/opt/bin/ssh"));
    CHECK_STR(str_from_cstr(s.remote.docker), S("podman"));
    CHECK_STR(str_from_cstr(s.remote.host_command), S("~/bin/wye-host"));
    CHECK_EQ(s.http_client.timeout_ms, 600000);
    CHECK(settings_load(&s, S("{\"http_client\": {\"environment\": \"\"}}"), a, &err));
    CHECK_EQ(s.http_client.environment[0], 0);
    arena_free(a);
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

TEST(config_serial_settings) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK_EQ(s.serial_baud, 115200);
    CHECK_EQ(s.serial_enter, SERIAL_ENTER_CR);
    CHECK(settings_load(&s, S("{\"serial\": {\"baud\": 9600, \"enter\": \"crlf\"}}"), a, &err));
    CHECK_EQ(s.serial_baud, 9600);
    CHECK_EQ(s.serial_enter, SERIAL_ENTER_CRLF);
    CHECK(settings_load(&s, S("{\"serial\": {\"enter\": \"lf\"}}"), a, &err));
    CHECK_EQ(s.serial_baud, 9600);
    CHECK_EQ(s.serial_enter, SERIAL_ENTER_LF);
    // A speed no serial port has, and an end of line nobody knows, change nothing.
    CHECK(
        settings_load(&s, S("{\"serial\": {\"baud\": 12345, \"enter\": \"sometimes\"}}"), a, &err));
    CHECK_EQ(s.serial_baud, 9600);
    CHECK_EQ(s.serial_enter, SERIAL_ENTER_LF);
    CHECK(settings_load(&s, S("{\"serial\": {\"baud\": -1}}"), a, &err));
    CHECK(settings_load(&s, S("{\"serial\": {\"baud\": 99999999999}}"), a, &err));
    CHECK(settings_load(&s, S("{\"serial\": {\"baud\": \"fast\"}}"), a, &err));
    CHECK(settings_load(&s, S("{\"serial\": 9600}"), a, &err));
    CHECK_EQ(s.serial_baud, 9600);
    // What is written is read back the same.
    s.serial_baud = 57600;
    s.serial_enter = SERIAL_ENTER_CRLF;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK_EQ(back.serial_baud, 57600);
    CHECK_EQ(back.serial_enter, SERIAL_ENTER_CRLF);
    array_free(&out);
    arena_free(a);
}

// The example lists every key: it must parse, and say what the defaults are.
TEST(config_settings_example_parses) {
    Arena *a = arena_new(0);
    Str json, err = {0};
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/documentation/settings.example.jsonc", &json));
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
    CHECK(s.autosave == AUTOSAVE_AFTER_DELAY && s.autosave_delay_ms == 1000);
    CHECK(s.editorconfig && s.auto_close_tags && s.linked_edits && s.emmet_tab);
    CHECK(s.problems_include_warnings);
    CHECK(s.control_socket);
    // The example shows the default list whole.
    CHECK_STR(str_from_cstr(s.file_scan_exclusions), S(PROJECT_DEFAULT_EXCLUSIONS));
    // And the defaults of the gutter, scrolling, tabs, terminals and the theme.
    Settings d;
    settings_default(&d);
    CHECK(s.relative_line_numbers == d.relative_line_numbers && s.line_numbers);
    CHECK(s.min_line_number_digits == d.min_line_number_digits);
    CHECK(s.gutter_folds && s.gutter_runnables && s.git_gutter);
    CHECK(s.vertical_scroll_margin == d.vertical_scroll_margin);
    CHECK(s.horizontal_scroll_margin == d.horizontal_scroll_margin);
    CHECK(s.scroll_beyond_last_line == d.scroll_beyond_last_line);
    CHECK(s.scrollbar_show == d.scrollbar_show && s.tab_close_position == d.tab_close_position);
    CHECK(s.terminal_cursor == d.terminal_cursor);
    CHECK(s.terminal_scrollback == d.terminal_scrollback);
    CHECK(s.serial_baud == d.serial_baud && s.serial_enter == d.serial_enter);
    CHECK(s.theme_mode == THEME_MODE_FIXED);
    CHECK_STR(str_from_cstr(settings_theme_name(&s, false)), S("wye-dark"));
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

TEST(config_settings_control_socket) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.control_socket);
    CHECK(settings_load(&s, S("{\"control_socket\": false}"), a, &err));
    CHECK(!s.control_socket);
    CHECK(settings_load(&s, S("{\"control_socket\": \"yes\"}"), a, &err));
    CHECK(!s.control_socket); // not a boolean: the value before stays
    arena_free(a);
}

TEST(config_settings_language_server_extras) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.document_highlights && s.code_lens && s.format_on_type);
    CHECK(settings_load(&s,
                        S("{\"document_highlights\": false, \"code_lens\": false, "
                          "\"format_on_type\": false}"),
                        a, &err));
    CHECK(!s.document_highlights && !s.code_lens && !s.format_on_type);
    CHECK(settings_load(&s, S("{\"code_lens\": 1}"), a, &err));
    CHECK(!s.code_lens); // not a boolean: the value before stays
    arena_free(a);
}

TEST(config_settings_extension_registry) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(!s.extension_registry[0]);
    CHECK(settings_load(&s, S("{\"extension_registry\": \"https://r.org/index.json\"}"), a, &err));
    CHECK(!strcmp(s.extension_registry, "https://r.org/index.json"));
    CHECK(settings_load(&s, S("{\"extension_registry\": 3}"), a, &err));
    CHECK(!strcmp(s.extension_registry, "https://r.org/index.json")); // not a string: kept
    CHECK(settings_load(&s, S("{\"extension_registry\": \"\"}"), a, &err));
    CHECK(!s.extension_registry[0]);
    arena_free(a);
}

TEST(config_settings_spell_check) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.spell.enabled && !s.spell.names && s.spell.dictionary_count == 0);
    CHECK(s.spell.english_endings);
    CHECK(settings_load(&s, S("{\"spell_check\": false}"), a, &err));
    CHECK(!s.spell.enabled);
    CHECK(s.spell.english_endings);
    CHECK(settings_load(&s, S("{\"spell_check\": {\"english_endings\": false}}"), a, &err));
    CHECK(!s.spell.english_endings);
    CHECK(settings_load(&s, S("{\"spell_check\": {\"english_endings\": 3}}"), a, &err));
    CHECK(!s.spell.english_endings); // not a boolean: the value it had
    s.spell.english_endings = true;
    CHECK(settings_load(&s,
                        S("{\"spell_check\": {\"enabled\": true, \"names\": true, "
                          "\"dictionaries\": [\"words.txt\", \"\", 3, \"~/en.dic\", \"a\", "
                          "\"b\", \"c\", \"d\", \"e\", \"f\", \"g\"]}}"),
                        a, &err));
    CHECK(s.spell.enabled && s.spell.names);
    CHECK_EQ(s.spell.dictionary_count, SPELL_DICTIONARIES_MAX);
    CHECK(!strcmp(s.spell.dictionaries[0], "words.txt"));
    CHECK(!strcmp(s.spell.dictionaries[1], "~/en.dic"));
    arena_free(a);
}

// The parts of the window with settings of their own.
TEST(config_settings_areas) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    // The cross of a tab shows under the pointer.
    CHECK(s.tab_close_button == TAB_CLOSE_HOVER && s.tab_indicator == TAB_INDICATOR_TOP);
    CHECK(s.tab_icons);      // file icons in the tabs too
    CHECK(!s.ui_font[0]);    // the system's interface font
    CHECK(s.tree_auto_fold); // folders with one folder inside share a row
    CHECK(!s.tree_sizes);    // no sizes beside the tree's entries
    CHECK(s.border_width == 1 && s.inactive_pane_opacity == 1 && s.active_pane_border == 0);
    CHECK(s.current_line_highlight == LINE_HIGHLIGHT_ALL && s.show_wrap_guides);
    CHECK(!s.tab_font.font[0] && s.tab_font.size == 0 && s.wrap_guide_count == 0);
    CHECK(settings_load(&s,
                        S("{\"tabs\": {\"font\": \"Inter\", \"font_size\": 99, \"file_icons\": "
                          "false, \"git_status\": true, \"close_button\": \"always\","
                          " \"indicator\": \"bottom\"},"
                          " \"file_tree\": {\"font_size\": 12, \"indent_size\": 50,"
                          " \"indent_guides\": false, \"auto_fold_dirs\": false,"
                          " \"sizes\": true},"
                          " \"status_bar\": {\"show\": false, \"font\": \"Menlo\","
                          " \"meters\": false},"
                          " \"tab_bar\": {\"show_nav_history_buttons\": false,"
                          " \"show_tab_bar_buttons\": false},"
                          " \"terminal\": {\"font\": \"Iosevka\", \"font_size\": 2,"
                          " \"line_height\": 1.2},"
                          " \"active_pane_modifiers\": {\"border_size\": 2,"
                          " \"inactive_opacity\": 0},"
                          " \"ui\": {\"border_width\": 0},"
                          " \"wrap_guides\": [80, 0, 120, \"x\"],"
                          " \"current_line_highlight\": \"gutter\"}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.tab_font.font), S("Inter"));
    CHECK(s.tab_font.size == 48); // clamped
    CHECK(!s.tab_icons && s.tab_git_status);
    CHECK(s.tab_close_button == TAB_CLOSE_ALWAYS && s.tab_indicator == TAB_INDICATOR_BOTTOM);
    CHECK(s.tree_font.size == 12 && s.tree_indent == 40 && !s.tree_indent_guides);
    CHECK(!s.tree_auto_fold && s.tree_sizes);
    CHECK(!s.show_status_bar && !s.status_meters);
    CHECK(!s.tab_nav_buttons && !s.tab_bar_buttons && s.show_tab_bar);
    CHECK_STR(str_from_cstr(s.status_font.font), S("Menlo"));
    CHECK_STR(str_from_cstr(s.terminal_font.font), S("Iosevka"));
    CHECK(s.terminal_font.size == 6 && s.terminal_line_height == 1.2f);
    CHECK(s.active_pane_border == 2 && s.inactive_pane_opacity == 0.2f);
    CHECK(s.border_width == 0);
    CHECK_EQ(s.wrap_guide_count, 2); // only columns from 1 to 1000
    CHECK(s.wrap_guides[0] == 80 && s.wrap_guides[1] == 120);
    CHECK(s.current_line_highlight == LINE_HIGHLIGHT_GUTTER);
    // Unknown names keep what was there; the older boolean still works.
    CHECK(settings_load(&s,
                        S("{\"tabs\": {\"close_button\": \"never\", \"font_size\": 0},"
                          " \"current_line_highlight\": \"some\"}"),
                        a, &err));
    CHECK(s.tab_close_button == TAB_CLOSE_ALWAYS && s.tab_font.size == 0);
    CHECK(s.current_line_highlight == LINE_HIGHLIGHT_GUTTER);
    CHECK(settings_load(&s, S("{\"highlight_current_line\": true}"), a, &err));
    CHECK(s.current_line_highlight == LINE_HIGHLIGHT_ALL);
    CHECK(settings_load(&s, S("{\"highlight_current_line\": false}"), a, &err));
    CHECK(s.current_line_highlight == LINE_HIGHLIGHT_GUTTER);
    CHECK(settings_load(&s,
                        S("{\"highlight_current_line\": false,"
                          " \"current_line_highlight\": \"none\"}"),
                        a, &err));
    CHECK(s.current_line_highlight == LINE_HIGHLIGHT_NONE);
    CHECK(settings_load(&s, S("{\"wrap_guides\": []}"), a, &err));
    CHECK_EQ(s.wrap_guide_count, 0);
    arena_free(a);
}

static Str settings_text(Arena *a, const Settings *s); // below, with the other writers

TEST(config_settings_large_files) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK_EQ(s.large_files.background_kb, 2048);
    CHECK_EQ(s.large_files.plain_kb, 16384);
    CHECK_EQ(s.large_files.read_only_kb, 1048576);
    CHECK(settings_load(&s,
                        S("{\"large_files\": {\"background_kb\": 64, \"plain_kb\": 512,"
                          " \"read_only_kb\": 9000}}"),
                        a, &err));
    CHECK_EQ(s.large_files.background_kb, 64);
    CHECK_EQ(s.large_files.plain_kb, 512);
    CHECK_EQ(s.large_files.read_only_kb, 9000);
    // Clamped to 1 KB .. 4 GB; a value of the wrong type, or a key left out, keeps the last.
    CHECK(settings_load(&s,
                        S("{\"large_files\": {\"background_kb\": 0, \"plain_kb\": 99999999999,"
                          " \"read_only_kb\": \"big\"}}"),
                        a, &err));
    CHECK_EQ(s.large_files.background_kb, 1);
    CHECK_EQ(s.large_files.plain_kb, LARGE_FILE_KB_MAX);
    CHECK_EQ(s.large_files.read_only_kb, 9000);
    CHECK(settings_load(&s, S("{\"large_files\": 3}"), a, &err));
    CHECK_EQ(s.large_files.background_kb, 1);
    CHECK(settings_load(&s, S("{\"large_files\": {\"plain_kb\": 0, \"read_only_kb\": -5}}"), a,
                        &err));
    CHECK_EQ(s.large_files.plain_kb, 1);
    CHECK_EQ(s.large_files.read_only_kb, 1);
    // Written as they are, and read back.
    s.large_files = (LargeFileSettings){.background_kb = 7, .plain_kb = 70, .read_only_kb = 700};
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, settings_text(a, &s), a, &err));
    CHECK_EQ(back.large_files.background_kb, 7);
    CHECK_EQ(back.large_files.plain_kb, 70);
    CHECK_EQ(back.large_files.read_only_kb, 700);
    arena_free(a);
}

// Each limit is a size in KB the file reaches: at it, not only past it.
TEST(config_large_file_thresholds) {
    Settings s;
    settings_default(&s);
    const LargeFileSettings *l = &s.large_files;
    CHECK(!large_file_background(l, 2048 * 1024 - 1));
    CHECK(large_file_background(l, 2048 * 1024));
    CHECK_EQ(large_file_flags(l, 16384 * 1024 - 1), 0);
    CHECK_EQ(large_file_flags(l, 16384 * 1024), LARGE_FILE_PLAIN);
    CHECK_EQ(large_file_flags(l, 1048576ull * 1024 - 1), LARGE_FILE_PLAIN);
    CHECK_EQ(large_file_flags(l, 1048576ull * 1024), LARGE_FILE_PLAIN | LARGE_FILE_READ_ONLY);
    // The limits are independent: read-only below the size that turns syntax off.
    s.large_files = (LargeFileSettings){.background_kb = 1, .plain_kb = 8, .read_only_kb = 4};
    CHECK(!large_file_background(l, 1023));
    CHECK(large_file_background(l, 1024));
    CHECK_EQ(large_file_flags(l, 4095), 0);
    CHECK_EQ(large_file_flags(l, 4096), LARGE_FILE_READ_ONLY);
    CHECK_EQ(large_file_flags(l, 8192), LARGE_FILE_PLAIN | LARGE_FILE_READ_ONLY);
    // The largest limit is past anything a buffer holds: never reached by a file that opens.
    s.large_files.plain_kb = LARGE_FILE_KB_MAX;
    CHECK(!(large_file_flags(l, UINT32_MAX) & LARGE_FILE_PLAIN));
}

// The gutter, scrolling, the scroll bars, the tabs' cross and terminals.
TEST(config_settings_gutter_scroll) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.line_numbers && !s.relative_line_numbers && s.min_line_number_digits == 3);
    CHECK(s.gutter_folds && s.gutter_runnables && s.git_gutter);
    CHECK(s.vertical_scroll_margin == 3 && s.horizontal_scroll_margin == 4);
    CHECK(s.scroll_beyond_last_line == SCROLL_BEYOND_ONE_PAGE);
    CHECK(s.scrollbar_show == SCROLLBAR_AUTO && s.show_tab_bar && s.scrollbar_git_diff);
    CHECK(s.tab_close_position == TAB_CLOSE_RIGHT);
    CHECK(s.terminal_cursor == TERM_CURSOR_BLOCK && s.terminal_scrollback == 10000);
    CHECK(settings_load(&s,
                        S("{\"relative_line_numbers\": true, \"line_numbers\": true,"
                          " \"gutter\": {\"line_numbers\": false, \"folds\": false,"
                          " \"runnables\": false, \"min_line_number_digits\": 40},"
                          " \"git\": {\"git_gutter\": \"hide\"},"
                          " \"vertical_scroll_margin\": 99, \"horizontal_scroll_margin\": 7,"
                          " \"scroll_beyond_last_line\": \"off\","
                          " \"scrollbar\": {\"show\": \"never\", \"git_diff\": false},"
                          " \"tab_bar\": {\"show\": false},"
                          " \"tabs\": {\"close_position\": \"left\"},"
                          " \"terminal\": {\"cursor_shape\": \"hollow\","
                          " \"max_scroll_history_lines\": 500000}}"),
                        a, &err));
    CHECK(s.relative_line_numbers && !s.line_numbers); // "gutter" wins
    CHECK(!s.gutter_folds && !s.gutter_runnables && !s.git_gutter);
    CHECK_EQ(s.min_line_number_digits, 10); // clamped
    CHECK(s.vertical_scroll_margin == 32 && s.horizontal_scroll_margin == 7);
    CHECK(s.scroll_beyond_last_line == SCROLL_BEYOND_OFF);
    CHECK(s.scrollbar_show == SCROLLBAR_NEVER && !s.show_tab_bar && !s.scrollbar_git_diff);
    CHECK(s.tab_close_position == TAB_CLOSE_LEFT);
    CHECK(s.terminal_cursor == TERM_CURSOR_HOLLOW && s.terminal_scrollback == 100000);
    // The other values; unknown names keep what was there.
    CHECK(settings_load(&s,
                        S("{\"scrollbar\": {\"show\": \"always\"},"
                          " \"scroll_beyond_last_line\": \"vertical_scroll_margin\","
                          " \"git\": {\"git_gutter\": \"tracked_files\"},"
                          " \"tabs\": {\"close_position\": \"middle\"},"
                          " \"terminal\": {\"cursor_shape\": \"star\"}}"),
                        a, &err));
    CHECK(s.scrollbar_show == SCROLLBAR_ALWAYS && s.git_gutter && !s.scrollbar_git_diff);
    CHECK(s.scroll_beyond_last_line == SCROLL_BEYOND_MARGIN);
    CHECK(settings_load(&s, S("{\"scrollbar\": {\"show\": \"system\"}}"), a, &err));
    CHECK(s.scrollbar_show == SCROLLBAR_AUTO);
    CHECK(s.tab_close_position == TAB_CLOSE_LEFT && s.terminal_cursor == TERM_CURSOR_HOLLOW);
    arena_free(a);
}

// "theme" by name, or a light and a dark one chosen by a mode.
TEST(config_settings_theme_mode) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.theme_mode == THEME_MODE_FIXED);
    CHECK_STR(str_from_cstr(settings_theme_name(&s, false)), S("wye-dark"));
    CHECK(settings_load(&s, S("{\"theme\": {\"dark\": \"night\"}}"), a, &err));
    CHECK(s.theme_mode == THEME_MODE_SYSTEM); // the default mode
    CHECK_STR(str_from_cstr(settings_theme_name(&s, true)), S("night"));
    CHECK_STR(str_from_cstr(settings_theme_name(&s, false)), S("wye-light"));
    CHECK(settings_load(&s, S("{\"theme\": {\"mode\": \"light\", \"light\": \"day\"}}"), a, &err));
    CHECK(s.theme_mode == THEME_MODE_LIGHT);
    CHECK_STR(str_from_cstr(settings_theme_name(&s, true)), S("day"));
    CHECK(settings_load(&s, S("{\"theme\": {\"mode\": \"dark\"}}"), a, &err));
    CHECK_STR(str_from_cstr(settings_theme_name(&s, false)), S("night"));
    // A name again: the mode goes.
    CHECK(settings_load(&s, S("{\"theme\": \"solar\"}"), a, &err));
    CHECK(s.theme_mode == THEME_MODE_FIXED);
    CHECK_STR(str_from_cstr(settings_theme_name(&s, true)), S("solar"));
    arena_free(a);
}

// The interface's text is brighter than the code's in wye-dark; elsewhere the same.
TEST(config_theme_ui_text) {
    Arena *a = arena_new(0);
    Str err = {0};
    ThemeSpec t;
    CHECK(theme_builtin(&t, S("wye-dark")));
    CHECK_EQ(t.colors[THEME_ui_text], 0xdce0e5ffu);
    CHECK_EQ(t.colors[THEME_text], 0xacb2beffu);
    CHECK_EQ(t.colors[THEME_tab_active_text], 0xdce0e5ffu);
    CHECK(theme_builtin(&t, S("wye-light")));
    CHECK_EQ(t.colors[THEME_ui_text], t.colors[THEME_text]);
    CHECK(theme_builtin(&t, S("gruvbox-dark")));
    CHECK_EQ(t.colors[THEME_ui_text], t.colors[THEME_text]);
    CHECK_EQ(t.colors[THEME_tab_active_text], t.colors[THEME_text]);
    // A theme file starts from wye-dark but derives from its own colors.
    CHECK(theme_builtin(&t, S("wye-dark")));
    CHECK(theme_load(&t, S("{\"colors\": {\"text\": \"#101010\"}}"), a, &err));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_ui_text], 0x101010ffu);
    CHECK_EQ(t.colors[THEME_tab_active_text], 0x101010ffu);
    // Whatever derived color the theme it starts from names.
    CHECK(theme_builtin(&t, S("wye-dark")));
    JsonValue *bar = json_parse(a, S("{\"tab_bar\": \"#303030\"}"), NULL);
    CHECK(theme_apply_overrides(&t, bar, S("wye-dark"), a, &err));
    CHECK(theme_load(&t, S("{\"colors\": {\"tab_inactive\": \"#404040\"}}"), a, &err));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_tab_bar], 0x404040ffu);
    // An override of text keeps wye-dark's own interface text, which the theme names.
    CHECK(theme_builtin(&t, S("wye-dark")));
    JsonValue *over = json_parse(a, S("{\"text\": \"#202020\"}"), NULL);
    CHECK(theme_apply_overrides(&t, over, S("wye-dark"), a, &err));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_ui_text], 0xdce0e5ffu);
    arena_free(a);
}

// A derived color follows the color it comes from until the theme names it.
TEST(config_theme_derived) {
    Arena *a = arena_new(0);
    Str err = {0};
    ThemeSpec t;
    CHECK(theme_builtin(&t, S("wye-dark")));
    CHECK_EQ(t.colors[THEME_tab_bar], t.colors[THEME_tab_inactive]);
    CHECK_EQ(t.colors[THEME_pane_divider], t.colors[THEME_panel_border]);
    CHECK_EQ(t.colors[THEME_terminal_ansi_bright_red], t.colors[THEME_bad]);
    // The bars of the blame column fade as lines get older.
    for (u32 i = THEME_blame_day; i <= THEME_blame_older; i++) {
        CHECK_EQ(theme_color_parent(i), THEME_accent);
        CHECK_EQ(t.colors[i] >> 8, t.colors[THEME_accent] >> 8);
        if (i > THEME_blame_day) CHECK((t.colors[i] & 0xff) < (t.colors[i - 1] & 0xff));
    }
    // At 75% of the parent's opacity.
    CHECK_EQ(t.colors[THEME_whitespace] >> 8, t.colors[THEME_dim] >> 8);
    CHECK_EQ(t.colors[THEME_whitespace] & 0xff, 0xffu * 75 / 100);
    CHECK_EQ(theme_color_parent(THEME_tab_bar), THEME_tab_inactive);
    CHECK_EQ(theme_color_parent(THEME_background), THEME_COLOR_COUNT);
    // A theme that changes a parent changes its children, but not what it names itself.
    CHECK(theme_load(&t,
                     S("{\"colors\": {\"panel_border\": \"#010203\", \"bad\": \"#ff0000\","
                       " \"sidebar_border\": \"#0a0b0c\"}}"),
                     a, &err));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_pane_divider], 0x010203ffu);
    CHECK_EQ(t.colors[THEME_popup_border], 0x010203ffu);
    CHECK_EQ(t.colors[THEME_sidebar_border], 0x0a0b0cffu);
    CHECK_EQ(t.colors[THEME_terminal_ansi_red], 0xff0000ffu);
    CHECK_EQ(t.colors[THEME_terminal_ansi_bright_red], 0xff0000ffu);
    // An override of a derived color by name, through a chain.
    JsonValue *over = json_parse(a, S("{\"terminal_ansi_red\": \"#00ff00\"}"), NULL);
    CHECK(theme_apply_overrides(&t, over, S("wye-dark"), a, &err));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_terminal_ansi_red], 0x00ff00ffu);
    CHECK_EQ(t.colors[THEME_terminal_ansi_bright_red], 0x00ff00ffu);
    CHECK_STR(str_from_cstr(theme_color_name(THEME_tab_bar)), S("tab_bar"));
    arena_free(a);
}

// WCAG's relative luminance of a 0xRRGGBBAA color, opacity left out.
static double theme_luminance(u32 c) {
    double v[3];
    for (int i = 0; i < 3; i++) {
        double x = ((c >> (24 - 8 * i)) & 0xff) / 255.0;
        v[i] = x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2];
}

static double theme_contrast(u32 a, u32 b) {
    double la = theme_luminance(a), lb = theme_luminance(b);
    return (MAX(la, lb) + 0.05) / (MIN(la, lb) + 0.05);
}

// The themes modelled on tuicr's: each one is found by its name, the names are distinct, and
// every one is readable and as light or dark as its name says.
TEST(config_theme_builtins) {
    static const char *const expected[] = {"wye-dark",
                                           "wye-light",
                                           "tuicr-dark",
                                           "tuicr-light",
                                           "ayu-light",
                                           "ayu-mirage",
                                           "onedark",
                                           "github-light",
                                           "github-dark",
                                           "github-dark-colorblind",
                                           "catppuccin-latte",
                                           "catppuccin-frappe",
                                           "catppuccin-macchiato",
                                           "catppuccin-mocha",
                                           "gruvbox-dark",
                                           "gruvbox-light",
                                           "nord-dark",
                                           "nord-light",
                                           "nord-dark-high-contrast",
                                           "nord-light-high-contrast",
                                           "solarized-light",
                                           "solarized-dark",
                                           "tokyo-night-storm",
                                           "tokyo-night-day",
                                           "everforest-dark",
                                           "everforest-light"};
    u32 count = 0;
    while (theme_builtin_name(count)) count++;
    CHECK_EQ(count, ARRAY_LEN(expected));
    for (u32 i = 0; i < count && i < ARRAY_LEN(expected); i++)
        CHECK_STR(str_from_cstr(theme_builtin_name(i)), str_from_cstr(expected[i]));
    for (u32 i = 0; i < count; i++) {
        Str name = str_from_cstr(theme_builtin_name(i));
        for (u32 j = i + 1; j < count; j++)
            CHECK(!str_eq(name, str_from_cstr(theme_builtin_name(j))));
        ThemeSpec t;
        CHECK(theme_builtin(&t, name));
        CHECK_STR(str_from_cstr(t.name), name);
        u32 bg = t.colors[THEME_background];
        bool light = str_ends_with(name, S("light")) || str_eq(name, S("tokyo-night-day")) ||
                     str_eq(name, S("catppuccin-latte")) ||
                     str_eq(name, S("nord-light-high-contrast"));
        CHECK(theme_luminance(bg) > 0.5 == light);
        // WCAG AA for the text; secondary text and comments quieter, but visible.
        CHECK(theme_contrast(t.colors[THEME_text], bg) >= 4.4);
        CHECK(theme_contrast(t.colors[THEME_dim], bg) >= 2.4);
        CHECK(theme_contrast(t.colors[THEME_syn_comment], bg) >= 2.0);
        CHECK(theme_contrast(t.colors[THEME_syn_keyword], bg) >= 2.0);
        // Every color has a value, and those drawn over text let it show through.
        for (u32 k = 0; k < THEME_COLOR_COUNT; k++) CHECK(t.colors[k] & 0xff);
        CHECK_EQ(bg & 0xff, 0xffu);
        CHECK_EQ(t.colors[THEME_text] & 0xff, 0xffu);
        CHECK((t.colors[THEME_selection] & 0xff) < 0xff);
        CHECK((t.colors[THEME_find_match] & 0xff) < 0xff);
        CHECK((t.colors[THEME_line_highlight] & 0xff) < 0xff);
        // Derived colors follow, as in wye-dark.
        CHECK_EQ(t.colors[THEME_tab_bar], t.colors[THEME_tab_inactive]);
        CHECK_EQ(t.colors[THEME_terminal_ansi_magenta], t.colors[THEME_syn_keyword]);
        CHECK(!t.named[THEME_tab_bar]);
        CHECK(t.named[THEME_background]);
    }
    ThemeSpec t;
    CHECK(theme_builtin(&t, S("catppuccin-mocha")));
    CHECK_EQ(t.colors[THEME_background], 0x1e1e2effu);
    CHECK_EQ(t.colors[THEME_syn_keyword], 0xcba6f7ffu);
    CHECK_EQ(t.colors[THEME_accent], 0x89b4faffu);
    CHECK(theme_builtin(&t, S("gruvbox-light")));
    CHECK_EQ(t.colors[THEME_background], 0xf9f5d7ffu);
    CHECK_EQ(t.colors[THEME_bad], 0x9d0006ffu);
    // Colors drawn over others keep the palette's hue at a set opacity, lighter on a dark
    // background than on a light one.
    static const struct {
        const char *theme;
        u32 color, value;
    } translucent[] = {
        {"catppuccin-mocha", THEME_scrollbar, 0x7f849c4c},
        {"catppuccin-mocha", THEME_selection, 0x89b4fa3d},
        {"catppuccin-mocha", THEME_line_highlight, 0x313244bf},
        {"catppuccin-mocha", THEME_find_match, 0x5f5854b3},
        {"catppuccin-mocha", THEME_find_current, 0xfab38766},
        {"catppuccin-mocha", THEME_bracket, 0x7f849c40},
        {"catppuccin-mocha", THEME_prediction_added, 0xa6e3a140},
        {"catppuccin-mocha", THEME_prediction_removed, 0xf38ba840},
        {"catppuccin-mocha", THEME_diff_word_added, 0xa6e3a159},
        {"catppuccin-mocha", THEME_diff_word_removed, 0xf38ba859},
        {"catppuccin-mocha", THEME_graph_dot, 0xffffff17},
        {"catppuccin-latte", THEME_scrollbar, 0x8c8fa159},
        {"catppuccin-latte", THEME_selection, 0x1e66f540},
        {"catppuccin-latte", THEME_line_highlight, 0xccd0dab3},
        {"catppuccin-latte", THEME_find_match, 0xead3b4b3},
        {"catppuccin-latte", THEME_find_current, 0xfe640b80},
        {"catppuccin-latte", THEME_diff_word_added, 0x40a02b4d},
        {"catppuccin-latte", THEME_diff_word_removed, 0xd20f394d},
        {"catppuccin-latte", THEME_graph_dot, 0x0000001f},
    };
    for (usize i = 0; i < ARRAY_LEN(translucent); i++) {
        CHECK(theme_builtin(&t, str_from_cstr(translucent[i].theme)));
        CHECK_EQ(t.colors[translucent[i].color], translucent[i].value);
    }
    // Names are exact.
    CHECK(!theme_builtin(&t, S("Catppuccin-Mocha")));
    CHECK(!theme_builtin(&t, S("catppuccin")));
    CHECK(!theme_builtin(&t, S("")));
}

// theme_overrides by name work for the new themes as for wye-dark.
TEST(config_theme_builtin_overrides) {
    Arena *a = arena_new(0);
    Str err = {0};
    ThemeSpec t;
    CHECK(theme_builtin(&t, S("nord-dark")));
    JsonValue *over = json_parse(
        a, S("{\"nord-dark\": {\"accent\": \"#123456\"}, \"wye-dark\": {\"text\": \"#fff\"}}"),
        NULL);
    u32 text = t.colors[THEME_text];
    CHECK(theme_apply_overrides(&t, over, S("nord-dark"), a, &err));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_accent], 0x123456ffu);
    CHECK_EQ(t.colors[THEME_tab_indicator], 0x123456ffu);
    CHECK_EQ(t.colors[THEME_text], text);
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
    CHECK(!s.review.ignore_whitespace && !s.review.base_branch[0] && !s.review.split);
    CHECK(settings_load(&s,
                        S("{\"review\": {\"base\": \"merge-base\", \"base_branch\": \"develop\","
                          " \"context\": 99, \"word_diff\": false, \"ignore_whitespace\": true,"
                          " \"guide\": true, \"comments\": false, \"layout\": \"split\"}}"),
                        a, &err));
    CHECK(s.review.split);
    // A layout that is neither keeps the one there was.
    CHECK(settings_load(&s, S("{\"review\": {\"layout\": \"sideways\"}}"), a, &err));
    CHECK(s.review.split);
    CHECK(settings_load(&s, S("{\"review\": {\"layout\": \"unified\"}}"), a, &err));
    CHECK(!s.review.split);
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

TEST(config_settings_git) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(!s.git.blame_gutter && !s.git.commit_message_ai && !s.git.sign_off);
    CHECK_EQ(s.git.pull, GIT_PULL_FF_ONLY);
    CHECK_EQ(s.git.hosting, GIT_HOSTING_GITHUB);
    CHECK_STR(str_from_cstr(s.git.hosting_api), S(""));
    CHECK(settings_load(&s, S("{\"git\": {\"hosting\": \"none\"}}"), a, &err));
    CHECK_EQ(s.git.hosting, GIT_HOSTING_NONE);
    CHECK(settings_load(&s,
                        S("{\"git\": {\"blame_gutter\": true, \"commit_message_ai\": true,"
                          " \"sign_off\": true, \"pull\": \"rebase\", \"hosting\": \"github\","
                          " \"hosting_api\": \" https://git.example.com/api/v3/ \"}}"),
                        a, &err));
    CHECK(s.git.blame_gutter && s.git.commit_message_ai && s.git.sign_off && s.git_gutter);
    CHECK_EQ(s.git.pull, GIT_PULL_REBASE);
    CHECK_EQ(s.git.hosting, GIT_HOSTING_GITHUB);
    CHECK_STR(str_from_cstr(s.git.hosting_api), S("https://git.example.com/api/v3"));
    CHECK(settings_load(&s, S("{\"git\": {\"pull\": \"merge\"}}"), a, &err));
    CHECK_EQ(s.git.pull, GIT_PULL_MERGE);
    // GitLab for a host of one's own; Bitbucket has none (bitbucket.org is always its own).
    CHECK(settings_load(&s, S("{\"git\": {\"hosting\": \"gitlab\"}}"), a, &err));
    CHECK_EQ(s.git.hosting, GIT_HOSTING_GITLAB);
    CHECK(settings_load(&s, S("{\"git\": {\"hosting\": \"github\"}}"), a, &err));
    CHECK_EQ(s.git.hosting, GIT_HOSTING_GITHUB);
    // What is not one of the choices, or of the wrong type, keeps what was there.
    CHECK(settings_load(&s,
                        S("{\"git\": {\"pull\": \"force\", \"hosting\": \"bitbucket\","
                          " \"sign_off\": \"yes\", \"hosting_api\": 3}}"),
                        a, &err));
    CHECK_EQ(s.git.pull, GIT_PULL_MERGE);
    CHECK_EQ(s.git.hosting, GIT_HOSTING_GITHUB);
    CHECK(s.git.sign_off);
    CHECK_STR(str_from_cstr(s.git.hosting_api), S("https://git.example.com/api/v3"));
    // The token goes over https, or to this machine: any other address is refused.
    static const char *const refused[] = {
        "http://git.example.com",
        "ftp://git.example.com",
        "git.example.com",
        "http://localhost.evil.io",
        "http://127.0.0.1.evil.io",
        "https://",
        "https://a b.example.com",
        "http://localhostx",
        "https://a\\u007f.example.com",
        "https:///",
        "https://a\\tb",
    };
    for (usize i = 0; i < ARRAY_LEN(refused); i++) {
        Str json = str_fmt(a, "{\"git\": {\"hosting_api\": \"%s\"}}", refused[i]);
        CHECK(settings_load(&s, json, a, &err));
        CHECK_STR(str_from_cstr(s.git.hosting_api), S("https://git.example.com/api/v3"));
    }
    static const char *const taken[] = {"http://127.0.0.1:8080",
                                        "http://localhost:9/api",
                                        "http://localhost",
                                        "https://api.example.com",
                                        "https://x",
                                        "https://example.com/~ada"};
    for (usize i = 0; i < ARRAY_LEN(taken); i++) {
        Str json = str_fmt(a, "{\"git\": {\"hosting_api\": \"%s\"}}", taken[i]);
        CHECK(settings_load(&s, json, a, &err));
        CHECK_STR(str_from_cstr(s.git.hosting_api), str_from_cstr(taken[i]));
    }
    // Bytes above ASCII are not control characters.
    CHECK(settings_load(&s, S("{\"git\": {\"hosting_api\": \"https://a.example/\\u0080\"}}"), a,
                        &err));
    CHECK_STR(str_from_cstr(s.git.hosting_api), S("https://a.example/\xc2\x80"));
    // An address longer than the setting holds is refused rather than cut.
    usize most = sizeof s.git.hosting_api - 1;
    char fits[300], over[300];
    memset(fits, 'a', sizeof fits);
    memset(over, 'b', sizeof over);
    memcpy(fits, "https://", 8);
    memcpy(over, "https://", 8);
    CHECK(settings_load(&s, str_fmt(a, "{\"git\": {\"hosting_api\": \"%.*s\"}}", (int)most, fits),
                        a, &err));
    CHECK_STR(str_from_cstr(s.git.hosting_api), ((Str){fits, most}));
    CHECK(settings_load(
        &s, str_fmt(a, "{\"git\": {\"hosting_api\": \"%.*s\"}}", (int)most + 1, over), a, &err));
    CHECK_STR(str_from_cstr(s.git.hosting_api), ((Str){fits, most}));
    // Empty goes back to the service's own address.
    CHECK(settings_load(&s, S("{\"git\": {\"hosting_api\": \"\"}}"), a, &err));
    CHECK_STR(str_from_cstr(s.git.hosting_api), S(""));
    arena_free(a);
}

TEST(config_settings_compare) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK_EQ(s.compare.layout, COMPARE_UNIFIED);
    CHECK(s.compare.context == 3 && s.compare.word_diff && !s.compare.ignore_whitespace);
    CHECK(settings_load(&s,
                        S("{\"compare\": {\"layout\": \"split\", \"context\": 50,"
                          " \"word_diff\": false, \"ignore_whitespace\": true}}"),
                        a, &err));
    CHECK_EQ(s.compare.layout, COMPARE_SPLIT);
    CHECK_EQ(s.compare.context, 20);
    CHECK(!s.compare.word_diff && s.compare.ignore_whitespace);
    CHECK(
        settings_load(&s, S("{\"compare\": {\"layout\": \"unified\", \"context\": 0}}"), a, &err));
    CHECK_EQ(s.compare.layout, COMPARE_UNIFIED);
    CHECK_EQ(s.compare.context, 0);
    // An unknown layout or a value of the wrong type keeps what was there.
    CHECK(settings_load(&s, S("{\"compare\": {\"layout\": \"sideways\", \"context\": \"x\"}}"), a,
                        &err));
    CHECK_EQ(s.compare.layout, COMPARE_UNIFIED);
    CHECK_EQ(s.compare.context, 0);
    // A file without the key, a key that is not an object, and an object without a layout.
    CHECK(settings_load(&s, S("{\"tab_width\": 4}"), a, &err));
    CHECK(settings_load(&s, S("{\"compare\": 5}"), a, &err));
    CHECK(settings_load(&s, S("{\"compare\": {\"context\": 4}}"), a, &err));
    CHECK_EQ(s.compare.layout, COMPARE_UNIFIED);
    CHECK_EQ(s.compare.context, 4);
    // What is written reads back the same.
    settings_default(&s);
    s.compare.layout = COMPARE_SPLIT;
    s.compare.context = 7;
    s.compare.word_diff = false;
    s.compare.ignore_whitespace = true;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    array_free(&out);
    CHECK_EQ(back.compare.layout, COMPARE_SPLIT);
    CHECK_EQ(back.compare.context, 7);
    CHECK(back.compare.ignore_whitespace && !back.compare.word_diff);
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

TEST(config_settings_file_scan_exclusions) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK_STR(str_from_cstr(s.file_scan_exclusions), S(PROJECT_DEFAULT_EXCLUSIONS));
    // The list replaces the default; what is not a pattern is skipped.
    CHECK(settings_load(&s,
                        S("{\"file_scan_exclusions\": [\"**/.git\", 3, \"\", \"a\\nb\","
                          " \"node_modules/\"]}"),
                        a, &err));
    CHECK_STR(str_from_cstr(s.file_scan_exclusions), S("**/.git\nnode_modules/\n"));
    // Anything but a list keeps the previous value.
    CHECK(settings_load(&s, S("{\"file_scan_exclusions\": \"**/.git\"}"), a, &err));
    CHECK_STR(str_from_cstr(s.file_scan_exclusions), S("**/.git\nnode_modules/\n"));
    CHECK(settings_load(&s, S("{\"file_scan_exclusions\": []}"), a, &err));
    CHECK_STR(str_from_cstr(s.file_scan_exclusions), S(""));
    // Patterns that do not fit are dropped whole, never cut.
    Str many = S("{\"file_scan_exclusions\": [");
    for (int i = 0; i < 400; i++)
        many = str_fmt(a, "%.*s%s\"**/folder-%03d\"", STR_ARG(many), i ? ", " : "", i);
    many = str_fmt(a, "%.*s]}", STR_ARG(many));
    CHECK(settings_load(&s, many, a, &err));
    Str list = str_from_cstr(s.file_scan_exclusions);
    CHECK(list.len > 0 && list.len < sizeof s.file_scan_exclusions);
    CHECK(str_ends_with(list, S("\n")));
    CHECK(str_starts_with(list, S("**/folder-000\n")));
    arena_free(a);
}

TEST(project_scan_inclusions) {
    Arena *a = arena_new(0);
    const char *tmp = getenv("TMPDIR");
    char *base =
        str_cstr(a, str_fmt(a, "%s/wye-include-%d", tmp && *tmp ? tmp : "/tmp", (int)getpid()));
    test_temp_path(base);
    const char *dirs[] = {"", "/.git", "/build", "/build/gen", "/logs", "/src", "/src/.jj"};
    for (usize i = 0; i < ARRAY_LEN(dirs); i++)
        mkdir(str_cstr(a, str_fmt(a, "%s%s", base, dirs[i])), 0755);
    write_file(a, base, ".gitignore", ".env*\nbuild/\nlogs/\n*.o\n.jj/\n");
    write_file(a, base, ".env", "x");
    write_file(a, base, ".env.local", "x");
    write_file(a, base, ".git/HEAD", "x");
    write_file(a, base, "build/a.o", "x");
    write_file(a, base, "build/gen/b.h", "x");
    write_file(a, base, "logs/today.log", "x");
    write_file(a, base, "src/main.c", "x");
    write_file(a, base, "src/.jj/repo", "x");

    // Inclusions bring back what .gitignore hides, at any depth; a folder only
    // when it is included itself, and then each path in it is judged on its
    // own. Exclusions still win.
    ProjectSnapshot *snap = project_scan_folders(base, NULL, 0, S("**/.git\n.jj/\n"),
                                                 S(".env*\n/build\n**/.git\n.jj\n"));
    CHECK(snap != NULL);
    if (!snap) return;
    static const char *want[] = {"build",      "build/gen", "build/gen/b.h", "src",
                                 "src/main.c", ".env",      ".env.local",    ".gitignore"};
    CHECK_EQ(snap->count, ARRAY_LEN(want));
    for (u32 i = 0; i < snap->count && i < ARRAY_LEN(want); i++)
        CHECK_STR(snap->entries[i].path, str_from_cstr(want[i]));
    project_snapshot_free(snap);

    // No inclusions: only .gitignore decides.
    snap = project_scan_folders(base, NULL, 0, S("**/.git\n"), S(""));
    CHECK(snap != NULL);
    if (!snap) return;
    static const char *plain[] = {"src", "src/main.c", ".gitignore"};
    CHECK_EQ(snap->count, ARRAY_LEN(plain));
    for (u32 i = 0; i < snap->count && i < ARRAY_LEN(plain); i++)
        CHECK_STR(snap->entries[i].path, str_from_cstr(plain[i]));
    project_snapshot_free(snap);

    char *cmd = str_cstr(a, str_fmt(a, "rm -rf '%s'", base));
    CHECK_EQ(system(cmd), 0);
    arena_free(a);
}

TEST(config_settings_file_scan_inclusions) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK_STR(str_from_cstr(s.file_scan_inclusions), S(""));
    CHECK(settings_load(&s, S("{\"file_scan_inclusions\": [\".env*\", 1, \"build/gen/\"]}"), a,
                        &err));
    CHECK_STR(str_from_cstr(s.file_scan_inclusions), S(".env*\nbuild/gen/\n"));
    CHECK(settings_load(&s, S("{\"file_scan_inclusions\": null}"), a, &err));
    CHECK_STR(str_from_cstr(s.file_scan_inclusions), S(".env*\nbuild/gen/\n"));
    CHECK(settings_load(&s, S("{\"file_scan_inclusions\": []}"), a, &err));
    CHECK_STR(str_from_cstr(s.file_scan_inclusions), S(""));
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
    // A key, a context or an action too long for its field is left out, not cut: an action
    // cut short is another action ("open-project:" with the start of a path).
    km = (Keymap){0};
    CHECK(keymap_load(&km,
                      S("[ {\"bindings\": {\"cmd-1\": "
                        "\"open-project:/Users/someone/projects/a-client/the-backend\", "
                        "\"cmd-2\": \"save\"}} ]"),
                      a, &err));
    CHECK_EQ(km.len, 1);
    if (km.len == 1) CHECK_STR(str_from_cstr(km.items[0].keys), S("cmd-2"));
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
    // written directly in it. Only the active theme's part applies.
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
    // Features past the room there is are left out whole, never cut inside a number.
    {
        ByteBuf json = {0};
        array_append(&json, "{\"font_features\": {", 19);
        for (int i = 0; i < 40; i++) {
            char one[48];
            // The first two are longer, so that one starts 17 bytes before the end.
            int len = snprintf(one, sizeof one, "%s\"c%03d\": 1000000000000%s", i ? "," : "", i,
                               i < 2 ? "000000" : "");
            array_append(&json, one, (usize)len);
        }
        array_append(&json, "}}", 2);
        Settings many;
        settings_default(&many);
        CHECK(settings_load(&many, (Str){(const char *)json.items, json.len}, a, &err));
        usize len = strlen(many.font_features);
        CHECK(len > 100 && len >= 13);
        if (len >= 13) CHECK_STR(str_from_cstr(many.font_features + len - 13), S("1000000000000"));
        array_free(&json);
    }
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

// The settings as settings_write gives them, in an object of their own.
static Str settings_text(Arena *a, const Settings *s) {
    ByteBuf out = {0};
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_object(&w);
    settings_write(&w, s);
    json_end_object(&w);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

TEST(config_settings_write_reads_back_the_example) {
    Arena *a = arena_new(0);
    Str json, err = {0};
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/documentation/settings.example.jsonc", &json));
    Settings first, second;
    settings_default(&first);
    CHECK(settings_load(&first, json, a, &err));
    Str text = settings_text(a, &first);
    settings_default(&second);
    CHECK(settings_load(&second, text, a, &err));
    CHECK(memcmp(&first, &second, sizeof first) == 0);
    CHECK_STR(settings_text(a, &second), text);
    arena_free(a);
}

TEST(config_settings_write_defaults_put_everything_back) {
    Arena *a = arena_new(0);
    Str json, err = {0};
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/documentation/settings.example.jsonc", &json));
    Settings d, s;
    settings_default(&d);
    settings_default(&s);
    CHECK(settings_load(&s, json, a, &err));
    // And what the example leaves at its default: a theme by mode, panels moved, sizes.
    CHECK(settings_load(&s,
                        S("{\"theme\": {\"mode\": \"dark\"}, \"ui_font_size\": 20,"
                          " \"panel_positions\": {\"terminal\": \"top\"},"
                          " \"git\": {\"git_gutter\": \"hide\"},"
                          " \"scrollbar\": {\"show\": \"never\", \"git_diff\": false},"
                          " \"line_height\": \"compact\", \"wrap_guides\": [72]}"),
                        a, &err));
    Str defaults = settings_text(a, &d);
    CHECK(!str_eq(settings_text(a, &s), defaults));
    CHECK(settings_load(&s, defaults, a, &err));
    CHECK_STR(settings_text(a, &s), defaults);
    CHECK_EQ(s.theme_mode, THEME_MODE_FIXED);
    CHECK_EQ(s.panel_dock[PANEL_TERMINAL], DOCK_DEFAULT);
    CHECK(s.ui_font_size == 0 && s.line_height == 0 && s.wrap_guide_count == 0);
    CHECK(s.git_gutter && s.scrollbar_show == SCROLLBAR_AUTO && s.scrollbar_git_diff);
    arena_free(a);
}

// The keys of settings.json that other modules read and write.
static const char *const k_other_settings[] = {
    "languages", "theme_overrides",  "lsp",         "collab", "ai",          "inline_completions",
    "voice",     "edit_predictions", "mcp_servers", "agents", "data_sources"};

static bool other_settings_key(Str key) {
    for (usize i = 0; i < ARRAY_LEN(k_other_settings); i++)
        if (str_eq(key, str_from_cstr(k_other_settings[i]))) return true;
    return false;
}

// Every key of `want` is in `have`, at any depth, but under an object `have` writes empty: a
// map of names the person chooses.
static bool keys_present(Arena *a, const JsonValue *want, const JsonValue *have, Str path) {
    if (want->type != JSON_OBJECT || have->type != JSON_OBJECT || !have->member_count) return true;
    bool ok = true;
    for (u32 i = 0; i < want->member_count; i++) {
        Str key = want->members[i].key;
        Str at = path.len ? str_fmt(a, "%.*s.%.*s", STR_ARG(path), STR_ARG(key)) : key;
        if (!path.len && other_settings_key(key)) continue;
        const JsonValue *got = NULL;
        for (u32 k = 0; k < have->member_count && !got; k++)
            if (str_eq(have->members[k].key, key)) got = have->members[k].value;
        if (!got) {
            fprintf(stderr, "settings_write leaves out \"%.*s\"\n", STR_ARG(at));
            ok = false;
        } else if (!keys_present(a, want->members[i].value, got, at)) {
            ok = false;
        }
    }
    return ok;
}

TEST(config_settings_write_has_every_key_of_the_example) {
    Arena *a = arena_new(0);
    Str json, err = {0};
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/documentation/settings.example.jsonc", &json));
    JsonValue *example = json_parse(a, json, &err);
    Settings d;
    settings_default(&d);
    JsonValue *written = json_parse(a, settings_text(a, &d), &err);
    CHECK(example && written);
    if (example && written) CHECK(keys_present(a, example, written, S("")));
    // And nothing the other modules own.
    for (u32 i = 0; written && i < written->member_count; i++)
        CHECK(!other_settings_key(written->members[i].key));
    arena_free(a);
}

TEST(config_settings_write_default_values) {
    Arena *a = arena_new(0);
    Settings d;
    settings_default(&d);
    JsonValue *v = json_parse(a, settings_text(a, &d), NULL);
    CHECK(v != NULL);
    CHECK_EQ(json_int(json_get(v, "font_size"), 0), 13);
    CHECK_STR(json_str(json_get(v, "line_height"), S("")), S("comfortable"));
    CHECK(json_num(json_path(v, "cursor.width"), 0) == 1.5);
    CHECK(json_num(json_path(v, "keystrokes.fade_duration"), 0) == 0.2);
    CHECK_STR(json_str(json_path(v, "keystrokes.background"), S("")), S("#000000cc"));
    CHECK_STR(json_str(json_path(v, "keystrokes.text"), S("")), S("#ffffff")); // opaque
    CHECK_STR(json_str(json_path(v, "panel_positions.terminal"), S("")), S("default"));
    CHECK_STR(json_str(json_get(v, "theme"), S("")), S("wye-dark"));
    CHECK_EQ(json_get(v, "file_scan_exclusions")->item_count, 11);
    CHECK_EQ(json_path(v, "containers.mask_env")->item_count, 8);
    arena_free(a);
}

TEST(config_settings_ui_font_size_zero_follows_the_text) {
    Arena *a = arena_new(0);
    Settings s;
    settings_default(&s);
    Str err = {0};
    CHECK(settings_load(&s, S("{\"ui_font_size\": 3}"), a, &err));
    CHECK(s.ui_font_size == 6); // clamped
    CHECK(settings_load(&s, S("{\"ui_font_size\": 0}"), a, &err));
    CHECK(s.ui_font_size == 0);
    CHECK(settings_load(&s, S("{\"panel_positions\": {\"git\": \"right\"}}"), a, &err));
    CHECK_EQ(s.panel_dock[PANEL_GIT], DOCK_RIGHT);
    CHECK(settings_load(&s, S("{\"panel_positions\": {\"git\": \"default\"}}"), a, &err));
    CHECK_EQ(s.panel_dock[PANEL_GIT], DOCK_DEFAULT);
    arena_free(a);
}

// A value that needs all nine digits of an f32 (the float just above 0.1) is written with them,
// and one that needs few with few.
TEST(config_settings_write_numbers_read_back_exactly) {
    Arena *a = arena_new(0);
    Settings first, second;
    settings_default(&first);
    Str err = {0};
    CHECK(settings_load(
        &first, S("{\"keystrokes\": {\"fade_delay\": 0.100000024, \"margin_x\": 0.1}}"), a, &err));
    CHECK(first.keystrokes.fade_delay > 0.1f);
    Str text = settings_text(a, &first);
    CHECK(str_find(text, S("\"fade_delay\": 0.100000024")) != STR_NPOS);
    CHECK(str_find(text, S("\"margin_x\": 0.1,")) != STR_NPOS);
    settings_default(&second);
    CHECK(settings_load(&second, text, a, &err));
    CHECK(second.keystrokes.fade_delay == first.keystrokes.fade_delay);
    CHECK(memcmp(&first, &second, sizeof first) == 0);
    arena_free(a);
}

// A theme by mode is written as the object it was read from, with both of its themes.
TEST(config_settings_write_theme_by_mode) {
    Arena *a = arena_new(0);
    const char *const modes[] = {"system", "light", "dark"};
    for (usize i = 0; i < ARRAY_LEN(modes); i++) {
        Settings first, second;
        settings_default(&first);
        Str err = {0};
        CHECK(settings_load(&first,
                            str_fmt(a,
                                    "{\"theme\": {\"mode\": \"%s\", \"light\": \"paper\","
                                    " \"dark\": \"night\"}}",
                                    modes[i]),
                            a, &err));
        CHECK_EQ(first.theme_mode, THEME_MODE_SYSTEM + i);
        Str text = settings_text(a, &first);
        CHECK(str_find(text, str_fmt(a, "\"mode\": \"%s\"", modes[i])) != STR_NPOS);
        settings_default(&second);
        CHECK(settings_load(&second, text, a, &err));
        CHECK(memcmp(&first, &second, sizeof first) == 0);
        CHECK_STR(str_from_cstr(second.theme_light), S("paper"));
        CHECK_STR(str_from_cstr(second.theme_dark), S("night"));
    }
    arena_free(a);
}

// Each value of the settings that take a name is written by its name, and read back.
TEST(config_settings_write_names_read_back) {
    Arena *a = arena_new(0);
    const char *const cases[] = {
        "{\"scrollbar\": {\"show\": \"never\"}}",
        "{\"git\": {\"git_gutter\": \"hide\"}}",
        "{\"tabs\": {\"close_button\": \"hidden\", \"close_position\": \"left\", "
        "\"indicator\": \"none\"}}",
        "{\"scroll_beyond_last_line\": \"vertical_scroll_margin\", "
        "\"current_line_highlight\": \"gutter\", \"show_whitespace\": \"trailing\"}",
        "{\"cursor\": \"hollow\", \"terminal\": {\"cursor_shape\": \"underline\"}, "
        "\"sidebar_position\": \"right\", \"panel_positions\": {\"git\": \"bottom\"}}",
        "{\"keystrokes\": {\"mode\": \"all\", \"position\": \"top-right\"}, "
        "\"containers\": {\"actions\": \"project\"}}",
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Settings d, first, second;
        settings_default(&d);
        settings_default(&first);
        Str err = {0};
        CHECK(settings_load(&first, str_from_cstr(cases[i]), a, &err));
        Str text = settings_text(a, &first);
        CHECK(!str_eq(text, settings_text(a, &d)));
        settings_default(&second);
        CHECK(settings_load(&second, text, a, &err));
        CHECK(memcmp(&first, &second, sizeof first) == 0);
    }
    arena_free(a);
}

// --- the display settings added with the minimap, the guides and the previews ----------------

TEST(settings_of_guides_brackets_minimap_and_previews_have_their_defaults) {
    Settings s;
    settings_default(&s);
    CHECK(s.indent_guides && !s.colorize_brackets && !s.inline_diagnostics && s.color_swatches);
    CHECK(s.minimap_show == MINIMAP_ALWAYS && s.preview_tabs && s.markdown_mermaid);
    CHECK(s.scrollbar_diagnostics == SCROLLBAR_DIAG_ALL && s.scrollbar_search_results);
    CHECK(s.window_opacity == 1.0f);
}

TEST(settings_of_guides_brackets_minimap_and_previews_are_read) {
    Arena *a = arena_new(0);
    Settings s;
    Str err = {0};
    settings_default(&s);
    CHECK(settings_load(
        &s,
        S("{\"indent_guides\": {\"enabled\": false}, \"colorize_brackets\": true,"
          " \"diagnostics\": {\"inline\": {\"enabled\": true}},"
          " \"color_swatches\": false, \"minimap\": {\"show\": \"always\"},"
          " \"preview_tabs\": {\"enabled\": false}, \"markdown\": {\"mermaid\": false},"
          " \"scrollbar\": {\"diagnostics\": \"warning\","
          " \"search_results\": false},"
          " \"window\": {\"opacity\": 0.75}}"),
        a, &err));
    CHECK(!s.indent_guides && s.colorize_brackets && s.inline_diagnostics && !s.color_swatches);
    CHECK(s.minimap_show == MINIMAP_ALWAYS && !s.preview_tabs && !s.markdown_mermaid);
    CHECK(s.scrollbar_diagnostics == SCROLLBAR_DIAG_WARNING && !s.scrollbar_search_results);
    CHECK(s.window_opacity == 0.75f);
    // Each name of the diagnostics marked on the scroll bar.
    static const struct {
        const char *json;
        u8 want;
    } k_marked[] = {
        {"{\"scrollbar\": {\"diagnostics\": \"none\"}}", SCROLLBAR_DIAG_NONE},
        {"{\"scrollbar\": {\"diagnostics\": \"error\"}}", SCROLLBAR_DIAG_ERROR},
        {"{\"scrollbar\": {\"diagnostics\": \"information\"}}", SCROLLBAR_DIAG_INFORMATION},
        {"{\"scrollbar\": {\"diagnostics\": \"all\"}}", SCROLLBAR_DIAG_ALL},
    };
    for (usize i = 0; i < ARRAY_LEN(k_marked); i++) {
        CHECK(settings_load(&s, str_from_cstr(k_marked[i].json), a, &err));
        CHECK_EQ(s.scrollbar_diagnostics, k_marked[i].want);
    }
    // What is not one of the values keeps the one there was; an opacity out of range is
    // brought to the nearest allowed.
    CHECK(settings_load(
        &s,
        S("{\"minimap\": {\"show\": \"sometimes\"},"
          " \"scrollbar\": {\"diagnostics\": \"loud\"}, \"window\": {\"opacity\": 0}}"),
        a, &err));
    CHECK(s.minimap_show == MINIMAP_ALWAYS && s.scrollbar_diagnostics == SCROLLBAR_DIAG_ALL);
    CHECK(s.window_opacity == 0.3f);
    CHECK(settings_load(&s, S("{\"window\": {\"opacity\": 7}, \"minimap\": {\"show\": \"never\"}}"),
                        a, &err));
    CHECK(s.window_opacity == 1.0f && s.minimap_show == MINIMAP_NEVER);
    // Keys that are not objects where one is expected change nothing.
    CHECK(settings_load(&s,
                        S("{\"indent_guides\": true, \"minimap\": \"always\","
                          " \"preview_tabs\": true, \"window\": 0.5, \"diagnostics\": true}"),
                        a, &err));
    CHECK(!s.indent_guides && s.minimap_show == MINIMAP_NEVER && !s.preview_tabs);
    CHECK(s.window_opacity == 1.0f && s.inline_diagnostics);
    arena_free(a);
}

// --- autosave, EditorConfig, tags, Emmet and the Problems view ---------------------------------

TEST(settings_of_windows_have_their_defaults) {
    Settings s;
    settings_default(&s);
    CHECK_EQ(s.windows.open_in, WINDOWS_OPEN_EXISTING);
    CHECK_EQ(s.windows.restore, WINDOWS_RESTORE_ALL);
    CHECK_EQ(s.windows.quit_when_last_window_closes, WINDOWS_QUIT_AUTO);
    CHECK(s.windows.single_instance);
    CHECK(s.windows.menu_bar_icon);
}

TEST(settings_of_windows_are_read_and_written_back) {
    Arena *a = arena_new(0);
    Str err = {0};
    static const struct {
        const char *json;
        u8 open_in, restore, quit;
        bool single, icon;
    } cases[] = {
        {"{\"windows\": {\"open_in\": \"new\", \"restore\": \"last\","
         " \"quit_when_last_window_closes\": true, \"single_instance\": false,"
         " \"menu_bar_icon\": false}}",
         WINDOWS_OPEN_NEW, WINDOWS_RESTORE_LAST, WINDOWS_QUIT_YES, false, false},
        {"{\"windows\": {\"open_in\": \"existing\", \"restore\": \"none\","
         " \"quit_when_last_window_closes\": false, \"menu_bar_icon\": true}}",
         WINDOWS_OPEN_EXISTING, WINDOWS_RESTORE_NONE, WINDOWS_QUIT_NO, true, true},
        {"{\"windows\": {\"restore\": \"all\", \"quit_when_last_window_closes\": \"auto\"}}",
         WINDOWS_OPEN_EXISTING, WINDOWS_RESTORE_ALL, WINDOWS_QUIT_AUTO, true, true},
        // What is not one of the values leaves the default.
        {"{\"windows\": {\"open_in\": \"tab\", \"restore\": 3,"
         " \"quit_when_last_window_closes\": \"never\", \"single_instance\": \"no\","
         " \"menu_bar_icon\": \"no\"}}",
         WINDOWS_OPEN_EXISTING, WINDOWS_RESTORE_ALL, WINDOWS_QUIT_AUTO, true, true},
        {"{\"windows\": \"new\"}", WINDOWS_OPEN_EXISTING, WINDOWS_RESTORE_ALL, WINDOWS_QUIT_AUTO,
         true, true},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        Settings s, back;
        settings_default(&s);
        CHECK(settings_load(&s, str_from_cstr(cases[i].json), a, &err));
        CHECK_EQ(s.windows.open_in, cases[i].open_in);
        CHECK_EQ(s.windows.restore, cases[i].restore);
        CHECK_EQ(s.windows.quit_when_last_window_closes, cases[i].quit);
        CHECK_EQ(s.windows.single_instance, cases[i].single);
        CHECK_EQ(s.windows.menu_bar_icon, cases[i].icon);
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        settings_write(&w, &s);
        json_end_object(&w);
        settings_default(&back);
        // Read over the opposite of each, so that the writer is seen to say every key.
        back.windows.open_in = !s.windows.open_in;
        back.windows.restore = WINDOWS_RESTORE_ALL + (s.windows.restore == WINDOWS_RESTORE_ALL);
        back.windows.quit_when_last_window_closes =
            WINDOWS_QUIT_AUTO + (s.windows.quit_when_last_window_closes == WINDOWS_QUIT_AUTO);
        back.windows.single_instance = !s.windows.single_instance;
        back.windows.menu_bar_icon = !s.windows.menu_bar_icon;
        CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
        CHECK_EQ(back.windows.open_in, s.windows.open_in);
        CHECK_EQ(back.windows.restore, s.windows.restore);
        CHECK_EQ(back.windows.quit_when_last_window_closes, s.windows.quit_when_last_window_closes);
        CHECK_EQ(back.windows.single_instance, s.windows.single_instance);
        CHECK_EQ(back.windows.menu_bar_icon, s.windows.menu_bar_icon);
        array_free(&out);
    }
    arena_free(a);
}

TEST(settings_hot_exit_is_on_by_default_and_read_and_written_back) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.hot_exit);
    CHECK(settings_load(&s, S("{\"hot_exit\": false}"), a, &err));
    CHECK(!s.hot_exit);
    // What is not a boolean, and a file that does not say, leave the value.
    CHECK(settings_load(&s, S("{\"hot_exit\": \"yes\"}"), a, &err));
    CHECK(!s.hot_exit);
    CHECK(settings_load(&s, S("{}"), a, &err));
    CHECK(!s.hot_exit);
    CHECK(settings_load(&s, S("{\"hot_exit\": true}"), a, &err));
    CHECK(s.hot_exit);
    for (int on = 0; on < 2; on++) {
        Settings back;
        settings_default(&s);
        s.hot_exit = on;
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        settings_write(&w, &s);
        json_end_object(&w);
        settings_default(&back);
        back.hot_exit = !on;
        CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
        CHECK_EQ(back.hot_exit, s.hot_exit);
        array_free(&out);
    }
    arena_free(a);
}

TEST(settings_of_autosave_and_tags_have_their_defaults) {
    Settings s;
    settings_default(&s);
    CHECK(s.autosave == AUTOSAVE_OFF);
    CHECK_EQ(s.autosave_delay_ms, 1000);
    CHECK(s.editorconfig && s.auto_close_tags && s.linked_edits && s.emmet_tab);
    CHECK(s.problems_include_warnings);
}

TEST(settings_of_autosave_are_read_as_zed_writes_them) {
    Arena *a = arena_new(0);
    Str err = {0};
    static const struct {
        const char *json;
        u8 mode;
        u32 delay;
    } cases[] = {
        {"{\"autosave\": \"on_focus_change\"}", AUTOSAVE_ON_FOCUS_CHANGE, 1000},
        {"{\"autosave\": \"on_window_change\"}", AUTOSAVE_ON_WINDOW_CHANGE, 1000},
        {"{\"autosave\": \"after_delay\"}", AUTOSAVE_AFTER_DELAY, 1000},
        {"{\"autosave\": {\"after_delay\": {\"milliseconds\": 250}}}", AUTOSAVE_AFTER_DELAY, 250},
        {"{\"autosave\": {\"after_delay\": {}}}", AUTOSAVE_AFTER_DELAY, 1000},
        {"{\"autosave\": {\"after_delay\": {\"milliseconds\": 1}}}", AUTOSAVE_AFTER_DELAY,
         AUTOSAVE_DELAY_MIN_MS},
        {"{\"autosave\": {\"after_delay\": {\"milliseconds\": 99999999}}}", AUTOSAVE_AFTER_DELAY,
         AUTOSAVE_DELAY_MAX_MS},
        {"{\"autosave\": \"sometimes\"}", AUTOSAVE_OFF, 1000},
        {"{\"autosave\": {\"other\": 1}}", AUTOSAVE_OFF, 1000},
        {"{\"autosave\": 3}", AUTOSAVE_OFF, 1000},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        Settings s;
        settings_default(&s);
        CHECK(settings_load(&s, str_from_cstr(cases[i].json), a, &err));
        CHECK_EQ(s.autosave, cases[i].mode);
        CHECK_EQ(s.autosave_delay_ms, cases[i].delay);
    }
    Settings s;
    settings_default(&s);
    CHECK(settings_load(&s,
                        S("{\"editorconfig\": false, \"auto_close_tags\": false,"
                          " \"linked_edits\": false, \"emmet\": {\"expand_with_tab\": false},"
                          " \"diagnostics\": {\"include_warnings\": false}}"),
                        a, &err));
    CHECK(!s.editorconfig && !s.auto_close_tags && !s.linked_edits && !s.emmet_tab);
    CHECK(!s.problems_include_warnings);
    arena_free(a);
}

TEST(settings_of_autosave_are_written_back) {
    Arena *a = arena_new(0);
    Str err = {0};
    for (u8 mode = AUTOSAVE_OFF; mode <= AUTOSAVE_AFTER_DELAY; mode++) {
        Settings s, back;
        settings_default(&s);
        s.autosave = mode;
        if (mode == AUTOSAVE_AFTER_DELAY) s.autosave_delay_ms = 300;
        s.emmet_tab = false;
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        settings_write(&w, &s);
        json_end_object(&w);
        settings_default(&back);
        CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
        CHECK_EQ(back.autosave, mode);
        CHECK_EQ(back.autosave_delay_ms, s.autosave_delay_ms);
        CHECK(!back.emmet_tab);
        array_free(&out);
    }
    arena_free(a);
}

TEST(config_status_meters_tab_buttons_and_tree_diagnostics) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    // The meters, the buttons of the tab bar and the marks of the tree are there.
    CHECK(s.status_meters && s.tab_nav_buttons && s.tab_bar_buttons);
    CHECK_EQ(s.tree_diagnostics, TREE_DIAG_ALL);
    CHECK(settings_load(&s, S("{\"file_tree\": {\"diagnostics\": \"errors\"}}"), a, &err));
    CHECK_EQ(s.tree_diagnostics, TREE_DIAG_ERRORS);
    CHECK(settings_load(&s, S("{\"file_tree\": {\"diagnostics\": \"off\"}}"), a, &err));
    CHECK_EQ(s.tree_diagnostics, TREE_DIAG_OFF);
    // An unknown value keeps the previous one, and so does a key left out.
    CHECK(settings_load(&s, S("{\"file_tree\": {\"diagnostics\": \"loud\"}}"), a, &err));
    CHECK_EQ(s.tree_diagnostics, TREE_DIAG_OFF);
    CHECK(settings_load(&s,
                        S("{\"file_tree\": {\"diagnostics\": \"all\"},"
                          " \"status_bar\": {\"meters\": false},"
                          " \"tab_bar\": {\"show_tab_bar_buttons\": false}}"),
                        a, &err));
    CHECK_EQ(s.tree_diagnostics, TREE_DIAG_ALL);
    CHECK(!s.status_meters && s.tab_nav_buttons && !s.tab_bar_buttons);
    CHECK(settings_load(&s,
                        S("{\"tab_bar\": {\"show_nav_history_buttons\": false},"
                          " \"status_bar\": {\"font_size\": 12}}"),
                        a, &err));
    CHECK(!s.status_meters && !s.tab_nav_buttons && !s.tab_bar_buttons);
    arena_free(a);
}

TEST(config_theme_is_dark_by_its_background) {
    ThemeSpec t;
    CHECK(theme_builtin(&t, S("wye-dark")));
    CHECK(theme_is_dark(&t));
    CHECK(theme_builtin(&t, S("wye-light")));
    CHECK(!theme_is_dark(&t));
    // Half way is light; just under it is dark. The alpha says nothing.
    t.colors[THEME_background] = 0x80808000;
    CHECK(!theme_is_dark(&t));
    t.colors[THEME_background] = 0x7f7f7fff;
    CHECK(theme_is_dark(&t));
    // Green counts for most of what the eye sees as light, blue for the least.
    t.colors[THEME_background] = 0x00ff00ff;
    CHECK(!theme_is_dark(&t));
    t.colors[THEME_background] = 0xff0000ff;
    CHECK(theme_is_dark(&t));
    t.colors[THEME_background] = 0x0000ffff;
    CHECK(theme_is_dark(&t));
    t.colors[THEME_background] = 0xff00ffff;
    CHECK(theme_is_dark(&t));
    t.colors[THEME_background] = 0xffb300ff; // red and green: 54 + 128
    CHECK(!theme_is_dark(&t));
    t.colors[THEME_background] = 0x00b3ffff; // green and blue: 128 + 18
    CHECK(!theme_is_dark(&t));
    t.colors[THEME_background] = 0x0096ffff; // green and blue: 107 + 18
    CHECK(theme_is_dark(&t));
    // At the edge every part of the sum counts: a hair under half way is dark, and the last
    // bit of a channel can be what makes a background light.
    t.colors[THEME_background] = 0x06a85bff; // 0.2126 * 6 + 0.7152 * 168 + 0.0722 * 91 = 127.9994
    CHECK(theme_is_dark(&t));
    t.colors[THEME_background] = 0x009beeff; // 128.04; with 154 of green, 127.32
    CHECK(!theme_is_dark(&t));
    t.colors[THEME_background] = 0x00a2a9ff; // 128.06; with 168 of blue, 127.99
    CHECK(!theme_is_dark(&t));
    // Only the background is looked at.
    t.colors[THEME_background] = 0x000000ff;
    t.colors[THEME_text] = 0xffffffff;
    t.colors[THEME_panel] = 0xffffffff;
    CHECK(theme_is_dark(&t));
}

TEST(config_theme_choices_hold_each_name_once) {
    ThemeChoices list = {0};
    CHECK_EQ(theme_choices_find(&list, S("mine")), 0);
    CHECK(theme_choices_add(&list, S("mine"), THEME_ORIGIN_FILE));
    CHECK(theme_choices_add(&list, S("other"), THEME_ORIGIN_EXTENSION));
    // The first to come keeps the name: it is the one "theme" loads.
    CHECK(!theme_choices_add(&list, S("mine"), THEME_ORIGIN_EXTENSION));
    CHECK_EQ(list.len, 2);
    CHECK_STR(str_from_cstr(list.items[0].name), S("mine"));
    CHECK_EQ(list.items[0].origin, THEME_ORIGIN_FILE);
    CHECK_STR(str_from_cstr(list.items[1].name), S("other"));
    CHECK_EQ(list.items[1].origin, THEME_ORIGIN_EXTENSION);
    CHECK_EQ(theme_choices_find(&list, S("mine")), 0);
    CHECK_EQ(theme_choices_find(&list, S("other")), 1);
    CHECK_EQ(theme_choices_find(&list, S("min")), 2);
    CHECK_EQ(theme_choices_find(&list, S("mine2")), 2);
    // A name the settings cannot hold is left out: empty, 64 bytes or more, or with a NUL.
    CHECK(!theme_choices_add(&list, S(""), THEME_ORIGIN_FILE));
    char name[80];
    memset(name, 'a', sizeof name);
    CHECK(!theme_choices_add(&list, (Str){name, 64}, THEME_ORIGIN_FILE));
    CHECK(!theme_choices_add(&list, (Str){"a\0b", 3}, THEME_ORIGIN_FILE));
    CHECK_EQ(list.len, 2);
    CHECK(theme_choices_add(&list, (Str){name, 63}, THEME_ORIGIN_FILE));
    CHECK_EQ(list.len, 3);
    CHECK_EQ(strlen(list.items[2].name), 63);
    CHECK_EQ(theme_choices_find(&list, (Str){name, 63}), 2);
    array_free(&list);
}

TEST(config_theme_choices_builtin_then_files_by_name) {
    char dir[] = "/tmp/wye-themes-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    // Theme files, one named as a built-in theme, and what is not a theme file.
    static const char *const k_files[] = {"zeta.json",    "alpha.json", "wye-light.json",
                                          ".hidden.json", "notes.txt",  "json",
                                          "Beta.json",    ".json"};
    char path[600];
    for (usize i = 0; i < ARRAY_LEN(k_files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, k_files[i]);
        CHECK(os_write_file(path, S("{}")));
    }
    ThemeChoices list = {0};
    // A file found before the built-in themes are added stays where it is.
    CHECK(theme_choices_add(&list, S("mine"), THEME_ORIGIN_EXTENSION));
    theme_choices_add_builtin(&list);
    u32 builtin = 0;
    while (theme_builtin_name(builtin)) builtin++;
    CHECK_EQ(list.len, builtin + 1);
    CHECK_STR(str_from_cstr(list.items[1].name), S("wye-dark"));
    CHECK_STR(str_from_cstr(list.items[2].name), S("wye-light"));
    for (u32 i = 0; i < builtin; i++) {
        CHECK_STR(str_from_cstr(list.items[i + 1].name), str_from_cstr(theme_builtin_name(i)));
        CHECK_EQ(list.items[i + 1].origin, THEME_ORIGIN_BUILTIN);
    }
    theme_choices_add_files(&list, dir);
    // By name, as strcmp orders them; the built-in one of the same name is the one kept.
    CHECK_EQ(list.len, builtin + 4);
    CHECK_STR(str_from_cstr(list.items[builtin + 1].name), S("Beta"));
    CHECK_STR(str_from_cstr(list.items[builtin + 2].name), S("alpha"));
    CHECK_STR(str_from_cstr(list.items[builtin + 3].name), S("zeta"));
    for (u32 i = builtin + 1; i < list.len; i++) CHECK_EQ(list.items[i].origin, THEME_ORIGIN_FILE);
    CHECK_STR(str_from_cstr(list.items[0].name), S("mine"));
    CHECK_STR(str_from_cstr(list.items[1].name), S("wye-dark"));
    CHECK_EQ(list.items[theme_choices_find(&list, S("wye-light"))].origin, THEME_ORIGIN_BUILTIN);
    // The same folder again, and one that is not there, add nothing.
    theme_choices_add_files(&list, dir);
    snprintf(path, sizeof path, "%s/none", dir);
    theme_choices_add_files(&list, path);
    CHECK_EQ(list.len, builtin + 4);
    array_free(&list);
    // A folder alone gives its files, by name, to an empty list.
    theme_choices_add_files(&list, dir);
    CHECK_EQ(list.len, 4);
    CHECK_STR(str_from_cstr(list.items[0].name), S("Beta"));
    CHECK_STR(str_from_cstr(list.items[3].name), S("zeta"));
    array_free(&list);
    for (usize i = 0; i < ARRAY_LEN(k_files); i++) {
        snprintf(path, sizeof path, "%s/%s", dir, k_files[i]);
        CHECK(os_remove_file(path));
    }
    CHECK(rmdir(dir) == 0);
}

// --- fallback_encoding ---------------------------------------------------------------------

TEST(settings_fallback_encoding_is_a_single_byte_encoding_or_utf8) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK_EQ(s.fallback_encoding, ENCODING_WINDOWS_1252);
    static const struct {
        const char *json;
        Encoding want;
    } cases[] = {
        {"{\"fallback_encoding\": \"iso-8859-1\"}", ENCODING_ISO_8859_1},
        {"{\"fallback_encoding\": \"iso-8859-2\"}", ENCODING_ISO_8859_2},
        {"{\"fallback_encoding\": \"iso-8859-15\"}", ENCODING_ISO_8859_15},
        {"{\"fallback_encoding\": \"windows-1250\"}", ENCODING_WINDOWS_1250},
        {"{\"fallback_encoding\": \"windows-1251\"}", ENCODING_WINDOWS_1251},
        {"{\"fallback_encoding\": \"windows-1252\"}", ENCODING_WINDOWS_1252},
        {"{\"fallback_encoding\": \"mac-roman\"}", ENCODING_MAC_ROMAN},
        {"{\"fallback_encoding\": \"utf-8\"}", ENCODING_UTF8},
        {"{\"fallback_encoding\": \"Latin1\"}", ENCODING_ISO_8859_1},
        // What cannot be one leaves the default.
        {"{\"fallback_encoding\": \"utf-16le\"}", ENCODING_WINDOWS_1252},
        {"{\"fallback_encoding\": \"utf-16be\"}", ENCODING_WINDOWS_1252},
        {"{\"fallback_encoding\": \"klingon\"}", ENCODING_WINDOWS_1252},
        {"{\"fallback_encoding\": 3}", ENCODING_WINDOWS_1252},
        {"{}", ENCODING_WINDOWS_1252},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++) {
        settings_default(&s);
        CHECK(settings_load(&s, str_from_cstr(cases[i].json), a, &err));
        CHECK_EQ(s.fallback_encoding, cases[i].want);
    }
    // A value that cannot be one keeps the one before it, not the default.
    settings_default(&s);
    s.fallback_encoding = ENCODING_MAC_ROMAN;
    CHECK(settings_load(&s, S("{\"fallback_encoding\": \"utf-16le\"}"), a, &err));
    CHECK_EQ(s.fallback_encoding, ENCODING_MAC_ROMAN);
    CHECK(settings_load(&s, S("{\"fallback_encoding\": \"nothing\"}"), a, &err));
    CHECK_EQ(s.fallback_encoding, ENCODING_MAC_ROMAN);
    // Written back as it is read.
    for (u32 e = 0; e < ENCODING_COUNT; e++) {
        if (!encoding_is_single_byte((Encoding)e) && e != ENCODING_UTF8) continue;
        Settings back;
        settings_default(&s);
        s.fallback_encoding = (u8)e;
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        json_begin_object(&w);
        settings_write(&w, &s);
        json_end_object(&w);
        settings_default(&back);
        CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
        CHECK_EQ(back.fallback_encoding, e);
        array_free(&out);
    }
    arena_free(a);
}

// Every value the Settings tab offers for the key is one the file accepts.
TEST(settings_fallback_encoding_values_of_the_schema_are_read) {
    Arena *a = arena_new(0);
    Str err = {0};
    const SettingRow *row = setting_row(SETTING_fallback_encoding);
    u32 count = 0;
    Str name;
    while (setting_value_at(row, count, &name)) {
        Settings s;
        settings_default(&s);
        s.fallback_encoding = ENCODING_COUNT;
        Str json = str_fmt(a, "{\"fallback_encoding\": \"%.*s\"}", STR_ARG(name));
        CHECK(settings_load(&s, json, a, &err));
        CHECK(s.fallback_encoding != ENCODING_COUNT);
        CHECK_STR(str_from_cstr(encoding_name((Encoding)s.fallback_encoding)), name);
        count++;
    }
    CHECK_EQ(count, 8); // the seven single-byte encodings and UTF-8
    arena_free(a);
}

TEST(settings_of_brackets_and_paragraphs) {
    Arena *a = arena_new(0);
    Str err = {0};
    Settings s;
    settings_default(&s);
    CHECK(s.auto_close_brackets);
    CHECK_EQ(s.paragraph_width, 80);
    CHECK(
        settings_load(&s, S("{\"auto_close_brackets\": false, \"paragraph_width\": 72}"), a, &err));
    CHECK(!s.auto_close_brackets);
    CHECK_EQ(s.paragraph_width, 72);
    // Brought within 10..1000; a value of another type keeps the previous one.
    CHECK(settings_load(&s, S("{\"paragraph_width\": 3}"), a, &err));
    CHECK_EQ(s.paragraph_width, 10);
    CHECK(settings_load(&s, S("{\"paragraph_width\": 5000}"), a, &err));
    CHECK_EQ(s.paragraph_width, 1000);
    CHECK(settings_load(&s, S("{\"paragraph_width\": \"wide\", \"auto_close_brackets\": 1}"), a,
                        &err));
    CHECK_EQ(s.paragraph_width, 1000);
    CHECK(!s.auto_close_brackets);
    // Written back, and read again the same.
    s.paragraph_width = 66;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK(!back.auto_close_brackets);
    CHECK_EQ(back.paragraph_width, 66);
    array_free(&out);
    arena_free(a);
}

TEST(settings_hex_editor_bytes_per_row_read_and_clamped) {
    Arena *a = arena_new(0);
    Settings s;
    Str err = {0};
    settings_default(&s);
    CHECK_EQ(s.hex_bytes_per_row, 16);
    CHECK(settings_load(&s, S("{\"hex_editor\": {\"bytes_per_row\": 32}}"), a, &err));
    CHECK_EQ(s.hex_bytes_per_row, 32);
    CHECK(settings_load(&s, S("{\"hex_editor\": {\"bytes_per_row\": 8.7}}"), a, &err));
    CHECK_EQ(s.hex_bytes_per_row, 8);
    CHECK(settings_load(&s, S("{\"hex_editor\": {\"bytes_per_row\": 1}}"), a, &err));
    CHECK_EQ(s.hex_bytes_per_row, 4);
    CHECK(settings_load(&s, S("{\"hex_editor\": {\"bytes_per_row\": 1000}}"), a, &err));
    CHECK_EQ(s.hex_bytes_per_row, 64);
    // Written back as it was read.
    s.hex_bytes_per_row = 24;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK_EQ(back.hex_bytes_per_row, 24);
    array_free(&out);
    arena_free(a);
}

TEST(settings_of_coverage_have_their_defaults_and_are_read) {
    Arena *a = arena_new(0);
    Settings s;
    Str err = {0};
    settings_default(&s);
    CHECK(s.gutter_coverage && s.coverage.show && s.coverage.status_bar && s.coverage.branches);
    CHECK(!s.coverage.highlight_lines && !s.coverage.show_in_tree);
    CHECK_EQ(s.coverage.warn, 80);
    CHECK_EQ(s.coverage.bad, 50);
    CHECK_EQ(s.coverage.stale, COVERAGE_STALE_DIM);
    CHECK_EQ(s.coverage.file_count, 0);
    CHECK_EQ(s.coverage.path_map_count, 0);
    CHECK(settings_load(
        &s,
        S("{\"gutter\": {\"coverage\": false},"
          " \"coverage\": {\"show\": false, \"files\": [\"coverage/lcov.info\", 3, \"\","
          " \" **/coverage.xml \"], \"highlight_lines\": true, \"show_in_tree\": true,"
          " \"status_bar\": false, \"branches\": false,"
          " \"thresholds\": {\"warn\": 150, \"bad\": -4},"
          " \"path_map\": [[\"/home/ci/work/\", \"\"], [\"only one\"], [\"\", \"x\"], [1, 2],"
          " [\"/b/\", \"src/\"]], \"stale\": \"hide\"}}"),
        a, &err));
    CHECK(!s.gutter_coverage && !s.coverage.show && !s.coverage.status_bar);
    CHECK(!s.coverage.branches && s.coverage.highlight_lines && s.coverage.show_in_tree);
    // Thresholds are brought within 0..100.
    CHECK_EQ(s.coverage.warn, 100);
    CHECK_EQ(s.coverage.bad, 0);
    CHECK_EQ(s.coverage.stale, COVERAGE_STALE_HIDE);
    // What is not a path is left out, and blanks around one are dropped.
    CHECK_EQ(s.coverage.file_count, 2);
    CHECK_STR(str_from_cstr(s.coverage.files[0]), S("coverage/lcov.info"));
    CHECK_STR(str_from_cstr(s.coverage.files[1]), S("**/coverage.xml"));
    // A pair is two strings, the first not empty.
    CHECK_EQ(s.coverage.path_map_count, 2);
    CHECK_STR(str_from_cstr(s.coverage.path_map[0][0]), S("/home/ci/work/"));
    CHECK_STR(str_from_cstr(s.coverage.path_map[0][1]), S(""));
    CHECK_STR(str_from_cstr(s.coverage.path_map[1][1]), S("src/"));
    CHECK(settings_load(&s, S("{\"coverage\": {\"stale\": \"show\"}}"), a, &err));
    CHECK_EQ(s.coverage.stale, COVERAGE_STALE_SHOW);
    // An unknown word keeps what was there; the other keys stay as they were.
    CHECK(settings_load(&s, S("{\"coverage\": {\"stale\": \"blink\"}}"), a, &err));
    CHECK_EQ(s.coverage.stale, COVERAGE_STALE_SHOW);
    CHECK_EQ(s.coverage.file_count, 2);
    // What is written reads back the same.
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    settings_write(&w, &s);
    json_end_object(&w);
    Settings back;
    settings_default(&back);
    CHECK(settings_load(&back, (Str){(const char *)out.items, out.len}, a, &err));
    CHECK(!memcmp(&back.coverage, &s.coverage, sizeof s.coverage));
    CHECK_EQ(back.gutter_coverage, s.gutter_coverage);
    array_free(&out);
    // The three colors follow good, bad and warn in a theme that does not name them.
    ThemeSpec t;
    CHECK(theme_builtin(&t, S("wye-dark")));
    theme_resolve(&t);
    CHECK_EQ(t.colors[THEME_coverage_covered], t.colors[THEME_good]);
    CHECK_EQ(t.colors[THEME_coverage_uncovered], t.colors[THEME_bad]);
    CHECK_EQ(t.colors[THEME_coverage_partial], t.colors[THEME_warn]);
    arena_free(a);
}

// A folder is trusted once the list that says so was written, and not when it could not be.
TEST(config_trust_says_when_it_cannot_remember) {
    char dir[] = "/tmp/wye-trust-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    Arena *a = arena_new(0);
    const char *before = getenv("WYE_CONFIG_DIR");
    char *saved = before ? strdup(before) : NULL;
    setenv("WYE_CONFIG_DIR", dir, 1);
    CHECK(!config_is_trusted(S("/p/one")));
    CHECK(config_trust(S("/p/one")));
    CHECK(config_is_trusted(S("/p/one")));
    CHECK(config_is_trusted(S("/p/one/below")));
    CHECK(!config_is_trusted(S("/p/other")));
    CHECK(config_trust(S("/p/one"))); // trusted already: nothing to write

    // A configuration folder that cannot be made: here it is under a file.
    char *file = str_cstr(a, str_fmt(a, "%s/file", dir));
    CHECK(os_write_file(file, S("x")));
    setenv("WYE_CONFIG_DIR", str_cstr(a, str_fmt(a, "%s/under", file)), 1);
    CHECK(!config_trust(S("/p/two")));
    CHECK(!config_is_trusted(S("/p/two")));

    if (saved)
        setenv("WYE_CONFIG_DIR", saved, 1);
    else
        unsetenv("WYE_CONFIG_DIR");
    free(saved);
    os_remove_file(file);
    os_remove_file(str_cstr(a, str_fmt(a, "%s/trusted.json", dir)));
    rmdir(dir);
    arena_free(a);
}
