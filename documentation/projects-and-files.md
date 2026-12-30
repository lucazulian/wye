# Projects and files

A project in Wye is a folder: its files fill the file tree, the file finder and project search,
and Wye remembers its tabs between runs. This page covers opening folders and files, the file
tree and what it hides, adding more folders to a project, switching projects, windows and the
one Wye that holds them, sessions, folder trust and how Wye notices changes on disk.

In the tables, "Cmd" is Command on macOS and Control on Linux. "Alt" is the Option key on a Mac.
"Ctrl" is always Control.

## Using it

### Opening a folder or a file

```sh
wye ~/src/myproject          # a folder: it becomes the project, its last session is restored
wye src/main.c               # a file: the project is the folder of the nearest .git above it,
                             # or the file's own folder; no session is restored
wye --line 120 src/main.c    # the same, with the cursor on line 120
```

Started from the Dock, the Finder or a desktop launcher, Wye opens with no folder. Use one of
these:

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `open-folder` | Alt+Cmd+O | File > Open Folder… | Choose a folder with the system's dialog; it becomes the project |
| `open-file` | Cmd+O | File > Open File… | Choose a file with the system's dialog |
| `open-recent` | Ctrl+R | File > Open Recent; the project's name in the title bar | Open the list of projects: the open windows and the last twelve folders |
| `find-file` | Cmd+P | Go > Go to File… | Find a file of the project by a fuzzy name |
| `new-window` | Cmd+Shift+N | File > New Window | Another window, with no folder |
| `open-folder-in-new-window` | | File > Open Folder in New Window… | Choose a folder; it opens in a window of its own |
| `open-recent-in-new-window` | | File > Open Recent in New Window… | Pick a recent folder; it opens in a window of its own |

- A folder dropped on the window becomes the project. A file dropped on the editors opens.
- **Opening a folder replaces the project in the same window.** The old project's session is
  saved and the new one's restored. Unsaved changes are kept with it (see
  [Hot exit](hot-exit.md)); with `"hot_exit": false` Wye first asks: save all and
  open the folder, open it without saving, or cancel. Two cases differ: a folder that
  another window already has open is not opened twice, its window comes to the front; and a
  window that shares its project with another window keeps it, and the folder opens in a new
  window.
- The recent folders are kept in `recent.json` in the configuration folder.

### The list of projects

![The list of projects: the folder of this window, a recent folder with its New Window button and its cross, and the three buttons under the list](screenshots/project-list.png)

A click on the project's name in the title bar (macOS), Ctrl+R or File > Open Recent opens the
list of projects. Opened from the title bar it hangs under the name, which stays lit while the
list is open; a window with no folder says `Open Recent Project` there. Otherwise it is in the
middle of the window.

- **Open Windows** lists the folders the windows of Wye show, each once, by name with the path
  under it; the one of this window says `this window`. Choosing another brings its window to
  the front. A row stands for its window: when that window was closed while the list was
  open, choosing the row says "that window was closed" and goes nowhere.
- **Recent** lists the recent folders that no window shows. Enter or a click opens one in
  this window, as Open Folder does. The row under the pointer, or else the selected one, has
  two buttons: **New Window** opens the folder in a window of its own, as Cmd+Enter and a
  click with Cmd held do; the cross takes the folder out of the list and of `recent.json`,
  as Cmd+Shift+Backspace does for the selected row (`picker-remove-item`). A row stands for
  its folder: `recent.json` is read again before the folder is taken out of it, so what
  another window added while the list was open stays. When `recent.json` cannot be written
  the folder stays in the list, and the status bar says why.
- Typing narrows the list by the folders' names, best match first; the two titles are shown
  only while nothing is typed.
- Under the list, three buttons close it and run an action: **Open Folder…** (`open-folder`),
  **Open Remote Project…** (`open-remote-project`) and **New Window** (`new-window`).

