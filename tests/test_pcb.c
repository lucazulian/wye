// Printed circuit boards: the Gerber, Excellon and KiCad readers, the outline joined into a
// substrate, and the renderer, checked on what each puts where.
#include "test.h"

#include "base/arena.h"
#include "base/str.h"
#include "pcb/pcb.h"
#include "platform/os.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define NEAR(a, b) (fabs((f64)(a) - (f64)(b)) < 1e-6)
#define ABOUT(a, b, by) (fabs((f64)(a) - (f64)(b)) <= (by))

typedef struct Read {
    Arena *arena;
    PcbBoard *board;
    PcbLayer *layer; // the first
    bool ok;
    Str error;
} Read;

static Read read_as(PcbFormat format, const char *name, const char *text) {
    Read r = {.arena = arena_new(0), .board = pcb_board_new()};
    r.ok = pcb_read(r.board, format, str_from_cstr(text), str_from_cstr(name), r.arena, &r.error);
    pcb_finish(r.board);
    r.layer = r.board->layers.len ? r.board->layers.items[0] : NULL;
    return r;
}

static Read gerber(const char *text) {
    return read_as(PCB_FORMAT_GERBER, "layer.gbr", text);
}

static Read drill(const char *text) {
    return read_as(PCB_FORMAT_EXCELLON, "holes.drl", text);
}

static Read kicad(const char *text) {
    return read_as(PCB_FORMAT_KICAD, "board.kicad_pcb", text);
}

static void done(Read *r) {
    pcb_board_free(r->board);
    arena_free(r->arena);
}

static const PcbPrim *prim(const Read *r, usize i) {
    static const PcbPrim none = {.kind = 255};
    return r->layer && i < r->layer->prims.len ? &r->layer->prims.items[i] : &none;
}

static PcbPoint poly_point(const Read *r, usize i, u32 j) {
    return r->layer->points.items[prim(r, i)->first + j];
}

static f64 poly_area(const PcbLayer *layer, const PcbPrim *p) {
    f64 area = 0;
    for (u32 i = 0; i < p->count; i++) {
        PcbPoint a = layer->points.items[p->first + i];
        PcbPoint b = layer->points.items[p->first + (i + 1) % p->count];
        area += a.x * b.y - b.x * a.y;
    }
    return fabs(area) / 2;
}

#define HEAD "%FSLAX24Y24*%%MOMM*%"

// --- numbers and names -----------------------------------------------------------------------

TEST(pcb_number_reads_signs_fractions_and_exponents) {
    f64 v = 0;
    CHECK(pcb_number(S("12"), &v) && NEAR(v, 12));
    CHECK(pcb_number(S("-0.25"), &v) && NEAR(v, -0.25));
    CHECK(pcb_number(S("+.5"), &v) && NEAR(v, 0.5));
    CHECK(pcb_number(S("3."), &v) && NEAR(v, 3));
    CHECK(pcb_number(S("1.5e2"), &v) && NEAR(v, 150));
    CHECK(pcb_number(S("25E-1"), &v) && NEAR(v, 2.5));
    CHECK(pcb_number(S("1e+1"), &v) && NEAR(v, 10));
}

TEST(pcb_number_refuses_what_is_not_one_number) {
    f64 v = 7;
    CHECK(!pcb_number(S(""), &v));
    CHECK(!pcb_number(S("-"), &v));
    CHECK(!pcb_number(S("."), &v));
    CHECK(!pcb_number(S("1.2.3"), &v));
    CHECK(!pcb_number(S("12a"), &v));
    CHECK(!pcb_number(S("1e"), &v));
    CHECK(!pcb_number(S("1e999999"), &v));
    CHECK(!pcb_number(S(" 1"), &v));
    CHECK(NEAR(v, 7));
}

