#include "test.h"

#include "base/arena.h"
#include "text/buffer.h"
#include "workspace/coverage.h"

#include <string.h>

// Each line of a file as "line:hits" or "line:hits:taken/branches", joined by spaces.
static Str lines_text(const CoverageFile *f, Arena *a) {
    Str out = S("");
    for (usize i = 0; f && i < f->lines.len; i++) {
        const CoverageLine *l = &f->lines.items[i];
        Str one = l->branches ? str_fmt(a, "%u:%llu:%u/%u", l->line, (unsigned long long)l->hits,
                                        l->taken, l->branches)
                              : str_fmt(a, "%u:%llu", l->line, (unsigned long long)l->hits);
        out = str_fmt(a, "%.*s%s%.*s", STR_ARG(out), i ? " " : "", STR_ARG(one));
    }
    return out;
}

static Str parsed_lines(Str text, const char *path, Arena *a) {
    CoverageReport r;
    coverage_report_init(&r);
    Str error;
    Str out = S("(failed)");
    if (coverage_parse(text, &r, &error))
        out = str_dup(a, lines_text(coverage_find(&r, str_from_cstr(path)), a));
    coverage_report_free(&r);
    return out;
}

TEST(coverage_detects_the_format_from_the_content) {
    CHECK_EQ(coverage_detect(S("TN:\nSF:a.c\n")), COVERAGE_FORMAT_LCOV);
    CHECK_EQ(coverage_detect(S("\xef\xbb\xbfSF:a.c\n")), COVERAGE_FORMAT_LCOV);
    CHECK_EQ(coverage_detect(S("<?xml version=\"1.0\"?>\n<coverage line-rate=\"1\">")),
             COVERAGE_FORMAT_COBERTURA);
    CHECK_EQ(coverage_detect(S("<testsuite/>")), COVERAGE_FORMAT_NONE);
    CHECK_EQ(coverage_detect(S("  mode: set\n")), COVERAGE_FORMAT_GO);
    CHECK_EQ(coverage_detect(S("hello")), COVERAGE_FORMAT_NONE);
    CHECK_EQ(coverage_detect(S("")), COVERAGE_FORMAT_NONE);
    CHECK_STR(str_from_cstr(coverage_format_name(COVERAGE_FORMAT_GO)), S("go"));
    CHECK_STR(str_from_cstr(coverage_format_name(COVERAGE_FORMAT_LCOV)), S("lcov"));
    CHECK_STR(str_from_cstr(coverage_format_name(COVERAGE_FORMAT_COBERTURA)), S("cobertura"));
    CHECK_STR(str_from_cstr(coverage_format_name(COVERAGE_FORMAT_NONE)), S(""));
}

TEST(coverage_lcov_lines_branches_and_functions) {
    Arena *a = arena_new(0);
    Str text = S("TN:unit\r\n"
                 "SF:/ci/src/a.c\r\n"
                 "FN:3,main\r\n"
                 "FN:10,12,helper(int, char)\r\n"
                 "FNDA:1,main\r\n"
                 "FNDA:0,helper(int, char)\r\n"
                 "FNF:2\r\nFNH:1\r\n"
                 "DA:3,1\r\n"
                 "DA:4,5,a1b2c3\r\n"
                 "DA:5,0\r\n"
                 "DA:7,-1\r\n"
                 "BRDA:4,0,0,3\r\n"
                 "BRDA:4,0,1,-\r\n"
                 "BRDA:4,e1,jump to line 12, then out,0\r\n"
                 "BRDA:9,0,0,1\r\n"
                 "LF:4\r\nLH:2\r\n"
                 "end_of_record\r\n"
                 "SF:b.c\n"
                 "DA:1,2\n"); // no end_of_record at the end
    CoverageReport r;
    coverage_report_init(&r);
    Str error = S("");
    CHECK(coverage_parse(text, &r, &error));
    CHECK_EQ(r.format, COVERAGE_FORMAT_LCOV);
    CHECK_EQ(r.files.len, 2);
    const CoverageFile *f = coverage_find(&r, S("/ci/src/a.c"));
    CHECK(f != NULL);
    // Line 9's branch has no DA record: dropped. -1 counts as not run.
    CHECK_STR(lines_text(f, a), S("3:1 4:5:1/3 5:0 7:0"));
    CHECK_EQ(f->branches.len, 3);
    CHECK_STR(f->branches.items[2].name, S("jump to line 12, then out"));
    CHECK_EQ(f->branches.items[2].index, 2);
    CHECK_EQ(f->functions.len, 2);
    CHECK_STR(f->functions.items[0].name, S("helper(int, char)"));
    CHECK_EQ(f->functions.items[0].line, 10);
    CHECK_EQ(f->functions.items[1].hits, 1);
    CHECK(coverage_line_partial(coverage_line(f, 4)));
    CHECK(!coverage_line_partial(coverage_line(f, 3)));
    CHECK(coverage_line(f, 6) == NULL);
    CHECK_STR(lines_text(coverage_find(&r, S("b.c")), a), S("1:2"));
    coverage_report_free(&r);
    arena_free(a);
}

TEST(coverage_lcov_repeated_files_add_up) {
    Arena *a = arena_new(0);
    CHECK_STR(parsed_lines(S("SF:h.h\nDA:1,1\nDA:2,0\nend_of_record\n"
                             "SF:h.h\nDA:2,3\nDA:1,1\nend_of_record\n"),
                           "h.h", a),
              S("1:2 2:3"));
    arena_free(a);
}

