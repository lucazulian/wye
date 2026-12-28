// workspace/coverage: which lines the tests ran, read from the reports coverage tools write:
// LCOV tracefiles (llvm-cov, gcov/lcov/gcovr, coverage.py, cargo llvm-cov, JavaScript tools),
// Cobertura XML (coverage.py, gcovr, JVM and .NET tools) and Go cover profiles
// (`go test -coverprofile`). Wye measures nothing itself.
//
// A report is input from anything in the project, so it is read as hostile: malformed input
// fails with a message, never asserts; files, lines and names are bounded.
//
// The flow: a report is parsed (coverage_parse) into files of line and branch records; each
// file's path is resolved to a file of the project (coverage_resolve) and the reports are
// merged (coverage_merge) into one set, which gives totals per file and per folder
// (coverage_summary) and, against a diff, the coverage of the changed lines
// (coverage_changed_lines). A file of the set applied to an open buffer becomes marks anchored
// in it (CoverageMarks), which follow later edits.
#ifndef WYE_COVERAGE_H
#define WYE_COVERAGE_H

#include "base/arena.h"
#include "base/array.h"
#include "base/str.h"
#include "text/buffer.h"

#define COVERAGE_MAX_FILES 100000
#define COVERAGE_MAX_LINE 10000000u    // a line number past this is malformed
#define COVERAGE_MAX_BRANCHES 1000000u // of one file
#define COVERAGE_NAME_MAX 512          // bytes kept of a path or a name

typedef enum CoverageFormat {
    COVERAGE_FORMAT_NONE,
    COVERAGE_FORMAT_LCOV,
    COVERAGE_FORMAT_COBERTURA,
    COVERAGE_FORMAT_GO,
} CoverageFormat;

// One executable line. branches and taken come from the file's branch records.
typedef struct CoverageLine {
    u32 line; // from 1
    u32 branches, taken;
    u64 hits;
} CoverageLine;

// One way out of a line's branch: its place among the line's branches is its index, by which
// reports are merged.
typedef struct CoverageBranch {
    u32 line, index;
    u64 hits;
    Str name; // as the report names it ("0", "jump to line 12"); "" when it does not
} CoverageBranch;

typedef struct CoverageFunction {
    Str name;
    u32 line; // 0 when not known
    u64 hits;
} CoverageFunction;

typedef struct CoverageFile {
    Str path; // as the report names it, until resolved; then relative to the project
    Array(CoverageLine) lines;      // by line, each once
    Array(CoverageBranch) branches; // by line, then index
    Array(CoverageFunction) functions;
} CoverageFile;

typedef struct CoverageReport {
    Arena *arena;              // the strings
    Array(CoverageFile) files; // by path, each once
    Array(Str) roots;          // Cobertura's <source> folders, where its paths start
    CoverageFormat format;
} CoverageReport;

typedef struct CoverageTotals {
    u64 lines, covered; // executable lines, and those that ran
    u64 branches, taken;
    u64 partial; // lines that ran with a branch not taken
} CoverageTotals;

void coverage_report_init(CoverageReport *r);
void coverage_report_free(CoverageReport *r);

// The format of a report's text, from its content: "mode:" (Go), "<coverage" (Cobertura) or
// LCOV's records; COVERAGE_FORMAT_NONE for anything else.
CoverageFormat coverage_detect(Str text);
// "lcov", "cobertura", "go"; "" for none.
const char *coverage_format_name(CoverageFormat f);

// Each appends the files of a report to an empty `r`. False, with a message allocated in
// r->arena, when the text is not such a report; the files read before the fault are dropped.
bool coverage_parse_lcov(Str text, CoverageReport *r, Str *error);
bool coverage_parse_cobertura(Str text, CoverageReport *r, Str *error);
bool coverage_parse_go(Str text, CoverageReport *r, Str *error);
// Detects the format, then parses.
bool coverage_parse(Str text, CoverageReport *r, Str *error);

// Adds every file of `from` to `into`: hits add up (saturating), a line is covered when any
// report covered it, branches are merged by line and index, functions by name.
void coverage_merge(CoverageReport *into, const CoverageReport *from);
// The report as an LCOV tracefile, which coverage_parse_lcov reads back to the same records.
Str coverage_write_lcov(const CoverageReport *r, Arena *arena);

