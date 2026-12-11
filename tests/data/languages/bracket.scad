// A wall bracket.
include <BOSL2/std.scad>

width = 40; // [10:100]
holes = true;

/* The plate, with its holes. */
module plate(w = width, h = 3) {
    difference() {
        cube([w, 20, h]);
        if (holes)
            for (x = [5, w - 5])
                translate([x, 10, -1]) cylinder(d = 4, h = h + 2, $fn = 32);
    }
}

function half(v) = v / 2;

plate();
echo("half", half(width));
