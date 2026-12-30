// What a screen reader is told about a window (a11y/a11y.h has the tree, platform/
// accessibility.h the system's half). The tree is made while a frame is drawn, by the code
// that draws: widgets.c and field_draw declare their controls, the panels their regions,
// lists and rows. It is made only when a screen reader runs, the settings or a test ask, or
// the person moves between controls with the keyboard.
//
// At the end of the frame it is compared with the last one and published; what changed
// elsewhere (the diagnostic of the line the cursor reached, a count of matches, the item
// selected in a list, a message of the status bar) is announced. Requests of the screen reader
// are carried out as a click or a key would: a press clicks in the middle of the node or runs
// its action.
#include "app/app.h"
#include "a11y/sounds.h"
#include "platform/accessibility.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// Slots of AppWindow.a11y.seen: what each watcher said last.
enum {
    SEEN_LINE,
    SEEN_CURSORS,
    SEEN_FOLD,
    SEEN_COMPLETION,
    SEEN_FIND,
    SEEN_PICKER,
    SEEN_MENU,
};

bool a11y_active(App *app) {
    u8 mode = app->settings.accessibility.screen_reader;
    if (mode == SCREEN_READER_ON) return true;
    if (mode == SCREEN_READER_OFF) return false;
    // A hidden window is a script's or a test's: what runs on the machine says nothing there.
    return !app->opt.hidden && platform_screen_reader();
}

// Whether the line the cursor reaches is said with sounds.
static bool sounds_on(App *app) {
    u8 mode = app->settings.accessibility.sounds;
    return mode == SOUNDS_ON || (mode == SOUNDS_AUTO && a11y_active(app));
}

A11yTree *a11y_tree(App *app) {
    AppWindow *w = app->win;
    return w && w->a11y.building ? w->a11y.tree : NULL;
}

A11yRect a11y_rect(const App *app, RectF box) {
    f32 s = app->win->scale > 0 ? app->win->scale : 1;
    return (A11yRect){box.x / s, box.y / s, box.w / s, box.h / s};
}

A11yNode *a11y_node(App *app, Str key, A11yRole role, Str label, RectF box) {
    A11yTree *t = a11y_tree(app);
    if (!t) return NULL;
    return a11y_add(t, a11y_id(a11y_scope(t), key.len ? key : label), role, label,
                    a11y_rect(app, box));
}

A11yNode *a11y_group(App *app, Str key, A11yRole role, Str label, RectF box) {
    A11yTree *t = a11y_tree(app);
    if (!t) return NULL;
    A11yNode *n = a11y_node(app, key, role, label, box);
    a11y_push(t, n->id);
    return n;
}

void a11y_group_end(App *app) {
    A11yTree *t = a11y_tree(app);
    if (t) a11y_pop(t);
}

void a11y_label_last(App *app, Str label) {
    A11yTree *t = a11y_tree(app);
    if (t && t->nodes.len) array_last(&t->nodes).label = a11y_str(t, label);
}

// An action's name as words: "toggle-file-tree" is "toggle file tree".
static Str action_words(Arena *arena, const char *action) {
    Str s = str_dup(arena, str_from_cstr(action));
    char *p = (char *)s.ptr;
    for (usize i = 0; i < s.len; i++)
        if (p[i] == '-') p[i] = ' ';
    return s;
}

// A button already declared at this place, among the last few nodes.
static A11yNode *button_at(A11yTree *t, A11yRect r) {
    for (usize i = t->nodes.len, seen = 0; i-- > 0 && seen < 24; seen++) {
        A11yNode *n = &t->nodes.items[i];
        if (n->rect.x == r.x && n->rect.y == r.y && n->rect.w == r.w && n->rect.h == r.h &&
            (n->role == A11Y_BUTTON || n->role == A11Y_CHECKBOX || n->role == A11Y_TAB))
            return n;
    }
    return NULL;
}

void a11y_action_button(App *app, RectF box, const char *action) {
    A11yTree *t = a11y_tree(app);
    if (!t || !action || box.w <= 0 || box.h <= 0) return;
    A11yNode *n = button_at(t, a11y_rect(app, box));
    char keys[64];
    menus_keys(app, action, keys, sizeof keys);
    if (!n) {
        ArenaMark scratch = scratch_begin(t->arena);
        n = a11y_node(app, str_from_cstr(action), A11Y_BUTTON, action_words(scratch.arena, action),
                      box);
        scratch_end(scratch);
    }
    n->actions |= A11Y_PRESS;
    if (!n->action.len) n->action = a11y_str(t, str_from_cstr(action));
    if (!n->shortcut.len && keys[0]) n->shortcut = a11y_str(t, str_from_cstr(keys));
}

A11yNode *a11y_editor(App *app, Str key, A11yRole role, Str label, Editor *ed,
                      const EditorView *view, RectF box, bool focused) {
    A11yTree *t = a11y_tree(app);
    if (!t || !ed) return NULL;
    A11yNode *n = a11y_node(app, key, role, label, box);
    n->actions = A11Y_FOCUS | A11Y_SET_SELECTION | A11Y_SHOW_MENU;
    if (role == A11Y_TEXT_FIELD) n->actions |= A11Y_SET_VALUE;
    if (focused) n->state |= A11Y_FOCUSED;
    Buffer *buf = editor_buffer(ed);
    A11yText *x = a11y_set_text(t, n, buf_text(buf));
    SelRange primary = editor_primary(ed);
    x->head = sel_head(primary);
    x->anchor = primary.reversed ? primary.end : primary.start;
    x->cursors = editor_sel_count(ed);
    // The last edit, when there was one since the count the tree before saw: what a screen
    // reader says was typed or deleted.
    usize edits = buf_text_edit_count(buf);
    x->edits = edits;
    if (edits) {
        usize count;
        const TextEdit *e = buf_text_edits(buf, edits - 1, &count);
        if (count) {
            x->edit_at = e->start;
            x->edit_removed = e->old_len;
            x->edit_inserted = e->new_len;
        }
    }
    f32 s = app->win->scale > 0 ? app->win->scale : 1;
    if (view) {
        x->line_h = view->line_h / s;
        x->cell_w = view->cell_w / s;
        x->tab_width = view->tab_width ? view->tab_width : 4;
        eview_line_spots(view, t, x, s);
    } else {
        // A field: one line, as tall as its box.
        x->line_h = box.h / s;
        x->cell_w = digit_width(app->win->ui_fonts) / s;
        x->spots = arena_push(t->arena, sizeof *x->spots, _Alignof(A11yLineSpot));
        x->spots[0] = (A11yLineSpot){0, box.y / s, (box.x + px(app, 6)) / s};
        x->spot_count = 1;
    }
    if (app->win->a11y.text_count < ARRAY_LEN(app->win->a11y.texts))
        app->win->a11y.texts[app->win->a11y.text_count++] = (A11yEditorRef){n->id, ed};
    return n;
}

