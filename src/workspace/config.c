#include "workspace/config.h"

#include "base/json.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

static void copy_str(char *dst, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    if (n) memcpy(dst, s.ptr, n);
    dst[n] = 0;
}

void settings_default(Settings *s) {
    memset(s, 0, sizeof *s);
    s->font_size = 13;
    s->tab_width = 4;
    s->indent_width = 4;
    s->show_sidebar = true;
    s->sidebar_width = 240;
    s->restore_session = true;
    s->semantic_highlighting = true;
    s->download_language_servers = true;
    s->file_icons = true;
    s->inline_blame = true;
    copy_str(s->theme, sizeof s->theme, S("wye-dark"));
}

bool settings_load(Settings *s, Str json, Arena *arena, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    if (root->type != JSON_OBJECT) {
        if (error) *error = S("settings must be a JSON object");
        return false;
    }
    s->font_size = (f32)CLAMP(json_num(json_get(root, "font_size"), s->font_size), 6, 72);
    s->tab_width = (u32)CLAMP(json_int(json_get(root, "tab_width"), s->tab_width), 1, 16);
    s->indent_width = (u32)CLAMP(json_int(json_get(root, "indent_width"), s->indent_width), 1, 16);
    s->use_tabs = json_bool(json_get(root, "use_tabs"), s->use_tabs);
    s->soft_wrap = json_bool(json_get(root, "soft_wrap"), s->soft_wrap);
    s->show_sidebar = json_bool(json_get(root, "show_sidebar"), s->show_sidebar);
    s->sidebar_width =
        (f32)CLAMP(json_num(json_get(root, "sidebar_width"), s->sidebar_width), 120, 800);
    s->restore_session = json_bool(json_get(root, "restore_session"), s->restore_session);
    s->format_on_save = json_bool(json_get(root, "format_on_save"), s->format_on_save);
    s->inlay_hints = json_bool(json_get(root, "inlay_hints"), s->inlay_hints);
    s->semantic_highlighting =
        json_bool(json_get(root, "semantic_highlighting"), s->semantic_highlighting);
    s->download_language_servers =
        json_bool(json_get(root, "download_language_servers"), s->download_language_servers);
    s->file_icons = json_bool(json_get(root, "file_icons"), s->file_icons);
    s->inline_blame = json_bool(json_get(root, "inline_blame"), s->inline_blame);
    s->tab_icons = json_bool(json_get(root, "tab_icons"), s->tab_icons);
    JsonValue *font = json_get(root, "font");
    if (font && font->type == JSON_STRING) copy_str(s->font, sizeof s->font, font->string);
    JsonValue *theme = json_get(root, "theme");
    if (theme && theme->type == JSON_STRING && theme->string.len)
        copy_str(s->theme, sizeof s->theme, theme->string);
    return true;
}

bool keymap_load(Keymap *km, Str json, Arena *arena, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    if (root->type != JSON_ARRAY) {
        if (error) *error = S("the keymap must be a JSON array of { context, bindings }");
        return false;
    }
    for (u32 i = 0; i < root->item_count; i++) {
        JsonValue *group = root->items[i];
        JsonValue *bindings = json_get(group, "bindings");
        if (!bindings || bindings->type != JSON_OBJECT) continue;
        Str context = json_str(json_get(group, "context"), S(""));
        for (u32 k = 0; k < bindings->member_count; k++) {
            KeyBinding b = {0};
            copy_str(b.keys, sizeof b.keys, bindings->members[k].key);
            copy_str(b.context, sizeof b.context, context);
            // null unbinds: the entry stays, with an empty action.
            copy_str(b.action, sizeof b.action, json_str(bindings->members[k].value, S("")));
            array_push(km, b);
        }
    }
    return true;
}

static const char *const k_color_names[THEME_COLOR_COUNT] = {
#define X(name) #name,
    THEME_COLORS(X)
#undef X
};

const char *theme_color_name(u32 index) {
    return index < THEME_COLOR_COUNT ? k_color_names[index] : "";
}

