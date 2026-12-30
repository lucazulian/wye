// query.c: what the application holds, as text, and where its parts are on screen, for the
// scripts of the application tests (documentation/testing.md).
//
// app_query is the only place tests read state from: each case of it is a query of the
// vocabulary in documentation/testing.md. app_target turns a name ("tab \"a.txt\"",
// "text 3:5") into a point of the window, from the geometry of the last frame.
#include "app/app.h"
#include "app/database.h"

#include "base/sha256.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/git.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *const k_focus_names[] = {
    [FOCUS_EDITOR] = "editor",   [FOCUS_FIND] = "find",
    [FOCUS_REPLACE] = "replace", [FOCUS_PICKER] = "picker",
    [FOCUS_TREE] = "tree",       [FOCUS_PROJECT_FIND] = "project-find",
    [FOCUS_GIT] = "git",         [FOCUS_COMMIT] = "commit",
    [FOCUS_DEBUG] = "debug",     [FOCUS_COLLAB] = "collab",
    [FOCUS_AGENT] = "agent",     [FOCUS_EXTENSIONS] = "extensions",
    [FOCUS_OUTLINE] = "outline", [FOCUS_DATABASE] = "database",
    [FOCUS_REVIEW] = "review",   [FOCUS_COMPARE] = "compare-old",
};

typedef enum SettingKind { SET_BOOL, SET_U32, SET_F32, SET_TEXT } SettingKind;

// The settings `setting NAME` answers for, by their keys in settings.json.
static const struct {
    const char *name;
    SettingKind kind;
    usize offset;
} k_settings[] = {
    {"font_size", SET_F32, offsetof(Settings, font_size)},
    {"font", SET_TEXT, offsetof(Settings, font)},
    {"line_height", SET_F32, offsetof(Settings, line_height)},
    {"cursor_blink", SET_BOOL, offsetof(Settings, cursor_blink)},
    {"line_numbers", SET_BOOL, offsetof(Settings, line_numbers)},
    {"relative_line_numbers", SET_BOOL, offsetof(Settings, relative_line_numbers)},
    {"show_tab_bar", SET_BOOL, offsetof(Settings, show_tab_bar)},
    {"show_status_bar", SET_BOOL, offsetof(Settings, show_status_bar)},
    {"breadcrumbs", SET_BOOL, offsetof(Settings, breadcrumbs)},
    {"sticky_scroll", SET_BOOL, offsetof(Settings, sticky_scroll)},
    {"tab_width", SET_U32, offsetof(Settings, tab_width)},
    {"indent_width", SET_U32, offsetof(Settings, indent_width)},
    {"use_tabs", SET_BOOL, offsetof(Settings, use_tabs)},
    {"soft_wrap", SET_BOOL, offsetof(Settings, soft_wrap)},
    {"show_sidebar", SET_BOOL, offsetof(Settings, show_sidebar)},
    {"sidebar_width", SET_F32, offsetof(Settings, sidebar_width)},
    {"restore_session", SET_BOOL, offsetof(Settings, restore_session)},
    {"hot_exit", SET_BOOL, offsetof(Settings, hot_exit)},
    {"format_on_save", SET_BOOL, offsetof(Settings, format_on_save)},
    {"zen_mode.center_layout", SET_BOOL, offsetof(Settings, zen.center_layout)},
    {"zen_mode.max_width", SET_U32, offsetof(Settings, zen.max_width)},
};

static f32 pts(const App *app, f32 points) {
    return points * app->win->scale;
}

static Str tab_name(App *app, Tab *t, Arena *arena) {
    Str path = app_display_path(app, t->od, arena);
    usize slash = 0;
    bool any = false;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i, any = true;
    Str name = any ? str_sub(path, slash + 1, path.len) : path;
    if (preview_is_shown(t)) name = str_concat(arena, S("Preview "), name);
    return name;
}

// The panes that hold tabs, in the order tests number them: first child before the second.
static void leaves(Pane *p, Pane **out, u32 *n, u32 cap) {
    if (!p) return;
    if (p->split) {
        leaves(p->a, out, n, cap);
        leaves(p->b, out, n, cap);
    } else if (*n < cap) {
        out[(*n)++] = p;
    }
}

// The split panes, in the same order: the dividers.
static void splits(Pane *p, Pane **out, u32 *n, u32 cap) {
    if (!p || !p->split) return;
    if (*n < cap) out[(*n)++] = p;
    splits(p->a, out, n, cap);
    splits(p->b, out, n, cap);
}

static void layout_text(Pane *p, Arena *arena, Str *out) {
    if (!p->split) {
        *out = str_concat(arena, *out, str_fmt(arena, "tabs:%zu", p->tabs.len));
        return;
    }
    *out = str_concat(arena, *out, p->dir == UI_ROW ? S("row(") : S("column("));
    layout_text(p->a, arena, out);
    *out = str_concat(arena, *out, S(", "));
    layout_text(p->b, arena, out);
    *out = str_concat(arena, *out, S(")"));
}

// The bytes [start, end) of a rope.
static Str rope_range(const Rope *rope, u32 start, u32 end, Arena *arena) {
    char *bytes = arena_push(arena, end - start + 1, 1);
    rope_read(rope, start, end, bytes);
    return (Str){bytes, end - start};
}

// "row:col" of an offset, both 1-based; the column counts characters, not bytes.
static Str point_text(const Rope *rope, u32 offset, Arena *arena) {
    TextPoint p = rope_offset_to_point(rope, offset);
    usize chars = utf8_count(rope_range(rope, rope_line_start(rope, p.row), offset, arena));
    return str_fmt(arena, "%u:%zu", p.row + 1, chars + 1);
}

// The buffer offset of "row:col" (1-based, characters), or false when there is no such place.
static bool parse_point(const Rope *rope, Str s, u32 *offset) {
    unsigned row = 0, col = 0;
    char buf[64];
    snprintf(buf, sizeof buf, "%.*s", (int)MIN(s.len, sizeof buf - 1), s.ptr);
    if (sscanf(buf, "%u:%u", &row, &col) != 2 || row < 1 || col < 1) return false;
    if (row > rope_line_count(rope)) return false;
    u32 start = rope_line_start(rope, row - 1), end = rope_line_end(rope, row - 1);
    ArenaMark scratch = scratch_begin(NULL);
    Str line = rope_range(rope, start, end, scratch.arena);
    usize at = 0;
    bool ok = true;
    for (u32 c = 1; c < col && ok; c++) {
        ok = at < line.len;
        at++;
        while (at < line.len && !utf8_is_boundary((u8)line.ptr[at])) at++;
    }
    scratch_end(scratch);
    *offset = start + (u32)MIN(at, line.len);
    return ok;
}

static Str number(Arena *arena, u64 n) {
    return str_fmt(arena, "%llu", (unsigned long long)n);
}

static Str boolean(bool b) {
    return b ? S("true") : S("false");
}

static Str project_path(App *app, Str rel, Arena *arena) {
    return str_fmt(arena, "%s/%.*s", app->root, STR_ARG(rel));
}

static Str tree_row_path(App *app, u32 row) {
    const ProjectEntry *e = &app->project->entries[app->win->tree.rows.items[row]];
    return e->path.len ? e->path : S(".");
}

static bool parse_index(Str s, u32 *out) {
    u32 v;
    if (!str_to_u32(s, &v) || v < 1) return false;
    *out = v;
    return true;
}

// A line as it is colored: each run in a style written "{style:text}", plain text as it is.
static Str line_colors(const OpenDoc *od, u32 start, u32 end, Arena *arena) {
    static const char *const k_names[] = {
#define X(name) #name,
        SYNTAX_STYLES(X)
#undef X
    };
    Str text = rope_range(buf_text(od->doc->buf), start, end, arena);
    u8 *styles = arena_push_zero(arena, text.len + 1, 1);
    if (od->syntax && text.len) syntax_highlight(od->syntax, start, end, styles);
    lsp_paint_tokens(od->tokens, od->token_count, start, end, styles); // as the view paints
    Str out = S("");
    for (usize i = 0; i < text.len;) {
        usize j = i + 1;
        while (j < text.len && styles[j] == styles[i]) j++;
        Str run = str_sub(text, i, j);
        if (styles[i] && styles[i] < ARRAY_LEN(k_names))
            out = str_fmt(arena, "%.*s{%s:%.*s}", STR_ARG(out), k_names[styles[i]], STR_ARG(run));
        else
            out = str_fmt(arena, "%.*s%.*s", STR_ARG(out), STR_ARG(run));
        i = j;
    }
    return out;
}

static Str next_word(Str *s);

bool app_query(App *app, Str query, Arena *arena, Str *out, Str *error) {
    query = str_trim(query);
    usize space = str_find_char(query, ' ');
    Str name = space == STR_NPOS ? query : str_sub(query, 0, space);
    Str arg = space == STR_NPOS ? S("") : str_trim(str_sub(query, space + 1, query.len));
    Tab *tab = app_active_tab(app);
    Tab *text_tab = app_text_tab(app);
    const Rope *rope = text_tab ? buf_text(text_tab->od->doc->buf) : NULL;
    Editor *ed = text_tab ? text_tab->ed : NULL;
#define NEEDS(cond, why)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            *error = str_fmt(arena, "%.*s: %s", STR_ARG(name), why);                               \
            return false;                                                                          \
        }                                                                                          \
    } while (0)
