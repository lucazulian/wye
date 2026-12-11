# Zen mode

Zen mode leaves the text alone in the window, with the text in a column in the
middle. While it is on:

- the side docks (file tree, git, outline, debugger, collaboration, agent, database) and the
  terminal are put away;
- the tab bar is hidden;
- the status bar is hidden, and comes back over the text while the pointer is at the bottom edge
  of the window, so that its zen button can end it;
- the line numbers are hidden, with the gutter's change marks, fold arrows and run buttons;
- a text tab stands in a column of `max_width` columns in the middle of its pane. Previews,
  terminals, grids and the Containers tab keep the whole pane;
- the window goes full screen, when `full_screen` is on.

When it ends, the docks and the terminal come back as they were when it began: one that was
hidden stays hidden, and one opened during zen mode goes away again. The window leaves full
screen if zen mode put it there. Everything else works as usual in zen mode: keys, the command
palette, the menus, splitting panes, opening a dock with its key.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-zen-mode` | Ctrl+Cmd+Z on macOS, Alt+Shift+Ctrl+Z elsewhere | View > Zen Mode | Turns zen mode on or off |

The same action is the zen button in the status bar, at the right next to the terminal button,
lit while zen mode is on. With the status bar hidden, move the pointer to the bottom edge of the
window and click the button there. The palette (Cmd+Shift+P) has it as `toggle-zen-mode`.

Cmd+K Z is not the default: Cmd+K alone is Focus Next Pane in Wye, and a
sequence starting with it would make Cmd+K wait for a second press. To have it anyway, bind the
sequence in `keymap.json`, and give Focus Next Pane a sequence of its own if you use it:

```jsonc
[
    {
        "bindings": {
            "cmd-k z": "toggle-zen-mode",
            "cmd-k cmd-k": "focus-next-pane"
        }
    }
]
```

## Settings

```jsonc
{
    "zen_mode": {
        "hide_tab_bar": true,           // default: true
        "hide_status_bar": true,        // it comes back over the text while the pointer is at
                                        // the bottom of the window; default: true
        "hide_line_numbers": true,      // with the gutter's change marks, folds and run
                                        // buttons; default: true
        "center_layout": true,          // the text in a column in the middle; default: true
        "max_width": 100,               // columns of that column, 40 to 400; default: 100
        "full_screen": false            // the window goes full screen, and back; default: false
    }
}
```

`max_width` counts columns of the editor font, plus the gutter and the scroll bar; a pane
narrower than that shows the text at its full width. The settings apply at once, also while zen
mode is on, except `full_screen`, which is read when zen mode begins. A tab bar or status bar
already hidden by `show_tab_bar` or `show_status_bar` stays hidden when zen mode ends; with
`show_status_bar` off, the status bar does not come back at the bottom edge either, and zen
mode ends with its key, the menu or the palette.

## Limits

- Zen mode is not kept across restarts or when another project is opened in the window.
- Notifications are not silenced, and the breadcrumbs above the text stay (`breadcrumbs`
  hides them).
- A hidden window (`--hidden`, the tests) never goes full screen.
