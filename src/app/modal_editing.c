// Modal editing ("modal_editing": "vim" or "helix"): the keys of the editors go to the
// interpreter of editor/modal.h before the keymap. This file only routes keys and text to it,
// does for it what only the application can (actions, files, the clipboard, the view), and
// says what to draw: the cursor of the mode, the mode in the status bar, the text yanked.
#include "app/app.h"

#include "editor/modal.h"
#include "language/language.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// The contexts of keymap.json whose text is an editor the keys of a mode apply to. A notebook's
// cells, the review and the comparisons keep their own keys.
static bool modal_context(const char *context) {
    static const char *const k_contexts[] = {"editor", "excerpts", "console", "http",
                                             "python-cells"};
    for (usize i = 0; i < ARRAY_LEN(k_contexts); i++)
        if (!strcmp(context, k_contexts[i])) return true;
    return false;
}

static ModalOptions options_of(const Settings *s) {
    static const u8 k_clipboard[] = {
        [MODAL_CLIPBOARD_SETTING_ALWAYS] = MODAL_CLIPBOARD_ALWAYS,
        [MODAL_CLIPBOARD_SETTING_NEVER] = MODAL_CLIPBOARD_NEVER,
        [MODAL_CLIPBOARD_SETTING_ON_YANK] = MODAL_CLIPBOARD_ON_YANK,
    };
    return (ModalOptions){
        .flavor = s->modal_editing == MODAL_EDITING_HELIX ? MODAL_FLAVOR_HELIX : MODAL_FLAVOR_VIM,
        .clipboard = k_clipboard[MIN(s->modal.system_clipboard, ARRAY_LEN(k_clipboard) - 1)],
        .start_in_insert = s->modal.start_in_insert,
        .smartcase_find = s->modal.smartcase_find,
        .literal_search = s->modal.literal_search,
        .substitute_global = s->modal.substitute_global,
    };
}

// --- what the interpreter asks of the application ---------------------------------------------

// Actions may close the tab whose key is being handled: they wait until it has been.
static void queue(App *app, bool open, Str text) {
    if (app->modal.queued >= ARRAY_LEN(app->modal.queue)) return;
    ModalRequest *q = &app->modal.queue[app->modal.queued++];
    q->open = open;
    snprintf(q->text, sizeof q->text, "%.*s", STR_ARG(text));
}

static void host_action(void *user, const char *name) {
    queue(user, false, str_from_cstr(name));
}

static void host_open(void *user, Str path) {
    queue(user, true, path);
}

static void host_message(void *user, Str text) {
    app_set_status(user, "%.*s", STR_ARG(text));
}

static void host_clipboard_set(void *user, Str text) {
    UNUSED(user);
    clipboard_set(text);
}

static Str host_clipboard_get(void *user, Arena *arena) {
    UNUSED(user);
    return clipboard_get(arena);
}

static Str host_line_comment(void *user, Arena *arena) {
    App *app = user;
    Tab *t = app->modal.tab;
    const Language *lang = t ? app_doc_language(app, t->od) : NULL;
    if (!lang) return S("");
    return str_dup(arena, str_from_cstr(language_settings(lang).line_comment));
}

static void host_scroll(void *user, ModalScroll where) {
    App *app = user;
    Tab *t = app->modal.tab;
    if (!t || t->view.line_h <= 0) return;
    EditorView *v = &t->view;
    DisplayMap *dm = editor_display(t->ed);
    u32 row = dmap_offset_to_point(dm, sel_head(editor_primary(t->ed)), BIAS_RIGHT).row;
    f64 y = eview_row_y(v, row), h = v->area.h;
    f64 top = where == MODAL_SCROLL_TOP      ? y
              : where == MODAL_SCROLL_BOTTOM ? y + v->line_h - h
                                             : y + v->line_h * 0.5 - h * 0.5;
    v->target_y = MAX(top, 0);
    v->scroll_y = v->target_y;
}