// --- frames -------------------------------------------------------------------------------

void a11y_window_free(AppWindow *w) {
    if (w->window) window_a11y_publish(w->window, NULL, NULL, 0);
    a11y_tree_free(w->a11y.tree);
    a11y_tree_free(w->a11y.last);
    w->a11y.tree = w->a11y.last = NULL;
}

void a11y_frame_begin(App *app) {
    AppWindow *w = app->win;
    bool want = a11y_active(app) || w->a11y.keyboard;
    // The switch of Tab follows the settings when they change, and keeps a toggle otherwise.
    bool setting = app->settings.accessibility.tab_moves_focus;
    if (setting != w->a11y.tab_focus_from_settings) {
        w->a11y.tab_focus = setting;
        w->a11y.tab_focus_from_settings = setting;
    }
    w->a11y.on = want;
    if (!want) {
        if (w->a11y.last) a11y_window_free(w);
        return;
    }
    if (!w->a11y.tree) w->a11y.tree = a11y_tree_new();
    a11y_tree_clear(w->a11y.tree);
    w->a11y.building = true;
    w->a11y.text_count = 0;
    Str project, branch;
    app_title(app, &project, &branch);
    a11y_group(app, S("window"), A11Y_WINDOW, project.len ? project : S("Wye"),
               (RectF){0, 0, (f32)w->fb_w, (f32)w->fb_h});
}

// The region of the window a node is in: the child of the window's node above it.
static u64 region_of(const A11yTree *t, u64 id) {
    const A11yNode *n = a11y_find(t, id);
    for (u32 guard = 0; n && guard < 64; guard++) {
        const A11yNode *parent = a11y_find(t, n->parent);
        if (!parent || parent->role == A11Y_WINDOW) return n->id;
        n = parent;
    }
    return 0;
}

static bool is_item(u8 role) {
    return role == A11Y_LIST_ITEM || role == A11Y_TREE_ITEM || role == A11Y_ROW ||
           role == A11Y_CELL || role == A11Y_MENU_ITEM || role == A11Y_TAB;
}

// What Tab stops at in a region, in the order of the tree: its controls and fields, and of
// each list, tree or row of tabs its selected item (or its first, when none is).
static bool reachable(const A11yNode *n) {
    return a11y_actionable(n) || n->text >= 0;
}

static u32 controls_of(const A11yTree *t, u64 region, u64 *out, u32 cap) {
    Map stop = {0}; // parent -> the item Tab stops at among its children
    for (int pass = 0; pass < 2; pass++) {
        for (usize i = 0; i < t->nodes.len; i++) {
            const A11yNode *node = &t->nodes.items[i];
            if (!is_item(node->role) || !reachable(node)) continue;
            if (map_get(&stop, node->parent, NULL)) continue;
            if (pass == 0 && !(node->state & A11Y_SELECTED)) continue;
            if (!a11y_is_below(t, node->id, region)) continue;
            map_put(&stop, node->parent, node->id);
        }
    }
    u32 n = 0;
    for (usize i = 0; i < t->nodes.len && n < cap; i++) {
        const A11yNode *node = &t->nodes.items[i];
        if (!reachable(node) || !a11y_is_below(t, node->id, region)) continue;
        u64 item;
        if (is_item(node->role) && (!map_get(&stop, node->parent, &item) || item != node->id))
            continue;
        out[n++] = node->id;
    }
    map_free(&stop);
    return n;
}

static const A11yNode *first_focused(const A11yTree *t) {
    for (usize i = t->nodes.len; i-- > 0;)
        if (t->nodes.items[i].state & A11Y_FOCUSED) return &t->nodes.items[i];
    return NULL;
}

// The region the keyboard is in: an open menu, picker or dialog first, then the control's,
// then that of the node marked focused.
static u64 current_region(const A11yTree *t, u64 control) {
    for (usize i = t->nodes.len; i-- > 0;) {
        const A11yNode *n = &t->nodes.items[i];
        if ((n->state & A11Y_MODAL) && region_of(t, n->id) == n->id) return n->id;
    }
    if (control && a11y_find(t, control)) return region_of(t, control);
    const A11yNode *f = first_focused(t);
    return f ? region_of(t, f->id) : 0;
}

static void say_node(App *app, const A11yNode *n);
static void a11y_watch(App *app);
static void watch_editor(App *app);

// Moves the keyboard to the next (dir 1) or previous (-1) control of its region.
static void move_control(App *app, A11yTree *t, i32 dir) {
    AppWindow *w = app->win;
    u64 region = current_region(t, w->a11y.control);
    if (!region) return;
    u64 ids[256];
    u32 n = controls_of(t, region, ids, ARRAY_LEN(ids));
    if (!n) return;
    u64 from = w->a11y.control;
    if (!from || !a11y_find(t, from)) {
        const A11yNode *f = first_focused(t);
        from = f ? f->id : 0;
    }
    u32 at = n;
    for (u32 i = 0; i < n; i++)
        if (ids[i] == from || (from && a11y_is_below(t, from, ids[i]))) at = i;
    u32 next = at == n ? (dir > 0 ? 0 : n - 1) : (u32)((at + n + (u32)dir) % n);
    w->a11y.control = ids[next];
    say_node(app, a11y_find(t, ids[next]));
    app->dirty = true;
}

