// A program that crashes, for `make dap`: tests/dap_check.c runs it under a
// real debugger, stops in fill, and then looks at the crash in poke.
#include <stdio.h>

typedef struct Point {
    int x, y;
} Point;

static void poke(int *p, int value) {
    *p = value; // the crash
}

static int fill(Point *pt, int count) {
    int total = 0; // break here
    for (int i = 0; i < count; i++) {
        total += i; // the loop
    }
    pt->x = total;
    poke(count > 2 ? NULL : &pt->y, total);
    return total;
}

int main(void) {
    Point pt = {1, 2};
    printf("starting\n");
    fflush(stdout);
    return fill(&pt, 3);
}
