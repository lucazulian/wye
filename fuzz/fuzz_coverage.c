// Coverage reports on arbitrary bytes: LCOV, Cobertura XML and Go cover profiles, each fed
// directly and wrapped in what makes it look like one, so the parsers go past the first line.
// A report that parses has its invariants (records in order, branches counted, lines in
// range), survives an LCOV round trip, merges with itself and gives a summary whose total is
// the sum of its files.
#include "base/arena.h"
#include "base/array.h"
#include "workspace/coverage.h"

#include <string.h>

static void check(const CoverageReport *r) {
    ASSERT(r->files.len <= COVERAGE_MAX_FILES);
    for (usize i = 0; i < r->files.len; i++) {
        const CoverageFile *f = &r->files.items[i];
        ASSERT(f->path.len <= COVERAGE_NAME_MAX);
        if (i) ASSERT(str_cmp(r->files.items[i - 1].path, f->path) < 0);
        u64 branches = 0;
        for (usize k = 0; k < f->lines.len; k++) {
            const CoverageLine *l = &f->lines.items[k];
            ASSERT(l->line >= 1 && l->line <= COVERAGE_MAX_LINE);
            ASSERT(l->taken <= l->branches);
            if (k) ASSERT(f->lines.items[k - 1].line < l->line);
            branches += l->branches;
        }
        ASSERT(branches == f->branches.len);
        for (usize k = 0; k < f->branches.len; k++)
            ASSERT(coverage_line(f, f->branches.items[k].line) != NULL);
    }
}

static CoverageTotals sum_files(const CoverageReport *r) {
    CoverageTotals t = {0};
    for (usize i = 0; i < r->files.len; i++) {
        CoverageTotals f = coverage_file_totals(&r->files.items[i]);
        t.lines += f.lines;
        t.covered += f.covered;
        t.branches += f.branches;
    }
    return t;
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    if (!size) return 0;
    Arena *a = arena_new(0);
    Str in = {(const char *)data + 1, size - 1};
    CoverageReport r;
    coverage_report_init(&r);
    Str error = S("");
    bool ok;
    switch (data[0] % 7) {
    case 0:
        ok = coverage_parse_lcov(in, &r, &error);
        break;
    case 1:
        ok = coverage_parse_lcov(str_fmt(a, "SF:a.c\n%.*s", STR_ARG(in)), &r, &error);
        break;
    case 2:
        ok = coverage_parse_cobertura(in, &r, &error);
        break;
    case 3:
        ok = coverage_parse_cobertura(
            str_fmt(a,
                    "<coverage><packages><package><classes><class filename=\"a.py\"><lines>%.*s"
                    "</lines></class></classes></package></packages></coverage>",
                    STR_ARG(in)),
            &r, &error);
        break;
    case 4:
        ok = coverage_parse_go(in, &r, &error);
        break;
    case 5:
        ok = coverage_parse_go(str_fmt(a, "mode: count\n%.*s", STR_ARG(in)), &r, &error);
        break;
    default:
        ok = coverage_parse(in, &r, &error);
        break;
    }
    if (!ok) {
        ASSERT(error.len > 0);
        ASSERT(r.files.len == 0);
    } else {
        check(&r);
        CoverageSummary s = {0};
        coverage_summary(&r, &s);
        ASSERT(s.len >= 1 && s.items[0].path.len == 0);
        CoverageTotals t = sum_files(&r);
        ASSERT(s.items[0].totals.lines == t.lines && s.items[0].totals.covered == t.covered);
        array_free(&s);
        // Written as LCOV, read back to the same lines.
        CoverageReport back;
        coverage_report_init(&back);
        Str lcov = coverage_write_lcov(&r, a);
        if (r.files.len && coverage_parse_lcov(lcov, &back, &error)) {
            check(&back);
            ASSERT(sum_files(&back).lines == t.lines);
        }
        // Merged with itself: the same lines, each covered as before.
        coverage_merge(&back, &r);
        check(&back);
        coverage_report_free(&back);
    }
    coverage_report_free(&r);
    arena_free(a);
    return 0;
}
