# Settings

Wye reads its settings from one file, `settings.json`, in the configuration folder. Every key
is optional: you write only what you want to change. This page says where the file is, how it
is read, and describes every general setting. Settings that belong to one feature (language
servers, git, the agent, data sources and so on) are described on that feature's page; the
table at the end says where.

## Where settings live

The configuration folder is the first of these that applies:

1. `$WYE_CONFIG_DIR`, when the variable is set;
2. `$XDG_CONFIG_HOME/wye`, when that variable is set;
3. `~/.config/wye`.

Cmd+, (Ctrl+, on Linux), the action `open-settings`, or Wye > Settings > Open Settings opens
`settings.json`, and creates it with a few common keys when it does not exist yet.
`open-keymap` does the same for `keymap.json`.

What the configuration folder holds:

| Path | What it is |
| --- | --- |
| `settings.json` | The settings (this page) |
| `keymap.json` | Your key bindings; see [Keymap](keymap.md) |
| `themes/NAME.json` | Your themes; see [Themes](themes.md) |
| `tasks.json` | Tasks available in every project; see [Terminal and tasks](terminal-and-tasks.md) |
| `debug.json` | Debug configurations available in every project; see [Debugger](debugger.md) |
| `extensions/` | Installed extensions; see [Extensions](extensions.md) |
| `grammars/` | Extra tree-sitter grammars, as shared libraries; see [Languages](languages.md) |
| `trusted.json` | The folders you trusted to run their own programs |
| `recent.json` | The recent folders of File > Open Recent |
| `sessions/` | One file per project: open tabs, splits, panels (written by Wye) |
| `logs/` | One log per language server (written by Wye) |
| `debug/` | Breakpoints and watches per project (written by Wye) |
| `consoles/` | The SQL console of each data source (written by Wye) |

Downloaded programs (language servers, models) and other data go to a separate data folder:
`$WYE_DATA_DIR`, else `$WYE_CONFIG_DIR/data` when `WYE_CONFIG_DIR` is set, else
`$XDG_DATA_HOME/wye`, else `~/.local/share/wye`.

There are no per-project settings files. A few features read files of the project itself, in
its `.wye/` folder: `tasks.json` ([Terminal and tasks](terminal-and-tasks.md)), `debug.json`
([Debugger](debugger.md)) and `data_sources.json` ([Data sources](data-sources.md)).

## How the file is read

- The file is JSON with two additions: comments (`//` and `/* */`) and trailing commas.
- The top level must be an object.
- A missing key keeps its default. An unknown key is ignored, so a misspelt key does nothing
  and says nothing.
- A value of the wrong type is ignored. A number out of range is brought into range: a
  `font_size` of 100 becomes 72.
- A file that does not parse is reported in the status bar (`settings.json: ...`). Until it
  is fixed, Wye uses the default values, except for language server settings, which keep what
  they had.
- Wye looks at `settings.json`, `keymap.json` and the file of the current theme about once a
  second, and applies a change as soon as it sees one. Saving one of them from Wye applies it
  at once. There is no need to restart.
- `--size` and `--wrap` on the command line win over `font_size` and `soft_wrap`, also after
  a reload.

## General settings

### Fonts

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `font_size` | 6 to 72 | 13 | Size of the text, in points. Cmd+= and Cmd+- change it until the settings are next read; Cmd+0 sets it to 13 |
| `font` | A family name or a path to a font file | built-in | The font of the text. When it is not found the status bar says so and the built-in one is used: Menlo on macOS, DejaVu Sans Mono or Liberation Mono on Linux |
| `font_fallbacks` | A list of up to 4 names or paths | none | Fonts tried, in order, for characters `font` does not have, before the built-in ones |
| `font_features` | An object `{ "tag": true / false / number }`, or a string `"calt=0,ss01"` | none | OpenType features of the text font. Tags are at most 4 letters |
| `ligatures` | `true`, `false` | `true` | `false` adds `calt=0,liga=0,dlig=0` to the features |
| `line_height` | 1.0 to 3.0, `"comfortable"`, `"compact"` | `"comfortable"` | Height of a line, as a multiple of the font size. `"compact"` is 1.25 |
| `ui_font` | A family name or a path | the text font | The font of everything around the text: tabs, panels, lists, bars |
| `ui_font_size` | 6 to 48 | the text size | Its size, in points |
| `ui_font_features` | Like `font_features` | none | Its OpenType features |