void a11y_frame_end(App *app) {
    AppWindow *w = app->win;
    // The line the cursor reached is said in words to a screen reader and with sounds to who
    // asked for them, which needs no tree.
    if (a11y_active(app) || sounds_on(app)) watch_editor(app);
    if (!w->a11y.building) return;
    A11yTree *t = w->a11y.tree;
    a11y_pop(t);
    w->a11y.building = false;
    if (w->a11y.pending_into) {
        u64 ids[1];
        if (controls_of(t, w->a11y.pending_into, ids, 1)) {
            w->a11y.control = ids[0];
            say_node(app, a11y_find(t, ids[0]));
        }
        w->a11y.pending_into = 0;
    }
    if (w->a11y.pending) {
        move_control(app, t, w->a11y.pending);
        w->a11y.pending = 0;
    }
    if (w->a11y.control && !a11y_find(t, w->a11y.control)) w->a11y.control = 0;
    const A11yNode *f = first_focused(t);
    t->focus = w->a11y.control ? w->a11y.control : f ? f->id : 0;
    if (a11y_active(app)) {
        A11yEvents ev = {0};
        static const A11yTree k_empty = {0};
        a11y_diff(w->a11y.last ? w->a11y.last : &k_empty, t, &ev);
        window_a11y_publish(w->window, t, ev.items, (u32)ev.len);
        array_free(&ev);
    }
    // The new tree is the last one; the old one is cleared at the next frame.
    w->a11y.tree = w->a11y.last;
    w->a11y.last = t;
    if (a11y_active(app)) a11y_watch(app);
}

void a11y_draw_focus(App *app) {
    AppWindow *w = app->win;
    A11yTree *t = a11y_tree(app);
    if (!t || !w->a11y.control) return;
    const A11yNode *n = a11y_find(t, w->a11y.control);
    if (!n) return;
    f32 s = w->scale, g = px(app, 2);
    RectF box = {n->rect.x * s - g, n->rect.y * s - g, n->rect.w * s + 2 * g,
                 n->rect.h * s + 2 * g};
    gfx_rect_styled(w->renderer, box, color_alpha(g_theme.accent, 0), px(app, UI_RADIUS),
                    MAX(2, px(app, 2)), g_theme.accent);
}

// --- saying things ------------------------------------------------------------------------

void app_announce(App *app, AnnounceCategory category, Str text) {
    if (!text.len || !a11y_active(app)) return;
    if (category < ANNOUNCE_COUNT && !app->settings.accessibility.announce[category]) return;
    AppWindow *w = app->win;
    u32 cap = ARRAY_LEN(w->a11y.said);
    if (w->a11y.said_count == cap) {
        memmove(w->a11y.said[0], w->a11y.said[1], (cap - 1) * sizeof w->a11y.said[0]);
        w->a11y.said_count--;
    }
    snprintf(w->a11y.said[w->a11y.said_count++], sizeof w->a11y.said[0], "%.*s",
             (int)MIN(text.len, sizeof w->a11y.said[0] - 1), text.ptr);
    window_a11y_announce(w->window, text);
}

void app_announcef(App *app, AnnounceCategory category, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    app_announce(app, category, str_from_cstr(buf));
}

// Says it unless the same was said last in this slot.
static void say_once(App *app, u32 slot, AnnounceCategory category, Str text) {
    char *seen = app->win->a11y.seen[slot];
    usize cap = sizeof app->win->a11y.seen[0];
    if (text.len < cap && strlen(seen) == text.len && !memcmp(seen, text.ptr, text.len)) return;
    snprintf(seen, cap, "%.*s", (int)MIN(text.len, cap - 1), text.ptr);
    app_announce(app, category, text);
}

// What a node is, as a screen reader says it on reaching it: "Commit, button, ⌘↩".
static Str node_words(const A11yNode *n, Arena *arena) {
    Str s = str_fmt(arena, "%.*s, %s", STR_ARG(n->label), k_a11y_roles[n->role]);
    if (n->state & A11Y_CHECKED) s = str_concat(arena, s, S(", checked"));
    if (n->state & A11Y_SELECTED) s = str_concat(arena, s, S(", selected"));
    if (n->state & A11Y_DISABLED) s = str_concat(arena, s, S(", dimmed"));
    if (n->state & A11Y_EXPANDED) s = str_concat(arena, s, S(", expanded"));
    if (n->state & A11Y_COLLAPSED) s = str_concat(arena, s, S(", collapsed"));
    if (n->value.len) s = str_fmt(arena, "%.*s, %.*s", STR_ARG(s), STR_ARG(n->value));
    if (n->count && n->index)
        s = str_fmt(arena, "%.*s, %u of %u", STR_ARG(s), n->index, n->count);
    else if (n->count)
        s = str_fmt(arena, "%.*s, %u rows", STR_ARG(s), n->count);
    if (n->shortcut.len) s = str_fmt(arena, "%.*s, %.*s", STR_ARG(s), STR_ARG(n->shortcut));
    return s;
}

// A control reached with the keyboard, said: with a screen reader its focus moving says it
// too, but a person without one who moves with the keys hears nothing otherwise.
static void say_node(App *app, const A11yNode *n) {
    if (!n) return;
    ArenaMark scratch = scratch_begin(NULL);
    say_once(app, SEEN_MENU, ANNOUNCE_COUNT, node_words(n, scratch.arena));
    scratch_end(scratch);
}

// --- the watchers: what changed elsewhere, said once -----------------------------------------

// Lines hidden by a fold that starts at this row; 0 when none does.
static u32 folded_lines(Editor *ed, u32 row) {
    DisplayMap *dm = editor_display(ed);
    FoldRows f;
    if (!dmap_is_fold_start(dm, row) || !dmap_fold_range(dm, row, &f) || f.first != row) return 0;
    return f.last - f.first;
}

static const char *severity_word(LspSeverity s) {
    switch (s) {
    case LSP_WARNING:
        return "warning";
    case LSP_INFO:
        return "info";
    case LSP_HINT:
        return "hint";
    default:
        return "error";
    }
}

_Static_assert(LINE_SOUND_ERROR == (int)A11Y_SOUND_ERROR &&
                   LINE_SOUND_WARNING == (int)A11Y_SOUND_WARNING &&
                   LINE_SOUND_BREAKPOINT == (int)A11Y_SOUND_BREAKPOINT &&
                   LINE_SOUND_FOLD == (int)A11Y_SOUND_FOLD &&
                   LINE_SOUND_COUNT == (int)A11Y_SOUND_COUNT,
               "the settings name the sounds in the order a11y/sounds.h has them");
