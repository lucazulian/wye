#!/usr/bin/env python3
# One-off, idempotent: the agent panel laid out as Zed's (src/app/agent.c).
import sys

p = sys.argv[1] if len(sys.argv) > 1 else 'src/app/agent.c'
s = open(p).read()

if 'static f32 flat_width' not in s:
    start = s.index("    // Top: who is being talked to, and a new thread or the way to stop this one.\n")
    end = s.index("    f32 list_top = a->chooser.y + bh + gap;\n")
    end2 = s.index("\n", s.index("    a->list = (RectF){area.x, list_top", end)) + 1
    new = r'''    // Top, as in Zed: what is being talked to, a menu without a frame; a new
    // thread or the way to stop this one at the right; a line under them.
    f32 head_h = bh + px(app, 4), small_h = lh + px(app, 6);
    f32 head_y = area.y + roundf((head_h - small_h) * 0.5f);
    const char *busy_installing = installing(a);
    char head[200];
    snprintf(head, sizeof head, "%s%s%s \xe2\x8c\x84", agent_name(a),
             busy_installing ? " \xc2\xb7 " : "", busy_installing ? busy_installing : "");
    const char *top_label = is_busy ? "Stop" : "+";
    f32 top_w = flat_width(app, top_label);
    a->top_button = (RectF){area.x + area.w - px(app, 6) - top_w, head_y, top_w, small_h};
    f32 head_w = MIN(flat_width(app, head), a->top_button.x - gap - area.x - px(app, 4));
    a->chooser = (RectF){area.x + px(app, 4), head_y, head_w, small_h};
    flat_button(app, a->chooser, head, g_theme.text);
    flat_button(app, a->top_button, top_label, is_busy ? g_theme.bad : g_theme.dim);
    gfx_rect(r, (RectF){area.x, area.y + head_h, area.w, MAX(1, px(app, 1))}, g_theme.panel_border);

    // Bottom, as in Zed: one frame with the field and, under the text, a row of
    // controls without frames: the agent's other choices at the left, its mode
    // and the model at the right. They go onto more rows when they do not fit.
    u32 option_count = 0;
    const AcpOption *opts = a->chosen >= 0 && a->acp ? acp_options(a->acp, &option_count) : NULL;
    const AcpModels *models = a->chosen >= 0 && a->acp ? acp_models(a->acp) : NULL;
    option_count = MIN(option_count, ACP_MAX_OPTIONS);
    a->option_shown = 0;
    a->model_button = (RectF){0};
    char labels[ACP_MAX_OPTIONS + 1][140];
    f32 widths[ACP_MAX_OPTIONS + 1], xs[ACP_MAX_OPTIONS + 1];
    u32 rowof[ACP_MAX_OPTIONS + 1];
    bool right[ACP_MAX_OPTIONS + 1];
    u32 count = 0;
    for (; count < option_count; count++) {
        const AcpOption *o = &opts[count];
        const char *now =
            o->choices.current >= 0 ? o->choices.items[o->choices.current].name : "?";
        right[count] = !strcmp(o->category, "mode");
        if (right[count])
            snprintf(labels[count], sizeof labels[count], "%s \xe2\x8c\x84", now);
        else
            snprintf(labels[count], sizeof labels[count], "%s: %s", o->name, now);
    }
    // The model: the agent's, or Wye's own.
    const char *model = NULL;
    if (models && models->current >= 0 && (u32)models->current < models->count)
        model = models->items[models->current].name;
    else if (a->chosen < 0)
        model = a->config.model[0] ? a->config.model : "Select a model";
    u32 model_index = count;
    if (model) {
        snprintf(labels[count], sizeof labels[count], "%s \xe2\x8c\x84", model);
        right[count++] = true;
    }
    f32 inner_l = a_box_left(area, pad, app);
    f32 avail = MAX(area.w - 2 * pad - px(app, 8), px(app, 20)), right_w = 0;
    for (u32 i = 0; i < count; i++) {
        widths[i] = MIN(flat_width(app, labels[i]), avail);
        if (right[i]) right_w += widths[i] + (right_w > 0 ? px(app, 2) : 0);
    }
    right_w = MIN(right_w, avail);
    // Rows of the left ones; the right ones at the end of the last row, or on one of their own.
    u32 rows = 1;
    f32 x = 0;
    for (u32 i = 0; i < count; i++) {
        if (right[i]) continue;
        if (x > 0 && x + widths[i] > avail) {
            rows++;
            x = 0;
        }
        xs[i] = x;
        rowof[i] = rows - 1;
        x += widths[i] + px(app, 2);
    }
    if (right_w > 0 && x > 0 && x + right_w > avail) rows++;
    f32 rx = avail - right_w;
    for (u32 i = 0; i < count; i++) {
        if (!right[i]) continue;
        xs[i] = rx;
        rowof[i] = rows - 1;
        rx += widths[i] + px(app, 2);
    }
    f32 bar_h = count ? rows * small_h : 0;
    f32 text_h = field_height(app, area);
    f32 box_h = text_h + bar_h + px(app, 6);
    a->box = (RectF){area.x + pad, area.y + area.h - pad - box_h, area.w - 2 * pad, box_h};
    f32 bar_y = a->box.y + text_h + px(app, 2);
    for (u32 i = 0; i < count; i++) {
        RectF b = {inner_l + xs[i], bar_y + rowof[i] * small_h, widths[i], small_h};
        if (model && i == model_index) {
            a->model_button = b;
            flat_button(app, b, labels[i], g_theme.text);
        } else {
            a->option_buttons[i] = b;
            flat_button(app, b, labels[i], g_theme.dim);
        }
    }
    a->option_shown = option_count;

    // Over the frame: the tokens, what goes with the message, the changes to review.
    f32 y = a->box.y - gap;
    char usage[200];
    usage_text(a, usage, sizeof usage);
    if (usage[0]) {
        y -= lh;
        f32 w = text_width(app->fonts, str_from_cstr(usage));
        draw_text(r, app->fonts, str_from_cstr(usage), MAX(area.x + area.w - pad - w, area.x + pad),
                  y + m.baseline, g_theme.dim, area.x, area.x + area.w - pad);
        y -= gap;
    }
    if (a->attached_names.len) {
        y -= lh;
        Str names = {(const char *)a->attached_names.items, a->attached_names.len};
        f32 wx = draw_text(r, app->fonts, S("with "), area.x + pad, y + m.baseline, g_theme.dim,
                           area.x, area.x + area.w - pad);
        draw_text(r, app->fonts, names, wx, y + m.baseline, g_theme.accent, area.x,
                  area.x + area.w - pad);
        y -= gap;
    }
    a->review = a->accept_all = a->reject_all = (RectF){0};
    if (a->changes.len) {
        f32 w = roundf((area.w - 2 * pad - gap) / 2);
        y -= bh;
        a->accept_all = (RectF){area.x + pad, y, w, bh};
        a->reject_all = (RectF){area.x + pad + w + gap, y, w, bh};
        y -= bh + gap;
        a->review = (RectF){area.x + pad, y, area.w - 2 * pad, bh};
        button(app, a->review, "Review Changes", true);
        button(app, a->accept_all, "Accept All", true);
        button(app, a->reject_all, "Reject All", true);
        y -= lh + px(app, 2);
        char label[80];
        snprintf(label, sizeof label, "Proposed changes in %u file%s", (u32)a->changes.len,
                 a->changes.len == 1 ? "" : "s");
        draw_text(r, app->fonts, str_from_cstr(label), area.x + pad, y + m.baseline, g_theme.warn,
                  area.x, area.x + area.w - pad);
        y -= gap;
    }
    f32 list_top = area.y + head_h + gap;
    a->list = (RectF){area.x, list_top, area.w, MAX(y - list_top, 0)};
'''
    s = s[:start] + new + s[end2:]

    old = '''    RectF inner = {a->box.x + px(app, 2), a->box.y + px(app, 4), a->box.w - px(app, 4),
                   a->box.h - px(app, 8)};'''
    assert s.count(old) == 1
    s = s.replace(old, '''    RectF inner = {a->box.x + px(app, 2), a->box.y + px(app, 4), a->box.w - px(app, 4),
                   field_height(app, area) - px(app, 4)};''')
    old = '''    gfx_rect_styled(r, a->box, g_theme.background, px(app, 4), MAX(1, px(app, 1)),
                    typing ? g_theme.cursor : g_theme.panel_border);'''
    assert s.count(old) == 1
    s = s.replace(old, '''    gfx_rect_styled(r, a->box, g_theme.background, px(app, 6), MAX(1, px(app, 1)),
                    typing ? g_theme.accent : g_theme.panel_border);''')
    s = s.replace('S("Message (Enter sends)")', 'S("Message the agent \\xe2\\x80\\x94 Enter sends")')

    helpers = r'''// A control without a frame, as in Zed: its text, a light fill under the mouse.
static f32 flat_width(App *app, const char *label) {
    return text_width(app->fonts, str_from_cstr(label)) + 2 * px(app, 6);
}

static void flat_button(App *app, RectF box, const char *label, Color color) {
    FontMetrics m = fontset_metrics(app->fonts);
    if (rect_contains(box, app->assist.mouse_x, app->assist.mouse_y))
        gfx_rect_styled(app->renderer, box, g_theme.line_highlight, px(app, 4), 0,
                        g_theme.line_highlight);
    draw_text(app->renderer, app->fonts, str_from_cstr(label), box.x + px(app, 6),
              box.y + roundf((box.h - m.line_height) * 0.5f) + m.baseline, color, box.x,
              box.x + box.w - px(app, 2));
}

// The height of the text in the field, above its row of controls.
static f32 field_height(App *app, RectF area) {
    return roundf(MIN(px(app, 72), area.h * 0.25f));
}

static f32 a_box_left(RectF area, f32 pad, App *app) {
    return area.x + pad + px(app, 4);
}

void agent_panel_draw('''
    s = s.replace('void agent_panel_draw(', helpers, 1)

    old = '''    } else if (option_at(a, x, y) >= 0) {'''
    assert s.count(old) == 1
    s = s.replace(old, '''    } else if (rect_contains(a->model_button, x, y)) {
        choose_what(app, CHOOSE_MODEL);
    } else if (option_at(a, x, y) >= 0) {''')
    old = '''    } else if (rect_contains(a->chooser, x, y)) {
        choose(app);'''
    assert s.count(old) == 1
    s = s.replace(old, '''    } else if (rect_contains(a->chooser, x, y)) {
        choose_what(app, CHOOSE_AGENT);''')

    # The header shows the agent alone now; the model is under the field.
    cs = s.index("// The chooser's text: the agent, and its model when it says which.\n")
    ce = s.index("\n}\n", cs) + 3
    s = s[:cs] + s[ce:].lstrip("\n")

open(p, 'w').write(s)
