// Edit predictions: the front end of src/predict. It tells the engine what was typed, shows
// the change the engine has ready (ghost text for an insertion within a line, a box beside
// the lines for anything else, a hint at the edge of the view when it is out of sight),
// applies it on Tab as one undo step, and draws the model's numbers in the status bar.
#include "app/app.h"
#include "predict/predict.h"
#include "platform/os.h"
#include "predict/server.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILE_BYTES MB(10)
#define BOX_LINES 12
#define SLOW_MEDIAN_MS 1500
#define SLOW_AFTER 20

// A document as it was when its edits were last passed on.
typedef struct Seen {
    OpenDoc *od;
    const Buffer *buf;
    Rope last;
    usize edits, ops;
    bool not_typing; // its next edits are a reload or a formatter's
    char *path;
} Seen;

// What the person chose from the menus, kept in <data>/predict/state.json. A choice holds
// for as long as the settings say what they said when it was made.
typedef struct Choice {
    bool has_enabled, enabled_over, enabled;
    char model_over[48], model[48];
    bool offered;
} Choice;

typedef struct Predict Predict;

struct Predict {
    PredictSettings file;   // what the settings say
    PredictSettings active; // what runs: the same, with the person's choices
    Choice choice;
    Predictor *engine;
    PredictServer *server;
    PredictSetup setup;
    bool configured;
    Array(Seen) seen;
    // The change on screen.
    Tab *tab;
    bool visible;
    u32 start, end, cursor;
    usize edits; // of the tab's text when the change was read: the offsets hold for that text
    char *text;
    PredictLayout layout; // how it is shown; its strings are parts of `text`
    Tab *rows_tab;        // the tab whose view leaves rows for the layout's lines
    Tab *inlay_tab;
    u32 inlay_at;
    char *inlay_text;
    bool alt;
    char status[2][160]; // full and narrow
    PredictStatusTone tone;
    u64 wake_ms;
    u32 pending; // what the open question is about
};

enum { ASK_NOTHING, ASK_TURN_ON, ASK_DELETE, ASK_SWEEP };

static void wake_window(void *user) {
    platform_wake();
}

static char *data_dir(Arena *arena) {
    return str_cstr(arena, config_data_dir(arena));
}

// --- the person's choices ------------------------------------------------------------------

static char *choice_path(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%s/predict/state.json", data_dir(arena)));
}

static void choice_load(Choice *c) {
    *c = (Choice){0};
    ArenaMark scratch = scratch_begin(NULL);
    Str json;
    const JsonValue *v = os_read_file(scratch.arena, choice_path(scratch.arena), &json)
                             ? json_parse(scratch.arena, json, NULL)
                             : NULL;
    if (v && v->type == JSON_OBJECT) {
        const JsonValue *enabled = json_get(v, "enabled");
        c->has_enabled = enabled && enabled->type == JSON_BOOL;
        c->enabled = json_bool(enabled, false);
        c->enabled_over = json_bool(json_get(v, "enabled_over"), false);
        Str model = json_str(json_get(v, "model"), S(""));
        Str over = json_str(json_get(v, "model_over"), S(""));
        snprintf(c->model, sizeof c->model, "%.*s", STR_ARG(model));
        snprintf(c->model_over, sizeof c->model_over, "%.*s", STR_ARG(over));
        c->offered = json_bool(json_get(v, "offered"), false);
    }
    scratch_end(scratch);
}