#define IS(literal) str_eq(name, S(literal))

    if (IS("window")) {
        // "window N QUERY": the query as window N answers it, the windows of the process
        // counted from 1 in the order of `windows`.
        Str rest = arg;
        Str which = next_word(&rest);
        u32 n;
        NEEDS(parse_index(which, &n) && rest.len, "write \"window N QUERY\"");
        App *other;
        AppWindow *w = wye_window_at(app->wye, n, &other);
        NEEDS(w, "there is no such window");
        AppWindow *mine = app->win, *theirs = other->win;
        app_set_window(other, w);
        bool ok = app_query(other, rest, arena, out, error);
        app_set_window(other, other == app ? mine : theirs);
        return ok;
    }
    if (IS("lsp.instances")) {
        // How many language servers the process runs, over every project: two windows on one
        // project share its servers, so they count once.
        u32 n = 0;
        for (usize i = 0; i < app->wye->apps.len; i++) {
            App *each = app->wye->apps.items[i];
            LspServerInfo *servers;
            if (each->lsp) n += lsp_servers(each->lsp, arena, &servers);
        }
        *out = str_fmt(arena, "%u", n);
        return true;
    }
    if (IS("window.frame")) {
        // Where the window is on the desktop and its size, in points: "X,Y WxH".
        int x, y, width, height;
        window_frame(app->win->window, &x, &y, &width, &height, NULL);
        *out = str_fmt(arena, "%d,%d %dx%d", x, y, width, height);
        return true;
    }
    if (IS("tray")) {
        // The menu of the icon in the system's menu bar, one item to a line: its title and its
        // action, "-" for a line. The same in a hidden run, which shows no icon.
        const MenuItem *items;
        u32 count = tray_menu(app->wye, &items);
        Str lines = S("");
        for (u32 i = 0; i < count; i++)
            lines = items[i].separator ? str_fmt(arena, "%.*s-\n", STR_ARG(lines))
                                       : str_fmt(arena, "%.*s%s | %s\n", STR_ARG(lines),
                                                 items[i].title, items[i].action);
        *out = lines;
        return true;
    }
    if (IS("tray.count")) {
        *out = str_fmt(arena, "%u", tray_count(app->wye));
        return true;
    }
    if (IS("windows")) {
        // How many there are, then one line each: its number (with * for the one that has the
        // keys), its project's folder and its active tab.
        Wye *wye = app->wye;
        Str lines = S("");
        u32 n = 0;
        App *other;
        for (AppWindow *w; (w = wye_window_at(wye, n + 1, &other)) != NULL; n++) {
            AppWindow *theirs = other->win;
            other->win = w; // only read: nothing is laid out
            Tab *active = app_active_tab(other);
            const char *slash = strrchr(other->root, '/');
            lines = str_fmt(arena, "%.*s%u%s: %s, %.*s\n", STR_ARG(lines), n + 1,
                            other == wye->front && w == theirs ? "*" : "",
                            other->no_project ? "no folder"
                            : slash           ? slash + 1
                                              : other->root,
                            STR_ARG(active ? tab_name(other, active, arena) : S("no tab")));
            other->win = theirs;
        }
        *out = str_fmt(arena, "%u\n%.*s", n, STR_ARG(lines));
        return true;
    }
    if (IS("text")) {
        NEEDS(tab, "no tab is open");
        if (tab->kind == TAB_TERMINAL)
            *out = terminal_screen_text(tab, arena);
        else
            *out = rope_to_str(buf_text(tab->od->doc->buf), arena);
    } else if (IS("line")) {
        NEEDS(rope, "the active tab holds no text");
        u32 n;
        NEEDS(parse_index(arg, &n), "give a line number, from 1");
        NEEDS(n <= rope_line_count(rope), "there is no such line");
        *out = rope_range(rope, rope_line_start(rope, n - 1), rope_line_end(rope, n - 1), arena);
    } else if (IS("colors")) {
        NEEDS(rope, "the active tab holds no text");
        u32 n;
        NEEDS(parse_index(arg, &n), "give a line number, from 1");
        NEEDS(n <= rope_line_count(rope), "there is no such line");
        *out = line_colors(text_tab->od, rope_line_start(rope, n - 1), rope_line_end(rope, n - 1),
                           arena);
    } else if (IS("lines")) {
        NEEDS(rope, "the active tab holds no text");
        *out = number(arena, rope_line_count(rope));
    } else if (IS("cursor")) {
        NEEDS(ed, "the active tab holds no text");
        *out = point_text(rope, sel_head(editor_primary(ed)), arena);
    } else if (IS("pointer")) {
        // The shape of the mouse pointer where it was last moved to.
        static const char *const k_shapes[MOUSE_CURSOR_COUNT] = {"arrow", "resize-columns",
                                                                 "resize-rows"};
        *out = str_from_cstr(
            k_shapes[panels_cursor_at(app, app->assist.mouse_x, app->assist.mouse_y)]);
    } else if (IS("cursors")) {
        NEEDS(ed, "the active tab holds no text");
        *out = number(arena, editor_sel_count(ed));
    } else if (IS("selection")) {
        NEEDS(ed, "the active tab holds no text");
        SelRange s = editor_primary(ed);
        *out = editor_text(ed, arena, MIN(s.start, s.end), MAX(s.start, s.end));
    } else if (IS("selections")) {
        NEEDS(ed, "the active tab holds no text");
        *out = S("");
        for (u32 i = 0; i < editor_sel_count(ed); i++) {
            SelRange s = editor_sel(ed, i);
            *out = str_fmt(arena, "%.*s%s%.*s-%.*s", STR_ARG(*out), i ? "," : "",
                           STR_ARG(point_text(rope, sel_tail(s), arena)),
                           STR_ARG(point_text(rope, sel_head(s), arena)));
        }
    } else if (IS("focus")) {
        *out = str_from_cstr(app->win->focus < ARRAY_LEN(k_focus_names) &&
                                     k_focus_names[app->win->focus]
                                 ? k_focus_names[app->win->focus]
                                 : "other");
    } else if (IS("tabs")) {
        Pane *p = app->win->active_pane;
        *out = S("");
        for (usize i = 0; p && i < p->tabs.len; i++)
            *out =
                str_fmt(arena, "%.*s%s%s%.*s", STR_ARG(*out), i ? "," : "",
                        i == p->active ? "*" : "", STR_ARG(tab_name(app, p->tabs.items[i], arena)));
    } else if (IS("tab")) {
        *out = tab ? tab_name(app, tab, arena) : S("");
    } else if (IS("tab.kind")) {
        static const char *const kinds[] = {
            [TAB_TEXT] = "text",
            [TAB_MARKDOWN] = "markdown",
            [TAB_IMAGE] = "image",
            [TAB_TERMINAL] = "terminal",
            [TAB_GRID] = "grid",
            [TAB_CONTAINERS] = "containers",
            [TAB_CONTAINER] = "container",
            [TAB_STATS] = "statistics",
            [TAB_BROWSER] = "browser",
            [TAB_KUBE] = "kubernetes",
            [TAB_KUBE_OBJECT] = "kubernetes-object",
            [TAB_NOTEBOOK] = "notebook",
            [TAB_SETTINGS] = "settings",
            [TAB_HEX] = "hex",
        };
        *out = tab ? str_from_cstr(kinds[tab->kind]) : S("");
    } else if (IS("panes")) {
        Pane *all[64];
        u32 n = 0;
        leaves(app->win->root_pane, all, &n, ARRAY_LEN(all));
        *out = number(arena, n);
    } else if (IS("pane")) {
        Pane *all[64];
        u32 n = 0, at = 0;
        leaves(app->win->root_pane, all, &n, ARRAY_LEN(all));
        for (u32 i = 0; i < n; i++)
            if (all[i] == app->win->active_pane) at = i + 1;
        *out = at ? number(arena, at) : S("dock");
    } else if (IS("zoomed")) {
        // The zoomed pane, as `pane` names it; "no" when none is.
        Pane *all[64];
        u32 n = 0, at = 0;
        leaves(app->win->root_pane, all, &n, ARRAY_LEN(all));
        for (u32 i = 0; i < n; i++)
            if (all[i] == app->win->zoom.pane) at = i + 1;
        *out = !app->win->zoom.pane ? S("no") : at ? number(arena, at) : S("dock");
    } else if (IS("scrollbars")) {
        // Whether each pane's tab shows its scroll bars now, in the order of `pane N`.
        Pane *all[64];
        u32 n = 0;
        leaves(app->win->root_pane, all, &n, ARRAY_LEN(all));
        *out = S("");
        for (u32 i = 0; i < n; i++) {
            const Pane *p = all[i];
            const Tab *shown =
                p->tabs.len ? p->tabs.items[MIN(p->active, (u32)p->tabs.len - 1)] : NULL;
            const char *s = !shown                                ? "empty"
                            : app_scrollbar_alpha(app, shown) > 0 ? "shown"
                                                                  : "hidden";
            *out = str_fmt(arena, "%.*s%s%s", STR_ARG(*out), i ? ", " : "", s);
        }
    } else if (IS("layout")) {
        *out = S("");
        layout_text(app->win->root_pane, arena, out);
    } else if (IS("tab.preview")) {
        // Whether the active tab is a preview, which the next file opened by a click replaces.
        NEEDS(tab, "no tab is open");
        *out = boolean(tab->preview && !app_is_dirty(tab->od));
    } else if (IS("dirty")) {
        NEEDS(tab, "no tab is open");
        *out = boolean(app_is_dirty(tab->od));
    } else if (IS("tab.disk")) {
        // What the active tab's file became on disk under its unsaved changes.
        NEEDS(tab, "no tab is open");
        *out = tab->od->missing ? S("deleted") : tab->od->conflict ? S("changed") : S("unchanged");
    } else if (IS("hot-exit")) {
        // The texts kept on disk for the project: files by their path, untitled tabs by number.
        *out = hot_exit_state_text(app, arena);
    } else if (IS("wrap-guide")) {
        NEEDS(tab, "no tab is open");
        *out = tab->view.ec_guide ? number(arena, tab->view.ec_guide) : S("none");
    } else if (IS("indent")) {
        NEEDS(tab && tab->ed, "no text tab is open");
        u32 width = editor_indent_width(tab->ed);
        *out = editor_indent_tabs(tab->ed) ? str_fmt(arena, "tabs %u", tab->view.tab_width)
                                           : str_fmt(arena, "spaces %u", width);
    } else if (IS("encoding")) {
        // The encoding of the active file as the actions name it, "-bom" with a byte order
        // mark, and "damaged" after it when bytes it cannot read were replaced.
        NEEDS(text_tab, "the active tab holds no text");
        char encoding[40];
        app_encoding_name(text_tab->od, encoding, sizeof encoding);
        *out = str_fmt(arena, "%s%s", encoding, text_tab->od->doc->lossy ? " damaged" : "");
    } else if (IS("loading")) {
        NEEDS(tab, "no tab is open");
        *out = large_query(tab->od, true, arena);
    } else if (IS("large-file")) {
        NEEDS(tab, "no tab is open");
        *out = large_query(tab->od, false, arena);
    } else if (IS("syntax")) {
        // The language the syntax tree parses, or "none": plain text, or a large file.
        NEEDS(text_tab, "the active tab holds no text");
        const Language *lang = syntax_language(text_tab->od->syntax);
        *out = lang ? str_dup(arena, language_name(lang)) : S("none");
    } else if (IS("title")) {
        Str project, branch;
        app_title(app, &project, &branch);
        *out = branch.len ? str_fmt(arena, "%.*s %.*s", STR_ARG(project), STR_ARG(branch))
                          : str_dup(arena, project);
    } else if (IS("status")) {
        *out = str_dup(arena, str_from_cstr(app->win->status));
    } else if (IS("modal.mode") || IS("modal.line")) {
        // Modal editing, as the status bar shows it: the mode, and the command being written.
        Str line;
        bool command;
        Str mode = modal_editing_status(app, arena, &line, &command);
        *out = IS("modal.mode") ? mode : line;
    } else if (IS("modal.at")) {
        // Where the cursor is drawn, as the status bar gives it: on the last character of a
        // Visual selection rather than after it.
        NEEDS(ed, "the active tab holds no text");
        *out = point_text(rope, eview_cursor(&text_tab->view, editor_primary_index(ed)), arena);
    } else if (IS("modal.cursor") || IS("modal.yank") || IS("modal.numbers")) {
        // What the last frame drew of it: the cursor's shape, the text highlighted as yanked,
        // whether the line numbers count from the cursor.
        NEEDS(ed, "the active tab holds no text");
        const EditorView *v = &text_tab->view;
        static const char *const k_shapes[] = {"bar", "block", "underline", "hollow"};
        if (IS("modal.cursor"))
            *out = str_from_cstr(v->modal.on ? k_shapes[v->modal.cursor_shape & 3] : "");
        else if (IS("modal.yank"))
            *out = editor_text(ed, arena, v->modal.yank_start, v->modal.yank_end);
        else
            *out = str_from_cstr(v->modal.relative || g_look.relative_line_numbers ? "relative"
                                                                                   : "absolute");
    } else if (IS("markdown.text") || IS("markdown.diagrams")) {
        // The Markdown preview of the active tab: its text as a copy of the whole page gives
        // it, and how many flowcharts it draws.
        NEEDS(tab && tab->kind == TAB_MARKDOWN, "the active tab is not a Markdown preview");
        *out = IS("markdown.text") ? markdown_page_text(tab, arena)
                                   : number(arena, markdown_diagrams(tab));
    } else if (IS("preview")) {
        // What the status bar says about an image, a PDF, a circuit board or a 3D model: size,
        // zoom, the page.
        NEEDS(tab && tab->kind == TAB_IMAGE, "the active tab shows no picture");
        char line[256];
        preview_status(app, tab, line, sizeof line);
        *out = str_dup(arena, str_from_cstr(line));
    } else if (IS("completion")) {
        // The labels the menu shows, the selected one starred; snippets end in " (snippet)".
        const Completion *m = &app->assist.menu;
        *out = m->open && m->shown.len ? S("") : S("closed");
        for (usize i = 0; m->open && i < MIN(m->shown.len, 20); i++) {
            const LspCompletionItem *it = &m->items[m->shown.items[i]];
            *out = str_fmt(arena, "%.*s%s%s%.*s%s", STR_ARG(*out), i ? "," : "",
                           i == m->selected ? "*" : "", STR_ARG(str_trim(it->label)),
                           it->kind == 15 ? " (snippet)" : "");
        }
    } else if (IS("picker")) {
        *out = app->win->picker.open ? str_dup(arena, str_from_cstr(app->win->picker.title))
                                     : S("closed");
    } else if (IS("picker.items")) {
        *out = number(arena, app->win->picker.open ? app->win->picker.items.len : 0);
    } else if (IS("picker.item")) {
        u32 n;
        NEEDS(app->win->picker.open, "the picker is closed");
        NEEDS(parse_index(arg, &n) && n <= app->win->picker.items.len, "there is no such item");
        *out = str_dup(arena, str_from_cstr(app->win->picker.items.items[n - 1].label));
    } else if (IS("picker.sub")) {
        u32 n;
        NEEDS(app->win->picker.open, "the picker is closed");
        NEEDS(parse_index(arg, &n) && n <= app->win->picker.items.len, "there is no such item");
        *out = str_dup(arena, str_from_cstr(app->win->picker.items.items[n - 1].sub));
    } else if (IS("picker.detail")) {
        u32 n;
        NEEDS(app->win->picker.open, "the picker is closed");
        NEEDS(parse_index(arg, &n) && n <= app->win->picker.items.len, "there is no such item");
        *out = str_dup(arena, str_from_cstr(app->win->picker.items.items[n - 1].detail));
    } else if (IS("picker.tab")) {
        NEEDS(app->win->picker.open, "the picker is closed");
        *out = app->win->picker.tab_count
                   ? str_dup(arena, str_from_cstr(app->win->picker.tabs[app->win->picker.tab]))
                   : S("");
    } else if (IS("picker.group")) {
        // The title of the group item N is in; empty for an item in none.
        u32 n;
        const Picker *p = &app->win->picker;
        NEEDS(p->open, "the picker is closed");
        NEEDS(parse_index(arg, &n) && n <= p->items.len, "there is no such item");
        u8 group = p->items.items[n - 1].group;
        *out = group && p->groups[group - 1] ? str_dup(arena, str_from_cstr(p->groups[group - 1]))
                                             : S("");
    } else if (IS("picker.footer")) {
        const Picker *p = &app->win->picker;
        NEEDS(p->open, "the picker is closed");
        *out = S("");
        for (u32 i = 0; i < p->footer_count; i++)
            *out = str_fmt(arena, "%.*s%s%s", STR_ARG(*out), i ? " | " : "", p->footer[i].label);
    } else if (IS("picker.header")) {
        NEEDS(app->win->picker.open, "the picker is closed");
        *out = str_dup(arena, str_from_cstr(app->win->picker.header));
    } else if (IS("picker.text")) {
        // What is typed in the picker's field.
        NEEDS(app->win->picker.open, "the picker is closed");
        const Buffer *typed = editor_buffer(app->win->picker.query);
        *out = rope_to_str(buf_text(typed), arena);
    } else if (IS("picker.cursor")) {
        // Where the field's cursor is drawn: at the end of the text, or how far before it.
        NEEDS(app->win->picker.open, "the picker is closed");
        f32 before = app->win->picker.field.text_end_x - app->win->picker.field.cursor_x;
        *out = fabsf(before) <= 1 ? S("end")
                                  : str_fmt(arena, "%.0f px before the end", (double)before);
    } else if (IS("picker.none")) {
        // The row that says nothing matches: whether it is inside the box, above its padding.
        NEEDS(app->win->picker.open, "the picker is closed");
        RectF row = app->win->picker.none_row, box = app->win->picker.rect;
        *out = row.h <= 0 ? S("none")
               : row.y >= box.y && row.y + row.h <= box.y + box.h - app->win->picker.row_h * 0.25f
                   ? S("inside")
                   : S("outside");
    } else if (IS("picker.selected")) {
        NEEDS(app->win->picker.open, "the picker is closed");
        *out = number(arena, app->win->picker.items.len ? app->win->picker.selected + 1 : 0);
    } else if (IS("tests")) {
        *out = tests_summary(app, arena);
    } else if (IS("outline")) {
        // The symbols of the active file, each after a dot per level it is nested.
        NEEDS(text_tab, "the active tab holds no text");
        const Outline *o = outline_of(text_tab->od);
        Str all = S("");
        for (usize i = 0; o && i < o->len; i++)
            all = str_fmt(arena, "%.*s%s%.*s%.*s", STR_ARG(all), all.len ? "; " : "",
                          (int)MIN(o->items[i].depth, 8u), "........", STR_ARG(o->items[i].name));
        *out = all;
    } else if (str_starts_with(query, S("notebook."))) {
        *out = notebook_state(app, str_sub(query, 9, query.len), arena);
    } else if (IS("python.cells")) {
        *out = python_cells_text(app, arena);
    } else if (IS("debug")) {
        // The debugger's state, as `wait-debug` reads it: state, frames, variables, watches.
        *out = debug_state_text(app, arena);
    } else if (IS("docker") || IS("podman")) {
        // The Containers or the Podman tab: endpoint, state, boxes, cards, links, the detail.
        *out =
            containers_state_text(app, IS("podman") ? CONTAINER_PODMAN : CONTAINER_DOCKER, arena);
    } else if (IS("kube")) {
        // The Kubernetes tab: the engine, boxes, cards, links, the selection and its detail.
        *out = kube_state_text(app, arena);
    } else if (IS("data")) {
        // The table of a Python value in the dock: its columns, rows and state.
        *out = data_view_text(app, arena);
    } else if (IS("sheet")) {
        // The spreadsheet or CSV table in front: its sheets, then its grid.
        *out = sheet_view_text(app, arena);
    } else if (IS("python.console")) {
        *out = python_console_text(app, arena);
    } else if (IS("color-picker")) {
        // The color picker: its field and the hue, saturation and value it shows.
        *out = color_picker_text(app, arena);
    } else if (IS("coverage") || str_starts_with(name, S("coverage."))) {
        // The marks of the text in front, the totals and the rest of coverage.c's state.
        *out = coverage_query(app, name, arena);
    } else if (IS("bookmarks")) {
        // Every bookmark of the project, "path:line; ...".
        *out = bookmarks_text(app, arena);
    } else if (IS("hex")) {
        // The active hex tab: its file, size, cursor, changes and the cursor's row.
        *out = hex_view_text(app, arena);
    } else if (IS("runnables")) {
        // The rows of the active file that have a ▶, from 1, and what each would run.
        NEEDS(text_tab, "the active tab holds no text");
        Str all = S("");
        u32 rows = rope_line_count(buf_text(text_tab->od->doc->buf));
        for (u32 row = 0; row < rows; row++) {
            const ViewRun *run = eview_run_on_row(&text_tab->view, row);
            if (run)
                all = str_fmt(arena, "%.*s%s%u %s", STR_ARG(all), all.len ? "; " : "", row + 1,
                              run->name);
        }
        *out = all;
    } else if (IS("device")) {
        *out = device_state(app, arena);
    } else if (IS("find")) {
        *out = app->win->find.open ? S("open") : S("closed");
    } else if (IS("find.count") && app->win->find.agent) {
        *out = number(arena, app->win->find.open ? agent_find_count(app) : 0);
    } else if (IS("find.current") && app->win->find.agent) {
        i32 cur = app->win->find.open ? agent_find_current(app) : -1;
        *out = number(arena, cur < 0 ? 0 : (u64)cur + 1);
    } else if (IS("find.count") && tab && tab->kind == TAB_TERMINAL) {
        *out = number(arena, app->win->find.open ? terminal_find_count(tab) : 0);
    } else if (IS("find.current") && tab && tab->kind == TAB_TERMINAL) {
        i32 cur = app->win->find.open ? terminal_find_current(tab) : -1;
        *out = number(arena, cur < 0 ? 0 : (u64)cur + 1);
    } else if (IS("find.count")) {
        NEEDS(ed, "the active tab holds no text");
        *out = number(arena, app->win->find.open ? editor_find_count(ed) : 0);
    } else if (IS("find.current")) {
        NEEDS(ed, "the active tab holds no text");
        i32 cur = app->win->find.open ? editor_find_current(ed) : -1;
        *out = number(arena, cur < 0 ? 0 : (u64)cur + 1);
    } else if (IS("find.options")) {
        u32 f = app->win->find.flags;
        *out = str_fmt(arena, "%s%s%s", f & FIND_CASE ? "case " : "", f & FIND_WORD ? "word " : "",
                       f & FIND_REGEX ? "regex " : "");
        out->len -= out->len ? 1 : 0;
    } else if (IS("search.options")) {
        // The options of the project search that are on.
        u32 f = app->pfind.flags;
        *out = str_fmt(arena, "%s%s%s", f & FIND_CASE ? "case " : "", f & FIND_WORD ? "word " : "",
                       f & FIND_REGEX ? "regex " : "");
        out->len -= out->len ? 1 : 0;
    } else if (IS("search.count")) {
        // What the project search found: "3 matches, 1 files".
        *out = str_fmt(arena, "%u matches, %u files", app->pfind.hits, app->pfind.files);
    } else if (IS("excerpts.folded")) {
        // How many files of the active tab of excerpts have their excerpts folded away.
        *out = number(arena, multi_folded_count(app));
    } else if (IS("search.rows")) {
        // The rows of the project search in view: "find", "find replace", "find replace files".
        const ProjectFind *f = &app->pfind;
        *out = str_fmt(arena, "find%s%s", f->show[1] ? " replace" : "", f->show[2] ? " files" : "");
    } else if (IS("find.error")) {
        *out = app->win->find.error ? str_from_cstr(app->win->find.error) : S("");
    } else if (IS("python.interpreter")) {
        // What the status bar says of the project's Python, whatever file is in front.
        char label[200];
        python_env_label(python_env(app), label, sizeof label);
        *out = str_dup(arena, str_from_cstr(label));
    } else if (IS("status.python")) {
        // The status bar's item for the file in front: empty unless it is a Python file.
        char label[200];
        python_status_text(app, tab ? tab->od : NULL, label, sizeof label);
        *out = str_dup(arena, str_from_cstr(label));
    } else if (IS("python.packages")) {
        *out = python_packages_text(app, arena);
    } else if (IS("python.path")) {
        *out = str_dup(arena, str_from_cstr(python_path(app)));
    } else if (IS("status.right")) {
        // The actions of the items in the right half of the status bar, from the left.
        const StatusItem *sorted[STATUS_ITEMS];
        u32 n = 0;
        f32 middle = app->win->status_rect.x + app->win->status_rect.w * 0.5f;
        for (u32 i = 0; i < app->win->status_count; i++) {
            const StatusItem *it = &app->win->status_items[i];
            if (!it->action || it->rect.x < middle) continue;
            u32 at = n++;
            for (; at > 0 && sorted[at - 1]->rect.x > it->rect.x; at--) sorted[at] = sorted[at - 1];
            sorted[at] = it;
        }
        *out = S("");
        for (u32 i = 0; i < n; i++)
            *out = str_fmt(arena, "%.*s%s%s", STR_ARG(*out), i ? " " : "", sorted[i]->action);
    } else if (IS("tree.problems")) {
        *out = tree_problems_text(app, arena);
    } else if (IS("tree.rows")) {
        tree_rows(app);
        *out = number(arena, app->win->tree.rows.len);
    } else if (IS("tree.row")) {
        tree_rows(app);
        u32 n;
        NEEDS(parse_index(arg, &n) && n <= app->win->tree.rows.len, "there is no such row");
        *out = str_dup(arena, tree_row_path(app, n - 1));
    } else if (IS("tree.name")) {
        // What the row shows: "lib / core" for folders sharing it, where tree.row gives the
        // path of the last.
        tree_rows(app);
        u32 n;
        NEEDS(parse_index(arg, &n) && n <= app->win->tree.rows.len, "there is no such row");
        *out = str_dup(arena, tree_row_name(app, n - 1, arena));
    } else if (IS("tree.sizes")) {
        // Whether the tree shows sizes, and whether the folders have been weighed.
        *out = !tree_sizes_shown(app)     ? S("off")
               : app->tree_sizes.scanning ? S("weighing")
               : app->tree_sizes.usage    ? S("on")
                                          : S("waiting");
    } else if (IS("tree.size")) {
        // What the row shows as its size, and its part of the folder holding it in
        // hundredths: "1.5 KB 37%". "…" while it is not known, "" when sizes are not shown.
        tree_rows(app);
        u32 n;
        NEEDS(parse_index(arg, &n) && n <= app->win->tree.rows.len, "there is no such row");
        u64 bytes = 0;
        f32 share = -1;
        char size[16];
        if (!tree_sizes_shown(app)) {
            *out = S("");
        } else if (!tree_row_size(app, n - 1, &bytes, &share)) {
            *out = S("…");
        } else {
            disk_size_text(bytes, size, sizeof size);
            *out = share < 0 ? str_fmt(arena, "%s", size)
                             : str_fmt(arena, "%s %d%%", size, (int)(share * 100 + 0.5f));
        }
    } else if (IS("tree.marked")) {
        // How many entries are selected together: 0 when the selection is one row.
        *out = number(arena, tree_marked_count(app));
    } else if (IS("tree.selected")) {
        tree_rows(app);
        *out = app->win->tree.rows.len ? str_dup(arena, tree_row_path(app, app->win->tree.selected))
                                       : S("");
    } else if (IS("tree.scroll")) {
        // The first row of the file tree on screen, from 1, as "scroll" is for the editor.
        const FileTree *t = &app->win->tree;
        *out = number(arena, t->row_h > 0 ? (u64)(t->scroll / t->row_h) + 1 : 1);
    } else if (IS("scroll-x")) {
        // How far the active editor is scrolled sideways, in points.
        NEEDS(text_tab, "the active tab holds no text");
        *out = number(arena, (u64)(text_tab->view.scroll_x / app->win->scale + 0.5));
    } else if (IS("tree.scroll-x")) {
        // How far the file tree is scrolled sideways, in points.
        *out = number(arena, (u64)(app->win->tree.scroll_x / app->win->scale + 0.5));
    } else if (IS("scrollbars.side")) {
        // The scroll bars the side panel shows now: "down", "sideways", both, or "hidden".
        *out = S("hidden");
        for (u32 i = 0; i < app->win->bars.seen_count; i++) {
            const ScrollArea *s = &app->win->bars.seen[i];
            if (!app_dock_at(app, s->area.x + 1, s->area.y + 1) ||
                app_scrollbar_alpha(app, s->what) <= 0 || (!s->down && !s->sideways))
                continue;
            *out = s->down && s->sideways ? S("down, sideways")
                   : s->down              ? S("down")
                                          : S("sideways");
        }
    } else if (IS("scroll")) {
        NEEDS(text_tab, "the active tab holds no text");
        *out = number(arena, eview_row_at(&text_tab->view, text_tab->view.scroll_y, NULL) + 1);
    } else if (IS("scrollbar.git")) {
        // The changes marked on the scroll bar, each as its kind and where it starts on the
        // track, in percent: "added 40%, removed staged 90%".
        NEEDS(text_tab, "the active tab holds no text");
        GitScrollMark marks[64];
        usize n = g_look.scrollbar_git_diff && g_look.scrollbar_show != SCROLLBAR_NEVER
                      ? eview_scrollbar_git(&text_tab->view, marks, ARRAY_LEN(marks))
                      : 0;
        static const char *const kinds[] = {"same", "added", "changed", "removed"};
        Str s = S("");
        for (usize i = 0; i < n; i++)
            s = str_fmt(arena, "%.*s%s%s%s %d%%", STR_ARG(s), i ? ", " : "", kinds[marks[i].kind],
                        marks[i].staged ? " staged" : "", (int)(marks[i].top * 100 + 0.5f));
        *out = s;
    } else if (IS("swatches")) {
        // How many colors of the active stylesheet have a square beside them.
        NEEDS(text_tab, "the active tab holds no text");
        *out = number(arena, text_tab->view.swatch_count);
    } else if (IS("minimap")) {
        // "off", or what the minimap shows: "rows 1-200 of 950, view 1-28".
        NEEDS(text_tab, "the active tab holds no text");
        u32 rows, first, last, top, bottom;
        if (eview_minimap(&text_tab->view, &rows, &first, &last, &top, &bottom))
            *out = str_fmt(arena, "rows %u-%u of %u, view %u-%u", first, last, rows, top, bottom);
        else
            *out = S("off");
    } else if (IS("scrollbar.marks")) {
        // The matches of the find bar and the diagnostics marked on the active editor's
        // scroll bar, in percent of the track: "match 12%, error 40%".
        NEEDS(text_tab, "the active tab holds no text");
        ScrollMark marks[64];
        usize n = g_look.scrollbar_show != SCROLLBAR_NEVER
                      ? eview_scrollbar_marks(&text_tab->view, marks, ARRAY_LEN(marks))
                      : 0;
        static const char *const kinds[] = {"match",       "error", "warning",
                                            "information", "hint",  "uncovered"};
        Str s = S("");
        for (usize i = 0; i < n; i++)
            s = str_fmt(arena, "%.*s%s%s %d%%", STR_ARG(s), i ? ", " : "",
                        kinds[MIN(marks[i].kind, 5)], (int)(marks[i].top * 100 + 0.5f));
        *out = s;
    } else if (IS("rows")) {
        NEEDS(ed, "the active tab holds no text");
        *out = number(arena, dmap_row_count(editor_display(ed)));
    } else if (IS("folded")) {
        NEEDS(ed, "the active tab holds no text");
        u32 n;
        NEEDS(parse_index(arg, &n), "give a line number, from 1");
        *out = boolean(dmap_is_fold_start(editor_display(ed), n - 1));
    } else if (IS("file")) {
        NEEDS(arg.len, "give a path in the project");
        if (!os_read_file(arena, str_cstr(arena, project_path(app, arg, arena)), out))
            *out = S("(missing)");
    } else if (IS("file.hex")) {
        // The bytes of a file, for what is not UTF-8: "63 61 66 e9 0a".
        NEEDS(arg.len, "give a path in the project");
        Str raw;
        if (!os_read_file(arena, str_cstr(arena, project_path(app, arg, arena)), &raw)) {
            *out = S("(missing)");
        } else {
            *out = S("");
            for (usize i = 0; i < raw.len; i++)
                *out = str_fmt(arena, "%.*s%s%02x", STR_ARG(*out), i ? " " : "", (u8)raw.ptr[i]);
        }
    } else if (IS("file.link")) {
        // What a symbolic link of the project names, to tell that a save kept it a link.
        NEEDS(arg.len, "give a path in the project");
        char target[4096];
        ssize_t n = readlink(str_cstr(arena, project_path(app, arg, arena)), target, sizeof target);
        *out = n < 0 || n == (ssize_t)sizeof target ? S("(not a link)")
                                                    : str_dup(arena, (Str){target, (usize)n});
    } else if (IS("file.sha256")) {
        // A file's bytes as their SHA-256, to tell that a binary file was left as it was.
        NEEDS(arg.len, "give a path in the project");
        Str raw;
        if (!os_read_file(arena, str_cstr(arena, project_path(app, arg, arena)), &raw)) {
            *out = S("(missing)");
        } else {
            Sha256 h;
            char *hex = arena_push(arena, 65, 1);
            sha256_init(&h);
            sha256_update(&h, raw.ptr, raw.len);
            sha256_finish(&h, hex);
            *out = (Str){hex, 64};
        }
    } else if (IS("git")) {
        // What git says in the project's repository: "git log -1 --format=%s", "git show :a.txt".
        NEEDS(arg.len, "give git's arguments");
        NEEDS(app->git.repo, "the project is not in a git repository");
        const char *words[16];
        u32 n = 0;
        for (Str rest = arg; rest.len && n + 1 < ARRAY_LEN(words);) {
            usize sp = MIN(str_find_char(rest, ' '), rest.len);
            if (sp) words[n++] = str_cstr(arena, str_sub(rest, 0, sp));
            rest = str_sub(rest, MIN(sp + 1, rest.len), rest.len);
        }
        words[n] = NULL;
        GitResult r = git_run(arena, app->git.top, words);
        *out = str_trim(r.code == 0 ? r.out : r.err);
    } else if (IS("exists")) {
        NEEDS(arg.len, "give a path in the project");
        *out = boolean(os_file_info(str_cstr(arena, project_path(app, arg, arena))).exists);
    } else if (IS("setting")) {
        for (usize i = 0; i < ARRAY_LEN(k_settings); i++) {
            if (!str_eq(arg, str_from_cstr(k_settings[i].name))) continue;
            const char *field = (const char *)&app->settings + k_settings[i].offset;
            switch (k_settings[i].kind) {
            case SET_BOOL:
                *out = boolean(*(const bool *)field);
                break;
            case SET_U32:
                *out = number(arena, *(const u32 *)field);
                break;
            case SET_F32:
                *out = str_fmt(arena, "%g", (double)*(const f32 *)field);
                break;
            case SET_TEXT:
                *out = str_dup(arena, str_from_cstr(field));
                break;
            }
            return true;
        }
        NEEDS(false, "no such setting is known to the tests");
    } else if (IS("a11y.focus")) {
        // The node a screen reader is told has the keyboard, as "role: label".
        *out = a11y_focus_text(app, arena);
    } else if (IS("a11y.tree")) {
        // The window's tree as of the last frame, a node per line, indented by depth.
        *out = a11y_tree_text(app, arena);
    } else if (IS("a11y.said")) {
        // The last announcements, a line each, the newest last.
        *out = a11y_said_text(app, arena);
    } else if (IS("a11y.last-said")) {
        u32 n = app->win->a11y.said_count;
        *out = n ? str_dup(arena, str_from_cstr(app->win->a11y.said[n - 1])) : S("");
    } else if (IS("a11y.sounds")) {
        *out = a11y_sounds_text(app, arena);
    } else if (IS("a11y.unlabeled")) {
        // The nodes that can be pressed or focused and have no label: none, in a good tree.
        *out = a11y_unlabeled_text(app, arena);
    } else if (IS("a11y.tab-moves-focus")) {
        *out = boolean(app->win->a11y.tab_focus);
    } else if (IS("hints")) {
        *out = app->win->hints.on ? S("on") : S("off");
    } else if (IS("hints.shown")) {
        // A badge per line, as of the last frame: the action, then its keys.
        *out = str_dup(arena, str_from_cstr(app->win->hints.shown));
    } else if (IS("dock.header")) {
        // The tabs at the top of the dock that holds the files: the first one's title, then
        // the others as their icons, "files" or "git" with the count beside it, the one shown
        // marked with *: "*Agent, files, git 3". Empty when the files are in no visible dock.
        SideDock *d = app_side_dock(app, SIDE_FILES);
        Str s = S("");
        for (u32 i = 0; d && d->visible && i < d->tab_count; i++) {
            u8 panel = d->tab_panel[i];
            Str part = i == 0              ? (panel == SIDE_FILES ? S("project")
                                              : panel == SIDE_GIT ? S("Git")
                                                                  : S("panel"))
                       : panel == SIDE_GIT ? (app->git.status.count
                                                  ? str_fmt(arena, "git %u", app->git.status.count)
                                                  : S("git"))
                                           : S("files");
            if (i == 0 && panel == SIDE_AGENT) part = S("Agent");
            s = str_fmt(arena, "%.*s%s%s%.*s", STR_ARG(s), i ? ", " : "",
                        d->side == panel ? "*" : "", STR_ARG(part));
        }
        *out = s;
    } else if (IS("window.opacity")) {
        // How opaque the window is, in hundredths: 100 for a window that hides what is behind.
        *out = number(arena, (u32)(window_opacity(app->win->window) * 100 + 0.5f));
    } else if (IS("theme")) {
        *out = str_dup(arena, str_from_cstr(g_theme_spec.name));
    } else if (IS("icon-theme")) {
        *out = str_from_cstr(app->icon_theme ? app_icon_theme_in_use(app) : ICON_THEME_BUILTIN);
    } else if (IS("theme.color")) {
        NEEDS(arg.len, "give a color name, such as background");
        u32 i = 0;
        while (i < THEME_COLOR_COUNT && !str_eq(arg, str_from_cstr(theme_color_name(i)))) i++;
        NEEDS(i < THEME_COLOR_COUNT, "no theme color has that name");
        *out = str_fmt(arena, "#%08x", g_theme_spec.colors[i]);
    } else if (IS("binding")) {
        NEEDS(arg.len, "give an action");
        const char *keys = app_binding_for(app, str_cstr(arena, arg));
        *out = keys ? str_dup(arena, str_from_cstr(keys)) : S("");
    } else if (IS("agent.site-rules")) {
        *out = agent_web_state(app, arena);
    } else if (IS("agent.web-search")) {
        *out = agent_web_search_state(app, arena);
    } else if (str_starts_with(name, S("agent.")) &&
               agent_context_query(app, name, arg, arena, out)) {
    } else if (str_starts_with(name, S("agent."))) {
        return agent_query(app, name, arg, arena, out, error);
    } else if (str_starts_with(name, S("merge")) && merge_query(app, name, arena, out)) {
    } else if (str_starts_with(name, S("git.")) && git_query(app, name, arg, arena, out)) {
    } else if (str_starts_with(name, S("hosting.")) && hosting_query(app, name, arg, arena, out)) {
    } else if (str_starts_with(name, S("review."))) {
        return review_query(app, name, arg, arena, out, error);
    } else if (IS("keymap.recording")) {
        // The action keys are being recorded for and the keys so far, or "off".
        const struct KeyRecord *r = &app->win->key_record;
        char keys[64] = "";
        keymap_keys_text(r->press, r->count, keys, sizeof keys);
        *out = r->on ? str_fmt(arena, "%s: %s", r->action, keys) : S("off");
    } else if (IS("keymap.file")) {
        // keymap.json as it is on disk, or "(missing)".
        char *path =
            str_cstr(arena, str_fmt(arena, "%.*s/keymap.json", STR_ARG(config_dir(arena))));
        if (!os_read_file(arena, path, out)) *out = S("(missing)");
    } else if (IS("keymap.unknown-actions")) {
        // The bindings of Wye's own keys and of every base keymap whose action is not one.
        *out = keymap_unknown_actions(arena);
    } else if (IS("prediction")) {
        *out = predict_look(app, arena);
    } else if (IS("voice.microphone")) {
        const char *mic = voice_microphone(app);
        *out = str_dup(arena, str_from_cstr(mic[0] ? mic : "(default)"));
    } else if (IS("voice.model")) {
        *out = str_dup(arena, str_from_cstr(voice_model(app)));
    } else if (IS("voice.language")) {
        *out = str_dup(arena, str_from_cstr(voice_language(app)));
    } else if (IS("menu")) {
        // The open context menu: its rows, comma separated ("-" a separator, " (off)" after a
        // row that cannot be chosen), or "closed".
        *out = menus_context_text(app, arena);
    } else if (IS("record")) {
        // "idle", or "recording window 1280x800 frames 12 audio": state, what, the video's
        // size in pixels, frames written so far, and whether the microphone is recorded.
        *out = record_state_text(app, arena);
    } else if (IS("record.file")) {
        // The last recording's file name and its frames, or "failed: why"; empty before one.
        *out = record_last_file(app, arena);
    } else if (IS("http")) {
        *out = http_client_state(app, arena);
    } else if (IS("http.response")) {
        *out = http_client_response(app, arena);
    } else if (IS("about")) {
        *out = app->win->about_open ? S("open") : S("closed");
    } else if (IS("storage")) {
        // What Wye's own files take, as the About panel says it.
        char text[64];
        cleanup_usage_text(app, text, sizeof text);
        *out = str_dup(arena, str_from_cstr(text));
    } else if (IS("macro.recording")) {
        *out = macro_recording(app) ? S("true") : S("false");
    } else if (IS("macro.steps")) {
        *out = number(arena, macro_step_count(app));
    } else if (IS("macro.saved")) {
        *out = macro_saved_text(arena);
    } else if (IS("zen")) {
        *out = app->win->zen.on ? S("on") : S("off");
    } else if (IS("zen.margin")) {
        // Points between the active pane's left edge and its text: the column zen mode centres.
        NEEDS(text_tab, "the active tab holds no text");
        Pane *p = app->win->active_pane;
        *out = number(arena, (u64)roundf((p->content.x - p->rect.x) / app->win->scale));
    } else if (IS("line-numbers")) {
        *out = boolean(g_look.line_numbers);
    } else if (IS("performance")) {
        *out = app->perf_open ? S("open") : S("closed");
    } else if (IS("performance.cpu") || IS("performance.memory")) {
        // The rows of a breakdown as the panel lists them, the largest first.
        const UsageMeter *u = &app->usage;
        bool cpu = IS("performance.cpu");
        u32 count = cpu ? u->share_count : u->memory_count;
        Str list = S("");
        for (u32 i = 0; i < count; i++) {
            const char *part = cpu ? u->shares[i].name : u->memory_parts[i].name;
            list = str_fmt(arena, "%.*s%s%s", STR_ARG(list), i ? ", " : "", part);
        }
        *out = list;
    } else if (IS("telemetry")) {
        static const char *const pages[] = {"metrics", "events", "reports"};
        *out = !app->tel.open ? S("closed")
                              : str_from_cstr(pages[MIN(app->tel.page, ARRAY_LEN(pages) - 1)]);
    } else if (IS("update")) {
        *out = update_state_text(app, arena);
    } else if (IS("update.card")) {
        *out = update_card_text(app, arena);
    } else if (IS("extensions")) {
        *out = ext_summary(app, arena);
    } else if (IS("problems")) {
        NEEDS(text_tab, "the active tab holds no text");
        *out = refactor_problems_text(app, arena);
    } else if (IS("misspelled")) {
        NEEDS(text_tab, "the active tab holds no text");
        *out = spell_misspelled_list(app, arena);
    } else if (IS("highlights")) {
        NEEDS(text_tab, "the active tab holds no text");
        u32 n;
        lspx_highlights(text_tab->od, &n);
        *out = number(arena, n);
    } else if (IS("lens")) {
        NEEDS(text_tab, "the active tab holds no text");
        u32 n;
        NEEDS(parse_index(arg, &n), "give a line number, from 1");
        const char *lens = lspx_lens(text_tab->od, n - 1);
        *out = str_from_cstr(lens ? lens : "");
    } else if (IS("lens.lines")) {
        // The lines of the active text that have a band of code lenses above them: "1,3".
        NEEDS(text_tab, "the active tab holds no text");
        *out = S("");
        for (u32 i = 0; i < text_tab->view.band_count; i++)
            if (text_tab->view.bands[i].conflict == BAND_LENS)
                *out = str_fmt(arena, "%.*s%s%u", STR_ARG(*out), out->len ? "," : "",
                               text_tab->view.bands[i].line + 1);
    } else if (IS("linked-edit")) {
        // The text at the cursor that typing changes in two places at once; "" when none is.
        *out = str_dup(arena, str_from_cstr(tags_linked_text(app)));
    } else if (IS("inline-completion")) {
        // The completion shown as grey text at the cursor; "" when none is.
        *out = str_dup(arena, str_from_cstr(agent_ghost_text(app)));
    } else if (IS("doc.links")) {
        // The links a hover or completion documentation shows: "text -> target", by " | ".
        Str all = S("");
        for (usize i = 0; i < app->assist.links.len; i++)
            all = str_fmt(arena, "%.*s%s%s -> %s", STR_ARG(all), i ? " | " : "",
                          app->assist.links.items[i].text, app->assist.links.items[i].href);
        *out = all;
    } else if (IS("terminal.pictures")) {
        // The pictures on the active terminal's screen, and the textures they were drawn with.
        NEEDS(tab && tab->kind == TAB_TERMINAL, "the active tab is not a terminal");
        *out = terminal_pictures_text(tab, arena);
    } else if (IS("hover")) {
        // The text of the hover box, from a language server or the debugger; "" when closed.
        const Popup *hp = &app->assist.hover;
        *out = str_dup(arena, str_from_cstr(hp->open && hp->text ? hp->text : ""));
    } else if (IS("doc.code-colored")) {
        *out = number(arena, app->assist.code_colored);
    } else if (IS("conflicts")) {
        NEEDS(text_tab, "the active tab holds no text");
        *out = number(arena, conflict_count(app));
    } else if (IS("conflict.hover")) {
        *out = str_from_cstr(conflict_hovered(app));
    } else if (IS("peek.hover")) {
        *out = str_from_cstr(git_peek_hovered(app));
    } else if (IS("conflict.band")) {
        u32 n;
        NEEDS(parse_index(arg, &n), "give a conflict's number, from 1");
        *out = conflict_band_text(app, n - 1, arena);
    } else if (IS("conflict.note")) {
        NEEDS(rope, "the active tab holds no text");
        u32 n, count;
        NEEDS(parse_index(arg, &n), "give a line number, from 1");
        NEEDS(n <= rope_line_count(rope), "there is no such line");
        const ConflictRegion *regions = conflicts_of(text_tab->od, &count);
        Color color;
        const char *note = conflict_note(regions, count, rope_line_start(rope, n - 1), &color);
        *out = str_from_cstr(note ? note : "");
    } else if (IS("statistics")) {
        *out = stats_state(app, arena);
    } else if (IS("browser")) {
        *out = agent_browser_state(app, arena);
    } else if (IS("settings-editor")) {
        *out = settings_view_state(app, arena);
    } else if (IS("settings-unlisted")) {
        *out = settings_view_unlisted(app, arena);
    } else if (IS("settings-absent")) {
        *out = settings_view_absent(app, arena);
    } else if (IS("compare")) {
        NEEDS(compare_is(tab), "the active tab is not a comparison");
        *out = compare_state(app, arena);
    } else if (IS("compare.changes")) {
        NEEDS(compare_is(tab), "the active tab is not a comparison");
        *out = number(arena, compare_changes(app));
    } else if (IS("compare.old")) {
        NEEDS(compare_is(tab), "the active tab is not a comparison");
        *out = compare_left_text(app, arena);
    } else if (IS("clipboard")) {
        *out = clipboard_get(arena);
    } else if (IS("remote.cursors")) {
        NEEDS(text_tab, "the active tab holds no text");
        const Buffer *buf = text_tab->od->doc->buf;
        u32 total = 0;
        for (u32 replica = 1; replica <= 32; replica++) {
            if (replica == buf_replica(buf)) continue;
            u32 count;
            buf_selections(buf, replica, &count);
            total += count;
        }
        *out = number(arena, total);
    } else {
        *error = str_fmt(arena, "unknown query \"%.*s\"", STR_ARG(name));
        return false;
    }
    return true;
