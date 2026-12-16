#include "test.h"

#include "ai/checkpoint.h"

#include <stdlib.h>
#include <string.h>

static CheckpointFile file(const char *path, const char *text) {
    return (CheckpointFile){
        .path = str_from_cstr(path), .existed = true, .text = str_from_cstr(text)};
}

// "path=text" for each file of a checkpoint, joined by ','; "?" for no such checkpoint.
static Str listed(const Checkpoints *c, u32 note, Arena *arena) {
    u32 index;
    if (!checkpoints_find(c, note, &index)) return S("?");
    CheckpointFile *files;
    u32 n = checkpoints_files(c, index, arena, &files);
    Str out = S("");
    for (u32 i = 0; i < n; i++)
        out =
            str_fmt(arena, "%.*s%s%.*s=%.*s%s%s%s%.*s", STR_ARG(out), i ? "," : "",
                    STR_ARG(files[i].path), STR_ARG(files[i].text), files[i].existed ? "" : "!",
                    files[i].deleting ? "-" : "", files[i].to.len ? ">" : "", STR_ARG(files[i].to));
    return out;
}

// Three messages, files changed in each: every checkpoint keeps what each file was at its
// message, and the one restored is the first made at the note or after it.
TEST(checkpoint_touch_in_several_notes) {
    ArenaMark scratch = scratch_begin(NULL);
    Checkpoints *c = checkpoints_new();
    CheckpointFile a = file("/p/a", "a0"), b = file("/p/b", "b0");
    CHECK(checkpoints_touch(c, 2, &a));
    CHECK(checkpoints_touch(c, 2, &b));
    a.text = S("a1"); // the agent's first change, recorded already: kept as it was
    CHECK(checkpoints_touch(c, 2, &a));
    CHECK_EQ(checkpoints_count(c), 1);
    CHECK_STR(listed(c, 2, scratch.arena), S("/p/a=a0,/p/b=b0"));
    // The next message changes a again, and makes c.
    CHECK(checkpoints_touch(c, 5, &a));
    CheckpointFile made = {.path = S("/p/c"), .existed = false};
    CHECK(checkpoints_touch(c, 5, &made));
    CHECK_EQ(checkpoints_count(c), 2);
    CHECK_STR(listed(c, 5, scratch.arena), S("/p/a=a1,/p/c=!"));
    // The file made later is recorded in the first checkpoint too: it did not exist then.
    CHECK_STR(listed(c, 2, scratch.arena), S("/p/a=a0,/p/b=b0,/p/c=!"));
    // Messages between use the next checkpoint: nothing changed in between.
    CHECK_STR(listed(c, 0, scratch.arena), listed(c, 2, scratch.arena));
    CHECK_STR(listed(c, 3, scratch.arena), listed(c, 5, scratch.arena));
    CHECK_STR(listed(c, 6, scratch.arena), S("?"));
    u32 *notes;
    CHECK_EQ(checkpoints_notes(c, scratch.arena, &notes), 2);
    CHECK_EQ(notes[0], 2);
    CHECK_EQ(notes[1], 5);
    // Texts are counted once, however many checkpoints keep them.
    CHECK_EQ(checkpoints_bytes(c), 6);
    checkpoints_free(c);
    scratch_end(scratch);
}