static void choice_save(App *app, const Choice *c) {
    ArenaMark scratch = scratch_begin(NULL);
    char *dir = data_dir(scratch.arena);
    os_make_dir(dir);
    os_make_dir(str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/predict", dir)));
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    if (c->has_enabled) {
        json_key(&w, "enabled");
        json_write_bool(&w, c->enabled);
        json_key(&w, "enabled_over");
        json_write_bool(&w, c->enabled_over);
    }
    if (c->model[0]) {
        json_key(&w, "model");
        json_write_str(&w, str_from_cstr(c->model));
        json_key(&w, "model_over");
        json_write_str(&w, str_from_cstr(c->model_over));
    }
    json_key(&w, "offered");
    json_write_bool(&w, c->offered);
    json_end_object(&w);
    wye_keep(app->wye, choice_path(scratch.arena), (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}

// The settings with the choices that still apply. The lists stay the file's.
static PredictSettings effective(const Predict *p) {
    PredictSettings s = p->file;
    const Choice *c = &p->choice;
    if (c->has_enabled && c->enabled_over == p->file.enabled && !p->file.error[0])
        s.enabled = c->enabled;
    if (c->model[0] && !strcmp(c->model_over, p->file.model) &&
        predict_model_find(str_from_cstr(c->model)))
        snprintf(s.model, sizeof s.model, "%s", c->model);
    return s;
}

// --- starting and stopping -----------------------------------------------------------------

static void drop_ghost(App *app);

static void stop(App *app) {
    Predict *p = app->predict;
    drop_ghost(app);
    p->visible = false;
    predictor_configure(p->engine, NULL);
    p->configured = false;
    if (p->server) predict_server_stop(p->server);
    p->server = NULL;
    p->setup = (PredictSetup){0};
    for (usize i = 0; i < p->seen.len; i++) {
        rope_free(&p->seen.items[i].last);
        free(p->seen.items[i].path);
    }
    array_clear(&p->seen);
}

static void start(App *app) {
    Predict *p = app->predict;
    if (!p->active.enabled) return;
    if (p->active.error[0]) {
        p->setup.state = PREDICT_SETUP_FAILED;
        snprintf(p->setup.name, sizeof p->setup.name, "edit predictions");
        snprintf(p->setup.message, sizeof p->setup.message, "%s", p->active.error);
        app_set_status(app, "edit_predictions: %s", p->active.error);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    PredictServerOptions o = {.data_dir = data_dir(scratch.arena),
                              .settings = &p->active,
                              .wake = wake_window,
                              .user = app};
    p->server = predict_server_start(&o);
    scratch_end(scratch);
}

// Brings what runs in line with the settings and the choices.
static void apply(App *app, bool restart) {
    Predict *p = app->predict;
    PredictSettings next = effective(p);
    bool same = predict_settings_same(&next, &p->active);
    p->active = next;
    if (same && !restart) return;
    stop(app);
    start(app);
    app->dirty = true;
}

void predict_init(App *app) {
    Predict *p = calloc(1, sizeof *p);
    ASSERT(p);
    app->predict = p;
    p->engine = predictor_new(wake_window, app);
    predict_settings_parse(NULL, &p->file);
    p->active = p->file;
    choice_load(&p->choice);
}

void predict_shutdown(App *app) {
    Predict *p = app->predict;
    if (!p) return;
    stop(app);
    predictor_free(p->engine);
    predict_settings_free(&p->file);
    array_free(&p->seen);
    free(p->text);
    free(p->inlay_text);
    free(p);
    app->predict = NULL;
}

// Only the person's own settings turn this on: a project cannot.
void predict_configure(App *app, const JsonValue *settings) {
    Predict *p = app->predict;
    if (!p) return;
    PredictSettings next;
    predict_settings_parse(json_get(settings, "edit_predictions"), &next);
    PredictSettings old = p->file;
    p->file = next;
    PredictSettings now = effective(p);
    bool same = predict_settings_same(&now, &p->active);
    p->active = now;
    predict_settings_free(&old);
    if (same) return;
    stop(app);
    start(app);
    app->dirty = true;
}

// --- what is typed -------------------------------------------------------------------------

static Seen *seen_of(Predict *p, OpenDoc *od) {
    for (usize i = 0; i < p->seen.len; i++)
        if (p->seen.items[i].od == od) return &p->seen.items[i];
    return NULL;
}

static Str doc_path(App *app, const OpenDoc *od, Arena *arena) {
    return app_display_path(app, od, arena);
}

static bool doc_allowed(App *app, const OpenDoc *od, Arena *arena) {
    Predict *p = app->predict;
    if (od->multi || od->title) return false;
    if (rope_len(buf_text(od->doc->buf)) > MAX_FILE_BYTES) return false;
    const Language *lang = app_doc_language(app, od);
    Str path = od->path ? str_from_cstr(od->path) : doc_path(app, od, arena);
    return predict_settings_allow(&p->active, lang ? language_name(lang) : S(""), path);
}

void predict_not_typing(App *app, OpenDoc *od) {
    Predict *p = app->predict;
    Seen *s = p ? seen_of(p, od) : NULL;
    if (s) s->not_typing = true;
}

static bool doc_is_open(const App *app, const OpenDoc *od) {
    for (usize i = 0; i < app->docs.len; i++)
        if (app->docs.items[i] == od) return true;
    return false;
}

// Passes the edits made since the last loop on to the engine: the person's as typing,
// everyone else's as an interruption.
static void follow_edits(App *app, u64 now_ms) {
    Predict *p = app->predict;
    ArenaMark scratch = scratch_begin(NULL);
    for (usize i = 0; i < p->seen.len;) {
        Seen *s = &p->seen.items[i];
        if (doc_is_open(app, s->od) && s->od->doc->buf == s->buf) {
            i++;
            continue;
        }
        predictor_closed(p->engine, s->od, str_from_cstr(s->path));
        rope_free(&s->last);
        free(s->path);
        *s = p->seen.items[p->seen.len - 1];
        p->seen.len--;
    }
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->multi || od->title) continue;
        const Buffer *buf = od->doc->buf;
        Seen *s = seen_of(p, od);
        if (!s) {
            Seen fresh = {.od = od,
                          .buf = buf,
                          .last = rope_clone(buf_text(buf)),
                          .edits = buf_text_edit_count(buf),
                          .ops = buf_op_count(buf)};
            fresh.path = str_cstr(scratch.arena, doc_path(app, od, scratch.arena));
            fresh.path = strdup(fresh.path);
            array_push(&p->seen, fresh);
            continue;
        }
        usize edits = buf_text_edit_count(buf), ops = buf_op_count(buf);
        if (edits == s->edits) {
            s->ops = ops;
            continue;
        }
        bool typing = !s->not_typing && doc_allowed(app, od, scratch.arena);
        for (usize k = s->ops; typing && k < ops; k++) {
            const Operation *op = buf_op(buf, k);
            if (op->kind != OP_SELECTIONS && op->id.replica != buf_replica(buf)) typing = false;
        }
        if (typing) {
            usize count;
            const TextEdit *log = buf_text_edits(buf, s->edits, &count);
            u32 first = UINT32_MAX, last = 0;
            for (usize k = 0; k < count; k++) {
                first = MIN(first, log[k].row);
                last = MAX(last, log[k].row + log[k].new_lines);
            }
            Tab *t = app_text_tab(app);
            PredictDoc doc = {.id = od,
                              .path = doc_path(app, od, scratch.arena),
                              .buf = buf,
                              .cursor = t && t->od == od ? sel_head(editor_primary(t->ed))
                                                         : rope_line_start(buf_text(buf), last)};
            if (count) predictor_edited(p->engine, &doc, &s->last, first, last, now_ms);
        } else {
            predictor_interrupted(p->engine);
        }
        rope_free(&s->last);
        s->last = rope_clone(buf_text(buf));
        s->edits = edits;
        s->ops = ops;
        s->not_typing = false;
    }
    scratch_end(scratch);
}

// The tab that may be predicted in, with the engine's view of it.
static Tab *predict_tab(App *app, Arena *arena, PredictDoc *doc) {
    Predict *p = app->predict;
    if (!p->configured || app->win->focus != FOCUS_EDITOR || app->win->picker.open ||
        app->win->ctx.open)
        return NULL;
    Tab *t = app_text_tab(app);
    if (!t || t->kind != TAB_TEXT || t->view.composing[0] || editor_sel_count(t->ed) != 1)
        return NULL;
    SelRange sel = editor_primary(t->ed);
    if (sel.start != sel.end || !doc_allowed(app, t->od, arena)) return NULL;
    *doc = (PredictDoc){.id = t->od,
                        .path = doc_path(app, t->od, arena),
                        .buf = t->od->doc->buf,
                        .cursor = sel_head(sel)};
    return t;
}

// --- what is shown -------------------------------------------------------------------------

static bool tab_alive(App *app, Tab *t) {
    return app_tab_open(app, t, false);
}

static void drop_inlay(App *app) {
    Predict *p = app->predict;
    if (!p->inlay_text) return;
    if (tab_alive(app, p->inlay_tab) && p->inlay_tab->kind == TAB_TEXT)
        dmap_set_inlays_of(editor_display(p->inlay_tab->ed), DMAP_INLAYS_PREDICTION, NULL, 0);
    free(p->inlay_text);
    p->inlay_text = NULL;
    p->inlay_tab = NULL;
    app->dirty = true;
}

static void set_inlay(App *app, Tab *t, u32 at, Str text) {
    Predict *p = app->predict;
    if (p->inlay_text && p->inlay_tab == t && p->inlay_at == at &&
        str_eq(str_from_cstr(p->inlay_text), text))
        return;
    drop_inlay(app);
    InlaySpec in = {at, text};
    dmap_set_inlays_of(editor_display(t->ed), DMAP_INLAYS_PREDICTION, &in, 1);
    p->inlay_tab = t;
    p->inlay_at = at;
    p->inlay_text = strndup(text.ptr, text.len);
    ASSERT(p->inlay_text);
    app->dirty = true;
}

// The rows a view leaves for ghost lines: `count` of them at `offset`, or none.
static void set_ghost_rows(App *app, Tab *t, u32 offset, u32 count, bool above) {
    Predict *p = app->predict;
    if (p->rows_tab && p->rows_tab != t && tab_alive(app, p->rows_tab))
        p->rows_tab->view.ghost_rows = 0;
    p->rows_tab = count ? t : NULL;
    if (!t) return;
    t->view.ghost_rows = count;
    t->view.ghost_offset = offset;
    t->view.ghost_above = above;
}

static void drop_ghost(App *app) {
    drop_inlay(app);
    set_ghost_rows(app, app->predict->rows_tab, 0, 0, false);
}

// Reads the change to show from the engine. True when the screen has to follow.
static bool refresh_shown(App *app, Tab *t, const PredictDoc *doc) {
    Predict *p = app->predict;
    PredictShown shown;
    bool was = p->visible;
    // Asked even when hidden: this is also how the engine learns the text moved on.
    bool has = t && predictor_shown(p->engine, doc, &shown);
    bool hidden = app->assist.menu.open || (p->active.subtle && !p->alt);
    if (!has || hidden) {
        p->visible = false;
        drop_ghost(app);
        return was;
    }
    p->edits = buf_text_edit_count(doc->buf);
    bool same = was && p->tab == t && p->start == shown.start && p->end == shown.end && p->text &&
                strlen(p->text) == shown.text.len &&
                !memcmp(p->text, shown.text.ptr, shown.text.len);
    if (same) return false;
    free(p->text);
    p->text = malloc(shown.text.len + 1);
    ASSERT(p->text);
    memcpy(p->text, shown.text.ptr, shown.text.len);
    p->text[shown.text.len] = 0;
    p->tab = t;
    p->start = shown.start;
    p->end = shown.end;
    p->cursor = shown.cursor;
    p->visible = true;
    p->layout = predict_layout(buf_text(doc->buf), p->start, p->end, str_from_cstr(p->text));
    if (p->layout.on_line.len)
        set_inlay(app, t, p->start, p->layout.on_line);
    else
        drop_inlay(app);
    set_ghost_rows(app, t, p->start, p->layout.line_count, p->layout.above);
    return true;
}

static void offer_sweep(App *app);

void predict_tick(App *app) {
    Predict *p = app->predict;
    if (!p) return;
    u64 now_ms = app->now_ns / 1000000;
    p->wake_ms = 0;
    if (p->server) {
        PredictConfig config;
        PredictSetupState before = p->setup.state;
        u32 percent = p->setup.percent;
        predict_server_poll(p->server, &p->setup, &config);
        if (p->setup.state != before || p->setup.percent != percent) app->dirty = true;
        if (p->setup.state == PREDICT_SETUP_READY && !p->configured) {
            predictor_configure(p->engine, &config);
            p->configured = true;
        } else if (p->setup.state != PREDICT_SETUP_READY && p->configured) {
            predictor_configure(p->engine, NULL);
            p->configured = false;
        }
        if (p->setup.state == PREDICT_SETUP_FAILED && before != PREDICT_SETUP_FAILED)
            app_set_status(app, "edit predictions: %s", p->setup.message);
    }
    if (!p->active.enabled || p->active.error[0]) return;
    char why[160];
    if (predictor_take_unreachable(p->engine, why, sizeof why)) {
        if (p->server) predict_server_unreachable(p->server);
        app_set_status(app, "edit predictions: %s", why);
    }
    follow_edits(app, now_ms);
    ArenaMark scratch = scratch_begin(NULL);
    PredictDoc doc;
    Tab *t = predict_tab(app, scratch.arena, &doc);
    if (predictor_poll(p->engine, t ? &doc : NULL, now_ms)) app->dirty = true;
    if (refresh_shown(app, t, &doc)) app->dirty = true;
    scratch_end(scratch);

    // The status bar is drawn again only when its text changes.
    char full[160], narrow[160];
    PredictStatusTone tone = predict_status(p->engine, &p->setup, now_ms, false, full, sizeof full);
    predict_status(p->engine, &p->setup, now_ms, true, narrow, sizeof narrow);
    if (tone != p->tone || strcmp(full, p->status[0]) != 0) app->dirty = true;
    p->tone = tone;
    snprintf(p->status[0], sizeof p->status[0], "%s", full);
    snprintf(p->status[1], sizeof p->status[1], "%s", narrow);
    p->wake_ms = predictor_next_ms(p->engine);
    offer_sweep(app);
}

u32 predict_wait_ms(App *app, u32 ms) {
    Predict *p = app->predict;
    if (!p || !p->wake_ms) return ms;
    u64 now_ms = os_now_ns() / 1000000;
    return p->wake_ms <= now_ms ? 1 : (u32)MIN((u64)ms, p->wake_ms - now_ms);
}

void predict_mods(App *app, u32 mods) {
    Predict *p = app->predict;
    bool alt = (mods & MOD_ALT) != 0;
    if (!p || p->alt == alt) return;
    p->alt = alt;
    if (p->active.subtle) app->dirty = true;
}

bool predict_enabled(App *app) {
    Predict *p = app->predict;
    return p && p->active.enabled && !p->active.error[0];
}

bool predict_visible(App *app) {
    Predict *p = app->predict;
    if (!p || !p->visible || !tab_alive(app, p->tab) || app_text_tab(app) != p->tab) return false;
    // An edit of this frame, before the engine was asked again: the change is of another text.
    return p->tab->kind == TAB_TEXT && buf_text_edit_count(p->tab->od->doc->buf) == p->edits;
}

const char *predict_status_text(App *app, bool narrow, int *tone) {
    Predict *p = app->predict;
    if (!p) return "";
    *tone = (int)p->tone;
    return p->status[narrow ? 1 : 0];
}

Str predict_look(App *app, Arena *arena) {
    const Predict *p = app->predict;
    if (!predict_visible(app)) return S("none");
    if (!p->layout.ghost) return S("box");
    if (!p->layout.line_count) return S("ghost");
    return str_fmt(arena, "ghost, %u line%s %s", p->layout.line_count,
                   p->layout.line_count == 1 ? "" : "s", p->layout.above ? "above" : "below");
}

// --- drawing -------------------------------------------------------------------------------

// Where the change starts on screen; false when that line is not in the view.
static bool in_sight(const Predict *p, Tab *t, f32 *y, int *side) {
    const EditorView *v = &t->view;
    DisplayPoint at = dmap_offset_to_point(editor_display(t->ed), p->start, BIAS_LEFT);
    f32 top = v->area.y + (f32)(eview_row_y(v, at.row) - floor(v->scroll_y));
    *y = top;
    *side = top < v->area.y + v->sticky_h ? -1 : top + v->line_h > v->area.y + v->area.h ? 1 : 0;
    return *side == 0;
}

static Str without_tabs(Arena *arena, Str s, u32 tab_width) {
    usize tabs = 0;
    for (usize i = 0; i < s.len; i++) tabs += s.ptr[i] == '\t';
    if (!tabs) return s;
    char *out = arena_alloc_n(arena, char, s.len + tabs * tab_width + 1);
    usize n = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] != '\t') {
            out[n++] = s.ptr[i];
            continue;
        }
        for (u32 k = 0; k < MAX(tab_width, 1); k++) out[n++] = ' ';
    }
    return (Str){out, n};
}