static const u32 k_dark[THEME_COLOR_COUNT] = {
    [THEME_background] = 0x1e2127ff,
    [THEME_text] = 0xd7dae0ff,
    [THEME_dim] = 0x5c6370ff,
    [THEME_gutter_line] = 0xffffff0f,
    [THEME_scrollbar] = 0xffffff38,
    [THEME_panel] = 0x14171cf5,
    [THEME_panel_border] = 0xffffff24,
    [THEME_good] = 0x66cc78ff,
    [THEME_warn] = 0xe6bf59ff,
    [THEME_bad] = 0xeb6161ff,
    [THEME_selection] = 0x436bb38c,
    [THEME_cursor] = 0x549effff,
    [THEME_line_highlight] = 0xffffff09,
    [THEME_find_match] = 0xe6bf5947,
    [THEME_find_current] = 0xf29933a6,
    [THEME_bracket] = 0xffffff29,
    [THEME_inlay] = 0x738094ff,
    [THEME_sidebar] = 0x191c21ff,
    [THEME_tab_active] = 0x1e2127ff,
    [THEME_tab_inactive] = 0x15181dff,
    [THEME_accent] = 0x549effff,
    [THEME_remote0] = 0xed7399ff,
    [THEME_remote1] = 0x73d199ff,
    [THEME_remote2] = 0xf2b859ff,
    [THEME_remote3] = 0xb38cf2ff,
    [THEME_remote4] = 0x66ccd9ff,
    [THEME_remote5] = 0xe6e673ff,
    [THEME_syn_keyword] = 0xc678ddff,
    [THEME_syn_string] = 0x98c379ff,
    [THEME_syn_comment] = 0x6b7280ff,
    [THEME_syn_number] = 0xd19a66ff,
    [THEME_syn_function] = 0x61afefff,
    [THEME_syn_type] = 0xe5c07bff,
    [THEME_syn_constant] = 0xd19a66ff,
    [THEME_syn_property] = 0xe06c75ff,
    [THEME_syn_operator] = 0x56b6c2ff,
    [THEME_syn_punctuation] = 0xabb2bfff,
    [THEME_syn_escape] = 0x56b6c2ff,
    [THEME_syn_label] = 0xe06c75ff,
    [THEME_syn_tag] = 0xe06c75ff,
    [THEME_syn_attribute] = 0xd19a66ff,
    [THEME_syn_title] = 0x61afefff,
    [THEME_syn_emphasis] = 0xc678ddff,
    [THEME_syn_strong] = 0xe5c07bff,
    [THEME_syn_link] = 0x56b6c2ff,
    [THEME_syn_literal] = 0x98c379ff,
};

static const u32 k_light[THEME_COLOR_COUNT] = {
    [THEME_background] = 0xfafafaff,
    [THEME_text] = 0x24292eff,
    [THEME_dim] = 0x8a929bff,
    [THEME_gutter_line] = 0x00000014,
    [THEME_scrollbar] = 0x00000038,
    [THEME_panel] = 0xeceef1f8,
    [THEME_panel_border] = 0x00000026,
    [THEME_good] = 0x2a9d4aff,
    [THEME_warn] = 0xb7791fff,
    [THEME_bad] = 0xd03a3aff,
    [THEME_selection] = 0x3b82f640,
    [THEME_cursor] = 0x1d6fe0ff,
    [THEME_line_highlight] = 0x0000000a,
    [THEME_find_match] = 0xf5c84266,
    [THEME_find_current] = 0xf59e0bb3,
    [THEME_bracket] = 0x00000024,
    [THEME_inlay] = 0x8a929bff,
    [THEME_sidebar] = 0xf0f1f3ff,
    [THEME_tab_active] = 0xfafafaff,
    [THEME_tab_inactive] = 0xe6e8ebff,
    [THEME_accent] = 0x1d6fe0ff,
    [THEME_remote0] = 0xd6336cff,
    [THEME_remote1] = 0x2f9e44ff,
    [THEME_remote2] = 0xe67700ff,
    [THEME_remote3] = 0x7048e8ff,
    [THEME_remote4] = 0x1098adff,
    [THEME_remote5] = 0x937a00ff,
    [THEME_syn_keyword] = 0xa626a4ff,
    [THEME_syn_string] = 0x50a14fff,
    [THEME_syn_comment] = 0x9ca0a8ff,
    [THEME_syn_number] = 0x986801ff,
    [THEME_syn_function] = 0x4078f2ff,
    [THEME_syn_type] = 0xc18401ff,
    [THEME_syn_constant] = 0x986801ff,
    [THEME_syn_property] = 0xe45649ff,
    [THEME_syn_operator] = 0x0184bcff,
    [THEME_syn_punctuation] = 0x50545cff,
    [THEME_syn_escape] = 0x0184bcff,
    [THEME_syn_label] = 0xe45649ff,
    [THEME_syn_tag] = 0xe45649ff,
    [THEME_syn_attribute] = 0x986801ff,
    [THEME_syn_title] = 0x4078f2ff,
    [THEME_syn_emphasis] = 0xa626a4ff,
    [THEME_syn_strong] = 0xc18401ff,
    [THEME_syn_link] = 0x0184bcff,
    [THEME_syn_literal] = 0x50a14fff,
};

