# Themes

A theme gives Wye its colors: the interface, the text, and syntax highlighting. Wye has two
built-in themes. You can write your own as a JSON file, take one from an extension, or change
a few colors of any theme from `settings.json`.

## Choosing a theme

Set `theme` in `settings.json` (see [Settings](settings.md)):

```jsonc
"theme": "wye-light"
```

| Value | Theme |
| --- | --- |
| `"wye-dark"` | The built-in dark theme (the default) |
| `"wye-light"` | The built-in light theme |
| Any other name | The file `themes/NAME.json` in the configuration folder; if there is no such file, a theme of that name from an installed extension (see [Extensions](extensions.md)) |

There is no theme picker: the theme changes when the settings are saved. A name that is found
nowhere leaves the colors of `wye-dark`, and the status bar says `theme "NAME" not found`.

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
`wye-dark`. Write a light theme in full, or most of it will stay dark.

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
| `background` | The editor and the window behind everything | `#1e2127` | `#fafafa` |
| `text` | Ordinary text | `#d7dae0` | `#24292e` |
| `dim` | Secondary text: hints, quieter labels, disabled menu items | `#5c6370` | `#8a929b` |
| `gutter_line` | Thin separating lines between bars and panels | `#ffffff0f` | `#00000014` |
| `scrollbar` | Scroll bars | `#ffffff38` | `#00000038` |
| `panel` | Floating surfaces: pickers, menus, popups; the status bar | `#14171cf5` | `#eceef1f8` |
| `panel_border` | The borders of those surfaces | `#ffffff24` | `#00000026` |
| `good` | Success, and what was added | `#66cc78` | `#2a9d4a` |
| `warn` | Warnings | `#e6bf59` | `#b7791f` |
| `bad` | Errors, and what was removed | `#eb6161` | `#d03a3a` |
| `selection` | Selected text, and the selected row of a list | `#436bb38c` | `#3b82f640` |
| `cursor` | The text cursor | `#549eff` | `#1d6fe0` |
| `line_highlight` | The band behind the cursor's line, and rows under the pointer | `#ffffff09` | `#0000000a` |
| `find_match` | Matches of a search | `#e6bf5947` | `#f5c84266` |
| `find_current` | The current match of a search | `#f29933a6` | `#f59e0bb3` |
| `bracket` | The bracket that matches the one at the cursor; light boxes in the interface | `#ffffff29` | `#00000024` |
| `inlay` | Inlay hints, and labels such as the shortcuts in menus | `#738094` | `#8a929b` |
| `sidebar` | The background of the side panels | `#191c21` | `#f0f1f3` |
| `tab_active` | The active tab | `#1e2127` | `#fafafa` |
| `tab_inactive` | The other tabs | `#15181d` | `#e6e8eb` |
| `accent` | Highlights of the interface: what is under the pointer, what is on | `#549eff` | `#1d6fe0` |
| `remote0` | Cursors and selections of collaborators: the first person | `#ed7399` | `#d6336c` |
| `remote1` | The second person | `#73d199` | `#2f9e44` |
| `remote2` | The third person | `#f2b859` | `#e67700` |
| `remote3` | The fourth person | `#b38cf2` | `#7048e8` |
| `remote4` | The fifth person | `#66ccd9` | `#1098ad` |
| `remote5` | The sixth person (then the colors repeat) | `#e6e673` | `#937a00` |
| `prediction_added` | Behind text an edit prediction would add | `#66cc7840` | `#2a9d4a38` |
| `prediction_removed` | Over text an edit prediction would remove | `#eb616140` | `#d03a3a38` |
| `diff_word_added` | Words changed inside an added line of a diff | `#66cc7859` | `#2a9d4a4d` |
| `diff_word_removed` | Words changed inside a removed line of a diff | `#eb616159` | `#d03a3a4d` |
| `syn_keyword` | Keywords: `if`, `return`, `struct` | `#c678dd` | `#a626a4` |
| `syn_string` | Strings and characters | `#98c379` | `#50a14f` |
| `syn_comment` | Comments | `#6b7280` | `#9ca0a8` |
| `syn_number` | Numbers | `#d19a66` | `#986801` |
| `syn_function` | Function and method names | `#61afef` | `#4078f2` |
| `syn_type` | Type names | `#e5c07b` | `#c18401` |
| `syn_constant` | Constants, `true`, `false`, `null` | `#d19a66` | `#986801` |
| `syn_property` | Fields and properties | `#e06c75` | `#e45649` |
| `syn_operator` | Operators | `#56b6c2` | `#0184bc` |
| `syn_punctuation` | Brackets, commas, semicolons | `#abb2bf` | `#50545c` |
| `syn_escape` | Escape sequences inside strings | `#56b6c2` | `#0184bc` |
| `syn_label` | Labels | `#e06c75` | `#e45649` |
| `syn_tag` | Tags of HTML, XML and the like | `#e06c75` | `#e45649` |
| `syn_attribute` | Attributes and annotations | `#d19a66` | `#986801` |
| `syn_title` | Headings of Markdown and other markup (bold by default) | `#61afef` | `#4078f2` |
| `syn_emphasis` | Emphasised text of markup (italic by default) | `#c678dd` | `#a626a4` |
| `syn_strong` | Strong text of markup (bold by default) | `#e5c07b` | `#c18401` |
| `syn_link` | Links and URLs of markup | `#56b6c2` | `#0184bc` |
| `syn_literal` | Literal and code text of markup | `#98c379` | `#50a14f` |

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

