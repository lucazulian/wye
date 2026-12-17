// The windows of a process and their folders (workspace/windows), and what a second `wye`
// says to the first (net/instance).
#include "test.h"

#include "net/instance.h"
#include "workspace/config.h"
#include "workspace/windows.h"

#include <stdlib.h>
#include <string.h>

TEST(windows_on_one_folder_share_a_project) {
    WindowSet *ws = winset_new();
    u32 a = winset_open(ws, S("/work/app"));
    u32 b = winset_open(ws, S("/work/app"));
    u32 c = winset_open(ws, S("/work/lib"));
    CHECK(a && b && c && a != b && b != c);
    CHECK_EQ(winset_count(ws), 3);
    CHECK_EQ(winset_project_count(ws), 2);
    CHECK_EQ(winset_project(ws, a), winset_project(ws, b));
    CHECK(winset_project(ws, a) != winset_project(ws, c));
    CHECK_EQ(winset_project_windows(ws, winset_project(ws, a)), 2);
    CHECK_EQ(winset_find_project(ws, S("/work/app")), winset_project(ws, a));
    CHECK_EQ(winset_find_project(ws, S("/work/app/")), winset_project(ws, a));
    CHECK_EQ(winset_find_project(ws, S("/work/other")), 0);
    CHECK_STR(winset_root(ws, c), S("/work/lib"));
    winset_free(ws);
}

TEST(windows_project_lives_until_its_last_window_closes) {
    WindowSet *ws = winset_new();
    u32 a = winset_open(ws, S("/work/app"));
    u32 b = winset_open(ws, S("/work/app"));
    u32 project = winset_project(ws, a);
    int kept = 7;
    winset_set_project_user(ws, project, &kept);
    winset_close(ws, a);
    CHECK_EQ(winset_project_windows(ws, project), 1);
    CHECK(winset_project_user(ws, project) == &kept);
    CHECK_EQ(winset_project(ws, a), 0);
    CHECK_STR(winset_root(ws, a), S(""));
    winset_close(ws, b);
    CHECK_EQ(winset_project_count(ws), 0);
    CHECK_EQ(winset_project_windows(ws, project), 0);
    CHECK(winset_project_user(ws, project) == NULL);
    // Closed twice, or never opened: nothing happens.
    winset_close(ws, b);
    winset_close(ws, 99);
    CHECK_EQ(winset_count(ws), 0);
    // A folder opened again is another project: numbers are not given twice.
    u32 again = winset_open(ws, S("/work/app"));
    CHECK(again != a && again != b);
    CHECK(winset_project(ws, again) != project);
    winset_free(ws);
}

TEST(windows_without_a_folder_share_nothing) {
    WindowSet *ws = winset_new();
    u32 a = winset_open(ws, S(""));
    u32 b = winset_open(ws, S(""));
    CHECK(winset_project(ws, a) != winset_project(ws, b));
    CHECK_EQ(winset_project_count(ws), 2);
    CHECK_EQ(winset_find_project(ws, S("")), 0);
    winset_close(ws, a);
    CHECK_EQ(winset_project_count(ws), 1);
    winset_free(ws);
}

TEST(windows_beside_another_share_its_project_with_or_without_a_folder) {
    WindowSet *ws = winset_new();
    u32 a = winset_open(ws, S(""));
    u32 b = winset_open_beside(ws, a);
    CHECK(b && b != a);
    CHECK_EQ(winset_front(ws), b);
    CHECK_EQ(winset_project(ws, a), winset_project(ws, b));
    CHECK_EQ(winset_project_count(ws), 1);
    CHECK_EQ(winset_project_windows(ws, winset_project(ws, a)), 2);
    CHECK_EQ(winset_open_beside(ws, 99), 0);
    CHECK_EQ(winset_count(ws), 2);
    u32 c = winset_open(ws, S("/work/app"));
    u32 d = winset_open_beside(ws, c);
    CHECK_STR(winset_root(ws, d), S("/work/app"));
    // One window joins the project of another: its own goes when it was the last on it.
    u32 e = winset_open(ws, S("/work/lib"));
    u32 lib = winset_project(ws, e);
    winset_join(ws, e, a);
    CHECK_EQ(winset_project(ws, e), winset_project(ws, a));
    CHECK_EQ(winset_project_windows(ws, winset_project(ws, a)), 3);
    CHECK_EQ(winset_project_windows(ws, lib), 0);
    CHECK_EQ(winset_project_count(ws), 2);
    // To the project it shows, or with a window that is not there: nothing.
    winset_join(ws, e, b);
    winset_join(ws, e, 99);
    winset_join(ws, 99, e);
    CHECK_EQ(winset_project_windows(ws, winset_project(ws, a)), 3);
    winset_close(ws, a);
    winset_close(ws, b);
    CHECK_EQ(winset_project_windows(ws, winset_project(ws, e)), 1);
    winset_close(ws, e);
    CHECK_EQ(winset_project_count(ws), 1);
    winset_free(ws);
}

