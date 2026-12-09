// workspace/ignore: .gitignore rules for the project file walker.
#ifndef WYE_IGNORE_H
#define WYE_IGNORE_H

#include "base/base.h"
#include "base/str.h"

typedef struct IgnoreSet IgnoreSet;

IgnoreSet *ignore_new(void);
void ignore_free(IgnoreSet *set);

// Adds the rules of one .gitignore file. dir is the directory containing it,
// relative to the project root, "" for the root, no trailing slash. The set
// keeps its own copy of everything.
void ignore_add(IgnoreSet *set, Str dir, Str contents);

// rel_path is relative to the project root, '/' separated, no leading or
// trailing slash. Later rules override earlier ones, so add the files of
// deeper directories after those of their parents.
//
// Only the path itself is tested, not its parents: "build/" ignores the
// directory build, and the walker is expected not to descend into it.
bool ignore_match(const IgnoreSet *set, Str rel_path, bool is_dir);

// For a path reported by a file watcher, whose kind is not known: true when a
// folder above it matches, or the path itself matches both as a file and as a
// folder. A path that only might match is not matched.
bool ignore_match_within(const IgnoreSet *set, Str rel_path);

#endif
