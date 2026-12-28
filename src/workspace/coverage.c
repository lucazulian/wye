#include "workspace/coverage.h"

#include "base/utf8.h"
#include "base/xml.h"

#include <stdlib.h>
#include <string.h>

void coverage_report_init(CoverageReport *r) {
    memset(r, 0, sizeof *r);
    r->arena = arena_new(0);
}

static void file_free(CoverageFile *f) {
    array_free(&f->lines);
    array_free(&f->branches);
    array_free(&f->functions);
}

void coverage_report_free(CoverageReport *r) {
    for (usize i = 0; i < r->files.len; i++) file_free(&r->files.items[i]);
    array_free(&r->files);
    array_free(&r->roots);
    if (r->arena) arena_free(r->arena);
    memset(r, 0, sizeof *r);
}

// Fails the parse: what was read is dropped, so a caller never sees half a report.
static bool fail(CoverageReport *r, Str *error, const char *why, u32 line) {
    for (usize i = 0; i < r->files.len; i++) file_free(&r->files.items[i]);
    array_clear(&r->files);
    array_clear(&r->roots);
    if (error)
        *error = line ? str_fmt(r->arena, "%s (line %u)", why, line) : str_fmt(r->arena, "%s", why);
    return false;
}

static u64 add_sat(u64 a, u64 b) {
    return a + b < a ? UINT64_MAX : a + b;
}

// Digits only, saturating at the largest u64.
static bool parse_u64(Str s, u64 *out) {
    if (!s.len) return false;
    u64 v = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        u64 d = (u64)(s.ptr[i] - '0');
        v = v > (UINT64_MAX - d) / 10 ? UINT64_MAX : v * 10 + d;
    }
    *out = v;
    return true;
}

static bool parse_line_number(Str s, u32 *out) {
    u64 v;
    if (!parse_u64(str_trim(s), &v) || v == 0 || v > COVERAGE_MAX_LINE) return false;
    *out = (u32)v;
    return true;
}

// A name as it is kept: on one line, without white space at its ends, cut to COVERAGE_NAME_MAX
// bytes at a character boundary. That is a name an LCOV file holds as it is: a line break in
// one would start a record of its own.
static Str keep(Arena *arena, Str s) {
    s = str_trim(s);
    if (s.len > COVERAGE_NAME_MAX) {
        usize n = COVERAGE_NAME_MAX;
        while (n > 0 && !utf8_is_boundary((u8)s.ptr[n])) n--;
        s = str_trim(str_sub(s, 0, n));
    }
    char *name = str_cstr(arena, s);
    for (usize i = 0; i < s.len; i++) // mutate: ignore (the byte after is the terminator)
        if (name[i] == '\n' || name[i] == '\r') name[i] = ' ';
    return (Str){name, s.len};
}

// --- records in order ---------------------------------------------------------------------

static int cmp_file(const void *a, const void *b) {
    return str_cmp(((const CoverageFile *)a)->path, ((const CoverageFile *)b)->path);
}

static int cmp_line(const void *a, const void *b) {
    u32 x = ((const CoverageLine *)a)->line, y = ((const CoverageLine *)b)->line;
    return x < y ? -1 : x > y;
}

