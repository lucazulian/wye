# Gutter run buttons: runnables.scm queries, a ▶ on each row that can be run.
def edit(p, pairs):
    s = open(p).read()
    for a, b in pairs:
        if b in s: continue
        assert s.count(a) == 1, (p, s.count(a), a)
        s = s.replace(a, b)
    open(p, 'w').write(s)

open('queries/makefile/runnables.scm', 'w').write(r'''; Targets that can be run: a ▶ in the gutter runs `make TARGET` in the dock.
; Special targets (.PHONY...), pattern rules and targets made of variables are
; not something to run by hand.
((rule
  (targets
    (word) @name) @item)
 (#not-match? @name "^\\.")
 (#not-match? @name "%")
 (#set! run.command "make -f {file} {name}"))
''')

edit('src/language/internal.h', [
("""    bool injection_combined; // (#set! injection.combined): one tree for all matches""",
"""    bool injection_combined; // (#set! injection.combined): one tree for all matches
    Str run_command;         // runnables: (#set! run.command "make {name}")"""),
("""    Query highlights, injections, folds, indents, outline;""",
"""    Query highlights, injections, folds, indents, outline, runnables;"""),
])

edit('src/language/language.c', [
("""                    if (str_eq((Str){k, kl}, S("injection.language")))
                        info->injection_language = (Str){v, vl};""",
"""                    if (str_eq((Str){k, kl}, S("injection.language")))
                        info->injection_language = (Str){v, vl};
                    if (str_eq((Str){k, kl}, S("run.command"))) info->run_command = (Str){v, vl};"""),
("""    query_free(&lang->outline);""", """    query_free(&lang->outline);
    query_free(&lang->runnables);"""),
("""        ok &= query_compile(lang, &lang->outline, str_from_cstr(b->outline), "outline");""",
"""        ok &= query_compile(lang, &lang->outline, str_from_cstr(b->outline), "outline");
        ok &= query_compile(lang, &lang->runnables, str_from_cstr(builtin_runnables(b->name)),
                            "runnables");"""),
("""    query_compile(lang, &lang->outline, read_query(arena, q, "outline"), "outline");""",
"""    query_compile(lang, &lang->outline, read_query(arena, q, "outline"), "outline");
    query_compile(lang, &lang->runnables, read_query(arena, q, "runnables"), "runnables");"""),
("""#define STD(lang) k_query_##lang##_folds, k_query_##lang##_indents, k_query_##lang##_outline""",
"""#define STD(lang) k_query_##lang##_folds, k_query_##lang##_indents, k_query_##lang##_outline

// What can be run from the gutter, for the languages that say.
extern const char k_query_makefile_runnables[];
static const char *builtin_runnables(const char *name) {
    if (!strcmp(name, "makefile")) return k_query_makefile_runnables;
    return "";
}"""),
])

edit('CMakeLists.txt', [("""  k_query_makefile_injections ${Q}/makefile/injections.scm
""", """  k_query_makefile_injections ${Q}/makefile/injections.scm
  k_query_makefile_runnables ${Q}/makefile/runnables.scm
""")])

edit('src/language/language.h', [("""void syntax_outline(const Syntax *syn, Arena *arena, Outline *out);""",
"""void syntax_outline(const Syntax *syn, Arena *arena, Outline *out);

// A row that can be run, from the language's runnables.scm: @item is where,
// @name what, and (#set! run.command "...") how, with {name} in it.
typedef struct Runnable {
    Str name, command; // arena-owned; the command is the template, not yet filled
    u32 row;
} Runnable;
typedef Array(Runnable) Runnables;

// One per row at most (the first), in order of rows.
void syntax_runnables(const Syntax *syn, Arena *arena, Runnables *out);""")])

