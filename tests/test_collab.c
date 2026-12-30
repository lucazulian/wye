#include "test.h"

#include "base/rng.h"
#include "collab/share.h"
#include "platform/os.h"

#include <stdlib.h>
#include <unistd.h>

static void random_edit(Rng *rng, Buffer *b) {
    static const char *words[] = {"a", "hello ", "\n", "日本", "🙂", "xyz"};
    u32 len = buf_len(b), start = len ? rng_below(rng, len + 1) : 0;
    u32 kind = rng_below(rng, 10);
    if (kind == 0)
        buf_undo(b);
    else if (kind == 1)
        buf_redo(b);
    else
        buf_edit(b, start, MIN(len, start + rng_below(rng, 5)),
                 str_from_cstr(words[rng_below(rng, ARRAY_LEN(words))]));
}

static bool connected(Share *host, Share *guest) {
    for (int i = 0; i < 2000; i++) {
        share_poll(host);
        if (share_poll(guest) == SHARE_CONNECTED) return true;
        os_sleep_ms(1);
    }
    return false;
}

// Both ends edit at once; what is in flight crosses.
TEST(share_converges_over_a_socket) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/wye-share-%d", (int)getpid());
    test_temp_path(path);
    Buffer *a = buf_new(1, S("shared text\nof a document\n"));
    buf_edit(a, 0, 6, S("SHARED")); // history from before anyone joined
    Share *host = share_host(path, a, S("notes.c"), NULL, NULL);
    CHECK(host != NULL);
    if (!host) return;
    CHECK(share_host(path, a, S("x"), NULL, NULL) == NULL); // taken
    Rng rng = rng_seed(11);
    // The second round joins after the first guest has left.
    for (int round = 0; round < 2; round++) {
        Share *guest = share_join(path, NULL, NULL);
        CHECK(guest && connected(host, guest));
        CHECK_STR(share_name(guest), S("notes.c"));
        Buffer *b = share_buffer(guest);
        CHECK(b && rope_eq(buf_text(a), buf_text(b)));
        for (int i = 0; i < 600; i++) {
            random_edit(&rng, rng_below(&rng, 2) ? a : b);
            if (rng_below(&rng, 4) == 0) share_poll(host);
            if (rng_below(&rng, 4) == 0) share_poll(guest);
        }
        for (int i = 0; i < 2000 && !version_eq(buf_version(a), buf_version(b)); i++) {
            share_poll(host);
            share_poll(guest);
            os_sleep_ms(1);
        }
        CHECK(version_eq(buf_version(a), buf_version(b)));
        CHECK(rope_eq(buf_text(a), buf_text(b)));
        buf_check(b);
        share_free(guest);
        buf_free(b);
        for (int i = 0; i < 2000 && share_poll(host) != SHARE_WAITING; i++) os_sleep_ms(1);
        CHECK_EQ(share_poll(host), SHARE_WAITING);
    }
    share_free(host);
    CHECK(!os_file_info(path).exists);
    buf_check(a);
    buf_free(a);
}

#include "collab/hosting.h"
#include "text/document.h"
#include "workspace/hot_exit.h"

#include <limits.h>
#include <string.h>
#include <sys/stat.h>

