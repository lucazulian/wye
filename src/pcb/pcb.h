// pcb: printed circuit boards, read from the files that describe them and drawn as pictures.
//
// A board is a list of layers, and a layer a list of shapes in millimetres with y going up:
// circles, strokes with round ends, and filled polygons. A shape is dark (it adds material) or
// clear (it removes what the shapes before it left). The readers turn every format into these
// three: gerber.c the Gerber files a fabricator receives (RS-274X and X2), excellon.c their
// drill files, kicad.c a KiCad board (.kicad_pcb). render.c draws a board into pixels.
//
//   PcbBoard *board = pcb_board_new();
//   if (pcb_read(board, pcb_sniff(name, text), text, name, arena, &error)) {
//       pcb_finish(board);
//       pcb_render(board, &view, rgba);
//   }
//   pcb_board_free(board);
//
// Several files can be read into one board: each Gerber or drill file adds a layer. A board is
// not changed after pcb_finish, so that a thread can draw it while another reads it.
//
// The files come from anywhere: a reader fails with a message on what it cannot read, never
// asserts on it, and stops at PCB_MAX_ITEMS so that a small file cannot ask for a huge board.
#ifndef WYE_PCB_H
#define WYE_PCB_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// Shapes and polygon points a board may hold, together.
#define PCB_MAX_ITEMS (4u * 1000 * 1000)
#define PCB_MAX_LAYERS 96
// No coordinate is further than this from the origin, in millimetres.
#define PCB_MAX_COORD 100000.0

typedef struct PcbPoint {
    f64 x, y;
} PcbPoint;

typedef enum PcbLayerKind {
    PCB_COPPER,
    PCB_MASK, // the openings of the solder mask, not the mask
    PCB_SILK,
    PCB_PASTE,
    PCB_OUTLINE,
    PCB_DRILL,
    PCB_OTHER, // drawings, courtyards, fabrication notes
    PCB_KINDS,
} PcbLayerKind;

typedef enum PcbSide {
    PCB_TOP,
    PCB_BOTTOM,
    PCB_INNER,
    PCB_BOTH, // holes, the outline
} PcbSide;

typedef enum PcbPrimKind {
    PCB_CIRCLE,  // a: the centre, r: the radius
    PCB_STROKE,  // a, b: the ends, r: half the width
    PCB_POLYGON, // count points from first, closed
    // The next `count` shapes are drawn on their own and added or removed as one: a pad with
    // a hole in it, which must not remove what is under the pad.
    PCB_GROUP,
} PcbPrimKind;

typedef struct PcbPrim {
    u8 kind;
    bool clear;
    // A polygon: the next shape is another contour of the same one, and a point is inside
    // when it is inside an odd number of them (a board with a cutout).
    bool more;
    PcbPoint a, b;
    f64 r;
    u32 first, count;
} PcbPrim;

typedef struct PcbLayer {
    char name[64];
    PcbLayerKind kind;
    PcbSide side;
    Array(PcbPrim) prims;
    Array(PcbPoint) points;
} PcbLayer;

typedef struct PcbRect {
    f64 x0, y0, x1, y1;
} PcbRect;

typedef struct PcbBoard {
    Array(PcbLayer *) layers;
    // The board's material: the closed loops of the outline layers, or a rectangle around
    // everything when they do not close. Made by pcb_finish.
    PcbLayer substrate;
    bool outline_closed;
    u32 items; // shapes and points, in the layers and in what the readers keep aside
} PcbBoard;

PcbBoard *pcb_board_new(void);
void pcb_board_free(PcbBoard *board);
// NULL when the board has PCB_MAX_LAYERS already. The name is cut to fit.
PcbLayer *pcb_layer_add(PcbBoard *board, Str name, PcbLayerKind kind, PcbSide side);
PcbLayer *pcb_layer_find(const PcbBoard *board, Str name);
void pcb_layer_free(PcbLayer *layer);

// Each adds a shape to a layer and returns false, adding nothing, when a number is not finite
// or out of range or the board is full. `layer` need not be one of the board's: the readers
// keep the shapes of an aperture in a layer of their own.
bool pcb_add_circle(PcbBoard *board, PcbLayer *layer, PcbPoint c, f64 r, bool clear);
bool pcb_add_stroke(PcbBoard *board, PcbLayer *layer, PcbPoint a, PcbPoint b, f64 width,
                    bool clear);
bool pcb_add_polygon(PcbBoard *board, PcbLayer *layer, const PcbPoint *points, u32 count,
                     bool clear, bool more);
bool pcb_add_group(PcbBoard *board, PcbLayer *layer, u32 count, bool clear);
// The points of an arc around `c` from `start`, turning by `sweep` radians (counter-clockwise
// when positive), appended to `out`: the start is left out, the end is the last. False when
// a number is not finite.
typedef Array(PcbPoint) PcbPoints;
bool pcb_arc_points(PcbPoint c, PcbPoint start, f64 sweep, PcbPoints *out);
// An arc as strokes.
bool pcb_add_arc(PcbBoard *board, PcbLayer *layer, PcbPoint c, PcbPoint start, f64 sweep, f64 width,
                 bool clear);
