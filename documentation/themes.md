# Themes

A theme gives Wye its colors: the interface, the text, and syntax highlighting. Wye has 26
built-in themes: its own `wye-dark` and `wye-light`, and 24 whose palettes follow the themes
of [tuicr](https://tuicr.dev/) (Catppuccin, Gruvbox, Nord, Tokyo Night...). You can write your own as a JSON file, take one from an extension, or change
a few colors of any theme from `settings.json`.

## Choosing a theme

View > Theme… (also Wye > Settings > Theme… on macOS, and the action `choose-theme`) opens the
list of every theme there is: the built-in ones, then the files of `themes/` in the
configuration folder by name, then the themes of the extensions that are on. Beside each name
is where it comes from (`built-in`, `file`, `extension`) and whether it is a `dark` or a
`light` one, which Wye tells from its background. The theme in use is marked `current`, and
is the one selected when the list opens.

![The list of themes over a C file, drawn in the theme selected in the list](screenshots/theme-picker.png)

| Key or mouse | What it does |
| --- | --- |
| Up, Down (Ctrl+P, Ctrl+N), the wheel | Select another theme: the whole window, and every other window of Wye, is drawn with it at once |
| Typing | Keeps the themes whose names match; the first of them is selected, and shown |
| Enter, or a click on a theme | Keeps the theme selected: it is written as `theme` in `settings.json`, whose other keys and comments stay |
| Escape, or a click outside the list | Closes the list and goes back to the theme of the settings |

Moving in the list writes nothing: the theme shown is a preview until Enter. It ends, and the
theme of the settings is back, whenever the list goes: closed, replaced by another list (Go to
File, the command palette), or its window closed. `theme_overrides` apply to the theme
previewed as they would if it were chosen. While nothing matches what is typed, the theme of
the settings is shown, and Enter chooses nothing. A theme file that cannot be read is listed
too, without `dark` or `light`: selecting it says why in the status bar.

When `theme` names a light and a dark theme (see [Light and dark](#light-and-dark)), the list
is about the one in use: the theme chosen is written as `theme.light` or `theme.dark`, and
the mode and the other theme stay as they are.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `choose-theme` | | View > Theme…; Wye > Settings > Theme… | Opens the list of themes |
| `choose-theme:NAME` | | | Writes the theme `NAME` to `settings.json` without the list, when there is a theme of that name; else the status bar says `there is no theme "NAME"` |

`choose-theme:NAME` is for the keymap and for scripts: two keys that switch between a light
and a dark theme, for example.

```jsonc
// keymap.json
[
    {
        "bindings": {
            "f5": "choose-theme:wye-light",
            "f6": "choose-theme:catppuccin-mocha",
        },
    },
]
```

The [Settings tab](settings-editor.md) opens the same list from its `theme` row. The theme can
also be set by hand: `theme` in `settings.json` (see [Settings](settings.md)):

```jsonc
"theme": "wye-light"
```

| Value | Theme |
| --- | --- |
| `"wye-dark"` | The built-in dark theme (the default), with the colors of One Dark |
| `"wye-light"` | The built-in light theme |
| One of the [other built-in themes](#built-in-themes) | That theme, such as `"catppuccin-mocha"` |
| Any other name | The file `themes/NAME.json` in the configuration folder; if there is no such file, a theme of that name from an installed extension (see [Extensions](extensions.md)) |

A theme written by hand changes when the settings are saved. A name that is found nowhere
leaves the colors of `wye-dark`, and the status bar says `theme "NAME" not found`.

### Built-in themes

Besides `wye-dark` and `wye-light`, these themes are built in. Their palettes follow tuicr's
themes of the same names; each palette (background, panels, text, accent, cursor and seven
hues) is spread over all of Wye's colors in the same way, so every theme colors the same parts
alike. Names are written exactly as below, in lower case.

| Name | Appearance | Background | Text | Accent |
| --- | --- | --- | --- | --- |
| `tuicr-dark` | Dark | `#18181c` | `#d2d2d2` | `#5ac8ff` |
| `tuicr-light` | Light | `#f5f3e8` | `#1e1e1e` | `#003c8c` |
| `ayu-light` | Light | `#fafafa` | `#5c6773` | `#36a3d9` |
| `ayu-mirage` | Dark | `#1f2430` | `#cccac2` | `#ffa659` |
| `onedark` | Dark | `#282c34` | `#abb2bf` | `#61afef` |
| `github-light` | Light | `#ffffff` | `#1f2328` | `#0969da` |
| `github-dark` | Dark | `#0d1117` | `#e6edf3` | `#58a6ff` |
| `github-dark-colorblind` | Dark | `#0d1117` | `#f0f6fc` | `#4493f8` |
| `catppuccin-latte` | Light | `#eff1f5` | `#4c4f69` | `#1e66f5` |
| `catppuccin-frappe` | Dark | `#303446` | `#c6d0f5` | `#8caaee` |
| `catppuccin-macchiato` | Dark | `#24273a` | `#cad3f5` | `#8aadf4` |
| `catppuccin-mocha` | Dark | `#1e1e2e` | `#cdd6f4` | `#89b4fa` |
| `gruvbox-dark` | Dark | `#1d2021` | `#d4be98` | `#8ec07c` |
| `gruvbox-light` | Light | `#f9f5d7` | `#654735` | `#427b58` |
| `nord-dark` | Dark | `#2e3440` | `#d8dee9` | `#88c0d0` |
| `nord-light` | Light | `#eceff4` | `#2e3440` | `#5e81ac` |
| `nord-dark-high-contrast` | Dark | `#2e3440` | `#eceff4` | `#88c0d0` |
| `nord-light-high-contrast` | Light | `#eceff4` | `#2e3440` | `#5e81ac` |
| `solarized-light` | Light | `#fdf6e3` | `#586e75` | `#268bd2` |
| `solarized-dark` | Dark | `#002b36` | `#839496` | `#268bd2` |
| `tokyo-night-storm` | Dark | `#24283b` | `#c0caf5` | `#7aa2f7` |
| `tokyo-night-day` | Light | `#e1e2e7` | `#3760bf` | `#2e7de9` |
| `everforest-dark` | Dark | `#2d353b` | `#d3c6aa` | `#83c092` |
| `everforest-light` | Light | `#fdf6e3` | `#5c6a72` | `#35a77c` |

How a palette becomes Wye's colors:

| Wye's colors | From the palette |
| --- | --- |
| `background`, `tab_active` | The background |
| `panel`, `sidebar`, `tab_inactive`, `graph_background` | The surface (tuicr's status bar) |
| `text`, `syn_punctuation` | The text |
| `dim`, `link_other` | The secondary text; `scrollbar` and `bracket` are it, translucent |
| `syn_comment`, `inlay` | The comments' color |
| `gutter_line`, `panel_border` | A quiet line color and the border color |
| `accent`; `selection` | The accent; the accent at about 25% opacity |
| `cursor`; `find_current` | The cursor's color; the same, translucent |
| `line_highlight`, `find_match` | The cursor line's band and tuicr's search match, translucent |
| `bad`, `syn_property`, `syn_tag`, `remote0` | Red |
| `syn_number`, `syn_constant`, `syn_strong`, `link_cache` | Orange |
| `warn`, `syn_type`, `syn_attribute`, `meter_cpu` | Yellow |
| `good`, `syn_string`, `syn_literal`, `link_proxy` | Green |
| `syn_operator`, `syn_escape`, `syn_link` | Cyan |
| `syn_function`, `syn_label`, `syn_title`, `link_database` | Blue |
| `syn_keyword`, `syn_emphasis`, `meter_memory` | Magenta |

The other colors of the [table](#all-colors) take the hue of the same role (the six `remote`,
`graph_box` and `container_` colors, `prediction_` and `diff_word_` colors), and the
[derived colors](#derived-colors) follow as in every theme. tuicr gives its syntax colors
through separate syntax themes; Wye takes them from the palette, so the code looks close to
tuicr's but not identical. A few colors are Wye's own choice where tuicr's palette did not
give one or would be hard to read in an editor: the orange of `tuicr-dark` (Base16 Eighties'),
the secondary text of the Nord and Tokyo Night themes, the keyword color (mauve) of the
Catppuccin themes, and darker hues in `nord-light` and `nord-light-high-contrast`.

Any color of a built-in theme can be changed with `theme_overrides`, in a part named after the
theme:

```jsonc
"theme": "catppuccin-mocha",
"theme_overrides": {
    "catppuccin-mocha": { "cursor": "#f5e0dc" },
},
```

### Light and dark

`theme` can also name two themes, one for each appearance:

```jsonc
"theme": {
    "mode": "system",      // "system", "light" or "dark"; default: "system"
    "light": "wye-light",  // any name `theme` accepts, such as "gruvbox-light"; default: "wye-light"
    "dark": "wye-dark",    // default: "wye-dark"
}
```

| `mode` | Theme used |
| --- | --- |
| `"system"` | `dark` while the system's appearance is dark, `light` otherwise. It changes as soon as the system switches, without saving the settings. When the system does not say, `dark` |
| `"light"` | Always `light` |
| `"dark"` | Always `dark` |

The theme chosen is the one `theme_overrides` parts by theme name apply to. An unknown `mode`
counts as `"system"`. Writing `theme` as a name again leaves the mode.

## Theme files

A theme file is `themes/NAME.json` in the configuration folder, so `~/.config/wye/themes/dusk.json`
is chosen with `"theme": "dusk"`. It is JSON with comments and trailing commas allowed, and
has up to four keys, all optional, though at least one of `colors`, `styles` and `icons` must
be there:

```jsonc
// ~/.config/wye/themes/dusk.json
{
    "name": "Dusk",            // a label; the file name is what "theme" uses
    "colors": {
        "background": "#1b1d26",
        "text": "#d8dae6",
        "selection": "#5a6ad040",
        "syn_keyword": "#c792ea",
        "syn_comment": "#676e95",
    },
    "styles": {
        "syn_keyword": "bold",
        "syn_comment": "italic",
    },
    "icons": {
        "rust": "#dea584",     // a kind of file
        "folder": "#8a9cc6",   // every folder
        "src": "#82aaff",      // folders named "src"
    },
}
```

A theme file starts from `wye-dark`: every color it does not name keeps the value of
`wye-dark`. Write a light theme in full, or most of it will stay dark. A file named after a
built-in theme is not read: the built-in theme wins.

Wye reloads the theme file when it changes. If you create the file after setting its name in
`theme`, save `settings.json` again so that Wye looks for it.

### `colors`

Each key is a color name from the table below, and each value a color:

| Form | Example | Meaning |
| --- | --- | --- |
| `#rgb` | `#e6b` | Each digit doubled (`#ee66bb`), opaque |
| `#rrggbb` | `#e066b0` | Opaque |
| `#rrggbbaa` | `#e066b080` | The last pair is the opacity, `00` transparent to `ff` opaque |

Hexadecimal digits may be upper or lower case. Names of colors that do not exist are ignored.
A value that is not a color makes the whole file fail: the status bar says
`theme NAME: color "KEY" must be ...` and the theme stays at `wye-dark`.

Many colors are drawn over others (selections, highlights, matches), so they need some
transparency to let the text show through; the built-in values in the table show how much.

### All colors

| Name | Meaning | `wye-dark` | `wye-light` |
| --- | --- | --- | --- |
| `background` | The editor and the window behind everything | `#282c33` | `#fafafa` |
| `text` | Ordinary text | `#acb2be` | `#24292e` |
| `dim` | Secondary text: hints, quieter labels, disabled menu items | `#878a98` | `#8a929b` |
| `gutter_line` | Thin separating lines between bars and panels | `#363c46` | `#00000014` |
| `scrollbar` | Scroll bars | `#c8ccd44c` | `#00000038` |
| `panel` | Floating surfaces: pickers, menus, popups; the status bar | `#2f343e` | `#eceef1f8` |
| `panel_border` | The borders of those surfaces | `#464b57` | `#00000026` |
| `good` | Success, and what was added | `#a1c181` | `#2a9d4a` |
| `warn` | Warnings | `#dec184` | `#b7791f` |
| `bad` | Errors, and what was removed | `#d07277` | `#d03a3a` |
| `selection` | Selected text, and the selected row of a list | `#74ade83d` | `#3b82f640` |
| `cursor` | The text cursor | `#74ade8` | `#1d6fe0` |
| `line_highlight` | The band behind the cursor's line, and rows under the pointer | `#2f343ebf` | `#0000000a` |
| `find_match` | Matches of a search | `#74ade866` | `#f5c84266` |
| `find_current` | The current match of a search | `#e8af7466` | `#f59e0bb3` |
| `bracket` | The bracket that matches the one at the cursor; light boxes in the interface | `#555a6366` | `#00000024` |
| `inlay` | Inlay hints, and labels such as the shortcuts in menus | `#788ca6` | `#8a929b` |
| `sidebar` | The background of the side panels | `#2f343e` | `#f0f1f3` |
| `tab_active` | The active tab | `#282c33` | `#fafafa` |
| `tab_inactive` | The other tabs | `#2f343e` | `#e6e8eb` |
| `accent` | Highlights of the interface: what is under the pointer, what is on | `#74ade8` | `#1d6fe0` |
| `remote0` | Cursors and selections of collaborators: the first person | `#be5046` | `#d6336c` |
| `remote1` | The second person | `#a1c181` | `#2f9e44` |
| `remote2` | The third person | `#bf956a` | `#e67700` |
| `remote3` | The fourth person | `#b477cf` | `#7048e8` |
| `remote4` | The fifth person | `#6eb4bf` | `#1098ad` |
| `remote5` | The sixth person (then the colors repeat) | `#dec184` | `#937a00` |
| `prediction_added` | Behind text an edit prediction would add | `#a1c18140` | `#2a9d4a38` |
| `prediction_removed` | Over text an edit prediction would remove | `#d0727740` | `#d03a3a38` |
| `diff_word_added` | Words changed inside an added line of a diff | `#2ea04859` | `#2a9d4a4d` |
| `diff_word_removed` | Words changed inside a removed line of a diff | `#78081bcc` | `#d03a3a4d` |
| `syn_keyword` | Keywords: `if`, `return`, `struct` | `#b477cf` | `#a626a4` |
| `syn_string` | Strings and characters | `#a1c181` | `#50a14f` |
| `syn_comment` | Comments | `#5d636f` | `#9ca0a8` |
| `syn_number` | Numbers | `#bf956a` | `#986801` |
| `syn_function` | Function and method names | `#73ade9` | `#4078f2` |
| `syn_type` | Type names | `#6eb4bf` | `#c18401` |
| `syn_constant` | Constants, `true`, `false`, `null` | `#dfc184` | `#986801` |
| `syn_property` | Fields and properties | `#d07277` | `#e45649` |
| `syn_operator` | Operators | `#6eb4bf` | `#0184bc` |
| `syn_punctuation` | Brackets, commas, semicolons | `#acb2be` | `#50545c` |
| `syn_escape` | Escape sequences inside strings | `#878e98` | `#0184bc` |
| `syn_label` | Labels | `#74ade8` | `#e45649` |
| `syn_tag` | Tags of HTML, XML and the like | `#74ade8` | `#e45649` |
| `syn_attribute` | Attributes and annotations | `#74ade8` | `#986801` |
| `syn_title` | Headings of Markdown and other markup (bold by default) | `#d07277` | `#4078f2` |
| `syn_emphasis` | Emphasised text of markup (italic by default) | `#74ade8` | `#a626a4` |
| `syn_strong` | Strong text of markup (bold by default) | `#bf956a` | `#c18401` |
| `syn_link` | Links and URLs of markup | `#73ade9` | `#0184bc` |
| `syn_literal` | Literal and code text of markup | `#a1c181` | `#50a14f` |
| `graph_background` | The canvas of the Containers tab | `#1e2127` | `#f3f4f6` |
| `graph_dot` | Its grid of dots | `#ffffff17` | `#0000001f` |
| `graph_box0` | Tints of Compose projects in the Containers tab, chosen by the project's name (0 to 5) | `#e06c75` | `#d03a3a` |
| `graph_box1` | Another project tint | `#98c379` | `#2a9d4a` |
| `graph_box2` | Another project tint | `#61afef` | `#1d6fe0` |
| `graph_box3` | Another project tint | `#c678dd` | `#7048e8` |
| `graph_box4` | Another project tint | `#e5c07b` | `#b7791f` |
| `graph_box5` | Another project tint | `#56b6c2` | `#1098ad` |
| `link_database` | Links to a database, and its icon | `#61afef` | `#1d6fe0` |
| `link_cache` | Links to a cache | `#f0a35e` | `#e67700` |
| `link_broker` | Links to a message broker | `#c678dd` | `#7048e8` |
| `link_proxy` | Links to a proxy | `#98c379` | `#2f9e44` |
| `link_other` | Links to anything else | `#878a98` | `#8a929b` |
| `container_running` | A running container's border and dot | `#98c379` | `#2a9d4a` |
| `container_restarting` | A restarting (or unhealthy) container | `#e5c07b` | `#b7791f` |
| `container_stopped` | A stopped, exited or dead container | `#e06c75` | `#d03a3a` |
| `meter_cpu` | The CPU bar and chart of a container | `#e5c07b` | `#b7791f` |
| `meter_memory` | The memory bar and chart of a container | `#c678dd` | `#7048e8` |

### Derived colors

The colors below give one part of the interface a color of its own. A
theme does not have to name them: each one not named takes the value of the color it follows,
so a theme written before they existed looks the same as before. Name one in a theme file or
in `theme_overrides` and it stops following. When a color they follow changes, those that
follow it change too: a theme that sets `panel_border` also changes `pane_divider`,
`sidebar_border` and `popup_border`, unless it names them. A theme file starts from `wye-dark`,
but its derived colors follow its own: one that sets `text` gets it as `ui_text` too, not
`wye-dark`'s `#dce0e5`.

| Name | Meaning | Follows |
| --- | --- | --- |
| `ui_text` | The text of the interface: the names in the file tree, and the title of the active tab through `tab_active_text`. `wye-dark` names it `#dce0e5`, brighter than its code | `text` |
| `tab_bar` | The tab bar behind the tabs | `tab_inactive` |
| `tab_active_text` | The title of the active tab | `ui_text` |
| `tab_inactive_text` | The titles of the other tabs, and the cross that closes a tab | `dim` |
| `tab_border` | The lines between tabs and under the tab bar | `gutter_line` |
| `tab_indicator` | The line on the active tab of the focused pane | `accent` |
| `pane_divider` | The line between split panes, and between the editors and the terminals | `panel_border` |
| `pane_focused_border` | The line around the focused pane (`active_pane_modifiers.border_size`) | `accent` |
| `sidebar_border` | The edge of the side docks, where they meet the editors | `panel_border` |
| `tree_indent_guide` | The indent guides of the file tree | `panel_border` |
| `tree_selection` | The selected row of the file tree | `selection` |
| `tree_open_file` | The row of the file open in the active tab | `line_highlight` |
| `status_bar` | The status bar | `panel` |
| `status_bar_border` | The line above the status bar | `gutter_line` |
| `status_bar_text` | Icons and labels of the status bar | `inlay` |
| `popup` | Menus, the picker, the find bar, completions, hovers and tooltips | `panel` |
| `popup_border` | Their borders | `panel_border` |
| `gutter_background` | The gutter, behind the line numbers | `background` |
| `line_number` | Line numbers | `dim` |
| `line_number_active` | The number of the cursor's line (`current_line_highlight`) | `text` |
| `whitespace` | Marks of blank characters (`show_whitespace`) | `dim` at 75% opacity |
| `wrap_guide` | The lines of `wrap_guides` | `gutter_line` |
| `git_added` | Added lines in the gutter and in diff and patch files; added and untracked files in the tree, the git panel and the tabs | `good` |
| `git_modified` | Changed lines and modified files | `warn` |
| `git_deleted` | Removed lines, also in diff and patch files, and deleted files | `bad` |
| `blame_day` | The bar of the blame column beside a line written less than a day ago, or not committed yet ([Git](git.md#who-wrote-this-line)) | `accent` |
| `blame_week` | A line of the last 7 days | `accent` at 70% opacity |
| `blame_month` | A line of the last 30 days | `accent` at 45% opacity |
| `blame_year` | A line of the last 365 days | `accent` at 25% opacity |
| `blame_older` | An older line | `accent` at 10% opacity |
| `coverage_covered` | The gutter mark of a line the tests ran ([Code coverage](coverage.md)) | `good` |
| `coverage_uncovered` | The mark of a line that did not run, its tint and its mark on the scroll bar | `bad` |
| `coverage_partial` | The mark and tint of a line that ran with branches not taken | `warn` |
| `conflict_ours` | Our side of a merge conflict, behind its lines; its marker line twice as strong | `good` at 16% opacity |
| `conflict_theirs` | Their side, the separator and the last marker | `accent` at 16% opacity |
| `conflict_base` | The common ancestor's side (diff3 conflicts), a grey that is neither side | `dim` at 22% opacity |
| `diagnostic_error` | Errors: the line under the text, the line number, the status bar's count | `bad` |
| `diagnostic_warning` | Warnings, in the same places | `warn` |
| `diagnostic_info` | The line under text with an information | `dim` |
| `diagnostic_hint` | The line under text with a hint | `dim` |
| `terminal_background` | Behind terminals | `background` |
| `terminal_foreground` | Terminal text without a color of its own | `text` |
| `terminal_ansi_black` | ANSI color 0 | `tab_inactive` |
| `terminal_ansi_red` | ANSI color 1 | `bad` |
| `terminal_ansi_green` | ANSI color 2 | `good` |
| `terminal_ansi_yellow` | ANSI color 3 | `warn` |
| `terminal_ansi_blue` | ANSI color 4 | `accent` |
| `terminal_ansi_magenta` | ANSI color 5 | `syn_keyword` |
| `terminal_ansi_cyan` | ANSI color 6 | `syn_operator` |
| `terminal_ansi_white` | ANSI color 7 | `text` |
| `terminal_ansi_bright_black` | ANSI color 8, and bold text in color 0 | `dim` |
| `terminal_ansi_bright_red` | ANSI color 9 | `terminal_ansi_red` |
| `terminal_ansi_bright_green` | ANSI color 10 | `terminal_ansi_green` |
| `terminal_ansi_bright_yellow` | ANSI color 11 | `terminal_ansi_yellow` |
| `terminal_ansi_bright_blue` | ANSI color 12 | `terminal_ansi_blue` |
| `terminal_ansi_bright_magenta` | ANSI color 13 | `terminal_ansi_magenta` |
| `terminal_ansi_bright_cyan` | ANSI color 14 | `terminal_ansi_cyan` |
| `terminal_ansi_bright_white` | ANSI color 15 | `terminal_ansi_white` |

Some places still use the general colors: `panel` and `panel_border` for the performance panel
and the cards of a review, `selection` for the selected rows of other lists, `bad` for
conflicts.

### `styles`

`styles` makes the text of a syntax color bold or italic. Keys are the `syn_` color names; the
values are `"normal"`, `"bold"`, `"italic"` or `"bold italic"`. A style given here replaces
the built-in one: `syn_title` and `syn_strong` are bold and `syn_emphasis` is italic unless a
theme says otherwise, and every other color is normal. Styles given to colors that are not
`syn_` colors have no effect. Any other value makes the whole file fail.

### `icons`

`icons` colors the file icons of the file tree, the file finder and the tabs. A key is either
the name of a folder (`"src"`, `"tests"`), which applies to folders of that name, or a kind of
icon, with `"folder"` for every folder. A folder's own name wins over its kind. The values are
colors as above. At most 64 entries count.

The kinds are those of [Icon themes](icon-themes.md#wyes-kinds) (archive, audio, build, code,
database, file, folder, font, image, lean, lock, settings, table, terminal, text, video, and the
glyphs of languages and tools: astro, bun, c, clojure, cmake, coffeescript, cplusplus, css,
dart, deno, docker, dotnet, elixir, elm, erlang, eslint, fsharp, git, gleam, go, gradle,
graphql, haskell, html5, javascript, json, julia, jupyter, kotlin, latex, lua, markdown, nim,
nixos, npm, ocaml, openjdk, perl, php, prettier, python, r, racket, react, ruby, rust, sass, scala,
svelte, swift, terraform, toml, typescript, vite, vuedotjs, webassembly, yaml, zig), and any
kind an icon theme adds.

Icon colors apply only while `file_icon_colors` is `true` (the default). Rows shown as dimmed,
such as ignored files, dim their icon too, and warnings keep the warning color.

## Settings

`theme_overrides` in `settings.json` changes colors, styles and icons on top of the chosen
theme, built-in, file or extension. It has two kinds of parts, which can be mixed:

- `colors`, `styles` and `icons`, as in a theme file. They apply to every theme.
- An object named after a theme. It applies only while that theme is chosen. Inside
  it, colors are written directly by name, with no `colors` around them, and `styles` and
  `icons` can be added. The name is the one written in `"theme"`.

The parts for every theme are applied first, then the part of the chosen theme, so the
chosen theme's part wins. Color names can also be written directly at the top of
`theme_overrides`, and then apply to every theme.

```jsonc
"theme": "wye-dark",
"theme_overrides": {
    "wye-dark": {                  // only while "theme" is "wye-dark"
        "text": "#dcdcdc",
        "dim": "#808080",
        "styles": { "syn_comment": "italic" },
    },
    "wye-light": {                 // only while "theme" is "wye-light"
        "selection": "#3b82f633",
    },
},
```

The parts of other themes are checked as well. A value that is not valid, in any part, makes
all of `theme_overrides` be ignored, and the status bar says `theme_overrides: ...`, with the
theme's name when the mistake is in its part. The keys are Wye's color names (the
table above).

Below, every color with its `wye-dark` value. Write only the ones you want to change: a derived
color written here, even with the value it already had, no longer follows its color.

```jsonc
{
    // "wye-dark", "wye-light", another built-in theme ("catppuccin-mocha", "nord-dark"...,
    // see "Built-in themes"), a file themes/NAME.json, or an extension's theme;
    // default: "wye-dark"
    "theme": "wye-dark",
    "theme_overrides": {           // default: none
        "colors": {                // "#rgb", "#rrggbb" or "#rrggbbaa"; default: the theme's
        "background": "#282c33",
        "text": "#acb2be",
        "dim": "#878a98",
        "gutter_line": "#363c46",
        "scrollbar": "#c8ccd44c",
        "panel": "#2f343e",
        "panel_border": "#464b57",
        "good": "#a1c181",
        "warn": "#dec184",
        "bad": "#d07277",
        "selection": "#74ade83d",
        "cursor": "#74ade8",
        "line_highlight": "#2f343ebf",
        "find_match": "#74ade866",
        "find_current": "#e8af7466",
        "bracket": "#555a6366",
        "inlay": "#788ca6",
        "sidebar": "#2f343e",
        "tab_active": "#282c33",
        "tab_inactive": "#2f343e",
        "accent": "#74ade8",
        "remote0": "#be5046",
        "remote1": "#a1c181",
        "remote2": "#bf956a",
        "remote3": "#b477cf",
        "remote4": "#6eb4bf",
        "remote5": "#dec184",
        "prediction_added": "#a1c18140",
        "prediction_removed": "#d0727740",
        "diff_word_added": "#2ea04859",
        "diff_word_removed": "#78081bcc",
        "syn_keyword": "#b477cf",
        "syn_string": "#a1c181",
        "syn_comment": "#5d636f",
        "syn_number": "#bf956a",
        "syn_function": "#73ade9",
        "syn_type": "#6eb4bf",
        "syn_constant": "#dfc184",
        "syn_property": "#d07277",
        "syn_operator": "#6eb4bf",
        "syn_punctuation": "#acb2be",
        "syn_escape": "#878e98",
        "syn_label": "#74ade8",
        "syn_tag": "#74ade8",
        "syn_attribute": "#74ade8",
        "syn_title": "#d07277",
        "syn_emphasis": "#74ade8",
        "syn_strong": "#bf956a",
        "syn_link": "#73ade9",
        "syn_literal": "#a1c181",
        "graph_background": "#1e2127",
        "graph_dot": "#ffffff17",
        "graph_box0": "#e06c75",
        "graph_box1": "#98c379",
        "graph_box2": "#61afef",
        "graph_box3": "#c678dd",
        "graph_box4": "#e5c07b",
        "graph_box5": "#56b6c2",
        "link_database": "#61afef",
        "link_cache": "#f0a35e",
        "link_broker": "#c678dd",
        "link_proxy": "#98c379",
        "link_other": "#878a98",
        "container_running": "#98c379",
        "container_restarting": "#e5c07b",
        "container_stopped": "#e06c75",
        "meter_cpu": "#e5c07b",
        "meter_memory": "#c678dd",
        // Derived colors: absent, each follows its color (the values it gets in wye-dark)
        "ui_text": "#dce0e5",
        "tab_bar": "#2f343e",
        "tab_active_text": "#dce0e5",
        "tab_inactive_text": "#878a98",
        "tab_border": "#363c46",
        "tab_indicator": "#74ade8",
        "pane_divider": "#464b57",
        "pane_focused_border": "#74ade8",
        "sidebar_border": "#464b57",
        "tree_indent_guide": "#464b57",
        "tree_selection": "#74ade83d",
        "tree_open_file": "#2f343ebf",
        "status_bar": "#2f343e",
        "status_bar_border": "#363c46",
        "status_bar_text": "#788ca6",
        "popup": "#2f343e",
        "popup_border": "#464b57",
        "gutter_background": "#282c33",
        "line_number": "#878a98",
        "line_number_active": "#acb2be",
        "whitespace": "#878a98bf",
        "wrap_guide": "#363c46",
        "git_added": "#a1c181",
        "git_modified": "#dec184",
        "git_deleted": "#d07277",
        "blame_day": "#74ade8",
        "blame_week": "#74ade8b2",
        "blame_month": "#74ade872",
        "blame_year": "#74ade83f",
        "blame_older": "#74ade819",
        "coverage_covered": "#a1c181",
        "coverage_uncovered": "#d07277",
        "coverage_partial": "#dec184",
        "conflict_ours": "#a1c18128",
        "conflict_theirs": "#74ade828",
        "conflict_base": "#878a9838",
        "diagnostic_error": "#d07277",
        "diagnostic_warning": "#dec184",
        "diagnostic_info": "#878a98",
        "diagnostic_hint": "#878a98",
        "terminal_background": "#282c33",
        "terminal_foreground": "#acb2be",
        "terminal_ansi_black": "#2f343e",
        "terminal_ansi_red": "#d07277",
        "terminal_ansi_green": "#a1c181",
        "terminal_ansi_yellow": "#dec184",
        "terminal_ansi_blue": "#74ade8",
        "terminal_ansi_magenta": "#b477cf",
        "terminal_ansi_cyan": "#6eb4bf",
        "terminal_ansi_white": "#acb2be",
        "terminal_ansi_bright_black": "#878a98",
        "terminal_ansi_bright_red": "#d07277",
        "terminal_ansi_bright_green": "#a1c181",
        "terminal_ansi_bright_yellow": "#dec184",
        "terminal_ansi_bright_blue": "#74ade8",
        "terminal_ansi_bright_magenta": "#b477cf",
        "terminal_ansi_bright_cyan": "#6eb4bf",
        "terminal_ansi_bright_white": "#acb2be",
        },
        // "normal", "bold", "italic" or "bold italic"; default: the theme's
        "styles": {
            "syn_keyword": "normal",
            "syn_comment": "italic",
            "syn_title": "bold",
            "syn_emphasis": "italic",
            "syn_strong": "bold",
        },
        "icons": {                 // a kind or a folder name -> a color; default: built-in colors
            "folder": "#8a9cc6",
            "src": "#82aaff",
            "rust": "#dea584",
        },
        // A theme's name -> colors by name, "styles" and "icons" for that theme only;
        // applied after the parts above. Default: none
        "wye-dark": {
            "dim": "#808080",
        },
    },
}
```

## Limits

- The list of themes shows a theme by drawing the window with it; there are no samples of
  the themes side by side. The pointer resting on a row selects nothing: the preview follows
  the keys, the wheel and what is typed.
- `dark` and `light` in the list are told from the background's brightness, not said by the
  theme; a theme with a background of middle brightness may be called either.
- The colors are one set for the whole process, so a preview shows in every window. If
  another project's window loads its theme meanwhile (the system's appearance changes, its
  settings are read again), every window shows the theme of the settings until the selection
  moves.
- With a light and a dark theme, the list changes the one in use; the other is changed in the
  Settings tab or in `settings.json`.
- A name of more than 34 bytes does not fit `choose-theme:NAME` in the keymap (see
  [Keymap](keymap.md)), and a theme file whose name is 64 bytes or more is not listed:
  `theme` cannot hold it.
- Choosing a theme writes `settings.json`: when the file does not parse nothing is written,
  and when it is open with unsaved changes Wye asks first, as the Settings tab does.
- The list and its preview are covered by application tests (`tests/app/themes/`) through the
  name and the colors of the theme in use; how a window looks with each theme is not checked
  by a machine. The preview is application code that no headless test reaches, so it has no
  property test and no mutation run; the list itself (`theme_choices_*`, `theme_is_dark` in
  `src/workspace/config.c`) has unit tests, property tests and a mutation run.
- The built-in themes cannot be replaced by a file or an extension's theme of the same name.
- The themes modelled on tuicr's take their syntax colors from the palette, not from the
  syntax themes tuicr uses, and do not carry tuicr's own diff backgrounds: Wye's diff colors
  come from the palette's green and red.
- A theme cannot change fonts, sizes or spacing; those are settings (see [Settings](settings.md)),
  including the fonts of tabs, the file tree, the status bar and terminals.
- A derived color follows one color only; a color computed from two (a mix) is not possible.
- A theme file always starts from `wye-dark`, also for a light theme.
- `theme_overrides` uses Wye's color names; other names, such as `text.muted`, are ignored.
- Themes of extensions are not reloaded when their file changes.
