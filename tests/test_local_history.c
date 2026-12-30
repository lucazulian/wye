// Local history (workspace/local_history) and undo kept across restarts (text/undo_file).
// nftw needs this on Linux.
#if !defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#include "test.h"

#include "base/sha256.h"
#include "platform/os.h"
#include "text/document.h"
#include "text/undo_file.h"
#include "workspace/local_history.h"

#include <ftw.h>
#include <pthread.h>
#include <sys/time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    UNUSED(st);
    UNUSED(flag);
    UNUSED(ftw);
    return remove(path);
}

// A throwaway folder under /tmp, removed with what is in it by temp_done.
static void temp_dir(char *out) {
    strcpy(out, "/tmp/wye_lhist_XXXXXX");
    ASSERT(test_temp_dir(out) != NULL);
}

static void temp_done(const char *dir) {
    ASSERT(!strncmp(dir, "/tmp/wye_lhist_", 15));
    nftw(dir, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

static Str text_of(Arena *a, const Buffer *b) {
    return rope_to_str(buf_text(b), a);
}

static Buffer *restored(const Buffer *b, Arena *a) {
    ByteBuf file = {0};
    undo_file_encode(b, &file);
    Buffer *back = undo_file_decode(buf_replica(b), file.items, file.len, text_of(a, b));
    array_free(&file);
    return back;
}

TEST(undo_file_round_trip_undoes_and_redoes) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("hello\n"));
    buf_edit(b, 5, 5, S(" world"));
    buf_transaction_begin(b);
    buf_edit(b, 0, 1, S("H"));
    buf_edit(b, 0, 0, S("> "));
    buf_transaction_end(b);
    buf_edit(b, buf_len(b), buf_len(b), S("bye\n"));
    buf_undo(b); // "bye" is on the redo stack
    Buffer *back = restored(b, a);
    CHECK(back != NULL);
    if (!back) return;
    CHECK_STR(text_of(a, back), S("> Hello world\n"));
    CHECK_EQ(buf_history_steps(back, false), 2);
    CHECK_EQ(buf_history_steps(back, true), 1);
    CHECK(buf_redo(back) != NULL);
    CHECK_STR(text_of(a, back), S("> Hello world\nbye\n"));
    CHECK(buf_undo(back) && buf_undo(back));
    CHECK_STR(text_of(a, back), S("hello world\n")); // the transaction is one step
    CHECK(buf_undo(back));
    CHECK_STR(text_of(a, back), S("hello\n"));
    CHECK(!buf_can_undo(back));
    // A new edit after the restart is a step of its own and is undone alone.
    buf_redo(back);
    buf_edit(back, 0, 0, S("#"));
    CHECK(buf_undo(back));
    CHECK_STR(text_of(a, back), S("hello world\n"));
    buf_check(back);
    buf_free(back);
    buf_free(b);
    arena_free(a);
}

TEST(undo_file_refuses_another_text) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("abc"));
    buf_edit(b, 3, 3, S("d"));
    ByteBuf file = {0};
    undo_file_encode(b, &file);
    Buffer *ok = undo_file_decode(1, file.items, file.len, S("abcd"));
    CHECK(ok != NULL);
    buf_free(ok);
    CHECK(undo_file_decode(1, file.items, file.len, S("abce")) == NULL);
    CHECK(undo_file_decode(1, file.items, file.len, S("")) == NULL);
    array_free(&file);
    buf_free(b);
    arena_free(a);
}

TEST(undo_file_refuses_malformed_data) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("x"));
    buf_edit(b, 1, 1, S("y"));
    buf_edit(b, 0, 0, S("w"));
    buf_undo(b);
    ByteBuf file = {0};
    undo_file_encode(b, &file);
    Str text = text_of(a, b);
    // Every truncation, each in a block of its own size so that ASan sees a read past it; a
    // wrong magic; a byte added at the end.
    for (usize cut = 0; cut < file.len; cut++) {
        u8 *part = malloc(cut + 1);
        memcpy(part, file.items, cut);
        CHECK(undo_file_decode(1, part, cut, text) == NULL);
        free(part);
    }
    file.items[0] ^= 1;
    CHECK(undo_file_decode(1, file.items, file.len, text) == NULL);
    file.items[0] ^= 1;
    array_push(&file, 0);
    CHECK(undo_file_decode(1, file.items, file.len, text) == NULL);
    file.len--;
    // A step that names an operation the history does not have: the last step's last value.
    file.items[file.len - 1] = 0x7F;
    CHECK(undo_file_decode(1, file.items, file.len, text) == NULL);
    array_free(&file);
    buf_free(b);
    arena_free(a);
}

// magic, the SHA-256 of text, then `body`.
static Buffer *decode_body(Str text, const u8 *body, usize len) {
    static const u8 magic[8] = {'W', 'Y', 'E', 'U', 'N', 'D', 'O', 1};
    ByteBuf file = {0};
    array_append(&file, magic, sizeof magic);
    u8 hash[32];
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, text.ptr, text.len);
    sha256_final(&h, hash);
    array_append(&file, hash, sizeof hash);
    array_append(&file, body, len);
    u8 *exact = malloc(file.len); // a block of the file's size: ASan sees a read past it
    memcpy(exact, file.items, file.len);
    Buffer *b = undo_file_decode(1, exact, file.len, text);
    free(exact);
    array_free(&file);
    return b;
}

