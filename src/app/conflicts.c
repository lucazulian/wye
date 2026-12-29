// Merge conflicts in a file: the regions git leaves where it could not merge, tinted by side,
// with a band of choices above each one: use ours, use theirs, use both,
// use the base (diff3), or ask the agent. Each choice is one edit, undone like any other. The
// regions are found by workspace/conflict.c, again whenever the text changes.
#include "app/app.h"

#include "base/utf8.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// Larger files are not looked at: copying them after every edit would show.
#define CONFLICT_MAX_BYTES MB(16)
// Labels longer than this are cut in the buttons.
#define LABEL_MAX 40

static Str text_range(const Rope *rope, u32 start, u32 end, Arena *arena) {
    char *bytes = arena_push(arena, end - start + 1, 1);
    rope_read(rope, start, end, bytes);
    return (Str){bytes, end - start};
}

// Whether a line of the text starts with seven '<', which every region needs: most files have
// none, and are not copied to be parsed.
static bool has_opening(const Rope *rope) {
    RopeIter it;
    rope_iter_init(&it, rope, 0, rope_len(rope));
    Str chunk;
    u32 run = 0;
    bool line_start = true;
    while (rope_iter_next(&it, &chunk)) {
        for (usize i = 0; i < chunk.len; i++) {
            char c = chunk.ptr[i];
            if (c == '\n') {
                run = 0;
                line_start = true;
            } else if (line_start && c == '<') {
                if (++run == 7) return true;
            } else {
                line_start = false;
            }
        }
    }
    return false;
}

const ConflictRegion *conflicts_of(OpenDoc *od, u32 *count) {
    *count = 0;
    if (!od || od->multi || !od->doc) return NULL;
    const Buffer *buf = od->doc->buf;
    usize edits = buf_text_edit_count(buf) + 1; // 0 is never parsed
    if (od->conflict_edits != edits) {
        od->conflict_edits = edits;
        array_clear(&od->conflicts);
        const Rope *rope = buf_text(buf);
        if (rope_len(rope) <= CONFLICT_MAX_BYTES && has_opening(rope)) {
            ArenaMark scratch = scratch_begin(NULL);
            conflict_parse(rope_to_str(rope, scratch.arena), &od->conflicts);
            scratch_end(scratch);
        }
    }
    *count = (u32)od->conflicts.len;
    return od->conflicts.len ? od->conflicts.items : NULL;
}

bool conflict_row_color(const ConflictRegion *regions, u32 count, u32 offset, Color *out) {
    i32 i = conflict_index_at(regions, count, offset);
    if (i < 0) return false;
    bool marker;
    ConflictPart part = conflict_part_at(&regions[i], offset, &marker);
    if (part == CONFLICT_PART_NONE) return false;
    Color c = part == CONFLICT_PART_OURS   ? g_theme.conflict_ours
              : part == CONFLICT_PART_BASE ? g_theme.conflict_base
                                           : g_theme.conflict_theirs;
    // The marker lines a little stronger than the lines they open.
    if (marker) c.a = MIN(1.0f, c.a * 1.8f);
    *out = c;
    return true;
}

// What follows a marker, cut to a button's length; `fallback` when there is nothing.
static Str side_label(const Rope *rope, ConflictSpan s, const char *fallback, Arena *arena) {
    if (s.end <= s.start) return str_from_cstr(fallback);
    Str label = text_range(rope, s.start, MIN(s.end, s.start + LABEL_MAX), arena);
    while (label.len && !utf8_valid(label)) label.len--; // cut inside a character
    return label.len ? label : str_from_cstr(fallback);
}

static void add_button(EditorView *view, RectF rect, u32 conflict, ConflictAct act) {
    if (view->button_count < VIEW_BUTTONS)
        view->buttons[view->button_count++] = (ViewButton){rect, conflict, (u8)act};
}