_Static_assert(WINDOW_SOUND_RATE == A11Y_SOUND_RATE, "sounds are made at the rate they are played");

// The sounds of a line, one after the other.
static void play_line(App *app, A11yLine line) {
    AppWindow *w = app->win;
    const AccessibilitySettings *ax = &app->settings.accessibility;
    A11ySound sounds[A11Y_SOUND_COUNT];
    u32 n = a11y_line_sounds(line, ax->sound, sounds);
    i16 *samples = n ? malloc(A11Y_SOUND_MAX * sizeof *samples) : NULL;
    for (u32 i = 0; i < n; i++) {
        u32 cap = ARRAY_LEN(w->a11y.sounds);
        if (w->a11y.sound_count == cap) {
            memmove(w->a11y.sounds, w->a11y.sounds + 1, cap - 1);
            w->a11y.sound_count--;
        }
        w->a11y.sounds[w->a11y.sound_count++] = (u8)sounds[i];
        usize count = a11y_sound_render(sounds[i], ax->sound_volume, samples, A11Y_SOUND_MAX);
        window_sound_play(w->window, samples, count);
    }
    free(samples);
}

Str a11y_sounds_text(App *app, Arena *arena) {
    Str out = S("");
    for (u32 i = 0; i < app->win->a11y.sound_count; i++)
        out = str_fmt(arena, "%.*s%s%s", STR_ARG(out), i ? " " : "",
                      k_line_sound_names[app->win->a11y.sounds[i]]);
    return out;
}

static void watch_editor(App *app) {
    Tab *tab = app_active_tab(app);
    if (!tab || tab->kind != TAB_TEXT || !tab->ed || app->win->focus != FOCUS_EDITOR) return;
    Editor *ed = tab->ed;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    const Rope *rope = buf_text(editor_buffer(ed));
    u32 head = sel_head(editor_primary(ed));
    u32 line = rope_offset_to_point(rope, head).row;
    // The number of cursors, when there is more than one.
    u32 cursors = editor_sel_count(ed);
    say_once(app, SEEN_CURSORS, ANNOUNCE_COUNT,
             cursors > 1 ? str_fmt(a, "%u cursors", cursors) : S(""));
    if (cursors <= 1) app->win->a11y.seen[SEEN_CURSORS][0] = 0;
    // The line's diagnostic, once per line reached.
    Str where = str_fmt(a, "%p:%u", (void *)tab->od, line);
    if (!str_eq(where, str_from_cstr(app->win->a11y.seen[SEEN_LINE]))) {
        snprintf(app->win->a11y.seen[SEEN_LINE], sizeof app->win->a11y.seen[0], "%.*s",
                 STR_ARG(where));
        LspDiagnostic *d;
        u32 n = tab->od->lsp ? lsp_diagnostics(tab->od->lsp, a, &d) : 0;
        u32 start = rope_line_start(rope, line), end = rope_line_end(rope, line);
        A11yLine has = {0};
        bool said = false;
        for (u32 i = 0; i < n; i++) {
            if (d[i].end < start || d[i].start > end) continue;
            has.error |= d[i].severity == LSP_ERROR;
            has.warning |= d[i].severity == LSP_WARNING;
            if (said) continue;
            app_announcef(app, ANNOUNCE_DIAGNOSTICS, "%s: %.*s", severity_word(d[i].severity),
                          STR_ARG(d[i].message));
            said = true;
        }
        // A line that starts a fold is said to be folded.
        u32 hidden = folded_lines(ed, line);
        if (hidden) app_announcef(app, ANNOUNCE_COUNT, "folded, %u lines", hidden);
        has.folded = hidden > 0;
        has.breakpoint = (debug_row_marks(tab->od, line) & DEBUG_MARK_BREAK) != 0;
        if (sounds_on(app)) play_line(app, has);
    }
    scratch_end(scratch);
}

static void watch_lists(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    // The completion selected.
    Completion *c = &app->assist.menu;
    if (c->open && c->shown.len && c->selected < c->shown.len) {
        const LspCompletionItem *it = &c->items[c->shown.items[c->selected]];
        say_once(app, SEEN_COMPLETION, ANNOUNCE_COMPLETION,
                 str_fmt(a, "%.*s%s%.*s, %u of %zu", STR_ARG(it->label), it->detail.len ? ", " : "",
                         STR_ARG(it->detail), c->selected + 1, c->shown.len));
    } else {
        app->win->a11y.seen[SEEN_COMPLETION][0] = 0;
    }
    // The item selected in a picker: its label, its key or detail, its place.
    Picker *p = &app->win->picker;
    if (p->open && p->items.len && p->selected < p->items.len) {
        const PickItem *it = &p->items.items[p->selected];
        say_once(app, SEEN_PICKER, ANNOUNCE_COUNT,
                 str_fmt(a, "%s%s%s, %u of %zu", it->label, it->detail[0] ? ", " : "", it->detail,
                         p->selected + 1, p->items.len));
    } else {
        app->win->a11y.seen[SEEN_PICKER][0] = 0;
    }
    // The row of a context menu.
    ContextMenu *m = &app->win->ctx;
    if (m->open && m->selected >= 0 && (usize)m->selected < m->rows.len) {
        const MenuRow *row = &m->rows.items[m->selected];
        say_once(app, SEEN_MENU, ANNOUNCE_COUNT,
                 str_fmt(a, "%s%s%s%s", row->label, row->keys[0] ? ", " : "", row->keys,
                         row->enabled ? "" : ", dimmed"));
    }
    // Find: "3 of 17".
    Tab *tab = app_text_tab(app);
    const FindBar *find = &app->win->find;
    if (find->open && (find->agent || (tab && tab->ed)) && buf_len(find->query_buf)) {
        u32 count = find->agent ? agent_find_count(app) : editor_find_count(tab->ed);
        i32 cur = find->agent ? agent_find_current(app) : editor_find_current(tab->ed);
        say_once(app, SEEN_FIND, ANNOUNCE_FIND,
                 count ? str_fmt(a, "%d of %u", cur < 0 ? 0 : cur + 1, count) : S("no results"));
    } else {
        app->win->a11y.seen[SEEN_FIND][0] = 0;
    }
    scratch_end(scratch);
}