TEST(undo_file_reads_numbers_of_every_size) {
    Arena *a = arena_new(0);
    // Zero written in five bytes is still zero; in six, or a number past 32 bits, is refused.
    Buffer *b = decode_body(S(""), (const u8[]){0x80, 0x80, 0x80, 0x80, 0x00, 0, 0, 0}, 8);
    CHECK(b != NULL);
    buf_free(b);
    CHECK(!decode_body(S(""), (const u8[]){0x80, 0x80, 0x80, 0x80, 0x80, 0, 0, 0}, 8));
    CHECK(!decode_body(S(""), (const u8[]){0x80, 0x80, 0x80, 0x80, 0x80, 0, 0, 0, 0}, 9));
    CHECK(!decode_body(S(""), (const u8[]){0x80, 0x80, 0x80, 0x80, 0x10, 0, 0, 0}, 8));
    CHECK(!decode_body(S(""), (const u8[]){0x80}, 1));
    // A redo step whose length never ends.
    CHECK(!decode_body(S(""), (const u8[]){0, 0, 0, 1, 0x80, 0x80, 0x80}, 7));
    // 127 is one byte, 128 two.
    for (u32 n = 127; n <= 128; n++) {
        char text[129];
        memset(text, 'b', n);
        Buffer *one = buf_new(1, (Str){text, n});
        ByteBuf file = {0};
        undo_file_encode(one, &file);
        CHECK_EQ(file.len, 40 + (n == 127 ? 1 : 2) + n + 3);
        CHECK_EQ(file.items[40], n == 127 ? 0x7F : 0x80);
        Buffer *again = undo_file_decode(1, file.items, file.len, (Str){text, n});
        CHECK(again != NULL && buf_len(again) == n);
        buf_free(again);
        array_free(&file);
        buf_free(one);
    }
    // A base text of 300 bytes, and an edit of another replica numbered so that the next local
    // one is just below the limit: lengths and values of two to five bytes.
    char base[301];
    memset(base, 'b', 300);
    base[300] = 0;
    Buffer *src = buf_new(1, str_from_cstr(base));
    Operation op = {
        .kind = OP_EDIT, .id = {2, UNDO_FILE_MAX_VALUE - 2}, .text = "z\xC3\xA9", .text_len = 3};
    CHECK_EQ(buf_apply(src, &op), APPLY_OK);
    buf_edit(src, 0, 0, S("y"));
    Buffer *back = restored(src, a);
    CHECK(back != NULL);
    if (back) {
        CHECK_STR(text_of(a, back), text_of(a, src));
        CHECK_EQ(buf_len(back), 304);
        CHECK(buf_undo(back) != NULL);
        CHECK_STR(text_of(a, back), str_sub(text_of(a, src), 1, 304));
        buf_free(back);
    }
    buf_free(src);
    // Numbered at the limit: refused, a replica would soon have no numbers left.
    src = buf_new(1, S("a"));
    op.id.value = UNDO_FILE_MAX_VALUE;
    CHECK_EQ(buf_apply(src, &op), APPLY_OK);
    CHECK(restored(src, a) == NULL);
    buf_free(src);
    arena_free(a);
}

TEST(undo_file_refuses_what_a_buffer_never_keeps) {
    // A selection operation: never in a buffer's log, so never in a kept history.
    Buffer *b = buf_new(1, S("x"));
    Selection sel = {buf_anchor_at(b, 0, BIAS_LEFT), buf_anchor_at(b, 1, BIAS_RIGHT), 0};
    const Operation *op = buf_set_selections(b, &sel, 1);
    ByteBuf body = {0};
    array_append(&body, (const u8 *)"\x01x\x01", 3);
    op_encode(op, &body);
    array_append(&body, (const u8 *)"\0\0", 2);
    CHECK(!decode_body(S("x"), body.items, body.len));
    // The same without it is a history of "x".
    Buffer *plain = decode_body(S("x"), (const u8 *)"\x01x\0\0\0", 5);
    CHECK(plain != NULL);
    buf_free(plain);
    array_free(&body);
    buf_free(b);
    // The hash of one text over the operations of another: the text the replay makes decides.
    Buffer *src = buf_new(1, S("abc"));
    buf_edit(src, 3, 3, S("d"));
    ByteBuf file = {0};
    undo_file_encode(src, &file);
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, "other", 5);
    sha256_final(&h, file.items + 8);
    CHECK(undo_file_decode(1, file.items, file.len, S("other")) == NULL);
    array_free(&file);
    buf_free(src);
}

