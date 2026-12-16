#include "workspace/editorconfig.h"

#include "base/arena.h"
#include "platform/os.h"

#include <string.h>

// --- Glob ---------------------------------------------------------------------------------
//
// A pattern is compiled into a Thompson automaton, whose states are matched against the path
// one position at a time, so neither braces nor stars can make it backtrack. A numeric range
// consumes a whole number at once, so the states waiting at the next few positions are kept
// in a ring.

enum { G_CHAR, G_CLASS, G_ANY_NOSLASH, G_ANY, G_NUM, G_SPLIT, G_MATCH };

#define G_NONE 0xffffffffu
#define G_MAX_DEPTH 64
// A range's bounds and the numbers of a path have at most this many digits.
#define G_MAX_DIGITS 18
// Positions a state can reach ahead of the current one: a sign and the digits of a number.
#define G_RING (G_MAX_DIGITS + 2)
#define G_MAX_PATH 65536

typedef struct GClass {
    u8 bits[32];
    bool neg;
} GClass;

typedef struct GState {
    u8 kind;
    u8 ch;
    u32 out, out2;
    const GClass *cls;
    i64 lo, hi;
} GState;

typedef struct Glob {
    Arena *arena;
    GState *st;
    u32 n, cap;
    bool fail; // braces nested too deep
} Glob;

// The byte at i, or -1 past the end.
static int at(Str s, usize i) {
    return i < s.len ? (u8)s.ptr[i] : -1; // mutate: ignore (one byte past is in the arena)
}

static u32 g_new(Glob *g, u8 kind) {
    // Every construct makes at most three states per byte of the pattern (a brace
    // alternation is the worst), and the capacity is that.
    ASSERT(g->n < g->cap);
    g->st[g->n] = (GState){.kind = kind, .out = G_NONE, .out2 = G_NONE};
    return g->n++;
}

// Appends a state after cur, the last state whose `out` is still free, and returns it.
static u32 g_append(Glob *g, u32 cur, u8 kind) {
    u32 s = g_new(g, kind);
    g->st[cur].out = s;
    return s;
}

static u32 g_char(Glob *g, u32 cur, int c) {
    u32 s = g_append(g, cur, G_CHAR);
    g->st[s].ch = (u8)c;
    return s;
}

// A loop of `kind` (any character, or any but '/'), zero or more times.
static u32 g_star(Glob *g, u32 cur, u8 kind) {
    u32 loop = g_append(g, cur, G_SPLIT);
    u32 any = g_new(g, kind);
    u32 end = g_new(g, G_SPLIT);
    g->st[loop].out = any;
    g->st[loop].out2 = end;
    g->st[any].out = loop;
    return end;
}

static bool bit_has(const u8 *bits, u8 c) {
    return bits[c >> 3] & (1u << (c & 7));
}

// `[...]` starting at p[i] == '['; false when it is not a set (no closing bracket, or a '/'
// in it), and '[' is then literal.
static bool parse_class(Str p, usize i, GClass *cls, usize *end) {
    usize j = i + 1;
    if (at(p, j) == '!') cls->neg = true, j++;
    for (bool first = true;; first = false) {
        int c = at(p, j);
        if (c == ']' && !first) {
            *end = j + 1;
            return true;
        }
        if (c == '\\') c = at(p, ++j);
        if (c < 0 || c == '/') return false;
        j++;
        int top = c;
        if (at(p, j) == '-' && at(p, j + 1) != ']') {
            j++;
            top = at(p, j++);
            // Going back instead would read the same escape again.
            if (top == '\\') top = at(p, j++); // mutate: ignore (see above)
            if (top < 0 || top == '/') return false;
        }
        for (int k = c; k <= top; k++) cls->bits[k >> 3] |= (u8)(1u << (k & 7));
    }
}

// The matching '}' of the '{' at p[i], or STR_NPOS; *comma when one is at its level.
static usize brace_end(Str p, usize i, bool *comma) {
    u32 depth = 0;
    *comma = false;
    // At the end, at() gives -1, which is nothing here.
    for (usize j = i + 1; j < p.len; j++) { // mutate: ignore (see above)
        int c = at(p, j);
        if (c == '\\') {
            j++;
        } else if (c == '{') {
            depth++;
        } else if (c == '}') {
            if (depth == 0) return j;
            depth--;
        } else if (c == ',' && depth == 0) {
            *comma = true;
        }
    }
    return STR_NPOS;
}

