# Menu bar icon

On macOS Wye keeps an icon at the right of the system's menu bar: the two currents of its logo.
A click on it opens a menu that works from any application, with Wye's windows open or closed.
It is there for what you want from Wye while you are looking at something else: which agent
thread needs you, a window brought back, another one opened.

<img src="screenshots/menu-bar-icon.png" width="241" alt="The icon with the number 3, and its menu: a thread that asks, one that failed, one that is done, two windows, New Window, Open Folder, Open Recent, Quit Wye">

The picture is of the icon and the menu as macOS draws them, on a plain ground instead of the
desktop. The threads are those of the scripted model of the tests.

A number beside the icon counts the agent threads that want you: those that ask, failed, or
finished while you were not looking at them. It is the count the Dock icon carries (see
[Agent threads](agent-threads.md)), added up over every project that is open. With none, there
is no number.

## The menu

The menu is made each time it opens, so it shows what is true at that moment. From the top:

| Item | Action | What it does |
| --- | --- | --- |
| `Asking: TITLE (PROJECT)`, `Failed: …`, `Done: …`, `Working: …` | `agent-show-thread:ID` | One line for every agent thread that is not idle, of every open project, those that ask first, then failed, done and working. Brings the window of the thread's project in front and shows the thread in the agent panel, with the keyboard in it |
| (a window: its project's folder, `No Folder` without one) | `focus-window:N` | One line for every window, as in the Window menu, `✓` on the one in front. Brings that window in front |
| New Window | `new-window` | A window with no folder |
| Open Folder… | `open-folder` | The system's dialog to pick a folder |
| Open Recent… | `open-recent` | The list of recent folders |
| Quit Wye | `quit` | Ends Wye, as Wye > Quit Wye does |

A project with two windows has two lines with the same name. With no thread at work and none
that wants you, the menu starts at the windows; with no window open, at New Window.

Whatever is chosen brings Wye in front of the other applications. With no window open (Wye
stays in the Dock on macOS, see [Display](display.md)), New Window, Open Folder… and Open
Recent… open one first, as the same items of the menu bar do.

Every item is a named action, so the menu does nothing a key, a script or `wye ctl` cannot.
In `agent-show-thread:ID`, `ID` is a thread's id, as `wye ctl threads` prints it; the thread
may be any open project's. With no such thread the status bar says so.

## Settings

```jsonc
{
    "windows": {
        "menu_bar_icon": true    // true or false; default: true
    }
}
```

`false` takes the icon away, at once. The setting is read from the window in front, so a
project's own settings can turn the icon off while one of its windows is in front. With no
window open the icon stays as it was.

## Limits

- macOS only. On Linux the setting is read and nothing is shown: an icon there needs a
  StatusNotifierItem on D-Bus, which is not written, and not every desktop shows one. What
  runs on Linux is the setting's tests, with `make ci-linux`.
- The menu has no item for screen recording, dictation or updates.
- It lists the recent folders through Open Recent…, not as a submenu.
- The icon is one color, as the system draws every icon of the bar: it does not turn red or
  blink. What changes is the number beside it.
- A run with `--hidden` shows no icon, so that tests and scripts put nothing on your screen.
- What is tested is the menu's contents, the count and what its items do, on hidden windows
  (`tests/app/menu-bar-icon/`), and how the setting is read. The icon, its number and its
  menu as the system draws them were seen in the picture above, which `make screenshots`
  takes. The icon in a light bar, the menu opened with the mouse, an item chosen from it
  while another application is in front and VoiceOver on it were not yet tried by a person.
- The picture is not of the screen: the icon and the open menu draw themselves into it, in
  the system's dark appearance, without the bar and the glass the system puts behind them.
  To be drawn they show on the screen for a third of a second, the menu in the half of the
  screen where the pointer is not, so that no item is under it.
- The file that makes the menu is in `src/app`, which the unit tests do not link: it has no
  property test and no mutation run.
