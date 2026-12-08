#!/usr/bin/env python3
# One-off, idempotent: several agent threads at once in the agent panel.
import sys

root = sys.argv[1] if len(sys.argv) > 1 else '.'


def patch(path, edits):
    p = f'{root}/{path}'
    s = open(p).read()
    for a, b in edits:
        if b in s:
            continue
        assert s.count(a) == 1, (path, a[:80])
        s = s.replace(a, b)
    open(p, 'w').write(s)


patch('src/app/app.h', [
    ('    AGENT_NEW_THREAD,\n    AGENT_SEND,\n',
     '    AGENT_NEW_THREAD,\n    AGENT_CLOSE_THREAD,\n    AGENT_NEXT_THREAD,\n    AGENT_SEND,\n'),
])

patch('src/app/workspace.c', [
    ('    {"agent-new-thread", act_agent, AGENT_NEW_THREAD, 0},\n',
     '    {"agent-new-thread", act_agent, AGENT_NEW_THREAD, 0},\n'
     '    {"agent-close-thread", act_agent, AGENT_CLOSE_THREAD, 0},\n'
     '    {"agent-next-thread", act_agent, AGENT_NEXT_THREAD, 0},\n'),
])

A = 'src/app/agent.c'
patch(A, [
    # --- types ---
    ('#define MAX_ATTACHED KB(64)\n',
     '#define MAX_ATTACHED KB(64)\n#define MAX_THREADS 8\n'),
    ('typedef struct Agent Agent;\nstruct Agent {\n',
     '''// A thread kept aside while another is shown; it goes on working.
typedef struct Slot {
    int chosen;
    char model[128], config_model[128];
    AiAgent *thread;
    AiConfig *thread_config;
    AcpAgent *acp;
    f64 scroll;
    bool follow;
    u64 seen_revision;
} Slot;

typedef struct Agent Agent;
struct Agent {
'''),
    ('    AiAgent *thread;\n    AcpAgent *acp;\n    u64 asked;',
     '    AiAgent *thread;\n'
     '    AiConfig *thread_config; // what `thread` was made with: its own, as each thread keeps its model\n'
     '    AcpAgent *acp;\n    u64 asked;'),
    ('    int hovered; // the control under the pointer, to light it up\n',
     '''    int hovered; // the control under the pointer, to light it up
    // The threads. The one shown lives in the fields above; slots[current] is
    // only filled while another one is shown.
    Slot slots[MAX_THREADS];
    u32 slot_count, current;
    RectF slot_tabs[MAX_THREADS];
    u32 tabs_shown;
'''),
    # --- end_thread frees the thread's own config ---
    ('''    ai_agent_free(a->thread);
    a->thread = NULL;
    acp_stop(a->acp);
    a->acp = NULL;
    a->asked = 0;''',
     '''    ai_agent_free(a->thread);
    a->thread = NULL;
    if (a->thread_config) {
        ai_config_free(a->thread_config);
        free(a->thread_config);
        a->thread_config = NULL;
    }
    acp_stop(a->acp);
    a->acp = NULL;
    a->asked = 0;'''),
    # --- servers stop for every thread ---
    ('''    if (a->thread) ai_agent_stop(a->thread); // a call of theirs may be under way
    if (a->thread) ai_agent_set_mcp(a->thread, a->servers, 0);
''',
     '''    if (a->thread) ai_agent_stop(a->thread); // a call of theirs may be under way
    if (a->thread) ai_agent_set_mcp(a->thread, a->servers, 0);
    for (u32 i = 0; i < a->slot_count; i++) {
        if (i == a->current || !a->slots[i].thread) continue;
        ai_agent_stop(a->slots[i].thread);
        ai_agent_set_mcp(a->slots[i].thread, a->servers, 0);
    }
'''),
    ('''        if (a->thread) ai_agent_set_mcp(a->thread, a->servers, a->server_count);
    }
    free(a->server_config);''',
     '''        if (a->thread) ai_agent_set_mcp(a->thread, a->servers, a->server_count);
        for (u32 i = 0; i < a->slot_count; i++)
            if (i != a->current && a->slots[i].thread)
                ai_agent_set_mcp(a->slots[i].thread, a->servers, a->server_count);
    }
    free(a->server_config);'''),
    # --- other agents go when the list of agents changes ---
    ('''        if (a->chosen >= 0) {
            end_thread(app);
            a->chosen = -1;
        }
        free_externals(a);''',
     '''        if (a->chosen >= 0) {
            end_thread(app);
            a->chosen = -1;
        }
        for (u32 i = 0; i < a->slot_count; i++) {
            Slot *s = &a->slots[i];
            if (i == a->current || s->chosen < 0) continue;
            acp_stop(s->acp);
            s->acp = NULL;
            s->chosen = -1;
        }
        free_externals(a);'''),
    # --- init / shutdown ---
    ('    a->chosen = -1;\n    a->follow = true;\n    a->env = (ToolEnv){',
     '    a->chosen = -1;\n    a->follow = true;\n    a->slot_count = 1;\n    a->env = (ToolEnv){'),
    ('''    end_thread(app);
    stop_servers(app);
    free_externals(a);
    free(a->server_config);''',
     '''    end_thread(app);
    for (u32 i = 0; i < a->slot_count; i++)
        if (i != a->current) slot_free(&a->slots[i]);
    stop_servers(app);
    free_externals(a);
    free(a->server_config);'''),
    # slot_free must come before agent_shutdown: put it after end_thread
    ('''static void stop_servers(App *app) {''',
     '''static void slot_free(Slot *s) {
    ai_agent_free(s->thread);
    s->thread = NULL;
    if (s->thread_config) {
        ai_config_free(s->thread_config);
        free(s->thread_config);
        s->thread_config = NULL;
    }
    acp_stop(s->acp);
    s->acp = NULL;
}

static void stop_servers(App *app) {'''),
    # --- the thread of the settings' model gets its own config ---
    ('''            if (!a->thread) {
                a->thread = ai_agent_new(&a->config, &a->env, wake, app);''',
     '''            if (!a->thread) {
                // Its own copy: another thread may use another model.
                a->thread_config = malloc(sizeof *a->thread_config);
                ASSERT(a->thread_config);
                *a->thread_config = a->config;
                a->thread_config->api_key = a->config.api_key ? strdup(a->config.api_key) : NULL;
                a->thread = ai_agent_new(a->thread_config, &a->env, wake, app);'''),
])