TEST(buffer_history_push_checks_its_step) {
    Buffer *b = buf_new(1, S("a"));
    const Operation *op = buf_edit(b, 1, 1, S("b"));
    OpId id = op->id;
    CHECK(!buf_history_push(b, false, &id, 0));
    OpId unknown = {1, 99}, reserved = {0, 0};
    CHECK(!buf_history_push(b, false, &unknown, 1));
    CHECK(!buf_history_push(b, false, &reserved, 1));
    buf_transaction_begin(b);
    CHECK(!buf_history_push(b, false, &id, 1));
    buf_transaction_end(b);
    CHECK_EQ(buf_history_steps(b, false), 1);
    // Every edit of a step is checked, not only the first.
    OpId pair[2] = {id, unknown};
    CHECK(!buf_history_push(b, false, pair, 2));
    // The last replica there can be is a replica.
    Operation remote = {.kind = OP_EDIT, .id = {REPLICA_MAX, 5}, .text = "r", .text_len = 1};
    CHECK_EQ(buf_apply(b, &remote), APPLY_OK);
    CHECK(buf_history_push(b, false, &remote.id, 1));
    CHECK_EQ(buf_history_steps(b, false), 2);
    CHECK(buf_history_push(b, true, &id, 1));
    CHECK_EQ(buf_history_steps(b, true), 1);
    u32 len;
    const OpId *step = buf_history_step(b, true, 0, &len);
    CHECK_EQ(len, 1);
    CHECK(opid_eq(step[0], id));
    buf_free(b);
}

TEST(undo_file_restores_a_reopened_document) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    char *path = str_cstr(a, str_fmt(a, "%s/a.txt", dir));
    CHECK(os_write_file(path, S("one\r\ntwo\r\n")));
    Document *doc = doc_open(1, path);
    buf_edit(doc->buf, 0, 3, S("ONE"));
    CHECK(doc_save(doc, NULL));
    ByteBuf file = {0};
    undo_file_encode(doc->buf, &file);
    doc_free(doc);

    // The same text on disk: undo and redo are back, and the document is not dirty.
    doc = doc_open(1, path);
    CHECK(undo_file_restore(doc, file.items, file.len));
    CHECK(!doc_is_dirty(doc));
    CHECK(buf_undo(doc->buf) != NULL);
    CHECK_STR(text_of(a, doc->buf), S("one\ntwo\n"));
    CHECK(doc_is_dirty(doc));
    CHECK(buf_redo(doc->buf) != NULL);
    CHECK(doc_save(doc, NULL));
    Str disk;
    CHECK(os_read_file(a, path, &disk));
    CHECK_STR(disk, S("ONE\r\ntwo\r\n")); // line endings as they were
    doc_free(doc);

    // Changed on disk meanwhile: the kept history is for another text and is not used.
    CHECK(os_write_file(path, S("something else\n")));
    doc = doc_open(1, path);
    CHECK(!undo_file_restore(doc, file.items, file.len));
    CHECK(!buf_can_undo(doc->buf));
    CHECK_STR(text_of(a, doc->buf), S("something else\n"));
    doc_free(doc);
    array_free(&file);
    arena_free(a);
    temp_done(dir);
}

TEST(document_set_text_is_one_undo_step) {
    Arena *a = arena_new(0);
    Document *doc = doc_new(1);
    buf_edit(doc->buf, 0, 0, S("a\nb\nc\n"));
    doc_set_text(doc, S("a\nB\nc\nd\n"));
    CHECK_STR(text_of(a, doc->buf), S("a\nB\nc\nd\n"));
    CHECK(buf_undo(doc->buf));
    CHECK_STR(text_of(a, doc->buf), S("a\nb\nc\n"));
    CHECK_STR(doc_decode(a, S("\xEF\xBB\xBFx\r\ny"), ENCODING_FALLBACK_DEFAULT), S("x\ny"));
    doc_free(doc);
    arena_free(a);
}

