// text/document: a buffer bound to a file on disk.
//
// Handles what the CRDT does not care about: encoding, line endings, the
// byte order mark, dirty state and noticing that the file changed on disk.
// In memory, text is always valid UTF-8 with '\n' line endings.
#ifndef WYE_DOCUMENT_H
#define WYE_DOCUMENT_H

#include "base/base.h"
#include "text/buffer.h"
#include "text/encoding.h"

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
    // The encoding the file's bytes were read in and are written in: detected from them
    // (see encoding_detect) with `fallback` for bytes that say nothing, or, once
    // `encoding_chosen`, the one doc_set_encoding or doc_reload_as named, which reading the
    // file again keeps.
    Encoding encoding;
    Encoding fallback;
    bool encoding_chosen;
    bool has_bom;
    bool lossy; // bytes the encoding cannot read were replaced with U+FFFD on load
    // What was on disk when we last read or wrote it.
    bool on_disk;
    u64 disk_size;
    i64 disk_mtime_ns;
    Version saved_version;
} Document;

// Empty, unsaved document.
Document *doc_new(u32 replica);
// Loads a file. Returns NULL (see errno) when it cannot be read, or is 4 GB or more (EFBIG):
// offsets in a buffer are 32 bits. Bytes that carry no mark of their encoding and are not
// UTF-8 are read as ENCODING_FALLBACK_DEFAULT, or as the `fallback` doc_open_as is given.
Document *doc_open(u32 replica, const char *path);
Document *doc_open_as(u32 replica, const char *path, Encoding fallback);
void doc_free(Document *doc);

// Writes the buffer to doc->path, or to `path` when given (save as), in the document's
// encoding. False, with errno set, when the file cannot be written, and when the text has a
// character the encoding has no bytes for (EILSEQ; doc_unencodable says which): nothing is
// written then, and the document keeps its path, its saved version and what it knew of the
// disk. Only a save that succeeded binds the document to `path`.
bool doc_save(Document *doc, const char *path);
// How a save of the document's own file ended.
typedef enum DocSave {
    DOC_SAVED,
    DOC_SAVE_CHANGED_ON_DISK, // nothing was written: the file is not the one the document knew
    DOC_SAVE_FAILED,          // nothing was written: see errno, as doc_save sets it
} DocSave;

// The save every caller that was not told to write over the file makes: doc_save to the
// document's own path, unless the file changed on disk since the document read or wrote it
// (DISK_MODIFIED). What is on disk then stays, and so do the document's changes: reading the
// file again or writing over it is for whoever can ask (doc_reload, doc_accept_disk). A file
// that is gone is written again.
DocSave doc_save_if_unchanged(Document *doc);
// True when the text has a character the document's encoding cannot write, with the offset
// of the first one in *at (may be NULL).
bool doc_unencodable(const Document *doc, u32 *at);
// The encoding the document is written in from now on, with or without a byte order mark
// (which only the Unicode encodings have). The text does not change.
void doc_set_encoding(Document *doc, Encoding encoding, bool bom);
// True when the buffer has changes that were not saved.
bool doc_is_dirty(const Document *doc);
DiskState doc_disk_state(const Document *doc);
// The file as it is on disk now is the one the document may replace: what a person agreed to
// write over after being told the file changed. A later change on disk is a change again.
// The text and the saved version stay as they are.
void doc_accept_disk(Document *doc);
// Replaces the buffer contents with what is on disk, as one undoable edit.
bool doc_reload(Document *doc);
// The same, reading the bytes on disk as `encoding` whatever they look like.
bool doc_reload_as(Document *doc, Encoding encoding);
// Replaces the buffer's text with `text` (valid UTF-8, '\n' line endings) as one undoable edit
// that changes only the lines that differ.
void doc_set_text(Document *doc, Str text);
// File bytes as a document holds them: their encoding detected as doc_open_as does, without a
// byte order mark, what cannot be read replaced, '\n' line endings. In arena, or `raw` itself
// when nothing had to change.
Str doc_decode(Arena *arena, Str raw, Encoding fallback);
// The same for bytes known to be in `encoding`, as doc_reload_as reads them.
Str doc_decode_as(Arena *arena, Str raw, Encoding encoding);

// Loading a file on the thread pool, for files large enough that reading and building the
// buffer would hold the window up. The main thread makes the document first, empty, with
// doc_new_loading, shows it, and keeps it read-only; a worker reads the file chunk by chunk,
// decodes it as doc_open does and builds a buffer of its own. When doc_load_poll says it is
// done, doc_load_finish moves that text into the document shown, whose buffer stays the same
// object, so editors, syntax trees and anything else following it carry on.
//
// The DocLoad is shared by the two threads and freed by whichever lets it go last:
// doc_load_free from the main thread (which also stops a load still running, at its next
// chunk) and the end of the job. Nothing the job holds is live editor state.
typedef struct DocLoad DocLoad;
typedef struct ThreadPool ThreadPool;

typedef enum DocLoadState {
    DOC_LOAD_WAITING, // made, not started
    DOC_LOAD_RUNNING,
    DOC_LOAD_DONE,
    DOC_LOAD_FAILED, // see doc_load_error
} DocLoadState;

#define DOC_LOAD_CHUNK MB(1)

// A load of `path` read `chunk` bytes at a time (0: DOC_LOAD_CHUNK), with `fallback` as
// doc_open_as has it. Nothing happens before doc_load_start.
DocLoad *doc_load_new(const char *path, usize chunk, Encoding fallback);
// Submits the job to the pool. The main thread is woken (through pool_post_main) as the load
// moves on and when it ends.
void doc_load_start(DocLoad *load, ThreadPool *pool);
// Callable from any thread: the state, and the bytes read so far out of how many.
DocLoadState doc_load_poll(const DocLoad *load, u64 *done, u64 *total);
// The errno of a failed load.
int doc_load_error(const DocLoad *load);
// Main thread, once doc_load_poll says DOC_LOAD_DONE: moves what was read into `doc`, a document
// made by doc_new_loading for the same path that has not been edited. Line ending, encoding, byte
// order mark, lossy decoding and what is on disk are taken over as well. False when there is
// nothing to move (not done, or done already).
bool doc_load_finish(DocLoad *load, Document *doc);
// Main thread: lets the load go, stopping it if it still runs. NULL is ignored.
void doc_load_free(DocLoad *load);
// An empty document for `path`, to be filled by a load. What is on disk is taken from `info`, so
// the file is not taken for changed on disk while it loads.
Document *doc_new_loading(u32 replica, const char *path, u64 disk_size, i64 disk_mtime_ns);

// Decoding helpers, exposed for tests.
LineEnding text_detect_line_ending(Str s);
// Converts CRLF and lone CR to LF. Returns an arena string.
Str text_normalize_newlines(Arena *arena, Str s);

#endif