TEST(pcb_guess_layer_knows_kicad_and_protel_names) {
    PcbLayerKind kind;
    PcbSide side;
    CHECK(pcb_guess_layer(S("amp-F_Cu.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_COPPER);
    CHECK_EQ(side, PCB_TOP);
    CHECK(pcb_guess_layer(S("amp-B.Cu.gbr"), &kind, &side));
    CHECK_EQ(side, PCB_BOTTOM);
    CHECK(pcb_guess_layer(S("amp-In1_Cu.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_COPPER);
    CHECK_EQ(side, PCB_INNER);
    CHECK(pcb_guess_layer(S("amp-B_Mask.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_MASK);
    CHECK_EQ(side, PCB_BOTTOM);
    CHECK(pcb_guess_layer(S("amp-F_Silkscreen.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_SILK);
    CHECK(pcb_guess_layer(S("amp-F_Paste.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_PASTE);
    CHECK(pcb_guess_layer(S("amp-Edge_Cuts.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_OUTLINE);
    CHECK_EQ(side, PCB_BOTH);
    CHECK(pcb_guess_layer(S("AMP.GTL"), &kind, &side));
    CHECK_EQ(kind, PCB_COPPER);
    CHECK_EQ(side, PCB_TOP);
    CHECK(pcb_guess_layer(S("amp.gbs"), &kind, &side));
    CHECK_EQ(kind, PCB_MASK);
    CHECK_EQ(side, PCB_BOTTOM);
    CHECK(pcb_guess_layer(S("amp.gto"), &kind, &side));
    CHECK_EQ(kind, PCB_SILK);
    CHECK(pcb_guess_layer(S("amp.gko"), &kind, &side));
    CHECK_EQ(kind, PCB_OUTLINE);
    CHECK(pcb_guess_layer(S("amp.drl"), &kind, &side));
    CHECK_EQ(kind, PCB_DRILL);
    CHECK(!pcb_guess_layer(S("notes.gbr"), &kind, &side));
    CHECK_EQ(kind, PCB_OTHER);
    CHECK_EQ(side, PCB_BOTH);
}

TEST(pcb_sniff_goes_by_the_text_before_the_name) {
    CHECK_EQ(pcb_sniff(S("a.kicad_pcb"), S("")), PCB_FORMAT_KICAD);
    CHECK_EQ(pcb_sniff(S("a.txt"), S("  (kicad_pcb (version 1))")), PCB_FORMAT_KICAD);
    CHECK_EQ(pcb_sniff(S("a.txt"), S("G04 x*\n%FSLAX24Y24*%")), PCB_FORMAT_GERBER);
    CHECK_EQ(pcb_sniff(S("a.gbr"), S("M48\nMETRIC\n%\n")), PCB_FORMAT_EXCELLON);
    CHECK_EQ(pcb_sniff(S("a.drl"), S("")), PCB_FORMAT_EXCELLON);
    CHECK_EQ(pcb_sniff(S("a.GTL"), S("")), PCB_FORMAT_GERBER);
    CHECK_EQ(pcb_sniff(S("a.c"), S("int main(void) {}")), PCB_FORMAT_NONE);
    CHECK(pcb_is_board_file(S("x/y/board.gbr")));
    CHECK(pcb_is_board_file(S("board.KICAD_PCB")));
    CHECK(!pcb_is_board_file(S("board.gbr/readme")));
    CHECK(!pcb_is_board_file(S("gbr")));
}

TEST(pcb_board_stem_is_what_the_files_of_a_board_share) {
    CHECK_STR(pcb_board_stem(S("amp-F_Cu.gbr")), S("amp"));
    CHECK_STR(pcb_board_stem(S("out/gerbers/amp-PTH.drl")), S("amp"));
    CHECK_STR(pcb_board_stem(S("amp.GTL")), S("amp"));
    CHECK_STR(pcb_board_stem(S("my-amp-Edge_Cuts.gbr")), S("my-amp"));
    CHECK_STR(pcb_board_stem(S("amp.v2.drl")), S("amp"));
    CHECK_STR(pcb_board_stem(S("amp")), S("amp"));
    CHECK_STR(pcb_board_stem(S("-amp.gbr")), S("-amp"));
    CHECK_STR(pcb_board_stem(S(".hidden")), S(".hidden"));
    CHECK_STR(pcb_board_stem(S("a-b/c.gbr")), S("c"));
    CHECK_STR(pcb_board_stem(S("")), S(""));
}

// --- Gerber ----------------------------------------------------------------------------------

TEST(pcb_gerber_places_digits_by_the_declared_format) {
    Read r = gerber("%FSLAX24Y24*%%MOMM*%%ADD10C,0.5*%D10*X12345Y-5000D03*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->kind, PCB_CIRCLE);
    CHECK(NEAR(prim(&r, 0)->a.x, 1.2345));
    CHECK(NEAR(prim(&r, 0)->a.y, -0.5));
    CHECK(NEAR(prim(&r, 0)->r, 0.25));
    done(&r);
    r = gerber("%FSLAX46Y46*%%MOMM*%%ADD10C,0.5*%D10*X12345678Y1000000D03*");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.345678) && NEAR(prim(&r, 0)->a.y, 1));
    done(&r);
}

TEST(pcb_gerber_reads_inches_as_millimetres) {
    Read r = gerber("%FSLAX24Y24*%%MOIN*%%ADD10C,0.1*%D10*X10000Y20000D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 0)->a.x, 25.4) && NEAR(prim(&r, 0)->a.y, 50.8));
    CHECK(NEAR(prim(&r, 0)->r, 1.27));
    done(&r);
}

TEST(pcb_gerber_pads_digits_when_trailing_zeros_are_left_out) {
    // 2.4 digits: "015" is 01.5000 with the zeros at the end left out.
    Read r = gerber("%FSTAX24Y24*%%MOMM*%%ADD10C,0.5*%D10*X015Y12D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 0)->a.x, 1.5) && NEAR(prim(&r, 0)->a.y, 12));
    done(&r);
}

TEST(pcb_gerber_keeps_a_coordinate_that_a_command_leaves_out) {
    Read r = gerber(HEAD "%ADD10C,0.5*%D10*X10000Y20000D03*X30000D03*Y50000D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 1)->a.x, 3) && NEAR(prim(&r, 1)->a.y, 2));
    CHECK(NEAR(prim(&r, 2)->a.x, 3) && NEAR(prim(&r, 2)->a.y, 5));
    done(&r);
}

TEST(pcb_gerber_adds_incremental_coordinates) {
    Read r = gerber("%FSLIX24Y24*%%MOMM*%%ADD10C,0.5*%D10*X10000Y10000D03*X5000Y-2500D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 1)->a.x, 1.5) && NEAR(prim(&r, 1)->a.y, 0.75));
    done(&r);
}

TEST(pcb_gerber_flashes_each_standard_aperture_as_its_shape) {
    Read r = gerber(HEAD "%ADD10R,2X1*%%ADD11O,3X1*%%ADD12O,1X3*%%ADD13P,2X6X30*%"
                         "D10*X0Y0D03*D11*X100000Y0D03*D12*X200000Y0D03*D13*X300000Y0D03*");
    CHECK(r.ok);
    // A rectangle is a polygon of its four corners.
    CHECK_EQ(prim(&r, 0)->kind, PCB_POLYGON);
    CHECK_EQ(prim(&r, 0)->count, 4);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 2));
    CHECK(NEAR(poly_point(&r, 0, 0).x, -1) && NEAR(poly_point(&r, 0, 0).y, -0.5));
    // An obround is a stroke along its longer side, as wide as the shorter.
    CHECK_EQ(prim(&r, 1)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 1)->a.x, 9) && NEAR(prim(&r, 1)->b.x, 11) && NEAR(prim(&r, 1)->r, 0.5));
    CHECK(NEAR(prim(&r, 1)->a.y, 0) && NEAR(prim(&r, 1)->b.y, 0));
    CHECK(NEAR(prim(&r, 2)->a.y, -1) && NEAR(prim(&r, 2)->b.y, 1) && NEAR(prim(&r, 2)->a.x, 20));
    // A regular polygon: six corners on a circle of the diameter, the first turned by 30.
    CHECK_EQ(prim(&r, 3)->count, 6);
    CHECK(NEAR(poly_point(&r, 3, 0).x, 30 + cos(M_PI / 6)));
    CHECK(NEAR(poly_point(&r, 3, 0).y, sin(M_PI / 6)));
    done(&r);
}

TEST(pcb_gerber_draws_strokes_as_wide_as_the_aperture) {
    Read r = gerber(HEAD "%ADD10C,0.4*%D10*X10000Y10000D02*X50000Y10000D01*X50000Y30000D01*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK_EQ(prim(&r, 0)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 0)->a.x, 1) && NEAR(prim(&r, 0)->b.x, 5) && NEAR(prim(&r, 0)->r, 0.2));
    CHECK(NEAR(prim(&r, 1)->a.y, 1) && NEAR(prim(&r, 1)->b.y, 3));
    done(&r);
}

TEST(pcb_gerber_repeats_the_last_operation_for_bare_coordinates) {
    Read r = gerber(HEAD "%ADD10C,0.4*%D10*X0Y0D02*X10000Y0D01*X10000Y10000*X0Y10000*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK(NEAR(prim(&r, 2)->b.x, 0) && NEAR(prim(&r, 2)->b.y, 1));
    done(&r);
}

TEST(pcb_gerber_sweeps_a_rectangle_aperture_into_its_hull) {
    // A 2 x 1 rectangle drawn 4 to the right covers 6 x 1.
    Read r = gerber(HEAD "%ADD10R,2X1*%D10*X0Y0D02*X40000Y0D01*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->kind, PCB_POLYGON);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 6));
    done(&r);
    // Drawn along a diagonal the hull has six corners.
    r = gerber(HEAD "%ADD10R,2X2*%D10*X0Y0D02*X30000Y30000D01*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->count, 6);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 4 + 2 * 3 * 2));
    done(&r);
}

TEST(pcb_gerber_turns_arcs_the_way_g02_and_g03_say) {
    // A quarter turn from (1, 0) to (0, 1) around the origin: counter-clockwise it stays in
    // the first quadrant, clockwise it goes the long way round.
    Read r = gerber(HEAD "%ADD10C,0.1*%D10*G75*X10000Y0D02*G03X0Y10000I-10000J0D01*");
    CHECK(r.ok);
    CHECK(r.layer->prims.len > 4);
    for (usize i = 0; i < r.layer->prims.len; i++) {
        const PcbPrim *p = prim(&r, i);
        CHECK(ABOUT(hypot(p->b.x, p->b.y), 1, 1e-9));
        CHECK(p->b.x > -1e-9 && p->b.y > -1e-9);
    }
    CHECK(NEAR(prim(&r, 0)->a.x, 1) && NEAR(prim(&r, 0)->a.y, 0));
    const PcbPrim *last = prim(&r, r.layer->prims.len - 1);
    CHECK(NEAR(last->b.x, 0) && NEAR(last->b.y, 1));
    usize short_way = r.layer->prims.len;
    done(&r);
    r = gerber(HEAD "%ADD10C,0.1*%D10*G75*X10000Y0D02*G02X0Y10000I-10000J0D01*");
    CHECK(r.ok);
    CHECK(r.layer->prims.len > 2 * short_way);
    bool below = false;
    for (usize i = 0; i < r.layer->prims.len; i++) below |= prim(&r, i)->b.y < -0.9;
    CHECK(below);
    done(&r);
}

TEST(pcb_gerber_draws_a_full_circle_when_an_arc_ends_where_it_starts) {
    Read r = gerber(HEAD "%ADD10C,0.1*%D10*G75*X20000Y0D02*G03X20000Y0I-20000J0D01*");
    CHECK(r.ok);
    f64 length = 0;
    for (usize i = 0; i < r.layer->prims.len; i++)
        length += hypot(prim(&r, i)->b.x - prim(&r, i)->a.x, prim(&r, i)->b.y - prim(&r, i)->a.y);
    CHECK(ABOUT(length, 2 * M_PI * 2, 0.01));
    done(&r);
}

TEST(pcb_gerber_finds_the_centre_of_a_single_quadrant_arc) {
    // G74: the offsets have no sign. From (0, 1) clockwise to (1, 0) the centre is the origin.
    Read r = gerber(HEAD "%ADD10C,0.1*%D10*G74*X0Y10000D02*G02X10000Y0I0J10000D01*");
    CHECK(r.ok);
    CHECK(r.layer->prims.len > 4);
    for (usize i = 0; i < r.layer->prims.len; i++)
        CHECK(ABOUT(hypot(prim(&r, i)->b.x, prim(&r, i)->b.y), 1, 1e-9));
    done(&r);
}

TEST(pcb_gerber_fills_a_region_between_g36_and_g37) {
    Read r = gerber(HEAD "G36*X0Y0D02*X40000Y0D01*X40000Y30000D01*X0Y30000D01*X0Y0D01*G37*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 1);
    CHECK_EQ(prim(&r, 0)->kind, PCB_POLYGON);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 12));
    CHECK(!prim(&r, 0)->clear);
    done(&r);
}

TEST(pcb_gerber_starts_a_new_contour_at_each_move_in_a_region) {
    Read r = gerber(HEAD "G36*X0Y0D02*X10000Y0D01*X10000Y10000D01*X0Y0D01*"
                         "X50000Y0D02*X70000Y0D01*X70000Y20000D01*X50000Y0D01*G37*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 0.5));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 2));
    done(&r);
}

TEST(pcb_gerber_rounds_a_region_with_arcs) {
    // A half disc of radius 1: a straight side and a half turn back.
    Read r = gerber(HEAD "G75*G36*X-10000Y0D02*G01X10000Y0D01*G03X-10000Y0I-10000J0D01*G37*");
    CHECK(r.ok);
    CHECK(ABOUT(poly_area(r.layer, prim(&r, 0)), M_PI / 2, 0.01));
    done(&r);
}

TEST(pcb_gerber_marks_what_is_made_with_clear_polarity) {
    Read r = gerber(HEAD "%ADD10C,1*%D10*X0Y0D03*%LPC*%X0Y0D03*%LPD*%X10000Y0D03*");
    CHECK(r.ok);
    CHECK(!prim(&r, 0)->clear);
    CHECK(prim(&r, 1)->clear);
    CHECK(!prim(&r, 2)->clear);
    done(&r);
}

TEST(pcb_gerber_keeps_an_aperture_hole_inside_its_group) {
    Read r = gerber(HEAD "%ADD10C,2X0.8*%D10*X10000Y10000D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK_EQ(prim(&r, 0)->kind, PCB_GROUP);
    CHECK_EQ(prim(&r, 0)->count, 2);
    CHECK(!prim(&r, 0)->clear);
    CHECK(!prim(&r, 1)->clear && NEAR(prim(&r, 1)->r, 1));
    CHECK(prim(&r, 2)->clear && NEAR(prim(&r, 2)->r, 0.4));
    CHECK(NEAR(prim(&r, 2)->a.x, 1) && NEAR(prim(&r, 2)->a.y, 1));
    done(&r);
}

TEST(pcb_gerber_works_out_a_macro_with_variables_and_arithmetic) {
    // A circle of diameter $1 at ($2, 0), and a centred rectangle $1 wide and half as high,
    // the height through a variable of the macro's own.
    Read r = gerber(HEAD "%AMDONUT*1,1,$1,$2,0*$3=$1/2*21,1,$1,$3,0-$2,(1+1)x0.5,0*%"
                         "%ADD10DONUT,2X5*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK_EQ(prim(&r, 0)->kind, PCB_CIRCLE);
    CHECK(NEAR(prim(&r, 0)->r, 1) && NEAR(prim(&r, 0)->a.x, 5));
    CHECK_EQ(prim(&r, 1)->kind, PCB_POLYGON);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 2));
    CHECK(NEAR(poly_point(&r, 1, 0).x, -6) && NEAR(poly_point(&r, 1, 0).y, 0.5));
    done(&r);
}

TEST(pcb_gerber_turns_a_macro_primitive_by_its_rotation) {
    // A 4 x 1 rectangle centred at the origin, turned a quarter: 1 wide and 4 high.
    Read r = gerber(HEAD "%AMBAR*21,1,4,1,0,0,90*%%ADD10BAR*%D10*X0Y0D03*");
    CHECK(r.ok);
    PcbRect box;
    CHECK(pcb_layer_bounds(r.layer, &box));
    CHECK(NEAR(box.x1 - box.x0, 1) && NEAR(box.y1 - box.y0, 4));
    done(&r);
}

TEST(pcb_gerber_draws_macro_lines_outlines_and_polygons) {
    Read r = gerber(HEAD "%AMMIX*20,1,0.5,0,0,4,0,0*4,1,3,0,0,2,0,2,2,0,0,0*5,1,4,0,0,2,0*%"
                         "%ADD10MIX*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 2)); // a line 4 long and 0.5 wide
    CHECK_EQ(prim(&r, 1)->count, 3);                 // the outline's last point is its first
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 2));
    CHECK_EQ(prim(&r, 2)->count, 4); // a square on a circle of diameter 2
    CHECK(NEAR(poly_area(r.layer, prim(&r, 2)), 2));
    done(&r);
}

TEST(pcb_gerber_removes_with_a_macro_exposure_of_zero_inside_a_group) {
    Read r = gerber(HEAD "%AMRING*1,1,2,0,0*1,0,1,0,0*%%ADD10RING*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->kind, PCB_GROUP);
    CHECK(!prim(&r, 1)->clear && prim(&r, 2)->clear);
    done(&r);
}

TEST(pcb_gerber_makes_a_thermal_of_four_pieces) {
    Read r = gerber(HEAD "%AMTH*7,0,0,2,1,0.2,0*%%ADD10TH*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 4);
    f64 area = 0;
    for (usize i = 0; i < 4; i++) {
        CHECK_EQ(prim(&r, i)->kind, PCB_POLYGON);
        area += poly_area(r.layer, prim(&r, i));
    }
    // A ring between radii 0.5 and 1, less the cross of two gaps 0.2 wide.
    f64 ring = M_PI * (1 - 0.25);
    CHECK(area < ring - 0.3 && area > ring - 0.5);
    // Nothing on the axes, where the gaps are.
    for (usize i = 0; i < 4; i++)
        for (u32 j = 0; j < prim(&r, i)->count; j++)
            CHECK(fabs(poly_point(&r, i, j).x) > 0.099 && fabs(poly_point(&r, i, j).y) > 0.099);
    done(&r);
}

TEST(pcb_gerber_mirrors_turns_and_scales_what_it_flashes) {
    Read r = gerber(HEAD "%ADD10R,2X1*%D10*%LR90*%X0Y0D03*%LR0*%%LS2*%X100000Y0D03*");
    CHECK(r.ok);
    PcbRect box;
    PcbLayer one = {0};
    PcbBoard *scratch = pcb_board_new();
    PcbPlace same = {0};
    CHECK(pcb_stamp(scratch, &one, r.layer, 0, 1, &same, false, false));
    CHECK(pcb_layer_bounds(&one, &box));
    CHECK(NEAR(box.x1 - box.x0, 1) && NEAR(box.y1 - box.y0, 2));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 8));
    pcb_layer_free(&one);
    pcb_board_free(scratch);
    done(&r);
    r = gerber(HEAD "%AMT*4,1,3,0,0,2,0,0,1,0,0,0*%%ADD10T*%D10*%LMX*%X0Y0D03*%LMY*%X0Y0D03*");
    CHECK(r.ok);
    CHECK(NEAR(poly_point(&r, 0, 1).x, -2) && NEAR(poly_point(&r, 0, 2).y, 1));
    CHECK(NEAR(poly_point(&r, 1, 1).x, 2) && NEAR(poly_point(&r, 1, 2).y, -1));
    done(&r);
}

TEST(pcb_gerber_copies_a_step_and_repeat) {
    Read r = gerber(HEAD "%ADD10C,1*%D10*%SRX3Y2I5J4*%X0Y0D03*X10000Y0D03*%SR*%X0Y200000D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 2 * 6 + 1);
    PcbRect box;
    CHECK(pcb_layer_bounds(r.layer, &box));
    CHECK(NEAR(box.x1, 2 * 5 + 1 + 0.5) && NEAR(box.x0, -0.5));
    bool found = false;
    for (usize i = 0; i < r.layer->prims.len; i++)
        found |= NEAR(prim(&r, i)->a.x, 11) && NEAR(prim(&r, i)->a.y, 4);
    CHECK(found);
    done(&r);
}

TEST(pcb_gerber_flashes_a_block_aperture_as_what_was_drawn_in_it) {
    Read r = gerber(HEAD "%ADD10C,1*%%ABD20*%D10*X0Y0D03*X20000Y0D03*%AB*%"
                         "D20*X100000Y50000D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK(NEAR(prim(&r, 0)->a.x, 10) && NEAR(prim(&r, 0)->a.y, 5));
    CHECK(NEAR(prim(&r, 1)->a.x, 12));
    done(&r);
}

TEST(pcb_gerber_names_the_layer_from_its_file_function) {
    static const struct {
        const char *attribute;
        PcbLayerKind kind;
        PcbSide side;
    } cases[] = {
        {"Copper,L1,Top", PCB_COPPER, PCB_TOP},      {"Copper,L2,Inr", PCB_COPPER, PCB_INNER},
        {"Copper,L4,Bot", PCB_COPPER, PCB_BOTTOM},   {"Soldermask,Bot", PCB_MASK, PCB_BOTTOM},
        {"Legend,Top", PCB_SILK, PCB_TOP},           {"Paste,Top", PCB_PASTE, PCB_TOP},
        {"Profile,NP", PCB_OUTLINE, PCB_BOTH},       {"Plated,1,2,PTH", PCB_DRILL, PCB_BOTH},
        {"NonPlated,1,2,NPTH", PCB_DRILL, PCB_BOTH}, {"AssemblyDrawing,Top", PCB_OTHER, PCB_TOP},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        char text[200];
        snprintf(text, sizeof text, "%%TF.FileFunction,%s*%%%s%%ADD10C,1*%%D10*X0Y0D03*",
                 cases[i].attribute, HEAD);
        Read r = gerber(text);
        CHECK(r.ok);
        CHECK_EQ(r.layer->kind, cases[i].kind);
        CHECK_EQ(r.layer->side, cases[i].side);
        done(&r);
    }
}

TEST(pcb_gerber_reads_commands_that_old_files_still_carry) {
    // Units by G70, an aperture chosen with G54, several commands between one pair of %,
    // sequence numbers, a comment, and the end.
    Read r = gerber("%FSLAX23Y23*MOMM*%G04 hello world*G70*%ADD10C,0.1*%N10G54D10*"
                    "N20X1000Y2000D03*M02*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 1);
    CHECK(NEAR(prim(&r, 0)->a.x, 25.4) && NEAR(prim(&r, 0)->a.y, 50.8));
    done(&r);
}

TEST(pcb_gerber_refuses_what_it_cannot_draw) {
    static const struct {
        const char *text, *error;
    } cases[] = {
        {"", "the file is empty"},
        {HEAD "D10*X0Y0D03*", "an aperture is used that is not defined"},
        {HEAD "X0Y0D03*", "a flash before any aperture is chosen"},
        {HEAD "X0Y0D02*X10000Y0D01*", "a draw before any aperture is chosen"},
        {HEAD "%ADD10C,0.1", "a command between % signs is not closed"},
        {HEAD "%ADD10C,0.1*%D10*X0Y0D03", "a command is not ended by *"},
        {HEAD "%ADD5C,0.1*%", "an aperture has a number under 10"},
        {HEAD "%ADD10C,abc*%", "an aperture's parameter is not a number"},
        {HEAD "%ADD10NOPE,1*%", "an aperture uses a macro that is not defined"},
        {HEAD "%ADD10P,1X2*%", "an aperture cannot be drawn as it is defined"},
        {HEAD "%AMBAD*99,1,2*%%ADD10BAD*%", "an aperture cannot be drawn as it is defined"},
        {HEAD "%AMDIV*1,1,1/0,0,0*%%ADD10DIV*%", "an aperture cannot be drawn as it is defined"},
        {"%FSLAX*%", "the coordinate format cannot be read"},
        {HEAD "%ADD10C,1*%D10*X1Y2*", "a coordinate without an operation"},
        {HEAD "%ADD10C,1*%D10*X0Y0D04*", "a D code is not an operation"},
        {HEAD "%ADD10C,1*%D10*X--1Y0D03*", "a coordinate cannot be read"},
        {HEAD "%ADD10C,1*%D10*X9999999999999Y0D03*", "a coordinate is out of range"},
        {HEAD "%ADD10C,1*%D10*Q5*", "a command is not Gerber"},
        {HEAD "%ADD10C,1*%D10*G36*X0Y0D03*", "a flash inside a region"},
        {HEAD "%SRX1000Y1000I1J1*%", "a step and repeat has too many copies"},
        {HEAD "%SRXaY1*%", "a step and repeat cannot be read"},
        {HEAD "%LRx*%", "a rotation is not a number"},
        {HEAD "%LS0*%", "a scale is not a number"},
        {HEAD "%ABD3*%", "an aperture has a number under 10"},
        {HEAD "%ABD10*%%ADD11C,1*%D10*X0Y0D03*", "a block aperture flashes itself"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Read r = gerber(cases[i].text);
        CHECK(!r.ok);
        CHECK_STR(r.error, str_from_cstr(cases[i].error));
        done(&r);
    }
}

TEST(pcb_gerber_stops_a_step_and_repeat_that_would_fill_the_memory) {
    // 10000 copies of 1000 flashes each: more than a board may hold.
    Arena *arena = arena_new(0);
    Str text = S(HEAD "%ADD10C,1*%D10*%SRX100Y100I1J1*%");
    for (int i = 0; i < 1000; i++) text = str_concat(arena, text, S("X0Y0D03*"));
    text = str_concat(arena, text, S("%SR*%"));
    PcbBoard *board = pcb_board_new();
    Str error = {0};
    CHECK(!gerber_read(board, text, S("a.gbr"), arena, &error));
    CHECK_STR(error, S("the board is too large"));
    CHECK(board->items <= PCB_MAX_ITEMS);
    pcb_board_free(board);
    arena_free(arena);
}

// --- Excellon --------------------------------------------------------------------------------

TEST(pcb_excellon_drills_holes_of_the_chosen_tool) {
    Read r = drill("M48\nMETRIC\nT1C0.8\nT2C1.2\n%\nT1\nX1.5Y2.5\nX3.0Y2.5\nT2\nX-4.0Y0\nM30\n");
    CHECK(r.ok);
    CHECK_EQ(r.layer->kind, PCB_DRILL);
    CHECK_EQ(r.layer->side, PCB_BOTH);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK(NEAR(prim(&r, 0)->a.x, 1.5) && NEAR(prim(&r, 0)->a.y, 2.5) && NEAR(prim(&r, 0)->r, 0.4));
    CHECK(NEAR(prim(&r, 1)->a.x, 3));
    CHECK(NEAR(prim(&r, 2)->a.x, -4) && NEAR(prim(&r, 2)->r, 0.6));
    done(&r);
}

TEST(pcb_excellon_reads_inches_and_keeps_a_coordinate_left_out) {
    Read r = drill("M48\nINCH\nT01C0.0400\n%\nT01\nX1.0Y2.0\nY3.0\nM30\n");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 0)->r, 0.508));
    CHECK(NEAR(prim(&r, 1)->a.x, 25.4) && NEAR(prim(&r, 1)->a.y, 76.2));
    done(&r);
}

TEST(pcb_excellon_places_digits_without_a_decimal_point) {
    // Trailing zeros kept, 2.4 digits in inches: 12500 is 1.2500 in.
    Read r = drill("M48\nINCH,TZ\nT1C0.04\n%\nT1\nX12500Y5000\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 1.25 * 25.4) && NEAR(prim(&r, 0)->a.y, 0.5 * 25.4));
    done(&r);
    // Leading zeros kept: the digits start at the tens, "0125" is 01.25 in.
    r = drill("M48\nINCH,LZ\nT1C0.04\n%\nT1\nX0125Y005\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 1.25 * 25.4) && NEAR(prim(&r, 0)->a.y, 0.5 * 25.4));
    done(&r);
    // Millimetres are 3.3 digits unless the header gives a pattern.
    r = drill("M48\nMETRIC,TZ\nT1C0.8\n%\nT1\nX12500Y500\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5) && NEAR(prim(&r, 0)->a.y, 0.5));
    done(&r);
    r = drill("M48\nMETRIC,TZ,0000.00\nT1C0.8\n%\nT1\nX12500Y500\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 125) && NEAR(prim(&r, 0)->a.y, 5));
    done(&r);
    r = drill(";FILE_FORMAT=4:4\nM48\nMETRIC,LZ\nT1C0.8\n%\nT1\nX00125Y0005\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5) && NEAR(prim(&r, 0)->a.y, 5));
    done(&r);
}

TEST(pcb_excellon_cuts_slots) {
    Read r = drill("M48\nMETRIC\nT1C1.0\n%\nT1\nX1.0Y1.0G85X4.0Y1.0\n"
                   "G00X10.0Y10.0\nM15\nG01X12.0Y10.0\nG01X12.0Y13.0\nM16\nG00X20.0Y20.0\nG05\n"
                   "X30.0Y30.0\n");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 4);
    CHECK_EQ(prim(&r, 0)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 0)->a.x, 1) && NEAR(prim(&r, 0)->b.x, 4) && NEAR(prim(&r, 0)->r, 0.5));
    // The routed slot: two cuts with the tool down, nothing for the moves with it up.
    CHECK(NEAR(prim(&r, 1)->a.x, 10) && NEAR(prim(&r, 1)->b.x, 12));
    CHECK(NEAR(prim(&r, 2)->a.y, 10) && NEAR(prim(&r, 2)->b.y, 13));
    CHECK_EQ(prim(&r, 3)->kind, PCB_CIRCLE);
    CHECK(NEAR(prim(&r, 3)->a.x, 30));
    done(&r);
}

TEST(pcb_excellon_repeats_a_hole_by_steps) {
    Read r = drill("M48\nMETRIC\nT1C1.0\n%\nT1\nX1.0Y1.0\nR3X2.0\nR2Y-1.0\n");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 6);
    CHECK(NEAR(prim(&r, 3)->a.x, 7) && NEAR(prim(&r, 3)->a.y, 1));
    CHECK(NEAR(prim(&r, 5)->a.x, 7) && NEAR(prim(&r, 5)->a.y, -1));
    done(&r);
}

TEST(pcb_excellon_adds_incremental_moves_after_g91) {
    Read r = drill("M48\nMETRIC\nT1C1.0\n%\nT1\nX1.0Y1.0\nG91\nX2.0Y0.5\nG90\nX0Y0\n");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 1)->a.x, 3) && NEAR(prim(&r, 1)->a.y, 1.5));
    CHECK(NEAR(prim(&r, 2)->a.x, 0) && NEAR(prim(&r, 2)->a.y, 0));
    done(&r);
}

TEST(pcb_excellon_reads_a_tool_defined_with_feed_and_speed) {
    Read r = drill("M48\nMETRIC\nT03F200S65C0.6\n%\nT03\nX1.0Y1.0\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->r, 0.3));
    done(&r);
}

TEST(pcb_excellon_refuses_what_it_cannot_drill) {
    static const struct {
        const char *text, *error;
    } cases[] = {
        {"", "the file is empty"},
        {"\n\n", "the file is empty"},
        {"M48\nMETRIC\n%\nX1.0Y1.0\n", "a hole before any tool is chosen"},
        {"M48\nMETRIC\nT1Cx\n%\n", "a tool's diameter is not a number"},
        {"M48\nMETRIC\nT5000C1\n%\n", "a tool's number is too large"},
        {"M48\nMETRIC\nT1C1\n%\nT1\nX1..2Y0\n", "a coordinate cannot be read"},
        {"M48\nMETRIC\nT1C1\n%\nT1\nX999999999999Y0\n", "a coordinate is out of range"},
        {"M48\nMETRIC\nT1C1\n%\nT1\nhello\n", "a line is not Excellon"},
        {"M48\nMETRIC\nT1C1\n%\nT1\nX1Y1\nR0X1\n", "a repeat count cannot be read"},
        {"M48\nMETRIC\nT1C1\n%\nT1\nGX1\n", "a G code has no number"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Read r = drill(cases[i].text);
        CHECK(!r.ok);
        CHECK_STR(r.error, str_from_cstr(cases[i].error));
        done(&r);
    }
}

// --- KiCad -----------------------------------------------------------------------------------

static const PcbLayer *named(const Read *r, const char *name) {
    static const PcbLayer none;
    const PcbLayer *layer = pcb_layer_find(r->board, str_from_cstr(name));
    return layer ? layer : &none;
}

#define KICAD(body)                                                                                \
    "(kicad_pcb (version 20221018) (layers (0 \"F.Cu\" signal) (1 \"In1.Cu\" signal) "             \
    "(31 \"B.Cu\" signal))" body ")"

TEST(pcb_kicad_puts_tracks_on_their_layer_with_y_turned_up) {
    Read r = kicad(KICAD("(segment (start 1 2) (end 3 4) (width 0.25) (layer \"B.Cu\"))"));
    CHECK(r.ok);
    const PcbLayer *back = named(&r, "B.Cu");
    CHECK_EQ(back->kind, PCB_COPPER);
    CHECK_EQ(back->side, PCB_BOTTOM);
    CHECK_EQ(back->prims.len, 1);
    const PcbPrim *p = &back->prims.items[0];
    CHECK(NEAR(p->a.x, 1) && NEAR(p->a.y, -2) && NEAR(p->b.x, 3) && NEAR(p->b.y, -4));
    CHECK(NEAR(p->r, 0.125));
    CHECK_EQ(named(&r, "F.Cu")->prims.len, 0);
    CHECK_EQ(named(&r, "In1.Cu")->side, PCB_INNER);
    done(&r);
}

TEST(pcb_kicad_takes_a_through_via_to_every_copper_layer_and_drills_it) {
    Read r = kicad(KICAD("(via (at 5 6) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\"))"));
    CHECK(r.ok);
    static const char *const copper[] = {"F.Cu", "In1.Cu", "B.Cu"};
    for (usize i = 0; i < ARRAY_LEN(copper); i++) {
        const PcbLayer *layer = named(&r, copper[i]);
        CHECK_EQ(layer->prims.len, 1);
        if (layer->prims.len)
            CHECK(NEAR(layer->prims.items[0].a.x, 5) && NEAR(layer->prims.items[0].a.y, -6) &&
                  NEAR(layer->prims.items[0].r, 0.4));
    }
    const PcbLayer *holes = named(&r, "Holes");
    CHECK_EQ(holes->kind, PCB_DRILL);
    CHECK_EQ(holes->prims.len, 1);
    if (holes->prims.len) CHECK(NEAR(holes->prims.items[0].r, 0.2));
    done(&r);
    // A blind via stays on the layers it names.
    r = kicad(KICAD("(via blind (at 5 6) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"In1.Cu\"))"));
    CHECK(r.ok);
    CHECK_EQ(named(&r, "F.Cu")->prims.len, 1);
    CHECK_EQ(named(&r, "In1.Cu")->prims.len, 1);
    CHECK_EQ(named(&r, "B.Cu")->prims.len, 0);
    done(&r);
}

TEST(pcb_kicad_places_a_footprint_s_pads_by_its_position_and_angle) {
    // The footprint is at (10, 10), turned 90 degrees: its pad at (2, 0) lands above it on
    // the screen, at (10, 8), and its 2 x 1 rectangle stands 1 wide and 2 high.
    Read r =
        kicad(KICAD("(footprint \"X\" (layer \"F.Cu\") (at 10 10 90)"
                    " (pad \"1\" smd rect (at 2 0 90) (size 2 1) (layers \"F.Cu\" \"F.Mask\")))"));
    CHECK(r.ok);
    const PcbLayer *front = named(&r, "F.Cu");
    PcbRect box;
    CHECK_EQ(front->prims.len, 1);
    CHECK(pcb_layer_bounds(front, &box));
    CHECK(NEAR(box.x0, 9.5) && NEAR(box.x1, 10.5));
    CHECK(NEAR(box.y0, -9) && NEAR(box.y1, -7));
    // The mask opens over it.
    CHECK_EQ(named(&r, "F.Mask")->kind, PCB_MASK);
    CHECK_EQ(named(&r, "F.Mask")->prims.len, 1);
    done(&r);
}

TEST(pcb_kicad_draws_each_pad_shape) {
    Read r = kicad(KICAD(
        "(footprint \"X\" (layer \"F.Cu\") (at 0 0)"
        " (pad \"1\" smd circle (at 0 0) (size 2 2) (layers \"F.Cu\"))"
        " (pad \"2\" smd oval (at 10 0) (size 3 1) (layers \"F.Cu\"))"
        " (pad \"3\" smd roundrect (at 20 0) (size 2 2) (layers \"F.Cu\") (roundrect_rratio 0.25))"
        " (pad \"4\" smd trapezoid (at 30 0) (size 2 1) (layers \"F.Cu\"))"
        " (pad \"5\" smd custom (at 40 0) (size 1 1) (layers \"F.Cu\") (options (anchor rect))"
        "  (primitives (gr_poly (pts (xy 0 0) (xy 2 0) (xy 2 2)) (width 0) (fill yes)))))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.Cu"));
    CHECK_EQ(r.layer->prims.len, 6);
    CHECK_EQ(prim(&r, 0)->kind, PCB_CIRCLE);
    CHECK(NEAR(prim(&r, 0)->r, 1));
    CHECK_EQ(prim(&r, 1)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 1)->a.x, 9) && NEAR(prim(&r, 1)->b.x, 11) && NEAR(prim(&r, 1)->r, 0.5));
    // A rounded square of side 2 and corner radius 0.5: the square less its four corners.
    CHECK(ABOUT(poly_area(r.layer, prim(&r, 2)), 4 - (4 - M_PI) * 0.25, 0.01));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 3)), 2));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 4)), 1));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 5)), 2));
    CHECK(NEAR(poly_point(&r, 5, 1).x, 42));
    done(&r);
}

TEST(pcb_kicad_drills_round_and_oval_pad_holes) {
    Read r = kicad(KICAD("(footprint \"X\" (layer \"F.Cu\") (at 5 5)"
                         " (pad \"1\" thru_hole circle (at 0 0) (size 2 2) (drill 0.8)"
                         "  (layers \"*.Cu\" \"*.Mask\"))"
                         " (pad \"2\" np_thru_hole oval (at 4 0) (size 3 1.5) (drill oval 2 1)"
                         "  (layers \"F&B.Cu\")))"));
    CHECK(r.ok);
    const PcbLayer *holes = named(&r, "Holes");
    CHECK_EQ(holes->prims.len, 2);
    if (holes->prims.len == 2) {
        const PcbPrim *round = &holes->prims.items[0], *slot = &holes->prims.items[1];
        CHECK_EQ(round->kind, PCB_CIRCLE);
        CHECK(NEAR(round->a.x, 5) && NEAR(round->a.y, -5) && NEAR(round->r, 0.4));
        CHECK_EQ(slot->kind, PCB_STROKE);
        CHECK(NEAR(slot->a.x, 8.5) && NEAR(slot->b.x, 9.5) && NEAR(slot->r, 0.5));
    }
    // "*.Cu" is every copper layer; "F&B.Cu" the outer two; "*.Mask" both masks.
    CHECK_EQ(named(&r, "F.Cu")->prims.len, 2);
    CHECK_EQ(named(&r, "In1.Cu")->prims.len, 1);
    CHECK_EQ(named(&r, "B.Cu")->prims.len, 2);
    CHECK_EQ(named(&r, "F.Mask")->prims.len, 1);
    CHECK_EQ(named(&r, "B.Mask")->prims.len, 1);
    done(&r);
}

TEST(pcb_kicad_fills_the_areas_a_zone_was_saved_with) {
    Read r =
        kicad(KICAD("(zone (layer \"F.Cu\") (polygon (pts (xy 0 0) (xy 9 0) (xy 9 9)))"
                    " (filled_polygon (layer \"F.Cu\") (pts (xy 0 0) (xy 4 0) (xy 4 2) (xy 0 2)))"
                    " (filled_polygon (pts (xy 10 0) (xy 12 0) (xy 12 2))))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.Cu"));
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 8));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 2));
    done(&r);
}

TEST(pcb_kicad_draws_graphics_lines_rectangles_circles_and_polygons) {
    Read r = kicad(KICAD(
        "(gr_line (start 0 0) (end 4 0) (stroke (width 0.2) (type solid)) (layer \"F.SilkS\"))"
        "(gr_rect (start 0 0) (end 4 2) (stroke (width 0.1)) (fill solid) (layer \"F.SilkS\"))"
        "(gr_circle (center 10 0) (end 12 0) (stroke (width 0.2)) (fill solid) (layer \"F.SilkS\"))"
        "(gr_poly (pts (xy 0 0) (xy 2 0) (xy 2 2)) (width 0) (layer \"F.SilkS\"))"
        "(gr_text \"hello\" (at 1 1) (layer \"F.SilkS\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.SilkS"));
    CHECK_EQ(r.layer->kind, PCB_SILK);
    CHECK_EQ(r.layer->side, PCB_TOP);
    CHECK_EQ(prim(&r, 0)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 0)->r, 0.1));
    // The filled rectangle, then its outline of four strokes.
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 8));
    CHECK_EQ(prim(&r, 2)->kind, PCB_STROKE);
    CHECK_EQ(prim(&r, 6)->kind, PCB_CIRCLE);
    CHECK(NEAR(prim(&r, 6)->r, 2.1));
    CHECK(NEAR(poly_area(r.layer, prim(&r, 7)), 2));
    CHECK_EQ(r.layer->prims.len, 8); // the text draws nothing
    done(&r);
}