### Cursor

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `cursor` | `"bar"`, `"block"`, `"underline"`, `"hollow"`, or an object | `"bar"` | The shape of the cursor |
| `cursor.shape` | As above | `"bar"` | The shape, in the object form |
| `cursor.blink` | `true`, `false` | `true` | Whether it blinks |
| `cursor.width` | 1 to 8 | 1.5 | Width of the bar, in points |
| `cursor_blink` | `true`, `false` | `true` | The same as `cursor.blink`; when both are present, this one wins |

### Editing

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `tab_width` | 1 to 16 | 4 | How many columns a tab character takes |
| `indent_width` | 1 to 16 | 4 | How many columns one level of indentation is |
| `use_tabs` | `true`, `false` | `false` | Indent with tab characters rather than spaces |
| `soft_wrap` | `true`, `false` | `false` | Wrap long lines at the window's edge. Alt+Z toggles it |
| `remove_trailing_whitespace_on_save` | `true`, `false` | `false` | Remove blanks at the end of lines when saving. In Markdown, two spaces at the end of a line stay (they are a line break) |
| `ensure_final_newline_on_save` | `true`, `false` | `false` | End the file with a line break when saving |
| `format_on_save` | `true`, `false` | `false` | Ask the language server to format the file when saving; see [Language servers](language-servers.md) |
| `languages` | An object, see below | none | Settings for one language, which win over the general ones |

A built-in language may have conventions of its own, which come before the general values:
Rust, for example, indents by 4 with spaces whatever `indent_width` and `use_tabs` say.
`languages` comes before both.

#### `languages`

```jsonc
"languages": {
    "c": { "tab_width": 8, "indent_width": 4, "use_tabs": false },
    "go": { "use_tabs": true, "format_on_save": true },
    "proto": { "indent_width": 2 }
}
```

Each key is the name of a language, as listed in [Languages](languages.md) (`c`, `cpp`,
`rust`, `python`, `makefile`, ...), or of a language an extension adds. Any other name applies
to files whose extension is that name: `"proto"` applies to `*.proto`.

| Key | Values | Meaning |
| --- | --- | --- |
| `tab_width` | 1 to 16 | As the general key |
| `indent_width` | 1 to 16 | As the general key |
| `use_tabs` | `true`, `false` | As the general key |
| `format_on_save` | `true`, `false` | As the general key, for this language only |

### Display

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `line_numbers` | `true`, `false` | `true` | Line numbers in the gutter |
| `highlight_current_line` | `true`, `false` | `true` | A band behind the cursor's line |
| `show_whitespace` | `"none"`, `"selection"`, `"boundary"`, `"trailing"`, `"all"`, or `true` / `false` | `"none"` | Which blanks get a mark: a dot for a space, an arrow for a tab, `¬` at the end of a line (that one with `"all"` and `"selection"` only). `"selection"`: inside selections; `"boundary"`: all but single spaces between words; `"trailing"`: after the last character of a line. `true` is `"all"`, `false` is `"none"` |
| `show_tab_bar` | `true`, `false` | `true` | The row of tabs above each pane |
| `breadcrumbs` | `true`, `false` | `true` | The file and the symbols around the cursor, under the tab bar |
| `sticky_scroll` | `true`, `false` | `true` | The first lines of the scopes around the top line stay at the top |
| `show_status_bar` | `true`, `false` | `true` | The bar at the bottom of the window |

### Layout

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `show_sidebar` | `true`, `false` | `true` | Show the side panel at start |
| `sidebar_width` | 120 to 800 | 240 | Its width, in points |
| `sidebar_position` | `"left"`, `"right"` | `"left"` | Where the side panels go when `panel_positions` does not say. Any value other than `"right"` means left |
| `panel_positions` | An object, see below | none | Where each panel goes |
| `ui.row_padding` | 0 to 24 | 4 | Points added to each row of lists, tabs and bars |
| `ui.radius` | 0 to 16 | 4 | Radius of rounded corners, in points |
| `ui.scrollbar_width` | 0 to 24 | 0 | Width of scroll bars, in points. 0 is the built-in width |
| `scroll.invert` | `true`, `false` | `false` | Turn both scroll directions around |
| `scroll.invert_vertical` | `true`, `false` | `false` | Turn vertical scrolling around (wheel and trackpad) |
| `scroll.invert_horizontal` | `true`, `false` | `false` | Turn horizontal scrolling around |

