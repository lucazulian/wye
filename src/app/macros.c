// Macros: what is done at the keyboard, recorded and done again. While a recording is on,
// every action a key or a menu runs and every text typed is a step of the macro; playing
// it back runs the steps through the entries the keyboard uses (app_run_action,
// app_type_text), so cursors, pairs and indentation behave as they did. The macro last
// recorded belongs to the process, as the windows do; saved ones are files of the
// configuration folder, macros/NAME.json (workspace/macro.h).
#include "app/app.h"

#include "base/utf8.h"

#include <stdio.h>
#include <string.h>

// A saved macro may run another, this deep; one that runs itself stops here.
#define MACRO_MAX_DEPTH 8

bool macro_recording(const App *app) {
    return app->wye->macro.recording;
}

u32 macro_step_count(const App *app) {
    return (u32)app->wye->macro.recorded.steps.len;
}

bool macro_enabled(App *app, const char *action) {
    bool recorded = !macro_recording(app) && macro_step_count(app) > 0;
    if (!strcmp(action, "macro-play") || !strcmp(action, "macro-save")) return recorded;
    return true;
}

// The steps a macro plays are not steps of the one being recorded: the action that ran it is.
static bool takes_steps(const App *app) {
    return app->wye->macro.recording && app->wye->macro.depth == 0;
}

static void stop_full(App *app) {
    app->wye->macro.recording = false;
    app_set_status(app, "The macro is full: recording stopped at %u steps", macro_step_count(app));
}

void macro_note_action(App *app, const char *action) {
    if (!takes_steps(app)) return;
    // Recording, playing and saving are about the macro, not part of it.
    static const char *const about[] = {"macro-toggle-recording", "macro-play", "macro-save"};
    for (usize i = 0; i < ARRAY_LEN(about); i++)
        if (!strcmp(action, about[i])) return;
    if (!macro_add_action(&app->wye->macro.recorded, str_from_cstr(action))) stop_full(app);
}

void macro_note_text(App *app, Str text) {
    if (!takes_steps(app) || !text.len || !utf8_valid(text)) return;
    // A password is never kept; a terminal's keys go to its program, not through actions,
    // so what is typed there would be half of what was done.
    const Picker *p = &app->win->picker;
    if (p->open && p->kind == PICK_SECRET) return;
    Tab *tab = app_active_tab(app);
    if (app->win->focus == FOCUS_EDITOR && tab && tab->kind == TAB_TERMINAL) return;
    if (!macro_add_text(&app->wye->macro.recorded, text)) stop_full(app);
}

static void toggle_recording(App *app) {
    Wye *wye = app->wye;
    if (wye->macro.depth) {
        app_set_status(app, "A macro cannot record while one plays");
        return;
    }
    wye->macro.recording = !wye->macro.recording;
    if (wye->macro.recording) {
        macro_clear(&wye->macro.recorded);
        app_set_status(app, "Recording a macro");
    } else {
        u32 steps = macro_step_count(app);
        app_set_status(app, "Macro recorded: %u step%s", steps, steps == 1 ? "" : "s");
    }
    // The status bars of the other windows show it too.
    for (usize i = 0; i < wye->apps.len; i++) wye->apps.items[i]->dirty = true;
}

// Text is typed a character at a time, as the keyboard sends it: a bracket typed alone gets
// its pair, and one in the middle of a pasted run would not.
static void type_text(App *app, Str text) {
    for (usize i = 0; i < text.len;) {
        u32 cp;
        bool valid;
        u32 n = utf8_decode((const u8 *)text.ptr + i, text.len - i, &cp, &valid);
        app_type_text(app, (Str){text.ptr + i, n});
        i += n;
    }
}

// Runs the steps. False when one could not run, which ends the macro there, and every
// macro that was running this one.
static bool play(App *app, const Macro *m, const char *name) {
    Wye *wye = app->wye;
    if (wye->macro.depth == MACRO_MAX_DEPTH) {
        app_set_status(app, "Macros run one another more than %d deep: stopped", MACRO_MAX_DEPTH);
        return false;
    }
    // What the macro changes in the file it starts in is one undo step.
    Tab *tab = wye->macro.depth == 0 ? app_text_tab(app) : NULL;
    if (tab) editor_group_begin(tab->ed);
    wye->macro.depth++;
    bool ok = true;
    for (usize i = 0; ok && i < m->steps.len; i++) {
        const MacroStep *step = &m->steps.items[i];
        if (step->kind == MACRO_TEXT) {
            type_text(app, (Str){step->text, step->len});
        } else if (!app_action_exists(step->text)) {
            app_set_status(app, "%s stopped at step %u: unknown action \"%s\"", name, (u32)i + 1,
                           step->text);
            ok = false;
        } else {
            // Its own message says why, when it could not run.
            ok = app_run_action(app, step->text);
        }
        // What a frame does between two keys: the other tag of a pair follows the one typed
        // in, the find bar and the lists take what was typed in them.
        tags_tick(app);
        app_refresh_fields(app);
    }
    wye->macro.depth--;
    if (tab && app_tab_open(app, tab, true)) editor_group_end(tab->ed);
    app->dirty = true;
    return ok;
}

