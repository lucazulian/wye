# Settings editor

The Settings tab shows every key of `settings.json` with a control, so a setting can be found
and changed without knowing its name. What you change is written into `settings.json`, with
every other byte of the file kept: your comments, the order of the keys, the indentation and
trailing commas stay as you wrote them. The file stays the reference; the tab is another way
to write it.

![The Settings tab, on the Editing group, with three keys set in settings.json](screenshots/settings-editor.png)

## Opening it

| Command | Action | Key |
| --- | --- | --- |
| Wye > Settings > Settings Editor… | `open-settings-editor` | |
| The command palette | `open-settings-editor` | |

Cmd+, still opens `settings.json` itself (`open-settings`). Bind `open-settings-editor` to it in
`keymap.json` if you prefer the tab:

```jsonc
[{ "bindings": { "cmd-,": "open-settings-editor" } }]
```

One Settings tab is open at a time in a project; opening it again shows it.

## What it shows

At the top, a search field, the language whose settings are shown (All languages, or one) and
Open settings.json. Below, the groups on the left, in the order of
[Settings](settings.md) and then the features (Theme, Git, Terminal, AI agent, Data sources and
so on). On the right, each setting of the group chosen: its title, its key, a `modified` mark
when `settings.json` sets it, a line that says what it does, and its control.

| The setting is | Its control |
| --- | --- |
| On or off | A checkbox |
| One of a few values | A button that opens a menu of them |
| A number | A field, with the range it takes beside it |
| Text: a path, a name, a URL | A field |
| A color | A field with a square of the color |
| A font | A field (a family name or a path), and Choose, a list of the installed fonts |
| A theme or an icon theme | A button that opens the list of the installed ones |
| A list | One field per item, with Up, Down and Remove, and Add |
| An object (`lsp`, `languages`, `mcp_servers`, `data_sources`...) | Edit in settings.json, which opens the file at that key |

The value shown is the one in force: a number out of its range shows as the value Wye uses.
A setting that does not apply as things are is not shown: `theme.mode`, `theme.light` and
`theme.dark` appear only when `theme` is written as an object, and the delay of `autosave`
only when it is `after_delay`. A key set by a shorthand (`"cursor": "block"`) marks the keys
it sets as modified.

## Changing a setting

- A checkbox, a menu or a list changes the file at once.
- A field is changed by clicking it: Enter or Tab writes what you typed, Escape leaves it as it
  was, and a click elsewhere writes it too.
- A number out of its range is written as the nearest value the setting takes, and the status
  bar says so ("font_size: brought to 72"). Text that is not a value of the setting is refused,
  with the reason in the status bar. The few numbers that are not used at all when out of
  range (`ai.max_tokens`, `collab.listen_port`...) are refused instead.
- The list of themes or icon themes is the one of View > Theme… and View > Icon Theme… (see
  [Themes](themes.md#choosing-a-theme)): while it is open the one selected is shown, and
  leaving it without choosing goes back to the one in force. Here a name typed that is in
  the list of no theme is taken as it is, for a theme not yet installed.
- Reset, at the right of a modified setting, removes the key from `settings.json`, so the
  default is in force again. Every copy of a key written twice goes.
- A change applies at once, as saving `settings.json` by hand does.

When `settings.json` is open in a tab, the change is made in that document and saved, so Cmd+Z
there takes it back. When that document has unsaved changes, the tab asks first: "Save
settings.json with this change" saves your changes and this one, Cancel writes nothing.
Otherwise the file is replaced in one step (written beside it, then renamed), so a reader never
sees half of it.

A key the change goes under that holds something else than an object, such as `"cursor":
"block"`, is first written out as the object it stands for, then changed.

## Search

Typing in the search field shows the settings of every group that match, best first: the
words are matched against the key and the title as the file finder matches names, in any
order and with a typing mistake forgiven (see
[How names are matched](projects-and-files.md#how-names-are-matched)), and against the
description, without mistakes, when neither matches and it matches well there. `@modified` shows only the settings `settings.json` sets, and can be
followed by words to search among them (`@modified font`). Escape empties the search.

## Settings of one language

Choose a language with the button at the top (or `settings-choose-language`) to see the
settings a language can have of its own: `tab_width`, `indent_width`, `use_tabs` and
`format_on_save`. A value changed there is written to `languages.NAME.KEY`, and the general
value is shown dim under each. Reset removes the language's own value, so the general one
applies again.

## When the file does not parse

A `settings.json` that does not parse is said at the top of the tab, with the parser's message,
and Open at the Error opens the file with the cursor where it stopped. Nothing is written into
the file until it parses again.

## Following the file

The tab reads `settings.json` again whenever it changes on disk, by hand, from another program
or from another window, and shows what is in force.

## Keys and actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `open-settings-editor` | | Wye > Settings > Settings Editor… | Opens the Settings tab |
| `settings-focus-search` | `cmd-f` in the tab | context menu: Search Settings | Gives the search the keys |
| `settings-reset-key` | | context menu: Reset to Default | The setting being edited, or under the pointer, back to its default |
| `settings-edit-in-json` | | context menu: Edit in settings.json | Opens `settings.json` at that setting's key |
| `settings-choose-language` | | context menu: Settings of a Language… | Chooses the language whose settings are shown |
| `settings-apply` | `enter`, `tab` in a field | | Writes what the field holds |
| `settings-escape` | `escape` | | Leaves the field, else empties the search |
| `settings-scroll-up`, `settings-scroll-down` | `up`, `down` | | Scrolls the settings |
| `settings-page-up`, `settings-page-down` | `pageup`, `pagedown` | | Scrolls a page |

The keymap contexts are `settings` (the tab, while no value is edited) and `settings-field`
(while one is).

## Settings

The tab has no settings of its own.

## Limits

- Objects (`lsp`, `languages` beyond the four keys above, `theme_overrides`, `mcp_servers`,
  `agents`, `data_sources`, `ai.profiles`, the custom model of edit predictions and the models
  and commands of voice input) are edited in `settings.json`, not with forms.
- The keymap is not edited in a tab; `keymap.json` stays a file.
- Settings apply to every project: there are no project settings, and nothing is synchronised
  between machines.
- The list of fonts is made from the names of the font files of the system's font folders
  (`JetBrainsMono` for `JetBrainsMono-Bold.ttf`), not from the family names inside them; a
  family name typed in the field works too.
- A key written as an alias (`line_numbers`, `show_tab_bar`...) is not marked on the setting it
  stands for.
- The descriptions are one line each; the full meaning of a setting is on the page of its
  feature. The documentation is not generated from them.
- The drawing is checked by application tests and a screenshot on macOS with Metal; the tab was
  not run under the OpenGL renderer or on Linux.
