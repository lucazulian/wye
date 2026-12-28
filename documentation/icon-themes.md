# Icon themes

Wye draws an icon beside each file and folder in the file tree, the file finder and, with
`tab_icons`, the tabs. The icons are Wye's own: one line drawing per kind of file, in one color,
in the style of the rest of the interface. Languages and tools have a glyph of their own (a
gear for Rust, `JS` and `TS`, braces for JSON, a whale for Docker), not their logos.

An icon theme changes the drawings and the rules that pick them. It is a JSON file and a folder
of SVG files. It adds to Wye's own theme: what it does not
name keeps Wye's rule and drawing, so a theme can be one line that changes one icon.

The colors are not the icon theme's: each kind keeps its color, and a color theme can change
it with `icons` (see [Themes](themes.md)). `"file_icon_colors": false` draws every icon in the
color of the text beside it.

## Choosing one

```jsonc
{
    "icon_theme": "wye",          // "wye" (built in) or the name of an icon theme; default: "wye"
    "file_icons": true,           // icons in the file tree and the file finder; default: true
    "file_icon_colors": true,     // each kind in its own color; false: like the text; default: true
    "tab_icons": false,           // icons in the tabs as well; default: false
}
```

View > Icon Theme… (also Wye > Settings > Icon Theme… on macOS, and the action
`choose-icon-theme`) opens the list of the icon themes there are: `wye`, the files of
`icon_themes/` in the configuration folder by name, and those of the extensions that are on,
each with where it comes from. It works as the list of [themes](themes.md#choosing-a-theme)
does: the icon theme selected is used at once in the windows of the project, Enter writes it
as `icon_theme` in `settings.json`, and Escape or anything else that closes the list goes
back. `choose-icon-theme:NAME` writes one by its name without the list.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `choose-icon-theme` | | View > Icon Theme…; Wye > Settings > Icon Theme… | Opens the list of icon themes |
| `choose-icon-theme:NAME` | | | Writes the icon theme `NAME` to `settings.json`, when there is one of that name |

The name is looked for, in order, as `<config>/icon_themes/<name>.json` and as an icon theme of
an installed extension. A name is made of letters, digits, spaces, `.`, `-` and `_`, at most 48
long; another value is ignored. A theme that is not found, or a file that is not an icon
theme, is reported in the status bar and Wye's icons stay. Saving the file applies it at once.

## Writing one

```jsonc
// <config>/icon_themes/mine.json
{
    // A whole file name, or what comes before its first "." or "-" -> a kind.
    "file_stems": { "Procfile": "process", "Makefile": "build" },
    // What follows a dot -> a kind. "d.ts" is tried before "ts".
    "file_suffixes": { "rs": "crab", "d.ts": "types" },
    // A kind -> its drawing. A kind of Wye's ("rust", "folder", "ui_search") or a new one.
    "file_icons": {
        "crab": { "path": "mine/crab.svg" },
        "process": { "path": "mine/process.svg" },
        "types": { "path": "mine/types.svg" },
    },
    // Every folder, closed and open. The same as "folder" and "folder_open" in file_icons.
    "directory_icons": { "collapsed": "mine/folder.svg", "expanded": "mine/folder-open.svg" },
    // Folders of one name, ignoring case.
    "named_directory_icons": {
        "src": { "collapsed": "mine/src.svg", "expanded": "mine/src-open.svg" },
    },
}
```

Every key is optional. Names and suffixes are compared without regard to case. A kind is a
short name (at most 64 characters, no `/`). Paths are relative to the folder of the JSON file
and cannot leave it: no `..`, no absolute path, no link that leads outside. A leading `./` is
allowed.

### How a file's icon is chosen

1. Its whole name, in `file_stems` and then in Wye's names (`Dockerfile`, `package.json`,
   `.gitignore`, `Cargo.lock`, `LICENSE`...).
2. What follows each of its dots, the longest first (`index.d.ts`: `d.ts`, then `ts`), in
   `file_suffixes` and then in Wye's extensions.
3. What comes before its first `.` or `-` (`README.it`, `LICENSE-MIT`, `Dockerfile.dev`), as
   in step 1.
4. A name starting with `.` is `settings`; anything else is `file`.

The kind found is drawn with the theme's `file_icons` entry, else Wye's drawing of that kind,
else Wye's `file` drawing. A kind the theme invents takes the color of `file` unless a color
theme names it in `icons`.

