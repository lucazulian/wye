// The board readers and the renderer on anything.
//  - Gerber, Excellon and KiCad from raw bytes, and from text assembled out of the words each
//    format uses, so that the readers get past their first line: never a crash, a failure
//    always has a message, and a board never holds more than PCB_MAX_ITEMS;
//  - whatever was read: every number finite and in range, every polygon's points inside its
//    layer, every group within the shapes that follow it;
//  - the board drawn, from above and from below, at a scale and a place taken from the bytes:
//    never a write outside the picture (ASan watches its ends).
#include "base/arena.h"
#include "pcb/pcb.h"

#include <math.h>
#include <stdlib.h>

static const char *const k_gerber_words[] = {
    "%FSLAX24Y24*%",
    "%FSTIX23Y23*%",
    "%MOMM*%",
    "%MOIN*%",
    "%ADD10C,0.5*%",
    "%ADD11R,1X2X0.3*%",
    "%ADD12O,2X1*%",
    "%ADD13P,2X5X10*%",
    "%AMM*1,1,$1,0,0*21,0,$1,$2,0,0,45*7,0,0,2,1,0.2,0*%",
    "%AMN*4,1,3,0,0,1,0,1,1,0,0,30*5,1,6,0,0,$1+1,0*20,1,0.2,0,0,$1x2,1,0*%",
    "%AMK*$3=$1/2*6,0,0,3,0.2,0.3,2,0.1,4,0*1,0,$3,0,0*%",
    "%ADD14M,1X2*%",
    "%ADD15N,3*%",
    "%ADD16K,3*%",
    "D16*",
    "D10*",
    "D11*",
    "D12*",
    "D13*",
    "D14*",
    "D15*",
    "D20*",
    "X1000Y2000D03*",
    "X-30000Y5000D01*",
    "X0Y0D02*",
    "Y40000D01*",
    "X25000I5000J-5000D01*",
    "G01*",
    "G02*",
    "G03*",
    "G74*",
    "G75*",
    "G36*",
    "G37*",
    "%LPC*%",
    "%LPD*%",
    "%LMXY*%",
    "%LR33*%",
    "%LS2.5*%",
    "%SRX3Y2I4J5*%",
    "%SR*%",
    "%ABD20*%",
    "%AB*%",
    "G04 note*",
    "%TF.FileFunction,Profile,NP*%",
    "%TF.FileFunction,Copper,L2,Inr*%",
    "M02*",
    "X",
    "Y",
    "D",
    "*",
    "%",
    "9",
    "-",
    ".",
    "$",
    "(",
    ",",
};

static const char *const k_drill_words[] = {
    "M48\n",
    "METRIC,TZ\n",
    "INCH,LZ\n",
    "METRIC,LZ,000.00\n",
    "T1C0.8\n",
    "T2F100S5C1.2\n",
    "%\n",
    "T1\n",
    "T2\n",
    "X1.5Y2.5\n",
    "X1000Y-2000\n",
    "Y300\n",
    "X1Y1G85X5Y1\n",
    "G00X3Y3\n",
    "M15\n",
    "G01X6Y3\n",
    "M16\n",
    "G05\n",
    "G90\n",
    "G91\n",
    "R5X1.0\n",
    "R9999Y2\n",
    ";FILE_FORMAT=4:4\n",
    "M30\n",
    "X",
    "Y",
    "T",
    "C",
    "9",
    ".",
    "-",
    "\n",
    "G",
    "R",
};

// The long ones apart: adjacent literals in a table read as a missing comma.
static const char k_kicad_pad_1[] =
    "(pad \"1\" thru_hole oval (at 1 0 90) (size 2 1) (drill oval 1 0.5 (offset 0.2 0)) (layers "
    "\"*.Cu\" \"*.Mask\")) ";
static const char k_kicad_pad_2[] =
    "(pad \"2\" smd roundrect (at 0 1) (size 1 1) (layers \"F&B.Cu\" \"F.Paste\") "
    "(roundrect_rratio 0.4)) ";