#undef IS
#undef NEEDS
}

static void dump_one(App *app, Arena *arena, Str *out, const char *query) {
    Str value, error = {0};
    bool ok = app_query(app, str_from_cstr(query), arena, &value, &error);
    Str shown = ok ? value : str_concat(arena, S("! "), error);
    // One line per query: line breaks are shown as \n.
    Str flat = S("");
    usize from = 0;
    for (usize i = 0; i <= shown.len; i++) {
        if (i < shown.len && shown.ptr[i] != '\n') continue;
        flat = str_fmt(arena, "%.*s%.*s%s", STR_ARG(flat), (int)(i - from), shown.ptr + from,
                       i < shown.len ? "\\n" : "");
        from = i + 1;
    }
    *out = str_fmt(arena, "%.*s%-16s %.*s\n", STR_ARG(*out), query, STR_ARG(flat));
}

Str app_query_dump(App *app, Arena *arena) {
    static const char *const k_plain[] = {"windows",
                                          "tray",
                                          "tray.count",
                                          "tab",
                                          "tabs",
                                          "panes",
                                          "pane",
                                          "layout",
                                          "scrollbars",
                                          "minimap",
                                          "swatches",
                                          "lens.lines",
                                          "inline-completion",
                                          "linked-edit",
                                          "scrollbar.marks",
                                          "focus",
                                          "dirty",
                                          "cursor",
                                          "cursors",
                                          "selection",
                                          "selections",
                                          "lines",
                                          "rows",
                                          "scroll",
                                          "status",
                                          "picker",
                                          "picker.items",
                                          "find",
                                          "find.count",
                                          "find.current",
                                          "find.error",
                                          "find.options",
                                          "search.options",
                                          "search.rows",
                                          "search.count",
                                          "excerpts.folded",
                                          "tree.rows",
                                          "tree.problems",
                                          "status.right",
                                          "tree.selected",
                                          "tree.marked",
                                          "tree.sizes",
                                          "theme",
                                          "icon-theme",
                                          "clipboard",
                                          "remote.cursors",
                                          "conflicts",
                                          "about",
                                          "storage",
                                          "performance",
                                          "telemetry",
                                          "device",
                                          "statistics",
                                          "browser",
                                          "update",
                                          "update.card",
                                          "encoding",
                                          "hot-exit",
                                          "bookmarks",
                                          "modal.mode",
                                          "modal.line",
                                          "modal.cursor",
                                          "modal.yank",
                                          "modal.numbers",
                                          "modal.at",
                                          "coverage",
                                          "coverage.summary",
                                          "coverage.stale"};
    Str out = S("");
    for (usize i = 0; i < ARRAY_LEN(k_plain); i++) dump_one(app, arena, &out, k_plain[i]);
    for (usize i = 0; app->win->picker.open && i < MIN(app->win->picker.items.len, 20); i++) {
        dump_one(app, arena, &out, str_cstr(arena, str_fmt(arena, "picker.item %zu", i + 1)));
        if (app->win->picker.two_lines)
            dump_one(app, arena, &out, str_cstr(arena, str_fmt(arena, "picker.sub %zu", i + 1)));
    }
    tree_rows(app);
    for (usize i = 0; i < MIN(app->win->tree.rows.len, 30); i++) {
        dump_one(app, arena, &out, str_cstr(arena, str_fmt(arena, "tree.row %zu", i + 1)));
        // Only where it says more than the path does: a row that folders share.
        if (!str_eq(tree_row_name(app, (u32)i, arena),
                    app->project->entries[app->win->tree.rows.items[i]].name))
            dump_one(app, arena, &out, str_cstr(arena, str_fmt(arena, "tree.name %zu", i + 1)));
        if (tree_sizes_shown(app))
            dump_one(app, arena, &out, str_cstr(arena, str_fmt(arena, "tree.size %zu", i + 1)));
    }
    if (compare_is(app_active_tab(app))) {
        dump_one(app, arena, &out, "compare");
        dump_one(app, arena, &out, "compare.changes");
        dump_one(app, arena, &out, "compare.old");
    }
    if (notebook_is(app_active_tab(app))) {
        static const char *const k_notebook[] = {"notebook.mode",     "notebook.kernel",
                                                 "notebook.selected", "notebook.cells",
                                                 "notebook.outputs",  "notebook.input"};
        for (usize i = 0; i < ARRAY_LEN(k_notebook); i++) dump_one(app, arena, &out, k_notebook[i]);
    }
    dump_one(app, arena, &out, "text");
    return out;
}

