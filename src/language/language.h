// language: syntax trees for buffers, built on tree-sitter.
//
//   LanguageRegistry  the languages Wye knows: grammar, queries, settings
//   Syntax            the syntax tree of one buffer, kept current as it changes
//
// Grammars are compiled in (C, JSON, Python, Markdown) or loaded from shared
// libraries at run time. Everything the editor asks of a language (colors,
// folds, indentation, outline, injected languages) is a tree-sitter query, so
// adding a language is adding a grammar and a few query files.
//
// This module is headless: it knows nothing of windows or drawing.
#ifndef WYE_LANGUAGE_H
#define WYE_LANGUAGE_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/pool.h"
#include "base/str.h"
#include "language/cells.h"
#include "text/buffer.h"

// What a highlight capture means, independent of any theme. Capture names in
// queries are mapped by their dotted prefix: @function.builtin -> SYN_FUNCTION.
// clang-format off
#define SYNTAX_STYLES(X) \
    X(none)              \
    X(keyword)           \
    X(string)            \
    X(comment)           \
    X(number)            \
    X(function)          \
    X(type)              \
    X(constant)          \
    X(variable)          \
    X(property)          \
    X(operator)          \
    X(punctuation)       \
    X(escape)            \
    X(label)             \
    X(tag)               \
    X(attribute)         \
    X(title)             \
    X(emphasis)          \
    X(strong)            \
    X(link)              \
    X(literal)           \
    X(inserted)          \
    X(deleted)
// clang-format on

typedef enum SyntaxStyle {
#define X(name) SYN_##name,
    SYNTAX_STYLES(X)
#undef X
        SYN_COUNT
} SyntaxStyle;

typedef struct LanguageSettings {
    u32 tab_width, indent_width; // 0: not set, use the editor's
    i8 use_tabs;                 // -1: not set
    i8 format_on_save;           // 0: not set, 1: on, -1: off
    // Comment markers for Toggle Comment: "//", and "/*" "*/". Empty when the
    // language has none of that kind.
    char line_comment[8];
    char block_comment[2][8];
} LanguageSettings;

// Sets the comment markers from JSON: "line_comment": "#" and
// "block_comment": ["/*", "*/"], for language.json and extensions. Markers
// longer than 7 bytes, or with a line break, are ignored.
struct JsonValue;
void language_read_comments(LanguageSettings *s, const struct JsonValue *object);

typedef struct Language Language;
typedef struct LanguageRegistry LanguageRegistry;

// With builtin == false the registry starts empty (for tests of loading).
LanguageRegistry *registry_new(bool builtin);
void registry_free(LanguageRegistry *reg);
// Loads every grammar found in dir: one folder per language holding
// language.json ({"name", "extensions", "filenames", "library", "line_comment", "block_comment",
// "tab_width", "indent_width", "use_tabs"}), the shared library and a
// queries/ folder. Returns how many were loaded; problems go to stderr.
u32 registry_load_dir(LanguageRegistry *reg, const char *dir);
// A language described by the caller (an extension) rather than by a
// language.json. `library` is the grammar's shared library, NULL for a
// language that only has file names and settings; `symbol` its entry point,
// empty for tree_sitter_<name>; `queries_dir` holds highlights.scm,
// injections.scm, folds.scm, indents.scm and outline.scm, each optional.
typedef struct LanguageSpec {
    Str name;
    const char *library, *queries_dir;
    Str symbol;
    const Str *extensions, *filenames;
    u32 extension_count, filename_count;
    LanguageSettings settings;
} LanguageSpec;
// NULL with the reason in *error (in arena) when the grammar cannot be loaded.
const Language *registry_add(LanguageRegistry *reg, const LanguageSpec *spec, Arena *arena,
                             Str *error);
