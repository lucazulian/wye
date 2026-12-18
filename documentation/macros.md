# Macros

A macro is what you did at the keyboard, kept so that it can be done again. Start a
recording, edit one line the way every line should be edited, stop, and play the macro back
on the other lines. A macro can be saved under a name, run later from a list, and bound to a
key.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `macro-toggle-recording` | Ctrl+Q on macOS, Ctrl+Alt+Q elsewhere | Edit > Macros > Start or Stop Recording | Starts recording a macro, or stops |
| `macro-play` | Ctrl+Shift+Q on macOS, Ctrl+Alt+Shift+Q elsewhere | Edit > Macros > Play Back | Plays back the macro last recorded |
| `macro-save` | | Edit > Macros > Save… | Asks a name and saves the macro last recorded under it |
| `macro-run` | | Edit > Macros > Run… | Lists the saved macros and runs the one chosen |
| `macro-run:NAME` | | | Runs the saved macro `NAME`; for `keymap.json` |

While a macro is recorded the status bar says `Recording macro` in red, in every window; a
click on it stops the recording. Starting a recording forgets the macro recorded before.
Play Back and Save… are greyed out while recording and when nothing was recorded.

### What is recorded

A macro is a list of steps of two kinds:

- **an action**, each time a key runs one (`move-line-end`, `delete-line`, `find`,
  `picker-confirm`...), and each time an item is chosen from the menu bar or from a context
  menu;
- **text**, as it is typed, wherever it goes: a file, the find bar, a question, the field of
  a panel.

So a macro may open the find bar, type what to look for, close it and write over the match;
or open the command palette, type a command's name and press Enter. The steps are what was
done, not which keys did it: a macro recorded with one keymap plays the same with another.

Not recorded:

- the mouse: clicks, drags and scrolling. Place the cursor with the keys while recording;
- the macro actions themselves (`macro-toggle-recording`, `macro-play`, `macro-save`).
  `macro-run:NAME` from a key is recorded, as one step: a macro can run a saved one;
- the keys that move in an open context menu; what is chosen there is the step;
- what is typed into a terminal, and what is typed as a password;
- what a script, the control socket, an extension or a spoken command runs.

### Playing back

Play Back runs the steps in order, in the window where it was asked, starting from where the
cursors are. Text is typed one character at a time, so brackets get their pair, lines their
indentation and several cursors each their copy, as when it was typed.

Everything the macro changes in the file it was started in is **one undo step**: one Undo
takes it all back, with the cursors where they were. An Undo recorded in the macro takes
back what the macro did until then, and what follows is a step again.

A step whose action does not exist stops the macro there, and the status bar says which
step. An action that has nothing to do where the macro has got to (Find Next with no match)
does nothing, as from its key, and the macro goes on.

### Saved macros

Save… writes the macro last recorded as `macros/NAME.json` in the configuration folder
(`~/.config/wye/macros/`, see [Settings](settings.md)). A name is 1 to 37 letters, digits,
`-`, `_` or `.`, and does not start with a `.`. Saving under a name that is taken asks before
replacing the file. To delete or rename a macro, delete or rename its file.

Run… lists the saved macros; type to filter, Enter runs one. To run one from a key, bind
`macro-run:NAME` in `keymap.json` (see [Keymap](keymap.md)):

```jsonc
[
    {
        "context": "editor",
        "bindings": {
            "f6": "macro-run:semicolon"
        }
    }
]
```

Macros are read from the configuration folder only, never from a project.

### The file

A macro file is a JSON list of steps, each `{"action": "NAME"}` or `{"text": "..."}`. It
can be written or changed by hand; comments and trailing commas are let through, as in the
other files, and other members of a step are ignored. This macro ends the line with a
semicolon and goes to the next one:

```jsonc
[
    {"action": "move-line-end"},
    {"text": ";"},
    {"action": "move-down"}
]
```

An action is written as in `keymap.json`, with its argument when it has one
(`"open-project:/Users/me/notes"`, `"macro-run:other"`). The names are in
[Commands and menus](commands-and-menus.md). A file that is not such a list is not run: the
status bar says what is wrong and at which step.

There are no settings.

## Limits

- The mouse is not recorded, and neither is anything that does not come from a key, a menu
  or typed text.
- A macro does not wait. A step that needs something that arrives later acts on what is
  there when it runs: a completion asked of a language server is not yet in the list, a
  large file is still loading, a dialog of the system (Open File…) opens and the macro goes
  on without it.
- A choice made with the mouse in the command palette or in a list is not recorded; the
  macro is then left with the list open. Choose with Enter while recording.
- Stopping a recording from the command palette leaves the palette's steps at the end of the
  macro (its key, the name typed, Enter). Stop with the key, the menu or the status bar.
- An item chosen from a context menu is recorded without what the menu was opened on: it is
  played back on what the keyboard has selected then.
- A macro plays in the window it was started in, also after one of its steps opened or
  brought forward another window.
- One undo step covers the file the macro was started in. What it changes in other files, in
  the find bar or in a panel is undone there, step by step. A Redo after the Undo puts the
  cursors where the macro's last change left them, not where its last movement did.
- A macro holds at most 10,000 steps and 1 MB of text and action names; a recording that
  reaches either stops and says so, and a larger file is refused. Saved macros may run one
  another eight deep; one that runs itself stops there with a message.
- A saved macro's name with `macro-run:` must fit the 47 bytes of an action in
  `keymap.json`, hence the 37 bytes of a name. A file in the folder with another kind of
  name is not listed and cannot be run.
- A recording cannot be paused, a macro cannot be played a given number of times in one
  go, and there is no editor for macros other than the file.
- The last recorded macro is kept until Wye quits; save it to keep it longer.
- Recording stopping when a macro is full has no application test (the limit itself has unit
  tests), and neither has a password being left out of a recording. The default keys were tested on macOS only. The menu bar's items were tested
  through `menu` in an application test, on macOS.
- The headless part (`src/workspace/macro.c`: steps, limits, the file read and written) has
  unit tests, property tests, a fuzz target (`fuzz_macro`) and was mutation tested, as was
  the grouping of undo steps in `src/editor/editor.c`. Recording and playing back
  (`src/app/macros.c`) are covered by the application tests of `tests/app/macros/`.
