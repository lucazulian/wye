# Terminal and tasks

Wye has a terminal in a panel, below the editors by default. You can open several terminals
side by side as tabs. Tasks are commands you name in a `tasks.json` file and run in a terminal
with a key.

![A shell in the dock under a file: ls, wc and git log](screenshots/terminal.png)

In this document "Cmd" means Command on macOS and Control on Linux. The terminal's own keys
differ more between the two, because on Linux Control belongs to the program running in the
terminal.

## Using the terminal

Press Ctrl+\` to show the terminal panel. If it has no terminal yet, a new shell starts in the
project folder. Press Ctrl+\` again to hide the panel. The terminal icon on the right of the
status bar and View > Terminal Panel do the same.

In a [remote project](remote-development.md) a new terminal is a shell on the far side, in the
remote folder, opened through `ssh -t` or `docker exec -it`; tasks run there too.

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
| Cmd+F | Ctrl+Shift+F | Find in the output (see below) |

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

### Finding in the output

Cmd+F (Ctrl+Shift+F on Linux; Edit > Find, or Find in the terminal's context menu) opens the
find bar over the terminal. It searches the screen and the whole scrollback as you type. The
bar has no replace field there. A selection of one line becomes the query.

- Every match is highlighted; the chosen one is stronger, and the bar shows its number and the
  count (`3/7`).
- The newest match, nearest the end of the output, is chosen first, and the view scrolls to it.
- Enter (or Cmd+G) goes to the next match down, Shift+Enter (or Cmd+Shift+G) to the one above,
  wrapping around at either end.
- The bar's options work as in the editor: Alt+Cmd+C matches case, Alt+Cmd+W whole words,
  Alt+Cmd+R takes the query as a regular expression (see [Editing](editing.md)). Without the
  case option, only ASCII letters are matched without regard to case.
- A match can run across rows the terminal wrapped, but never across a real line break.
- The matches follow new output: they are found again once the output stops arriving.
- Escape in the find field closes the bar. At most 10,000 matches are shown.

### Resizing

When the terminal gets narrower or wider, its lines are laid out again for the new width
(reflow): a line the terminal had wrapped becomes one row again when there is room, and a long
line is cut again at the new edge, in the scrollback as well. The cursor stays on the character
it was on. Lines that ended with a real line break stay separate. A full-screen program (vi,
htop) gets the new size and draws its screen again; what it showed is only cut or extended. A
selection is cleared, and the view goes back to the end of the output.

### Pictures

Programs that draw pictures in a terminal can do so in Wye's, with either of the two ways they
use: sixel (as `img2sixel`, `chafa -f sixels`, gnuplot's `sixel` output or matplotlib's sixel
backends do) and the kitty graphics protocol (as `kitten icat`, `timg -pk`, `chafa -f kitty` or
`viu` do). A picture lies over the cells from the cursor, as many as its pixels take at the
terminal's cell size, and scrolls with the text, into the scrollback too. Text written over a
cell takes the place of the picture there; clearing the screen clears the pictures.

- **Sixel** (`ESC P ... q ... ESC \`): the 16 colors of the VT340 to start with, up to 256 color
  registers in RGB or HLS, raster attributes, repeats, and a transparent background when the
  sequence's second parameter is 1. The cursor ends on the line below the picture, at the
  column it started from.
- **Kitty** (`ESC _G ... ESC \`): pictures sent in the escape sequence itself (`t=d`), in RGB
  (`f=24`), RGBA (`f=32`) or PNG (`f=100`), compressed with zlib or not (`o=z`), in one piece
  or in chunks (`m=1`). Actions: transmit (`a=t`), transmit and show (`a=T`), show one sent
  before by its id (`a=p`), query (`a=q`) and delete (`a=d` with `d=a`, `d=A`, `d=i` or `d=I`).
  `c` and `r` give the size in cells, `C=1` keeps the cursor where it was, and `q` quiets the
  answers. Without `C=1` the cursor ends on the picture's last row, just right of it.

Programs find out that pictures work, and how big a cell is, by asking: the terminal answers
the device attributes query with sixel among its features (`ESC [ ? 62 ; 4 ; 22 c`), the
XTSMGRAPHICS query with 256 color registers and the largest picture, the kitty query with `OK`,
and `CSI 14 t`, `CSI 16 t` and `CSI 18 t` with the size of the text area in pixels, of a cell
in pixels, and of the text area in cells.

A picture is cut at 4096 pixels a side. Every picture together takes at most 256 MB; past that
the oldest no longer on screen or in the scrollback are forgotten first, and a picture that
does not fit is not shown. A sequence longer than 32 MB (96 MB for a kitty picture sent in
chunks) is dropped.

### Context menu

Right-click in a terminal for Copy, Paste, Find, Clear, New Terminal, Rename… and Close.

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
| `find` | Cmd+F (Linux, in a terminal: Ctrl+Shift+F) | Edit > Find; terminal menu: Find | Finds in the output of the terminal in front |
| `find-next`, `find-previous` | Cmd+G, Cmd+Shift+G; Enter, Shift+Enter in the bar | | The next match down, or up |
| `close-tab` | Cmd+W (Linux, in a terminal: Ctrl+Shift+W) | Terminal menu: Close | Closes the terminal and ends what runs in it |
| `spawn-task` | Alt+Shift+T | Run > Spawn Task… | Chooses a task, or types a command, to run |
| `run-last-task` | Alt+Cmd+R | Run > Run Last Task Again | Runs the last task again |
| `edit-tasks` | | Run > Edit Project Tasks | Opens the project's `tasks.json` |
| `run-at-cursor` | Ctrl+Shift+R in the editor | Run > Run at Cursor; editor menu | Runs what the ▶ of the cursor's line stands for (see below) |
| `run-at-cursor-with-coverage` | Alt+click on the ▶ | Run > Run with Coverage at Cursor; the ▶'s menu; editor menu | Runs the test with its coverage tool, and shows the lines it ran ([Code coverage](coverage.md)) |
| `debug-at-cursor` | Alt+F5 in the editor | Run > Debug at Cursor; editor menu | Debugs it, when it can be debugged |
| `test-run-again` | | Run > Run Last Tests Again | Runs the last test run again |
| `test-run-failed` | | Run > Run Failed Tests Again | Runs only the tests that failed in the last run |
| `test-results` | | Run > Test Results… | Lists the results of the last run; choosing one goes to the test |
| `test-show-failures` | | Run > Show Test Failures | Opens the failures of the last run again |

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
the list shows both, each with its command, and the one you choose runs. Text you type and run
with Enter is a command: it runs one of your own tasks when it is the label of one, and never a
project's task of that name.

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
        // Optional: the coverage report the command writes (LCOV, Cobertura XML or a Go
        // cover profile), read when the task ends and shown beside the lines. A relative
        // path starts at the project folder. Default: none.
        "coverage": "build/coverage/lcov.info",
    },
    {
        "label": "format this file",
        "command": "clang-format -i \"$WYE_FILE\"",
    },
]
```

A task with `"coverage"` has the report it names read when its command ends, whatever its exit
code; when there is no such file the status bar says so. See [Code coverage](coverage.md).

A task can also write a UF2 firmware file to a board over USB and open a serial monitor, with
`"flash"` and `"monitor"`; such a task needs no `command`. See
[Boards and microcontrollers](embedded.md#tasks-that-flash-and-monitor).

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

## The project's Python environment

In a project that has a Python environment, new terminals, tasks and the ▶ of the gutter run
in it: `VIRTUAL_ENV` is set (`CONDA_PREFIX` for conda) and the environment's `bin` is first in
`PATH`, so `python` is the project's. The prompt is not changed. `"python":
{ "activate_in_terminal": false }` in the settings turns this off. A folder that is not
trusted does not have its own environment used. See [Python](python.md#terminals-and-tasks).

## Run buttons in the gutter

Some files show a ▶ in the gutter, beside a line that can be run: a test, a group of tests, a
program's entry point, a Makefile target. Clicking it runs the command in a terminal tab of the
dock, from the file's folder. With the cursor on such a line, Ctrl+Shift+R (Run > Run at
Cursor, or the editor's context menu) does the same from the keyboard, and Alt+F5 (Run > Debug
at Cursor) starts the debugger on it instead, where that is possible.

| File | Where the ▶ is | What runs | Results | Debug |
| --- | --- | --- | --- | --- |
| Python | Functions named `test…` at the top of a module, `Test…` classes and their `test…` methods (decorated or not); `if __name__ == "__main__":` | `PYTHON -m pytest FILE::NAME` (`FILE::CLASS::NAME` for a method), with a JUnit report; `PYTHON FILE` for the entry point | Yes, JUnit XML | With debugpy: pytest on that test, or the script |
| Rust | Functions with `#[test]` or an attribute ending in `test` (`#[tokio::test]`); a module after `#[cfg(test)]`; `fn main` at the top of a file | `cargo test NAME`, `cargo test MODULE::`, `cargo run` | Yes, from cargo test's output | No |
| Go | `func TestX`, `func BenchmarkX`, `func main` | `go test -v -run '^TestX$' .`, `go test -run '^$' -bench '^BenchmarkX$' .`, `go run .` | Yes, from `go test -v`'s output | No |
| JavaScript, TypeScript (Jest, Vitest) | `test(...)`, `it(...)` and `describe(...)` whose name is a string, also as `test.only`, `it.skip`, `describe.each`... | From the folder of the nearest `package.json` that names the runner: `npx jest --json --outputFile=REPORT --testLocationInResults --runTestsByPath FILE -t NAME` or `npx vitest run --reporter=default --reporter=json --outputFile.json=REPORT FILE -t NAME` | Yes, Jest's JSON report (Vitest writes the same) | No |
| Makefile | Each target, except special targets (starting with `.`), pattern rules (with `%`) and targets made of variables | `make TARGET`, or `make -f FILE TARGET` when the file is not named `Makefile`, `makefile` or `GNUmakefile` | No | No |
| LaTeX | The `\documentclass` line | `latexmk -pdf -interaction=nonstopmode -halt-on-error FILE` | No | No |

`PYTHON` is the project's interpreter, not `python3`: the one of its `.venv`, or whichever
[Python](python.md) says the project uses. The tab's name says `python`.

For JavaScript and TypeScript, the runner is the one named by the nearest `package.json` above
the file, up to the project's folder: its `scripts.test` first (`"vitest"`, `"jest --ci"`),
else its `devDependencies` and then its `dependencies`. Vitest wins when both are named. The
command runs from that file's folder, so a project with several packages runs each test with
its own package's runner and configuration. `-t` filters by the test's full name: a test runs
when its name ends the full name ("describe name test name"), a `describe` runs every test in
it. Without a `package.json` that names one of the two, the status bar says so and nothing
runs. The tab's name says `jest` or `vitest` and the file's name.

The test runners themselves (pytest, cargo, go, jest, vitest) are not part of Wye: they must be
installed (pytest in the project's environment, jest and vitest in the package's
`node_modules`, run through `npx`) and on the `PATH` of the shell. `cargo test NAME` runs every test whose path contains NAME, as cargo
does.

### Test results

A run that reports results (a test, not a program) is watched until it ends. The keyboard stays
in the editor; the run's terminal tab shows in the dock. Then:

- The status bar says how it went: "tests: 3 passed, 1 failed, 0 skipped", or "tests: no
  results (exit code N)" when the runner reported nothing (it is not installed, or the file
  does not build).
- The ▶ of each test in the run turns green when it passed and red when it failed (a class or
  module is red when one of its tests failed). They go back to gray when a new run starts.
- When something failed, a "Test Failures" tab opens with the lines of each failure and its
  message after the line. The place is the one the runner names (an assertion's line, from Rust
  and Go), else the test's own line. Alt+Enter in it opens the file there (see
  [Search](search.md)).
