// Jupyter notebooks (.ipynb, nbformat 4) as they are kept in a buffer: the file's JSON text.
// notebook_parse reads the cells out of that text with the place of each part in it, and
// every change to a notebook is an edit of the text (NbEdit), small enough that two people
// changing different cells, or different lines of one, do not undo each other. What the
// reader does not know (metadata, attachments, keys of a later format) is never rewritten.
//
// The text comes from a file or from another replica: nothing here trusts it. A text that is
// not a notebook fails to parse, and the edits are only made from a Notebook parsed from the
// very text they are applied to.
#ifndef WYE_NOTEBOOK_H
#define WYE_NOTEBOOK_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"

typedef enum NbCellKind { NB_CODE, NB_MARKDOWN, NB_RAW } NbCellKind;

typedef enum NbOutputKind {
    NB_OUT_STREAM, // what the code printed
    NB_OUT_DATA,   // a value or a picture, in one or more forms
    NB_OUT_ERROR,  // an exception and its traceback
    NB_OUT_OTHER,  // an output type this reader does not know
} NbOutputKind;

typedef struct NbOutput {
    NbOutputKind kind;
    bool is_stderr; // a stream's name
    // A stream's text, a value's text/plain, or the lines of a traceback. Terminal escape
    // sequences are still in it (nb_ansi_next reads them).
    Str text;
    Str ename, evalue; // an error's
    Str png, jpeg;     // base64, as in the file
    Str svg, markdown; // text
    Str unshown;       // the form that is there and not shown ("text/html"), or ""
    u32 start, end;    // in the text
} NbOutput;

typedef struct NbCell {
    NbCellKind kind;
    Str source;          // the cell's text, unescaped
    Str id;              // "" before nbformat 4.5
    i64 execution_count; // -1 when null or absent
    NbOutput *outputs;
    u32 output_count;
    // Where its parts are in the text; a part that is absent has start == end == 0.
    u32 start, end;               // the cell's object
    u32 source_start, source_end; // the value of "source": a string or an array of strings
    u32 outputs_start, outputs_end;
    u32 count_start, count_end; // the value of "execution_count"
    u32 type_start, type_end;   // the value of "cell_type"
} NbCell;

typedef struct Notebook {
    NbCell *cells;
    u32 count;
    u32 cells_start, cells_end; // the array of cells
    u32 minor;                  // nbformat_minor
    Str language;               // metadata.language_info.name, or kernelspec.language, or ""
    Str kernel;                 // metadata.kernelspec.name, or ""
    Str kernel_title;           // metadata.kernelspec.display_name, or ""
} Notebook;

// How many cells and outputs a notebook may have and still be read.
#define NB_MAX_CELLS 20000
#define NB_MAX_OUTPUTS 4000

// False, with a message in the arena, for a text that is not an nbformat 4 notebook.
bool notebook_parse(Arena *arena, Str text, Notebook *out, Str *error);

// The cell a place of the text is in; one between two cells is in the one before it.
// UINT32_MAX for an empty notebook.
u32 notebook_cell_at(const Notebook *nb, u32 offset);

// Replace [start, end) of the text with `text`.
typedef struct NbEdit {
    u32 start, end;
    Str text;
} NbEdit;
// In the order to apply them one after the other: from the end of the text backwards.
typedef Array(NbEdit) NbEdits;

// The text after the edits, in the arena.
Str notebook_apply(Arena *arena, Str text, const NbEdit *edits, usize count);

// Each of these adds the edits that make the change to `out`, and returns false, adding
// nothing, when it cannot be made (no such cell, nothing to change). `nb` was parsed from
// `text`.

// A cell's text becomes `source`: only the part of the file that differs is replaced.
bool notebook_set_source(Arena *arena, Str text, const Notebook *nb, u32 cell, Str source,
                         NbEdits *out);
// A new empty cell before the cell `at`, or after the last with at == count. `seed` makes
// its id (nbformat 4.5 and later).
bool notebook_insert_cell(Arena *arena, Str text, const Notebook *nb, u32 at, NbCellKind kind,
                          u64 seed, NbEdits *out);
bool notebook_delete_cell(Arena *arena, Str text, const Notebook *nb, u32 cell, NbEdits *out);
// The cell changes places with the one after it.
bool notebook_swap_cells(Arena *arena, Str text, const Notebook *nb, u32 cell, NbEdits *out);
// Code becomes prose or prose code: a code cell gains outputs and a count, another loses them.
bool notebook_set_kind(Arena *arena, Str text, const Notebook *nb, u32 cell, NbCellKind kind,
                       NbEdits *out);
// No outputs and no count, for one code cell or (cell == UINT32_MAX) for all.
bool notebook_clear_outputs(Arena *arena, Str text, const Notebook *nb, u32 cell, NbEdits *out);
// A code cell's count becomes `count` (-1: null), without touching its outputs.
bool notebook_set_count(Arena *arena, Str text, const Notebook *nb, u32 cell, i64 count,
                        NbEdits *out);
// One more output at the end of a code cell's: `output` is its JSON object, which must parse.
bool notebook_append_output(Arena *arena, Str text, const Notebook *nb, u32 cell, Str output,
                            NbEdits *out);
// More text printed by a code cell: it joins the cell's last output when that is the same
// stream, as Jupyter does, and is a new output otherwise. False once that output would hold
// more than NB_MAX_STREAM bytes: what a loop prints for ever is not kept for ever.
#define NB_MAX_STREAM (1024u * 1024)
bool notebook_append_stream(Arena *arena, Str text, const Notebook *nb, u32 cell, bool is_stderr,
                            Str more, NbEdits *out);

// Where a place of a cell's unescaped text is in the file, and back. A place between two
// lines of the array is the start of the second. False when the cell has no source, the
// place is past its end or inside a character, or (back) the file's place is not in the text
// of the source's strings.
bool notebook_source_to_text(Str text, const NbCell *cell, u32 source_offset, u32 *offset);
bool notebook_text_to_source(Str text, const NbCell *cell, u32 offset, u32 *source_offset);

// Terminal colors in an output's text. Reads one run of `text` from *at: its bytes without
// escape sequences, and the color (0-15, or -1 for the default) and boldness they are in.
// False at the end. `state` starts as {0} and carries the color from run to run.
typedef struct NbAnsi {
    i8 color; // stored + 1, so that {0} is the default
    bool bold;
} NbAnsi;
bool nb_ansi_next(Str text, usize *at, NbAnsi *state, Str *run, int *color, bool *bold);

#endif
