// text/markdown: reads Markdown (CommonMark and GitHub's extensions, in the
// parts people use) into a flat list of blocks, ready to be laid out.
#ifndef WYE_MARKDOWN_H
#define WYE_MARKDOWN_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// MD_FOOTNOTE: the mark of a footnote, "[1]", which links to it. MD_MATH: a formula, already
// turned into text (text/md_math.h).
enum { MD_BOLD = 1, MD_ITALIC = 2, MD_CODE = 4, MD_STRIKE = 8, MD_FOOTNOTE = 16, MD_MATH = 32 };

typedef struct MdSpan {
    Str text; // one line; for an image, its description
    u8 flags;
    bool line_break; // a forced line break; no text
    bool image;
    Str href;  // where a link leads; empty for none
    Str src;   // the image
    u32 width; // an image's width, when given; 0 otherwise
} MdSpan;

typedef struct MdSpans {
    MdSpan *items;
    u32 count;
} MdSpans;

// MD_MATH_BLOCK: a formula on lines of its own ($$ ... $$, or a ```math block), as text.
typedef enum MdKind {
    MD_PARAGRAPH,
    MD_HEADING,
    MD_CODE_BLOCK,
    MD_RULE,
    MD_TABLE,
    MD_MATH_BLOCK,
} MdKind;
typedef enum MdAlign { MD_LEFT, MD_CENTER, MD_RIGHT } MdAlign;

typedef struct MdBlock {
    MdKind kind;
    u32 row;    // source line it starts on
    u8 level;   // headings: 1 to 6
    u8 quote;   // how many block quotes it is in
    u8 indent;  // how many list items it is in
    bool tight; // follows the previous block closely (items of a compact list)
    Str marker; // the first block of a list item: "•" or "3."
    i8 task;    // likewise: -1 no checkbox, 0 empty, 1 checked
    MdSpans text;
    Str code, language;
    Str anchor; // what a link "#anchor" goes to: a footnote's text is "fn-1"; empty for none
    // Tables: rows x columns cells, the first row being the header.
    MdSpans *cells;
    MdAlign *aligns;
    u32 rows, columns;
} MdBlock;

typedef Array(MdBlock) MdBlocks;

// Footnotes: "[^id]" in the text is a mark, numbered in the order the marks appear, and
// "[^id]: text" (with its following indented lines) is the note, which shows nowhere but at
// the end of the document, after a rule, under its number. A mark without a note stays as
// it was written.
//
// Everything is allocated in the arena, except the array itself.
void markdown_parse(Arena *arena, Str text, MdBlocks *out);
// The text of a heading as a link target: "Using it!" -> "using-it".
Str markdown_slug(Arena *arena, MdSpans spans);

#endif
