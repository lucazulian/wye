// text/document: a buffer bound to a file on disk.
//
// Handles what the CRDT does not care about: encoding, line endings, the
// byte order mark, dirty state and noticing that the file changed on disk.
// In memory, text is always valid UTF-8 with '\n' line endings.
#ifndef WYE_DOCUMENT_H
#define WYE_DOCUMENT_H

#include "base/base.h"
#include "text/buffer.h"

typedef enum LineEnding { LINE_ENDING_LF, LINE_ENDING_CRLF } LineEnding;

typedef enum DiskState {
    DISK_UNCHANGED,
    DISK_MODIFIED, // the file changed since it was loaded or saved
    DISK_DELETED,
} DiskState;

typedef struct Document {
    Buffer *buf;
    char *path; // NULL for a document that has never been saved
    LineEnding line_ending;
    bool has_bom;
    bool lossy; // invalid UTF-8 was replaced with U+FFFD on load
    // What was on disk when we last read or wrote it.
    bool on_disk;
    u64 disk_size;
    i64 disk_mtime_ns;
    Version saved_version;
} Document;

// Empty, unsaved document.
Document *doc_new(u32 replica);
// Loads a file. Returns NULL (see errno) when it cannot be read.
Document *doc_open(u32 replica, const char *path);
void doc_free(Document *doc);

// Writes the buffer to doc->path, or to `path` when given (save as).
bool doc_save(Document *doc, const char *path);
// True when the buffer has changes that were not saved.
bool doc_is_dirty(const Document *doc);
DiskState doc_disk_state(const Document *doc);
// Replaces the buffer contents with what is on disk, as one undoable edit.
bool doc_reload(Document *doc);

// Decoding helpers, exposed for tests.
LineEnding text_detect_line_ending(Str s);
// Converts CRLF and lone CR to LF. Returns an arena string.
Str text_normalize_newlines(Arena *arena, Str s);

#endif
