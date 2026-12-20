// language/snippet: the snippet syntax of completion items and of snippet files, parsed into
// plain text and tab stops: "for (${1:i} = 0; $1 < $2; $1++) {\n\t$0\n}".
//
// Variables ($TM_FILENAME, ${CURRENT_YEAR}, ${TM_SELECTED_TEXT:default}) take their values from
// a SnippetContext, and transformations rewrite a variable's value or a tab stop's text with a
// regular expression: "${TM_FILENAME/(.*)\\..+$/${1:/upcase}/}". A tab stop's transformation is
// a mirror, written again from the stop's text as the stop is left (snippet_transform).
#ifndef WYE_SNIPPET_H
#define WYE_SNIPPET_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

typedef struct SnippetStop {
    u32 number;     // 1, 2, ... in visiting order; 0 is where the cursor ends
    u32 start, end; // placeholder text, in the expanded text
} SnippetStop;

// "${1/regex/format/options}": the text of stop `number` rewritten, in [start, end).
typedef struct SnippetMirror {
    u32 number;
    u32 start, end;
    Str regex, format, options;
} SnippetMirror;

typedef struct Snippet {
    Str text;
    SnippetStop *stops; // in visiting order; stops with one number are edited together
    u32 count;
    SnippetMirror *mirrors; // in the order of the text
    u32 mirror_count;
} Snippet;

// What variables are worth where a snippet is inserted. Empty strings are values that are
// empty: the variable then gives its default.
typedef struct SnippetContext {
    // The text at the cursor: TM_SELECTED_TEXT, TM_CURRENT_LINE, TM_CURRENT_WORD,
    // TM_LINE_INDEX (from 0), CURSOR_INDEX (from 0).
    Str selected_text, current_line, current_word;
    u32 line_index, cursor_index;
    // The file (TM_FILEPATH, TM_FILENAME, TM_FILENAME_BASE, TM_DIRECTORY; empty for a file never
    // saved), its path from the project's folder (RELATIVE_FILEPATH), the project's folder
    // (WORKSPACE_FOLDER, WORKSPACE_NAME), and CLIPBOARD.
    Str file_path, relative_path, workspace_folder, clipboard;
    // The language's comments: LINE_COMMENT, BLOCK_COMMENT_START, BLOCK_COMMENT_END.
    Str line_comment, block_comment_start, block_comment_end;
    // CURRENT_YEAR... CURRENT_SECONDS_UNIX, CURRENT_TIMEZONE_OFFSET: seconds since 1970 in UTC,
    // and the local time's offset from UTC in seconds.
    i64 time;
    i32 utc_offset;
    u64 random; // the seed of RANDOM, RANDOM_HEX and UUID
} SnippetContext;

// Lines after the first start with `indent`, and each leading tab of the snippet becomes
// `indent_unit`. Variables take their value from ctx; one with no value, unknown or with no ctx
// (NULL), gives its default, or nothing. Anything that is not valid snippet syntax is kept as
// text.
Snippet snippet_parse(Arena *arena, Str source, Str indent, Str indent_unit,
                      const SnippetContext *ctx);

// The value of a variable, in arena; false for a name that is not a variable.
bool snippet_variable(const SnippetContext *ctx, Str name, Arena *arena, Str *value);

// A transformation: the first match of regex in value (every match with "g" in options; "i"
// ignores case) replaced by format, in which $1, ${1}, ${1:/upcase}, ${1:/downcase},
// ${1:/capitalize}, ${1:/camelcase}, ${1:/pascalcase}, ${1:+if}, ${1:-else}, ${1:else} and
// ${1:?if:else} stand for the groups, and \ makes the next character literal. A regex that
// does not compile, or does not match, leaves value as it is.
Str snippet_transform(Arena *arena, Str value, Str regex, Str format, Str options);

#endif