static void draw_edge_hint(App *app, Tab *t, int side) {
    const EditorView *v = &t->view;
    FontMetrics m = fontset_metrics(app->win->ui_fonts);
    char keys[32], text[96];
    menus_keys(app, "prediction-accept", keys, sizeof keys);
    snprintf(text, sizeof text, "%s  %s", side < 0 ? "Edit above" : "Edit below",
             keys[0] ? keys : "Tab");
    f32 pad = px(app, UI_PAD),
        w = ceilf(text_width(app->win->ui_fonts, str_from_cstr(text))) + 2 * pad;
    f32 h = m.line_height + px(app, 6);
    f32 x = v->area.x + v->area.w - w - px(app, 16);
    f32 y =
        side < 0 ? v->area.y + v->sticky_h + px(app, 6) : v->area.y + v->area.h - h - px(app, 6);
    Color fill = g_theme.panel;
    fill.a = 1;
    gfx_rect_styled(app->win->renderer, (RectF){x, y, w, h}, fill, px(app, UI_RADIUS_CARD),
                    ui_hair(app), g_theme.accent);
    draw_text(app->win->renderer, app->win->ui_fonts, str_from_cstr(text), x + pad,
              y + px(app, 3) + m.baseline, g_theme.text, x, x + w);
}

// The whole lines of an insertion, in the rows the view left for them, as the ghost text of
// a line is drawn: the text's font, the color of inlays.
static void draw_ghost_lines(App *app, Tab *t, f32 y) {
    const Predict *p = app->predict;
    const EditorView *v = &t->view;
    if (!p->layout.line_count || v->ghost_rows != p->layout.line_count) return;
    ArenaMark scratch = scratch_begin(NULL);
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 x = v->text_x - (f32)floor(v->scroll_x), right = v->area.x + v->area.w;
    Str rest = p->layout.lines;
    for (u32 i = 0; i < p->layout.line_count; i++, y += v->line_h) {
        usize n = MIN(str_find_char(rest, '\n'), rest.len);
        Str line = without_tabs(scratch.arena, str_sub(rest, 0, n), v->tab_width);
        rest = str_sub(rest, MIN(n + 1, rest.len), rest.len);
        if (y + v->line_h < v->area.y || y > v->area.y + v->area.h) continue;
        draw_text(app->win->renderer, app->win->fonts, line, x, y + m.baseline, g_theme.inlay,
                  v->text_x, right);
    }
    scratch_end(scratch);
}