static ModalShared *shared_of(App *app) {
    if (!app->modal.shared) {
        app->modal.shared = modal_shared_new();
        ModalHost host = {
            .user = app,
            .action = host_action,
            .open = host_open,
            .message = host_message,
            .clipboard_set = host_clipboard_set,
            .clipboard_get = host_clipboard_get,
            .line_comment = host_line_comment,
            .scroll = host_scroll,
        };
        modal_shared_set_host(app->modal.shared, &host);
        modal_shared_set_options(app->modal.shared, options_of(&app->settings));
    }
    return app->modal.shared;
}

// The interpreter of a tab, made when modal editing first meets it.
static Modal *modal_of(App *app, Tab *t) {
    if (!t || t->kind != TAB_TEXT || !t->ed) return NULL;
    if (t->modal && modal_editor(t->modal) != t->ed) {
        modal_free(t->modal);
        t->modal = NULL;
    }
    if (!t->modal) t->modal = modal_new(t->ed, shared_of(app));
    return t->modal;
}

static bool modal_on(const App *app) {
    return app->settings.modal_editing != MODAL_EDITING_OFF;
}

// The tab a key or text is for, when modal editing applies to it.
static Tab *target(App *app, const char *context) {
    if (!modal_on(app) || app->win->focus != FOCUS_EDITOR || app->win->ctx.open ||
        app->win->picker.open || !modal_context(context))
        return NULL;
    Tab *t = app_text_tab(app);
    return t && modal_of(app, t) ? t : NULL;
}

// Runs what the interpreter asked for while it handled a key, once it has.
static void after(App *app, ModalMode before, ModalMode now) {
    // Leaving Insert mode takes the completion menu with it.
    if (before == MODAL_INSERT && now != MODAL_INSERT) assist_close(app);
    app->modal.tab = NULL;
    u32 n = app->modal.queued;
    ModalRequest requests[ARRAY_LEN(app->modal.queue)];
    memcpy(requests, app->modal.queue, n * sizeof requests[0]);
    app->modal.queued = 0;
    for (u32 i = 0; i < n; i++) {
        if (requests[i].open)
            app_open_path(app, requests[i].text);
        else if (!app_run_action(app, requests[i].text))
            app_set_status(app, "%s is not available here", requests[i].text);
    }
    app->dirty = true;
}

// The interpreter's code for a key press, or 0 for one it never sees: plain printable keys
// come as text.
static u32 key_code(const App *app, u32 mods, u32 key, u32 key_char) {
    if (mods & MOD_SUPER) return 0;
    if (mods & MOD_CTRL) {
#ifndef __APPLE__
        // Ctrl is Cmd here: its keys stay the application's unless the settings give them away.
        if (!app->settings.modal.ctrl_keys) return 0;
#else
        UNUSED(app);
#endif
        if (mods & MOD_ALT) return 0;
        if ((key >= 'a' && key <= 'z') || key == '[' || key == '\\' || key == ']')
            return MODAL_CTRL(key);
        return 0;
    }
    if (mods & MOD_ALT) {
        if (key < 32 || key >= 127) return 0;
        u32 c = key;
        if (mods & MOD_SHIFT) c = key_char ? key_char : (u32)toupper((int)key);
        return c >= 32 && c < 127 ? MODAL_ALT(c) : 0;
    }
    if (mods & MOD_SHIFT) return 0;
    static const struct {
        u32 key, code;
    } k_keys[] = {
        {KEY_ESCAPE, MODAL_KEY_ESCAPE},
        {KEY_ENTER, MODAL_KEY_ENTER},
        {KEY_BACKSPACE, MODAL_KEY_BACKSPACE},
        {KEY_TAB, MODAL_KEY_TAB},
        {KEY_DELETE, MODAL_KEY_DELETE},
        {KEY_LEFT, MODAL_KEY_LEFT},
        {KEY_RIGHT, MODAL_KEY_RIGHT},
        {KEY_UP, MODAL_KEY_UP},
        {KEY_DOWN, MODAL_KEY_DOWN},
        {KEY_HOME, MODAL_KEY_HOME},
        {KEY_END, MODAL_KEY_END},
        {KEY_PAGE_UP, MODAL_KEY_PAGE_UP},
        {KEY_PAGE_DOWN, MODAL_KEY_PAGE_DOWN},
    };
    for (usize i = 0; i < ARRAY_LEN(k_keys); i++)
        if (k_keys[i].key == key) return k_keys[i].code;
    return 0;
}