// A message of the status bar, said once when it is set, even with the words of the last.
static void watch_status(App *app) {
    AppWindow *w = app->win;
    if (!w->status[0] || w->status_serial == w->a11y.status_seen) return;
    w->a11y.status_seen = w->status_serial;
    app_announce(app, (AnnounceCategory)w->status_category, str_from_cstr(w->status));
}

static void a11y_watch(App *app) {
    watch_lists(app);
    watch_status(app);
}

// --- doing what is asked ------------------------------------------------------------------

// The editor a text node was declared for, if it is still one this window shows.
static Editor *editor_of(App *app, u64 id) {
    AppWindow *w = app->win;
    for (u32 i = 0; i < w->a11y.text_count; i++)
        if (w->a11y.texts[i].id == id) return app_editor_alive(app, w->a11y.texts[i].ed);
    return NULL;
}

static void click_node(App *app, const A11yNode *n, u32 button) {
    f32 s = app->win->scale;
    app_click_at(app, (n->rect.x + n->rect.w * 0.5f) * s, (n->rect.y + n->rect.h * 0.5f) * s,
                 button);
}

// The keyboard goes to a node: its action, the pane of its editor, the end of its field, or
// the ring of the controls.
static void focus_node(App *app, const A11yNode *n) {
    AppWindow *w = app->win;
    if (n->action.len) {
        ArenaMark scratch = scratch_begin(NULL);
        app_run_action(app, str_cstr(scratch.arena, n->action));
        scratch_end(scratch);
        w->a11y.control = 0;
        return;
    }
    Editor *ed = n->text >= 0 ? editor_of(app, n->id) : NULL;
    if (ed && app_focus_editor(app, ed)) {
        w->a11y.control = 0;
        return;
    }
    if (n->text >= 0) {
        // A field: clicked at its end, where the cursor then is.
        f32 s = w->scale;
        app_click_at(app, (n->rect.x + n->rect.w) * s - px(app, 3),
                     (n->rect.y + n->rect.h * 0.5f) * s, 1);
        w->a11y.control = 0;
        return;
    }
    w->a11y.control = n->id;
    app->dirty = true;
}

static void press_node(App *app, const A11yNode *n) {
    if (n->action.len || n->text >= 0) {
        focus_node(app, n);
        return;
    }
    u64 id = n->id;
    click_node(app, n, 1);
    // The control stays the keyboard's if it is still there after the click.
    app->win->a11y.control = id;
}

void a11y_request(App *app, const Event *ev) {
    AppWindow *w = app->win;
    A11yTree *t = w->a11y.last;
    if (!t) return;
    A11yRequest req = {
        .kind = ev->a11y_request,
        .id = ev->a11y_id,
        .start = ev->a11y_start,
        .len = ev->a11y_len,
        .value = str_from_cstr(ev->text),
    };
    A11yResolved r;
    const char *why = NULL;
    if (!a11y_request_resolve(t, platform_a11y_units(), &req, &r, &why)) return;
    // Copied: the click below may draw nothing, but the node is the last tree's.
    A11yNode n = *r.node;
    ArenaMark scratch = scratch_begin(NULL);
    n.action = str_dup(scratch.arena, n.action);
    switch (r.kind) {
    case A11Y_REQ_PRESS:
        press_node(app, &n);
        break;
    case A11Y_REQ_FOCUS:
        focus_node(app, &n);
        break;
    case A11Y_REQ_SHOW_MENU:
        click_node(app, &n, 3);
        break;
    case A11Y_REQ_SET_SELECTION: {
        Editor *ed = editor_of(app, n.id);
        if (!ed) break;
        u32 len = buf_len(editor_buffer(ed));
        SelRange sel = {MIN(r.start, len), MIN(r.end, len), false};
        editor_set_selections(ed, &sel, 1, 0);
        app->dirty = true;
        break;
    }
    case A11Y_REQ_SET_VALUE: {
        Editor *ed = editor_of(app, n.id);
        if (!ed) break;
        editor_select_all(ed);
        editor_insert(ed, r.value);
        app->dirty = true;
        break;
    }
    default:
        break; // scrolled into view: what is in the tree is on screen already
    }
    scratch_end(scratch);
}

bool a11y_key(App *app, u32 mods, u32 key) {
    AppWindow *w = app->win;
    if (key == KEY_TAB && (mods & ~MOD_SHIFT) == 0 && w->a11y.tab_focus && !app->assist.menu.open) {
        act_a11y(app, mods & MOD_SHIFT ? A11Y_ACT_PREVIOUS_CONTROL : A11Y_ACT_NEXT_CONTROL, 0);
        return true;
    }
    if (!w->a11y.control) return false;
    A11yTree *t = w->a11y.last;
    const A11yNode *n = t ? a11y_find(t, w->a11y.control) : NULL;
    if (!n) {
        w->a11y.control = 0;
        return false;
    }
    if (mods == 0 && (key == KEY_ENTER || key == ' ')) {
        A11yNode copy = *n;
        press_node(app, &copy);
        return true;
    }
    if (mods == 0 && key == KEY_ESCAPE) {
        w->a11y.control = 0;
        app->dirty = true;
        return true;
    }
    // A key that types or moves goes where the keyboard was before a control took it; a
    // chord is a command, which may be the one that moves between controls.
    if (mods & ~(u32)MOD_SHIFT) return false;
    w->a11y.control = 0;
    app->dirty = true;
    return false;
}

// --- regions ------------------------------------------------------------------------------

// The regions of the window, in the order F6 visits them.
typedef enum Region {
    REGION_EDITORS,
    REGION_DOCK_0, // the side docks, in the order of AppWindow.docks
    REGION_TERMINAL = REGION_DOCK_0 + SIDE_DOCKS,
    REGION_STATUS,
    REGION_COUNT
} Region;

static Focus panel_focus(SidePanel side) {
    static const Focus k_focus[SIDE_COUNT] = {
        [SIDE_FILES] = FOCUS_TREE,      [SIDE_GIT] = FOCUS_GIT,
        [SIDE_DEBUG] = FOCUS_DEBUG,     [SIDE_COLLAB] = FOCUS_COLLAB,
        [SIDE_AGENT] = FOCUS_AGENT,     [SIDE_EXTENSIONS] = FOCUS_EXTENSIONS,
        [SIDE_OUTLINE] = FOCUS_OUTLINE, [SIDE_DATABASE] = FOCUS_DATABASE,
    };
    return side < SIDE_COUNT ? k_focus[side] : FOCUS_EDITOR;
}