// The arc from `a` to `b` through `mid`, as centre and sweep. False when the three are on a
// line (or two are the same point).
bool pcb_arc_through(PcbPoint a, PcbPoint mid, PcbPoint b, PcbPoint *c, f64 *sweep);

// How a shape is placed: mirrored (x negated) first, then turned and scaled, then moved.
typedef struct PcbPlace {
    PcbPoint at;
    f64 turn;  // radians, counter-clockwise
    f64 scale; // 0 is taken as 1
    bool mirror_x, mirror_y;
} PcbPlace;
PcbPoint pcb_place(const PcbPlace *place, PcbPoint p);
// Appends shapes [first, first + count) of `from` to `to`, placed. With `grouped` they go in
// as one group of polarity `clear`; otherwise each has its polarity inverted when `clear`.
// `from` may be `to`.
bool pcb_stamp(PcbBoard *board, PcbLayer *to, const PcbLayer *from, u32 first, u32 count,
               const PcbPlace *place, bool clear, bool grouped);

// The smallest rectangle around every shape of a layer, or of the board. False when empty.
bool pcb_layer_bounds(const PcbLayer *layer, PcbRect *out);
bool pcb_bounds(const PcbBoard *board, PcbRect *out);
// Works the substrate out. Call it once, after the last file is read.
void pcb_finish(PcbBoard *board);

// A decimal number: sign, digits, a fraction, an exponent. The whole of `s` must be the
// number, and the result finite.
bool pcb_number(Str s, f64 *out);

typedef enum PcbFormat {
    PCB_FORMAT_NONE,
    PCB_FORMAT_GERBER,
    PCB_FORMAT_EXCELLON,
    PCB_FORMAT_KICAD,
} PcbFormat;
// Whether a file name is one of a board's files, by its extension alone.
bool pcb_is_board_file(Str name);
// What a file is, from its text first and its name when the text does not say.
PcbFormat pcb_sniff(Str name, Str text);
// What layer a Gerber or drill file is, from its name: KiCad's and Protel's conventions.
// False when the name says nothing, with PCB_OTHER and PCB_BOTH.
bool pcb_guess_layer(Str name, PcbLayerKind *kind, PcbSide *side);

// What the files of one board share in their names, so that the others can be found next to
// one of them: "amp" for "amp-F_Cu.gbr", "amp.GTL" and "amp-PTH.drl". The name without its
// folder, cut at its last '-', or at its first '.' when it has none.
Str pcb_board_stem(Str name);

// Each reads one file into the board. `name` is the file's name, which names the layer of a
// Gerber or drill file. On failure the board keeps what was read so far, and `error`
// (allocated in `arena`) says what stopped it.
bool gerber_read(PcbBoard *board, Str text, Str name, Arena *arena, Str *error);
bool excellon_read(PcbBoard *board, Str text, Str name, Arena *arena, Str *error);
bool kicad_read(PcbBoard *board, Str text, Arena *arena, Str *error);
bool pcb_read(PcbBoard *board, PcbFormat format, Str text, Str name, Arena *arena, Str *error);

// --- drawing ---------------------------------------------------------------------------------

#define PCB_KIND_BIT(kind) (1u << (kind))
#define PCB_SHOW_INNER (1u << PCB_KINDS) // the copper layers inside the board
#define PCB_SHOW_DEFAULT                                                                           \
    (PCB_KIND_BIT(PCB_COPPER) | PCB_KIND_BIT(PCB_MASK) | PCB_KIND_BIT(PCB_SILK) |                  \
     PCB_KIND_BIT(PCB_OUTLINE) | PCB_KIND_BIT(PCB_DRILL))
// The largest picture pcb_render draws, in pixels on a side.
#define PCB_MAX_PIXELS 8192

// What part of a board a picture shows. A board is looked at from above, or from below with
// left and right exchanged; on the screen x goes right and y goes down:
//   screen x = board x (from below: -x),  screen y = -board y
// in millimetres. The picture's top left corner is at screen (x, y), and a millimetre is
// `scale` pixels.
typedef struct PcbView {
    f64 x, y;
    f64 scale;
    int width, height;
    bool bottom;
    u32 show; // PCB_KIND_BIT of the kinds of layer drawn, and PCB_SHOW_INNER
} PcbView;

// The rectangle of a board on the screen, in millimetres. False when the board is empty.
bool pcb_screen_bounds(const PcbBoard *board, bool bottom, PcbRect *out);
// Draws into width x height pixels of RGBA with premultiplied alpha, top row first.
// Transparent where there is no board, and through its holes. A board with one layer is
// drawn as that layer alone, in the colour of its kind; one with more as the board looks:
// the substrate, the copper of the side seen, the mask over it, the silkscreen, the holes.
// Returns false, drawing nothing, when the view's size or scale is out of range.
bool pcb_render(const PcbBoard *board, const PcbView *view, u8 *rgba);
// The coverage (0 to 255) of one layer alone, with the view's placement: what pcb_render
// builds its picture from, and what the tests look at.
bool pcb_render_layer(const PcbLayer *layer, const PcbView *view, u8 *coverage);

#endif