// Restoring the middle message forgets its checkpoint and the ones after it; the one before
// stays, with its files.
TEST(checkpoint_restore_middle_one) {
    ArenaMark scratch = scratch_begin(NULL);
    Checkpoints *c = checkpoints_new();
    CheckpointFile a = file("/p/a", "a0");
    CHECK(checkpoints_touch(c, 1, &a));
    a.text = S("a1");
    CHECK(checkpoints_touch(c, 3, &a));
    CheckpointFile b = file("/p/b", "b1");
    b.deleting = true;
    b.to = S("/p/z");
    CHECK(checkpoints_touch(c, 3, &b));
    a.text = S("a2");
    CHECK(checkpoints_touch(c, 7, &a));
    CHECK_EQ(checkpoints_count(c), 3);
    CHECK_STR(listed(c, 3, scratch.arena), S("/p/a=a1,/p/b=b1->/p/z"));
    u32 index;
    CHECK(checkpoints_find(c, 3, &index));
    CHECK_EQ(index, 1);
    checkpoints_drop_from(c, index);
    CHECK_EQ(checkpoints_count(c), 1);
    CHECK_STR(listed(c, 1, scratch.arena), S("/p/a=a0,/p/b=b1->/p/z"));
    CHECK_STR(listed(c, 2, scratch.arena), S("?"));
    CHECK_EQ(checkpoints_bytes(c), 4);
    // What was given stays when the checkpoints go.
    CheckpointFile *kept;
    u32 index0;
    CHECK(checkpoints_find(c, 0, &index0));
    CHECK_EQ(checkpoints_files(c, index0, scratch.arena, &kept), 2);
    // Out of range: nothing; one past the last too.
    CheckpointFile *none;
    CHECK_EQ(checkpoints_files(c, checkpoints_count(c), scratch.arena, &none), 0);
    CHECK(!checkpoints_complete(c, checkpoints_count(c)));
    CheckpointFile *files;
    CHECK_EQ(checkpoints_files(c, 9, scratch.arena, &files), 0);
    CHECK(!checkpoints_complete(c, 9));
    checkpoints_drop_from(c, 0);
    CHECK_EQ(checkpoints_count(c), 0);
    CHECK_EQ(checkpoints_bytes(c), 0);
    CHECK_STR(kept[0].path, S("/p/a"));
    CHECK_STR(kept[0].text, S("a0"));
    CHECK_STR(kept[1].to, S("/p/z"));
    checkpoints_free(c);
    checkpoints_free(NULL);
    // None at all: nothing to give.
    c = checkpoints_new();
    CHECK_EQ(checkpoints_files(c, 0, scratch.arena, &none), 0);
    CHECK(!checkpoints_complete(c, 0));
    checkpoints_free(c);
    scratch_end(scratch);
}

// A note older than the last checkpoint's is taken as that one: no checkpoint goes back in
// time, and none is made for it.
TEST(checkpoint_older_note_taken_as_last) {
    ArenaMark scratch = scratch_begin(NULL);
    Checkpoints *c = checkpoints_new();
    CheckpointFile a = file("/p/a", "a0"), b = file("/p/b", "b0");
    CHECK(checkpoints_touch(c, 4, &a));
    CHECK(checkpoints_touch(c, 1, &b));
    CHECK_EQ(checkpoints_count(c), 1);
    u32 *notes;
    checkpoints_notes(c, scratch.arena, &notes);
    CHECK_EQ(notes[0], 4);
    CHECK_STR(listed(c, 4, scratch.arena), S("/p/a=a0,/p/b=b0"));
    checkpoints_free(c);
    scratch_end(scratch);
}

// Past CHECKPOINT_MAX_BYTES a record is refused: the checkpoints that lack the file say they
// are not complete; the next message's checkpoint is.
TEST(checkpoint_byte_limit) {
    ArenaMark scratch = scratch_begin(NULL);
    Checkpoints *c = checkpoints_new();
    usize half = CHECKPOINT_MAX_BYTES / 2;
    char *big = malloc(half + 1);
    memset(big, 'x', half + 1);
    CheckpointFile a = {.path = S("/p/a"), .existed = true, .text = {big, half}};
    CHECK(checkpoints_touch(c, 1, &a));
    CheckpointFile b = {.path = S("/p/b"), .existed = true, .text = {big, half}};
    CHECK(checkpoints_touch(c, 1, &b));
    CHECK_EQ(checkpoints_bytes(c), CHECKPOINT_MAX_BYTES);
    CHECK(checkpoints_complete(c, 0));
    CheckpointFile d = file("/p/d", "1");
    CHECK(!checkpoints_touch(c, 1, &d));
    CHECK(!checkpoints_complete(c, 0));
    CHECK_EQ(checkpoints_bytes(c), CHECKPOINT_MAX_BYTES);
    // The refused file is not among those given back.
    CheckpointFile *files;
    CHECK_EQ(checkpoints_files(c, 0, scratch.arena, &files), 2);
    CHECK_STR(files[1].path, S("/p/b"));
    // Touched again, later: the first checkpoint still cannot bring it back, and does not
    // take a later state for the first.
    CHECK(!checkpoints_touch(c, 2, &d));
    CHECK(!checkpoints_complete(c, 1));
    // The second message's checkpoint has no room for a either; touched again, a is known
    // to be lost there, and needs nothing more.
    CHECK(!checkpoints_touch(c, 2, &a));
    CHECK(checkpoints_touch(c, 2, &a));
    CHECK_EQ(checkpoints_files(c, 1, scratch.arena, &files), 0);
    CheckpointFile empty = file("/p/e", "");
    CHECK(checkpoints_touch(c, 2, &empty)); // no text: it fits
    // After a restore, room again.
    checkpoints_drop_from(c, 0);
    CHECK_EQ(checkpoints_bytes(c), 0);
    CHECK(checkpoints_touch(c, 3, &d));
    CHECK(checkpoints_complete(c, 0));
    // One byte past the limit at once.
    CheckpointFile huge = {.path = S("/p/h"), .existed = true, .text = {big, half}};
    CheckpointFile huge2 = {.path = S("/p/h2"), .existed = true, .text = {big, half}};
    CHECK(checkpoints_touch(c, 3, &huge));
    CHECK(!checkpoints_touch(c, 3, &huge2));
    CHECK_EQ(checkpoints_bytes(c), half + 1);
    free(big);
    checkpoints_free(c);
    scratch_end(scratch);
}

