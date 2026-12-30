// The files Wye keeps for itself (workspace/storage), in folders made for each test.
#include "test.h"

#include "base/arena.h"
#include "platform/os.h"
#include "platform/process.h"
#include "workspace/storage.h"

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct Home {
    Arena *a;
    char dir[64];
    StorageDirs dirs;
} Home;

static Home home_make(void) {
    Home h = {.a = arena_new(0)};
    snprintf(h.dir, sizeof h.dir, "/tmp/wye-storage-XXXXXX");
    CHECK(test_temp_dir(h.dir) != NULL);
    h.dirs.config = str_fmt(h.a, "%s/config", h.dir);
    h.dirs.data = str_fmt(h.a, "%s/data", h.dir);
    return h;
}

static char *at(Home *h, const char *path) {
    return str_cstr(h->a, str_fmt(h->a, "%s/%s", h->dir, path));
}

static void put(Home *h, const char *path, usize bytes) {
    char *file = at(h, path), *folder = at(h, path);
    *strrchr(folder, '/') = 0;
    CHECK(os_make_dirs(folder));
    char *text = arena_alloc_n(h->a, char, bytes + 1);
    memset(text, 'x', bytes);
    CHECK(os_write_file(file, (Str){text, bytes}));
}

static bool there(Home *h, const char *path) {
    struct stat st;
    return lstat(at(h, path), &st) == 0;
}

static void home_free(Home *h) {
    CHECK(os_remove_tree(h->dir));
    CHECK(!there(h, "."));
    arena_free(h->a);
}

// What must outlive every clean up, whatever is chosen.
static const char *const k_kept[] = {
    "config/settings.json",         "config/keymap.json",         "config/trusted.json",
    "config/recent.json.mine",      "config/sessions/1.json",     "config/sessions/1.unsaved/file",
    "config/threads/1/a.json",      "config/dictionaries/it.dic", "config/debug/1.json",
    "data/worktrees/1/project/a.c", "data/mcp-auth/token",        "data/review/1",
    "data/run/server.log",          "data/browser/1/page",        "data/diagnostics/session-1.lock",
    "data/predict/state.json",      "data/predict/server.lock",   "data/predict/models/a.gguf.lock",
    "data/voice/choices.json",      "data/telemetry/export.json",
};

static void fill(Home *h) {
    for (usize i = 0; i < ARRAY_LEN(k_kept); i++) put(h, k_kept[i], 1000);
    put(h, "config/recent.json", 7);
    put(h, "config/logs/clangd.log", 20);
    put(h, "data/diagnostics/hang-1-2.txt", 30);
    put(h, "data/diagnostics/crash-1-2.txt", 40);
    put(h, "data/history/1/blobs/ab/abcd", 50);
    put(h, "data/history/2/undo/x", 60);
    put(h, "data/servers/clangd/1/clangd", 100);
    put(h, "data/servers/node/v1/bin/node", 200);
    put(h, "data/predict/llama-b1/llama-server", 300);
    put(h, "data/predict/models/a.gguf", 400);
    put(h, "data/voice/whisper-1/whisper-server", 500);
    put(h, "data/voice/models/b.bin", 600);
}

static void check_bytes(Home *h, u64 recent, u64 logs, u64 history, u64 downloads) {
    u64 bytes[STORAGE_KINDS];
    storage_measure(&h->dirs, bytes);
    CHECK_EQ(bytes[STORAGE_RECENT], recent);
    CHECK_EQ(bytes[STORAGE_LOGS], logs);
    CHECK_EQ(bytes[STORAGE_HISTORY], history);
    CHECK_EQ(bytes[STORAGE_DOWNLOADS], downloads);
}

static void check_kept(Home *h) {
    for (usize i = 0; i < ARRAY_LEN(k_kept); i++) CHECK(there(h, k_kept[i]));
}

TEST(storage_measures_each_kind_and_nothing_else) {
    Home h = home_make();
    check_bytes(&h, 0, 0, 0, 0);
    fill(&h);
    check_bytes(&h, 7, 90, 110, 2100);
    home_free(&h);
}

TEST(storage_clean_removes_the_kinds_chosen_and_keeps_the_rest) {
    Home h = home_make();
    fill(&h);
    StorageCleaned c;
    storage_clean(&h.dirs, 0, &c);
    CHECK(c.removed == 0 && c.in_use == 0 && c.failed == 0);
    check_bytes(&h, 7, 90, 110, 2100);
    storage_clean(&h.dirs, 1u << STORAGE_LOGS, &c);
    CHECK_EQ(c.removed, 90);
    check_bytes(&h, 7, 0, 110, 2100);
    storage_clean(&h.dirs, 1u << STORAGE_HISTORY | 1u << STORAGE_RECENT, &c);
    CHECK_EQ(c.removed, 117);
    check_bytes(&h, 0, 0, 0, 2100);
    storage_clean(&h.dirs, STORAGE_ALL, &c);
    CHECK_EQ(c.removed, 2100);
    CHECK_EQ(c.in_use, 0);
    CHECK_EQ(c.failed, 0);
    check_bytes(&h, 0, 0, 0, 0);
    check_kept(&h);
    home_free(&h);
}

TEST(storage_clean_removes_a_link_and_not_what_it_names) {
    Home h = home_make();
    put(&h, "mine/precious", 10);
    CHECK(os_make_dirs(at(&h, "data/servers")));
    CHECK(symlink(at(&h, "mine"), at(&h, "data/servers/linked")) == 0);
    put(&h, "data/servers/tool/bin", 10);
    CHECK(symlink(at(&h, "mine"), at(&h, "data/servers/tool/inside")) == 0);
    StorageCleaned c;
    storage_clean(&h.dirs, STORAGE_ALL, &c);
    CHECK_EQ(c.failed, 0);
    CHECK(!there(&h, "data/servers/linked"));
    CHECK(!there(&h, "data/servers/tool"));
    CHECK(there(&h, "mine/precious"));
    home_free(&h);
}

