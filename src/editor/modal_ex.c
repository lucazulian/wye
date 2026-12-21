// The command line of Vim and Helix: a range, a command, its arguments. Commands that only the
// application can carry out (save, close, open, split) become its actions.
#include "editor/modal_internal.h"

#include "text/search.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ExRange {
    u32 first, last; // rows
    bool given;
} ExRange;

static void skip_blanks(Str s, usize *i) {
    while (*i < s.len && (s.ptr[*i] == ' ' || s.ptr[*i] == '\t')) (*i)++;
}

static bool read_number(Str s, usize *i, u32 *out) {
    if (*i >= s.len || s.ptr[*i] < '0' || s.ptr[*i] > '9') return false;
    u64 v = 0;
    while (*i < s.len && s.ptr[*i] >= '0' && s.ptr[*i] <= '9') {
        v = MIN(v * 10 + (u64)(s.ptr[*i] - '0'), (u64)UINT32_MAX);
        (*i)++;
    }
    *out = (u32)v;
    return true;
}

static bool mark_row(Modal *m, ModalText *t, char mark, u32 *row) {
    Buffer *buf = editor_buffer(m->ed);
    u32 at;
    if (mark >= 'a' && mark <= 'z' && (m->marks_set & (1u << (mark - 'a')))) {
        at = buf_anchor_offset(buf, m->marks[mark - 'a']);
    } else if ((mark == '<' || mark == '>') && m->gv_set) {
        u32 a = buf_anchor_offset(buf, m->gv_tail), b = buf_anchor_offset(buf, m->gv_head);
        at = mark == '<' ? MIN(a, b) : MAX(a, b);
    } else {
        return false;
    }
    *row = mt_row(t, at);
    return true;
}

// One address: a number, . $ 'x, followed by +n and -n. False when there is none or it is bad.
static bool read_address(Modal *m, ModalText *t, Str s, usize *i, u32 current, u32 *row,
                         bool *bad) {
    u32 last = mt_rows(t) - 1;
    i64 r;
    bool any = true;
    u32 n;
    if (*i < s.len && s.ptr[*i] == '.') {
        r = current;
        (*i)++;
    } else if (*i < s.len && s.ptr[*i] == '$') {
        r = last;
        (*i)++;
    } else if (*i + 1 < s.len && s.ptr[*i] == '\'') {
        u32 at;
        if (!mark_row(m, t, s.ptr[*i + 1], &at)) {
            *bad = true;
            return false;
        }
        r = at;
        *i += 2;
    } else if (read_number(s, i, &n)) {
        r = (i64)n - 1;
    } else if (*i < s.len && (s.ptr[*i] == '+' || s.ptr[*i] == '-')) {
        r = current;
    } else {
        any = false;
        r = current;
    }
    while (*i < s.len && (s.ptr[*i] == '+' || s.ptr[*i] == '-')) {
        bool plus = s.ptr[(*i)++] == '+';
        u32 by = 1;
        read_number(s, i, &by);
        r += plus ? (i64)by : -(i64)by;
        any = true;
    }
    if (!any) return false;
    *row = (u32)CLAMP(r, 0, (i64)last);
    return true;
}

static bool read_range(Modal *m, ModalText *t, Str s, usize *i, ExRange *out) {
    u32 current = mt_row(t, sel_head(editor_primary(m->ed)));
    *out = (ExRange){current, current, false};
    skip_blanks(s, i);
    if (*i < s.len && s.ptr[*i] == '%') {
        (*i)++;
        // Not mutated: Ranges are clamped to the last line, and % names them all either way.
        *out = (ExRange){0, mt_rows(t) - 1, true}; // mutate: ignore
        return true;
    }
    bool bad = false;
    u32 a;
    if (!read_address(m, t, s, i, current, &a, &bad)) return !bad;
    *out = (ExRange){a, a, true};
    if (*i < s.len && (s.ptr[*i] == ',' || s.ptr[*i] == ';')) {
        (*i)++;
        u32 b;
        if (!read_address(m, t, s, i, a, &b, &bad)) {
            if (bad) return false;
            b = a;
        }
        out->first = MIN(a, b);
        out->last = MAX(a, b);
    }
    return true;
}

// --- :s ---------------------------------------------------------------------------------

