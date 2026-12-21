#include "test.h"

#include "base/array.h"
#include "base/rng.h"
#include "converge.h"
#include "text/buffer.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static bool text_is(const Buffer *b, const char *want) {
    ArenaMark scratch = scratch_begin(NULL);
    Str got = rope_to_str(buf_text(b), scratch.arena);
    bool ok = str_eq(got, str_from_cstr(want));
    if (!ok) fprintf(stderr, "    text is \"%.*s\", expected \"%s\"\n", STR_ARG(got), want);
    scratch_end(scratch);
    return ok;
}

// Sends through the wire format, as the network will.
static ApplyResult send(Buffer *to, const Operation *op) {
    ByteBuf enc = {0};
    op_encode(op, &enc);
    Operation *dec = op_decode(enc.items, enc.len, NULL);
    ASSERT(dec != NULL);
    ApplyResult res = buf_apply(to, dec);
    op_free(dec);
    array_free(&enc);
    return res;
}

TEST(buffer_local_edits) {
    Buffer *b = buf_new(1, S("hello world"));
    CHECK(buf_edit(b, 5, 5, S(",")) != NULL);
    CHECK(text_is(b, "hello, world"));
    buf_edit(b, 0, 5, S("goodbye"));
    CHECK(text_is(b, "goodbye, world"));
    buf_edit(b, 7, 14, S(""));
    CHECK(text_is(b, "goodbye"));
    CHECK(buf_edit(b, 3, 3, S("")) == NULL); // nothing to do
    buf_edit(b, 100, 200, S("!"));           // clamped to the end
    CHECK(text_is(b, "goodbye!"));
    buf_check(b);
    CHECK_EQ(buf_op_count(b), 4);
    buf_free(b);
}

// A file loaded on another thread reaches the buffer its views already hold as its base text.
TEST(buffer_adopt_base) {
    Buffer *b = buf_new(2, S(""));
    Selection none = {ANCHOR_MIN, ANCHOR_MIN, 0};
    buf_set_selections(b, &none, 1); // a cursor moved while it loaded
    Buffer *loaded = buf_new(1, S("one\ntwo\nthree"));
    CHECK(buf_adopt_base(b, loaded));
    buf_free(loaded);
    buf_check(b);
    CHECK(text_is(b, "one\ntwo\nthree"));
    CHECK_STR(buf_base_text(b), S("one\ntwo\nthree"));
    CHECK_EQ(buf_replica(b), 2);
    CHECK(!buf_can_undo(b));
    // Followers see one insertion of the whole text at the start.
    usize n;
    const TextEdit *e = buf_text_edits(b, 0, &n);
    CHECK_EQ(n, 1);
    CHECK_EQ(e[0].start, 0);
    CHECK_EQ(e[0].row, 0);
    CHECK_EQ(e[0].col, 0);
    CHECK_EQ(e[0].old_len, 0);
    CHECK_EQ(e[0].old_lines, 0);
    CHECK_EQ(e[0].old_tail, 0);
    CHECK_EQ(e[0].new_len, 13);
    CHECK_EQ(e[0].new_lines, 2);
    CHECK_EQ(e[0].new_tail, 5);
    // Anchors, edits, undo, and another replica built from the base text and the operations.
    Anchor at = buf_anchor_at(b, 4, BIAS_LEFT);
    const Operation *op = buf_edit(b, 0, 3, S("ONE"));
    Buffer *other = buf_new(1, buf_base_text(b));
    CHECK_EQ(send(other, op), APPLY_OK);
    CHECK(text_is(other, "ONE\ntwo\nthree"));
    CHECK_EQ(buf_anchor_offset(b, at), 4);
    CHECK(buf_undo(b) != NULL);
    CHECK(text_is(b, "one\ntwo\nthree"));
    buf_free(other);

    // Never into a buffer that holds text or was written to, nor from one that was.
    Buffer *full = buf_new(1, S("x"));
    Buffer *src = buf_new(1, S("y"));
    CHECK(!buf_adopt_base(full, src));
    Buffer *edited = buf_new(1, S(""));
    buf_edit(edited, 0, 0, S("z"));
    buf_edit(edited, 0, 1, S(""));
    CHECK(!buf_adopt_base(edited, src));
    Buffer *empty = buf_new(1, S(""));
    buf_edit(src, 0, 0, S("w"));
    CHECK(!buf_adopt_base(empty, src));
    CHECK(text_is(empty, ""));
    CHECK(text_is(src, "wy"));
    // Nor with an operation waiting for another, on either side.
    Buffer *author = buf_new(3, S(""));
    buf_edit(author, 0, 0, S("a"));
    const Operation *later = buf_edit(author, 1, 1, S("b"));
    Buffer *waiting = buf_new(1, S("")), *waiting_from = buf_new(1, S("")),
           *fresh = buf_new(1, S("q"));
    CHECK_EQ(send(waiting, later), APPLY_DEFERRED);
    CHECK_EQ(send(waiting_from, later), APPLY_DEFERRED);
    CHECK(!buf_adopt_base(waiting, fresh));
    CHECK(!buf_adopt_base(empty, waiting_from));
    CHECK(text_is(waiting, "") && text_is(fresh, "q"));
    buf_free(fresh);
    buf_free(waiting_from);
    buf_free(waiting);
    buf_free(author);
    // An empty text is adopted, and logs nothing.
    Buffer *nothing = buf_new(1, S(""));
    CHECK(buf_adopt_base(empty, nothing));
    CHECK_EQ(buf_text_edit_count(empty), 0);
    buf_free(nothing);
    buf_free(empty);
    buf_free(edited);
    buf_free(src);
    buf_free(full);
    buf_free(b);
}