// The file a path of the set names; NULL when it has none.
const CoverageFile *coverage_find(const CoverageReport *r, Str path);
// The record of a line of a file; NULL when the report says nothing of it.
const CoverageLine *coverage_line(const CoverageFile *f, u32 line);
// Whether a line counts as partial: it ran, and a branch of it did not.
bool coverage_line_partial(const CoverageLine *l);

// Where report paths are looked for (coverage_resolve).
typedef struct CoveragePaths {
    Str root;       // the project's folder, absolute, without a final slash
    Str report_dir; // the folder of the report, absolute
    const Str *roots;
    u32 root_count; // Cobertura's sources: absolute, or relative to the report's folder
    const Str *map; // path_map: map[2 * i] is a prefix replaced by map[2 * i + 1]
    u32 map_count;
    const Str *files; // the project's files, relative to root, for suffix matching
    u32 file_count;
    // Whether a file exists at an absolute path.
    bool (*exists)(void *user, Str path);
    void *user;
} CoveragePaths;

// The project file a report's path names, relative to the root, tried in this order: the path
// as it is when inside the project; relative to the report's folder, to Cobertura's sources,
// then to the project; through the path map; by the longest suffix that ends exactly one of
// the project's files. False when none gives a file of the project (or a suffix is ambiguous).
bool coverage_resolve(const CoveragePaths *p, Str path, Arena *arena, Str *out);

// Totals of a file, of every folder above the files and of the whole set ("" path).
typedef struct CoverageSummaryRow {
    Str path; // relative to the project; "" for the whole set
    bool folder;
    CoverageTotals totals;
} CoverageSummaryRow;
typedef Array(CoverageSummaryRow) CoverageSummary;

CoverageTotals coverage_file_totals(const CoverageFile *f);
// Every file and folder of the set, folders computed over their lines (not as averages of their
// files), by path; the paths are r's. The first row is the whole set.
void coverage_summary(const CoverageReport *r, CoverageSummary *out);
// The row of a path; NULL when it has none.
const CoverageSummaryRow *coverage_summary_find(const CoverageSummary *s, Str path);
// Percent of lines covered, 0..100; -1 when there is no executable line.
f64 coverage_percent(CoverageTotals t);

// The coverage of the lines a change added or modified (`changed`, from 1, in any order):
// totals over those the report knows, and the uncovered or partial ones in `missed`, by line.
CoverageTotals coverage_changed_lines(const CoverageFile *f, const u32 *changed, u32 count,
                                      U32Array *missed);

// --- marks in a buffer ---------------------------------------------------------------------

typedef enum CoverageMarkKind {
    COVERAGE_MARK_NONE,
    COVERAGE_MARK_COVERED,
    COVERAGE_MARK_UNCOVERED,
    COVERAGE_MARK_PARTIAL,
} CoverageMarkKind;

typedef struct CoverageMark {
    Anchor at;         // the start of the line
    u64 hash;          // of the line's text when the mark was made
    u32 row;           // from 0, as of the last refresh
    CoverageLine line; // the record, its line number as the report gave it
} CoverageMark;

typedef struct CoverageMarks {
    const Buffer *buf;         // NULL: none
    Array(CoverageMark) items; // by row, each row once
    usize ops;                 // the buffer's operations at the last refresh
} CoverageMarks;

// The records of a file become marks at the starts of their lines in the buffer; lines past
// its end are left out.
void coverage_marks_attach(CoverageMarks *m, const Buffer *buf, const CoverageFile *f);
// Brings the rows up to date after edits: a mark whose line's text changed, or that is no
// longer at the start of a line, is dropped, since that line is not the one that ran.
void coverage_marks_refresh(CoverageMarks *m);
void coverage_marks_free(CoverageMarks *m);
// The mark of a row (after a refresh); NULL when it has none.
const CoverageMark *coverage_marks_on_row(const CoverageMarks *m, u32 row);
CoverageMarkKind coverage_mark_kind(const CoverageLine *l, bool branches);
// The first marked row after (step 1) or before (step -1) `row` that is uncovered or partial,
// going round at the end. False when there is none.
bool coverage_marks_step(const CoverageMarks *m, u32 row, int step, bool branches, u32 *out);

#endif
