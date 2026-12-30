# Keymap

Every key in Wye runs a named action (see [Commands and menus](commands-and-menus.md)). The
default keys are built in; your own go in `keymap.json` in the configuration folder (see
[Settings](settings.md) for where that is) and win over the defaults. This page describes the
list that changes a key without opening the file, the keys of other editors, the file, how
keys are written, which binding a key press finds, and lists every default key.

## Key Bindings

![The list of key bindings narrowed to the actions about lines](screenshots/key-bindings.png)

Wye > Settings > Key Bindings… (`edit-key-bindings`, Cmd+K Cmd+S) lists every binding in
force and, after them, every action that has no keys. Each row shows the action, its keys,
where they apply (`anywhere` or a context) and where the binding comes from: `yours`
(`keymap.json`), `base keymap`, `default` or `extension`. Type a part of an action's name or of
its keys (`cmd-b`) to find a row.

| To | Do |
| --- | --- |
| Give an action other keys | Enter on its row, press the keys (one, or a sequence of up to four), then Enter. Escape cancels |
| Take the keys away from an action | The cross at the right of the row, or `picker-remove-item` (Cmd+Shift+Backspace) |

While keys are recorded the status bar shows them, and no key runs anything. A sequence of
four keys is written as soon as its fourth is pressed. What is written is `keymap.json`, and
nothing else of the file changes: the new keys go in the group of the row's context, the keys
the row had are taken out of the file when they were yours, and unbound there with `null`
when they were a default's. When the new keys ran another action, the status bar says which.
Taking away keys of yours that hid a default brings the default back.

## The keys of another editor

`"base_keymap"` in `settings.json` puts the keys of another editor over Wye's defaults:

```jsonc
{
    // "wye" (Wye's keys alone), "vscode", "jetbrains" or "sublime"; default: "wye".
    "base_keymap": "wye"
}
```

| Value | The keys of |
| --- | --- |
| `vscode` | Visual Studio Code |
| `jetbrains` | IntelliJ IDEA, PyCharm and the other JetBrains editors (the macOS keymap on macOS, the default one elsewhere) |
| `sublime` | Sublime Text |

A base keymap is a table of that editor's own default keys for what Wye also does (Cmd+D
duplicates a line with `jetbrains` and selects the next occurrence with `vscode`). Its
bindings are looked up after those of your `keymap.json` and before Wye's defaults, so a key
it does not name keeps what Wye gives it. The Key Bindings list shows what is in force, with
`base keymap` on the rows that come from it.

## `keymap.json`

Wye > Settings > Open Keymap, or the action `open-keymap`, opens the file and creates it when
it does not exist. It is reloaded when it changes, like `settings.json`.

Wye > Settings > Open Default Keymap (`open-default-keymap`) shows the built-in bindings of the
system Wye runs on, in the form of `keymap.json`, in a read-only tab: one group for each run of
bindings with the same context, in the order they are tried, so the text read as a
`keymap.json` finds what the defaults find. Your own bindings and those of extensions are not
in it. Copy a binding from it into `keymap.json` to change it.

The file is a JSON array (comments and trailing commas allowed) of groups. Each group has an
optional `context` and an object of `bindings` from keys to action names:

```jsonc
// ~/.config/wye/keymap.json
[
    {
        // No context: the keys apply anywhere.
        "bindings": {
            "cmd-shift-r": "find-in-project",
            "cmd-k": null, // remove a default binding
        },
    },
    {
        "context": "editor",
        "bindings": {
            "cmd-d": "select-next-occurrence",
            "alt-shift-cmd-l": "sort-lines",
            "cmd-shift-1": "open-project:/Users/me/notes", // an action with an argument
        },
    },
]
```

- A key bound to `null` (or anything that is not a string) is unbound: in that context it does
  nothing. A `null` in a group without a context unbinds the key everywhere. The menus, the
  palette and the shortcut hints then show no key for the action it ran, unless another key is
  bound to it.
- Your bindings come before all the default ones, so they win.
- A group with no `bindings` object is skipped. A key that cannot be read is skipped, and the
  status bar says `keymap: cannot read "KEYS"`.
- A file that is not an array is reported in the status bar and ignored; the defaults stay.
- An action name that does not exist is accepted, and pressing the key says
  `unknown action "NAME"` in the status bar.

The menus and the command palette show the first key bound to each action, yours included.

## Writing keys