s = open('src/language/syntax.c').read()
if 'void syntax_runnables(' not in s:
    s += r'''
static int runnable_cmp(const void *a, const void *b) {
    u32 x = ((const Runnable *)a)->row, y = ((const Runnable *)b)->row;
    return x < y ? -1 : x > y;
}

void syntax_runnables(const Syntax *syn, Arena *arena, Runnables *out) {
    if (!syn->lang || !syn->has_tree || !syn->lang->runnables.q) return;
    const Query *query = &syn->lang->runnables;
    const Rope *rope = buf_text(syn->buf);
    ts_query_cursor_set_byte_range(syn->cursor, 0, UINT32_MAX);
    ts_query_cursor_exec(syn->cursor, query->q, ts_tree_root_node(syn->cur.root));
    TSQueryMatch m;
    usize first = out->len;
    while (out->len - first < 5000 && ts_query_cursor_next_match(syn->cursor, &m)) {
        TSNode item, name;
        if (!capture_node(&m, query->cap_item, &item) || !capture_node(&m, query->cap_name, &name))
            continue;
        Str command = query->patterns[m.pattern_index].run_command;
        if (!command.len || !match_passes(query, &m, rope)) continue;
        char buf[NODE_TEXT_MAX];
        Str text = str_trim(node_text(rope, name, buf));
        if (!text.len || text.len > 200 || str_find_char(text, '\n') != STR_NPOS) continue;
        Runnable r = {str_dup(arena, text), command, ts_node_start_point(item).row};
        array_push(out, r);
    }
    usize count = out->len - first;
    if (count > 1) qsort(out->items + first, count, sizeof(Runnable), runnable_cmp);
    // The first of a row stays: `a b: c` runs a.
    usize kept = first;
    for (usize i = first; i < out->len; i++)
        if (kept == first || out->items[kept - 1].row != out->items[i].row)
            out->items[kept++] = out->items[i];
    out->len = kept;
}
'''
    open('src/language/syntax.c', 'w').write(s)

# --- the app ----------------------------------------------------------------------------
edit('src/app/app.h', [
("""typedef struct EditorView {
    OpenDoc *od;            // not owned; NULL for text that is no document""",
"""// A row of the view that can be run, with its command filled in.
typedef struct ViewRun {
    u32 row; // in the buffer
    char name[96], command[512];
} ViewRun;

typedef struct EditorView {
    // The ▶ of the gutter, as of syntax generation run_gen of run_syntax.
    ViewRun *runs;
    u32 run_count;
    u64 run_gen;
    const void *run_syntax;
    OpenDoc *od;            // not owned; NULL for text that is no document"""),
("""void eview_init(EditorView *view, Editor *ed);""", """void eview_init(EditorView *view, Editor *ed);
// The runnable row whose ▶ is at x, y in the window, or NULL.
const ViewRun *eview_run_at(const EditorView *view, f32 x, f32 y, f32 scale);"""),
])