void predict_draw(App *app, Tab *t) {
    Predict *p = app->predict;
    if (!p || !p->visible || p->tab != t || t->kind != TAB_TEXT) return;
    const EditorView *v = &t->view;
    const Rope *rope = buf_text(editor_buffer(t->ed));
    if (p->end > rope_len(rope) || p->start > p->end) return;
    f32 top;
    int side;
    if (!in_sight(p, t, &top, &side)) {
        draw_edge_hint(app, t, side);
        return;
    }
    Renderer *r = app->win->renderer;
    FontMetrics m = fontset_metrics(app->win->fonts);
    f32 sx = (f32)floor(v->scroll_x), sy = (f32)floor(v->scroll_y);
    if (p->layout.ghost) {
        // What stays on the line is drawn by the display map, with the text.
        draw_ghost_lines(app, t, v->area.y + (f32)eview_ghost_y(v) - sy);
        return;
    }
    DisplayMap *dm = editor_display(t->ed);
    TextPoint from = rope_offset_to_point(rope, p->start), to = rope_offset_to_point(rope, p->end);
    u32 last_row = MIN(to.row, from.row + 40);

    // What goes away is marked where it is.
    u32 widest = 0;
    f32 bottom = top + v->line_h;
    for (u32 row = from.row; row <= last_row; row++) {
        u32 ls = rope_line_start(rope, row), le = rope_line_end(rope, row);
        u32 s = MAX(p->start, ls), e = MIN(p->end, le);
        DisplayPoint end_of_line = dmap_offset_to_point(dm, le, BIAS_LEFT);
        widest = MAX(widest, end_of_line.col);
        bottom = v->area.y + (f32)eview_row_y(v, end_of_line.row) - sy + v->line_h;
        if (p->start == p->end) continue;
        DisplayPoint a = dmap_offset_to_point(dm, s, BIAS_RIGHT);
        DisplayPoint b = dmap_offset_to_point(dm, e, BIAS_LEFT);
        if (b.row != a.row) b = (DisplayPoint){a.row, a.col + (e - s)};
        f32 x0 = v->text_x + (f32)a.col * v->cell_w - sx;
        f32 x1 = v->text_x + (f32)b.col * v->cell_w - sx;
        // The end of the line itself goes: half a cell says so.
        if (p->end > le) x1 += v->cell_w * 0.5f;
        if (x1 <= x0) continue;
        f32 y = v->area.y + (f32)eview_row_y(v, a.row) - sy;
        gfx_rect(r, (RectF){MAX(x0, v->text_x), y, x1 - MAX(x0, v->text_x), v->line_h},
                 g_theme.prediction_removed);
    }

    // What the lines become, in a box beside them.
    ArenaMark scratch = scratch_begin(NULL);
    u32 ls = rope_line_start(rope, from.row), le = rope_line_end(rope, to.row);
    usize text_len = strlen(p->text);
    Str shown;
    usize hi0, hi1;
    if (p->start == p->end && p->start == ls && text_len && p->text[text_len - 1] == '\n') {
        // Whole new lines: only they are shown.
        shown = (Str){p->text, text_len - 1};
        hi0 = 0;
        hi1 = shown.len;
    } else {
        Str before = editor_text(t->ed, scratch.arena, ls, p->start);
        Str after = editor_text(t->ed, scratch.arena, p->end, le);
        shown = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(before), p->text, STR_ARG(after));
        hi0 = before.len;
        hi1 = before.len + text_len;
    }
    // Its lines, each in three parts: before, added, after.
    typedef struct Line {
        Str part[3];
        f32 w[3];
    } Line;
    Line lines[BOX_LINES];
    u32 count = 0;
    f32 width = 0;
    for (usize at = 0; at <= shown.len && count < BOX_LINES;) {
        usize end = at;
        while (end < shown.len && shown.ptr[end] != '\n') end++;
        usize a = CLAMP(hi0, at, end), b = CLAMP(hi1, at, end);
        Line *line = &lines[count++];
        line->part[0] = without_tabs(scratch.arena, str_sub(shown, at, a), v->tab_width);
        line->part[1] = without_tabs(scratch.arena, str_sub(shown, a, b), v->tab_width);
        line->part[2] = without_tabs(scratch.arena, str_sub(shown, b, end), v->tab_width);
        if (count == BOX_LINES && end < shown.len) line->part[2] = S(" ...");
        f32 w = 0;
        for (int k = 0; k < 3; k++) w += line->w[k] = text_width(app->win->fonts, line->part[k]);
        width = MAX(width, w);
        at = end + 1;
    }
    f32 pad = px(app, UI_PAD), w = ceilf(width) + 2 * pad, h = (f32)count * v->line_h + px(app, 6);
    f32 right = v->area.x + v->area.w - px(app, 14);
    f32 x = v->text_x + (f32)(widest + 3) * v->cell_w - sx, y = top - px(app, 3);
    if (x + w > right) {
        // No room beside the lines: under them, or over them at the bottom of the view.
        x = MAX(v->text_x, right - w);
        y = bottom + px(app, 2);
        if (y + h > v->area.y + v->area.h) y = top - h - px(app, 2);
    }
    Color fill = g_theme.popup;
    fill.a = 1;
    gfx_rect_styled(r, (RectF){x, y, w, h}, fill, px(app, UI_RADIUS_CARD), ui_hair(app),
                    g_theme.popup_border);
    for (u32 i = 0; i < count; i++) {
        f32 ly = y + px(app, 3) + (f32)i * v->line_h, lx = x + pad;
        if (lines[i].w[1] > 0)
            gfx_rect(r, (RectF){lx + lines[i].w[0], ly, lines[i].w[1], v->line_h},
                     g_theme.prediction_added);
        for (int k = 0; k < 3; k++)
            lx = draw_text(r, app->win->fonts, lines[i].part[k], lx, ly + m.baseline, g_theme.text,
                           x, x + w);
    }
    scratch_end(scratch);
}

