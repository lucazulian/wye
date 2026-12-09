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
#include "base/json.h"
#include "base/str.h"
#include "workspace/keycast.h"

typedef enum CursorShape { CURSOR_BAR, CURSOR_BLOCK, CURSOR_UNDERLINE, CURSOR_HOLLOW } CursorShape;

// Which blank characters get a mark: a dot for a space, an arrow for a tab,
// ¬ for the end of a line (that one only with "all" and "selection").
typedef enum ShowWhitespace {
    WHITESPACE_NONE,
    WHITESPACE_SELECTION, // inside the selections
    WHITESPACE_BOUNDARY,  // all but single spaces between words
    WHITESPACE_TRAILING,  // after the last character of a line
    WHITESPACE_ALL,
} ShowWhitespace;

// Where a panel goes, from "panel_positions". DOCK_DEFAULT: the side panels
// go where "sidebar_position" says, the terminal below the editors.
typedef enum DockSide { DOCK_DEFAULT, DOCK_LEFT, DOCK_RIGHT, DOCK_TOP, DOCK_BOTTOM } DockSide;

// The panels that can be placed: the side panels in the order of the app's
// SidePanel, then the terminal.
enum {
    PANEL_FILES,
    PANEL_GIT,
    PANEL_DEBUG,
    PANEL_COLLAB,
    PANEL_AGENT,
    PANEL_EXTENSIONS,
    PANEL_OUTLINE,
    PANEL_DATABASE,
    PANEL_TERMINAL,
    PANEL_COUNT
};
extern const char *const k_panel_names[PANEL_COUNT]; // the keys of "panel_positions"

// "review": how changes are compared and shown in a review (Ctrl+Shift+D, review-open).
typedef struct ReviewSettings {
    char base[200];        // what review-open offers first: "head", "merge-base" or a ref
    char base_branch[200]; // for "merge-base"; empty: the remote's HEAD, else main, else master
    u32 context;           // unchanged lines shown around a change, 0..20
    bool word_diff;        // words changed inside a line
    bool ignore_whitespace;
    bool collapse_reviewed; // a file marked reviewed folds to its header
    bool file_list;         // the list of files beside the diff
    bool comments;
    bool guide; // the steps of the guide are written by the model of "ai"; else by folder
} ReviewSettings;

