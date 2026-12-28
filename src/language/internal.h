// Shared between language.c (registry, queries) and syntax.c (trees).
#ifndef WYE_LANGUAGE_INTERNAL_H
#define WYE_LANGUAGE_INTERNAL_H

#include "base/regex.h"
#include "language/language.h"

#include <tree_sitter/api.h>

typedef enum PredKind {
    PRED_EQ,
    PRED_NOT_EQ,
    PRED_MATCH,
    PRED_NOT_MATCH,
    PRED_ANY_OF,
    PRED_NOT_ANY_OF,
    // (#defined? @x "macro"): the text is a name the file defines as a macro, by its locals
    // query's @definition.macro captures.
    PRED_DEFINED,
    PRED_NOT_DEFINED,
} PredKind;

// One #predicate? of a query pattern, checked against a match.
typedef struct Pred {
    PredKind kind;
    u32 capture;
    bool with_capture; // compared with another capture rather than a string
    u32 other;
    Regex *regex;
    Str *strings;
    u32 string_count;
} Pred;

typedef struct PatternInfo {
    Pred *preds;
    u32 pred_count;
    Str injection_language;  // from (#set! injection.language "...")
    bool injection_combined; // (#set! injection.combined): one tree for all matches
    Str run_command;         // runnables: (#set! run.command "make {name}")
    Str run_results;         // (#set! run.results "junit"): what the run reports, and how
    Str run_coverage;        // (#set! run.coverage "..."): the command that also measures coverage
    Str debug_config;        // (#set! debug.config "{...}"): a debug configuration, as JSON
    // (#offset! @capture 0 1 0 -1): the capture's text moved by bytes at both ends, as
    // the outline's name without its quotes. Rows must be 0; UINT32_MAX: none.
    u32 offset_capture;
    i32 offset_start, offset_end;
} PatternInfo;

#define STYLE_IGNORED 0xFF

typedef struct Query {
    TSQuery *q; // NULL when the language has no such query
    PatternInfo *patterns;
    u32 pattern_count;
    u8 *capture_style; // SyntaxStyle per capture id, or STYLE_IGNORED
    // Ids of the captures with a fixed meaning, or UINT32_MAX.
    u32 cap_fold, cap_indent, cap_item, cap_name, cap_parent, cap_content, cap_language, cap_cell;
} Query;

typedef Array(char *) Words;

struct Language {
    char name[32];
    const TSLanguage *ts; // NULL: settings only
    Query highlights, injections, folds, indents, outline, runnables;
    Query cells;  // @cell: the lines that start a code cell
    Query locals; // @definition.KIND: names the file defines, for (#defined? @x "KIND")
    LanguageSettings settings;
    Words extensions;
    Words filenames;
    LanguageSettings defaults; // settings before any user override
    void *library;             // dlopen handle for loaded grammars
    int builtin;               // index of the built-in description, or -1
    bool ready;                // queries compiled (they are compiled on first use)
};

#endif