TEST(pcb_kicad_draws_an_arc_through_its_middle_point) {
    // From (1, 0) through (0, -1) to (-1, 0) in KiCad's coordinates: the upper half of the
    // unit circle on the screen, so y >= 0 once y goes up.
    Read r = kicad(KICAD("(gr_arc (start 1 0) (mid 0 -1) (end -1 0) (stroke (width 0.1))"
                         " (layer \"F.SilkS\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.SilkS"));
    CHECK(r.layer->prims.len > 4);
    f64 length = 0;
    for (usize i = 0; i < r.layer->prims.len; i++) {
        CHECK(ABOUT(hypot(prim(&r, i)->b.x, prim(&r, i)->b.y), 1, 1e-9));
        CHECK(prim(&r, i)->b.y > -1e-9);
        length += hypot(prim(&r, i)->b.x - prim(&r, i)->a.x, prim(&r, i)->b.y - prim(&r, i)->a.y);
    }
    CHECK(ABOUT(length, M_PI, 0.01));
    done(&r);
}

TEST(pcb_kicad_reads_the_arcs_and_modules_of_version_5) {
    // The centre, where the arc begins, and an angle clockwise on the screen: from (1, 0) a
    // quarter turn goes down the screen to (0, 1), which is y = -1 once y goes up.
    Read r =
        kicad(KICAD("(module \"X\" (layer \"F.Cu\") (at 0 0)"
                    " (fp_arc (start 0 0) (end 1 0) (angle 90) (layer \"F.SilkS\") (width 0.1)))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.SilkS"));
    CHECK(r.layer && r.layer->prims.len > 2);
    if (r.layer && r.layer->prims.len) {
        const PcbPrim *last = prim(&r, r.layer->prims.len - 1);
        CHECK(NEAR(prim(&r, 0)->a.x, 1) && NEAR(prim(&r, 0)->a.y, 0));
        CHECK(ABOUT(last->b.x, 0, 1e-9) && ABOUT(last->b.y, -1, 1e-9));
        for (usize i = 0; i < r.layer->prims.len; i++)
            CHECK(prim(&r, i)->b.x > -1e-9 && prim(&r, i)->b.y < 1e-9);
    }
    done(&r);
}

