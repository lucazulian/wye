// workspace/code_stats: what the files of a folder are made of.
//
// A scan reads every file of a project snapshot under a folder and tells, for each language,
// how many files there are, what they weigh and how many of their lines are code, comments
// and blank, as cloc and tokei do; and which folders and files hold the most. It runs on the
// thread pool and gives back an immutable result.
//
// A language is known by its file's extension or name, from a table of this module: the
// comment markers come from there, not from the language registry, which is above this
// module. A line is a comment when everything on it is inside comments, code when anything on
// it is not, blank when it has nothing but white space. Strings are skipped while looking for
// comment markers, but only on one line; a file with a NUL byte in its first 8 KB is binary and
// has no lines.
#ifndef WYE_CODE_STATS_H
#define WYE_CODE_STATS_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"
#include "workspace/project.h"

#include <stdatomic.h>

// Files larger than this are counted, but not read: they have no lines.
#define CODE_STATS_MAX_READ (64u << 20)
// How many of the files with the most lines are kept.
#define CODE_STATS_LARGEST 10

typedef struct CodeLines {
    u64 code, comment, blank;
} CodeLines;

// How a language writes its comments and strings; an entry of the module's table.
typedef struct CodeSyntax {
    const char *name;
    const char *exts;      // extensions, lower case, separated by spaces: "c h"
    const char *filenames; // whole names, separated by spaces: "Makefile"
    const char *line[2];   // line comment markers, NULL for none
    const char *block[2];  // a block comment's opening and closing, NULL for none
    const char *quotes;    // characters that open a string ended by the same one, NULL for none
    bool nested;           // block comments nest
} CodeSyntax;

// The language of a path, by its name and then its extension (case ignored); NULL when the
// table has none.
const CodeSyntax *code_syntax_for_path(Str path);
// The lines of a text. syn may be NULL: then no line is a comment. A text has as many lines as
// it has line breaks, plus one when it does not end with one; "" has none.
CodeLines code_count_lines(Str text, const CodeSyntax *syn);
u64 code_lines_total(CodeLines l);
// True when a file that starts with `head` is binary.
bool code_is_binary(Str head);

typedef struct CodeLanguage {
    Str name;   // the table's name; for a file it does not know, its extension (".xyz") or name
    bool known; // in the table, so its comments were told apart
    u32 files;
    u64 bytes;
    CodeLines lines;
} CodeLanguage;

// A folder just under the folder scanned, or the files directly in it (path "").
typedef struct CodeFolder {
    Str path; // relative to the folder scanned
    u32 files;
    u64 bytes, lines; // lines: every line, of every kind
    u64 code;
} CodeFolder;

typedef struct CodeFile {
    Str path;     // the project path ("src/a.c"), to open it
    Str language; // as in CodeLanguage
    u64 bytes, lines;
} CodeFile;

typedef struct CodeStats {
    Arena *arena; // everything below
    Str scope;    // the folder scanned, as a project path; "" for the whole project
    // By lines of code, most first, then by lines, files and name. Binary files are not in it.
    CodeLanguage *languages;
    u32 language_count;
    // By lines, most first, then by files and name.
    CodeFolder *folders;
    u32 folder_count;
    // The files with the most lines, most first, then by name.
    CodeFile *largest;
    u32 largest_count;
    u32 files;  // every file, binary ones included
    u32 dirs;   // folders under the one scanned
    u32 binary; // files with no lines: binary, too large
    u32 unread; // files that could not be read; they count with their size alone
    u64 bytes, binary_bytes;
    CodeLines lines;
    bool truncated; // the snapshot stopped at PROJECT_MAX_ENTRIES
} CodeStats;

// Blocking. scope is a folder of the snapshot ("" for all of it, "src", "name/lib" in a folder
// added to the project). cancel and done may be NULL; done counts the files read so far, for a
// progress. NULL when cancelled.
CodeStats *code_stats_scan(const ProjectSnapshot *snap, Str scope, const atomic_bool *cancel,
                           atomic_uint *done);
// How many files of the snapshot are under scope: the end of the progress.
u32 code_stats_file_count(const ProjectSnapshot *snap, Str scope);
void code_stats_free(CodeStats *s);

#endif