TEST(lhist_records_deduplicates_and_lists_newest_first) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    CHECK(lhist_record(d, S("src/a.c"), S("v1"), 1000, S("Opened")));
    CHECK(!lhist_record(d, S("src/a.c"), S("v1"), 2000, S("Saved"))); // the same contents
    CHECK(lhist_record(d, S("src/a.c"), S("v2"), 3000, S("Saved")));
    CHECK(lhist_label(d, S("Tests: all"), 3500));
    CHECK(lhist_label(d, S("before"), 500)); // before the file's first revision: not listed
    CHECK(lhist_record(d, S("src/a.c"), S("v1"), 4000, S("Saved\nagain")));
    // Another file with the same contents shares them.
    CHECK(lhist_record(d, S("b.c"), S("v2"), 5000, S("")));
    CHECK_EQ(lhist_size(d), 4);
    LhistEntry *list;
    u32 n = lhist_list(a, d, S("src/a.c"), &list);
    CHECK_EQ(n, 4);
    if (n == 4) {
        CHECK_EQ(list[0].time_ms, 4000);
        CHECK_STR(list[0].label, S("Saved again"));
        CHECK_EQ(list[1].time_ms, 3500);
        CHECK(list[1].sha[0] == 0); // a label
        CHECK_STR(list[1].label, S("Tests: all"));
        CHECK_STR(list[2].label, S("Saved"));
        CHECK_EQ(list[3].size, 2);
        Str got;
        CHECK(lhist_read(a, d, list[2].sha, &got));
        CHECK_STR(got, S("v2"));
        CHECK(lhist_read(a, d, list[3].sha, &got));
        CHECK_STR(got, S("v1"));
        // Contents that are not what their name says are refused.
        Str blob = str_fmt(a, "%.*s/blobs/%.2s/%s", STR_ARG(d), list[3].sha, list[3].sha);
        CHECK(os_write_file(str_cstr(a, blob), S("tampered")));
        CHECK(!lhist_read(a, d, list[3].sha, &got));
    }
    CHECK(!lhist_read(a, d, "../../etc", NULL));
    CHECK(!lhist_record(d, S("../outside"), S("x"), 1, S("")));
    CHECK(!lhist_label(d, S("  \n "), 1));
    CHECK_EQ(lhist_list(a, d, S("never.c"), &list), 0);
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_lists_deleted_files) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir), root = str_fmt(a, "%s/project", dir);
    CHECK(os_make_dir(str_cstr(a, root)));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%.*s/kept.txt", STR_ARG(root))), S("k")));
    CHECK(lhist_record(d, S("kept.txt"), S("k"), 10, S("")));
    CHECK(lhist_record(d, S("gone/old.txt"), S("first"), 20, S("")));
    CHECK(lhist_record(d, S("gone/old.txt"), S("last"), 30, S("")));
    CHECK(lhist_record(d, S("other.txt"), S("o"), 40, S("")));
    LhistDeleted *del;
    u32 n = lhist_deleted(a, d, root, &del);
    CHECK_EQ(n, 2);
    if (n == 2) {
        CHECK_STR(del[0].rel, S("other.txt"));
        CHECK_STR(del[1].rel, S("gone/old.txt"));
        CHECK_EQ(del[1].time_ms, 30);
        Str got;
        CHECK(lhist_read(a, d, del[1].sha, &got));
        CHECK_STR(got, S("last"));
    }
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_prune_by_age_and_size) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    CHECK(lhist_record(d, S("a"), S("0123456789"), 100, S("")));  // old
    CHECK(lhist_record(d, S("a"), S("abcdefghij"), 1000, S(""))); // 10 bytes
    CHECK(lhist_record(d, S("b"), S("0123456789"), 1100, S(""))); // shares the old contents
    CHECK(lhist_record(d, S("b"), S("ABCDEFGHIJ"), 1200, S("")));
    CHECK(lhist_label(d, S("old"), 50));
    CHECK(lhist_label(d, S("new"), 1150));
    Str undo = lhist_undo_path(a, d, S("a"));
    CHECK(os_make_dir(str_cstr(a, str_fmt(a, "%.*s/undo", STR_ARG(d)))));
    CHECK(os_write_file(str_cstr(a, undo), S("kept")));
    CHECK_EQ(lhist_size(d), 30);

    // Older than 1150 ms at 1300: the first revision and the first label. Its contents stay,
    // since b names them too.
    LhistPruned p;
    LhistLimits limits = {.max_age_ms = 1150, .max_bytes = 1000};
    lhist_prune(d, 1300, &limits, &p);
    CHECK_EQ(p.revisions, 2);
    CHECK_EQ(p.files, 0);
    CHECK_EQ(lhist_size(d), 30);
    LhistEntry *list;
    CHECK_EQ(lhist_list(a, d, S("a"), &list), 2); // a revision and "new"
    CHECK(os_file_info(str_cstr(a, undo)).exists);

    // Then by size: the oldest revisions go until 10 bytes are left.
    limits = (LhistLimits){.max_age_ms = 1000000, .max_bytes = 10};
    lhist_prune(d, 1300, &limits, &p);
    CHECK_EQ(p.revisions, 2);
    CHECK_EQ(p.files, 2);
    CHECK_EQ(lhist_size(d), 10);
    CHECK_EQ(lhist_list(a, d, S("a"), &list), 0);
    CHECK_EQ(lhist_list(a, d, S("b"), &list), 1); // its last revision; the label is older
    Str got;
    CHECK(lhist_read(a, d, list[0].sha, &got));
    CHECK_STR(got, S("ABCDEFGHIJ"));

    // Kept undo goes by age, as its file's time says.
    limits = (LhistLimits){.max_age_ms = 1, .max_bytes = 1000};
    lhist_prune(d, (i64)(os_file_info(str_cstr(a, undo)).mtime_ns / 1000000) + 1000, &limits, &p);
    CHECK(!os_file_info(str_cstr(a, undo)).exists);
    CHECK_EQ(lhist_size(d), 0);
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_parsers_refuse_what_does_not_fit) {
    Arena *a = arena_new(0);
    LhistIndex x;
    static const char sha[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    Str good = str_fmt(a,
                       "wye-history 1\npath src/a.c\n5 %s 3 Saved\nbad line\n6 %s x y\n"
                       "7 %s 4 \n8 %s 1 a\tb\n",
                       sha, sha, sha, sha);
    CHECK(lhist_parse_index(a, good, &x));
    CHECK_STR(x.path, S("src/a.c"));
    CHECK_EQ(x.count, 2);
    if (x.count == 2) {
        CHECK_EQ(x.items[0].time_ms, 5);
        CHECK_STR(x.items[0].label, S("Saved"));
        CHECK_EQ(x.items[1].size, 4);
        CHECK_STR(x.items[1].label, S(""));
    }
    CHECK(!lhist_parse_index(a, S("wye-history 2\npath a\n"), &x));
    CHECK(!lhist_parse_index(a, S("wye-history 1\n"), &x));
    CHECK(!lhist_parse_index(a, S("wye-history 1\npath ../a\n"), &x));
    CHECK(!lhist_parse_index(a, S("wye-history 1\npath /etc/passwd\n"), &x));
    CHECK(!lhist_path_ok(S("a//b")));
    CHECK(!lhist_path_ok(S("a/./b")));
    CHECK(!lhist_path_ok(S("a/")));
    CHECK(!lhist_path_ok(S("")));
    CHECK(!lhist_path_ok(S("a\nb")));
    CHECK(!lhist_path_ok(S("a\\b")));
    CHECK(lhist_path_ok(S("a/b.c")));
    CHECK(lhist_path_ok(S(".gitignore")));
    LhistEntry *labels;
    CHECK_EQ(
        lhist_parse_labels(a, S("1 one\nx two\n3\n4 \n12345678901234567890 big\n5 five"), &labels),
        2);
    CHECK_STR(labels[1].label, S("five"));
    CHECK_STR(lhist_clean_label(a, S("  a\tb\n ")), S("a b"));
    char long_label[300];
    memset(long_label, 'x', sizeof long_label);
    long_label[LHIST_LABEL_MAX - 1] = (char)0xC3; // a character cut by the limit is left out
    long_label[LHIST_LABEL_MAX] = (char)0xA9;
    CHECK_EQ(lhist_clean_label(a, (Str){long_label, sizeof long_label}).len, LHIST_LABEL_MAX - 1);
    arena_free(a);
}

TEST(lhist_diff_text_is_a_unified_diff) {
    Arena *a = arena_new(0);
    CHECK_STR(lhist_diff_text(a, S("same\n"), S("same\n"), S("a"), S("b"), 3), S(""));
    Str old = S("1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n");
    Str now = S("1\nTWO\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n");
    CHECK_STR(lhist_diff_text(a, old, now, S("a.txt (10:00)"), S("a.txt"), 2),
              S("--- a.txt (10:00)\n+++ a.txt\n"
                "@@ -1,4 +1,4 @@\n 1\n-2\n+TWO\n 3\n 4\n"
                "@@ -11,2 +11,3 @@\n 11\n 12\n+13\n"));
    // Changes close together share their context.
    CHECK_STR(lhist_diff_text(a, S("a\nb\nc\n"), S("A\nb\nC\n"), S("x"), S("y"), 1),
              S("--- x\n+++ y\n@@ -1,3 +1,3 @@\n-a\n+A\n b\n-c\n+C\n"));
    CHECK_STR(lhist_diff_text(a, S(""), S("new\n"), S("x"), S("y"), 3),
              S("--- x\n+++ y\n@@ -0,0 +1,1 @@\n+new\n"));
    arena_free(a);
}

static const char k_sha[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

// One line of an index with the given fields, parsed alone: how many revisions it gives.
static u32 index_lines(Arena *a, Str lines) {
    LhistIndex x;
    Str text = str_fmt(a, "wye-history 1\npath a\n%.*s", STR_ARG(lines));
    return lhist_parse_index(a, text, &x) ? x.count : 999;
}

TEST(lhist_parsers_check_every_field) {
    Arena *a = arena_new(0);
    // Each field alone wrong leaves the line out.
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 ok\n", k_sha)), 1);
    CHECK_EQ(index_lines(a, str_fmt(a, "x %s 2 ok\n", k_sha)), 0);
    CHECK_EQ(index_lines(a, S("1 nothex 2 ok\n")), 0);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s x ok\n", k_sha)), 0);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 \x01ok\n", k_sha)), 0);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 o\x7Fk\n", k_sha)), 0);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 \xC3\n", k_sha)), 0); // not UTF-8
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 a b!~\n", k_sha)), 1);
    // A hash is 64 lowercase hexadecimal digits, every one of them.
    static const char bad[] = {'G', 'g', '/', ':', '`', 'A', 'F'};
    for (u32 i = 0; i < ARRAY_LEN(bad); i++)
        for (u32 at = 0; at < 64; at += 63) {
            char sha[65];
            memcpy(sha, k_sha, sizeof sha);
            sha[at] = bad[i];
            CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 x\n", sha)), 0);
        }
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %.63s 2 x\n", k_sha)), 0);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s0 2 x\n", k_sha)), 0);
    // Numbers of up to 18 digits.
    CHECK_EQ(index_lines(a, str_fmt(a, "123456789012345678 %s 2 x\n", k_sha)), 1);
    CHECK_EQ(index_lines(a, str_fmt(a, "1234567890123456789 %s 2 x\n", k_sha)), 0);
    // Labels of up to LHIST_LABEL_MAX bytes.
    char label[LHIST_LABEL_MAX + 2];
    memset(label, 'l', sizeof label);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 %.*s\n", k_sha, LHIST_LABEL_MAX, label)), 1);
    CHECK_EQ(index_lines(a, str_fmt(a, "1 %s 2 %.*s\n", k_sha, LHIST_LABEL_MAX + 1, label)), 0);
    CHECK_STR(lhist_clean_label(a, S("a!b~")), S("a!b~"));
    CHECK_STR(lhist_clean_label(a, S("a\x7F"
                                     "b")),
              S("a b"));

    // Paths: up to 4096 bytes, printable, valid UTF-8.
    char path[4098];
    memset(path, 'p', sizeof path);
    CHECK(lhist_path_ok((Str){path, 4096}));
    CHECK(!lhist_path_ok((Str){path, 4097}));
    CHECK(lhist_path_ok(S("a b/c!d~")));
    CHECK(!lhist_path_ok(S("a\x1F"
                           "b")));
    CHECK(!lhist_path_ok(S("a\x7F"
                           "b")));
    CHECK(!lhist_path_ok(S("a\xC3")));
    CHECK(lhist_path_ok(S("caf\xC3\xA9")));

    // The labels a parse returns are its own: the text may go.
    char *copy = malloc(64);
    snprintf(copy, 64, "wye-history 1\npath p\n1 %.8s", k_sha);
    char *line = malloc(200);
    int n = snprintf(line, 200, "wye-history 1\npath p/q\n7 %s 3 kept label\n", k_sha);
    LhistIndex x;
    CHECK(lhist_parse_index(a, (Str){line, (usize)n}, &x));
    memset(line, '#', (usize)n);
    free(line);
    free(copy);
    CHECK_STR(x.path, S("p/q"));
    if (x.count == 1) CHECK_STR(x.items[0].label, S("kept label"));
    arena_free(a);
}

