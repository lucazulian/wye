// telemetry/cpu: who used the processor between two moments. A sample lists parts, each with
// the processor time it has used so far: parts of Wye (its main thread drawing, the jobs of
// its thread pool by what they are for, its other threads) and the programs it started.
// cpu_shares turns two samples into percentages of one core, as the CPU meter shows.
//
//   CpuSample now = {.at_ns = os_now_ns()};
//   cpu_sample_add(&now, CPU_WYE, "Syntax", syntax_ns);
//   cpu_sample_add(&now, CPU_PROCESS, "llama-server", llama_ns);
//   u32 n = cpu_shares(&before, &now, shares, ARRAY_LEN(shares));
#ifndef WYE_TELEMETRY_CPU_H
#define WYE_TELEMETRY_CPU_H

#include "base/base.h"

#define CPU_PARTS_MAX 48
#define CPU_NAME_MAX 48

typedef enum CpuGroup { CPU_WYE, CPU_PROCESS } CpuGroup;

typedef struct CpuPart {
    u8 group; // CpuGroup
    u64 key;  // within its group: a process's id, or the hash of a part's name
    char name[CPU_NAME_MAX];
    u64 cpu_ns; // used so far
} CpuPart;

typedef struct CpuSample {
    u64 at_ns; // when it was taken, on a monotonic clock
    u32 count;
    CpuPart parts[CPU_PARTS_MAX];
} CpuSample;

// A part of Wye, keyed by its name. False when the sample is full.
bool cpu_sample_add(CpuSample *s, CpuGroup group, const char *name, u64 cpu_ns);
// A process, keyed by its id (a name may be shared by several).
bool cpu_sample_add_process(CpuSample *s, int pid, const char *name, u64 cpu_ns);

typedef struct CpuShare {
    u8 group;
    char name[CPU_NAME_MAX];
    f32 percent; // of one core; above 100 with several busy at once
} CpuShare;

// What each part used from before to now, as a percentage of one core, the largest first; parts
// that used nothing are left out. A part not in before is not counted yet (a process found
// running would otherwise show all it ever used), nor is one whose time went back (its id was
// taken by another process). Returns how many, at most cap; 0 when no time passed.
u32 cpu_shares(const CpuSample *before, const CpuSample *now, CpuShare *out, u32 cap);

#endif
