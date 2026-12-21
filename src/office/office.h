// office/office: documents made into Markdown text for a model to read, for files attached to the
// agent and for its read_file tool. Headless.
//
// It reads Word, Excel and PowerPoint files (Office Open XML, and the binary files of Office
// 97-2003), OpenDocument text, spreadsheets and presentations, EPUB books, RTF, and any other
// ZIP archive, as a listing of its entries followed by the text of those that are text or one
// of these documents (one level deep: an archive inside an archive is only listed). Headings
// become `#` lines, lists `- ` and `1. ` items, tables Markdown tables, links `[text](url)`,
// notes `[^N]` with their text at the end. The kind is told by the content, not by the name.
//
// The input is hostile: malformed files give false and a reason, never a crash; ZIP archives
// are read within base/zip's bounds; the text is at most OFFICE_TEXT_MAX bytes, valid UTF-8,
// and says where something was left out.
#ifndef WYE_OFFICE_OFFICE_H
#define WYE_OFFICE_OFFICE_H

#include "base/arena.h"
#include "base/str.h"

#define OFFICE_TEXT_MAX MB(1)
// A file larger than this is not read.
#define OFFICE_FILE_MAX MB(200)

typedef enum OfficeKind {
    OFFICE_NONE, // not a document read here
    OFFICE_WORD,
    OFFICE_EXCEL,
    OFFICE_POWERPOINT,
    OFFICE_ODT,
    OFFICE_ODS,
    OFFICE_ODP,
    OFFICE_EPUB,
    OFFICE_ZIP,
    OFFICE_WORD97,
    OFFICE_EXCEL97,
    OFFICE_POWERPOINT97,
    OFFICE_RTF,
    OFFICE_PROTECTED, // an Office Open XML file encrypted with a password
} OfficeKind;

// What the bytes are, from their content alone.
OfficeKind office_kind(Str bytes);
// "Word document", "ZIP archive"...
const char *office_kind_name(OfficeKind kind);
// A fence of backticks longer than any run of them in text, so that text cannot end it.
Str office_fence(Arena *arena, Str text);
// The document as Markdown, in arena. False, and why, when it cannot be read: malformed,
// encrypted, larger than OFFICE_FILE_MAX, or not a document (OFFICE_NONE).
bool office_text(Arena *arena, Str bytes, Str *text, Str *error);

#endif