TEST(pcb_kicad_flattens_a_curve) {
    Read r = kicad(KICAD("(gr_curve (pts (xy 0 0) (xy 0 4) (xy 4 4) (xy 4 0)) (stroke (width 0.1))"
                         " (layer \"Edge.Cuts\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("Edge.Cuts"));
    CHECK_EQ(r.layer->kind, PCB_OUTLINE);
    CHECK_EQ(r.layer->prims.len, 24);
    CHECK(NEAR(prim(&r, 0)->a.x, 0) && NEAR(prim(&r, 23)->b.x, 4) && NEAR(prim(&r, 23)->b.y, 0));
    // Half way the curve is at (2, 3), which is y = -3.
    CHECK(NEAR(prim(&r, 11)->b.x, 2) && NEAR(prim(&r, 11)->b.y, -3));
    done(&r);
}

TEST(pcb_kicad_refuses_what_is_not_a_board) {
    static const struct {
        const char *text, *error;
    } cases[] = {
        {"", "not a KiCad board"},
        {"hello", "not a KiCad board"},
        {"(kicad_sch (version 1))", "not a KiCad board"},
        {"(kicad_pcb (segment (start 1 2)", "a list is not closed"},
        {"(kicad_pcb (gr_text \"open) )", "a quoted text is not closed"},
        {KICAD("(segment (start 1 2) (end 9e9 4) (width 0.25) (layer \"F.Cu\"))"),
         "a coordinate is out of range or the board is too large"},
    };
    for (usize i = 0; i < ARRAY_LEN(cases); i++) {
        Read r = kicad(cases[i].text);
        CHECK(!r.ok);
        CHECK_STR(r.error, str_from_cstr(cases[i].error));
        done(&r);
    }
    Arena *arena = arena_new(0);
    Str deep = S("(kicad_pcb ");
    for (int i = 0; i < 100; i++) deep = str_concat(arena, deep, S("(a "));
    Read r = kicad(str_cstr(arena, deep));
    CHECK(!r.ok);
    CHECK_STR(r.error, S("the lists are nested too deep"));
    done(&r);
    arena_free(arena);
}

TEST(pcb_kicad_stops_at_too_many_layers) {
    Arena *arena = arena_new(0);
    Str text = S("(kicad_pcb ");
    for (int i = 0; i < PCB_MAX_LAYERS + 4; i++)
        text = str_concat(arena, text,
                          str_fmt(arena, "(gr_line (start 0 0) (end 1 1) (layer \"User.%d\"))", i));
    text = str_concat(arena, text, S(")"));
    Read r = kicad(str_cstr(arena, text));
    CHECK(!r.ok);
    CHECK_STR(r.error, S("the board has too many layers"));
    CHECK(r.board->layers.len <= PCB_MAX_LAYERS);
    done(&r);
    arena_free(arena);
}

// --- arcs, placement, the substrate ----------------------------------------------------------

TEST(pcb_arc_through_finds_the_centre_and_the_way_round) {
    PcbPoint c;
    f64 sweep;
    CHECK(pcb_arc_through((PcbPoint){1, 0}, (PcbPoint){0, 1}, (PcbPoint){-1, 0}, &c, &sweep));
    CHECK(NEAR(c.x, 0) && NEAR(c.y, 0) && NEAR(sweep, M_PI));
    CHECK(pcb_arc_through((PcbPoint){1, 0}, (PcbPoint){0, -1}, (PcbPoint){-1, 0}, &c, &sweep));
    CHECK(NEAR(sweep, -M_PI));
    // More than half a turn: through the far side.
    CHECK(pcb_arc_through((PcbPoint){6, 5}, (PcbPoint){4, 5}, (PcbPoint){5, 6}, &c, &sweep));
    CHECK(NEAR(c.x, 5) && NEAR(c.y, 5) && NEAR(sweep, -1.5 * M_PI));
    CHECK(!pcb_arc_through((PcbPoint){0, 0}, (PcbPoint){1, 1}, (PcbPoint){2, 2}, &c, &sweep));
    CHECK(!pcb_arc_through((PcbPoint){0, 0}, (PcbPoint){0, 0}, (PcbPoint){2, 2}, &c, &sweep));
}

TEST(pcb_arc_points_end_exactly_and_stay_on_the_circle) {
    PcbPoints points = {0};
    CHECK(pcb_arc_points((PcbPoint){1, 1}, (PcbPoint){3, 1}, M_PI / 2, &points));
    CHECK(points.len >= 8);
    for (usize i = 0; i < points.len; i++)
        CHECK(ABOUT(hypot(points.items[i].x - 1, points.items[i].y - 1), 2, 1e-9));
    CHECK(NEAR(array_last(&points).x, 1) && NEAR(array_last(&points).y, 3));
    // A larger circle takes more steps, a tiny one a single step, and never more than a turn.
    usize quarter = points.len;
    array_clear(&points);
    CHECK(pcb_arc_points((PcbPoint){0, 0}, (PcbPoint){50, 0}, M_PI / 2, &points));
    CHECK(points.len > quarter);
    array_clear(&points);
    CHECK(pcb_arc_points((PcbPoint){0, 0}, (PcbPoint){0.001, 0}, M_PI / 2, &points));
    CHECK_EQ(points.len, 1);
    array_clear(&points);
    CHECK(pcb_arc_points((PcbPoint){0, 0}, (PcbPoint){1, 0}, 50, &points));
    CHECK(NEAR(array_last(&points).x, 1) && ABOUT(array_last(&points).y, 0, 1e-9));
    CHECK(!pcb_arc_points((PcbPoint){0, 0}, (PcbPoint){1, 0}, NAN, &points));
    CHECK(!pcb_arc_points((PcbPoint){INFINITY, 0}, (PcbPoint){1, 0}, 1, &points));
    array_free(&points);
}

TEST(pcb_place_mirrors_then_turns_then_scales_then_moves) {
    PcbPlace place = {.at = {10, 20}, .turn = M_PI / 2, .scale = 2, .mirror_x = true};
    PcbPoint p = pcb_place(&place, (PcbPoint){1, 0});
    // Mirrored to (-1, 0), turned to (0, -1), doubled, moved.
    CHECK(NEAR(p.x, 10) && NEAR(p.y, 18));
    PcbPlace plain = {.at = {1, 1}};
    p = pcb_place(&plain, (PcbPoint){2, 3});
    CHECK(NEAR(p.x, 3) && NEAR(p.y, 4));
    PcbPlace flipped = {.mirror_y = true};
    p = pcb_place(&flipped, (PcbPoint){2, 3});
    CHECK(NEAR(p.x, 2) && NEAR(p.y, -3));
}

TEST(pcb_add_refuses_numbers_out_of_range) {
    PcbBoard *board = pcb_board_new();
    PcbLayer *layer = pcb_layer_add(board, S("L"), PCB_COPPER, PCB_TOP);
    PcbPoint o = {0, 0}, far = {PCB_MAX_COORD * 2, 0}, nan = {NAN, 0};
    CHECK(!pcb_add_circle(board, layer, far, 1, false));
    CHECK(!pcb_add_circle(board, layer, nan, 1, false));
    CHECK(!pcb_add_circle(board, layer, o, -1, false));
    CHECK(!pcb_add_circle(board, layer, o, INFINITY, false));
    CHECK(!pcb_add_stroke(board, layer, o, far, 1, false));
    CHECK(!pcb_add_stroke(board, layer, nan, o, 1, false));
    CHECK(!pcb_add_stroke(board, layer, o, o, -1, false));
    PcbPoint two[2] = {o, {1, 1}}, bad[3] = {o, {1, 1}, nan};
    CHECK(!pcb_add_polygon(board, layer, two, 2, false, false));
    CHECK(!pcb_add_polygon(board, layer, bad, 3, false, false));
    CHECK(!pcb_add_group(board, layer, 0, false));
    CHECK_EQ(layer->prims.len, 0);
    CHECK_EQ(board->items, 0);
    CHECK(pcb_add_circle(board, layer, o, 0, false));
    CHECK(pcb_add_stroke(board, layer, o, o, 0, false));
    CHECK_EQ(board->items, 2);
    PcbRect box;
    pcb_board_free(board);
    board = pcb_board_new();
    CHECK(!pcb_bounds(board, &box));
    pcb_board_free(board);
}

TEST(pcb_layer_names_are_cut_and_cleaned) {
    PcbBoard *board = pcb_board_new();
    char long_name[200];
    memset(long_name, 'a', sizeof long_name);
    PcbLayer *layer = pcb_layer_add(board, (Str){long_name, sizeof long_name}, PCB_OTHER, PCB_BOTH);
    CHECK_EQ(strlen(layer->name), sizeof layer->name - 1);
    layer = pcb_layer_add(board, S("a\tb\x7f"), PCB_OTHER, PCB_BOTH);
    CHECK_STR(str_from_cstr(layer->name), S("a?b?"));
    CHECK(pcb_layer_find(board, S("a?b?")) == layer);
    CHECK(!pcb_layer_find(board, S("missing")));
    pcb_board_free(board);
}

TEST(pcb_finish_joins_outline_strokes_into_the_board_s_shape) {
    // A 4 x 3 rectangle from four strokes in no order and no direction, with a square
    // cutout drawn the same way.
    Read r = gerber("%TF.FileFunction,Profile,NP*%" HEAD "%ADD10C,0.1*%D10*"
                    "X40000Y0D02*X40000Y30000D01*"
                    "X0Y0D02*X40000Y0D01*"
                    "X0Y30000D02*X0Y0D01*"
                    "X40000Y30000D02*X0Y30000D01*"
                    "X10000Y10000D02*X20000Y10000D01*X20000Y20000D01*X10000Y20000D01*"
                    "X10000Y10000D01*");
    CHECK(r.ok);
    CHECK(r.board->outline_closed);
    const PcbLayer *sub = &r.board->substrate;
    CHECK_EQ(sub->prims.len, 2);
    if (sub->prims.len == 2) {
        CHECK(NEAR(poly_area(sub, &sub->prims.items[0]), 12));
        CHECK(NEAR(poly_area(sub, &sub->prims.items[1]), 1));
        CHECK(sub->prims.items[0].more && !sub->prims.items[1].more);
    }
    done(&r);
}

TEST(pcb_finish_joins_ends_that_almost_meet_and_no_others) {
    // The corner at (4, 0) is 0.01 mm open: one corner still. A gap of 0.5 mm is not.
    Read r = gerber("%TF.FileFunction,Profile,NP*%" HEAD "%ADD10C,0.1*%D10*"
                    "X0Y0D02*X40000Y0D01*X40001Y0D02*X40000Y30000D01*X0Y30000D01*X0Y0D01*");
    CHECK(r.ok && r.board->outline_closed);
    done(&r);
    r = gerber("%TF.FileFunction,Profile,NP*%" HEAD "%ADD10C,0.1*%D10*"
               "X0Y0D02*X40000Y0D01*X40000Y5000D02*X40000Y30000D01*X0Y30000D01*X0Y0D01*");
    CHECK(r.ok && !r.board->outline_closed);
    // Then the board is the rectangle around everything.
    CHECK_EQ(r.board->substrate.prims.len, 1);
    CHECK(
        ABOUT(poly_area(&r.board->substrate, &r.board->substrate.prims.items[0]), 4.1 * 3.1, 1e-6));
    done(&r);
}

TEST(pcb_finish_takes_a_filled_outline_as_the_board) {
    Read r = gerber("%TF.FileFunction,Profile,NP*%" HEAD
                    "G36*X0Y0D02*X40000Y0D01*X40000Y30000D01*X0Y30000D01*X0Y0D01*G37*");
    CHECK(r.ok && r.board->outline_closed);
    CHECK_EQ(r.board->substrate.prims.len, 1);
    done(&r);
}

// --- drawing ---------------------------------------------------------------------------------

typedef struct Picture {
    int w, h;
    u8 *px;
} Picture;

static PcbView view_of(f64 x, f64 y, f64 scale, int w, int h) {
    return (PcbView){
        .x = x, .y = y, .scale = scale, .width = w, .height = h, .show = PCB_SHOW_DEFAULT};
}

// The coverage of the first layer, the screen from (x, y) at `scale` pixels a millimetre.
static Picture cover(const Read *r, PcbView view) {
    Picture p = {view.width, view.height, calloc((usize)view.width * (usize)view.height, 1)};
    CHECK(pcb_render_layer(r->layer, &view, p.px));
    return p;
}

static f64 total(const Picture *p) {
    f64 sum = 0;
    for (int i = 0; i < p->w * p->h; i++) sum += p->px[i];
    return sum / 255;
}

static int at(const Picture *p, int x, int y) {
    return p->px[y * p->w + x];
}

TEST(pcb_render_covers_a_circle_by_its_area) {
    // Radius 1 mm at 20 pixels a millimetre, centred in an 80 x 80 picture.
    Read r = gerber(HEAD "%ADD10C,2*%D10*X20000Y-20000D03*");
    Picture p = cover(&r, view_of(0, 0, 20, 80, 80));
    CHECK(ABOUT(total(&p), M_PI * 20 * 20, 12));
    CHECK_EQ(at(&p, 40, 40), 255);
    CHECK_EQ(at(&p, 40, 22), 255);
    CHECK_EQ(at(&p, 40, 18), 0);
    CHECK_EQ(at(&p, 5, 5), 0);
    // The edge is smooth: some pixels are neither in nor out.
    int soft = 0;
    for (int i = 0; i < p.w * p.h; i++) soft += p.px[i] > 0 && p.px[i] < 255;
    CHECK(soft > 40);
    free(p.px);
    done(&r);
}

TEST(pcb_render_covers_a_stroke_by_its_length_and_width) {
    // 3 mm long and 1 mm wide with round ends, at 10 pixels a millimetre.
    Read r = gerber(HEAD "%ADD10C,1*%D10*X10000Y-20000D02*X40000Y-20000D01*");
    Picture p = cover(&r, view_of(0, 0, 10, 50, 40));
    CHECK(ABOUT(total(&p), 30 * 10 + M_PI * 25, 8));
    CHECK_EQ(at(&p, 25, 20), 255);
    CHECK_EQ(at(&p, 25, 13), 0);
    CHECK_EQ(at(&p, 25, 27), 0);
    CHECK_EQ(at(&p, 7, 20), 255); // inside the round end
    CHECK_EQ(at(&p, 3, 20), 0);
    free(p.px);
    done(&r);
    // The same along a diagonal.
    r = gerber(HEAD "%ADD10C,1*%D10*X10000Y-10000D02*X40000Y-40000D01*");
    p = cover(&r, view_of(0, 0, 10, 50, 50));
    CHECK(ABOUT(total(&p), sqrt(18.0) * 10 * 10 + M_PI * 25, 10));
    free(p.px);
    done(&r);
}

TEST(pcb_render_keeps_a_hairline_visible) {
    // 0.01 mm wide at 10 pixels a millimetre: a tenth of a pixel, drawn all the same.
    Read r = gerber(HEAD "%ADD10C,0.01*%D10*X10000Y-20000D02*X40000Y-20000D01*");
    Picture p = cover(&r, view_of(0, 0, 10, 50, 40));
    CHECK(at(&p, 25, 20) + at(&p, 25, 19) > 150);
    free(p.px);
    done(&r);
}

TEST(pcb_render_covers_a_polygon_by_its_area_with_exact_edges) {
    // 2 x 1.5 mm at 10 pixels a millimetre, its corner at pixel (10, 5).
    Read r = gerber(HEAD "G36*X10000Y-5000D02*X30000Y-5000D01*X30000Y-20000D01*X10000Y-20000D01*"
                         "X10000Y-5000D01*G37*");
    Picture p = cover(&r, view_of(0, 0, 10, 40, 30));
    CHECK(ABOUT(total(&p), 20 * 15, 0.01));
    CHECK_EQ(at(&p, 10, 5), 255);
    CHECK_EQ(at(&p, 29, 19), 255);
    CHECK_EQ(at(&p, 9, 5), 0);
    CHECK_EQ(at(&p, 30, 19), 0);
    CHECK_EQ(at(&p, 10, 4), 0);
    CHECK_EQ(at(&p, 10, 20), 0);
    free(p.px);
    // Half a pixel further the edge pixels are half covered.
    p = cover(&r, view_of(0.05, 0, 10, 40, 30));
    CHECK(ABOUT(at(&p, 9, 10), 128, 1));
    CHECK_EQ(at(&p, 10, 10), 255);
    CHECK(ABOUT(at(&p, 29, 10), 128, 1));
    free(p.px);
    done(&r);
}

TEST(pcb_render_covers_a_triangle_and_a_polygon_wound_either_way) {
    Read r = gerber(HEAD "G36*X0Y0D02*X40000Y0D01*X0Y-30000D01*X0Y0D01*G37*");
    Picture p = cover(&r, view_of(-0.5, -0.5, 10, 50, 40));
    CHECK(ABOUT(total(&p), 40 * 30 / 2, 0.5));
    free(p.px);
    done(&r);
    r = gerber(HEAD "G36*X0Y0D02*X0Y-30000D01*X40000Y0D01*X0Y0D01*G37*");
    p = cover(&r, view_of(-0.5, -0.5, 10, 50, 40));
    CHECK(ABOUT(total(&p), 40 * 30 / 2, 0.5));
    free(p.px);
    done(&r);
}

TEST(pcb_render_draws_the_part_of_a_shape_that_is_in_the_picture) {
    // A 10 x 10 mm square around the origin; the picture shows 2 x 2 mm of its inside, then
    // its right edge, its left edge, and a place beside it.
    Read r = gerber(HEAD "G36*X-50000Y-50000D02*X50000Y-50000D01*X50000Y50000D01*"
                         "X-50000Y50000D01*X-50000Y-50000D01*G37*");
    Picture p = cover(&r, view_of(-1, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 400, 0.01));
    free(p.px);
    p = cover(&r, view_of(4, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 200, 0.01));
    CHECK_EQ(at(&p, 9, 10), 255);
    CHECK_EQ(at(&p, 10, 10), 0);
    free(p.px);
    p = cover(&r, view_of(-6, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 200, 0.01));
    CHECK_EQ(at(&p, 9, 10), 0);
    CHECK_EQ(at(&p, 10, 10), 255);
    free(p.px);
    p = cover(&r, view_of(-1, 4, 10, 20, 20));
    CHECK(ABOUT(total(&p), 200, 0.01));
    CHECK_EQ(at(&p, 10, 9), 255);
    CHECK_EQ(at(&p, 10, 10), 0);
    free(p.px);
    p = cover(&r, view_of(8, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 0, 0.01));
    free(p.px);
    p = cover(&r, view_of(-30, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 0, 0.01));
    free(p.px);
    done(&r);
}

TEST(pcb_render_cuts_a_diagonal_edge_at_the_picture_s_sides) {
    // A triangle much larger than the picture, whose long side crosses it from corner to
    // corner: half the picture is covered, whichever side the rest of the triangle is on.
    Read r = gerber(HEAD "G36*X-100000Y100000D02*X100000Y-100000D01*X-100000Y-100000D01*"
                         "X-100000Y100000D01*G37*");
    Picture p = cover(&r, view_of(-1, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 200, 0.5));
    CHECK_EQ(at(&p, 2, 17), 255);
    CHECK_EQ(at(&p, 17, 2), 0);
    free(p.px);
    done(&r);
    r = gerber(HEAD "G36*X-100000Y100000D02*X100000Y-100000D01*X100000Y100000D01*"
                    "X-100000Y100000D01*G37*");
    p = cover(&r, view_of(-1, -1, 10, 20, 20));
    CHECK(ABOUT(total(&p), 200, 0.5));
    CHECK_EQ(at(&p, 2, 17), 0);
    CHECK_EQ(at(&p, 17, 2), 255);
    free(p.px);
    done(&r);
}

TEST(pcb_render_removes_what_a_clear_shape_covers) {
    Read r = gerber(HEAD "%ADD10C,2*%%ADD11C,1*%D10*X20000Y-20000D03*%LPC*%D11*X20000Y-20000D03*");
    Picture p = cover(&r, view_of(0, 0, 20, 80, 80));
    CHECK(ABOUT(total(&p), M_PI * (400 - 100), 12));
    CHECK_EQ(at(&p, 40, 40), 0);
    CHECK_EQ(at(&p, 40, 25), 255);
    free(p.px);
    done(&r);
}

TEST(pcb_render_keeps_what_is_under_a_pad_with_a_hole) {
    // A wide track, then a pad with a hole flashed on it: the hole is the pad's, and the
    // track shows through it.
    Read r = gerber(HEAD "%ADD10C,3*%%ADD11C,2X1*%D10*X0Y-20000D02*X40000Y-20000D01*"
                         "D11*X20000Y-20000D03*");
    Picture p = cover(&r, view_of(0, 0, 20, 80, 80));
    CHECK_EQ(at(&p, 40, 40), 255);
    free(p.px);
    done(&r);
    // On nothing, the hole is empty.
    r = gerber(HEAD "%ADD11C,2X1*%D11*X20000Y-20000D03*");
    p = cover(&r, view_of(0, 0, 20, 80, 80));
    CHECK_EQ(at(&p, 40, 40), 0);
    CHECK_EQ(at(&p, 40, 25), 255);
    CHECK(ABOUT(total(&p), M_PI * (400 - 100), 12));
    free(p.px);
    done(&r);
    // With clear polarity the ring is removed and its hole left alone.
    r = gerber(HEAD "%ADD10C,3*%%ADD11C,2X1*%D10*X0Y-20000D02*X40000Y-20000D01*"
                    "%LPC*%D11*X20000Y-20000D03*");
    p = cover(&r, view_of(0, 0, 20, 80, 80));
    CHECK_EQ(at(&p, 40, 40), 255);
    CHECK_EQ(at(&p, 40, 25), 0);
    free(p.px);
    done(&r);
}

TEST(pcb_render_looks_from_below_with_left_and_right_exchanged) {
    Read r = gerber(HEAD "%ADD10C,1*%D10*X10000Y-20000D03*");
    PcbView view = view_of(0, 0, 10, 40, 40);
    Picture p = cover(&r, view);
    CHECK_EQ(at(&p, 10, 20), 255);
    CHECK_EQ(at(&p, 30, 20), 0);
    free(p.px);
    // From below x is negated: the same hole is at screen x = -1.
    view.bottom = true;
    view.x = -4;
    p = cover(&r, view);
    CHECK_EQ(at(&p, 30, 20), 255);
    CHECK_EQ(at(&p, 10, 20), 0);
    free(p.px);
    PcbRect box;
    CHECK(pcb_screen_bounds(r.board, false, &box));
    CHECK(NEAR(box.x0, 0.5) && NEAR(box.x1, 1.5) && NEAR(box.y0, 1.5) && NEAR(box.y1, 2.5));
    CHECK(pcb_screen_bounds(r.board, true, &box));
    CHECK(NEAR(box.x0, -1.5) && NEAR(box.x1, -0.5) && NEAR(box.y0, 1.5));
    done(&r);
}

TEST(pcb_render_refuses_a_view_out_of_range) {
    Read r = gerber(HEAD "%ADD10C,1*%D10*X0Y0D03*");
    u8 px[16 * 4];
    PcbView bad[] = {
        view_of(0, 0, 10, 0, 4),
        view_of(0, 0, 10, 4, 0),
        view_of(0, 0, 0, 4, 4),
        view_of(0, 0, -1, 4, 4),
        view_of(0, 0, 1e9, 4, 4),
        view_of(NAN, 0, 10, 4, 4),
        view_of(0, 1e9, 10, 4, 4),
        view_of(0, 0, NAN, 4, 4),
        view_of(0, 0, 10, PCB_MAX_PIXELS + 1, 1),
        view_of(0, 0, 10, 1, PCB_MAX_PIXELS + 1),
    };
    memset(px, 7, sizeof px);
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CHECK(!pcb_render(r.board, &bad[i], px));
        CHECK(!pcb_render_layer(r.layer, &bad[i], px));
    }
    CHECK_EQ(px[0], 7);
    PcbView good = view_of(-1, -1, 2, 4, 4);
    CHECK(pcb_render(r.board, &good, px));
    done(&r);
}

// --- the whole board -------------------------------------------------------------------------

static bool add_file(PcbBoard *board, Arena *arena, const char *file) {
    char path[512];
    snprintf(path, sizeof path, "%s/pcb/%s", WYE_TEST_DATA_DIR, file);
    Str text, error = {0}, name = str_from_cstr(file);
    if (!os_read_file(arena, path, &text)) return false;
    return pcb_read(board, pcb_sniff(name, text), text, name, arena, &error);
}

typedef struct Shot {
    Arena *arena;
    PcbBoard *board;
    PcbView view;
    u8 *px;
} Shot;

// A board of the test data at 10 pixels a millimetre, a millimetre of room around its
// 20 x 10 mm: the board's point (x, y), y up, is at pixel (10 + 10x, 110 - 10y).
static Shot shoot(const char *const *files, usize count, bool bottom, u32 show) {
    Shot s = {.arena = arena_new(0), .board = pcb_board_new()};
    for (usize i = 0; i < count; i++) CHECK(add_file(s.board, s.arena, files[i]));
    pcb_finish(s.board);
    s.view = view_of(bottom ? -21 : -1, -11, 10, 220, 120);
    s.view.bottom = bottom;
    s.view.show = show;
    s.px = calloc(220 * 120, 4);
    CHECK(pcb_render(s.board, &s.view, s.px));
    return s;
}

static void shot_free(Shot *s) {
    free(s->px);
    pcb_board_free(s->board);
    arena_free(s->arena);
}

static const u8 *pixel(const Shot *s, f64 x, f64 y) {
    int px = (int)(10 + 10 * (s->view.bottom ? 20 - x : x)), py = (int)(110 - 10 * y);
    return s->px + (py * 220 + px) * 4;
}

static bool is_color(const u8 *p, u32 rgb) {
    return p[3] == 255 && p[0] == (rgb >> 16 & 255) && p[1] == (rgb >> 8 & 255) &&
           p[2] == (rgb & 255);
}

#define SUBSTRATE 0x5c563a
#define COPPER 0xd4a23c
#define SILK 0xf2f2ee

static const char *const k_gerbers[] = {"board-Edge_Cuts.gbr", "board-F_Cu.gbr",
                                        "board-B_Cu.gbr",      "board-F_Mask.gbr",
                                        "board-F_SilkS.gbr",   "board.drl"};

TEST(pcb_board_of_gerber_files_is_drawn_as_it_looks_from_above) {
    Shot s = shoot(k_gerbers, ARRAY_LEN(k_gerbers), false, PCB_SHOW_DEFAULT);
    CHECK_EQ(s.board->layers.len, 6);
    CHECK(s.board->outline_closed);
    // Outside the board, and through the hole of the round pad: nothing.
    CHECK_EQ(pixel(&s, -0.5, 5)[3], 0);
    CHECK_EQ(pixel(&s, 20.5, 5)[3], 0);
    CHECK_EQ(pixel(&s, 15, 5)[3], 0);
    // The pads are bare copper, where the mask opens.
    CHECK(is_color(pixel(&s, 5, 5), COPPER));
    CHECK(is_color(pixel(&s, 15.7, 5), COPPER));
    // The track between them is under the mask: neither copper nor mask alone, and greener
    // than the bare board under the mask next to it.
    const u8 *track = pixel(&s, 10, 5), *bare = pixel(&s, 10, 3);
    CHECK(!is_color(track, COPPER) && track[3] == 255 && bare[3] == 255);
    CHECK(track[0] > bare[0] + 20);
    CHECK(bare[1] > bare[0] && bare[1] > bare[2]);
    // The print is on top. The back's copper is not seen from above.
    CHECK(is_color(pixel(&s, 10, 8), SILK));
    CHECK(pixel(&s, 3, 3)[0] == bare[0] && pixel(&s, 3, 3)[1] == bare[1]);
    shot_free(&s);
}

TEST(pcb_board_is_mirrored_and_shows_the_other_copper_from_below) {
    Shot s = shoot(k_gerbers, ARRAY_LEN(k_gerbers), true, PCB_SHOW_DEFAULT);
    // No mask file for the back: its copper is bare. The front's pads and print are not seen.
    CHECK(is_color(pixel(&s, 5, 5), COPPER));
    CHECK(is_color(pixel(&s, 3, 7), COPPER));
    CHECK(is_color(pixel(&s, 10, 8), SUBSTRATE));
    CHECK(is_color(pixel(&s, 15.7, 5), SUBSTRATE));
    CHECK_EQ(pixel(&s, 15, 5)[3], 0); // the hole goes through
    // Mirrored: the area at x = 2..8 is on the right of the picture.
    CHECK(is_color(s.px + (60 * 220 + 160) * 4, COPPER));
    CHECK(is_color(s.px + (60 * 220 + 100) * 4, SUBSTRATE));
    shot_free(&s);
}

TEST(pcb_board_hides_the_kinds_of_layer_that_are_turned_off) {
    Shot s = shoot(k_gerbers, ARRAY_LEN(k_gerbers), false, PCB_KIND_BIT(PCB_COPPER));
    // No mask, no print, no holes: copper on the bare board.
    CHECK(is_color(pixel(&s, 10, 5), COPPER));
    CHECK(is_color(pixel(&s, 10, 8), SUBSTRATE));
    CHECK(is_color(pixel(&s, 15, 5), COPPER));
    CHECK(is_color(pixel(&s, 10, 3), SUBSTRATE));
    shot_free(&s);
    s = shoot(k_gerbers, ARRAY_LEN(k_gerbers), false, 0);
    CHECK(is_color(pixel(&s, 10, 5), SUBSTRATE));
    CHECK(is_color(pixel(&s, 5, 5), SUBSTRATE));
    shot_free(&s);
}

TEST(pcb_board_of_one_file_is_that_layer_alone) {
    static const char *const one[] = {"board-F_SilkS.gbr"};
    Shot s = shoot(one, 1, false, PCB_SHOW_DEFAULT);
    CHECK(is_color(pixel(&s, 10, 8), SILK));
    CHECK_EQ(pixel(&s, 10, 5)[3], 0);
    shot_free(&s);
    static const char *const holes[] = {"board.drl"};
    s = shoot(holes, 1, false, 0);
    CHECK_EQ(pixel(&s, 15, 5)[3], 255); // a drill file alone shows its holes
    CHECK_EQ(pixel(&s, 5, 5)[3], 0);
    shot_free(&s);
}

TEST(pcb_board_of_kicad_is_drawn_with_its_cutout_pads_and_holes) {
    static const char *const files[] = {"board.kicad_pcb"};
    Shot s = shoot(files, 1, false, PCB_SHOW_DEFAULT);
    CHECK(s.board->outline_closed);
    // KiCad's y goes down: its (x, y) is the board's (x, -y), so the picture is moved.
    free(s.px);
    s.view.y = -1;
    s.px = calloc(220 * 120, 4);
    CHECK(pcb_render(s.board, &s.view, s.px));
#define AT(x, y) (s.px + (((int)(10 + 10 * (y))) * 220 + (int)(10 + 10 * (x))) * 4)
    CHECK_EQ(AT(-0.5, 5)[3], 0);
    CHECK_EQ(AT(10, 2)[3], 0);           // the round cutout
    CHECK(is_color(AT(4.1, 5), COPPER)); // the resistor's pads, bare
    CHECK(is_color(AT(5.9, 5), COPPER));
    CHECK(is_color(AT(5, 4.1), SILK));     // the line of print above it
    CHECK_EQ(AT(15, 5)[3], 0);             // the pin's hole
    CHECK(is_color(AT(15.75, 5), COPPER)); // and its ring
    // The second pin is 2 mm along a footprint turned 90 degrees: above the first.
    CHECK_EQ(AT(15, 3)[3], 0);
    CHECK(is_color(AT(16.0, 3), COPPER)); // its oval pad, turned too: 2.4 long across
    CHECK_EQ(AT(8, 3)[3], 0);             // the via's hole
    const u8 *track = AT(10, 5), *bare = AT(10, 7);
    CHECK(track[0] > bare[0] + 20 && bare[1] > bare[0]);
    CHECK(AT(5, 7.5)[0] == bare[0]); // the back's zone is not seen from above
#undef AT
    shot_free(&s);
}

// --- what mutation testing found unpinned ----------------------------------------------------

// A number in a buffer of exactly its size: a read past its end is seen by ASan.
static bool number_exact(const char *text, f64 *out) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    bool ok = pcb_number((Str){copy, n}, out);
    free(copy);
    return ok;
}