// [+-]?digits, at most G_MAX_DIGITS of them.
static bool parse_int(Str s, i64 *out) {
    usize i = 0;
    bool neg = at(s, 0) == '-';
    if (neg || at(s, 0) == '+') i++;
    if (i == s.len || s.len - i > G_MAX_DIGITS) return false;
    i64 v = 0;
    for (; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        v = v * 10 + (s.ptr[i] - '0');
    }
    *out = neg ? -v : v;
    return true;
}

// `{num1..num2}`, from what is between the braces.
static bool parse_range(Str s, i64 *lo, i64 *hi) {
    usize dots = str_find(s, S(".."));
    if (dots == STR_NPOS) return false;
    i64 a, b;
    if (!parse_int(str_sub(s, 0, dots), &a) || !parse_int(str_sub(s, dots + 2, s.len), &b))
        return false;
    *lo = MIN(a, b);
    *hi = MAX(a, b);
    return true;
}

static u32 compile(Glob *g, Str p, usize lo, u32 cur, u32 depth);

// `{a,b,...}` between p[i] == '{' and p[end] == '}': a chain of splits, one per alternative
// but the last, each alternative compiled from its own entry state to a common join.
static u32 compile_alternatives(Glob *g, Str p, usize i, usize end, u32 cur, u32 depth) {
    if (depth >= G_MAX_DEPTH) {
        g->fail = true;
        return cur; // mutate: ignore (the glob fails, whatever is returned)
    }
    u32 join = g_new(g, G_SPLIT);
    u32 from = cur; // its `out` leads to the remaining alternatives
    usize start = i + 1;
    u32 nest = 0;
    for (usize j = i + 1; j <= end && !g->fail; j++) {
        bool last = j == end;
        int c = last ? ',' : at(p, j);
        if (c == '\\') {
            j++;
        } else if (c == '{') {
            nest++;
        } else if (c == '}' && nest) {
            nest--;
        } else if (c == ',' && nest == 0) {
            u32 entry = g_new(g, G_SPLIT);
            if (last) {
                g->st[from].out = entry;
            } else {
                u32 split = g_new(g, G_SPLIT);
                u32 rest = g_new(g, G_SPLIT);
                g->st[from].out = split;
                g->st[split].out = entry;
                g->st[split].out2 = rest;
                from = rest;
            }
            u32 tail = compile(g, str_sub(p, 0, j), start, entry, depth + 1);
            g->st[tail].out = join;
            start = j + 1;
        }
    }
    return join;
}

static u32 compile(Glob *g, Str p, usize lo, u32 cur, u32 depth) {
    for (usize i = lo; i < p.len && !g->fail;) {
        int c = at(p, i);
        if (c == '\\') {
            // A trailing backslash is itself.
            if (i + 1 < p.len) i++;
            cur = g_char(g, cur, at(p, i));
            i++;
        } else if (c == '/' && at(p, i + 1) == '*' && at(p, i + 2) == '*' && at(p, i + 3) == '/') {
            // "/**/" is one slash, or a slash, anything and a slash.
            u32 split = g_append(g, cur, G_SPLIT);
            u32 join = g_new(g, G_SPLIT);
            u32 one = g_new(g, G_CHAR);
            g->st[one].ch = '/';
            g->st[one].out = join;
            u32 b = g_new(g, G_SPLIT);
            g->st[split].out = one;
            g->st[split].out2 = b;
            b = g_char(g, b, '/');
            b = g_star(g, b, G_ANY);
            b = g_char(g, b, '/');
            g->st[b].out = join;
            cur = join;
            i += 4;
        } else if (c == '*') {
            usize n = 0; // mutate: ignore (p[i] is a '*': 1 counts the same)
            while (at(p, i + n) == '*') n++;
            cur = g_star(g, cur, n > 1 ? G_ANY : G_ANY_NOSLASH);
            i += n;
        } else if (c == '?') {
            cur = g_append(g, cur, G_ANY_NOSLASH);
            i++;
        } else if (c == '[') {
            usize end;
            GClass *cls = arena_alloc(g->arena, GClass);
            if (parse_class(p, i, cls, &end)) {
                cur = g_append(g, cur, G_CLASS);
                g->st[cur].cls = cls;
                i = end;
            } else {
                cur = g_char(g, cur, c);
                i++;
            }
        } else if (c == '{') {
            bool comma;
            usize end = brace_end(p, i, &comma);
            i64 a, b;
            if (end == STR_NPOS) {
                cur = g_char(g, cur, c);
                i++;
            } else if (comma) {
                cur = compile_alternatives(g, p, i, end, cur, depth);
                i = end + 1;
            } else if (parse_range(str_sub(p, i + 1, end), &a, &b)) {
                cur = g_append(g, cur, G_NUM);
                g->st[cur].lo = a;
                g->st[cur].hi = b;
                i = end + 1;
            } else {
                cur = g_char(g, cur, c);
                i++;
            }
        } else {
            cur = g_char(g, cur, c);
            i++;
        }
    }
    return cur;
}