TEST(lhist_lists_ties_and_labels_in_order) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    // At one moment: the label put last is first, then the revisions, newest first.
    CHECK(lhist_record(d, S("f"), S("one"), 100, S("first")));
    CHECK(lhist_record(d, S("f"), S("two"), 100, S("second")));
    CHECK(lhist_label(d, S("at once"), 100));
    CHECK(lhist_label(d, S("x"), 200)); // one character is a label
    CHECK(lhist_label(d, S("later"), 300));
    CHECK(lhist_record(d, S("f"), S("three"), 50, S("earlier"))); // written last, older
    LhistEntry *list;
    u32 n = lhist_list(a, d, S("f"), &list);
    CHECK_EQ(n, 6);
    static const char *const want[] = {"later", "x", "at once", "second", "first", "earlier"};
    for (u32 i = 0; i < n && i < ARRAY_LEN(want); i++)
        CHECK_STR(list[i].label, str_from_cstr(want[i]));
    // A labels file that does not end with a line break gets one before the next label.
    Str labels = str_fmt(a, "%.*s/labels", STR_ARG(d));
    CHECK(os_write_file(str_cstr(a, labels), S("120 cut")));
    CHECK(lhist_label(d, S("after"), 130));
    CHECK_EQ(lhist_list(a, d, S("f"), &list), 5); // three revisions and both labels
    // A revision that is missing, and an index kept under another path's name.
    Str got;
    CHECK(!lhist_read(a, d, k_sha, &got));
    Str from = str_fmt(a, "%.*s/files", STR_ARG(d));
    char key[65];
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, "g", 1);
    sha256_finish(&h, key);
    Str text;
    sha256_init(&h);
    sha256_update(&h, "f", 1);
    char fkey[65];
    sha256_finish(&h, fkey);
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%.*s/%s", STR_ARG(from), fkey)), &text));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%.*s/%s", STR_ARG(from), key)), text));
    CHECK_EQ(lhist_list(a, d, S("g"), &list), 0);
    LhistDeleted *del;
    CHECK_EQ(lhist_deleted(a, d, str_fmt(a, "%s/nowhere", dir), &del), 1); // f, once
    arena_free(a);
    temp_done(dir);
}