TEST(buffer_edit_clips_to_code_points) {
    Buffer *b = buf_new(1, S("a\xC3\xA9z")); // a, e-acute (2 bytes), z
    buf_edit(b, 2, 2, S("-"));               // inside the e-acute: moved before it
    CHECK(text_is(b, "a-\xC3\xA9z"));
    buf_edit(b, 3, 4, S("")); // half of it: the whole character goes
    CHECK(text_is(b, "a-z"));
    buf_check(b);
    buf_free(b);
}

// One replica against a plain string, including undo and redo.
TEST(buffer_single_replica_matches_model) {
    static const char *words[] = {"a", "bc", "\n", "\xC3\xA9", "\xF0\x9F\x99\x82", "wxyz ", ""};
    Rng rng = rng_seed(21);
    for (int round = 0; round < 10; round++) {
        Buffer *b = buf_new(1, S("seed text\n"));
        if (round % 2) buf_debug_set_locator_space(b, 1ull << 40, 256);
        // history[i] is the text after i transactions; `at` is where we are.
        Array(char *) history = {0};
        ArenaMark scratch = scratch_begin(NULL);
        array_push(&history, str_cstr(scratch.arena, S("seed text\n")));
        usize at = 0;
        for (int step = 0; step < 400; step++) {
            u32 action = rng_below(&rng, 10);
            if (action < 7) {
                u32 len = buf_len(b);
                u32 start = rng_below(&rng, len + 1);
                u32 end = MIN(len, start + (rng_below(&rng, 3) ? 0 : rng_below(&rng, 8)));
                Str text = str_from_cstr(words[rng_below(&rng, ARRAY_LEN(words))]);
                if (!buf_edit(b, start, end, text)) continue;
                history.len = at + 1; // a new edit drops the redo branch
                array_push(&history,
                           str_cstr(scratch.arena, rope_to_str(buf_text(b), scratch.arena)));
                at++;
            } else if (action < 9) {
                const Operation *op = buf_undo(b);
                CHECK((op != NULL) == (at > 0));
                if (op) at--;
            } else {
                const Operation *op = buf_redo(b);
                CHECK((op != NULL) == (at + 1 < history.len));
                if (op) at++;
            }
            if (!text_is(b, history.items[at])) {
                CHECK(!"buffer diverged from the model");
                break;
            }
        }
        buf_check(b);
        scratch_end(scratch);
        array_free(&history);
        buf_free(b);
    }
}