typedef struct Settings {
    f32 font_size;  // points
    char font[512]; // the primary font: a family name or a path; empty for the built-in choice
    char font_fallbacks[4][256]; // tried after it, before the built-in ones
    char font_features[256];     // OpenType features, "calt=0,liga=0"; see fontset_set_features
    f32 line_height;             // times the size; 0 for the default
    char ui_font[512];           // for everything around the text; empty: the same as the text
    f32 ui_font_size;            // points; 0: the same as the text
    char ui_font_features[256];
    u8 cursor_shape; // CursorShape
    bool cursor_blink;
    f32 cursor_width; // points, of the bar
    bool sidebar_right;
    u8 panel_dock[PANEL_COUNT]; // DockSide of each panel
    f32 ui_row_padding;         // points added to a line of text in lists, tabs and bars
    f32 ui_radius;              // points, of rounded corners
    bool line_numbers;
    bool highlight_current_line;
    u8 show_whitespace; // ShowWhitespace
    bool show_tab_bar;
    bool breadcrumbs;   // the file and the symbols around the cursor, under the tab bar
    bool sticky_scroll; // the headers of the scopes around the top line stay at the top
    bool show_status_bar;
    f32 scrollbar_width;         // points
    bool scroll_invert_vertical; // the wheel and the trackpad move the other way
    bool scroll_invert_horizontal;
    u32 tab_width;
    u32 indent_width;
    bool use_tabs;
    bool soft_wrap;
    bool show_sidebar;
    f32 sidebar_width; // points
    bool restore_session;
    bool format_on_save;
    // Applied when saving, before formatting. Markdown keeps two spaces at the end of a line,
    // since they are a line break there.
    bool remove_trailing_whitespace_on_save;
    bool ensure_final_newline_on_save;
    bool inlay_hints;
    bool semantic_highlighting;
    bool download_language_servers;
    bool file_icons;            // in the file tree and the file finder
    bool file_icon_colors;      // each kind in a color of its own
    bool inline_blame;          // who wrote the line of the cursor
    bool tab_icons;             // in the tabs as well
    bool tree_indent_guides;    // a vertical line under each open folder of the file tree
    KeycastSettings keystrokes; // the keys pressed, shown on screen ("keystrokes")
    ReviewSettings review;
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
// clang-format off
#define THEME_COLORS(X)   \
    X(background)         \
    X(text)               \
    X(dim)                \
    X(gutter_line)        \
    X(scrollbar)          \
    X(panel)              \
    X(panel_border)       \
    X(good)               \
    X(warn)               \
    X(bad)                \
    X(selection)          \
    X(cursor)             \
    X(line_highlight)     \
    X(find_match)         \
    X(find_current)       \
    X(bracket)            \
    X(inlay)              \
    X(sidebar)            \
    X(tab_active)         \
    X(tab_inactive)       \
    X(accent)             \
    X(remote0)            \
    X(remote1)            \
    X(remote2)            \
    X(remote3)            \
    X(remote4)            \
    X(remote5)            \
    X(prediction_added)   \
    X(prediction_removed) \
    X(diff_word_added)    \
    X(diff_word_removed)  \
    X(syn_keyword)        \
    X(syn_string)         \
    X(syn_comment)        \
    X(syn_number)         \
    X(syn_function)       \
    X(syn_type)           \
    X(syn_constant)       \
    X(syn_property)       \
    X(syn_operator)       \
    X(syn_punctuation)    \
    X(syn_escape)         \
    X(syn_label)          \
    X(syn_tag)            \
    X(syn_attribute)      \
    X(syn_title)          \
    X(syn_emphasis)       \
    X(syn_strong)         \
    X(syn_link)           \
    X(syn_literal)
// clang-format on

enum {
#define X(name) THEME_##name,
    THEME_COLORS(X)
#undef X
        THEME_COLOR_COUNT
};

// Font styles a theme can give a color's text (only the syn_* colors use them).
enum { THEME_STYLE_SET = 0x80, THEME_STYLE_BOLD = 1, THEME_STYLE_ITALIC = 2 };

#define THEME_MAX_ICONS 64

typedef struct ThemeSpec {
    char name[64];
    u32 colors[THEME_COLOR_COUNT]; // 0xRRGGBBAA
    u8 styles[THEME_COLOR_COUNT];  // THEME_STYLE_*; 0 keeps the built-in style
    // Colors of file icons by kind ("rust", "folder", "markdown"...) or by the
    // name of a folder ("src", "tests").
    struct {
        char name[32];
        u32 color;
    } icons[THEME_MAX_ICONS];
    u32 icon_count;
} ThemeSpec;

// Built-in themes: "wye-dark" and "wye-light". False for an unknown name.
bool theme_builtin(ThemeSpec *t, Str name);
// Applies { "name": "...", "colors": { "background": "#1e2127", ... },
// "styles": { "syn_keyword": "bold", "syn_comment": "italic" },
// "icons": { "rust": "#dea584", "src": "#..." } } on top of *t.
// Colors are "#rgb", "#rrggbb" or "#rrggbbaa"; styles "normal", "bold",
// "italic" or "bold italic". Every part is optional.
bool theme_load(ThemeSpec *t, Str json, Arena *arena, Str *error);
// Applies the "theme_overrides" of the settings for the theme named theme. Like Zed, the
// object can hold a part per theme name, with colors written directly in it:
//   { "colors": {...}, "wye-dark": { "dim": "#dcdcdc", "styles": {...} } }
// The parts outside any theme name apply to every theme, then the theme's own part. Color
// names may also be written directly at the top. A value that is not valid, in any part,
// leaves *t unchanged.
bool theme_apply_overrides(ThemeSpec *t, const JsonValue *over, Str theme, Arena *arena,
                           Str *error);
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