// Many revisions written out of time order, two at each moment, with labels between them:
// the list is the model's order, newest first and, at one moment, the one written last first.
TEST(lhist_lists_many_revisions_newest_first) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    typedef struct Want {
        i64 time;
        u32 order;
        Str name;
    } Want;
    Want want[30];
    u32 count = 0;
    for (u32 i = 0; i < 24; i++) {
        i64 t = (i64)((i * 7) % 12) * 10;
        Str name = str_fmt(a, "r%u", i);
        CHECK(lhist_record(d, S("f"), name, t, name)); // contents differ: each is kept
        want[count++] = (Want){t, i, name};
    }
    for (u32 j = 0; j < 6; j++) {
        i64 t = (i64)((j * 5) % 12) * 10 + 5;
        Str name = str_fmt(a, "l%u", j);
        CHECK(lhist_label(d, name, t));
        want[count++] = (Want){t, 24 + j, name};
    }
    // Insertion sort of the model: time descending, then order descending.
    for (u32 i = 1; i < count; i++)
        for (u32 k = i; k > 0; k--) {
            Want *x = &want[k - 1], *y = &want[k];
            bool after = x->time < y->time || (x->time == y->time && x->order < y->order);
            if (!after) break;
            Want tmp = *x;
            *x = *y;
            *y = tmp;
        }
    LhistEntry *list;
    u32 n = lhist_list(a, d, S("f"), &list);
    CHECK_EQ(n, count);
    for (u32 i = 0; i < n && i < count; i++) {
        CHECK_STR(list[i].label, want[i].name);
        CHECK_EQ(list[i].time_ms, want[i].time);
    }
    arena_free(a);
    temp_done(dir);
}

