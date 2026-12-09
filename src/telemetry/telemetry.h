// telemetry: what the editor measures about itself, and what goes wrong in it.
// Nothing here leaves the machine.
//
// Two switches, from the settings ("telemetry"):
//
//   metrics      latencies, counts and gauges, kept in memory for the session;
//   diagnostics  an event log, hangs of the main thread and crash reports, the
//                last two written to files under the data folder.
//
// Recording is safe from any thread. When a switch is off a call costs one
// atomic load and records nothing, so modules call these unconditionally:
//
//   u64 t = tel_now();                       // 0 while metrics are off
//   ... the work ...
//   tel_record_since(TEL_LSP, "clangd completion", t);
//   tel_count(TEL_PREDICT, "accepted", 1);
//   tel_event(TEL_WARN, TEL_LSP, "clangd stopped; restarting");
//
// A series is named by its group and a name of up to TEL_NAME_MAX - 1 bytes;
// the first call creates it. Names must not hold paths or file contents.
//
// tel_snapshot copies everything at once. It is also the unit of persistence:
// tel_snapshot_encode gives it a versioned JSON form and tel_snapshot_decode
// reads one back, so a later version can keep metrics across sessions.
#ifndef WYE_TELEMETRY_H
#define WYE_TELEMETRY_H

#include "base/arena.h"
#include "base/base.h"
#include "base/str.h"

#define TEL_GROUPS(X)                                                                              \
    X(EDITOR, "editor")                                                                            \
    X(APP, "app")                                                                                  \
    X(ACTION, "action")                                                                            \
    X(SYNTAX, "syntax")                                                                            \
    X(LSP, "lsp")                                                                                  \
    X(DEBUG, "debug")                                                                              \
    X(PROJECT, "project")                                                                          \
    X(SEARCH, "search")                                                                            \
    X(GIT, "git")                                                                                  \
    X(AI, "ai")                                                                                    \
    X(PREDICT, "predict")                                                                          \
    X(COLLAB, "collab")                                                                            \
    X(SYSTEM, "system")

typedef enum TelGroup {
#define X(id, name) TEL_##id,
    TEL_GROUPS(X)
#undef X
        TEL_GROUP_COUNT
} TelGroup;

typedef enum TelKind { TEL_LATENCY, TEL_COUNTER, TEL_GAUGE, TEL_KIND_COUNT } TelKind;
typedef enum TelLevel { TEL_INFO, TEL_WARN, TEL_ERROR, TEL_LEVEL_COUNT } TelLevel;

const char *tel_group_name(TelGroup g);
const char *tel_kind_name(TelKind k);
const char *tel_level_name(TelLevel l);

#define TEL_NAME_MAX 64
#define TEL_MAX_SERIES 512
#define TEL_RECENT 120 // samples kept for a chart
#define TEL_BUCKETS 64 // of a latency histogram, each 25% wider than the one before
#define TEL_MAX_EVENTS 256
#define TEL_EVENT_MAX 192

// --- switches -------------------------------------------------------------------

void tel_configure(bool metrics, bool diagnostics);
bool tel_metrics_on(void);
bool tel_diagnostics_on(void);
// Forgets every series and event (tests; a new session).
void tel_reset(void);

// --- recording ------------------------------------------------------------------

// The monotonic clock in nanoseconds, or 0 while metrics are off.
u64 tel_now(void);
// A latency from start_ns (from tel_now) to now. Nothing when start_ns is 0.
void tel_record_since(TelGroup g, const char *name, u64 start_ns);
void tel_record_ms(TelGroup g, const char *name, f64 ms);
void tel_count(TelGroup g, const char *name, i64 delta);
void tel_gauge(TelGroup g, const char *name, f64 value);
// Into the event log, while diagnostics are on. The text is cut at TEL_EVENT_MAX - 1 bytes.
void tel_event(TelLevel level, TelGroup g, const char *fmt, ...) WYE_PRINTF(3, 4);
// What the main thread is doing, for hang reports and slow frames: a static string.
void tel_set_activity(const char *what);
const char *tel_activity(void);

