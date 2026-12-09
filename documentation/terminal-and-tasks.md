# Terminal and tasks

Wye has a terminal in a panel, below the editors by default. You can open several terminals
side by side as tabs. Tasks are commands you name in a `tasks.json` file and run in a terminal
with a key.

In this document "Cmd" means Command on macOS and Control on Linux. The terminal's own keys
differ more between the two, because on Linux Control belongs to the program running in the
terminal.

## Using the terminal

Press Ctrl+\` to show the terminal panel. If it has no terminal yet, a new shell starts in the
project folder. Press Ctrl+\` again to hide the panel. The terminal icon on the right of the
status bar and View > Terminal Panel do the same.

Each terminal is a tab of the panel. Its title is the one the program sets (usually the current
folder or command), or a name you give it with Rename… in its context menu. Typing `exit` in a
shell closes its tab. When a program ends with an error, or a task ends, the tab stays open with
the exit code on its last line.

Open in Terminal starts a shell in the folder of the file or folder it is used on. It is in the
context menus of the editor, the tabs, the file tree and the previews, and in the Run menu.

### Keys

| Key on macOS | Key on Linux | Action |
| --- | --- | --- |
| Ctrl+\` | Ctrl+\` | Show the terminal panel, move to it, hide it |
| Cmd+T, Cmd+N | Ctrl+Shift+T | New terminal (while in a terminal) |
| | Ctrl+Shift+W | Close the terminal |
| Cmd+C | Ctrl+Shift+C | Copy the selection |
| Cmd+V | Ctrl+Shift+V | Paste |
| Cmd+K | Ctrl+Shift+K | Clear the screen and the scrollback |
| Shift+PageUp, Shift+PageDown | Shift+PageUp, Shift+PageDown | Scroll back and forward by a screen |
| Alt+Shift+T | Alt+Shift+T | Run a task |
| Cmd+click | Ctrl+click | Open a file or a web address under the pointer |

Every other key goes to the program in the terminal. On macOS, keys with Command go to Wye
instead, so the usual Wye shortcuts keep working there. On Linux, Control keys go to the program,
except the ones in the table.

### Mouse

- Drag to select. Double-click selects a word, triple-click a line.
- When the program in the terminal uses the mouse (htop, vim with `mouse=a`), clicks go to it;
  hold Shift to select text instead.
- The wheel scrolls back through the output. A full-screen program that does not use the mouse
  receives Up and Down keys instead. While you read further up, new output does not move the
  view.
- Cmd+click (Ctrl+click on Linux) on `http://` or `https://` addresses opens them in the
  browser. On a path such as `src/a.c:12:3` it opens the file at that line and column. Relative
  paths are taken from the folder the terminal was started in, not the shell's current folder.

### Context menu