static const char *const k_side_titles[SIDE_COUNT] = {
    [SIDE_FILES] = "Project files",  [SIDE_GIT] = "Git",           [SIDE_DEBUG] = "Debugger",
    [SIDE_COLLAB] = "Collaboration", [SIDE_AGENT] = "Agent",       [SIDE_EXTENSIONS] = "Extensions",
    [SIDE_OUTLINE] = "Outline",      [SIDE_DATABASE] = "Database",
};

const char *app_panel_name(SidePanel side) {
    return side < SIDE_COUNT ? k_side_titles[side] : "Panel";
}

static bool region_shown(App *app, Region r) {
    AppWindow *w = app->win;
    if (r == REGION_EDITORS) return true;
    if (r == REGION_TERMINAL) return w->dock_visible;
    if (r == REGION_STATUS) return w->status_rect.h > 0;
    return w->docks[r - REGION_DOCK_0].visible && w->docks[r - REGION_DOCK_0].rect.w > 0;
}

static Region region_now(App *app) {
    AppWindow *w = app->win;
    A11yTree *t = w->a11y.last;
    if (w->a11y.control && t && a11y_find(t, w->a11y.control)) {
        const A11yNode *r = a11y_find(t, region_of(t, w->a11y.control));
        if (r && str_eq(r->label, S("Status bar"))) return REGION_STATUS;
    }
    for (u32 i = 0; i < SIDE_DOCKS; i++)
        if (w->docks[i].visible && panel_focus(w->docks[i].side) == w->focus &&
            w->focus != FOCUS_EDITOR)
            return (Region)(REGION_DOCK_0 + i);
    if (w->focus == FOCUS_COMMIT) {
        for (u32 i = 0; i < SIDE_DOCKS; i++)
            if (w->docks[i].visible && w->docks[i].side == SIDE_GIT)
                return (Region)(REGION_DOCK_0 + i);
    }
    if (w->dock_visible && w->active_pane == w->dock) return REGION_TERMINAL;
    return REGION_EDITORS;
}

static void enter_region(App *app, Region r) {
    AppWindow *w = app->win;
    w->a11y.control = 0;
    ArenaMark scratch = scratch_begin(NULL);
    if (r == REGION_EDITORS) {
        Pane *p = w->last_pane && w->last_pane != w->dock ? w->last_pane : w->active_pane;
        if (p == w->dock) p = w->root_pane;
        while (p && p->split) p = p->a;
        if (p) app_activate(app, p, p->active);
        w->focus = FOCUS_EDITOR;
        Tab *t = app_active_tab(app);
        app_announcef(app, ANNOUNCE_COUNT, "Editors%s%.*s", t ? ", " : "",
                      STR_ARG(t ? app_display_path(app, t->od, scratch.arena) : S("")));
    } else if (r == REGION_TERMINAL) {
        Pane *d = w->dock;
        if (d->tabs.len) app_activate(app, d, d->active);
        w->focus = FOCUS_EDITOR;
        app_announce(app, ANNOUNCE_COUNT, S("Terminal"));
    } else if (r == REGION_STATUS) {
        w->a11y.keyboard = true;
        w->a11y.pending_into = a11y_id(a11y_id(0, S("window")), S("Status bar"));
        app_announce(app, ANNOUNCE_COUNT, S("Status bar"));
    } else {
        SideDock *d = &w->docks[r - REGION_DOCK_0];
        if (d->side == SIDE_AGENT)
            agent_focus_field(app);
        else
            w->focus = panel_focus(d->side);
        app_announce(app, ANNOUNCE_COUNT, str_from_cstr(app_panel_name(d->side)));
    }
    scratch_end(scratch);
    app->dirty = true;
}

static void move_region(App *app, i32 dir) {
    Region now = region_now(app);
    for (u32 step = 1; step <= REGION_COUNT; step++) {
        Region r = (Region)(((i32)now + (i32)step * dir + REGION_COUNT * 2) % REGION_COUNT);
        if (region_shown(app, r)) {
            enter_region(app, r);
            return;
        }
    }
}

// --- reading what is not text -------------------------------------------------------------

static bool refuse_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start), UNUSED(end), UNUSED(text);
    app_set_status(user, "this text is read-only");
    return false;
}

// A read-only tab of text to move through with the ordinary keys.
static void open_text(App *app, const char *title, Str text) {
    OpenDoc *od = app_add_revision(app, text, title, "text.txt");
    buf_set_edit_filter(od->doc->buf, refuse_edit, app);
    app_show_doc(app, od);
    app->win->focus = FOCUS_EDITOR;
}

// The change of the git gutter that holds a line: what was there, then what is.
static Str hunk_text(Tab *t, u32 line, Arena *arena) {
    GitPeek p;
    if (!git_peek(t->od, line, &p) || p.waiting) return S("");
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 start = rope_line_start(rope, p.hunk.row);
    u32 end = p.hunk.count ? rope_line_end(rope, p.hunk.row + p.hunk.count - 1) : start;
    Str now = S("");
    if (end > start) {
        char *buf = arena_push(arena, end - start, 1);
        rope_read(rope, start, end, buf);
        now = (Str){buf, end - start};
    }
    return str_fmt(arena, "Lines %u to %u, %u before.\n\nBefore:\n%.*s\nNow:\n%.*s\n",
                   p.hunk.row + 1, p.hunk.row + MAX(p.hunk.count, 1), p.hunk.old_count,
                   STR_ARG(p.old), STR_ARG(now));
}