bool theme_builtin(ThemeSpec *t, Str name) {
    const u32 *src = NULL;
    if (str_eq(name, S("wye-dark")))
        src = k_dark;
    else if (str_eq(name, S("wye-light")))
        src = k_light;
    if (!src) return false;
    copy_str(t->name, sizeof t->name, name);
    memcpy(t->colors, src, sizeof t->colors);
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_color(Str s, u32 *out) {
    if (s.len < 2 || s.ptr[0] != '#') return false;
    s = str_sub(s, 1, s.len);
    if (s.len != 3 && s.len != 6 && s.len != 8) return false;
    u32 digits[8];
    for (usize i = 0; i < s.len; i++) {
        int d = hex_digit(s.ptr[i]);
        if (d < 0) return false;
        digits[i] = (u32)d;
    }
    u32 v = 0;
    if (s.len == 3) {
        for (int i = 0; i < 3; i++) v = (v << 8) | (digits[i] * 17);
        v = (v << 8) | 0xff;
    } else {
        for (usize i = 0; i < s.len; i++) v = (v << 4) | digits[i];
        if (s.len == 6) v = (v << 8) | 0xff;
    }
    *out = v;
    return true;
}

bool theme_load(ThemeSpec *t, Str json, Arena *arena, Str *error) {
    JsonValue *root = json_parse(arena, json, error);
    if (!root) return false;
    JsonValue *colors = json_get(root, "colors");
    if (root->type != JSON_OBJECT || !colors || colors->type != JSON_OBJECT) {
        if (error) *error = S("a theme must be an object with a \"colors\" object");
        return false;
    }
    ThemeSpec next = *t;
    for (u32 i = 0; i < colors->member_count; i++) {
        Str key = colors->members[i].key;
        u32 value;
        if (!parse_color(json_str(colors->members[i].value, S("")), &value)) {
            if (error)
                *error = str_fmt(arena,
                                 "color \"%.*s\" must be \"#rgb\", \"#rrggbb\" or "
                                 "\"#rrggbbaa\"",
                                 STR_ARG(key));
            return false;
        }
        for (u32 c = 0; c < THEME_COLOR_COUNT; c++)
            if (str_eq(key, str_from_cstr(k_color_names[c]))) next.colors[c] = value;
    }
    JsonValue *name = json_get(root, "name");
    if (name && name->type == JSON_STRING) copy_str(next.name, sizeof next.name, name->string);
    *t = next;
    return true;
}

Str config_dir(Arena *arena) {
    const char *dir = getenv("WYE_CONFIG_DIR");
    if (dir && *dir) return str_dup(arena, str_from_cstr(dir));
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return str_fmt(arena, "%s/wye", xdg);
    const char *home = getenv("HOME");
    return str_fmt(arena, "%s/.config/wye", home && *home ? home : ".");
}

Str config_session_path(Arena *arena, Str project_root) {
    Str dir = config_dir(arena);
    return str_fmt(arena, "%.*s/sessions/%016llx.json", STR_ARG(dir),
                   (unsigned long long)str_hash(project_root));
}

Str config_data_dir(Arena *arena) {
    const char *own = getenv("WYE_DATA_DIR"), *config = getenv("WYE_CONFIG_DIR");
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (own && *own) return str_dup(arena, str_from_cstr(own));
    if (config && *config) return str_fmt(arena, "%s/data", config);
    if (xdg && *xdg) return str_fmt(arena, "%s/wye", xdg);
    return str_fmt(arena, "%s/.local/share/wye", home && *home ? home : "/tmp");
}

// trusted.json: a list of folders.
static char *trust_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/trusted.json", STR_ARG(config_dir(arena))));
}

bool config_is_trusted(Str folder) {
    ArenaMark scratch = scratch_begin(NULL);
    Str json;
    bool found = false;
    const JsonValue *list = os_read_file(scratch.arena, trust_file(scratch.arena), &json)
                                ? json_parse(scratch.arena, json, NULL)
                                : NULL;
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++) {
        Str t = json_str(list->items[i], S(""));
        found |= t.len > 1 && str_starts_with(folder, t) &&
                 (folder.len == t.len || folder.ptr[t.len] == '/');
    }
    scratch_end(scratch);
    return found;
}

void config_trust(Str folder) {
    if (config_is_trusted(folder)) return;
    ArenaMark scratch = scratch_begin(NULL);
    char *path = trust_file(scratch.arena);
    Str json;
    const JsonValue *list =
        os_read_file(scratch.arena, path, &json) ? json_parse(scratch.arena, json, NULL) : NULL;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_array(&w);
    for (u32 i = 0; list && list->type == JSON_ARRAY && i < list->item_count; i++)
        json_write_value(&w, list->items[i]);
    json_write_str(&w, folder);
    json_end_array(&w);
    mkdir(str_cstr(scratch.arena, config_dir(scratch.arena)), 0755);
    os_write_file(path, (Str){(const char *)out.items, out.len});
    array_free(&out);
    scratch_end(scratch);
}