TEST(pcb_number_never_reads_past_its_text) {
    f64 v = 0;
    CHECK(number_exact("12", &v) && NEAR(v, 12));
    CHECK(number_exact("1.", &v) && NEAR(v, 1));
    CHECK(number_exact("1e5", &v) && NEAR(v, 100000));
    CHECK(number_exact("1e-2", &v) && NEAR(v, 0.01));
    CHECK(!number_exact("1e", &v));
    CHECK(!number_exact("1e+", &v));
    CHECK(!number_exact("-", &v));
    CHECK(!number_exact("+", &v));
    CHECK(!number_exact("", &v));
}

TEST(pcb_add_takes_a_coordinate_at_the_limit_and_stops_when_the_board_is_full) {
    PcbBoard *board = pcb_board_new();
    PcbLayer *layer = pcb_layer_add(board, S("L"), PCB_COPPER, PCB_TOP);
    PcbPoint edge = {PCB_MAX_COORD, -PCB_MAX_COORD}, o = {0, 0};
    CHECK(pcb_add_circle(board, layer, edge, PCB_MAX_COORD, false));
    CHECK_EQ(board->items, 1);
    // Three places left: a triangle needs four (its points and itself).
    board->items = PCB_MAX_ITEMS - 3;
    PcbPoint tri[3] = {{0, 0}, {1, 0}, {0, 1}};
    CHECK(!pcb_add_polygon(board, layer, tri, 3, false, false));
    CHECK_EQ(board->items, PCB_MAX_ITEMS - 3);
    CHECK_EQ(layer->prims.len, 1);
    CHECK_EQ(layer->points.len, 0);
    CHECK(pcb_add_group(board, layer, 2, false));
    CHECK(pcb_add_circle(board, layer, o, 1, false));
    CHECK(pcb_add_stroke(board, layer, o, o, 1, false));
    CHECK_EQ(board->items, PCB_MAX_ITEMS);
    CHECK(!pcb_add_group(board, layer, 1, false));
    CHECK(!pcb_add_circle(board, layer, o, 1, false));
    CHECK(!pcb_add_stroke(board, layer, o, o, 1, false));
    CHECK_EQ(layer->prims.len, 4);
    pcb_board_free(board);
}