A key is any number of modifiers and then one key, joined by `-`: `cmd-shift-p`,
`alt-cmd-left`, `` ctrl-` ``, `cmd--` (Command and the minus key).

| Modifier | Meaning |
| --- | --- |
| `cmd` | Command on macOS, Control on Linux and other systems |
| `ctrl` | Control |
| `alt` | Option on macOS, Alt elsewhere |
| `shift` | Shift |

Modifiers are lowercase and may come in any order. Because `cmd` is Control outside macOS,
`ctrl-cmd-up` there is the same key as `ctrl-up`.

| Key names | |
| --- | --- |
| Arrows | `left`, `right`, `up`, `down` |
| Moving | `home`, `end`, `pageup`, `pagedown` |
| Editing | `enter`, `tab`, `backspace`, `delete`, `escape`, `space` |
| Function keys | `f1` to `f12` |
| Any other key | The single character it types without Shift, letters in lowercase: `a`, `/`, `[`, `=`, `` ` ``, `'`, `.`, `,`, `\` |

Write the key, not the character Shift makes of it: Cmd+Shift+= is `cmd-shift-=`, not `cmd-+`.
In JSON a backslash is written twice: `"cmd-\\"`.

On keyboards where a character needs Shift (`/` is Shift+7 on an Italian keyboard), a key
that is not bound itself is also looked up by the character it typed, without Shift. So
`cmd-/` works there as Cmd+Shift+7, unless `cmd-shift-7` is bound to something.

### Sequences of keys

Keys separated by one space are pressed one after the other: `"ctrl-c ctrl-a"`,
`"cmd-k cmd-s"`, `"ctrl-x w"`, `"ctrl-x g e"`. A sequence has at most four keys.

```jsonc
[
    {
        "bindings": {
            "ctrl-c ctrl-a": "toggle-sidebar",
            "ctrl-x ctrl-s": "save",
            "ctrl-x w": "close-tab",
        },
    },
]
```

- Each key but the last waits for the next, and the status bar shows the keys so far
  (`ctrl-c ...`, `ctrl-x g ...`). There is no time limit.
- The last key runs the action. A key that goes on with no sequence of the keys before it
  does nothing but say so (`ctrl-c q is not bound`) and ends the sequence; Escape ends the
  wait without a message. Modifier keys pressed on the way to the next key do not end it.
- The characters of the keys after the first are not typed: `ctrl-x w` does not write a `w`.
- The first key of a sequence is a key like any other: the first binding that uses it, in the
  order below, decides. A sequence in your `keymap.json` that starts with a key the defaults
  use (`cmd-k`) takes it, and `"cmd-k": null` turns off the sequences that start with it.
- The keys after the first are found the same way, among the sequences that start with the
  keys so far: each can be a key with a binding of its own (`cmd-k cmd-s` does not save).


## Contexts

A context says where a binding applies. Wye works out the context from what has the keyboard:

| Context | When |
| --- | --- |
| (none) | Anywhere, with the exceptions in the next section |
| `editor` | A text file, or no tab at all |
| `excerpts` | A tab made of excerpts of several files: project search results, a diff |
| `review` | A review tab (see [Review](review.md)) |
| `compare` | A comparison tab (see [Compare](compare.md)) |
| `compare-old` | The left column of a split comparison, when it has the keyboard |
| `review-list` | The review's list of files |
| `review-filter` | The filter field above that list |
| `review-comment` | A review comment being written |
| `find` | The find bar of a file (the find or the replace field) |
| `project-find` | The fields of Find in Project |
| `picker` | The command palette, the file finder and every other list that opens over the window |
| `completion` | The completion menu of the editor is open |
| `ghost` | An inline completion is shown as grey text |
| `emmet` | Tab would expand an Emmet abbreviation before the cursor (see [HTML tags and Emmet](html-tags-and-emmet.md)) |
| `template` | Tab would expand a template's or snippet's prefix typed before the cursor (see [Python refactoring](refactoring.md#live-templates)) |
| `debug-history` | The cursor is on the debug console's last line, with nothing selected (see [Debugger](debugger.md#the-debug-console)) |
| `prediction` | An edit prediction is shown |
| `voice` | Voice input is recording |
| `menu` | A context menu is open |
| `tree` | The file tree |
| `git` | The Git panel |
| `commit` | The commit message field of the Git panel |
| `terminal` | A terminal tab |
| `debug` | The Debugger panel |
| `debug-console` | The debugger's console |
| `collab` | The Collab panel |
| `agent` | The message field of the Agent panel |
| `extensions` | The Extensions panel |
| `outline` | The Outline panel |
| `database` | The Database panel |
| `console` | A SQL file or query console |
| `http` | A request file (`.http`, `.rest`) |
| `python-cells` | A Python file that has code cells (`# %%`) |
| `notebook` | A notebook shown as its cells, with a cell selected (command mode) |
| `notebook-cell` | The text of a notebook's cell (edit mode) |
| `notebook-input` | A notebook whose running cell asks for a line |
| `git-log` | The Git Log tab |
| `git-rebase` | The list of an interactive rebase |
| `hosting-log` | The log of a check of a pull request |
| `grid` | A table or query result |
| `grid-field` | The filter or ordering field of a grid |
| `containers` | The Containers tab or the Podman tab (the graph) |
| `container` | A container's detail, of either tab, in the dock |
| `kubernetes` | The Kubernetes tab (the graph) |
| `kubernetes-object` | A Kubernetes object's detail, in the dock |
| `statistics` | The Statistics tab |
| `hex` | A file in the hex editor |
| `settings` | The Settings tab, while no value is edited |
| `settings-field` | A value being edited in the Settings tab |
| `image` | An image or SVG picture |
| `preview` | A Markdown preview |

Names are at most 15 characters; a longer one never matches.

## Which binding a key finds

Wye tries these steps in order and stops at the first that handles the key:

1. A context menu is open: only `menu` bindings count. Any other key closes the menu.
   Otherwise, with `modal_editing` on and the keyboard in a text tab (`editor`, `excerpts`,
   `console`, `http`, `python-cells`), the mode takes the keys it uses first, before
   every step below: see [Modal editing](modal-editing.md). In Insert mode it only notes the
   keys it does not handle, and they go on to the steps below.
2. The completion menu is open in the editor: `completion` bindings.
3. An inline completion is shown in the editor: `ghost` bindings. Then, when an Emmet
   abbreviation that is plainly one is before the cursor, `emmet` bindings; then, when a
   template's prefix is, `template` bindings.
4. Voice input is recording: `voice` bindings (Enter stops, Escape drops the recording).
5. An edit prediction is shown in the editor: the `prediction` binding of the key, if it makes
   sense where the cursor is: Tab without Alt still indents while the cursor is in the blanks
   at the start of a line.
6. In a terminal tab: `terminal` bindings. Then, only while Command (the Super key outside
   macOS) is held, every binding without a context. Any other key goes to the program running
   in the terminal. The second key of a sequence started there is the keymap's, whatever the
   modifiers.
7. Some contexts first try their own bindings and then fall back to another context:
   `review` and `compare` fall back to `excerpts`, `compare-old` to `compare`, `excerpts` to
   `editor`, and `debug-console`, `console`, `http`, `python-cells`, `notebook-cell`,
   `notebook-input`, `git-log`, `git-rebase` and `hosting-log` to `editor`. The `notebook`
   context does not fall back: with a cell selected, a letter is a command.
8. Otherwise: the bindings of the current context and the bindings without a context: your
   `keymap.json` first, then the base keymap when `base_keymap` names one, then the defaults
   in the order of the table. The first match wins.

The order of the default table matters where a key is bound both with and without a context.
Context bindings come first and win in their context: in the `find` context `alt-cmd-r` toggles
regular expressions, and elsewhere it runs `run-last-task`.

Keys that extensions ask for are added after the defaults, in the `editor` context, and only
when nobody else uses the key.

### Differences outside macOS

Since `cmd` means Control outside macOS, some default keys meet there. Where two match, the
first in the table wins:

| Key | Context | What runs | What it hides |
| --- | --- | --- | --- |
| Ctrl+G | `editor` | `go-to-line` | `find-next` (`cmd-g`) |
| Ctrl+Up, Ctrl+Down | `editor` | `move-document-start`, `move-document-end` | `move-line-up`, `move-line-down` (`ctrl-cmd-up`, `ctrl-cmd-down`) |
| Ctrl+R | `grid` | `grid-refresh` | `open-recent` (`ctrl-r`) |
| Ctrl+C | `agent` | `agent-stop` | `copy` |
| Ctrl+P, Ctrl+N | `picker`, `completion`, `menu` | move up and down the list | `find-file`, `new-file` |
| Ctrl+Right, Ctrl+Down | `prediction` | `prediction-accept-word`, `prediction-accept-line` | `move-line-end`, `move-document-end`, while a prediction is shown |

A few defaults differ on purpose; they are marked in the tables below. The terminal uses
Ctrl+Shift keys outside macOS, since Control belongs to the program in the terminal; the Git
panel and Go Back have other keys there because Ctrl+Shift+G finds backwards and Ctrl+- makes
the font smaller.

## Default keys

Keys are written as in `keymap.json`: `cmd` is Command on macOS and Control elsewhere. Within a
context, an earlier row wins over a later one with the same key.

### Anywhere (no context)

| Key | Action | Note |
| --- | --- | --- |
| `f5` | `debug-start` |  |
| `ctrl-alt-d` | `voice-dictate` | held: push-to-talk |
| `ctrl-alt-c` | `voice-command` | held: push-to-talk |
| `shift-f5` | `debug-stop` |  |
| `f9` | `debug-toggle-breakpoint` |  |
| `shift-f9` | `debug-edit-breakpoint` |  |
| `f10` | `debug-step-over` |  |
| `f11` | `debug-step-into` |  |
| `shift-f11` | `debug-step-out` |  |
| `cmd-shift-a` | `agent-panel` |  |
| `alt-cmd-a` | `agent-next-attention` | The next agent thread that asks, failed or finished |
| `cmd-shift-j` | `database-panel` |  |
| `cmd-shift-b` | `outline-panel` |  |
| `ctrl-shift-pageup` | `move-tab-left` |  |
| `ctrl-shift-pagedown` | `move-tab-right` |  |
| `cmd-shift-v` | `markdown-preview` |  |
| `alt-cmd-v` | `markdown-preview-to-the-side` |  |
| `cmd-shift-f` | `find-in-project` |  |
| `cmd-shift-h` | `replace-in-project` |  |
| `cmd-t` | `go-to-project-symbol` |  |
| `` ctrl-` `` | `toggle-terminal` |  |
| `alt-shift-t` | `spawn-task` |  |
| `alt-cmd-r` | `run-last-task` |  |
| `ctrl-shift-g` | `git-panel` | macOS only |
| `ctrl-shift-d` | `git-project-diff` | macOS only |
| `alt-cmd-g` | `git-panel` | not on macOS |
| `alt-cmd-d` | `git-project-diff` | not on macOS |
| `ctrl--` | `go-back` | macOS only |
| `ctrl-shift--` | `go-forward` | macOS only |
| `ctrl-alt--` | `go-back` | not on macOS |
| `ctrl-shift--` | `go-forward` | not on macOS |
| `f8` | `next-problem` |  |
| `shift-f8` | `previous-problem` |  |
| `cmd-shift-m` | `problems` |  |
| `left` | `move-left` |  |
| `right` | `move-right` |  |
| `up` | `move-up` |  |
| `down` | `move-down` |  |
| `alt-left` | `move-word-left` |  |
| `alt-right` | `move-word-right` |  |
| `cmd-left` | `move-line-start` |  |
| `cmd-right` | `move-line-end` |  |
| `home` | `move-line-start` |  |
| `end` | `move-line-end` |  |
| `pageup` | `move-page-up` |  |
| `pagedown` | `move-page-down` |  |
| `cmd-up` | `move-document-start` |  |
| `cmd-down` | `move-document-end` |  |
| `shift-left` | `select-left` |  |
| `shift-right` | `select-right` |  |
| `shift-up` | `select-up` |  |
| `shift-down` | `select-down` |  |
| `alt-shift-left` | `select-word-left` |  |
| `alt-shift-right` | `select-word-right` |  |
| `cmd-shift-left` | `select-line-start` |  |
| `cmd-shift-right` | `select-line-end` |  |
| `shift-home` | `select-line-start` |  |
| `shift-end` | `select-line-end` |  |
| `shift-pageup` | `select-page-up` |  |
| `shift-pagedown` | `select-page-down` |  |
| `cmd-shift-up` | `select-document-start` |  |
| `cmd-shift-down` | `select-document-end` |  |
| `cmd-a` | `select-all` |  |
| `backspace` | `delete-left` |  |
| `shift-backspace` | `delete-left` |  |
| `delete` | `delete-right` |  |
| `alt-backspace` | `delete-word-left` |  |
| `alt-delete` | `delete-word-right` |  |
| `cmd-backspace` | `delete-line-start` |  |
| `cmd-delete` | `delete-line-end` |  |
| `cmd-z` | `undo` |  |
| `cmd-shift-z` | `redo` |  |
| `cmd-c` | `copy` |  |
| `cmd-x` | `cut` |  |
| `cmd-v` | `paste` |  |
| `escape` | `cancel` |  |
| `cmd-f` | `find` |  |
| `alt-cmd-f` | `replace` |  |
| `cmd-g` | `find-next` |  |
| `cmd-shift-g` | `find-previous` |  |
| `cmd-s` | `save` |  |
| `cmd-shift-s` | `save-as` |  |
| `alt-cmd-s` | `save-all` |  |
| `cmd-n` | `new-file` |  |
| `cmd-shift-n` | `new-window` |  |
| `` cmd-` `` | `cycle-windows` |  |
| `cmd-shift-w` | `close-window` |  |
| `ctrl-alt-cmd-k` | `toggle-keystrokes` |  |
| `ctrl-cmd-/` | `toggle-shortcut-hints` | macOS only; elsewhere `alt-shift-cmd-/` (Ctrl+Alt+Shift+/) |
| `ctrl-cmd-z` | `toggle-zen-mode` | macOS only |
| `alt-shift-cmd-z` | `toggle-zen-mode` | not on macOS |
| `alt-f6` | `focus-next-region` | editors, side panels, terminal, status bar; see [Accessibility](accessibility.md) |
| `alt-shift-f6` | `focus-previous-region` |  |
| `alt-f7` | `focus-next-control` |  |
| `alt-shift-f7` | `focus-previous-control` |  |
| `shift-f10` | `context-menu` | in the Containers tab, `containers-context-menu` |
| `alt-f1` | `accessibility-help` |  |
| `alt-f2` | `read-as-text` |  |
| `ctrl-m` | `toggle-tab-moves-focus` | macOS only; elsewhere `alt-cmd-m` (Ctrl+Alt+M) |
| `ctrl-q` | `macro-toggle-recording` | macOS only; elsewhere `alt-cmd-q` (Ctrl+Alt+Q) |
| `ctrl-shift-q` | `macro-play` | macOS only; elsewhere `alt-shift-cmd-q` (Ctrl+Alt+Shift+Q) |
| `cmd-o` | `open-file` |  |
| `alt-cmd-o` | `open-folder` |  |
| `ctrl-r` | `open-recent` |  |
| `alt-cmd-c` | `copy-path` |  |
| `cmd-p` | `find-file` |  |
| `cmd-shift-p` | `command-palette` |  |
| `cmd-w` | `close-tab` |  |
| `cmd-shift-]` | `next-tab` |  |
| `cmd-shift-[` | `previous-tab` |  |
| `ctrl-tab` | `tab-switcher` | Held Ctrl: Tab again goes down the list, letting Ctrl go opens the tab |
| `ctrl-shift-tab` | `tab-switcher-previous` |  |
| `ctrl-enter` | `inline-assist` | In a file; the terminal has its own (below) |
| `cmd-\` | `split-right` |  |
| `cmd-shift-\` | `split-down` |  |
| `shift-escape` | `toggle-zoom` |  |
| `cmd-k cmd-right` | `focus-next-pane` |  |
| `cmd-k cmd-s` | `edit-key-bindings` |  |
| `cmd-b` | `toggle-sidebar` |  |
| `cmd-shift-e` | `focus-file-tree` |  |
| `cmd-,` | `open-settings` |  |
| `cmd-=` | `font-bigger` |  |
| `cmd-shift-=` | `font-bigger` |  |
| `cmd--` | `font-smaller` |  |
| `cmd-0` | `font-reset` |  |
| `cmd-q` | `quit` |  |
| `cmd-f3` | `bookmark-list` |  |
| `alt-f3` | `bookmark-next` |  |
| `alt-shift-f3` | `bookmark-previous` |  |

### editor

| Key | Action | Note |
| --- | --- | --- |
| `alt-cmd-y` | `agent-accept-change` |  |
| `alt-cmd-n` | `agent-reject-change` |  |
| `cmd-y` | `git-stage-hunk` |  |
| `cmd-shift-y` | `git-unstage-hunk` |  |
| `cmd-;` | `spell-next` |  |
| `cmd-shift-;` | `spell-suggest` |  |
| `alt-cmd-z` | `git-revert-hunk` |  |
| `cmd-'` | `git-show-change` |  |
| `f7` | `git-next-change` |  |
| `shift-f7` | `git-previous-change` |  |
| `enter` | `newline` |  |
| `tab` | `indent` |  |
| `shift-tab` | `outdent` |  |
| `alt-cmd-up` | `add-cursor-above` |  |
| `alt-cmd-down` | `add-cursor-below` |  |
| `cmd-d` | `select-next-occurrence` |  |
| `cmd-k cmd-d` | `skip-occurrence` |  |
| `cmd-k cmd-u` | `convert-to-uppercase` |  |
| `cmd-k cmd-l` | `convert-to-lowercase` |  |
| `cmd-l` | `expand-selection-to-line` |  |
| `cmd-u` | `soft-undo` |  |
| `cmd-shift-u` | `soft-redo` |  |
| `alt-q` | `wrap-paragraph` |  |
| `ctrl-shift-m` | `expand-selection-to-brackets` | macOS only |
| `ctrl-t` | `transpose` | macOS only |
| `cmd-shift-l` | `select-all-occurrences` |  |
| `alt-shift-cmd-up` | `select-column-up` |  |
| `alt-shift-cmd-down` | `select-column-down` |  |
| `alt-shift-cmd-left` | `select-column-left` |  |
| `alt-shift-cmd-right` | `select-column-right` |  |
| `alt-cmd-[` | `toggle-fold` |  |
| `cmd-m` | `jump-to-bracket` |  |
| `alt-z` | `toggle-wrap` |  |
| `ctrl-up` | `scroll-up` | macOS only |
| `ctrl-down` | `scroll-down` | macOS only |
| `ctrl-g` | `go-to-line` |  |
| `cmd-shift-o` | `go-to-symbol` |  |
| `alt-up` | `select-larger-syntax-node` |  |
| `alt-down` | `select-smaller-syntax-node` |  |
| `ctrl-space` | `complete` |  |
| `cmd-i` | `hover` |  |
| `cmd-shift-space` | `signature-help` |  |
| `f12` | `go-to-definition` |  |
| `cmd-f12` | `go-to-implementation` |  |
| `shift-f12` | `find-references` |  |
| `f2` | `rename` |  |
| `f3` | `bookmark-toggle` | See [Bookmarks](bookmarks.md) |
| `cmd-.` | `code-actions` |  |
| `alt-cmd-m` | `extract-method` | Python |
| `cmd-f6` | `change-signature` | Python |
| `f6` | `move-definition` | Python |
| `cmd-j` | `insert-template` |  |
| `alt-cmd-j` | `surround-with-template` |  |
| `alt-shift-f` | `format-document` |  |
| `cmd-/` | `toggle-comment` |  |
| `alt-cmd-/` | `toggle-block-comment` |  |
| `ctrl-cmd-up` | `move-line-up` |  |
| `ctrl-cmd-down` | `move-line-down` |  |
| `alt-shift-up` | `duplicate-line-up` |  |
| `alt-shift-down` | `duplicate-line-down` |  |
| `cmd-shift-k` | `delete-line` |  |
| `ctrl-shift-r` | `run-at-cursor` |  |
| `alt-f5` | `debug-at-cursor` |  |
| `ctrl-j` | `join-lines` |  |
| `cmd-shift-enter` | `insert-line-above` |  |
| `cmd-enter` | `insert-line-below` |  |

### excerpts

| Key | Action | Note |
| --- | --- | --- |
| `alt-enter` | `open-excerpt` |  |
| `shift-enter` | `expand-excerpt` |  |

### compare

| Key | Action | Note |
| --- | --- | --- |
| `f7` | `compare-next-change` |  |
| `shift-f7` | `compare-previous-change` |  |
| `alt-enter` | `compare-open-file` |  |

### review

| Key | Action | Note |
| --- | --- | --- |
| `f7` | `review-next-change` |  |
| `shift-f7` | `review-previous-change` |  |
| `alt-down` | `review-next-file` |  |
| `alt-up` | `review-previous-file` |  |
| `alt-enter` | `review-open-file` |  |
| `alt-cmd-m` | `review-comment` |  |
| `alt-cmd-e` | `review-explain` |  |
| `alt-cmd-q` | `review-ask` |  |

### review-list

| Key | Action | Note |
| --- | --- | --- |
| `up` | `review-list-up` |  |
| `down` | `review-list-down` |  |
| `k` | `review-list-up` |  |
| `j` | `review-list-down` |  |
| `enter` | `review-list-open` |  |
| `space` | `review-toggle-reviewed` |  |
| `escape` | `review-list-leave` |  |

### review-filter

| Key | Action | Note |
| --- | --- | --- |
| `down` | `review-list-open` |  |
| `enter` | `review-list-open` |  |
| `escape` | `review-list-leave` |  |

### review-comment

| Key | Action | Note |
| --- | --- | --- |
| `cmd-enter` | `review-comment-save` |  |
| `escape` | `review-comment-cancel` |  |
| `enter` | `newline` |  |

### find

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `find-confirm` |  |
| `shift-enter` | `find-previous` |  |
| `cmd-enter` | `replace-all` |  |
| `alt-enter` | `find-select-all` |  |
| `tab` | `find-switch-field` |  |
| `alt-cmd-c` | `find-toggle-case` |  |
| `alt-cmd-w` | `find-toggle-word` |  |
| `alt-cmd-r` | `find-toggle-regex` |  |

### project-find

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `project-search` |  |
| `tab` | `project-find-next-field` |  |
| `shift-tab` | `project-find-previous-field` |  |
| `down` | `project-find-next-field` |  |
| `up` | `project-find-previous-field` |  |
| `cmd-enter` | `replace-in-results` |  |
| `alt-cmd-c` | `project-find-toggle-case` |  |
| `alt-cmd-w` | `project-find-toggle-word` |  |
| `alt-cmd-r` | `project-find-toggle-regex` |  |

### picker

| Key | Action | Note |
| --- | --- | --- |
| `up` | `picker-previous` |  |
| `down` | `picker-next` |  |
| `ctrl-p` | `picker-previous` |  |
| `ctrl-n` | `picker-next` |  |
| `enter` | `picker-confirm` |  |
| `cmd-shift-backspace` | `picker-remove-item` |  |
| `tab` | `picker-next-tab` |  |
| `shift-tab` | `picker-previous-tab` |  |

### completion

| Key | Action | Note |
| --- | --- | --- |
| `up` | `completion-previous` |  |
| `down` | `completion-next` |  |
| `ctrl-p` | `completion-previous` |  |
| `ctrl-n` | `completion-next` |  |
| `enter` | `completion-confirm` |  |
| `tab` | `completion-accept` |  |

### ghost

| Key | Action | Note |
| --- | --- | --- |
| `tab` | `accept-inline-completion` |  |
| `escape` | `dismiss-inline-completion` |  |

### emmet

| Key | Action | Note |
| --- | --- | --- |
| `tab` | `emmet-expand-or-tab` | Only where an abbreviation is plainly one; elsewhere Tab indents |

### template

| Key | Action | Note |
| --- | --- | --- |
| `tab` | `expand-template` | Only right after a template's or snippet's prefix typed in full, where its context holds (`snippets.expand_with_tab`) |

### prediction

| Key | Action | Note |
| --- | --- | --- |
| `tab` | `prediction-accept` |  |
| `alt-tab` | `prediction-accept` |  |
| `alt-l` | `prediction-accept` |  |
| `ctrl-cmd-right` | `prediction-accept-word` |  |
| `ctrl-cmd-down` | `prediction-accept-line` |  |
| `escape` | `prediction-dismiss` |  |

### voice

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `voice-stop` |  |
| `escape` | `voice-cancel` |  |

### menu

| Key | Action | Note |
| --- | --- | --- |
| `up` | `menu-previous` |  |
| `down` | `menu-next` |  |
| `ctrl-p` | `menu-previous` |  |
| `ctrl-n` | `menu-next` |  |
| `enter` | `menu-confirm` |  |

### tree

| Key | Action | Note |
| --- | --- | --- |
| `f2` | `tree-rename` |  |
| `cmd-d` | `tree-duplicate` |  |
| `cmd-x` | `tree-cut` |  |
| `cmd-c` | `tree-copy` |  |
| `cmd-v` | `tree-paste` |  |
| `cmd-backspace` | `tree-trash` |  |
| `delete` | `tree-trash` |  |
| `cmd-n` | `tree-new-file` |  |
| `alt-cmd-n` | `tree-new-folder` |  |
| `up` | `tree-previous` |  |
| `down` | `tree-next` |  |
| `shift-up` | `tree-select-previous` |  |
| `shift-down` | `tree-select-next` |  |
| `cmd-a` | `tree-select-all` |  |
| `left` | `tree-collapse` |  |
| `right` | `tree-expand` |  |
| `enter` | `tree-open` |  |

### git

| Key | Action | Note |
| --- | --- | --- |
| `up` | `git-previous-file` |  |
| `down` | `git-next-file` |  |
| `space` | `git-toggle-staged` |  |
| `enter` | `git-open-file-diff` |  |
| `tab` | `git-commit-message` |  |
| `cmd-enter` | `git-commit` |  |
| `cmd-y` | `git-stage-all` |  |
| `cmd-shift-y` | `git-unstage-all` |  |

### commit

| Key | Action | Note |
| --- | --- | --- |
| `tab` | `git-commit-message` |  |
| `enter` | `newline` |  |
| `cmd-enter` | `git-commit` |  |

### terminal

| Key | Action | Note |
| --- | --- | --- |
| `ctrl-enter` | `inline-assist` | A command written from a description, typed and not run |
| `` ctrl-` `` | `toggle-terminal` |  |
| `shift-pageup` | `terminal-page-up` |  |
| `shift-pagedown` | `terminal-page-down` |  |
| `cmd-c` | `terminal-copy` | macOS only |
| `cmd-v` | `terminal-paste` | macOS only |
| `cmd-k` | `terminal-clear` | macOS only |
| `cmd-t` | `new-terminal` | macOS only |
| `cmd-n` | `new-terminal` | macOS only |
| `ctrl-shift-f` | `find` | not on macOS |
| `ctrl-shift-c` | `terminal-copy` | not on macOS |
| `ctrl-shift-v` | `terminal-paste` | not on macOS |
| `ctrl-shift-k` | `terminal-clear` | not on macOS |
| `ctrl-shift-t` | `new-terminal` | not on macOS |
| `ctrl-shift-w` | `close-tab` | not on macOS |
| `alt-shift-t` | `spawn-task` |  |
| `ctrl-shift-g` | `git-panel` | macOS only |

### debug

| Key | Action | Note |
| --- | --- | --- |
| `up` | `debug-panel-up` |  |
| `down` | `debug-panel-down` |  |
| `left` | `debug-panel-collapse` |  |
| `right` | `debug-panel-expand` |  |
| `enter` | `debug-panel-activate` |  |
| `backspace` | `debug-panel-remove` |  |
| `delete` | `debug-panel-remove` |  |

### debug-console

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `debug-evaluate` |  |

### debug-history

| Key | Action | Note |
| --- | --- | --- |
| `up` | `debug-history-previous` | Only on the console's last line; elsewhere Up moves the cursor |
| `down` | `debug-history-next` | Only on the console's last line |

### collab

| Key | Action | Note |
| --- | --- | --- |
| `up` | `collab-previous-person` |  |
| `down` | `collab-next-person` |  |
| `enter` | `collab-follow` |  |

### agent

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `agent-send` |  |
| `shift-enter` | `newline` |  |
| `ctrl-c` | `agent-stop` |  |
| `cmd-enter` | `agent-queue-send-now` | Stops the turn and sends the first queued message |
| `cmd-c` | `agent-copy` | The conversation's selection, or else the message box's |
| `escape` | `agent-edit-cancel` | Stops editing a message sent; otherwise `cancel` |
| `shift-tab` | `agent-toggle-plan-mode` | Plan mode on or off for the thread shown |

### extensions

| Key | Action | Note |
| --- | --- | --- |
| `up` | `extension-previous` |  |
| `down` | `extension-next` |  |
| `cmd-backspace` | `remove-extension` |  |

### outline

| Key | Action | Note |
| --- | --- | --- |
| `up` | `outline-previous` |  |
| `down` | `outline-next` |  |
| `enter` | `outline-open` |  |
| `backspace` | `outline-erase` |  |
| `escape` | `outline-escape` |  |

### database

| Key | Action | Note |
| --- | --- | --- |
| `up` | `db-panel-up` |  |
| `down` | `db-panel-down` |  |
| `left` | `db-panel-collapse` |  |
| `right` | `db-panel-expand` |  |
| `enter` | `db-panel-activate` |  |
| `backspace` | `db-panel-erase` |  |
| `escape` | `db-panel-escape` |  |

### console

| Key | Action | Note |
| --- | --- | --- |
| `cmd-enter` | `db-run` |  |
| `ctrl-enter` | `db-run` |  |
| `cmd-shift-enter` | `db-explain` |  |
| `cmd-alt-enter` | `db-explain-analyze` |  |
| `cmd-.` | `db-stop` |  |

### http

See [HTTP client](http-client.md).

| Key | Action | Note |
| --- | --- | --- |
| `cmd-enter` | `http-send-request` |  |
| `ctrl-enter` | `http-send-request` |  |
| `cmd-.` | `http-cancel-request` |  |

### python-cells

See [Python](python.md#code-cells).

| Key | Action | Note |
| --- | --- | --- |
| `cmd-enter` | `python-run-cell` |  |
| `ctrl-enter` | `python-run-cell` |  |
| `shift-enter` | `python-run-cell-and-advance` |  |

### notebook

A cell is selected and the keys are commands. See [Notebooks](notebooks.md).

| Key | Action | Note |
| --- | --- | --- |
| `up` | `notebook-select-previous-cell` |  |
| `k` | `notebook-select-previous-cell` |  |
| `down` | `notebook-select-next-cell` |  |
| `j` | `notebook-select-next-cell` |  |
| `enter` | `notebook-edit-cell` |  |
| `a` | `notebook-add-cell-above` |  |
| `b` | `notebook-add-cell-below` |  |
| `delete` | `notebook-delete-cell` |  |
| `alt-up` | `notebook-move-cell-up` |  |
| `alt-down` | `notebook-move-cell-down` |  |
| `m` | `notebook-cell-to-markdown` |  |
| `y` | `notebook-cell-to-code` |  |
| `cmd-enter` | `notebook-run-cell` |  |
| `ctrl-enter` | `notebook-run-cell` |  |
| `shift-enter` | `notebook-run-cell-and-advance` |  |

### notebook-cell

The cursor is in a cell's text. Every other key is the editor's.

| Key | Action | Note |
| --- | --- | --- |
| `escape` | `notebook-leave-cell` |  |
| `cmd-enter` | `notebook-run-cell` |  |
| `ctrl-enter` | `notebook-run-cell` |  |
| `shift-enter` | `notebook-run-cell-and-advance` |  |

### notebook-input

A running cell asks for a line, as Python's `input()` does. Every other key edits the line.

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `notebook-submit-input` |  |
| `escape` | `notebook-interrupt-kernel` |  |

### git-log

See [Git](git.md#the-log).

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `git-log-show-commit` |  |

### git-rebase

See [Git](git.md#interactive-rebase).

| Key | Action | Note |
| --- | --- | --- |
| `p` | `rebase-pick` |  |
| `r` | `rebase-reword` |  |
| `e` | `rebase-edit` |  |
| `s` | `rebase-squash` |  |
| `f` | `rebase-fixup` |  |
| `d` | `rebase-drop` |  |
| `alt-up` | `rebase-move-up` |  |
| `alt-down` | `rebase-move-down` |  |
| `cmd-enter` | `rebase-start` |  |

### hosting-log

See [Pull requests](hosting.md#checks).

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `hosting-open-log-line` |  |

### grid

| Key | Action | Note |
| --- | --- | --- |
| `cmd-.` | `db-stop` |  |
| `up` | `grid-up` |  |
| `down` | `grid-down` |  |
| `left` | `grid-left` |  |
| `right` | `grid-right` |  |
| `shift-up` | `grid-select-up` |  |
| `shift-down` | `grid-select-down` |  |
| `shift-left` | `grid-select-left` |  |
| `shift-right` | `grid-select-right` |  |
| `pageup` | `grid-page-up` |  |
| `pagedown` | `grid-page-down` |  |
| `cmd-up` | `grid-first-row` |  |
| `cmd-down` | `grid-last-row` |  |
| `home` | `grid-first-column` |  |
| `end` | `grid-last-column` |  |
| `cmd-a` | `grid-select-all` |  |
| `cmd-c` | `grid-copy` |  |
| `cmd-shift-c` | `grid-copy-csv` |  |
| `enter` | `grid-view-value` |  |
| `cmd-r` | `grid-refresh` |  |
| `f2` | `grid-edit-cell` |  |
| `cmd-alt-n` | `grid-set-null` |  |
| `cmd-alt-z` | `grid-revert-changes` |  |
| `cmd-enter` | `grid-submit-changes` |  |
| `cmd-n` | `grid-add-row` |  |
| `cmd-d` | `grid-duplicate-row` |  |
| `cmd-backspace` | `grid-delete-rows` |  |
| `cmd-f` | `grid-filter` |  |
| `ctrl-pagedown` | `sheet-next` | A workbook's table: see [Spreadsheets](spreadsheets.md) |
| `ctrl-pageup` | `sheet-previous` |  |

### containers

Typing filters the cards; while nothing is typed, `+`, `-` and `0` zoom in, zoom out and fit.
See [Containers](containers.md).

| Key | Action | Note |
| --- | --- | --- |
| `left` | `containers-left` |  |
| `right` | `containers-right` |  |
| `up` | `containers-up` |  |
| `down` | `containers-down` |  |
| `enter` | `containers-open` | The detail, then the logs |
| `backspace` | `containers-erase` |  |
| `escape` | `containers-escape` |  |
| `cmd-=` | `containers-zoom-in` |  |
| `cmd-shift-=` | `containers-zoom-in` |  |
| `cmd--` | `containers-zoom-out` |  |
| `cmd-0` | `containers-fit` |  |
| `shift-f10` | `containers-context-menu` |  |
| `cmd-r` | `containers-refresh` |  |

### kubernetes

Typing filters the cards; while nothing is typed, `+`, `-` and `0` zoom in, zoom out and fit.
See [Kubernetes](kubernetes.md).

| Key | Action | Note |
| --- | --- | --- |
| `left` | `kube-left` |  |
| `right` | `kube-right` |  |
| `up` | `kube-up` |  |
| `down` | `kube-down` |  |
| `enter` | `kube-open` | The detail, with the keyboard |
| `backspace` | `kube-erase` |  |
| `escape` | `kube-escape` | The filter, else the selection |
| `cmd-=` | `kube-zoom-in` |  |
| `cmd-shift-=` | `kube-zoom-in` |  |
| `cmd--` | `kube-zoom-out` |  |
| `cmd-0` | `kube-fit` |  |
| `cmd-r` | `kube-refresh` |  |
| `cmd-l` | `kube-logs` |  |

### kubernetes-object

| Key | Action | Note |
| --- | --- | --- |
| `cmd-r` | `kube-refresh` |  |
| `cmd-l` | `kube-logs` |  |

### statistics

See [Project statistics](project-statistics.md).

| Key | Action | Note |
| --- | --- | --- |
| `cmd-r` | `statistics-refresh` |  |
| `backspace` | `statistics-up` | The folder above |
| `cmd-up` | `statistics-up` |  |
| `up` | `statistics-scroll-up` |  |
| `down` | `statistics-scroll-down` |  |
| `pageup` | `statistics-page-up` |  |
| `pagedown` | `statistics-page-down` |  |
| `home` | `statistics-top` |  |
| `end` | `statistics-bottom` |  |

### hex

See [Hex editor](hex-editor.md). Cmd+Z, Cmd+Shift+Z and Cmd+S are the ones of any tab, and
undo, redo and save the bytes.

| Key | Action | Note |
| --- | --- | --- |
| `left` | `hex-left` |  |
| `right` | `hex-right` |  |
| `up` | `hex-up` |  |
| `down` | `hex-down` |  |
| `pageup` | `hex-page-up` |  |
| `pagedown` | `hex-page-down` |  |
| `home` | `hex-row-start` |  |
| `end` | `hex-row-end` |  |
| `cmd-left` | `hex-row-start` |  |
| `cmd-right` | `hex-row-end` |  |
| `cmd-up` | `hex-file-start` |  |
| `cmd-down` | `hex-file-end` |  |
| `tab` | `hex-switch-column` | The digits or the characters |
| `ctrl-g` | `hex-go-to-offset` |  |

### settings

See [Settings editor](settings-editor.md). Typing goes to the search.

| Key | Action | Note |
| --- | --- | --- |
| `escape` | `settings-escape` | Empties the search |
| `cmd-f` | `settings-focus-search` |  |
| `up` | `settings-scroll-up` |  |
| `down` | `settings-scroll-down` |  |
| `pageup` | `settings-page-up` |  |
| `pagedown` | `settings-page-down` |  |

### settings-field

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `settings-apply` | Writes the value |
| `tab` | `settings-apply` |  |
| `escape` | `settings-escape` | Leaves the field, changing nothing |

### grid-field

| Key | Action | Note |
| --- | --- | --- |
| `enter` | `grid-apply` |  |
| `escape` | `grid-leave` |  |
| `tab` | `grid-next-field` |  |

### image

| Key | Action | Note |
| --- | --- | --- |
| `cmd-=` | `image-zoom-in` |  |
| `cmd-shift-=` | `image-zoom-in` |  |
| `cmd--` | `image-zoom-out` |  |
| `cmd-0` | `image-actual-size` |  |
| `cmd-1` | `image-actual-size` |  |
| `cmd-shift-0` | `image-fit` |  |
| `up` | `preview-up` | In a PDF |
| `down` | `preview-down` | In a PDF |
| `pageup` | `preview-page-up` | In a PDF |
| `pagedown` | `preview-page-down` | In a PDF |
| `space` | `preview-page-down` | In a PDF |
| `shift-space` | `preview-page-up` | In a PDF |
| `cmd-up` | `preview-top` | In a PDF |
| `cmd-down` | `preview-bottom` | In a PDF |
| `home` | `preview-top` | In a PDF |
| `end` | `preview-bottom` | In a PDF |

### preview

| Key | Action | Note |
| --- | --- | --- |
| `up` | `preview-up` |  |
| `down` | `preview-down` |  |
| `pageup` | `preview-page-up` |  |
| `pagedown` | `preview-page-down` |  |
| `space` | `preview-page-down` |  |
| `shift-space` | `preview-page-up` |  |
| `cmd-up` | `preview-top` |  |
| `cmd-down` | `preview-bottom` |  |
| `home` | `preview-top` |  |
| `end` | `preview-bottom` |  |

## Limits

- A binding is one key or a sequence of at most four.
- A sequence waits for its next key as long as it takes; there is no time after which the
  first key runs a binding of its own when a key both is bound and starts a
  sequence.
- The menu bar of macOS shows one key for each item: an item whose only binding is a sequence
  shows none. Context menus and the command palette show the sequence.
- In a terminal, a sequence can start only with a key the keymap takes there: a `terminal`
  binding, or one with Command held. `ctrl-c` there goes to the program, not to a sequence.
- Extensions cannot ask for a sequence.
- The Key Bindings list changes or removes the keys a row has; a second binding for the same
  action, a binding for an action with an argument (`open-project:PATH`), and a binding in
  another context than the row's are written in `keymap.json` by hand. Enter and Escape
  without a modifier end the recording, so they are bound as the first key of a binding only
  in the file. With `keymap.json` open and unsaved the list writes nothing and says so.
- A base keymap has the keys its editor gives to what Wye also does, not all of that
  editor's keys, and none of an editor's settings. The tables were written from each editor's
  default keymap and are checked by tests only for keys that parse and actions that exist: a
  key that is not the editor's is a mistake to report.
- The list and the recording are application code: they are covered by the application tests
  of `tests/app/keymap/`, with no property test or mutation run; the reading and writing under
  them (`workspace/keymap.c`) has unit tests, a property test and the fuzz target
  `fuzz_keymap`.
- An action name that does not exist is not reported until its key is pressed.
- An action with its argument holds at most 47 bytes, a key 39 and a context 15. A binding
  with a longer one is skipped: `open-project:` with a long path does not fit.
