// workspace/editorconfig: the rules of EditorConfig files (https://spec.editorconfig.org).
//
// A project's `.editorconfig` files say, per glob of file names, how its files are indented,
// how their lines end, their charset, whether trailing white space is trimmed and whether they
// end with a newline. editorconfig_resolve gathers them for one file, from its folder up to the
// first file that says `root = true`, nearer files winning, and fills in the defaults the
// specification asks for. editorconfig_apply and editorconfig_glob are its parts, usable on
// text already in memory.
//
// The files come from any project and are read as hostile: malformed lines and values are
// ignored, names and values longer than the specification's limits are skipped, and a glob
// is matched by a simulation of its automaton, in time proportional to the pattern's length
// times the path's, whatever its braces and stars.
#ifndef WYE_EDITORCONFIG_H
#define WYE_EDITORCONFIG_H

#include "base/base.h"
#include "base/str.h"

// The specification's limits; longer section names and values are ignored. (Keys are only
// compared with the known names, none longer than its limit.)
#define EDITORCONFIG_MAX_SECTION 4096
#define EDITORCONFIG_MAX_VALUE 4096
// Numbers above this (indent_size, tab_width, max_line_length) are ignored.
#define EDITORCONFIG_MAX_NUMBER 100000u

typedef enum EcEol { EC_EOL_UNSET, EC_EOL_LF, EC_EOL_CRLF, EC_EOL_CR } EcEol;
typedef enum EcCharset {
    EC_CHARSET_UNSET,
    EC_CHARSET_UTF8,
    EC_CHARSET_UTF8_BOM,
    EC_CHARSET_LATIN1,
    EC_CHARSET_UTF16BE,
    EC_CHARSET_UTF16LE
} EcCharset;

typedef struct EditorConfig {
    i8 indent_style;             // -1 unset, 0 spaces, 1 tabs
    u32 indent_size;             // 0 unset; "tab" resolves to tab_width (spec)
    bool indent_size_is_tab;     // indent_size = tab
    u32 tab_width;               // 0 unset; defaults to indent_size when only that is given (spec)
    u8 end_of_line;              // EcEol
    u8 charset;                  // EcCharset
    i8 trim_trailing_whitespace; // -1 unset, 0, 1
    i8 insert_final_newline;     // -1 unset, 0, 1
    u32 max_line_length;         // 0 unset or "off"
} EditorConfig;

// Everything unset.
void editorconfig_init(EditorConfig *ec);

// Glob of a section name against a path relative to the file's folder ('/'-separated), with the
// spec's rules: a pattern without '/' matches the file name in any folder; with '/', it is
// anchored at the folder of the .editorconfig (a leading '/' is dropped). `*` is any run of
// characters but '/', `**` any run, `?` one character but '/', `[seq]` and `[!seq]` one
// character (never '/') in or out of a set of characters and ranges, `{a,b}` either
// alternative (nested), `{num1..num2}` an integer in that range (possibly negative), and a
// backslash makes the next character literal. A brace without a comma, a bracket without its
// closing one or with a '/' in it, are literal. False for a pattern longer than
// EDITORCONFIG_MAX_SECTION or with braces nested deeper than 64.
bool editorconfig_glob(Str pattern, Str rel_path);

// Applies the sections of one file's text that match rel_path, in order (later win), on top
// of *ec, for keys the file sets. Returns true when the preamble says root = true. Keys and
// values are case-insensitive; "unset" clears a key back to unset; unknown keys, invalid
// values and malformed lines are ignored; ';' and '#' start comments at line start.
// indent_size = tab sets indent_size_is_tab and indent_size to 0; a number clears the flag.
bool editorconfig_apply(EditorConfig *ec, Str text, Str rel_path);

// The specification's defaults, applied once all files are: indent_style = tab with no
// indent_size gives indent_size = tab; a numeric indent_size with no tab_width gives that
// tab_width; indent_size = tab with a tab_width gives indent_size = tab_width (the flag
// stays set). indent_size = tab with no tab_width leaves indent_size at 0.
void editorconfig_defaults(EditorConfig *ec);

// Resolves for an absolute file path: starts from editorconfig_init, reads `.editorconfig` in
// the file's folder and every folder above it, up to "/" or the first with root = true; files
// nearer the file win. Then applies editorconfig_defaults. Returns false when no file was
// found (and *ec is then all unset). Files larger than 1 MB are skipped.
bool editorconfig_resolve(EditorConfig *ec, const char *abs_path);

#endif
