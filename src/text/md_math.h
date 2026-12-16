// text/md_math: a formula written in LaTeX, as text. A Markdown preview has no typesetter:
// what it can do is write a formula with the characters Unicode has for it. Greek letters and
// the common symbols become their characters, \frac{a}{b} becomes a/b, \sqrt{x} becomes √x,
// powers and indices become superscripts and subscripts where Unicode has them (digits, signs
// and some letters) and ^(...) or _(...) where it has not. What is not understood stays as it
// was written, without its backslash. Nothing is laid out in two dimensions: no stacked
// fractions, no matrices, no big operators with limits above and below.
//
// The input is whatever a document holds: nothing here trusts it.
#ifndef WYE_TEXT_MD_MATH_H
#define WYE_TEXT_MD_MATH_H

#include "base/arena.h"
#include "base/str.h"

#define MD_MATH_MAX KB(8) // bytes of a formula read; the rest is left out

// The formula as text, in the arena: valid UTF-8 whenever the formula is, on one line.
Str md_math_text(Arena *arena, Str latex);

#endif
