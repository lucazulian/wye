// workspace/settings_schema: what each key of settings.json is. Its type, its range or the
// values it takes, the group it is shown in and one line that says what it does.
//
// One table of rows per module that reads settings. This module's own, SETTINGS_SCHEMA below,
// covers what settings_load reads and settings_write writes, and settings_load takes its ranges
// from it, so the Settings tab and the file cannot disagree. Modules above this one (the agent,
// edit predictions, voice input) and the application have tables of their own made of the same
// rows. A unit test checks that every key a module writes has a row, and every row a key.
//
// Keys are paths through objects, written with dots: "cursor.width" is "width" in "cursor".
#ifndef WYE_SETTINGS_SCHEMA_H
#define WYE_SETTINGS_SCHEMA_H

#include "base/arena.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"

typedef enum SettingKind {
    SETTING_BOOL,
    SETTING_ENUM,       // one of `values`; "true" and "false" there are written as booleans
    SETTING_NUMBER,     // min..max; the words of `values` are accepted too ("comfortable")
    SETTING_STRING,     // free text: a path, a name, a URL
    SETTING_FONT,       // a font's family name or a path to its file
    SETTING_COLOR,      // "#rgb", "#rrggbb" or "#rrggbbaa"
    SETTING_THEME,      // the name of a theme
    SETTING_ICON_THEME, // the name of an icon theme
    SETTING_STRINGS,    // a list of strings
    SETTING_NUMBERS,    // a list of numbers, each in min..max
    SETTING_OBJECT,     // anything else: edited in settings.json
} SettingKind;

enum {
    SETTING_INTEGER = 1,  // a whole number: a fraction is cut off
    SETTING_ZERO = 2,     // 0 or less is 0, which follows something else; otherwise min..max
    SETTING_IGNORE = 4,   // out of range, the value is not used rather than brought within it
    SETTING_LANGUAGE = 8, // "languages": { "NAME": { KEY } } can set it for one language
    SETTING_ALIAS = 16,   // another key, listed, sets the same value; this one is not shown
};

typedef struct SettingRow {
    const char *key;         // "cursor.width"
    const char *group;       // one of settings_groups()
    const char *values;      // "bar|block|underline|hollow", or NULL
    const char *description; // one sentence
    f64 min, max;
    u8 kind;  // SettingKind
    u8 flags; // SETTING_INTEGER...
} SettingRow;

#define SETTING_BAUDS                                                                              \
    "300|600|1200|2400|4800|9600|19200|38400|57600|115200|230400|460800|500000|921600|1000000|"    \
    "1500000|2000000|3000000"