// --- targets ------------------------------------------------------------------

static bool visible(RectF r) {
    return r.w > 0 && r.h > 0;
}

static bool fail(Arena *arena, Str *error, Str spec, const char *why) {
    *error = str_fmt(arena, "%.*s: %s", STR_ARG(spec), why);
    return false;
}

// Splits off a word, or a quoted string, from the front of s.
static Str next_word(Str *s) {
    *s = str_trim(*s);
    if (!s->len) return S("");
    if (s->ptr[0] == '"') {
        usize end = 1;
        while (end < s->len && s->ptr[end] != '"') end++;
        Str w = str_sub(*s, 1, end);
        *s = str_sub(*s, MIN(end + 1, s->len), s->len);
        return w;
    }
    usize end = 0;
    while (end < s->len && s->ptr[end] != ' ') end++;
    Str w = str_sub(*s, 0, end);
    *s = str_sub(*s, end, s->len);
    return w;
}

// The point of a text position in a view, as a click would need it: on the boundary before
// the character, so that the click lands on the position itself.
static bool text_point(App *app, Tab *t, Str where, bool gutter, f32 *x, f32 *y, Str spec,
                       Arena *arena, Str *error) {
    if (!t || t->kind != TAB_TEXT) return fail(arena, error, spec, "the pane shows no text");
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 offset;
    if (gutter) {
        u32 line;
        if (!parse_index(where, &line) || line > rope_line_count(rope))
            return fail(arena, error, spec, "there is no such line");
        offset = rope_line_start(rope, line - 1);
    } else if (!parse_point(rope, where, &offset)) {
        return fail(arena, error, spec, "there is no such position (ROW:COL, from 1:1)");
    }
    EditorView *v = &t->view;
    DisplayMap *dm = editor_display(t->ed);
    if (!gutter) {
        TextPoint tp = rope_offset_to_point(rope, offset);
        if (dmap_is_hidden(dm, tp.row)) return fail(arena, error, spec, "the line is folded away");
    }
    DisplayPoint dp = dmap_offset_to_point(dm, offset, BIAS_RIGHT);
    f64 top = (f64)v->area.y + eview_row_y(v, dp.row) - v->scroll_y;
    *y = (f32)(top + v->line_h * 0.5);
    *x = gutter ? v->area.x + v->gutter_w * 0.5f
                : (f32)((f64)v->text_x + dp.col * (f64)v->cell_w - v->scroll_x + v->cell_w * 0.2);
    f32 text_top = v->area.y + (v->sticky_count ? v->sticky_h : 0);
    if (*y < text_top || *y > v->area.y + v->area.h)
        return fail(arena, error, spec, "the line is not on screen; scroll first");
    if (!gutter && (*x < v->text_x || *x > v->area.x + v->area.w))
        return fail(arena, error, spec, "the column is not on screen; scroll first");
    return true;
}

