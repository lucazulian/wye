// Excellon: the holes of a board, as a drill machine reads them. A header (M48 to %) names
// the tools and their diameters, "T01C0.8"; the body chooses a tool and gives a line for each
// hole, "X12.5Y7". A slot is a hole drawn from one point to another: "X1Y1G85X2Y1", or a
// routed move with the tool down (M15, G01, M16).
//
// The dialect varies with the program that wrote the file. Coordinates with a decimal point
// are taken as written. Without one, the digits are placed by the header's declaration (LZ:
// the leading zeros are there, TZ: the trailing ones) and its "00.0000" pattern, or by the
// usual 2.4 digits in inches and 3.3 in millimetres.
#include "pcb/pcb.h"

#include <math.h>

#define MM_PER_INCH 25.4
#define MAX_TOOLS 1000
#define MAX_REPEAT 10000

typedef struct Drill {
    PcbBoard *board;
    PcbLayer *layer;
    Arena *arena;
    Str error;
    bool failed;
    f64 unit;
    bool leading_kept; // LZ: digits start at the most significant place
    int int_digits, dec_digits;
    bool digits_set;
    bool incremental;
    f64 tools[MAX_TOOLS]; // diameters in millimetres, 0 when not defined
    u32 tool;
    PcbPoint at;
    bool routing, down;
    usize hits;
} Drill;

