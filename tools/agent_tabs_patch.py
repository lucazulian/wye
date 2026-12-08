#!/usr/bin/env python3
# One-off, idempotent: the agent threads as a tab bar like the dock's; names for
# agent threads and terminals.
import sys
root = sys.argv[1] if len(sys.argv) > 1 else '.'

def patch(path, edits):
    p = f'{root}/{path}'
    s = open(p).read()
    for a, b in edits:
        if b in s: continue
        assert s.count(a) == 1, (path, a[:80])
        s = s.replace(a, b)
    open(p, 'w').write(s)

A = 'src/app/agent.c'
s = open(f'{root}/{A}').read()
if 'The threads as tabs, as the dock' not in s:
    start = s.index('    // Top, as in Zed: what is being talked to, a menu without a frame; a new\n')
    end = s.index('    // Bottom, as in Zed: one frame with the field')
    new = r'''    // The threads as tabs, as the dock's terminals: the one shown lit, a dot on
    // those at work, a ? on those waiting for an answer. + at the right for
    // another, Stop beside it while this one works.
    FontMetrics um = fontset_metrics(app->ui_fonts);
    f32 head_h = bh + px(app, 4), small_h = lh + px(app, 6), hair = MAX(1, px(app, 1));
    gfx_rect(r, (RectF){area.x, area.y, area.w, head_h}, g_theme.tab_inactive);
    f32 plus = px(app, 30);
    a->top_button = (RectF){area.x + area.w - plus, area.y, plus, head_h};
    {
        bool hover = rect_contains(a->top_button, app->assist.mouse_x, app->assist.mouse_y);
        if (hover)
            gfx_rect_styled(r, (RectF){a->top_button.x + px(app, 3), area.y + px(app, 4),
                                       plus - px(app, 6), head_h - px(app, 8)},
                            g_theme.line_highlight, px(app, 4), 0, g_theme.line_highlight);
        f32 len = px(app, 10), thick = MAX(1, roundf(px(app, 1.5f)));
        f32 cx = roundf(a->top_button.x + plus * 0.5f), cy = roundf(area.y + head_h * 0.5f);
        Color c = hover ? g_theme.text : g_theme.dim;
        gfx_rect(r, (RectF){cx - len * 0.5f, cy - thick * 0.5f, len, thick}, c);
        gfx_rect(r, (RectF){cx - thick * 0.5f, cy - len * 0.5f, thick, len}, c);
    }
    f32 right_edge = a->top_button.x;
    a->stop_button = (RectF){0};
    if (is_busy) {
        f32 w = flat_width(app, "Stop");
        a->stop_button = (RectF){right_edge - w, area.y + roundf((head_h - small_h) * 0.5f), w,
                                 small_h};
        flat_button(app, a->stop_button, "Stop", g_theme.bad);
        right_edge -= w + px(app, 2);
    }
    RectF room = {area.x, area.y, right_edge - area.x, head_h};
    gfx_clip(r, &room);
    f32 tx = area.x, close_w = px(app, 18), tpad = px(app, 10);
    f32 base = area.y + roundf((head_h - um.line_height) * 0.5f) + um.baseline;
    a->tabs_shown = 0;
    for (u32 k = 0; k < a->slot_count; k++) {
        Slot s = slot_at(a, k);
        char title[96], label[120];
        slot_title(a, &s, title, sizeof title);
        snprintf(label, sizeof label, "%s%s",
                 slot_asking(&s) ? "? " : slot_busy(&s) ? "\xe2\x80\xa2 " : "", title);
        f32 w = MIN(tpad + ceilf(text_width(app->ui_fonts, str_from_cstr(label))) + px(app, 8) +
                        close_w + px(app, 4),
                    MAX(room.w * 0.5f, px(app, 90)));
        RectF b = {tx, area.y, w, head_h};
        a->slot_tabs[k] = b;
        a->tabs_shown = k + 1;
        bool now = k == a->current;
        if (now) {
            gfx_rect(r, b, g_theme.tab_active);
            if (app->focus == FOCUS_AGENT)
                gfx_rect(r, (RectF){b.x, b.y, b.w, MAX(2, px(app, 2))}, g_theme.accent);
        }
        Color c = slot_asking(&s) ? g_theme.warn : now ? g_theme.text : g_theme.dim;
        f32 text_r = b.x + b.w - close_w - px(app, 4);
        draw_text(r, app->ui_fonts, str_from_cstr(label), b.x + tpad, base, c, b.x, text_r);
        // The cross that closes it.
        f32 cx = roundf(b.x + b.w - close_w * 0.5f - px(app, 4)), cy = roundf(area.y + head_h * 0.5f);
        f32 d = px(app, 3.5f);
        for (int i = -3; i <= 3; i++) {
            f32 o = d * (f32)i / 3.0f;
            gfx_rect(r, (RectF){roundf(cx + o), roundf(cy + o), hair, hair}, g_theme.dim);
            gfx_rect(r, (RectF){roundf(cx + o), roundf(cy - o), hair, hair}, g_theme.dim);
        }
        gfx_rect(r, (RectF){b.x + b.w - hair, b.y, hair, b.h}, g_theme.gutter_line);
        tx += w;
        if (tx > room.x + room.w) break;
    }
    gfx_clip(r, NULL);
    gfx_rect(r, (RectF){area.x, area.y + head_h - hair, area.w, hair}, g_theme.gutter_line);
    const char *busy_installing = installing(a);

'''
    s = s[:start] + new + s[end:]
    open(f'{root}/{A}', 'w').write(s)