static bool typing_mode(ModalMode mode) {
    return mode == MODAL_INSERT;
}

bool modal_editing_key(App *app, const char *context, u32 mods, u32 key, u32 key_char) {
    Tab *t = target(app, context);
    if (!t) return false;
    Modal *m = t->modal;
    ModalMode before = modal_mode(m);
    bool printable = !(mods & (MOD_SUPER | MOD_CTRL | MOD_ALT)) && key >= 32 && key < 127;
    // A character of a command comes as text, after the press: the keymap does not see it.
    if (printable) return !typing_mode(before);
    u32 code = key_code(app, mods, key, key_char);
    // Helix binds Alt with a character; Vim, and Insert mode, leave it to the keymap.
    if (!code || (code >= MODAL_ALT_FIRST && code <= MODAL_ALT_LAST &&
                  (modal_flavor(m) != MODAL_FLAVOR_HELIX || typing_mode(before))))
        return false;
    app->modal.tab = t;
    bool took = modal_key(m, code);
    after(app, before, modal_mode(m));
    return took;
}

bool modal_editing_text(App *app, const char *context, Str text) {
    Tab *t = target(app, context);
    if (!t) return false;
    Modal *m = t->modal;
    ModalMode before = modal_mode(m);
    app->modal.tab = t;
    editor_set_time(t->ed, app->now_ns / 1000000);
    bool took = modal_text(m, text);
    after(app, before, modal_mode(m));
    return took;
}

void modal_editing_settings(App *app) {
    if (app->modal.shared) modal_shared_set_options(app->modal.shared, options_of(&app->settings));
}

void modal_editing_tab_free(Tab *t) {
    modal_free(t->modal);
    t->modal = NULL;
}

void modal_editing_shutdown(App *app) {
    modal_shared_free(app->modal.shared);
    app->modal.shared = NULL;
}

// --- what is drawn -------------------------------------------------------------------------------

static ModalCursorMode cursor_mode(ModalMode mode) {
    switch (mode) {
    case MODAL_INSERT:
        return MODAL_CURSOR_INSERT;
    case MODAL_REPLACE:
        return MODAL_CURSOR_REPLACE;
    case MODAL_VISUAL:
    case MODAL_VISUAL_LINE:
    case MODAL_VISUAL_BLOCK:
    case MODAL_SELECT:
        return MODAL_CURSOR_VISUAL;
    case MODAL_OPERATOR:
        return MODAL_CURSOR_OPERATOR;
    default:
        return MODAL_CURSOR_NORMAL;
    }
}