// A side's color at full strength, for what names it: its band is the same color, faint.
static Color solid(Color c) {
    c.a = 1;
    return c;
}

// What a band says: its choices in order, then which conflict of the file it is.
typedef struct BandWords {
    Str labels[5];
    ConflictAct acts[5];
    u32 count;
    Str position;
} BandWords;

static BandWords band_words(const Rope *rope, const ConflictRegion *regions, u32 n, u32 index,
                            Arena *arena) {
    const ConflictRegion *c = &regions[index];
    BandWords w = {0};
    w.labels[w.count] = side_label(rope, c->ours_label, "Ours", arena);
    w.acts[w.count++] = CONFLICT_ACT_OURS;
    w.labels[w.count] = side_label(rope, c->theirs_label, "Theirs", arena);
    w.acts[w.count++] = CONFLICT_ACT_THEIRS;
    w.labels[w.count] = S("Both");
    w.acts[w.count++] = CONFLICT_ACT_BOTH;
    if (c->has_base) {
        w.labels[w.count] = S("Base");
        w.acts[w.count++] = CONFLICT_ACT_BASE;
    }
    w.labels[w.count] = S("Resolve with Agent");
    w.acts[w.count++] = CONFLICT_ACT_AGENT;
    w.position = str_fmt(arena, "Conflict %u of %u", index + 1, n);
    return w;
}

Str conflict_band_text(App *app, u32 index, Arena *arena) {
    Tab *t = app_text_tab(app);
    u32 n;
    const ConflictRegion *regions = conflicts_of(t ? t->od : NULL, &n);
    if (index >= n) return S("");
    BandWords w = band_words(buf_text(t->od->doc->buf), regions, n, index, arena);
    Str text = S("Use");
    for (u32 i = 0; i < w.count; i++) {
        const char *sep = i == 0 ? " " : w.acts[i] == CONFLICT_ACT_AGENT ? " | " : ", ";
        text = str_fmt(arena, "%.*s%s%.*s", STR_ARG(text), sep, STR_ARG(w.labels[i]));
    }
    return str_fmt(arena, "%.*s | %.*s", STR_ARG(text), STR_ARG(w.position));
}

// The colors of the squares before a choice, those of the lines it keeps; none for the agent,
// which keeps no side.
static u32 choice_colors(ConflictAct act, Color out[2]) {
    switch (act) {
    case CONFLICT_ACT_OURS:
        out[0] = solid(g_theme.conflict_ours);
        return 1;
    case CONFLICT_ACT_THEIRS:
        out[0] = solid(g_theme.conflict_theirs);
        return 1;
    case CONFLICT_ACT_BASE:
        out[0] = solid(g_theme.conflict_base);
        return 1;
    case CONFLICT_ACT_BOTH:
        out[0] = solid(g_theme.conflict_ours);
        out[1] = solid(g_theme.conflict_theirs);
        return 2;
    default:
        return 0;
    }
}

