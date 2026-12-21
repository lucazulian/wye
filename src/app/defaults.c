// The defaults, to read: Wye > Settings > Open Default Settings and Open Default Keymap. Both
// are written from what the code uses (settings_default and the writers of each module, the
// table of default keys), so they cannot drift from it, and shown read-only: what a person
// changes goes in settings.json and keymap.json.
#include "app/app.h"

#include "ext/extension.h"

#include "ai/provider.h"
#include "ai/tools.h"
#include "base/json.h"
#include "language/language.h"
#include "predict/predict.h"
#include "text/buffer.h"
#include "voice/voice.h"
#include "workspace/config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_titles[] = {"Default Settings", "Default Keymap"};

static void empty_object(JsonWriter *w, const char *key) {
    json_key(w, key);
    json_begin_object(w);
    json_end_object(w);
}

// What each language sets before the person's settings: only those that set something.
static void write_languages(App *app, JsonWriter *w) {
    json_key(w, "languages");
    json_begin_object(w);
    for (u32 i = 0; i < registry_count(app->languages); i++) {
        const Language *lang = registry_at(app->languages, i);
        LanguageSettings d = language_default_settings(lang);
        if (!d.tab_width && !d.indent_width && d.use_tabs < 0 && !d.format_on_save) continue;
        ArenaMark scratch = scratch_begin(NULL);
        json_key(w, str_cstr(scratch.arena, language_name(lang)));
        scratch_end(scratch);
        json_begin_object(w);
        if (d.tab_width) {
            json_key(w, "tab_width");
            json_write_int(w, d.tab_width);
        }
        if (d.indent_width) {
            json_key(w, "indent_width");
            json_write_int(w, d.indent_width);
        }
        if (d.use_tabs >= 0) {
            json_key(w, "use_tabs");
            json_write_bool(w, d.use_tabs > 0);
        }
        if (d.format_on_save) {
            json_key(w, "format_on_save");
            json_write_bool(w, d.format_on_save > 0);
        }
        json_end_object(w);
    }
    json_end_object(w);
}

// The members of "collab", as collab_configure reads them with nothing set.
static void write_collab(JsonWriter *w) {
    const char *user = getenv("USER");
    json_key(w, "collab");
    json_begin_object(w);
    json_key(w, "relay");
    json_write_str(w, S(""));
    json_key(w, "name");
    json_write_str(w, str_from_cstr(user && *user ? user : "someone"));
    json_key(w, "read_only");
    json_write_bool(w, false);
    json_key(w, "listen_port");
    json_write_int(w, 0);
    json_end_object(w);
}

// "ai": the provider's configuration, then what the agent panel reads (agent_configure).
static void write_ai(JsonWriter *w) {
    AiConfig c = {0};
    ai_config_default(&c);
    json_key(w, "ai");
    json_begin_object(w);
    ai_config_write(w, &c);
    json_key(w, "notify_command");
    json_begin_array(w);
    json_end_array(w);
    json_key(w, "keep_threads");
    json_write_bool(w, true);
    json_key(w, "project_rules");
    json_write_bool(w, true);
    json_key(w, "permission_mode");
    json_write_str(w, S("ask"));
    json_key(w, "command_network");
    json_write_bool(w, false);
    json_key(w, "command_timeout");
    json_write_int(w, TOOL_COMMAND_TIMEOUT);
    json_key(w, "allowed_commands");
    json_begin_array(w);
    json_end_array(w);
    json_key(w, "denied_commands");
    json_begin_array(w);
    json_end_array(w);
    json_key(w, "web");
    json_begin_object(w);
    json_key(w, "search");
    json_write_str(w, S("none"));
    json_key(w, "search_url");
    json_write_str(w, S(""));
    json_key(w, "allowed_sites");
    json_begin_array(w);
    json_end_array(w);
    json_key(w, "denied_sites");
    json_begin_array(w);
    json_end_array(w);
    json_end_object(w);
    json_key(w, "browser");
    json_begin_object(w);
    json_key(w, "enabled");
    json_write_bool(w, true);
    json_key(w, "program");
    json_write_str(w, S(""));
    json_key(w, "viewport");
    json_begin_array(w);
    json_write_int(w, 1280);
    json_write_int(w, 800);
    json_end_array(w);
    json_key(w, "record");
    json_write_bool(w, false);
    json_key(w, "idle_close");
    json_write_int(w, 600);
    json_key(w, "offer_to_external_agents");
    json_write_bool(w, true);
    json_end_object(w);
    json_key(w, "max_delegates");
    json_write_int(w, AGENT_DELEGATES);
    json_key(w, "follow");
    json_write_bool(w, false);
    json_key(w, "change_highlight_ms");
    json_write_int(w, AGENT_TINT_MS);
    json_key(w, "default_profile");
    json_write_str(w, S("write"));
    empty_object(w, "profiles");
    json_end_object(w);
    ai_config_free(&c);
}