// --- actions -------------------------------------------------------------------------------

// Whether the cursor has only blanks before it on its line: there Tab indents.
static bool in_leading_blanks(Tab *t) {
    const Rope *rope = buf_text(editor_buffer(t->ed));
    u32 head = sel_head(editor_primary(t->ed));
    u32 ls = rope_line_start(rope, rope_offset_to_point(rope, head).row);
    ArenaMark scratch = scratch_begin(NULL);
    Str before = editor_text(t->ed, scratch.arena, ls, head);
    bool blanks = true;
    for (usize i = 0; i < before.len; i++)
        if (before.ptr[i] != ' ' && before.ptr[i] != '\t') blanks = false;
    scratch_end(scratch);
    return blanks;
}

bool predict_key_applies(App *app, const char *action, u32 mods) {
    if (!predict_visible(app)) return false;
    if (!strcmp(action, "prediction-accept") && !(mods & MOD_ALT) &&
        in_leading_blanks(app->predict->tab))
        return false;
    return true;
}

// How much of an insertion a word or a line is.
static usize part_len(const char *text, bool line) {
    usize n = 0, len = strlen(text);
    if (line) {
        while (n < len && text[n] != '\n') n++;
        return n < len ? n + 1 : n;
    }
    while (n < len && (text[n] == ' ' || text[n] == '\t' || text[n] == '\n')) n++;
    usize start = n;
    while (n < len &&
           ((u8)text[n] >= 0x80 || text[n] == '_' || (text[n] >= '0' && text[n] <= '9') ||
            (text[n] >= 'a' && text[n] <= 'z') || (text[n] >= 'A' && text[n] <= 'Z')))
        n++;
    // Not a word: one character of punctuation, whole.
    if (n == start && n < len) n++;
    return n;
}