TEST(windows_moved_to_another_folder_change_project) {
    WindowSet *ws = winset_new();
    u32 a = winset_open(ws, S("/work/app"));
    u32 b = winset_open(ws, S(""));
    u32 app = winset_project(ws, a);
    winset_move(ws, b, S("/work/app"));
    CHECK_EQ(winset_project(ws, b), app);
    CHECK_EQ(winset_project_count(ws), 1);
    CHECK_EQ(winset_project_windows(ws, app), 2);
    winset_move(ws, a, S("/work/lib"));
    CHECK_EQ(winset_project_windows(ws, app), 1);
    CHECK_EQ(winset_project_count(ws), 2);
    // To the folder it shows: the same project, kept.
    int kept = 1;
    winset_set_project_user(ws, app, &kept);
    winset_move(ws, b, S("/work/app"));
    CHECK_EQ(winset_project(ws, b), app);
    CHECK(winset_project_user(ws, app) == &kept);
    winset_move(ws, 99, S("/x")); // no such window
    CHECK_EQ(winset_project_count(ws), 2);
    winset_free(ws);
}

TEST(windows_front_is_the_one_used_last_and_cycle_goes_round) {
    WindowSet *ws = winset_new();
    CHECK_EQ(winset_front(ws), 0);
    CHECK_EQ(winset_cycle(ws, 0, 1), 0);
    u32 a = winset_open(ws, S("/a"));
    u32 b = winset_open(ws, S("/b"));
    u32 c = winset_open(ws, S("/a"));
    CHECK_EQ(winset_front(ws), c);
    winset_use(ws, a);
    CHECK_EQ(winset_front(ws), a);
    CHECK_EQ(winset_project_window(ws, winset_project(ws, a)), a);
    winset_use(ws, c);
    CHECK_EQ(winset_project_window(ws, winset_project(ws, a)), c);
    CHECK_EQ(winset_project_window(ws, winset_project(ws, b)), b);
    CHECK_EQ(winset_project_window(ws, 0), 0);
    CHECK_EQ(winset_at(ws, 0), a);
    CHECK_EQ(winset_at(ws, 2), c);
    CHECK_EQ(winset_at(ws, 3), 0);
    CHECK_EQ(winset_cycle(ws, a, 1), b);
    CHECK_EQ(winset_cycle(ws, c, 1), a);
    CHECK_EQ(winset_cycle(ws, a, -1), c);
    CHECK_EQ(winset_cycle(ws, b, -4), a);
    CHECK_EQ(winset_cycle(ws, 99, 1), c); // not a window: the front one
    winset_close(ws, c);
    CHECK_EQ(winset_front(ws), a);
    winset_free(ws);
}

TEST(windows_clean_path_drops_what_names_nothing) {
    Arena *a = arena_new(0);
    static const struct {
        const char *in, *out;
    } cases[] = {
        {"/a/b", "/a/b"},
        {"/a/b/", "/a/b"},
        {"/a//b", "/a/b"},
        {"/a/./b", "/a/b"},
        {"/a/../b", "/b"},
        {"/a/b/..", "/a"},
        {"/..", "/"},
        {"/../a", "/a"},
        {"/", "/"},
        {"///", "/"},
        {"a/b/", "a/b"},
        {"a/..", "."},
        {"../a", "../a"},
        {"../../a", "../../a"},
        {"a/../../b", "../b"},
        {"./a", "a"},
        {".", "."},
        {"", ""},
        {"/a/b/../../c", "/c"},
        {"/a/...", "/a/..."},
        {"/a/..b", "/a/..b"},
        {"/a/b/../c/./d//", "/a/c/d"},
        // ".." after ".." stays, and only ".." is one: a name that starts with a dot, or ends
        // with one, is a name.
        {"../..", "../.."},
        {"../a/..", ".."},
        {"a/b/../..", "."},
        {".a/..", "."},
        {"a./..", "."},
        {"/.a/..", "/"},
        {"/a/.b", "/a/.b"},
        {"/a/b./c", "/a/b./c"},
        {"..a/..", "."},
        {"ab/cd/../ef", "ab/ef"},
        {"../../..", "../../.."},
        {"../../../a/..", "../../.."},
        {"a/../../../b", "../../b"},
        // A name of two bytes that starts with a dot, after "..", is still a name.
        {"../.x/..", ".."},
        {"../../.x/..", "../.."},
        {"../x./..", ".."},
    };
    for (u32 i = 0; i < ARRAY_LEN(cases); i++)
        CHECK_STR(windows_clean_path(a, str_from_cstr(cases[i].in)), str_from_cstr(cases[i].out));
    arena_free(a);
}

