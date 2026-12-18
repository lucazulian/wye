// base/jsonc_edit: one value of a hand-written JSON file changed in its text, every other byte
// kept.
//
// settings.json is written by people: comments, the order of keys, indentation, trailing commas
// and blank lines are theirs. jsonc_set changes the bytes of one member and nothing else, so a
// program can write a setting into such a file without reformatting it. It works on the text,
// not on a parsed tree; json_parse only checks that the text is valid first.
#ifndef WYE_JSONC_EDIT_H
#define WYE_JSONC_EDIT_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

// Sets the member at `path`, a list of object keys ("editor", "soft_wrap"), to `value`, JSON
// already encoded on one line; an empty `value` removes the member instead. The text is the
// whole file, an object at the top, with the comments and trailing commas json_parse accepts.
//
// - Replace: only the bytes of the old value change. With a key written twice, the last one
//   is changed, as it is the one a reader keeps.
// - Insert: the member goes last in its object, on a line of its own with the indentation of
//   its siblings (the parent's and four spaces for a first member), a comma added after the one
//   before it. Missing objects on the path are created.
// - Remove: the member, its comma and its line go, and every other copy of its key in that
//   object with it. An object left empty stays as {}.
// - A text with nothing but blanks and comments gets an object of its own after them.
//
// Returns false, leaving *out alone and filling *error, when the text does not parse, is not
// an object, or a key on the path holds something that is not an object. Removing what is not
// there succeeds with the text unchanged.
bool jsonc_set(Str text, const Str *path, u32 path_len, Str value, Arena *arena, Str *out,
               Str *error);

// Where the member at `path` is written: *key_at is the offset of its key's opening quote (of
// the last copy, as for jsonc_set). False when it is not there, and then *key_at is the key of
// the deepest member of the path that is, or the top object's opening brace, and *depth how
// many keys of the path were found. False with both 0 when the text does not parse as an
// object.
bool jsonc_find(Str text, const Str *path, u32 path_len, u32 *key_at, u32 *depth);

#endif
