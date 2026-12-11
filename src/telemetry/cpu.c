#include "telemetry/cpu.h"

#include "base/str.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool add(CpuSample *s, u8 group, u64 key, const char *name, u64 cpu_ns) {
    if (s->count >= CPU_PARTS_MAX) return false;
    CpuPart *p = &s->parts[s->count++];
    *p = (CpuPart){.group = group, .key = key, .cpu_ns = cpu_ns};
    snprintf(p->name, sizeof p->name, "%s", name ? name : "");
    return true;
}

bool cpu_sample_add(CpuSample *s, CpuGroup group, const char *name, u64 cpu_ns) {
    return add(s, (u8)group, str_hash(str_from_cstr(name ? name : "")), name, cpu_ns);
}

bool cpu_sample_add_process(CpuSample *s, int pid, const char *name, u64 cpu_ns) {
    return add(s, CPU_PROCESS, (u64)(u32)pid, name, cpu_ns);
}

static int by_percent(const void *x, const void *y) {
    const CpuShare *a = x, *b = y;
    if (a->percent != b->percent)
        return a->percent > b->percent ? -1 : 1; // mutate: ignore (they differ: > is >=)
    if (a->group != b->group)
        return a->group < b->group ? -1 : 1; // mutate: ignore (they differ; qsort picks the order)
    return strcmp(a->name, b->name);
}

u32 cpu_shares(const CpuSample *before, const CpuSample *now, CpuShare *out, u32 cap) {
    if (!before || !now || now->at_ns <= before->at_ns) return 0;
    f64 wall = (f64)(now->at_ns - before->at_ns);
    // All of them, sorted, then the largest: a small cap keeps the parts that matter.
    CpuShare all[CPU_PARTS_MAX];
    u32 n = 0;
    for (u32 i = 0; i < now->count; i++) { // mutate: ignore (one past: a zeroed part, no match)
        const CpuPart *p = &now->parts[i];
        const CpuPart *was = NULL;
        for (u32 k = 0; k < before->count && !was; k++) // mutate: ignore (one past: a zeroed part)
            if (before->parts[k].group == p->group && before->parts[k].key == p->key)
                was = &before->parts[k];
        if (!was || p->cpu_ns <= was->cpu_ns) continue;
        CpuShare *s = &all[n++];
        s->group = p->group;
        memcpy(s->name, p->name, sizeof s->name);
        s->percent = (f32)((f64)(p->cpu_ns - was->cpu_ns) / wall * 100.0);
    }
    qsort(all, n, sizeof *all, by_percent);
    n = MIN(n, cap);
    memcpy(out, all, n * sizeof *out);
    return n;
}