// A path is a length, not a string with an end: nothing past its last byte is read.
TEST(windows_clean_path_reads_no_further_than_the_path) {
    Arena *a = arena_new(0);
    static const char *const paths[] = {"/a/b/", "a", "/", "a/..", "..", "./"};
    for (u32 i = 0; i < ARRAY_LEN(paths); i++) {
        usize n = strlen(paths[i]);
        char *exact = malloc(n);
        memcpy(exact, paths[i], n);
        Str clean = windows_clean_path(a, (Str){exact, n});
        CHECK_STR(clean, windows_clean_path(a, str_from_cstr(paths[i])));
        free(exact);
    }
    arena_free(a);
}

TEST(windows_path_inside_stops_at_a_folder_name) {
    CHECK(windows_path_inside(S("/work/app"), S("/work/app")));
    CHECK(windows_path_inside(S("/work/app"), S("/work/app/src/a.c")));
    CHECK(!windows_path_inside(S("/work/app"), S("/work/application/a.c")));
    CHECK(!windows_path_inside(S("/work/app"), S("/work")));
    CHECK(windows_path_inside(S("/"), S("/etc/hosts")));
    CHECK(windows_path_inside(S("/"), S("/")));
    CHECK(!windows_path_inside(S(""), S("/etc/hosts")));
}

TEST(windows_route_a_folder) {
    Arena *arena = arena_new(0);
    WindowSet *ws = winset_new();
    // Nothing open: a new window.
    Route r = winset_route(ws, arena, S("/work/app/"), true, false);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    CHECK_EQ(r.window, 0);
    CHECK_STR(r.root, S("/work/app"));
    CHECK_STR(r.file, S(""));
    u32 a = winset_open(ws, S("/work/app"));
    u32 b = winset_open(ws, S("/work/app"));
    u32 c = winset_open(ws, S("/work/lib"));
    // Open already: the window of it used last comes to the front.
    winset_use(ws, a);
    winset_use(ws, c);
    r = winset_route(ws, arena, S("/work/app"), true, false);
    CHECK_EQ(r.kind, ROUTE_RAISE);
    CHECK_EQ(r.window, a);
    winset_use(ws, b);
    CHECK_EQ(winset_route(ws, arena, S("/work/./app"), true, false).window, b);
    // Asked for in a new window: one more on the same folder.
    r = winset_route(ws, arena, S("/work/app"), true, true);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    CHECK_EQ(r.window, 0);
    CHECK_STR(r.root, S("/work/app"));
    // Not open, and the front window has a folder: a new window.
    r = winset_route(ws, arena, S("/work/other"), true, false);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    // A folder inside an open one is a project of its own.
    r = winset_route(ws, arena, S("/work/app/src"), true, false);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    CHECK_STR(r.root, S("/work/app/src"));
    // The front window has no folder: it takes this one.
    u32 empty = winset_open(ws, S(""));
    r = winset_route(ws, arena, S("/work/other"), true, false);
    CHECK_EQ(r.kind, ROUTE_FOLDER);
    CHECK_EQ(r.window, empty);
    CHECK_STR(r.root, S("/work/other"));
    CHECK_EQ(winset_route(ws, arena, S("/work/other"), true, true).kind, ROUTE_NEW_WINDOW);
    // Unless another is in front.
    winset_use(ws, c);
    CHECK_EQ(winset_route(ws, arena, S("/work/other"), true, false).kind, ROUTE_NEW_WINDOW);
    winset_free(ws);
    arena_free(arena);
}