TEST(buffer_transactions_group_undo) {
    Buffer *b = buf_new(1, S("abc"));
    buf_transaction_begin(b);
    buf_edit(b, 0, 0, S("1"));
    buf_transaction_begin(b); // nested
    buf_edit(b, 2, 2, S("2"));
    buf_transaction_end(b);
    buf_edit(b, 5, 5, S("3"));
    CHECK(buf_undo(b) == NULL); // not while a transaction is open
    buf_transaction_end(b);
    buf_edit(b, 0, 0, S("x"));
    CHECK(text_is(b, "x1a2bc3"));
    buf_undo(b);
    CHECK(text_is(b, "1a2bc3"));
    buf_undo(b);
    CHECK(text_is(b, "abc"));
    CHECK(buf_undo(b) == NULL);
    buf_redo(b);
    CHECK(text_is(b, "1a2bc3"));
    buf_redo(b);
    CHECK(text_is(b, "x1a2bc3"));
    CHECK(buf_redo(b) == NULL);
    buf_check(b);
    buf_free(b);
}

TEST(buffer_concurrent_inserts_converge) {
    Buffer *a = buf_new(1, S("ac"));
    Buffer *b = buf_new(2, S("ac"));
    const Operation *oa = buf_edit(a, 1, 1, S("X"));
    const Operation *ob = buf_edit(b, 1, 1, S("Y"));
    CHECK_EQ(send(b, oa), APPLY_OK);
    CHECK_EQ(send(a, ob), APPLY_OK);
    CHECK(rope_eq(buf_text(a), buf_text(b)));
    // Same Lamport value: the larger replica id goes first.
    CHECK(text_is(a, "aYXc"));
    CHECK_EQ(send(a, ob), APPLY_DUPLICATE);
    buf_check(a);
    buf_check(b);
    buf_free(a);
    buf_free(b);
}

TEST(buffer_concurrent_delete_and_insert) {
    Buffer *a = buf_new(1, S("hello world"));
    Buffer *b = buf_new(2, S("hello world"));
    const Operation *del = buf_edit(a, 0, 11, S(""));      // a deletes everything
    const Operation *ins = buf_edit(b, 5, 5, S(" brave")); // b inserts in the middle
    send(b, del);
    send(a, ins);
    CHECK(text_is(a, " brave")); // the concurrent insertion survives
    CHECK(text_is(b, " brave"));
    buf_check(a);
    buf_check(b);
    buf_free(a);
    buf_free(b);
}

TEST(buffer_defers_out_of_order_operations) {
    Buffer *a = buf_new(1, S(""));
    Buffer *b = buf_new(2, S(""));
    const Operation *o1 = buf_edit(a, 0, 0, S("one"));
    const Operation *o2 = buf_edit(a, 3, 3, S(" two"));
    const Operation *o3 = buf_edit(a, 0, 3, S("ONE"));
    const Operation *o4 = buf_undo(a);
    CHECK_EQ(send(b, o4), APPLY_DEFERRED);
    CHECK_EQ(send(b, o3), APPLY_DEFERRED);
    CHECK_EQ(send(b, o2), APPLY_DEFERRED);
    CHECK(text_is(b, ""));
    CHECK_EQ(buf_deferred_count(b), 3);
    CHECK_EQ(send(b, o1), APPLY_OK);
    CHECK_EQ(buf_deferred_count(b), 0);
    CHECK(text_is(b, "one two"));
    CHECK(text_is(a, "one two"));
    CHECK(version_eq(buf_version(a), buf_version(b)));
    buf_check(b);
    buf_free(a);
    buf_free(b);
}

TEST(buffer_undo_only_reverts_own_edits) {
    Buffer *a = buf_new(1, S("base"));
    Buffer *b = buf_new(2, S("base"));
    const Operation *oa = buf_edit(a, 0, 0, S("A-"));
    send(b, oa);
    const Operation *ob = buf_edit(b, 6, 6, S("-B"));
    send(a, ob);
    CHECK(text_is(a, "A-base-B"));
    // a's undo removes a's edit and leaves b's later one alone.
    const Operation *ua = buf_undo(a);
    CHECK(text_is(a, "base-B"));
    CHECK(buf_undo(a) == NULL);
    send(b, ua);
    CHECK(text_is(b, "base-B"));
    // Undoing a deletion brings back text, even when the other side edited inside it.
    const Operation *del = buf_edit(b, 0, 4, S(""));
    const Operation *ins = buf_edit(a, 2, 2, S("__"));
    send(a, del);
    send(b, ins);
    CHECK(text_is(a, "__-B"));
    const Operation *ub = buf_undo(b);
    send(a, ub);
    CHECK(text_is(a, "ba__se-B"));
    CHECK(text_is(b, "ba__se-B"));
    const Operation *rb = buf_redo(b);
    send(a, rb);
    CHECK(text_is(a, "__-B"));
    buf_check(a);
    buf_check(b);
    buf_free(a);
    buf_free(b);
}

