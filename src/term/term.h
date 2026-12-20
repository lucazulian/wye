// term: the headless core of a terminal emulator. Bytes from the child process
// go in, a grid of cells with scrollback comes out. No pty and no drawing here.
//
// Pictures, sent as sixel (DCS q) or with the kitty graphics protocol (APC G), are decoded
// here and laid over cells: each cell they cover names the picture and which of its tiles it
// shows, and moves, scrolls and is overwritten as any cell is. The front end draws them.
#ifndef WYE_TERM_H
#define WYE_TERM_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// kind: 0 default, 1 palette index (in r, 0..255), 2 RGB.
typedef struct TermColor {
    u8 kind;
    u8 r, g, b;
} TermColor;

enum {
    TERM_BOLD = 1,
    TERM_ITALIC = 2,
    TERM_UNDERLINE = 4,
    TERM_INVERSE = 8,
    TERM_DIM = 16,
    TERM_STRIKE = 32,
    TERM_WIDE = 64,       // first cell of a 2-cell char
    TERM_WIDE_TAIL = 128, // second cell
};

typedef struct TermCell {
    u32 cp;           // 0 for empty; base code point
    u32 combining[2]; // up to two combining marks, 0 if none
    TermColor fg, bg;
    u8 attrs;
    u16 image;                // a picture (term_image), 0 for none; then cp is 0
    u16 image_col, image_row; // the tile of it the cell shows, from its top left
} TermCell;

typedef struct Term Term;

// A picture as the front end draws it: the pixels, and how many cells it covers from the top
// left of its tile (0, 0), which may be a fraction of a cell at its right and bottom.
typedef struct TermImage {
    const u8 *rgba; // premultiplied alpha, top row first
    u32 width, height;
    u64 serial; // the same pixels keep their serial: a texture made of them can be kept
    f32 cols, rows;
} TermImage;

// Any callback may be NULL.
typedef struct TermCallbacks {
    void *user;
    // Replies to the application (cursor position reports, DA, etc.).
    void (*write)(void *user, const u8 *data, usize len);
    // OSC 0/2. The string is valid UTF-8 and only lives for the call.
    void (*title)(void *user, Str title);
    void (*bell)(void *user);
} TermCallbacks;

// Sizes are clamped to 1..4096 cells, scrollback to about a million lines.
Term *term_new(u32 cols, u32 rows, u32 scrollback_lines, TermCallbacks callbacks);
void term_free(Term *t);
// Output of the child process; sequences and UTF-8 may be split across calls.
void term_feed(Term *t, const u8 *data, usize len);
// A new width lays the main screen and its scrollback out again (reflow): rows joined by
// autowrap are one line, cut again at the new width, and the cursor stays on its character.
// The alternate screen is only cut or extended. Rows that no longer fit above the cursor move
// into scrollback and come back when the screen grows.
void term_resize(Term *t, u32 cols, u32 rows);
u32 term_cols(const Term *t);
u32 term_rows(const Term *t);
// Row 0 is the top of the visible screen; negative rows index scrollback (-1 is
// the line just above the screen). Returns NULL out of range. The returned row
// has term_cols() cells and is valid until the next feed or resize.
const TermCell *term_row(const Term *t, i32 row);
// True when the row ended by autowrap, so the next row continues the same line.
bool term_row_wrapped(const Term *t, i32 row);
// Lines available above the screen (0 on the alternate screen).
u32 term_scrollback_count(const Term *t);
// About how many bytes the terminal holds: both screens and its scrollback, as cells of the
// present width (a line scrolled off a wider screen keeps its own).
usize term_memory(const Term *t);
void term_cursor(const Term *t, u32 *col, u32 *row, bool *visible);
// The size of a cell in pixels, as drawn: pictures are cut into cells of this size, and
// programs that ask for it are told (CSI 14 t, CSI 16 t, XTSMGRAPHICS). 10 by 20 until set.
void term_set_cell_size(Term *t, u32 width, u32 height);
// The picture a cell names; false for an id that names none (any more).
bool term_image(const Term *t, u16 id, TermImage *out);
// DECSCUSR value: 0/1 blinking block, 2 block, 3/4 underline, 5/6 bar.
u32 term_cursor_shape(const Term *t);

// Modes the front end needs to know about.
bool term_alt_screen(const Term *t);
bool term_app_cursor_keys(const Term *t); // DECCKM
bool term_bracketed_paste(const Term *t); // mode 2004
// How many times the program asked for bracketed paste. One that reads a line at a time asks
// at every prompt: a new count says it is reading again. A reset does not take it back.
u32 term_paste_asks(const Term *t);
u32 term_mouse_mode(const Term *t);    // 0 none, else 1000/1002/1003
bool term_mouse_sgr(const Term *t);    // mode 1006
bool term_focus_events(const Term *t); // mode 1004

// Monotonic counter bumped whenever visible content or the cursor may have
// changed (the front end redraws when it changes).
u64 term_generation(const Term *t);

// Appends the text of a cell range (inclusive, scrollback allowed) as UTF-8 to
// out, trimming trailing blanks per line and joining lines with '\n' (no
// newline between rows that were soft-wrapped).
void term_copy_text(const Term *t, i32 row0, u32 col0, i32 row1, u32 col1, ByteBuf *out);

// Searching the screen and the scrollback, from the oldest line down. A match never crosses a
// real line break, but it does cross rows joined by autowrap. Flags have the values of
// text/search.h's FIND_ flags.
enum { TERM_FIND_CASE = 1, TERM_FIND_WORD = 2, TERM_FIND_REGEX = 4 };
// The first and last cell of a match (inclusive), with term_row's row numbers.
typedef struct TermMatch {
    i32 row;
    u32 col;
    i32 end_row;
    u32 end_col;
} TermMatch;
typedef Array(TermMatch) TermMatches;
// Appends up to `max` matches of needle in order to out. Returns false on an invalid regular
// expression, with *error (may be NULL) a static message; an empty needle matches nothing.
// ASCII letters only are folded when TERM_FIND_CASE is not set.
bool term_search(const Term *t, Str needle, u32 flags, u32 max, TermMatches *out,
                 const char **error);

#endif