// Takes a language added at run time out of the lookups. Syntax trees made
// with it keep working: the grammar stays loaded until registry_free.
void registry_retire(LanguageRegistry *reg, const Language *lang);
const Language *registry_find(const LanguageRegistry *reg, Str name);
// By file name or extension; NULL for a file of no known language. A name or an extension
// that matches no language as written is tried again ignoring case: "README.MD", "Main.PY".
const Language *registry_for_path(const LanguageRegistry *reg, Str path);
// How much of the start and of the end of a file registry_for_content looks at.
#define LANGUAGE_CONTENT_BYTES 1024
// By what the text says of itself, for a file whose name tells nothing: `head` is the start
// of the text and `tail` its end (each at most LANGUAGE_CONTENT_BYTES; they may overlap).
// In order: a "#!" line, by its interpreter ("#!/usr/bin/env python3" is Python); an Emacs
// mode line in the first line or the second after a "#!" ("-*- mode: ruby -*-"); a Vim
// modeline in the first or the last five lines ("vim: set ft=sh:"); and a first line that
// only one kind of file starts with ("<?php", "<?xml", "<!DOCTYPE html", "diff --git").
// NULL when nothing does.
const Language *registry_for_content(const LanguageRegistry *reg, Str head, Str tail);
// Puts every language's settings back to what it started with, before a new
// set of overrides is applied.
void registry_reset_options(LanguageRegistry *reg);
// Overrides one setting of a language ("tab_width", "indent_width", "use_tabs",
// "format_on_save").
bool registry_set_option(LanguageRegistry *reg, Str language, Str key, i64 value);
// Compiles every language's queries and returns how many failed (reported on
// stderr): 0 when all is well. Normally queries are compiled on first use.
u32 registry_query_errors(const LanguageRegistry *reg);
u32 registry_count(const LanguageRegistry *reg);
const Language *registry_at(const LanguageRegistry *reg, u32 index);

Str language_name(const Language *lang);
LanguageSettings language_settings(const Language *lang);
// What the language sets before the person's settings: its own tab width, tabs...
LanguageSettings language_default_settings(const Language *lang);
// False for languages that only carry settings (no grammar).
bool language_has_grammar(const Language *lang);
// The openers typing closes in the language's files: ( [ { and the quotes it pairs, " and '
// in most; ` too where it quotes (Markdown, JavaScript, shell, Go...); no ' where it is not a
// quote (Rust's lifetimes, OCaml's type variables, a Lisp's quote). lang may be NULL (plain
// text).
Str language_pairs(const Language *lang);

typedef struct OutlineItem {
    Str name;   // arena-owned, one line
    u32 offset; // start of the item
    u32 end;    // end of the item (its whole body)
    u32 row;
    u32 depth; // nesting inside other items
} OutlineItem;

typedef Array(OutlineItem) Outline;

// The items of an outline (in document order, as syntax_outline gives them) that contain
// offset, from the outermost: their indices go to out, at most max. Returns how many.
u32 outline_enclosing(const OutlineItem *items, usize count, u32 offset, u32 *out, u32 max);

typedef struct Syntax Syntax;

// Counts what tree-sitter allocates (trees, parsers, queries) from now on: called once, before
// anything is parsed. syntax_memory is then the bytes it holds, from any thread; 0 without it.
void syntax_count_memory(void);
u64 syntax_memory(void);

// lang may be NULL or grammarless: the Syntax then exists but answers nothing.
// With a pool, parsing happens in the background on a snapshot of the text;
// without one it happens inside syntax_update.
Syntax *syntax_new(Buffer *buf, const LanguageRegistry *reg, const Language *lang,
                   ThreadPool *pool);
void syntax_free(Syntax *syn);
const Language *syntax_language(const Syntax *syn);
// The language at a byte offset: that of the deepest injected layer there (a
// code block in Markdown, CSS in HTML) for which accept says yes, else the
// document's. accept may be NULL to take any. Follows the last parse.
const Language *syntax_language_at(const Syntax *syn, u32 offset,
                                   bool (*accept)(const Language *lang));
// Follows the buffer: shifts the tree by the edits made since the last call
// and starts a reparse if needed. Cheap when nothing changed.
void syntax_update(Syntax *syn);
// Brings the tree fully up to date before returning (tests, small files).
void syntax_parse_now(Syntax *syn);
// True while the tree lags behind the text.
bool syntax_is_stale(const Syntax *syn);
// False when the place last typed in may show colors older than its text. The
// tree may lag behind and the colors still be right: see "spots" in syntax.c.
bool syntax_colors_are_current(const Syntax *syn);
// Changes every time a new tree is installed: redraw when it does.
u64 syntax_generation(const Syntax *syn);