TEST(buffer_anchors_follow_text) {
    Buffer *b = buf_new(1, S("hello world"));
    Anchor left = buf_anchor_at(b, 6, BIAS_LEFT);   // after the space
    Anchor right = buf_anchor_at(b, 6, BIAS_RIGHT); // before the w
    Anchor start = buf_anchor_at(b, 0, BIAS_LEFT);
    Anchor end = buf_anchor_at(b, 11, BIAS_RIGHT);
    buf_edit(b, 0, 0, S(">> "));
    CHECK_EQ(buf_anchor_offset(b, left), 9);
    CHECK_EQ(buf_anchor_offset(b, right), 9);
    // Text typed exactly at the anchor: the bias decides which side it lands on.
    buf_edit(b, 9, 9, S("big "));
    CHECK(text_is(b, ">> hello big world"));
    CHECK_EQ(buf_anchor_offset(b, left), 9);
    CHECK_EQ(buf_anchor_offset(b, right), 13);
    // Deleting around an anchor collapses it to the deletion point...
    buf_edit(b, 3, 15, S(""));
    CHECK(text_is(b, ">> rld"));
    CHECK_EQ(buf_anchor_offset(b, left), 3);
    CHECK_EQ(buf_anchor_offset(b, right), 3);
    // ...and undo puts it back.
    buf_undo(b);
    CHECK_EQ(buf_anchor_offset(b, right), 13);
    buf_edit(b, buf_len(b), buf_len(b), S("!"));
    CHECK_EQ(buf_anchor_offset(b, start), 0);
    CHECK_EQ(buf_anchor_offset(b, end), buf_len(b));
    // An anchor into text this replica has never seen does not resolve.
    Anchor unknown = {{9, 99}, 0, BIAS_RIGHT};
    u32 off;
    BufferSnapshot snap = buf_snapshot(b);
    CHECK(!snapshot_anchor_resolve(&snap, unknown, &off));
    CHECK(snapshot_anchor_resolve(&snap, right, &off) && off == 13);
    snapshot_free(&snap);
    buf_free(b);
}

// What was typed since a snapshot was taken is found again in a later one.
TEST(buffer_snapshot_finds_text_it_has_not_seen) {
    Buffer *b = buf_new(1, S("one two three"));
    BufferSnapshot before = buf_snapshot(b);
    u32 start = 99, stop = 99;
    CHECK(!snapshot_next_unseen(&before, &before.version, 0, 13, &start, &stop));
    buf_edit(b, 4, 4, S("[]"));
    buf_edit(b, 5, 5, S("x")); // inside what was just typed: one stretch, "[x]"
    buf_edit(b, 0, 2, S(""));  // a deletion is not text
    buf_edit(b, buf_len(b), buf_len(b), S("!"));
    CHECK(text_is(b, "e [x]two three!"));
    BufferSnapshot now = buf_snapshot(b);
    CHECK(snapshot_next_unseen(&now, &before.version, 0, 99, &start, &stop));
    CHECK_EQ(start, 2);
    CHECK_EQ(stop, 5);
    // From the middle of a stretch, and up to the middle of one.
    CHECK(snapshot_next_unseen(&now, &before.version, 3, 99, &start, &stop));
    CHECK_EQ(start, 3);
    CHECK_EQ(stop, 5);
    CHECK(snapshot_next_unseen(&now, &before.version, 0, 4, &start, &stop));
    CHECK_EQ(start, 2);
    CHECK_EQ(stop, 4);
    CHECK(snapshot_next_unseen(&now, &before.version, 5, 99, &start, &stop));
    CHECK_EQ(start, 14);
    CHECK_EQ(stop, 15);
    CHECK(!snapshot_next_unseen(&now, &before.version, 5, 14, &start, &stop));
    CHECK(!snapshot_next_unseen(&now, &before.version, 15, 99, &start, &stop));
    CHECK(!snapshot_next_unseen(&now, &before.version, 7, 7, &start, &stop));
    // Against its own version a snapshot has seen everything.
    CHECK(!snapshot_next_unseen(&now, &now.version, 0, 99, &start, &stop));
    snapshot_free(&before);
    snapshot_free(&now);
    buf_free(b);
}

