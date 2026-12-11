#include "telemetry/memory.h"

#include <stdlib.h>
#include <string.h>

static int by_bytes(const void *x, const void *y) {
    const MemoryPart *a = x, *b = y;
    if (a->bytes != b->bytes) return a->bytes > b->bytes ? -1 : 1; // mutate: ignore (they differ)
    if (a->group != b->group)
        return a->group < b->group ? -1 : 1; // mutate: ignore (they differ; qsort picks the order)
    return strcmp(a->name, b->name);
}

u32 memory_parts(const MemoryPart *parts, u32 count, u64 footprint, MemoryPart *out, u32 cap) {
    MemoryPart all[MEMORY_PARTS_MAX + 1];
    u32 n = 0;
    u64 wye = 0;
    for (u32 i = 0; i < count && n < MEMORY_PARTS_MAX; i++) {
        if (!parts[i].bytes) continue;
        all[n++] = parts[i];
        if (parts[i].group == MEMORY_WYE) wye += parts[i].bytes;
    }
    if (footprint > wye) {
        all[n] = (MemoryPart){.group = MEMORY_WYE, .bytes = footprint - wye, .estimated = true};
        memcpy(all[n++].name, "Other", sizeof "Other");
    }
    qsort(all, n, sizeof *all, by_bytes);
    n = MIN(n, cap);
    memcpy(out, all, n * sizeof *out);
    return n;
}
