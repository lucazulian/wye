#include "workspace/ignore.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/utf8.h"

typedef struct Rule {
    Str dir;     // directory of the .gitignore, "" for the root
    Str pattern; // without the leading '!', leading '/' and trailing '/'
    bool negated;
    bool dir_only;
    // Anchored patterns are matched against the whole path below dir, the
    // others against the last component only.
    bool anchored;
} Rule;

struct IgnoreSet {
    Arena *arena;
    Array(Rule) rules;
};

IgnoreSet *ignore_new(void) {
    IgnoreSet *set = calloc(1, sizeof *set);
    ASSERT(set);
    set->arena = arena_new(0);
    return set;
}

void ignore_free(IgnoreSet *set) {
    if (!set) return;
    arena_free(set->arena);
    array_free(&set->rules);
    free(set);
}

// Trailing spaces are dropped unless escaped ("foo\ " keeps one space).
static Str trim_trailing_spaces(Str line) {
    while (line.len > 0 && line.ptr[line.len - 1] == ' ') {
        usize backslashes = 0;
        while (backslashes < line.len - 1 && line.ptr[line.len - 2 - backslashes] == '\\')
            backslashes++;
        if (backslashes % 2 == 1) break;
        line.len--;
    }
    return line;
}

static void add_line(IgnoreSet *set, Str dir, Str line) {
    if (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
    line = trim_trailing_spaces(line);
    if (line.len == 0 || line.ptr[0] == '#') return;
    Rule rule = {.dir = dir};
    if (line.ptr[0] == '!') {
        rule.negated = true;
        line = str_sub(line, 1, line.len);
    }
    if (line.len > 0 && line.ptr[line.len - 1] == '/') {
        rule.dir_only = true;
        line.len--;
    }
    // A slash at the start or in the middle ties the pattern to dir.
    rule.anchored = str_find_char(line, '/') != STR_NPOS;
    if (line.len > 0 && line.ptr[0] == '/') line = str_sub(line, 1, line.len);
    if (line.len == 0) return;
    // "a/**" matches everything inside a but not a itself, unlike the other
    // uses of "**", which may match nothing: spell it "a/**/*".
    if (str_ends_with(line, S("/**")))
        line = str_concat(set->arena, line, S("/*"));
    else
        line = str_dup(set->arena, line);
    rule.pattern = line;
    array_push(&set->rules, rule);
}

void ignore_add(IgnoreSet *set, Str dir, Str contents) {
    dir = str_dup(set->arena, dir);
    while (contents.len > 0) {
        usize eol = str_find_char(contents, '\n');
        Str line = str_sub(contents, 0, eol == STR_NPOS ? contents.len : eol);
        add_line(set, dir, line);
        contents = str_sub(contents, line.len + 1, contents.len);
    }
}

// Parses the bracket expression whose '[' is at pat[open]. Returns the offset
// just past its ']', or 0 when it is not terminated (the '[' is then an
// ordinary character). *hit (may be NULL) tells whether c belongs to it.
static usize match_bracket(Str pat, usize open, u8 c, bool *hit) {
    usize i = open + 1;
    bool negated = i < pat.len && (pat.ptr[i] == '!' || pat.ptr[i] == '^');
    if (negated) i++;
    bool found = false;
    // A ']' right after the opening (or the negation) is a member.
    for (bool first = true;; first = false) {
        if (i >= pat.len) return 0;
        if (pat.ptr[i] == ']' && !first) break;
        if (pat.ptr[i] == '\\' && i + 1 < pat.len) i++;
        u8 lo = (u8)pat.ptr[i++], hi = lo;
        if (i + 1 < pat.len && pat.ptr[i] == '-' && pat.ptr[i + 1] != ']') {
            i++;
            if (pat.ptr[i] == '\\' && i + 1 < pat.len) i++;
            hi = (u8)pat.ptr[i++];
        }
        if (c >= lo && c <= hi) found = true;
    }
    if (hit) *hit = found != negated;
    return i + 1;
}

// Glob match of one path component: neither side contains a '/'. Only the
// last '*' ever needs to be retried, so this is quadratic at worst.
static bool match_component(Str pat, Str text) {
    usize pi = 0, ti = 0;
    usize star_pi = STR_NPOS, star_ti = 0;
    while (ti < text.len) {
        if (pi < pat.len) {
            char pc = pat.ptr[pi];
            if (pc == '*') {
                star_pi = ++pi;
                star_ti = ti;
                continue;
            }
            usize next_pi = pi + 1, bracket_end = 0;
            bool hit = true, wild = true;
            if (pc == '[') bracket_end = match_bracket(pat, pi, (u8)text.ptr[ti], &hit);
            if (bracket_end) {
                next_pi = bracket_end;
            } else if (pc != '?') {
                if (pc == '\\' && pi + 1 < pat.len) pc = pat.ptr[pi + 1], next_pi = pi + 2;
                hit = pc == text.ptr[ti];
                wild = false;
            }
            if (hit) {
                pi = next_pi;
                ti++;
                // '?' and brackets stand for a whole code point.
                while (wild && ti < text.len && !utf8_is_boundary((u8)text.ptr[ti])) ti++;
                continue;
            }
        }
        if (star_pi == STR_NPOS) return false;
        pi = star_pi;
        ti = ++star_ti;
    }
    while (pi < pat.len && pat.ptr[pi] == '*') pi++;
    return pi == pat.len;
}

// Path component starting at offset pos (pos <= s.len).
static Str component_at(Str s, usize pos) {
    usize end = pos;
    while (end < s.len && s.ptr[end] != '/') end++;
    return str_sub(s, pos, end);
}

// Same for a pattern, where a '/' that is escaped or inside a bracket
// expression ("a[/x]b") does not separate components.
static Str pattern_component_at(Str pat, usize pos) {
    usize end = pos;
    while (end < pat.len && pat.ptr[end] != '/') {
        usize bracket_end = pat.ptr[end] == '[' ? match_bracket(pat, end, 0, NULL) : 0;
        if (bracket_end)
            end = bracket_end;
        else if (pat.ptr[end] == '\\' && end + 1 < pat.len)
            end += 2;
        else
            end++;
    }
    return str_sub(pat, pos, end);
}

// Matches a pattern with slashes against a path, component by component. A
// "**" component stands for any number of components, including none. The
// offsets are component starts; len + 1 means "past the last component".
static bool match_path(Str pat, Str path) {
    usize pi = 0, ti = 0;
    usize star_pi = STR_NPOS, star_ti = 0;
    while (ti <= path.len) {
        if (pi <= pat.len) {
            Str pc = pattern_component_at(pat, pi);
            if (str_eq(pc, S("**"))) {
                pi += pc.len + 1;
                star_pi = pi;
                star_ti = ti;
                continue;
            }
            Str tc = component_at(path, ti);
            if (match_component(pc, tc)) {
                pi += pc.len + 1;
                ti += tc.len + 1;
                continue;
            }
        }
        if (star_pi == STR_NPOS) return false;
        // Let the last "**" swallow one more component and try again.
        star_ti += component_at(path, star_ti).len + 1;
        pi = star_pi;
        ti = star_ti;
    }
    while (pi <= pat.len && str_eq(pattern_component_at(pat, pi), S("**"))) pi += 3;
    return pi > pat.len;
}

static bool rule_matches(const Rule *rule, Str path, bool is_dir) {
    if (rule->dir_only && !is_dir) return false;
    // The rule only sees paths strictly below its own directory.
    if (rule->dir.len > 0) {
        if (path.len <= rule->dir.len || path.ptr[rule->dir.len] != '/') return false;
        if (!str_starts_with(path, rule->dir)) return false;
        path = str_sub(path, rule->dir.len + 1, path.len);
    }
    if (rule->anchored) return match_path(rule->pattern, path);
    usize base = path.len;
    while (base > 0 && path.ptr[base - 1] != '/') base--;
    return match_component(rule->pattern, str_sub(path, base, path.len));
}

bool ignore_match(const IgnoreSet *set, Str rel_path, bool is_dir) {
    if (rel_path.len == 0) return false;
    // The last rule that matches decides.
    for (usize i = set->rules.len; i-- > 0;) {
        const Rule *rule = &set->rules.items[i];
        if (rule_matches(rule, rel_path, is_dir)) return !rule->negated;
    }
    return false;
}

bool ignore_match_within(const IgnoreSet *set, Str rel_path) {
    for (usize i = 1; i < rel_path.len; i++)
        if (rel_path.ptr[i] == '/' && ignore_match(set, str_sub(rel_path, 0, i), true)) return true;
    return ignore_match(set, rel_path, false) && ignore_match(set, rel_path, true);
}

Str ignore_rule_for(Arena *arena, Str rel_path, bool is_dir) {
    if (!rel_path.len || str_find_char(rel_path, '\n') != STR_NPOS ||
        str_find_char(rel_path, '\r') != STR_NPOS)
        return S("");
    // The spaces a line ends with are dropped by git unless each has a backslash; a folder's
    // line ends with its slash, so there the spaces are in the middle.
    usize kept_spaces = rel_path.len;
    while (!is_dir && kept_spaces > 0 && rel_path.ptr[kept_spaces - 1] == ' ') kept_spaces--;
    char *out = arena_alloc_n(arena, char, 2 * rel_path.len + 2);
    usize n = 0;
    out[n++] = '/';
    for (usize i = 0; i < rel_path.len; i++) {
        char c = rel_path.ptr[i];
        if (c == '\\' || c == '*' || c == '?' || c == '[' || i >= kept_spaces) out[n++] = '\\';
        out[n++] = c;
    }
    if (is_dir) out[n++] = '/';
    return (Str){out, n};
}