// Vim's replacement in Wye's: \1 is $1, & the whole match, \r a line break.
static Str vim_replacement(Arena *arena, Str r, bool regex) {
    ByteBuf out = {0};
    for (usize i = 0; i < r.len; i++) {
        char c = r.ptr[i];
        if (c == '\\' && i + 1 < r.len) {
            char d = r.ptr[++i];
            if (d >= '0' && d <= '9' && regex) {
                array_push(&out, (u8)'$');
                array_push(&out, (u8)d);
            } else if (d == 'r' || d == 'n') {
                array_push(&out, (u8)'\n');
            } else if (d == 't') {
                array_push(&out, (u8)'\t');
            } else {
                if (d == '$' && regex) array_push(&out, (u8)'$');
                array_push(&out, (u8)d);
            }
            continue;
        }
        if (c == '&' && regex) {
            array_append(&out, (const u8 *)"$0", 2);
            continue;
        }
        if (c == '$' && regex) {
            array_append(&out, (const u8 *)"$$", 2);
            continue;
        }
        array_push(&out, (u8)c);
    }
    Str s = str_dup(arena, (Str){(const char *)out.items, out.len});
    // Not mutated: A leak: LeakSanitizer does not run on macOS.
    array_free(&out); // mutate: ignore
    return s;
}

// The text up to the next delimiter that is not escaped; an escaped delimiter is itself.
static Str read_part(Arena *arena, Str s, usize *i, char delim, bool *closed) {
    ByteBuf out = {0};
    *closed = false;
    while (*i < s.len) {
        char c = s.ptr[*i];
        if (c == delim) {
            (*i)++;
            *closed = true;
            break;
        }
        if (c == '\\' && *i + 1 < s.len && s.ptr[*i + 1] == delim) {
            array_push(&out, (u8)delim);
            *i += 2;
            continue;
        }
        if (c == '\\' && *i + 1 < s.len) {
            array_push(&out, (u8)c);
            array_push(&out, (u8)s.ptr[*i + 1]);
            *i += 2;
            continue;
        }
        array_push(&out, (u8)c);
        (*i)++;
    }
    Str r = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return r;
}

static void substitute(Modal *m, ModalText *t, ExRange range, Str args) {
    ArenaMark scratch = scratch_begin(NULL);
    usize i = 0;
    skip_blanks(args, &i);
    Str pattern = {0}, replacement = {0};
    bool global = m->sh->options.substitute_global, have_case = false, match_case = false;
    bool lw;
    if (i < args.len && !(args.ptr[i] >= 'a' && args.ptr[i] <= 'z') && args.ptr[i] != '&') {
        char delim = args.ptr[i++];
        bool closed;
        pattern = read_part(scratch.arena, args, &i, delim, &closed);
        replacement = closed ? read_part(scratch.arena, args, &i, delim, &closed) : S("");
    } else {
        // :s and & alone: the last substitution again, with the last pattern.
        if (i < args.len && args.ptr[i] == '&') i++;
        if (!m->sh->sub_set) {
            modal_message(m, "no previous substitution");
            scratch_end(scratch);
            return;
        }
        replacement = str_dup(scratch.arena, (Str){(const char *)m->sh->sub_replacement.items,
                                                   m->sh->sub_replacement.len});
    }
    for (; i < args.len; i++) {
        char f = args.ptr[i];
        if (f == 'g') global = !global; // with substitute_global, g turns it off, as gdefault
        if (f == 'i') have_case = true, match_case = false;
        if (f == 'I') have_case = true, match_case = true;
    }
    if (!pattern.len) {
        Str last;
        if (!modal_register(m->sh, '/', &last, &lw)) {
            modal_message(m, "no previous pattern");
            scratch_end(scratch);
            return;
        }
        pattern = last;
    }
    bool regex = !m->sh->options.literal_search;
    u32 flags = modal_search_flags(m, pattern);
    if (have_case) flags = (flags & ~(u32)FIND_CASE) | (match_case ? FIND_CASE : 0);
    // Wye's regular expressions write a word's edges \b, Vim's \< and \>.
    ByteBuf p = {0};
    for (usize k = 0; k < pattern.len; k++) {
        if (regex && pattern.ptr[k] == '\\' && k + 1 < pattern.len &&
            (pattern.ptr[k + 1] == '<' || pattern.ptr[k + 1] == '>')) {
            array_append(&p, (const u8 *)"\\b", 2);
            k++;
            continue;
        }
        array_push(&p, (u8)pattern.ptr[k]);
    }
    const char *error = NULL;
    Search *search = search_new((Str){(const char *)p.items, p.len}, flags, &error);
    array_free(&p);
    if (!search) {
        modal_message(m, "invalid pattern: %s", error ? error : "?");
        scratch_end(scratch);
        return;
    }
    // The pattern becomes the last search, for n and for the next :s.
    modal_search_set(m, pattern, false);
    Str with = vim_replacement(scratch.arena, replacement, regex);
    Replacement *reps = NULL;
    usize rep_count = 0, rep_cap = 0;
    u32 lines = 0, last_row = range.first;
    SearchHits hits = {0};
    for (u32 row = range.first; row <= range.last; row++) {
        u32 start = mt_line_start(t, row), end = mt_line_end(t, row);
        Str line = mt_read(t, scratch.arena, start, end);
        array_clear(&hits);
        search_all_with_empty(search, line, global ? 100000 : 1, &hits);
        if (!hits.len) continue;
        lines++;
        last_row = row;
        for (usize h = 0; h < hits.len; h++) {
            if (hits.items[h].end == hits.items[h].start && global && h > 0 &&
                hits.items[h].start == hits.items[h - 1].end)
                continue;
            Str text = search_expand(search, line, hits.items[h], with, scratch.arena);
            if (rep_count == rep_cap) {
                rep_cap = rep_cap ? rep_cap * 2 : 64;
                reps = realloc(reps, rep_cap * sizeof *reps);
                ASSERT(reps);
            }
            reps[rep_count++] =
                (Replacement){start + hits.items[h].start, start + hits.items[h].end, text};
        }
    }
    array_free(&hits);
    search_free(search);
    if (!rep_count) {
        modal_message(m, "pattern not found: %.*s", STR_ARG(pattern));
    } else {
        modal_replace(m, reps, (u32)rep_count);
        ModalText after;
        mt_init(&after, m->ed);
        u32 at = mt_first_nonblank(&after, MIN(last_row, mt_rows(&after) - 1));
        modal_set_cursors(m, &at, 1, 0);
        m->repeatable = true;
        if (lines > 1 || rep_count > 1)
            modal_message(m, "%zu substitutions on %u lines", rep_count, lines);
    }
    array_clear(&m->sh->sub_replacement);
    array_append(&m->sh->sub_replacement, (const u8 *)replacement.ptr, replacement.len);
    m->sh->sub_set = true;
    free(reps);
    scratch_end(scratch);
}