TEST(coverage_lcov_malformed_fails_with_a_message) {
    const char *bad[] = {
        "DA:1,1\n",                  // outside SF
        "SF:a.c\nDA:x,1\n",          // no line number
        "SF:a.c\nDA:0,1\n",          // line 0
        "SF:a.c\nDA:1\n",            // no count
        "SF:a.c\nDA:1,many\n",       // not a number
        "SF:a.c\nBRDA:1,0\n",        // too short
        "SF:a.c\nBRDA:1,0,0,x\n",    // a count that is not one
        "SF:a.c\nFN:1,\n",           // no name
        "SF:a.c\nFNDA:x,f\n",        // no count
        "SF:\n",                     // no path
        "TN:\n",                     // no file
        "SF:a.c\nDA:99999999999,1\n" // past the largest line
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CoverageReport r;
        coverage_report_init(&r);
        Str error = S("");
        CHECK(!coverage_parse_lcov(str_from_cstr(bad[i]), &r, &error));
        CHECK(error.len > 0);
        CHECK_EQ(r.files.len, 0);
        coverage_report_free(&r);
    }
    CoverageReport r;
    coverage_report_init(&r);
    Str error = S("");
    CHECK(!coverage_parse(S("SF:a.c\nDA:1,1\nDA:x,2\n"), &r, &error));
    CHECK(str_find(error, S("line 3")) != STR_NPOS);
    CHECK(!coverage_parse(S("what is this"), &r, &error));
    CHECK(str_find(error, S("not a coverage report")) != STR_NPOS);
    coverage_report_free(&r);
}

TEST(coverage_lcov_counts_saturate) {
    Arena *a = arena_new(0);
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:1,99999999999999999999999\nDA:1,5\n"), "a.c", a),
              S("1:18446744073709551615"));
    arena_free(a);
}

static const char k_cobertura[] =
    "<?xml version=\"1.0\" ?>\n"
    "<!DOCTYPE coverage SYSTEM \"http://cobertura.sourceforge.net/xml/coverage-04.dtd\">\n"
    "<coverage version=\"7.4\" line-rate=\"0.5\" branch-rate=\"0.5\">\n"
    "  <sources>\n    <source>/home/ci/work/src</source>\n    <source>lib</source>\n"
    "  </sources>\n"
    "  <packages>\n"
    "    <package name=\"app\">\n"
    "      <classes>\n"
    "        <class name=\"a.py\" filename=\"app/a.py\">\n"
    "          <methods>\n"
    "            <method name=\"run\" signature=\"()\">\n"
    "              <lines><line number=\"2\" hits=\"4\"/><line number=\"3\" hits=\"4\"/></lines>\n"
    "            </method>\n"
    "          </methods>\n"
    "          <lines>\n"
    "            <line number=\"1\" hits=\"1\"/>\n"
    "            <line number=\"2\" hits=\"4\" branch=\"true\" condition-coverage=\"50% (1/2)\">\n"
    "              <conditions><condition number=\"0\" type=\"jump\" "
    "coverage=\"50%\"/></conditions>\n"
    "            </line>\n"
    "            <line number=\"3\" hits=\"0\"/>\n"
    "          </lines>\n"
    "        </class>\n"
    "      </classes>\n"
    "    </package>\n"
    "    <package name=\"util\">\n"
    "      <classes>\n"
    "        <class name=\"u\" filename=\"util/u.py\"><lines>"
    "<line number=\"7\" hits=\"2\" branch=\"true\" condition-coverage=\"100% (2/2)\"/>"
    "</lines></class>\n"
    "        <class name=\"a2\" filename=\"app/a.py\"><lines><line number=\"9\" hits=\"1\"/>"
    "</lines></class>\n"
    "      </classes>\n"
    "    </package>\n"
    "  </packages>\n"
    "</coverage>\n";

TEST(coverage_cobertura_lines_conditions_and_sources) {
    Arena *a = arena_new(0);
    CoverageReport r;
    coverage_report_init(&r);
    Str error = S("");
    CHECK(coverage_parse(str_from_cstr(k_cobertura), &r, &error));
    CHECK_EQ(r.format, COVERAGE_FORMAT_COBERTURA);
    CHECK_EQ(r.roots.len, 2);
    CHECK_STR(r.roots.items[0], S("/home/ci/work/src"));
    CHECK_STR(r.roots.items[1], S("lib"));
    CHECK_EQ(r.files.len, 2);
    // The method's lines repeat the class's and are not counted twice; two classes of one file
    // are one file.
    const CoverageFile *f = coverage_find(&r, S("app/a.py"));
    CHECK_STR(lines_text(f, a), S("1:1 2:4:1/2 3:0 9:1"));
    CHECK_EQ(f->functions.len, 1);
    CHECK_STR(f->functions.items[0].name, S("run"));
    CHECK_EQ(f->functions.items[0].line, 2);
    CHECK_EQ(f->functions.items[0].hits, 4);
    CHECK_STR(lines_text(coverage_find(&r, S("util/u.py")), a), S("7:2:2/2"));
    coverage_report_free(&r);
    arena_free(a);
}

TEST(coverage_cobertura_malformed_fails) {
    const char *bad[] = {
        "<report></report>",
        "<coverage><packages><package><classes><class><lines/></class></classes></package>"
        "</packages></coverage>",
        "<coverage><class filename=\"a\"><lines><line hits=\"1\"/></lines></class></coverage>",
        "<coverage><class filename=\"a\"><lines><line number=\"1\" hits=\"x\"/></lines></class>"
        "</coverage>",
        "<coverage><class filename=\"a\">",
        "<coverage><a></b></coverage>",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CoverageReport r;
        coverage_report_init(&r);
        Str error = S("");
        CHECK(!coverage_parse_cobertura(str_from_cstr(bad[i]), &r, &error));
        CHECK(error.len > 0);
        CHECK_EQ(r.files.len, 0);
        coverage_report_free(&r);
    }
}

