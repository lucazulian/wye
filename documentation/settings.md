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

Wye > Settings > Settings Editor… (`open-settings-editor`) opens the Settings tab instead: every
setting with a control, a search and a description, written into `settings.json` with your
comments and layout kept. See [Settings editor](settings-editor.md).

Wye > Settings > Open Default Settings (`open-default-settings`) shows every key with the value
Wye uses when `settings.json` leaves it out, in the same form, in a tab of its own. The tab is
read-only: copy a key from it into `settings.json` to change it. It is written from the values
in the code each time it is opened, so it is always the defaults of the version running, and
your own settings never show in it. Some values depend on where Wye runs: `collab.name` is your
user name, and `languages` lists the languages of the installed extensions too. `lsp` is empty:
the built-in language servers are not settings (see [Languages](languages.md)).

What the configuration folder holds:

| Path | What it is |
| --- | --- |
| `settings.json` | The settings (this page) |
| `keymap.json` | Your key bindings; see [Keymap](keymap.md) |
| `themes/NAME.json` | Your themes; see [Themes](themes.md) |
| `icon_themes/NAME.json` | Your icon themes, with their SVG files; see [Icon themes](icon-themes.md) |
| `tasks.json` | Tasks available in every project; see [Terminal and tasks](terminal-and-tasks.md) |
| `debug.json` | Debug configurations available in every project; see [Debugger](debugger.md) |
| `snippets/` | Your snippets, `LANGUAGE.json` or for every language; see [Snippets](snippets.md) |
| `extensions/` | Installed extensions; see [Extensions](extensions.md) |
| `extensions.json` | Which extensions are turned off, `{ "disabled": [...] }` (written by Wye) |
| `dictionary.txt` | Your own spelling dictionary, one word a line; see [Spell checking](spell-checking.md) |
| `grammars/` | Extra tree-sitter grammars, as shared libraries; see [Languages](languages.md) |
| `trusted.json` | The folders you trusted to run their own programs |
| `python.json` | Per project, the Python interpreter chosen in the list; see [Python](python.md) (written by Wye) |
| `recent.json` | The recent folders of File > Open Recent |
| `updates.json` | The release or the commit skipped in the card of an update; see [Updates](updates.md) (written by Wye) |
| `sessions/` | One file per project: open tabs, splits, panels (written by Wye) |
| `logs/` | One log per language server, and `remote.log` for remote projects (written by Wye) |
| `threads/` | Agent threads kept, one folder per project, with pasted pictures; see [Agent threads](agent-threads.md) (written by Wye) |
| `containers/layout.json` | Where the cards of the Containers graph were put, per project; see [Containers](containers.md) (written by Wye) |
| `debug/` | Breakpoints and watches per project (written by Wye) |
| `consoles/` | The SQL console of each data source (written by Wye) |

Downloaded programs (language servers, models) and other data go to a separate data folder:
`$WYE_DATA_DIR`, else `$WYE_CONFIG_DIR/data` when `WYE_CONFIG_DIR` is set, else
`$XDG_DATA_HOME/wye`, else `~/.local/share/wye`. It holds the downloaded language servers,
the models of edit predictions and voice input, local history (`history/`, see
[Local history](local-history.md)), the state of reviews (`review/`, see [Review](review.md)),
and telemetry exports and reports (`telemetry/`, `diagnostics/`, see [Telemetry](telemetry.md)).

Wye > Clean Up Files… says what the logs, the local history, the downloads and the list of recent
folders take, and removes them: see [Clean up files](clean-up.md).

