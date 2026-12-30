// Key bindings changed without opening keymap.json: Wye > Settings > Key Bindings… lists
// every binding and every action that has none; Enter on a row records the keys pressed next
// and writes them, the cross of a row unbinds its keys. What is written is keymap.json, by
// keymap_set, so the file stays the one place the person's keys are.
#include "app/app.h"
#include "app/workspace.h"

#include <stdio.h>
#include <string.h>

static const char *const k_sources[] = {"yours", "base keymap", "default", "extension"};

// The file's text with a change made, written: through its document when it is open, else
// to the disk. False, with the reason in the status bar, when nothing was written.
static bool write_binding(App *app, Str context, Str keys, Str action, bool remove) {
    ArenaMark scratch = scratch_begin(NULL);
    Str dir = config_dir(scratch.arena);
    os_make_dir(str_cstr(scratch.arena, dir));
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%.*s/keymap.json", STR_ARG(dir)));
    OpenDoc *od = app_find_doc(app, path);
    if (od && app_is_dirty(od)) {
        app_set_status(app, "keymap.json has unsaved changes: save it first");
        scratch_end(scratch);
        return false;
    }
    Str text = S(""), changed, error = {0};
    if (od)
        text = rope_to_str(buf_text(od->doc->buf), scratch.arena);
    else if (os_file_info(path).exists && !os_read_file(scratch.arena, path, &text))
        error = S("cannot be read");
    if (error.len ||
        !keymap_set(text, context, keys, action, remove, scratch.arena, &changed, &error)) {
        app_set_status(app, "keymap.json: %.*s", STR_ARG(error));
        scratch_end(scratch);
        return false;
    }
    bool saved = true;
    if (od && !str_eq(changed, text)) {
        Replacement all = {0, (u32)text.len, changed};
        app_edit_doc(app, od, &all, 1);
        saved = app_save_now(app, od);
    } else if (!od && !str_eq(changed, text)) {
        saved = os_write_file(path, changed);
    }
    if (!saved) app_set_status(app, "keymap.json could not be written");
    scratch_end(scratch);
    return saved;
}

// Takes a binding's keys away from its action: the person's own entry goes out of the file,
// and any other is unbound there with null.
static bool unbind(App *app, const char *context, const char *keys, BindingSource source) {
    return write_binding(app, str_from_cstr(context), str_from_cstr(keys), S(""),
                         source == BINDING_USER);
}

// --- recording ---------------------------------------------------------------------------------

bool key_record_on(const App *app) {
    return app->win->key_record.on;
}

static void say_keys(App *app) {
    char title[64], keys[64] = "";
    app_action_title(app->win->key_record.action, title, sizeof title);
    keymap_keys_text(app->win->key_record.press, app->win->key_record.count, keys, sizeof keys);
    app_set_status(app, "Keys for %s: %s%s(Enter saves, Escape cancels)", title, keys,
                   keys[0] ? " ... " : "press them ");
}

// The action another binding gives these keys where this one would apply, or NULL.
static const char *taken_by(App *app, const KeyPress *press, u32 count, const char *context,
                            const char *action) {
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        if (b->count != count || memcmp(b->press, press, count * sizeof *press) != 0) continue;
        if (b->context[0] && context[0] && strcmp(b->context, context) != 0) continue;
        if (app_binding_hidden(app, b)) continue;
        return b->action[0] && strcmp(b->action, action) != 0 ? b->action : NULL;
    }
    return NULL;
}

static void record_save(App *app) {
    // A copy: writing reads the keymap again, and the status bar is written on the way.
    struct KeyRecord r = app->win->key_record;
    app->win->key_record.on = false;
    char keys[sizeof(((Binding *)0)->keys)], title[64];
    if (!keymap_keys_text(r.press, r.count, keys, sizeof keys)) {
        app_set_status(app, "these keys cannot be written in keymap.json");
        return;
    }
    app_action_title(r.action, title, sizeof title);
    const char *was = taken_by(app, r.press, r.count, r.context, r.action);
    char was_title[64] = "";
    if (was) app_action_title(was, was_title, sizeof was_title);
    // The keys it had make way for the new ones.
    KeyPress old[KEY_SEQUENCE_MAX];
    u32 old_count = keymap_parse_keys(str_from_cstr(r.replaces), old);
    bool moved =
        old_count && (old_count != r.count || memcmp(old, r.press, sizeof old[0] * r.count));
    if (moved && !unbind(app, r.context, r.replaces, r.replaces_source)) return;
    if (!write_binding(app, str_from_cstr(r.context), str_from_cstr(keys), str_from_cstr(r.action),
                       false))
        return;
    app_load_keymap(app);
    if (was_title[0])
        app_set_status(app, "%s runs %s (it ran %s)", keys, title, was_title);
    else
        app_set_status(app, "%s runs %s", keys, title);
}

