// base/zip: a ZIP archive reader, for the documents made of one (Office, OpenDocument, EPUB)
// and for archives attached to the agent.
//
// zip_open reads the central directory (ZIP64 included) into a list of entries; zip_read
// inflates one entry, stored or deflated, and checks its CRC-32. Nothing is written to disk:
// a name is only a name, ".." or "/" in it means nothing here.
//
// The input is not trusted. A malformed archive gives false and a reason, never a crash. What
// one archive may cost is bounded: ZIP_MAX_ENTRIES entries, the caller's cap on each entry's
// size, ZIP_MAX_TOTAL bytes inflated across every zip_read of one Zip, and no entry that
// claims to have been compressed better than DEFLATE can (ZIP_MAX_RATIO).
#ifndef WYE_ZIP_H
#define WYE_ZIP_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define ZIP_MAX_ENTRIES 100000
#define ZIP_MAX_TOTAL MB(512)
// DEFLATE turns at most 258 bytes into 2 bits: about 1032 to 1.
#define ZIP_MAX_RATIO 1032

typedef struct ZipEntry {
    Str name;   // as written, a slice of the archive; a folder's ends in '/'
    u64 size;   // inflated
    u64 packed; // as stored
    u64 offset; // of its local header
    u32 crc;
    u16 method;     // 0 stored, 8 deflated; zip_read refuses others
    u16 flags;      // bit 0: encrypted
    u16 time, date; // MS-DOS: see zip_entry_time
} ZipEntry;

typedef struct Zip {
    Str data;
    ZipEntry *entries; // in the central directory's order
    u32 count;
    u64 inflated; // bytes given out by zip_read so far, against ZIP_MAX_TOTAL
} Zip;

// Whether data starts as a ZIP archive does (a local header, or the end record of an empty
// one). Cheap; zip_open is what says whether it is one.
bool zip_is(Str data);
// The entries are allocated in arena; names stay slices of data, which must outlive the Zip.
bool zip_open(Zip *zip, Arena *arena, Str data, Str *error);
// The first entry of that exact name, or NULL.
const ZipEntry *zip_find(const Zip *zip, Str name);
bool zip_entry_is_dir(const ZipEntry *e);
bool zip_entry_encrypted(const ZipEntry *e);
// "YYYY-MM-DD HH:MM", from the entry's MS-DOS date and time.
Str zip_entry_time(Arena *arena, const ZipEntry *e);
// The entry's bytes, in arena. False, and why, when it is encrypted, compressed in another
// way, larger than max, over what is left of ZIP_MAX_TOTAL, malformed, or fails its CRC.
bool zip_read(Zip *zip, const ZipEntry *e, Arena *arena, u64 max, Str *out, Str *error);
// CRC-32 (ISO 3309, as ZIP and PNG use it) of n bytes, continuing from crc (0 to start).
u32 zip_crc32(u32 crc, const void *data, usize n);

#endif
