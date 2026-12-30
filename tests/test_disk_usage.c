// The weight of folders (workspace/disk_usage), on folders made for each test.
#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "platform/process.h"
#include "workspace/disk_usage.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static Str size_text(Arena *a, u64 bytes) {
    char text[32];
    usize len = disk_size_text(bytes, text, sizeof text);
    CHECK_EQ(len, strlen(text));
    return str_dup(a, (Str){text, len});
}

TEST(disk_size_text_is_exact_in_bytes_and_rounded_above) {
    Arena *a = arena_new(0);
    CHECK_STR(size_text(a, 0), S("0 B"));
    CHECK_STR(size_text(a, 1), S("1 B"));
    CHECK_STR(size_text(a, 1023), S("1023 B"));
    CHECK_STR(size_text(a, 1024), S("1.0 KB"));
    CHECK_STR(size_text(a, 1536), S("1.5 KB"));
    // Halfway between two tenths goes up: 1280 bytes are 1.25 KB.
    CHECK_STR(size_text(a, 1280), S("1.3 KB"));
    // 1075 bytes are 1.0498 KB and 1076 are 1.0508: the nearest tenth changes between them.
    CHECK_STR(size_text(a, 1075), S("1.0 KB"));
    CHECK_STR(size_text(a, 1076), S("1.1 KB"));
    // 9.9 is the last with a decimal: 10188 bytes are 9.949 KB, 10189 are 9.950.
    CHECK_STR(size_text(a, 10188), S("9.9 KB"));
    CHECK_STR(size_text(a, 10189), S("10 KB"));
    CHECK_STR(size_text(a, 10240 + 511), S("10 KB"));
    CHECK_STR(size_text(a, 10240 + 512), S("11 KB"));
    CHECK_STR(size_text(a, 348 * 1024), S("348 KB"));
    CHECK_STR(size_text(a, 1023 * 1024 + 511), S("1023 KB"));
    // What would read as 1024 KB is 1.0 MB.
    CHECK_STR(size_text(a, 1023 * 1024 + 512), S("1.0 MB"));
    CHECK_STR(size_text(a, 1024 * 1024 - 1), S("1.0 MB"));
    CHECK_STR(size_text(a, 1024 * 1024), S("1.0 MB"));
    CHECK_STR(size_text(a, 340ull << 20), S("340 MB"));
    CHECK_STR(size_text(a, (1ull << 30) + (1ull << 30) / 5), S("1.2 GB"));
    CHECK_STR(size_text(a, 3ull << 40), S("3.0 TB"));
    CHECK_STR(size_text(a, 77ull << 50), S("77 PB"));
    CHECK_STR(size_text(a, 1ull << 60), S("1.0 EB"));
    // There is no unit above: the largest number there is stays in it.
    CHECK_STR(size_text(a, UINT64_MAX), S("16 EB"));
    // No more is written than there is room for.
    char small[4] = "zzz";
    disk_size_text(123456, small, sizeof small);
    CHECK_EQ(strlen(small), 3);
    arena_free(a);
}

typedef struct Folder {
    Arena *a;
    char dir[64];
} Folder;

static Folder folder_make(void) {
    Folder f = {.a = arena_new(0)};
    snprintf(f.dir, sizeof f.dir, "/tmp/wye-usage-XXXXXX");
    CHECK(test_temp_dir(f.dir) != NULL);
    return f;
}

static char *at(Folder *f, const char *path) {
    return str_cstr(f->a, str_fmt(f->a, "%s/%s", f->dir, path));
}

static void put(Folder *f, const char *path, usize bytes) {
    char *text = arena_alloc_n(f->a, char, bytes + 1);
    memset(text, 'x', bytes);
    CHECK(os_write_file(at(f, path), (Str){text, bytes}));
}

static void folder_free(Folder *f) {
    char *argv[] = {"rm", "-rf", f->dir, NULL};
    char out[16], err[64];
    usize len;
    // What a test made unreadable has to be readable again to be removed.
    char *open_up[] = {"chmod", "-R", "u+rwx", f->dir, NULL};
    process_capture(open_up, out, sizeof out, &len, err, sizeof err, 5000);
    process_capture(argv, out, sizeof out, &len, err, sizeof err, 5000);
    arena_free(f->a);
}