- Run > Test Results… lists every result, failures first, with the first line of its message
  or its duration; choosing one moves the cursor to the test.
- Run > Run Failed Tests Again runs, one after the other in one terminal, the ▶ commands of the
  tests that failed, found by their names in the files of the run. Run > Run Last Tests Again
  repeats the last run as it was.

Only the last run is kept. pytest writes its JUnit report to a temporary file (`--junitxml`),
and Jest and Vitest their JSON report (`--outputFile`), which Wye reads and removes when the run
ends. In Jest's report a test's place is the line Jest gives (`--testLocationInResults`), else
the first line of the failure's stack in the test's file; a file that fails before any test
runs (it does not compile) is one failed result named after the file.

### Debugging from the gutter

Debug at Cursor uses the ▶'s debug configuration, as if it were one of `.wye/debug.json` (see
[Debugger](debugger.md)): for Python, `debugpy` running pytest on the test, or the script, from
the file's folder. Rust, Go, JavaScript and TypeScript have none built in: use a configuration
of your own there.

### Your own

A language added by an extension, or a grammar of your own, can bring its own `runnables.scm`
query, with run commands, a results format and a debug configuration (`{python}` in them is
the project's interpreter; see
[extensions.md](extensions.md) and [languages.md](languages.md)). The `WYE_` variables are not
set for these commands.