TEST(coverage_go_profiles_in_every_mode) {
    Arena *a = arena_new(0);
    // Blocks over several lines; line 12 is in two blocks, one that ran and one that did not.
    Str count = S("mode: count\n"
                  "example.com/m/a.go:10.20,12.3 2 5\n"
                  "example.com/m/a.go:12.3,14.2 1 0\n"
                  "example.com/m/b.go:3.1,3.10 1 1\n");
    CHECK_STR(parsed_lines(count, "example.com/m/a.go", a), S("10:5 11:5 12:5 13:0 14:0"));
    CHECK_STR(parsed_lines(count, "example.com/m/b.go", a), S("3:1"));
    // The same block twice (two test binaries): counts add up, or in set mode either.
    CHECK_STR(parsed_lines(S("mode: atomic\na.go:1.1,2.2 1 3\na.go:1.1,2.2 1 4\n"), "a.go", a),
              S("1:7 2:7"));
    CHECK_STR(parsed_lines(S("mode: set\na.go:1.1,1.9 1 1\na.go:1.1,1.9 1 1\n"), "a.go", a),
              S("1:1"));
    // Profiles joined by hand repeat the mode line; a path may hold a colon.
    CHECK_STR(
        parsed_lines(S("mode: set\nc:/x/a.go:1.1,1.9 1 0\nmode: set\nc:/x/a.go:2.1,2.9 1 1\n"),
                     "c:/x/a.go", a),
        S("1:0 2:1"));
    arena_free(a);
}

TEST(coverage_go_block_ending_at_a_line_start_leaves_that_line) {
    Arena *a = arena_new(0);
    // As go writes a function's body: from its first statement to before the closing brace.
    Str text = S("mode: count\nm/a.go:4.2,5.1 1 1\nm/a.go:8.2,10.1 2 0\nm/a.go:12.1,12.1 1 7\n");
    CHECK_STR(parsed_lines(text, "m/a.go", a), S("4:1 8:0 9:0 12:7"));
    arena_free(a);
}

TEST(coverage_go_malformed_fails) {
    const char *bad[] = {
        "a.go:1.1,2.2 1 1\n",                                          // no mode
        "mode: often\na.go:1.1,2.2 1 1\n",                             // an unknown mode
        "mode: set\na.go:1.1,2.2 1\n",                                 // a count missing
        "mode: set\na.go 1 1\n",                                       // no place
        "mode: set\na.go:3.1,2.2 1 1\n",                               // ending before it starts
        "mode: set\n:1.1,2.2 1 1\n",                                   // no file
        "mode: set\na.go:1.1,2 1 1\n",                                 // no column
        "mode: set\na.go:1.1,9999999.1 1 1\na.go:1.1,9999999.2 1 1\n", // too many lines
        "",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        CoverageReport r;
        coverage_report_init(&r);
        Str error = S("");
        CHECK(!coverage_parse_go(str_from_cstr(bad[i]), &r, &error));
        CHECK(error.len > 0);
        CHECK_EQ(r.files.len, 0);
        coverage_report_free(&r);
    }
}

static void parse_into(CoverageReport *r, const char *text) {
    coverage_report_init(r);
    Str error;
    bool ok = coverage_parse(str_from_cstr(text), r, &error);
    ASSERT(ok);
}

TEST(coverage_merge_of_two_reports_with_a_file_in_common) {
    Arena *a = arena_new(0);
    CoverageReport unit, integ, all;
    parse_into(&unit, "SF:a.c\nFN:1,f\nFNDA:1,f\nDA:1,1\nDA:2,0\nBRDA:1,0,0,1\nBRDA:1,0,1,0\n"
                      "end_of_record\nSF:b.c\nDA:1,0\nend_of_record\n");
    parse_into(&integ, "SF:a.c\nFN:1,f\nFNDA:2,f\nDA:2,4\nDA:3,0\nBRDA:1,0,0,0\nBRDA:1,0,1,"
                       "2\nDA:1,0\nend_of_record\nSF:c.c\nDA:5,5\nend_of_record\n");
    coverage_report_init(&all);
    coverage_merge(&all, &unit);
    coverage_merge(&all, &integ);
    CHECK_EQ(all.files.len, 3);
    const CoverageFile *f = coverage_find(&all, S("a.c"));
    // Hits add up; a line is covered when either covered it; branches merge by index.
    CHECK_STR(lines_text(f, a), S("1:1:2/2 2:4 3:0"));
    CHECK_EQ(f->functions.len, 1);
    CHECK_EQ(f->functions.items[0].hits, 3);
    CHECK_STR(lines_text(coverage_find(&all, S("b.c")), a), S("1:0"));
    CHECK_STR(lines_text(coverage_find(&all, S("c.c")), a), S("5:5"));
    CHECK(coverage_find(&all, S("d.c")) == NULL);
    coverage_report_free(&unit);
    coverage_report_free(&integ);
    coverage_report_free(&all);
    arena_free(a);
}