// What the focus holds, as text, and a title for it; empty when there is nothing to read.
static Str focus_as_text(App *app, Arena *arena, const char **title) {
    AppWindow *w = app->win;
    // A popup over the text is what the person was reading.
    if (app->assist.hover.open && app->assist.hover.text) {
        *title = "Hover";
        return str_dup(arena, str_from_cstr(app->assist.hover.text));
    }
    Completion *c = &app->assist.menu;
    if (c->open && c->shown.len && c->selected < c->shown.len) {
        const LspCompletionItem *it = &c->items[c->shown.items[c->selected]];
        *title = "Completion";
        return str_fmt(arena, "%.*s\n%.*s\n\n%.*s\n", STR_ARG(it->label), STR_ARG(it->detail),
                       STR_ARG(it->documentation));
    }
    // The control the keyboard is on.
    if (w->a11y.control && w->a11y.last) {
        const A11yNode *n = a11y_find(w->a11y.last, w->a11y.control);
        if (n) {
            *title = "Control";
            return str_fmt(arena, "%.*s\n%.*s\n", STR_ARG(node_words(n, arena)),
                           STR_ARG(n->description));
        }
    }
    if (w->focus == FOCUS_AGENT) {
        Str answer = agent_last_answer(app, arena);
        if (answer.len) {
            *title = "Agent's answer";
            return answer;
        }
    }
    Tab *tab = app_active_tab(app);
    if (tab && tab->kind == TAB_TERMINAL && w->focus == FOCUS_EDITOR) {
        *title = "Terminal output";
        return terminal_screen_text(tab, arena);
    }
    if (tab && tab->kind == TAB_GRID && w->focus == FOCUS_EDITOR) {
        Str grid = grid_state_text(app, tab, arena);
        if (grid.len) {
            *title = "Table";
            return grid;
        }
    }
    // The diagnostics of the cursor's line, then a hunk of a change under it.
    Tab *text = app_text_tab(app);
    if (text && text->ed && w->focus == FOCUS_EDITOR) {
        const Rope *rope = buf_text(editor_buffer(text->ed));
        u32 line = rope_offset_to_point(rope, sel_head(editor_primary(text->ed))).row;
        LspDiagnostic *d;
        u32 n = text->od->lsp ? lsp_diagnostics(text->od->lsp, arena, &d) : 0;
        u32 start = rope_line_start(rope, line), end = rope_line_end(rope, line);
        Str out = S("");
        for (u32 i = 0; i < n; i++) {
            if (d[i].end < start || d[i].start > end) continue;
            out = str_fmt(arena, "%.*s%s: %.*s\n", STR_ARG(out), severity_word(d[i].severity),
                          STR_ARG(d[i].message));
        }
        if (out.len) {
            *title = "Diagnostics";
            return out;
        }
        Str hunk = hunk_text(text, line, arena);
        if (hunk.len) {
            *title = "Change";
            return hunk;
        }
    }
    // The last message of the status bar.
    if (w->status[0]) {
        *title = "Message";
        return str_fmt(arena, "%s\n", w->status);
    }
    return S("");
}

static void read_as_text(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    const char *title = "Text";
    Str text = focus_as_text(app, scratch.arena, &title);
    if (text.len)
        open_text(app, title, text);
    else
        app_set_status(app, "nothing to read here");
    scratch_end(scratch);
}

// The keys of an action, or "no key".
static Str keys_of(App *app, const char *action, Arena *arena) {
    char keys[64];
    menus_keys(app, action, keys, sizeof keys);
    return keys[0] ? str_dup(arena, str_from_cstr(keys)) : S("no key");
}

// A line of the help: the keys in a column as wide in characters whatever their bytes.
static Str help_line(App *app, Str out, const char *action, const char *what, Arena *arena) {
    Str keys = keys_of(app, action, arena);
    u32 chars = 0;
    for (usize i = 0; i < keys.len; i++) chars += ((u8)keys.ptr[i] & 0xC0) != 0x80;
    return str_fmt(arena, "%.*s  %.*s%*s %s\n", STR_ARG(out), STR_ARG(keys),
                   (int)(chars < 12 ? 12 - chars : 0), "", what);
}

static void help(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Region r = region_now(app);
    const char *where = r == REGION_EDITORS    ? "an editor"
                        : r == REGION_TERMINAL ? "the terminal"
                        : r == REGION_STATUS
                            ? "the status bar"
                            : app_panel_name(app->win->docks[r - REGION_DOCK_0].side);
    static const char *const k_everywhere[][2] = {
        {"focus-next-region", "the next region: editors, panels, terminal, status bar"},
        {"focus-previous-region", "the previous region"},
        {"focus-next-control", "the next control of the region"},
        {"focus-previous-control", "the previous control"},
        {"toggle-tab-moves-focus", "whether Tab moves the focus or indents"},
        {"context-menu", "the menu of what has the focus"},
        {"read-as-text", "what has the focus, as text to read"},
        {"accessibility-where", "where the focus is"},
        {"command-palette", "every command, by name"},
        {"find-file", "open a file by name"},
        {"hover", "what the language server says of the word"},
        {"next-problem", "the next problem"},
        {"code-actions", "the fixes for the problem"},
    };
    static const char *const k_editor[][2] = {
        {"find", "find in the file"},
        {"find-in-project", "find in the project"},
        {"go-to-line", "go to a line"},
        {"go-to-definition", "go to the definition"},
        {"git-show-change", "the change of the line, against the last commit"},
        {"git-next-change", "the next change"},
    };
    static const char *const k_tree[][2] = {
        {"new-file", "a new file in the folder"},
        {"rename", "rename what is selected"},
    };
    Str out = str_fmt(a,
                      "Accessibility Help\n\nThe focus is in %s. A control the keyboard is on is "
                      "pressed with Enter or Space, and left with Escape.\nTab %s.\n\n"
                      "Everywhere\n",
                      where, app->win->a11y.tab_focus ? "moves the focus" : "indents in an editor");
    for (usize i = 0; i < ARRAY_LEN(k_everywhere); i++)
        out = help_line(app, out, k_everywhere[i][0], k_everywhere[i][1], a);
    if (r == REGION_EDITORS) {
        out = str_concat(a, out, S("\nIn an editor\n"));
        for (usize i = 0; i < ARRAY_LEN(k_editor); i++)
            out = help_line(app, out, k_editor[i][0], k_editor[i][1], a);
    }
    if (app->win->focus == FOCUS_TREE) {
        out = str_concat(a, out,
                         S("\nIn the file tree\n  Up and Down move, Right opens a folder, Left "
                           "closes it, Enter opens a file.\n"));
        for (usize i = 0; i < ARRAY_LEN(k_tree); i++)
            out = help_line(app, out, k_tree[i][0], k_tree[i][1], a);
    }
    open_text(app, "Accessibility Help", out);
    scratch_end(scratch);
}