// what: 0 all of it, 1 a word, 2 a line.
static void accept(App *app, int what) {
    Predict *p = app->predict;
    if (!predict_visible(app)) return;
    Tab *t = p->tab;
    f32 y;
    int side;
    if (!in_sight(p, t, &y, &side)) {
        // The first press goes to the change; the next one takes it.
        editor_set_cursor(t->ed, p->start);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    PredictDoc doc = {.id = t->od,
                      .path = doc_path(app, t->od, scratch.arena),
                      .buf = t->od->doc->buf,
                      .cursor = sel_head(editor_primary(t->ed))};
    usize len = strlen(p->text), take = len;
    if (what && p->start == p->end) take = part_len(p->text, what == 2);
    Str text = str_dup(scratch.arena, (Str){p->text, take});
    u32 start = p->start, end = p->end, cursor = take == len ? p->cursor : (u32)take;
    // A part of an insertion is typing along with it: the rest stays on screen.
    if (take == len) predictor_accept(p->engine, &doc);
    drop_ghost(app);
    p->visible = false;
    Replacement change = {start, end, text};
    editor_apply(t->ed, &change, 1);
    editor_set_cursor(t->ed, start + MIN(cursor, (u32)text.len));
    scratch_end(scratch);
}

static const char *size_of(const PredictModel *m, char *out, usize cap) {
    snprintf(out, cap, "%.1f GB", (double)m->bytes / 1e9);
    return out;
}

static void answered(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Predict *p = app->predict;
    u32 about = p->pending;
    p->pending = ASK_NOTHING;
    if (item->ref != 0) return;
    if (about == ASK_TURN_ON) {
        p->choice.has_enabled = true;
        p->choice.enabled_over = p->file.enabled;
        p->choice.enabled = true;
        choice_save(app, &p->choice);
        apply(app, false);
    } else if (about == ASK_DELETE) {
        // Nothing can use a model that is going away.
        p->choice.has_enabled = true;
        p->choice.enabled_over = p->file.enabled;
        p->choice.enabled = false;
        choice_save(app, &p->choice);
        apply(app, false);
        ArenaMark scratch = scratch_begin(NULL);
        u64 freed = predict_delete_models(data_dir(scratch.arena));
        scratch_end(scratch);
        app_set_status(app, "edit predictions are off; %.1f GB of models deleted",
                       (double)freed / 1e9);
    } else if (about == ASK_SWEEP) {
        snprintf(p->choice.model, sizeof p->choice.model, "sweep-1.5b");
        snprintf(p->choice.model_over, sizeof p->choice.model_over, "%s", p->file.model);
        choice_save(app, &p->choice);
        apply(app, false);
    }
}

static void ask(App *app, u32 about, const char *title, const char *yes, const char *no) {
    const char *choices[] = {yes, no};
    app->predict->pending = about;
    app_ask(app, title, choices, 2, answered);
}

// Once, when the default model is more than this machine can run well.
static void offer_sweep(App *app) {
    Predict *p = app->predict;
    if (p->choice.offered || !p->configured || app->win->picker.open ||
        strcmp(p->active.model, "zeta-2.1") != 0)
        return;
    PredictStats st;
    predictor_stats(p->engine, &st);
    u64 memory = predict_machine_memory();
    bool small = memory && memory < 16ull * 1024 * 1024 * 1024;
    bool slow = st.shown + st.rejected >= SLOW_AFTER && st.median_ms > SLOW_MEDIAN_MS;
    if (!small && !slow) return;
    p->choice.offered = true;
    choice_save(app, &p->choice);
    ask(app, ASK_SWEEP,
        small ? "zeta-2.1 needs more memory than this machine has. Use sweep-1.5b (1.5 GB)?"
              : "zeta-2.1 is slow on this machine. Use sweep-1.5b (1.5 GB)?",
        "Use sweep-1.5b", "Keep zeta-2.1");
}

static void model_chosen(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    Predict *p = app->predict;
    const PredictModel *m = predict_model_at(item->ref);
    if (!m) return;
    snprintf(p->choice.model, sizeof p->choice.model, "%s", m->name);
    snprintf(p->choice.model_over, sizeof p->choice.model_over, "%s", p->file.model);
    choice_save(app, &p->choice);
    apply(app, false);
    ArenaMark scratch = scratch_begin(NULL);
    char size[32];
    if (p->active.enabled && !predict_model_present(data_dir(scratch.arena), m))
        app_set_status(app, "downloading %s (%s)", m->name, size_of(m, size, sizeof size));
    else
        app_set_status(app, "edit predictions use %s", m->name);
    scratch_end(scratch);
}

static void choose_model(App *app) {
    Predict *p = app->predict;
    ArenaMark scratch = scratch_begin(NULL);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < predict_model_count(); i++) {
        const PredictModel *m = predict_model_at(i);
        PickItem item = {.ref = i};
        bool here = predict_model_present(data_dir(scratch.arena), m);
        snprintf(item.label, sizeof item.label, "%s%s  %s", m->name,
                 !strcmp(m->name, p->active.model) ? " (in use)" : "", m->note);
        snprintf(item.detail, sizeof item.detail, "%s, %s%s", m->size, m->speed,
                 here ? ", downloaded" : "");
        array_push(&app->win->picker.all, item);
    }
    scratch_end(scratch);
    picker_open_list(app, "Model for edit predictions", model_chosen);
}