static int cmp_branch(const void *a, const void *b) {
    const CoverageBranch *x = a, *y = b;
    if (x->line != y->line) return x->line < y->line ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

static int cmp_function(const void *a, const void *b) {
    return str_cmp(((const CoverageFunction *)a)->name, ((const CoverageFunction *)b)->name);
}

// Sorts a file's records, merges those of one line (or branch, or function), and counts each
// line's branches. Branches of a line the report gives no record of are dropped.
static void normalize_file(CoverageFile *f) {
    if (f->lines.len > 1) qsort(f->lines.items, f->lines.len, sizeof *f->lines.items, cmp_line);
    usize n = 0;
    for (usize i = 0; i < f->lines.len; i++) {
        CoverageLine l = f->lines.items[i];
        l.branches = l.taken = 0;
        if (n && f->lines.items[n - 1].line == l.line)
            f->lines.items[n - 1].hits = add_sat(f->lines.items[n - 1].hits, l.hits);
        else
            f->lines.items[n++] = l;
    }
    f->lines.len = n;
    if (f->branches.len > 1) // mutate: ignore (sorting one branch changes nothing)
        qsort(f->branches.items, f->branches.len, sizeof *f->branches.items, cmp_branch);
    n = 0;
    usize at = 0; // the line record of the branch, found by walking both lists
    for (usize i = 0; i < f->branches.len; i++) {
        CoverageBranch b = f->branches.items[i];
        if (n && f->branches.items[n - 1].line == b.line &&
            f->branches.items[n - 1].index == b.index) {
            f->branches.items[n - 1].hits = add_sat(f->branches.items[n - 1].hits, b.hits);
            continue;
        }
        while (at < f->lines.len && f->lines.items[at].line < b.line) at++;
        if (at == f->lines.len || f->lines.items[at].line != b.line) continue;
        f->branches.items[n++] = b;
    }
    f->branches.len = n;
    at = 0;
    for (usize i = 0; i < f->branches.len; i++) {
        const CoverageBranch *b = &f->branches.items[i];
        while (f->lines.items[at].line < b->line) at++;
        f->lines.items[at].branches++;
        f->lines.items[at].taken += b->hits > 0;
    }
    if (f->functions.len > 1)
        qsort(f->functions.items, f->functions.len, sizeof *f->functions.items, cmp_function);
    n = 0;
    for (usize i = 0; i < f->functions.len; i++) {
        CoverageFunction fn = f->functions.items[i];
        CoverageFunction *last = n ? &f->functions.items[n - 1] : NULL;
        if (last && str_eq(last->name, fn.name)) {
            last->hits = add_sat(last->hits, fn.hits);
            if (!last->line) last->line = fn.line;
        } else {
            f->functions.items[n++] = fn;
        }
    }
    f->functions.len = n;
}

// Files of one path become one, and every file's records are put in order.
static void normalize(CoverageReport *r) {
    if (r->files.len > 1) qsort(r->files.items, r->files.len, sizeof *r->files.items, cmp_file);
    usize n = 0;
    for (usize i = 0; i < r->files.len; i++) {
        CoverageFile *f = &r->files.items[i];
        CoverageFile *last = n ? &r->files.items[n - 1] : NULL;
        if (last && str_eq(last->path, f->path)) {
            array_append(&last->lines, f->lines.items, f->lines.len);
            array_append(&last->branches, f->branches.items, f->branches.len);
            array_append(&last->functions, f->functions.items, f->functions.len);
            file_free(f);
        } else {
            r->files.items[n++] = *f;
        }
    }
    r->files.len = n;
    for (usize i = 0; i < r->files.len; i++) normalize_file(&r->files.items[i]);
}

// --- detection ----------------------------------------------------------------------------

static Str skip_bom_and_space(Str s) {
    if (s.len >= 3 && (u8)s.ptr[0] == 0xEF && (u8)s.ptr[1] == 0xBB && (u8)s.ptr[2] == 0xBF)
        s = str_sub(s, 3, s.len);
    return str_trim(s);
}

CoverageFormat coverage_detect(Str text) {
    Str s = skip_bom_and_space(text);
    if (str_starts_with(s, S("mode:"))) return COVERAGE_FORMAT_GO;
    if (s.len && s.ptr[0] == '<')
        return str_find(str_sub(s, 0, 64 * 1024), S("<coverage")) != STR_NPOS
                   ? COVERAGE_FORMAT_COBERTURA
                   : COVERAGE_FORMAT_NONE;
    // LCOV: the first record that is not blank is one of its own.
    static const char *const starts[] = {"TN:", "SF:", "VER:"};
    for (usize i = 0; i < ARRAY_LEN(starts); i++)
        if (str_starts_with(s, str_from_cstr(starts[i]))) return COVERAGE_FORMAT_LCOV;
    return COVERAGE_FORMAT_NONE;
}

const char *coverage_format_name(CoverageFormat f) {
    switch (f) {
    case COVERAGE_FORMAT_LCOV:
        return "lcov";
    case COVERAGE_FORMAT_COBERTURA:
        return "cobertura";
    case COVERAGE_FORMAT_GO:
        return "go";
    default:
        return "";
    }
}

// --- LCOV ---------------------------------------------------------------------------------

// The next line of a text, without its '\n' or '\r'.
static bool next_line(Str text, usize *pos, Str *line) {
    if (*pos >= text.len) return false;
    usize start = *pos, nl = str_find_char(str_sub(text, start, text.len), '\n');
    usize end = nl == STR_NPOS ? text.len : start + nl;
    *pos = end + 1;
    *line = str_sub(text, start, end);
    while (line->len && (line->ptr[line->len - 1] == '\r')) line->len--;
    return true;
}

// The field before the first comma, and the rest after it.
static bool split_comma(Str s, Str *head, Str *rest) {
    usize c = str_find_char(s, ',');
    if (c == STR_NPOS) return false;
    *head = str_sub(s, 0, c);
    *rest = str_sub(s, c + 1, s.len);
    return true;
}

static bool all_digits(Str s) {
    if (!s.len) return false;
    for (usize i = 0; i < s.len; i++)
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
    return true;
}

static CoverageFunction *function_named(CoverageFile *f, Str name) {
    // From the end: FNDA usually follows its FN closely.
    for (usize i = f->functions.len; i-- > 0;)
        if (str_eq(f->functions.items[i].name, name)) return &f->functions.items[i];
    return NULL;
}

bool coverage_parse_lcov(Str text, CoverageReport *r, Str *error) {
    r->format = COVERAGE_FORMAT_LCOV;
    usize pos = 0;
    u32 number = 0;
    Str line;
    bool open = false, any = false;
    while (next_line(text, &pos, &line)) {
        number++;
        line = str_trim(line);
        if (!line.len) continue;
        if (str_starts_with(line, S("SF:"))) {
            Str path = str_trim(str_sub(line, 3, line.len));
            if (!path.len) return fail(r, error, "SF without a path", number);
            if (r->files.len >= COVERAGE_MAX_FILES) return fail(r, error, "too many files", number);
            CoverageFile f = {.path = keep(r->arena, path)};
            array_push(&r->files, f);
            open = any = true;
            continue;
        }
        if (str_eq(line, S("end_of_record"))) {
            open = false;
            continue;
        }
        bool da = str_starts_with(line, S("DA:")), brda = str_starts_with(line, S("BRDA:"));
        bool fn = str_starts_with(line, S("FN:")), fnda = str_starts_with(line, S("FNDA:"));
        if (!da && !brda && !fn && !fnda) continue; // TN, LF, LH, BRF, VER and the like
        if (!open) return fail(r, error, "a record outside SF and end_of_record", number);
        CoverageFile *f = &array_last(&r->files);
        Str head, rest;
        if (da) {
            // DA:<line>,<hits>[,<checksum>]
            CoverageLine l = {0};
            Str hits, checksum;
            if (!split_comma(str_sub(line, 3, line.len), &head, &rest) ||
                !parse_line_number(head, &l.line))
                return fail(r, error, "a DA record without a line number", number);
            if (split_comma(rest, &hits, &checksum)) rest = hits;
            rest = str_trim(rest);
            // gcov writes -1 for a line it could not count; it counts as not run.
            if (str_starts_with(rest, S("-")) && all_digits(str_sub(rest, 1, rest.len)))
                rest = S("0");
            if (!parse_u64(rest, &l.hits))
                return fail(r, error, "a DA record without a count", number);
            array_push(&f->lines, l);
        } else if (brda) {
            // BRDA:<line>,[e]<block>,<branch>,<taken>; the branch may hold commas.
            CoverageBranch b = {0};
            Str block, mid;
            if (!split_comma(str_sub(line, 5, line.len), &head, &rest) ||
                !parse_line_number(head, &b.line) || !split_comma(rest, &block, &mid))
                return fail(r, error, "a malformed BRDA record", number);
            usize last = mid.len;
            while (last > 0 && mid.ptr[last - 1] != ',') last--;
            if (!last) return fail(r, error, "a BRDA record without a count", number);
            Str taken = str_trim(str_sub(mid, last, mid.len));
            if (str_eq(taken, S("-")))
                b.hits = 0;
            else if (!parse_u64(taken, &b.hits))
                return fail(r, error, "a BRDA record without a count", number);
            b.name = keep(r->arena, str_sub(mid, 0, last - 1));
            if (f->branches.len >= COVERAGE_MAX_BRANCHES)
                return fail(r, error, "too many branches", number);
            // Its place among the branches of its line read so far.
            for (usize i = f->branches.len; i-- > 0;)
                if (f->branches.items[i].line == b.line) {
                    b.index = f->branches.items[i].index + 1;
                    break;
                }
            array_push(&f->branches, b);
        } else if (fn) {
            // FN:<line>,<name>, or FN:<start>,<end>,<name> from LCOV 2.
            CoverageFunction func = {0};
            if (!split_comma(str_sub(line, 3, line.len), &head, &rest) ||
                !parse_line_number(head, &func.line))
                return fail(r, error, "a malformed FN record", number);
            Str end, name;
            if (split_comma(rest, &end, &name) && all_digits(str_trim(end))) rest = name;
            rest = str_trim(rest);
            if (!rest.len) return fail(r, error, "an FN record without a name", number);
            func.name = keep(r->arena, rest);
            CoverageFunction *known = function_named(f, func.name);
            if (known)
                known->line = func.line;
            else
                array_push(&f->functions, func);
        } else {
            // FNDA:<hits>,<name>
            u64 hits;
            if (!split_comma(str_sub(line, 5, line.len), &head, &rest) ||
                !parse_u64(str_trim(head), &hits) || !str_trim(rest).len)
                return fail(r, error, "a malformed FNDA record", number);
            Str name = keep(r->arena, rest);
            CoverageFunction *known = function_named(f, name);
            if (known) {
                known->hits = add_sat(known->hits, hits);
            } else {
                CoverageFunction func = {.name = name, .hits = hits};
                array_push(&f->functions, func);
            }
        }
    }
    if (!any) return fail(r, error, "not an LCOV report: no SF record", 0);
    normalize(r);
    return true;
}

// --- Cobertura ----------------------------------------------------------------------------

// "50% (1/2)": 1 of 2 branches taken. False when the text says no such thing.
static bool condition_coverage(Str s, u32 *taken, u32 *total) {
    usize open = str_find_char(s, '(');
    if (open == STR_NPOS) return false;
    Str inside = str_sub(s, open + 1, s.len);
    usize close = str_find_char(inside, ')'), slash = str_find_char(inside, '/');
    if (close == STR_NPOS || slash == STR_NPOS || slash > close) return false;
    u64 a, b;
    if (!parse_u64(str_trim(str_sub(inside, 0, slash)), &a) ||
        !parse_u64(str_trim(str_sub(inside, slash + 1, close)), &b) || a > b || b > 1000)
        return false;
    *taken = (u32)a;
    *total = (u32)b;
    return true;
}

bool coverage_parse_cobertura(Str text, CoverageReport *r, Str *error) {
    r->format = COVERAGE_FORMAT_COBERTURA;
    ArenaMark scratch = scratch_begin(r->arena);
    Xml x;
    xml_init(&x, text);
    bool root = false, in_class = false, in_source = false;
    u32 methods_depth = 0; // the depth of <methods>, whose lines repeat the class's
    CoverageFunction *method = NULL;
    usize method_index = 0;
    const char *why = NULL;
    for (XmlEvent e = xml_next(&x); e != XML_END && !why; e = xml_next(&x)) {
        if (e == XML_ERROR) {
            why = x.error ? x.error : "malformed XML";
            break;
        }
        if (e == XML_TEXT) {
            if (in_source && r->roots.len < 64) {
                Str s = str_trim(xml_decode(scratch.arena, x.text));
                if (s.len) array_push(&r->roots, keep(r->arena, s));
            }
            continue;
        }
        if (e == XML_CLOSE) {
            if (str_eq(x.name, S("source"))) in_source = false;
            if (str_eq(x.name, S("class"))) in_class = false;
            if (str_eq(x.name, S("method"))) method = NULL;
            if (methods_depth && x.depth + 1 == methods_depth && str_eq(x.name, S("methods")))
                methods_depth = 0;
            continue;
        }
        // XML_OPEN
        if (!root) {
            if (!str_eq(x.name, S("coverage"))) {
                why = "not a Cobertura report: no <coverage> element";
                break;
            }
            root = true;
            continue;
        }
        if (str_eq(x.name, S("source"))) {
            in_source = true;
        } else if (str_eq(x.name, S("class"))) {
            Str filename;
            if (!xml_attr(&x, scratch.arena, "filename", &filename) || !str_trim(filename).len) {
                why = "a <class> without a filename";
                break;
            }
            if (r->files.len >= COVERAGE_MAX_FILES) {
                why = "too many files";
                break;
            }
            CoverageFile f = {.path = keep(r->arena, filename)};
            array_push(&r->files, f);
            in_class = true;
        } else if (in_class && str_eq(x.name, S("methods"))) {
            methods_depth = x.depth;
        } else if (in_class && methods_depth && str_eq(x.name, S("method"))) {
            Str name;
            CoverageFile *f = &array_last(&r->files);
            if (xml_attr(&x, scratch.arena, "name", &name) && str_trim(name).len) {
                CoverageFunction func = {.name = keep(r->arena, name)};
                array_push(&f->functions, func);
                method_index = f->functions.len - 1;
                method = &f->functions.items[method_index];
            }
        } else if (in_class && str_eq(x.name, S("line"))) {
            CoverageFile *f = &array_last(&r->files);
            Str number, hits;
            CoverageLine l = {0};
            if (!xml_attr(&x, scratch.arena, "number", &number) ||
                !parse_line_number(number, &l.line) ||
                !xml_attr(&x, scratch.arena, "hits", &hits) ||
                !parse_u64(str_trim(hits), &l.hits)) {
                why = "a <line> without a number or hits";
                break;
            }
            if (methods_depth) {
                // A method's first line says where it is and how often it ran.
                if (method) {
                    method = &f->functions.items[method_index];
                    if (!method->line) {
                        method->line = l.line;
                        method->hits = l.hits;
                    }
                }
                continue;
            }
            array_push(&f->lines, l);
            Str branch, cond;
            u32 taken, total;
            if (xml_attr(&x, scratch.arena, "branch", &branch) && str_eq(branch, S("true")) &&
                xml_attr(&x, scratch.arena, "condition-coverage", &cond) &&
                condition_coverage(cond, &taken, &total)) {
                if (f->branches.len + total > COVERAGE_MAX_BRANCHES) {
                    why = "too many branches";
                    break;
                }
                // Which of them ran is not said: the first ones count as taken.
                for (u32 i = 0; i < total; i++) {
                    CoverageBranch b = {l.line, i, i < taken, str_fmt(r->arena, "%u", i)};
                    array_push(&f->branches, b);
                }
            }
        }
    }
    scratch_end(scratch);
    if (!why && !root) why = "not a Cobertura report: no <coverage> element";
    if (why) return fail(r, error, why, 0);
    normalize(r);
    return true;
}

// --- Go cover profiles --------------------------------------------------------------------

typedef struct GoBlock {
    Str file;
    u32 start_line, start_col, end_line, end_col;
    u64 count;
} GoBlock;

static int cmp_block(const void *a, const void *b) {
    const GoBlock *x = a, *y = b;
    int c = str_cmp(x->file, y->file);
    if (c) return c;
    const u32 kx[4] = {x->start_line, x->start_col, x->end_line, x->end_col};
    const u32 ky[4] = {y->start_line, y->start_col, y->end_line, y->end_col};
    for (int i = 0; i < 4; i++)
        if (kx[i] != ky[i]) return kx[i] < ky[i] ? -1 : 1;
    return 0;
}

// "12.3": a line and a column.
static bool line_col(Str s, u32 *line, u32 *col) {
    usize dot = str_find_char(s, '.');
    u64 c;
    if (dot == STR_NPOS || !parse_line_number(str_sub(s, 0, dot), line) ||
        !parse_u64(str_sub(s, dot + 1, s.len), &c) || c > COVERAGE_MAX_LINE)
        return false;
    *col = (u32)c;
    return true;
}

// The last field of a line, split at its last space.
static bool last_field(Str *s, Str *field) {
    usize i = s->len;
    while (i > 0 && s->ptr[i - 1] != ' ') i--;
    if (!i) return false;
    *field = str_sub(*s, i, s->len);
    *s = str_trim(str_sub(*s, 0, i - 1));
    return true;
}

static int cmp_u64_pair(const void *a, const void *b) {
    const u64 *x = a, *y = b;
    return x[0] < y[0] ? -1 : x[0] > y[0];
}

bool coverage_parse_go(Str text, CoverageReport *r, Str *error) {
    r->format = COVERAGE_FORMAT_GO;
    usize pos = 0;
    u32 number = 0;
    Str line;
    bool set_mode = false, header = false;
    Array(GoBlock) blocks = {0};
    const char *why = NULL;
    u64 spanned = 0; // the line records the blocks will make
    while (!why && next_line(text, &pos, &line)) {
        number++;
        line = str_trim(line);
        if (number == 1 && line.len >= 3 && (u8)line.ptr[0] == 0xEF)
            line = str_sub(line, 3, line.len);
        if (!line.len) continue;
        if (str_starts_with(line, S("mode:"))) {
            // Profiles of several packages joined by hand repeat the mode line.
            Str mode = str_trim(str_sub(line, 5, line.len));
            if (!str_eq(mode, S("set")) && !str_eq(mode, S("count")) &&
                !str_eq(mode, S("atomic"))) {
                why = "an unknown mode";
                break;
            }
            set_mode = str_eq(mode, S("set"));
            header = true;
            continue;
        }
        if (!header) {
            why = "not a Go cover profile: no mode line";
            break;
        }
        // file:12.3,14.2 2 1
        Str count, stmts, place;
        GoBlock b = {0};
        u64 statements;
        usize colon = line.len;
        if (!last_field(&line, &count) || !parse_u64(count, &b.count) ||
            !last_field(&line, &stmts) || !parse_u64(stmts, &statements)) {
            why = "a block without its counts";
            break;
        }
        while (colon > 0 && line.ptr[colon - 1] != ':') colon--;
        Str from, to;
        place = colon ? str_sub(line, colon, line.len) : S("");
        if (colon < 2 || !split_comma(place, &from, &to) ||
            !line_col(from, &b.start_line, &b.start_col) ||
            !line_col(to, &b.end_line, &b.end_col) || b.end_line < b.start_line) {
            why = "a block without its place";
            break;
        }
        // A block that ends at the first column of a line holds nothing of that line.
        if (b.end_col <= 1 && b.end_line > b.start_line) b.end_line--;
        b.file = str_sub(line, 0, colon - 1);
        spanned += b.end_line - b.start_line + 1; // mutate: ignore (a limit of ten million lines)
        if (spanned > COVERAGE_MAX_LINE) {
            why = "blocks over too many lines";
            break;
        }
        array_push(&blocks, b);
    }
    if (!why && !header) why = "not a Go cover profile: no mode line";
    if (why) {
        array_free(&blocks); // mutate: ignore (a leak)
        return fail(r, error, why, number);
    }
    if (blocks.len > 1) qsort(blocks.items, blocks.len, sizeof *blocks.items, cmp_block);
    // The same block from several test binaries (-coverpkg): counts add, or in set mode either.
    usize n = 0;
    for (usize i = 0; i < blocks.len; i++) {
        GoBlock *last = n ? &blocks.items[n - 1] : NULL;
        if (last && !cmp_block(last, &blocks.items[i]))
            last->count = set_mode ? MAX(last->count, blocks.items[i].count)
                                   : add_sat(last->count, blocks.items[i].count);
        else
            blocks.items[n++] = blocks.items[i];
    }
    blocks.len = n; // mutate: ignore (what is left behind repeats a block with a smaller count)
    // A line's count is the largest of the blocks over it: the line ran when any part did.
    Array(u64) pairs = {0}; // line, count
    for (usize i = 0; i < blocks.len && !why;) {
        usize j = i;
        array_clear(&pairs);
        while (j < blocks.len && str_eq(blocks.items[j].file, blocks.items[i].file)) {
            for (u32 l = blocks.items[j].start_line; l <= blocks.items[j].end_line; l++) {
                array_push(&pairs, (u64)l);
                array_push(&pairs, blocks.items[j].count);
            }
            j++;
        }
        if (r->files.len >= COVERAGE_MAX_FILES) {
            why = "too many files";
            break;
        }
        qsort(pairs.items, pairs.len / 2, 2 * sizeof(u64), cmp_u64_pair);
        CoverageFile f = {.path = keep(r->arena, blocks.items[i].file)};
        for (usize k = 0; k < pairs.len; k += 2) {
            if (f.lines.len && array_last(&f.lines).line == pairs.items[k]) {
                array_last(&f.lines).hits = MAX(array_last(&f.lines).hits, pairs.items[k + 1]);
                continue;
            }
            CoverageLine l = {.line = (u32)pairs.items[k], .hits = pairs.items[k + 1]};
            array_push(&f.lines, l);
        }
        array_push(&r->files, f);
        i = j;
    }
    array_free(&pairs);
    array_free(&blocks);
    if (why) return fail(r, error, why, 0);
    normalize(r);
    return true;
}

bool coverage_parse(Str text, CoverageReport *r, Str *error) {
    switch (coverage_detect(text)) {
    case COVERAGE_FORMAT_LCOV:
        return coverage_parse_lcov(text, r, error);
    case COVERAGE_FORMAT_COBERTURA:
        return coverage_parse_cobertura(text, r, error);
    case COVERAGE_FORMAT_GO:
        return coverage_parse_go(text, r, error);
    default:
        return fail(r, error, "not a coverage report: LCOV, Cobertura XML or a Go profile", 0);
    }
}

// --- merging and writing ------------------------------------------------------------------

void coverage_merge(CoverageReport *into, const CoverageReport *from) {
    for (usize i = 0; i < from->files.len && into->files.len < COVERAGE_MAX_FILES; i++) {
        const CoverageFile *src = &from->files.items[i];
        CoverageFile f = {.path = str_dup(into->arena, src->path)};
        array_append(&f.lines, src->lines.items, src->lines.len);
        for (usize k = 0; k < src->branches.len; k++) {
            CoverageBranch b = src->branches.items[k];
            b.name = str_dup(into->arena, b.name);
            array_push(&f.branches, b);
        }
        for (usize k = 0; k < src->functions.len; k++) {
            CoverageFunction fn = src->functions.items[k];
            fn.name = str_dup(into->arena, fn.name);
            array_push(&f.functions, fn);
        }
        array_push(&into->files, f);
    }
    normalize(into);
}

Str coverage_write_lcov(const CoverageReport *r, Arena *arena) {
    Array(char) out = {0};
    ArenaMark scratch;
#define PUT(...)                                                                                   \
    do {                                                                                           \
        Str s_ = str_fmt(scratch.arena, __VA_ARGS__);                                              \
        array_append(&out, s_.ptr, s_.len);                                                        \
    } while (0)
// A name goes out byte for byte: formatted, it would end at a NUL, and two names be one.
#define PUT_NAME(name) array_append(&out, (name).ptr, (name).len)
    for (usize i = 0; i < r->files.len; i++) {
        const CoverageFile *f = &r->files.items[i];
        scratch = scratch_begin(arena);
        PUT("SF:");
        PUT_NAME(f->path);
        PUT("\n");
        for (usize k = 0; k < f->functions.len; k++) {
            const CoverageFunction *fn = &f->functions.items[k];
            if (!fn->line) continue;
            PUT("FN:%u,", fn->line);
            PUT_NAME(fn->name);
            PUT("\n");
        }
        for (usize k = 0; k < f->functions.len; k++) {
            const CoverageFunction *fn = &f->functions.items[k];
            PUT("FNDA:%llu,", (unsigned long long)fn->hits);
            PUT_NAME(fn->name);
            PUT("\n");
        }
        for (usize k = 0; k < f->branches.len; k++) {
            const CoverageBranch *b = &f->branches.items[k];
            PUT("BRDA:%u,0,", b->line);
            if (b->name.len)
                PUT_NAME(b->name);
            else
                PUT("%u", b->index);
            PUT(",%llu\n", (unsigned long long)b->hits);
        }
        CoverageTotals t = coverage_file_totals(f);
        for (usize k = 0; k < f->lines.len; k++)
            PUT("DA:%u,%llu\n", f->lines.items[k].line, (unsigned long long)f->lines.items[k].hits);
        PUT("LF:%llu\nLH:%llu\nBRF:%llu\nBRH:%llu\nend_of_record\n", (unsigned long long)t.lines,
            (unsigned long long)t.covered, (unsigned long long)t.branches,
            (unsigned long long)t.taken);
        scratch_end(scratch);
    }
#undef PUT_NAME
#undef PUT
    Str result = str_dup(arena, (Str){out.items, out.len});
    array_free(&out);
    return result;
}

// --- lookups ------------------------------------------------------------------------------

const CoverageFile *coverage_find(const CoverageReport *r, Str path) {
    usize lo = 0, hi = r->files.len;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        int c = str_cmp(r->files.items[mid].path, path);
        if (!c) return &r->files.items[mid];
        if (c < 0) // mutate: ignore (equal was returned above)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

const CoverageLine *coverage_line(const CoverageFile *f, u32 line) {
    usize lo = 0, hi = f->lines.len;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        u32 l = f->lines.items[mid].line;
        if (l == line) return &f->lines.items[mid];
        if (l < line) // mutate: ignore (equal was returned above)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

bool coverage_line_partial(const CoverageLine *l) {
    return l->hits > 0 && l->taken < l->branches;
}

// --- paths --------------------------------------------------------------------------------

// An absolute path with "." and ".." parts and doubled slashes gone. "" when ".." climbs past
// the top.
static Str clean_path(Arena *arena, Str path) {
    Str parts[256];
    u32 n = 0;
    usize i = 0;
    while (i < path.len) {
        while (i < path.len && path.ptr[i] == '/') i++;
        usize start = i;
        while (i < path.len && path.ptr[i] != '/') i++;
        Str part = str_sub(path, start, i);
        if (!part.len || str_eq(part, S("."))) continue;
        if (str_eq(part, S(".."))) {
            if (!n) return S("");
            n--;
            continue;
        }
        if (n == ARRAY_LEN(parts)) return S("");
        parts[n++] = part;
    }
    Str out = S("");
    for (u32 k = 0; k < n; k++) out = str_fmt(arena, "%.*s/%.*s", STR_ARG(out), STR_ARG(parts[k]));
    return out;
}

static bool is_absolute(Str path) {
    return path.len && path.ptr[0] == '/';
}

// An absolute path that is a file of the project, as a path relative to its folder.
static bool inside(const CoveragePaths *p, Str abs, Arena *arena, Str *out) {
    Str clean = clean_path(arena, abs);
    if (clean.len <= p->root.len + 1 || !str_starts_with(clean, p->root) ||
        clean.ptr[p->root.len] != '/')
        return false;
    if (!p->exists || !p->exists(p->user, clean)) return false;
    *out = str_sub(clean, p->root.len + 1, clean.len);
    return true;
}

static bool joined(const CoveragePaths *p, Str dir, Str path, Arena *arena, Str *out) {
    return dir.len && is_absolute(dir) &&
           inside(p, str_fmt(arena, "%.*s/%.*s", STR_ARG(dir), STR_ARG(path)), arena, out);
}

// The path as it is, then from the report's folder, the sources and the project's folder.
static bool direct(const CoveragePaths *p, Str path, Arena *arena, Str *out) {
    if (is_absolute(path)) return inside(p, path, arena, out);
    if (joined(p, p->report_dir, path, arena, out)) return true;
    for (u32 i = 0; i < p->root_count; i++) {
        Str src = p->roots[i];
        if (!is_absolute(src))
            src = str_fmt(arena, "%.*s/%.*s", STR_ARG(p->report_dir), STR_ARG(src));
        if (joined(p, src, path, arena, out)) return true;
    }
    return joined(p, p->root, path, arena, out);
}

static Str base_name(Str path) {
    usize i = path.len;
    while (i > 0 && path.ptr[i - 1] != '/') i--;
    return str_sub(path, i, path.len);
}

// Whether `file` is `suffix` or ends with "/suffix".
static bool ends_with_part(Str file, Str suffix) {
    if (!str_ends_with(file, suffix)) return false;
    return file.len == suffix.len || file.ptr[file.len - suffix.len - 1] == '/';
}

// The longest suffix of the path that ends exactly one of the project's files. The shortest
// suffix is the file's name, so only the files of that name are looked at.
static bool by_suffix(const CoveragePaths *p, Str path, Str *out) {
    Str name = base_name(path);
    if (!name.len) return false;
    // Where the path's parts start, from its end.
    usize starts[256];
    u32 nstarts = 0;
    for (usize i = path.len; i-- > 0 && nstarts < ARRAY_LEN(starts);)
        if (i == 0 || path.ptr[i - 1] == '/') {
            Str part = str_sub(path, i, path.len);
            if (part.ptr[0] == '.' &&
                (part.len == 1 || part.ptr[1] == '/' ||
                 (part.ptr[1] == '.' && (part.len == 2 || part.ptr[2] == '/'))))
                break; // "./" or "../": what is before says nothing of the project
            starts[nstarts++] = i;
        }
    // The files of that name, once: a project has few of each.
    U32Array named = {0};
    for (u32 i = 0; i < p->file_count; i++)
        if (str_eq(base_name(p->files[i]), name)) array_push(&named, i);
    bool ok = false;
    for (u32 k = nstarts; k-- > 0;) {
        Str suffix = str_sub(path, starts[k], path.len);
        u32 found = 0;
        Str match = S("");
        for (usize i = 0; i < named.len; i++) {
            if (!ends_with_part(p->files[named.items[i]], suffix)) continue;
            found++;
            match = p->files[named.items[i]];
        }
        if (found == 1) {
            *out = match;
            ok = true;
        }
        if (found) break; // more than one is ambiguous, and a shorter suffix only more so
    }
    array_free(&named);
    return ok;
}

bool coverage_resolve(const CoveragePaths *p, Str path, Arena *arena, Str *out) {
    path = str_trim(path);
    if (!path.len) return false;
    if (str_starts_with(path, S("file://")))
        path = str_sub(path, 7, path.len); // mutate: ignore (a doubled slash is cleaned away)
    if (direct(p, path, arena, out)) return true;
    for (u32 i = 0; i < p->map_count; i++) {
        Str from = p->map[2 * i], to = p->map[2 * i + 1];
        if (!from.len || !str_starts_with(path, from)) continue;
        Str mapped =
            str_fmt(arena, "%.*s%.*s", STR_ARG(to), STR_ARG(str_sub(path, from.len, path.len)));
        if (direct(p, mapped, arena, out)) return true;
    }
    return by_suffix(p, path, out);
}

// --- totals -------------------------------------------------------------------------------

CoverageTotals coverage_file_totals(const CoverageFile *f) {
    CoverageTotals t = {0};
    for (usize i = 0; i < f->lines.len; i++) {
        const CoverageLine *l = &f->lines.items[i];
        t.lines++;
        t.covered += l->hits > 0;
        t.branches += l->branches;
        t.taken += l->taken;
        t.partial += coverage_line_partial(l);
    }
    return t;
}

static void totals_add(CoverageTotals *a, const CoverageTotals *b) {
    a->lines += b->lines;
    a->covered += b->covered;
    a->branches += b->branches;
    a->taken += b->taken;
    a->partial += b->partial;
}

static int cmp_row(const void *a, const void *b) {
    return str_cmp(((const CoverageSummaryRow *)a)->path, ((const CoverageSummaryRow *)b)->path);
}

void coverage_summary(const CoverageReport *r, CoverageSummary *out) {
    array_clear(out);
    CoverageSummaryRow all = {S(""), true, {0}};
    array_push(out, all);
    for (usize i = 0; i < r->files.len; i++) {
        Str path = r->files.items[i].path;
        CoverageTotals t = coverage_file_totals(&r->files.items[i]);
        totals_add(&out->items[0].totals, &t);
        CoverageSummaryRow file = {path, false, t};
        array_push(out, file);
        for (usize k = 1; k < path.len; k++)
            if (path.ptr[k] == '/') {
                CoverageSummaryRow folder = {str_sub(path, 0, k), true, t};
                array_push(out, folder);
            }
    }
    qsort(out->items, out->len, sizeof *out->items, cmp_row);
    usize n = 0;
    for (usize i = 0; i < out->len; i++) {
        if (n && str_eq(out->items[n - 1].path, out->items[i].path))
            totals_add(&out->items[n - 1].totals, &out->items[i].totals);
        else
            out->items[n++] = out->items[i];
    }
    out->len = n;
}

const CoverageSummaryRow *coverage_summary_find(const CoverageSummary *s, Str path) {
    usize lo = 0, hi = s->len;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        int c = str_cmp(s->items[mid].path, path);
        if (!c) return &s->items[mid];
        if (c < 0) // mutate: ignore (equal was returned above)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

f64 coverage_percent(CoverageTotals t) {
    return t.lines ? 100.0 * (f64)t.covered / (f64)t.lines : -1;
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

CoverageTotals coverage_changed_lines(const CoverageFile *f, const u32 *changed, u32 count,
                                      U32Array *missed) {
    CoverageTotals t = {0};
    U32Array lines = {0};
    array_append(&lines, changed, count);
    if (lines.len > 1) qsort(lines.items, lines.len, sizeof *lines.items, cmp_u32);
    for (usize i = 0; i < lines.len; i++) {
        if (i && lines.items[i] == lines.items[i - 1]) continue;
        const CoverageLine *l = f ? coverage_line(f, lines.items[i]) : NULL;
        if (!l) continue;
        t.lines++;
        t.covered += l->hits > 0;
        t.branches += l->branches;
        t.taken += l->taken;
        t.partial += coverage_line_partial(l);
        if (missed && (!l->hits || coverage_line_partial(l))) array_push(missed, l->line);
    }
    array_free(&lines);
    return t;
}

// --- marks --------------------------------------------------------------------------------

static u64 line_hash(const Rope *text, u32 row) {
    u64 h = 0xcbf29ce484222325ull; // mutate: ignore (any constant makes a hash)
    RopeIter it;
    rope_iter_init(&it, text, rope_line_start(text, row), rope_line_end(text, row));
    Str chunk;
    while (rope_iter_next(&it, &chunk))
        for (usize i = 0; i < chunk.len; i++)
            h = (h ^ (u8)chunk.ptr[i]) *
                0x100000001b3ull; // mutate: ignore (any constant makes a hash)
    return h;
}

void coverage_marks_free(CoverageMarks *m) {
    array_free(&m->items); // mutate: ignore (a leak)
    m->buf = NULL;
    m->ops = 0;
}

void coverage_marks_attach(CoverageMarks *m, const Buffer *buf, const CoverageFile *f) {
    array_clear(&m->items);
    m->buf = buf;
    m->ops = buf_op_count(buf); // mutate: ignore (only saves a refresh that changes nothing)
    const Rope *text = buf_text(buf);
    u32 rows = rope_line_count(text);
    for (usize i = 0; f && i < f->lines.len; i++) {
        u32 row = f->lines.items[i].line - 1;
        if (row >= rows) break;
        CoverageMark mark = {buf_anchor_at(buf, rope_line_start(text, row), BIAS_RIGHT),
                             line_hash(text, row), row, f->lines.items[i]};
        array_push(&m->items, mark);
    }
}

void coverage_marks_refresh(CoverageMarks *m) {
    if (!m->buf || buf_op_count(m->buf) == m->ops) return;
    m->ops = buf_op_count(m->buf);
    const Rope *text = buf_text(m->buf);
    usize n = 0;
    for (usize i = 0; i < m->items.len; i++) {
        CoverageMark mark = m->items.items[i];
        TextPoint p = rope_offset_to_point(text, buf_anchor_offset(m->buf, mark.at));
        if (p.col != 0 || line_hash(text, p.row) != mark.hash) continue;
        // Anchors keep their order; two on one row are a line deleted onto one alike.
        if (n && m->items.items[n - 1].row >= p.row) continue;
        mark.row = p.row;
        m->items.items[n++] = mark;
    }
    m->items.len = n;
}

const CoverageMark *coverage_marks_on_row(const CoverageMarks *m, u32 row) {
    usize lo = 0, hi = m->items.len;
    while (lo < hi) {
        usize mid = (lo + hi) / 2;
        u32 r = m->items.items[mid].row;
        if (r == row) return &m->items.items[mid];
        if (r < row)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

CoverageMarkKind coverage_mark_kind(const CoverageLine *l, bool branches) {
    if (!l->hits) return COVERAGE_MARK_UNCOVERED;
    if (branches && coverage_line_partial(l)) return COVERAGE_MARK_PARTIAL;
    return COVERAGE_MARK_COVERED;
}

bool coverage_marks_step(const CoverageMarks *m, u32 row, int step, bool branches, u32 *out) {
    usize n = m->items.len;
    if (!n) return false;
    // The first mark past the row in the direction of the step, then round.
    usize start = 0;
    while (start < n && m->items.items[start].row <= row) start++;
    if (step < 0) {
        start = 0;
        while (start < n && m->items.items[start].row < row) start++;
        start = (start + n - 1) % n;
    } else {
        start %= n;
    }
    for (usize k = 0; k < n; k++) {
        usize i = step < 0 ? (start + n - k) % n : (start + k) % n;
        if (coverage_mark_kind(&m->items.items[i].line, branches) != COVERAGE_MARK_COVERED) {
            *out = m->items.items[i].row;
            return true;
        }
    }
    return false;
}