TEST(coverage_lcov_written_reads_back) {
    Arena *a = arena_new(0);
    CoverageReport r, back;
    parse_into(&r, k_cobertura);
    coverage_report_init(&back);
    Str error;
    Str lcov = coverage_write_lcov(&r, a);
    CHECK(str_find(lcov, S("LF:4\nLH:3\nBRF:2\nBRH:1\nend_of_record")) != STR_NPOS);
    CHECK(coverage_parse_lcov(lcov, &back, &error));
    CHECK_EQ(back.files.len, r.files.len);
    for (usize i = 0; i < r.files.len; i++)
        CHECK_STR(lines_text(&back.files.items[i], a), lines_text(&r.files.items[i], a));
    coverage_report_free(&r);
    coverage_report_free(&back);
    // A branch without a name is written by its number among those of its line.
    parse_into(&r, "SF:a.c\nBRDA:3,0,,1\nBRDA:3,0,,0\nDA:3,1\nend_of_record\n");
    CHECK(str_find(coverage_write_lcov(&r, a), S("BRDA:3,0,0,1\nBRDA:3,0,1,0\n")) != STR_NPOS);
    coverage_report_free(&r);
    arena_free(a);
}

// A name is written whole, whatever its bytes: two paths that differ after a NUL stay two.
TEST(coverage_lcov_written_keeps_names_with_a_nul_byte) {
    Arena *a = arena_new(0);
    CoverageReport r, back;
    coverage_report_init(&r);
    coverage_report_init(&back);
    Str error;
    Str text = S("SF:a\0b.c\nFN:1,f\0g\nFNDA:2,f\0g\nBRDA:1,0,x\0y,1\nDA:1,1\nend_of_record\n"
                 "SF:a\0c.c\nDA:1,0\nend_of_record\n");
    CHECK(coverage_parse_lcov(text, &r, &error));
    CHECK_EQ(r.files.len, 2);
    CHECK(coverage_parse_lcov(coverage_write_lcov(&r, a), &back, &error));
    CHECK_EQ(back.files.len, 2);
    if (back.files.len == 2) {
        const CoverageFile *f = &back.files.items[0];
        CHECK_STR(f->path, S("a\0b.c"));
        CHECK_STR(back.files.items[1].path, S("a\0c.c"));
        CHECK_EQ(f->functions.len, 1);
        if (f->functions.len) CHECK_STR(f->functions.items[0].name, S("f\0g"));
        CHECK_EQ(f->branches.len, 1);
        if (f->branches.len) CHECK_STR(f->branches.items[0].name, S("x\0y"));
    }
    coverage_report_free(&r);
    coverage_report_free(&back);
    arena_free(a);
}

// A name is kept on one line and without white space at its ends, whatever report it comes
// from: written as LCOV, it reads back as the same name, and starts no record of its own.
TEST(coverage_names_are_kept_on_one_line_and_trimmed) {
    Arena *a = arena_new(0);
    CoverageReport r, back;
    Str error;
    coverage_report_init(&r);
    CHECK(coverage_parse_cobertura(
        S("<coverage><packages><package><classes>"
          "<class filename=\"a&#10;SF:b&#10;DA:7,1\"><methods><method name=\"f&#13;&#10;g\">"
          "<lines><line number=\"1\" hits=\"1\"/></lines></method></methods>"
          "<lines><line number=\"1\" hits=\"1\"/></lines></class>"
          "</classes></package></packages></coverage>"),
        &r, &error));
    CHECK_EQ(r.files.len, 1);
    CHECK_STR(r.files.items[0].path, S("a SF:b DA:7,1"));
    CHECK_STR(r.files.items[0].functions.items[0].name, S("f  g"));
    coverage_report_init(&back);
    CHECK(coverage_parse_lcov(coverage_write_lcov(&r, a), &back, &error));
    CHECK_EQ(back.files.len, 1);
    CHECK_STR(back.files.items[0].path, S("a SF:b DA:7,1"));
    CHECK_STR(lines_text(&back.files.items[0], a), S("1:1"));
    coverage_report_free(&back);
    coverage_report_free(&r);

    // A Go file name with a space before its colon is the file without it.
    coverage_report_init(&r);
    CHECK(coverage_parse_go(S("mode: count\na.go:1.1,2.1 1 1\na.go :3.1,4.1 1 1\n"), &r, &error));
    CHECK_EQ(r.files.len, 1);
    CHECK_STR(r.files.items[0].path, S("a.go"));
    CHECK_STR(lines_text(&r.files.items[0], a), S("1:1 3:1"));
    coverage_report_free(&r);

    // A name cut at a space does not end with it.
    Str name = S("");
    for (u32 i = 0; i < COVERAGE_NAME_MAX - 1; i++) name = str_fmt(a, "%.*sx", STR_ARG(name));
    coverage_report_init(&r);
    CHECK(coverage_parse_lcov(str_fmt(a, "SF:%.*s y\nDA:1,1\n", STR_ARG(name)), &r, &error));
    CHECK_STR(r.files.items[0].path, name);
    coverage_report_free(&r);
    arena_free(a);
}

// --- paths ----------------------------------------------------------------------------------

static const Str k_project[] = {
    S("src/a.c"), S("src/util/b.c"), S("lib/util/b.c"), S("tests/test_a.c"), S("pkg/x.go"),
};

static bool project_exists(void *user, Str path) {
    UNUSED(user);
    if (!str_starts_with(path, S("/p/"))) return false;
    for (usize i = 0; i < ARRAY_LEN(k_project); i++)
        if (str_eq(str_sub(path, 3, path.len), k_project[i])) return true;
    return false;
}

static Str resolved(const CoveragePaths *p, const char *path, Arena *a) {
    Str out;
    return coverage_resolve(p, str_from_cstr(path), a, &out) ? out : S("(none)");
}