// An edited message sent again: its checkpoint and the later ones are forgotten.
TEST(checkpoint_forget_notes) {
    ArenaMark scratch = scratch_begin(NULL);
    Checkpoints *c = checkpoints_new();
    CheckpointFile a = file("/p/a", "a");
    for (u32 note = 2; note <= 10; note += 2) CHECK(checkpoints_touch(c, note, &a));
    CHECK_EQ(checkpoints_count(c), 5);
    checkpoints_forget_notes(c, 5);
    CHECK_EQ(checkpoints_count(c), 2);
    u32 *notes;
    checkpoints_notes(c, scratch.arena, &notes);
    CHECK_EQ(notes[1], 4);
    checkpoints_forget_notes(c, 4);
    CHECK_EQ(checkpoints_count(c), 1);
    checkpoints_forget_notes(c, 99); // none from there: nothing
    CHECK_EQ(checkpoints_count(c), 1);
    checkpoints_forget_notes(c, 0);
    CHECK_EQ(checkpoints_count(c), 0);
    checkpoints_free(c);
    scratch_end(scratch);
}

// Past CHECKPOINT_MAX the oldest go first.
TEST(checkpoint_max_drops_oldest) {
    ArenaMark scratch = scratch_begin(NULL);
    Checkpoints *c = checkpoints_new();
    CheckpointFile a = file("/p/a", "aa");
    for (u32 note = 0; note < CHECKPOINT_MAX + 3; note++) {
        char text[16];
        snprintf(text, sizeof text, "%u", note);
        CheckpointFile f =
            file(str_cstr(scratch.arena, str_fmt(scratch.arena, "/p/%u", note)), text);
        CHECK(checkpoints_touch(c, note, &f));
    }
    CHECK_EQ(checkpoints_count(c), CHECKPOINT_MAX);
    u32 *notes;
    CHECK_EQ(checkpoints_notes(c, scratch.arena, &notes), CHECKPOINT_MAX);
    CHECK_EQ(notes[0], 3);
    CHECK_EQ(notes[CHECKPOINT_MAX - 1], CHECKPOINT_MAX + 2);
    // The first one left has every file from its message on.
    CheckpointFile *files;
    CHECK_EQ(checkpoints_files(c, 0, scratch.arena, &files), CHECKPOINT_MAX);
    CHECK_STR(files[0].path, S("/p/3"));
    // The texts of the dropped files are no longer counted: "3".."258".
    usize bytes = 0;
    for (u32 note = 3; note < CHECKPOINT_MAX + 3; note++)
        bytes += (usize)snprintf(NULL, 0, "%u", note);
    CHECK_EQ(checkpoints_bytes(c), bytes);
    CHECK(checkpoints_touch(c, CHECKPOINT_MAX + 2, &a));
    checkpoints_free(c);
    scratch_end(scratch);
}
