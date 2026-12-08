#include "text/patch.h"

void patch_add(Patch *p, u32 start, u32 old_len, u32 new_len) {
    u32 end = start + old_len;
    // Hunks [i, j) touch the changed range and are absorbed by it.
    usize lo = 0, hi = p->len;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        if (p->items[mid].new_end < start)
            lo = mid + 1;
        else
            hi = mid;
    }
    usize i = lo, j = lo;
    while (j < p->len && p->items[j].new_start <= end) j++;

    Hunk h = {0};
    if (i == j) {
        u32 shift_new = i ? p->items[i - 1].new_end : 0,
            shift_old = i ? p->items[i - 1].old_end : 0;
        h = (Hunk){start - shift_new + shift_old, end - shift_new + shift_old, start, end};
        array_reserve(p, p->len + 1);
        memmove(p->items + i + 1, p->items + i, (p->len - i) * sizeof(Hunk));
        p->len++;
    } else {
        h = p->items[i];
        Hunk last = p->items[j - 1];
        h.old_end = last.old_end;
        h.new_end = last.new_end;
        if (start < h.new_start) {
            h.old_start -= h.new_start - start;
            h.new_start = start;
        }
        if (end > h.new_end) {
            h.old_end += end - h.new_end;
            h.new_end = end;
        }
        memmove(p->items + i + 1, p->items + j, (p->len - j) * sizeof(Hunk));
        p->len -= j - i - 1;
    }
    h.new_end = h.new_end - old_len + new_len;
    p->items[i] = h;
    for (usize k = i + 1; k < p->len; k++) {
        p->items[k].new_start = p->items[k].new_start - old_len + new_len;
        p->items[k].new_end = p->items[k].new_end - old_len + new_len;
    }
}
