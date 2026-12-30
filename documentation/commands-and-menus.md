# Commands and menus

Everything Wye does is a named action: `save`, `find-in-project`, `git-commit`. The same
action runs from a key, the command palette, the menu bar, a context menu, a script, an
extension or the agent. This page explains how to reach actions, lists the menu bar and the
context menus, and ends with every action in alphabetical order.

Keys are written as in the [keymap](keymap.md): `cmd` is Command on macOS and Control
elsewhere, so `cmd-shift-p` is Cmd+Shift+P on a Mac and Ctrl+Shift+P on Linux.

## The command palette

Cmd+Shift+P (`command-palette`), or Help > Show All Commands…, opens the command palette: a
list of every action, and of every command of the installed extensions. Type part of a name to
narrow the list: words in any order, letters in order, a typing mistake forgiven (see
[How names are matched](projects-and-files.md#how-names-are-matched)), then Enter to run
the selected one; Up and Down, or
Ctrl+P and Ctrl+N, move through the list, and Escape closes it.

Actions appear with their name turned into a title: `select-next-occurrence` is listed as
"Select next occurrence", with its first key beside it. Commands of extensions appear after
them as "Extension name: Command title".

Other lists open the same way and behave the same: Cmd+P (`find-file`) finds a file of the
project by name, and opens it at the place `path:line` or `path:line:col` names, Cmd+Shift+O
(`go-to-symbol`) a symbol of the file, Cmd+T (`go-to-project-symbol`) a symbol of the project,
Ctrl+G (`go-to-line`) a line, Ctrl+R (`open-recent`) a recent folder.

## How actions are named

- Names are lowercase words joined by `-`, starting with the area when there is one:
  `git-stage-hunk`, `db-run`, `review-next-file`, `tree-rename`.
- Many actions only make sense in one place (a panel, a grid, the file tree). Run elsewhere,
  they do nothing or say in the status bar why not, and their menu items are greyed out.
- An unknown name says `unknown action "NAME"` in the status bar.

### Actions with an argument

A few actions take an argument after a colon. They are not listed in the palette; use them
from `keymap.json`, from a script, or by their menu item.

| Action | What it does |
| --- | --- |
| `open-project:PATH` | Opens the folder `PATH` as the project. The items of File > Open Recent are these |
| `reopen-with-encoding:NAME` | Reads the active file again as the encoding `NAME` (`windows-1251`, `utf-16le`...; see [Encodings](encodings.md)) |
| `save-with-encoding:NAME` | Saves the active file in the encoding `NAME`; `-bom` after a Unicode encoding's name writes a byte order mark (`utf-8-bom`) |
| `open-project-in-new-window:PATH` | Opens the folder `PATH` in a window of its own |
| `focus-window:N` | Brings window `N` to the front, counted from 1. The windows listed in the Window menu are these |
| `agent-show-thread:ID` | Shows the agent thread with the id `ID` in the agent panel, bringing the window of its project in front; the thread may be any open project's. The threads listed by the [menu bar icon](menu-bar-icon.md) are these |
| `add-folder-to-project:PATH` | Adds the folder `PATH` to the project |
| `open-remote-project:TARGET` | Opens a remote folder: `ssh://user@host/path`, `host:path` or `docker://container/path`. See [Remote development](remote-development.md) |
| `review-proposal-VERB:N` | What to do with proposal `N` of the agent's thread about the review open: `accept`, `summary`, `discuss`, `dismiss`, `restore`, `copy`. See [Review with the agent](review-agent.md) |
| `review-open:BASE` | Reviews the changes against `BASE`: `head` (uncommitted changes), `index` (unstaged changes), `merge-base` (the default branch), a branch or commit (changes since the two diverged), `REF^!` (one commit), or `A..B` and `A...B`. See [Review](review.md) |
| `compare-files:OLD|NEW` | Compares the file `OLD` with the file `NEW`, in a new tab. Paths are absolute, relative to the project folder or start with `~/`, and may not contain `|`. See [Compare](compare.md) |
| `grid-export:FORMAT:PATH` | Exports the active grid to `PATH`, in `csv`, `tsv`, `json`, `sql`, `md` or `html`. An existing file is not replaced. See [Data sources](data-sources.md) |
| `grid-import:PATH` | Imports the CSV, TSV, JSON or JSON lines file at `PATH` into the active table grid, after showing what it will do and asking. See [Data sources](data-sources.md) |
| `container-select:NAME` | Selects the container `NAME` (or id) in the Containers tab and brings it into view. See [Containers](containers.md) |
| `kube-select:NAME` | Selects the card `Kind/namespace/name`, `namespace/name` or `name` in the Kubernetes tab, brings it into view and shows its detail. See [Kubernetes](kubernetes.md) |
| `kube-context:NAME` | Opens the Kubernetes tab on kubectl's context `NAME`, or switches the open tab to it. See [Kubernetes](kubernetes.md) |
| `install-extension:PATH` | Installs the extension in the folder `PATH`. See [Extensions](extensions.md) |
| `choose-theme:NAME` | Writes the theme `NAME` to `settings.json`, when there is a theme of that name (see [Themes](themes.md#choosing-a-theme)) |
| `choose-icon-theme:NAME` | The same for an icon theme (see [Icon themes](icon-themes.md)) |
| `macro-run:NAME` | Runs the saved macro `NAME`, the file `macros/NAME.json` of the configuration folder. See [Macros](macros.md) |
| `server-log:NAME` | Opens the log of the language server `NAME`, from `logs/NAME.log` in the configuration folder. The Language Servers menu of the status bar uses it |
| `ext:EXTENSION.COMMAND` | Runs a command of an extension; this is how extension commands are named in menus and keymaps |

For example, in `keymap.json`:

```jsonc
[
    {
        "bindings": {
            "alt-cmd-1": "open-project:/Users/me/projects/site",
            "alt-cmd-2": "review-open:main",
        },
    },
]
```

## The menu bar

The menu bar exists on macOS only. On Linux and other systems use the command palette and the
keys; every item of the menu bar is an action listed below.

An item is greyed out when its action cannot run right now. The key shown beside an item is
the first key bound to its action, your `keymap.json` included, so it changes when you rebind
it. Extensions can add commands at the end of an existing menu, under Wye > Extensions, or in
menus of their own placed before Window.

The keys below are the default ones on macOS. The system items (Hide, Full Screen, Minimize...)
are handled by macOS; their keys are shown only when the keymap does not use them.

### Wye

| Item | Action | Key on macOS |
| --- | --- | --- |
| About Wye | `about` |  |
| Check for Updates… | `check-for-updates` |  |
| Clean Up Files… | `clean-up-files` |  |
| Settings > Settings Editor… | `open-settings-editor` |  |
| Settings > Open Settings | `open-settings` | `cmd-,` |
| Settings > Open Default Settings | `open-default-settings` |  |
| Settings > Open Keymap | `open-keymap` |  |
| Settings > Open Default Keymap | `open-default-keymap` |  |
| Settings > Key Bindings… | `edit-key-bindings` | `cmd-k cmd-s` |
| Settings > Configure Snippets | `configure-snippets` |  |
| Settings > Theme… | `choose-theme` |  |
| Settings > Icon Theme… | `choose-icon-theme` |  |
| Extensions > Show Extensions | `extensions` |  |
| Extensions > Install Extension from Folder… | `install-extension` |  |
| Extensions > Browse Registry… | `browse-extensions` |  |
| Extensions > Check for Updates | `check-extension-updates` |  |
| Extensions > Update Extension | `update-extension` |  |
| Extensions > Turn Extension Off or On | `toggle-extension` |  |
| Extensions > Reload Extensions | `reload-extensions` |  |
| Extensions > (commands of extensions) | `ext:...` | |
| Hide Wye | (system) | `cmd-h` |
| Hide Others | (system) | `alt-cmd-h` |
| Show All | (system) | |
| Quit Wye | `quit` | `cmd-q` |

### File

| Item | Action | Key on macOS |
| --- | --- | --- |
| New File | `new-file` | `cmd-n` |
| New Window | `new-window` | `cmd-shift-n` |
| New Window on This Project | `new-window-on-project` |  |
| Open File… | `open-file` | `cmd-o` |
| Open Folder… | `open-folder` | `alt-cmd-o` |
| Open Folder in New Window… | `open-folder-in-new-window` |  |
| Open Remote Project… | `open-remote-project` |  |
| Add Folder to Project… | `add-folder-to-project` |  |
| Open Recent > (a recent folder) | `open-project:PATH` | |
| Open Recent in New Window… | `open-recent-in-new-window` |  |
| Save | `save` | `cmd-s` |
| Save As… | `save-as` | `cmd-shift-s` |
| Save All | `save-all` | `alt-cmd-s` |
| Reopen with Encoding… | `reopen-with-encoding` |  |
| Save with Encoding… | `save-with-encoding` |  |
| Open in Hex Editor | `open-in-hex-editor` |  |
| Local History > Show Local History… | `local-history` |  |
| Local History > Restore Deleted File… | `local-history-restore-deleted` |  |
| Local History > Put Label… | `local-history-put-label` |  |
| Compare > Compare Files… | `compare-files` |  |
| Compare > Compare Active File with… | `compare-with-file` |  |
| Compare > Compare with Saved | `compare-with-saved` |  |
| Compare > Compare with Clipboard | `compare-with-clipboard` |  |
| Compare > Select for Compare | `compare-select` |  |
| Compare > Compare with Selected | `compare-with-selected` |  |
| Compare > Next Change | `compare-next-change` | `f7` (in a comparison) |
| Compare > Previous Change | `compare-previous-change` | `shift-f7` (in a comparison) |
| Compare > Split or Unified | `compare-toggle-layout` |  |
| Compare > Ignore Whitespace | `compare-toggle-whitespace` |  |
| Compare > Swap Sides | `compare-swap` |  |
| Compare > Show All Lines | `compare-show-all` |  |
| Compare > Copy as Patch | `compare-copy-patch` |  |
| Compare > Open File | `compare-open-file` | `alt-enter` (in a comparison) |
| Share Project… | `collab-share-project` |  |
| Join… | `collab-join` |  |
| Copy Invitation | `collab-copy-invitation` |  |
| Stop Sharing or Leave | `collab-leave` |  |
| Close Tab | `close-tab` | `cmd-w` |
| Close Other Tabs | `close-other-tabs` |  |
| Close All Tabs | `close-all-tabs` |  |

### Edit

| Item | Action | Key on macOS |
| --- | --- | --- |
| Undo | `undo` | `cmd-z` |
| Redo | `redo` | `cmd-shift-z` |
| Soft Undo | `soft-undo` | `cmd-u` |
| Soft Redo | `soft-redo` | `cmd-shift-u` |
| Cut | `cut` | `cmd-x` |
| Copy | `copy` | `cmd-c` |
| Paste | `paste` | `cmd-v` |
| Find | `find` | `cmd-f` |
| Replace | `replace` | `alt-cmd-f` |
| Find in Project | `find-in-project` | `cmd-shift-f` |
| Replace in Project | `replace-in-project` | `cmd-shift-h` |
| Find Next | `find-next` | `cmd-g` |
| Find Previous | `find-previous` | `shift-enter` |
| Toggle Comment | `toggle-comment` | `cmd-/` |
| Toggle Block Comment | `toggle-block-comment` | `alt-cmd-/` |
| Lines > Move Line Up | `move-line-up` | `ctrl-cmd-up` |
| Lines > Move Line Down | `move-line-down` | `ctrl-cmd-down` |
| Lines > Duplicate Line Up | `duplicate-line-up` | `alt-shift-up` |
| Lines > Duplicate Line Down | `duplicate-line-down` | `alt-shift-down` |
| Lines > Delete Line | `delete-line` | `cmd-shift-k` |
| Lines > Join Lines | `join-lines` | `ctrl-j` |
| Lines > Wrap Paragraph | `wrap-paragraph` | `alt-q` |
| Lines > Insert Line Above | `insert-line-above` | `cmd-shift-enter` |
| Lines > Insert Line Below | `insert-line-below` | `cmd-enter` |
| Lines > Sort Lines | `sort-lines` |  |
| Lines > Sort Lines, Ignoring Case | `sort-lines-case-insensitive` |  |
| Lines > Reverse Lines | `reverse-lines` |  |
| Lines > Remove Duplicate Lines | `unique-lines` |  |
| Lines > Trim Trailing Whitespace | `trim-trailing-whitespace` |  |
| Transform > UPPERCASE | `convert-to-uppercase` | `cmd-k cmd-u` |
| Transform > lowercase | `convert-to-lowercase` | `cmd-k cmd-l` |
| Transform > Title Case | `convert-to-title-case` |  |
| Transform > snake_case | `convert-to-snake-case` |  |
| Transform > camelCase | `convert-to-camel-case` |  |
| Transform > kebab-case | `convert-to-kebab-case` |  |
| Transform > sWAP cASE | `swap-case` |  |
| Transform > Transpose | `transpose` | `ctrl-t` |
| Pick Color… | `pick-color` |  |
| Rename Symbol… | `rename` | `f2` |
| Format Document | `format-document` | `alt-shift-f` |
| Format Selection | `format-selection` |  |
| Code Actions… | `code-actions` | `cmd-.` |
| Code Lens… | `code-lens` |  |
| Refactor > Extract Method… | `extract-method` | `alt-cmd-m` |
| Refactor > Change Signature… | `change-signature` | `cmd-f6` |
| Refactor > Move… | `move-definition` | `f6` |
| Templates > Expand Template | `expand-template` | `tab` |
| Templates > Insert Template… | `insert-template` | `cmd-j` |
| Templates > Surround With… | `surround-with-template` | `alt-cmd-j` |
| Inline Assist… | `inline-assist` | `ctrl-enter` |
| Expand Emmet Abbreviation | `emmet-expand` |  |
| Spelling > Spelling Suggestions… | `spell-suggest` | `cmd-shift-;` |
| Spelling > Add to Dictionary | `spell-add-word` |  |
| Spelling > Add to Project Dictionary | `spell-add-word-to-project` |  |
| Spelling > Next Misspelling | `spell-next` | `cmd-;` |
| Spelling > Previous Misspelling | `spell-previous` |  |
| Spelling > Check Spelling | `toggle-spell-check` |  |
| Macros > Start or Stop Recording | `macro-toggle-recording` | `ctrl-q` |
| Macros > Play Back | `macro-play` | `ctrl-shift-q` |
| Macros > Save… | `macro-save` |  |
| Macros > Run… | `macro-run` |  |
| Modal Editing > Off | `modal-editing-off` |  |
| Modal Editing > Vim | `modal-editing-vim` |  |
| Modal Editing > Helix | `modal-editing-helix` |  |
| Modal Editing > Normal Mode | `modal-normal-mode` |  |
| Modal Editing > Insert Mode | `modal-insert-mode` |  |
| Edit Predictions > Accept | `prediction-accept` | `tab` |
| Edit Predictions > Accept Word | `prediction-accept-word` | `ctrl-cmd-right` |
| Edit Predictions > Accept Line | `prediction-accept-line` | `ctrl-cmd-down` |
| Edit Predictions > Dismiss | `prediction-dismiss` | `escape` |
| Edit Predictions > Predict Here | `prediction-show` |  |
| Edit Predictions > Turn On or Off | `prediction-toggle` |  |
| Edit Predictions > Choose Model… | `prediction-model` |  |
| Edit Predictions > Restart the Model's Server | `prediction-restart` |  |
| Edit Predictions > Show Statistics | `prediction-stats` |  |
| Edit Predictions > Delete Downloaded Models… | `prediction-delete-models` |  |
| Voice > Dictate | `voice-dictate` | `ctrl-alt-d` |
| Voice > Voice Command | `voice-command` | `ctrl-alt-c` |
| Voice > Stop and Transcribe | `voice-stop` | `enter` (while recording) |
| Voice > Cancel Recording | `voice-cancel` | `escape` (while recording) |
| Voice > Choose Microphone… | `voice-choose-microphone` |  |
| Voice > Choose Language… | `voice-choose-language` |  |
| Voice > Restart the Voice Server | `voice-restart` |  |
| Voice > Delete Downloaded Voice Models… | `voice-delete-models` |  |

### Selection

| Item | Action | Key on macOS |
| --- | --- | --- |
| Select All | `select-all` | `cmd-a` |
| Expand Selection | `select-larger-syntax-node` | `alt-up` |
| Shrink Selection | `select-smaller-syntax-node` | `alt-down` |
| Expand Selection To > Line | `expand-selection-to-line` | `cmd-l` |
| Expand Selection To > Brackets | `expand-selection-to-brackets` | `ctrl-shift-m` |
| Expand Selection To > Indentation | `expand-selection-to-indentation` |  |
| Expand Selection To > Tag | `expand-selection-to-tag` |  |
| Add Cursor Above | `add-cursor-above` | `alt-cmd-up` |
| Add Cursor Below | `add-cursor-below` | `alt-cmd-down` |
| Select Next Occurrence | `select-next-occurrence` | `cmd-d` |
| Skip Occurrence | `skip-occurrence` | `cmd-k cmd-d` |
| Select All Occurrences | `select-all-occurrences` | `cmd-shift-l` |
| Column Selection > Up | `select-column-up` | `alt-shift-cmd-up` |
| Column Selection > Down | `select-column-down` | `alt-shift-cmd-down` |
| Column Selection > Left | `select-column-left` | `alt-shift-cmd-left` |
| Column Selection > Right | `select-column-right` | `alt-shift-cmd-right` |

### View

| Item | Action | Key on macOS |
| --- | --- | --- |
| Zoom In | `font-bigger` | `cmd-=` |
| Zoom Out | `font-smaller` | `cmd--` |
| Reset Zoom | `font-reset` | `cmd-0` |
| Toggle Sidebar | `toggle-sidebar` | `cmd-b` |
| File Tree | `focus-file-tree` | `cmd-shift-e` |
| File Sizes in the Tree | `toggle-file-sizes` |  |
| Editor Layout > Split Right | `split-right` | `cmd-\` |
| Editor Layout > Split Down | `split-down` | `cmd-shift-\` |
| Editor Layout > Focus Next Pane | `focus-next-pane` | `cmd-k cmd-right` |
| Editor Layout > Pin or Unpin Tab | `pin-tab` |  |
| Editor Layout > Move Tab Left | `move-tab-left` | `ctrl-shift-pageup` |
| Editor Layout > Move Tab Right | `move-tab-right` | `ctrl-shift-pagedown` |
| Editor Layout > Move Tab to Next Pane | `move-tab-to-next-pane` |  |
| Editor Layout > Move Tab to New Window | `move-tab-to-new-window` |  |
| Preview | `markdown-preview` | `cmd-shift-v` |
| Preview to the Side | `markdown-preview-to-the-side` | `alt-cmd-v` |
| Spreadsheet > Next Sheet | `sheet-next` | `ctrl-pagedown` |
| Spreadsheet > Previous Sheet | `sheet-previous` | `ctrl-pageup` |
| Circuit Board > Other Side | `pcb-flip` |  |
| Circuit Board > Whole Board | `pcb-whole-board` |  |
| Circuit Board > Copper | `pcb-toggle-copper` |  |
| Circuit Board > Inner Layers | `pcb-toggle-inner-layers` |  |
| Circuit Board > Solder Mask | `pcb-toggle-mask` |  |
| Circuit Board > Silkscreen | `pcb-toggle-silkscreen` |  |
| Circuit Board > Paste | `pcb-toggle-paste` |  |
| Circuit Board > Outline | `pcb-toggle-outline` |  |
| Circuit Board > Holes | `pcb-toggle-holes` |  |
| Circuit Board > Drawings | `pcb-toggle-drawings` |  |
| 3D Model > Reset View | `mesh-reset-view` |  |
| 3D Model > Front | `mesh-view-front` |  |
| 3D Model > Back | `mesh-view-back` |  |
| 3D Model > Left | `mesh-view-left` |  |
| 3D Model > Right | `mesh-view-right` |  |
| 3D Model > Top | `mesh-view-top` |  |
| 3D Model > Bottom | `mesh-view-bottom` |  |
| Toggle Soft Wrap | `toggle-wrap` | `alt-z` |
| Toggle Minimap | `toggle-minimap` |  |
| Toggle Fold | `toggle-fold` | `alt-cmd-[` |
| Toggle Inlay Hints | `toggle-inlay-hints` |  |
| Toggle Keystrokes | `toggle-keystrokes` | `ctrl-alt-cmd-k` |
| Shortcut Hints | `toggle-shortcut-hints` | `ctrl-cmd-/` |
| Performance | `toggle-performance` |  |
| Telemetry | `toggle-telemetry` |  |
| Terminal Panel | `toggle-terminal` | `` ctrl-` `` |
| Outline Panel | `outline-panel` | `cmd-shift-b` |
| Git Panel | `git-panel` | `ctrl-shift-g` |
| Debugger Panel | `debugger-panel` |  |
| Collab Panel | `collab-panel` |  |
| Agent Panel | `agent-panel` | `cmd-shift-a` |
| Database Panel | `database-panel` | `cmd-shift-j` |
| Containers | `containers-show` |  |
| Podman | `podman-show` |  |
| Kubernetes | `kube-show` |  |
| Project Statistics | `project-statistics` |  |
| Review Changes | `git-project-diff` | `ctrl-shift-d` |
| Problems | `problems` | `cmd-shift-m` |
| Language Servers | `language-servers` |  |
| Change Language… | `choose-language` |  |
| Theme… | `choose-theme` |  |
| Icon Theme… | `choose-icon-theme` |  |
| Zen Mode | `toggle-zen-mode` | `ctrl-cmd-z` |
| Zoom Pane | `toggle-zoom` | `shift-escape` |
| Enter Full Screen | (system) | `ctrl-cmd-f` |
| Record Window | `record-window` |  |
| Record Tab | `record-tab` |  |
| Pause Recording | `record-pause` |  |
| Stop Recording | `record-stop` |  |

### Go

| Item | Action | Key on macOS |
| --- | --- | --- |
| Back | `go-back` | `ctrl--` |
| Forward | `go-forward` | `ctrl-shift--` |
| Command Palette… | `command-palette` | `cmd-shift-p` |
| Go to File… | `find-file` | `cmd-p` |
| Go to Symbol in Editor… | `go-to-symbol` | `cmd-shift-o` |
| Go to Symbol in Project… | `go-to-project-symbol` | `cmd-t` |
| Go to Line… | `go-to-line` | `ctrl-g` |
| Go to Definition | `go-to-definition` | `f12` |
| Go to Type Definition | `go-to-type-definition` |  |
| Go to Implementation | `go-to-implementation` | `cmd-f12` |
| Find All References | `find-references` | `shift-f12` |
| Show Callers | `show-incoming-calls` |  |
| Show Calls | `show-outgoing-calls` |  |
| Show Supertypes | `show-supertypes` |  |
| Show Subtypes | `show-subtypes` |  |
| Open Link | `open-link` |  |
| Next Problem | `next-problem` | `f8` |
| Previous Problem | `previous-problem` | `shift-f8` |
| Bookmarks > Toggle Bookmark | `bookmark-toggle` | `f3` |
| Bookmarks > Next Bookmark | `bookmark-next` | `alt-f3` |
| Bookmarks > Previous Bookmark | `bookmark-previous` | `alt-shift-f3` |
| Bookmarks > All Bookmarks… | `bookmark-list` | `cmd-f3` |
| Bookmarks > Clear Bookmarks in File | `bookmark-clear-file` |  |
| Bookmarks > Clear All Bookmarks | `bookmark-clear-all` |  |
| Go to Matching Bracket | `jump-to-bracket` | `cmd-m` |
| Next Tab | `next-tab` | `cmd-shift-]` |
| Previous Tab | `previous-tab` | `cmd-shift-[` |
| Switch Tab… | `tab-switcher` | `ctrl-tab` |

### Git

| Item | Action | Key on macOS |
| --- | --- | --- |
| Stage Change | `git-stage-hunk` | `cmd-y` |
| Stage Selected Lines | `git-stage-lines` |  |
| Unstage Change | `git-unstage-hunk` | `cmd-shift-y` |
| Unstage Selected Lines | `git-unstage-lines` |  |
| Revert Change | `git-revert-hunk` | `alt-cmd-z` |
| Show Change | `git-show-change` | `cmd-'` |
| Next Change | `git-next-change` | `f7` |
| Previous Change | `git-previous-change` | `shift-f7` |
| Merge Editor | `conflict-merge-editor` |  |
| Reset Result to Conflicts | `merge-reset-result` |  |
| Next Conflict | `conflict-next` |  |
| Previous Conflict | `conflict-previous` |  |
| Use Ours | `conflict-use-ours` |  |
| Use Theirs | `conflict-use-theirs` |  |
| Use Both | `conflict-use-both` |  |
| Use Base | `conflict-use-base` |  |
| Resolve Conflict with Agent | `conflict-resolve-with-agent` |  |
| Mark Resolved | `git-mark-resolved` |  |
| Continue Merge or Rebase | `git-continue` |  |
| Abort Merge or Rebase… | `git-abort` |  |
| Stage All | `git-stage-all` | `cmd-y` |
| Write Commit Message | `git-generate-message` |  |
| Commit | `git-commit` | `cmd-enter` |
| Amend Last Commit | `git-amend` |  |
| Switch Branch… | `git-switch-branch` |  |
| Merge Branch… | `git-merge-branch` |  |
| Rebase onto Branch… | `git-rebase-branch` |  |
| Interactive Rebase… | `git-rebase-interactive` |  |
| Start Rebase | `rebase-start` | `cmd-enter` (in the rebase list) |
| Stash Changes | `git-stash` |  |
| Pop Stash… | `git-stash-pop` |  |
| Apply Stash… | `git-stash-apply` |  |
| Drop Stash… | `git-stash-drop` |  |
| Show Blame Column | `git-toggle-blame` |  |
| Show Commit of Line | `git-show-line-commit` |  |
| Log | `git-log` |  |
| Show Commit | `git-log-show-commit` | `enter` (in the log) |
| Cherry-Pick Commit | `git-log-cherry-pick` |  |
| Copy Commit Hash | `git-log-copy-hash` |  |
| Search Log… | `git-log-search` |  |
| Compare Selected Commits | `git-log-compare` |  |
| History of Selected Lines | `git-line-history` |  |
| Pull Requests… | `hosting-pull-requests` |  |
| Submit Review… | `hosting-submit-review` |  |
| Comment on Pull Request… | `hosting-comment` |  |
| Refresh Pull Request | `hosting-refresh` |  |
| Checks… | `hosting-checks` |  |
| Open File of Log Line | `hosting-open-log-line` | `enter` (in a check's log) |
| Run Check Again… | `hosting-rerun-check` |  |
| Review Changes | `git-project-diff` | `ctrl-shift-d` |
| Review Against Default Branch | `review-open:merge-base` |  |
| Review Against… | `review-open` |  |
| Compare Branches | `review-compare` |  |
| Review Another Branch… | `review-choose-branch` |  |
| Compare with Another Branch… | `review-choose-base` |  |
| Review: Changes | `review-section-changes` |  |
| Review: Commits | `review-section-commits` |  |
| Review: Discussion | `review-section-discussion` |  |
| Review: Unreviewed Changes | `review-filter-unreviewed` |  |
| Review: Reviewed Changes | `review-filter-reviewed` |  |
| Review: All Changes | `review-filter-all` |  |
| Review: Show Unchanged Lines | `review-toggle-unchanged` |  |
| Review Guide | `review-guide` |  |
| Review Side by Side | `review-toggle-layout` |  |
| Next Unreviewed File | `review-next-unreviewed` |  |
| Export Review Comments | `review-export-comments` |  |
| Send Review Comments to Agent | `review-send-comments` |  |
| Talk with Agent About Review | `review-agent` |  |
| Ask Agent for a Review | `review-agent-review` |  |
| Ask Agent to Explain the Change | `review-agent-explain` |  |
| Fetch | `git-fetch` |  |
| Pull | `git-pull` |  |
| Pull with Rebase | `git-pull-rebase` |  |
| Pull with Merge | `git-pull-merge` |  |
| Push | `git-push` |  |
| Force Push… | `git-push-force` |  |

### Run

| Item | Action | Key on macOS |
| --- | --- | --- |
| Spawn Task… | `spawn-task` | `alt-shift-t` |
| Run Last Task Again | `run-last-task` | `alt-cmd-r` |
| Edit Project Tasks | `edit-tasks` |  |
| Run at Cursor | `run-at-cursor` | `ctrl-shift-r` |
| Run with Coverage at Cursor | `run-at-cursor-with-coverage` |  |
| Debug at Cursor | `debug-at-cursor` | `alt-f5` |
| Run Last Tests Again | `test-run-again` |  |
| Run Failed Tests Again | `test-run-failed` |  |
| Test Results… | `test-results` |  |
| Show Test Failures | `test-show-failures` |  |
| Coverage > Summary | `coverage-open-summary` |  |
| Coverage > Load Report… | `coverage-load` |  |
| Coverage > Clear | `coverage-clear` |  |
| Coverage > Show in Editor | `coverage-toggle` |  |
| Coverage > Next Uncovered Line | `coverage-next-uncovered` |  |
| Coverage > Previous Uncovered Line | `coverage-previous-uncovered` |  |
| Coverage > Show Line's Counts | `coverage-show-line` |  |
| Coverage > Filter Summary… | `coverage-filter` |  |
| Coverage > Export as LCOV… | `coverage-export` |  |
| Python Interpreter… | `python-choose-interpreter` |  |
| Create Python Environment | `python-create-environment` |  |
| Install Python Dependencies | `python-install-dependencies` |  |
| Install Python Package… | `python-install-package` |  |
| Python Packages | `python-show-packages` |  |
| Notebook > Run Cell | `notebook-run-cell` | `cmd-enter` (in a notebook) |
| Notebook > Run Cell and Advance | `notebook-run-cell-and-advance` | `shift-enter` (in a notebook) |
| Notebook > Run All Cells | `notebook-run-all-cells` |  |
| Notebook > Interrupt Kernel | `notebook-interrupt-kernel` | `escape` (while a cell asks for a line) |
| Notebook > Restart Kernel | `notebook-restart-kernel` |  |
| Notebook > Restart Kernel and Run All Cells | `notebook-restart-kernel-and-run-all` |  |
| Notebook > Shut Down Kernel | `notebook-shut-down-kernel` |  |
| Notebook > View as Table… | `notebook-view-as-table` |  |
| Notebook > Add Cell Above | `notebook-add-cell-above` | `a` (in a notebook) |
| Notebook > Add Cell Below | `notebook-add-cell-below` | `b` (in a notebook) |
| Notebook > Delete Cell | `notebook-delete-cell` | `delete` (in a notebook) |
| Notebook > Move Cell Up | `notebook-move-cell-up` | `alt-up` (in a notebook) |
| Notebook > Move Cell Down | `notebook-move-cell-down` | `alt-down` (in a notebook) |
| Notebook > Change Cell to Code | `notebook-cell-to-code` | `y` (in a notebook) |
| Notebook > Change Cell to Markdown | `notebook-cell-to-markdown` | `m` (in a notebook) |
| Notebook > Clear Outputs | `notebook-clear-outputs` |  |
| Notebook > Clear All Outputs | `notebook-clear-all-outputs` |  |
| Notebook > Show Notebook as JSON | `notebook-toggle-raw` |  |
| Run Python Cell | `python-run-cell` | `cmd-enter` (in a Python file with cells) |
| Run Python Cell and Advance | `python-run-cell-and-advance` | `shift-enter` (in a Python file with cells) |
| Run All Python Cells | `python-run-all-cells` |  |
| Restart Python Console | `python-restart-console` |  |
| Start Debugging | `debug-start` | `f5` |
| Continue | `debug-continue` |  |
| Pause | `debug-pause` |  |
| Stop Debugging | `debug-stop` | `shift-f5` |
| Restart Debugging | `debug-restart` |  |
| Step Over | `debug-step-over` | `f10` |
| Step Into | `debug-step-into` | `f11` |
| Step Out | `debug-step-out` | `shift-f11` |
| Run to Cursor | `debug-run-to-cursor` |  |
| Step by Instruction | `debug-instruction-steps` |  |
| Show Disassembly | `debug-disassembly` |  |
| Toggle Breakpoint | `debug-toggle-breakpoint` | `f9` |
| Edit Breakpoint… | `debug-edit-breakpoint` | `shift-f9` |
| Add Logpoint… | `debug-add-logpoint` |  |
| Add Function Breakpoint… | `debug-add-function-breakpoint` |  |
| Clear All Breakpoints | `debug-clear-breakpoints` |  |
| Add Watch… | `debug-add-watch` |  |
| Set Value… | `debug-set-value` |  |
| Break When Value Changes | `debug-break-on-value-change` |  |
| View Variable as Table | `debug-view-as-table` |  |
| Edit Debug Configurations | `debug-edit-configurations` |  |
| Send HTTP Request | `http-send-request` | `cmd-enter` (in a request file) |
| Stop HTTP Request | `http-cancel-request` | `cmd-.` (in a request file) |
| HTTP Environment… | `http-choose-environment` |  |
| New Terminal | `new-terminal` | `cmd-t` |
| Open in Terminal | `open-in-terminal` |  |
| Serial Monitor… | `serial-monitor` |  |
| Flash Firmware… | `device-flash` |  |
| Stop Flashing | `device-flash-stop` |  |

### Agent

| Item | Action | Key on macOS |
| --- | --- | --- |
| Agent Panel | `agent-panel` | `cmd-shift-a` |
| New Thread | `agent-new-thread` |  |
| New Thread in Worktree… | `agent-new-worktree-thread` |  |
| Threads… | `agent-threads` |  |
| Search Threads… | `agent-search-threads` |  |
| Next Thread Needing You | `agent-next-attention` | `alt-cmd-a` |
| Rename Thread… | `agent-rename-thread` |  |
| Move Thread Left | `agent-move-thread-left` |  |
| Move Thread Right | `agent-move-thread-right` |  |
| Copy Thread | `agent-copy-thread` |  |
| Compact Thread | `agent-compact-thread` |  |
| Find in Thread… | `agent-find` |  |
| Pin or Unpin Message | `agent-pin-message` |  |
| Pinned Messages… | `agent-pinned-messages` |  |
| Close Thread | `agent-close-thread` |  |
| Delete Thread… | `agent-delete-thread` |  |
| Open Worktree in New Window | `agent-open-worktree` |  |
| Review Thread's Branch | `agent-review-worktree` |  |
| Take Thread's Work… | `agent-take-work` |  |
| Permission Mode… | `agent-permission-mode` |  |
| Plan Mode On/Off | `agent-toggle-plan-mode` | `shift-tab` (in the message box) |
| Comment on Plan… | `agent-plan-comment` |  |
| Revise Plan | `agent-plan-revise` |  |
| Proceed with Plan | `agent-plan-proceed` |  |
| Proceed with Plan in Threads | `agent-plan-proceed-in-threads` |  |
| Open Plan | `agent-plan-open` |  |
| Follow Agent On/Off | `agent-follow` |  |
| Undo Agent Change | `agent-undo-change` |  |
| Restore Checkpoint | `agent-restore-checkpoint` |  |
| Profile… | `agent-profile` |  |
| Reasoning Effort… | `agent-reasoning` |  |
| Let Agents Run Commands Here… | `agent-trust-folder` |  |
| Site Rules… | `agent-web-rules` |  |
| Show Browser | `agent-browser-show` |  |
| Take Over Browser / Hand Back | `agent-browser-take-over` |  |
| Screenshot of Browser | `agent-browser-screenshot` |  |
| Record Browser / Stop | `agent-browser-record` |  |
| Close Browser | `agent-browser-close` |  |
| Sign In to Agent… | `agent-sign-in` |  |
| MCP Servers… | `mcp-servers` |  |
| Sign Out of MCP Server… | `mcp-sign-out` |  |
| Mention… | `agent-mention` | `@` (in the message box) |
| Slash Command… | `agent-slash-command` | `/` (first in the message box) |
| Rules Library… | `agent-rules-library` |  |
| New Rule… | `agent-new-rule` |  |
| Default Rule On/Off | `agent-toggle-default-rule` |  |
| Talk About Review | `review-agent` |  |
| Ask for a Review | `review-agent-review` |  |
| Explain the Change | `review-agent-explain` |  |
| Review Agent Changes | `agent-review-changes` |  |
| Accept All Changes | `agent-accept-all` |  |
| Reject All Changes | `agent-reject-all` |  |

See [Agent threads](agent-threads.md).

### Database

| Item | Action | Key on macOS |
| --- | --- | --- |
| Database Panel | `database-panel` | `cmd-shift-j` |
| New Data Source… | `db-add-source` |  |
| Run Statement | `db-run` | `cmd-enter` |
| Explain Plan | `db-explain` | `cmd-shift-enter` |
| Explain Analyze | `db-explain-analyze` | `cmd-alt-enter` |
| Stop | `db-stop` | `cmd-.` |
| Choose Data Source… | `db-choose-source` |  |
| Choose Schema… | `db-choose-schema` |  |
| History… | `db-history` |  |
| Connect | `db-connect` |  |
| Disconnect | `db-disconnect` |  |
| Refresh | `db-refresh` |  |
| New Query Console | `db-new-console` |  |
| Open Table | `db-open-table` |  |
| Show DDL | `db-show-ddl` |  |
| Properties | `db-properties` |  |
| Export Data… | `grid-export` |  |
| Import Data… | `grid-import` |  |
| Edit Cell | `grid-edit-cell` | `f2` (in a grid) |
| Set NULL | `grid-set-null` | `cmd-alt-n` (in a grid) |
| Add Row | `grid-add-row` | `cmd-n` (in a grid) |
| Duplicate Row | `grid-duplicate-row` | `cmd-d` (in a grid) |
| Delete Rows | `grid-delete-rows` | `cmd-backspace` (in a grid) |
| Revert Changes | `grid-revert-changes` | `cmd-alt-z` (in a grid) |
| Submit Changes… | `grid-submit-changes` | `cmd-enter` (in a grid) |
| Compare Plan with Baseline | `db-plan-compare` |  |
| Keep Plan as Baseline | `db-plan-keep-baseline` |  |
| Output | `db-output` |  |

### Containers

See [Containers](containers.md) and [Podman](podman.md). The items act on the tab in front, the
Containers tab or the Podman tab (the one used last when neither is). The container items act
on the selected card, or on the detail tab when it has the keyboard; the Compose items on the
chosen box, or the selected card's project.

| Item | Action | Key on macOS |
| --- | --- | --- |
| Show Containers | `containers-show` |  |
| Show Podman | `podman-show` |  |
| Choose Projects… | `containers-choose-projects` |  |
| Refresh | `containers-refresh` | `cmd-r` (in the tab) |
| Fit | `containers-fit` | `cmd-0` (in the tab) |
| Zoom In | `containers-zoom-in` | `cmd-=` (in the tab) |
| Zoom Out | `containers-zoom-out` | `cmd--` (in the tab) |
| Lock Layout | `containers-lock` |  |
| Reset Layout | `containers-reset-layout` |  |
| Start | `container-start` |  |
| Stop | `container-stop` |  |
| Restart | `container-restart` |  |
| Recreate | `container-recreate` |  |
| Rebuild | `container-rebuild` |  |
| Remove… | `container-remove` |  |
| Show Logs | `container-logs` |  |
| Open Shell | `container-shell` |  |
| Open Port in Browser | `container-open-port` |  |
| Open Compose File | `container-open-compose-file` |  |
| Copy Name | `container-copy-name` |  |
| Copy ID | `container-copy-id` |  |
| Detail > Info, Stats, Env, Config | `container-info`, `container-stats`, `container-env`, `container-config` |  |
| Compose Up | `compose-up` |  |
| Compose Restart | `compose-restart` |  |
| Compose Pull | `compose-pull` |  |
| Compose Down… | `compose-down` |  |

### Kubernetes

See [Kubernetes](kubernetes.md). The object items act on the selected card.

| Item | Action | Key on macOS |
| --- | --- | --- |
| Show Kubernetes | `kube-show` |  |
| Choose Context… | `kube-choose-context` |  |
| Refresh | `kube-refresh` | `cmd-r` (in the tab) |
| Fit | `kube-fit` | `cmd-0` (in the tab) |
| Zoom In | `kube-zoom-in` | `cmd-=` (in the tab) |
| Zoom Out | `kube-zoom-out` | `cmd--` (in the tab) |
| Show Detail | `kube-open` | `enter` (in the tab) |
| Show Logs | `kube-logs` | `cmd-l` (in the tab) |
| Describe | `kube-describe` |  |
| Show YAML | `kube-yaml` |  |
| Copy Name | `kube-copy-name` |  |
| Detail > Info, Pods, Events | `kube-info`, `kube-pods`, `kube-events` |  |

### Window

| Item | Action | Key on macOS |
| --- | --- | --- |
| Minimize | `minimize-window` | |
| Zoom | (system) | |
| Cycle Windows | `cycle-windows` | `` cmd-` `` |
| Move Tab to New Window | `move-tab-to-new-window` |  |
| Close Window | `close-window` | `cmd-shift-w` |
| Bring All to Front | `bring-all-to-front` | |
| (a window: its project and active file) | `focus-window:N` | |

The menu bar is the process's, not a window's: it acts on the window in front, and the list
at the end of this menu names every window, with a check mark on that one. With no window
open (macOS), New Window, Open File…, Open Folder…, Open Recent and Quit still work.

### Help

| Item | Action | Key on macOS |
| --- | --- | --- |
| Show All Commands… | `command-palette` | `cmd-shift-p` |
| Accessibility Help | `accessibility-help` | `alt-f1` |
| Accessibility > Focus Next Region | `focus-next-region` | `alt-f6` |
| Accessibility > Focus Previous Region | `focus-previous-region` | `alt-shift-f6` |
| Accessibility > Focus Next Control | `focus-next-control` | `alt-f7` |
| Accessibility > Focus Previous Control | `focus-previous-control` | `alt-shift-f7` |
| Accessibility > Tab Moves Focus | `toggle-tab-moves-focus` | `ctrl-m` |
| Accessibility > Context Menu | `context-menu` | `shift-f10` |
| Accessibility > Read as Text | `read-as-text` | `alt-f2` |
| Accessibility > Where Is the Focus | `accessibility-where` |  |
| Trust This Folder… | `trust-folder` |  |
| Restart Language Servers | `restart-language-servers` |  |


## Context menus

A right click opens a menu about what is under the pointer. Up and Down (or Ctrl+P and Ctrl+N)
move, Enter chooses, Escape or any other key closes it. Greyed-out items cannot run right now.
In a text file, a right click outside the selection first moves the cursor there, so the
commands are about what was clicked.

| Where you click | The menu holds |
| --- | --- |
| A text file | Read as Text, Open File at This Line, Go to Definition, Go to Type Definition, Go to Implementation, Find All References, Show Callers, Show Supertypes; Pick Color…, Rename Symbol…, Format Document, Format Selection, Code Actions…, Code Lens…, Extract Method…, Change Signature…, Move…, Surround With…, Inline Assist…; Show Change, Stage Change, Stage Selected Lines, Unstage Selected Lines, Revert Change; Toggle Breakpoint, Edit Breakpoint…, Add Logpoint…, Run to Cursor, Toggle Bookmark, Run This Line's Test or Program, Run This Line's Test with Coverage, Debug This Line's Test or Program; Add to Agent Thread; Toggle Comment, Select All Occurrences, UPPERCASE, lowercase; Cut, Copy, Paste; Preview, Copy Path, Reveal in Finder (Reveal in File Manager outside macOS), Open in Terminal, Reveal in File Tree |
| A ▶ in the gutter (the click also moves the cursor to its line) | Run, Run with Coverage, Debug |
| A misspelled word in a text file | Spelling Suggestions…, Add to Dictionary, Add to Project Dictionary, then the menu of a text file |
| A merge conflict in a text file | Use Ours, Use Theirs, Use Both, Use Base, Resolve Conflict with Agent, then the menu of a text file |
| The Git Log | Show Commit, Cherry-Pick Commit, Copy Commit Hash, Compare Selected Commits, Search Log…, Rebase Interactively from Here, then the menu of a text file |
| The list of an interactive rebase | Pick, Reword, Edit, Squash into Previous, Fixup into Previous, Drop; Move Up, Move Down; Start Rebase, then the menu of a text file |
| The log of a check | Open File of Log Line, Run Check Again…, Checks…, then the menu of a text file |
| A SQL file or console | Run Statement, Explain Plan, Explain Analyze, Stop, Choose Data Source…, Choose Schema…, History…, then the menu of a text file |
| A request file (`.http`, `.rest`) | Send Request, Stop Request, Environment…, then the menu of a text file |
| A Python file | Run Cell, Run Cell and Advance, Run All Cells, Restart Python Console, then the menu of a text file |
| The list of Python packages | Upgrade, Uninstall…, Install Package…; Copy, Copy as CSV, Select All; Refresh |
| A notebook | Run Cell, Run Cell and Advance, Run All Cells, Interrupt Kernel, Restart Kernel, View as Table…; Add Cell Above, Add Cell Below, Delete Cell, Move Cell Up, Move Cell Down; Change Cell to Code, Change Cell to Markdown; Clear Outputs, Clear All Outputs; Copy, Paste; Show Notebook as JSON |
| A variable in the debugger's panel | Set Value…, Break When Value Changes, View as Table; Add Watch…, Debug Console |
| A breakpoint in the debugger's panel | Edit Breakpoint…, Remove; Add Watch…, Add Function Breakpoint…, Clear All Breakpoints; Show Disassembly, Debug Console, Edit Debug Configurations |
| A review | Comment on These Lines, Explain with Agent, Ask Agent About This, Review with Agent, Next Comment, Reply to Comment, Resolve or Reopen Comment, Delete Comment, Accept Proposal, Discuss Proposal, Dismiss Proposal, Show What Is Folded Here, Mark Step Reviewed, Mark Change Reviewed, Mark File Reviewed, Fold File; Open File, Copy Path, File History, Preview File, Stage File, Revert File…; Review Another Branch…, Compare with Another Branch…, Unreviewed Changes, Reviewed Changes, All Changes, Show or Hide Unchanged Lines, Commits, Discussion, Unified Layout, Split Layout, Collapse All Files, Expand All Files, Next Unreviewed File; Copy, Export Comments, Send Comments to Agent, Refresh |
| A comparison | Next Change, Previous Change; Split or Unified, Ignore Whitespace, Swap Sides, Show All Lines; Copy, Copy as Patch, Open File |
| A table or query result | Copy, Copy as CSV, Copy as JSON, Copy as INSERT, Select All, Export Data…, Import Data…; View Value, Edit Cell, Set NULL, Add Row, Duplicate Row, Delete Rows, Revert Changes, Submit Changes…; Refresh, Count Rows, Fetch All Rows, Filter (WHERE), Order By, Stop; Pin Result |
| A query plan | Copy Plan, Open as Text; Compare with Baseline, Keep as Baseline, Stop; Pin Plan |
| A spreadsheet's table | Copy, Copy as CSV, Copy as JSON, Select All, View Value, Export Data…; Next Sheet, Previous Sheet, Refresh; Copy Path, Reveal in Finder or File Manager, Reveal in File Tree |
| A CSV file's table | Edit CSV; Copy, Copy as CSV, Copy as JSON, Select All, View Value, Export Data…; Copy Path, Reveal in Finder or File Manager, Reveal in File Tree |
| A container's card, or its detail | Start, Stop, Restart, Recreate, Rebuild; Show Logs, Open Shell, Open Port in Browser, Open Compose File; Copy Name, Copy ID; Remove… |
| A Compose project's box | Up, Restart, Pull, Down…; Open Compose File, Fit Project, Reset Layout |
| The Containers canvas | Fit, Zoom In, Zoom Out, Lock Layout, Reset Layout; Choose Projects…, Refresh |
| A Kubernetes card, or its detail | Show Detail, Show Logs, Describe, Show YAML; Copy Name |
| The Kubernetes canvas | Fit, Zoom In, Zoom Out; Choose Context…, Refresh |
| The Statistics tab | Refresh, Include Ignored Files, Up One Folder |
| The Browser tab of an agent | Take Over / Hand Back, Screenshot, Record / Stop, Close Browser, Site Rules… |
| A hex tab (the click also moves the cursor to the byte) | Undo, Redo; Go to Offset…, Switch Column; Save |
| The Settings tab | Search Settings, Reset to Default, Edit in settings.json, Settings of a Language… |
| A terminal, or a terminal's tab | Copy, Paste, Find, Clear, Inline Assist…; New Terminal, Rename…, Close |
| A Markdown preview | Edit Markdown; Copy, Select All; Copy Path, Reveal in Finder, Open in Terminal, Reveal in File Tree |
| A receipt's preview (`.rel`) | Edit Text; Copy, Select All; Copy Path, Reveal in Finder, Open in Terminal, Reveal in File Tree |
| An SVG picture | Edit SVG; Zoom In, Zoom Out, Actual Size, Fit to View; Copy Path, Reveal in Finder, Open in Terminal, Reveal in File Tree |
| A circuit board | Edit Text; Zoom In, Zoom Out, Actual Size, Fit to View; Other Side, Whole Board; Copper, Inner Layers, Solder Mask, Silkscreen, Paste, Outline, Holes, Drawings; Copy Path, Reveal in Finder, Reveal in File Tree |
| A 3D model | Edit Text (a file in the text form); Zoom In, Zoom Out, Fit to View; Reset View, Front, Back, Left, Right, Top, Bottom; Copy Path, Reveal in Finder, Reveal in File Tree |
| An image | Zoom In, Zoom Out, Actual Size, Fit to View; Copy Path, Reveal in Finder, Open in Terminal, Reveal in File Tree |
| A tab | Close, Close Others, Close to the Right, Close All; Copy Path, Copy Relative Path; Reveal in Finder, Open in Terminal, Reveal in File Tree, Show Local History…, Open in Hex Editor; Compare with Saved, Compare with Clipboard, Compare with…, Select for Compare, Compare with Selected; Pin or Unpin Tab, Move Tab Left, Move Tab Right, Move Tab to Next Pane, Move Tab to New Window; Split Right, Split Down, Zoom Pane; Record Tab |
| The file tree | New File…, New Folder…; Find in Folder…, Folder Statistics, Reveal in Finder, Open in Terminal, Add to Agent Thread, Open in Hex Editor; Copy Path, Copy Relative Path; Restore File, Add to .gitignore, View History, Show Local History…, Restore Deleted File…; Select for Compare, Compare with Selected, Compare Selected Files; Add Folder to Project…, Remove Folder from Project; Show or Hide File Sizes; Cut, Copy, Paste, Duplicate; Rename…, Move to Trash |
| The Debugger, Collab, Agent, Database or Extensions panel | A menu of that panel; see [Debugger](debugger.md), [Collaboration](collaboration.md), [AI agent](ai-agent.md), [Data sources](data-sources.md), [Extensions](extensions.md) |
| The Outline panel | No menu |

In the file tree, a right click below the last row makes the menu about the project folder
itself. With no project open, the tree has no menu.

Each item runs the action of the same name in the table below: Open File at This Line is
`open-excerpt`, Restore File is `git-restore-file`, Pin Result is `pin-tab`, and so on.

## Every action

The default keys are those of the built-in keymap; "(macOS)" and "(not macOS)" mark keys that
exist on one side only. A key may apply in one context only (see [Keymap](keymap.md)). The menu
is where the action is in the menu bar, when it is there.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `about` |  | Wye > About Wye | Shows the About window: version and build, and what the files Wye can do without take |
| `accept-inline-completion` | `tab` |  | Accepts the inline completion shown as grey text |
| `accessibility-help` | `alt-f1` | Help > Accessibility Help | Opens a text that says where the focus is and the keys that apply there |
| `accessibility-where` |  | Help > Accessibility > Where Is the Focus | Says what has the keyboard, for a screen reader |
| `add-cursor-above` | `alt-cmd-up` | Selection > Add Cursor Above | Adds a cursor on the line above |
| `add-cursor-below` | `alt-cmd-down` | Selection > Add Cursor Below | Adds a cursor on the line below |
| `add-folder-to-project` |  | File > Add Folder to Project… | Adds another folder to the project (asks which) |
| `agent-accept-all` |  | Agent > Accept All Changes | Accepts every change the agent proposed |
| `agent-accept-change` | `alt-cmd-y` |  | Accepts the agent's proposed change at the cursor |
| `agent-add-file` |  |  | Adds a file to the agent thread (asks which) |
| `agent-add-selection` |  |  | Adds the selection to the agent thread |
| `agent-add-tree-file` |  |  | Adds the file selected in the file tree to the agent thread |
| `agent-browser-close` |  | Agent > Close Browser; the Browser tab's context menu | Ends the browser of the thread shown; its profile stays. See [The agent on the web](agent-browser.md) |
| `agent-browser-record` |  | Agent > Record Browser / Stop; the Browser tab's context menu | Starts recording the browser of the thread shown, or stops and writes the video |
| `agent-browser-screenshot` |  | Agent > Screenshot of Browser; the Browser tab's context menu | Writes a picture of the page to the thread's `screenshots` folder |
| `agent-browser-show` |  | Agent > Show Browser | Opens the Browser tab on the browser of the thread shown |
| `agent-browser-take-over` |  | Agent > Take Over Browser / Hand Back; the Browser tab's context menu | Gives the page to you, or back to the agent |
| `agent-choose-model` |  |  | Chooses the agent's model |
| `agent-close-thread` |  | Agent > Close Thread | Closes the current agent thread; it is kept and can be opened again |
| `agent-compact-thread` |  | Agent > Compact Thread | Has Wye Agent's model write a summary of the thread shown, which it is sent from then on in place of the messages before it |
| `agent-copy` | `cmd-c` |  | Copies the selected text of the agent's conversation, or of its message box |
| `agent-copy-code` |  |  | Copies the code of a block of the agent's conversation: the one the context menu was opened on, else the last of the agent's last answer |
| `agent-copy-message` |  |  | Copies one message of the agent's conversation, or its last answer |
| `agent-copy-thread` |  | Agent > Copy Thread | Copies the whole agent thread as Markdown |
| `agent-delete-thread` |  | Agent > Delete Thread… | Deletes the current agent thread, after asking |
| `agent-edit-cancel` | `escape` |  | Stops editing a message sent to the agent; otherwise does what `cancel` does |
| `agent-edit-message` |  |  | Puts a message sent to the agent back into its field, to send it again in its place |
| `agent-find` |  | Agent > Find in Thread… | Opens the find bar on the conversation of the thread shown, as `find` does from the Agent panel |
| `agent-follow` |  | Agent > Follow Agent On/Off | Turns following the agent on or off: the editors go to the files the thread shown reads and writes, until you do something in them |
| `agent-mention` | `@` (in the message box) | Agent > Mention… | Lists files, symbols, threads and rules to add to the next message; an address typed there is fetched |
| `agent-mention-rule` |  |  | The mentions list, at its Rules tab |
| `agent-mention-symbol` |  |  | The mentions list, at its Symbols tab |
| `agent-mention-thread` |  |  | The mentions list, at its Threads tab |
| `agent-move-thread-left` |  | Agent > Move Thread Left | Moves the tab of the agent thread shown one place to the left |
| `agent-move-thread-right` |  | Agent > Move Thread Right | Moves the tab of the agent thread shown one place to the right |
| `agent-new-rule` |  | Agent > New Rule… | Makes a rule of your rules library (asks its name) and opens it |
| `agent-new-thread` |  | Agent > New Thread | Starts a new agent thread |
| `agent-new-worktree-thread` |  | Agent > New Thread in Worktree… | Starts an agent thread in a git worktree of its own (asks its name) |
| `agent-next-attention` | `alt-cmd-a` | Agent > Next Thread Needing You | Shows the next agent thread that asks, failed or finished |
| `agent-next-thread` |  |  | Switches to the next agent thread |
| `agent-open-attachment` |  |  | Goes to the file the last attachment of the agent's next message is of, its lines selected |
| `agent-open-image` |  |  | Opens a picture of the agent's conversation in a tab: the one the context menu was opened on, else the last one |
| `agent-open-worktree` |  | Agent > Open Worktree in New Window | Starts another Wye on the thread's worktree, or on the one its agent made; also a click on the branch under the message box |
| `agent-options` |  |  | Lists the options of the external agent in use, to change one |
| `agent-panel` | `cmd-shift-a` | View > Agent Panel, Agent > Agent Panel | Shows or focuses the Agent panel |
| `agent-paste-as-text` |  |  | Pastes the clipboard in the agent's message field as text, also when it is lines copied from a file |
| `agent-permission-mode` |  | Agent > Permission Mode… | Chooses whether the thread's commands are asked, run confined, or not run (plan mode) |
| `agent-pin-message` |  | Agent > Pin or Unpin Message | Pins a message of the agent's conversation, or unpins it: the one under the context menu, else the thread's last answer |
| `agent-pinned-messages` |  | Agent > Pinned Messages… | Lists the pinned messages of the thread shown; shows the one chosen |
| `agent-plan-comment` |  | Agent > Comment on Plan… | Asks which step of the thread's plan, or the whole plan, then the comment |
| `agent-plan-open` |  | Agent > Open Plan | Opens the thread's plan in a read-only tab, read as Markdown |
| `agent-plan-proceed` |  | Agent > Proceed with Plan | Leaves plan mode and has the agent carry the plan out, with the comments not sent |
| `agent-plan-proceed-in-threads` |  | Agent > Proceed with Plan in Threads | The same, asking the agent to give the independent steps to delegated threads |
| `agent-plan-revise` |  | Agent > Revise Plan | Sends the comments back: the agent writes a new version of the plan |
| `agent-profile` |  | Agent > Profile… | Chooses the profile of Wye Agent, the tools it is offered, for this run |
| `agent-queue-clear` |  |  | Throws away every queued message of the agent thread |
| `agent-queue-edit` |  |  | Puts the last queued message back into the agent's field |
| `agent-queue-remove` |  |  | Takes the last queued message out of the agent's queue |
| `agent-queue-send-now` | `cmd-enter` |  | Stops the agent's turn and sends the first queued message |
| `agent-reasoning` |  | Agent > Reasoning Effort… | Chooses how hard Wye Agent thinks, from the thread's next request, until the settings change |
| `agent-reject-all` |  | Agent > Reject All Changes | Rejects every change the agent proposed |
| `agent-reject-change` | `alt-cmd-n` |  | Rejects the agent's proposed change at the cursor |
| `agent-remove-attachment` |  |  | Removes the last attachment from the next message to the agent |
| `agent-rename-thread` |  | Agent > Rename Thread… | Renames the current agent thread |
| `agent-restore-checkpoint` |  | Agent > Restore Checkpoint | Puts the files the agent changed back as they were before a message of yours (the one the panel's menu was opened on, else the last) |
| `agent-review-changes` |  | Agent > Review Agent Changes | Opens the agent's proposed changes for review |
| `agent-review-worktree` |  | Agent > Review Thread's Branch | Commits what the thread left in its worktree and reviews its branch since its base, in this window |
| `agent-rules-library` |  | Agent > Rules Library… | Lists your rules to edit one, or makes one of the name typed |
| `agent-search-threads` |  | Agent > Search Threads… | Searches the messages of every thread, open and closed; opens the thread of the message chosen, at that message |
| `agent-send` | `enter` |  | Sends the message to the agent, or queues it while the agent works |
| `agent-sign-in` |  | Agent > Sign In to Agent… | Asks how to sign in to the external agent in use, with the ways it offers |
| `agent-slash-command` | `/` (first in the message box) | Agent > Slash Command… | Lists the slash commands that add something to the next message |
| `agent-stop` | `ctrl-c` |  | Stops the agent |
| `agent-take-work` |  | Agent > Take Thread's Work… | Commits what the thread left in its worktree, then merges or squashes its branch into the project's, or pushes it and opens a pull request |
| `agent-threads` |  | Agent > Threads… | Lists the open and closed agent threads; opens the one chosen |
| `agent-toggle-default-rule` |  | Agent > Default Rule On/Off | Makes the rule in front a default rule, sent with every message, or not |
| `agent-toggle-plan-mode` | `shift-tab` | Agent > Plan Mode On/Off | Turns plan mode on or off for the thread shown |
| `agent-trust-folder` |  | Agent > Let Agents Run Commands Here… | Trusts the project's folder, after asking: agents may run commands |
| `agent-undo-change` |  | Agent > Undo Agent Change | Takes back the last change of the agent's model, option or permission mode, while nothing was said after it |
| `agent-web-rules` |  | Agent > Site Rules…; the Browser tab's context menu | Lists the site rules of the agent's web tools; choosing one removes it |
| `bookmark-clear-all` |  | Go > Bookmarks > Clear All Bookmarks | Removes every bookmark of the project |
| `bookmark-clear-file` |  | Go > Bookmarks > Clear Bookmarks in File | Removes the bookmarks of the active file |
| `bookmark-list` | `cmd-f3` | Go > Bookmarks > All Bookmarks… | Lists every bookmark of the project, and goes to the one chosen |
| `bookmark-next` | `alt-f3` | Go > Bookmarks > Next Bookmark | Goes to the next bookmark, in this file and then in the next ones |
| `bookmark-previous` | `alt-shift-f3` | Go > Bookmarks > Previous Bookmark | Goes to the previous bookmark |
| `bookmark-toggle` | `f3` | Go > Bookmarks > Toggle Bookmark | Sets a bookmark on the cursor's line, or removes it |
| `bring-all-to-front` |  | Window > Bring All to Front | Puts every window of Wye above the other programs' |
| `browse-extensions` |  | Wye > Extensions > Browse Registry… | Installs an extension from the registry (asks which) |
| `cancel` | `escape` |  | Closes what is open (menu, picker, find bar, panel focus) or drops extra cursors |
| `change-signature` | `cmd-f6` | Edit > Refactor > Change Signature…; editor context menu | Changes the parameters of the Python function under the cursor and its calls, shown before they are made. See [Python refactoring](refactoring.md#change-signature) |
| `check-extension-updates` |  | Wye > Extensions > Check for Updates | Says which installed extensions the registry has newer |
| `check-for-updates` |  | Wye > Check for Updates… | Asks whether there is a newer Wye, and says what came of it |
| `choose-icon-theme` |  | View > Icon Theme…; Wye > Settings > Icon Theme… | Chooses the icon theme from the list of those there are, the one selected shown at once. See [Icon themes](icon-themes.md) |
| `choose-language` |  | View > Change Language… | Chooses the language of the current file |
| `choose-theme` |  | View > Theme…; Wye > Settings > Theme… | Chooses the theme from the list of those there are, the one selected shown at once. See [Themes](themes.md#choosing-a-theme) |
| `clean-up-files` |  | Wye > Clean Up Files… | Lists the files Wye can do without, with their sizes, and removes the kind chosen |
| `close-all-tabs` |  | File > Close All Tabs | Closes every tab of the pane |
| `close-other-tabs` |  | File > Close Other Tabs | Closes every other tab of the pane |
| `close-tab` | `cmd-w`, `ctrl-shift-w` (not macOS) | File > Close Tab | Closes the current tab |
| `close-tabs-to-the-right` |  |  | Closes the tabs right of the current one |
| `close-window` | `cmd-shift-w` | Window > Close Window | Closes this window alone, after asking about what only it holds |
| `code-actions` | `cmd-.` | Edit > Code Actions… | Shows the language servers' code actions here, and the fixes of Wye's own Python inspections |
| `code-lens` |  | Edit > Code Lens… | Runs one of the language server's code lenses of the line (asks which) |
| `collab-copy-invitation` |  | File > Copy Invitation | Copies the invitation of the shared project |
| `collab-follow` | `enter` |  | Follows the selected person, or stops following |
| `collab-join` |  | File > Join… | Joins a shared project (asks for the invitation) |
| `collab-leave` |  | File > Stop Sharing or Leave | Stops sharing, or leaves the shared project |
| `collab-next-person` | `down` |  | Selects the next person in the Collab panel |
| `collab-panel` |  | View > Collab Panel | Shows or focuses the Collab panel |
| `collab-previous-person` | `up` |  | Selects the previous person in the Collab panel |
| `collab-share-project` |  | File > Share Project… | Shares the project through the relay |
| `collab-toggle-read-only` |  |  | Lets guests edit, or not |
| `command-palette` | `cmd-shift-p` | Go > Command Palette…, Help > Show All Commands… | Opens the command palette |
| `compare-copy-patch` |  | File > Compare > Copy as Patch | Puts the changes on the clipboard as a unified diff |
| `compare-files` |  | File > Compare > Compare Files… | Asks for two files and compares them (see [Compare](compare.md)) |
| `compare-next-change` | `f7` (in a comparison) | File > Compare > Next Change | Goes to the next change of a comparison |
| `compare-open-file` | `alt-enter` (in a comparison) | File > Compare > Open File | Opens the new side's file in an editor tab |
| `compare-previous-change` | `shift-f7` (in a comparison) | File > Compare > Previous Change | Goes to the previous change |
| `compare-select` |  | File > Compare > Select for Compare | Remembers the active file, or the file selected in the tree, for Compare with Selected |
| `compare-selected-files` |  |  | Compares the two files selected in the file tree (its menu) |
| `compare-show-all` |  | File > Compare > Show All Lines | Shows every line, or folds the unchanged ones again |
| `compare-swap` |  | File > Compare > Swap Sides | Swaps the old and the new side |
| `compare-toggle-layout` |  | File > Compare > Split or Unified | Switches a comparison between unified and split |
| `compare-toggle-whitespace` |  | File > Compare > Ignore Whitespace | Compares with blanks ignored, or not |
| `compare-with-clipboard` |  | File > Compare > Compare with Clipboard | Compares the text on the clipboard with the active file |
| `compare-with-file` |  | File > Compare > Compare Active File with… | Asks for a file and compares it with the active file |
| `compare-with-saved` |  | File > Compare > Compare with Saved | Compares the active file with its version on disk |
| `compare-with-selected` |  | File > Compare > Compare with Selected | Compares the remembered file with the active file, or the file selected in the tree |
| `complete` | `ctrl-space` |  | Asks for completions at the cursor |
| `completion-accept` | `tab` |  | Accepts the selected completion |
| `completion-confirm` | `enter` |  | Accepts the selected completion; a new line when the word is already complete |
| `completion-next` | `down`, `ctrl-n` |  | Selects the next completion |
| `completion-previous` | `up`, `ctrl-p` |  | Selects the previous completion |
| `compose-down` |  | Containers > Compose Down… | Takes the chosen Compose project down, after asking (never its volumes or images) |
| `compose-pull` |  | Containers > Compose Pull | Pulls the images of the chosen Compose project |
| `compose-restart` |  | Containers > Compose Restart | Restarts the chosen Compose project |
| `compose-up` |  | Containers > Compose Up | Brings the chosen Compose project up |
| `configure-snippets` |  | Wye > Settings > Configure Snippets | Opens your snippets file of the file's language (`snippets/<language>.json`), made if missing. See [Snippets](snippets.md) |
| `conflict-merge-editor` |  | Git > Merge Editor | Shows the two sides of a file in conflict beside it, or hides them |
| `conflict-next` |  | Git > Next Conflict | Goes to the next merge conflict of the file |
| `conflict-previous` |  | Git > Previous Conflict | Goes to the previous merge conflict of the file |
| `conflict-resolve-with-agent` |  | Git > Resolve Conflict with Agent | Asks a new agent thread to resolve the conflict at the cursor |
| `conflict-use-base` |  | Git > Use Base | Keeps the common ancestor's lines of the conflict at the cursor |
| `conflict-use-both` |  | Git > Use Both | Keeps both sides of the conflict at the cursor, ours first |
| `conflict-use-ours` |  | Git > Use Ours | Keeps our side of the conflict at the cursor |
| `conflict-use-theirs` |  | Git > Use Theirs | Keeps their side of the conflict at the cursor |
| `container-config` |  | Containers > Detail > Config | Shows the detail's Config view |
| `container-copy-id` |  | Containers > Copy ID | Copies the container's id |
| `container-copy-name` |  | Containers > Copy Name | Copies the container's name |
| `container-env` |  | Containers > Detail > Env | Shows the detail's Env view |
| `container-info` |  | Containers > Detail > Info | Shows the detail's Info view |
| `container-logs` |  | Containers > Show Logs | Follows the container's logs in a terminal tab |
| `container-open-compose-file` |  | Containers > Open Compose File | Opens the project's first Compose file |
| `container-open-port` |  | Containers > Open Port in Browser | Opens the first published port in the browser |
| `container-rebuild` |  | Containers > Rebuild | Rebuilds and recreates the service with Compose |
| `container-recreate` |  | Containers > Recreate | Recreates the service with Compose |
| `container-remove` |  | Containers > Remove… | Removes the container, after asking (never its volumes) |
| `container-restart` |  | Containers > Restart | Restarts the container |
| `container-shell` |  | Containers > Open Shell | Opens a shell in the container, in a terminal tab |
| `container-start` |  | Containers > Start | Starts the container |
| `container-stats` |  | Containers > Detail > Stats | Shows the detail's Stats view |
| `container-stop` |  | Containers > Stop | Stops the container |
| `containers-choose-projects` |  | Containers > Choose Projects… | Shows or hides Compose projects in the graph |
| `containers-context-menu` | `shift-f10` |  | Opens the menu of the selected card or box |
| `containers-down` | `down` |  | Selects the nearest card below |
| `containers-erase` | `backspace` |  | Erases a character of the graph's filter |
| `containers-escape` | `escape` |  | Clears the graph's filter, then the selection |
| `containers-fit` | `cmd-0` | Containers > Fit | Fits the graph, or the selection's box |
| `containers-fit-project` |  |  | Fits the chosen project's box |
| `containers-left` | `left` |  | Selects the nearest card to the left |
| `containers-lock` |  | Containers > Lock Layout | Locks or unlocks the layout |
| `containers-open` | `enter` |  | Opens the selected container's detail, then its logs |
| `containers-refresh` | `cmd-r` | Containers > Refresh | Asks Docker for the list again |
| `containers-reset-layout` |  | Containers > Reset Layout | Forgets the pinned cards and kept layouts |
| `containers-right` | `right` |  | Selects the nearest card to the right |
| `containers-show` |  | View > Containers, Containers > Show Containers | Opens the Containers tab |
| `containers-up` | `up` |  | Selects the nearest card above |
| `containers-zoom-in` | `cmd-=`, `cmd-shift-=` | Containers > Zoom In | Zooms the graph in |
| `containers-zoom-out` | `cmd--` | Containers > Zoom Out | Zooms the graph out |
| `context-menu` | `shift-f10` | Help > Accessibility > Context Menu | Opens the context menu of what has the keyboard: at the cursor, on the tree's row, on the control |
| `convert-to-camel-case` |  | Edit > Transform > camelCase | Converts the selection to camelCase |
| `convert-to-kebab-case` |  | Edit > Transform > kebab-case | Converts the selection to kebab-case |
| `convert-to-lowercase` | `cmd-k cmd-l` | Edit > Transform > lowercase | Converts the selection to lowercase |
| `convert-to-snake-case` |  | Edit > Transform > snake_case | Converts the selection to snake_case |
| `convert-to-title-case` |  | Edit > Transform > Title Case | Converts the selection to Title Case |
| `convert-to-uppercase` | `cmd-k cmd-u` | Edit > Transform > UPPERCASE | Converts the selection to UPPERCASE |
| `copy` | `cmd-c` | Edit > Copy | Copies the selection |
| `copy-path` | `alt-cmd-c` |  | Copies the full path of the file |
| `copy-relative-path` |  |  | Copies the path of the file within the project |
| `coverage-clear` |  | Run > Coverage > Clear | Forgets the coverage reports loaded by hand, by a task or by a run |
| `coverage-export` |  | Run > Coverage > Export as LCOV… | Writes the coverage loaded as one LCOV file |
| `coverage-filter` |  | Run > Coverage > Filter Summary… | Keeps the files of the Coverage tab whose path contains the text |
| `coverage-load` |  | Run > Coverage > Load Report… | Asks for a coverage report's path and reads it; `coverage-load:PATH` reads PATH |
| `coverage-next-uncovered` |  | Run > Coverage > Next Uncovered Line | Moves to the next line the tests did not run in full |
| `coverage-open-summary` |  | Run > Coverage > Summary | Opens the Coverage tab ([Code coverage](coverage.md)) |
| `coverage-previous-uncovered` |  | Run > Coverage > Previous Uncovered Line | Moves to the line before that the tests did not run in full |
| `coverage-show-line` |  | Run > Coverage > Show Line's Counts | Says how many times the cursor's line ran and which branches were taken |
| `coverage-toggle` |  | Run > Coverage > Show in Editor | Hides the coverage marks, or shows them again |
| `cut` | `cmd-x` | Edit > Cut | Cuts the selection |
| `cycle-windows` | `` cmd-` `` | Window > Cycle Windows | Brings the next window to the front |
| `database-panel` | `cmd-shift-j` | View > Database Panel, Database > Database Panel | Shows or focuses the Database panel |
| `db-add-source` |  | Database > New Data Source… | Adds a data source |
| `db-choose-schema` |  | Database > Choose Schema… | Chooses the schema of the SQL console |
| `db-choose-source` |  | Database > Choose Data Source… | Chooses the data source of the SQL file or console |
| `db-connect` |  | Database > Connect | Connects to the selected data source |
| `db-copy-name` |  |  | Copies the name of the selected object |
| `db-copy-qualified-name` |  |  | Copies the schema-qualified name of the selected object |
| `db-disconnect` |  | Database > Disconnect | Disconnects from the selected data source |
| `db-explain` | `cmd-shift-enter` | Database > Explain Plan | Shows the plan of the statement at the cursor, without running it |
| `db-explain-analyze` | `cmd-alt-enter` | Database > Explain Analyze | Runs the statement at the cursor and shows its plan with times and rows |
| `db-history` |  | Database > History… | Shows the statements run from this console |
| `db-import` |  | Database panel > Import Data… (on a table) | Opens the table and imports a file into it |
| `db-new-console` |  | Database > New Query Console | Opens a SQL console for the selected data source |
| `db-open-table` |  | Database > Open Table | Opens the selected table in a grid |
| `db-output` |  | Database > Output | Shows the Output tab of statements run from consoles |
| `db-panel-activate` | `enter` |  | Opens or expands the selected row of the Database panel |
| `db-panel-collapse` | `left` |  | Collapses the selected row of the Database panel |
| `db-panel-down` | `down` |  | Moves down in the Database panel |
| `db-panel-erase` | `backspace` |  | Erases the last character of the panel's filter |
| `db-panel-escape` | `escape` |  | Clears the panel's filter, or leaves the panel |
| `db-panel-expand` | `right` |  | Expands the selected row of the Database panel |
| `db-panel-up` | `up` |  | Moves up in the Database panel |
| `db-plan-compare` |  | Database > Compare Plan with Baseline | Shows the query plan against its baseline, or alone |
| `db-plan-keep-baseline` |  | Database > Keep Plan as Baseline | Keeps the query plan shown as the baseline of those that follow |
| `db-properties` |  | Database > Properties | Shows the properties of the selected data source or object |
| `db-refresh` |  | Database > Refresh | Reloads the selected data source's objects |
| `db-run` | `cmd-enter`, `ctrl-enter` | Database > Run Statement | Runs the statement at the cursor |
| `db-show-ddl` |  | Database > Show DDL | Shows the definition (DDL) of the selected object |
| `db-stop` | `cmd-.` | Database > Stop | Stops the running statement |
| `debug-add-function-breakpoint` |  | Run > Add Function Breakpoint… | Asks for a function to break on |
| `debug-add-logpoint` |  | Run > Add Logpoint… | Asks for the log message of the breakpoint on the cursor's line |
| `debug-add-watch` |  | Run > Add Watch… | Adds a watch expression |
| `debug-at-cursor` | `alt-f5` | Run > Debug at Cursor | Debugs the test or program of the cursor's line, with its ▶'s debug configuration |
| `debug-break-on-value-change` |  | Run > Break When Value Changes | Stops the program when the variable selected in the debugger's panel is written |
| `debug-clear-breakpoints` |  | Run > Clear All Breakpoints | Removes every breakpoint, also those on functions and data |
| `debug-console` |  |  | Opens the debugger's console |
| `debug-continue` |  | Run > Continue | Continues the paused program |
| `debug-disassembly` |  | Run > Show Disassembly | Shows the instructions at every stop, or only for frames without a file |
| `debug-edit-breakpoint` | `shift-f9` | Run > Edit Breakpoint… | Sets the condition, hit count or log message of a breakpoint |
| `debug-edit-configurations` |  | Run > Edit Debug Configurations | Opens the project's debug configurations |
| `debug-evaluate` | `enter` |  | Evaluates the console's line |
| `debug-history-next` | `down` |  | On the console's last line: the next expression of its history |
| `debug-history-previous` | `up` |  | On the console's last line: the previous expression of its history |
| `debug-instruction-steps` |  | Run > Step by Instruction | Makes steps go one instruction at a time, or one line |
| `debug-panel-activate` | `enter` |  | Opens or expands the selected row of the Debugger panel |
| `debug-panel-collapse` | `left` |  | Collapses the selected row of the Debugger panel |
| `debug-panel-down` | `down` |  | Moves down in the Debugger panel |
| `debug-panel-expand` | `right` |  | Expands the selected row of the Debugger panel |
| `debug-panel-remove` | `backspace`, `delete` |  | Removes the selected breakpoint or watch |
| `debug-panel-up` | `up` |  | Moves up in the Debugger panel |
| `debug-pause` |  | Run > Pause | Pauses the program |
| `debug-restart` |  | Run > Restart Debugging | Restarts the debug session |
| `debug-run-to-cursor` |  | Run > Run to Cursor | Runs until the cursor's line |
| `debug-set-value` |  | Run > Set Value… | Gives the variable selected in the debugger's panel a new value |
| `debug-start` | `f5` | Run > Start Debugging | Starts debugging (asks which configuration) |
| `debug-step-into` | `f11` | Run > Step Into | Steps into the call |
| `debug-step-out` | `shift-f11` | Run > Step Out | Steps out of the function |
| `debug-step-over` | `f10` | Run > Step Over | Steps over the line |
| `debug-stop` | `shift-f5` | Run > Stop Debugging | Stops debugging |
| `debug-toggle-breakpoint` | `f9` | Run > Toggle Breakpoint | Sets or removes a breakpoint on the cursor's line |
| `debug-view-as-table` |  | Run > View Variable as Table | Shows the variable selected in the debugger's panel as a table in the dock, when a Python program is stopped. See [Notebooks](notebooks.md#view-as-table) |
| `debugger-panel` |  | View > Debugger Panel | Shows or focuses the Debugger panel |
| `delete-left` | `backspace`, `shift-backspace` |  | Deletes the character before the cursor |
| `delete-line` | `cmd-shift-k` | Edit > Lines > Delete Line | Deletes the line |
| `delete-line-end` | `cmd-delete` |  | Deletes to the end of the line |
| `delete-line-start` | `cmd-backspace` |  | Deletes to the start of the line |
| `delete-right` | `delete` |  | Deletes the character after the cursor |
| `delete-word-left` | `alt-backspace` |  | Deletes the word before the cursor |
| `delete-word-right` | `alt-delete` |  | Deletes the word after the cursor |
| `device-flash` |  | Run > Flash Firmware… | Writes a UF2 firmware file to a board on USB (asks which file) |
| `device-flash-stop` |  | Run > Stop Flashing | Gives up a flash that is waiting for the board's drive |
| `dismiss-inline-completion` | `escape` |  | Drops the inline completion |
| `duplicate-line-down` | `alt-shift-down` | Edit > Lines > Duplicate Line Down | Duplicates the line below |
| `duplicate-line-up` | `alt-shift-up` | Edit > Lines > Duplicate Line Up | Duplicates the line above |
| `edit-key-bindings` | `cmd-k cmd-s` | Wye > Settings > Key Bindings… | Lists every key binding: Enter records other keys for a row, the cross unbinds them |
| `edit-tasks` |  | Run > Edit Project Tasks | Opens the project's `.wye/tasks.json` |
| `emmet-expand` |  | Edit > Expand Emmet Abbreviation | Expands the Emmet abbreviation before the cursor (HTML, JSX, stylesheets) |
| `emmet-expand-or-tab` | `tab` (context `emmet`) |  | The same, when Tab is to expand an abbreviation that is plainly one |
| `expand-excerpt` | `shift-enter` |  | Shows more lines around the excerpt |
| `expand-selection-to-brackets` | `ctrl-shift-m` (macOS) | Selection > Expand Selection To > Brackets | Selects inside the brackets around the selection, then the brackets too |
| `expand-selection-to-indentation` |  | Selection > Expand Selection To > Indentation | Selects the lines indented as the cursor's, then the level outside |
| `expand-selection-to-line` | `cmd-l` | Selection > Expand Selection To > Line | Selects the whole line, then the next one too |
| `expand-selection-to-tag` |  | Selection > Expand Selection To > Tag | Selects the content of the element around the selection, then the element |
| `expand-template` | `tab` (context `template`) | Edit > Templates > Expand Template | Expands the template or snippet whose prefix is typed in full before the cursor. See [Python refactoring](refactoring.md#live-templates) |
| `extension-next` | `down` |  | Selects the next extension |
| `extension-previous` | `up` |  | Selects the previous extension |
| `extensions` |  | Wye > Extensions > Show Extensions | Shows or focuses the Extensions panel |
| `extract-method` | `alt-cmd-m` | Edit > Refactor > Extract Method…; editor context menu | Turns the selected Python statements or expression into a function (asks its name). See [Python refactoring](refactoring.md#extract-method) |
| `find` | `cmd-f`; `ctrl-shift-f` in a terminal (not macOS) | Edit > Find; terminal menu | Opens the find bar, over a file, a terminal's output or, from the Agent panel, the thread's conversation |
| `find-confirm` | `enter` |  | Goes to the next match; in the replace field, replaces the current one |
| `find-file` | `cmd-p` | Go > Go to File… | Opens a file of the project by name; `path:line[:col]` opens it there |
| `find-in-folder` |  |  | Searches in the folder selected in the file tree |
| `find-in-project` | `cmd-shift-f` | Edit > Find in Project | Searches the whole project |
| `find-next` | `cmd-g` | Edit > Find Next | Goes to the next match |
| `find-previous` | `shift-enter`, `cmd-shift-g` | Edit > Find Previous | Goes to the previous match |
| `find-references` | `shift-f12` | Go > Find All References | Lists the references to the symbol |
| `find-select-all` | `alt-enter` |  | Selects every match |
| `find-switch-field` | `tab` |  | Moves between the find and replace fields |
| `find-toggle-case` | `alt-cmd-c` |  | Toggles case-sensitive search |
| `find-toggle-regex` | `alt-cmd-r` |  | Toggles regular-expression search |
| `find-toggle-word` | `alt-cmd-w` |  | Toggles whole-word search |
| `focus-file-tree` | `cmd-shift-e` | View > File Tree | Moves the keyboard to the file tree, or back |
| `focus-next-control` | `alt-f7` | Help > Accessibility > Focus Next Control | Moves the keyboard to the next control of the region, and says it |
| `focus-next-pane` | `cmd-k cmd-right` | View > Editor Layout > Focus Next Pane | Moves the keyboard to the next pane |
| `focus-next-region` | `alt-f6` | Help > Accessibility > Focus Next Region | Moves the keyboard to the next region of the window (editors, side panels, terminal, status bar), and says its name |
| `focus-previous-control` | `alt-shift-f7` | Help > Accessibility > Focus Previous Control | Moves the keyboard to the previous control of the region |
| `focus-previous-region` | `alt-shift-f6` | Help > Accessibility > Focus Previous Region | Moves the keyboard to the previous region of the window |
| `folder-statistics` |  |  | Opens the Statistics tab on the folder selected in the file tree, or the active file's folder. See [Project statistics](project-statistics.md) |
| `font-bigger` | `cmd-=`, `cmd-shift-=` | View > Zoom In | Makes the text bigger |
| `font-reset` | `cmd-0` | View > Reset Zoom | Sets the text size back to 13 points |
| `font-smaller` | `cmd--` | View > Zoom Out | Makes the text smaller |
| `format-document` | `alt-shift-f` | Edit > Format Document | Formats the file with the language server |
| `format-selection` |  | Edit > Format Selection | Formats the selection with the language server |
| `git-abort` |  | Git > Abort Merge or Rebase… | Gives up the merge, rebase, cherry-pick or revert under way, after asking |
| `git-amend` |  | Git > Amend Last Commit | Puts the staged changes, and the message if one is written, into the last commit |
| `git-commit` | `cmd-enter` | Git > Commit | Commits the staged changes |
| `git-commit-message` | `tab` |  | Moves between the file list and the commit message |
| `git-continue` |  | Git > Continue Merge or Rebase | Continues the merge, rebase, cherry-pick or revert under way, in a terminal |
| `git-fetch` |  | Git > Fetch | Fetches from the remote, in the background |
| `git-file-history` |  |  | Shows the history of the file |
| `git-generate-message` |  | Git > Write Commit Message | Asks the model for a commit message from the staged changes (`git.commit_message_ai`) |
| `git-ignore-file` |  |  | Adds the file to `.gitignore` |
| `git-line-history` |  | Git > History of Selected Lines | Runs `git log -L` on the selected lines in a terminal |
| `git-log` |  | Git > Log | Opens the history with its graph |
| `git-log-cherry-pick` |  | Git > Cherry-Pick Commit | Cherry-picks the commit of the log's line |
| `git-log-compare` |  | Git > Compare Selected Commits | Reviews the commits between the two ends of the selection in the log |
| `git-log-copy-hash` |  | Git > Copy Commit Hash | Copies the hash of the commit of the log's line |
| `git-log-search` |  | Git > Search Log… | Filters the log by words of a message, `author:`, `path:` or `code:` |
| `git-log-show-commit` | `enter` (in the log) | Git > Show Commit | Reviews the commit of the log's line |
| `git-mark-resolved` |  | Git > Mark Resolved | Stages the file once no merge conflict is left in it |
| `git-merge-branch` |  | Git > Merge Branch… | Merges a chosen branch into the one checked out |
| `git-next-change` | `f7` | Git > Next Change | Goes to the next changed block of the file |
| `git-next-file` | `down` |  | Selects the next file of the Git panel |
| `git-open-file-diff` | `enter` |  | Opens the diff of the selected file |
| `git-panel` | `ctrl-shift-g` (macOS), `alt-cmd-g` (not macOS) | View > Git Panel | Shows or focuses the Git panel |
| `git-previous-change` | `shift-f7` | Git > Previous Change | Goes to the previous changed block |
| `git-previous-file` | `up` |  | Selects the previous file of the Git panel |
| `git-project-diff` | `ctrl-shift-d` (macOS), `alt-cmd-d` (not macOS) | View > Review Changes, Git > Review Changes | Opens the review of the working tree's changes |
| `git-pull` |  | Git > Pull | Pulls from the remote, in the background |
| `git-pull-merge` |  | Git > Pull with Merge | Pulls with `--no-rebase`, whatever `git.pull` says |
| `git-pull-rebase` |  | Git > Pull with Rebase | Pulls with `--rebase`, whatever `git.pull` says |
| `git-push` |  | Git > Push | Pushes to the remote, in the background |
| `git-push-force` |  | Git > Force Push… | Asks, then pushes with `--force-with-lease` |
| `git-rebase-branch` |  | Git > Rebase onto Branch… | Rebases the branch checked out onto a chosen branch |
| `git-rebase-interactive` |  | Git > Interactive Rebase… | Lists the commits from a chosen one, to reorder, squash, drop or reword |
| `git-restore-file` |  |  | Discards the changes of the selected file |
| `git-revert-hunk` | `alt-cmd-z` | Git > Revert Change | Discards the changed block at the cursor |
| `git-show-change` | `cmd-'` | Git > Show Change | Shows the old text of the changed block |
| `git-show-line-commit` |  | Git > Show Commit of Line | Shows the commit that last changed the cursor's line |
| `git-stage-all` | `cmd-y` | Git > Stage All | Stages every change |
| `git-stage-hunk` | `cmd-y` | Git > Stage Change | Stages the changed block at the cursor |
| `git-stage-lines` |  | Git > Stage Selected Lines | Stages the changed lines of the selection |
| `git-stash` |  | Git > Stash Changes | Stashes every change, untracked files included |
| `git-stash-apply` |  | Git > Apply Stash… | Applies a stash and keeps it (asks which) |
| `git-stash-drop` |  | Git > Drop Stash… | Drops a stash (asks which, then asks again) |
| `git-stash-pop` |  | Git > Pop Stash… | Applies a stash and drops it (asks which) |
| `git-switch-branch` |  | Git > Switch Branch… | Switches to another branch (asks which), creates one, or applies a stash |
| `git-toggle-blame` |  | Git > Show Blame Column | Shows or hides the blame column beside the line numbers |
| `git-toggle-staged` | `space` |  | Stages or unstages the selected file |
| `git-unstage-all` | `cmd-shift-y` |  | Unstages every change |
| `git-unstage-hunk` | `cmd-shift-y` | Git > Unstage Change | Unstages the changed block at the cursor |
| `git-unstage-lines` |  | Git > Unstage Selected Lines | Unstages the staged changes of the selection's lines |
| `go-back` | `ctrl--` (macOS), `ctrl-alt--` (not macOS) | Go > Back | Goes back to the previous place |
| `go-forward` | `ctrl-shift--` | Go > Forward | Goes forward again |
| `go-to-definition` | `f12` | Go > Go to Definition | Goes to the definition of the symbol |
| `go-to-implementation` | `cmd-f12` | Go > Go to Implementation | Goes to the implementation |
| `go-to-line` | `ctrl-g` | Go > Go to Line… | Goes to a line number; in the hex editor, asks for an offset |
| `go-to-project-symbol` | `cmd-t` | Go > Go to Symbol in Project… | Goes to a symbol anywhere in the project |
| `go-to-symbol` | `cmd-shift-o` | Go > Go to Symbol in Editor… | Goes to a symbol of the file |
| `go-to-type-definition` |  | Go > Go to Type Definition | Goes to the definition of the symbol's type |
| `grid-add-row` | `cmd-n` | Database > Add Row | Adds a row to the table grid; its unset cells take the column default |
| `grid-apply` | `enter` |  | Applies the filter or ordering typed |
| `grid-copy` | `cmd-c` |  | Copies the selected cells |
| `grid-copy-csv` | `cmd-shift-c` |  | Copies the selected cells as CSV |
| `grid-copy-insert` |  |  | Copies the selected rows as INSERT statements |
| `grid-copy-json` |  |  | Copies the selected cells as JSON |
| `grid-count-rows` |  |  | Counts the rows of the table |
| `grid-delete-rows` | `cmd-backspace` | Database > Delete Rows | Marks the selected rows deleted until the changes are submitted |
| `grid-down` | `down` |  | Moves down a row |
| `grid-duplicate-row` | `cmd-d` | Database > Duplicate Row | Adds a copy of the current row, without its primary key |
| `grid-edit-cell` | `f2` | Database > Edit Cell | Changes the value of the current cell (a writable source's table with a primary key) |
| `grid-export` |  | Database > Export Data… | Exports the data to a file (asks the format and the file) |
| `grid-fetch-all` |  |  | Fetches every row |
| `grid-filter` | `cmd-f` |  | Edits the filter (WHERE) of the table |
| `grid-first-column` | `home` |  | Goes to the first column |
| `grid-first-row` | `cmd-up` |  | Goes to the first row |
| `grid-import` |  | Database > Import Data… | Imports a CSV, TSV or JSON file into the table (asks the file, shows the mapping, then asks) |
| `grid-last-column` | `end` |  | Goes to the last column |
| `grid-last-row` | `cmd-down` |  | Goes to the last row |
| `grid-leave` | `escape` |  | Leaves the filter or ordering field |
| `grid-left` | `left` |  | Moves left a column |
| `grid-next-field` | `tab` |  | Moves between the filter and ordering fields |
| `grid-order-by` |  |  | Edits the ordering (ORDER BY) of the table |
| `grid-page-down` | `pagedown` |  | Moves down a page |
| `grid-page-up` | `pageup` |  | Moves up a page |
| `grid-refresh` | `cmd-r` |  | Reloads the table |
| `grid-revert-changes` | `cmd-alt-z` | Database > Revert Changes | Takes back the changed cells under the selection, or all of them |
| `grid-right` | `right` |  | Moves right a column |
| `grid-select-all` | `cmd-a` |  | Selects every cell |
| `grid-select-down` | `shift-down` |  | Extends the selection down |
| `grid-select-left` | `shift-left` |  | Extends the selection left |
| `grid-select-right` | `shift-right` |  | Extends the selection right |
| `grid-select-up` | `shift-up` |  | Extends the selection up |
| `grid-set-null` | `cmd-alt-n` | Database > Set NULL | Sets the selected cells to NULL |
| `grid-submit-changes` | `cmd-enter` | Database > Submit Changes… | Shows the DELETE, UPDATE and INSERT statements of the changes, then runs them once confirmed |
| `grid-up` | `up` |  | Moves up a row |
| `grid-view-value` | `enter` |  | Shows the whole value of the cell |
| `hex-down` | `down` |  | In the hex editor: one row down |
| `hex-file-end` | `cmd-down` |  | In the hex editor: the last byte of the file |
| `hex-file-start` | `cmd-up` |  | In the hex editor: the first byte of the file |
| `hex-go-to-offset` | `ctrl-g` |  | In the hex editor: asks for an offset, and goes there |
| `hex-left` | `left` |  | In the hex editor: one byte back |
| `hex-page-down` | `pagedown` |  | In the hex editor: a screen down |
| `hex-page-up` | `pageup` |  | In the hex editor: a screen up |
| `hex-right` | `right` |  | In the hex editor: one byte on |
| `hex-row-end` | `end`, `cmd-right` |  | In the hex editor: the last byte of the row |
| `hex-row-start` | `home`, `cmd-left` |  | In the hex editor: the first byte of the row |
| `hex-switch-column` | `tab` |  | In the hex editor: the cursor to the digits or to the characters |
| `hex-up` | `up` |  | In the hex editor: one row up |
| `hosting-checks` |  | Git > Checks… | Lists the checks of the pull request under review, or of HEAD |
| `hosting-comment` |  | Git > Comment on Pull Request… | Asks for a comment and adds it to the conversation of the pull request under review |
| `hosting-open-log-line` | `enter` (in a check's log) | Git > Open File of Log Line | Opens the file the line of a check's log names, at its line |
| `hosting-pull-menu` |  |  | What can be done with the pull request under review: Refresh, Copy link and Open on the service (GitHub, GitLab or Bitbucket), Checks… |
| `hosting-pull-requests` |  | Git > Pull Requests… | Lists the open pull requests; Enter opens one in the review. Without a token, says how to sign in with `gh` |
| `hosting-refresh` |  | Git > Refresh Pull Request | Asks the service again for the viewed files, threads and checks |
| `hosting-rerun-check` |  | Git > Run Check Again… | In a check's log: asks, then runs the check again |
| `hosting-submit-review` |  | Git > Submit Review… | Sends the review of the pull request: comment, approve or request changes |
| `hover` | `cmd-i` |  | Shows information about the symbol |
| `http-cancel-request` | `cmd-.` | Run > Stop HTTP Request | Stops the HTTP request on its way |
| `http-choose-environment` |  | Run > HTTP Environment… | Chooses the environment of `http-client.env.json` for the session |
| `http-send-request` | `cmd-enter`, `ctrl-enter` | Run > Send HTTP Request | Sends the request under the cursor of a `.http` or `.rest` file |
| `image-actual-size` | `cmd-0`, `cmd-1` |  | Shows the image, PDF or circuit board at its actual size; fits a 3D model to the view |
| `image-fit` | `cmd-shift-0` |  | Fits the image, the circuit board or the 3D model to the view, or a PDF to its width |
| `image-zoom-in` | `cmd-=`, `cmd-shift-=` |  | Zooms in on the image, PDF, circuit board or 3D model |
| `image-zoom-out` | `cmd--` |  | Zooms out of the image, PDF, circuit board or 3D model |
| `indent` | `tab` |  | Indents (Tab) |
| `inline-assist` | `ctrl-enter` | Edit > Inline Assist… | Rewrites the selection as you describe it, or writes a command in a terminal |
| `inline-assist-cancel` |  |  | Stops the inline assistant's request under way |
| `insert-line-above` | `cmd-shift-enter` | Edit > Lines > Insert Line Above | Inserts a line above |
| `insert-line-below` | `cmd-enter` | Edit > Lines > Insert Line Below | Inserts a line below |
| `insert-template` | `cmd-j` | Edit > Templates > Insert Template… | Inserts a template or snippet that fits at the cursor, chosen by name |
| `install-extension` |  | Wye > Extensions > Install Extension from Folder… | Installs an extension from a folder (asks which) |
| `join-lines` | `ctrl-j` | Edit > Lines > Join Lines | Joins the line with the next |
| `jump-to-bracket` | `cmd-m` | Go > Go to Matching Bracket | Jumps to the matching bracket, or to the other quote of a string |
| `kube-choose-context` |  | Kubernetes > Choose Context… | Lists kubectl's contexts, to follow another |
| `kube-copy-name` |  | Kubernetes > Copy Name | Copies the selected object's name |
| `kube-describe` |  | Kubernetes > Describe | Runs `kubectl describe` on the selected object in a terminal tab |
| `kube-down` | `down` (in the graph) |  | Selects the nearest card below |
| `kube-erase` | `backspace` (in the graph) |  | Takes the last letter of the filter back |
| `kube-escape` | `escape` (in the graph) |  | Clears the filter, else the selection |
| `kube-events` |  | Kubernetes > Detail > Events | Shows the selected object's events in its detail |
| `kube-fit` | `cmd-0` (in the graph) | Kubernetes > Fit | Fits the selected card's namespace, else the whole graph, in the view |
| `kube-info` |  | Kubernetes > Detail > Info | Shows the selected object's Info in its detail |
| `kube-left` | `left` (in the graph) |  | Selects the nearest card to the left |
| `kube-logs` | `cmd-l` (in the tab) | Kubernetes > Show Logs | Follows the logs of the selected workload or pod in a terminal tab |
| `kube-open` | `enter` (in the graph) | Kubernetes > Show Detail | Shows the selected object's detail, with the keyboard |
| `kube-pods` |  | Kubernetes > Detail > Pods | Shows the selected object's pods in its detail |
| `kube-refresh` | `cmd-r` (in the tab) | Kubernetes > Refresh | Starts kubectl again and lists everything again |
| `kube-right` | `right` (in the graph) |  | Selects the nearest card to the right |
| `kube-show` |  | View > Kubernetes, Kubernetes > Show Kubernetes | Opens the Kubernetes tab |
| `kube-up` | `up` (in the graph) |  | Selects the nearest card above |
| `kube-yaml` |  | Kubernetes > Show YAML | Shows the selected object as YAML (`kubectl get -o yaml`) in a terminal tab |
| `kube-zoom-in` | `cmd-=`, `cmd-shift-=` (in the graph) | Kubernetes > Zoom In | Zooms the graph in |
| `kube-zoom-out` | `cmd--` (in the graph) | Kubernetes > Zoom Out | Zooms the graph out |
| `language-server-symbols` |  |  | Lists the file's symbols from the language server, to go to one |
| `language-servers` |  | View > Language Servers | Shows the language servers menu of the status bar |
| `local-history` |  | File > Local History > Show Local History… | Lists the file's revisions in the local history, to compare or restore one |
| `local-history-put-label` |  | File > Local History > Put Label… | Marks this moment of the project in the local history with a label |
| `local-history-restore-deleted` |  | File > Local History > Restore Deleted File… | Lists the files of the local history that are no longer in the project, to bring one back |
| `macro-play` | `ctrl-shift-q` (`alt-shift-cmd-q` outside macOS) | Edit > Macros > Play Back | Plays back the macro last recorded, as one undo step |
| `macro-run` |  | Edit > Macros > Run… | Lists the saved macros, to run one |
| `macro-save` |  | Edit > Macros > Save… | Asks a name and saves the macro last recorded as `macros/NAME.json` in the configuration folder |
| `macro-toggle-recording` | `ctrl-q` (`alt-cmd-q` outside macOS) | Edit > Macros > Start or Stop Recording, status bar while recording | Starts recording what keys and menus run and what is typed as a macro, or stops |
| `markdown-preview` | `cmd-shift-v` | View > Preview | Switches between a Markdown, SVG, CSV, STL, circuit board or receipt (`.rel`) file and its preview |
| `markdown-preview-to-the-side` | `alt-cmd-v` | View > Preview to the Side | Opens the preview in a split beside the file |
| `mcp-servers` |  | Agent > MCP Servers… | Lists the MCP servers, their state and tools; choosing one that needs a sign-in starts it |
| `mcp-sign-out` |  | Agent > Sign Out of MCP Server… | Forgets the tokens of an MCP server at an address |
| `menu-confirm` | `enter` |  | Chooses the selected item of the context menu |
| `menu-next` | `down`, `ctrl-n` |  | Selects the next item of the context menu |
| `menu-previous` | `up`, `ctrl-p` |  | Selects the previous item of the context menu |
| `merge-reset-result` |  | Git > Reset Result to Conflicts | Puts the conflict markers back in the file of the merge editor |
| `mesh-reset-view` |  | View > 3D Model > Reset View | Shows the 3D model as it opened: from its front right, a little above, fitted to the view |
| `mesh-view-back` |  | View > 3D Model > Back | Shows the 3D model from the back |
| `mesh-view-bottom` |  | View > 3D Model > Bottom | Shows the 3D model from below |
| `mesh-view-front` |  | View > 3D Model > Front | Shows the 3D model from the front |
| `mesh-view-left` |  | View > 3D Model > Left | Shows the 3D model from the left |
| `mesh-view-right` |  | View > 3D Model > Right | Shows the 3D model from the right |
| `mesh-view-top` |  | View > 3D Model > Top | Shows the 3D model from above |
| `minimize-window` |  | Window > Minimize | Puts the window away in the Dock or the task bar |
| `modal-editing-helix` |  | Edit > Modal Editing > Helix | Turns on Helix's keys in the editors: sets `"modal_editing": "helix"`. See [Modal editing](modal-editing.md) |
| `modal-editing-off` |  | Edit > Modal Editing > Off | Turns modal editing off: sets `"modal_editing": "off"` |
| `modal-editing-vim` |  | Edit > Modal Editing > Vim | Turns on Vim's keys in the editors: sets `"modal_editing": "vim"` |
| `modal-insert-mode` |  | Edit > Modal Editing > Insert Mode | Enters Insert mode in the editor with the keyboard |
| `modal-normal-mode` |  | Edit > Modal Editing > Normal Mode | Leaves what is pending and enters Normal mode in the editor with the keyboard |
| `move-definition` | `f6` | Edit > Refactor > Move…; editor context menu | Moves the top-level Python function or class under the cursor to another module (asks which) and updates the imports. See [Python refactoring](refactoring.md#move) |
| `move-document-end` | `cmd-down` |  | Moves to the end of the file |
| `move-document-start` | `cmd-up` |  | Moves to the start of the file |
| `move-down` | `down` |  | Moves down a line |
| `move-left` | `left` |  | Moves left a character |
| `move-line-down` | `ctrl-cmd-down` | Edit > Lines > Move Line Down | Moves the line down |
| `move-line-end` | `cmd-right`, `end` |  | Moves to the end of the line |
| `move-line-start` | `cmd-left`, `home` |  | Moves to the start of the line |
| `move-line-up` | `ctrl-cmd-up` | Edit > Lines > Move Line Up | Moves the line up |
| `move-page-down` | `pagedown` |  | Moves down a page |
| `move-page-up` | `pageup` |  | Moves up a page |
| `move-right` | `right` |  | Moves right a character |
| `move-tab-left` | `ctrl-shift-pageup` | View > Editor Layout > Move Tab Left | Moves the tab one place left |
| `move-tab-right` | `ctrl-shift-pagedown` | View > Editor Layout > Move Tab Right | Moves the tab one place right |
| `move-tab-to-new-window` |  | View > Editor Layout > Move Tab to New Window, Window > Move Tab to New Window | Opens a window on the same project and moves the tab there |
| `move-tab-to-next-pane` |  | View > Editor Layout > Move Tab to Next Pane | Moves the tab to the next pane |
| `move-up` | `up` |  | Moves up a line |
| `move-word-left` | `alt-left` |  | Moves to the previous word |
| `move-word-right` | `alt-right` |  | Moves to the next word |
| `new-file` | `cmd-n` | File > New File | Opens a new untitled file |
| `new-terminal` | `cmd-t` (macOS), `cmd-n` (macOS), `ctrl-shift-t` (not macOS) | Run > New Terminal | Opens a new terminal |
| `new-window` | `cmd-shift-n` | File > New Window | Opens another window of this Wye, with no folder |
| `new-window-on-project` |  | File > New Window on This Project | Opens another window on the project of this one |
| `newline` | `shift-enter`, `enter` |  | Inserts a line break |
| `next-problem` | `f8` | Go > Next Problem | Goes to the next diagnostic |
| `next-tab` | `cmd-shift-]` | Go > Next Tab | Switches to the next tab |
| `notebook-add-cell-above` | `a` | Run > Notebook > Add Cell Above | Adds a code cell above the selected cell of the notebook and starts editing it. See [Notebooks](notebooks.md) |
| `notebook-add-cell-below` | `b` | Run > Notebook > Add Cell Below | Adds a code cell below the selected cell and starts editing it |
| `notebook-cell-to-code` | `y` | Run > Notebook > Change Cell to Code | Makes the selected cell a code cell |
| `notebook-cell-to-markdown` | `m` | Run > Notebook > Change Cell to Markdown | Makes the selected cell a Markdown cell; its outputs are dropped |
| `notebook-clear-all-outputs` |  | Run > Notebook > Clear All Outputs | Removes the outputs and the run counts of every cell |
| `notebook-clear-outputs` |  | Run > Notebook > Clear Outputs | Removes the outputs and the run count of the selected cell |
| `notebook-delete-cell` | `delete` | Run > Notebook > Delete Cell | Deletes the selected cell |
| `notebook-edit-cell` | `enter` |  | Puts the cursor in the selected cell's text (edit mode) |
| `notebook-interrupt-kernel` | `escape` (while a cell asks for a line) | Run > Notebook > Interrupt Kernel | Interrupts what the kernel is running and drops the cells that wait |
| `notebook-leave-cell` | `escape` |  | Leaves the cell's text (command mode) |
| `notebook-move-cell-down` | `alt-down` | Run > Notebook > Move Cell Down | Moves the selected cell one place down |
| `notebook-move-cell-up` | `alt-up` | Run > Notebook > Move Cell Up | Moves the selected cell one place up |
| `notebook-restart-kernel` |  | Run > Notebook > Restart Kernel | Ends the notebook's kernel and starts a new one |
| `notebook-restart-kernel-and-run-all` |  | Run > Notebook > Restart Kernel and Run All Cells | Starts a new kernel and runs every code cell from the top |
| `notebook-run-all-cells` |  | Run > Notebook > Run All Cells | Runs every code cell from the top, until one fails |
| `notebook-run-cell` | `cmd-enter`, `ctrl-enter` | Run > Notebook > Run Cell | Runs the selected cell in the notebook's kernel |
| `notebook-run-cell-and-advance` | `shift-enter` | Run > Notebook > Run Cell and Advance | Runs the selected cell and selects the next one, adding a cell after the last |
| `notebook-select-next-cell` | `down`, `j` |  | Selects the next cell |
| `notebook-select-previous-cell` | `up`, `k` |  | Selects the previous cell |
| `notebook-shut-down-kernel` |  | Run > Notebook > Shut Down Kernel | Ends the notebook's kernel |
| `notebook-submit-input` | `enter` (while a cell asks for a line) |  | Sends the typed line to the cell that asked for it |
| `notebook-toggle-raw` |  | Run > Notebook > Show Notebook as JSON | Switches a notebook between its cells and its JSON text |
| `notebook-view-as-table` |  | Run > Notebook > View as Table… | Shows a DataFrame, an array or a list of the notebook's kernel as a table in the dock |
| `open-default-keymap` |  | Wye > Settings > Open Default Keymap | Shows the built-in key bindings, read-only |
| `open-default-settings` |  | Wye > Settings > Open Default Settings | Shows every setting with its default value, read-only |
| `open-excerpt` | `alt-enter` |  | Opens the file of the excerpt at this line |
| `open-file` | `cmd-o` | File > Open File… | Opens a file (system dialog) |
| `open-folder` | `alt-cmd-o` | File > Open Folder… | Opens a folder as the project (system dialog) |
| `open-folder-in-new-window` |  | File > Open Folder in New Window… | Opens a folder in a window of its own (system dialog) |
| `open-in-hex-editor` |  | File > Open in Hex Editor | Opens the active file, or the file selected in the tree, in the hex editor |
| `open-in-terminal` |  | Run > Open in Terminal | Opens a terminal in the file's folder |
| `open-keymap` |  | Wye > Settings > Open Keymap | Opens `keymap.json` |
| `open-link` |  | Go > Open Link | Opens the link of the hover or completion documentation shown, else the language server's link at the cursor |
| `open-recent` | `ctrl-r` |  | Opens a recent folder |
| `open-recent-in-new-window` |  | File > Open Recent in New Window… | Opens a recent folder in a window of its own |
| `open-remote-project` |  | File > Open Remote Project… | Opens a folder over ssh or in a container (asks for it) |
| `open-settings` | `cmd-,` | Wye > Settings > Open Settings | Opens `settings.json` |
| `open-settings-editor` |  | Wye > Settings > Settings Editor… | Opens the Settings tab |
| `outdent` | `shift-tab` |  | Removes one level of indentation |
| `outline-erase` | `backspace` |  | Erases the last character of the outline's filter |
| `outline-escape` | `escape` |  | Clears the outline's filter, or leaves the panel |
| `outline-next` | `down` |  | Selects the next symbol of the outline |
| `outline-open` | `enter` |  | Goes to the selected symbol |
| `outline-panel` | `cmd-shift-b` | View > Outline Panel | Shows or focuses the Outline panel |
| `outline-previous` | `up` |  | Selects the previous symbol of the outline |
| `paste` | `cmd-v` | Edit > Paste | Pastes |
| `pcb-flip` |  | View > Circuit Board > Other Side | Shows the circuit board from its other side |
| `pcb-toggle-copper` |  | View > Circuit Board > Copper | Shows or hides the copper of a circuit board |
| `pcb-toggle-drawings` |  | View > Circuit Board > Drawings | Shows or hides the drawing layers of a circuit board |
| `pcb-toggle-holes` |  | View > Circuit Board > Holes | Shows or hides the holes of a circuit board |
| `pcb-toggle-inner-layers` |  | View > Circuit Board > Inner Layers | Shows or hides the inner copper layers of a circuit board |
| `pcb-toggle-mask` |  | View > Circuit Board > Solder Mask | Shows or hides the solder mask of a circuit board |
| `pcb-toggle-outline` |  | View > Circuit Board > Outline | Shows or hides the outline of a circuit board |
| `pcb-toggle-paste` |  | View > Circuit Board > Paste | Shows or hides the solder paste of a circuit board |
| `pcb-toggle-silkscreen` |  | View > Circuit Board > Silkscreen | Shows or hides the silkscreen of a circuit board |
| `pcb-whole-board` |  | View > Circuit Board > Whole Board | Draws a Gerber or drill file with the other files of its board, or alone |
| `pick-color` |  | Edit > Pick Color… | Opens the color picker on the color at the cursor, or for a new one |
| `picker-confirm` | `enter` |  | Chooses the selected item of the picker |
| `picker-next` | `down`, `ctrl-n` |  | Selects the next item of the picker |
| `picker-next-tab` | `tab` |  | Shows the next tab of a picker that has tabs (the branch picker) |
| `picker-previous` | `up`, `ctrl-p` |  | Selects the previous item of the picker |
| `picker-previous-tab` | `shift-tab` |  | Shows the previous tab of a picker that has tabs |
| `picker-remove-item` | `cmd-shift-backspace` |  | Takes the selected item out of a list that lets items go (a recent folder of the list of projects) |
| `pin-tab` |  | View > Editor Layout > Pin or Unpin Tab | Pins or unpins the tab |
| `podman-show` |  | View > Podman, Containers > Show Podman | Opens the Podman tab |
| `prediction-accept` | `tab`, `alt-tab`, `alt-l` | Edit > Edit Predictions > Accept | Accepts the edit prediction |
| `prediction-accept-line` | `ctrl-cmd-down` | Edit > Edit Predictions > Accept Line | Accepts the edit prediction up to the end of its line |
| `prediction-accept-word` | `ctrl-cmd-right` | Edit > Edit Predictions > Accept Word | Accepts the next word of the edit prediction |
| `prediction-delete-models` |  | Edit > Edit Predictions > Delete Downloaded Models… | Deletes the downloaded prediction models |
| `prediction-dismiss` | `escape` | Edit > Edit Predictions > Dismiss | Drops the edit prediction |
| `prediction-menu` |  |  | Opens the edit predictions menu of the status bar |
| `prediction-model` |  | Edit > Edit Predictions > Choose Model… | Chooses the prediction model |
| `prediction-restart` |  | Edit > Edit Predictions > Restart the Model's Server | Restarts the model's server |
| `prediction-show` |  | Edit > Edit Predictions > Predict Here | Asks for a prediction at the cursor now |
| `prediction-stats` |  | Edit > Edit Predictions > Show Statistics | Shows statistics of edit predictions |
| `prediction-toggle` |  | Edit > Edit Predictions > Turn On or Off | Turns edit predictions on or off |
| `preview-bottom` | `cmd-down`, `end` |  | Goes to the end of the preview or PDF |
| `preview-down` | `down` |  | Scrolls the preview or PDF down |
| `preview-page-down` | `pagedown`, `space` |  | Scrolls the preview or PDF down a page |
| `preview-page-up` | `pageup`, `shift-space` |  | Scrolls the preview or PDF up a page |
| `preview-top` | `cmd-up`, `home` |  | Goes to the top of the preview or PDF |
| `preview-up` | `up` |  | Scrolls the preview or PDF up |
| `previous-problem` | `shift-f8` | Go > Previous Problem | Goes to the previous diagnostic |
| `previous-tab` | `cmd-shift-[` | Go > Previous Tab | Switches to the previous tab |
| `problems` | `cmd-shift-m` | View > Problems | Lists the diagnostics of the project |
| `project-find-next-field` | `tab`, `down` |  | Moves to the next field of Find in Project |
| `project-find-previous-field` | `shift-tab`, `up` |  | Moves to the previous field of Find in Project |
| `project-find-toggle-case` | `alt-cmd-c` |  | Toggles case-sensitive project search |
| `project-find-toggle-filters` |  |  | Shows or hides the files row of Find in Project |
| `project-find-toggle-regex` | `alt-cmd-r` |  | Toggles regular-expression project search |
| `project-find-toggle-replace` |  |  | Shows or hides the replace row of Find in Project |
| `project-find-toggle-word` | `alt-cmd-w` |  | Toggles whole-word project search |
| `project-search` | `enter` |  | Runs the project search |
| `project-statistics` |  | View > Project Statistics | Opens the Statistics tab on the whole project |
| `python-choose-interpreter` |  | Run > Python Interpreter… | Lists the Python interpreters to choose the project's from; also a click on the status bar's item. See [Python](python.md) |
| `python-create-environment` |  | Run > Create Python Environment | Makes `.venv` in the project, with `uv venv` or `python3 -m venv` |
| `python-install-dependencies` |  | Run > Install Python Dependencies | Installs what the project depends on: `uv sync`, `poetry install`, `pip install -r requirements.txt`... |
| `python-install-package` |  | Run > Install Python Package… | Installs a package in the project's environment (asks for its name) |
| `python-refresh-interpreter` |  |  | Looks for the project's Python interpreter again and says which it is |
| `python-restart-console` |  | Run > Restart Python Console | Ends the Python Console's interpreter and starts a new one |
| `python-run-all-cells` |  | Run > Run All Python Cells | Runs every cell of the Python file in the Python Console, from the top |
| `python-run-cell` | `cmd-enter`, `ctrl-enter` | Run > Run Python Cell | Runs the selection, else the cell of the cursor (`# %%`), in the Python Console |
| `python-run-cell-and-advance` | `shift-enter` | Run > Run Python Cell and Advance | Runs the cell and moves the cursor to the next one |
| `python-show-packages` |  | Run > Python Packages | Opens the list of the environment's packages in the dock |
| `python-uninstall-package` |  |  | Uninstalls the package selected in the list of packages (asks first) |
| `python-upgrade-package` |  |  | Upgrades the package selected in the list of packages |
| `quit` | `cmd-q` | Wye > Quit Wye | Quits Wye (asks about unsaved files) |
| `read-as-text` | `alt-f2` | Help > Accessibility > Read as Text; an editor's context menu | Opens what has the focus (a hover, a diagnostic, an answer, a terminal's screen, a table, a change) as a read-only text |
| `rebase-drop` | `d` (in the rebase list) |  | Leaves the commit out |
| `rebase-edit` | `e` (in the rebase list) |  | Stops at the commit to change it |
| `rebase-fixup` | `f` (in the rebase list) |  | Melds the commit into the one above, keeping its message |
| `rebase-move-down` | `alt-down` (in the rebase list) |  | Moves the commit of the line down |
| `rebase-move-up` | `alt-up` (in the rebase list) |  | Moves the commit of the line up |
| `rebase-pick` | `p` (in the rebase list) |  | Keeps the commit of the line |
| `rebase-reword` | `r` (in the rebase list) |  | Keeps the commit and asks for a new message |
| `rebase-squash` | `s` (in the rebase list) |  | Melds the commit into the one above, with both messages |
| `rebase-start` | `cmd-enter` (in the rebase list) | Git > Start Rebase | Rebases as the list says |
| `record-menu` |  | Status bar record button | The menu of the record button: Record Window, Record Tab, Reveal Last Recording |
| `record-pause` |  | View > Pause Recording; the status bar's pause button | Pauses the screen recording, or goes on with it. See [Screen recording](recording.md) |
| `record-reveal` |  | Status bar record button > Reveal Last Recording | Shows the last video written in the file manager |
| `record-stop` |  | View > Stop Recording; the status bar's stop button or red mark | Stops the screen recording and writes the file |
| `record-tab` |  | View > Record Tab; a tab's context menu | Starts recording the pane of the active tab |
| `record-window` |  | View > Record Window | Starts recording the whole window |
| `redo` | `cmd-shift-z` | Edit > Redo | Redoes |
| `reload-extensions` |  | Wye > Extensions > Reload Extensions | Reloads the installed extensions |
| `remove-extension` | `cmd-backspace` |  | Removes the selected extension |
| `remove-folder-from-project` |  |  | Removes the added folder selected in the file tree |
| `rename` | `f2` | Edit > Rename Symbol… | Renames the symbol everywhere (language server) |
| `reopen-with-encoding` |  | File > Reopen with Encoding… | Lists the encodings and reads the file's bytes again as the one chosen |
| `replace` | `alt-cmd-f` | Edit > Replace | Opens the find bar with the replace field |
| `replace-all` | `cmd-enter` |  | Replaces every match |
| `replace-in-project` | `cmd-shift-h` | Edit > Replace in Project | Opens Find in Project with the replace field |
| `replace-in-results` | `cmd-enter` |  | Replaces in the project search results |
| `restart-language-servers` |  | Help > Restart Language Servers | Restarts the language servers |
| `reveal-in-file-manager` |  |  | Shows the file in Finder or the file manager |
| `reveal-in-file-tree` |  |  | Selects the file in the file tree |
| `reverse-lines` |  | Edit > Lines > Reverse Lines | Reverses the order of the selected lines |
| `review-accept-proposal` |  | review context menu: Accept Proposal | Makes the agent's proposal the cursor is on a comment |
| `review-agent` |  | Git > Talk with Agent About Review, Agent > Talk About Review | Opens the agent's thread about the review open, made when there is none |
| `review-agent-explain` |  | Git > Ask Agent to Explain the Change, Agent > Explain the Change | Asks the agent to explain the change, file by file |
| `review-agent-review` |  | Git > Ask Agent for a Review, Agent > Ask for a Review | Asks the agent for a review: comments proposed on their lines and a summary |
| `review-agent-review-selection` |  | review context menu: Review with Agent | Asks the agent to review the lines selected in the review, a file, or the whole change |
| `review-ask` | `alt-cmd-q` | review context menu: Ask Agent About This | Attaches the lines selected in the review to the agent's next message |
| `review-choose-base` |  | Git > Compare with Another Branch… | Changes what the review compares with, keeping the branch |
| `review-choose-branch` |  | Git > Review Another Branch… | Changes the branch reviewed, keeping what it is compared with |
| `review-collapse-all` |  |  | Folds every file of the review |
| `review-comment` | `alt-cmd-m` |  | Comments on the selected lines |
| `review-comment-cancel` | `escape` |  | Drops the comment being written |
| `review-comment-delete` |  |  | Deletes the review comment the cursor is on |
| `review-comment-reply` |  |  | Starts a reply to the review comment the cursor is on |
| `review-comment-resolve` |  |  | Resolves the review comment the cursor is on, or opens it again |
| `review-comment-save` | `cmd-enter` |  | Saves the comment being written |
| `review-compare` |  | Git > Compare Branches | Reviews one branch against another (asks for both) |
| `review-copy-path` |  |  | Copies the path of the file under the cursor |
| `review-diff` |  |  | Shows the review as a diff |
| `review-discuss-proposal` |  | review context menu: Discuss Proposal | Attaches the agent's proposal the cursor is on to the next message |
| `review-dismiss-proposal` |  | review context menu: Dismiss Proposal | Takes away the agent's proposal the cursor is on |
| `review-expand-all` |  |  | Unfolds every file of the review |
| `review-explain` | `alt-cmd-e` | review context menu: Explain with Agent | Asks the agent to explain the lines selected in the review, a file, or the whole change |
| `review-export-comments` |  | Git > Export Review Comments | Exports the review's comments |
| `review-file-history` |  |  | Shows the history of the file under the cursor |
| `review-filter-all` |  | Git > Review: All Changes | Shows every change of the review |
| `review-filter-reviewed` |  | Git > Review: Reviewed Changes | Shows the changes marked as reviewed |
| `review-filter-unreviewed` |  | Git > Review: Unreviewed Changes | Shows the changes not reviewed yet |
| `review-focus-files` |  |  | Moves the keyboard to the filter of the file list |
| `review-guide` |  | Git > Review Guide | Shows the review as a guide, in steps |
| `review-layout-split` |  |  | Shows the review with the older side at the left |
| `review-layout-unified` |  |  | Shows the review as one column |
| `review-list-down` | `down`, `j` |  | Selects the next file of the list |
| `review-list-leave` | `escape` |  | Clears the filter, or leaves the file list |
| `review-list-open` | `enter`, `down` |  | Opens the selected file of the list |
| `review-list-up` | `up`, `k` |  | Selects the previous file of the list |
| `review-next-change` | `f7` |  | Goes to the next change of the review |
| `review-next-comment` |  |  | Goes to the next comment |
| `review-next-file` | `alt-down` |  | Goes to the next file of the review |
| `review-next-step` |  |  | Goes to the next step of the guide |
| `review-next-unreviewed` |  | Git > Next Unreviewed File | Goes to the next file not yet marked reviewed |
| `review-open` |  | Git > Review Against… | Reviews the changes against a base (asks which) |
| `review-open-file` | `alt-enter` |  | Opens the file under the cursor |
| `review-preview-file` |  |  | Shows the file under the cursor rendered (Markdown, a picture, an SVG, a PDF), on the side the cursor is on |
| `review-previous-change` | `shift-f7` |  | Goes to the previous change of the review |
| `review-previous-file` | `alt-up` |  | Goes to the previous file of the review |
| `review-previous-step` |  |  | Goes to the previous step of the guide |
| `review-refresh` |  |  | Reloads the review |
| `review-regenerate-guide` |  |  | Writes the guide again |
| `review-revert-file` |  |  | Discards the changes of the file under the cursor (asks first) |
| `review-section-changes` |  | Git > Review: Changes | Shows the changes of the review |
| `review-section-commits` |  | Git > Review: Commits | Lists the commits of the review; Enter shows one alone |
| `review-section-discussion` |  | Git > Review: Discussion | Lists the comments of the review, open or resolved |
| `review-send-comments` |  | Git > Send Review Comments to Agent | Sends the review's comments to the agent |
| `review-show-hidden` |  |  | Shows the unchanged lines or the resolved comments folded where the cursor is |
| `review-stage-file` |  |  | Stages the file under the cursor |
| `review-toggle-change-reviewed` |  |  | Marks the change the cursor is in reviewed, or not |
| `review-toggle-file` |  |  | Folds or unfolds the file under the cursor |
| `review-toggle-files` |  |  | Shows or hides the list of files |
| `review-toggle-layout` |  | Git > Review Side by Side | Switches between the unified and the split layout |
| `review-toggle-reviewed` | `space` |  | Marks the file reviewed, or not |
| `review-toggle-step-reviewed` |  |  | Marks the step of the guide the cursor is in reviewed, or not |
| `review-toggle-unchanged` |  | Git > Review: Show Unchanged Lines | Shows every unchanged line of the files, or only those around the changes |
| `run-at-cursor` | `ctrl-shift-r` | Run > Run at Cursor | Runs what the ▶ of the cursor's line stands for: a test, a program, a target |
| `run-at-cursor-with-coverage` |  | Run > Run with Coverage at Cursor | Runs the test of the cursor's line with its coverage tool and shows what it ran ([Code coverage](coverage.md)) |
| `run-last-task` | `alt-cmd-r` | Run > Run Last Task Again | Runs the last task again |
| `save` | `cmd-s` | File > Save | Saves the file |
| `save-all` | `alt-cmd-s` | File > Save All | Saves every changed file |
| `save-as` | `cmd-shift-s` | File > Save As… | Saves the file under another name |
| `save-with-encoding` |  | File > Save with Encoding… | Lists the encodings and saves the file in the one chosen |
| `scroll-down` | `ctrl-down` (macOS) |  | Scrolls down three lines without moving the cursor |
| `scroll-up` | `ctrl-up` (macOS) |  | Scrolls up three lines without moving the cursor |
| `select-all` | `cmd-a` | Selection > Select All | Selects everything |
| `select-all-occurrences` | `cmd-shift-l` | Selection > Select All Occurrences | Selects every occurrence of the selection |
| `select-column-down` | `alt-shift-cmd-down` | Selection > Column Selection > Down | Extends a column selection down |
| `select-column-left` | `alt-shift-cmd-left` | Selection > Column Selection > Left | Extends a column selection left |
| `select-column-right` | `alt-shift-cmd-right` | Selection > Column Selection > Right | Extends a column selection right |
| `select-column-up` | `alt-shift-cmd-up` | Selection > Column Selection > Up | Extends a column selection up |
| `select-document-end` | `cmd-shift-down` |  | Selects to the end of the file |
| `select-document-start` | `cmd-shift-up` |  | Selects to the start of the file |
| `select-down` | `shift-down` |  | Selects down a line |
| `select-larger-syntax-node` | `alt-up` | Selection > Expand Selection | Expands the selection to the enclosing syntax node |
| `select-left` | `shift-left` |  | Selects left a character |
| `select-line-end` | `cmd-shift-right`, `shift-end` |  | Selects to the end of the line |
| `select-line-start` | `cmd-shift-left`, `shift-home` |  | Selects to the start of the line |
| `select-next-occurrence` | `cmd-d` | Selection > Select Next Occurrence | Adds the next occurrence of the selection |
| `select-page-down` | `shift-pagedown` |  | Selects down a page |
| `select-page-up` | `shift-pageup` |  | Selects up a page |
| `select-right` | `shift-right` |  | Selects right a character |
| `select-smaller-syntax-node` | `alt-down` | Selection > Shrink Selection | Shrinks the selection back |
| `select-up` | `shift-up` |  | Selects up a line |
| `select-word-left` | `alt-shift-left` |  | Selects to the previous word |
| `select-word-right` | `alt-shift-right` |  | Selects to the next word |
| `serial-monitor` |  | Run > Serial Monitor… | Opens a serial monitor on a port (asks which) |
| `settings-apply` | `enter`, `tab` |  | Writes what the field of the Settings tab holds |
| `settings-choose-language` |  | The Settings tab's context menu | Chooses the language whose settings the Settings tab shows |
| `settings-edit-in-json` |  | The Settings tab's context menu | Opens `settings.json` at the key of the setting under the pointer or being edited |
| `settings-escape` | `escape` |  | Leaves the field of the Settings tab, else empties its search |
| `settings-focus-search` | `cmd-f` | The Settings tab's context menu | Gives the Settings tab's search the keys |
| `settings-page-down` | `pagedown` |  | Scrolls the Settings tab down a page |
| `settings-page-up` | `pageup` |  | Scrolls the Settings tab up a page |
| `settings-reset-key` |  | The Settings tab's context menu | Removes the setting under the pointer or being edited from `settings.json` |
| `settings-scroll-down` | `down` |  | Scrolls the Settings tab down a little |
| `settings-scroll-up` | `up` |  | Scrolls the Settings tab up a little |
| `sheet-next` | `ctrl-pagedown` | View > Spreadsheet > Next Sheet | Shows the next sheet of a workbook's table |
| `sheet-previous` | `ctrl-pageup` | View > Spreadsheet > Previous Sheet | Shows the previous sheet of a workbook's table |
| `show-incoming-calls` |  | Go > Show Callers | Lists the functions that call the one at the cursor |
| `show-outgoing-calls` |  | Go > Show Calls | Lists the functions the one at the cursor calls |
| `show-subtypes` |  | Go > Show Subtypes | Lists the subtypes of the type at the cursor |
| `show-supertypes` |  | Go > Show Supertypes | Lists the supertypes of the type at the cursor |
| `signature-help` | `cmd-shift-space` |  | Shows the parameters of the call |
| `skip-occurrence` | `cmd-k cmd-d` | Selection > Skip Occurrence | Selects the next occurrence and lets go of the one selected last |
| `soft-redo` | `cmd-shift-u` | Edit > Soft Redo | Redoes what Soft Undo took back |
| `soft-undo` | `cmd-u` | Edit > Soft Undo | Undoes the last move of the selections, or the last edit |
| `sort-lines` |  | Edit > Lines > Sort Lines | Sorts the selected lines |
| `sort-lines-case-insensitive` |  | Edit > Lines > Sort Lines, Ignoring Case | Sorts the selected lines, ignoring case |
| `spawn-task` | `alt-shift-t` | Run > Spawn Task… | Runs a task (asks which) |
| `spell-add-word` |  | Edit > Spelling > Add to Dictionary | Adds the misspelled word at the cursor to your dictionary |
| `spell-add-word-to-project` |  | Edit > Spelling > Add to Project Dictionary | Adds it to the project's dictionary |
| `spell-next` | `cmd-;` | Edit > Spelling > Next Misspelling | Selects the next misspelled word |
| `spell-previous` |  | Edit > Spelling > Previous Misspelling | Selects the previous misspelled word |
| `spell-suggest` | `cmd-shift-;` | Edit > Spelling > Spelling Suggestions… | Lists corrections of the word at the cursor (asks which) |
| `split-down` | `cmd-shift-\` | View > Editor Layout > Split Down | Splits the pane, the new one below |
| `split-right` | `cmd-\` | View > Editor Layout > Split Right | Splits the pane, the new one on the right |
| `statistics-bottom` | `end` |  | Scrolls the Statistics tab to its end |
| `statistics-page-down` | `pagedown` |  | Scrolls the Statistics tab down a page |
| `statistics-page-up` | `pageup` |  | Scrolls the Statistics tab up a page |
| `statistics-refresh` | `cmd-r` |  | Counts the Statistics tab's folder again |
| `statistics-scroll-down` | `down` |  | Scrolls the Statistics tab down a little |
| `statistics-scroll-up` | `up` |  | Scrolls the Statistics tab up a little |
| `statistics-toggle-ignored` |  |  | Counts what `.gitignore` hides too in the Statistics tab, or leaves it out again |
| `statistics-top` | `home` |  | Scrolls the Statistics tab to its top |
| `statistics-up` | `backspace`, `cmd-up` |  | Counts the folder above the Statistics tab's folder |
| `surround-with-template` | `alt-cmd-j` | Edit > Templates > Surround With…; editor context menu | Puts the selected lines inside a template that uses the selected text |
| `swap-case` |  | Edit > Transform > sWAP cASE | Turns capitals small and small letters capital |
| `tab-switcher` | `ctrl-tab` | Go > Switch Tab… | Lists the tabs by when they were last used, the one before chosen; letting Ctrl go opens it |
| `tab-switcher-previous` | `ctrl-shift-tab` |  | The same, starting from the tab used longest ago |
| `telemetry-clear` |  | The telemetry panel's Clear button | Forgets every series and event of this session |
| `telemetry-export` |  | The telemetry panel's Export button | Writes everything measured to a JSON file and opens it |
| `telemetry-reports` |  |  | Opens the telemetry panel on its Reports page |
| `terminal-clear` | `cmd-k` (macOS), `ctrl-shift-k` (not macOS) |  | Clears the terminal |
| `terminal-copy` | `cmd-c` (macOS), `ctrl-shift-c` (not macOS) |  | Copies the terminal's selection |
| `terminal-page-down` | `shift-pagedown` |  | Scrolls the terminal down a page |
| `terminal-page-up` | `shift-pageup` |  | Scrolls the terminal up a page |
| `terminal-paste` | `cmd-v` (macOS), `ctrl-shift-v` (not macOS) |  | Pastes into the terminal |
| `terminal-rename` |  |  | Renames the terminal tab |
| `test-results` |  | Run > Test Results… | Lists the results of the last test run, failures first |
| `test-run-again` |  | Run > Run Last Tests Again | Runs the last test run again |
| `test-run-failed` |  | Run > Run Failed Tests Again | Runs again only the tests that failed |
| `test-show-failures` |  | Run > Show Test Failures | Opens the failures of the last run as excerpts |
| `toggle-block-comment` | `alt-cmd-/` | Edit > Toggle Block Comment | Comments or uncomments the selection as a block |
| `toggle-comment` | `cmd-/` | Edit > Toggle Comment | Comments or uncomments the lines |
| `toggle-extension` |  | Wye > Extensions > Turn Extension Off or On | Turns the selected extension off, or on again |
| `toggle-file-sizes` |  | View > File Sizes in the Tree; the tree's context menu > Show or Hide File Sizes | Shows or hides, beside each entry of the file tree, its size on disk |
| `toggle-file-tree` |  |  | Shows or hides the file tree (status bar button) |
| `toggle-fold` | `alt-cmd-[` | View > Toggle Fold | Folds or unfolds the block at the cursor |
| `toggle-git-panel` |  |  | Shows or hides the Git panel (status bar button) |
| `toggle-inlay-hints` |  | View > Toggle Inlay Hints | Shows or hides inlay hints |
| `toggle-inline-completions` |  |  | Turns inline completions on or off |
| `toggle-keystrokes` | `ctrl-alt-cmd-k` | View > Toggle Keystrokes | Shows or hides the keys being pressed |
| `toggle-minimap` |  | View > Toggle Minimap | Shows or hides the minimap, and keeps the choice in `settings.json` |
| `toggle-performance` |  | View > Performance | Shows or hides the performance panel |
| `toggle-shortcut-hints` | `ctrl-cmd-/` (macOS), `alt-shift-cmd-/` (not macOS) | View > Shortcut Hints | Shows or hides the key of each button beside it |
| `toggle-sidebar` | `cmd-b` | View > Toggle Sidebar | Shows or hides the file tree panel |
| `toggle-spell-check` |  | Edit > Spelling > Check Spelling | Turns spell checking on or off for this run |
| `toggle-tab-moves-focus` | `ctrl-m` (`alt-cmd-m` outside macOS) | Help > Accessibility > Tab Moves Focus | Makes Tab move between controls instead of indenting, or indent again |
| `toggle-telemetry` |  | View > Telemetry | Shows or hides the telemetry panel |
| `toggle-terminal` | `` ctrl-` `` | View > Terminal Panel | Shows or hides the terminal panel |
| `toggle-update` |  | A click on the status bar's Update item | Shows or hides the card of the newer Wye that was found |
| `toggle-wrap` | `alt-z` | View > Toggle Soft Wrap | Turns soft wrap on or off |
| `toggle-zen-mode` | `ctrl-cmd-z` (`alt-shift-cmd-z` outside macOS) | View > Zen Mode, status bar button | Turns zen mode on or off: the text alone, in a column in the middle |
| `toggle-zoom` | `shift-escape` | View > Zoom Pane, tab context menu, tab bar button | Gives the active pane the room of every pane and dock, or gives it back |
| `transpose` | `ctrl-t` (macOS) | Edit > Transform > Transpose | Swaps the characters around the cursor, or the texts of the selections |
| `tree-collapse` | `left` |  | Collapses the selected folder |
| `tree-copy` | `cmd-c` |  | Copies the selected file |
| `tree-cut` | `cmd-x` |  | Cuts the selected file |
| `tree-duplicate` | `cmd-d` |  | Duplicates the selected file |
| `tree-expand` | `right` |  | Expands the selected folder |
| `tree-new-file` | `cmd-n` |  | Creates a file in the selected folder |
| `tree-new-folder` | `alt-cmd-n` |  | Creates a folder in the selected folder |
| `tree-next` | `down` |  | Selects the next row of the file tree |
| `tree-open` | `enter` |  | Opens the selected file, or opens or closes the folder |
| `tree-paste` | `cmd-v` |  | Pastes the cut or copied file here |
| `tree-previous` | `up` |  | Selects the previous row of the file tree |
| `tree-rename` | `f2` |  | Renames the selected file |
| `tree-select-all` | `cmd-a` |  | Selects every entry the file tree shows |
| `tree-select-next` | `shift-down` |  | Adds the next row to the file tree's selection |
| `tree-select-previous` | `shift-up` |  | Adds the previous row to the file tree's selection |
| `tree-trash` | `cmd-backspace`, `delete` | Tree context menu > Move to Trash | Moves the selected files to the Trash |
| `trim-trailing-whitespace` |  | Edit > Lines > Trim Trailing Whitespace | Removes blanks at the end of lines |
| `trust-folder` |  | Help > Trust This Folder… | Trusts the project folder to run its own programs (asks first); enabled when a language server or git waits for it |
| `undo` | `cmd-z` | Edit > Undo | Undoes your last edit; in the hex editor, the last byte changed |
| `unique-lines` |  | Edit > Lines > Remove Duplicate Lines | Removes duplicate lines from the selection |
| `update-copy-command` |  | The update card's Copy Update Command | Unstable channel: copies `git pull && make release` |
| `update-extension` |  | Wye > Extensions > Update Extension | Installs the registry's newer version of the selected extension |
| `update-skip` |  | The update card's Skip This Version or Skip These Commits | Takes the newer Wye that was found out of the status bar until the next one |
| `update-view` |  | The update card's View Release or View Changes | Opens the release's page, or the comparison of the commits, in the browser |
| `voice-cancel` | `escape` while recording | Edit > Voice > Cancel Recording | Drops the recording, or the transcription under way |
| `voice-choose-language` |  | Edit > Voice > Choose Language… | Chooses the language voice input transcribes |
| `voice-choose-microphone` |  | Edit > Voice > Choose Microphone… | Chooses the recording device for voice input |
| `voice-command` | `ctrl-alt-c` | Edit > Voice > Voice Command | Starts a spoken command; again, stops and runs it. See [Voice input](voice-input.md) |
| `voice-delete-models` |  | Edit > Voice > Delete Downloaded Voice Models… | Deletes the downloaded Whisper models (asks first) |
| `voice-dictate` | `ctrl-alt-d` | Edit > Voice > Dictate | Starts dictating; again, stops and types what was said |
| `voice-menu` |  |  | Opens the voice input menu of the status bar |
| `voice-restart` |  | Edit > Voice > Restart the Voice Server | Starts `whisper-server` again |
| `voice-stop` | `enter` while recording | Edit > Voice > Stop and Transcribe | Ends the recording and sends it |
| `wrap-paragraph` | `alt-q` | Edit > Lines > Wrap Paragraph | Fills the paragraph's lines up to `paragraph_width` columns |

## Limits

- The menu bar is macOS only.
- Actions with an argument cannot be chosen from the command palette.
- The palette lists every action, also those that only make sense in a panel or a list
  (`picker-next`, `grid-up`); run elsewhere they do nothing.