`panel_positions` maps a panel to a side. The panels are `files`, `git`, `debug`, `collab`,
`agent`, `extensions`, `outline`, `database` and `terminal`. The sides are `"left"`,
`"right"`, `"top"` and `"bottom"` (`"up"` and `"down"` work too). A panel not named goes where
`sidebar_position` says; the terminal goes below the editors.

### Files and the session

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `file_icons` | `true`, `false` | `true` | Icons in the file tree and the file finder |
| `file_icon_colors` | `true`, `false` | `true` | Each kind of file in a color of its own |
| `tab_icons` | `true`, `false` | `false` | Icons in the tabs as well |
| `tree_indent_guides` | `true`, `false` | `true` | A vertical line under each open folder of the file tree |
| `restore_session` | `true`, `false` | `true` | Reopen the project's tabs, splits and panels. The session is still saved when this is `false`; `--no-session` neither restores nor saves it |

### Keystrokes

The keys being pressed, drawn over the window as KeyCastr does, for screencasts and
presentations. View > Toggle Keystrokes (Ctrl+Alt+Cmd+K on macOS, Ctrl+Alt+K elsewhere) shows
and hides them until the settings change. `"keystrokes": true` alone turns them on with the
other values at their defaults.

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `keystrokes.show` | `true`, `false` | `false` | Show the keys |
| `keystrokes.mode` | `"commands"`, `"modified"`, `"all"` | `"commands"` | Which keys: only with Cmd or Ctrl held, with any modifier held (Shift included), or every key |
| `keystrokes.position` | `"bottom-left"`, `"bottom-center"`, `"bottom-right"`, `"top-left"`, `"top-center"`, `"top-right"` | `"bottom-left"` | Where they appear |
| `keystrokes.margin_x` | 0 to 2000 | 10 | Points from the left or right edge |
| `keystrokes.margin_y` | 0 to 2000 | 10 | Points from the top or bottom edge |
| `keystrokes.font_size` | 8 to 96 | 16 | Size of the text, in points |
| `keystrokes.font` | A family name or a path to a font file | `""` | The font of the keys. Empty: the system's proportional font, SF on macOS, DejaVu Sans or Liberation Sans on Linux. When it is not found the status bar says so and that one is used. The system fonts and the editor's still give the symbols it lacks |
| `keystrokes.fade_delay` | 0.1 to 60 | 2 | Seconds a group of keys stays after its last key |
| `keystrokes.fade_duration` | 0 to 10 | 0.2 | Seconds it takes to fade out |
| `keystrokes.keystroke_delay` | 0 to 10 | 0.5 | A pause longer than this, in seconds, starts a new group |
| `keystrokes.mouse_clicks` | `true`, `false` | `false` | Show mouse clicks too |
| `keystrokes.background` | `"#rgb"`, `"#rrggbb"`, `"#rrggbbaa"` | `"#000000cc"` | Color behind the keys |
| `keystrokes.text` | As above | `"#ffffff"` | Color of the keys |

## A complete example

Every general key, set to its default except where a comment says otherwise. Copy what you
need; you do not have to keep the rest.