Right-click in a terminal for Copy, Paste, Clear, New Terminal, Rename… and Close.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-terminal` | Ctrl+\` | View > Terminal Panel | Shows the panel, moves to it, hides it |
| `new-terminal` | Cmd+T, Cmd+N in a terminal (Linux: Ctrl+Shift+T) | Run > New Terminal; terminal menu | Starts a shell in the project folder |
| `open-in-terminal` | | Run > Open in Terminal; editor, tab, file tree and preview menus | Starts a shell in the folder of the file |
| `terminal-copy` | Cmd+C in a terminal (Linux: Ctrl+Shift+C) | Terminal menu | Copies the selection |
| `terminal-paste` | Cmd+V in a terminal (Linux: Ctrl+Shift+V) | Terminal menu | Pastes |
| `terminal-clear` | Cmd+K in a terminal (Linux: Ctrl+Shift+K) | Terminal menu | Clears the screen and the scrollback |
| `terminal-rename` | | Terminal menu: Rename… | Names the terminal; an empty name gives back the program's title |
| `terminal-page-up` | Shift+PageUp in a terminal | | Scrolls back a screen |
| `terminal-page-down` | Shift+PageDown in a terminal | | Scrolls forward a screen |
| `close-tab` | Cmd+W (Linux, in a terminal: Ctrl+Shift+W) | Terminal menu: Close | Closes the terminal and ends what runs in it |
| `spawn-task` | Alt+Shift+T | Run > Spawn Task… | Chooses a task, or types a command, to run |
| `run-last-task` | Alt+Cmd+R | Run > Run Last Task Again | Runs the last task again |
| `edit-tasks` | | Run > Edit Project Tasks | Opens the project's `tasks.json` |

### The shell and its environment

- The shell is the one in `$SHELL` when it is an absolute path, else `/bin/sh`. It starts as a
  login shell (`-l`), in the project folder.
- The terminal sets `TERM=xterm-256color`, `COLORTERM=truecolor` and `TERM_PROGRAM=Wye`.
- `PATH` is your `PATH` with these folders added after it: `/opt/homebrew/bin`,
  `/usr/local/bin`, `~/.cargo/bin`, `~/.local/bin`, `~/go/bin`, `~/.asdf/shims`,
  `~/.local/share/mise/shims`, `~/.ghcup/bin`, `~/.elan/bin` and `~/.opam/default/bin`.
- Everything else is inherited from Wye's own environment.
- The terminal keeps 10,000 lines of scrollback (`terminal.max_scroll_history_lines`).
- Colors come from the theme (see [themes.md](themes.md)), and the font is the editor's font.
  Box-drawing characters (U+2500 to U+259F) are drawn by Wye so that they join up.

## Tasks

A task is a named command. Press Alt+Shift+T (Run > Spawn Task…): a list shows every task with
the start of its command. Choose one and it runs in a new terminal tab, named after the task.
You can also type any command in the list and press Enter: it runs the same way.

Alt+Cmd+R (Run > Run Last Task Again) runs the last task or command again. When nothing has run
yet in this session, it opens the list. Running a task again replaces the tab of its last run,
if that run has ended.

When a task ends, the status bar says "LABEL: done (0)" or "LABEL: failed (CODE)", and the tab
title starts with "ok" or "x".

### tasks.json

Tasks are read from two files, each time the list opens:

1. `.wye/tasks.json` in the project folder. Run > Edit Project Tasks opens it, and creates it
   with an example when it does not exist.
2. `tasks.json` in the configuration folder (see [settings.md](settings.md)): your own tasks, for
   every project.

The project's tasks come first in the list. When both files have a task with the same label,
the project's one runs.

The file is a JSON list. Comments and trailing commas are allowed.

```jsonc
[
    {
        // The name in the list. Default: the command.
        "label": "test",
        // Required: a line for the shell, run as `$SHELL -lc "..."`. Pipes, `&&`
        // and $VARIABLES work here. A task without a command is ignored.
        "command": "make",
        // Optional: words added after the command. Each one is quoted, so the shell
        // takes it as it is: no $VARIABLES, no wildcards. Default: none.
        "args": ["test", "FILTER=rope"],
        // Optional: the folder to run in. Empty or absent: the project folder.
        // A relative path starts at the project folder. Default: "".
        "cwd": "",
        // Optional: environment variables for this task, as strings. Default: none.
        "env": { "CI": "1" },
    },
    {
        "label": "format this file",
        "command": "clang-format -i \"$WYE_FILE\"",
    },
]
```

Every task, and every command typed in the list, also gets these variables, taken from the text
tab in front when it is started:

| Variable | Value |
| --- | --- |
| `WYE_ROOT` | The project folder |
| `WYE_FILE` | The path of the file in front (for an excerpt, the file it comes from) |
| `WYE_ROW` | The line of the cursor, from 1 |
| `WYE_COLUMN` | The column of the cursor, from 1 |
| `WYE_SELECTED_TEXT` | The selected text, up to 4096 bytes |

`WYE_FILE`, `WYE_ROW` and `WYE_COLUMN` are absent when the tab in front is not a saved file.
Use the variables in `command`, not in `args`, since `args` are quoted. A task's `env` cannot
replace `TERM`, `COLORTERM`, `TERM_PROGRAM`, `PATH` or the `WYE_` variables.

### Tasks of a project

A project's tasks are command lines written by somebody else. Wye never runs one by itself: a
task runs only when you choose it in the list, where its command is shown. Run Last Task Again
only repeats what you chose in the current session.

## Run buttons in the gutter

Some files show a ▶ in the gutter, beside a line that can be run. Clicking it runs the command in
a new terminal tab, from the file's folder.

| File | Where the ▶ is | What runs |
| --- | --- | --- |
| Makefile | Each target, except special targets (starting with `.`), pattern rules (with `%`) and targets made of variables | `make TARGET`, or `make -f FILE TARGET` when the file is not named `Makefile`, `makefile` or `GNUmakefile` |
| LaTeX | The `\documentclass` line | `latexmk -pdf -interaction=nonstopmode -halt-on-error FILE` |

A language added by an extension can bring its own `runnables.scm` query with run commands (see
[extensions.md](extensions.md) and [languages.md](languages.md)). The `WYE_` variables are not
set for these commands.

## Settings

`terminal` gives terminals a font, a size and a line height of their own; without them they
use the text's (`font`, `font_size`, `line_height`), so Cmd+= and Cmd+- zoom them too. The font
should be monospaced: a cell is as wide as its space. `cursor_shape` is the cursor's shape
until the program in the terminal asks for one (vi and shells often do); unfocused, the cursor
is always an outline. `max_scroll_history_lines` is how many lines a terminal keeps above its
screen; it applies to terminals opened after the change, and 0 keeps none. `scrollbar.show:
"never"` hides the scroll bar shown while scrolled back. Where the panel goes is set with
`panel_positions` (see [settings.md](settings.md) for the other panels). The colors are the
theme's `terminal_background`, `terminal_foreground` and the sixteen `terminal_ansi_*` colors
(see [Themes](themes.md)).

```jsonc
{
    "terminal": {
        "font": "",            // a family name or a path; default: "" (the text font)
        "font_size": 0,        // points, 6..72, 0 follows font_size; default: 0
        "line_height": 0,      // 1.0..3.0, 0 follows line_height; default: 0
        "cursor_shape": "block", // "block", "bar", "underline" or "hollow"; default: "block"
        "max_scroll_history_lines": 10000, // 0..100000; default: 10000
    },
    "panel_positions": {
        // "left", "right", "top" or "bottom" ("up" and "down" also work).
        // Absent: below the editors.
        "terminal": "bottom",
    },
}
```

## How it works

- Each terminal runs its program on a pseudo-terminal of its own, in a session of its own.
- A program that prints faster than Wye can draw is held back rather than freezing the window.
- Text is pasted as one bracketed paste when the program asks for it; escape characters in the
  pasted text are dropped, so a paste cannot end early and type commands.

## Limits

- Lines are not laid out again when the terminal's width changes.
- Icons of Nerd Fonts show as boxes unless such a font is set.
- No images in the terminal, and no search in the scrollback.
- Closing Wye ends what runs in its terminals.
- Tasks have no variables of their own (such as `${file}`); use the `WYE_` environment variables.