// X(id, key, kind, flags, group, min, max, values, description), in the order settings_write
// writes the keys. min and max matter for numbers only; the names of limits in them are those of
// workspace/config.h.
// clang-format off
#define SETTINGS_SCHEMA(X) \
    X(font_size, "font_size", NUMBER, 0, "Fonts", 6, 72, NULL, "Size of the text, in points") \
    X(font, "font", FONT, 0, "Fonts", 0, 0, NULL, "The font of the text, a family name or a path; empty for the built-in one") \
    X(font_fallbacks, "font_fallbacks", STRINGS, 0, "Fonts", 0, 4, NULL, "Fonts tried in order for characters the font does not have, at most 4") \
    X(font_features, "font_features", STRING, 0, "Fonts", 0, 0, NULL, "OpenType features of the text font, such as \"calt=0,ss01\"") \
    X(ligatures, "ligatures", BOOL, 0, "Fonts", 0, 0, NULL, "Ligatures of the text font; off adds calt=0,liga=0,dlig=0 to the features") \
    X(line_height, "line_height", NUMBER, 0, "Fonts", 1, 3, "comfortable|compact", "Height of a line, a multiple of the size; \"compact\" is 1.25") \
    X(ui_font, "ui_font", FONT, 0, "Fonts", 0, 0, NULL, "The font of everything around the text; empty for the system's, \"text\" for the text's") \
    X(ui_font_size, "ui_font_size", NUMBER, SETTING_ZERO, "Fonts", 6, 48, NULL, "Size of the interface font, in points; 0 follows the text") \
    X(ui_font_features, "ui_font_features", STRING, 0, "Fonts", 0, 0, NULL, "OpenType features of the interface font") \
    X(cursor_shape, "cursor.shape", ENUM, 0, "Cursor", 0, 0, "bar|block|underline|hollow", "The shape of the cursor") \
    X(cursor_blink, "cursor.blink", BOOL, 0, "Cursor", 0, 0, NULL, "Whether the cursor blinks") \
    X(cursor_width, "cursor.width", NUMBER, 0, "Cursor", 1, 8, NULL, "Width of the bar cursor, in points") \
    X(tab_width, "tab_width", NUMBER, SETTING_INTEGER | SETTING_LANGUAGE, "Editing", 1, 16, NULL, "How many columns a tab character takes") \
    X(indent_width, "indent_width", NUMBER, SETTING_INTEGER | SETTING_LANGUAGE, "Editing", 1, 16, NULL, "How many columns one level of indentation is") \
    X(use_tabs, "use_tabs", BOOL, SETTING_LANGUAGE, "Editing", 0, 0, NULL, "Indent with tab characters rather than spaces") \
    X(soft_wrap, "soft_wrap", BOOL, 0, "Editing", 0, 0, NULL, "Wrap long lines at the edge of the view") \
    X(line_numbers, "line_numbers", BOOL, SETTING_ALIAS, "Display", 0, 0, NULL, "Line numbers in the gutter") \
    X(relative_line_numbers, "relative_line_numbers", BOOL, 0, "Display", 0, 0, NULL, "Each number is the distance from the cursor's line") \
    X(gutter_line_numbers, "gutter.line_numbers", BOOL, 0, "Display", 0, 0, NULL, "Line numbers in the gutter") \
    X(gutter_folds, "gutter.folds", BOOL, 0, "Display", 0, 0, NULL, "The mark of a folded line in the gutter") \
    X(gutter_runnables, "gutter.runnables", BOOL, 0, "Display", 0, 0, NULL, "The triangle of a test or a main that can be run") \
    X(gutter_coverage, "gutter.coverage", BOOL, 0, "Display", 0, 0, NULL, "The marks of the lines the tests ran, or did not, when a coverage report is loaded") \
    X(gutter_digits, "gutter.min_line_number_digits", NUMBER, SETTING_INTEGER, "Display", 1, 10, NULL, "The gutter is at least this many digits wide") \
    X(git_gutter, "git.git_gutter", ENUM, 0, "Display", 0, 0, "tracked_files|hide", "The bars of lines changed since the last commit") \
    X(git_blame_gutter, "git.blame_gutter", BOOL, 0, "Git", 0, 0, NULL, "A column after the line numbers saying who last changed each line") \
    X(git_commit_message_ai, "git.commit_message_ai", BOOL, 0, "Git", 0, 0, NULL, "Write Message sends the staged changes to the model of \"ai\"") \
    X(git_sign_off, "git.sign_off", BOOL, 0, "Git", 0, 0, NULL, "Commits end with a Signed-off-by line") \
    X(git_pull, "git.pull", ENUM, 0, "Git", 0, 0, "ff-only|rebase|merge", "What Pull does when both sides moved") \
    X(git_hosting, "git.hosting", ENUM, 0, "Git", 0, 0, "github|gitlab|none", "The service of a host that is not github.com, gitlab.com or bitbucket.org; none asks nothing") \
    X(git_hosting_api, "git.hosting_api", STRING, 0, "Git", 0, 0, NULL, "The API of an installation of your own; empty for the service's") \
    X(vertical_scroll_margin, "vertical_scroll_margin", NUMBER, SETTING_INTEGER, "Layout", 0, 32, NULL, "Lines kept between the cursor and the top or bottom of the view") \
    X(horizontal_scroll_margin, "horizontal_scroll_margin", NUMBER, SETTING_INTEGER, "Layout", 0, 32, NULL, "Columns kept beside the cursor as the view follows it") \
    X(scroll_beyond_last_line, "scroll_beyond_last_line", ENUM, 0, "Layout", 0, 0, "one_page|off|vertical_scroll_margin", "How far the text scrolls past its last line") \
    X(scrollbar_show, "scrollbar.show", ENUM, 0, "Layout", 0, 0, "auto|never|always", "When scroll bars show") \
    X(scrollbar_git_diff, "scrollbar.git_diff", BOOL, 0, "Display", 0, 0, NULL, "Changed lines marked on an editor's scroll bar") \
    X(scrollbar_diagnostics, "scrollbar.diagnostics", ENUM, 0, "Display", 0, 0, "none|error|warning|information|all", "Which diagnostics are marked on the scroll bar") \
    X(scrollbar_search_results, "scrollbar.search_results", BOOL, 0, "Display", 0, 0, NULL, "The matches of the find bar marked on the scroll bar") \
    X(indent_guides, "indent_guides.enabled", BOOL, 0, "Display", 0, 0, NULL, "A thin line at each level of indentation") \
    X(colorize_brackets, "colorize_brackets", BOOL, 0, "Display", 0, 0, NULL, "Brackets in a color by how deep they are nested") \
    X(inline_diagnostics, "diagnostics.inline.enabled", BOOL, 0, "Display", 0, 0, NULL, "The worst diagnostic of a line written after its text") \
    X(problems_include_warnings, "diagnostics.include_warnings", BOOL, 0, "Language servers", 0, 0, NULL, "The Problems view lists warnings as well as errors") \
    X(color_swatches, "color_swatches", BOOL, 0, "Display", 0, 0, NULL, "A square of its color before a color written in a stylesheet") \
    X(minimap_show, "minimap.show", ENUM, 0, "Display", 0, 0, "never|always", "The whole file in small beside the scroll bar") \
    X(preview_tabs, "preview_tabs.enabled", BOOL, 0, "Display", 0, 0, NULL, "A file opened by one click replaces the last such tab") \
    X(markdown_mermaid, "markdown.mermaid", BOOL, 0, "Display", 0, 0, NULL, "The Markdown preview draws Mermaid diagrams; off, it shows their source") \
    X(spreadsheet_max_rows, "spreadsheet.max_rows", NUMBER, SETTING_INTEGER, "Display", 1000, 1048576, NULL, "Rows of a spreadsheet or a CSV file shown as a table; those after are left out") \
    X(hex_bytes_per_row, "hex_editor.bytes_per_row", NUMBER, SETTING_INTEGER, "Display", 4, 64, NULL, "Bytes on a row of the hex editor") \
    X(window_opacity, "window.opacity", NUMBER, 0, "Display", 0.3, 1, NULL, "How opaque the whole window is; below 1 what is behind shows through") \
    X(current_line_highlight, "current_line_highlight", ENUM, 0, "Display", 0, 0, "none|gutter|line|all", "What marks the cursor's line") \
    X(wrap_guides, "wrap_guides", NUMBERS, SETTING_INTEGER | SETTING_IGNORE, "Display", 1, 1000, NULL, "Columns of vertical lines in the text, at most 8") \
    X(show_wrap_guides, "show_wrap_guides", BOOL, 0, "Display", 0, 0, NULL, "Show the lines of wrap_guides") \
    X(show_whitespace, "show_whitespace", ENUM, 0, "Display", 0, 0, "none|selection|boundary|trailing|all", "Which blank characters get a mark") \
    X(format_on_save, "format_on_save", BOOL, SETTING_LANGUAGE, "Editing", 0, 0, NULL, "Ask the language server to format a file when it is saved") \
    X(remove_trailing_whitespace, "remove_trailing_whitespace_on_save", BOOL, 0, "Editing", 0, 0, NULL, "Remove blanks at the end of lines when saving") \
    X(ensure_final_newline, "ensure_final_newline_on_save", BOOL, 0, "Editing", 0, 0, NULL, "End the file with a line break when saving") \
    X(autosave_delay, "autosave.after_delay.milliseconds", NUMBER, SETTING_INTEGER, "Editing", AUTOSAVE_DELAY_MIN_MS, AUTOSAVE_DELAY_MAX_MS, NULL, "Milliseconds without typing before a file is saved") \
    X(autosave, "autosave", ENUM, 0, "Editing", 0, 0, "off|on_focus_change|on_window_change|after_delay", "When files are saved by themselves") \
    X(fallback_encoding, "fallback_encoding", ENUM, 0, "Editing", 0, 0, "windows-1252|iso-8859-1|iso-8859-15|iso-8859-2|windows-1250|windows-1251|mac-roman|utf-8", "What reads a file that has no byte order mark and is not UTF-8") \
    X(editorconfig, "editorconfig", BOOL, 0, "Editing", 0, 0, NULL, "The .editorconfig files above a file win over these settings") \
    X(auto_close_brackets, "auto_close_brackets", BOOL, 0, "Editing", 0, 0, NULL, "Typing a bracket or a quote writes its closer too") \
    X(paragraph_width, "paragraph_width", NUMBER, SETTING_INTEGER, "Editing", 10, 1000, NULL, "The column Wrap Paragraph fills lines up to") \
    X(auto_close_tags, "auto_close_tags", BOOL, 0, "Editing", 0, 0, NULL, "Typing the > of an HTML, XML or JSX tag writes its closing tag") \
    X(linked_edits, "linked_edits", BOOL, 0, "Editing", 0, 0, NULL, "Renaming a tag renames the tag it pairs with") \
    X(emmet_tab, "emmet.expand_with_tab", BOOL, 0, "Editing", 0, 0, NULL, "Tab expands an Emmet abbreviation") \
    X(snippets_tab, "snippets.expand_with_tab", BOOL, 0, "Editing", 0, 0, NULL, "Tab expands a snippet's prefix typed whole") \
    X(inlay_hints, "inlay_hints", BOOL, 0, "Language servers", 0, 0, NULL, "The server's hints in the text: types, parameter names") \
    X(semantic_highlighting, "semantic_highlighting", BOOL, 0, "Language servers", 0, 0, NULL, "Colors from the server's understanding of the code") \
    X(document_highlights, "document_highlights", BOOL, 0, "Language servers", 0, 0, NULL, "The other uses of the name at the cursor") \
    X(code_lens, "code_lens", BOOL, 0, "Language servers", 0, 0, NULL, "The server's notes after a line: references, Run test") \
    X(format_on_type, "format_on_type", BOOL, 0, "Language servers", 0, 0, NULL, "The server formats as ; } and the like are typed") \
    X(extension_registry, "extension_registry", STRING, 0, "Extensions", 0, 0, NULL, "The index of a registry of extensions: https://, file:// or a path") \
    X(extension_registry_key, "extension_registry_key", STRING, 0, "Extensions", 0, 0, NULL, "The Ed25519 public key of a registry you host: 64 hexadecimal digits") \
    X(extension_updates, "extension_updates", ENUM, 0, "Extensions", 0, 0, "notify|install|off", "What is done about newer versions of extensions in the registry") \
    X(extension_save_timeout, "extension_save_timeout_ms", NUMBER, SETTING_INTEGER, "Extensions", EXTENSION_SAVE_TIMEOUT_MIN_MS, EXTENSION_SAVE_TIMEOUT_MAX_MS, NULL, "Milliseconds a save waits for the extensions' will-save handlers") \
    X(spell_enabled, "spell_check.enabled", BOOL, 0, "Spell checking", 0, 0, NULL, "Spelling of comments, strings and text files") \
    X(spell_names, "spell_check.names", BOOL, 0, "Spell checking", 0, 0, NULL, "Also the names of code, split into their words") \
    X(spell_english_endings, "spell_check.english_endings", BOOL, 0, "Spell checking", 0, 0, NULL, "The common English endings tried on every word") \
    X(spell_dictionaries, "spell_check.dictionaries", STRINGS, 0, "Spell checking", 0, 8, NULL, "Word lists or Hunspell .dic files; none for the system's") \
    X(inline_blame, "inline_blame", BOOL, 0, "Git", 0, 0, NULL, "Who last changed the cursor's line, after its text") \
    X(show_sidebar, "show_sidebar", BOOL, 0, "Layout", 0, 0, NULL, "Show the side panel at start") \
    X(sidebar_width, "sidebar_width", NUMBER, 0, "Layout", 120, 800, NULL, "Width of the side panel, in points") \
    X(sidebar_position, "sidebar_position", ENUM, 0, "Layout", 0, 0, "left|right", "Where the side panels go when panel_positions does not say") \
    X(panel_files, "panel_positions.files", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the file tree goes") \
    X(panel_git, "panel_positions.git", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Git panel goes") \
    X(panel_debug, "panel_positions.debug", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Debug panel goes") \
    X(panel_collab, "panel_positions.collab", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Collaboration panel goes") \
    X(panel_agent, "panel_positions.agent", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Agent panel goes") \
    X(panel_extensions, "panel_positions.extensions", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Extensions panel goes") \
    X(panel_outline, "panel_positions.outline", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Outline panel goes") \
    X(panel_database, "panel_positions.database", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the Database panel goes") \
    X(panel_terminal, "panel_positions.terminal", ENUM, 0, "Layout", 0, 0, "default|left|right|top|bottom", "Where the terminals go") \
    X(show_tab_bar, "show_tab_bar", BOOL, SETTING_ALIAS, "Display", 0, 0, NULL, "The row of tabs above each pane") \
    X(breadcrumbs, "breadcrumbs", BOOL, 0, "Display", 0, 0, NULL, "The file and the symbols around the cursor, under the tab bar") \
    X(sticky_scroll, "sticky_scroll", BOOL, 0, "Display", 0, 0, NULL, "The first lines of the scopes around the top line stay at the top") \
    X(show_status_bar, "show_status_bar", BOOL, SETTING_ALIAS, "Display", 0, 0, NULL, "The bar at the bottom of the window") \
    X(ui_row_padding, "ui.row_padding", NUMBER, 0, "Layout", 0, 24, NULL, "Points added to each row of lists, tabs and bars") \
    X(ui_radius, "ui.radius", NUMBER, 0, "Layout", 0, 16, NULL, "Radius of rounded corners, in points") \
    X(ui_scrollbar_width, "ui.scrollbar_width", NUMBER, 0, "Layout", 0, 24, NULL, "Width of scroll bars, in points; 0 for the built-in width") \
    X(ui_border_width, "ui.border_width", NUMBER, 0, "Layout", 0, 8, NULL, "Width of the lines between panes and docks, in points") \
    X(active_pane_border, "active_pane_modifiers.border_size", NUMBER, 0, "Layout", 0, 8, NULL, "A line of this width around the focused pane, once split") \
    X(inactive_pane_opacity, "active_pane_modifiers.inactive_opacity", NUMBER, 0, "Layout", 0.2, 1, NULL, "The other panes are faded to this opacity") \
    X(scroll_invert_vertical, "scroll.invert_vertical", BOOL, 0, "Layout", 0, 0, NULL, "Turn vertical scrolling around") \
    X(scroll_invert_horizontal, "scroll.invert_horizontal", BOOL, 0, "Layout", 0, 0, NULL, "Turn horizontal scrolling around") \
    X(file_icons, "file_icons", BOOL, 0, "Files and the session", 0, 0, NULL, "Icons in the file tree and the file finder") \
    X(file_icon_colors, "file_icon_colors", BOOL, 0, "Files and the session", 0, 0, NULL, "Each kind of file in a color of its own") \
    X(icon_theme, "icon_theme", ICON_THEME, 0, "Files and the session", 0, 0, NULL, "The drawings of the file icons") \
    X(tab_icons, "tab_icons", BOOL, SETTING_ALIAS, "Files and the session", 0, 0, NULL, "Icons in the tabs as well") \
    X(tree_indent_guides, "tree_indent_guides", BOOL, SETTING_ALIAS, "Files and the session", 0, 0, NULL, "A vertical line under each open folder of the file tree") \
    X(restore_session, "restore_session", BOOL, 0, "Files and the session", 0, 0, NULL, "Reopen the project's tabs, splits and panels") \
    X(hot_exit, "hot_exit", BOOL, 0, "Files and the session", 0, 0, NULL, "Quit without asking: unsaved changes and untitled tabs come back at the next start") \
    X(windows_open_in, "windows.open_in", ENUM, 0, "Files and the session", 0, 0, "existing|new", "Whether Open Folder replaces the window's project or opens a window") \
    X(windows_restore, "windows.restore", ENUM, 0, "Files and the session", 0, 0, "all|last|none", "Which windows come back when Wye starts with no path") \
    X(windows_quit, "windows.quit_when_last_window_closes", ENUM, 0, "Files and the session", 0, 0, "auto|true|false", "Whether Wye ends with its last window") \
    X(windows_single_instance, "windows.single_instance", BOOL, 0, "Files and the session", 0, 0, NULL, "A second wye hands its path to the one that runs") \
    X(local_history_enabled, "local_history.enabled", BOOL, 0, "Local history", 0, 0, NULL, "Revisions recorded at save, at opening, on a change on disk") \
    X(local_history_max_age, "local_history.max_age_days", NUMBER, SETTING_INTEGER, "Local history", 1, 3650, NULL, "Revisions, labels and kept undo older than this many days go") \
    X(local_history_max_size, "local_history.max_size_mb", NUMBER, SETTING_INTEGER, "Local history", 1, 100000, NULL, "Then the oldest revisions go until the history fits in this many MB") \
    X(local_history_keep_undo, "local_history.keep_undo", BOOL, 0, "Local history", 0, 0, NULL, "Undo and redo survive closing a file and quitting") \
    X(local_history_undo_max, "local_history.undo_max_kb", NUMBER, SETTING_INTEGER, "Local history", 16, 1048576, NULL, "A file whose undo takes more KB than this keeps none") \
    X(large_background, "large_files.background_kb", NUMBER, SETTING_INTEGER, "Files and the session", 1, LARGE_FILE_KB_MAX, NULL, "A file of at least this many KB is read in the background") \
    X(large_plain, "large_files.plain_kb", NUMBER, SETTING_INTEGER, "Files and the session", 1, LARGE_FILE_KB_MAX, NULL, "A file of at least this many KB has no colors, folds or language server") \
    X(large_read_only, "large_files.read_only_kb", NUMBER, SETTING_INTEGER, "Files and the session", 1, LARGE_FILE_KB_MAX, NULL, "A file of at least this many KB opens read-only") \
    X(control_socket, "control_socket", BOOL, 0, "Files and the session", 0, 0, NULL, "Let wye ctl and agents drive the window through a private socket") \
    X(file_scan_exclusions, "file_scan_exclusions", STRINGS, 0, "Files and the session", 0, 0, NULL, "Left out of the project scan, as .gitignore patterns") \
    X(file_scan_inclusions, "file_scan_inclusions", STRINGS, 0, "Files and the session", 0, 0, NULL, "Shown although a .gitignore hides them") \
    X(tabs_font, "tabs.font", FONT, 0, "Parts of the window", 0, 0, NULL, "The font of the tab titles; empty for the interface font") \
    X(tabs_font_size, "tabs.font_size", NUMBER, SETTING_ZERO, "Parts of the window", 6, 48, NULL, "Size of the tab titles, in points; 0 follows ui_font_size") \
    X(tabs_file_icons, "tabs.file_icons", BOOL, 0, "Parts of the window", 0, 0, NULL, "File icons in the tabs") \
    X(tabs_git_status, "tabs.git_status", BOOL, 0, "Parts of the window", 0, 0, NULL, "Tab titles in the colors of their git status") \
    X(tabs_close_button, "tabs.close_button", ENUM, 0, "Parts of the window", 0, 0, "always|hover|hidden", "When the cross of a tab shows") \
    X(tabs_close_position, "tabs.close_position", ENUM, 0, "Parts of the window", 0, 0, "right|left", "Which end of a tab has the cross") \
    X(tabs_indicator, "tabs.indicator", ENUM, 0, "Parts of the window", 0, 0, "top|bottom|none", "Where the active tab has its line") \
    X(tree_font, "file_tree.font", FONT, 0, "Parts of the window", 0, 0, NULL, "The font of the file tree; empty for the interface font") \
    X(tree_font_size, "file_tree.font_size", NUMBER, SETTING_ZERO, "Parts of the window", 6, 48, NULL, "Size of the file tree's font; 0 follows ui_font_size") \
    X(tree_indent, "file_tree.indent_size", NUMBER, 0, "Parts of the window", 0, 40, NULL, "Points each level of folders is indented by; 0 for two digits") \
    X(tree_guides, "file_tree.indent_guides", BOOL, 0, "Parts of the window", 0, 0, NULL, "A vertical line under each open folder") \
    X(tree_auto_fold, "file_tree.auto_fold_dirs", BOOL, 0, "Parts of the window", 0, 0, NULL, "A folder whose only entry is a folder shares its row") \
    X(tree_sizes, "file_tree.sizes", BOOL, 0, "Parts of the window", 0, 0, NULL, "Each entry of the tree with its size on disk") \
    X(tree_diagnostics, "file_tree.diagnostics", ENUM, 0, "Parts of the window", 0, 0, "off|errors|all", "Which problems mark files and folders in the tree") \
    X(tab_bar_show, "tab_bar.show", BOOL, 0, "Display", 0, 0, NULL, "The row of tabs above each pane") \
    X(tab_bar_nav, "tab_bar.show_nav_history_buttons", BOOL, 0, "Display", 0, 0, NULL, "Back and Forward before the tabs") \
    X(tab_bar_buttons, "tab_bar.show_tab_bar_buttons", BOOL, 0, "Display", 0, 0, NULL, "New File and Split Right after the tabs") \
    X(status_show, "status_bar.show", BOOL, 0, "Parts of the window", 0, 0, NULL, "The bar at the bottom of the window") \
    X(status_meters, "status_bar.meters", BOOL, 0, "Parts of the window", 0, 0, NULL, "CPU, memory and frame times at the right end of the status bar") \
    X(status_font, "status_bar.font", FONT, 0, "Parts of the window", 0, 0, NULL, "The font of the status bar; empty for the interface font") \
    X(status_font_size, "status_bar.font_size", NUMBER, SETTING_ZERO, "Parts of the window", 6, 48, NULL, "Size of the status bar's font; 0 follows ui_font_size") \
    X(terminal_font, "terminal.font", FONT, 0, "Terminal", 0, 0, NULL, "The font of terminals, monospaced; empty for the text font") \
    X(terminal_font_size, "terminal.font_size", NUMBER, SETTING_ZERO, "Terminal", 6, 72, NULL, "Size of the terminal font; 0 follows font_size") \
    X(terminal_line_height, "terminal.line_height", NUMBER, SETTING_ZERO, "Terminal", 1, 3, NULL, "Height of a terminal line, a multiple of the size; 0 follows line_height") \
    X(terminal_cursor, "terminal.cursor_shape", ENUM, 0, "Terminal", 0, 0, "block|bar|underline|hollow", "The cursor of a terminal whose program asks for none") \
    X(terminal_scrollback, "terminal.max_scroll_history_lines", NUMBER, SETTING_INTEGER, "Terminal", 0, 100000, NULL, "Lines kept above the screen of terminals opened after the change") \
    X(serial_baud, "serial.baud", ENUM, 0, "Boards", 0, 0, SETTING_BAUDS, "Bits per second of a serial monitor that names no speed") \
    X(serial_enter, "serial.enter", ENUM, 0, "Boards", 0, 0, "cr|lf|crlf", "What Enter sends in a serial monitor") \
    X(keys_show, "keystrokes.show", BOOL, 0, "Keystrokes", 0, 0, NULL, "The keys being pressed, drawn over the window") \
    X(keys_mode, "keystrokes.mode", ENUM, 0, "Keystrokes", 0, 0, "commands|modified|all", "Which keys: with Cmd or Ctrl, with any modifier, or all") \
    X(keys_position, "keystrokes.position", ENUM, 0, "Keystrokes", 0, 0, "bottom-left|bottom-center|bottom-right|top-left|top-center|top-right", "Where the bubbles are") \
    X(keys_margin_x, "keystrokes.margin_x", NUMBER, 0, "Keystrokes", 0, 2000, NULL, "Points from the left or right edge") \
    X(keys_margin_y, "keystrokes.margin_y", NUMBER, 0, "Keystrokes", 0, 2000, NULL, "Points from the top or bottom edge") \
    X(keys_font_size, "keystrokes.font_size", NUMBER, 0, "Keystrokes", 8, 96, NULL, "Size of the keys, in points") \
    X(keys_font, "keystrokes.font", FONT, 0, "Keystrokes", 0, 0, NULL, "The font of the keys; empty for the system's") \
    X(keys_fade_delay, "keystrokes.fade_delay", NUMBER, 0, "Keystrokes", 0.1, 60, NULL, "Seconds a bubble stays after its last key") \
    X(keys_fade_duration, "keystrokes.fade_duration", NUMBER, 0, "Keystrokes", 0, 10, NULL, "Seconds a bubble takes to fade out") \
    X(keys_delay, "keystrokes.keystroke_delay", NUMBER, 0, "Keystrokes", 0, 10, NULL, "Seconds of pause that start a new bubble") \
    X(keys_mouse, "keystrokes.mouse_clicks", BOOL, 0, "Keystrokes", 0, 0, NULL, "Mouse clicks too") \
    X(keys_background, "keystrokes.background", COLOR, 0, "Keystrokes", 0, 0, NULL, "The color behind the keys") \
    X(keys_text, "keystrokes.text", COLOR, 0, "Keystrokes", 0, 0, NULL, "The color of the keys") \
    X(modal_editing, "modal_editing", ENUM, 0, "Modal editing", 0, 0, "off|vim|helix", "Vim's or Helix's modal keys over Wye's own; off for neither") \
    X(modal_default_mode, "modal.default_mode", ENUM, 0, "Modal editing", 0, 0, "normal|insert", "The mode an editor starts in") \
    X(modal_system_clipboard, "modal.system_clipboard", ENUM, 0, "Modal editing", 0, 0, "always|never|on_yank", "Whether the unnamed register is the system clipboard: always, never, or for yanks only") \
    X(modal_smartcase_find, "modal.smartcase_find", BOOL, 0, "Modal editing", 0, 0, NULL, "f, t, F and T ignore case when the character typed is lowercase") \
    X(modal_search, "modal.search", ENUM, 0, "Modal editing", 0, 0, "regex|literal", "What / and ? look for: a regular expression, or the text as written") \
    X(modal_substitute_global, "modal.substitute_global", BOOL, 0, "Modal editing", 0, 0, NULL, ":s replaces every match of a line without the g flag") \
    X(modal_relative_numbers_in_normal, "modal.relative_numbers_in_normal", BOOL, 0, "Modal editing", 0, 0, NULL, "Relative line numbers except in Insert mode") \
    X(modal_highlight_yank_ms, "modal.highlight_yank_ms", NUMBER, SETTING_INTEGER, "Modal editing", 0, MODAL_YANK_MS_MAX, NULL, "Milliseconds the text yanked stays highlighted; 0 for none") \
    X(modal_cursor_normal, "modal.cursor.normal", ENUM, 0, "Modal editing", 0, 0, "bar|block|underline|hollow", "The cursor in Normal mode") \
    X(modal_cursor_insert, "modal.cursor.insert", ENUM, 0, "Modal editing", 0, 0, "bar|block|underline|hollow", "The cursor in Insert mode") \
    X(modal_cursor_visual, "modal.cursor.visual", ENUM, 0, "Modal editing", 0, 0, "bar|block|underline|hollow", "The cursor in Visual mode (Helix: select mode)") \
    X(modal_cursor_replace, "modal.cursor.replace", ENUM, 0, "Modal editing", 0, 0, "bar|block|underline|hollow", "The cursor in Replace mode") \
    X(modal_cursor_operator, "modal.cursor.operator", ENUM, 0, "Modal editing", 0, 0, "bar|block|underline|hollow", "The cursor while an operator waits for its motion") \
    X(modal_ctrl_keys, "modal.ctrl_keys", BOOL, 0, "Modal editing", 0, 0, NULL, "Outside macOS, where Cmd is Ctrl: Ctrl keys go to modal commands (Ctrl+V, Ctrl+R, Ctrl+D...) rather than Wye's") \
    X(zen_hide_tab_bar, "zen_mode.hide_tab_bar", BOOL, 0, "Zen mode", 0, 0, NULL, "Zen mode hides the tab bar") \
    X(zen_hide_status_bar, "zen_mode.hide_status_bar", BOOL, 0, "Zen mode", 0, 0, NULL, "Zen mode hides the status bar") \
    X(zen_hide_line_numbers, "zen_mode.hide_line_numbers", BOOL, 0, "Zen mode", 0, 0, NULL, "Zen mode hides the line numbers and the gutter's marks") \
    X(zen_center_layout, "zen_mode.center_layout", BOOL, 0, "Zen mode", 0, 0, NULL, "The text in a column in the middle of the window") \
    X(zen_max_width, "zen_mode.max_width", NUMBER, SETTING_INTEGER, "Zen mode", ZEN_MAX_WIDTH_MIN, ZEN_MAX_WIDTH_MAX, NULL, "Columns of that column") \
    X(zen_full_screen, "zen_mode.full_screen", BOOL, 0, "Zen mode", 0, 0, NULL, "The window goes full screen") \
    X(a11y_screen_reader, "accessibility.screen_reader", ENUM, 0, "Accessibility", 0, 0, "auto|on|off", "What a screen reader is told: auto while the system says one runs") \
    X(a11y_tab_moves_focus, "accessibility.tab_moves_focus", BOOL, 0, "Accessibility", 0, 0, NULL, "Tab moves to the next control instead of indenting") \
    X(a11y_announce_diagnostics, "accessibility.announce.diagnostics", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce the diagnostic of the line the cursor reaches") \
    X(a11y_announce_completion, "accessibility.announce.completion", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce the completion selected") \
    X(a11y_announce_find, "accessibility.announce.find", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce the counts of find: 3 of 17") \
    X(a11y_announce_save, "accessibility.announce.save", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce a file saved") \
    X(a11y_announce_notifications, "accessibility.announce.notifications", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce messages of the status bar and errors") \
    X(a11y_announce_tasks, "accessibility.announce.tasks", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce a task or a test run finished") \
    X(a11y_announce_agent, "accessibility.announce.agent", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce the agent's answer finished, or a question waiting") \
    X(a11y_announce_collaboration, "accessibility.announce.collaboration", BOOL, 0, "Accessibility", 0, 0, NULL, "Announce a collaborator joining or leaving") \
    X(a11y_sounds_play, "accessibility.sounds.play", ENUM, 0, "Accessibility", 0, 0, "auto|on|off", "Sounds for what a line has: auto while a screen reader is told") \
    X(a11y_sounds_volume, "accessibility.sounds.volume", NUMBER, SETTING_INTEGER, "Accessibility", 0, SOUND_VOLUME_MAX, NULL, "How loud the sounds are, of 100") \
    X(a11y_sounds_error, "accessibility.sounds.error", BOOL, 0, "Accessibility", 0, 0, NULL, "A sound on a line with an error") \
    X(a11y_sounds_warning, "accessibility.sounds.warning", BOOL, 0, "Accessibility", 0, 0, NULL, "A sound on a line with a warning") \
    X(a11y_sounds_breakpoint, "accessibility.sounds.breakpoint", BOOL, 0, "Accessibility", 0, 0, NULL, "A sound on a line with a breakpoint") \
    X(a11y_sounds_fold, "accessibility.sounds.fold", BOOL, 0, "Accessibility", 0, 0, NULL, "A sound on a line that hides folded lines") \
    X(record_fps, "record.fps", NUMBER, SETTING_INTEGER, "Screen recording", RECORD_SETTING_FPS_MIN, RECORD_SETTING_FPS_MAX, NULL, "The most frames a second") \
    X(record_audio, "record.audio", BOOL, 0, "Screen recording", 0, 0, NULL, "The microphone as the video's sound") \
    X(record_device, "record.device", STRING, 0, "Screen recording", 0, 0, NULL, "The microphone by name; empty for the system's") \
    X(record_folder, "record.folder", STRING, 0, "Screen recording", 0, 0, NULL, "Where videos go; empty for the Movies folder") \
    X(record_cursor, "record.cursor", BOOL, 0, "Screen recording", 0, 0, NULL, "The mouse pointer drawn into the video") \
    X(record_button, "record.button", BOOL, 0, "Screen recording", 0, 0, NULL, "The record button in the status bar") \
    X(record_encoder, "record.encoder", ENUM, 0, "Screen recording", 0, 0, "auto|ffmpeg", "The system's encoder where there is one, or ffmpeg") \
    X(record_ffmpeg, "record.ffmpeg", STRING, 0, "Screen recording", 0, 0, NULL, "The ffmpeg program; empty for the one on the PATH") \
    X(theme, "theme", THEME, 0, "Theme", 0, 0, NULL, "The colors of the window and the text") \
    X(theme_mode, "theme.mode", ENUM, 0, "Theme", 0, 0, "system|light|dark", "Which of the two themes: the system's appearance chooses, or one") \
    X(theme_light, "theme.light", THEME, 0, "Theme", 0, 0, NULL, "The theme of the light mode") \
    X(theme_dark, "theme.dark", THEME, 0, "Theme", 0, 0, NULL, "The theme of the dark mode") \
    X(download_servers, "download_language_servers", BOOL, 0, "Language servers", 0, 0, NULL, "Download missing language servers") \
    X(review_base, "review.base", STRING, 0, "Review", 0, 0, NULL, "First in the Review Against list: head, index, merge-base or a ref") \
    X(review_base_branch, "review.base_branch", STRING, 0, "Review", 0, 0, NULL, "What merge-base means; empty for the remote's HEAD, main or master") \
    X(review_context, "review.context", NUMBER, SETTING_INTEGER, "Review", 0, 20, NULL, "Unchanged lines shown around a change") \
    X(review_word_diff, "review.word_diff", BOOL, 0, "Review", 0, 0, NULL, "Mark the words changed inside a line") \
    X(review_ignore_whitespace, "review.ignore_whitespace", BOOL, 0, "Review", 0, 0, NULL, "Blanks ignored in the changes") \
    X(review_collapse, "review.collapse_reviewed", BOOL, 0, "Review", 0, 0, NULL, "A file marked reviewed folds to its header") \
    X(review_file_list, "review.file_list", BOOL, 0, "Review", 0, 0, NULL, "The list of files beside the cards") \
    X(review_comments, "review.comments", BOOL, 0, "Review", 0, 0, NULL, "Comments under the lines") \
    X(review_guide, "review.guide", BOOL, 0, "Review", 0, 0, NULL, "The steps of the guide written by the model of \"ai\"") \
    X(review_layout, "review.layout", ENUM, 0, "Review", 0, 0, "unified|split", "One column, or the old and the new side by side") \
    X(coverage_show, "coverage.show", BOOL, 0, "Coverage", 0, 0, NULL, "Marks in the gutter when a coverage report is loaded") \
    X(coverage_files, "coverage.files", STRINGS, 0, "Coverage", 0, COVERAGE_FILES_MAX, NULL, "Reports loaded with the project and when they change: paths or globs, from the project's folder") \
    X(coverage_highlight_lines, "coverage.highlight_lines", BOOL, 0, "Coverage", 0, 0, NULL, "The background of uncovered and partial lines tinted too") \
    X(coverage_show_in_tree, "coverage.show_in_tree", BOOL, 0, "Coverage", 0, 0, NULL, "Percentages beside files and folders in the file tree") \
    X(coverage_status_bar, "coverage.status_bar", BOOL, 0, "Coverage", 0, 0, NULL, "The active file's percentage in the status bar") \
    X(coverage_branches, "coverage.branches", BOOL, 0, "Coverage", 0, 0, NULL, "Partial marks from branch data; off: a line ran or did not") \
    X(coverage_warn, "coverage.thresholds.warn", NUMBER, SETTING_INTEGER, "Coverage", 0, 100, NULL, "Percentage under which a figure is yellow") \
    X(coverage_bad, "coverage.thresholds.bad", NUMBER, SETTING_INTEGER, "Coverage", 0, 100, NULL, "Percentage under which a figure is red") \
    X(coverage_path_map, "coverage.path_map", OBJECT, 0, "Coverage", 0, 0, NULL, "Prefixes of report paths replaced before they are looked for, as [from, to] pairs") \
    X(coverage_stale, "coverage.stale", ENUM, 0, "Coverage", 0, 0, "dim|hide|show", "The marks of a file changed after its report") \
    X(compare_layout, "compare.layout", ENUM, 0, "Compare", 0, 0, "unified|split", "How a new comparison is shown") \
    X(compare_context, "compare.context", NUMBER, SETTING_INTEGER, "Compare", 0, 20, NULL, "Unchanged lines shown around a change") \
    X(compare_word_diff, "compare.word_diff", BOOL, 0, "Compare", 0, 0, NULL, "Mark the words changed inside a line") \
    X(compare_ignore_whitespace, "compare.ignore_whitespace", BOOL, 0, "Compare", 0, 0, NULL, "A new comparison ignores blanks") \
    X(telemetry_metrics, "telemetry.metrics", BOOL, 0, "Telemetry", 0, 0, NULL, "Latencies, counts and gauges, in memory") \
    X(telemetry_diagnostics, "telemetry.diagnostics", BOOL, 0, "Telemetry", 0, 0, NULL, "The event log, and crash and hang reports on disk") \
    X(telemetry_hang, "telemetry.hang_ms", NUMBER, SETTING_INTEGER | SETTING_ZERO, "Telemetry", 100, 600000, NULL, "Milliseconds of a busy main thread that make a hang; 0 for none") \
    X(telemetry_status_bar, "telemetry.status_bar", BOOL, 0, "Telemetry", 0, 0, NULL, "The Telemetry button in the status bar") \
    X(updates_channel, "updates.channel", ENUM, 0, "Updates", 0, 0, "stable|unstable|off", "What is looked for: releases, commits of the main branch, or nothing") \
    X(updates_api, "updates.api", STRING, 0, "Updates", 0, 0, NULL, "The repository asked, in the hosting service's API; empty for Wye's own") \
    X(containers_host, "containers.host", STRING, 0, "Containers", 0, 0, NULL, "Where Docker listens, unix:///path; empty to find it") \
    X(containers_stats, "containers.stats", BOOL, 0, "Containers", 0, 0, NULL, "Live CPU and memory on the cards") \
    X(containers_interval, "containers.stats_interval_ms", NUMBER, SETTING_INTEGER, "Containers", 1000, 30000, NULL, "Milliseconds between two readings of the stats") \
    X(containers_actions, "containers.actions", ENUM, 0, "Containers", 0, 0, "all|project|none", "Which containers the actions may change") \
    X(containers_show_stopped, "containers.show_stopped", BOOL, 0, "Containers", 0, 0, NULL, "Stopped and exited containers are shown") \
    X(containers_mask_env, "containers.mask_env", STRINGS, 0, "Containers", 0, 32, NULL, "Names of variables whose values are masked") \
    X(kubernetes_kubectl, "kubernetes.kubectl", STRING, 0, "Kubernetes", 0, 0, NULL, "The kubectl program; empty for the one on the PATH") \
    X(kubernetes_context, "kubernetes.context", STRING, 0, "Kubernetes", 0, 0, NULL, "The context the Kubernetes tab opens on; empty for kubectl's current one") \
    X(kubernetes_system, "kubernetes.system_namespaces", BOOL, 0, "Kubernetes", 0, 0, NULL, "kube-system, kube-public and kube-node-lease are shown") \
    X(podman_program, "podman.program", STRING, 0, "Podman", 0, 0, NULL, "The podman program; empty for the one on the PATH") \
    X(podman_host, "podman.host", STRING, 0, "Podman", 0, 0, NULL, "Where Podman listens, unix:///path; empty to find it") \
    X(http_timeout, "http_client.timeout_ms", NUMBER, SETTING_INTEGER, "HTTP client", 1000, 600000, NULL, "Milliseconds without an answer before a request fails") \
    X(http_max_response, "http_client.max_response_mb", NUMBER, SETTING_INTEGER, "HTTP client", 1, 1024, NULL, "MB of an answer kept; more is cut") \
    X(http_environment, "http_client.environment", STRING, 0, "HTTP client", 0, 0, NULL, "The environment of http-client.env.json in use") \
    X(remote_ssh, "remote.ssh", STRING, 0, "Remote development", 0, 0, NULL, "The ssh program") \
    X(remote_docker, "remote.docker", STRING, 0, "Remote development", 0, 0, NULL, "The docker program") \
    X(remote_host_command, "remote.host_command", STRING, 0, "Remote development", 0, 0, NULL, "wye-host on the far side, a name or a path") \
    X(remote_servers, "remote.servers", BOOL, 0, "Remote development", 0, 0, NULL, "Language servers run on the far side") \
    X(python_interpreter, "python.interpreter", STRING, 0, "Python", 0, 0, NULL, "A Python program or an environment's folder; empty to find it") \
    X(python_activate, "python.activate_in_terminal", BOOL, 0, "Python", 0, 0, NULL, "Terminals and tasks run in the environment") \
    X(python_unused_import, "python.inspections.unused_import", BOOL, 0, "Python", 0, 0, NULL, "Inspection: imports nothing reads") \
    X(python_unused_variable, "python.inspections.unused_variable", BOOL, 0, "Python", 0, 0, NULL, "Inspection: local variables assigned and never read") \
    X(python_unreachable_code, "python.inspections.unreachable_code", BOOL, 0, "Python", 0, 0, NULL, "Inspection: code after return, raise, break or continue") \
    X(python_redeclared, "python.inspections.redeclared", BOOL, 0, "Python", 0, 0, NULL, "Inspection: a function or class defined again before any use") \
    X(python_mutable_default, "python.inspections.mutable_default", BOOL, 0, "Python", 0, 0, NULL, "Inspection: a list, dict or set as a default argument") \
    X(python_none_comparison, "python.inspections.none_comparison", BOOL, 0, "Python", 0, 0, NULL, "Inspection: == None and != None") \
    X(python_shadowed_builtin, "python.inspections.shadowed_builtin", BOOL, 0, "Python", 0, 0, NULL, "Inspection: a name that hides a built-in") \
    X(python_undefined_name, "python.inspections.undefined_name", BOOL, 0, "Python", 0, 0, NULL, "Inspection: a name defined nowhere")