// --- reading --------------------------------------------------------------------

typedef struct TelSeries {
    u8 group, kind;
    char name[TEL_NAME_MAX];
    u64 count;             // samples, or for a counter the calls that changed it
    f64 sum, min, max;     // of the samples; a counter's total is in `sum`
    f64 last;              // the latest sample, the latest gauge value
    u32 buckets[TEL_BUCKETS];
    f32 recent[TEL_RECENT]; // oldest first
    u32 recent_count;
} TelSeries;

typedef struct TelEvent {
    i64 time;   // seconds since 1970
    u64 uptime; // nanoseconds since tel_reset, for ordering within a second
    u8 level, group;
    char text[TEL_EVENT_MAX];
} TelEvent;

typedef struct TelSnapshot {
    i64 started; // seconds since 1970, when the session began
    bool metrics, diagnostics;
    TelSeries *series; // sorted by group, then name
    u32 series_count;
    TelEvent *events; // oldest first
    u32 event_count;
    u64 events_dropped; // pushed out of the log by newer ones
} TelSnapshot;

TelSnapshot *tel_snapshot(Arena *arena);
// The value below which a fraction p (0..1) of a latency's samples fall, estimated from
// its histogram to within a bucket and clamped to [min, max].
f64 tel_percentile(const TelSeries *s, f64 p);
// Which bucket a latency in milliseconds goes into.
u32 tel_bucket(f64 ms);
// How many times the series and events were changed: a cheap way to know a redraw is due.
u64 tel_generation(void);

#define TEL_FORMAT_VERSION 1
// {"format": "wye-telemetry", "version": 1, "started": ..., "series": [...], "events": [...]}
Str tel_snapshot_encode(Arena *arena, const TelSnapshot *snap);
// NULL, with *error set, for anything that is not a snapshot this version can read.
// Hostile input: everything is checked and clamped.
TelSnapshot *tel_snapshot_decode(Arena *arena, Str json, Str *error);

// --- diagnostics ----------------------------------------------------------------
//
// Files in one folder (the data folder's "diagnostics"):
//   session-<pid>.lock           while a session runs; left behind when it did not end cleanly
//   crash-<pid>-<time>.txt       written by the signal handler
//   hang-<pid>-<time>.txt        written when the main thread was blocked for hang_ms
// At most TEL_KEEP_REPORTS reports are kept; older ones are removed.

#define TEL_KEEP_REPORTS 20

typedef enum TelReportKind { TEL_REPORT_CRASH, TEL_REPORT_HANG, TEL_REPORT_UNCLEAN } TelReportKind;

typedef struct TelReport {
    u8 kind; // TelReportKind
    int pid;
    i64 time; // seconds since 1970
    char path[512]; // empty for an unclean exit without a report
} TelReport;

// Starts diagnostics for this process: makes the folder, writes the lock, installs the
// crash handler and starts the watchdog. `header` begins every report (version, platform).
// hang_ms 0 turns hang reports off (and starts no thread); otherwise it is clamped to
// 100..600000.
// Earlier sessions that ended without removing their lock are returned in *previous
// (up to max), newest first; their locks are removed.
bool tel_diag_start(const char *dir, const char *header, u32 hang_ms, TelReport *previous,
                    u32 max, u32 *previous_count);
// Ends them: stops the watchdog, removes the crash handler and the lock.
void tel_diag_stop(void);
bool tel_diag_running(void);
void tel_diag_set_hang_ms(u32 hang_ms);
// The reports in dir, newest first.
u32 tel_diag_reports(const char *dir, TelReport *out, u32 max);

// The main thread, each turn of its loop: busy until it next waits for input. The watchdog
// only measures time spent busy, so an editor waiting for keys is not hung.
void tel_main_busy(void);
void tel_main_idle(void);

#endif