TEST(coverage_resolve_paths_in_order) {
    Arena *a = arena_new(0);
    Str map[] = {S("/home/ci/work/"), S(""), S("C:\\build\\"), S("src/")};
    Str roots[] = {S("/elsewhere"), S("../src")};
    CoveragePaths p = {.root = S("/p"),
                       .report_dir = S("/p/build"),
                       .roots = roots,
                       .root_count = 2,
                       .map = map,
                       .map_count = 2,
                       .files = k_project,
                       .file_count = ARRAY_LEN(k_project),
                       .exists = project_exists};
    // As it is, inside the project.
    CHECK_STR(resolved(&p, "/p/src/a.c", a), S("src/a.c"));
    CHECK_STR(resolved(&p, "/p/build/../src/./a.c", a), S("src/a.c"));
    CHECK_STR(resolved(&p, "file:///p/src/a.c", a), S("src/a.c"));
    // Relative to the report's folder, a Cobertura source, the project.
    CHECK_STR(resolved(&p, "../tests/test_a.c", a), S("tests/test_a.c"));
    CHECK_STR(resolved(&p, "util/b.c", a), S("src/util/b.c"));
    CHECK_STR(resolved(&p, "lib/util/b.c", a), S("lib/util/b.c"));
    // Through the path map.
    CHECK_STR(resolved(&p, "/home/ci/work/lib/util/b.c", a), S("lib/util/b.c"));
    CHECK_STR(resolved(&p, "C:\\build\\a.c", a), S("src/a.c"));
    // By the longest suffix that names one file: another machine's absolute path.
    CHECK_STR(resolved(&p, "/runner/_work/repo/pkg/x.go", a), S("pkg/x.go"));
    CHECK_STR(resolved(&p, "example.com/m/pkg/x.go", a), S("pkg/x.go"));
    CHECK_STR(resolved(&p, "/other/lib/util/b.c", a), S("lib/util/b.c"));
    // Two files end in util/b.c: refused rather than guessed.
    CHECK_STR(resolved(&p, "/other/util/b.c", a), S("(none)"));
    // Outside the project, or nowhere in it.
    CHECK_STR(resolved(&p, "/p/../etc/passwd", a), S("(none)"));
    CHECK_STR(resolved(&p, "../../etc/a.txt", a), S("(none)"));
    CHECK_STR(resolved(&p, "/usr/include/stdio.h", a), S("(none)"));
    CHECK_STR(resolved(&p, "", a), S("(none)"));
    CHECK_STR(resolved(&p, "/p", a), S("(none)"));
    arena_free(a);
}

// --- totals -------------------------------------------------------------------------------

TEST(coverage_summary_per_folder_from_lines) {
    CoverageReport r;
    // src/a.c: 1 of 1; src/b/c.c: 1 of 9. The folder is 2 of 10, not the average of 100% and
    // 11%.
    parse_into(&r, "SF:src/a.c\nDA:1,1\nend_of_record\n"
                   "SF:src/b/c.c\nDA:1,1\nDA:2,0\nDA:3,0\nDA:4,0\nDA:5,0\nDA:6,0\nDA:7,0\nDA:8,0\n"
                   "DA:9,0\nBRDA:1,0,0,1\nBRDA:1,0,1,0\nend_of_record\n"
                   "SF:top.c\nDA:1,0\nend_of_record\n");
    CoverageSummary s = {0};
    coverage_summary(&r, &s);
    CHECK_EQ(s.len, 6); // "", src, src/a.c, src/b, src/b/c.c, top.c
    CHECK_STR(s.items[0].path, S(""));
    CHECK_EQ(s.items[0].totals.lines, 11);
    CHECK_EQ(s.items[0].totals.covered, 2);
    const CoverageSummaryRow *src = coverage_summary_find(&s, S("src"));
    CHECK(src && src->folder);
    CHECK_EQ(src->totals.lines, 10);
    CHECK_EQ(src->totals.covered, 2);
    CHECK_EQ(src->totals.branches, 2);
    CHECK_EQ(src->totals.taken, 1);
    CHECK_EQ(src->totals.partial, 1);
    CHECK(coverage_percent(src->totals) == 20.0);
    const CoverageSummaryRow *file = coverage_summary_find(&s, S("src/a.c"));
    CHECK(file && !file->folder);
    CHECK(coverage_summary_find(&s, S("src/b/c.c")) != NULL);
    CHECK(coverage_summary_find(&s, S("nope")) == NULL);
    CHECK(coverage_percent((CoverageTotals){0}) == -1);
    array_free(&s);
    coverage_report_free(&r);
}

TEST(coverage_of_the_changed_lines) {
    CoverageReport r;
    parse_into(&r, "SF:a.c\nDA:1,1\nDA:2,0\nDA:3,2\nDA:5,0\nBRDA:3,0,0,1\nBRDA:3,0,1,0\n");
    const CoverageFile *f = coverage_find(&r, S("a.c"));
    U32Array missed = {0};
    // Line 4 is not executable; 2 is listed twice.
    u32 changed[] = {4, 3, 2, 1, 2};
    CoverageTotals t = coverage_changed_lines(f, changed, ARRAY_LEN(changed), &missed);
    CHECK_EQ(t.lines, 3);
    CHECK_EQ(t.covered, 2);
    CHECK_EQ(t.partial, 1);
    CHECK_EQ(missed.len, 2);
    CHECK_EQ(missed.items[0], 2);
    CHECK_EQ(missed.items[1], 3);
    t = coverage_changed_lines(NULL, changed, ARRAY_LEN(changed), NULL);
    CHECK_EQ(t.lines, 0);
    array_free(&missed);
    coverage_report_free(&r);
}