// --- the commands --------------------------------------------------------------------------

typedef struct ExCommand {
    const char *name;
    u32 min; // letters that make it unambiguous: "s" for substitute
    const char *action;
} ExCommand;

// Commands that are an action of the application, with the names Vim and Helix give them.
static const ExCommand k_actions_ex[] = {
    {"write", 1, "save"},
    {"wall", 2, "save-all"},
    {"update", 2, "save"},
    {"quit", 1, "close-tab"},
    {"close", 3, "close-tab"},
    {"bdelete", 2, "close-tab"},
    {"bclose", 2, "close-tab"},
    {"buffer-close", 8, "close-tab"},
    {"qall", 2, "close-all-tabs"},
    {"quitall", 5, "close-all-tabs"},
    {"only", 2, "close-other-tabs"},
    {"bnext", 2, "next-tab"},
    {"buffer-next", 8, "next-tab"},
    {"tabnext", 4, "next-tab"},
    {"bprevious", 2, "previous-tab"},
    {"bNext", 2, "previous-tab"},
    {"buffer-previous", 8, "previous-tab"},
    {"tabprevious", 4, "previous-tab"},
    {"tabNext", 4, "previous-tab"},
    {"new", 3, "new-file"},
    {"enew", 3, "new-file"},
    {"format", 3, "format-document"},
    {"fmt", 3, "format-document"},
    {"saveas", 3, "save-as"},
};

static bool name_is(Str word, const char *name, u32 min) {
    usize full = strlen(name);
    return word.len >= min && word.len <= full && !memcmp(word.ptr, name, word.len);
}

static void lines_op(Modal *m, ModalText *t, ExRange r, char op, u32 reg) {
    u32 start = mt_line_start(t, r.first), end = mt_line_next(t, r.last);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = mt_read(t, scratch.arena, start, end);
    if (!text.len || text.ptr[text.len - 1] != '\n')
        text = str_concat(scratch.arena, text, S("\n"));
    if (op == 'y') {
        modal_store(m, reg, text, true, true);
        modal_note_yank(m, start, end);
    } else {
        modal_store(m, reg, text, true, false);
        if (end >= t->len && start > 0 && mt_byte(t, t->len - 1) != '\n') start--;
        Replacement rep = {start, end, S("")};
        modal_replace(m, &rep, 1);
        ModalText after;
        mt_init(&after, m->ed);
        u32 at = mt_first_nonblank(&after, MIN(mt_row(&after, start), mt_rows(&after) - 1));
        modal_set_cursors(m, &at, 1, 0);
        m->repeatable = true;
    }
    // Not mutated: A mark left open keeps scratch memory, nothing else.
    scratch_end(scratch); // mutate: ignore
}