TEST(pcb_arc_through_takes_three_points_almost_on_a_line_as_a_line) {
    PcbPoint c;
    f64 sweep;
    // A tenth of a micron off a line two metres long.
    CHECK(!pcb_arc_through((PcbPoint){0, 0}, (PcbPoint){1000, 1e-7}, (PcbPoint){2000, 0}, &c,
                           &sweep));
    // The same bend on a short one is an arc.
    CHECK(pcb_arc_through((PcbPoint){0, 0}, (PcbPoint){1, 0.5}, (PcbPoint){2, 0}, &c, &sweep));
    CHECK(NEAR(c.x, 1) && NEAR(c.y, -0.75));
}

TEST(pcb_bounds_are_around_every_dark_shape_and_no_clear_one) {
    PcbBoard *board = pcb_board_new();
    PcbLayer *layer = pcb_layer_add(board, S("L"), PCB_COPPER, PCB_TOP);
    PcbRect box;
    CHECK(!pcb_layer_bounds(layer, &box));
    pcb_add_circle(board, layer, (PcbPoint){5, 5}, 1, false);
    CHECK(pcb_layer_bounds(layer, &box));
    CHECK(NEAR(box.x0, 4) && NEAR(box.y0, 4) && NEAR(box.x1, 6) && NEAR(box.y1, 6));
    pcb_add_stroke(board, layer, (PcbPoint){0, -3}, (PcbPoint){8, -2}, 2, false);
    CHECK(pcb_layer_bounds(layer, &box));
    CHECK(NEAR(box.x0, -1) && NEAR(box.y0, -4) && NEAR(box.x1, 9) && NEAR(box.y1, 6));
    PcbPoint tri[3] = {{-5, 0}, {0, 20}, {0, 0}};
    pcb_add_polygon(board, layer, tri, 3, false, false);
    pcb_add_circle(board, layer, (PcbPoint){100, 100}, 50, true); // removes: not part of it
    CHECK(pcb_bounds(board, &box));
    CHECK(NEAR(box.x0, -5) && NEAR(box.y0, -4) && NEAR(box.x1, 9) && NEAR(box.y1, 20));
    pcb_board_free(board);
}

TEST(pcb_finish_takes_a_filled_outline_with_a_filled_cutout) {
    Read r = gerber("%TF.FileFunction,Profile,NP*%" HEAD
                    "G36*X0Y0D02*X40000Y0D01*X40000Y30000D01*X0Y30000D01*X0Y0D01*G37*"
                    "G36*X10000Y10000D02*X20000Y10000D01*X20000Y20000D01*X10000Y20000D01*"
                    "X10000Y10000D01*G37*");
    CHECK(r.ok && r.board->outline_closed);
    const PcbLayer *sub = &r.board->substrate;
    CHECK_EQ(sub->prims.len, 2);
    if (sub->prims.len == 2) CHECK(sub->prims.items[0].more && !sub->prims.items[1].more);
    // The cutout is not board: nothing is drawn in it.
    PcbView view = {.x = 0, .y = -3, .scale = 10, .width = 40, .height = 30};
    u8 *cover = calloc(40 * 30, 1);
    CHECK(pcb_render_layer(sub, &view, cover));
    CHECK_EQ(cover[5 * 40 + 5], 255);
    CHECK_EQ(cover[15 * 40 + 15], 0);
    free(cover);
    done(&r);
}