static void toggle(App *app) {
    Predict *p = app->predict;
    if (p->file.error[0]) {
        app_set_status(app, "edit_predictions: %s", p->file.error);
        return;
    }
    if (p->active.enabled) {
        p->choice.has_enabled = true;
        p->choice.enabled_over = p->file.enabled;
        p->choice.enabled = false;
        choice_save(app, &p->choice);
        apply(app, false);
        app_set_status(app, "edit predictions are off");
        return;
    }
    // Turning on may mean a large download: say how large first.
    ArenaMark scratch = scratch_begin(NULL);
    PredictSettings next = effective(p);
    const PredictModel *m = predict_model_find(str_from_cstr(next.model));
    if (m && next.download && !predict_model_present(data_dir(scratch.arena), m)) {
        char title[200], size[32];
        snprintf(title, sizeof title,
                 "Edit predictions run a model on this machine: %s is a download of %s.", m->name,
                 size_of(m, size, sizeof size));
        ask(app, ASK_TURN_ON, title, "Download and turn on", "Cancel");
    } else {
        p->pending = ASK_TURN_ON;
        PickItem yes = {0};
        answered(app, &yes, S(""));
        app_set_status(app, "edit predictions are on");
    }
    scratch_end(scratch);
}

static void show_stats(App *app) {
    Predict *p = app->predict;
    PredictStats st;
    predictor_stats(p->engine, &st);
    u32 judged = st.accepted + st.dismissed, shown = st.shown + judged;
    app_set_status(app,
                   "%u asked, %u shown, %u accepted (%u%%), %u rejected, %u late, %u failed; "
                   "median %.1f s, 90%% in %.1f s; tokens %llu in, %llu out",
                   st.requests, shown, st.accepted, judged ? st.accepted * 100 / judged : 0,
                   st.rejected, st.late, st.failed, st.median_ms / 1000.0, st.p90_ms / 1000.0,
                   (unsigned long long)st.tokens_in, (unsigned long long)st.tokens_out);
}

