// workspace/icon_theme: which icon a file or a folder gets, and the drawings an
// icon theme puts in place of Wye's. Drawing them is the application's
// (src/app/file_icons.c); this module only decides.
//
// An icon is named by its kind, a short name ("rust", "folder", "lock") that
// is both one of Wye's built-in drawings and the key a color theme colors it
// by. A file's kind comes from, in order: its whole name ("Dockerfile",
// "package.json"), what follows one of its dots, the longest first ("d.ts",
// then "ts"), and what comes before its first "." or "-" ("README.it",
// "LICENSE-MIT"); all ignoring case. At each step an icon theme's rules come
// before the built-in ones.
//
// An icon theme is a JSON file (comments allowed) in this shape:
//
//   { "file_stems":    { "Makefile": "build", "Procfile": "process" },
//     "file_suffixes": { "rs": "rust", "d.ts": "types" },
//     "file_icons":    { "rust": { "path": "icons/rust.svg" },
//                        "process": { "path": "icons/process.svg" } },
//     "directory_icons": { "collapsed": "icons/folder.svg",
//                          "expanded": "icons/folder-open.svg" },
//     "named_directory_icons": { "src": { "collapsed": "...", "expanded": "..." } } }
//
// Everything is optional and adds to Wye's own theme: what the file does not
// name keeps Wye's rule and drawing. A kind may be new when file_icons draws
// it. Paths are relative to the file's folder and stay inside it; each drawing
// must pass svg_check.
#ifndef WYE_ICON_THEME_H
#define WYE_ICON_THEME_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

// The name of the built-in theme, which "icon_theme" picks by default.
#define ICON_THEME_BUILTIN "wye"

typedef struct IconTheme IconTheme;

typedef struct IconPick {
    Str kind; // "rust", "folder", "folder_open"...
    Str svg;  // the theme's drawing; empty for Wye's drawing of the kind
} IconPick;

// Reads an icon theme; `dir` is the folder its paths start from. NULL when the
// file is not an icon theme, with the reason in `error`. A drawing that cannot
// be read, or that svg_check refuses, is left out and the theme is still
// returned, with the first such problem in `error`. `error` is allocated in
// `arena` and left empty when all went well.
IconTheme *icon_theme_load(Str json, const char *dir, Arena *arena, Str *error);
void icon_theme_free(IconTheme *t);

// The icon of a file or folder, by its name alone (no slashes). `t` may be
// NULL, for Wye's own theme.
IconPick icon_theme_pick(const IconTheme *t, Str name, bool is_dir, bool open);
// The theme's drawing of a kind, or empty for Wye's. This also covers the
// interface's own icons ("ui_branch", "ui_search"...).
Str icon_theme_svg(const IconTheme *t, Str kind);

// A name "icon_theme" may hold: letters, digits, spaces, "-", "_" and ".",
// at most 48 long, not starting with ".".
bool icon_theme_name_ok(Str name);

#endif