// A folder offered without a window: its files open as buffers, are saved and told dirty
// through the callbacks a session uses.
TEST(project_host_serves_a_folder) {
    char dir[] = "/tmp/wye-host-test-XXXXXX";
    CHECK(test_temp_dir(dir) != NULL);
    char file[160], error[128] = "";
    snprintf(file, sizeof file, "%s/a.txt", dir);
    CHECK(os_write_file(file, S("one\n")));
    ProjectHost *p = project_host_new(dir, false);
    CHECK(p != NULL);
    if (!p) return;
    CHECK(os_file_info(project_host_root(p)).is_dir);
    SessionHostOps ops = project_host_ops(p);
    Arena *a = arena_new(0);

    // A file that is not there is refused with why.
    CHECK(ops.open(ops.user, S("missing.txt"), error, sizeof error) == NULL);
    CHECK(error[0] != 0);
    Buffer *buf = ops.open(ops.user, S("a.txt"), error, sizeof error);
    CHECK(buf != NULL);
    if (buf) {
        CHECK_STR(rope_to_str(buf_text(buf), a), S("one\n"));
        CHECK(!ops.dirty(ops.user, S("a.txt"), buf));
        CHECK(ops.lsp(ops.user, S("a.txt"), buf) == NULL); // started without servers
        // Opened again it is the same document.
        CHECK(ops.open(ops.user, S("a.txt"), error, sizeof error) == buf);
        ops.release(ops.user, S("a.txt"), buf);

        buf_edit(buf, 0, 0, S("x"));
        CHECK(ops.dirty(ops.user, S("a.txt"), buf));
        CHECK(ops.save(ops.user, S("a.txt"), buf, error, sizeof error));
        CHECK(!ops.dirty(ops.user, S("a.txt"), buf));
        Str disk;
        CHECK(os_read_file(a, file, &disk));
        CHECK_STR(disk, S("xone\n"));

        // Released with changes not saved, it stays until they are.
        buf_edit(buf, 0, 0, S("y"));
        ops.release(ops.user, S("a.txt"), buf);
        HostSaved all = project_host_save_all(p, S(""));
        CHECK_EQ(all.saved, 1);
        CHECK_EQ(all.kept + all.lost, 0);
        CHECK(os_read_file(a, file, &disk));
        CHECK_STR(disk, S("yxone\n"));
        all = project_host_save_all(p, S(""));
        CHECK_EQ(all.saved + all.kept + all.lost, 0);
        CHECK(project_host_buffer(p, "a.txt") == buf);
        ops.release(ops.user, S("a.txt"), buf); // nobody holds it: nothing happens
    }
    // A buffer that is none of its documents.
    Buffer *stranger = buf_new(1, S("s"));
    CHECK(!ops.save(ops.user, S("s.txt"), stranger, error, sizeof error));
    CHECK(strstr(error, "not open") != NULL);
    CHECK(!ops.dirty(ops.user, S("s.txt"), stranger));
    CHECK(ops.lsp(ops.user, S("s.txt"), stranger) == NULL);
    ops.release(ops.user, S("s.txt"), stranger);
    buf_free(stranger);
    CHECK(project_host_buffer(p, "missing.txt") == NULL);

    project_host_free(p);
    arena_free(a);
    unlink(file);
    rmdir(dir);
    CHECK(project_host_new("/no/such/folder/for/wye", false) == NULL);
}

// A folder for a host test with a.txt in it; `file` gets the file's path.
static ProjectHost *host_with_a_file(char *dir, char *file, usize cap, Str text) {
    if (!test_temp_dir(dir)) return NULL;
    char resolved[PATH_MAX];
    if (!realpath(dir, resolved)) return NULL;
    snprintf(file, cap, "%s/a.txt", resolved);
    if (!os_write_file(file, text)) return NULL;
    return project_host_new(dir, false);
}

// The text kept for `file` in `keep`, empty when there is none.
static Str kept_text(Arena *a, const char *keep, const char *file, HotExitBackup *b) {
    Str name = hot_exit_file_name(a, str_from_cstr(file));
    if (hot_exit_read(a, str_from_cstr(keep), name, b) != HOT_EXIT_OK) return S("");
    return b->text;
}

// A guest's save never writes over what a build, git or another program wrote to the file
// meanwhile: it is refused with why, and both texts stay, one on disk and one in the buffer.
TEST(project_host_save_keeps_a_change_on_disk) {
    char dir[] = "/tmp/wye-host-test-XXXXXX", file[PATH_MAX], error[128] = "";
    ProjectHost *p = host_with_a_file(dir, file, sizeof file, S("one\n"));
    CHECK(p != NULL);
    if (!p) return;
    SessionHostOps ops = project_host_ops(p);
    Arena *a = arena_new(0);
    Buffer *buf = ops.open(ops.user, S("a.txt"), error, sizeof error);
    CHECK(buf != NULL);
    if (buf) {
        buf_edit(buf, 0, 0, S("x"));
        CHECK(os_write_file(file, S("external\n")));
        CHECK(!ops.save(ops.user, S("a.txt"), buf, error, sizeof error));
        CHECK(strstr(error, "changed on disk") != NULL);
        Str disk;
        CHECK(os_read_file(a, file, &disk));
        CHECK_STR(disk, S("external\n"));
        CHECK(ops.dirty(ops.user, S("a.txt"), buf));
        CHECK_STR(rope_to_str(buf_text(buf), a), S("xone\n"));
        ops.release(ops.user, S("a.txt"), buf);
    }
    project_host_free(p);
    arena_free(a);
    unlink(file);
    rmdir(dir);
}