bool key_record_press(App *app, u32 mods, u32 key) {
    struct KeyRecord *r = &app->win->key_record;
    if (!r->on) return false;
    // A modifier on its way to a key.
    if (key == KEY_UNKNOWN) return true;
    if (key == KEY_ESCAPE && !mods) {
        r->on = false;
        app_set_status(app, "key binding not changed");
        return true;
    }
    if (key == KEY_ENTER && !mods && r->count) {
        record_save(app);
        return true;
    }
    r->press[r->count++] = (KeyPress){mods, key};
    if (r->count == KEY_SEQUENCE_MAX)
        record_save(app);
    else
        say_keys(app);
    return true;
}

Str keymap_unknown_actions(Arena *arena) {
    Str out = S("");
    for (u32 m = 0; m <= keymap_base_count(); m++) {
        const char *name = m ? keymap_base_name(m - 1) : "wye";
        u32 count = app_default_binding_count();
        const KeyBinding *base = m ? keymap_base(name, &count) : NULL;
        for (u32 i = 0; i < count; i++) {
            const char *keys, *context, *action;
            if (base)
                keys = base[i].keys, action = base[i].action;
            else
                app_default_binding_at(i, &keys, &context, &action);
            bool known = false;
            for (u32 a = 0; a < app_action_count() && !known; a++)
                known = !strcmp(app_action_name(a), action);
            if (!known) out = str_fmt(arena, "%.*s%s %s %s\n", STR_ARG(out), name, keys, action);
        }
    }
    return out;
}

// --- the list ----------------------------------------------------------------------------------

// A row's ref: a binding of the keymap, or past them an action that has none.
static void list_fill(App *app) {
    Picker *p = &app->win->picker;
    array_clear(&p->all);
    for (usize i = 0; i < app->keymap.len; i++) {
        const Binding *b = &app->keymap.items[i];
        if (!b->action[0] || app_binding_hidden(app, b)) continue;
        PickItem item = {.ref = (u32)i, .buttons = true};
        app_action_title(b->action, item.label, sizeof item.label);
        snprintf(item.detail, sizeof item.detail, "%s", b->keys);
        snprintf(item.sub, sizeof item.sub, "%s, %s", b->context[0] ? b->context : "anywhere",
                 k_sources[b->source]);
        array_push(&p->all, item);
    }
    for (u32 i = 0; i < app_action_count(); i++) {
        if (app_binding_for(app, app_action_name(i))) continue;
        PickItem item = {.ref = (u32)app->keymap.len + i};
        app_action_title(app_action_name(i), item.label, sizeof item.label);
        snprintf(item.sub, sizeof item.sub, "no keys");
        array_push(&p->all, item);
    }
}

// The binding a row stands for, as long as the keymap is the one the list was made from.
static const Binding *row_binding(App *app, const PickItem *item) {
    if (item->ref >= app->keymap.len) return NULL;
    const Binding *b = &app->keymap.items[item->ref];
    return strcmp(b->keys, item->detail) == 0 ? b : NULL;
}

static void list_answer(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct KeyRecord *r = &app->win->key_record;
    *r = (struct KeyRecord){.on = true};
    const Binding *b = row_binding(app, item);
    if (b) {
        snprintf(r->action, sizeof r->action, "%s", b->action);
        snprintf(r->context, sizeof r->context, "%s", b->context);
        snprintf(r->replaces, sizeof r->replaces, "%s", b->keys);
        r->replaces_source = b->source;
    } else if (item->ref >= app->keymap.len && item->ref - app->keymap.len < app_action_count() &&
               !item->detail[0]) {
        snprintf(r->action, sizeof r->action, "%s",
                 app_action_name(item->ref - (u32)app->keymap.len));
    } else {
        r->on = false; // the keymap changed under the list
        return;
    }
    say_keys(app);
}

static void list_unbind(App *app, const PickItem *item) {
    const Binding *b = row_binding(app, item);
    if (!b) return;
    char keys[sizeof b->keys], title[64];
    snprintf(keys, sizeof keys, "%s", b->keys);
    app_action_title(b->action, title, sizeof title);
    if (!unbind(app, b->context, b->keys, b->source)) return;
    app_load_keymap(app);
    list_fill(app);
    app_set_status(app, "%s no longer runs %s", keys, title);
}

void act_edit_key_bindings(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    list_fill(app);
    picker_open_list(app, "Key bindings: an action or its keys", list_answer);
    Picker *p = &app->win->picker;
    p->two_lines = true;
    p->match_detail = true;
    p->remove = list_unbind;
}