TEST(windows_route_a_file) {
    Arena *arena = arena_new(0);
    WindowSet *ws = winset_new();
    Route r = winset_route(ws, arena, S("/tmp/note.txt"), false, false);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    CHECK_STR(r.root, S(""));
    CHECK_STR(r.file, S("/tmp/note.txt"));
    u32 app = winset_open(ws, S("/work/app"));
    u32 app2 = winset_open(ws, S("/work/app"));
    u32 inner = winset_open(ws, S("/work/app/vendor"));
    u32 lib = winset_open(ws, S("/work/lib"));
    // Its project's window, the one used last, whichever is in front.
    winset_use(ws, app);
    winset_use(ws, lib);
    r = winset_route(ws, arena, S("/work/app/src/../main.c"), false, false);
    CHECK_EQ(r.kind, ROUTE_FILE);
    CHECK_EQ(r.window, app);
    CHECK_STR(r.root, S("/work/app"));
    CHECK_STR(r.file, S("/work/app/main.c"));
    winset_use(ws, app2);
    winset_use(ws, lib);
    CHECK_EQ(winset_route(ws, arena, S("/work/app/main.c"), false, false).window, app2);
    // Two folders hold it: the longer one.
    r = winset_route(ws, arena, S("/work/app/vendor/x.c"), false, false);
    CHECK_EQ(r.window, inner);
    CHECK_STR(r.root, S("/work/app/vendor"));
    CHECK_EQ(winset_route(ws, arena, S("/work/app/vendored.c"), false, false).window, app2);
    // No project holds it: the front window.
    r = winset_route(ws, arena, S("/tmp/note.txt"), false, false);
    CHECK_EQ(r.kind, ROUTE_FILE);
    CHECK_EQ(r.window, lib);
    CHECK_STR(r.root, S("/work/lib"));
    // In a new window: on its project when it has one, else on no folder.
    r = winset_route(ws, arena, S("/work/app/main.c"), false, true);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    CHECK_EQ(r.window, 0);
    CHECK_STR(r.root, S("/work/app"));
    r = winset_route(ws, arena, S("/tmp/note.txt"), false, true);
    CHECK_EQ(r.kind, ROUTE_NEW_WINDOW);
    CHECK_STR(r.root, S(""));
    winset_free(ws);
    arena_free(arena);
}

TEST(windows_session_is_written_and_read_back) {
    Arena *a = arena_new(0);
    SessionWindow in[3] = {
        {.root = S("/work/app"), .x = 40, .y = -20, .w = 1200, .h = 800, .has_place = true},
        {.root = S(""), .w = 900, .h = 600, .display = 1, .front = true},
        {.root = S("/work/lib"), .x = 5, .y = 6, .w = 640, .h = 480, .has_place = true},
    };
    Str text = windows_session_encode(a, in, 3);
    SessionWindow *out;
    u32 n;
    CHECK(windows_session_decode(a, text, &out, &n));
    CHECK_EQ(n, 3);
    for (u32 i = 0; i < n && i < 3; i++) {
        CHECK_STR(out[i].root, in[i].root);
        CHECK_EQ(out[i].x, in[i].x);
        CHECK_EQ(out[i].y, in[i].y);
        CHECK_EQ(out[i].w, in[i].w);
        CHECK_EQ(out[i].h, in[i].h);
        CHECK_EQ(out[i].display, in[i].display);
        CHECK_EQ(out[i].front, in[i].front);
        CHECK_EQ(out[i].has_place, in[i].has_place);
    }
    arena_free(a);
}

