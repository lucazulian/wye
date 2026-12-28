// Extension manifests on arbitrary bytes: parsing never crashes, and what is accepted is safe
// to make names, paths, events and permissions of.
//
// Random bytes are rarely even JSON, so the input is used twice: as a manifest as it is, and
// as choices among pieces of manifests, the keys of both versions of the API among them.
#include "base/arena.h"
#include "base/array.h"
#include "ext/extension.h"

#include <stdio.h>
#include <stdlib.h>

static void check_manifest(Str text) {
    char error[200];
    Extension *ext = extension_parse(text, error, sizeof error);
    if (!ext) {
        ASSERT(error[0]);
        return;
    }
    // What was accepted is safe to make names and paths of.
    ASSERT(extension_id_ok(ext->id));
    if (ext->module_path.len) ASSERT(extension_path_ok(ext->module_path));
    for (u32 i = 0; i < ext->language_count; i++) {
        const ExtLanguage *lang = &ext->languages[i];
        ASSERT(lang->name.len && lang->name.len < 32);
        if (lang->grammar.len) ASSERT(extension_path_ok(lang->grammar) && ext->native);
        if (lang->lsp) ASSERT(ext->native);
        if (lang->queries.len) ASSERT(extension_path_ok(lang->queries));
    }
    for (u32 i = 0; i < ext->theme_count; i++) ASSERT(extension_path_ok(ext->themes[i].path));
    for (u32 i = 0; i < ext->command_count; i++)
        ASSERT(4 + ext->id.len + 1 + ext->commands[i].id.len <= 47 && ext->commands[i].title.len);
    ASSERT(ext->api >= 1 && ext->api <= EXT_API_VERSION);
    for (u32 i = 0; i < ext->setting_count; i++)
        ASSERT(ext->settings[i].key.len && ext->settings[i].fallback);
    // Events are functions of a version 2 module, and their filters are usable as they are.
    if (ext->event_count) ASSERT(ext->api >= 2 && ext->module_path.len);
    for (u32 i = 0; i < ext->event_count; i++) {
        const ExtEvent *event = &ext->events[i];
        ASSERT(event->on < EXT_EVENT_KINDS && event->function.len && event->function.len <= 64);
        ASSERT(ext_event_name(event->on)[0]);
        if (event->on == EXT_ON_PROJECT_OPEN) ASSERT(!event->language_count && !event->path_count);
        for (u32 k = 0; k < event->path_count; k++)
            ASSERT(event->paths[k].len && str_find_char(event->paths[k], ',') == STR_NPOS);
        ext_event_matches(event, S("c"), S("src/a.c"));
        ext_event_matches(event, S(""), S(""));
    }
    // What was accepted as a permission is what the checks at run time take, and nothing a
    // manifest may not list got through.
    const ExtPermissions *may = &ext->permissions;
    if (may->exec_count || may->net_count || may->action_count) ASSERT(ext->api >= 2);
    for (u32 i = 0; i < may->exec_count; i++) {
        ASSERT(ext_may_exec(ext, may->exec[i]));
        ASSERT(str_find_char(may->exec[i], '/') == STR_NPOS && may->exec[i].len);
    }
    Arena *arena = arena_new(0);
    for (u32 i = 0; i < may->net_count; i++)
        ASSERT(ext_may_reach(ext, str_fmt(arena, "https://%.*s/x", STR_ARG(may->net[i]))));
    for (u32 i = 0; i < may->action_count; i++) {
        ASSERT(!ext_action_forbidden(may->actions[i]));
        ASSERT(ext_may_act(ext, may->actions[i]));
    }
    ASSERT(!ext_may_act(ext, S("install-extension:/tmp/x")) && !ext_may_act(ext, S("ext:a.b")));
    ASSERT(!ext_asks_more(ext, ext) || ext->native);
    ext_permissions_text(arena, &ext->permissions);
    arena_free(arena);
    extension_free(ext);
}

// Manifests out of pieces: random bytes are rarely even JSON.
static void manifest_from_tokens(const u8 *data, usize size, ByteBuf *out) {
    static const char *const tokens[] = {
        "{",
        "}",
        "[",
        "]",
        ",",
        ":",
        "\"id\"",
        "\"a\"",
        "\"name\"",
        "\"module\"",
        "\"m.wasm\"",
        "\"languages\"",
        "\"themes\"",
        "\"commands\"",
        "\"path\"",
        "\"title\"",
        "\"grammar\"",
        "\"queries\"",
        "\"extensions\"",
        "\"filenames\"",
        "\"lsp\"",
        "\"command\"",
        "\"keys\"",
        "\"menu\"",
        "\"function\"",
        "\"symbol\"",
        "\"../x\"",
        "\"/abs\"",
        "\"a/b\"",
        "\"q\"",
        "\"Edit\"",
        "\"ctrl-alt-u\"",
        "\"x y\"",
        "\"\"",
        "true",
        "7",
        "null",
        "\"tab_width\"",
        "\"use_tabs\"",
        "{\"id\":\"ok\",",
        "\"commands\":[{\"id\":\"c\",\"title\":\"C\"}]",
        "\"languages\":[{\"name\":\"q\",",
        "\"themes\":[{\"name\":\"t\",\"path\":\"t.json\"}]",
        // Version 2: settings and events.
        "\"api\"",
        "2",
        "\"api\":2,\"module\":\"m.wasm\",",
        "\"settings\"",
        "\"type\"",
        "\"default\"",
        "\"description\"",
        "\"string\"",
        "\"number\"",
        "\"boolean\"",
        "\"settings\":{\"k\":{\"type\":\"string\",\"default\":\"v\"}}",
        "\"events\"",
        "\"on\"",
        "\"paths\"",
        "\"will-save\"",
        "\"project-open\"",
        "\"change\"",
        "\"**/*.c\"",
        "\"a,b\"",
        "\"!x\"",
        "\"events\":[{\"on\":\"save\",\"function\":\"f\"",
        // Permissions.
        "\"permissions\"",
        "\"exec\"",
        "\"net\"",
        "\"actions\"",
        "\"tr\"",
        "\"a.org\"",
        "\"save\"",
        "\"theme:*\"",
        "\"install-extension:x\"",
        "\"trust-folder\"",
        "\"permissions\":{\"exec\":[\"tr\"],\"net\":[\"a.org\"],\"actions\":[\"save\"]}",
    };
    for (usize i = 0; i < size; i++) {
        const char *token = tokens[data[i] % ARRAY_LEN(tokens)];
        array_append(out, (const u8 *)token, strlen(token));
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    check_manifest((Str){(const char *)data, size});
    ByteBuf text = {0};
    manifest_from_tokens(data, size, &text);
    check_manifest((Str){(const char *)text.items, text.len});
    array_free(&text);
    return 0;
}
