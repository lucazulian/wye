#include "base/array.h"

void *array_grow_(void *items, usize *cap, usize need, usize elem_size) {
    if (need <= *cap) return items;
    usize new_cap = *cap ? *cap * 2 : 8;
    if (new_cap < need) new_cap = need;
    ASSERT(new_cap <= SIZE_MAX / elem_size);
    void *p = realloc(items, new_cap * elem_size);
    ASSERT(p != NULL);
    *cap = new_cap;
    return p;
}
