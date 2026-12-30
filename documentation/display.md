# Display

How Wye lays out the window and the text: soft wrap, folds, inlay hints, tabs and invisible
characters, line numbers, breadcrumbs and sticky lines, scrolling, zoom, panes and tabs, windows and
what they share, the side panels and docks, the status bar, zen mode, the keystrokes overlay and the
performance panel.

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.
"Ctrl" is always Control.

## Using it

### The text view

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-wrap` | Alt+Z | View > Toggle Soft Wrap | Wrap long lines of this tab at the width of the view, or stop |
| `toggle-minimap` | | View > Toggle Minimap | Show or hide the minimap, and keep the choice in `settings.json` |
| `toggle-fold` | Alt+Cmd+[ | View > Toggle Fold | Fold the block that starts on the cursor's line, or unfold it |
| `toggle-inlay-hints` | | View > Toggle Inlay Hints; language servers menu | Show or hide inlay hints for this session |
| `font-bigger`, `font-smaller` | Cmd+=, Cmd+- | View > Zoom In, Zoom Out | Text one point larger or smaller (6 to 72) |
| `font-reset` | Cmd+0 | View > Reset Zoom | Text back to 13 points |
| `scroll-up`, `scroll-down` | Ctrl+Up, Ctrl+Down (macOS only) | | Scroll three lines without moving the cursor |

**Soft wrap.** Lines are broken at the width of the view, after the last space when there is
one, so words stay whole. Wrapping belongs to each tab: Alt+Z changes only the active one, the
status bar shows "wrap" while it is on (a click turns it off), and the session remembers it.
The `soft_wrap` setting, and `--wrap` on the command line, apply to tabs opened afterwards.

**Folds.** A fold hides the lines of a block. The block comes from the language's fold query
(see [Languages](languages.md)). Without one, it is the run of more deeply indented lines below
the cursor's line. A folded line shows `+` in the gutter and `...` after its text. Each view has
its own folds; they are not saved with the session.

**Inlay hints** are text a language server shows inside a line, such as parameter names or
inferred types, drawn in the theme's `inlay` color. They are off by default (`inlay_hints`).
The toggle lasts until the settings are next read.

**Uses of a name and code lenses.** Resting the cursor on a name tints its other uses, as the
language server reports them (`document_highlights`). Code lenses, a server's notes about a
line such as "3 references", are drawn dimmed in a row of their own above the line
(`code_lens`). See
[Language servers](language-servers.md).

For a language without a grammar in Wye, whose language server reports folding ranges, folds
come from the server rather than from indentation.

**Misspelled words** have a dotted line under them; see [Spell checking](spell-checking.md).

**Tabs and invisible characters.** A tab character reaches the next multiple of `tab_width`
columns. `show_whitespace` marks blanks: a dot for a space, an arrow for a tab, and `¬` at the
end of a line (that one only with `"all"` and `"selection"`).

| `show_whitespace` | Marks shown |
| --- | --- |
| `"none"` | None (the default) |
| `"selection"` | Inside the selections |
| `"boundary"` | Every blank except single spaces between words |
| `"trailing"` | Blanks after the last character of a line |
| `"all"` (or `true`) | Every blank |

**The gutter** shows line numbers (`line_numbers`), the number of the cursor's line brighter,
and in the color of the worst problem on that line when a language server reports one. It also
holds the git change bars, breakpoints and run marks, described in [Git](git.md),
[Debugger](debugger.md) and [Languages](languages.md). Each part can be turned off:

| Setting | What it changes |
| --- | --- |
| `relative_line_numbers` | Every number is the distance from the cursor's line, which keeps its own number. In a multibuffer the numbers stay those of the files |
| `gutter.line_numbers` | The numbers; wins over `line_numbers`. Without them the gutter keeps a narrow strip for the change bars |
| `gutter.folds` | The `+` of a folded line (the `...` after its text stays) |
| `gutter.runnables` | The triangle of a test or `main` that can be run, green or red once a test run said how it went; hidden, it cannot be clicked either (Run > Run at Cursor still runs it) |
| `gutter.coverage` | The marks of the lines a coverage report says ran or did not ([Code coverage](coverage.md)); the figures stay |
| `gutter.min_line_number_digits` | The gutter is at least this many digits wide, so it does not widen as a file grows |
| `git.git_gutter` | `"hide"` removes the bars of lines changed since the last commit |

**The current line** is highlighted: its number is drawn brighter and a band lies behind it
(`current_line_highlight`: `"all"`, `"gutter"`, `"line"` or `"none"`). The matching bracket
pair at the cursor is marked, and so are the two quotes of a string: `'`, `"` and `` ` ``.
With a syntax tree a quote pairs with the other end of its string, across lines too, past an
apostrophe inside it and past a prefix such as `f'` or `u8"`; quotes in a comment or inside
another string pair with nothing. Without one, quotes pair in turn along their line, leaving
out those escaped with a backslash and an apostrophe between two letters, as in `don't`.
Go > Go to Matching Bracket (`cmd-m`) jumps between the two quotes as between brackets.

**Indent guides.** A thin vertical line marks each level of indentation a line is inside,
from column 0 and every indent width (every tab width in a line indented with tabs) up to
where the line's own text starts. A blank line continues the guides of the lines around it,
as far as the less indented of the nearest lines with text above and below. A line that
wraps keeps its guides on every row it takes. `"indent_guides": {"enabled": false}` hides
them.