There are no per-project settings files. A few features read files of the project itself, in
its `.wye/` folder: `tasks.json` ([Terminal and tasks](terminal-and-tasks.md)), `debug.json`
([Debugger](debugger.md)), `data_sources.json` ([Data sources](data-sources.md)), `snippets/`
([Snippets](snippets.md)) and `dictionary.txt` ([Spell checking](spell-checking.md)). Request
files read `http-client.env.json` beside them or at the project's root
([HTTP client](http-client.md)); Wye Agent reads the project's rules file
([AI agent](ai-agent.md)).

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
| `ui_font` | A family name or a path, or `"text"` | `""` | The font of everything around the text: tabs, panels, lists, bars. Empty is the system's interface font (SF Pro on macOS; Noto Sans, Ubuntu or DejaVu Sans on Linux, the first found), `"text"` the text's font. Bold in the interface needs a font with a bold face beside it, which SF Pro, a single variable file, does not have |
| `ui_font_size` | 6 to 48, or 0 | 0 | Its size, in points; 0 follows the text size |
| `ui_font_features` | Like `font_features` | none | Its OpenType features |

Tabs, the file tree, the status bar and terminals can each have a font and a size of their own:
see `tabs`, `file_tree`, `status_bar` and `terminal` under
[Parts of the window](#parts-of-the-window).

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
| `fallback_encoding` | `"windows-1252"`, `"iso-8859-1"`, `"iso-8859-15"`, `"iso-8859-2"`, `"windows-1250"`, `"windows-1251"`, `"mac-roman"`, `"utf-8"` | `"windows-1252"` | What reads a file that has no byte order mark and is not valid UTF-8; `"utf-8"` replaces what is not UTF-8. See [Encodings](encodings.md) |
| `languages` | An object, see below | none | Settings for one language, which win over the general ones |

A built-in language may have conventions of its own, which come before the general values:
Rust, for example, indents by 4 with spaces whatever `indent_width` and `use_tabs` say.
`languages` comes before both.

#### `languages`

```jsonc
"languages": {
    "c": { "tab_width": 8, "indent_width": 4, "use_tabs": false },
    "go": { "use_tabs": true, "format_on_save": true },
    "thrift": { "indent_width": 2 }
}
```

Each key is the name of a language, as listed in [Languages](languages.md) (`c`, `cpp`,
`rust`, `python`, `makefile`, ...), or of a language an extension adds. Any other name applies
to files whose extension is that name: `"thrift"` applies to `*.thrift`.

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
| `relative_line_numbers` | `true`, `false` | `false` | Each number is the distance from the cursor's line, which keeps its own number. Lines of a multibuffer keep the numbers of their files |
| `gutter.line_numbers` | `true`, `false` | `true` | The same as `line_numbers`; this one wins when both are present |
| `gutter.folds` | `true`, `false` | `true` | The `+` in the gutter of a folded line |
| `gutter.runnables` | `true`, `false` | `true` | The triangle of a test or `main` that can be run. Hidden, it cannot be clicked; the Run menu still runs it |
| `gutter.min_line_number_digits` | 1 to 10 | 3 | The gutter is at least this many digits wide |
| `git.git_gutter` | `"tracked_files"`, `"hide"` | `"tracked_files"` | The bars of lines changed since the last commit |
| `current_line_highlight` | `"none"`, `"gutter"`, `"line"`, `"all"` | `"all"` | What marks the cursor's line: its number in `line_number_active`, a band behind it in `line_highlight`, both, or neither. The band shows only in the focused editor, without a selection |
| `highlight_current_line` | `true`, `false` | `true` | The older form: `true` is `"all"`, `false` is `"gutter"`. `current_line_highlight` wins when both are present |
| `wrap_guides` | A list of up to 8 columns, 1 to 1000 | `[]` | A thin vertical line at each column, behind the text, in the theme's `wrap_guide` color. Other values in the list are skipped |
| `show_wrap_guides` | `true`, `false` | `true` | `false` hides the guides of `wrap_guides` without removing them |
| `show_whitespace` | `"none"`, `"selection"`, `"boundary"`, `"trailing"`, `"all"`, or `true` / `false` | `"none"` | Which blanks get a mark: a dot for a space, an arrow for a tab, `¬` at the end of a line (that one with `"all"` and `"selection"` only). `"selection"`: inside selections; `"boundary"`: all but single spaces between words; `"trailing"`: after the last character of a line. `true` is `"all"`, `false` is `"none"` |
| `show_tab_bar` | `true`, `false` | `true` | The row of tabs above each pane |
| `tab_bar.show` | `true`, `false` | `true` | The same; this one wins when both are present |
| `tab_bar.show_nav_history_buttons` | `true`, `false` | `true` | Back and Forward before the tabs of a pane of files |
| `tab_bar.show_tab_bar_buttons` | `true`, `false` | `true` | New File, Split Right and Zoom after them |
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
| `ui.border_width` | 0 to 8 | 1 | Width, in points, of the lines between split panes, between the editors and the terminals, and at the inner edge of the side docks. 0 removes them; the edges can still be dragged |
| `active_pane_modifiers.border_size` | 0 to 8 | 0 | A line of this width, in points, around the focused pane in `pane_focused_border`, once the editors are split or the terminals are open |
| `active_pane_modifiers.inactive_opacity` | 0.2 to 1 | 1 | The other panes are faded towards the background, to this opacity. 1 leaves them as they are |
| `scrollbar.show` | `"auto"`, `"always"`, `"never"` | `"auto"` | The scroll bars of editors, terminals, tables, previews and the side panels (file tree, Git, Debug, Collaboration, Agent, Outline, Extensions, Database), down the right edge and, where the view also scrolls sideways, along the bottom. `"auto"`: on the view that scrolls or has the pointer over a bar's edge, then they fade, none while the window is not focused; `"always"`: in every view; `"never"`: none. `"system"` means `"auto"` |
| `scrollbar.git_diff` | `true`, `false` | `true` | Marks on an editor's scroll bar where lines changed since the last commit, in the colors of the gutter's bars. They stay when the bar fades; `"show": "never"` hides them too |
| `vertical_scroll_margin` | 0 to 32 | 3 | Lines kept between the cursor and the top or bottom of the view as it follows the cursor; at most a third of the view |
| `horizontal_scroll_margin` | 0 to 32 | 4 | Columns kept beside the cursor as the view follows it sideways |
| `scroll_beyond_last_line` | `"one_page"`, `"off"`, `"vertical_scroll_margin"` | `"one_page"` | How far the text scrolls past its end: until the last line is at the top, until it is at the bottom, or `vertical_scroll_margin` lines past the bottom |
| `scroll.invert` | `true`, `false` | `false` | Turn both scroll directions around |
| `scroll.invert_vertical` | `true`, `false` | `false` | Turn vertical scrolling around (wheel and trackpad) |
| `scroll.invert_horizontal` | `true`, `false` | `false` | Turn horizontal scrolling around |

`panel_positions` maps a panel to a side. The panels are `files`, `git`, `debug`, `collab`,
`agent`, `extensions`, `outline`, `database` and `terminal`. The sides are `"left"`,
`"right"`, `"top"` and `"bottom"` (`"up"` and `"down"` work too), or `"default"`. A panel not
named, or named with `"default"`, goes where `sidebar_position` says; the terminal goes below
the editors.

### Files and the session

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `file_icons` | `true`, `false` | `true` | Icons in the file tree and the file finder |
| `file_icon_colors` | `true`, `false` | `true` | Each kind of file in a color of its own |
| `icon_theme` | `"wye"` or a name | `"wye"` | The drawings of the file icons; see [Icon themes](icon-themes.md) |
| `tab_icons` | `true`, `false` | `true` | Icons in the tabs as well |
| `tree_indent_guides` | `true`, `false` | `true` | A vertical line under each open folder of the file tree |
| `restore_session` | `true`, `false` | `true` | Reopen the project's tabs, splits and panels, and the agent threads that were open. The session is still saved when this is `false`; `--no-session` neither restores nor saves it |
| `hot_exit` | `true`, `false` | `true` | Quit without asking about unsaved changes: their text, and that of untitled tabs, is kept beside the session and comes back at the next start. Nothing is kept where no session is restored (`restore_session` off, `--no-session`); see [Hot exit](hot-exit.md) |
| `windows.open_in` | `"existing"`, `"new"` | `"existing"` | Whether Open Folder and Open Recent replace the project of the window (`"existing"`) or open the folder in a new window, the project staying where it is (`"new"`); see [Projects and files](projects-and-files.md#windows-and-processes) |
| `windows.restore` | `"all"`, `"last"`, `"none"` | `"all"` | What comes back when Wye starts with no path: every window that was open, the one that was in front, or one empty window. Read from the configuration folder's settings only |
| `windows.quit_when_last_window_closes` | `"auto"`, `true`, `false` | `"auto"` | Whether Wye ends with its last window. `"auto"` stays in the Dock on macOS and ends elsewhere |
| `windows.single_instance` | `true`, `false` | `true` | A second `wye` hands its path to the one that runs. `false` makes every `wye` a process of its own. Read from the configuration folder's settings only |
| `windows.menu_bar_icon` | `true`, `false` | `true` | macOS: Wye's icon in the system's menu bar, with its menu; see [Menu bar icon](menu-bar-icon.md). Elsewhere it does nothing |
| `large_files.background_kb` | 1 to 4194304 | `2048` | A file of at least this many KB is read in the background: its tab opens at once and shows how far it got, read-only until the text is in; see [Projects and files](projects-and-files.md#large-files) |
| `large_files.plain_kb` | 1 to 4194304 | `16384` | A file of at least this many KB has no syntax colors, folds, outline or language server |
| `large_files.read_only_kb` | 1 to 4194304 | `1048576` | A file of at least this many KB opens read-only |
| `control_socket` | `true`, `false` | `true` | Listen on a private socket that `wye ctl` and agents drive the window through; see [Agent threads](agent-threads.md) |

### Parts of the window

Wye groups the settings of some parts of the window in an object each. A part
without a `font` or `font_size` uses the interface font (`ui_font`, `ui_font_size`), and a
terminal the text font (`font`, `font_size`, `line_height`). A named font goes first, and the
fonts of what the part follows still give the characters it lacks. A font that is not found
is reported in the status bar. File icons keep the size of the text font.

| Key | Values | Default | Meaning |
| --- | --- | --- | --- |
| `tabs.font` | A family name or a path | `""` | The font of the tab titles. The tab bar takes the height of this font |
| `tabs.font_size` | 6 to 48, or 0 | 0 | Its size in points; 0 follows `ui_font_size` |
| `tabs.file_icons` | `true`, `false` | `true` | The same as `tab_icons`; this one wins when both are present |
| `tabs.git_status` | `true`, `false` | `false` | Tab titles in the colors of their git status, as in the file tree: `git_added`, `git_modified` |
| `tabs.close_button` | `"always"`, `"hover"`, `"hidden"` | `"hover"` | When the cross of a tab shows. With `"hidden"` a click at the right end of a tab no longer closes it; the middle button and Cmd+W still do. The pin shows in every case; the dot of unsaved changes gives way to the cross under the pointer, unless it is `"hidden"` |
| `tabs.close_position` | `"right"`, `"left"` | `"right"` | Which end of a tab has the cross, the dot of unsaved changes and the pin, and closes the tab when clicked. With `"left"` they come before the icon and the name |
| `tabs.indicator` | `"top"`, `"bottom"`, `"none"` | `"top"` | Where the active tab of the focused pane has its line, in `tab_indicator` |
| `file_tree.font` | A family name or a path | `""` | The font of the file tree's rows (the row of panel names above it keeps the interface font) |
| `file_tree.font_size` | 6 to 48, or 0 | 0 | Its size in points; 0 follows `ui_font_size`. Rows take the height of this font plus `ui.row_padding` |
| `file_tree.indent_size` | 0 to 40 | 0 | Points each level of folders is indented by; 0 is the width of two digits of the tree's font |
| `file_tree.indent_guides` | `true`, `false` | `true` | The same as `tree_indent_guides`; this one wins when both are present |
| `file_tree.auto_fold_dirs` | `true`, `false` | `true` | A folder whose only entry is a folder shares its row with it: `src / main`. The row acts on the last folder |
| `file_tree.diagnostics` | `"off"`, `"errors"`, `"all"` | `"all"` | A dot on the files a language server reports problems in, and on the folders that hold them: none, errors alone, or errors and warnings |
| `file_tree.sizes` | `true`, `false` | `false` | Each entry of the tree with its size on disk, and a bar for its part of the folder that holds it. View > File Sizes in the Tree turns it on and off until the settings are read again |
| `status_bar.show` | `true`, `false` | `true` | The same as `show_status_bar`; this one wins when both are present |
| `status_bar.font` | A family name or a path | `""` | The font of the status bar, which takes the height of this font |
| `status_bar.font_size` | 6 to 48, or 0 | 0 | Its size in points; 0 follows `ui_font_size` |
| `status_bar.meters` | `true`, `false` | `true` | CPU, memory and frame times at the right end of the bar; a click opens the performance panel |
| `terminal.font` | A family name or a path | `""` | The font of terminals. It should be monospaced: cells are as wide as its space |
| `terminal.font_size` | 6 to 72, or 0 | 0 | Its size in points; 0 follows `font_size`, and so Cmd+= and Cmd+- |
| `terminal.line_height` | 1.0 to 3.0, or 0 | 0 | Height of a terminal line as a multiple of the size; 0 follows `line_height` |
| `terminal.cursor_shape` | `"block"`, `"bar"`, `"underline"`, `"hollow"` | `"block"` | The cursor's shape until the program in the terminal asks for one. An unfocused terminal draws an outline |
| `terminal.max_scroll_history_lines` | 0 to 100000 | 10000 | Lines kept above the screen. Applies to terminals opened after the change |
| `serial.baud` | A speed serial ports have: 300 to 230400, and higher ones where the system has them | 115200 | Bits per second of a serial monitor that names no speed; see [Boards and microcontrollers](embedded.md). Another value is ignored |
| `serial.enter` | `"cr"`, `"lf"`, `"crlf"` | `"cr"` | What Enter sends in a serial monitor |

The colors of these parts are in the theme: `tab_bar`, `tab_active_text`, `status_bar`,
`terminal_background` and the others listed in [Themes](themes.md#all-colors).

### Keystrokes

`keystrokes` sets the overlay that shows the keys being pressed: which keys, where, the font,
how long the bubbles stay and their colors. Every key is described in
[Keystrokes overlay](keystrokes.md#settings).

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
    "ui_font": "",                   // family name, path or "text"; default: "" (the system's)
    "ui_font_size": 0,               // points, 6..48, 0 follows the text size; default: 0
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
    "fallback_encoding": "windows-1252", // reads files that are not UTF-8; default: "windows-1252"
    "languages": {                   // per language; default: none (example values below)
        "c": { "tab_width": 8, "indent_width": 4, "use_tabs": false },
        "go": { "use_tabs": true, "format_on_save": true },
    },

    // --- Display ---
    "line_numbers": true,            // default: true
    "relative_line_numbers": false,  // default: false
    "gutter": {
        "line_numbers": true,        // wins over line_numbers; default: true
        "folds": true,               // default: true
        "runnables": true,           // default: true
        "min_line_number_digits": 3, // 1..10; default: 3
    },
    "git": {
        "git_gutter": "tracked_files", // "tracked_files" or "hide"; default: "tracked_files"
    },
    // "none", "gutter" (the number), "line" (the band) or "all"; default: "all"
    "current_line_highlight": "all",
    "wrap_guides": [],               // columns, e.g. [80, 100], at most 8; default: none
    "show_wrap_guides": true,        // default: true
    // "none", "selection", "boundary", "trailing" or "all"; default: "none"
    "show_whitespace": "none",
    "show_tab_bar": true,            // default: true
    // "tab_bar": { "show": true },  // another form of show_tab_bar, and wins over it
    "tab_bar": {
        "show_nav_history_buttons": true, // Back and Forward before the tabs; default: true
        "show_tab_bar_buttons": true,     // New File and Split Right after them; default: true
    },
    "breadcrumbs": true,             // default: true
    "sticky_scroll": true,           // default: true
    "show_status_bar": true,         // default: true

    // --- Layout ---
    "show_sidebar": true,            // default: true
    "sidebar_width": 240,            // points, 120..800; default: 240
    "sidebar_position": "left",      // "left" or "right"; default: "left"
    "panel_positions": {             // "left", "right", "top", "bottom", "default"; default:
                                     // "default" for each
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
        "border_width": 1,           // points, 0..8, lines between panes and docks; default: 1
    },
    "active_pane_modifiers": {
        "border_size": 0,            // points, 0..8, a line around the focused pane; default: 0
        "inactive_opacity": 1.0,     // 0.2..1, the other panes faded; default: 1.0
    },
    "scroll": {
        "invert_vertical": false,    // default: false
        "invert_horizontal": false,  // default: false
    },
    "scrollbar": {
        "show": "auto",              // "auto", "always" or "never"; default: "auto"
        "git_diff": true,            // changes since the last commit marked; default: true
    },
    "vertical_scroll_margin": 3,     // lines, 0..32; default: 3
    "horizontal_scroll_margin": 4,   // columns, 0..32; default: 4
    // "one_page", "off" or "vertical_scroll_margin"; default: "one_page"
    "scroll_beyond_last_line": "one_page",

    // --- Files and the session ---
    "file_icons": true,              // default: true
    "file_icon_colors": true,        // default: true
    "icon_theme": "wye",             // "wye" or an icon theme's name; default: "wye"
    "tab_icons": true,               // default: true
    "tree_indent_guides": true,      // default: true
    "restore_session": true,         // default: true
    "hot_exit": true,                // quit without asking, unsaved changes kept; default: true
    "windows": {
        "open_in": "existing",       // "existing" or "new"; default: "existing"
        "restore": "all",            // "all", "last" or "none"; default: "all"
        "quit_when_last_window_closes": "auto", // "auto", true or false; default: "auto"
        "single_instance": true,     // default: true
        "menu_bar_icon": true,       // macOS: the icon in the menu bar; default: true
    },
    "large_files": {
        "background_kb": 2048,       // KB, 1..4194304; default: 2048
        "plain_kb": 16384,           // KB, 1..4194304; default: 16384
        "read_only_kb": 1048576,     // KB, 1..4194304; default: 1048576
    },
    "control_socket": true,          // default: true

    // --- Parts of the window ---
    "tabs": {
        "font": "",                  // family name or path; default: "" (the interface font)
        "font_size": 0,              // points, 6..48, 0 = ui_font_size; default: 0
        "file_icons": true,          // the same as tab_icons; default: true
        "git_status": false,         // titles in the colors of their git status; default: false
        "close_button": "hover",     // "always", "hover" or "hidden"; default: "hover"
        "close_position": "right",   // "right" or "left"; default: "right"
        "indicator": "top",          // "top", "bottom" or "none"; default: "top"
    },
    "file_tree": {
        "font": "",                  // family name or path; default: "" (the interface font)
        "font_size": 0,              // points, 6..48, 0 = ui_font_size; default: 0
        "indent_size": 0,            // points per level, 0..40, 0 = two digits; default: 0
        "indent_guides": true,       // the same as tree_indent_guides; default: true
        "auto_fold_dirs": true,      // folders holding one folder share a row; default: true
        "diagnostics": "all",        // "off", "errors" or "all"; default: "all"
        "sizes": false,              // each entry with its size on disk; default: false
    },
    "status_bar": {
        "show": true,                // the same as show_status_bar; default: true
        "font": "",                  // family name or path; default: "" (the interface font)
        "font_size": 0,              // points, 6..48, 0 = ui_font_size; default: 0
        "meters": true,              // CPU, memory and frame times; default: true
    },
    "terminal": {
        "font": "",                  // family name or path; default: "" (the text font)
        "font_size": 0,              // points, 6..72, 0 = font_size; default: 0
        "line_height": 0,            // 1.0..3.0, 0 = line_height; default: 0
        "cursor_shape": "block",     // "block", "bar", "underline", "hollow"; default: "block"
        "max_scroll_history_lines": 10000, // 0..100000; default: 10000
    },
    "serial": {
        "baud": 115200,              // a serial monitor's speed; default: 115200
        "enter": "cr",               // what Enter sends: "cr", "lf", "crlf"; default: "cr"
    },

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
    // "wye-dark", "wye-light", another built-in theme ("catppuccin-mocha", "gruvbox-light",
    // "tokyo-night-storm"..., see themes.md), a file in themes/, or an extension's theme;
    // default: "wye-dark"
    "theme": "wye-dark",
    // Or one theme per appearance; "mode": "system" (default), "light" or "dark":
    // "theme": { "mode": "system", "light": "wye-light", "dark": "wye-dark" },
}
```

## Settings described elsewhere

| Key | See |
| --- | --- |
| `theme`, `theme_overrides` | [Themes](themes.md) |
| `lsp`, `download_language_servers`, `inlay_hints`, `semantic_highlighting`, `format_on_save`, `document_highlights`, `code_lens`, `format_on_type` | [Language servers](language-servers.md) |
| `inline_blame` | [Git](git.md) |
| `spell_check` | [Spell checking](spell-checking.md) |
| `extension_registry` | [Extensions](extensions.md#installing-from-a-registry) |
| `file_scan_exclusions`, `file_scan_inclusions` | [Projects and files](projects-and-files.md#what-the-project-hides) |
| `review` | [Review](review.md) |
| `compare` | [Compare](compare.md) |
| `collab` | [Collaboration](collaboration.md) |
| `ai`, `inline_completions`, `mcp_servers`, `agents` | [AI agent](ai-agent.md) |
| `edit_predictions` | [Edit predictions](edit-predictions.md) |
| `voice` | [Voice input](voice-input.md) |
| `data_sources` | [Data sources](data-sources.md) |
| `local_history` | [Local history](local-history.md) |
| `telemetry` | [Telemetry](telemetry.md) |
| `updates` | [Updates](updates.md#settings) |
| `storage` | [Clean up files](clean-up.md#settings) |
| `containers` | [Containers](containers.md) |
| `http_client` | [HTTP client](http-client.md) |
| `remote` | [Remote development](remote-development.md) |
| `python` | [Python](python.md#settings) |
| `keystrokes` | [Keystrokes overlay](keystrokes.md) |
| `base_keymap` | [Keymap](keymap.md#the-keys-of-another-editor) |
| `modal_editing`, `modal` | [Modal editing](modal-editing.md#settings) |
| `zen_mode` | [Zen mode](zen-mode.md) |
| `record` | [Screen recording](recording.md#settings) |

The debugger, tasks and extensions have no keys in `settings.json`; their configuration is in
files of their own (see the table of the configuration folder above).

## Limits

- The Settings tab edits objects (`lsp`, `theme_overrides`, `data_sources`...) only by opening
  `settings.json` at their key; see [Settings editor](settings-editor.md).
- Open Default Settings shows values, not what they mean: the meanings and ranges are on this
  page and the pages of each feature.
- Unknown and misspelt keys are ignored without a message.
- Settings apply to every project. Only the files of a project's `.wye/` folder named above
  differ between projects.