// When the host ends, what it cannot write to a file is not called saved: the file stays as
// it is on disk and the text is kept where the next Wye on the folder finds it.
TEST(project_host_save_all_keeps_what_it_cannot_write) {
    char dir[] = "/tmp/wye-host-test-XXXXXX", keep[] = "/tmp/wye-host-keep-XXXXXX";
    char file[PATH_MAX], error[128] = "";
    ProjectHost *p = host_with_a_file(dir, file, sizeof file, S("one\n"));
    CHECK(p != NULL && test_temp_dir(keep) != NULL);
    if (!p) return;
    SessionHostOps ops = project_host_ops(p);
    Arena *a = arena_new(0);
    Buffer *buf = ops.open(ops.user, S("a.txt"), error, sizeof error);
    CHECK(buf != NULL);
    if (buf) {
        // Changed on disk under unsaved changes.
        buf_edit(buf, 0, 0, S("x"));
        CHECK(os_write_file(file, S("external\n")));
        HostSaved all = project_host_save_all(p, str_from_cstr(keep));
        CHECK_EQ(all.saved, 0);
        CHECK_EQ(all.kept, 1);
        CHECK_EQ(all.lost, 0);
        Str disk;
        CHECK(os_read_file(a, file, &disk));
        CHECK_STR(disk, S("external\n"));
        HotExitBackup b = {0};
        CHECK_STR(kept_text(a, keep, file, &b), S("xone\n"));
        CHECK_STR(b.path, str_from_cstr(file));
        // What the document knew of the disk goes with the text, so that Wye sees the file
        // is not the one the text was made from.
        CHECK(b.on_disk);
        CHECK_EQ(b.disk_size, 4);

        // A text already kept for the file is not written over either.
        buf_edit(buf, 0, 0, S("y"));
        all = project_host_save_all(p, str_from_cstr(keep));
        CHECK_EQ(all.kept, 0);
        CHECK_EQ(all.lost, 1);
        CHECK_STR(kept_text(a, keep, file, &b), S("xone\n"));
        hot_exit_remove(str_from_cstr(keep), hot_exit_file_name(a, str_from_cstr(file)));

        // With nowhere to keep it, it is told as lost, not as saved.
        all = project_host_save_all(p, S(""));
        CHECK_EQ(all.saved + all.kept, 0);
        CHECK_EQ(all.lost, 1);
        ops.release(ops.user, S("a.txt"), buf);
    }
    project_host_free(p);

    // A file that cannot be written: a folder has taken its place.
    CHECK(os_write_file(file, S("one\n")));
    p = project_host_new(dir, false);
    CHECK(p != NULL);
    if (p) {
        buf = project_host_buffer(p, "a.txt");
        CHECK(buf != NULL);
        if (buf) {
            buf_edit(buf, 0, 0, S("z"));
            CHECK(unlink(file) == 0 && mkdir(file, 0700) == 0);
            HostSaved all = project_host_save_all(p, str_from_cstr(keep));
            CHECK_EQ(all.saved, 0);
            CHECK_EQ(all.kept, 1);
            HotExitBackup b = {0};
            CHECK_STR(kept_text(a, keep, file, &b), S("zone\n"));
            hot_exit_remove(str_from_cstr(keep), hot_exit_file_name(a, str_from_cstr(file)));
        }
        project_host_free(p);
    }
    CHECK(rmdir(file) == 0);

    // A folder nothing can be written in, with a file that cannot be written into (the
    // administrator can, whatever they say).
    CHECK(os_write_file(file, S("one\n")));
    p = project_host_new(dir, false);
    CHECK(p != NULL);
    if (p && geteuid() != 0) {
        buf = project_host_buffer(p, "a.txt");
        CHECK(buf != NULL);
        if (buf) {
            buf_edit(buf, 0, 0, S("w"));
            CHECK(chmod(dir, 0500) == 0 && chmod(file, 0400) == 0);
            HostSaved all = project_host_save_all(p, str_from_cstr(keep));
            CHECK(chmod(dir, 0700) == 0 && chmod(file, 0600) == 0);
            CHECK_EQ(all.saved, 0);
            CHECK_EQ(all.kept, 1);
            Str disk;
            CHECK(os_read_file(a, file, &disk));
            CHECK_STR(disk, S("one\n"));
            HotExitBackup b = {0};
            CHECK_STR(kept_text(a, keep, file, &b), S("wone\n"));
            hot_exit_remove(str_from_cstr(keep), hot_exit_file_name(a, str_from_cstr(file)));
        }
    }
    if (p) project_host_free(p);

    // A text its encoding cannot write.
    CHECK(os_write_file(file, S("caf\xE9\n"))); // ISO-8859-1
    p = project_host_new(dir, false);
    CHECK(p != NULL);
    if (p) {
        buf = project_host_buffer(p, "a.txt");
        CHECK(buf != NULL);
        if (buf) {
            buf_edit(buf, 0, 0, S("\xE6\x97\xA5"));
            HostSaved all = project_host_save_all(p, str_from_cstr(keep));
            CHECK_EQ(all.saved, 0);
            CHECK_EQ(all.kept, 1);
            Str disk;
            CHECK(os_read_file(a, file, &disk));
            CHECK_STR(disk, S("caf\xE9\n"));
            HotExitBackup b = {0};
            CHECK_STR(kept_text(a, keep, file, &b), S("\xE6\x97\xA5"
                                                      "caf\xC3\xA9\n"));
            hot_exit_remove(str_from_cstr(keep), hot_exit_file_name(a, str_from_cstr(file)));
        }
        project_host_free(p);
    }
    arena_free(a);
    unlink(file);
    rmdir(dir);
    rmdir(keep);
}