bool app_target(App *app, Str spec, f32 *x, f32 *y, Arena *arena, Str *error) {
    spec = str_trim(spec);
    Str rest = spec;
    Str kind = next_word(&rest);
    Str arg = next_word(&rest);
    // "in pane N" picks the pane of a tab or of a text position.
    u32 pane_no = 0;
    Str in = next_word(&rest);
    if (str_eq(in, S("in"))) {
        if (!str_eq(next_word(&rest), S("pane")) || !parse_index(next_word(&rest), &pane_no))
            return fail(arena, error, spec, "write \"in pane N\"");
    } else if (in.len) {
        return fail(arena, error, spec, "unexpected words after the target");
    }
    Pane *panes[64];
    u32 count = 0;
    leaves(app->win->root_pane, panes, &count, ARRAY_LEN(panes));
    if (pane_no > count) return fail(arena, error, spec, "there is no such pane");
    RectF r = {0};
    bool centre = true;

    if (str_eq(kind, S("tab")) || str_eq(kind, S("tab-close"))) {
        Pane *found = NULL;
        u32 index = 0, matches = 0;
        for (u32 p = 0; p < count; p++) {
            if (pane_no && p + 1 != pane_no) continue;
            for (u32 i = 0; i < panes[p]->tabs.len; i++) {
                if (!str_eq(tab_name(app, panes[p]->tabs.items[i], arena), arg)) continue;
                found = panes[p], index = i;
                matches++;
            }
        }
        if (!matches) return fail(arena, error, spec, "there is no such tab");
        if (matches > 1) return fail(arena, error, spec, "several tabs match; add \"in pane N\"");
        if (index >= found->tab_rects.len) return fail(arena, error, spec, "the tab is not drawn");
        r = found->tab_rects.items[index];
        if (str_eq(kind, S("tab-close"))) {
            // Where panels_mouse_down sees the cross: the last (or first) 22 points.
            bool left = app->settings.tab_close_position == TAB_CLOSE_LEFT;
            r = (RectF){left ? r.x : r.x + r.w - pts(app, 22), r.y, pts(app, 22), r.h};
        }
        RectF room = found->tabbar;
        if (r.x + r.w * 0.5f > room.x + room.w) return fail(arena, error, spec, "not on screen");
    } else if (str_eq(kind, S("tree"))) {
        tree_rows(app);
        FileTree *t = &app->win->tree;
        if (!visible(t->rect)) return fail(arena, error, spec, "the file tree is hidden");
        u32 row = UINT32_MAX;
        for (u32 i = 0; i < t->rows.len; i++)
            if (str_eq(tree_row_path(app, i), arg)) row = i;
        if (row == UINT32_MAX) return fail(arena, error, spec, "no such row in the file tree");
        f32 top = (f32)((f64)t->rect.y + row * (f64)t->row_h - t->scroll);
        r = (RectF){t->rect.x, top, t->rect.w, t->row_h};
        if (top < t->rect.y || top + t->row_h > t->rect.y + t->rect.h)
            return fail(arena, error, spec, "the row is not on screen; scroll first");
    } else if (str_eq(kind, S("picker"))) {
        Picker *p = &app->win->picker;
        u32 n;
        if (!p->open) return fail(arena, error, spec, "the picker is closed");
        // An empty list of two lines has one row: what Enter would create from the text.
        bool create_row = !p->items.len && p->two_lines && p->free_text;
        if (!parse_index(arg, &n) || n > MAX(p->items.len, create_row ? 1 : 0))
            return fail(arena, error, spec, "there is no such item");
        // The row that says what Enter would create is the list's only one.
        if (!p->items.len)
            r = (RectF){p->list.x, p->list.y, p->list.w, p->row_h};
        else if (!picker_row_rect(p, n - 1, &r))
            return fail(arena, error, spec, "the item is not on screen");
    } else if (str_eq(kind, S("picker-footer"))) {
        Picker *p = &app->win->picker;
        u32 n;
        if (!p->open) return fail(arena, error, spec, "the picker is closed");
        if (!parse_index(arg, &n) || n > p->footer_count)
            return fail(arena, error, spec, "there is no such button under the list");
        r = p->footer_rects[n - 1];
    } else if (str_eq(kind, S("picker-remove")) || str_eq(kind, S("picker-alt"))) {
        // The buttons of the row under the pointer, or of the selected one.
        Picker *p = &app->win->picker;
        if (!p->open) return fail(arena, error, spec, "the picker is closed");
        r = str_eq(kind, S("picker-alt")) ? p->alt_rect : p->remove_rect;
        if (!visible(r)) return fail(arena, error, spec, "that row has no such button");
    } else if (str_eq(kind, S("title-project"))) {
        if (!visible(app->win->title_project))
            return fail(arena, error, spec, "no title bar is drawn");
        r = app->win->title_project;
    } else if (str_eq(kind, S("picker-tab"))) {
        Picker *p = &app->win->picker;
        u32 n;
        if (!p->open) return fail(arena, error, spec, "the picker is closed");
        if (!parse_index(arg, &n) || n > p->tab_count)
            return fail(arena, error, spec, "there is no such tab");
        r = p->tab_rects[n - 1];
    } else if (str_eq(kind, S("hint"))) {
        // A row of a pane with no tab, by the action it runs ("hint find-file [in pane N]"), or
        // a recent project's by its folder's name ("hint recent:wye").
        Pane *p = pane_no ? panes[pane_no - 1] : app->win->active_pane;
        u32 i = 0;
        for (; p && i < p->hint_count; i++) {
            Str what = str_from_cstr(p->hint_actions[i]);
            if (p->hint_project[i]) {
                usize slash = what.len;
                while (slash > 0 && what.ptr[slash - 1] != '/') slash--;
                what = str_concat(arena, S("recent:"), str_sub(what, slash, what.len));
            }
            if (str_eq(what, arg)) break;
        }
        if (!p || p->tabs.len || i == p->hint_count)
            return fail(arena, error, spec, "no row of an empty pane runs that action");
        r = p->hints[i];
    } else if (str_eq(kind, S("title-branch"))) {
        if (!visible(app->win->title_branch))
            return fail(arena, error, spec, "no branch in the title");
        r = app->win->title_branch;
    } else if (str_eq(kind, S("pane"))) {
        u32 n;
        if (!parse_index(arg, &n) || n > count) return fail(arena, error, spec, "no such pane");
        r = panes[n - 1]->content;
    } else if (str_eq(kind, S("scrollbar"))) {
        // The edge of pane N its scroll bar is drawn on, where the pointer shows it.
        u32 n;
        f32 w = pts(app, g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8);
        const ScrollArea *side = NULL;
        for (u32 i = 0; i < app->win->bars.seen_count; i++)
            if (app_dock_at(app, app->win->bars.seen[i].area.x + 1,
                            app->win->bars.seen[i].area.y + 1))
                side = &app->win->bars.seen[i];
        if (str_eq(arg, S("side")) || str_eq(arg, S("side-bottom"))) {
            // The right edge, or the bottom one, of the side panel's list.
            if (!side) return fail(arena, error, spec, "the side panel shows no list");
            RectF a = side->area;
            r = str_eq(arg, S("side")) ? (RectF){a.x + a.w - w - pts(app, 3), a.y, w, a.h}
                                       : (RectF){a.x, a.y + a.h - w - pts(app, 3), a.w, w};
        } else {
            if (!parse_index(arg, &n) || n > count) return fail(arena, error, spec, "no such pane");
            RectF c = panes[n - 1]->content;
            r = (RectF){c.x + c.w - w - pts(app, 3), c.y, w, c.h};
        }
    } else if (str_eq(kind, S("scrollbar-bottom"))) {
        // The bottom edge of pane N, where an editor's sideways scroll bar is drawn.
        u32 n;
        if (!parse_index(arg, &n) || n > count) return fail(arena, error, spec, "no such pane");
        RectF c = panes[n - 1]->content;
        f32 w = pts(app, g_look.scrollbar_width > 0 ? g_look.scrollbar_width : 8);
        r = (RectF){c.x, c.y + c.h - w - pts(app, 3), c.w, w};
    } else if (str_eq(kind, S("divider"))) {
        Pane *all[64];
        u32 n = 0, which;
        splits(app->win->root_pane, all, &n, ARRAY_LEN(all));
        if (!parse_index(arg, &which) || which > n)
            return fail(arena, error, spec, "there is no such divider");
        r = all[which - 1]->divider;
    } else if (str_eq(kind, S("sidebar-edge"))) {
        SideDock *d = app_side_dock(app, SIDE_FILES);
        if (!d || !d->visible || !visible(d->rect))
            return fail(arena, error, spec, "the sidebar is hidden");
        // The edge that drags: where the dock meets the editors (dock_grab in panels.c).
        RectF dr = d->rect;
        switch ((u32)(d - app->win->docks) + 1) {
        case DOCK_LEFT:
            r = (RectF){dr.x + dr.w - 1, dr.y, 2, dr.h};
            break;
        case DOCK_RIGHT:
            r = (RectF){dr.x - 1, dr.y, 2, dr.h};
            break;
        case DOCK_TOP:
            r = (RectF){dr.x, dr.y + dr.h - 1, dr.w, 2};
            break;
        default:
            r = (RectF){dr.x, dr.y - 1, dr.w, 2};
        }
    } else if (str_eq(kind, S("status"))) {
        r = app->win->status_rect;
    } else if (str_eq(kind, S("status-item"))) {
        // Items are found by the action they run, as drawn in the last frame.
        u32 i = 0;
        while (i < app->win->status_count &&
               !(app->win->status_items[i].action &&
                 str_eq(str_from_cstr(app->win->status_items[i].action), arg)))
            i++;
        if (i == app->win->status_count)
            return fail(arena, error, spec, "no item of the status bar runs that action");
        r = app->win->status_items[i].rect;
    } else if (str_eq(kind, S("menu-item"))) {
        // A row of the open context menu, by its label: menu-item "Record Tab".
        r = menus_context_row(app, arg);
        if (r.w <= 0) return fail(arena, error, spec, "the open menu has no such row");
    } else if (str_eq(kind, S("update-button"))) {
        // A button of the card of an update, by its label: update-button "View Release".
        r = update_button_rect(app, arg);
        if (r.w <= 0) return fail(arena, error, spec, "the card of an update has no such button");
    } else if (str_eq(kind, S("record-control"))) {
        // A control of a recording floating at the corner, when there is no status bar:
        // "record-control mark", "pause" or "stop".
        r = record_control_rect(app, arg);
        if (r.w <= 0) return fail(arena, error, spec, "no such control of a recording is shown");
    } else if (str_eq(kind, S("tab-button"))) {
        // A button of the active pane's tab bar, by its action: "tab-button go-back".
        r = (RectF){0};
        for (int i = 0; i < TAB_BAR_BUTTONS; i++)
            if (str_eq(arg, str_from_cstr(k_tab_bar_actions[i])))
                r = app->win->active_pane->bar_button[i];
        if (r.w <= 0) return fail(arena, error, spec, "the tab bar shows no such button");
    } else if (str_eq(kind, S("review"))) {
        // A part of the review's bar: "review branch", "review base".
        if (!review_target(app, arg, &r))
            return fail(arena, error, spec, "no review shows that part");
    } else if (str_eq(kind, S("find-option")) || str_eq(kind, S("search-option"))) {
        // A button of the find bar, or of the project search: "find-option case".
        bool bar = str_eq(kind, S("find-option"));
        int i = str_eq(arg, S("case"))    ? 0
                : str_eq(arg, S("word"))  ? 1
                : str_eq(arg, S("regex")) ? 2
                                          : -1;
        if (i < 0) return fail(arena, error, spec, "the options are case, word and regex");
        r = bar ? app->win->find.option[i] : app->pfind.option[i];
        if (bar ? !app->win->find.open : r.w <= 0)
            return fail(arena, error, spec, "that search is not shown");
    } else if (str_eq(kind, S("excerpt-header")) || str_eq(kind, S("excerpt-open"))) {
        // The header of the nth file drawn in a tab of excerpts, or its Open button, which
        // shows while the pointer is on the header: "excerpt-header 2".
        u32 n = 0;
        for (usize i = 0; i < arg.len && arg.ptr[i] >= '0' && arg.ptr[i] <= '9'; i++)
            n = n * 10 + (u32)(arg.ptr[i] - '0');
        if (!n || !multi_header_target(app, n, str_eq(kind, S("excerpt-open")), &r))
            return fail(arena, error, spec, "the active tab shows no such header");
    } else if (str_eq(kind, S("search-row"))) {
        // A button at the right of the project search: "search-row replace", "search-row
        // filters" show and put away those rows, "search-row replace-all" replaces.
        const ProjectFind *f = &app->pfind;
        r = str_eq(arg, S("replace"))       ? f->toggle[0]
            : str_eq(arg, S("filters"))     ? f->toggle[1]
            : str_eq(arg, S("replace-all")) ? f->replace_all
                                            : (RectF){0};
        if (r.w <= 0) return fail(arena, error, spec, "the project search shows no such button");
    } else if (str_eq(kind, S("dock-icon"))) {
        // An icon at the top of the dock that holds the files: "dock-icon files", "dock-icon git".
        SideDock *d = app_side_dock(app, SIDE_FILES);
        u8 want = str_eq(arg, S("git")) ? SIDE_GIT : str_eq(arg, S("files")) ? SIDE_FILES : 255;
        u32 i = 1;
        while (d && i < d->tab_count && d->tab_panel[i] != want) i++;
        if (!d || !d->visible || i >= d->tab_count)
            return fail(arena, error, spec, "the dock shows no such icon");
        r = d->tabs[i];
    } else if (str_eq(kind, S("minimap"))) {
        // A point of the minimap: "minimap 50%" is halfway down its strip.
        Tab *t = app_text_tab(app);
        u32 percent = 50;
        Str digits = str_ends_with(arg, S("%")) ? str_sub(arg, 0, arg.len - 1) : arg;
        if (!t || t->view.minimap.w <= 0)
            return fail(arena, error, spec, "the active tab has no minimap");
        if (arg.len && (!parse_index(digits, &percent) || percent > 100))
            return fail(arena, error, spec, "give how far down the minimap, as 1% to 100%");
        RectF m = t->view.minimap;
        r = (RectF){m.x + m.w * 0.5f, m.y + (m.h - 1) * (f32)percent / 100.0f, 1, 1};
    } else if (str_eq(kind, S("agent"))) {
        // A control of the agent's panel: "agent stop", "agent send", "agent follow".
        if (!agent_target(app, arg, &r))
            return fail(arena, error, spec, "the agent's panel shows no such control");
    } else if (str_eq(kind, S("conflict"))) {
        // "conflict ours", or "conflict 2:theirs" for the second band on screen.
        static const char *const acts[] = {"ours", "theirs", "both", "base", "agent"};
        u32 nth = 1;
        usize colon = str_find_char(arg, ':');
        if (colon != STR_NPOS) {
            if (!parse_index(str_sub(arg, 0, colon), &nth))
                return fail(arena, error, spec, "write \"conflict N:BUTTON\"");
            arg = str_sub(arg, colon + 1, arg.len);
        }
        u32 act = ARRAY_LEN(acts);
        for (u32 i = 0; i < ARRAY_LEN(acts); i++)
            if (str_eq(arg, str_from_cstr(acts[i]))) act = i;
        if (act == ARRAY_LEN(acts))
            return fail(arena, error, spec, "the buttons are ours, theirs, both, base and agent");
        Pane *p = pane_no ? panes[pane_no - 1] : app->win->active_pane;
        Tab *t = p && p->tabs.len ? p->tabs.items[p->active] : NULL;
        if (!t || t->kind != TAB_TEXT) return fail(arena, error, spec, "the pane shows no text");
        u32 seen = 0, band = UINT32_MAX;
        for (u32 i = 0; i < t->view.button_count; i++) {
            const ViewButton *b = &t->view.buttons[i];
            if (b->act == CONFLICT_ACT_NONE && ++seen == nth) band = b->conflict;
            if (band != UINT32_MAX && b->conflict == band && b->act == act) r = b->rect;
        }
        if (band == UINT32_MAX) return fail(arena, error, spec, "no such conflict on screen");
        if (!visible(r)) return fail(arena, error, spec, "that conflict has no such button");
        if (r.y < t->view.area.y || r.y + r.h > t->view.area.y + t->view.area.h)
            return fail(arena, error, spec, "the band is not on screen; scroll first");
    } else if (str_starts_with(kind, S("browser-"))) {
        if (!agent_browser_target(app, kind, arg, &r))
            return fail(arena, error, spec, "no such part of the Browser tab on screen");
    } else if (str_starts_with(kind, S("statistics-"))) {
        Str part = str_sub(kind, 11, kind.len);
        // "statistics-button refresh" names the button; the others are numbered.
        if (str_eq(part, S("button"))) part = arg, arg = S("");
        if (!stats_target(app, part, arg, &r))
            return fail(arena, error, spec, "no such part of the Statistics tab on screen");
    } else if (str_eq(kind, S("setting")) || str_starts_with(kind, S("setting-")) ||
               str_starts_with(kind, S("settings-"))) {
        if (!settings_view_target(app, kind, arg, &r))
            return fail(arena, error, spec, "no such part of the Settings tab on screen");
    } else if (str_eq(kind, S("cell")) || str_eq(kind, S("cell-prompt"))) {
        if (!notebook_target(app, kind, arg, &r))
            return fail(arena, error, spec, "no such cell of a notebook on screen");
    } else if (str_eq(kind, S("grid-column"))) {
        if (!grid_header_target(app, arg, &r))
            return fail(arena, error, spec, "no such column of a grid on screen");
    } else if (str_eq(kind, S("lens"))) {
        // "lens 3": the code lenses above line 3 of the active text.
        Tab *t = app_text_tab(app);
        u32 n;
        if (!t || !parse_index(arg, &n) || !eview_lens_band_place(&t->view, n - 1, x, y))
            return fail(arena, error, spec, "no code lens above that line");
        centre = false;
    } else if (str_eq(kind, S("swatch"))) {
        u32 n;
        if (!parse_index(arg, &n) || !color_picker_swatch_target(app, n, x, y))
            return fail(arena, error, spec, "no such square of color on screen");
        centre = false;
    } else if (str_starts_with(kind, S("color-"))) {
        if (!color_picker_target(app, kind, arg, x, y))
            return fail(arena, error, spec, "no such part of a color picker on screen");
        centre = false;
    } else if (str_eq(kind, S("hex-byte")) || str_eq(kind, S("hex-char"))) {
        if (!hex_view_target(app, kind, arg, &r))
            return fail(arena, error, spec, "no such byte of a hex tab on screen");
    } else if (str_eq(kind, S("sheet"))) {
        if (!sheet_view_target(app, arg, &r))
            return fail(arena, error, spec, "no such sheet of a spreadsheet on screen");
    } else if (str_eq(kind, S("compare-button"))) {
        if (!compare_button(app, arg, &r))
            return fail(arena, error, spec, "no such button of a comparison on screen");
    } else if (str_eq(kind, S("old-text"))) {
        unsigned row = 0, col = 0;
        char buf[64];
        snprintf(buf, sizeof buf, "%.*s", (int)MIN(arg.len, sizeof buf - 1), arg.ptr);
        if (sscanf(buf, "%u:%u", &row, &col) != 2 || !compare_left_point(app, row, col, x, y))
            return fail(arena, error, spec, "no such place in the old column on screen");
        centre = false;
    } else if (str_eq(kind, S("peek"))) {
        // A button of the change opened in place: "peek stage", "peek revert", "peek close".
        static const char *const names[] = {"stage", "revert", "close"};
        Pane *p = pane_no ? panes[pane_no - 1] : app->win->active_pane;
        Tab *t = p && p->tabs.len ? p->tabs.items[p->active] : NULL;
        if (!t || t->kind != TAB_TEXT) return fail(arena, error, spec, "the pane shows no text");
        u32 which = ARRAY_LEN(names);
        for (u32 i = 0; i < ARRAY_LEN(names); i++)
            if (str_eq(arg, str_from_cstr(names[i]))) which = i;
        if (which == ARRAY_LEN(names))
            return fail(arena, error, spec, "the buttons are stage, revert and close");
        r = t->view.peek_buttons[which];
        if (!visible(r)) return fail(arena, error, spec, "no change is open in place");
    } else if (str_eq(kind, S("text")) || str_eq(kind, S("gutter")) || str_eq(kind, S("run")) ||
               str_eq(kind, S("blame"))) {
        Pane *p = pane_no ? panes[pane_no - 1] : app->win->active_pane;
        Tab *t = p && p->tabs.len ? p->tabs.items[p->active] : NULL;
        if (!text_point(app, t, arg, !str_eq(kind, S("text")), x, y, spec, arena, error))
            return false;
        // The ▶ is at the left of the gutter, before the line number.
        if (str_eq(kind, S("run"))) *x = t->view.area.x + roundf(12 * app->win->scale);
        // The blame column is the gutter's last part, after the line numbers.
        if (str_eq(kind, S("blame"))) {
            if (t->view.blame_w <= 0) return fail(arena, error, spec, "no blame column is shown");
            *x = t->view.area.x + t->view.gutter_w - t->view.blame_w * 0.5f;
        }
        centre = false;
    } else {
        return fail(arena, error, spec, "unknown target");
    }
    if (centre) {
        if (!visible(r)) return fail(arena, error, spec, "not on screen");
        *x = r.x + r.w * 0.5f;
        *y = r.y + r.h * 0.5f;
    }
    if (*x < 0 || *y < 0 || *x > (f32)app->win->fb_w || *y > (f32)app->win->fb_h)
        return fail(arena, error, spec, "outside the window");
    return true;
}