File > Open Recent in New Window… (`open-recent-in-new-window`) opens the same list, in which
Enter opens the folder in a new window and Open Folder… asks for one to open the same way.
- **One click in the file tree** opens a file as a preview tab, which the next file opened
  that way replaces; clicking it again, or Enter, opens a tab to keep
  ([display.md](display.md#panes-and-tabs)).
- **The file finder** (Cmd+P) matches what you type against every file path of the project
  and lists the best 500 (see [How names are matched](#how-names-are-matched)). Up and Down (or
  Ctrl+P and Ctrl+N) choose, Enter opens, Escape closes. A path followed by `:line` or
  `:line:column`, as compilers, stack traces and logs write it (`config/runtime.exs:556`,
  `src/main.c:12:5`), finds the file by the path alone and opens it with the cursor there; a
  line past the end goes to the end. Text pasted into its field loses the blanks before and
  after it, so a path copied from a terminal with spaces around it is found; blanks inside it
  stay. The same holds for the field of every list (the command palette, the questions that
  ask for a name), not for the find bar or project search, where a blank may be what you look
  for.
- Paths in Save As and similar questions are relative to the project folder, or absolute.

### How names are matched

The file finder, the command palette, Go to Symbol in Editor and the search of the Settings
tab match what you type the same way:

- **Letters in order, not necessarily together**: `agctx` finds `src/app/agent_context.c`.
  Underscores, slashes and dots can be left out. A lowercase letter matches either case; an
  uppercase one only itself.
- **Words in any order**: spaces split what you type into words, and each word is matched on
  its own anywhere in the name. `context agent` and `agent context` both find
  `agent_context.c`, and `right split` finds Split Right.
- **Typing mistakes**: a word of 4 letters or more that is not found that way is still found
  when one mistake turns it into a part of the name: a letter mistyped (`agemt`), one too
  many (`aggent`) or two next to each other swapped (`agnet`). From 8 letters, two mistakes
  (`agnet_cotnext`). The mistake must be in one place: the word is compared with a stretch of
  the name, not with letters scattered over the path.
- **Order of the list**: names found as typed come first, best first: a match at the start
  of a word or of the file name, letters together, a short path. Names found only with a
  mistake come after all of them, one mistake before two.

Completion while you type code is not matched this way: it keeps to letters in order, with
no mistakes forgiven. Neither are the filters of the Outline panel and of the database
panel, which keep their rows in order rather than ranking them.

### The file tree

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `focus-file-tree` | Cmd+Shift+E | View > File Tree | Show the tree and move the keyboard there, or back to the text |
| `toggle-sidebar` | Cmd+B | View > Toggle Sidebar | Show or hide the dock that holds the tree |
| `toggle-file-sizes` | | View > File Sizes in the Tree; tree context menu > Show or Hide File Sizes | Show or hide the size of each entry (see [Sizes on disk](#sizes-on-disk)) |
| `reveal-in-file-tree` | | Context menus of the editor, tabs and previews | Select the current file in the tree |
| `tree-previous`, `tree-next` | Up, Down (in the tree) | | Move the selection |
| `tree-select-previous`, `tree-select-next` | Shift+Up, Shift+Down (in the tree) | | Grow or shrink a selection of several rows |
| `tree-select-all` | Cmd+A (in the tree) | | Select every entry shown, except the folders of the project |
| `tree-collapse`, `tree-expand` | Left, Right (in the tree) | | Close or open a folder; Left on a file goes to its folder |
| `tree-open` | Enter (in the tree) | | Open the file, or open and close the folder |
| `tree-new-file` | Cmd+N (in the tree) | Tree context menu > New File… | A new file next to the selected file or in the selected folder |
| `tree-new-folder` | Alt+Cmd+N (in the tree) | Tree context menu > New Folder… | A new folder, likewise |
| `tree-rename` | F2 (in the tree) | Tree context menu > Rename… | Rename the selected entry (one at a time) |
| `tree-trash` | Cmd+Backspace, Delete (in the tree) | Tree context menu > Move to Trash | Move the selected entries to the Trash, after one question |
| `tree-duplicate` | Cmd+D (in the tree) | Tree context menu > Duplicate | Copy each next to itself as "name copy.ext" |
| `tree-cut`, `tree-copy` | Cmd+X, Cmd+C (in the tree) | Tree context menu > Cut, Copy | Mark the entries to be moved or copied |
| `tree-paste` | Cmd+V (in the tree) | Tree context menu > Paste | Move or copy it into the selected folder, or next to the selected file |
| `copy-path` | Alt+Cmd+C | Tree, tab and editor context menus | Copy the absolute path of the selected entry, or of the current file |
| `copy-relative-path` | | Tree and tab context menus | Copy the path relative to the project |
| `reveal-in-file-manager` | | Context menus: Reveal in Finder (macOS), Reveal in File Manager (Linux) | Show the file in the system's file manager |
| `find-in-folder` | | Tree context menu > Find in Folder… | Project search limited to this folder (see [Search](search.md)) |

The tree's context menu (right click) also has Open in Terminal (see
[Terminal and tasks](terminal-and-tasks.md)), Add to Agent Thread (see [AI agent](ai-agent.md)),
and Restore File, Add to .gitignore and View History (see [Git](git.md)). A right click below
the last row is about the project folder itself. Escape returns the keyboard to the text.

With the mouse:

- A click selects an entry and opens a file; a click on a folder opens or closes it.
- **Cmd-click** (Ctrl-click on Linux) adds an entry to the selection, or takes it out;
  **Shift-click** selects every row from the one clicked last. Shift+Up and Shift+Down do the
  same from the keyboard. A plain click, or an arrow alone, goes back to one entry.
- Move to Trash, Cut, Copy, Duplicate, Copy Path, Copy Relative Path (one path per line) and
  Add to Agent Thread act on every selected entry. An entry inside a selected folder goes
  with the folder; the folders of the project are left out. Rename is for one entry at a
  time. A right click on a selected row keeps the selection; on another row, it selects that
  row alone.
- **Drag** an entry onto a folder to move it there; hold Alt when releasing to copy it instead.
  Dragging a row of a selection of several moves (or copies) all of them.
  Dropped on a file, it goes into that file's folder; below the last row, into the project
  folder.
- Drag a file onto the agent panel to give it to the agent.
- A file or folder dropped from the system's file manager onto the tree is copied in.
- The wheel or the trackpad scrolls the tree down, and sideways when a name is wider than the
  panel, as far as the widest row. A trackpad gesture keeps to the axis it began on, so the
  tree does not slide sideways while it is read down. Its scroll bars, on the right and along
  the bottom, follow `scrollbar.show` (see [Display](display.md)).

Rules for changing files:

- **New file and new folder** take a name, or a path below the folder whose missing folders are
  created (`src/util/new.c`). Nothing outside the folder, nothing that already exists. A new
  file opens at once.
- **Rename** takes a name, not a path. Tabs showing the file, or files inside a renamed folder,
  follow it.
- **Nothing is written over.** A move onto a taken name is refused; a copy is named
  "name copy.ext", then "name copy 2.ext".
- **Nothing is deleted.** Move to Trash uses the system's Trash on macOS and the freedesktop
  Trash on Linux, so a mistake can be undone from there. When the environment variable
  `WYE_TRASH_DIR` is set, trashed entries are moved into that folder instead (useful for tests
  and scripts).
- The project folder and folders added to it are not renamed, trashed, moved or copied from
  the tree.
- In a shared project, a guest cannot create, rename, move or trash the host's files.

The tree shows an icon for each file by name or extension, and colors names by their git
state (see [Git](git.md)). The open file is highlighted. Indent guides draw a line under each
open folder.

### Sizes on disk

View > File Sizes in the Tree (`toggle-file-sizes`, also in the tree's context menu) shows at
the right of every row what the entry takes on disk:

```
v documentation            29 MB
  > examples / rp2040-blink  25 MB
  > screenshots             3.8 MB
    building.md              19 KB
    embedded.md              23 KB
```

- A file shows the length of its contents. A folder shows the sum of everything under it,
  including what the tree does not list: files a `.gitignore` hides, `.git`, whatever
  `file_scan_exclusions` leaves out. A folder is as heavy as it is on disk, not as it looks.
- Sizes are in units of 1024: `B`, `KB`, `MB`, `GB` and up. Bytes are exact; above them there
  is one decimal below ten (`1.5 KB`) and none from ten on (`340 MB`).
- Behind each size there is a bar as long as the entry's part of the folder that holds it: a
  bar across the whole column is all of its folder, half the column is half. The entries that
  are half of their folder or more have their size in the brighter color. What makes a
  folder heavy is the longest bar among its rows; open that one and look again.
- Folders that share a row (`examples / rp2040-blink`) show what the first of them weighs.
- The column stays at the right edge when names are scrolled sideways, and names end before
  it. A panel too narrow for both shows the names alone.
- When the sizes are turned on, the status bar says what the whole project takes, and how
  many folders could not be read, if any.

The folders are added up in the background, after every scan of the project: a file saved,
made or deleted changes the numbers. A row shows `…` until its folder has been weighed.
`"file_tree": { "sizes": true }` shows the sizes from the start; the menu entry changes that
until Wye quits or the settings are read again.

### What the project hides

The scan of the project folder leaves out:

- everything matched by a `.gitignore` file, in the project folder or in any folder below it.
  Each `.gitignore` applies to its own folder and everything under it. Negation (`!`), `**`,
  `[...]` classes and trailing `/` for folders are understood;
- everything matched by `file_scan_exclusions`, a list of patterns in the same syntax, applied
  in the project folder and in every folder added to it. The default leaves out version control
  folders (`.git`, `.svn`, `.hg`, `.jj`, `.sl`, `.repo`, `CVS`) and files other tools put
  everywhere (`.DS_Store`, `Thumbs.db`, `.classpath`, `.settings`), each as `**/name`.

`file_scan_inclusions`, in the same syntax, brings back what `.gitignore` files hide: `".env*"`
shows every `.env` file, `"/build/gen/"` one generated folder. The exclusions still win: a path
both lists match stays hidden. The scan enters a folder that `.gitignore` hides only when that
folder is included itself, and then judges each path in it on its own: with `build/` ignored,
`"/build"` shows the folder and what in it no other rule hides, and `"/build/**"` everything in
it. A pattern for a path inside a hidden folder that is not included finds nothing. The default
is `[]`. `".env*"` is not a default, because included files are also in reach of
project search and the agent's tools, and `.env` files usually hold secrets.

The exclusions list in the settings replaces the default, so repeat the entries you still want; `[]` hides
only what `.gitignore` files say. A `!` line in a `.gitignore` cannot bring back a path the
list leaves out. A change to either list rescans the project at once. A pattern that does not fit
in 4 KB of patterns is dropped.

Other files and folders whose names start with a dot are shown. Ignored and excluded files are
also left out of the file finder and project search. Symbolic links are listed but never followed. A scan
stops at 400,000 entries.

`.git/info/exclude` and the global git ignore file are not read.

### Several folders in one project

More folders can join the project. Each shows as a top-level row of the tree, the
project's own first, and file finding and project search cover them too. Their own
`.gitignore` files apply.

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `add-folder-to-project` | | File > Add Folder to Project…; tree context menu | Choose a folder to add |
| `remove-folder-from-project` | | Tree context menu > Remove Folder from Project | Take out the added folder the selection is in; nothing is deleted |
| `add-folder-to-project:PATH` | | | Add a folder without the dialog (for scripts and the keymap) |

- A folder that is already in the project, or that holds it, is refused. At most 64 folders.
- When a name is already taken at the top level, the next one is shown as "lib 2", "lib 3".
- Added folders are saved with the session.
- Git looks at the folder of the tree's selection or of the file in front, whichever changed
  last, and the title bar shows that folder's name and branch (see
  [git.md](git.md#several-folders-in-one-project)).
- Only the project folder itself is seen by the terminal's tasks, language servers, the agent's
  tools and collaboration guests.

### Switching projects

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `open-folder` | Alt+Cmd+O | File > Open Folder… | Replace the project with another folder |
| `open-recent` | Ctrl+R | File > Open Recent | Replace it with a recent folder |
| `open-project:PATH` | | | Replace it with the folder at PATH (for scripts and the keymap) |

| `open-project-in-new-window:PATH` | | | Open the folder at PATH in a window of its own |

There is no "close project": opening another folder replaces it. To work on two projects at
once, open a New Window, or open the second folder with Open Folder in New Window.

### Windows and processes

One Wye is one process, whatever the number of its windows
([display.md](display.md#windows) says what windows are and what they share). A second `wye`
started while one runs does not open by itself: it hands its path to the Wye that is running
and ends. That holds for `wye PATH` in a terminal, for a file opened from the Finder and for
`open -a Wye`.

Where a path goes:

| What is opened | Where it opens |
| --- | --- |
| A folder that a window has open | That window comes to the front; with several, the one used last |
| A folder that is not open | The window in front when it has no folder; otherwise a new window |
| A file inside an open project | The window of that project used last; with projects one inside the other, the innermost |
| A file outside every open project | The window in front |
| Anything, with `--new-window` or an "in New Window" command | A new window: a second one on the project when the folder is open already |

`wye` with no path, from a folder, means that folder. With `"windows": {"open_in": "new"}`
a folder never takes the place of a project: Open Folder and Open Recent, in a window that
has a project, open the folder in a new window, and a folder or a file outside the open
projects that comes from another `wye` gets a window of its own. What is open already is
still brought to the front.

The two Wyes meet on a socket that only you can use (mode 0600), in `$XDG_RUNTIME_DIR`, else
`$TMPDIR`, under `wye-<uid>/`. Its name comes from the configuration folder, so a Wye with
another `WYE_CONFIG_DIR` is a Wye apart. A socket left by a Wye that ended badly is removed by
the next one. What arrives on the socket is read as hostile: paths are bounded in number (256)
and length (4096 bytes), and a request that does not parse is refused.

`wye --new-process PATH` starts a Wye of its own, which neither hands over nor listens.
`"windows": {"single_instance": false}` makes that the rule. A run with `--script`, `--test`,
`--screenshot`, `--bench`, `--host`, `--join`, `--diff` or `--demo-peer` never hands over.

What a second window costs, measured with
`wye --hidden --no-vsync --bench 1 --bench-windows 8 src/app/main.c` on a copy of Wye's
sources (release build, macOS on Apple silicon, Metal, a 1200 by 800 window at scale 2):

| | Time to its first frame | Memory |
| --- | --- | --- |
| The first window, which is what a second process pays again | about 125 ms from the start of `main` (500 ms the first time after a build) | about 194 MB |
| Each further window on the same project, mean of 8 | 7 to 9 ms | about 41 MB |

Three runs gave 7.4, 8.9 and 9.4 ms and 40.6 to 41.3 MB for a window. The memory is the
process's footprint; most of a window's share is its own drawing surfaces. A window on
another project also pays for that project's scan and servers, which this does not measure.

### Sessions

For each project folder, Wye saves its session in `sessions/<hash>.json` in the configuration
folder: about every 30 seconds, when a folder is added or removed, when you switch project, and
when Wye quits. The file holds every window the project had, each with its panes, tabs, docks
and frame; a file written by an older Wye, which knew one window, is read as a list of one.

The set of windows open when Wye quit is in `sessions/windows.json`: each window's folder,
its frame and display, and which was in front. Started from the Dock, the Finder or a
launcher, with no path, Wye opens that set again: every window (`"windows": {"restore":
"all"}`, the default), only the one that was in front (`"last"`), or one empty window
(`"none"`). Started with a path, or from a folder in a terminal, it opens what was asked for.
A window closed while others stayed open is not in the set.

What is restored when the folder is opened again:

- the panes and their split ratios, the tabs of each pane, the active tab and the focused pane;
- for each tab: the file, the cursor, the scroll position, soft wrap, whether it was pinned, and
  whether it showed a preview;
- which docks were visible and their sizes;
- the expanded folders of the file tree, and the folders added to the project.

Unsaved changes and untitled tabs that hold text come back too: see [Hot exit](hot-exit.md).

Not restored: empty untitled tabs, tabs of search results and other excerpts, terminals,
folds, the language chosen by hand for a file. Files that no longer exist are skipped, unless
they had unsaved changes.

A session is restored only when a folder is opened and `restore_session` is on. With
`--no-session` on the command line, Wye neither restores nor saves the session. With
`restore_session` off, it still saves it. In both cases nothing unsaved is kept for the next
start, and leaving asks about unsaved changes.

### Folder trust

Some tools run code from the project they are given: several language servers build the
project or run its scripts just by starting (rust-analyzer, Expert, gopls and others), and
the data sources a project defines in `.wye/data_sources.json` connect to databases. Wye does
not start those until you have trusted the folder. The status bar's language server menu says
"waiting for trust" for such a server.

Git is one of them when the repository's own configuration names a filter, a command git runs
on the files it reads: Wye does not run git in such a repository until its folder is trusted,
and asks once. See [Git](git.md#a-repository-that-runs-commands).

To trust a folder, choose **Help > Trust This Folder…** (enabled when a server or git is
waiting), or **Trust This Folder** in the language servers menu of the status bar. The question
offers:

| Choice | Effect |
| --- | --- |
| Not now | Nothing (it is first, so a stray Enter does not say yes) |
| Trust this folder | Trust the project folder and everything below it |
| Trust every project in ... | Trust the folder that holds the project; offered only when that folder is inside your home folder and is not the home folder itself |

Trusted folders are listed in `trusted.json` in the configuration folder. A folder is trusted
when it, or a folder above it, is in the list. There is no command to take trust back: remove
the line from the file.

```json
["/Users/me/src/myproject", "/Users/me/work"]
```

See [Language servers](language-servers.md), [Data sources](data-sources.md) and
[Git](git.md#a-repository-that-runs-commands) for what each does before and after trust.

### Large files

Opening a large file does not hold the window up:

- **A file of 2 MB or more is read in the background.** Its tab appears at once, with the
  file's name, a bar and how much has been read ("84.0 MB of 200.0 MB  42%"); the status bar
  says `loading 42%, read-only until loaded`. Everything else (other tabs, the file tree,
  typing elsewhere) goes on meanwhile. When it is in, the tab shows the text from its first
  line, and it can be edited like any file.
- While it loads, the tab is read-only: typing in it says `still loading: the file can be
  edited once it is in`, and Save and Save As say it can be saved once it is in, so nothing
  ever writes the empty tab over the file. Closing the tab, or the project, stops the load.
  A file that cannot be read when its turn comes closes its tab and says why.
- **A file of 16 MB or more is plain text:** no syntax colors, no folds or outline, and no
  language server. The status bar says `large file: no syntax colors, folds or language
  server`. 16 MB was already the size past which language servers were not told of a file.
- **A file of 1 GB or more opens read-only.** Wye can hold such a file, but its positions are
  32-bit (4 GB), it keeps the file's text twice (as it was read, and as it is), and every save
  writes the whole of it; reading is what such files are opened for. Typing in it says
  `read-only: the file is larger than large_files.read_only_kb`.
- A file of 4 GB or more does not open: the status bar says how large it is.
- The encoding, line endings and byte order mark of a file read in the background are found as
  for any file, and the file is checked for changes on disk once it is in (see Changes on
  disk below). A change made while it was being read is seen then.

The three sizes are settings, in KB (see Settings below). Semantic colors from a language
server have a limit of their own, 400 KB, past which the grammar's colors stay.

### Changes on disk

- On macOS the project folder is watched with FSEvents; changes are collected over 0.3 seconds.
  On Linux the project is scanned again every three seconds.
- After a change the file tree, the file finder and the git state are brought up to date.
- Open files are checked about once a second. What happens to a file that changed while open
  is described in [Editing](editing.md#files-changed-on-disk).

## Settings

```jsonc
{
    "restore_session": true,     // reopen the project's tabs; default: true
    "hot_exit": true,            // quit without asking and bring unsaved changes back (see
                                 // Hot exit); default: true
    "windows": {
        "open_in": "existing",   // "existing": Open Folder replaces the window's project;
                                 // "new": it opens a new window and the project stays;
                                 // default: "existing"
        "restore": "all",        // started with no path: "all" the windows there were,
                                 // "last" the one in front, "none"; default: "all"
        "quit_when_last_window_closes": "auto", // "auto" (macOS stays, others end), true,
                                 // false; default: "auto"
        "single_instance": true, // a second `wye` hands its path over; default: true
        "menu_bar_icon": true,   // macOS: the icon in the menu bar; default: true
    },
    // Sizes in KB, each 1..4194304 (4 GB, past any file that opens).
    "large_files": {
        "background_kb": 2048,   // read in the background, the tab showing progress; default: 2048
        "plain_kb": 16384,       // no syntax colors, folds, outline or language server;
                                 // default: 16384
        "read_only_kb": 1048576, // opened read-only; default: 1048576
    },
    "show_sidebar": true,        // the file tree's dock is visible at start; default: true
    "sidebar_width": 240,        // points, 120..800; default: 240 (a saved session keeps
                                 // the width you dragged to)
    "sidebar_position": "left",  // "left" or "right"; default: "left"
    "file_icons": true,          // icons in the file tree and the file finder; default: true
    "file_icon_colors": true,    // each kind of file in its own color; default: true
    "tree_indent_guides": true,  // a line under each open folder; default: true
    "tab_icons": true,           // icons in the tabs as well; default: true
    // Left out of the scan, as .gitignore patterns; replaces the whole list. [] for none.
    "file_scan_exclusions": [
        "**/.git", "**/.svn", "**/.hg", "**/.jj", "**/.sl", "**/.repo", "**/CVS",
        "**/.DS_Store", "**/Thumbs.db", "**/.classpath", "**/.settings",
    ],                           // default: the list above
    // Shown although a .gitignore hides them; the exclusions still win. [] for none.
    "file_scan_inclusions": [],  // e.g. [".env*", "/build/gen/"]; default: []
    "file_tree": {
        "font": "",              // a family name or a path; default: "" (ui_font)
        "font_size": 0,          // points, 6..48, 0 follows ui_font_size; default: 0
        "indent_size": 0,        // points per level, 0..40, 0 = two digits; default: 0
        "indent_guides": true,   // the same as tree_indent_guides, and wins; default: true
        "auto_fold_dirs": true,  // folders holding one folder share a row; default: true
        "diagnostics": "all",    // a dot on files with problems: "off", "errors" or "all";
                                 // default: "all"
        "sizes": false,          // each entry with its size on disk; default: false
    },
}
```

A file a language server reports problems in has a dot at the right of its row, red for an
error and yellow when it has warnings alone, and so has every folder above it, open or closed.
`"file_tree": { "diagnostics": "errors" }` leaves the warnings out, and `"off"` shows no dot.

A folder whose only entry is another folder shares its row with it: `src / main`,
down a whole chain. The row opens, closes, is renamed and takes new files as its last folder;
Left from a file under it goes to that row. `"file_tree": { "auto_fold_dirs": false }` gives
every folder a row of its own.

The tree's rows take the height of `file_tree.font_size` plus `ui.row_padding`. Its colors are
the theme's `sidebar`, `sidebar_border`, `tree_selection`, `tree_open_file`,
`tree_indent_guide`, `ui_text` for the names of files and folders alike, and `git_added` and
`git_modified` for changed files (see [Themes](themes.md)).

Where the file tree's dock goes relative to other panels is `panel_positions.files`, described
in [Display](display.md). The colors of file icons can be changed by a theme (see
[Themes](themes.md)).

## Other files

All in the configuration folder (`$WYE_CONFIG_DIR`, else `$XDG_CONFIG_HOME/wye`, else
`~/.config/wye`). Wye writes them itself; you may edit `trusted.json` by hand.

| File | Content |
| --- | --- |
| `recent.json` | A JSON array of the last twelve project folders, newest first |
| `trusted.json` | A JSON array of trusted folders |
| `sessions/<hash>.json` | The session of one project; the hash is of the project's path |

Environment variables:

| Variable | Effect |
| --- | --- |
| `WYE_CONFIG_DIR` | The configuration folder |
| `WYE_TRASH_DIR` | Move trashed files into this folder instead of the system's Trash |

## Limits

- Names are matched byte by byte: a mistake in a letter that is not ASCII counts as one
  mistake per byte of its UTF-8 form. Words longer than 64 bytes are not forgiven mistakes.
  On a project of about 100,000 files, a query with a mistake in it takes about twice as long
  to match as one without: around 70 ms against 35 ms in an optimised build, measured on the
  matching alone, on the machine Wye is developed on.
- In the file finder, the column of `path:line:column` counts bytes, as compilers do, not
  characters; a file large enough to be read in the background gets the line only. A file
  whose own name ends in `:` and digits is found only by the rest of its name.

- The dots of problems in the file tree show what the running language servers have reported
  so far: a file no server has read has none, and nothing is counted beside the dot.
- Sizes in the tree are the lengths of files, as `ls -l` gives them, not the blocks they
  occupy: a sparse, compressed or cloned file takes less on disk than it shows, and `du` may
  say another number. A symbolic link counts as itself and is not followed; a file with
  several names is counted once, in the folder the walk meets first, so of two folders that
  share a file either may show it. Folders nested more than 256 deep are not entered. Every
  change on disk weighs the whole project again, which on a very large folder (hundreds of
  thousands of files) keeps one thread busy for a while. Sizes are not shown for a project
  shared by someone else. There is no sorting by size. The drawing of the column (the bar,
  the colors, the narrow panel) is checked by eye only: no test reads pixels.
- The list of projects matches what is typed against the folders' names, not their paths.
  Its buttons are reached with the pointer; New Window on a row and the cross also have keys,
  the three under the list are the actions they run. A hidden window has no title bar, so no
  test clicks the project's name there: that it opens the list under it, and that it is lit,
  was not checked by a machine.
- The tree moves and copies one entry at a time. Language servers and git are not told of a
  move. A move between two file systems fails. A copy that fails part of the way (a file that
  cannot be read, a full disk, a socket or a device among the entries) leaves nothing where
  it was going: the files and folders it had made are removed again. While it runs, the part
  copied so far is in the tree.
- That a folder stays in the list of projects when `recent.json` cannot be written is not
  checked by a test: a test cannot make its configuration folder read-only.
- Only `.gitignore` files and `file_scan_exclusions` hide files. A `file_scan_inclusions`
  pattern does not look inside a hidden folder that is not included itself.
- The file watcher still receives the changes in excluded folders, but they do not start a
  scan; they only ask git for its status again. A change to the excluded folder itself
  (`node_modules` created or deleted, with `node_modules/` excluded) still starts one. On
  Linux, where watching is polling, every tick scans.
- File watching on Linux is polling every three seconds.
- A file read in the background opens on its first line, or where `--line` or a restored
  session put it; a place asked for in another way while it loads (Go to Line, a definition)
  is not kept. Files opened without a tab (search results, a rename across files, the agent's
  tools) are read at once, as before, whatever their size; but one of those that reaches a
  file whose tab is still loading sees it empty.
- With soft wrap on, the rows of a large file are still laid out on the main thread when it
  comes in, and after each edit of a long run of lines. Past 16 MB, how far the text scrolls
  sideways is the widest line seen on screen so far, not the widest of the file.
- A window comes back where it was only if that place is still on a display; otherwise the
  system places it. Frames are not applied to hidden windows, so no test checks where a
  window comes back, and no person has looked at it yet.
- A folder whose name is not valid UTF-8 is not kept in `sessions/windows.json`: its window
  is not restored.
- The single instance was checked by `make smoke-windows` with `wye PATH` from a second
  command. A file opened from the Finder and `open -a Wye` take the same road inside Wye but
  have no test and were not yet tried by a person; on Linux nothing registers Wye for a
  desktop's "open with".
- A second `wye` ends as soon as it has handed its path over: it does not wait for the file
  to be closed, so it cannot serve as `$EDITOR` for a program that waits (use
  `--new-process`).
- A file outside every open project opens in the window in front, and belongs to no project
  there; it does not get a window of its own unless `--new-window` asks.
- Trust cannot be withdrawn from inside Wye. With `--no-lsp`, or with no folder open, the trust
  question is not offered; add the folder to `trusted.json` by hand if you need it.