static void show_registers(Modal *m) {
    ArenaMark scratch = scratch_begin(NULL);
    Str line = S("");
    const char names[] = "\"0123456789-abcdefghijklmnopqrstuvwxyz.:/";
    for (const char *p = names; *p; p++) {
        Str text;
        bool lw;
        if (!modal_register(m->sh, (u32)*p, &text, &lw)) continue;
        Str shown = str_sub(text, 0, MIN(text.len, 24));
        // Line breaks shown as ^J, as Vim does.
        char *copy = arena_push(scratch.arena, shown.len + 1, 1);
        for (usize i = 0; i < shown.len; i++) copy[i] = shown.ptr[i] == '\n' ? ' ' : shown.ptr[i];
        line = str_fmt(scratch.arena, "%.*s  \"%c %.*s", STR_ARG(line), *p, (int)shown.len, copy);
    }
    modal_message(m, "%.*s", STR_ARG(line.len ? line : S("no registers")));
    scratch_end(scratch);
}

static void run_normal(Modal *m, ModalText *t, ExRange r, Str keys) {
    for (u32 row = r.first; row <= r.last; row++) {
        ModalText now;
        mt_init(&now, m->ed);
        if (row >= mt_rows(&now)) break;
        u32 at = mt_line_start(&now, row);
        modal_set_cursors(m, &at, 1, 0);
        m->mode = MODAL_NORMAL;
        modal_replay(m, keys);
        if (m->mode == MODAL_INSERT || m->mode == MODAL_REPLACE) modal_feed(m, MODAL_KEY_ESCAPE);
        if (m->mode != MODAL_NORMAL) m->mode = MODAL_NORMAL;
    }
    (void)t;
}

static void global(Modal *m, ModalText *t, ExRange r, Str args, bool invert) {
    if (!args.len) return;
    ArenaMark scratch = scratch_begin(NULL);
    usize i = 0;
    char delim = args.ptr[i++];
    bool closed;
    Str pattern = read_part(scratch.arena, args, &i, delim, &closed);
    Str command = str_trim(str_sub(args, i, args.len));
    if (!command.len) command = S("p");
    u32 flags = modal_search_flags(m, pattern);
    const char *error = NULL;
    Search *search = search_new(pattern, flags, &error);
    if (!search) {
        modal_message(m, "invalid pattern: %s", error ? error : "?");
        scratch_end(scratch);
        return;
    }
    // The lines are marked first, then the command runs on each from the bottom up, so that
    // deleting a line does not move those still to do.
    U32Array rows = {0};
    SearchHits hits = {0};
    for (u32 row = r.first; row <= r.last; row++) {
        Str line = mt_read(t, scratch.arena, mt_line_start(t, row), mt_line_end(t, row));
        array_clear(&hits);
        search_all(search, line, 1, &hits);
        if ((hits.len > 0) != invert) array_push(&rows, row);
    }
    array_free(&hits);
    search_free(search);
    for (usize k = rows.len; k-- > 0;) {
        Str line = str_fmt(scratch.arena, "%u%.*s", rows.items[k] + 1, STR_ARG(command));
        modal_ex(m, line);
    }
    array_free(&rows);
    scratch_end(scratch);
}