// --- marks ----------------------------------------------------------------------------------

static Str marks_text(const CoverageMarks *m, Arena *a) {
    Str out = S("");
    for (usize i = 0; i < m->items.len; i++)
        out = str_fmt(a, "%.*s%s%u:%u", STR_ARG(out), i ? " " : "", m->items.items[i].row + 1,
                      m->items.items[i].line.line);
    return out;
}

TEST(coverage_marks_follow_edits_and_leave_touched_lines) {
    Arena *a = arena_new(0);
    CoverageReport r;
    parse_into(&r, "SF:a.c\nDA:1,1\nDA:2,0\nDA:3,1\nDA:4,2\nDA:9,1\n");
    Buffer *buf = buf_new(1, S("int a;\nint b;\nint c;\nint d;\n"));
    CoverageMarks m = {0};
    coverage_marks_attach(&m, buf, coverage_find(&r, S("a.c")));
    // Line 9 is past the end of the text.
    CHECK_STR(marks_text(&m, a), S("1:1 2:2 3:3 4:4"));
    CHECK(coverage_marks_on_row(&m, 1) != NULL);
    // Lines inserted above move the marks; Enter at the start of a line moves it too.
    buf_edit(buf, 0, 0, S("// new\n"));
    buf_edit(buf, 7 + 7, 7 + 7, S("\n"));
    coverage_marks_refresh(&m);
    CHECK_STR(marks_text(&m, a), S("2:1 4:2 5:3 6:4"));
    CHECK(coverage_marks_on_row(&m, 0) == NULL);
    // A marked line edited loses its mark, at its middle or at its end.
    u32 c = rope_line_start(buf_text(buf), 4);
    buf_edit(buf, c + 4, c + 5, S("x"));
    u32 d_end = rope_line_end(buf_text(buf), 5);
    buf_edit(buf, d_end, d_end, S(" // d"));
    coverage_marks_refresh(&m);
    CHECK_STR(marks_text(&m, a), S("2:1 4:2"));
    // Joined with the next line, a marked line is edited too.
    u32 b_end = rope_line_end(buf_text(buf), 3);
    buf_edit(buf, b_end, b_end + 1, S(""));
    coverage_marks_refresh(&m);
    CHECK_STR(marks_text(&m, a), S("2:1"));
    coverage_marks_free(&m);
    buf_free(buf);
    coverage_report_free(&r);
    arena_free(a);
}

TEST(coverage_marks_kinds_and_steps) {
    CoverageReport r;
    parse_into(&r, "SF:a.c\nDA:1,1\nDA:2,0\nDA:3,1\nDA:4,1\nBRDA:4,0,0,1\nBRDA:4,0,1,0\n");
    Buffer *buf = buf_new(1, S("a\nb\nc\nd\ne\n"));
    CoverageMarks m = {0};
    coverage_marks_attach(&m, buf, coverage_find(&r, S("a.c")));
    CHECK_EQ(coverage_mark_kind(&coverage_marks_on_row(&m, 0)->line, true), COVERAGE_MARK_COVERED);
    CHECK_EQ(coverage_mark_kind(&coverage_marks_on_row(&m, 1)->line, true),
             COVERAGE_MARK_UNCOVERED);
    CHECK_EQ(coverage_mark_kind(&coverage_marks_on_row(&m, 3)->line, true), COVERAGE_MARK_PARTIAL);
    // Without branches, a line ran or did not.
    CHECK_EQ(coverage_mark_kind(&coverage_marks_on_row(&m, 3)->line, false), COVERAGE_MARK_COVERED);
    u32 row = 99;
    CHECK(coverage_marks_step(&m, 0, 1, true, &row));
    CHECK_EQ(row, 1);
    CHECK(coverage_marks_step(&m, 1, 1, true, &row));
    CHECK_EQ(row, 3);
    CHECK(coverage_marks_step(&m, 3, 1, true, &row)); // round the end
    CHECK_EQ(row, 1);
    CHECK(coverage_marks_step(&m, 4, 1, true, &row));
    CHECK_EQ(row, 1);
    CHECK(coverage_marks_step(&m, 3, -1, true, &row));
    CHECK_EQ(row, 1);
    CHECK(coverage_marks_step(&m, 1, -1, true, &row)); // round the start
    CHECK_EQ(row, 3);
    CHECK(coverage_marks_step(&m, 2, -1, true, &row));
    CHECK_EQ(row, 1);
    CHECK(coverage_marks_step(&m, 1, 1, false, &row)); // only the uncovered one
    CHECK_EQ(row, 1);
    coverage_marks_free(&m);
    // A file all covered has nowhere to go.
    CoverageReport all;
    parse_into(&all, "SF:a.c\nDA:1,1\n");
    coverage_marks_attach(&m, buf, coverage_find(&all, S("a.c")));
    CHECK(!coverage_marks_step(&m, 0, 1, true, &row));
    coverage_marks_free(&m);
    CHECK(!coverage_marks_step(&m, 0, 1, true, &row));
    coverage_report_free(&all);
    buf_free(buf);
    coverage_report_free(&r);
}

// --- details pinned down by mutation testing ---------------------------------------------------