TEST(pcb_gerber_reads_coordinates_written_with_a_decimal_point) {
    Read r = gerber(HEAD "%ADD10C,0.5*%D10*X1.5Y-2.25D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 0)->a.x, 1.5) && NEAR(prim(&r, 0)->a.y, -2.25));
    done(&r);
}

TEST(pcb_gerber_allows_a_regular_polygon_three_to_twelve_corners) {
    Read r = gerber(HEAD "%ADD10P,2X12*%%ADD11P,2X3*%D10*X0Y0D03*D11*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->count, 12);
    CHECK_EQ(prim(&r, 1)->count, 3);
    done(&r);
    r = gerber(HEAD "%ADD10P,2X13*%");
    CHECK(!r.ok);
    done(&r);
    r = gerber(HEAD "%AMP*5,1,13,0,0,2,0*%%ADD10P*%");
    CHECK(!r.ok);
    done(&r);
}

TEST(pcb_gerber_refuses_a_thermal_that_has_no_ring) {
    static const char *const bad[] = {
        "7,0,0,0,0,0.2,0",  // no outer circle
        "7,0,0,2,2,0.2,0",  // the inner one as large
        "7,0,0,2,3,0.2,0",  // larger
        "7,0,0,2,-1,0.2,0", // negative
        "7,0,0,2,1,-0.2,0", // a negative gap
        "7,0,0,2,1,1.5,0",  // a gap that leaves nothing
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        char text[200];
        snprintf(text, sizeof text, "%s%%AMT*%s*%%%%ADD10T*%%D10*X0Y0D03*", HEAD, bad[i]);
        Read r = gerber(text);
        CHECK(!r.ok);
        CHECK_STR(r.error, S("an aperture cannot be drawn as it is defined"));
        done(&r);
    }
    // The pieces add, and each is a shape of its own.
    Read r = gerber(HEAD "%AMTH*7,0,0,2,1,0.2,0*%%ADD10TH*%D10*X0Y0D03*");
    for (usize i = 0; i < 4; i++) CHECK(!prim(&r, i)->clear && !prim(&r, i)->more);
    done(&r);
}

TEST(pcb_gerber_turns_a_thermal_by_its_rotation) {
    // Turned by 45 degrees the gaps are on the diagonals, and the ring crosses the axes.
    Read r = gerber(HEAD "%AMTH*7,0,0,2,1,0.2,45*%%ADD10TH*%D10*X0Y0D03*");
    CHECK(r.ok);
    // 40 pixels a millimetre, the origin at pixel (60, 60): the ring is 20 to 40 pixels out.
    Picture p = cover(&r, view_of(-1.5, -1.5, 40, 120, 120));
    CHECK_EQ(at(&p, 90, 60), 255);
    CHECK_EQ(at(&p, 60, 30), 255);
    CHECK_EQ(at(&p, 81, 39), 0);
    CHECK_EQ(at(&p, 39, 81), 0);
    free(p.px);
    done(&r);
    // Not turned, it is the other way round.
    r = gerber(HEAD "%AMTH*7,0,0,2,1,0.2,0*%%ADD10TH*%D10*X0Y0D03*");
    p = cover(&r, view_of(-1.5, -1.5, 40, 120, 120));
    CHECK_EQ(at(&p, 90, 60), 0);
    CHECK_EQ(at(&p, 81, 39), 255);
    free(p.px);
    done(&r);
}

TEST(pcb_gerber_reads_signs_spaces_and_brackets_in_macro_arithmetic) {
    // The circle's centre is at -$2, written with a sign of its own, and its diameter is
    // ( 1 + 1 ) with spaces inside the brackets.
    Read r = gerber(HEAD "%AMS*1,1,( 1 + 1 ),-$2,+$3*%%ADD10S,0X5X4*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 0)->r, 1) && NEAR(prim(&r, 0)->a.x, -5) && NEAR(prim(&r, 0)->a.y, 4));
    done(&r);
    static const char *const bad[] = {
        "1,1,2+,0,0",    // nothing after the sign
        "1,1,(2,0,0",    // a bracket left open
        "1,1,$,0,0",     // a variable without its number
        "1,1,2,0,0,",    // nothing after the comma
        "$0=1*1,1,2,0,0" // no variable 0
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        char text[200];
        snprintf(text, sizeof text, "%s%%AMB*%s*%%%%ADD10B*%%D10*X0Y0D03*", HEAD, bad[i]);
        r = gerber(text);
        CHECK(!r.ok);
        done(&r);
    }
    // Brackets nested deeper than any macro needs are refused, not followed.
    Arena *arena = arena_new(0);
    Str deep = S(HEAD "%AMD*1,1,");
    for (int i = 0; i < 40; i++) deep = str_concat(arena, deep, S("("));
    deep = str_concat(arena, deep, S("1"));
    for (int i = 0; i < 40; i++) deep = str_concat(arena, deep, S(")"));
    deep = str_concat(arena, deep, S(",0,0*%%ADD10D*%D10*X0Y0D03*"));
    r = gerber(str_cstr(arena, deep));
    CHECK(!r.ok);
    done(&r);
    arena_free(arena);
}

TEST(pcb_gerber_draws_a_macro_line_in_any_direction_and_from_its_corner) {
    // A vector line 3 up and 4 across, 1 wide: 5 long.
    Read r = gerber(HEAD "%AMV*20,1,1,0,0,4,3,0*%%ADD10V*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 5));
    // Its corners are half the width to each side of its ends.
    CHECK(NEAR(poly_point(&r, 0, 0).x, -0.3) && NEAR(poly_point(&r, 0, 0).y, 0.4));
    done(&r);
    // A lower left line: 4 wide and 2 high from (1, 1).
    r = gerber(HEAD "%AML*22,1,4,2,1,1,0*%%ADD10L*%D10*X0Y0D03*");
    CHECK(r.ok);
    PcbRect box;
    CHECK(pcb_layer_bounds(r.layer, &box));
    CHECK(NEAR(box.x0, 1) && NEAR(box.y0, 1) && NEAR(box.x1, 5) && NEAR(box.y1, 3));
    done(&r);
    r = gerber(HEAD "%AML*22,1,4,2,1*%%ADD10L*%D10*X0Y0D03*");
    CHECK(!r.ok); // a parameter short
    done(&r);
}

TEST(pcb_gerber_draws_with_a_macro_aperture_as_wide_as_its_shorter_side) {
    Read r = gerber(HEAD "%AMBAR*21,1,3,1,0,0,0*%%ADD10BAR*%D10*X0Y0D02*X50000Y0D01*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 0)->r, 0.5));
    done(&r);
}

TEST(pcb_gerber_scales_what_it_draws_with_a_rectangle) {
    // A 1 x 1 rectangle at twice its size, drawn 3 to the right: 5 x 2.
    Read r = gerber(HEAD "%ADD10R,1X1*%D10*%LS2*%X0Y0D02*X30000Y0D01*");
    CHECK(r.ok);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 10));
    done(&r);
}

TEST(pcb_gerber_picks_the_centre_that_keeps_a_single_quadrant_arc_short) {
    // From (0.7071, -0.7071) counter-clockwise to (0.7071, 0.7071): around the origin it is
    // a quarter turn. The point (1.4142, 0) is as far from both ends, but three quarters.
    Read r = gerber(HEAD "%ADD10C,0.1*%D10*G74*X7071Y-7071D02*G03X7071Y7071I7071J7071D01*");
    CHECK(r.ok);
    CHECK(r.layer->prims.len > 4);
    for (usize i = 0; i < r.layer->prims.len; i++)
        CHECK(ABOUT(hypot(prim(&r, i)->b.x, prim(&r, i)->b.y), 1, 1e-3));
    done(&r);
}

TEST(pcb_gerber_repeats_once_along_what_a_step_and_repeat_leaves_out) {
    Read r = gerber(HEAD "%ADD10C,1*%D10*%SRX2I5*%X0Y0D03*%SR*%");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK(NEAR(prim(&r, 1)->a.x, 5) && NEAR(prim(&r, 1)->a.y, 0));
    done(&r);
}

TEST(pcb_excellon_reads_what_the_header_declares_and_skips_the_rest) {
    // Lines that say nothing about the picture, in the header.
    Read r = drill("M48\nFMAT,2\nICI,OFF\nVER,1\nDETECT,ON\nATC,ON\nMETRIC\nT1C0.8\n%\nT1\n"
                   "X1.0Y1.0\n");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 1);
    done(&r);
    // Leading zeros kept, in millimetres: three digits before the point unless a pattern says.
    r = drill("M48\nMETRIC,LZ\nT1C0.8\n%\nT1\nX0125Y005\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5) && NEAR(prim(&r, 0)->a.y, 5));
    done(&r);
    r = drill("M48\nMETRIC,LZ,0000.00\nT1C0.8\n%\nT1\nX00125Y0005\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5) && NEAR(prim(&r, 0)->a.y, 5));
    done(&r);
    // A pattern is never more than nine digits to a side.
    r = drill("M48\nMETRIC,LZ,0000000000.00\nT1C0.8\n%\nT1\nX0000000125Y0\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5));
    done(&r);
    // What is not a pattern changes nothing: no point, a point first, a point last, letters.
    static const char *const not_patterns[] = {"000", ".000", "000.", "00a.00"};
    for (usize i = 0; i < ARRAY_LEN(not_patterns); i++) {
        char text[200];
        snprintf(text, sizeof text, "M48\nMETRIC,LZ,%s\nT1C0.8\n%%\nT1\nX0125Y005\n",
                 not_patterns[i]);
        r = drill(text);
        CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5) && NEAR(prim(&r, 0)->a.y, 5));
        done(&r);
    }
    // A comment that only looks like a format where one would be says nothing either.
    r = drill(";abcdefghij7:1\nM48\nMETRIC,LZ\nT1C0.8\n%\nT1\nX0125Y005\n");
    CHECK(r.ok && NEAR(prim(&r, 0)->a.x, 12.5));
    done(&r);
}

TEST(pcb_excellon_cuts_while_the_tool_is_down_and_only_then) {
    // The first cut starts where the last hole was; a line without a G code goes on cutting;
    // after M16 a move cuts nothing.
    Read r = drill("M48\nMETRIC\nT1C1.0\n%\nT1\nX1.0Y1.0\nM15\nG01X3.0Y1.0\nX3.0Y4.0\nM16\n"
                   "G01X9.0Y9.0\n");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK_EQ(prim(&r, 1)->kind, PCB_STROKE);
    CHECK(NEAR(prim(&r, 1)->a.x, 1) && NEAR(prim(&r, 1)->b.x, 3));
    CHECK(NEAR(prim(&r, 2)->a.y, 1) && NEAR(prim(&r, 2)->b.y, 4));
    done(&r);
}

TEST(pcb_kicad_reads_a_board_without_a_table_of_layers) {
    Read r = kicad("(kicad_pcb (via (at 1 2) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\")))");
    CHECK(r.ok);
    CHECK_EQ(named(&r, "F.Cu")->prims.len, 1);
    CHECK_EQ(named(&r, "B.Cu")->prims.len, 1);
    done(&r);
}

TEST(pcb_kicad_keeps_a_blind_via_off_the_layers_it_does_not_name) {
    Read r = kicad(KICAD("(via blind (at 5 6) (size 0.8) (drill 0.4) (layers \"In1.Cu\" \"F.Cu\"))"
                         "(via (at 9 9) (size 0.8) (drill 0.4) (layers \"B.Cu\" \"F.Cu\"))"));
    CHECK(r.ok);
    CHECK_EQ(named(&r, "F.Cu")->prims.len, 2);
    CHECK_EQ(named(&r, "In1.Cu")->prims.len, 2); // the second goes through
    CHECK_EQ(named(&r, "B.Cu")->prims.len, 1);
    done(&r);
}

TEST(pcb_kicad_turns_a_pad_s_place_with_its_footprint) {
    // In a footprint turned 90 degrees, what is 2 down in it is 2 to the right on the board.
    Read r = kicad(KICAD("(footprint \"X\" (layer \"F.Cu\") (at 10 10 90)"
                         " (pad \"1\" smd circle (at 0 2 90) (size 1 1) (layers \"F.Cu\")))"));
    CHECK(r.ok);
    const PcbLayer *front = named(&r, "F.Cu");
    CHECK_EQ(front->prims.len, 1);
    if (front->prims.len)
        CHECK(NEAR(front->prims.items[0].a.x, 12) && NEAR(front->prims.items[0].a.y, -10));
    done(&r);
}

TEST(pcb_kicad_takes_what_a_point_leaves_out_as_zero) {
    Read r = kicad(KICAD("(segment (start 1 2) (end 3) (width 0.25) (layer \"F.Cu\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.Cu"));
    CHECK(NEAR(prim(&r, 0)->b.x, 3) && NEAR(prim(&r, 0)->b.y, 0));
    done(&r);
}

TEST(pcb_kicad_draws_an_arc_of_points_on_a_line_as_that_line) {
    Read r = kicad(KICAD("(arc (start 0 0) (mid 1 0) (end 2 0) (width 0.2) (layer \"F.Cu\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.Cu"));
    CHECK_EQ(r.layer->prims.len, 1);
    CHECK(NEAR(prim(&r, 0)->a.x, 0) && NEAR(prim(&r, 0)->b.x, 2));
    done(&r);
}

TEST(pcb_kicad_rounds_a_polygon_with_the_arcs_among_its_points) {
    // A half disc: a straight side, and an arc back through (0, -1).
    Read r = kicad(KICAD("(gr_poly (pts (xy -1 0) (xy 1 0) (arc (start 1 0) (mid 0 -1) (end -1 0)))"
                         " (stroke (width 0)) (fill solid) (layer \"F.Cu\"))"
                         "(gr_rect (start 0 0) (end 2 1) (stroke (width 0)) (fill solid)"
                         " (layer \"F.Cu\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.Cu"));
    CHECK_EQ(r.layer->prims.len, 2);
    CHECK(prim(&r, 0)->count > 8);
    CHECK(ABOUT(poly_area(r.layer, prim(&r, 0)), M_PI / 2, 0.01));
    // The rectangle after it has its own four corners and none of the polygon's.
    CHECK_EQ(prim(&r, 1)->count, 4);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 1)), 2));
    done(&r);
}

TEST(pcb_kicad_draws_a_curve_as_one_line_through_its_points) {
    Read r = kicad(KICAD("(gr_curve (pts (xy 1 1) (xy 2 5) (xy 6 5) (xy 7 2)) (stroke (width 0.1))"
                         " (layer \"F.SilkS\"))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.SilkS"));
    CHECK_EQ(r.layer->prims.len, 24);
    CHECK(NEAR(prim(&r, 0)->a.x, 1) && NEAR(prim(&r, 0)->a.y, -1));
    CHECK(NEAR(prim(&r, 23)->b.x, 7) && NEAR(prim(&r, 23)->b.y, -2));
    // Half way: (1 + 3 * 2 + 3 * 6 + 7) / 8 and (1 + 3 * 5 + 3 * 5 + 2) / 8.
    CHECK(NEAR(prim(&r, 11)->b.x, 4) && NEAR(prim(&r, 11)->b.y, -4.125));
    // Each piece starts where the one before it ends.
    for (usize i = 1; i < 24; i++)
        CHECK(NEAR(prim(&r, i)->a.x, prim(&r, i - 1)->b.x) &&
              NEAR(prim(&r, i)->a.y, prim(&r, i - 1)->b.y));
    done(&r);
}

