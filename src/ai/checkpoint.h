// ai/checkpoint: what the files were before each message of a thread, so that they can be put
// back as they were when the message was sent ("Restore Checkpoint"). Headless.
//
// A checkpoint belongs to a message of the person's, named by its note in the transcript. It is
// made the first time the agent changes a file while working on that message, and it keeps, for
// each file changed from then on, what the file was before its first change: its text, whether
// it existed, and the deletion or new name the agent had proposed for it at that moment. A file
// changed later is recorded in every checkpoint that does not have it yet, since it was the same
// at each of their messages. Restoring the checkpoint of a message gives those states back; the
// checkpoints of that message and of the messages after it are then forgotten, since the files
// are now as they were before all of them.
#ifndef WYE_AI_CHECKPOINT_H
#define WYE_AI_CHECKPOINT_H

#include "base/arena.h"
#include "base/str.h"

#define CHECKPOINT_MAX 256          // checkpoints kept in a thread; the oldest go first
#define CHECKPOINT_MAX_BYTES MB(64) // texts kept in a thread at most; past it, nothing more is

typedef struct Checkpoints Checkpoints;

// What a file was at a checkpoint.
typedef struct CheckpointFile {
    Str path;      // absolute
    bool existed;  // false: the agent made the file after the message
    Str text;      // its text then; empty when it did not exist
    bool deleting; // the agent had proposed deleting it
    Str to;        // the new name the agent had proposed for it; empty for none
} CheckpointFile;

Checkpoints *checkpoints_new(void);
void checkpoints_free(Checkpoints *c);

// The agent is about to change `file->path` while working on the message of `note`: every
// checkpoint that has no record of the file gets this one, and the message's checkpoint is made
// first if it has none. A note older than the last checkpoint's is taken as that one. Returns
// false when the record was not kept: the texts would go past CHECKPOINT_MAX_BYTES (the
// checkpoints made so far then cannot bring this file back, and checkpoints_complete says so).
bool checkpoints_touch(Checkpoints *c, u32 note, const CheckpointFile *file);

// The checkpoint that restoring the message of `note` uses: the first one made at that note or
// after it, since nothing changed between. False when there is none: nothing was changed since.
bool checkpoints_find(const Checkpoints *c, u32 note, u32 *index);
// The files of a checkpoint, in the order they were first changed, in `arena`.
u32 checkpoints_files(const Checkpoints *c, u32 index, Arena *arena, CheckpointFile **out);
// Whether every file changed since the checkpoint has its record (none was refused for size).
bool checkpoints_complete(const Checkpoints *c, u32 index);
// The notes that have a checkpoint, for marks on the messages; in arena.
u32 checkpoints_notes(const Checkpoints *c, Arena *arena, u32 **out);
// Forgets the checkpoint `index` and the ones after it: after they were restored.
void checkpoints_drop_from(Checkpoints *c, u32 index);
// Forgets the checkpoints of notes from `note` on: the messages were taken out of the
// conversation (an edited message sent again).
void checkpoints_forget_notes(Checkpoints *c, u32 note);
u32 checkpoints_count(const Checkpoints *c);
usize checkpoints_bytes(const Checkpoints *c);

#endif