static const char k_kicad_pad_3[] =
    "(pad 3 smd custom (at 0 0) (size 1 1) (layers \"F.Cu\") (options (anchor rect)) (primitives "
    "(gr_poly (pts (xy 0 0) (xy 1 0) (arc (start 1 0) (mid 2 1) (end 1 2))) (width 0.1)))) ";

static const char *const k_kicad_words[] = {
    "(kicad_pcb ",
    "(layers (0 \"F.Cu\" signal) (1 \"In1.Cu\" signal) (31 \"B.Cu\" signal)) ",
    "(segment (start 1 2) (end 30 4) (width 0.25) (layer \"F.Cu\")) ",
    "(arc (start 0 0) (mid 1 1) (end 2 0) (width 0.2) (layer \"B.Cu\")) ",
    "(via (at 5 5) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\")) ",
    "(footprint \"X\" (layer \"F.Cu\") (at 10 10 45) ",
    "(module X (at 3 3) ",
    k_kicad_pad_1,
    k_kicad_pad_2,
    k_kicad_pad_3,
    "(fp_line (start 0 0) (end 1 1) (layer \"F.SilkS\") (width 0.1)) ",
    "(fp_arc (start 0 0) (end 1 0) (angle 270) (layer \"F.SilkS\") (width 0.1)) ",
    "(gr_rect (start 0 0) (end 20 10) (stroke (width 0.1)) (fill solid) (layer \"Edge.Cuts\")) ",
    "(gr_circle (center 5 5) (end 6 5) (stroke (width 0.1)) (layer \"Edge.Cuts\")) ",
    "(gr_curve (pts (xy 0 0) (xy 1 3) (xy 3 3) (xy 4 0)) (layer \"Dwgs.User\")) ",
    "(zone (layer \"B.Cu\") (filled_polygon (pts (xy 0 0) (xy 9 0) (xy 9 9)))) ",
    "(layer \"",
    "\") ",
    ") ",
    "(",
    "\"",
    "\\",
    "1e308 ",
    "-7.5 ",
    "(at ",
    "(xy ",
    "(pts ",
};

typedef struct Bytes {
    const u8 *p;
    usize n, at;
} Bytes;

static u8 next(Bytes *b) {
    return b->at < b->n ? b->p[b->at++] : 0;
}

static Str assemble(Arena *arena, Bytes *b, const char *const *words, usize count) {
    Str text = S("");
    while (b->at < b->n && text.len < 4096)
        text = str_concat(arena, text, str_from_cstr(words[next(b) % count]));
    return text;
}

static bool in_range(PcbPoint p) {
    return isfinite(p.x) && isfinite(p.y) && fabs(p.x) <= PCB_MAX_COORD &&
           fabs(p.y) <= PCB_MAX_COORD;
}

static void check_layer(const PcbLayer *layer) {
    ASSERT(strlen(layer->name) < sizeof layer->name);
    ASSERT(layer->kind < PCB_KINDS && layer->side <= PCB_BOTH);
    for (usize i = 0; i < layer->prims.len; i++) {
        const PcbPrim *prim = &layer->prims.items[i];
        ASSERT(prim->kind <= PCB_GROUP);
        if (prim->kind == PCB_POLYGON) {
            ASSERT(prim->count >= 3);
            ASSERT(prim->first <= layer->points.len &&
                   prim->count <= layer->points.len - prim->first);
        } else if (prim->kind == PCB_GROUP) {
            ASSERT(prim->count >= 1);
        } else {
            ASSERT(in_range(prim->a) && in_range(prim->b));
            ASSERT(isfinite(prim->r) && prim->r >= 0 && prim->r <= PCB_MAX_COORD);
        }
    }
    for (usize i = 0; i < layer->points.len; i++) ASSERT(in_range(layer->points.items[i]));
}