void conflict_draw_band(EditorView *view, Renderer *r, u32 index, f32 y) {
    u32 n;
    const ConflictRegion *regions = conflicts_of(view->od, &n);
    if (index >= n) return;
    App *app = view->app;
    // The interface's font: the band is controls, not a line of the file.
    FontSet *fonts = app->win->ui_fonts;
    RectF area = view->area;
    f32 lh = view->line_h, right = view->minimap.w > 0 ? view->minimap.x : area.x + area.w;
    gfx_rect(r, (RectF){area.x, y, area.w, lh}, g_theme.background);
    // The band itself takes clicks, so that they do not move the cursor.
    add_button(view, (RectF){area.x, y, area.w, lh}, index, CONFLICT_ACT_NONE);

    ArenaMark scratch = scratch_begin(NULL);
    BandWords words = band_words(buf_text(view->od->doc->buf), regions, n, index, scratch.arena);
    f32 base = ui_text_base(fonts, y, lh);
    f32 pad = px(app, UI_GAP), square = px(app, 8), between = px(app, 2), icon = px(app, 12);
    f32 bh = lh - px(app, 4), by = y + roundf((lh - bh) * 0.5f);
    f32 x = draw_text(r, fonts, S("Use"), view->text_x, base, g_theme.dim, area.x, right) + pad;
    for (u32 i = 0; i < words.count; i++) {
        Color colors[2];
        u32 squares = choice_colors(words.acts[i], colors);
        if (!squares) {
            // Apart from the choices: it starts a conversation rather than an edit.
            gfx_rect(r, (RectF){x + pad, by, ui_hair(app), bh}, g_theme.panel_border);
            x += 2 * pad + ui_hair(app);
        }
        f32 lead = squares ? (f32)squares * square + (f32)(squares - 1) * between : icon;
        f32 w = ceilf(text_width(fonts, words.labels[i]));
        RectF box = {x, by, pad + lead + pad + w + pad, bh};
        // No frame: a choice is lit only under the pointer.
        if (rect_contains(box, view->pointer_x, view->pointer_y))
            gfx_rect_styled(r, box, g_theme.line_highlight, px(app, UI_RADIUS), 0,
                            g_theme.line_highlight);
        f32 lx = x + pad;
        for (u32 s = 0; s < squares; s++) {
            RectF mark = {lx + (f32)s * (square + between), by + roundf((bh - square) * 0.5f),
                          square, square};
            gfx_rect_styled(r, mark, colors[s], px(app, UI_RADIUS_MARK), 0, colors[s]);
        }
        if (!squares)
            ui_icon_draw_px(app, UI_SPARK, lx, by + roundf((bh - icon) * 0.5f), icon,
                            g_theme.accent);
        draw_text(r, fonts, words.labels[i], lx + lead + pad, base,
                  squares ? g_theme.text : g_theme.accent, area.x, right);
        add_button(view, (RectF){box.x, y, box.w, lh}, index, words.acts[i]);
        x += box.w + between;
    }
    // Which conflict of the file this is, where the choices leave room.
    f32 pw = ceilf(text_width(fonts, words.position)), at = right - px(app, UI_CARD_PAD) - pw;
    if (at >= x + pad) draw_text(r, fonts, words.position, at, base, g_theme.dim, area.x, right);
    scratch_end(scratch);
}

const char *conflict_note(const ConflictRegion *regions, u32 count, u32 offset, Color *color) {
    i32 i = conflict_index_at(regions, count, offset);
    if (i < 0) return NULL;
    switch (conflict_marker_at(&regions[i], offset)) {
    case CONFLICT_MARKER_OURS:
        *color = solid(g_theme.conflict_ours);
        return "current change (ours)";
    case CONFLICT_MARKER_BASE:
        *color = solid(g_theme.conflict_base);
        return "common ancestor (base)";
    case CONFLICT_MARKER_SEPARATOR:
        *color = solid(g_theme.conflict_theirs);
        return "incoming change (theirs)";
    default:
        return NULL;
    }
}

bool conflict_holds(const ConflictRegion *regions, u32 count, u32 offset) {
    return conflict_index_at(regions, count, offset) >= 0;
}

// The text tab of the pane under a point, when it has buttons drawn.
static Tab *tab_under(App *app, f32 x, f32 y) {
    Pane *p = app_pane_at(app, x, y);
    Tab *t = p && p->tabs.len ? p->tabs.items[p->active] : NULL;
    return t && t->kind == TAB_TEXT && t->view.button_count ? t : NULL;
}

// The button under a point, or NULL; the rest of a band is no button.
static const ViewButton *button_at(Tab *t, f32 x, f32 y) {
    if (!t || !rect_contains(t->view.area, x, y)) return NULL;
    for (u32 i = 0; i < t->view.button_count; i++) {
        const ViewButton *b = &t->view.buttons[i];
        if (b->act != CONFLICT_ACT_NONE && rect_contains(b->rect, x, y)) return b;
    }
    return NULL;
}