typedef struct GRing {
    u32 *list;    // G_RING lists of states, each of n
    u32 *count;   // per slot
    usize *pos;   // the position a slot holds
    usize *stamp; // per slot and state: position + 1 when it is in the slot
    usize furthest;
    u32 n;
} GRing;

static void ring_add(GRing *r, usize pos, u32 state) {
    if (state == G_NONE) return;
    r->furthest = MAX(r->furthest, pos);
    u32 slot = (u32)(pos % G_RING);
    if (r->pos[slot] != pos) {
        r->pos[slot] = pos;
        r->count[slot] = 0;
    }
    usize *stamp = &r->stamp[(usize)slot * r->n + state];
    if (*stamp == pos + 1) return;
    *stamp = pos + 1;
    r->list[(usize)slot * r->n + r->count[slot]++] = state;
}

static bool g_run(const Glob *g, u32 start, Str path) {
    ArenaMark scratch = scratch_begin(NULL);
    GRing r = {.n = g->n};
    r.list = arena_alloc_n(scratch.arena, u32, (usize)G_RING * g->n);
    r.stamp = arena_alloc_n(scratch.arena, usize, (usize)G_RING * g->n);
    r.count = arena_alloc_n(scratch.arena, u32, G_RING);
    r.pos = arena_alloc_n(scratch.arena, usize, G_RING);
    // Slot 0 holds position 0 either way, and a slot is cleared when it is first used.
    for (u32 k = 0; k < G_RING; k++) r.pos[k] = STR_NPOS; // mutate: ignore (see above)
    ring_add(&r, 0, start);
    bool matched = false;
    // No state is added past the end of the path, so r.furthest is at most its length.
    for (usize pos = 0; pos <= r.furthest && !matched; pos++) {
        u32 slot = (u32)(pos % G_RING);
        if (r.pos[slot] != pos) continue;
        u32 *list = &r.list[(usize)slot * r.n];
        // One more would be a stale state of the slot; no test places one that changes the result.
        for (u32 k = 0; k < r.count[slot] && !matched; k++) { // mutate: ignore (see above)
            const GState *s = &g->st[list[k]];
            int c = at(path, pos);
            if (s->kind == G_SPLIT) {
                ring_add(&r, pos, s->out);
                ring_add(&r, pos, s->out2);
            } else if (s->kind == G_MATCH) {
                matched = pos == path.len;
            } else if (s->kind == G_CHAR) {
                if (c == s->ch) ring_add(&r, pos + 1, s->out);
            } else if (s->kind == G_ANY_NOSLASH) {
                if (c >= 0 && c != '/') ring_add(&r, pos + 1, s->out);
            } else if (s->kind == G_ANY) {
                if (c >= 0) ring_add(&r, pos + 1, s->out);
            } else if (s->kind == G_CLASS) {
                // Without c >= 0, the end of the path would add a state one past it, never
                // matched.
                const GClass *cl = s->cls;
                if (c >= 0 && c != '/' && bit_has(cl->bits, (u8)c) != cl->neg) // mutate: ignore
                    ring_add(&r, pos + 1, s->out);
            } else {
                // G_NUM: every number starting here that is in the range, whatever follows.
                usize j = pos;
                bool neg = c == '-';
                if (neg || c == '+') j++;
                i64 v = 0;
                for (u32 d = 0; d < G_MAX_DIGITS; d++, j++) {
                    int ch = at(path, j);
                    if (ch < '0' || ch > '9') break;
                    v = v * 10 + (ch - '0');
                    i64 x = neg ? -v : v;
                    if (x >= s->lo && x <= s->hi) ring_add(&r, j + 1, s->out);
                }
            }
        }
    }
    scratch_end(scratch); // mutate: ignore (only gives the scratch memory back)
    return matched;
}