TEST(buffer_selections_replicate) {
    Buffer *a = buf_new(1, S("one two three"));
    Buffer *b = buf_new(2, S("one two three"));
    Selection sel = {buf_anchor_at(a, 4, BIAS_RIGHT), buf_anchor_at(a, 7, BIAS_LEFT), 0};
    // Selection operations are only valid until the next one: keep a copy.
    Operation *first = op_clone(buf_set_selections(a, &sel, 1));
    Selection sel2 = {buf_anchor_at(a, 8, BIAS_RIGHT), buf_anchor_at(a, 13, BIAS_LEFT), 1};
    const Operation *second = buf_set_selections(a, &sel2, 1);
    // Delivered out of order: the newer set wins.
    send(b, second);
    send(b, first);
    op_free(first);
    const Operation *edit = buf_edit(b, 0, 0, S("zero "));
    send(a, edit);
    u32 count = 0;
    const Selection *seen = buf_selections(b, 1, &count);
    CHECK_EQ(count, 1);
    CHECK_EQ(buf_anchor_offset(b, seen[0].start), 13);
    CHECK_EQ(buf_anchor_offset(b, seen[0].end), 18);
    CHECK_EQ(seen[0].reversed, 1);
    CHECK(buf_selections(b, 7, &count) == NULL && count == 0);
    buf_free(a);
    buf_free(b);
}

TEST(buffer_relabels_when_locators_run_out) {
    Buffer *b = buf_new(1, S("end"));
    // Always inserting at the front halves the same gap again and again.
    for (int i = 0; i < 2000; i++) buf_edit(b, 0, 0, S("x"));
    CHECK(buf_debug_relabel_count(b) > 0);
    CHECK_EQ(buf_len(b), 2003);
    Anchor a = buf_anchor_at(b, 1000, BIAS_RIGHT);
    for (int i = 0; i < 300; i++) buf_edit(b, 500, 500, S("y"));
    CHECK_EQ(buf_anchor_offset(b, a), 1300);
    buf_check(b);
    buf_free(b);
}

TEST(buffer_snapshot_is_immutable) {
    Buffer *b = buf_new(1, S("snapshot me"));
    Anchor a = buf_anchor_at(b, 9, BIAS_RIGHT);
    BufferSnapshot snap = buf_snapshot(b);
    buf_edit(b, 0, 8, S(""));
    buf_edit(b, 0, 0, S("changed "));
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(rope_to_str(&snap.text, scratch.arena), S("snapshot me"));
    scratch_end(scratch);
    u32 off;
    CHECK(snapshot_anchor_resolve(&snap, a, &off) && off == 9);
    CHECK_EQ(buf_anchor_offset(b, a), 9);
    CHECK(text_is(b, "changed  me"));
    snapshot_free(&snap);
    buf_free(b);
}

typedef struct SnapReader {
    BufferSnapshot snap;
    Anchor anchor;
    u32 expect_len, expect_offset;
    bool ok;
} SnapReader;

static void *snap_reader_main(void *arg) {
    SnapReader *r = arg;
    r->ok = true;
    for (int i = 0; i < 50; i++) {
        u32 off = 0;
        if (rope_len(&r->snap.text) != r->expect_len) r->ok = false;
        if (!snapshot_anchor_resolve(&r->snap, r->anchor, &off) || off != r->expect_offset)
            r->ok = false;
        if (rope_summary_at(&r->snap.text, r->expect_len / 2).bytes != r->expect_len / 2)
            r->ok = false;
    }
    snapshot_free(&r->snap);
    return NULL;
}