// "extensions": what each installed extension's manifest declares, with its defaults.
static void write_extensions(App *app, JsonWriter *w) {
    json_key(w, "extensions");
    json_begin_object(w);
    for (u32 i = 0; i < ext_installed_count(app); i++) {
        const char *id;
        const Extension *ext = ext_installed(app, i, &id);
        if (!ext || !ext->setting_count) continue;
        json_key(w, id);
        json_begin_object(w);
        for (u32 k = 0; k < ext->setting_count; k++) {
            const JsonValue *v = ext->settings[k].fallback;
            ArenaMark scratch = scratch_begin(NULL);
            json_key(w, str_cstr(scratch.arena, ext->settings[k].key));
            scratch_end(scratch);
            if (v->type == JSON_STRING)
                json_write_str(w, v->string);
            else if (v->type == JSON_NUMBER)
                json_write_num(w, v->number);
            else
                json_write_bool(w, v->boolean);
        }
        json_end_object(w);
    }
    json_end_object(w);
}

Str app_default_settings(App *app, Arena *arena) {
    ByteBuf out = {0};
    const char *head =
        "// Wye's default settings, read-only. To change one, copy it into settings.json\n"
        "// (Wye > Settings > Open Settings): a key there wins over the value here.\n"
        "// documentation/settings.md says what each key does and the values it takes.\n";
    array_append(&out, (const u8 *)head, strlen(head));
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_object(&w);
    Settings s;
    settings_default(&s);
    settings_write(&w, &s);
    write_languages(app, &w);
    empty_object(&w, "theme_overrides");
    // The built-in language servers are not settings: "lsp" changes or adds to them.
    empty_object(&w, "lsp");
    write_collab(&w);
    write_ai(&w);
    json_key(&w, "inline_completions");
    json_write_bool(&w, true);
    PredictSettings predict;
    predict_settings_parse(NULL, &predict);
    json_key(&w, "edit_predictions");
    json_begin_object(&w);
    predict_settings_write(&w, &predict);
    json_end_object(&w);
    predict_settings_free(&predict);
    VoiceSettings voice;
    voice_settings_parse(NULL, &voice);
    json_key(&w, "voice");
    json_begin_object(&w);
    voice_settings_write(&w, &voice);
    json_end_object(&w);
    voice_settings_free(&voice);
    empty_object(&w, "mcp_servers");
    write_extensions(app, &w);
    empty_object(&w, "agents");
    empty_object(&w, "data_sources");
    json_end_object(&w);
    array_push(&out, '\n');
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

// The default keys in the order they are tried: one group for each run of bindings with the
// same context, so the file read as a keymap.json would find what the defaults find.
static Str default_keymap(Arena *arena) {
    ByteBuf out = {0};
    const char *head =
        "// Wye's default key bindings, read-only, in the order they are tried. Yours go in\n"
        "// keymap.json (Wye > Settings > Open Keymap) and win over these; null unbinds a key.\n"
        "// \"cmd\" is Command on macOS and Control elsewhere. See documentation/keymap.md.\n";
    array_append(&out, (const u8 *)head, strlen(head));
    JsonWriter w = json_writer_pretty(&out, 4);
    json_begin_array(&w);
    const char *group = NULL;
    for (u32 i = 0; i < app_default_binding_count(); i++) {
        const char *keys, *context, *action;
        app_default_binding_at(i, &keys, &context, &action);
        context = context ? context : "";
        if (!group || strcmp(group, context) != 0) {
            if (group) {
                json_end_object(&w);
                json_end_object(&w);
            }
            json_begin_object(&w);
            if (context[0]) {
                json_key(&w, "context");
                json_write_str(&w, str_from_cstr(context));
            }
            json_key(&w, "bindings");
            json_begin_object(&w);
            group = context;
        }
        json_key(&w, keys);
        json_write_str(&w, str_from_cstr(action));
    }
    if (group) {
        json_end_object(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    array_push(&out, '\n');
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

static bool refuse_edit(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    app_set_status(user, "the defaults are read-only: copy what you want to change into your file");
    return false;
}

// which: 0 the settings, 1 the keymap. A tab already open is shown again rather than doubled.
void act_open_defaults(App *app, int which, int b) {
    UNUSED(b);
    const char *title = k_titles[which ? 1 : 0];
    for (usize i = 0; i < app->docs.len; i++) {
        OpenDoc *od = app->docs.items[i];
        if (od->path || !od->title || strcmp(od->title, title) != 0 || !od->views) continue;
        Tab *shown = app_doc_tab(app, od, false, false);
        if (shown) {
            app_reveal_tab(app, shown);
            app->win->focus = FOCUS_EDITOR;
            return;
        }
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = which ? default_keymap(scratch.arena) : app_default_settings(app, scratch.arena);
    OpenDoc *od = app_add_revision(app, text, title, which ? "keymap.jsonc" : "settings.jsonc");
    buf_set_edit_filter(od->doc->buf, refuse_edit, app);
    app_show_doc(app, od);
    app->win->focus = FOCUS_EDITOR;
    scratch_end(scratch);
}