**Brackets by depth.** With `"colorize_brackets": true` the brackets `( ) [ ] { }` are drawn
in one of six colors by how many pairs they are inside, the two of a pair in the same color:
the six colors a theme gives the other people of a shared project (`remote0` to `remote5`),
in turn. Which characters are brackets comes from the language's grammar, so those inside
strings and comments keep their color.

**Diagnostics in the line.** With `"diagnostics": {"inline": {"enabled": true}}` the worst
thing a language server says about a line is written after the line's text, in the color of
its severity: the first line of the message, 240 bytes at most. Where the line already ends
with something else (who last changed it, the name of a conflict's side, a
folded part) that is shown instead.

**Squares of color.** In CSS, SCSS and Less, a color written as a value has a small square of
that color before it: `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, `rgb()`, `rgba()`, `hsl()` and
`hsla()`, with commas or blanks between their parts, percentages, and an opacity after a
comma or a slash. The square takes two cells of the line and is not part of the text: the
cursor steps over it and nothing of it is saved. Clicking it opens the
[color picker](color-picker.md) on its color. `"color_swatches": false` takes them away.
In a file of another language, the squares are those of the colors its language server
finds, where it finds any (see [Language servers](language-servers.md)).

**The minimap.** A file opens with a strip left of the scroll bar that shows it in small: its
text in tiny letters of the editor's font, in the colors of the syntax, one point a column and
two a row, the first 90 columns. A lighter band covers the rows on screen. Drag the band and the text follows it: from the top of
the strip to its bottom is the whole file. A press outside the band first brings the row under
the pointer to the middle of the view, and a drag goes on from there. When the file has more
rows than the strip has lines, the strip shows a window of them that moves with the scrolling,
from the first rows at the top of the file to the last at its bottom. View > Toggle Minimap
(`toggle-minimap`) puts it away or brings it back, by writing `minimap.show` in
`settings.json`. [Zen mode](zen-mode.md) hides it.

**Wrap guides.** `wrap_guides` draws a thin vertical line at each column it lists, for example
`[80, 100]`, behind the text of every editor. `show_wrap_guides: false` hides them.

**Breadcrumbs.** A bar under the tab bar shows the file's path, then the symbols around the
cursor, outermost first (eight at most), in the text's font. A click on the path
selects the file in the file tree; a click on a symbol goes to it. Setting `breadcrumbs`.

**The interface's font.** Tabs, the file tree, panels, lists and bars are drawn in the
system's interface font by default (SF Pro on macOS; Noto Sans, Ubuntu or DejaVu Sans on
Linux, the first found), the text in the text's font. `ui_font` names another, and
`"ui_font": "text"` draws the interface in the text's font, as Wye did before. What reads as
code stays in the text's font wherever it appears: breadcrumbs, the invitation of a shared
project, terminals.

**Sticky lines.** When the text is scrolled, the first line of each scope around the top line
stays pinned at the top of the view, five at most. A click on one goes to it. Setting
`sticky_scroll`. Both breadcrumbs and sticky lines come from the language's outline query.

### Scrolling

- The wheel and the trackpad scroll whatever is under the pointer. A wheel notch is animated;
  a trackpad scrolls as it moves, and keeps to one axis while the motion is mostly along it.
- Shift with the wheel scrolls sideways.
- The view follows the primary cursor, keeping `vertical_scroll_margin` lines (3) above and
  below it, and `horizontal_scroll_margin` columns (4) beside it. The vertical margin is at
  most a third of the view.
- How far the text scrolls past its end is `scroll_beyond_last_line`: until the last line is
  at the top of the view (`"one_page"`, the default), at the bottom (`"off"`), or
  `vertical_scroll_margin` lines past the bottom (`"vertical_scroll_margin"`).
- `scrollbar.show` says when scroll bars show, always only where there is somewhere to scroll.
  `"auto"` shows them as macOS does: on the view that scrolls (wheel, trackpad, keyboard, a
  jump or a search) or that has the pointer over the edge a bar is drawn on, for a second after
  the last scroll or after the pointer leaves, then they fade. Other views, and a window another
  application is in front of, show none. `"always"` shows them in every view all the time, and
  `"never"` hides the scroll bars of editors, terminals, tables, previews and the side panels.
- Scroll bars run down the right edge, and along the bottom where a view also scrolls sideways:
  an editor without soft wrap whose longest line is wider than the view, a table wider than
  its pane, and the file tree when a name is wider than the panel. The tree, the Git, Debug,
  Collaboration, Agent, Outline, Extensions and Database panels all have them. A gesture on a
  trackpad keeps to the axis it began on, so the tree does not slide sideways while it is read
  down.
- `scrollbar.git_diff: false` removes the marks of lines changed since the last commit from an
  editor's scroll bar (see [Git](git.md)). Those marks stay when the bar fades.
- An editor's scroll bar also marks the matches of the find bar, at the left of its track in
  the color of the current match, and what a language server reports, at the right in the
  color of each severity. Matches that fall on the same place of the track are one mark.
  `scrollbar.search_results: false` leaves the matches out; `scrollbar.diagnostics` says
  which diagnostics are marked: `"all"`, `"information"` (and what is worse), `"warning"`,
  `"error"` or `"none"`.
- Inverting the direction, and the width of scroll bars, are in [Settings](settings.md)
  (`scroll`, `ui.scrollbar_width`).

### Zoom

Cmd+= and Cmd+- change the text size one point at a time, from 6 to 72 points. The interface
follows when `ui_font_size` is not set. Cmd+0 goes back to 13 points, whatever `font_size` says.
The zoom is not written to the settings: when `settings.json` changes, its `font_size` applies
again. `--size` on the command line sets the size for the session. In an image tab these keys
zoom the image instead (see [Previews](previews.md)). Fonts themselves are set in
[Settings](settings.md).

### Resizing the window

While an edge or a corner of the window is dragged, Wye draws each new size as it comes: the
text keeps its size and the panels, the wrapped lines and the terminal follow the window. On
macOS the frame appears together with the window's new outline. Animations, such as smooth
scrolling, wait until the drag ends. If the next frame is late, the last one stays at its size
in the top left corner, with the theme's background around it, instead of being stretched.

### Panes and tabs

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `split-right`, `split-down` | Cmd+\, Cmd+Shift+\ | View > Editor Layout; tab context menu | Split the pane; the new half shows a second view of the same file |
| `focus-next-pane` | Cmd+K Cmd+Right | View > Editor Layout > Focus Next Pane | Move to the next pane (the terminal dock included when visible) |
| `toggle-zoom` | Shift+Escape | View > Zoom Pane; tab context menu; the tab bar's last button | The active pane, of files or of terminals, takes the room of every pane and dock; again to give it back (see below) |
| `next-tab`, `previous-tab` | Cmd+Shift+], Cmd+Shift+[ | Go > Next Tab, Previous Tab | Cycle the tabs of the pane |
| `tab-switcher`, `tab-switcher-previous` | Ctrl+Tab, Ctrl+Shift+Tab | Go > Switch Tab… | The tabs of the editors by when they were last used (see below) |
| `move-tab-left`, `move-tab-right` | Ctrl+Shift+Page Up, Ctrl+Shift+Page Down | View > Editor Layout; tab context menu | Move the tab within its pane |
| `move-tab-to-next-pane` | | View > Editor Layout; tab context menu | Move the tab to the next pane |
| `pin-tab` | | View > Editor Layout > Pin or Unpin Tab; tab context menu | Keep the tab at the left of the bar |
| `close-tab` | Cmd+W | File > Close Tab; tab context menu | Close the tab (asks about unsaved changes) |
| `close-other-tabs` | | File > Close Other Tabs; tab context menu | Close the other tabs of the pane |
| `close-tabs-to-the-right` | | Tab context menu | Close the tabs to the right |
| `close-all-tabs` | | File > Close All Tabs; tab context menu | Close every tab of the pane |
| `move-tab-to-new-window` | | Window > Move Tab to New Window; tab context menu | Give the tab a window of its own (see [Windows](#windows)) |

- **Preview tabs.** A file opened by one click in the file tree is a preview: the name on
  its tab is in italics, and the next file opened by one click takes that tab instead of
  adding one. A preview becomes a tab to keep when the file is edited, when it is clicked
  again in the tree, when its tab is clicked twice, and when it is pinned. A file opened any
  other way (Enter in the tree, the file finder, a link, a search result) gets a tab to keep,
  and a file that is open already only comes to the front. Each pane has at most one
  preview. `"preview_tabs": {"enabled": false}` gives every file a tab of its own. A preview
  is not kept as one by the session: restored, it is a tab like the others.
- **Recent tabs (Ctrl+Tab).** Ctrl+Tab lists the tabs of every editor pane, the one used last
  first, with the one used before the current tab chosen: a quick Ctrl+Tab goes back and forth
  between two files. Keep Ctrl down and press Tab again to go further down the list
  (Shift+Tab goes up); letting Ctrl go opens the tab chosen, in its pane. Ctrl+Shift+Tab starts
  from the tab used longest ago. Escape closes the list and stays where you were. Opened from
  Go > Switch Tab… or the palette, it is a list like the others: typing filters it by name,
  Enter opens. A row says when the tab is pinned or unsaved. Terminals of the dock are not
  listed.
- **Splits.** Each pane holds tabs or is split in two, side by side or stacked. Drag the divider
  to resize (10% to 90%). Closing the last tab of a pane removes the pane.
- **One file, one buffer.** Two tabs on the same file are two views of one document: each has
  its own cursors, scroll position, folds and wrap; the text and the undo history are shared.
- **Tab bar.** A dot marks unsaved changes, a cross closes the tab (so does a middle click),
  and the name turns yellow when the file changed or vanished on disk. By default the cross
  shows under the pointer, with a light square behind it when the pointer is on the cross
  itself; on a tab with unsaved changes it takes the place of the dot. The line under the bar
  stops at the active tab, which opens onto its text. A pane with no tab shows in its middle
  Wye's logo, Find a File, New File, Open a File, Find in Project, New Agent Thread, Terminal
  and Command Palette with their keys, and under Recent the last five projects opened (but
  this one), with their folders; a click on a row runs it or opens the project. What does not
  fit leaves out the projects first, then the logo. Markdown and SVG
  files have an eye button at the right end of the bar (see [Previews](previews.md)). Setting
  `show_tab_bar` (or `tab_bar.show`) hides the bar, and `tab_icons` (on by default)
  puts file icons in the tabs.
- **Buttons of the tab bar.** A pane of files has Back and Forward (`go-back`, `go-forward`)
  before its tabs, and New File, Split Right and Zoom (`new-file`, `split-right`, `toggle-zoom`)
  after them. They act on the pane they are in. `tab_bar.show_nav_history_buttons` and
  `tab_bar.show_tab_bar_buttons` hide each group. A pane too narrow to keep 160 points of tabs
  beside them leaves them out, and the terminal dock has none.
- **Zoom.** `toggle-zoom` (Shift+Escape) gives the active pane the room of
  the other panes, of the terminals and of the side docks, which are put away without being
  closed. The pane keeps its tab bar and the status bar stays. The Zoom button's four corners
  turn inward while it is on. It ends with `toggle-zoom` again, or by itself when another pane
  takes the focus, when the pane is split or closed, or when a dock is shown or hidden: the
  layout then comes back as it was. The terminals can be zoomed the same way, from their
  pane.
- **How tabs look.** The `tabs` setting gives their titles a font and a size of their own
  (the bar takes its height from them), colors titles by git status (`git_status`), shows the
  cross always, only under the pointer or never (`close_button`), on the right or before the
  name (`close_position`; the dot of unsaved changes and the pin go there too, and so does the
  place a click closes the tab), and puts the line of the focused tab at the top, at the
  bottom or nowhere (`indicator`). Their colors are the theme's
  `tab_bar`, `tab_active`, `tab_inactive`, `tab_active_text`, `tab_inactive_text`,
  `tab_border` and `tab_indicator` (see [Themes](themes.md)).
- **The focused pane.** With `active_pane_modifiers`, once the editors are split or the
  terminals are open, the focused pane can have a line around it (`border_size`, in
  `pane_focused_border`) and the others can be faded (`inactive_opacity`). The lines between
  panes are `ui.border_width` wide, in `pane_divider`.
- **Dragging tabs.** Drag a tab along the bar to reorder it, onto another pane's tab bar or
  middle to move it there, or onto the outer quarter of a pane to split that pane on that side.
  Dropped outside the window, it goes to the window under the pointer or to a new one (see
  [Windows](#windows)).
- **Pinned tabs** stay at the left, show a pin where the cross was (a click on it unpins), and
  are left open by Close Others, Close to the Right and Close All. Pins are saved with the
  session.
- An untitled tab that was never touched is replaced by the next file opened.

### Windows

One Wye holds any number of windows. Each has its own panes, tabs, docks, side panels, focus,
zoom and place on the screen. A window is on one project, or on none; several windows can be
on the same project.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `new-window` | Cmd+Shift+N | File > New Window | Another window, with no folder |
| `new-window-on-project` | | File > New Window on This Project | Another window on the project of this one |
| `open-folder-in-new-window` | | File > Open Folder in New Window… | Choose a folder; it opens in a window of its own |
| `open-recent-in-new-window` | | File > Open Recent in New Window… | Pick a recent folder; it opens in a window of its own |
| `move-tab-to-new-window` | | Window > Move Tab to New Window; tab context menu | A new window on the same project, holding this tab |
| `cycle-windows` | Cmd+\` | Window > Cycle Windows | Bring the next window to the front, in the order they were opened |
| `minimize-window` | | Window > Minimize | Put the window away in the Dock or the task bar |
| `bring-all-to-front` | | Window > Bring All to Front | Put every window of Wye above the other programs' |
| `close-window` | Cmd+Shift+W | Window > Close Window | Close this window alone |
| `focus-window:N` | | Window > the list of windows | Bring window N to the front, counted from 1 in the list's order |

- **What the windows of one project share.** The project is open once: its files are scanned
  once, it has one language server of each kind, one git state, one set of agent threads,
  data sources and settings. A file open in two windows is one document: typing in one shows
  in the other, the dot of unsaved changes, the diagnostics and the git marks are the same in
  both, a save clears the dot in both, and undo is the document's, whichever window it is
  asked from. Cursors, scroll position, folds and wrap are each view's.
- **What they do not share.** Windows on different projects share only the process: the fonts,
  the glyphs already drawn, the menu bar, the settings of the configuration folder.
  Terminals, tasks and the other tabs of a dock belong to the window they were started in.
- **Moving a tab.** Move Tab to New Window opens a window on the same project, a little down
  and to the right of this one, and puts the tab there. A tab dragged out of its window and
  dropped on another window of the same project joins the pane under the pointer; dropped
  where no window of Wye is, it gets a new window. The document is not closed and opened
  again: unsaved changes, cursors and undo history go with it. The only tab of a window with
  one pane stays where it is.
- **The Window menu** lists every window by its project and active file, with a check mark on
  the one in front; choosing a row brings that window forward. On macOS the Dock menu has
  New Window, above the windows the system lists there itself, and a click on the Dock icon
  when no window is open opens one. The [icon in the menu bar](menu-bar-icon.md) lists the
  windows too, from any application.
- **Closing.** Closing a window closes that window alone. Wye asks first when the window
  would take something with it: unsaved files that no other window shows, a task still
  running in its terminals, and, for the last window on its project, a program being
  debugged or an agent at work. A file that another window also shows stays open there, so
  it is not asked about. When the last window closes, Wye stays in the Dock on macOS and
  ends elsewhere (`windows.quit_when_last_window_closes`). Quit asks once about the unsaved
  files of every window.
- **The session** keeps the whole set: see
  [Projects and files](projects-and-files.md#sessions).

A second window costs less than a second Wye: see the numbers in
[Projects and files](projects-and-files.md#windows-and-processes).

### Side panels and docks

The window has four docks around the editors: left, right, top and bottom. Each panel lives in
one of them, set by `panel_positions`. When a dock holds several panels, tabs at its top switch
between them. The first tab says the name of the project, or of the panel the dock shows when
that is another; the files and git follow as icons, the tree and a branch, with the number of
changed files beside the branch. The icon of the panel shown is lit, and one lights up under
the pointer. Drag a dock's edge to resize it: a side dock from 120 points to 60% of the window
width, a top or bottom dock from 80 points to 60% of its height. Which docks are visible, and
their sizes, are saved with the session of each project.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-sidebar` | Cmd+B | View > Toggle Sidebar | Show or hide the dock that holds the file tree |
| `focus-file-tree` | Cmd+Shift+E | View > File Tree | Show the file tree and move the keyboard there, or back |
| `toggle-file-tree` | | (status bar button) | Show or hide the file tree |
| `outline-panel` | Cmd+Shift+B | View > Outline Panel | The symbols of the file (see [Search](search.md)) |
| `git-panel` | Ctrl+Shift+G (macOS), Alt+Cmd+G (Linux) | View > Git Panel | See [Git](git.md) |
| `toggle-git-panel` | | (status bar button) | Show or hide the git panel |
| `debugger-panel` | | View > Debugger Panel | See [Debugger](debugger.md) |
| `collab-panel` | | View > Collab Panel | See [Collaboration](collaboration.md) |
| `agent-panel` | Cmd+Shift+A | View > Agent Panel | See [AI agent](ai-agent.md) |
| `database-panel` | Cmd+Shift+J | View > Database Panel | See [Data sources](data-sources.md) |
| `extensions` | | Wye > Extensions > Show Extensions | See [Extensions](extensions.md) |
| `toggle-terminal` | Ctrl+` | View > Terminal Panel | See [Terminal and tasks](terminal-and-tasks.md) |

The key of a panel shows it and moves the keyboard there; pressed again, it goes back to the
text. Escape also returns to the text.

### The title bar

On macOS the window's title bar is drawn by Wye: after the window's three buttons
it shows the project's folder and, when the folder is in a git repository, the branch checked
out, with a branch icon, in the interface font (`ui_font`). With folders added to the project
it shows the one git looks at, and its branch (see
[git.md](git.md#several-folders-in-one-project)). Its colors are the status bar's
(`status_bar` and `status_bar_border`). The window can still be dragged there, and a double
click does what System Settings > Desktop & Dock > "Double-click a window's title bar to" says:
zoom (the default), minimize, or nothing. A click on the folder's name opens the list of projects under it
(see [projects-and-files.md](projects-and-files.md#the-list-of-projects)), and a click on the
branch the branch picker (see [git.md](git.md)); each is lit while its list is open, and the
name also under the pointer. A window with no folder says `Open Recent Project` there. In full screen the bar goes away with the system's. On Linux the window
manager draws the title bar, which says `folder - Wye`.

### The status bar

Every item of the bar at the bottom can be clicked; under the pointer it says what it does and
its key. Setting `show_status_bar` (or `status_bar.show`) hides it, and `status_bar.font` and
`status_bar.font_size` give it a font of its own; the bar takes its height from that font.
Its colors are the theme's `status_bar`, `status_bar_border` and `status_bar_text`.

| Where | Items |
| --- | --- |
| Left | Buttons for the sidebar, the file tree, the git panel, the debugger, collaboration, the agent and the database panels, each only when its panel is docked on the left; the Containers tab and Find in Project; the language servers (a menu with each server's state and log, restart, trust, inlay hints); the count of errors and warnings in the project, which opens the Problems tab |
| Middle | The last message; else the problem at the cursor (a click goes to the next one); else what a language server is doing; else the file's path, with `*` when it has unsaved changes, and for a large file what is off for it in parentheses (`large file: read-only`, or `loading 42%, read-only until loaded`). Cut with an ellipsis when it does not fit |
| Right | The git branch with `*` when there are changes and `+n`/`-n` ahead and behind (a click switches branch); the line and column, and the number of cursors (a click asks for a line); `wrap` when soft wrap is on; in a SQL file or console, its data source and schema and whether it is connecting, running or has more rows (`no data source` when it has none; a click chooses one, see [Data sources](data-sources.md)); the file's language (a click changes it); once the Containers tab has been opened, `31/34 containers` (running over all; a click shows the tab, see [Containers](containers.md)); voice input, red while it records (see [Voice input](voice-input.md)); the edit prediction model; the zen mode button (lit while it is on, see [Zen mode](zen-mode.md)); the red record button, while nothing is recorded (see [Screen recording](recording.md)); the terminal button; telemetry (`Input` and its time, and a warning sign with the count of problems not seen yet); CPU and memory and the frame-time meter, unless `status_bar.meters` is off; at the very end, the buttons of the panels docked on the right or at the bottom, and, while the window or a tab is recorded, the last of all: a stop button, a pause (or play) button and the red `REC 0:07` mark (amber `Paused 0:07`). Telemetry and the two meters keep the width of their widest usual reading, and telemetry keeps the place of its warning while there is none (when `telemetry.diagnostics` is on), so they and the items left of them do not move as the numbers change |

A panel's button is on the side of the window its panel opens on: move a panel with
`panel_positions` and its button moves with it. The sidebar button follows the file tree.

For an image, the right side shows its size in points, its size on disk and the zoom.

### Keystrokes overlay

View > Toggle Keystrokes (`toggle-keystrokes`, Ctrl+Alt+Cmd+K) shows the keys you press in
bubbles over a corner of the window, for screencasts and presentations. See
[Keystrokes overlay](keystrokes.md).

### Shortcut hints

View > Shortcut Hints (`toggle-shortcut-hints`, Ctrl+Cmd+/; Ctrl+Alt+Shift+/ outside macOS) shows, beside each button whose
action has a key, that key in a yellow badge: the buttons of the status bar, the titles of the
side panels, the preview and new terminal buttons of a tab bar, the bar of a review (its
branches, its sections, the choice of changes, Show unchanged lines, Agent, the checks and Review of a
pull request) and the agent's field (its model, mode, attach, stop, Review and Explain
buttons). A badge sits right of its button, above it along the status bar, and moves out of the
way of a badge drawn before. The keys are those of the keymap, as the menus show them, so a key
changed in `keymap.json` shows at once. Choosing it again hides them; they are off when Wye
starts.

Limits: only the buttons named above have badges; menus show their keys themselves. A button
whose action has no key has no badge, which is the case of most of the review bar's buttons.
The badges were checked by eye on the Metal renderer only.

### Zen mode

View > Zen Mode (`toggle-zen-mode`, Ctrl+Cmd+Z), or the zen button in the status bar, leaves
only the text: the docks and the terminal are put away, the tab bar, the status bar and the line
numbers are hidden, and the text stands in a column in the middle of the window. See
[Zen mode](zen-mode.md).

### Performance panel

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `toggle-performance` | | View > Performance; a click on the meters | Show or hide the performance panel |

The right end of the status bar has two small meters: Wye's CPU and memory, and the time taken
by each frame. Each keeps the width of its widest usual reading and is there from the first
frame, with `CPU` and `RAM` alone until the first reading, so nothing in the bar moves while
the numbers change. `"status_bar": { "meters": false }` takes them away; the panel opens
from the menu all the same. Left of them, while `telemetry` is on, is the Telemetry
button: see [Telemetry](telemetry.md). A click on either opens a panel with the last two minutes in four charts:
frame time (with the 8 ms budget line), frames drawn per second, CPU (as a percentage of one
core, so it can pass 100%) and memory. Those charts are Wye's own: programs it started, such as
language servers and terminals, are not counted in them. Escape, or a click elsewhere, closes it.

Under the charts, **CPU by part** says who used the processor over the last two seconds, the
largest first, each with a bar and its share of one core (up to ten rows):

| Part | What it is |
| --- | --- |
| Drawing | Wye's main thread drawing frames |
| Main thread | The rest of the main thread's work: keys, mouse, messages from servers, the agent |
| Syntax, Project search, Git, Project scan, Review, Images, Agent, Language servers | Background jobs, by what they are for |
| Other threads | Wye's other threads: file watching, the network, servers' pipes, the database |
| A program's name, marked `program` | A program Wye started, with everything it started in turn: a language server by its name, `Claude Agent`, `Edit predictions` (llama-server, also when another window started it), `Voice input`, `Terminal` or a task's name, `MCP: name`, `Debug adapter`, `SSH tunnel`; others by their program's name |

Its header adds them up: Wye's own and the programs it started.

Beside it, **Memory by part** says what holds memory now, the largest first (up to ten rows).
A value marked `≈` is an estimate, counted from what the part holds rather than measured:

| Part | What it is |
| --- | --- |
| Documents | ≈ The open files: their text, text an edit removed (kept for undo and for collaborators), their undo history |
| Syntax | The syntax trees, the parsers and the compiled queries: every byte tree-sitter asks for is counted |
| Images | ≈ Pictures shown in a tab, as decoded pixels |
| Terminals | ≈ The terminals in the dock: their screens and scrollback |
| Fonts | ≈ The glyph atlases: the image in memory and its copy on the graphics card |
| Agent | ≈ The agent's threads: their conversations and the rows laid out from them |
| Other | ≈ What Wye's memory holds beyond the parts above: the program itself, its libraries, the file tree, language server data, allocator overhead |
| A program's name, marked `program` | A program Wye started, with everything it started in turn, as for the CPU; measured by the system (its footprint on macOS, resident memory on Linux) |

Its header gives Wye's memory, as the RAM meter shows it, and that of the programs it started,
which the meter does not count. Both breakdowns are measured only while the panel is open, so
they show "Measuring…" for a moment after it opens.

## Settings

The display part of `settings.json`. Fonts, cursor shape, line height, padding, corner radius,
scroll bars and scroll direction are in [Settings](settings.md); `tab_icons` and the file tree's
icons are in [Projects and files](projects-and-files.md); the terminal's font in
[Terminal and tasks](terminal-and-tasks.md).

```jsonc
{
    "soft_wrap": false,                // wrap tabs opened from now on; default: false
    "tab_width": 4,                    // columns of a tab stop, 1..16; default: 4
    "line_numbers": true,              // default: true
    "relative_line_numbers": false,    // distance from the cursor's line; default: false
    "gutter": {
        "line_numbers": true,          // wins over line_numbers; default: true
        "folds": true,                 // the + of a folded line; default: true
        "runnables": true,             // the triangle of what can be run; default: true
        "coverage": true,              // the marks of a coverage report; default: true
        "min_line_number_digits": 3,   // 1..10; default: 3
    },
    "git": {
        "git_gutter": "tracked_files", // "tracked_files" or "hide"; default: "tracked_files"
    },
    "vertical_scroll_margin": 3,       // lines around the cursor, 0..32; default: 3
    "horizontal_scroll_margin": 4,     // columns beside the cursor, 0..32; default: 4
    // "one_page" (last line at the top), "off" (at the bottom) or
    // "vertical_scroll_margin"; default: "one_page".
    "scroll_beyond_last_line": "one_page",
    "scrollbar": {
        "show": "auto",                // "auto" (while scrolling or pointed at, then
                                       // they fade; none while the window is not
                                       // focused), "always" or "never";
                                       // "system" is "auto". Default: "auto"
        "git_diff": true,              // the changes since the last commit; default: true
        "diagnostics": "all",          // "all", "information", "warning", "error" or
                                       // "none"; default: "all"
        "search_results": true,        // the matches of the find bar; default: true
    },
    "indent_guides": {
        "enabled": true,               // default: true
    },
    "colorize_brackets": false,        // brackets in a color by their depth; default: false
    "diagnostics": {
        "inline": {
            "enabled": false,          // a line's worst diagnostic after its text;
        },                             // default: false
    },
    "color_swatches": true,            // squares of color in CSS, SCSS, Less, and where a
                                       // language server finds colors; default: true
    "minimap": {
        "show": "always",              // "always" or "never"; default: "always"
    },
    "preview_tabs": {
        "enabled": true,               // default: true
    },
    "window": {
        "opacity": 1,                  // of the whole window, 0.3..1; default: 1
    },
    "windows": {
        "open_in": "existing",         // "existing": Open Folder replaces the window's
                                       // project; "new": it opens a new window and the
                                       // project stays; default: "existing"
        "restore": "all",              // at a start with no path: "all", "last" or "none";
                                       // default: "all"
        "quit_when_last_window_closes": "auto", // "auto" (stays on macOS, ends elsewhere),
                                       // true or false; default: "auto"
        "single_instance": true,       // a second `wye` hands its path over; default: true
        "menu_bar_icon": true,         // macOS: the icon in the menu bar; default: true
    },
    // "none", "gutter" (the number), "line" (the band) or "all"; default: "all".
    // The older "highlight_current_line": true is "all", false is "gutter".
    "current_line_highlight": "all",
    "wrap_guides": [],                 // columns, 1..1000, at most 8, e.g. [80, 100];
                                       // default: none
    "show_wrap_guides": true,          // default: true
    // "none", "selection", "boundary", "trailing" or "all"; true means "all",
    // false means "none". Default: "none".
    "show_whitespace": "none",
    "inlay_hints": false,              // from language servers; default: false
    "document_highlights": true,       // uses of the name at the cursor; default: true
    "code_lens": true,                 // a server's notes above a line; default: true
    "breadcrumbs": true,               // path and symbols under the tab bar; default: true
    "sticky_scroll": true,             // scope headers stay at the top; default: true
    "show_tab_bar": true,              // default: true
    "tab_bar": {
        "show": true,                  // another form of show_tab_bar, and wins; default: true
        "show_nav_history_buttons": true, // Back and Forward before the tabs; default: true
        "show_tab_bar_buttons": true,  // New File, Split Right and Zoom after them; default: true
    },
    "tab_icons": true,                 // file icons in the tabs; default: true
    "show_status_bar": true,           // default: true
    "tabs": {
        "font": "",                    // family name or path; default: "" (ui_font)
        "font_size": 0,                // points, 6..48, 0 follows ui_font_size; default: 0
        "file_icons": true,            // the same as tab_icons, and wins; default: true
        "git_status": false,           // titles in their git status colors; default: false
        "close_button": "hover",       // "always", "hover" or "hidden"; default: "hover"
        "close_position": "right",     // "right" or "left"; default: "right"
        "indicator": "top",            // "top", "bottom" or "none"; default: "top"
    },
    "status_bar": {
        "show": true,                  // the same as show_status_bar, and wins; default: true
        "font": "",                    // family name or path; default: "" (ui_font)
        "font_size": 0,                // points, 6..48, 0 follows ui_font_size; default: 0
        "meters": true,                // CPU, memory and frame times at its right end;
                                       // default: true
    },
    "ui": {
        "border_width": 1,             // points, 0..8, lines between panes and docks;
                                       // default: 1 (row_padding, radius and
                                       // scrollbar_width: see settings.md)
    },
    "active_pane_modifiers": {
        "border_size": 0,              // points, 0..8, a line around the focused pane;
                                       // default: 0
        "inactive_opacity": 1.0,       // 0.2..1, the other panes faded; default: 1.0
    },

    "show_sidebar": true,              // the file tree's dock at start; default: true
    "sidebar_width": 240,              // points, 120..800; default: 240. Only the first time:
                                       // afterwards the session keeps the size you dragged to.
    "sidebar_position": "left",        // "left" or "right"; default: "left"
    // Where each panel goes: "left", "right", "top" or "bottom" ("up" and "down" work too).
    // A panel left out, or "default", follows "sidebar_position"; the terminal goes to the
    // bottom.
    "panel_positions": {
        "files": "left",
        "git": "left",
        "debug": "left",
        "collab": "left",
        "agent": "left",
        "extensions": "left",
        "outline": "left",
        "database": "left",
        "terminal": "bottom",
    },

    // The keystrokes overlay. `"keystrokes": true` alone turns it on with the defaults.
    "keystrokes": {
        "show": false,                 // default: false
        "mode": "commands",            // "commands" (keys with Cmd or Ctrl), "modified" (any
                                       // modifier, Shift included) or "all"; default: "commands"
        "position": "bottom-left",     // "bottom-left", "bottom-center", "bottom-right",
                                       // "top-left", "top-center", "top-right";
                                       // default: "bottom-left"
        "margin_x": 10,                // points from the side, 0..2000; default: 10
        "margin_y": 10,                // points from the top or bottom, 0..2000; default: 10
        "font_size": 16,               // points, 8..96; default: 16
        "font": "",                    // a family name or a path; default: "", the system's
                                       // proportional font (SF on macOS, DejaVu Sans on Linux)
        "fade_delay": 2.0,             // seconds a bubble stays after its last key,
                                       // 0.1..60; default: 2.0
        "fade_duration": 0.2,          // seconds to fade out, 0..10; default: 0.2
        "keystroke_delay": 0.5,        // a longer pause starts a new bubble, 0..10 s;
                                       // default: 0.5
        "mouse_clicks": false,         // show clicks too; default: false
        "background": "#000000cc",     // "#rgb", "#rrggbb" or "#rrggbbaa"; default: black at 80%
        "text": "#ffffff",             // default: white
    },
}
```

An unknown value for `sidebar_position`, `show_whitespace`, a panel position, `mode`,
`position`, `current_line_highlight`, `close_button`, `close_position`, `indicator`,
`git_gutter`, `scroll_beyond_last_line` or `scrollbar.show` is ignored and the previous value
stays. Numbers out of range are clamped.

## Limits

- The buttons of a tab bar are the four named above, in that order; which ones show is chosen
  by pair, not one by one. They say nothing under the pointer; Shortcut Hints shows their keys.
- The order of recent tabs is kept for the run, not in the session: after a restart it is the
  order of the panes until tabs are used again. Letting Ctrl go is a key released event; a
  window that loses the keyboard while Ctrl is held leaves the list open, as a list to choose
  from.
- Only the first 16,384 bytes of a line are laid out; the rest of a longer line is not shown.
- Scripts that join letters (Arabic) and ligatures across clusters outside plain ASCII may not
  render correctly. There is no bidirectional text.
- Changing the wrap width lays out the whole file again.
- Folds are not saved with the session, and undoing a line move opens a fold it carried.
- Tabs do not move between the terminal dock and the editors. A tab of a dock (a terminal, a
  task) does not move to another window, and no tab moves to a window on another project:
  the drop is refused with a line in the status bar.
- A project is drawn as a whole: a change in one of its windows draws its other windows
  again too, not only the one that changed.
- Windows are not tabs of one system window (macOS's window tabs), and a window has no
  setting of its own: zoom and layout are per window, settings per project.
- Every check of windows ran on hidden windows. The Dock menu, a click on the Dock icon with
  no window open, Minimize, Bring All to Front, a window on a second display and a tab
  dragged between two windows on a real desktop have no test and were not yet tried by a
  person. Nothing about windows was run on Linux beyond the headless tests.
- `windows.quit_when_last_window_closes` has a test of how it is read, not of what it does:
  a hidden run always ends with its last window.
- Font zoom is not saved, and Reset Zoom ignores `font_size`.
- The minimap has no marks of its own (changes, diagnostics, matches: those are on the scroll bar),
  shows no more than the first 90 columns, and is not drawn in a view narrower than six times its
  width, in a tab of excerpts (search results, a review), in the sides of the merge editor, a
  notebook's cell or a field. It is either always there or never: it does not come and go with the
  scrolling. Its letters can be told apart on a display of high density; on one of 1 pixel a point a
  letter is a dot. They are all in the regular style, without bold, italics or ligatures. Of a line
  that is not wrapped it reads the first 1440 bytes, and over more than 1 MB of text it has one
  color.
- Indent guides do not mark the level the cursor is in, and are not drawn in tabs of
  excerpts. Their step is the indent width of the tab, not what a file's own lines suggest.
- Without a syntax tree, quotes pair only within one line of 64 KB at most, and a quote
  that opens a string continued on the next line pairs with nothing.
- Brackets are colored by depth only where the language has a tree-sitter grammar and only
  for `( ) [ ] { }`: not for the angle brackets of generics or HTML tags. A bracket's depth is
  how many brackets are open before it and not yet closed, counting only those of the nodes
  around it in the syntax tree: a bracket pairs with one of its own node, and one that
  nothing opened, which the grammar keeps after an error, takes nothing away. Brackets of a
  language injected into another (JavaScript inside HTML) keep their color. Below 512 levels
  of the tree the open brackets stop being counted, and 2048 brackets at most are colored on
  one screen.
- A diagnostic written in the line is cut where the view ends; the whole message is in the
  hover. Only one is written per line.
- Squares of color: only the forms listed above. Color names, variables, `hwb()`, `lab()`,
  `oklch()`, `color-mix()` and computed values get none. A color written with `#` counts only
  after a colon on its line, so one in a selector is not mistaken for a value, and one in a
  comment after a colon gets a square. Only in files whose language is CSS, SCSS or Less (not
  in a `<style>` of HTML, nor in the style of a JavaScript component), in files up to 2 MB,
  and for the first 4096 colors of a file.
- `window.opacity` makes the whole window let what is behind it show through, its text as
  much as its background. Wye does not blur what is behind the window, and cannot make the
  background alone translucent: that needs the renderers to write colors multiplied by their
  opacity, which they do not. Whether a system honours the setting is the system's: on a
  Linux desktop without a compositor nothing changes.
- The drawing of indent guides, brackets by depth, diagnostics in the line, squares of color
  and the minimap is covered by application tests through what they count (`minimap`,
  `swatches`, `scrollbar.marks`) and was looked at in screenshots with the Metal renderer.
  Diagnostics in the line and their marks on the scroll bar need a language server, which
  the application tests run without: the settings, the filtering by severity and the layout
  are tested, the drawing with a real server is not. The arithmetic behind them
  (`src/display/indent_guides.c`, `src/display/minimap.c`, `src/base/css_color.c`,
  `syntax_bracket_depths`) has unit tests.
- File icons keep the size of the text font, whatever font size tabs or the file tree have.
- Wrap guides are the same for every language.
- Drawing during a drag of the window's edge depends on the system telling SDL: macOS does;
  elsewhere the window may show the last frame, unstretched, until the drag ends.