# --- the threads themselves, after agent_name ---
patch(A, [
    ('''static const char *installing(const Agent *a);
''',
     '''static const char *installing(const Agent *a);

// --- threads -----------------------------------------------------------------------------------

// The thread shown, as a slot.
static Slot live(const Agent *a) {
    Slot s = {.chosen = a->chosen, .thread = a->thread, .thread_config = a->thread_config,
              .acp = a->acp, .scroll = a->scroll, .follow = a->follow};
    snprintf(s.model, sizeof s.model, "%s", a->model);
    snprintf(s.config_model, sizeof s.config_model, "%s", a->config.model);
    return s;
}

static Slot slot_at(const Agent *a, u32 k) {
    return k == a->current ? live(a) : a->slots[k];
}

static const Transcript *slot_transcript(const Slot *s) {
    if (s->chosen >= 0) return s->acp ? acp_transcript(s->acp) : NULL;
    return s->thread ? ai_agent_transcript(s->thread) : NULL;
}

static bool slot_busy(const Slot *s) {
    if (s->chosen >= 0) return s->acp && acp_state(s->acp) == ACP_WORKING;
    return s->thread && ai_agent_busy(s->thread);
}

static bool slot_asking(const Slot *s) {
    const AcpQuestion *q = s->chosen >= 0 && s->acp ? acp_question(s->acp) : NULL;
    return q && q->request;
}

// What a thread is called: the start of its first message, or what it talks to.
static void slot_title(const Agent *a, const Slot *s, char *out, usize cap) {
    const Transcript *t = slot_transcript(s);
    for (usize i = 0; t && i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        if (n->kind != NOTE_USER || !n->text.len) continue;
        usize len = 0, max = MIN(cap - 1, 28);
        while (len < n->text.len && len < max && n->text.items[len] != '\\n') len++;
        while (len < n->text.len && len > 0 && !utf8_is_boundary(n->text.items[len])) len--;
        snprintf(out, cap, "%.*s%s", (int)len, (const char *)n->text.items,
                 len < n->text.len && n->text.items[len] != '\\n' ? "\\xe2\\x80\\xa6" : "");
        return;
    }
    snprintf(out, cap, "%s", s->chosen >= 0 ? a->externals[s->chosen].name : "New Thread");
}

static void slot_load(App *app, u32 k) {
    Agent *a = app->agent;
    Slot s = a->slots[k];
    a->slots[k] = (Slot){0};
    a->current = k;
    a->chosen = s.chosen;
    a->thread = s.thread;
    a->thread_config = s.thread_config;
    a->acp = s.acp;
    a->scroll = s.scroll;
    a->follow = s.follow;
    snprintf(a->model, sizeof a->model, "%s", s.model);
    snprintf(a->config.model, sizeof a->config.model, "%s", s.config_model);
    a->asked = 0;
    a->asking = false;
    a->rows_of = NULL;
    a->seen = NULL;
    array_clear(&a->rows);
    app->dirty = true;
}

static void slot_switch(App *app, u32 k) {
    Agent *a = app->agent;
    if (k >= a->slot_count || k == a->current) return;
    if (a->asking && app->picker.open) picker_close(app);
    a->slots[a->current] = live(a);
    slot_load(app, k);
}

static void start_external(App *app);
static void clear_input(Agent *a);

// A new thread with what the one shown talks to; the others go on.
static void slot_new(App *app) {
    Agent *a = app->agent;
    if (a->slot_count >= MAX_THREADS) {
        app_set_status(app, "at most %d threads: close one first", MAX_THREADS);
        return;
    }
    Slot s = live(a);
    a->slots[a->current] = s;
    u32 k = a->slot_count++;
    a->slots[k] = (Slot){.chosen = s.chosen, .follow = true};
    snprintf(a->slots[k].model, sizeof a->slots[k].model, "%s", s.model);
    snprintf(a->slots[k].config_model, sizeof a->slots[k].config_model, "%s", s.config_model);
    slot_load(app, k);
    if (a->chosen >= 0) start_external(app);
}

static void slot_close(App *app, u32 k) {
    Agent *a = app->agent;
    if (k >= a->slot_count) return;
    if (k == a->current) end_thread(app);
    else slot_free(&a->slots[k]);
    if (a->slot_count == 1) return; // the last one stays, empty
    Slot keep = live(a);
    bool was_current = k == a->current;
    memmove(&a->slots[k], &a->slots[k + 1], (a->slot_count - k - 1) * sizeof(Slot));
    a->slot_count--;
    a->slots[a->slot_count] = (Slot){0};
    if (was_current) {
        slot_load(app, MIN(k, a->slot_count - 1));
    } else {
        if (k < a->current) a->current--;
        a->slots[a->current] = (Slot){0};
        (void)keep;
    }
    app->dirty = true;
}

// The threads not shown go on: their answers come in, their tools run.
static void slots_tick(App *app) {
    Agent *a = app->agent;
    for (u32 i = 0; i < a->slot_count; i++) {
        Slot *s = &a->slots[i];
        if (i == a->current) continue;
        if (s->thread) ai_agent_poll(s->thread);
        if (s->acp) acp_poll(s->acp);
        const Transcript *t = slot_transcript(s);
        u64 rev = t ? t->revision : 0;
        if (rev != s->seen_revision) {
            s->seen_revision = rev;
            app->dirty = true;
        }
        if (s->thread && ai_agent_waiting(s->thread)) app->dirty = true;
    }
}
'''),
    # tick
    ('''    if (a->acp) acp_poll(a->acp);
    permission_tick(app);''',
     '''    if (a->acp) acp_poll(a->acp);
    slots_tick(app);
    permission_tick(app);'''),
    # actions
    ('''    case AGENT_NEW_THREAD:
        end_thread(app);
        clear_input(a);
        if (a->chosen >= 0) start_external(app);
        app_set_status(app, a->changes.len ? "a new thread; the proposed changes stay to review"
                                           : "a new thread");
        break;''',
     '''    case AGENT_NEW_THREAD:
        // The thread shown goes on in the background, as in Zed; an empty one
        // is simply used.
        if (transcript(a) && transcript(a)->notes.len) {
            slot_new(app);
        } else {
            end_thread(app);
            if (a->chosen >= 0) start_external(app);
        }
        app_show_side(app, SIDE_AGENT);
        app->focus = FOCUS_AGENT;
        app_set_status(app, a->changes.len ? "a new thread; the proposed changes stay to review"
                                           : "a new thread");
        break;
    case AGENT_CLOSE_THREAD:
        slot_close(app, a->current);
        break;
    case AGENT_NEXT_THREAD:
        slot_switch(app, (a->current + 1) % a->slot_count);
        break;'''),
    # context menu
    ('''        {"New Thread", "agent-new-thread"},
        {"Stop", "agent-stop"},''',
     '''        {"New Thread", "agent-new-thread"},
        {"Next Thread", "agent-next-thread"},
        {"Close Thread", "agent-close-thread"},
        {"Stop", "agent-stop"},'''),
])