static bool fail(Drill *d, const char *message) {
    if (!d->failed) {
        d->failed = true;
        d->error = str_dup(d->arena, str_from_cstr(message));
    }
    return false;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_number_char(char c) {
    return is_digit(c) || c == '.' || c == '-' || c == '+';
}

static void set_unit(Drill *d, bool metric) {
    d->unit = metric ? 1 : MM_PER_INCH;
    if (!d->digits_set) {
        d->int_digits = metric ? 3 : 2;
        d->dec_digits = metric ? 3 : 4;
    }
}

// "000.000" after a unit: the digits before and after the point.
static void digit_pattern(Drill *d, Str s) {
    usize dot = str_find_char(s, '.');
    if (dot == STR_NPOS || !dot || dot + 1 >= s.len) return;
    for (usize i = 0; i < s.len; i++)
        if (i != dot && s.ptr[i] != '0') return;
    d->int_digits = (int)MIN(dot, 9);
    d->dec_digits = (int)MIN(s.len - dot - 1, 9);
    d->digits_set = true;
}

static bool coordinate(Drill *d, Str digits, f64 *out) {
    if (str_find_char(digits, '.') != STR_NPOS) {
        if (!pcb_number(digits, out)) return false;
        *out *= d->unit;
        return true;
    }
    bool negative = false;
    usize i = 0;
    if (i < digits.len && (digits.ptr[i] == '-' || digits.ptr[i] == '+'))
        negative = digits.ptr[i++] == '-';
    usize count = digits.len - i;
    if (!count || count > 15) return false;
    f64 value = 0;
    for (; i < digits.len; i++) {
        if (!is_digit(digits.ptr[i])) return false;
        value = value * 10 + (digits.ptr[i] - '0');
    }
    if (d->leading_kept)
        value /= pow(10, (int)count - d->int_digits);
    else
        value /= pow(10, d->dec_digits);
    *out = (negative ? -value : value) * d->unit;
    return true;
}

// A header line or a comment that says how the numbers are written.
static void declaration(Drill *d, Str line) {
    usize at = 0;
    bool first = true;
    while (at <= line.len) {
        usize comma = at;
        while (comma < line.len && line.ptr[comma] != ',') comma++;
        Str part = str_trim(str_sub(line, at, comma));
        at = comma + 1;
        if (first && (str_eq(part, S("METRIC")) || str_eq(part, S("M71"))))
            set_unit(d, true);
        else if (first && (str_eq(part, S("INCH")) || str_eq(part, S("M72"))))
            set_unit(d, false);
        else if (str_eq(part, S("LZ")))
            d->leading_kept = true;
        else if (str_eq(part, S("TZ")))
            d->leading_kept = false;
        else if (!first)
            digit_pattern(d, part);
        first = false;
    }
}

// "T01C0.8", with feeds and speeds some programs add between: "T01F00S00C0.8".
static bool tool_line(Drill *d, Str line) {
    usize i = 1;
    u32 number = 0;
    while (i < line.len && is_digit(line.ptr[i]) && number < 100000)
        number = number * 10 + (u32)(line.ptr[i++] - '0');
    f64 diameter = -1;
    while (i < line.len) {
        char c = line.ptr[i++];
        usize from = i;
        while (i < line.len && is_number_char(line.ptr[i])) i++;
        if (c == 'C' && !pcb_number(str_sub(line, from, i), &diameter))
            return fail(d, "a tool's diameter is not a number");
    }
    if (number >= MAX_TOOLS) return fail(d, "a tool's number is too large");
    if (diameter >= 0) {
        diameter *= d->unit;
        if (!isfinite(diameter) || diameter > PCB_MAX_COORD)
            return fail(d, "a tool's diameter is out of range");
        d->tools[number] = diameter;
    }
    d->tool = number;
    return true;
}

static bool hole(Drill *d, PcbPoint from, PcbPoint to) {
    f64 diameter = d->tools[d->tool];
    if (!(diameter > 0)) return fail(d, "a hole before any tool is chosen");
    bool ok = from.x == to.x && from.y == to.y
                  ? pcb_add_circle(d->board, d->layer, to, diameter / 2, false)
                  : pcb_add_stroke(d->board, d->layer, from, to, diameter, false);
    d->hits++;
    return ok || fail(d, "a coordinate is out of range or the board is too large");
}

static bool body_line(Drill *d, Str line) {
    usize i = 0;
    bool slot = false, moved = false;
    PcbPoint first = d->at, to = d->at, given = {0, 0};
    int g = -1;
    f64 repeat = 0;
    while (i < line.len) {
        char c = line.ptr[i++];
        if (c == ' ' || c == '\t') continue;
        usize from = i;
        while (i < line.len && is_number_char(line.ptr[i])) i++;
        Str digits = str_sub(line, from, i);
        f64 v = 0;
        switch (c) {
        case 'X':
        case 'Y':
            if (!coordinate(d, digits, &v)) return fail(d, "a coordinate cannot be read");
            if (c == 'X') {
                given.x = v;
                to.x = d->incremental ? to.x + v : v;
            } else {
                given.y = v;
                to.y = d->incremental ? to.y + v : v;
            }
            moved = true;
            break;
        case 'G':
            if (!pcb_number(digits, &v)) return fail(d, "a G code has no number");
            g = (int)CLAMP(v, 0, 1000);
            if (g == 85) {
                // The slot starts where the line has got to and ends at what follows.
                first = to;
                slot = true;
            }
            if (g == 90) d->incremental = false;
            if (g == 91) d->incremental = true;
            if (g == 0 || g == 1 || g == 2 || g == 3) d->routing = true;
            if (g == 5) d->routing = false;
            break; // mutate: ignore (falling into M matters for G15 to G17 only, which are not
                   // codes)
        case 'M':
            if (!pcb_number(digits, &v)) return fail(d, "an M code has no number");
            if (v == 15) d->down = true;
            if (v == 16 || v == 17) d->down = false;
            break;
        case 'R':
            if (!pcb_number(digits, &repeat) || !(repeat >= 1 && repeat <= MAX_REPEAT))
                return fail(d, "a repeat count cannot be read");
            break;
        case 'T':
            return tool_line(d, str_sub(line, i - digits.len - 1, line.len));
        case 'A':
        case 'I':
        case 'J':
        case 'F':
        case 'S':
        case 'B':
        case 'C':
        case 'H':
        case 'Z':
            break; // an arc's radius or centre, feeds, speeds, depths: not drawn
        default:
            return fail(d, "a line is not Excellon");
        }
    }
    if (!isfinite(to.x) || !isfinite(to.y) || fabs(to.x) > PCB_MAX_COORD ||
        fabs(to.y) > PCB_MAX_COORD)
        return fail(d, "a coordinate is out of range");
    bool ok = true;
    if (repeat >= 1) {
        // "R3X1Y0": three more holes, each a step further.
        PcbPoint step = given, p = d->at;
        for (u32 n = 0; ok && n < (u32)repeat; n++) {
            p.x += step.x;
            p.y += step.y;
            if (fabs(p.x) > PCB_MAX_COORD || fabs(p.y) > PCB_MAX_COORD)
                return fail(d, "a coordinate is out of range");
            ok = hole(d, p, p);
        }
        d->at = p;
        return ok;
    }
    if (slot) {
        ok = hole(d, first, to);
    } else if (d->routing) {
        // A move with the tool down cuts; G00 only goes there.
        if (moved && d->down && g != 0) ok = hole(d, d->at, to);
    } else if (moved) {
        ok = hole(d, to, to);
    }
    d->at = to;
    return ok;
}

bool excellon_read(PcbBoard *board, Str text, Str name, Arena *arena, Str *error) {
    Drill *d = arena_alloc(arena, Drill);
    d->board = board;
    d->arena = arena;
    d->layer = pcb_layer_add(board, name, PCB_DRILL, PCB_BOTH);
    set_unit(d, false);
    if (!d->layer) fail(d, "the board has too many layers");
    bool header = false, ended = false;
    usize at = 0, lines = 0;
    while (!d->failed && !ended && at < text.len) {
        usize end = at;
        while (end < text.len && text.ptr[end] != '\n') end++;
        Str line = str_trim(str_sub(text, at, end));
        at = end + 1;
        if (!line.len) continue;
        lines++;
        if (line.ptr[0] == ';') {
            // Some programs say the format in a comment: ";FILE_FORMAT=4:4".
            usize eq = str_find(line, S("FILE_FORMAT="));
            if (eq != STR_NPOS && eq + 15 <= line.len && is_digit(line.ptr[eq + 12]) &&
                line.ptr[eq + 13] == ':' && is_digit(line.ptr[eq + 14])) {
                d->int_digits = line.ptr[eq + 12] - '0';
                d->dec_digits = line.ptr[eq + 14] - '0';
                d->digits_set = true;
            }
            continue;
        }
        if (str_eq(line, S("M48"))) {
            header = true;
        } else if (str_eq(line, S("%")) || str_eq(line, S("M95"))) {
            header = false;
        } else if (str_eq(line, S("M30")) || str_eq(line, S("M00"))) {
            ended = true;
        } else if (str_starts_with(line, S("METRIC")) || str_starts_with(line, S("INCH")) ||
                   str_eq(line, S("M71")) || str_eq(line, S("M72"))) {
            declaration(d, line);
        } else if (header && line.ptr[0] != 'T') {
            continue; // FMAT, ICI, VER, DETECT... say nothing about the picture
        } else if (line.ptr[0] == 'T') {
            tool_line(d, line);
        } else {
            body_line(d, line);
        }
    }
    if (!d->failed && !lines) fail(d, "the file is empty");
    if (d->failed && error) *error = d->error;
    return !d->failed;
}