// Deleted files at several moments, written out of time order: newest first, then by path.
TEST(lhist_deleted_files_many_newest_first) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    for (u32 i = 0; i < 12; i++) {
        Str rel = str_fmt(a, "p%02u", 11 - i);
        CHECK(lhist_record(d, rel, rel, (i64)((i * 5) % 6) * 10, S("")));
    }
    LhistDeleted *del;
    u32 n = lhist_deleted(a, d, str_fmt(a, "%s/nowhere", dir), &del);
    CHECK_EQ(n, 12);
    for (u32 i = 1; i < n; i++) {
        CHECK(del[i - 1].time_ms >= del[i].time_ms);
        if (del[i - 1].time_ms == del[i].time_ms) CHECK(str_cmp(del[i - 1].rel, del[i].rel) < 0);
    }
    CHECK_EQ(del[0].time_ms, 50);
    CHECK_EQ(del[n - 1].time_ms, 0);
    arena_free(a);
    temp_done(dir);
}

// Labels are appended one line each, and a control character keeps a label out.
TEST(lhist_labels_file_and_control_characters) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    CHECK(lhist_label(d, S("a"), 100));
    CHECK(lhist_label(d, S("b c"), 200));
    Str labels;
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%.*s/labels", STR_ARG(d))), &labels));
    CHECK_STR(labels, S("100 a\n200 b c\n"));
    LhistEntry *got;
    CHECK_EQ(lhist_parse_labels(a, S("5 a\037b\n"), &got), 0);
    CHECK_EQ(lhist_parse_labels(a, S("5 a\177b\n"), &got), 0);
    CHECK_EQ(lhist_parse_labels(a, S("5 a b\n"), &got), 1);
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_deleted_files_at_one_moment_by_path) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    CHECK(lhist_record(d, S("b"), S("1"), 10, S("")));
    CHECK(lhist_record(d, S("c"), S("2"), 10, S("")));
    CHECK(lhist_record(d, S("a"), S("3"), 10, S("")));
    CHECK(lhist_record(d, S("z"), S("4"), 5, S("")));
    LhistDeleted *del;
    u32 n = lhist_deleted(a, d, str_fmt(a, "%s/nowhere", dir), &del);
    CHECK_EQ(n, 4);
    static const char *const want[] = {"a", "b", "c", "z"};
    for (u32 i = 0; i < n && i < 4; i++) CHECK_STR(del[i].rel, str_from_cstr(want[i]));
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_record_refuses_only_what_is_too_big) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    char *big = malloc(LHIST_MAX_FILE_BYTES + 1);
    memset(big, 'x', LHIST_MAX_FILE_BYTES + 1);
    CHECK(!lhist_record(d, S("big"), (Str){big, LHIST_MAX_FILE_BYTES + 1}, 1, S("")));
    CHECK(lhist_record(d, S("big"), (Str){big, LHIST_MAX_FILE_BYTES}, 1, S("")));
    free(big);
    CHECK(!lhist_record(S(""), S("a"), S("x"), 1, S("")));
    CHECK(!lhist_label(S(""), S("x"), 1));
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_prune_keeps_shared_contents_and_boundaries) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    Str d = str_fmt(a, "%s/history", dir);
    // x and y share their contents: dropping x frees nothing, dropping y frees 4 bytes.
    CHECK(lhist_record(d, S("x"), S("AAAA"), 1, S("")));
    CHECK(lhist_record(d, S("y"), S("AAAA"), 2, S("")));
    CHECK(lhist_record(d, S("z"), S("BBBB"), 3, S("")));
    CHECK(lhist_record(d, S("t"), S("CCCC"), 0, S(""))); // at time 0
    CHECK(lhist_record(d, S("t"), S("DDDD"), 50, S("")));
    LhistPruned p;
    LhistLimits limits = {.max_age_ms = 1000, .max_bytes = 12};
    // Time 0 is a time like any other: t's first revision goes as the oldest.
    lhist_prune(d, 50, &limits, &p);
    CHECK_EQ(p.revisions, 1);
    CHECK_EQ(lhist_size(d), 12);
    LhistEntry *list;
    CHECK_EQ(lhist_list(a, d, S("t"), &list), 1);
    limits.max_bytes = 8;
    lhist_prune(d, 50, &limits, &p);
    CHECK_EQ(p.revisions, 2); // x, then y
    CHECK_EQ(lhist_list(a, d, S("x"), &list), 0);
    CHECK_EQ(lhist_list(a, d, S("y"), &list), 0);
    CHECK_EQ(lhist_list(a, d, S("z"), &list), 1);
    CHECK_EQ(lhist_size(d), 8);
    // Ties: at one moment the file whose index comes first in its folder (by the hash of its
    // path) goes first, and within a file the revision written first.
    CHECK(lhist_record(d, S("m"), S("m1"), 1, S("")));
    CHECK(lhist_record(d, S("m"), S("m2"), 1, S("")));
    CHECK(lhist_record(d, S("n"), S("n1"), 1, S("")));
    limits.max_bytes = 12;
    lhist_prune(d, 60, &limits, &p);
    CHECK_EQ(lhist_size(d), 12);
    char km[65], kn[65];
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, "m", 1);
    sha256_finish(&h, km);
    sha256_init(&h);
    sha256_update(&h, "n", 1);
    sha256_finish(&h, kn);
    bool m_first = strcmp(km, kn) < 0;
    Str got;
    u32 m = lhist_list(a, d, S("m"), &list);
    CHECK_EQ(m, m_first ? 1u : 2u);
    CHECK(lhist_read(a, d, list[0].sha, &got));
    CHECK_STR(got, S("m2"));
    CHECK_EQ(lhist_list(a, d, S("n"), &list), m_first ? 1u : 0u);
    // Exactly as old as the limit stays; older goes. Labels too.
    CHECK(lhist_label(d, S("edge"), 100));
    CHECK(lhist_label(d, S("gone"), 99));
    CHECK(lhist_record(d, S("e"), S("edge"), 100, S("")));
    limits = (LhistLimits){.max_age_ms = 100, .max_bytes = 1000};
    lhist_prune(d, 200, &limits, &p);
    CHECK_EQ(lhist_list(a, d, S("e"), &list), 2); // its revision and the label "edge"
    Str labels;
    CHECK(os_read_file(a, str_cstr(a, str_fmt(a, "%.*s/labels", STR_ARG(d))), &labels));
    CHECK_STR(labels, S("100 edge\n"));
    // Contents nothing names, two in one folder, go together.
    Str group = str_fmt(a, "%.*s/blobs/ff", STR_ARG(d));
    CHECK(os_make_dir(str_cstr(a, group)));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%.*s/ff01", STR_ARG(group))), S("1")));
    CHECK(os_write_file(str_cstr(a, str_fmt(a, "%.*s/ff02", STR_ARG(group))), S("22")));
    u64 before = lhist_size(d);
    lhist_prune(d, 200, &limits, &p);
    CHECK_EQ(p.files, 2);
    CHECK_EQ(lhist_size(d), before - 3);
    // Kept undo exactly as old as the limit stays; older goes, each of them.
    Str undo_dir = str_fmt(a, "%.*s/undo", STR_ARG(d));
    CHECK(os_make_dir(str_cstr(a, undo_dir)));
    char *u1 = str_cstr(a, str_fmt(a, "%.*s/one", STR_ARG(undo_dir)));
    char *u2 = str_cstr(a, str_fmt(a, "%.*s/two", STR_ARG(undo_dir)));
    char *u3 = str_cstr(a, str_fmt(a, "%.*s/three", STR_ARG(undo_dir)));
    CHECK(os_write_file(u1, S("1")) && os_write_file(u2, S("2")) && os_write_file(u3, S("3")));
    struct timeval old[2] = {{1000, 0}, {1000, 0}}, edge[2] = {{2000, 0}, {2000, 0}};
    CHECK(utimes(u1, old) == 0 && utimes(u2, old) == 0 && utimes(u3, edge) == 0);
    limits = (LhistLimits){.max_age_ms = 1000, .max_bytes = 1000};
    lhist_prune(d, 2000 * 1000 + 1000, &limits, &p);
    CHECK_EQ(p.files, 3); // the two kept undo, and the contents of e, too old by now
    CHECK(!os_file_info(u1).exists && !os_file_info(u2).exists);
    CHECK(os_file_info(u3).exists);
    arena_free(a);
    temp_done(dir);
}