// clang-format on

typedef enum SettingId {
#define X(id, ...) SETTING_##id,
    SETTINGS_SCHEMA(X)
#undef X
        SETTING_COUNT
} SettingId;

// The rows of this module, in the order of SettingId.
const SettingRow *settings_schema(u32 *count);
const SettingRow *setting_row(SettingId id);
// The groups, in the order the tab lists them.
const char *const *settings_groups(u32 *count);

// A number as the reader keeps it: whole for SETTING_INTEGER, 0 for SETTING_ZERO at 0 or less,
// then within min..max. For SETTING_IGNORE, *in_range says whether it would be used at all.
f64 setting_clamp(const SettingRow *row, f64 value, bool *in_range);
// settings_load's reading of a number: the current value when `v` is not a number.
f64 setting_read(SettingId id, const JsonValue *v, f64 current);

// The accepted values of an ENUM row and the words of a NUMBER row: the index-th, false past
// the last.
bool setting_value_at(const SettingRow *row, u32 index, Str *out);
// A value of `values` as JSON: "true" and "false" are booleans, digits a number, else a string.
Str setting_value_json(Arena *arena, Str value);

// What a person typed in the field of a row, as the JSON written into settings.json. Numbers
// are brought within range; *note says so ("brought to 72"), or is empty. False, with *note
// saying why, when the text is not a value of the row.
bool setting_encode(Arena *arena, const SettingRow *row, Str typed, Str *json, Str *note);
// The value of a row as text, for its field and its list: strings without quotes, numbers
// shortest, lists one item a line. Empty for a missing value.
Str setting_text(Arena *arena, const JsonValue *value);

// The row of a key, among several tables; NULL when none has it.
const SettingRow *settings_schema_find(const SettingRow *const *tables, const u32 *counts,
                                       u32 table_count, Str key);

// The keys of `doc`, an object as the writers of the modules write it, that no row covers: a
// leaf, or an object with no members, needs a row of its path or of a path above it of kind
// SETTING_OBJECT. One key a line; empty when every key has a row.
Str settings_schema_unlisted(Arena *arena, const JsonValue *doc, const SettingRow *const *tables,
                             const u32 *counts, u32 table_count);
// The rows of one table whose key is in none of the documents. One key a line.
Str settings_schema_absent(Arena *arena, const JsonValue *const *docs, u32 doc_count,
                           const SettingRow *rows, u32 count);

#endif