void modal_editing_view(App *app, Tab *t) {
    EditorView *v = &t->view;
    memset(&v->modal, 0, sizeof v->modal);
    if (!modal_on(app) || t->kind != TAB_TEXT || !modal_of(app, t)) return;
    Modal *m = t->modal;
    ModalMode mode = modal_mode(m);
    const ModalSettings *s = &app->settings.modal;
    v->modal.on = true;
    v->modal.cursor_shape = s->cursor[cursor_mode(mode)];
    v->modal.m = m;
    v->modal.relative =
        s->relative_numbers_in_normal && mode != MODAL_INSERT && mode != MODAL_REPLACE;
    // The rows in view, for H, M and L.
    if (v->line_h > 0) {
        DisplayMap *dm = editor_display(t->ed);
        const Rope *text = buf_text(editor_buffer(t->ed));
        u32 rows = dmap_row_count(dm);
        u32 first = MIN(eview_row_at(v, v->scroll_y, NULL), rows ? rows - 1 : 0);
        u32 last = eview_row_at(v, v->scroll_y + v->area.h, NULL);
        last = MIN(last ? last - 1 : 0, rows ? rows - 1 : 0);
        u32 a = dmap_point_to_offset(dm, (DisplayPoint){first, 0});
        u32 b = dmap_point_to_offset(dm, (DisplayPoint){MAX(last, first), 0});
        modal_set_view(m, rope_offset_to_point(text, a).row, rope_offset_to_point(text, b).row);
    }
    // The text just yanked, for a moment.
    u32 start, end;
    u64 serial;
    if (s->highlight_yank_ms && modal_last_yank(m, &start, &end, &serial)) {
        if (serial != t->yank_serial) {
            t->yank_serial = serial;
            t->yank_until_ns = app->now_ns + (u64)s->highlight_yank_ms * 1000000;
        }
        if (app->now_ns < t->yank_until_ns && end > start) {
            v->modal.yank_start = start;
            v->modal.yank_end = end;
        }
    }
}

// Before a frame: Vim's mode follows text selected by the mouse or an action since the last
// key; and a yank's highlight goes once its time is up.
void modal_editing_tick(App *app) {
    Tab *t = app_text_tab(app);
    if (!modal_on(app) || !t || !t->modal) return;
    ModalMode mode = modal_mode(t->modal);
    if (mode == MODAL_NORMAL || mode == MODAL_VISUAL || mode == MODAL_VISUAL_LINE ||
        mode == MODAL_VISUAL_BLOCK) {
        modal_sync(t->modal);
        if (modal_mode(t->modal) != mode) app->dirty = true;
    }
    if (t->yank_until_ns && app->now_ns >= t->yank_until_ns) {
        t->yank_until_ns = 0;
        app->dirty = true;
    }
}

// How long the loop may sleep: until a yank's highlight is to go.
u32 modal_editing_wait_ms(App *app, u32 ms) {
    Tab *t = app_text_tab(app);
    if (!t || !t->yank_until_ns) return ms;
    u64 left = t->yank_until_ns > app->now_ns ? t->yank_until_ns - app->now_ns : 0;
    return (u32)MIN((u64)ms, left / 1000000 + 1);
}

Str modal_editing_status(App *app, Arena *arena, Str *line, bool *command) {
    *line = S("");
    *command = false;
    Tab *t = app_text_tab(app);
    if (!modal_on(app) || !t || !t->modal || app->win->focus != FOCUS_EDITOR) return S("");
    Modal *m = t->modal;
    ModalMode mode = modal_mode(m);
    *line = modal_pending(m, arena);
    *command = mode == MODAL_COMMAND;
    Str name = str_from_cstr(modal_mode_name(modal_flavor(m), mode));
    u32 reg = modal_recording(m);
    if (reg) name = str_fmt(arena, "%.*s  recording @%c", STR_ARG(name), (char)reg);
    return name;
}

// --- actions -------------------------------------------------------------------------------------

// a: 0 off, 1 Vim, 2 Helix. The choice is written to settings.json, as the Settings tab does.
void act_modal_editing(App *app, int a, int b) {
    UNUSED(b);
    static const char *const k_names[] = {"off", "vim", "helix"};
    settings_view_set(app, "modal_editing", str_from_cstr(k_names[CLAMP(a, 0, 2)]));
}

// a: 0 Normal mode, 1 Insert mode, in the editor that has the keyboard.
void act_modal_mode(App *app, int a, int b) {
    UNUSED(b);
    Tab *t = app_text_tab(app);
    if (!modal_on(app) || !t || !modal_of(app, t)) {
        app_set_status(app, "modal editing is off (\"modal_editing\" in the settings)");
        return;
    }
    modal_set_mode(t->modal, a ? MODAL_INSERT : MODAL_NORMAL);
    app->dirty = true;
}