// The point a context menu opens at: the control's, the cursor's, the tree's selected row.
static bool menu_point(App *app, f32 *x, f32 *y) {
    AppWindow *w = app->win;
    A11yTree *t = w->a11y.last;
    const A11yNode *n = NULL;
    if (t) n = a11y_find(t, w->a11y.control ? w->a11y.control : t->focus);
    if (n && n->text < 0 && n->rect.w > 0) {
        *x = (n->rect.x + n->rect.w * 0.5f) * w->scale;
        *y = (n->rect.y + n->rect.h * 0.5f) * w->scale;
        return true;
    }
    if (w->focus == FOCUS_TREE && w->tree.row_h > 0) {
        *x = w->tree.rect.x + w->tree.rect.w * 0.3f;
        *y = w->tree.rect.y + ((f32)w->tree.selected + 0.5f) * w->tree.row_h - (f32)w->tree.scroll;
        return rect_contains(w->tree.rect, *x, *y);
    }
    // A text: where its cursor is, when its line is on screen. The tree says it whether or not
    // the caret was drawn in the last frame, which its blinking decides.
    if (n && n->text >= 0) {
        const A11yText *text = &t->texts.items[n->text];
        A11yRect at = a11y_text_range_rect(text, A11Y_CHARS,
                                           a11y_text_to_units(text, A11Y_CHARS, text->head), 0);
        if (at.h <= 0) return false;
        *x = (at.x + 1) * w->scale;
        *y = (at.y + at.h * 0.5f) * w->scale;
        return true;
    }
    // Without a tree (no screen reader): the caret as it was last drawn.
    Tab *tab = app_active_tab(app);
    if (tab && w->focus == FOCUS_EDITOR && tab->view.line_h > 0 && tab->view.cursor_y > 0) {
        *x = tab->view.cursor_x + 2;
        *y = tab->view.cursor_y + tab->view.line_h * 0.5f;
        return true;
    }
    return false;
}

static void where(App *app) {
    AppWindow *w = app->win;
    ArenaMark scratch = scratch_begin(NULL);
    A11yTree *t = w->a11y.last;
    const A11yNode *n = t ? a11y_find(t, w->a11y.control ? w->a11y.control : t->focus) : NULL;
    if (n)
        app_announce(app, ANNOUNCE_COUNT, node_words(n, scratch.arena));
    else
        app_announcef(app, ANNOUNCE_COUNT, "%s",
                      app->win->focus == FOCUS_EDITOR ? "editor" : "panel");
    scratch_end(scratch);
}

void act_a11y(App *app, int what, int b) {
    UNUSED(b);
    AppWindow *w = app->win;
    switch (what) {
    case A11Y_ACT_NEXT_REGION:
    case A11Y_ACT_PREVIOUS_REGION:
        move_region(app, what == A11Y_ACT_NEXT_REGION ? 1 : -1);
        break;
    case A11Y_ACT_NEXT_CONTROL:
    case A11Y_ACT_PREVIOUS_CONTROL: {
        i32 dir = what == A11Y_ACT_NEXT_CONTROL ? 1 : -1;
        // Without a tree yet (no screen reader), the next frame makes one and moves then.
        if (!w->a11y.last || !w->a11y.on) {
            w->a11y.keyboard = true;
            w->a11y.pending = dir;
        } else {
            move_control(app, w->a11y.last, dir);
        }
        app->dirty = true;
        break;
    }
    case A11Y_ACT_TAB_MOVES_FOCUS:
        w->a11y.tab_focus = !w->a11y.tab_focus;
        // The message of the status bar is what is announced.
        app_set_status_as(app, ANNOUNCE_COUNT, "Tab %s",
                          w->a11y.tab_focus ? "moves the focus" : "indents");
        break;
    case A11Y_ACT_CONTEXT_MENU: {
        f32 x, y;
        if (menu_point(app, &x, &y))
            app_click_at(app, x, y, 3);
        else
            app_set_status(app, "no menu for what has the focus");
        break;
    }
    case A11Y_ACT_READ_AS_TEXT:
        read_as_text(app);
        break;
    case A11Y_ACT_HELP:
        help(app);
        break;
    case A11Y_ACT_WHERE:
        where(app);
        break;
    }
}

// --- for the tests ------------------------------------------------------------------------

Str a11y_focus_text(App *app, Arena *arena) {
    A11yTree *t = app->win->a11y.last;
    const A11yNode *n = t ? a11y_find(t, t->focus) : NULL;
    if (!n) return S("");
    return str_fmt(arena, "%s: %.*s", k_a11y_roles[n->role], STR_ARG(n->label));
}

Str a11y_tree_text(App *app, Arena *arena) {
    A11yTree *t = app->win->a11y.last;
    if (!t) return S("");
    Str out = S("");
    for (usize i = 0; i < t->nodes.len; i++) {
        const A11yNode *n = &t->nodes.items[i];
        u32 depth = 0;
        for (const A11yNode *p = a11y_find(t, n->parent); p && depth < 32;
             p = a11y_find(t, p->parent))
            depth++;
        out = str_fmt(arena, "%.*s%*s%.*s\n", STR_ARG(out), (int)depth * 2, "",
                      STR_ARG(node_words(n, arena)));
    }
    return out;
}

Str a11y_said_text(App *app, Arena *arena) {
    Str out = S("");
    for (u32 i = 0; i < app->win->a11y.said_count; i++)
        out = str_fmt(arena, "%.*s%s\n", STR_ARG(out), app->win->a11y.said[i]);
    return out;
}

Str a11y_unlabeled_text(App *app, Arena *arena) {
    A11yTree *t = app->win->a11y.last;
    if (!t) return S("");
    u64 ids[32];
    u32 n = a11y_unlabeled(t, ids, ARRAY_LEN(ids));
    Str out = S("");
    for (u32 i = 0; i < n; i++) {
        const A11yNode *node = a11y_find(t, ids[i]);
        out = str_fmt(arena, "%.*s%s at %.0f,%.0f\n", STR_ARG(out), k_a11y_roles[node->role],
                      (double)node->rect.x, (double)node->rect.y);
    }
    return out;
}
