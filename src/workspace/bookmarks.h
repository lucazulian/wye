// workspace/bookmarks: lines of a project's files a person marked to come back to. A bookmark
// of a file that is open is an anchor in its buffer, so it moves with the line as text is
// typed above it; a file that is closed keeps the row. The set is kept per project, as JSON
// with paths relative to the project's folder.
//
// The file is the person's own, but it is read as hostile like any file: a malformed one gives
// fewer bookmarks, never a crash.
#ifndef WYE_BOOKMARKS_H
#define WYE_BOOKMARKS_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "text/buffer.h"

#define BOOKMARKS_MAX 10000

typedef struct Bookmark {
    char *path;        // absolute, owned
    u32 row;           // from 0: the row as last seen, the only one while not attached
    const Buffer *buf; // the buffer the anchor is in; NULL while the file is closed
    Anchor anchor;     // at the start of the line, after text typed there
} Bookmark;

typedef struct Bookmarks {
    Array(Bookmark) items;
    u64 serial; // changes whenever a bookmark is set, removed or read
} Bookmarks;

// A place a bookmark stands for, as `bookmarks_list` gives it.
typedef struct BookmarkPlace {
    const char *path;
    u32 row;
} BookmarkPlace;
typedef Array(BookmarkPlace) BookmarkPlaces;

void bookmarks_free(Bookmarks *b);

// The bookmarks of a file that is open become anchors in its buffer; a buffer that replaced
// another (the file read again) takes them from the rows last seen.
void bookmarks_attach(Bookmarks *b, const char *path, const Buffer *buf);
// The file is closing: its bookmarks keep their rows, and two on one row become one.
void bookmarks_detach(Bookmarks *b, const Buffer *buf);
// Brings every attached bookmark's row up to date with its buffer.
void bookmarks_refresh(Bookmarks *b);

// Sets the bookmark on a row of a file, or removes it when there is one; true when set.
// `buf` is the file's buffer, NULL when it is not open.
bool bookmarks_toggle(Bookmarks *b, const char *path, const Buffer *buf, u32 row);
bool bookmarks_has(const Bookmarks *b, const char *path, u32 row);
// Removes the bookmarks of one file, or every one with NULL; how many went.
u32 bookmarks_clear(Bookmarks *b, const char *path);

// Every place, by path and then by row, each once. The paths are the bookmarks' own: valid
// until the set changes.
void bookmarks_list(const Bookmarks *b, BookmarkPlaces *out);
// The place after (step 1) or before (step -1) a row of a file, in the order of the list,
// going round at the end. False when there is no bookmark.
bool bookmarks_step(const Bookmarks *b, const char *path, u32 row, int step, BookmarkPlace *out);

// The set as JSON, paths relative to `root` where they are inside it.
Str bookmarks_save(const Bookmarks *b, const char *root, Arena *arena);
// Adds the bookmarks of such a text, its relative paths taken from `root`. False when it is not
// a bookmarks file; what was read before a fault is kept.
bool bookmarks_load(Bookmarks *b, const char *root, Str json);

#endif
