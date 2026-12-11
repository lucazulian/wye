# Keystrokes overlay

For screencasts and presentations, Wye can show the keys you press in bubbles over a corner of
the window, the way KeyCastr does. The overlay is drawn over everything else, panels and menus
included, and goes into screenshots.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-keystrokes` | Ctrl+Alt+Cmd+K (Ctrl+Alt+K outside macOS) | View > Toggle Keystrokes | Shows or hides the keys being pressed |

The status bar says "showing keystrokes" or "keystrokes hidden". The toggle wins over the
`keystrokes.show` setting until that setting changes; `"keystrokes": true` in `settings.json`
turns the overlay on with every other value at its default.

What is shown:

- Which keys count depends on `keystrokes.mode`: with `"commands"` (the default) only keys
  pressed with Cmd or Ctrl held; with `"modified"` keys pressed with any modifier, Shift
  included; with `"all"` every key, typing too.
- A key held down shows once: its repeats are not added.
- On macOS a key is written with the system's symbols, the modifiers in the order ⌃⌥⇧⌘: ⇧⌘P,
  ⌃⌥⌘K. Arrows are ⇠ ⇢ ⇡ ⇣, and Tab ⇥ (Shift+Tab ⇤), Escape ⎋, Backspace ⌫, Delete ⌦, Enter ↩,
  Space ␣, Home ↖, End ↘, Page Up ⇞, Page Down ⇟. A letter is a capital with Cmd, Shift or
  Option held, as KeyCastr writes it.
- Outside macOS the modifiers are words, `Ctrl+Alt+Shift+Super+`, and the keys too (`Up`,
  `Tab`, `Esc`, `Backspace`, `Del`, `Enter`, `Space`, `Home`, `End`, `PgUp`, `PgDn`); a letter
  with any modifier is a capital: `Ctrl+S`.
- Function keys are `F1` to `F24`.
- With `keystrokes.mouse_clicks`, mouse clicks are shown as 🖱, 🖱 middle and 🖱 right, after the
  modifiers held.

How keys group into bubbles:

- Keys typed one after the other join the newest bubble, so a word typed with `"all"` reads as
  one bubble.
- A key with Cmd or Ctrl, and every click, starts a bubble of its own.
- A pause longer than `keystrokes.keystroke_delay` seconds starts a new bubble.
- A bubble stays `keystrokes.fade_delay` seconds after its last key, then fades out in
  `keystrokes.fade_duration` seconds. At most 8 bubbles are on screen; a ninth pushes the
  oldest out.
- At the bottom of the window the newest bubble is nearest the edge; at the top the stack reads
  downwards, the newest last. A bubble wider than the window is cut.

The bubbles keep their rounded corners whatever the theme's `ui.radius` says, and use their own
colors (`background`, `text`), not the theme's.

## Settings

```jsonc
{
    "keystrokes": {
        "show": false,              // default: false; true alone ("keystrokes": true) is the same
        "mode": "commands",         // "commands" (Cmd or Ctrl held), "modified" (any modifier,
                                    // Shift included), "all"; default: "commands"
        "position": "bottom-left",  // "bottom-left", "bottom-center", "bottom-right",
                                    // "top-left", "top-center", "top-right";
                                    // default: "bottom-left"
        "margin_x": 10,             // points from the left or right edge, 0..2000; default: 10
        "margin_y": 10,             // points from the top or bottom edge, 0..2000; default: 10
        "font_size": 16,            // points, 8..96; default: 16
        "font": "",                 // a family name or a path to a font file; default: "", the
                                    // system's proportional font
        "fade_delay": 2.0,          // seconds a bubble stays after its last key, 0.1..60;
                                    // default: 2.0
        "fade_duration": 0.2,       // seconds it takes to fade out, 0..10; default: 0.2
        "keystroke_delay": 0.5,     // seconds: a longer pause starts a new bubble, 0..10;
                                    // default: 0.5
        "mouse_clicks": false,      // show clicks too; default: false
        "background": "#000000cc",  // "#rgb", "#rrggbb" or "#rrggbbaa"; default: black at 80%
        "text": "#ffffff",          // the same forms; default: white
    },
}
```

Numbers outside their range are brought back into it. A `mode` or `position` that is not one of
the names keeps the previous value, and so does a color that does not parse.

`font` works as the text's `font` does: a family name, looked up among the system's fonts, or a
path. Empty, the bubbles use the system's proportional font: SF (or Helvetica Neue) on macOS,
DejaVu Sans or Liberation Sans on Linux. The system fonts and the editor's fonts still give the
symbols and emoji a chosen font lacks. A font that is not found is said in the status bar, and
the system's font is used instead.

## Limits

- Only keys and clicks that reach Wye's window are shown: keys typed in another application,
  and the system's own shortcuts that never reach the window, are not.
- The overlay is drawn inside the window. It is not a separate window above other applications,
  as KeyCastr's is.
- A key is shown by the name Wye gives it, not by the character it typed: on a keyboard layout
  where Shift+7 types `/`, Shift+7 shows as ⇧7.
- A bubble holds at most about 190 bytes; keys that would not fit start a new one.
- `make smoke-keycast` checks what is shown, the toggle from the action, the key and the menu,
  the fading, the settings and the font. It needs a display.