static void play_recorded(App *app) {
    if (macro_recording(app))
        app_set_status(app, "Stop recording before playing the macro back");
    else if (!macro_step_count(app))
        app_set_status(app, "No macro has been recorded");
    else
        play(app, &app->wye->macro.recorded, "The macro");
}

static char *macros_dir(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/macros", STR_ARG(config_dir(arena))));
}

static char *macro_path(Arena *arena, Str name) {
    return str_cstr(arena, str_fmt(arena, "%s/%.*s.json", macros_dir(arena), STR_ARG(name)));
}

bool macro_run_named(App *app, const char *name) {
    Str n = str_from_cstr(name);
    ArenaMark scratch = scratch_begin(NULL);
    Macro m = {0};
    Str text, error = {0};
    bool ok = false;
    if (!macro_name_valid(n)) {
        app_set_status(app, "\"%s\" is not the name of a macro", name);
    } else if (!os_read_file(scratch.arena, macro_path(scratch.arena, n), &text)) {
        app_set_status(app, "There is no macro \"%s\" in %s", name, macros_dir(scratch.arena));
    } else if (!macro_parse(&m, text, scratch.arena, &error)) {
        app_set_status(app, "The macro \"%s\" cannot be read: %.*s", name, STR_ARG(error));
    } else {
        char title[MACRO_MAX_NAME + 16];
        snprintf(title, sizeof title, "The macro \"%s\"", name);
        ok = play(app, &m, title);
    }
    macro_clear(&m);
    scratch_end(scratch);
    return ok;
}

static void write_macro(App *app, Str name) {
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    macro_write(&app->wye->macro.recorded, &out);
    char *path = macro_path(scratch.arena, name);
    if (os_make_dir(macros_dir(scratch.arena)) &&
        os_write_file(path, (Str){(const char *)out.items, out.len}))
        app_set_status(app, "Macro saved as %s", path);
    else
        app_set_status(app, "Cannot write %s", path);
    array_free(&out);
    scratch_end(scratch);
}

static void replace_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    if (item->ref == 0) write_macro(app, str_from_cstr(app->wye->macro.asked));
}

static void save_answer(App *app, const PickItem *item, Str text) {
    UNUSED(item);
    Str name = str_trim(text);
    if (!macro_name_valid(name)) {
        app_set_status(app, "A macro's name is 1 to %d letters, digits, \"-\", \"_\" or \".\"",
                       MACRO_MAX_NAME);
        return;
    }
    ArenaMark scratch = scratch_begin(NULL);
    bool exists = os_file_info(macro_path(scratch.arena, name)).exists;
    scratch_end(scratch);
    if (!exists) {
        write_macro(app, name);
        return;
    }
    Wye *wye = app->wye;
    snprintf(wye->macro.asked, sizeof wye->macro.asked, "%.*s", STR_ARG(name));
    static const char *const choices[] = {"Replace", "Cancel"};
    char title[MACRO_MAX_NAME + 48];
    snprintf(title, sizeof title, "Replace the macro \"%s\"?", wye->macro.asked);
    app_ask(app, title, choices, 2, replace_answer);
}

static void save(App *app) {
    if (macro_recording(app))
        app_set_status(app, "Stop recording before saving the macro");
    else if (!macro_step_count(app))
        app_set_status(app, "No macro has been recorded");
    else
        picker_open(app, PICK_INPUT, "Save the macro as (a name)", save_answer);
}

static void run_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    macro_run_named(app, item->label);
}

static void run_picker(App *app) {
    ArenaMark scratch = scratch_begin(NULL);
    Str *names;
    u32 count = macro_list(scratch.arena, macros_dir(scratch.arena), &names);
    array_clear(&app->win->picker.all);
    for (u32 i = 0; i < count; i++) {
        PickItem item = {.ref = i};
        snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(names[i]));
        array_push(&app->win->picker.all, item);
    }
    if (count)
        picker_open_list(app, "Run a macro", run_answer);
    else
        app_set_status(app, "No macro is saved in %s", macros_dir(scratch.arena));
    scratch_end(scratch);
}

void act_macro(App *app, int what, int b) {
    UNUSED(b);
    switch (what) {
    case MACRO_TOGGLE_RECORDING:
        toggle_recording(app);
        break;
    case MACRO_PLAY:
        play_recorded(app);
        break;
    case MACRO_SAVE:
        save(app);
        break;
    default:
        run_picker(app);
        break;
    }
}

Str macro_saved_text(Arena *arena) {
    Str *names, out = S("");
    u32 count = macro_list(arena, macros_dir(arena), &names);
    for (u32 i = 0; i < count; i++)
        out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out), i ? " " : "", STR_ARG(names[i]));
    return out;
}