A folder is drawn with its entry in `named_directory_icons`, else `directory_icons`, else
Wye's. Its kind stays `folder` or `folder_open`, so folder colors work as before.

### Wye's kinds

Files: archive, astro, audio, build, bun, c, clojure, cmake, code, coffeescript, cplusplus, css,
dart, database, deno, docker, dotnet, elixir, elm, erlang, eslint, file, font, fsharp, git,
gleam, go, gradle, graphql, haskell, html5, image, javascript, json, julia, jupyter, kotlin,
latex, lean, lock, lua, markdown, nim, nixos, npm, ocaml, openjdk, perl, php, prettier, python,
r, racket, react, ruby, rust, sass, scala, settings, svelte, swift, table, terminal, terraform,
text, toml, typescript, video, vite, vuedotjs, webassembly, yaml, zig. Folders: folder,
folder_open.

The interface's own icons can be replaced the same way, through `file_icons`: ui_bolt,
ui_branch, ui_bug, ui_check, ui_database, ui_error, ui_people, ui_puzzle, ui_search,
ui_sidebar, ui_spark, ui_tree, ui_warning (status bar and panels); ui_pin (a pinned tab);
container, database, cache, broker, proxy, worker, key, server, lock, fit (the Containers tab);
eye and pencil (the Markdown preview's button).

## The drawings

Icons are drawn in one color, the color of their kind. An SVG file is accepted when Wye draws
it as written:

| Rule | Why |
| --- | --- |
| At most 32 KB | Every drawing of a theme together: at most 4 MB |
| An `<svg>` with a `viewBox`, or `width` and `height` | The drawing is scaled to the icon and centred; a square box fills it |
| Shapes only: `<path>`, `<rect>`, `<circle>`, `<ellipse>`, `<line>`, `<polyline>`, `<polygon>`, inside `<svg>` and `<g>` | There is no text, image or reuse to draw |
| No `<image>`, `<text>`, `<use>`, `<script>`, `<style>`, `<foreignObject>` | They would be left out without anything said |
| No `transform` | Coordinates are drawn as they are |
| Path data that reads to the end | A typing error would cut the drawing short |
| At most 8192 segments once curves are flattened | Very detailed drawings are slow to draw |
| Something is drawn | An empty file is a mistake |

What is read: `fill`, `stroke`, `stroke-width`, `fill-rule` (`nonzero` or `evenodd`),
`opacity`, `fill-opacity` and `stroke-opacity` of 0, `display="none"` and
`visibility="hidden"`, as attributes or in `style="..."`, inherited from the groups around.
A color only says whether something is drawn: `none` (or `transparent`) is not, any other
value is, `currentColor` included. Strokes have round ends and joins whatever
`stroke-linecap` and `stroke-linejoin` say. `<defs>`, `<clipPath>`, `<mask>`, `<title>`,
`<desc>` and other elements are skipped with what is inside them; `clip-path` and `filter` are
ignored. Comments, `<?xml ...?>` and a doctype are allowed.

A drawing that is refused is left out, and the status bar names the first one and the reason
(`mine/crab.svg uses <image>, which an icon cannot have`); the rest of the theme applies.

Icons look best drawn for 16 pixels: Wye's are on a 24-unit grid with strokes 1.8 wide, which
is 1.2 on a 16-unit grid. Icons drawn with strokes on a 16-unit grid are usually
accepted as they are.

## From an extension

An extension brings icon themes with `icon_themes` in its manifest; see
[Extensions](extensions.md):

```jsonc
"icon_themes": [ { "name": "crab-icons", "path": "icons/crab-icons.json" } ]
```

Paths inside the theme file are relative to the folder of that file and stay inside it.
Installing or loading the extension checks the file and every drawing, and refuses the
extension when one does not pass. A file of the same name in `<config>/icon_themes/` wins over
an extension's.

## Limits

- One color per icon. Multicolored icons are drawn in the
  kind's color.
- No transforms, gradients, masks or clip paths; text must be turned into paths.
- No `chevron_icons`: the arrows of the file tree are Wye's.
- An icon theme has one look for light and dark themes; the colors adapt, the drawings do not.
- A change to an SVG file is seen when the JSON file or the settings change, not on its own.
- The list of icon themes shows the one selected in the windows of the project it was opened
  in, not in the windows of other projects, which change once it is chosen. A file of
  `icon_themes/` that is not an icon theme is listed too; selecting it says so in the status
  bar and Wye's icons stay.
