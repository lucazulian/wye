# Phase 8: terminal and tasks

A terminal in a panel at the bottom, or in any pane, and tasks that run in it.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): the Wye build and a full-screen program such
as htop run flawlessly in the integrated terminal. **Met**, as far as screenshots can tell:
`make` as a task, htop, vim, zsh, emoji and CJK text were run and inspected that way. Nobody
has worked in it for a day yet.

## Using it

| Keys | Action |
| --- | --- |
| Ctrl+\` | Show or hide the terminal panel |
| Cmd+T (Ctrl+Shift+T on Linux) | New terminal, from a terminal |
| Cmd+C, Cmd+V, Cmd+K (Ctrl+Shift on Linux) | Copy, paste, clear |
| Shift+PageUp, Shift+PageDown | Scroll back |
| Cmd+click | Open a `file:line:column` or a link |
| Alt+Shift+T | Run a task |
| Alt+Cmd+R | Run the last task again |

Shift+drag selects when the program in the terminal uses the mouse. "Open in Terminal" is in
the menus of the editor, the tabs and the file tree.

Tasks are in `.wye/tasks.json` in the project and `tasks.json` in the configuration folder:

```jsonc
[
    { "label": "test", "command": "make", "args": ["test"], "cwd": "", "env": { "CI": "1" } }
]
```

`command` is a line for the shell; `args` are passed as they are. A project's tasks run only
when chosen.

## Design

- `platform/pty.c` starts the shell as a login shell on a new pseudo-terminal, in a session of
  its own. Its output has a bounded queue: a program that prints faster than Wye reads is held
  back by the kernel, and the window keeps answering.
- `term/term.c` (parser, cells, scrollback) was already there; `term/keys.c` turns keys and
  mouse events into what programs expect.
- `app/terminal.c` draws the cells with the editor's glyphs. Lines and blocks (U+2500 to
  U+259F) are drawn as rectangles so that they join.
- Every key goes to the program except the terminal's own and, on macOS, those with Cmd.

## Verification

- `tests/test_terminal.c`: a real shell, window size, exit codes, output limits, keys, tasks.
- `make smoke-terminal`: a command typed in `sh`, a file written with `vi`, a task.

## Limits

- Lines are not laid out again when the width changes.
- Icons of Nerd Fonts show as boxes unless such a font is set.
- No images, and no search in the scrollback. Closing Wye ends what runs in its terminals.