patch(A, [
    # the agent's menu goes into the row of controls, after @
    ('''    // A file to send with the message, as Zed's @.
    u32 attach_index = count;
    snprintf(labels[count], sizeof labels[count], "@");
    right[count++] = false;
    a->attach_button = (RectF){0};
''', '''    // A file to send with the message, as Zed's @.
    u32 attach_index = count;
    snprintf(labels[count], sizeof labels[count], "@");
    right[count++] = false;
    a->attach_button = (RectF){0};
    // What is talked to: Claude Agent, another agent, or Wye's own models.
    u32 chooser_index = count;
    snprintf(labels[count], sizeof labels[count], "%s%s%s \xe2\x8c\x84",
             a->chosen < 0 ? "Wye Agent" : agent_name(a), busy_installing ? " \xc2\xb7 " : "",
             busy_installing ? busy_installing : "");
    right[count++] = false;
    a->chooser = (RectF){0};
'''),
    ('''    order[n++] = attach_index;
    for (u32 i = 0; i < count; i++)
        if (!right[i] && i != attach_index) order[n++] = i;''', '''    order[n++] = attach_index;
    order[n++] = chooser_index;
    for (u32 i = 0; i < count; i++)
        if (!right[i] && i != attach_index && i != chooser_index) order[n++] = i;'''),
    ('''        } else if (i == attach_index) {
            a->attach_button = b;
            flat_button(app, b, labels[i], g_theme.dim);''', '''        } else if (i == attach_index) {
            a->attach_button = b;
            flat_button(app, b, labels[i], g_theme.dim);
        } else if (i == chooser_index) {
            a->chooser = b;
            flat_button(app, b, labels[i], g_theme.text);'''),
    ('''    char labels[ACP_MAX_OPTIONS + 2][140];
    f32 widths[ACP_MAX_OPTIONS + 2], xs[ACP_MAX_OPTIONS + 2];
    u32 rowof[ACP_MAX_OPTIONS + 2];
    bool right[ACP_MAX_OPTIONS + 2];''', '''    char labels[ACP_MAX_OPTIONS + 3][200];
    f32 widths[ACP_MAX_OPTIONS + 3], xs[ACP_MAX_OPTIONS + 3];
    u32 rowof[ACP_MAX_OPTIONS + 3];
    bool right[ACP_MAX_OPTIONS + 3];'''),
    ('    u32 order[ACP_MAX_OPTIONS + 2], n = 0, rows = 1;', '    u32 order[ACP_MAX_OPTIONS + 3], n = 0, rows = 1;'),
    # tab clicks: the cross, a middle click, a double click to rename
    ('''        if (x > b.x + b.w - px(app, 18) || ev->button == 2)
            slot_close(app, (u32)tab);
        else
            slot_switch(app, (u32)tab);''', '''        if (x > b.x + b.w - px(app, 24) || ev->button == 2) {
            slot_close(app, (u32)tab);
        } else {
            slot_switch(app, (u32)tab);
            if (ev->clicks == 2) act_agent(app, AGENT_RENAME_THREAD, 0);
        }'''),
    # names
    ('    char model[128], config_model[128];\n    AiAgent *thread;\n    AiConfig *thread_config;\n',
     '    char model[128], config_model[128];\n    char name[64]; // given by the person; empty: from its first message\n'
     '    AiAgent *thread;\n    AiConfig *thread_config;\n'),
    ('    u32 slot_count, current;\n',
     '    u32 slot_count, current;\n    char thread_name[64]; // of the thread shown\n'),
    ('''    snprintf(s.config_model, sizeof s.config_model, "%s", a->config.model);
    return s;''', '''    snprintf(s.config_model, sizeof s.config_model, "%s", a->config.model);
    snprintf(s.name, sizeof s.name, "%s", a->thread_name);
    return s;'''),
    ('''    snprintf(a->config.model, sizeof a->config.model, "%s", s.config_model);
    a->asked = 0;''', '''    snprintf(a->config.model, sizeof a->config.model, "%s", s.config_model);
    snprintf(a->thread_name, sizeof a->thread_name, "%s", s.name);
    a->asked = 0;'''),
    ('''static void slot_title(const Agent *a, const Slot *s, char *out, usize cap) {
    const Transcript *t = slot_transcript(s);''', '''static void slot_title(const Agent *a, const Slot *s, char *out, usize cap) {
    if (s->name[0]) {
        snprintf(out, cap, "%s", s->name);
        return;
    }
    const Transcript *t = slot_transcript(s);'''),
    ('''    snprintf(out, cap, "%s", s->chosen >= 0 ? a->externals[s->chosen].name : "New Thread");''',
     '''    snprintf(out, cap, "New Thread");'''),
    ('''    if (a->slot_count == 1) return; // the last one stays, empty''',
     '''    if (a->slot_count == 1) { // the last one stays, empty
        a->thread_name[0] = 0;
        return;
    }'''),
    # the rename itself
    ('''// The threads not shown go on: their answers come in, their tools run.''',
     '''static void renamed(App *app, const PickItem *item, Str text) {
    Agent *a = app->agent;
    text = str_trim(text);
    snprintf(a->thread_name, sizeof a->thread_name, "%.*s",
             (int)MIN(text.len, sizeof a->thread_name - 1), text.ptr);
    while (a->thread_name[0] && !utf8_valid(str_from_cstr(a->thread_name)))
        a->thread_name[strlen(a->thread_name) - 1] = 0;
    app->dirty = true;
}

// A name for the thread shown; empty gives back the one from its first message.
static void slot_rename(App *app) {
    Agent *a = app->agent;
    Slot s = live(a);
    char title[96];
    slot_title(a, &s, title, sizeof title);
    picker_open(app, PICK_INPUT, "Rename thread (empty: from its first message)", renamed);
    if (a->thread_name[0]) editor_insert(app->picker.query, str_from_cstr(title));
}

// The threads not shown go on: their answers come in, their tools run.'''),
    ('''    case AGENT_NEXT_THREAD:
        slot_switch(app, (a->current + 1) % a->slot_count);
        break;''', '''    case AGENT_NEXT_THREAD:
        slot_switch(app, (a->current + 1) % a->slot_count);
        break;
    case AGENT_RENAME_THREAD:
        app_show_side(app, SIDE_AGENT);
        slot_rename(app);
        break;'''),
    ('''        {"Close Thread", "agent-close-thread"},''', '''        {"Rename Thread...", "agent-rename-thread"},
        {"Close Thread", "agent-close-thread"},'''),
])