typedef struct RecordArgs {
    const char *dir;
    u32 who;
} RecordArgs;

static void *record_many(void *arg) {
    RecordArgs *r = arg;
    char text[32];
    for (u32 i = 0; i < 20; i++) {
        snprintf(text, sizeof text, "%u-%u", r->who, i);
        lhist_record(str_from_cstr(r->dir), S("shared.txt"), str_from_cstr(text), i, S(""));
        lhist_label(str_from_cstr(r->dir), S("mark"), i);
    }
    scratch_release(); // lhist_record's scratch arenas belong to this thread
    return NULL;
}

// Four threads record revisions of one file and labels at once: none is lost.
TEST(lhist_records_from_threads) {
    char dir[64];
    temp_dir(dir);
    Arena *a = arena_new(0);
    char *d = str_cstr(a, str_fmt(a, "%s/history", dir));
    pthread_t threads[4];
    RecordArgs args[4];
    for (u32 i = 0; i < 4; i++) {
        args[i] = (RecordArgs){d, i};
        pthread_create(&threads[i], NULL, record_many, &args[i]);
    }
    for (u32 i = 0; i < 4; i++) pthread_join(threads[i], NULL);
    LhistEntry *list;
    CHECK_EQ(lhist_list(a, str_from_cstr(d), S("shared.txt"), &list), 80 + 80);
    LhistPruned p;
    LhistLimits limits = {.max_age_ms = 1000, .max_bytes = 1u << 20};
    lhist_prune(str_from_cstr(d), 0, &limits, &p);
    CHECK_EQ(p.revisions, 0);
    arena_free(a);
    temp_done(dir);
}

TEST(lhist_diff_text_groups_changes_by_their_context) {
    Arena *a = arena_new(0);
    // Two changes 2 * context lines apart share one group; one line more, and they do not.
    Str two = lhist_diff_text(a, S("a\nx\nx\nb\n"), S("A\nx\nx\nB\n"), S("o"), S("n"), 1);
    CHECK_STR(two, S("--- o\n+++ n\n@@ -1,4 +1,4 @@\n-a\n+A\n x\n x\n-b\n+B\n"));
    Str apart = lhist_diff_text(a, S("a\nx\nx\nx\nb\n"), S("A\nx\nx\nx\nB\n"), S("o"), S("n"), 1);
    CHECK_STR(apart, S("--- o\n+++ n\n@@ -1,2 +1,2 @@\n-a\n+A\n x\n@@ -4,2 +4,2 @@\n x\n-b\n+B\n"));
    arena_free(a);
}