## Settings

`terminal` gives terminals a font, a size and a line height of their own; without them they
use the text's (`font`, `font_size`, `line_height`), so Cmd+= and Cmd+- zoom them too. The font
should be monospaced: a cell is as wide as its space. `cursor_shape` is the cursor's shape
until the program in the terminal asks for one (vi and shells often do); unfocused, the cursor
is always an outline. `max_scroll_history_lines` is how many lines a terminal keeps above its
screen; it applies to terminals opened after the change, and 0 keeps none. `scrollbar.show:
"never"` hides the scroll bar shown while scrolled back; with `"auto"` it shows while the terminal
scrolls or the pointer is over its edge, then fades. Where the panel goes is set with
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

- Icons of Nerd Fonts show as boxes unless such a font is set.
- Pictures: kitty pictures from a file, a temporary file or shared memory (`t=f`, `t=t`,
  `t=s`) are refused, as are animation frames, Unicode placeholders, relative placements and
  the delete kinds other than all and by id. Cropping, offsets within a cell, placement ids and
  z-index are read and not used: a picture is always shown whole, from the top left of its
  cell, above the text's background. When the width changes and lines are laid out again, the
  cells under a picture move with the text like any other cells, so a picture on a line cut
  in two comes apart; the picture is not laid out again.
- How pictures look on screen is checked by the application test, not by a person against
  each of the programs named above.
- Closing Wye ends what runs in its terminals.
- JavaScript and TypeScript tests run with Jest or Vitest only (not Mocha, Jasmine, AVA, the
  test runners of Node, Deno or Bun), through `npx`, and only for tests whose name is a plain
  string: a template literal or a name built at run time has no ▶. Jest counts the tests of the
  file that `-t` leaves out as skipped, so a run of one test says "N skipped" for the others.
  The ▶ of a test whose name is also another test's ending (`"adds"` and `"also adds"`) runs
  both. Both runners are checked by hand against Jest 29 and Vitest 3 installed with npm; the
  application tests use the commands Wye writes, not the runners.
- Tasks have no variables of their own (such as `${file}`); use the `WYE_` environment variables.