void modal_ex(Modal *m, Str line) {
    ModalText t;
    mt_init(&t, m->ed);
    usize i = 0;
    skip_blanks(line, &i);
    while (i < line.len && line.ptr[i] == ':') i++;
    ExRange range;
    if (!read_range(m, &t, line, &i, &range)) {
        modal_message(m, "invalid range");
        return;
    }
    skip_blanks(line, &i);
    usize name_start = i;
    while (i < line.len && ((line.ptr[i] >= 'a' && line.ptr[i] <= 'z') ||
                            (line.ptr[i] >= 'A' && line.ptr[i] <= 'Z') || line.ptr[i] == '-'))
        i++;
    // A command made of a sign: & < > and the like.
    if (i == name_start && i < line.len && strchr("&<>!=", line.ptr[i])) i++;
    Str name = str_sub(line, name_start, i);
    bool bang = i < line.len && line.ptr[i] == '!';
    if (bang) i++;
    Str args = str_trim(str_sub(line, i, line.len));

    if (!name.len) {
        if (!range.given) return;
        // :12 goes to a line.
        modal_set_jump(m);
        u32 at = mt_first_nonblank(&t, range.last);
        modal_set_cursors(m, &at, 1, 0);
        return;
    }
    if (name_is(name, "substitute", 1) || str_eq(name, S("&"))) {
        substitute(m, &t, range, str_eq(name, S("&")) ? S("") : args);
        return;
    }
    if (name_is(name, "delete", 1) || name_is(name, "yank", 1)) {
        u32 reg = 0, count = 0;
        usize a = 0;
        if (a < args.len && !(args.ptr[a] >= '0' && args.ptr[a] <= '9')) reg = (u8)args.ptr[a++];
        skip_blanks(args, &a);
        if (read_number(args, &a, &count) && count) {
            range.first = range.last;
            range.last = MIN(range.first + count - 1, mt_rows(&t) - 1);
        }
        lines_op(m, &t, range, name.ptr[0] == 'd' ? 'd' : 'y', reg);
        return;
    }
    if (str_eq(name, S(">")) || str_eq(name, S("<"))) {
        u32 times = 1;
        for (usize a = 0; a < args.len && args.ptr[a] == name.ptr[0]; a++) times++;
        modal_indent_rows(m, range.first, range.last, name.ptr[0] == '<', times);
        m->repeatable = true;
        return;
    }
    if (name_is(name, "join", 1)) {
        u32 last = range.last > range.first ? range.last : MIN(range.first + 1, mt_rows(&t) - 1);
        if (last == range.first) return; // the last line: nothing after it to join
        editor_select(m->ed, mt_line_start(&t, range.first), mt_line_end(&t, last));
        editor_join_lines(m->ed);
        editor_collapse(m->ed);
        m->repeatable = true;
        return;
    }
    if (name_is(name, "sort", 3)) {
        if (!range.given) range = (ExRange){0, mt_rows(&t) - 1, true};
        bool nocase = memchr(args.ptr, 'i', args.len) != NULL;
        bool unique = memchr(args.ptr, 'u', args.len) != NULL;
        editor_select(m->ed, mt_line_start(&t, range.first), mt_line_end(&t, range.last));
        editor_order_lines(m->ed, nocase ? LINES_SORT_NOCASE : LINES_SORT);
        if (bang) editor_order_lines(m->ed, LINES_REVERSE);
        if (unique) editor_order_lines(m->ed, LINES_UNIQUE);
        ModalText after;
        mt_init(&after, m->ed);
        u32 at = mt_line_start(&after, range.first);
        modal_set_cursors(m, &at, 1, 0);
        return;
    }
    if (name_is(name, "normal", 4)) {
        run_normal(m, &t, range, args);
        return;
    }
    if (name_is(name, "global", 1) || name_is(name, "vglobal", 1)) {
        if (!range.given) range = (ExRange){0, mt_rows(&t) - 1, true};
        global(m, &t, range, args, bang || name.ptr[0] == 'v');
        return;
    }
    if (name_is(name, "nohlsearch", 3)) {
        editor_find_set(m->ed, S(""), 0, NULL);
        return;
    }
    if (name_is(name, "registers", 3) || name_is(name, "display", 2)) {
        show_registers(m);
        return;
    }
    if (name_is(name, "wq", 2) || name_is(name, "xit", 1) || name_is(name, "exit", 3) ||
        name_is(name, "write-quit", 7)) {
        modal_action(m, "save");
        modal_action(m, "close-tab");
        return;
    }
    if (name_is(name, "wqall", 3) || name_is(name, "xall", 2) ||
        name_is(name, "write-quit-all", 11)) {
        modal_action(m, "save-all");
        modal_action(m, "close-all-tabs");
        return;
    }
    if (name_is(name, "edit", 1) || name_is(name, "open", 1) || name_is(name, "tabedit", 4)) {
        if (!args.len) {
            modal_message(m, "write the path of a file after :%.*s", STR_ARG(name));
            return;
        }
        if (m->sh->host.open) m->sh->host.open(m->sh->host.user, args);
        return;
    }
    if (name_is(name, "split", 2) || name_is(name, "hsplit", 2) || name_is(name, "vsplit", 2)) {
        modal_action(m, name.ptr[0] == 'v' ? "split-right" : "split-down");
        if (args.len && m->sh->host.open) m->sh->host.open(m->sh->host.user, args);
        return;
    }
    if (name_is(name, "write", 1) && args.len) {
        modal_message(m, ":w with a path is not supported; use Save As");
        return;
    }
    for (usize k = 0; k < ARRAY_LEN(k_actions_ex); k++) {
        if (!name_is(name, k_actions_ex[k].name, k_actions_ex[k].min)) continue;
        modal_action(m, k_actions_ex[k].action);
        return;
    }
    modal_message(m, "not an editor command: %.*s", STR_ARG(str_sub(line, name_start, line.len)));
}