bool conflict_hover(App *app, f32 x, f32 y) {
    const ViewButton *b = button_at(tab_under(app, x, y), x, y);
    RectF hot = b ? b->rect : (RectF){0};
    if (!memcmp(&hot, &app->win->conflict_hot, sizeof hot)) return false;
    app->win->conflict_hot = hot;
    return true;
}

const char *conflict_hovered(App *app) {
    static const char *const names[] = {"ours", "theirs", "both", "base", "agent"};
    f32 x = app->assist.mouse_x, y = app->assist.mouse_y;
    const ViewButton *b = button_at(tab_under(app, x, y), x, y);
    return b && b->act < ARRAY_LEN(names) ? names[b->act] : "";
}

// The text tab whose conflicts the commands act on: a file's own view.
static Tab *conflict_tab(App *app) {
    Tab *t = app_text_tab(app);
    return t && t->kind == TAB_TEXT && !t->od->multi && !review_is(t) ? t : NULL;
}

// The conflict the cursor is in, or -1.
static i32 at_cursor(App *app, Tab **tab) {
    Tab *t = conflict_tab(app);
    *tab = t;
    if (!t) return -1;
    u32 n;
    const ConflictRegion *c = conflicts_of(t->od, &n);
    return conflict_index_at(c, n, sel_head(editor_primary(t->ed)));
}

// Path of a document from the project's folder, or its name.
static Str shown_path(App *app, const OpenDoc *od) {
    if (!od->path) return od->title ? str_from_cstr(od->title) : S("untitled");
    Str path = str_from_cstr(od->path), root = str_from_cstr(app->root ? app->root : "");
    if (root.len && path.len > root.len + 1 && str_starts_with(path, root) &&
        path.ptr[root.len] == '/')
        return str_sub(path, root.len + 1, path.len);
    return path;
}