patch('src/app/app.h', [
    ('    AGENT_NEXT_THREAD,\n', '    AGENT_NEXT_THREAD,\n    AGENT_RENAME_THREAD,\n'),
    ('    TERMINAL_CLEAR,\n', '    TERMINAL_CLEAR,\n    TERMINAL_RENAME,\n'),
])
patch('src/app/workspace.c', [
    ('    {"agent-next-thread", act_agent, AGENT_NEXT_THREAD, 0},\n',
     '    {"agent-next-thread", act_agent, AGENT_NEXT_THREAD, 0},\n'
     '    {"agent-rename-thread", act_agent, AGENT_RENAME_THREAD, 0},\n'),
    ('    {"terminal-clear", act_terminal, TERMINAL_CLEAR, 0},\n',
     '    {"terminal-clear", act_terminal, TERMINAL_CLEAR, 0},\n'
     '    {"terminal-rename", act_terminal, TERMINAL_RENAME, 0},\n'),
])

T = 'src/app/terminal.c'
patch(T, [
    ('    char title[64];\n    char cwd[1024];\n',
     '    char title[64];\n    char name[64]; // given by the person: wins over every other title\n    char cwd[1024];\n'),
    ('        if (!v->label && v->title[0]) set_title(t, v->title);\n        if (open) continue;',
     '        if (v->name[0])\n            set_title(t, v->name);\n'
     '        else if (!v->label && v->title[0])\n            set_title(t, v->title);\n        if (open) continue;'),
    ('''void act_terminal(App *app, int what, int b) {''', '''// A name for the terminal shown; empty gives back the one its program sets.
static void renamed(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Pane *d = app->dock;
    Tab *t = d && d->tabs.len ? d->tabs.items[MIN(d->active, (u32)d->tabs.len - 1)] : NULL;
    if (!t || t->kind != TAB_TERMINAL) return;
    TermView *v = t->term;
    text = str_trim(text);
    snprintf(v->name, sizeof v->name, "%.*s", (int)MIN(text.len, sizeof v->name - 1), text.ptr);
    while (v->name[0] && !utf8_valid(str_from_cstr(v->name))) v->name[strlen(v->name) - 1] = 0;
    if (v->name[0])
        set_title(t, v->name);
    else if (v->title[0])
        set_title(t, v->title);
    app->dirty = true;
}

void act_terminal(App *app, int what, int b) {'''),
    ('''    case TERMINAL_PAGE_UP:
    case TERMINAL_PAGE_DOWN:''', '''    case TERMINAL_RENAME:
        if (d->tabs.len && d->tabs.items[MIN(d->active, (u32)d->tabs.len - 1)]->kind == TAB_TERMINAL) {
            Tab *shown = d->tabs.items[MIN(d->active, (u32)d->tabs.len - 1)];
            picker_open(app, PICK_INPUT, "Rename terminal (empty: the name its program sets)",
                        renamed);
            editor_insert(app->picker.query, str_from_cstr(shown->od->title));
        }
        break;
    case TERMINAL_PAGE_UP:
    case TERMINAL_PAGE_DOWN:'''),
])