TEST(coverage_lcov_numbers_at_their_limits) {
    Arena *a = arena_new(0);
    // One past the largest count saturates rather than wrapping round to a small number.
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:1,18446744073709551616\n"), "a.c", a),
              S("1:18446744073709551615"));
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:1,18446744073709551614\n"), "a.c", a),
              S("1:18446744073709551614"));
    // The last line number that is taken, and the first that is not.
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:10000000,1\n"), "a.c", a), S("10000000:1"));
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:10000001,1\n"), "a.c", a), S("(failed)"));
    // Blanks around a count and around a function's name are not part of them.
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:1, 5 \nDA:2, 0 ,checksum\n"), "a.c", a), S("1:5 2:0"));
    arena_free(a);
}

TEST(coverage_lcov_records_after_the_end_of_a_file_belong_to_none) {
    CoverageReport r;
    coverage_report_init(&r);
    Str error = {0};
    CHECK(!coverage_parse_lcov(S("SF:a.c\nDA:1,1\nend_of_record\nDA:2,1\n"), &r, &error));
    CHECK(str_find(error, S("line 4")) != STR_NPOS);
    coverage_report_free(&r);
}

TEST(coverage_lcov_function_counted_before_it_is_declared) {
    CoverageReport r;
    coverage_report_init(&r);
    CHECK(coverage_parse_lcov(S("SF:a.c\nFNDA:3,run\nFN:7, run\nFNDA:2,run\n"), &r, NULL));
    const CoverageFile *f = coverage_find(&r, S("a.c"));
    CHECK(f && f->functions.len == 1);
    if (f && f->functions.len == 1) {
        CHECK_STR(f->functions.items[0].name, S("run"));
        CHECK_EQ(f->functions.items[0].line, 7);
        CHECK_EQ(f->functions.items[0].hits, 5);
    }
    coverage_report_free(&r);
}

TEST(coverage_cobertura_conditions_that_make_no_sense_give_no_branches) {
    Arena *a = arena_new(0);
    const char *lines[] = {
        "<line number=\"1\" hits=\"1\" branch=\"true\" condition-coverage=\"150% (3/2)\"/>",
        "<line number=\"1\" hits=\"1\" branch=\"true\" condition-coverage=\"0% (0/1001)\"/>",
        "<line number=\"1\" hits=\"1\" branch=\"true\" condition-coverage=\"50%\"/>",
        "<line number=\"1\" hits=\"1\" branch=\"false\" condition-coverage=\"50% (1/2)\"/>",
    };
    for (usize i = 0; i < ARRAY_LEN(lines); i++) {
        Str text = str_fmt(a,
                           "<coverage><class filename=\"a.py\"><lines>%s</lines></class>"
                           "</coverage>",
                           lines[i]);
        CHECK_STR(parsed_lines(text, "a.py", a), S("1:1"));
    }
    arena_free(a);
}

TEST(coverage_cobertura_lines_of_methods_are_counted_once) {
    Arena *a = arena_new(0);
    // Two methods, each with lines the class lists again; a line only a method has is kept.
    Str text = S("<coverage><class filename=\"a.py\">"
                 "<methods>"
                 "<method name=\"f\"><lines><line number=\"1\" hits=\"2\"/>"
                 "<line number=\"2\" hits=\"2\"/></lines></method>"
                 "<method name=\"g\"><lines><line number=\"4\" hits=\"3\"/>"
                 "<line number=\"5\" hits=\"3\"/></lines></method>"
                 "</methods>"
                 "<lines><line number=\"1\" hits=\"2\"/><line number=\"2\" hits=\"2\"/>"
                 "<line number=\"4\" hits=\"3\"/><line number=\"5\" hits=\"3\"/></lines>"
                 "</class></coverage>");
    CHECK_STR(parsed_lines(text, "a.py", a), S("1:2 2:2 4:3 5:3"));
    arena_free(a);
}

TEST(coverage_go_details_of_the_profile) {
    Arena *a = arena_new(0);
    // A block inside another: every line has the larger of the counts over it.
    CHECK_STR(parsed_lines(S("mode: count\na.go:1.1,5.2 1 0\na.go:2.1,3.2 1 4\n"), "a.go", a),
              S("1:0 2:4 3:4 4:0 5:0"));
    CHECK_STR(parsed_lines(S("mode: count\na.go:2.1,3.2 1 0\na.go:1.1,5.2 1 4\n"), "a.go", a),
              S("1:4 2:4 3:4 4:4 5:4"));
    // A byte order mark, and a mode with no blank after the colon.
    CHECK_STR(parsed_lines(S("\xef\xbb\xbfmode: set\na.go:1.1,1.9 1 1\n"), "a.go", a), S("1:1"));
    CHECK_STR(parsed_lines(S("mode:set\na.go:1.1,1.9 1 1\n"), "a.go", a), S("1:1"));
    // What is wrong is said with its line.
    CoverageReport r;
    coverage_report_init(&r);
    Str error = {0};
    CHECK(!coverage_parse_go(S("mode: set\na.go:1.1,1.9 1 1\na.go 1 1\n"), &r, &error));
    CHECK(str_find(error, S("(line 3)")) != STR_NPOS);
    // What is no report at all has no line to name.
    CHECK(!coverage_parse(S("hello\n"), &r, &error));
    CHECK(str_find(error, S("line")) == STR_NPOS);
    coverage_report_free(&r);
    arena_free(a);
}

