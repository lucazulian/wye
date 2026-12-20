// workspace/user_snippets: snippets a person writes, in the .code-snippets JSON format, offered in
// completion by their prefix.
//
//   { "for loop": { "prefix": ["for", "fori"], "body": ["for (${1:i} = 0; $1 < $2; $1++) {",
//                   "\t$0", "}"], "description": "A counting loop", "scope": "c,cpp" } }
//
// A folder holds `<language>.json` (the snippets of one language, named as Wye names it),
// `snippets.json` and `*.code-snippets` (for every language, or those their "scope" lists).
// Files are untrusted input: a file that is not an object of snippets is refused, and an
// entry without a prefix or a body is skipped. The body keeps the snippet syntax of
// language/snippet.h, which expands it.
#ifndef WYE_USER_SNIPPETS_H
#define WYE_USER_SNIPPETS_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

#define USER_SNIPPETS_MAX 10000           // in one set, all files together
#define USER_SNIPPETS_MAX_PREFIXES 16     // of one snippet
#define USER_SNIPPETS_MAX_FILE (1u << 20) // bytes; larger files are not read

// Where a snippet is offered, as PyCharm's live templates say it: the bits of "context", a word
// or a list of them. No bit: anywhere. Contexts are told apart in Python files; in other
// languages every snippet that has a place is offered anywhere. A "surround" snippet is
// offered only by Surround With, around the selection (TM_SELECTED_TEXT).
enum {
    SNIPPET_CONTEXT_STATEMENT = 1,
    SNIPPET_CONTEXT_EXPRESSION = 2,
    SNIPPET_CONTEXT_CLASS = 4,
    SNIPPET_CONTEXT_TOPLEVEL = 8,
    SNIPPET_CONTEXT_COMMENT = 16,
    SNIPPET_CONTEXT_STRING = 32,
    SNIPPET_CONTEXT_SURROUND = 64,
};

typedef struct UserSnippet {
    Str name;      // the key in the file
    Str *prefixes; // never empty, none of them empty
    u32 prefix_count;
    Str body;        // snippet syntax; the lines of an array body joined with "\n"
    Str description; // may be empty
    Str scope;       // language names separated by commas; empty for every language
    u32 context;     // SNIPPET_CONTEXT_ bits; 0 anywhere
    bool builtin;    // one of Wye's own (user_snippets_add_builtin)
} UserSnippet;

typedef struct UserSnippets {
    Arena *arena; // created on the first snippet
    Array(UserSnippet) items;
    u64 stamp;  // of the folders the set was read from (user_snippets_stamp)
    u32 failed; // files that could not be read or parsed at the last load
    Str error;  // the first of their errors, with the file's name
} UserSnippets;

// Adds the snippets of one file to the set. `language` is the language of a
// `<language>.json` file, whose "scope" is then ignored; empty for a file of every language.
// False, with *error set (may be NULL), when the file is not a JSON object.
bool user_snippets_parse(UserSnippets *set, Str json, Str language, Str *error);

// Whether a snippet is offered in a file of the language (names compared without case).
bool user_snippet_applies(const UserSnippet *s, Str language);

// Whether a snippet is offered at a place whose contexts are the bits `here` (SNIPPET_CONTEXT_,
// surround aside): one with no context anywhere, one with contexts where one of them is.
// Surround snippets never are: they go around a selection.
bool user_snippet_in_context(const UserSnippet *s, u32 here);

// Adds Wye's own templates: PyCharm's live templates of Python (main, iter, itere, prop, props,
// super, compl, compli, compd, compdi, comps, compsi, compg, compgi) and its Surround With
// templates (if, ifelse, while, try, tryf, with). Added after the person's, which come first.
void user_snippets_add_builtin(UserSnippets *set);

// The language a file in a snippets folder is for: "c.json" is for "c". Empty for a file of
// every language ("snippets.json", "x.code-snippets"). False for a file that is not snippets.
bool user_snippets_file_language(Str file_name, Str *language);

typedef struct UserSnippetMatch {
    const UserSnippet *snippet;
    Str prefix;
    u32 replace; // bytes before the cursor the prefix takes the place of
} UserSnippetMatch;

// The prefixes that the text just before the cursor begins, in the order of the set.
// `before` is the text of the line up to the cursor; `word` the length of the identifier
// that ends it, which a match must cover. A match takes the longest end of `before` that
// begins the prefix (letter case aside), so "#inc" before the cursor matches "#include".
// With nothing typed (`word` 0 and no punctuation that begins a prefix), every prefix
// of the language matches, replacing nothing.
u32 user_snippets_match(const UserSnippets *set, Str language, Str before, u32 word,
                        UserSnippetMatch *out, u32 cap);

// A number that changes when a snippets file in the folders is added, removed or changed.
u64 user_snippets_stamp(const char *const *dirs, u32 count);
// Replaces the set with the files of the folders, in order (the person's own first),
// each folder's files sorted by name.
void user_snippets_load(UserSnippets *set, const char *const *dirs, u32 count);
void user_snippets_free(UserSnippets *set);

#endif