// Background work gets snapshots; the live buffer keeps changing meanwhile.
TEST(buffer_snapshots_read_from_threads) {
    Buffer *b = buf_new(1, S(""));
    for (int i = 0; i < 300; i++) buf_edit(b, buf_len(b), buf_len(b), S("some text\n"));
    enum { THREADS = 4 };
    pthread_t threads[THREADS];
    SnapReader readers[THREADS];
    Rng rng = rng_seed(9);
    for (int t = 0; t < THREADS; t++) {
        u32 at = rng_below(&rng, buf_len(b));
        readers[t] =
            (SnapReader){buf_snapshot(b), buf_anchor_at(b, at, BIAS_RIGHT), buf_len(b), at, false};
        pthread_create(&threads[t], NULL, snap_reader_main, &readers[t]);
        for (int i = 0; i < 200; i++) {
            u32 pos = rng_below(&rng, buf_len(b) + 1);
            buf_edit(b, pos, MIN(buf_len(b), pos + rng_below(&rng, 5)), S("edit"));
        }
    }
    for (int t = 0; t < THREADS; t++) {
        pthread_join(threads[t], NULL);
        CHECK(readers[t].ok);
    }
    buf_check(b);
    buf_free(b);
}

TEST(op_codec_roundtrip_and_garbage) {
    Buffer *b = buf_new(3, S("abc"));
    buf_edit(b, 1, 2, S("\xE6\x97\xA5"));
    buf_undo(b);
    Selection sel = {buf_anchor_at(b, 1, BIAS_RIGHT), ANCHOR_MAX, 1};
    buf_set_selections(b, &sel, 1);
    for (usize i = 0; i < buf_op_count(b); i++) {
        const Operation *op = buf_op(b, i);
        ByteBuf enc = {0};
        op_encode(op, &enc);
        usize used = 0;
        Operation *dec = op_decode(enc.items, enc.len, &used);
        CHECK(dec != NULL && used == enc.len);
        if (dec) CHECK(op_eq(op, dec));
        op_free(dec);
        // Every truncation is rejected rather than misread.
        for (usize cut = 0; cut < enc.len; cut++) {
            Operation *partial = op_decode(enc.items, cut, NULL);
            CHECK(partial == NULL);
            op_free(partial);
        }
        array_free(&enc);
    }
    static const u8 huge_count[] = {OP_EDIT, 1, 1, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
    CHECK(op_decode(huge_count, sizeof huge_count, NULL) == NULL);
    static const u8 bad_kind[] = {9, 1, 1, 0};
    CHECK(op_decode(bad_kind, sizeof bad_kind, NULL) == NULL);

    // Structurally valid but nonsensical operations are refused.
    Operation bad = {.kind = OP_EDIT, .id = {0, 5}, .start = 0, .end = 0};
    bad.text = "x";
    bad.text_len = 1;
    CHECK_EQ(buf_apply(b, &bad), APPLY_INVALID); // replica 0 is reserved
    bad.id = (OpId){2, 1};
    bad.start = 3, bad.end = 1;
    CHECK_EQ(buf_apply(b, &bad), APPLY_INVALID); // inverted range
    bad.start = 0, bad.end = 0;
    bad.text = "\xFF";
    CHECK_EQ(buf_apply(b, &bad), APPLY_INVALID); // not UTF-8
    bad.text = "ok";
    bad.text_len = 2;
    // The last number there is leaves none for the edit after it.
    bad.id = (OpId){2, UINT32_MAX};
    CHECK_EQ(buf_apply(b, &bad), APPLY_INVALID);
    bad.id = (OpId){2, 1};
    bad.start = 500, bad.end = 900; // beyond the text: clamped, not fatal
    CHECK_EQ(buf_apply(b, &bad), APPLY_OK);
    buf_check(b);
    buf_free(b);
}

// A short run of the convergence fuzzer on every test run. `make converge`
// runs the same thing for hours.
TEST(convergence_random_scripts) {
    Rng rng = rng_seed(2024);
    enum { MAX = 2000 };
    u8 *script = malloc(MAX);
    for (int i = 0; i < 80; i++) {
        usize len = rng_below(&rng, MAX);
        u32 style = rng_below(&rng, 2);
        for (usize k = 0; k < len; k++) {
            u64 x = rng_next(&rng);
            script[k] = style ? (u8)x : (u8)(x % 24);
        }
        converge_run(script, len, i % 3 == 0 ? 5 : 0);
    }
    free(script);
}

// The estimate of what a buffer holds: its text (visible, hidden by an edit, and as loaded),
// each operation kept with the text it carries, and each undo and redo step; bookkeeping adds
// a little, never kilobytes an edit.
TEST(buffer_memory_counts_text_and_history) {
    char big[4096];
    memset(big, 'x', sizeof big);
    Buffer *b = buf_new(1, (Str){big, sizeof big});
    usize start = buf_memory(b);
    // The text as loaded and the visible one.
    CHECK(start >= 2 * sizeof big && start < 2 * sizeof big + 4096);
    // One edit of 4 KB: the text and the operation that carries it.
    buf_edit(b, 5, 5, (Str){big, sizeof big});
    usize grown = buf_memory(b);
    CHECK(grown >= start + 2 * sizeof big + sizeof(Operation));
    CHECK(grown <= start + 2 * sizeof big + 2048);
    // Deleted text is kept, hidden, for undo and for other replicas.
    buf_edit(b, 0, buf_len(b), S(""));
    usize hidden = buf_memory(b);
    CHECK(hidden >= grown + sizeof(Operation));
    CHECK(hidden <= grown + 2048);
    // A hundred edits of 1 KB: the text, and an operation that carries it, each.
    for (u32 i = 0; i < 100; i++) buf_edit(b, buf_len(b), buf_len(b), (Str){big, 1024});
    usize many = buf_memory(b);
    CHECK(many >= hidden + 100 * (2 * 1024 + sizeof(Operation)));
    CHECK(many <= hidden + 100 * (2 * 1024 + 1024));
    // Undone, they move to the redo steps and their text is hidden: still held.
    while (buf_can_undo(b)) buf_undo(b);
    usize undone = buf_memory(b);
    CHECK(undone >= many + 100 * sizeof(OpId));
    CHECK(undone <= many + 100 * 1024);
    buf_free(b);
}

// A peer may send an edit that cuts a character in two: the text would stop being UTF-8.
TEST(buffer_refuses_an_edit_inside_a_character) {
    Arena *a = arena_new(0);
    Buffer *b = buf_new(1, S("a\xC3\xA9z")); // a, e acute, z
    buf_edit(b, 4, 4, S("\xE2\x82\xAC"));    // a euro sign at the end, as an insertion
    Operation in = {.kind = OP_EDIT, .id = {2, 5}, .start = 2, .end = 2};
    in.version = version_clone(buf_version(b));
    in.text = "x";
    in.text_len = 1;
    CHECK_EQ(buf_apply(b, &in), APPLY_INVALID); // inserts inside the e acute
    in.start = 1, in.end = 2;
    in.text_len = 0;
    CHECK_EQ(buf_apply(b, &in), APPLY_INVALID); // removes its first byte
    in.start = 3, in.end = 5;
    CHECK_EQ(buf_apply(b, &in), APPLY_INVALID); // ends inside the euro sign
    CHECK_STR(rope_to_str(buf_text(b), a), S("a\xC3\xA9z\xE2\x82\xAC"));
    in.start = 1, in.end = 3;
    CHECK_EQ(buf_apply(b, &in), APPLY_OK); // the whole character
    CHECK_STR(rope_to_str(buf_text(b), a), S("az\xE2\x82\xAC"));
    // The removed character is still there for an author who had not seen it go.
    Operation late = {.kind = OP_EDIT, .id = {3, 5}, .start = 2, .end = 2};
    late.version = version_clone(&in.version);
    late.text = "y";
    late.text_len = 1;
    CHECK_EQ(buf_apply(b, &late), APPLY_INVALID);
    CHECK_STR(rope_to_str(buf_text(b), a), S("az\xE2\x82\xAC"));
    buf_check(b);
    version_free(&in.version);
    version_free(&late.version);
    buf_free(b);
    arena_free(a);
}