TEST(windows_session_read_keeps_within_bounds) {
    Arena *a = arena_new(0);
    SessionWindow *out;
    u32 n;
    CHECK(!windows_session_decode(a, S(""), &out, &n));
    CHECK(!windows_session_decode(a, S("[]"), &out, &n));
    CHECK(!windows_session_decode(a, S("{\"windows\": 3}"), &out, &n));
    CHECK(!windows_session_decode(a, S("{}"), &out, &n));
    CHECK_EQ(n, 0);
    CHECK(windows_session_decode(a, S("{\"windows\": []}"), &out, &n));
    CHECK_EQ(n, 0);
    Str text = S("{\"windows\": ["
                 "{\"root\": \"/a/../b/\", \"x\": 1e30, \"y\": -1e30, \"width\": 1e30,"
                 " \"height\": 50, \"display\": 9999, \"front\": true},"
                 "7, null, {\"root\": \"relative/path\"}, {\"root\": 5, \"width\": -4,"
                 " \"height\": 300, \"front\": true},"
                 "{\"root\": \"/c\", \"x\": 3, \"width\": 10, \"height\": 20, \"front\": \"yes\"}"
                 "]}");
    CHECK(windows_session_decode(a, text, &out, &n));
    CHECK_EQ(n, 3);
    if (n == 3) {
        CHECK_STR(out[0].root, S("/b"));
        CHECK(out[0].has_place && out[0].front);
        CHECK_EQ(out[0].x, 1000000);
        CHECK_EQ(out[0].y, -1000000);
        CHECK_EQ(out[0].w, 100000);
        CHECK_EQ(out[0].h, 50);
        CHECK_EQ(out[0].display, 255);
        // A root that is not text is no folder; a size with a side missing is none; a second
        // front is dropped.
        CHECK_STR(out[1].root, S(""));
        CHECK_EQ(out[1].w, 0);
        CHECK_EQ(out[1].h, 0);
        CHECK(!out[1].front && !out[1].has_place);
        // x alone is not a place.
        CHECK(!out[2].has_place && !out[2].front);
        CHECK_EQ(out[2].x, 0);
        CHECK_EQ(out[2].w, 10);
        CHECK_EQ(out[2].h, 20);
    }
    // What is not written is nothing: no size, the first display, not in front.
    CHECK(windows_session_decode(a, S("{\"windows\": [{\"root\": \"/a\"}]}"), &out, &n));
    CHECK_EQ(n, 1);
    if (n == 1) {
        CHECK_EQ(out[0].w, 0);
        CHECK_EQ(out[0].h, 0);
        CHECK_EQ(out[0].display, 0);
        CHECK(!out[0].front && !out[0].has_place);
    }
    CHECK(windows_session_decode(
        a, S("{\"windows\": [{\"width\": 1, \"height\": 1, \"display\": -5, \"x\": 0, \"y\": 0}]}"),
        &out, &n));
    if (n == 1) {
        CHECK_EQ(out[0].w, 1);
        CHECK_EQ(out[0].h, 1);
        CHECK_EQ(out[0].display, 0);
        CHECK(out[0].has_place);
    }
    // A size with one side is none, whichever side it is.
    CHECK(
        windows_session_decode(a, S("{\"windows\": [{\"width\": 5}, {\"height\": 5}]}"), &out, &n));
    CHECK_EQ(n, 2);
    for (u32 i = 0; i < n; i++) {
        CHECK_EQ(out[i].w, 0);
        CHECK_EQ(out[i].h, 0);
    }
    // A folder is a path a C string can hold: not too long, and with no zero byte in it.
    char *big = arena_push(a, 4200, 1);
    memset(big, 'x', 4200);
    big[0] = '/';
    for (u32 len = 4095; len <= 4096; len++) {
        ByteBuf one = {0};
        JsonWriter jw = json_writer(&one);
        json_begin_object(&jw);
        json_key(&jw, "windows");
        json_begin_array(&jw);
        json_begin_object(&jw);
        json_key(&jw, "root");
        json_write_str(&jw, (Str){big, len});
        json_end_object(&jw);
        json_end_array(&jw);
        json_end_object(&jw);
        CHECK(windows_session_decode(a, (Str){(const char *)one.items, one.len}, &out, &n));
        CHECK_EQ(n, len == 4095 ? 1 : 0);
        array_free(&one);
    }
    CHECK(windows_session_decode(a, S("{\"windows\": [{\"root\": \"/a\\u0000b\"}]}"), &out, &n));
    CHECK_EQ(n, 0);
    CHECK(windows_session_decode(a, S("{\"windows\": [{\"root\": \"/a\\u0001b\"}]}"), &out, &n));
    CHECK_EQ(n, 1);
    // A longer list is cut.
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "windows");
    json_begin_array(&w);
    for (u32 i = 0; i < WINDOWS_SESSION_MAX + 5; i++) {
        json_begin_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    CHECK(windows_session_decode(a, (Str){(const char *)b.items, b.len}, &out, &n));
    CHECK_EQ(n, WINDOWS_SESSION_MAX);
    array_free(&b);
    arena_free(a);
}