TEST(storage_clean_keeps_a_download_a_program_runs_from) {
    Home h = home_make();
    fill(&h);
    // The script is given as a path, as Node.js and models are.
    CHECK(os_write_file(at(&h, "data/servers/clangd/1/clangd"), S("echo ready; read line\n")));
    int in[2], out[2];
    CHECK(pipe(in) == 0 && pipe(out) == 0);
    char *script = at(&h, "data/servers/clangd/1/clangd");
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        close(in[1]);
        close(out[0]);
        // A folder named in the environment alone is not in use.
        setenv("WYE_TEST_PLACE", at(&h, "data/servers/node"), 1);
        execl("/bin/sh", "sh", script, (char *)NULL);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    char ready;
    CHECK(read(out[0], &ready, 1) == 1);
    CHECK(os_path_running(at(&h, "data/servers/clangd")));
    CHECK(os_path_running(script));
    CHECK(!os_path_running(at(&h, "data/servers/clang")));
    CHECK(!os_path_running(at(&h, "data/servers/node")));
    StorageCleaned c;
    storage_clean(&h.dirs, STORAGE_ALL, &c);
    CHECK_EQ(c.in_use, 22);
    CHECK(there(&h, "data/servers/clangd/1/clangd"));
    CHECK(!there(&h, "data/servers/node"));
    close(in[1]);
    close(out[0]);
    CHECK(waitpid(pid, NULL, 0) == pid);
    CHECK(!os_path_running(at(&h, "data/servers/clangd")));
    storage_clean(&h.dirs, STORAGE_ALL, &c);
    CHECK_EQ(c.removed, 22);
    CHECK(!there(&h, "data/servers/clangd"));
    home_free(&h);
}

TEST(storage_clean_keeps_a_download_under_way) {
    Home h = home_make();
    fill(&h);
    // A lock held on the models, a server unpacked by a living process, one by a dead one.
    int fd = open(at(&h, "data/predict/models/a.gguf.lock"), O_RDWR);
    CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
    put(&h, str_cstr(h.a, str_fmt(h.a, "data/servers/clangd/.tmp-%d/part", (int)getpid())), 1);
    pid_t dead = fork();
    if (dead == 0) _exit(0);
    CHECK(waitpid(dead, NULL, 0) == dead);
    put(&h, str_cstr(h.a, str_fmt(h.a, "data/servers/node/.tmp-%d/part", (int)dead)), 1);
    // Names no install makes: a process 0, and one that only looks like it.
    put(&h, "data/servers/node/.tmp-0/part", 1);
    put(&h, str_cstr(h.a, str_fmt(h.a, "data/servers/node/.tmp0%d/part", (int)getpid())), 1);
    // A model still being written, and one given up long ago.
    put(&h, "data/voice/models/new.bin.part", 3);
    put(&h, "data/voice/models/old.bin.part", 5);
    struct timespec old[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    CHECK(utimensat(AT_FDCWD, at(&h, "data/voice/models/old.bin.part"), old, 0) == 0);
    StorageCleaned c;
    storage_clean(&h.dirs, 1u << STORAGE_DOWNLOADS, &c);
    CHECK_EQ(c.in_use, 400 + 101 + 3);
    CHECK_EQ(c.removed, 203 + 300 + 500 + 600 + 5);
    CHECK(there(&h, "data/predict/models/a.gguf"));
    CHECK(there(&h, "data/servers/clangd/1/clangd"));
    CHECK(there(&h, "data/voice/models/new.bin.part"));
    CHECK(!there(&h, "data/servers/node"));
    CHECK(!there(&h, "data/voice/models/old.bin.part"));
    close(fd);
    storage_clean(&h.dirs, 1u << STORAGE_DOWNLOADS, &c);
    CHECK(!there(&h, "data/predict/models/a.gguf"));
    check_kept(&h);
    home_free(&h);
}

TEST(storage_clean_counts_what_it_could_not_remove) {
    if (getuid() == 0) return; // root removes it all the same
    Home h = home_make();
    put(&h, "config/logs/shut/a.log", 10);
    put(&h, "config/logs/b.log", 5);
    put(&h, "data/history/1/shut/a", 10);
    CHECK(chmod(at(&h, "config/logs/shut"), 0500) == 0);
    CHECK(chmod(at(&h, "data/history/1/shut"), 0500) == 0);
    StorageCleaned c;
    storage_clean(&h.dirs, STORAGE_ALL, &c);
    CHECK_EQ(c.failed, 2);
    CHECK_EQ(c.removed, 5);
    CHECK(chmod(at(&h, "config/logs/shut"), 0700) == 0);
    CHECK(chmod(at(&h, "data/history/1/shut"), 0700) == 0);
    home_free(&h);
}

TEST(storage_over_the_limit_only_past_it) {
    CHECK(!storage_over(MB(50), 50));
    CHECK(storage_over(MB(50) + 1, 50));
    CHECK(!storage_over(UINT64_MAX, 0));
    CHECK(storage_over(1025, 1.0f / 1024));
    CHECK(!storage_over(1024, 1.0f / 1024));
}

TEST(storage_os_remove_tree_of_nothing_succeeds) {
    CHECK(os_remove_tree("/tmp/wye-storage-not-there"));
}