static void check_board(PcbBoard *board, Bytes *b) {
    ASSERT(board->items <= PCB_MAX_ITEMS);
    ASSERT(board->layers.len <= PCB_MAX_LAYERS);
    pcb_finish(board);
    for (usize i = 0; i < board->layers.len; i++) check_layer(board->layers.items[i]);
    check_layer(&board->substrate);
    PcbRect box;
    bool any = pcb_bounds(board, &box);
    ASSERT(!any || (box.x0 <= box.x1 && box.y0 <= box.y1));
    // A picture of exactly its size, so that ASan sees a write past its end.
    PcbView view = {.width = 1 + next(b) % 48, .height = 1 + next(b) % 48};
    view.scale = pow(10, (f64)(next(b) % 9) - 3);
    view.bottom = next(b) & 1;
    view.show = next(b);
    PcbRect screen = {0, 0, 0, 0};
    pcb_screen_bounds(board, view.bottom, &screen);
    view.x = screen.x0 + (screen.x1 - screen.x0) * ((f64)next(b) - 64) / 128;
    view.y = screen.y0 + (screen.y1 - screen.y0) * ((f64)next(b) - 64) / 128;
    usize count = (usize)view.width * (usize)view.height;
    u8 *rgba = malloc(count * 4), *cover = malloc(count);
    ASSERT(rgba && cover);
    if (pcb_render(board, &view, rgba)) {
        // Premultiplied: no colour is more than its alpha.
        for (usize i = 0; i < count; i++)
            ASSERT(rgba[i * 4] <= rgba[i * 4 + 3] && rgba[i * 4 + 1] <= rgba[i * 4 + 3] &&
                   rgba[i * 4 + 2] <= rgba[i * 4 + 3]);
    }
    for (usize i = 0; i < board->layers.len && i < 4; i++)
        pcb_render_layer(board->layers.items[i], &view, cover);
    free(rgba);
    free(cover);
}

static void read_one(PcbFormat format, Str text, Bytes *b) {
    Arena *arena = arena_new(0);
    PcbBoard *board = pcb_board_new();
    Str error = {0};
    bool ok = pcb_read(board, format, text, S("fuzz-F_Cu.gbr"), arena, &error);
    ASSERT(ok || error.len > 0);
    check_board(board, b);
    pcb_board_free(board);
    arena_free(arena);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 2) return 0;
    Bytes b = {data, size, 1};
    Arena *arena = arena_new(0);
    Str raw = {(const char *)data + 1, size - 1};
    pcb_sniff(raw, raw);
    PcbLayerKind kind;
    PcbSide side;
    pcb_guess_layer(raw, &kind, &side);
    f64 number;
    if (pcb_number(raw, &number)) ASSERT(isfinite(number));
    switch (data[0] % 7) {
    case 0:
        read_one(PCB_FORMAT_GERBER, raw, &b);
        break;
    case 1:
        read_one(PCB_FORMAT_EXCELLON, raw, &b);
        break;
    case 2:
        read_one(PCB_FORMAT_KICAD, raw, &b);
        break;
    case 3:
        read_one(PCB_FORMAT_GERBER, assemble(arena, &b, k_gerber_words, ARRAY_LEN(k_gerber_words)),
                 &b);
        break;
    case 4:
        read_one(PCB_FORMAT_EXCELLON, assemble(arena, &b, k_drill_words, ARRAY_LEN(k_drill_words)),
                 &b);
        break;
    case 5:
        read_one(PCB_FORMAT_KICAD, assemble(arena, &b, k_kicad_words, ARRAY_LEN(k_kicad_words)),
                 &b);
        break;
    default: {
        // Several files into one board, as a folder of Gerber files is read.
        PcbBoard *board = pcb_board_new();
        Str error = {0};
        Bytes half = {data, size / 2, 1};
        gerber_read(board, assemble(arena, &half, k_gerber_words, ARRAY_LEN(k_gerber_words)),
                    S("a-Edge_Cuts.gbr"), arena, &error);
        gerber_read(board, assemble(arena, &b, k_gerber_words, ARRAY_LEN(k_gerber_words)),
                    S("a-F_Mask.gbr"), arena, &error);
        excellon_read(board, assemble(arena, &b, k_drill_words, ARRAY_LEN(k_drill_words)),
                      S("a.drl"), arena, &error);
        check_board(board, &b);
        pcb_board_free(board);
        break;
    }
    }
    arena_free(arena);
    return 0;
}