TEST(windows_session_written_has_a_version_and_no_more_than_the_most) {
    Arena *a = arena_new(0);
    SessionWindow many[WINDOWS_SESSION_MAX + 3];
    for (u32 i = 0; i < ARRAY_LEN(many); i++)
        many[i] = (SessionWindow){.root = S("/a"), .w = 4, .h = 3};
    Str text = windows_session_encode(a, many, ARRAY_LEN(many));
    CHECK(str_find(text, S("\"version\": 1")) < text.len);
    u32 roots = 0;
    for (usize i = 0; i + 6 <= text.len; i++) roots += !memcmp(text.ptr + i, "\"root\"", 6);
    CHECK_EQ(roots, WINDOWS_SESSION_MAX);
    arena_free(a);
}

TEST(windows_session_restore_all_last_or_none) {
    SessionWindow list[3] = {
        {.root = S("/a")}, {.root = S("/b"), .front = true}, {.root = S("/c")}};
    SessionWindow copy[3];
    memcpy(copy, list, sizeof copy);
    CHECK_EQ(windows_session_restore(copy, 3, WINDOWS_RESTORE_ALL), 3);
    CHECK_STR(copy[0].root, S("/a"));
    CHECK_EQ(windows_session_restore(copy, 3, WINDOWS_RESTORE_NONE), 0);
    CHECK_EQ(windows_session_restore(copy, 3, WINDOWS_RESTORE_LAST), 1);
    CHECK_STR(copy[0].root, S("/b"));
    CHECK_STR(copy[1].root, S("/b")); // the rest of the list is left as it was
    CHECK_STR(copy[2].root, S("/c"));
    // No front written down: the last of the list.
    memcpy(copy, list, sizeof copy);
    copy[1].front = false;
    CHECK_EQ(windows_session_restore(copy, 3, WINDOWS_RESTORE_LAST), 1);
    CHECK_STR(copy[0].root, S("/c"));
    // The first of the list can be the one in front.
    memcpy(copy, list, sizeof copy);
    copy[0].front = true, copy[1].front = false;
    CHECK_EQ(windows_session_restore(copy, 3, WINDOWS_RESTORE_LAST), 1);
    CHECK_STR(copy[0].root, S("/a"));
    CHECK_EQ(windows_session_restore(copy, 0, WINDOWS_RESTORE_LAST), 0);
    CHECK_EQ(windows_session_restore(copy, 0, WINDOWS_RESTORE_ALL), 0);
}

TEST(instance_request_is_written_and_read_back) {
    Arena *a = arena_new(0);
    Str paths[3] = {S("/work/app"), S("src/main.c"), S("../notes.txt")};
    InstanceRequest in = {.cwd = S("/work/app"), .paths = paths, .path_count = 3, .line = 12};
    InstanceRequest out;
    Str error = S("");
    CHECK(instance_decode(a, instance_encode(a, &in), &out, &error));
    CHECK_STR(out.cwd, S("/work/app"));
    CHECK_EQ(out.path_count, 3);
    if (out.path_count == 3) {
        CHECK_STR(out.paths[0], S("/work/app"));
        CHECK_STR(out.paths[1], S("/work/app/src/main.c"));
        CHECK_STR(out.paths[2], S("/work/app/../notes.txt"));
    }
    CHECK(!out.new_window);
    CHECK_EQ(out.line, 12);
    in.new_window = true;
    in.path_count = 0;
    in.line = 0;
    in.cwd = S("/");
    CHECK(instance_decode(a, instance_encode(a, &in), &out, &error));
    CHECK(out.new_window);
    CHECK_EQ(out.path_count, 0);
    CHECK_EQ(out.line, 0);
    // Joined to the root without a second slash.
    CHECK(instance_decode(a, S("{\"cwd\": \"/\", \"paths\": [\"a\"]}"), &out, &error));
    CHECK_STR(out.paths[0], S("/a"));
    arena_free(a);
}