E = 'src/app/editor_view.c'
edit(E, [
("""void eview_init(EditorView *view, Editor *ed) {""", """// Words of the shell pass as they are; anything else is quoted.
static void shell_word(char *out, usize cap, Str s) {
    bool plain = s.len > 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        plain &= (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '.' || c == '_' || c == '-' || c == '/' || c == '+' || c == '@' || c == ':';
    }
    usize n = 0;
    if (!plain && n + 1 < cap) out[n++] = '\\'';
    for (usize i = 0; i < s.len && n + 5 < cap; i++) {
        if (!plain && s.ptr[i] == '\\'') {
            memcpy(out + n, "'\\\\''", 4);
            n += 4;
        } else {
            out[n++] = s.ptr[i];
        }
    }
    if (!plain && n + 1 < cap) out[n++] = '\\'';
    out[n] = 0;
}

// Brings view->runs up to date with the syntax tree.
static void refresh_runs(EditorView *view) {
    Syntax *syn = view->syntax;
    if (!syn || view->plain || !view->od || !view->od->path || view->od->multi) {
        view->run_count = 0;
        return;
    }
    u64 gen = syntax_generation(syn);
    if (view->run_syntax == syn && view->run_gen == gen) return;
    view->run_syntax = syn;
    view->run_gen = gen;
    ArenaMark scratch = scratch_begin(NULL);
    Runnables found = {0};
    syntax_runnables(syn, scratch.arena, &found);
    view->runs = realloc(view->runs, MAX(found.len, 1) * sizeof *view->runs);
    ASSERT(view->runs);
    const char *path = view->od->path, *slash = strrchr(path, '/');
    char file[400];
    shell_word(file, sizeof file, str_from_cstr(slash ? slash + 1 : path));
    for (usize i = 0; i < found.len; i++) {
        ViewRun *v = &view->runs[i];
        Runnable *f = &found.items[i];
        v->row = f->row;
        snprintf(v->name, sizeof v->name, "%.*s", (int)MIN(f->name.len, 95), f->name.ptr);
        char name[300];
        shell_word(name, sizeof name, f->name);
        // {name} and {file} in the template.
        usize n = 0;
        for (usize k = 0; k < f->command.len && n + 1 < sizeof v->command;) {
            Str rest = str_sub(f->command, k, f->command.len);
            const char *put = NULL;
            if (str_starts_with(rest, S("{name}"))) put = name, k += 6;
            else if (str_starts_with(rest, S("{file}"))) put = file, k += 6;
            if (put) {
                n += (usize)snprintf(v->command + n, sizeof v->command - n, "%s", put);
                n = MIN(n, sizeof v->command - 1);
            } else {
                v->command[n++] = f->command.ptr[k++];
            }
        }
        v->command[n] = 0;
    }
    view->run_count = (u32)found.len;
    array_free(&found);
    scratch_end(scratch);
}

static const ViewRun *run_of_row(const EditorView *view, u32 row) {
    u32 lo = 0, hi = view->run_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (view->runs[mid].row < row) lo = mid + 1;
        else hi = mid;
    }
    return lo < view->run_count && view->runs[lo].row == row ? &view->runs[lo] : NULL;
}

// The ▶: where it is drawn on a line box, and where it can be clicked.
static RectF run_button(RectF line, f32 scale) {
    f32 side = roundf(MIN(14 * scale, line.h));
    return (RectF){line.x + roundf(5 * scale), line.y + roundf((line.h - side) * 0.5f), side, side};
}

const ViewRun *eview_run_at(const EditorView *view, f32 x, f32 y, f32 scale) {
    if (!view->run_count || !rect_contains(view->area, x, y) ||
        x >= view->area.x + view->gutter_w)
        return NULL;
    bool in_gap;
    u32 drow = eview_row_at(view, (f64)(y - view->area.y) + view->scroll_y, &in_gap);
    if (in_gap || drow >= dmap_row_count(editor_display(view->ed))) return NULL;
    u32 offset = dmap_point_to_offset(editor_display(view->ed), (DisplayPoint){drow, 0});
    u32 row = rope_offset_to_point(buf_text(editor_buffer(view->ed)), offset).row;
    const ViewRun *run = run_of_row(view, row);
    // The button and a little around it.
    if (!run || x > view->area.x + roundf(24 * scale)) return NULL;
    return run;
}

void eview_init(EditorView *view, Editor *ed) {"""),
("""    if (!view->plain)
        gfx_rect(r, (RectF){area.x + view->gutter_w, area.y, MAX(1, roundf(scale)), area.h},
                 g_theme.gutter_line);""", """    if (!view->plain)
        gfx_rect(r, (RectF){area.x + view->gutter_w, area.y, MAX(1, roundf(scale)), area.h},
                 g_theme.gutter_line);
    refresh_runs(view);"""),
("""        u32 debug_marks = debug_row_marks(od, line);""", """        u32 debug_marks = debug_row_marks(od, line);
        // A target that can be run, unless a breakpoint sits there.
        if (!(debug_marks & (DEBUG_MARK_BREAK | DEBUG_MARK_PENDING)) && !row->fold_marker &&
            od == view->od && run_of_row(view, line)) {
            RectF b = run_button((RectF){area.x, y, area.w, m.line_height}, scale);
            Color c = g_theme.dim;
            // A triangle made of bars that get shorter, like the debugger's arrow.
            f32 h = roundf(b.h * 0.72f), w = roundf(h * 0.8f);
            f32 x0 = b.x + roundf((b.w - w) * 0.5f), y0 = b.y + roundf((b.h - h) * 0.5f);
            u32 steps = (u32)MAX(w, 3);
            for (u32 i = 0; i < steps; i++) {
                f32 t = (f32)i / (f32)steps, bar = h * (1 - t);
                gfx_rect(r, (RectF){x0 + (f32)i * w / (f32)steps, y0 + (h - bar) * 0.5f,
                                    ceilf(w / (f32)steps), bar}, c);
            }
        }"""),
])


edit('src/app/panels.c', [("""    // The rest of the gutter sets breakpoints.
    if (ev->button == 1 && text && text->kind == TAB_TEXT && debug_gutter_click(app, text, x, y)) {""",
"""    // A ▶: what it stands for runs in the dock, from the file's folder.
    const ViewRun *run = ev->button == 1 && text && text->kind == TAB_TEXT
                             ? eview_run_at(&text->view, x, y, app->scale)
                             : NULL;
    if (run && text->od->path) {
        char dir[4096], label[160];
        snprintf(dir, sizeof dir, "%s", text->od->path);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
        snprintf(label, sizeof label, "%.150s", run->command);
        terminal_run(app, label, str_from_cstr(run->command), slash ? dir : app->root, NULL);
        return true;
    }
    // The rest of the gutter sets breakpoints.
    if (ev->button == 1 && text && text->kind == TAB_TEXT && debug_gutter_click(app, text, x, y)) {"""),
])

edit('src/app/workspace.c', [("""    markdown_view_free(t);
    terminal_free(t);""", """    markdown_view_free(t);
    terminal_free(t);
    free(t->view.runs);""")])
print("run patch applied")