// A new thread of the agent, asked to resolve one conflict by editing the file.
static void ask_agent(App *app, OpenDoc *od, const ConflictRegion *c) {
    if (!app->agent) {
        app_set_status(app, "the agent is not available");
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    const Rope *rope = buf_text(od->doc->buf);
    Str ours = side_label(rope, c->ours_label, "ours", a);
    Str theirs = side_label(rope, c->theirs_label, "theirs", a);
    u32 first = rope_offset_to_point(rope, c->whole.start).row + 1;
    u32 last = rope_offset_to_point(rope, c->whole.end - 1).row + 1;
    Str region = text_range(rope, c->whole.start, c->whole.end, a);
    Str path = shown_path(app, od);
    Str prompt = str_fmt(
        a,
        "Please resolve the merge conflict in `%.*s`, lines %u to %u.\n"
        "The conflict is between `%.*s` (ours) and `%.*s` (theirs)%s.\n\n"
        "Analyze both versions carefully and resolve the conflict by editing the file "
        "directly. Choose the resolution that best preserves the intent of both sides, or "
        "combine them if appropriate, and remove the conflict markers. Leave the other "
        "conflicts of the file as they are.\n\n"
        "```\n%.*s%s```\n",
        STR_ARG(path), first, last, STR_ARG(ours), STR_ARG(theirs),
        c->has_base ? ", with the text both started from between `|||||||` and `=======`" : "",
        STR_ARG(region), c->open_end ? "\n" : "");
    char id[40];
    Str error = {0};
    if (agent_thread_new(app, S(""), S(""), prompt, id, a, &error)) {
        app_show_side(app, SIDE_AGENT);
        app_set_status(app, "asked the agent to resolve the conflict at line %u", first);
    } else {
        app_set_status(app, "agent: %.*s", (int)MIN(error.len, 200), error.ptr);
    }
    scratch_end(scratch);
}

// Applies a choice to conflict `index` of a tab's document.
static void apply(App *app, Tab *t, u32 index, ConflictAct act) {
    OpenDoc *od = t->od;
    u32 n;
    const ConflictRegion *regions = conflicts_of(od, &n);
    if (index >= n) return;
    ConflictRegion c = regions[index]; // the edit parses the text again
    if (act == CONFLICT_ACT_AGENT) {
        ask_agent(app, od, &c);
        return;
    }
    if (act > CONFLICT_ACT_BASE) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    Replacement rep = {c.whole.start, c.whole.end,
                       conflict_resolve(text, &c, (ConflictChoice)act, scratch.arena)};
    app_edit_doc(app, od, &rep, 1);
    scratch_end(scratch);
    editor_set_cursor(t->ed, c.whole.start);
    if (n > 1)
        app_set_status(app, "%u conflict%s left; Cmd+Z brings this one back", n - 1,
                       n == 2 ? "" : "s");
    else
        app_set_status(app, "no conflicts left: stage the file to mark it resolved");
    app->dirty = true;
}

bool conflict_click(App *app, Tab *t, f32 x, f32 y) {
    EditorView *v = &t->view;
    if (!v->button_count || !rect_contains(v->area, x, y)) return false;
    const ViewButton *hit = NULL;
    bool band = false;
    for (u32 i = 0; i < v->button_count; i++) {
        if (!rect_contains(v->buttons[i].rect, x, y)) continue;
        if (v->buttons[i].act == CONFLICT_ACT_NONE)
            band = true;
        else
            hit = &v->buttons[i];
    }
    if (!hit) return band;
    // Buttons drawn for another text say nothing about this one.
    if (v->button_edits == buf_text_edit_count(t->od->doc->buf))
        apply(app, t, hit->conflict, (ConflictAct)hit->act);
    app->dirty = true;
    return true;
}

static void go_to(App *app, bool backward) {
    Tab *t = conflict_tab(app);
    u32 n = 0;
    const ConflictRegion *c = t ? conflicts_of(t->od, &n) : NULL;
    if (!n) {
        app_set_status(app, "no conflicts in this file");
        return;
    }
    const Rope *rope = buf_text(t->od->doc->buf);
    u32 row = rope_offset_to_point(rope, sel_head(editor_primary(t->ed))).row;
    // Round the end of the file, as the changes do.
    u32 target = backward ? c[n - 1].whole.start : c[0].whole.start;
    for (u32 i = 0; i < n; i++) {
        u32 start = rope_offset_to_point(rope, c[i].whole.start).row;
        if (!backward && start > row) {
            target = c[i].whole.start;
            break;
        }
        if (backward && start < row) target = c[i].whole.start;
    }
    editor_set_cursor(t->ed, target);
    app->dirty = true;
}

void act_conflict(App *app, int what, int b) {
    UNUSED(b);
    if (what == CONFLICT_ACT_NEXT || what == CONFLICT_ACT_PREVIOUS) {
        go_to(app, what == CONFLICT_ACT_PREVIOUS);
        return;
    }
    Tab *t;
    i32 i = at_cursor(app, &t);
    if (i < 0) {
        app_set_status(app, "no conflict here");
        return;
    }
    apply(app, t, (u32)i, (ConflictAct)what);
}

bool conflict_enabled(App *app, const char *action) {
    Tab *t;
    if (!strcmp(action, "conflict-next") || !strcmp(action, "conflict-previous")) {
        t = conflict_tab(app);
        u32 n = 0;
        if (t) conflicts_of(t->od, &n);
        return n > 0;
    }
    i32 i = at_cursor(app, &t);
    if (i < 0) return false;
    if (!strcmp(action, "conflict-use-base")) return t->od->conflicts.items[i].has_base;
    if (!strcmp(action, "conflict-resolve-with-agent")) return app->agent != NULL;
    return true;
}

u32 conflict_count(App *app) {
    Tab *t = conflict_tab(app);
    u32 n = 0;
    if (t) conflicts_of(t->od, &n);
    return n;
}