# --- the panel: + and Stop, a strip of threads, an attach button ---
patch(A, [
    ('''    Slot keep = live(a);
    bool was_current''', '''    bool was_current'''),
    ('''        a->slots[a->current] = (Slot){0};
        (void)keep;
''', '''        a->slots[a->current] = (Slot){0};
'''),
    ('    RectF model_button;                    // the model, at the right of them\n',
     '    RectF model_button;                    // the model, at the right of them\n'
     '    RectF stop_button, attach_button;\n'),
    ('''    const char *top_label = is_busy ? "Stop" : "+";
    f32 top_w = flat_width(app, top_label);
    a->top_button = (RectF){area.x + area.w - px(app, 6) - top_w, head_y, top_w, small_h};
    f32 head_w = MIN(flat_width(app, head), a->top_button.x - gap - area.x - px(app, 4));
    a->chooser = (RectF){area.x + px(app, 4), head_y, head_w, small_h};
    flat_button(app, a->chooser, head, g_theme.text);
    flat_button(app, a->top_button, top_label, is_busy ? g_theme.bad : g_theme.dim);
    gfx_rect(r, (RectF){area.x, area.y + head_h, area.w, MAX(1, px(app, 1))}, g_theme.panel_border);
''', '''    // + always makes another thread, even while this one works; Stop beside it then.
    f32 top_w = flat_width(app, "+");
    a->top_button = (RectF){area.x + area.w - px(app, 6) - top_w, head_y, top_w, small_h};
    a->stop_button = (RectF){0};
    f32 right_edge = a->top_button.x;
    if (is_busy) {
        f32 w = flat_width(app, "Stop");
        a->stop_button = (RectF){right_edge - w, head_y, w, small_h};
        right_edge -= w;
    }
    f32 head_w = MIN(flat_width(app, head), right_edge - gap - area.x - px(app, 4));
    a->chooser = (RectF){area.x + px(app, 4), head_y, head_w, small_h};
    flat_button(app, a->chooser, head, g_theme.text);
    flat_button(app, a->top_button, "+", g_theme.dim);
    if (is_busy) flat_button(app, a->stop_button, "Stop", g_theme.bad);
    gfx_rect(r, (RectF){area.x, area.y + head_h, area.w, MAX(1, px(app, 1))}, g_theme.panel_border);

    // The threads, when there is more than one: a tab each, the one shown lit,
    // a dot on those at work and a ? on those waiting for an answer.
    a->tabs_shown = 0;
    if (a->slot_count > 1) {
        f32 ty = area.y + head_h + px(app, 3), tx = area.x + px(app, 4);
        f32 room = area.w - px(app, 8), each = MAX(room / (f32)a->slot_count, px(app, 48));
        for (u32 k = 0; k < a->slot_count; k++) {
            Slot s = slot_at(a, k);
            char title[96], label[120];
            slot_title(a, &s, title, sizeof title);
            snprintf(label, sizeof label, "%s%s", slot_asking(&s) ? "? " : slot_busy(&s) ? "\\xe2\\x80\\xa2 " : "",
                     title);
            f32 w = MIN(flat_width(app, label) + px(app, 16), each);
            if (tx + w > area.x + area.w - px(app, 4)) break;
            RectF b = {tx, ty, w, small_h};
            a->slot_tabs[k] = b;
            a->tabs_shown = k + 1;
            bool now = k == a->current;
            if (now)
                gfx_rect_styled(r, b, g_theme.line_highlight, px(app, 4), 0, g_theme.line_highlight);
            gfx_clip(r, &(RectF){b.x, b.y, b.w - px(app, 16), b.h});
            flat_button(app, b, label,
                        slot_asking(&s) ? g_theme.warn : now ? g_theme.text : g_theme.dim);
            gfx_clip(r, NULL);
            // The cross that closes it, at its right end.
            f32 cx = b.x + b.w - px(app, 11), cy = b.y + b.h * 0.5f, d = px(app, 3.5f);
            bool over = rect_contains(b, app->assist.mouse_x, app->assist.mouse_y);
            if (now || over) {
                Color c = g_theme.dim;
                for (int i = -3; i <= 3; i++) {
                    f32 o = d * (f32)i / 3.0f, t = MAX(1, px(app, 1));
                    gfx_rect(r, (RectF){roundf(cx + o), roundf(cy + o), t, t}, c);
                    gfx_rect(r, (RectF){roundf(cx + o), roundf(cy - o), t, t}, c);
                }
            }
            tx += w + px(app, 2);
        }
        head_h += small_h + px(app, 6);
        gfx_rect(r, (RectF){area.x, area.y + head_h, area.w, MAX(1, px(app, 1))}, g_theme.panel_border);
    }
'''),
    # attach button: first of the left controls
    ('''    u32 model_index = count;
    if (model) {
        snprintf(labels[count], sizeof labels[count], "%s \\xe2\\x8c\\x84", model);
        right[count++] = true;
    }
''', '''    u32 model_index = count;
    if (model) {
        snprintf(labels[count], sizeof labels[count], "%s \\xe2\\x8c\\x84", model);
        right[count++] = true;
    }
    // A file to send with the message, as Zed's @.
    u32 attach_index = count;
    snprintf(labels[count], sizeof labels[count], "@");
    right[count++] = false;
    a->attach_button = (RectF){0};
'''),
    ('''    u32 order[ACP_MAX_OPTIONS + 1], n = 0, rows = 1;
    for (u32 i = 0; i < count; i++)
        if (!right[i]) order[n++] = i;''', '''    u32 order[ACP_MAX_OPTIONS + 2], n = 0, rows = 1;
    order[n++] = attach_index;
    for (u32 i = 0; i < count; i++)
        if (!right[i] && i != attach_index) order[n++] = i;'''),
    ('''        if (model && i == model_index) {
            a->model_button = b;
            flat_button(app, b, labels[i], g_theme.text);
        } else {''', '''        if (model && i == model_index) {
            a->model_button = b;
            flat_button(app, b, labels[i], g_theme.text);
        } else if (i == attach_index) {
            a->attach_button = b;
            flat_button(app, b, labels[i], g_theme.dim);
        } else {'''),
    ('''    if (rect_contains(a->top_button, x, y)) {
        act_agent(app, busy(a) ? AGENT_STOP : AGENT_NEW_THREAD, 0);
    } else if''', '''    int tab = -1;
    for (u32 k = 0; k < a->tabs_shown; k++)
        if (rect_contains(a->slot_tabs[k], x, y)) tab = (int)k;
    if (tab >= 0) {
        RectF b = a->slot_tabs[tab];
        if (x > b.x + b.w - px(app, 18) || ev->button == 2)
            slot_close(app, (u32)tab);
        else
            slot_switch(app, (u32)tab);
    } else if (rect_contains(a->top_button, x, y)) {
        act_agent(app, AGENT_NEW_THREAD, 0);
    } else if (rect_contains(a->stop_button, x, y)) {
        act_agent(app, AGENT_STOP, 0);
    } else if (rect_contains(a->attach_button, x, y)) {
        app_run_action(app, "agent-add-file");
    } else if'''),
])