static u64 weight(const DiskUsage *u, const char *path) {
    u64 bytes = 0;
    CHECK(disk_usage_folder(u, str_from_cstr(path), &bytes));
    return bytes;
}

static DiskUsage *scan(Folder *f) {
    DiskRoot root = {f->dir, ""};
    DiskUsage *u = disk_usage_scan(&root, 1, NULL);
    CHECK(u != NULL);
    return u;
}

TEST(disk_usage_adds_up_each_folder_with_what_is_under_it) {
    Folder f = folder_make();
    CHECK(os_make_dir(at(&f, "src")) && os_make_dir(at(&f, "src/app")));
    CHECK(os_make_dir(at(&f, "empty")) && os_make_dir(at(&f, ".git")));
    put(&f, "README.md", 100);
    put(&f, "src/a.c", 2000);
    put(&f, "src/app/b.c", 30000);
    put(&f, "src/app/none.c", 0);
    // What a file tree would hide weighs as much as anything else.
    put(&f, ".git/pack", 400000);
    put(&f, ".hidden", 7);
    DiskUsage *u = scan(&f);
    CHECK_EQ(weight(u, "src/app"), 30000);
    CHECK_EQ(weight(u, "src"), 32000);
    CHECK_EQ(weight(u, "empty"), 0);
    CHECK_EQ(weight(u, ".git"), 400000);
    CHECK_EQ(weight(u, ""), 432107);
    CHECK_EQ(disk_usage_files(u), 5);
    CHECK_EQ(disk_usage_unread(u), 0);
    // A file is not a folder, nor is what is not there, nor a name that only starts one.
    u64 bytes = 1;
    CHECK(!disk_usage_folder(u, S("src/a.c"), &bytes));
    CHECK(!disk_usage_folder(u, S("missing"), &bytes));
    CHECK(!disk_usage_folder(u, S("sr"), &bytes));
    CHECK(!disk_usage_folder(u, S("src/"), &bytes));
    CHECK(!disk_usage_folder(NULL, S("src"), &bytes));
    disk_usage_free(u);
    disk_usage_free(NULL);
    folder_free(&f);
}

TEST(disk_usage_does_not_follow_links_and_counts_a_file_once) {
    Folder f = folder_make();
    CHECK(os_make_dir(at(&f, "real")) && os_make_dir(at(&f, "links")));
    CHECK(os_make_dir(at(&f, "other")));
    put(&f, "real/big", 5000);
    // A link to a folder and one to a file: each weighs its own few bytes, the length of
    // what it names.
    CHECK(symlink("../real", at(&f, "links/folder")) == 0);
    CHECK(symlink("../real/big", at(&f, "links/file")) == 0);
    // A second and a third name for the same file, one of them in another folder.
    CHECK(link(at(&f, "real/big"), at(&f, "real/again")) == 0);
    CHECK(link(at(&f, "real/big"), at(&f, "other/third")) == 0);
    DiskUsage *u = scan(&f);
    // The file weighs on the folder the walk meets first, which is the disk's choice.
    CHECK_EQ(weight(u, "real") + weight(u, "other"), 5000);
    CHECK(weight(u, "real") == 0 || weight(u, "other") == 0);
    CHECK_EQ(weight(u, "links"), strlen("../real") + strlen("../real/big"));
    CHECK_EQ(weight(u, ""), 5000 + strlen("../real") + strlen("../real/big"));
    CHECK_EQ(disk_usage_files(u), 1);
    u64 bytes;
    CHECK(!disk_usage_folder(u, S("links/folder"), &bytes));
    disk_usage_free(u);
    folder_free(&f);
}