TEST(coverage_resolve_by_whole_parts_of_the_path) {
    Arena *a = arena_new(0);
    Str files[] = {S("src/myutil/b.c"), S("lib/util/b.c"), S("src/a.c")};
    CoveragePaths p = {.root = S("/p"),
                       .report_dir = S("/p/build"),
                       .files = files,
                       .file_count = ARRAY_LEN(files),
                       .exists = project_exists};
    // "util/b.c" ends lib/util/b.c, not src/myutil/b.c: a part of a path matches whole.
    CHECK_STR(resolved(&p, "/ci/util/b.c", a), S("lib/util/b.c"));
    // The name alone is enough when one file has it.
    CHECK_STR(resolved(&p, "/ci/elsewhere/a.c", a), S("src/a.c"));
    CHECK_STR(resolved(&p, "a.c", a), S("src/a.c"));
    // A path that names no file.
    CHECK_STR(resolved(&p, "/ci/src/", a), S("(none)"));
    arena_free(a);
}

TEST(coverage_summary_starts_again_each_time) {
    CoverageReport r;
    parse_into(&r, "SF:src/a.c\nDA:1,1\nDA:2,0\n");
    CoverageSummary s = {0};
    coverage_summary(&r, &s);
    usize rows = s.len;
    coverage_summary(&r, &s);
    CHECK_EQ(s.len, rows);
    CHECK_EQ(s.items[0].totals.lines, 2);
    array_free(&s);
    coverage_report_free(&r);
}

TEST(coverage_of_changed_lines_in_any_order_with_their_branches) {
    CoverageReport r;
    parse_into(&r, "SF:a.c\nDA:1,1\nDA:2,0\nDA:3,2\nDA:5,0\nDA:6,1\n"
                   "BRDA:3,0,0,1\nBRDA:3,0,1,0\nBRDA:6,0,0,1\nBRDA:6,0,1,1\n");
    const CoverageFile *f = coverage_find(&r, S("a.c"));
    // Repeated and out of order: each line counts once.
    u32 changed[] = {6, 2, 5, 2, 1, 5, 3, 2, 6, 1, 3, 5};
    CoverageTotals t = coverage_changed_lines(f, changed, ARRAY_LEN(changed), NULL);
    CHECK_EQ(t.lines, 5);
    CHECK_EQ(t.covered, 3);
    CHECK_EQ(t.branches, 4);
    CHECK_EQ(t.taken, 3);
    CHECK_EQ(t.partial, 1);
    coverage_report_free(&r);
}

TEST(coverage_marks_step_from_before_the_first_mark) {
    CoverageReport r;
    parse_into(&r, "SF:a.c\nDA:3,0\nDA:5,0\n");
    Buffer *buf = buf_new(1, S("a\nb\nc\nd\ne\nf\n"));
    CoverageMarks m = {0};
    coverage_marks_attach(&m, buf, coverage_find(&r, S("a.c")));
    u32 row = 99;
    CHECK(coverage_marks_step(&m, 0, 1, true, &row));
    CHECK_EQ(row, 2);
    CHECK(coverage_marks_step(&m, 0, -1, true, &row)); // round, to the last one
    CHECK_EQ(row, 4);
    CHECK(coverage_marks_step(&m, 5, -1, true, &row));
    CHECK_EQ(row, 4);
    CHECK(coverage_marks_step(&m, 5, 1, true, &row)); // round, to the first one
    CHECK_EQ(row, 2);
    coverage_marks_free(&m);
    buf_free(buf);
    coverage_report_free(&r);
}

TEST(coverage_long_names_are_cut_between_characters) {
    Arena *a = arena_new(0);
    // 511 letters, then a two-byte character across the limit of 512 bytes: it is left out whole.
    Str path = S("");
    for (int i = 0; i < 511; i++) path = str_concat(a, path, S("a"));
    Str text = str_fmt(a, "SF:%.*s\xc3\xa9tail.c\nDA:1,1\nend_of_record\n", STR_ARG(path));
    CoverageReport r;
    coverage_report_init(&r);
    CHECK(coverage_parse_lcov(text, &r, NULL));
    CHECK_EQ(r.files.len, 1);
    if (r.files.len == 1) CHECK_STR(r.files.items[0].path, path);
    coverage_report_free(&r);
    arena_free(a);
}

TEST(coverage_lcov_counts_gcov_could_not_take_and_function_ends) {
    Arena *a = arena_new(0);
    // "-1" is a line gcov could not count; a dash before anything else is no count.
    CHECK_STR(parsed_lines(S("SF:a.c\nDA:1,-1\nDA:2,-09\n"), "a.c", a), S("1:0 2:0"));
    const char *bad[] = {"SF:a.c\nDA:1,-\n", "SF:a.c\nDA:1,-x\n", "SF:a.c\nDA:1,-/\n",
                         "SF:a.c\nDA:1,-:\n"};
    for (usize i = 0; i < ARRAY_LEN(bad); i++)
        CHECK_STR(parsed_lines(str_from_cstr(bad[i]), "a.c", a), S("(failed)"));
    // FN:start,end,name in lcov 2; a name with a comma when what precedes it is no number.
    CoverageReport r;
    coverage_report_init(&r);
    CHECK(coverage_parse_lcov(S("SF:a.c\nFN:1,9,run\nFN:12,x2,y\nFNDA:4,run\n"), &r, NULL));
    const CoverageFile *f = coverage_find(&r, S("a.c"));
    CHECK(f && f->functions.len == 2);
    if (f && f->functions.len == 2) {
        CHECK_STR(f->functions.items[0].name, S("run"));
        CHECK_EQ(f->functions.items[0].line, 1);
        CHECK_EQ(f->functions.items[0].hits, 4);
        CHECK_STR(f->functions.items[1].name, S("x2,y"));
        CHECK_EQ(f->functions.items[1].line, 12);
    }
    coverage_report_free(&r);
    CHECK_EQ(strlen(coverage_format_name(COVERAGE_FORMAT_NONE)), 0);
    arena_free(a);
}
