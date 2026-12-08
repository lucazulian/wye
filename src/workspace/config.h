// workspace/config: settings, keymap and themes, read from JSON files.
//
// Files live in the configuration folder (config_dir): settings.json,
// keymap.json and themes/<name>.json. They are JSON with comments and
// trailing commas allowed. Everything is optional: a missing file or key
// keeps the default, an unknown key is ignored, and a file that does not
// parse leaves the previous values in place and reports why.
#ifndef WYE_CONFIG_H
#define WYE_CONFIG_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

typedef struct Settings {
    f32 font_size;  // points
    char font[512]; // path of the primary font; empty for the built-in choice
    u32 tab_width;
    u32 indent_width;
    bool use_tabs;
    bool soft_wrap;
    bool show_sidebar;
    f32 sidebar_width; // points
    bool restore_session;
    bool format_on_save;
    bool inlay_hints;
    bool semantic_highlighting;
    bool download_language_servers;
    bool file_icons; // in the file tree and the file finder
    bool inline_blame; // who wrote the line of the cursor
    bool tab_icons;  // in the tabs as well
    char theme[64];
} Settings;

void settings_default(Settings *s);
// Applies the keys present in json on top of *s.
bool settings_load(Settings *s, Str json, Arena *arena, Str *error);

typedef struct KeyBinding {
    char keys[40];    // "cmd-shift-p"
    char context[16]; // "" for anywhere
    char action[48];  // "" unbinds the keys
} KeyBinding;

typedef Array(KeyBinding) Keymap;

// Appends the bindings of a keymap file:
//   [ { "context": "editor", "bindings": { "cmd-d": "select-next-occurrence" } } ]
bool keymap_load(Keymap *km, Str json, Arena *arena, Str *error);

// Theme colors, in a fixed order shared with the application's Theme struct.
#define THEME_COLORS(X)                                                                            \
    X(background)                                                                                  \
    X(text)                                                                                        \
    X(dim)                                                                                         \
    X(gutter_line)                                                                                 \
    X(scrollbar)                                                                                   \
    X(panel)                                                                                       \
    X(panel_border) X(good) X(warn) X(bad) X(selection) X(cursor) X(line_highlight) X(find_match)  \
        X(find_current) X(bracket) X(inlay) X(sidebar) X(tab_active) X(tab_inactive) X(accent)     \
            X(remote0) X(remote1) X(remote2) X(remote3) X(remote4) X(remote5) X(syn_keyword)       \
                X(syn_string) X(syn_comment) X(syn_number) X(syn_function) X(syn_type)             \
                    X(syn_constant) X(syn_property) X(syn_operator) X(syn_punctuation)             \
                        X(syn_escape) X(syn_label) X(syn_tag) X(syn_attribute) X(syn_title)        \
                            X(syn_emphasis) X(syn_strong) X(syn_link) X(syn_literal)

enum {
#define X(name) THEME_##name,
    THEME_COLORS(X)
#undef X
        THEME_COLOR_COUNT
};

typedef struct ThemeSpec {
    char name[64];
    u32 colors[THEME_COLOR_COUNT]; // 0xRRGGBBAA
} ThemeSpec;

// Built-in themes: "wye-dark" and "wye-light". False for an unknown name.
bool theme_builtin(ThemeSpec *t, Str name);
// Applies { "name": "...", "colors": { "background": "#1e2127", ... } } on
// top of *t. Colors are "#rgb", "#rrggbb" or "#rrggbbaa".
bool theme_load(ThemeSpec *t, Str json, Arena *arena, Str *error);
const char *theme_color_name(u32 index);

// $WYE_CONFIG_DIR, else $XDG_CONFIG_HOME/wye, else ~/.config/wye.
Str config_dir(Arena *arena);
// Where downloaded programs are kept: $WYE_DATA_DIR, else <$WYE_CONFIG_DIR>/data,
// else $XDG_DATA_HOME/wye, else ~/.local/share/wye.
Str config_data_dir(Arena *arena);
// Whether the person trusted this folder, or one above it, to run its code.
bool config_is_trusted(Str folder);
void config_trust(Str folder);
// Where the session of a project is kept: <config_dir>/sessions/<hash>.json.
Str config_session_path(Arena *arena, Str project_root);

#endif
