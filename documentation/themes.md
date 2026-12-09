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
| `"wye-dark"` | The built-in dark theme (the default), with the colors of Zed's One Dark |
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

`theme_overrides` in `settings.json` changes colors, styles and icons on top of the chosen
theme, built-in, file or extension. It has two kinds of parts, which can be mixed:

- `colors`, `styles` and `icons`, as in a theme file. They apply to every theme.
- An object named after a theme, as in Zed. It applies only while that theme is chosen. Inside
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
theme's name when the mistake is in its part. Unlike Zed, the keys are Wye's color names (the
table above), not Zed's.

Below, every color with its `wye-dark` value. Write only the ones you want to change.

```jsonc
{
    // "wye-dark", "wye-light", a file themes/NAME.json, or an extension's theme;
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

- There is no command to choose a theme, and no preview; the theme is set in `settings.json`.
- A theme cannot change fonts, sizes or spacing; those are settings (see [Settings](settings.md)).
- A theme file always starts from `wye-dark`, also for a light theme.
- `theme_overrides` uses Wye's color names; Zed's names, such as `text.muted`, are ignored.
- Themes of extensions are not reloaded when their file changes.