void act_predict(App *app, int what, int b) {
    UNUSED(b);
    Predict *p = app->predict;
    if (!p) return;
    switch (what) {
    case PREDICT_ACCEPT:
        accept(app, 0);
        break;
    case PREDICT_ACCEPT_WORD:
        accept(app, 1);
        break;
    case PREDICT_ACCEPT_LINE:
        accept(app, 2);
        break;
    case PREDICT_DISMISS:
        predictor_dismiss(p->engine);
        drop_ghost(app);
        p->visible = false;
        break;
    case PREDICT_SHOW:
        if (!p->active.enabled)
            app_set_status(app, "edit predictions are off");
        else if (!p->configured)
            app_set_status(app, "edit predictions: %s",
                           p->status[0][0] ? p->status[0] : "not ready");
        else
            predictor_ask(p->engine, app->now_ns / 1000000);
        break;
    case PREDICT_TOGGLE:
        toggle(app);
        break;
    case PREDICT_STATS:
        show_stats(app);
        break;
    case PREDICT_MODEL:
        choose_model(app);
        break;
    case PREDICT_RESTART:
        if (!p->active.enabled) {
            app_set_status(app, "edit predictions are off");
            break;
        }
        apply(app, true);
        app_set_status(app, "edit predictions: starting again");
        break;
    case PREDICT_DELETE_MODELS:
        ask(app, ASK_DELETE, "Delete every downloaded model? Edit predictions are turned off.",
            "Delete", "Cancel");
        break;
    case PREDICT_MENU: {
        f32 x = app->win->status_rect.x + app->win->status_rect.w - px(app, 260);
        for (u32 i = 0; i < app->win->status_count; i++)
            if (!strcmp(app->win->status_items[i].action, "prediction-menu"))
                x = app->win->status_items[i].rect.x;
        menus_open_predict(app, x, app->win->status_rect.y, p->active.enabled);
        break;
    }
    }
}