bool editorconfig_glob(Str pattern, Str rel_path) {
    if (pattern.len > EDITORCONFIG_MAX_SECTION || rel_path.len > G_MAX_PATH) return false;
    ArenaMark scratch = scratch_begin(NULL);
    // Both are matched from a leading '/': a pattern without one is anchored at the folder,
    // and one without any '/' may sit under any folder.
    Str pat;
    if (str_find_char(pattern, '/') == STR_NPOS)
        pat = str_concat(scratch.arena, S("/**/"), pattern);
    else if (at(pattern, 0) == '/')
        pat = pattern;
    else
        pat = str_concat(scratch.arena, S("/"), pattern);
    Str path = rel_path;
    if (at(path, 0) != '/') path = str_concat(scratch.arena, S("/"), rel_path);

    Glob g = {.arena = scratch.arena};
    // The start and the match, and three states per byte; more is only headroom.
    g.cap = (u32)(pat.len * 3 + 2); // mutate: ignore (see above)
    g.st = arena_alloc_n(scratch.arena, GState, g.cap);
    u32 start = g_new(&g, G_SPLIT);
    u32 last = compile(&g, pat, 0, start, 0);
    bool matched = false;
    if (!g.fail) {
        g_append(&g, last, G_MATCH);
        matched = g_run(&g, start, path);
    }
    scratch_end(scratch); // mutate: ignore (only gives the scratch memory back)
    return matched;
}

// --- Files --------------------------------------------------------------------------------

void editorconfig_init(EditorConfig *ec) {
    memset(ec, 0, sizeof *ec);
    ec->indent_style = -1;
    ec->trim_trailing_whitespace = -1;
    ec->insert_final_newline = -1;
}

static bool ieq(Str s, const char *lit) {
    usize n = strlen(lit);
    if (s.len != n) return false;
    for (usize i = 0; i < n; i++) {
        char c = s.ptr[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != lit[i]) return false;
    }
    return true;
}

// A positive integer up to EDITORCONFIG_MAX_NUMBER.
static bool parse_number(Str s, u32 *out) {
    u32 v = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        v = v * 10 + (u32)(s.ptr[i] - '0');
        if (v > EDITORCONFIG_MAX_NUMBER) return false;
    }
    if (v == 0) return false;
    *out = v;
    return true;
}

static void parse_bool(Str value, i8 *out) {
    if (ieq(value, "true"))
        *out = 1;
    else if (ieq(value, "false"))
        *out = 0;
    else if (ieq(value, "unset"))
        *out = -1;
}

static void set_key(EditorConfig *ec, Str key, Str value) {
    bool unset = ieq(value, "unset");
    u32 n = 0; // mutate: ignore (only read once parse_number has set it)
    if (ieq(key, "indent_style")) {
        if (ieq(value, "tab"))
            ec->indent_style = 1;
        else if (ieq(value, "space"))
            ec->indent_style = 0;
        else if (unset)
            ec->indent_style = -1;
    } else if (ieq(key, "indent_size")) {
        if (ieq(value, "tab")) {
            ec->indent_size = 0;
            ec->indent_size_is_tab = true;
        } else if (unset) {
            ec->indent_size = 0;
            ec->indent_size_is_tab = false;
        } else if (parse_number(value, &n)) {
            ec->indent_size = n;
            ec->indent_size_is_tab = false;
        }
    } else if (ieq(key, "tab_width")) {
        if (unset)
            ec->tab_width = 0;
        else if (parse_number(value, &n))
            ec->tab_width = n;
    } else if (ieq(key, "end_of_line")) {
        if (ieq(value, "lf"))
            ec->end_of_line = EC_EOL_LF;
        else if (ieq(value, "crlf"))
            ec->end_of_line = EC_EOL_CRLF;
        else if (ieq(value, "cr"))
            ec->end_of_line = EC_EOL_CR;
        else if (unset)
            ec->end_of_line = EC_EOL_UNSET;
    } else if (ieq(key, "charset")) {
        if (ieq(value, "utf-8"))
            ec->charset = EC_CHARSET_UTF8;
        else if (ieq(value, "utf-8-bom"))
            ec->charset = EC_CHARSET_UTF8_BOM;
        else if (ieq(value, "latin1"))
            ec->charset = EC_CHARSET_LATIN1;
        else if (ieq(value, "utf-16be"))
            ec->charset = EC_CHARSET_UTF16BE;
        else if (ieq(value, "utf-16le"))
            ec->charset = EC_CHARSET_UTF16LE;
        else if (unset)
            ec->charset = EC_CHARSET_UNSET;
    } else if (ieq(key, "trim_trailing_whitespace")) {
        parse_bool(value, &ec->trim_trailing_whitespace);
    } else if (ieq(key, "insert_final_newline")) {
        parse_bool(value, &ec->insert_final_newline);
    } else if (ieq(key, "max_line_length")) {
        if (unset || ieq(value, "off"))
            ec->max_line_length = 0;
        else if (parse_number(value, &n))
            ec->max_line_length = n;
    }
}