// Writes a SyntaxStyle for each byte of [start, end) into styles.
void syntax_highlight(const Syntax *syn, u32 start, u32 end, u8 *styles);
// The block that can be folded from this row: true and its last row.
bool syntax_fold_at(const Syntax *syn, u32 row, u32 *end_row);
// The row a new line typed at offset should be indented one level deeper than.
bool syntax_indent_parent(const Syntax *syn, u32 offset, u32 *row);
typedef enum BracketResult {
    BRACKET_UNKNOWN, // no usable tree here: decide by the text
    BRACKET_NONE,    // the character is not a bracket of the language (it is in a string, say)
    BRACKET_FOUND,
} BracketResult;

// The partner of the bracket character at offset, according to the syntax
// tree: brackets inside strings and comments are not brackets.
BracketResult syntax_bracket_pair(const Syntax *syn, u32 offset, u32 *open, u32 *close);
// The other quote of the string a quote character at offset opens or closes, according to the
// syntax tree: the ends of the innermost node that reads [letters]q...q, such as a string with
// its prefix. A quote that is an apostrophe in a comment or inside another string is none.
BracketResult syntax_quote_pair(const Syntax *syn, u32 offset, u32 *open, u32 *close);

// A bracket of the language and how deep it is nested: 0 for a pair that is inside no other.
typedef struct SyntaxBracket {
    u32 offset, depth;
} SyntaxBracket;

// The brackets ( ) [ ] { } of the language in [start, end), in the order of the text, with
// their depth: how many brackets are open before them and not yet closed, counting only
// those that are tokens of the nodes around them (a bracket pairs with one of its own node).
// The two of a pair have the same depth. Brackets inside strings and comments are not
// brackets, nor are those of a language injected into another. Returns how many were written,
// at most cap; 0 without a tree. The tree may lag behind the text by an edit: check that the
// byte at an offset is still a bracket before trusting it.
u32 syntax_bracket_depths(const Syntax *syn, u32 start, u32 end, SyntaxBracket *out, u32 cap);
// The smallest syntax node strictly larger than [start, end).
bool syntax_enclosing(const Syntax *syn, u32 start, u32 end, u32 *node_start, u32 *node_end);
// The items of the language's outline.scm, and its code cells by their titles ("%% load"; a
// cell without one is "%% 3", its place among the cells).
void syntax_outline(const Syntax *syn, Arena *arena, Outline *out);

// A row that can be run, from the language's runnables.scm: @item is where,
// @name what, @parent what contains it (a class; optional), and (#set! run.command "...")
// how, with {name}, {parent}, {file}, {python} (the project's interpreter) and {junit} in it.
// (#set! run.results "junit") says what the run reports (workspace/test_results.h), and (#set!
// debug.config "{...}") how to debug it instead, as a debug configuration in JSON with the same
// placeholders. (#set! run.coverage "...") is the command of Run with Coverage: the same run
// under the language's coverage tool, which writes its report (LCOV, Cobertura XML or a Go
// profile: workspace/coverage.h tells which from the content) to the file {coverage}.
typedef struct Runnable {
    Str name, parent, command; // arena-owned; the command is the template, not yet filled
    Str results, debug;        // "" when the pattern says nothing
    Str coverage;              // the command that also writes a coverage report, or ""
    u32 row;
} Runnable;
typedef Array(Runnable) Runnables;

// One per row at most (the first), in order of rows.
void syntax_runnables(const Syntax *syn, Arena *arena, Runnables *out);
// The code cells of the text, from the language's cells.scm: @cell is a line that starts one
// (`# %%` in Python). Only a marker at the start of its line counts. In order; none for a
// language without the query or a text without markers.
void syntax_cells(const Syntax *syn, Arena *arena, CodeCells *out);
// Number of injected-language layers (for tests).
u32 syntax_layer_count(const Syntax *syn);
// How many injected layers have been parsed so far, as opposed to reused
// from the previous tree (for tests).
u64 syntax_layer_parses(const Syntax *syn);
// The root tree as an S-expression, malloc'd (for tests).
char *syntax_sexp(const Syntax *syn);
// Parses text from scratch and returns its S-expression, malloc'd (for tests).
char *language_sexp(const Language *lang, Str text);

#endif
