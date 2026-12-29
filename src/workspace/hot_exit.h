// workspace/hot_exit: the text of files with unsaved changes and of untitled tabs, kept on
// disk so that quitting asks nothing and the next start has them back.
//
// A kept text is one file in a folder beside the project's session: a line of JSON that says
// what it is the text of, then the text itself.
//
//   {"wye_unsaved":1,"path":"/p/a.c","on_disk":true,"disk_size":12,"disk_mtime_ns":"17...",
//    "language":"","encoding":"utf-8","bom":false,"bytes":14}\n
//   the text...
//
// A file's text is kept under a name made from its path, an untitled tab's under a number.
// The header also says what was on disk when the text was last read from the file or written
// to it, so that a file changed while Wye was closed is seen as such when the text comes
// back. "bytes" is the length of the text: a file cut short is refused.
//
//   HotExitBackup b = {.path = path, .text = text, .on_disk = true, ...};
//   hot_exit_write(dir, hot_exit_file_name(arena, path), &b);
//   ...
//   if (hot_exit_read(arena, dir, name, &b) == HOT_EXIT_OK) ... b.text
//
// Kept texts are read back as hostile input: hot_exit_decode refuses what it does not
// understand and never asserts on it.
#ifndef WYE_WORKSPACE_HOT_EXIT_H
#define WYE_WORKSPACE_HOT_EXIT_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "text/encoding.h"

// Texts longer than this are not kept: their files are asked about when quitting, as without
// hot exit.
#define HOT_EXIT_MAX_BYTES MB(32)
// The untitled tabs of a project are numbered from 1 to this.
#define HOT_EXIT_MAX_UNTITLED 999

typedef struct HotExitBackup {
    Str path;     // the file's absolute path; empty for an untitled tab
    Str text;     // valid UTF-8, as the buffer holds it
    Str language; // the language chosen by hand for it; empty when the name decides
    // What the text is written in when it is saved (Document.encoding, has_bom): the bytes of
    // the file do not always say, as after Reopen with Encoding.
    Encoding encoding;
    bool bom;
    // What the document knew to be on disk (Document.on_disk, disk_size, disk_mtime_ns).
    bool on_disk;
    u64 disk_size;
    i64 disk_mtime_ns;
} HotExitBackup;

typedef enum HotExitRead {
    HOT_EXIT_OK,
    HOT_EXIT_MISSING,   // no such file
    HOT_EXIT_MALFORMED, // a file that hot_exit_decode refuses
} HotExitRead;

// Where the texts of a project are kept: the session's path with ".unsaved" for ".json".
Str hot_exit_dir(Arena *arena, Str session_path);
// The name of the file that keeps the text of the file at `path`, and of untitled tab `id`.
Str hot_exit_file_name(Arena *arena, Str path);
Str hot_exit_untitled_name(Arena *arena, u32 id);
// The number in a name hot_exit_untitled_name made; 0 for any other name.
u32 hot_exit_untitled_id(Str name);
// True for the names the two functions above make, and for nothing else: a name read from a
// folder or a session is checked before it is made into a path.
bool hot_exit_name_ok(Str name);
// Whether a text of this path and length can be kept: the length is within HOT_EXIT_MAX_BYTES
// and the path is valid UTF-8 without line breaks, which is what the header can say.
bool hot_exit_can_keep(Str path, u64 text_len);

// The file's bytes for a backup. The text must be valid UTF-8.
void hot_exit_encode(const HotExitBackup *b, ByteBuf *out);
// Reads them back; the strings point into `data` or the arena. False for anything encode
// would not have written: no header line, a header that is not the JSON above, a text that
// is not valid UTF-8 or not of the length the header says, a path that cannot be one.
bool hot_exit_decode(Arena *arena, Str data, HotExitBackup *out);

// Writes the backup as `name` in `dir`, making the folder and those above it: to a temporary file
// renamed over the old one, so a reader sees the old text or the new, never a part.
bool hot_exit_write(Str dir, Str name, const HotExitBackup *b);
// A write made away from the main thread, in two steps, so that one that ends late cannot win
// over a newer one: hot_exit_prepare writes the backup as a file of its own, named after
// `name` and `serial` (a number the caller gives each write), which nothing reads; the main
// thread then publishes it as `name`, renamed over the old text, or discards it when the write
// is no longer the document's latest. A failed prepare leaves the text kept before as it was.
bool hot_exit_prepare(Str dir, Str name, u64 serial, const HotExitBackup *b);
bool hot_exit_publish(Str dir, Str name, u64 serial);
void hot_exit_discard(Str dir, Str name, u64 serial);
// Removes the prepared writes a crash left in `dir`, before any write of this run starts.
void hot_exit_clear_pending(Str dir);
HotExitRead hot_exit_read(Arena *arena, Str dir, Str name, HotExitBackup *out);
void hot_exit_remove(Str dir, Str name);
// Moves a file that could not be read aside, as "<name>.damaged", for a person to look at.
// The path it now has, in arena; empty when it could not be moved.
Str hot_exit_set_aside(Arena *arena, Str dir, Str name);
// The names of the kept texts in `dir`, sorted: untitled tabs by number first, then files.
// Anything else in the folder is passed over.
u32 hot_exit_list(Arena *arena, Str dir, Str **names);
// A number from 1 that neither names a kept text in `dir` nor is in `taken`; 0 when
// HOT_EXIT_MAX_UNTITLED are in use.
u32 hot_exit_free_id(Str dir, const u32 *taken, u32 taken_count);

#endif
