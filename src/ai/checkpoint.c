#include "ai/checkpoint.h"

#include "base/array.h"

#include <string.h>

// What a file was, shared by every checkpoint that has it: the state is the same at each of
// their messages, so its text is kept, and counted, once.
typedef struct Record {
    u32 refs;
    bool lost; // refused for size: the checkpoints that hold it cannot bring the file back
    CheckpointFile file;
} Record;

typedef struct Checkpoint {
    u32 note;
    Array(Record *) records; // in the order the files were first changed
} Checkpoint;

struct Checkpoints {
    Array(Checkpoint) items; // notes rising
    usize bytes;             // of the texts of the live records
};

// One allocation for the record and its strings.
static Record *record_new(const CheckpointFile *f, bool lost) {
    Str text = lost ? S("") : f->text, to = lost ? S("") : f->to;
    usize size =
        sizeof(Record) + f->path.len + text.len + to.len + 1; // mutate: ignore (1 is spare)
    Record *r = malloc(size);
    ASSERT(r);
    char *at = (char *)(r + 1);
    *r = (Record){.refs = 0, .lost = lost};
    r->file.existed = !lost && f->existed;
    r->file.deleting = !lost && f->deleting;
    Str parts[3] = {f->path, text, to};
    Str *dst[3] = {&r->file.path, &r->file.text, &r->file.to};
    for (u32 i = 0; i < 3; i++) {
        if (parts[i].len) memcpy(at, parts[i].ptr, parts[i].len);
        *dst[i] = (Str){at, parts[i].len};
        at += parts[i].len;
    }
    return r;
}

static void record_release(Checkpoints *c, Record *r) {
    if (--r->refs) return;
    c->bytes -= r->file.text.len;
    free(r); // mutate: ignore (a leak: no LSan on macOS)
}

static void checkpoint_free(Checkpoints *c, Checkpoint *cp) {
    for (usize i = 0; i < cp->records.len; i++) record_release(c, cp->records.items[i]);
    array_free(&cp->records); // mutate: ignore (likewise)
}

static bool has_path(const Checkpoint *cp, Str path) {
    for (usize i = 0; i < cp->records.len; i++)
        if (str_eq(cp->records.items[i]->file.path, path)) return true;
    return false;
}

Checkpoints *checkpoints_new(void) {
    Checkpoints *c = calloc(1, sizeof *c);
    ASSERT(c);
    return c;
}

void checkpoints_free(Checkpoints *c) {
    if (!c) return;
    checkpoints_drop_from(c, 0); // mutate: ignore (a leak: no LSan on macOS)
    array_free(&c->items);       // mutate: ignore (likewise)
    free(c);                     // mutate: ignore (likewise)
}

bool checkpoints_touch(Checkpoints *c, u32 note, const CheckpointFile *file) {
    if (c->items.len) note = MAX(note, array_last(&c->items).note);
    if (!c->items.len || array_last(&c->items).note != note) {
        if (c->items.len == CHECKPOINT_MAX) {
            checkpoint_free(c, &c->items.items[0]);
            array_remove(&c->items, 0);
        }
        array_push(&c->items, ((Checkpoint){.note = note}));
    }
    // Those that lack the file: the ones made since it was last recorded.
    bool needed = false;
    for (usize i = 0; i < c->items.len && !needed; i++)
        needed = !has_path(&c->items.items[i], file->path);
    if (!needed) return true;
    bool fits = file->text.len <= CHECKPOINT_MAX_BYTES - c->bytes;
    Record *r = record_new(file, !fits);
    for (usize i = 0; i < c->items.len; i++) {
        Checkpoint *cp = &c->items.items[i];
        if (has_path(cp, file->path)) continue;
        array_push(&cp->records, r);
        r->refs++;
    }
    if (fits) c->bytes += r->file.text.len;
    return fits;
}

bool checkpoints_find(const Checkpoints *c, u32 note, u32 *index) {
    for (usize i = 0; i < c->items.len; i++) {
        if (c->items.items[i].note >= note) {
            *index = (u32)i;
            return true;
        }
    }
    return false;
}

u32 checkpoints_files(const Checkpoints *c, u32 index, Arena *arena, CheckpointFile **out) {
    *out = NULL;
    if (index >= c->items.len) return 0;
    const Checkpoint *cp = &c->items.items[index];
    usize cap = cp->records.len + 1; // mutate: ignore (one more is spare: 0 bytes are fine)
    CheckpointFile *files = arena_alloc_n(arena, CheckpointFile, cap);
    u32 n = 0;
    for (usize i = 0; i < cp->records.len; i++) {
        const Record *r = cp->records.items[i];
        if (r->lost) continue;
        files[n] = r->file;
        files[n].path = str_dup(arena, r->file.path);
        files[n].text = str_dup(arena, r->file.text);
        files[n].to = str_dup(arena, r->file.to);
        n++;
    }
    *out = files;
    return n;
}

bool checkpoints_complete(const Checkpoints *c, u32 index) {
    if (index >= c->items.len) return false;
    const Checkpoint *cp = &c->items.items[index];
    for (usize i = 0; i < cp->records.len; i++)
        if (cp->records.items[i]->lost) return false;
    return true;
}

u32 checkpoints_notes(const Checkpoints *c, Arena *arena, u32 **out) {
    usize cap = c->items.len + 1; // mutate: ignore (one more is spare: 0 bytes are fine)
    u32 *notes = arena_alloc_n(arena, u32, cap);
    for (usize i = 0; i < c->items.len; i++) notes[i] = c->items.items[i].note;
    *out = notes;
    return (u32)c->items.len;
}

void checkpoints_drop_from(Checkpoints *c, u32 index) {
    while (c->items.len > index) {
        checkpoint_free(c, &array_last(&c->items));
        c->items.len--;
    }
}

void checkpoints_forget_notes(Checkpoints *c, u32 note) {
    u32 index;
    if (checkpoints_find(c, note, &index)) checkpoints_drop_from(c, index);
}

u32 checkpoints_count(const Checkpoints *c) {
    return (u32)c->items.len;
}

usize checkpoints_bytes(const Checkpoints *c) {
    return c->bytes;
}