The kinds are Wye's own icons (archive, audio, build, code, database, file, folder, font, image,
lean, lock, settings, table, terminal, text, video) and the logos of languages and tools (astro,
bun, c, clojure, cmake, coffeescript, cplusplus, css, dart, deno, docker, dotnet, elixir, elm,
erlang, eslint, fsharp, git, gleam, go, gradle, graphql, haskell, html5, javascript, json, julia,
jupyter, kotlin, latex, lua, markdown, nim, nixos, npm, ocaml, openjdk, perl, php, prettier,
python, r, react, ruby, rust, sass, scala, svelte, swift, terraform, toml, typescript, vite,
vuedotjs, webassembly, yaml, zig).

Icon colors apply only while `file_icon_colors` is `true` (the default). Rows shown as dimmed,
such as ignored files, dim their icon too, and warnings keep the warning color.

## Settings

`theme_overrides` in `settings.json` has the same shape as a theme file and is applied on top
of whatever theme is chosen, built-in, file or extension. A value that is not valid makes all
of `theme_overrides` be ignored, and the status bar says `theme_overrides: ...`.

Below, every color with its `wye-dark` value. Write only the ones you want to change.

```jsonc
{
    // "wye-dark", "wye-light", a file themes/NAME.json, or an extension's theme;
    // default: "wye-dark"
    "theme": "wye-dark",
    "theme_overrides": {           // default: none
        "colors": {                // "#rgb", "#rrggbb" or "#rrggbbaa"; default: the theme's
        "background": "#1e2127",
        "text": "#d7dae0",
        "dim": "#5c6370",
        "gutter_line": "#ffffff0f",
        "scrollbar": "#ffffff38",
        "panel": "#14171cf5",
        "panel_border": "#ffffff24",
        "good": "#66cc78",
        "warn": "#e6bf59",
        "bad": "#eb6161",
        "selection": "#436bb38c",
        "cursor": "#549eff",
        "line_highlight": "#ffffff09",
        "find_match": "#e6bf5947",
        "find_current": "#f29933a6",
        "bracket": "#ffffff29",
        "inlay": "#738094",
        "sidebar": "#191c21",
        "tab_active": "#1e2127",
        "tab_inactive": "#15181d",
        "accent": "#549eff",
        "remote0": "#ed7399",
        "remote1": "#73d199",
        "remote2": "#f2b859",
        "remote3": "#b38cf2",
        "remote4": "#66ccd9",
        "remote5": "#e6e673",
        "prediction_added": "#66cc7840",
        "prediction_removed": "#eb616140",
        "diff_word_added": "#66cc7859",
        "diff_word_removed": "#eb616159",
        "syn_keyword": "#c678dd",
        "syn_string": "#98c379",
        "syn_comment": "#6b7280",
        "syn_number": "#d19a66",
        "syn_function": "#61afef",
        "syn_type": "#e5c07b",
        "syn_constant": "#d19a66",
        "syn_property": "#e06c75",
        "syn_operator": "#56b6c2",
        "syn_punctuation": "#abb2bf",
        "syn_escape": "#56b6c2",
        "syn_label": "#e06c75",
        "syn_tag": "#e06c75",
        "syn_attribute": "#d19a66",
        "syn_title": "#61afef",
        "syn_emphasis": "#c678dd",
        "syn_strong": "#e5c07b",
        "syn_link": "#56b6c2",
        "syn_literal": "#98c379",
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
    },
}
```

## Limits

- There is no command to choose a theme, and no preview; the theme is set in `settings.json`.
- A theme cannot change fonts, sizes or spacing; those are settings (see [Settings](settings.md)).
- A theme file always starts from `wye-dark`, also for a light theme.
- Themes of extensions are not reloaded when their file changes.