TEST(instance_request_refuses_what_is_not_one) {
    Arena *a = arena_new(0);
    static const char *const bad[] = {
        "",
        "nonsense",
        "[]",
        "{}",
        "{\"cwd\": 3}",
        "{\"cwd\": \"\"}",
        "{\"cwd\": \"relative\"}",
        "{\"cwd\": \"/a\\u0000b\"}",
        "{\"cwd\": \"/a\", \"paths\": \"x\"}",
        "{\"cwd\": \"/a\", \"paths\": [3]}",
        "{\"cwd\": \"/a\", \"paths\": [\"\"]}",
        "{\"cwd\": \"/a\", \"paths\": [\"x\\u0000y\"]}",
    };
    for (u32 i = 0; i < ARRAY_LEN(bad); i++) {
        InstanceRequest out;
        Str error = S("");
        CHECK(!instance_decode(a, str_from_cstr(bad[i]), &out, &error));
        CHECK(error.len > 0);
        CHECK_EQ(out.path_count, 0);
    }
    // Too long a path, alone or once joined to the folder; too many of them.
    InstanceRequest out;
    Str error = S("");
    char *big = arena_push(a, INSTANCE_PATH_MAX + 1, 1);
    memset(big, 'x', INSTANCE_PATH_MAX);
    big[0] = '/';
    Str exact = {big, INSTANCE_PATH_MAX};
    Str fits = {big, INSTANCE_PATH_MAX - 1};
    InstanceRequest in = {.cwd = S("/a"), .paths = &exact, .path_count = 1};
    CHECK(!instance_decode(a, instance_encode(a, &in), &out, &error));
    in.paths = &fits;
    CHECK(instance_decode(a, instance_encode(a, &in), &out, &error));
    Str relative = {big + 1, INSTANCE_PATH_MAX - 3};
    in.paths = &relative;
    CHECK(!instance_decode(a, instance_encode(a, &in), &out, &error));
    in.cwd = S("/");
    CHECK(instance_decode(a, instance_encode(a, &in), &out, &error));
    in.cwd = exact;
    in.path_count = 0;
    CHECK(!instance_decode(a, instance_encode(a, &in), &out, &error));
    Str many[INSTANCE_PATHS_MAX + 1];
    for (u32 i = 0; i < ARRAY_LEN(many); i++) many[i] = S("/x");
    in = (InstanceRequest){.cwd = S("/a"), .paths = many, .path_count = INSTANCE_PATHS_MAX + 1};
    CHECK(!instance_decode(a, instance_encode(a, &in), &out, &error));
    in.path_count = INSTANCE_PATHS_MAX;
    CHECK(instance_decode(a, instance_encode(a, &in), &out, &error));
    CHECK_EQ(out.path_count, INSTANCE_PATHS_MAX);
    // What is wrong is said.
    CHECK(!instance_decode(a, S("[]"), &out, &error));
    CHECK_STR(error, S("the request is not an object"));
    CHECK(!instance_from_json(a, NULL, &out, &error));
    CHECK_STR(error, S("the request is not an object"));
    CHECK(!instance_decode(a, S("{\"cwd\": \"/a\", \"paths\": [3]}"), &out, &error));
    CHECK_STR(error, S("a path is empty, too long or not text"));
    // The last line a number can name, and the first it cannot.
    CHECK(instance_decode(a, S("{\"cwd\": \"/a\", \"line\": 4294967295}"), &out, &error));
    CHECK_EQ(out.line, 4294967295u);
    CHECK(instance_decode(a, S("{\"cwd\": \"/a\", \"line\": 4294967296}"), &out, &error));
    CHECK_EQ(out.line, 0);
    // A line that is no line is none.
    CHECK(instance_decode(a, S("{\"cwd\": \"/a\", \"line\": -3}"), &out, &error));
    CHECK_EQ(out.line, 0);
    CHECK(instance_decode(a, S("{\"cwd\": \"/a\", \"line\": 1e99}"), &out, &error));
    CHECK_EQ(out.line, 0);
    CHECK(instance_decode(a, S("{\"cwd\": \"/a\", \"line\": 1}"), &out, &error));
    CHECK_EQ(out.line, 1);
    arena_free(a);
}

TEST(instance_socket_is_one_per_configuration_folder) {
    Arena *a = arena_new(0);
    Str one = instance_socket_path(a, S("/home/me/.config/wye"), false);
    Str same = instance_socket_path(a, S("/home/me/.config/wye"), false);
    Str other = instance_socket_path(a, S("/tmp/throwaway"), false);
    CHECK_STR(one, same);
    if (one.len && other.len) CHECK(!str_eq(one, other));
    arena_free(a);
}