TEST(pcb_render_takes_a_view_at_its_limits_and_none_beyond) {
    Read r = gerber(HEAD "%ADD10C,1*%D10*X0Y0D03*");
    u8 *px = malloc(PCB_MAX_PIXELS);
    PcbView wide = view_of(0, 0, 10, PCB_MAX_PIXELS, 1),
            tall = view_of(0, 0, 10, 1, PCB_MAX_PIXELS);
    CHECK(pcb_render_layer(r.layer, &wide, px));
    CHECK(pcb_render_layer(r.layer, &tall, px));
    PcbView far_x = view_of(4 * PCB_MAX_COORD, 0, 10, 2, 2),
            far_y = view_of(0, -4 * PCB_MAX_COORD, 10, 2, 2), close = view_of(0, 0, 100000, 2, 2);
    CHECK(pcb_render_layer(r.layer, &far_x, px));
    CHECK(pcb_render_layer(r.layer, &far_y, px));
    CHECK(pcb_render_layer(r.layer, &close, px));
    PcbView bad[] = {view_of(4.5 * PCB_MAX_COORD, 0, 10, 2, 2),
                     view_of(0, 4.5 * PCB_MAX_COORD, 10, 2, 2), view_of(0, 0, 100001, 2, 2)};
    for (usize i = 0; i < ARRAY_LEN(bad); i++) CHECK(!pcb_render_layer(r.layer, &bad[i], px));
    free(px);
    done(&r);
}

TEST(pcb_render_covers_a_stroke_drawn_in_any_direction_alike) {
    // The same stroke from either end, steep and shallow, up and down: the same picture.
    static const char *const pairs[][2] = {
        {"X10000Y-10000D02*X40000Y-40000D01*", "X40000Y-40000D02*X10000Y-10000D01*"},
        {"X10000Y-40000D02*X40000Y-10000D01*", "X40000Y-10000D02*X10000Y-40000D01*"},
        {"X20000Y-5000D02*X25000Y-45000D01*", "X25000Y-45000D02*X20000Y-5000D01*"},
    };
    for (usize i = 0; i < ARRAY_LEN(pairs); i++) {
        Picture got[2];
        for (int k = 0; k < 2; k++) {
            char text[200];
            snprintf(text, sizeof text, "%s%%ADD10C,1*%%D10*%s", HEAD, pairs[i][k]);
            Read r = gerber(text);
            got[k] = cover(&r, view_of(0, 0, 10, 50, 50));
            done(&r);
        }
        CHECK(memcmp(got[0].px, got[1].px, 50 * 50) == 0);
        f64 length = i == 2 ? hypot(0.5, 4) : sqrt(18.0);
        CHECK(ABOUT(total(&got[0]), length * 10 * 10 + M_PI * 25, 10));
        free(got[0].px);
        free(got[1].px);
    }
}

TEST(pcb_picture_of_one_layer_is_its_colour_by_its_coverage) {
    // A long thin triangle covers its pixels by every amount: each is the layer's colour
    // times that, alpha included.
    Read r = gerber("%TF.FileFunction,Copper,L1,Top*%" HEAD
                    "G36*X0Y0D02*X60000Y-1000D01*X60000Y-13000D01*X0Y0D01*G37*");
    PcbView view = view_of(0, 0, 10, 64, 16);
    u8 cover_px[64 * 16], rgba[64 * 16 * 4];
    CHECK(pcb_render_layer(r.layer, &view, cover_px));
    CHECK(pcb_render(r.board, &view, rgba));
    int kinds = 0;
    bool seen[256] = {false};
    for (int i = 0; i < 64 * 16; i++) {
        int c = cover_px[i];
        if (!seen[c]) kinds++;
        seen[c] = true;
        CHECK_EQ(rgba[i * 4], 0xd4 * c / 255);
        CHECK_EQ(rgba[i * 4 + 1], 0xa2 * c / 255);
        CHECK_EQ(rgba[i * 4 + 2], 0x3c * c / 255);
        CHECK_EQ(rgba[i * 4 + 3], c);
    }
    CHECK(kinds > 60);
    done(&r);
}

TEST(pcb_board_s_mask_lets_through_a_fifth_of_what_is_under_it) {
    Shot s = shoot(k_gerbers, ARRAY_LEN(k_gerbers), false, PCB_SHOW_DEFAULT);
    // 205 of 255 of the mask's colour over the copper of the track, and over the bare board.
    const u8 *track = pixel(&s, 10, 5), *bare = pixel(&s, 10, 3);
    CHECK_EQ(track[0], (0x0b * 205 + 0xd4 * 50) / 255);
    CHECK_EQ(track[1], (0x5a * 205 + 0xa2 * 50) / 255);
    CHECK_EQ(track[2], (0x2c * 205 + 0x3c * 50) / 255);
    CHECK_EQ(bare[0], (0x0b * 205 + 0x5c * 50) / 255);
    CHECK_EQ(bare[1], (0x5a * 205 + 0x56 * 50) / 255);
    CHECK_EQ(bare[2], (0x2c * 205 + 0x3a * 50) / 255);
    CHECK_EQ(track[3], 255);
    shot_free(&s);
}

TEST(pcb_names_and_numbers_at_their_edges) {
    f64 v = 0;
    CHECK(pcb_number(S("1e10"), &v) && NEAR(v / 1e10, 1));
    CHECK(pcb_number(S("25e-12"), &v) && NEAR(v * 1e12, 25));
    CHECK_EQ(pcb_sniff(S("a.xln"), S("")), PCB_FORMAT_EXCELLON);
    CHECK_EQ(pcb_sniff(S("a.drd"), S("")), PCB_FORMAT_EXCELLON);
    CHECK_EQ(pcb_sniff(S("a.g4"), S("")), PCB_FORMAT_GERBER);
    // A Gerber file that mentions M48 after its format is still Gerber.
    CHECK_EQ(pcb_sniff(S("a.txt"), S("%FSLAX24Y24*%G04 M48*")), PCB_FORMAT_GERBER);
    PcbBoard *board = pcb_board_new();
    CHECK_STR(str_from_cstr(pcb_layer_add(board, S("Top copper"), PCB_COPPER, PCB_TOP)->name),
              S("Top copper"));
    pcb_board_free(board);
}

TEST(pcb_gerber_names_a_layer_from_its_file_when_it_says_nothing) {
    Read r = read_as(PCB_FORMAT_GERBER, "amp-B_Cu.gbr", HEAD "%ADD10C,1*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->kind, PCB_COPPER);
    CHECK_EQ(r.layer->side, PCB_BOTTOM);
    CHECK_STR(str_from_cstr(r.layer->name), S("amp-B_Cu.gbr"));
    done(&r);
}

TEST(pcb_gerber_turns_and_sizes_macro_shapes_in_the_file_s_unit) {
    // A circle a unit up, turned a quarter: a unit to the left.
    Read r = gerber(HEAD "%AMDOT*1,1,1,0,2,90*%%ADD10DOT*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK(NEAR(prim(&r, 0)->a.x, -2) && NEAR(prim(&r, 0)->a.y, 0));
    done(&r);
    // An outline turned a quarter, in inches.
    r = gerber("%FSLAX24Y24*%%MOIN*%%AMTRI*4,1,3,0,0,1,0,0,1,0,0,90*%%ADD10TRI*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), 0.5 * 25.4 * 25.4));
    CHECK(NEAR(poly_point(&r, 0, 1).x, 0) && NEAR(poly_point(&r, 0, 1).y, 25.4));
    done(&r);
    // A thermal in inches is as large.
    r = gerber("%FSLAX24Y24*%%MOIN*%%AMTH*7,0,0,2,1,0.2,0*%%ADD10TH*%D10*X0Y0D03*");
    PcbRect box;
    CHECK(r.ok && pcb_layer_bounds(r.layer, &box));
    CHECK(ABOUT(box.x1 - box.x0, 2 * 25.4, 0.3)); // less what the gaps take at the axes
    done(&r);
    // A step and repeat's steps are in inches too.
    r = gerber("%FSLAX24Y24*%%MOIN*%%ADD10C,0.1*%D10*%SRX1Y2I0J1*%X0Y0D03*%SR*%");
    CHECK(r.ok && NEAR(prim(&r, 1)->a.y, 25.4));
    done(&r);
}

TEST(pcb_gerber_gives_a_polygon_aperture_its_hole) {
    Read r = gerber(HEAD "%ADD10P,2X6X0X0.5*%D10*X0Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(prim(&r, 0)->kind, PCB_GROUP);
    CHECK(prim(&r, 2)->clear && NEAR(prim(&r, 2)->r, 0.25));
    done(&r);
}

TEST(pcb_gerber_sweeps_a_rectangle_the_same_in_every_direction) {
    static const char *const moves[] = {"X0Y30000",       "X0Y-30000",     "X-30000Y0",
                                        "X-30000Y-30000", "X30000Y-30000", "X-30000Y30000"};
    for (usize i = 0; i < ARRAY_LEN(moves); i++) {
        char text[200];
        snprintf(text, sizeof text, "%s%%ADD10R,2X1*%%D10*X0Y0D02*%sD01*", HEAD, moves[i]);
        Read r = gerber(text);
        CHECK(r.ok);
        // The rectangle, and what its far sides sweep: 3 along its 2, 3 along its 1, or both.
        f64 want = i < 2 ? 2 + 3 * 2 : i == 2 ? 2 + 3 * 1 : 2 + 3 * 2 + 3 * 1;
        CHECK(NEAR(poly_area(r.layer, prim(&r, 0)), want));
        CHECK_EQ(prim(&r, 0)->count, i < 3 ? 4 : 6);
        done(&r);
    }
}

TEST(pcb_gerber_draws_an_arc_around_a_centre_away_from_the_origin) {
    Read r = gerber(HEAD "%ADD10C,0.2*%D10*%LS2*%G75*X60000Y50000D02*G03X50000Y60000I-10000J0D01*");
    CHECK(r.ok);
    CHECK(r.layer->prims.len > 4);
    for (usize i = 0; i < r.layer->prims.len; i++) {
        const PcbPrim *p = prim(&r, i);
        CHECK(ABOUT(hypot(p->b.x - 5, p->b.y - 5), 1, 1e-9));
        CHECK(p->b.x > 5 - 1e-9 && p->b.y > 5 - 1e-9);
        CHECK(NEAR(p->r, 0.2)); // 0.2 wide, at twice its size
    }
    done(&r);
}

TEST(pcb_gerber_flashes_a_block_of_pads_with_holes_in_clear) {
    Read r = gerber(HEAD "%ADD10C,2X1*%%ABD20*%D10*X0Y0D03*%AB*%%LPC*%D20*X50000Y0D03*");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK_EQ(prim(&r, 0)->kind, PCB_GROUP);
    CHECK(prim(&r, 0)->clear);
    CHECK(NEAR(prim(&r, 1)->a.x, 5));
    done(&r);
}

TEST(pcb_excellon_reads_signs_and_arcs_of_a_route) {
    Read r =
        drill("M48\nMETRIC,TZ\nT1C1.0\n%\nT1\nX-1500Y+2500\nM15\nG02X3000Y2500A2\nG03X3000Y9000A2\n"
              "M16\n");
    CHECK(r.ok);
    CHECK_EQ(r.layer->prims.len, 3);
    CHECK(NEAR(prim(&r, 0)->a.x, -1.5) && NEAR(prim(&r, 0)->a.y, 2.5));
    CHECK(NEAR(prim(&r, 1)->a.x, -1.5) && NEAR(prim(&r, 1)->b.x, 3));
    CHECK(NEAR(prim(&r, 2)->b.y, 9));
    done(&r);
}

TEST(pcb_kicad_rounds_by_the_shorter_side_and_slots_along_the_longer) {
    Read r = kicad(KICAD("(footprint \"X\" (layer \"F.Cu\") (at 0 0)"
                         " (pad \"1\" thru_hole roundrect (at 0 0) (size 2 1) (drill oval 0.4 1.2)"
                         "  (layers \"F.Cu\") (roundrect_rratio 0.25)))"));
    CHECK(r.ok);
    r.layer = pcb_layer_find(r.board, S("F.Cu"));
    CHECK(ABOUT(poly_area(r.layer, prim(&r, 0)), 2 - (4 - M_PI) * 0.0625, 0.005));
    const PcbLayer *holes = named(&r, "Holes");
    CHECK_EQ(holes->prims.len, 1);
    if (holes->prims.len) {
        const PcbPrim *slot = &holes->prims.items[0];
        CHECK(NEAR(slot->a.x, 0) && NEAR(slot->a.y, 0.4) && NEAR(slot->b.y, -0.4));
        CHECK(NEAR(slot->r, 0.2));
    }
    done(&r);
}

TEST(pcb_render_draws_an_island_inside_a_cutout_and_a_long_pad_s_hole) {
    // Three squares one inside the other: board, cutout, board again.
    Read r = gerber("%TF.FileFunction,Profile,NP*%" HEAD
                    "G36*X0Y0D02*X60000Y0D01*X60000Y60000D01*X0Y60000D01*X0Y0D01*G37*"
                    "G36*X10000Y10000D02*X50000Y10000D01*X50000Y50000D01*X10000Y50000D01*"
                    "X10000Y10000D01*G37*"
                    "G36*X20000Y20000D02*X40000Y20000D01*X40000Y40000D01*X20000Y40000D01*"
                    "X20000Y20000D01*G37*");
    PcbView view = {.x = 0, .y = -6, .scale = 10, .width = 60, .height = 60};
    u8 *px = calloc(60 * 60, 1);
    CHECK(pcb_render_layer(&r.board->substrate, &view, px));
    CHECK_EQ(px[5 * 60 + 5], 255);
    CHECK_EQ(px[15 * 60 + 15], 0);
    CHECK_EQ(px[30 * 60 + 30], 255);
    free(px);
    done(&r);
    // An obround 3 x 1 with a hole of 0.4: all of it is drawn, less the hole.
    r = gerber(HEAD "%ADD10O,3X1X0.4*%D10*X25000Y-10000D03*");
    Picture p = cover(&r, view_of(0, 0, 20, 100, 40));
    CHECK(ABOUT(total(&p), (2 + M_PI * 0.25 - M_PI * 0.04) * 400, 12));
    CHECK_EQ(at(&p, 50, 20), 0);
    CHECK_EQ(at(&p, 25, 20), 255);
    CHECK_EQ(at(&p, 75, 20), 255);
    free(p.px);
    done(&r);
}