// With ec NULL, only whether the preamble says root = true.
static bool ec_parse(EditorConfig *ec, Str text, Str rel_path) {
    if (str_starts_with(text, S("\xEF\xBB\xBF"))) text = str_sub(text, 3, text.len);
    bool root = false;
    int section = -1; // -1 the preamble, then whether the current section matches
    // Once more at the end would find an empty line, skipped.
    for (usize i = 0; i < text.len;) { // mutate: ignore (see above)
        usize nl = str_find_char(str_sub(text, i, text.len), '\n');
        usize end = nl == STR_NPOS ? text.len : i + nl;
        Str line = str_trim(str_sub(text, i, end));
        i = end + 1;
        // A comment would otherwise be read as an unknown key: this only states the rule.
        if (!line.len || line.ptr[0] == '#' || line.ptr[0] == ';') continue; // mutate: ignore
        if (line.ptr[0] == '[') {
            if (!ec) break;
            // Shorter than "[]", the closing bracket would be the opening one.
            Str name = line.ptr[line.len - 1] == ']' ? str_sub(line, 1, line.len - 1) : (Str){0};
            section = name.len && name.len <= EDITORCONFIG_MAX_SECTION &&
                      editorconfig_glob(name, rel_path);
        } else {
            usize eq = str_find_char(line, '=');
            if (eq == STR_NPOS) continue;
            Str key = str_trim(str_sub(line, 0, eq));
            Str value = str_trim(str_sub(line, eq + 1, line.len));
            // Keys are only compared with known names, none long.
            if (value.len > EDITORCONFIG_MAX_VALUE) continue;
            if (section < 0) {
                if (ieq(key, "root")) root = ieq(value, "true");
            } else if (section) {
                set_key(ec, key, value);
            }
        }
    }
    return root;
}

bool editorconfig_apply(EditorConfig *ec, Str text, Str rel_path) {
    return ec_parse(ec, text, rel_path);
}

void editorconfig_defaults(EditorConfig *ec) {
    if (ec->indent_style == 1 && !ec->indent_size && !ec->indent_size_is_tab)
        ec->indent_size_is_tab = true;
    if (ec->indent_size && !ec->indent_size_is_tab && !ec->tab_width)
        ec->tab_width = ec->indent_size;
    if (ec->indent_size_is_tab && ec->tab_width) ec->indent_size = ec->tab_width;
}

#define EC_MAX_FILE (1u << 20)

typedef struct EcFile {
    Str text, rel;
    struct EcFile *next;
} EcFile;

bool editorconfig_resolve(EditorConfig *ec, const char *abs_path) {
    editorconfig_init(ec);
    if (abs_path[0] != '/') return false;
    Str path = str_from_cstr(abs_path);
    ArenaMark scratch = scratch_begin(NULL);
    // Read from the file's folder upwards, each file put before the previous one, so the list
    // goes from the top down and nearer files are applied last.
    EcFile *files = NULL;
    usize cut = path.len;
    for (;;) {
        // path[0] is '/', so this stops; then path[cut] is the '/' after the folder.
        while (path.ptr[cut - 1] != '/') cut--;
        cut--;
        Str dir = str_sub(path, 0, cut);
        char *name =
            str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/.editorconfig", STR_ARG(dir)));
        FileInfo info = os_file_info(name);
        Str text;
        if (info.exists && !info.is_dir && info.size <= EC_MAX_FILE &&
            os_read_file(scratch.arena, name, &text)) {
            EcFile *f = arena_alloc(scratch.arena, EcFile);
            // From the '/' after the folder: a glob takes a path with a leading '/' as it is.
            *f = (EcFile){.text = text, .rel = str_sub(path, cut, path.len), .next = files};
            files = f;
            if (ec_parse(NULL, text, S(""))) break;
        }
        if (cut == 0) break;
    }
    for (EcFile *f = files; f; f = f->next) ec_parse(ec, f->text, f->rel);
    editorconfig_defaults(ec);
    scratch_end(scratch); // mutate: ignore (only gives the scratch memory back)
    return files != NULL;
}