```jsonc
// ~/.config/wye/settings.json
{
    // --- Fonts ---
    "font_size": 13,                 // points, 6..72; default: 13
    "font": "",                      // family name or path; default: "" (the built-in font)
    "font_fallbacks": [],            // up to 4 names or paths, tried in order; default: none
    "font_features": {},             // { "ss01": true, "cv05": 2 } or "calt=0,ss01"; default: none
    "ligatures": true,               // false turns calt, liga and dlig off; default: true
    "line_height": "comfortable",    // 1.0..3.0, "comfortable" or "compact"; default: "comfortable"
    "ui_font": "",                   // family name or path; default: "" (the text font)
    // "ui_font_size": 13,           // points, 6..48; default: absent, the text size
    "ui_font_features": "",          // like font_features; default: none

    // --- Cursor ---
    "cursor": {
        "shape": "bar",              // "bar", "block", "underline" or "hollow"; default: "bar"
        "blink": true,               // default: true
        "width": 1.5,                // points, of the bar, 1..8; default: 1.5
    },

    // --- Editing ---
    "tab_width": 4,                  // 1..16; default: 4
    "indent_width": 4,               // 1..16; default: 4
    "use_tabs": false,               // default: false
    "soft_wrap": false,              // default: false
    "remove_trailing_whitespace_on_save": false, // default: false
    "ensure_final_newline_on_save": false,       // default: false
    "format_on_save": false,         // through the language server; default: false
    "languages": {                   // per language; default: none (example values below)
        "c": { "tab_width": 8, "indent_width": 4, "use_tabs": false },
        "go": { "use_tabs": true, "format_on_save": true },
    },

    // --- Display ---
    "line_numbers": true,            // default: true
    "highlight_current_line": true,  // default: true
    // "none", "selection", "boundary", "trailing" or "all"; default: "none"
    "show_whitespace": "none",
    "show_tab_bar": true,            // default: true
    "breadcrumbs": true,             // default: true
    "sticky_scroll": true,           // default: true
    "show_status_bar": true,         // default: true

    // --- Layout ---
    "show_sidebar": true,            // default: true
    "sidebar_width": 240,            // points, 120..800; default: 240
    "sidebar_position": "left",      // "left" or "right"; default: "left"
    "panel_positions": {             // "left", "right", "top", "bottom"; default: none
        "files": "left",
        "git": "left",
        "outline": "right",
        "agent": "right",
        "terminal": "bottom",
    },
    "ui": {
        "row_padding": 4,            // points, 0..24; default: 4
        "radius": 4,                 // points, 0..16; default: 4
        "scrollbar_width": 0,        // points, 0..24, 0 = built-in; default: 0
    },
    "scroll": {
        "invert_vertical": false,    // default: false
        "invert_horizontal": false,  // default: false
    },

    // --- Files and the session ---
    "file_icons": true,              // default: true
    "file_icon_colors": true,        // default: true
    "tab_icons": false,              // default: false
    "tree_indent_guides": true,      // default: true
    "restore_session": true,         // default: true

    // --- Keystrokes ---
    "keystrokes": {
        "show": false,               // default: false
        "mode": "commands",          // "commands", "modified" or "all"; default: "commands"
        // "bottom-left", "bottom-center", "bottom-right", "top-left", "top-center",
        // "top-right"; default: "bottom-left"
        "position": "bottom-left",
        "margin_x": 10,              // points, 0..2000; default: 10
        "margin_y": 10,              // points, 0..2000; default: 10
        "font_size": 16,             // points, 8..96; default: 16
        "font": "",                  // family name or path; default: "" (the system's font)
        "fade_delay": 2.0,           // seconds, 0.1..60; default: 2.0
        "fade_duration": 0.2,        // seconds, 0..10; default: 0.2
        "keystroke_delay": 0.5,      // seconds, 0..10; default: 0.5
        "mouse_clicks": false,       // default: false
        "background": "#000000cc",   // "#rgb", "#rrggbb" or "#rrggbbaa"; default: "#000000cc"
        "text": "#ffffff",           // default: "#ffffff"
    },

    // --- Theme (see themes.md) ---
    // "wye-dark", "wye-light", a file in themes/, or an extension's theme; default: "wye-dark"
    "theme": "wye-dark",
}
```

## Settings described elsewhere

| Key | See |
| --- | --- |
| `theme`, `theme_overrides` | [Themes](themes.md) |
| `lsp`, `download_language_servers`, `inlay_hints`, `semantic_highlighting`, `format_on_save` | [Language servers](language-servers.md) |
| `inline_blame` | [Git](git.md) |
| `review` | [Review](review.md) |
| `collab` | [Collaboration](collaboration.md) |
| `ai`, `inline_completions`, `mcp_servers`, `agents` | [AI agent](ai-agent.md) |
| `edit_predictions` | [Edit predictions](edit-predictions.md) |
| `data_sources` | [Data sources](data-sources.md) |

The debugger, tasks and extensions have no keys in `settings.json`; their configuration is in
files of their own (see the table of the configuration folder above).

## Limits

- There is no settings editor; settings are edited as JSON.
- Unknown and misspelt keys are ignored without a message.
- Settings apply to every project. Only the files of a project's `.wye/` folder named above
  differ between projects.
