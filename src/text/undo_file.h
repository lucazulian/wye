// text/undo_file: a buffer's history written to a file and read back, so that undo and redo
// survive closing a file or quitting.
//
// What is kept is what rebuilds the buffer exactly: its base text, every edit and undo operation
// in the order they were applied, and the undo and redo stacks as lists of edit ids. Replaying
// the operations into a new buffer with buf_apply gives the same fragments, ids and undo counts
// as the buffer that wrote them, so an undo after a restart is an ordinary undo operation of the
// replica, and a buffer restored this way can be shared like any other.
//
//   ByteBuf out = {0};
//   undo_file_encode(doc->buf, &out);          // when the file is closed with its text saved
//   ...
//   Document *doc = doc_open(1, path);
//   undo_file_restore(doc, data, len);         // false: kept for another text, or malformed
//
// A kept history is only for the text it was written with: its SHA-256 is in the file, and the
// rebuilt text must equal the text on disk. Files are read back as hostile input.
#ifndef WYE_UNDO_FILE_H
#define WYE_UNDO_FILE_H

#include "base/array.h"
#include "base/base.h"
#include "text/buffer.h"
#include "text/document.h"

// Lamport values at or above this are refused when reading: a buffer rebuilt from them would
// soon run out of numbers for its own edits.
#define UNDO_FILE_MAX_VALUE (1u << 30)

void undo_file_encode(const Buffer *buf, ByteBuf *out);
// Rebuilds a buffer of `replica` from a kept history, when that history ends with `text`.
// NULL when the data is malformed or was kept for another text.
Buffer *undo_file_decode(u32 replica, const u8 *data, usize len, Str text);
// Replaces the freshly opened document's buffer with the one the data rebuilds, which then has
// the document's text, undo and redo; the document is not dirty after it. False, with the
// document untouched, when undo_file_decode refuses the data.
bool undo_file_restore(Document *doc, const u8 *data, usize len);

#endif