TEST(disk_usage_names_each_root_by_its_prefix) {
    Folder f = folder_make();
    CHECK(os_make_dir(at(&f, "project")) && os_make_dir(at(&f, "project/src")));
    CHECK(os_make_dir(at(&f, "added")) && os_make_dir(at(&f, "added/lib")));
    put(&f, "project/src/a", 10);
    put(&f, "added/lib/b", 200);
    put(&f, "added/c", 3000);
    // The project's own folder is not the first: each root starts from its own prefix.
    DiskRoot roots[] = {
        {at(&f, "added"), "vendor"}, {at(&f, "project"), ""}, {at(&f, "missing"), "gone"}};
    DiskUsage *u = disk_usage_scan(roots, 3, NULL);
    CHECK(u != NULL);
    CHECK_EQ(weight(u, ""), 10);
    CHECK_EQ(weight(u, "src"), 10);
    CHECK_EQ(weight(u, "vendor"), 3200);
    CHECK_EQ(weight(u, "vendor/lib"), 200);
    u64 bytes;
    CHECK(!disk_usage_folder(u, S("lib"), &bytes));
    // The root that is not there weighs nothing and is told of.
    CHECK(!disk_usage_folder(u, S("gone"), &bytes));
    CHECK_EQ(disk_usage_unread(u), 1);
    disk_usage_free(u);
    // No roots at all: nothing, and no failure.
    u = disk_usage_scan(NULL, 0, NULL);
    CHECK(u != NULL && !disk_usage_folder(u, S(""), &bytes));
    disk_usage_free(u);
    folder_free(&f);
}

TEST(disk_usage_says_what_it_could_not_read) {
    Folder f = folder_make();
    CHECK(os_make_dir(at(&f, "open")) && os_make_dir(at(&f, "shut")));
    put(&f, "open/a", 50);
    put(&f, "shut/b", 600);
    CHECK(chmod(at(&f, "shut"), 0) == 0);
    DiskUsage *u = scan(&f);
    CHECK_EQ(weight(u, "open"), 50);
    // The administrator reads everything: there is nothing to tell then.
    if (geteuid() != 0) {
        u64 bytes;
        CHECK(!disk_usage_folder(u, S("shut"), &bytes));
        CHECK_EQ(weight(u, ""), 50);
        CHECK_EQ(disk_usage_unread(u), 1);
    }
    disk_usage_free(u);
    folder_free(&f);
}

TEST(disk_usage_stops_at_folders_nested_too_deep) {
    Folder f = folder_make();
    // The root is the first level; folders "d" go down from it, each with a file of 1 byte.
    int fd = open(f.dir, O_RDONLY | O_DIRECTORY);
    CHECK(fd >= 0);
    u32 made = 0;
    for (u32 level = 2; level <= DISK_USAGE_MAX_DEPTH + 2 && fd >= 0; level++) {
        if (mkdirat(fd, "d", 0700) != 0) break;
        int sub = openat(fd, "d", O_RDONLY | O_DIRECTORY);
        close(fd);
        fd = sub;
        int file = sub >= 0 ? openat(sub, "f", O_WRONLY | O_CREAT, 0600) : -1;
        if (file < 0) break;
        CHECK_EQ(write(file, "x", 1), 1);
        close(file);
        made++;
    }
    if (fd >= 0) close(fd);
    CHECK_EQ(made, DISK_USAGE_MAX_DEPTH + 1);
    DiskUsage *u = scan(&f);
    // Levels 2 to the deepest allowed were read: one byte each. The two below were not.
    CHECK_EQ(weight(u, ""), DISK_USAGE_MAX_DEPTH - 1);
    CHECK_EQ(weight(u, "d"), DISK_USAGE_MAX_DEPTH - 1);
    CHECK_EQ(weight(u, "d/d"), DISK_USAGE_MAX_DEPTH - 2);
    CHECK_EQ(disk_usage_files(u), DISK_USAGE_MAX_DEPTH - 1);
    CHECK_EQ(disk_usage_unread(u), 1);
    disk_usage_free(u);
    folder_free(&f);
}

TEST(disk_usage_cancelled_gives_nothing) {
    Folder f = folder_make();
    put(&f, "a", 10);
    DiskRoot root = {f.dir, ""};
    atomic_bool cancel;
    atomic_init(&cancel, true);
    CHECK(disk_usage_scan(&root, 1, &cancel) == NULL);
    atomic_store(&cancel, false);
    DiskUsage *u = disk_usage_scan(&root, 1, &cancel);
    CHECK(u != NULL);
    if (u) CHECK_EQ(weight(u, ""), 10);
    disk_usage_free(u);
    folder_free(&f);
}