patch('src/app/menus.c', [
    ('''    {"New Terminal", "new-terminal"}, {"Close", "close-tab"},
};''', '''    {"New Terminal", "new-terminal"}, {"Rename…", "terminal-rename"},
    {"Close", "close-tab"},
};'''),
    ('''            app_activate(app, pane, (u32)i);
            app->focus = FOCUS_EDITOR;
            ctx_open(app, x, y, k_tab_menu, ARRAY_LEN(k_tab_menu));''', '''            app_activate(app, pane, (u32)i);
            app->focus = FOCUS_EDITOR;
            if (pane == app->dock && pane->tabs.items[i]->kind == TAB_TERMINAL)
                ctx_open(app, x, y, k_terminal_menu, ARRAY_LEN(k_terminal_menu));
            else
                ctx_open(app, x, y, k_tab_menu, ARRAY_LEN(k_tab_menu));'''),
])

patch('src/app/panels.c', [
    ('''            if (close)
                app_close_tab(app, pane, (u32)i, false);
            else
                app_activate(app, pane, (u32)i);''', '''            if (close) {
                app_close_tab(app, pane, (u32)i, false);
            } else {
                app_activate(app, pane, (u32)i);
                // A terminal is renamed with a double click, as in Zed.
                if (ev->clicks == 2 && pane == app->dock &&
                    pane->tabs.items[i]->kind == TAB_TERMINAL)
                    app_run_action(app, "terminal-rename");
            }'''),
])
