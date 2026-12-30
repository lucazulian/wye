# Application tests

Application tests drive the real editor, hidden, with keys, clicks, scrolling and typing, and
check what it holds after each step. Each test is a small file, `tests/app/<area>/<name>.wye`,
that tests one behaviour. What the suite does not do yet is under [Limits](#limits).

They need a window server (a desktop session on macOS). They never show a window and never
touch your settings, your session or your clipboard.

## Running them

```sh
make app-test                       # every test, in parallel
make app-test TESTS="undo find"     # only the tests whose name contains "undo" or "find"
make app-test TAGS=slow             # only the tests tagged slow (they are skipped otherwise)
make app-test ALL=1 JOBS=4          # slow ones too, four at a time
make screenshots                    # macOS: the tests tagged screenshot, which take the README's
                                    # pictures of the review (documentation/screenshots/review-*.png)
                                    # of the agent (agent-threads*.png, agent-follow.png,
                                    # agent-find.png) and
                                    # of the Markdown preview (markdown-preview.png), of
                                    # Mermaid diagrams (mermaid.png) and
                                    # of a notebook (notebook.png), of Python (python.png)
                                    # and of a value as a table (data-table.png), of a 3D
                                    # model and a circuit board, of the debugger, of the HTTP
                                    # client and of a merge conflict; then
                                    # tests/app/readme/*.wye on a copy of Wye's sources, for
                                    # editor.png, search.png, preview.png,
                                    # project-statistics.png, hex-editor.png, compare.png
                                    # and git.png, and tests/app/pictures.sh for those
                                    # that need a program beside Wye (language-servers.png,
                                    # terminal.png, data-sources.png, edit-predictions.png,
                                    # edit-prediction-lines.png,
                                    # embedded.png, collaboration.png,
                                    # remote-development.png, voice-input.png, recording.png)
```

`make app-test` builds the debug build (ASan and UBSan on), then runs `build/debug/wye_app_test`.
It prints one line per test and a summary, and exits with 1 when a test failed:

```
ok    editing/typing-inserts-at-cursor (1.0 s)
FAIL  undo/typing-groups-and-redo (exit status 1, expected 0)
  | tests/app/undo/typing-groups-and-redo.wye:11: expect line 1
  |   expected: "abcline one"
  |   actual:   "abcdefline one"
  | state:
  | tab              a.txt
  | ...
  rerun: wye_app_test --wye ... undo/typing-groups-and-redo
  by hand: WYE_CONFIG_DIR=build/app-test/undo~typing-groups-and-redo/config build/debug/wye --test ...
```

Each test runs as its own process, with its own folder under `build/app-test/`: a copy of its
fixture as the project, an empty configuration folder, the Trash, and the output of the run. A
test that passes has its folder removed; a failed one leaves it, with the command that runs it
again by hand. A test sees no board: `WYE_DEVICES_DIR` names a folder that does not exist, so
the serial ports and drives of the machine are neither listed nor written to.

The runner's options, for running it directly:

| Option | Effect |
| --- | --- |
| `--wye PATH` | The editor to test (required) |
| `--tests DIR` | The folder of the tests, `tests/app` (required) |
| `--work DIR` | Where each test gets its folder (required) |
| `--jobs N` | Tests running at once. Default: the number of cores, at most 8 |
| `--timeout S` | Seconds a test may run before it is killed and failed. Default 60 |
| `--tag TAG` | Only the tests with this tag; may be repeated |
| `--all` | Also the tests tagged `slow` |
| `FILTER...` | Only the tests whose name contains one of these words |

ctest knows the suite as the test `app` (label `app`); `make test` leaves it out, since it needs
a display.

## Writing a test

A test is a header, a line `---`, and the commands of a script:

```
# Saving writes the buffer and clears the dirty mark.
project basic
open a.txt
---
text hello
expect dirty true
key cmd-s
expect dirty false
expect file a.txt <<
helloline one
line two
line three
>>
quit
```

The first comment says which behaviour the test protects. A test ends with `quit`: one that
ends without it is malformed, so a truncated file cannot pass.

### The header

| Line | Effect |
| --- | --- |
| `project NAME` | The project is a fresh copy of `tests/app/fixtures/NAME`. Without it, an empty folder |
| `open PATH` | Opens a file of the project before the first command. May be repeated |
| `settings JSON` | Written as `settings.json` before the editor starts. `settings <<` takes the lines up to `>>` |
| `keymap JSON` | The same for `keymap.json` |
| `window W H` | The window's size in points. Default `1200 800` |
| `tags WORD...` | For the runner: `slow`, `macos`, `needs-emoji-font`, `quarantine`, and `screenshot` for a test that takes a picture of the documentation with `shot` (run only by `make screenshots`) |
| `watcher` | The real file watchers run. Without it a test has none: the `disk-` commands tell the editor themselves |
| `exits N` | The exit status that passes: for the tests of the harness itself, which must fail |
| `model` | The agent talks to the scripted model (`tests/fake_model.c`), which the runner starts once for the run; its address replaces `@MODEL@` in `settings` and in the commands (an address typed for the agent to fetch, `@MODEL@/page`), and its port alone replaces `@MODELPORT@`, to name it as a site (`127.0.0.1:@MODELPORT@`). The model also serves pages (`/page`, `/search` as a SearXNG) and answers `fill the context` as a request of 170,000 tokens would be answered (so that the next message compacts the thread) and `what do you remember` with the number of messages it was sent and the summary they begin with, and uses the web tools when told: `fetch this: ADDRESS`, `search this: WORDS`, `browse this: ADDRESS`, `picture this: ADDRESS` (the page opened, then a screenshot) and `call this: TOOL {INPUT}` for any tool. `@BIN@` in `settings` is the folder of the editor and of the stand-ins built beside it (`@BIN@/fake_acp` as an external agent's command). A test with it waits while a turn of the agent is under way, as it waits for anything pending |
| `git` | The copy of the fixture is made a git repository, everything committed on `main` |
| `github` | As `git`, and a scripted hosting service (`tests/fake_github.c`) of the test's own, whose address replaces `@GITHUB@` in `settings` (`{"git": {"hosting_api": "@GITHUB@"}}`). The remote `origin` is `https://github.com/acme/widgets.git`, the repository the stand-in serves, and git fetches that address from the project itself. Each folder `tests/app/fixtures/NAME.pulls/N` is the project as pull request `N` has it, committed as `refs/pull/N/head`. `GH_TOKEN` is a placeholder. The requests the service got are in `.git/fake-github.log`, one a line, without the token. It also answers the check for updates, which sends no token, for `{"updates": {"api": "@GITHUB@/repos/wye/newer"}}` (a release 99.1.0 and six commits), `wye/current` (nothing newer) and `wye/broken` (an answer cut short) |
| `gitlab`, `bitbucket` | As `github`, with a scripted GitLab (`tests/fake_gitlab.c`) or Bitbucket Cloud (`tests/fake_bitbucket.c`) serving the same three pull requests. Its address is still `@GITHUB@`. The remote `origin` is `https://gitlab.com/acme/widgets.git` or `https://bitbucket.org/acme/widgets.git`; the placeholder token is `GITLAB_TOKEN` or `BITBUCKET_TOKEN`; the requests are in `.git/fake-gitlab.log` or `.git/fake-bitbucket.log`. A pull request's project is committed as `refs/merge-requests/N/head` on GitLab, and on Bitbucket as the branch `tests/app/fixtures/NAME.pulls/branches` names for it (`15 fix-handshake`, a line each) |
| `signed-out` | As `git`, with the remote `origin` set to `https://github.com/acme/widgets.git` and nothing to answer for it: the repository of someone who never signed in. A test's window looks for no token and asks no service that is not on this machine |
| `kube NAME` | `tests/fake_kube` plays the cluster of `tests/data/kube/NAME.json` (`FAKE_KUBE_SCENARIO`); name it as kubectl with `settings {"kubernetes": {"kubectl": "@BIN@/fake_kube"}}`. A test settles until the cluster is listed |
| `browser NAME` | `tests/fake_browser` plays the pages of `tests/data/browser/NAME.json` (`WYE_FAKE_BROWSER_SCENARIO`); name it as the agent's browser with `settings {"ai": {"browser": {"program": "@BIN@/fake_browser"}}}`. A test settles while a page loads, an input of yours is on its way or a recording is being closed |
| `docker NAME` | The runner starts a `tests/fake_docker` for that test alone, on a socket of its own, with `tests/data/docker/NAME.json`, and gives it as `DOCKER_HOST`. A test settles until Docker answered, listed and inspected its containers; `advance` brings rounds of stats |
| `podman NAME` | The runner puts a `podman`, a link to `tests/fake_docker`, in a folder first on the `PATH`, names `tests/data/docker/NAME.json` in `FAKE_PODMAN_SCENARIO`, and unsets `CONTAINER_HOST` and `XDG_RUNTIME_DIR`: the Podman tab finds no socket, asks that program, and it serves the scenario as `podman system service`. A test settles until the service answered, listed and inspected its containers |
| `lsp` | The editor runs without `--no-lsp`, so the language servers named in `settings` start: `tests/fake_lsp.c` as `"lsp": {"c": {"command": ["@BIN@/fake_lsp"]}}`. A test settles until every server a document waits for has answered `initialize`. The stand-in strips trailing spaces when asked to format, and keeps the answer for a document that holds `HOLD` until it is told of a change to a watched `.c` file (a `disk-write` of one), so a test decides what happens while a save waits for the formatter |
| `history FILE` | As `git`, then `FILE` committed again in five parts, a fifth of its lines each from the top: by Ada Lovelace 3 years ago, Bob Stone 5 months ago, Grace Hopper 2 weeks ago, Ada Lovelace 3 days ago and Bob Stone an hour ago |
| `stash FILE` | As `git`, then the line `stashed` added to `FILE` and stashed with the message `kept for later` |
| `repo FOLDER NAME BRANCH` | A second repository beside the project: a copy of `tests/app/fixtures/NAME` in `@PROJECT@/../FOLDER`, everything committed, then the branch `BRANCH` checked out. Add it with `action add-folder-to-project:@PROJECT@/../FOLDER`. `FOLDER` cannot be `project`, `config`, `trash`, `data` or `devices` |
| `# ...` | A comment |

Tags: `slow` tests run only when asked; `macos` ones only on macOS; `needs-emoji-font` ones only
where a colour emoji font is installed; a failure of a `quarantine` test is reported but does
not fail the suite.

### Fixtures

`tests/app/fixtures/` holds small projects. They are copied for each test and never changed in
place.

| Fixture | What it holds |
| --- | --- |
| `basic` | `a.txt` (three lines), `b.txt`, `notes.md`, `sub/c.txt`, a `.gitignore` that ignores `ignored.txt` |
| `unicode` | `wide.txt`: CJK, a combining accent, an emoji, a tab |
| `code` | `main.c`: nested blocks for folds, brackets and indentation |
| `pdf` | `guide.pdf` (three pages: Letter, Letter turned by `/Rotate 90`, A4), `square.pdf` (one page of 400 x 400 points), `broken.pdf` (not a PDF) |
| `attachments` | Files for the agent: `guide.pdf` (the `pdf` fixture's) and `blob.bin` (bytes that are no text), which go as themselves; `report.docx` (a heading and two paragraphs), `archive.zip` (`notes.txt`, `report.docx` and the binary `logo.bin`), `long.docx` (1500 paragraphs, more than a message takes) and `locked.docx` (a compound file as Office writes one for a document behind a password), which go as their text or are refused. All but `guide.pdf` are written by `tools/make_office_fixtures.py` |
| `sheets` | Tables: `budget.xlsx` (the sheets Costs, Notes and the hidden Draft; a date and a formula), `plan.ods` (one sheet, with the empty rows a spreadsheet repeats to its end), `people.csv` (three records, a quoted comma) and `long.csv` (1501 records). Written by `tools/make_office_fixtures.py` |
| `encodings` | Files that are not plain UTF-8: `latin1.txt` (`café`, `naïve`), `long-latin1.txt` (forty lines `élément NN`), `cp1251.txt` (`Привет` in Windows 1251), `euro15.txt` (`10 €` in ISO 8859-15), `utf16le.txt` (`hé €`, with a byte order mark), `utf16be-no-mark.txt` (`hi`), `bom.txt` (UTF-8 with a mark), and `utf8.txt` (`plain café`) |
| `lines` | `a.txt` (twenty lines `line 01`...), `sub/b.txt`, an ignored `.env`, and `.agents/linked` naming it: what the scripted model's "edit three" changes |

`basic/ignored.txt` is ignored by the fixture's own `.gitignore`, and so by Git too: add it with
`git add -f`.

### The clock

A test has a clock of its own. It starts when the editor starts and moves only when the test
says `advance MS`, or by one frame (16 ms) for each frame of an animation that runs while the
test settles. Undo grouping, the status message timeout, the cursor's blinking and the session
timer all read it, so they are tested without waiting. `wait MS` is refused in a test: it would
wait for real time.

### Settling

After every command the test settles: it draws frames until nothing is pending, that is no frame
to draw, no animation, no work on the thread pool or completion waiting for the main thread, no
file still loading in the background (unless `hold-loads` holds it), no scan of the project, no change on disk not yet looked at, and the first git status of the project done (so a test knows from its first command whether the project is a repository), no turn of the agent under way, and no external agent still starting or still to answer a change of its model or of one of its options, and no
request to the debug adapter still without its answer (a value under the pointer, a line of the
console, the frames and variables after a stop). The editor has 20
seconds of real time to become idle, and an animation 3000 frames of its own (48 s of the
test's clock); one that never does fails the test, and the message says what it was still
waiting for, for how long, and how many frames it drew. Work is given time and not a number
of frames: how many frames are drawn while a job runs depends on how fast the machine draws,
so a count of them failed tests on a machine that drew fast while its programs ran slowly.
`nosettle` before a command skips this once, to check a state in between. `settle` settles
explicitly.

A language server may still have a request to answer when the editor settles. Use
`wait-lsp TEXT` to wait for a substring of its visible results. It checks `hover`, `completion`,
`lens.lines`, `swatches`, `inline-completion`, `linked-edit` and `status`, each followed by a
space and the query's value. For example, `wait-lsp status saved` waits for the save after a
formatting request.

The first command runs once the project has been scanned and the first frame drawn.

### Commands

In a test's commands, `@PROJECT@` stands for the folder of the test's own copy of its fixture,
for the commands that take a path (`action open-project:@PROJECT@/sub`). `@UNSAVED@` stands for
the folder that keeps the project's unsaved texts ([Hot exit](hot-exit.md)), as a path from the
project, which is what the `disk-` commands and the `file` query take
(`disk-write @UNSAVED@/u-1 garbage`).

A test ends at its `quit`, or with the command that makes Wye quit (`action quit` answered, the
last window closed). When Wye quits and commands are left, the test fails: they never ran.

A test has every command of a [script](command-line.md#scripts---script), and these:

| Command | Effect |
| --- | --- |
| `expect QUERY VALUE` | Fails the test unless the query's value is `VALUE` |
| `expect-not QUERY VALUE` | Fails the test when the query's value is `VALUE` |
| `expect-match QUERY REGEX` | Fails the test unless the regular expression matches somewhere in the value |
| `expect-no-match QUERY REGEX` | Fails the test when the regular expression matches somewhere in the value |
| `expect-visible TARGET` | Fails the test unless the target is on screen |
| `expect-hidden TARGET` | Fails the test when the target is on screen |
| `dump [PATH]` | Prints every query and its value, or writes them to a file. Run it to write a new test |
| `advance MS` | Moves the test's clock forward |
| `settle` | Draws frames until nothing is pending |
| `nosettle` | The next command does not settle |
| `click TARGET [MODS]` | A click at the centre of a target. Also `double-click`, `triple-click`, `middle-click`, `rclick` |
| `hover TARGET` | Moves the pointer onto a target |
| `drag TARGET to TARGET [MODS]` | Press, move, release |
| `drag TARGET by DX DY [MODS]` | The same, by a distance in points |
| `scroll TARGET by DX DY` | Scrolls at a target. A positive `DY` moves the text up, as in `scroll X Y DY` |
| `disk-write PATH TEXT` | Writes a file of the project (`TEXT` or `<<` block), then tells the editor as its watcher would, and the language servers that watch such files |
| `disk-append PATH TEXT` | Adds to the end of a file |
| `disk-delete PATH` | Deletes a file, or an empty folder |
| `disk-mkdir PATH` | Makes a folder |
| `disk-rename FROM TO` | Renames a file or folder |
| `disk-touch PATH` | Gives a file a new modification time, with the same text |
| `clipboard-image PATH` | Puts the bytes of a picture of the project on the test's clipboard, as if it had been copied |
| `hold-loads on`, `hold-loads off` | Files large enough to be read in the background wait to start while on, so the test sees their tab loading; settling does not wait for them. Off starts them, and settling waits until they are in. Kept across `restart` |
| `hold-hot-exit on`, `hold-hot-exit off` | While on, the unsaved texts [hot exit](hot-exit.md) keeps wait to be written, so a test decides when the writes under way end. Off writes those waiting, newest first, then finishes them oldest first, as writes ending out of order would |
| `restart` | Shuts the workspace down and starts it again on the same project and configuration, as quitting and starting would |
| `release` | Every modifier key let go: a `key` press leaves its modifiers held until this (Ctrl+Tab's list opens the tab chosen when Ctrl is let go) |
| `window-focus on`, `window-focus off` | The window gains or loses the keyboard, as switching to another program does (autosave's `"on_window_change"`) |
| `window N`, `window N COMMAND` | Window `N` comes to the front, as if the person had clicked it, and the commands that follow are for it; with a command, that command runs there. Windows are counted from 1, in the order of the `windows` query |
| `restart-all` | Every project is shut down and Wye starts again with no path, as after quitting and opening it from the Dock: the windows come back from the session, as `windows.restore` says |

`MODS` are words after the target: `shift`, `alt`, `cmd`, `ctrl`. `double-click` sends two
clicks, the second counted as a double click, as the system does.

A `VALUE` is the rest of the line, with `\n`, `\r`, `\t` and `\\` understood. `<<` instead takes the
lines that follow, up to a line `>>`; each of those lines ends with a line break:

```
expect text <<
line one
line TWO
>>
```

### Queries

A query names something the editor holds and answers with text. `dump` lists them with their
values.

| Query | Value |
| --- | --- |
| `tray` | The menu of the [icon in the menu bar](menu-bar-icon.md), a line for each item: its title, ` | ` and its action, `-` for a line between items: `✓ project | focus-window:1`, `-`, `New Window | new-window`. The same in a hidden run, which shows no icon |
| `tray.count` | The number beside that icon: the agent threads of every project that ask, failed or finished unseen |
| `windows` | How many windows the process has, then a line for each: its number, `*` on the one that has the keys, its project's folder (`no folder` without one) and its active tab (`no tab` without one): `2`, `1: project, a.txt`, `2*: project, no tab` |
| `window N QUERY` | Any query, as window `N` answers it: `expect window 1 dirty true` |
| `window.frame` | Where the window is on the desktop and its size, in points: `X,Y WxH` |
| `lsp.instances` | How many language servers the process runs, over every project. Two windows on one project share its servers, which count once |
| `text` | Text of the active tab: its buffer, or a terminal's screen |
| `terminal.pictures` | The pictures on the active terminal's screen, one line each where it starts: `COLSxROWS cells, WxH px, at ROW:COL` (the cell of the picture that row and column show), then `textures N`, the pictures drawn |
| `line N` | Text of line `N` of the active tab, from 1, without its line break |
| `colors N` | Line `N` as it is colored: each run of a style written `{style:text}` (`{number:e4236de}`), plain text as it is |
| `lines` | Number of lines |
| `cursor` | `row:col` of the primary cursor, from 1:1. The column counts characters |
| `cursors` | Number of selections |
| `pointer` | The mouse pointer's shape where it was last moved: `arrow`, `resize-columns` over an edge dragged sideways, `resize-rows` over one dragged up and down |
| `selection` | Text of the primary selection |
| `selections` | Every selection as `row:col-row:col`, from where it started to the cursor, comma separated |
| `completion` | `closed`, or the labels the completion menu shows (the first 20), comma separated, the selected one marked with `*`, a snippet followed by ` (snippet)`: `*fori (snippet),for` |
| `focus` | `editor`, `find`, `replace`, `picker`, `tree`, `project-find`, `git`, `commit`, `debug`, `collab`, `agent`, `extensions`, `outline`, `database`, `review` or `compare-old` (the left column of a split comparison) |
| `tabs` | Names of the active pane's tabs, comma separated, the active one marked with `*`: `a.txt,*b.txt` |
| `tab` | Name of the active tab |
| `tab.kind` | What the active tab shows: `text`, `markdown` (a rendered Markdown file), `image` (a picture, an SVG drawn or a PDF), `terminal`, `grid`, `containers`, `container`, `kubernetes`, `kubernetes-object`, `statistics`, `settings`, `notebook` (a notebook shown as its cells) or `hex` (a file in the hex editor) |
| `panes` | Number of panes that hold tabs |
| `pane` | Number of the focused pane, or `dock` |
| `zoomed` | Number of the zoomed pane, `dock`, or `no` when none is |
| `layout` | The pane tree: `row(tabs:2, column(tabs:1, tabs:1))` |
| `scrollbars` | For each pane, in the order of `pane N`, whether its tab shows its scroll bars now (`scrollbar.show`; with `"auto"` they fade 1.3 s after the last scroll): `shown`, `hidden` or `empty`, comma separated: `hidden, shown` |
| `scrollbars.side` | The scroll bars the side panel's list shows now: `down`, `sideways`, `down, sideways`, or `hidden` |
| `dirty` | `true` or `false` for the active tab's document |
| `encoding` | The encoding of the active tab's file, as `save-with-encoding:NAME` takes it: `utf-8`, `windows-1252`, `utf-16le-bom` (with a byte order mark); ` damaged` after it when bytes the encoding cannot read were replaced |
| `tab.disk` | What the active tab's file became on disk under its unsaved changes: `unchanged`, `changed` (the yellow tab that asks at the next save) or `deleted` |
| `coverage` | The coverage marks of the text in front ([Code coverage](coverage.md)), each as `LINE:covered:HITS`, `LINE:uncovered:0` or `LINE:partial:TAKEN/BRANCHES`, `, ` between; empty when no report speaks of the file |
| `coverage.summary` | What is loaded: `total 58% 7/12; src/calc.c 62% 5/8; src/util.c 50% 2/4`, the percentage rounded down, then lines that ran and lines; empty when nothing is loaded |
| `coverage.stale` | `yes` when the file in front was written after its report, else `no` |
| `coverage.shown`, `coverage.dimmed` | `yes` or `no`: whether the marks of the text in front are drawn in the gutter, and whether faded |
| `coverage.status` | What the status bar says of the file in front: `62%`, `coverage: stale`, or empty |
| `coverage.reports` | The reports by name, each with its format or why it was refused: `cov/lcov.info (lcov); README.md (not a coverage report: ...)` |
| `coverage.not_found` | The paths of the reports that are no file of the project, `; ` between |
| `coverage.tree` | The figures the file tree shows (`coverage.show_in_tree`), each with its color: `src 58% warn; src/calc.c 62% good` |
| `coverage.tab` | The Coverage tab as the grids give their state: its tag, then the rows with tabs between the cells |
| `bookmarks` | Every bookmark of the project ([Bookmarks](bookmarks.md)), `path:line` sorted by path and line, `; ` between; empty when there is none |
| `color-picker` | The color picker ([Color picker](color-picker.md)): `TEXT h H s S v V`, the field's text and the hue (degrees), saturation and value (percent) the square shows, or `closed` |
| `hex` | The hex tab in front ([Hex editor](hex-editor.md)), one line each: `file:` its path, `size:` in bytes, `cursor:` the offset, `digits` or `text` and ` low` before a byte's second digit, `modified:` `yes` or `no`, `undo:` the changes undo can take back, `row:` the cursor's row as drawn (offset, bytes, characters between bars), `first row shown:`; `closed` when the tab in front is not one |
| `hot-exit` | The texts kept on disk for the project ([Hot exit](hot-exit.md)), sorted, `, ` between: a file by its path as its tab shows it, an untitled tab as `untitled N`; empty when nothing is kept |
| `indent` | How the active tab indents: `spaces N` or `tabs N` (N: the width of a tab), from the settings, the language and `.editorconfig` |
| `wrap-guide` | The column of the wrap guide an `.editorconfig`'s `max_line_length` adds to the active tab, or `none` |
| `loading` | `true` while the active tab's file is still being read in the background, else `false` |
| `large-file` | What the `large_files` settings turn off for the active tab's file: `no`, `plain`, `read-only` or `plain, read-only` |
| `syntax` | The language the active tab's syntax tree parses, or `none` (plain text, or a large file) |
| `status` | The status bar's message |
| `modal.mode` | Modal editing's mode as the status bar shows it (`NORMAL`, `V-LINE`, `INS`...), with `  recording @q` while a macro is recorded; empty when it is off or the keyboard is not in a text tab ([Modal editing](modal-editing.md)) |
| `modal.line` | The keys of a command being written (`"a2d`), or the command line (`:%s/a/b/`, `select: word`) |
| `modal.cursor` | The shape the last frame gave the cursor: `bar`, `block`, `underline`, `hollow`; empty when modal editing is off |
| `modal.yank` | The text the last frame highlighted as just yanked; empty for none |
| `modal.at` | Where the cursor is drawn, `ROW:COL` from 1, as the status bar shows it: on the last character of a Visual selection rather than after it |
| `modal.numbers` | `relative` when the last frame counted line numbers from the cursor, else `absolute` |
| `preview` | What the status bar says about the image, PDF, circuit board or 3D model of the active tab: `page 2 of 3   792 x 612   1.2 KB   92%`; for a PDF also `loading` or `this PDF cannot be shown`; for a board `20.1 x 10.1 mm   6 layers   top   150%`, or what stopped its file from being read; for a model `12 triangles   20 x 10 x 5   around 45, above 30   100%`, or what stopped its file |
| `compare` | The active comparison: `LAYOUT OLD → NEW +ADDED -REMOVED`, as `unified old.txt → new.txt +3 -2` |
| `statistics` | The Statistics tab, one line each: `scope:` the folder (`/` for the project), `state:` `counting`, `done` or `none`, `ignored:` `included` or `left out`; once counted `files: N, N binary, N unread, N folders`, `lines: N code, N comment, N blank`, `languages:` name and lines of code of each, `folders:` path (`.` for the files directly in it) and lines, `longest:` path and lines. `closed` with no tab |
| `settings-editor` | The Settings tab: `group:`, `search:`, `language:` (`all` or a language's name), `error:` (why settings.json does not parse, or `none`), `editing:` (the key whose field is open, or `none`), then one line per setting shown, `KEY = VALUE`, lists with commas, ` (modified)` after those settings.json sets. `closed` with no tab |
| `settings-unlisted` | The keys of the default settings that no row of the Settings tab covers, one a line; `none` when every key has one |
| `settings-absent` | The settings the application reads itself (collaboration, the agent's own keys, `inline_completions`, the objects) whose key the default settings lack, one a line; `none` when every one has its default |
| `compare.changes` | Number of changes of the active comparison |
| `compare.old` | Text of the left column of the active comparison when split (blank rows included), else empty |
| `title` | What the title bar says: the folder git looks at (the project's, or one added to it), then the branch when there is a repository (`project main`) |
| `agent.images` | The pictures drawn in the agent panel's conversation, as paths from the project, comma separated |
| `agent.cards` | The cards of attached files in the agent panel's conversation, as `name: detail` (`report.docx: DOCX · 959 bytes`, `main.c: lines 3 to 4`), comma separated |
| `agent.threads` | Number of open agent threads |
| `agent.thread` | Title of the thread shown |
| `agent.state` | `idle`, `working`, `done`, `failed` or `asking`, of the thread shown |
| `agent.states` | The state of every open thread, comma separated, the shown one marked with `*` |
| `agent.attention` | Number of threads that ask, failed or finished unseen |
| `agent.draft` | What is typed in the thread's message box |
| `agent.attached` | The names of what is attached to the next message, comma separated |
| `agent.attached-text` | What the attachments add in front of the next message, as the agent gets it |
| `agent.profile` | The id of the profile of Wye Agent in use: `write`, `ask`, `minimal` or one of the settings |
| `agent.own-rules` | Number of the default rules of the rules library |
| `agent.checkpoints` | The person's messages of the thread shown that have a checkpoint, by their note counted from 1, comma separated |
| `agent.last` | The agent's last answer |
| `agent.shown` | The last answer as the panel lays it out: in a thread about a review, its proposals as cards (Markdown with `wye-proposal:` links) |
| `agent.transcript` | The whole conversation, as Copy Thread writes it |
| `agent.queued` | Number of messages waiting |
| `agent.compacted` | How many messages of the conversation the thread's summary stands for; `0` for a thread that was not compacted |
| `agent.summary` | The summary Wye Agent's model is sent in their place; empty for none |
| `agent.usage` | The line above the message field of the thread shown: tokens, speed, `ctx` and how much of the model's window is filled |
| `agent.pins` | The pinned messages of the thread shown, as the numbers of their notes from 1: `2,5`; empty for none |
| `agent.kept`, `agent.closed` | Number of threads kept on disk for the project; of those, the closed ones |
| `agent.mode` | `ask`, `auto` or `plan` |
| `agent.rules` | The rules file of the project that Wye Agent is sent with the thread shown; empty for none |
| `agent.plan` | The text of the thread's plan, written with `write_plan`; empty for none |
| `agent.plan_version`, `agent.plan_approved` | The plan's version, from 1; the version approved with Proceed; `0` for none |
| `agent.plan_comments` | The comments on the plan not sent yet, one a line, as `STEP:TEXT`: `STEP` from 1, `all` for the whole plan, `earlier` for a step of an earlier version |
| `agent.parent` | The title of the thread that delegated this one; `(closed)` when it is not open; empty for none |
| `agent.delegations` | Number of delegate calls under way, of every thread |
| `agent.model` | The model named under the field: the external agent's, or Wye's own; empty while an external agent has told none |
| `agent.undo` | The change of the agent's settings that Undo would take back, as the conversation says it; empty for none |
| `agent.commands` | `none` (the folder is not trusted), `confined` or `not confined` |
| `agent.branch`, `agent.folder` | The branch of the thread's worktree, or of the worktree its agent made (empty in the project's folder); the folder it works in |
| `agent.where`, `agent.where-label` | Where the thread works, as the tip of the control under the message box says it (`On main, in the project's folder`); what that control shows (the branch; empty when it is not shown) |
| `agent.tip` | The small box drawn over a control under the message box or under a thread's tab, as of the last frame; empty when there is none |
| `agent.changes` | The files whose changes the thread proposed, relative to its folder, comma separated |
| `agent.toggles` | The on/off controls under the message box, in their order: `Fast mode=off:icon,Verbose=off:text,Follow=on:icon`, where `icon` or `text` says how each is shown |
| `agent.times` | The marks of time on screen in the agent panel, from the top, separated by ` \| `: days, pauses, the times of your messages, the ends of turns, and the time of a note under the pointer; a mark under the pointer as it says it then |
| `agent.following` | `true` while the editors follow the agent, else `false` |
| `agent.mark` | The lines where an agent last was in the file in front, read or written, from 1, as `5-7`, while they are marked; empty for none |
| `agent.tint` | How much of their tint is left, in hundredths: `100` when just read or written, `0` once it is gone or without a mark |
| `agent.site-rules` | The site rules of the agent's web tools: `project:A,B allowed:C denied:D`, the sites allowed in this project, allowed everywhere and denied everywhere |
| `agent.web-search` | The search service `web_search` asks and the ones extensions bring: `searxng`, `brave providers:brave`, or `brave (not there)` when no extension brings the one named |
| `agent.label` | The label drawn at those lines: `AGENT · reading` or `AGENT · writing`; empty when none is |

An `agent.` query is about the thread shown; `agent.last:2` asks the same of the second thread
(from 1), for every `agent.` query but `agent.threads`, `agent.states`, `agent.attention`,
`agent.kept` and `agent.closed`.
| `picker` | `closed`, or the picker's title |
| `picker.items` | Number of items |
| `picker.item N` | Label of item `N`, from 1 |
| `picker.sub N` | Second line of item `N` (the branch picker's author, date and subject) |
| `picker.detail N` | What item `N` shows beside its name (a task's command, what an agent's option is set to) |
| `picker.tab` | Name of the picker's tab shown, empty when it has none |
| `picker.group N` | The title of the group item `N` of the picker is in (`Open Windows`, `Recent`); empty for an item in none |
| `picker.footer` | The buttons under the picker's list, separated by ` \| `; empty when there are none |
| `picker.header` | The header above the list, empty when there is none |
| `picker.selected` | Number of the selected item |
| `picker.text` | What is typed in the picker's field |
| `picker.cursor` | `end` when the field's cursor is drawn where its text ends, else `N px before the end` |
| `picker.none` | The row that says nothing matches: `inside` the box, `outside` it, or `none` when there is no such row |
| `find` | `open` or `closed` |
| `find.count` | Matches in the active file, in the output of the terminal in front, or in the agent's conversation when the find bar is on it |
| `find.current` | Number of the selected match, 0 for none |
| `runnables` | The lines of the active file that have a ▶, from 1, with their names: `5 TestAdd; 11 TestSub` |
| `outline` | The symbols of the active file in order, each after a dot per level it is nested: `%% Load; .area` |
| `python.interpreter` | What the status bar says of the project's Python, whatever file is in front: `.venv 3.12.4`, `python3 (.venv not trusted)` |
| `python.path` | The interpreter that runs: its path, or `python3` when there is none |
| `status.python` | The status bar's Python item for the file in front; empty unless it is a Python file |
| `python.packages` | The list of packages as last read: `loading`, the error, or `numpy 2.1.0; requests 2.31.0 -> 2.32.3` |
| `python.cells` | The code cells of the active Python file, each with the line of its marker from 1 (0 for what is above the first) and its title: `0; 3 Load; 7 [markdown] Notes; 9` |
| `python.console` | What the Python Console's terminal holds; empty when there is none |
| `notebook.mode` | The notebook in front: `command`, `edit`, `input` (a cell asks for a line) or `error` (the file is not a notebook); `json` when it is shown as text, `none` when the tab is not a notebook |
| `notebook.kernel` | The kernel's badge: `not started`, `starting`, `idle`, `busy`, `waiting for input`, `ended: shut down` |
| `notebook.selected` | The selected cell, from 1; 0 in a notebook without cells |
| `notebook.cells` | Every cell with its kind, its run count and its text, lines joined by `\|`: `markdown: # Sums; code[1]: x = 41\|x + 1; code[ ]: ; code[*]: wait()` |
| `notebook.outputs` | The outputs of the selected cell: `stream: hi\|; stderr: warn\|; result: 42; result: picture 1x1; error: ValueError: bad`; an output that is not shown ends with its line, `[text/html is not shown]` |
| `notebook.input` | The question a cell asks and what is typed so far: `Who? \|Ada`; empty when none asks |
| `notebook.text` | The text of the selected cell |
| `notebook.error` | Why the file is not shown as a notebook; empty when it is |
| `data` | The table of a Python value in the dock ([View as Table](notebooks.md#view-as-table)): a line `order: column 3 descending, read` (`as it is` with no order, `waiting` until its rows came), a line `grid result rows=200 tag=DataFrame · 450 rows`, the view's first row, then the column names and the rows, cells separated by tabs. `complete` is there once every row is read |
| `sheet` | The spreadsheet or CSV table in front ([Spreadsheets](spreadsheets.md)): `reading` while its file or text is read, a line `sheet NAME` for each sheet of a workbook (` (hidden)`, ` (a chart)`, ` active` for the one shown; none for a CSV file), then the grid as `data` gives it: `grid result rows=4 complete` with ` tag=...` when rows or columns are left out, `error: ...`, the view's first row, the column names (`A`, `B`...) and the rows; `closed` when the tab in front is not one |
| `kube` | The Kubernetes tab: a line `kubernetes context=NAME state=ready synced version=V` (`kubernetes closed` when it is not open), `error ...`, `kind KIND why` for a kind not listed, then `box NS cards=N`, `card Kind/ns/name HEALTH ready=R/D pods=P restarts=N` with ` reason=...`, ` dimmed`, ` selected`, `link FROM -> TO`, `filter TEXT`, and with the detail open `detail KEY view=VIEW` and its `row KEY: VALUE` lines |
| `docker`, `podman` | The Containers or the Podman tab: `endpoint RULE PATH (WHY)` (`endpoint none: ERROR`, `endpoint asking podman` while the podman program is asked), `version V`, `state ready`, then `box TITLE count=N` (a pod's title is `pod NAME`), `card PROJECT SERVICE NAME STATE x= y=` with ` dimmed`, ` locked`, `link FROM -> TO KIND LABEL`, `selected NAME`, `filter TEXT`, and the detail's lines; `containers closed` or `podman closed` when the tab is not open |
| `debug` | The debugger's state as text, as `wait-debug` reads it: state, frames, variables, watches, breakpoints with their settings (`break: prog.c:3 placed hit 2`), on functions (`function: inner placed`) and on data, the sessions when there are several (`session: * worker`), the current instruction of the disassembly, the console |
| `hover` | The text of the hover box, from a language server or the debugger (`counter = 5`); empty when it is closed |
| `doc.links` | The links of the documentation a hover or the completion menu shows, as `text -> target`, one after the other with ` \| ` between; empty for none |
| `doc.code-colored` | How many runs of code that documentation draws in a color of syntax, in the last frame |
| `tests` | The last test run: `none`, `running`, or `N passed, N failed, N skipped` |
| `find.options` | The options on: `case`, `word`, `regex`, space separated |
| `search.options` | The options of the project search that are on: `case`, `word`, `regex`, space separated |
| `search.rows` | The rows of the project search that are shown: `find`, `find replace`, `find files` or `find replace files` |
| `search.count` | What the project search found: `3 matches, 1 files` |
| `excerpts.folded` | How many files of the active tab of excerpts have their excerpts folded away |
| `status.right` | The actions of the items in the right half of the status bar, from the left, space separated |
| `find.error` | Why the query cannot be searched (an invalid regular expression), or nothing |
| `tree.rows` | Visible rows of the file tree |
| `tree.problems` | The rows of the file tree marked with a problem, as `path:error` or `path:warning`, space separated |
| `tree.row N` | Path of row `N`, relative to the project; for folders sharing a row, the last |
| `tree.name N` | What row `N` shows: its name, or `lib / core` for folders sharing it |
| `tree.selected` | Path of the selected row |
| `tree.scroll` | First row of the file tree on screen, from 1 |
| `tree.scroll-x` | How far the file tree is scrolled sideways, in points |
| `tree.marked` | How many entries are selected together (Cmd or Shift clicks); 0 for one row |
| `tree.sizes` | Sizes in the file tree: `off`, `weighing` while the folders are added up, `on`, or `waiting` before the first time |
| `tree.size N` | What row `N` shows as its size, and its part of the folder holding it: `1.5 KB 37%`; `…` while it is not known, nothing when sizes are off |
| `scroll` | First display row on screen, from 1 |
| `scroll-x` | How far the active editor is scrolled sideways, in points |
| `rows` | Display rows of the active view, soft wrap and folds included |
| `markdown.text` | The text of the Markdown preview in the active tab, as copying the whole page gives it |
| `markdown.diagrams` | How many Mermaid diagrams that preview draws |
| `dock.header` | The tabs at the top of the dock that holds the files: the first one's title (`project` for the project's name, or the panel's, `Agent`...), then the others, drawn as icons: `files`, and `git` with the number of changed files beside it; the one shown is marked with `*`: `*Agent, files, git 3` |
| `window.opacity` | How opaque the window is, in hundredths: `100` hides what is behind it |
| `tab.preview` | `true` when the active tab is a preview, which the next file opened by one click in the tree replaces |
| `swatches` | How many colors of the active file have a square of their color beside them: a stylesheet's, or those a language server finds |
| `minimap` | `off`, or what the active editor's minimap shows: `rows 1-200 of 950, view 1-28` (the rows in the strip, of how many, and the rows on screen) |
| `scrollbar.marks` | The matches of the find bar and the diagnostics marked on the active editor's scroll bar, each as its kind (`match`, `error`, `warning`, `information`, `hint`; `uncovered` for a line a coverage report says did not run) and where it is on the track in percent: `match 12%, error 40%`. Matches come first; several that fall on the same place of the track are one mark |
| `scrollbar.git` | The changes marked on the active editor's scroll bar, each as its kind (`added`, `changed`, `removed`), `staged` if it is, and where it starts on the track in percent: `changed 0%, added 55%`; empty when there are none, `scrollbar.git_diff` is off or `scrollbar.show` is `"never"` |
| `folded N` | `true` when line `N` starts a fold |
| `file PATH` | Contents of a file of the project on disk; `(missing)` when there is none |
| `file.hex PATH` | The bytes of a file of the project, in hexadecimal with a blank between them (`63 61 66 e9 0a`), for files that are not UTF-8; `(missing)` when there is none |
| `file.link PATH` | What a symbolic link of the project names, as written in the link; `(not a link)` for anything else |
| `file.sha256 PATH` | The SHA-256 of a file of the project, in hexadecimal, to tell that a file a test must not change, such as a workbook, kept every byte; `(missing)` when there is none |
| `exists PATH` | `true` or `false` |
| `git ARGS` | What git prints, trimmed, run in the repository git looks at (the project's, or that of a folder added to it) with `ARGS` split at spaces: `git log -1 --format=%s`, `git show :a.txt`, `git stash list`. Its error when it fails |
| `setting NAME` | Current value of a setting: `font_size`, `font`, `line_height`, `cursor_blink`, `line_numbers`, `relative_line_numbers`, `show_tab_bar`, `show_status_bar`, `breadcrumbs`, `sticky_scroll`, `tab_width`, `indent_width`, `use_tabs`, `soft_wrap`, `show_sidebar`, `sidebar_width`, `restore_session`, `hot_exit`, `format_on_save`, `zen_mode.center_layout`, `zen_mode.max_width` |
| `hints` | `on` while the shortcut hints are shown, else `off` |
| `hints.shown` | The badges drawn in the last frame, one per line: the action, then its keys |
| `theme` | Name of the theme in use: the one drawn, which while a list of themes is open is the one selected in it |
| `icon-theme` | Name of the icon theme whose drawings are in use; `wye` for Wye's own, also when the one asked for did not load |
| `theme.color NAME` | A color of the theme in use, by its name in [Themes](themes.md#all-colors), as `#rrggbbaa` (`theme.color background` -> `#1e1e2eff`) |
| `binding ACTION` | The key bound to an action, as the menus show it |
| `keymap.file` | `keymap.json` of the configuration folder as it is on disk; `(missing)` when there is none |
| `keymap.recording` | `off`, or the action keys are being recorded for and the keys pressed so far: `toggle-sidebar: cmd-k cmd-b` |
| `keymap.unknown-actions` | The bindings of the default keys and of each base keymap whose action does not exist, one per line as `KEYMAP KEYS ACTION`; empty when there is none |
| `clipboard` | The clipboard's text. A hidden window has a clipboard of its own, never the system's |
| `remote.cursors` | Carets of other replicas in the active file |
| `conflicts` | Number of merge conflicts in the active file |
| `conflict.hover` | The button above a merge conflict under the pointer: `ours`, `theirs`, `both`, `base` or `agent`; empty for none |
| `peek.hover` | The button of a change opened in place under the pointer: `stage` (which also names Unstage), `revert` or `close`; empty for none |
| `conflict.band N` | What the band above the `N`-th merge conflict of the active file says: `Use HEAD, env/prod, Both, Base \| Resolve with Agent \| Conflict 1 of 2`; empty when there is no such conflict |
| `conflict.note N` | What is written after line `N` when it is a conflict's marker line: `current change (ours)`, `common ancestor (base)` or `incoming change (theirs)`; empty for any other line |
| `extensions` | The installed extensions with their versions, `example 1.0.0 (off), quill 0.1.0 (update 0.2.0)` |
| `problems` | The problems of the active file, its language server's and Wye's own inspections, as `row:col message`, separated by `; `, in order |
| `misspelled` | The misspelled words of the active file, comma separated, in order |
| `highlights` | Number of uses of the name at the cursor the language server pointed out |
| `lens N` | What the code lenses of line `N` say, `1 reference \| Run`; empty for none |
| `lens.lines` | The lines of the active text that have a row of code lenses above them, `1,4,5`; empty for none |
| `inline-completion` | The inline completion shown as grey text at the cursor, from where it was offered; empty when none is |
| `linked-edit` | The text at the cursor that typing changes in two places at once (a tag's name, or what the language server links); empty when none is |
| `about` | `open` or `closed`: the About panel |
| `storage` | What the files that can be cleaned up take, as the About panel says it: `1.5 KB`, or `1.5 KB, over the limit of 1.0 KB` |
| `performance` | `open` or `closed`: the performance panel |
| `macro.recording` | `true` or `false`: whether a macro is being recorded |
| `macro.steps` | Number of steps of the macro last recorded, or of the one being recorded |
| `macro.saved` | The names of the macros saved in the configuration folder, sorted, space separated |
| `zen` | `on` or `off`: zen mode |
| `zen.margin` | Points between the active pane's left edge and its text: 0 unless zen mode centres the text |
| `line-numbers` | `true` or `false`: whether the gutter shows line numbers, zen mode included |
| `performance.cpu` | The rows of "CPU by part", the largest first: `Main thread, Drawing`; empty while it measures |
| `performance.memory` | The rows of "Memory by part", the largest first: `Other, Fonts, Documents` |
| `a11y.tree` | The tree a screen reader is given, one node per line, two spaces per level: `LABEL, ROLE` then `checked`, `selected`, `dimmed`, `expanded` or `collapsed`, the value, `3 of 17` (or `N rows`), the key. Empty while no tree is made |
| `a11y.focus` | The node that has the keyboard, as `ROLE: LABEL` (`text area: notes.md`, `button: Commit`) |
| `a11y.said` | Everything announced so far, the last 16, one per line |
| `a11y.last-said` | The last announcement |
| `a11y.sounds` | The sounds played for the lines the cursor reached, the last 16, by name and in order: `fold breakpoint` (`error`, `warning`, `breakpoint`, `fold`). A hidden window plays none of them aloud |
| `a11y.unlabeled` | The nodes that can be pressed or focused and have no name, as `ROLE at X,Y` per line; empty when every one has |
| `a11y.tab-moves-focus` | `true` or `false`: whether Tab moves between controls |
| `telemetry` | `closed`, or the page the telemetry panel shows: `metrics`, `events`, `reports` |
| `update` | The check for a newer Wye: `off`, `not checked`, `checking`, `up to date`, `failed`, or what was found as the card titles it (`Wye 99.1.0 is available`, `6 new commits on main`), with ` (skipped)` after one the person skipped |
| `update.card` | `closed`, or the card's lines: the title, what this build is, each note (`- text`) or commit (`SHORT text`), the count of the rest, then each button as `[Label]` |
| `prediction` | How the predicted edit on screen is shown: `none`, `box`, `ghost` (text on one line), or `ghost, 2 lines below` (`above`) for whole lines |
| `voice.model` | The Whisper model for the language in use (`"models"`, else `"model"`) |
| `voice.language` | The language voice input transcribes: `auto` or a code |
| `voice.microphone` | The recording device voice input uses, `(default)` for the system's |
| `http` | `idle`, or `sending NAME` while a request of a request file is on its way |
| `device` | A line `flash: none`, or `flash: working: ...`, `done: ...`, `failed: ...` with the flash's last words; then a line for each serial monitor, `monitor: open PORT BAUD`, `waiting` or `held` (left to a flash) |
| `http.response` | The text of the Response tab of the HTTP client; empty when there is none |
| `git.message` | The text of the commit message field |
| `git.trust` | Why git is not run in the folder: `the folder is not trusted to run filter.NAME.clean in .git/config`; empty when git is run |
| `git.message-state` | `writing` while the model is asked for a commit message, else `idle` |
| `git.blame-column` | `off`, `on` (asked for, not drawn in the active tab) or `shown` |
| `git.blame N` | The blame column's cell for line `N`, without its age: `Ada Lovelace`, `not committed`, or `-` for a line with none |
| `git.blame-age N` | How long ago line `N` was written, as its bar in the blame column has it: `day`, `week`, `month`, `year` or `older`; `-` when it has no bar |
| `git.pull`, `git.push` | The command Pull and Push run now: `git pull --rebase`, `git push -u origin HEAD` |
| `merge` | `closed`, `narrow` (the merge editor is on but the tab is too narrow for its sides), or the names of its two sides: `Ours · HEAD \| Theirs · topic` |
| `merge.chunks` | What the three-way merge found: `1 ours, 2 theirs, 0 same, 1 conflict` |
| `merge.top` | The first line on screen of each column, from 1: `ours 3 \| result 5 \| theirs 4` |
| `merge.ours`, `merge.theirs` | The text of a side of the merge editor |
| `review.spec` | What the review compares, as written: `main...topic`, `head` |
| `review.branch`, `review.base` | The two sides as the bar names them: the branch reviewed (the current branch for the working tree) and what it is compared with |
| `review.against` | The whole of what follows the arrow: `main (merge base 1a2b3c4)` |
| `review.editable` | `true` when the newer side is the working tree, whose files can be edited from the review |
| `review.files` | The files in order, each with its status letter and counts: `M a.txt +1 -1, A b.txt +3 -0` |
| `review.coverage` | What the files' headers say of their changed lines, where a coverage report speaks of them: `src/util.c: changed lines: 1 of 2 covered`, `; ` between |
| `review.hidden` | Each row of hidden lines: how many, and the function the lines after it are in: `13: int main(void) {; 1: ` |
| `review.layout` | `unified` or `split`, then what was asked when that differs: `unified (split asked)` |
| `review.rows` | Display rows of the newer side; in the split layout `OLDER \| NEWER` |
| `review.row N` | Display row `N`, from 1: the newer side's text, or in the split layout `older \| newer`; empty for a row that is not a line, `~` for a side with no line there |
| `review.file` | The path of the file the cursor is in, empty off every file |
| `review.reviewed` | Files read of files listed: `1 / 3` |
| `review.mode` | `diff` or `guide` |
| `review.commits` | Commits the newer side has that the older side has not |
| `review.comments` | Comments not resolved, the hosting service's threads included |
| `review.threads` | Every comment and thread, resolved or not |
| `review.proposals` | The agent's proposals waiting under their lines, one per line: `path:LINE N`, with ` (old)` before ` N` on removed lines |
| `review.thread N` | Thread `N`, from 1: `path:LINE author: text \| author: reply`, `(old)` after the line for one on removed lines, then `[resolved]` and `[service]` (a thread of the hosting service) when they apply |
| `review.section` | `changes`, `commits` or `discussion` |
| `review.filter` | `unreviewed`, `reviewed` or `all` |
| `review.changes` | Changes not read yet of all of them: `2 / 5` |
| `review.hunks` | The header of each change shown, in order, with `[reviewed]` after one that is read: `@@ -1,3 +1,3 @@ [reviewed]; @@ -19,2 +19,2 @@` |
| `review.unchanged` | `shown` when every unchanged line is, else `hidden` |
| `review.log` | The subjects of the commits listed, the newest first, joined by ` \| ` |
| `review.commit` | The subject of the commit shown alone; empty with all the changes |
| `review.discussion` | What the Discussion lists, `open` or `resolved`, then each thread as ` \| path:LINE text` |
| `review.conversation` | The comments on the pull request itself, the oldest first: `author: text \| author: text` |
| `review.selected` | The commit or thread of a page the keys are on, from 1; 0 on the changes |
| `review.state` | `listing`, `ready` or `error` |
| `hosting.state` | `off` (`git.hosting` is `"none"`), `asking` while a request is out, else `idle` |
| `hosting.service` | The service of the last answer: `GitHub`, `GitLab` or `Bitbucket`; empty before one |
| `hosting.pull` | The pull request opened in the review: `#15 Fix the session handshake`; empty for none |
| `hosting.checks` | What its checks say: `5 passed, 1 failed` |
| `hosting.viewed` | The files the service has as viewed, comma separated |
| `hosting.outdated` | Threads not shown because their lines are gone |
| `menu` | The open context menu's rows, comma separated, `-` for a separator and ` (off)` after a row that cannot be chosen; `closed` when none is open |
| `record` | Screen recording: `idle`, or `recording window 2400x1600 frames 12 audio`: `recording` or `paused`, `window` or `tab`, the video's size in pixels, the frames written, and `audio` when the microphone is recorded |
| `record.file` | The last recording written: its file name and frames (`Wye Recording 2026-12-17 at 15.04.05.mp4 frames 41`), or `failed: ` and why; empty before the first |
| `hosting.log` | The name of the check whose log is open; empty for none |
| `browser` | The agents' browsers: a first line `browser:found viewport:1280x800 tab:open recording:no` (`browser:none why:...` when no browser is installed; `recording` is `no`, `yes` or `ending`), then a line for each thread that has one: its title in quotes, `current` and `shown`, `running`, `pages`, `page`, `url`, `title`, `taken-over`, `dialog`, `loading`, `busy`, the size of the picture on screen (`picture:1280x800`) for the one the Browser tab shows, and `failure:` with why a browser ended |

A query that has no answer now (`line 9` of a three-line file, `cursor` on an image) fails the
test. An unknown query makes the test malformed.

### Targets

Mouse commands name what they act on instead of giving coordinates. A target is looked up in
the last frame drawn, so it follows the layout, the font size and the window size.

| Target | Where |
| --- | --- |
| `tab "NAME"` | A tab, by the name on it |
| `tab-close "NAME"` | The cross of a tab (or its pin) |
| `tree "PATH"` | A row of the file tree, by its path in the project |
| `picker N` | Item `N` of the picker; in the branch picker with nothing matching, `picker 1` is the row that creates the branch |
| `picker-tab N` | Tab `N` of the picker, from 1 |
| `picker-footer N` | Button `N` under the picker's list, from 1 |
| `picker-alt`, `picker-remove` | The buttons of a picker's row, on the one under the pointer or else the selected one: what Enter with Cmd does (New Window), and the cross |
| `title-branch` | The branch in the title bar (not in a hidden window, which has no title bar) |
| `title-project` | The project's name in the title bar (not in a hidden window either) |
| `hint ACTION` | In a pane with no tab, the row that runs `ACTION`, such as `hint find-file`; `hint recent:NAME` is the recent project whose folder is called `NAME` |
| `pane N` | The middle of pane `N`. Panes are numbered from 1, the first of each split before the second |
| `scrollbar N` | The right edge of pane `N`, where its scroll bar is drawn; `hover scrollbar 1` shows it. `scrollbar side` is the right edge of the side panel's list, `scrollbar side-bottom` its bottom edge |
| `scrollbar-bottom N` | The bottom edge of pane `N`, where an editor that scrolls sideways draws its other bar |
| `divider N` | The line between the two halves of split `N`, numbered in the same order |
| `sidebar-edge` | The edge of the file tree's dock that drags |
| `status` | The status bar |
| `status-item ACTION` | The item of the status bar that runs `ACTION`, such as `status-item containers-show` |
| `tab-button ACTION` | A button of the active pane's tab bar, by its action: `go-back`, `go-forward`, `new-file` or `split-right` |
| `search-row NAME` | A button at the right of the project search: `replace` and `filters` show and hide those rows, `replace-all` is the button of the replace row |
| `excerpt-header N`, `excerpt-open N` | The header of the `N`th file drawn in a tab of excerpts, from 1, and its Open button, which shows while the pointer is on the header |
| `compare-button NAME` | A button of the active comparison's bar: `unified`, `split`, `whitespace`, `swap`, `previous` or `next` |
| `statistics-folder N`, `statistics-file N`, `statistics-crumb N`, `statistics-button NAME` | A part of the Statistics tab: the `N`th folder that can be entered and the `N`th longest file, from 1; a part of the path at the top, from 0 for the project; the button `refresh`, `ignored` or `more` (the other languages) |
| `setting KEY`, `setting-reset KEY`, `setting-item KEY:N`, `setting-add KEY`, `setting-up KEY:N`, `setting-down KEY:N`, `setting-remove KEY:N`, `settings-group NAME`, `settings-search`, `settings-language`, `settings-open`, `settings-error` | A part of the Settings tab: a setting's control, its Reset button, the `N`th item of a list (from 1) and its buttons, a group on the left (quoted when it has spaces), the search, the language button, Open settings.json, Open at the Error |
| `old-text ROW:COL` | A position in the left column of a split comparison, from 1:1 |
| `text ROW:COL` | A position in the active view, from 1:1, columns in characters. The click lands on the position, not after it |
| `gutter N` | The gutter beside line `N` |
| `blame N` | The blame column's cell beside line `N`, when the column is shown |
| `run N` | The ▶ at the left of the gutter beside line `N`: a runnable's or a code cell's |
| `cell N` | Cell `N` of the notebook in front, from 1: its text. Only a cell on screen |
| `cell-prompt N` | The prompt (`[1]:`) at the left of cell `N`; a click there selects the cell without editing it |
| `browser-take-over`, `browser-screenshot`, `browser-record`, `browser-system` | The buttons of the Browser tab's bar: Take Over (Hand Back while you hold the page), Screenshot, Record, Open in the System's Browser |
| `browser-page X,Y` | A point of the page the Browser tab shows, in the page's own points, wherever the picture is drawn. A click there reaches the page only after Take Over |
| `grid-column NAME` | The header of the column `NAME` of the grid in front, or of the dock's |
| `sheet NAME` | The button of the sheet `NAME` below the table of the workbook in front |
| `lens N` | The row of code lenses above line `N` of the active text |
| `swatch N` | The square of color before the `N`-th color of the active file, from 1 (among its first 64), when it is on screen |
| `color-square S,V` | The point of the color picker's square at saturation `S` and value `V`, in percent |
| `color-hue H` | The point of the color picker's bar of hues at `H` degrees |
| `color-alpha A` | The point of the color picker's bar of opacity at `A` percent |
| `hex-byte N`, `hex-char N` | Byte `N` of the hex tab in front (an offset as Go to Offset reads it): its two digits, or its character. Only a byte on screen |
| `review PART` | A part of the review: of its bar `branch`, `base`, `tab-changes`, `tab-commits`, `tab-discussion`, `filter-unreviewed`, `filter-reviewed`, `filter-all`, `unchanged` (Show unchanged lines), `all-changes` (Show all changes, with one commit shown), `guide`, `diff`, `agent`, and of a pull request `checks`, `submit` and `more`; `comment-explain`, `comment-ask` and `comment-review` (the agent's buttons in the comment being written); the columns `older-side` and `newer-side` of the split layout; the `+` of the gutter on display row N: `plus:N`, or `older-plus:N` on the older side of the split layout; the mark and the Revert of the Nth change shown: `hunk:N`, `hunk-revert:N`; in the Commits `commit:N`; in the Discussion `thread:N` and its buttons `thread-reply:N`, `thread-resolve:N`, `thread-copy:N`, the tabs `threads-open` and `threads-resolved`, and `page-checks`, `page-comment` of a pull request; the buttons of the agent's proposal N under its lines: `proposal-accept:N`, `proposal-discuss:N`, `proposal-dismiss:N` |
| `find-option NAME`, `search-option NAME` | A button of the find bar, or of the project search: `case` (Aa), `word` (W) or `regex` (.*) |
| `dock-icon NAME` | An icon at the top of the dock that holds the files: `files` or `git` |
| `minimap N%` | The point of the active editor's minimap `N` percent of the way down its strip; `minimap` alone is its middle |
| `agent PART` | A control of the agent's panel: `send` (the round button in the message box while the agent is idle), `code-N` (the `N`-th code block of the conversation on screen), `image-N` (the `N`-th picture of the conversation on screen), `card-N` (the `N`-th card of an attached file on screen), `time-N` (the `N`-th mark of time on screen, from the top), `note-N` (the first row of the `N`-th note of the conversation, from 1, when it is on screen), `queued-N` (the text of the `N`-th queued message, left of its arrow and cross), `copy` (the Copy button over the code block under the pointer), `stop` (the same button while it works), `link:HREF` (the first link to `HREF` on screen, as `link:wye-plan:proceed` on a plan's card), `follow` (the sight icon under it), `where` (the branch where the thread works, under the message box), `thread-N` (the tab of the `N`-th thread), `pin-N` (the `N`-th pin mark on screen, from the top), `pin` (the unlit pin offered on the message under the pointer), `find` (the lens at the top of the panel), `match` (the selected match of the find bar in the conversation) |
| `menu-item "LABEL"` | A row of the open context menu, by its label: `menu-item "Record Tab"` |
| `update-button "LABEL"` | A button of the card of an update, by its label: `update-button "View Release"` |
| `record-control NAME` | A control of a screen recording floating at the bottom right when there is no status bar: `mark`, `pause` or `stop`. With a status bar, use `status-item record-stop` and `status-item record-pause` |
| `peek BUTTON` | A button of the change opened in place: `stage` (Unstage once it is staged), `revert` or `close` |
| `conflict BUTTON`, `conflict N:BUTTON` | A button above the first (or `N`-th) merge conflict on screen: `ours`, `theirs`, `both`, `base` or `agent` |

`tab`, `text`, `gutter` and `blame` take `in pane N` to look in another pane: `click text 2:1 in pane 2`.
A target that is not on screen fails the test with a message saying so: a test scrolls first,
as a person would. Two tabs of the same name in different panes need `in pane N`. Raw
coordinates (`click X Y`) remain for tests about geometry.

### Exit status

| Status | When |
| --- | --- |
| 0 | The test reached `quit` and every expectation held |
| 1 | An expectation failed, a target was not there, a `disk-` command failed, Wye quit with commands left, or the editor never became idle. The message names the file and line, the expected and the actual value, and the state |
| 2 | The test is malformed: an unknown command, query or key, a block with no `>>`, a header that does not end with `---`, `wait` in a test, no `quit`, or no `WYE_CONFIG_DIR` |

A sanitizer report keeps its own status.

## Limits

- A test's windows are hidden, and the system does not place hidden windows: what
  `window.frame` answers there is what was asked for, and a drag "out of the window" is a
  drag past the size the test gave it. Which window the system has in front is not checked;
  `windows` says which one Wye gives the keys to.
- The window's scale cannot be chosen: it is the display's, so a test on a Retina display runs
  at 2 and elsewhere at 1. Targets and positions follow it, so tests do not depend on it.
- Fonts are the machine's. The suite does not ship a font of its own yet.
- Targets are read from the geometry the panels keep for their own hit testing; there is no
  target for the find bar's fields yet.
- Images are not compared, events do not go through SDL, CI runs the suite on macOS only and
  does not stop on its failures yet. There is no `--record`.
- Background work that runs on the system clock (language servers, terminals, the agent) does
  not follow the test's clock.
- The two limits of real time, 20 seconds to settle and the runner's `--timeout` of 60 for a
  whole test, are the same however busy the machine is. A machine loaded enough to make one
  command of git or one scan take that long fails tests that pass alone: run fewer at once
  (`JOBS=n`), and run a test that failed that way again by itself before reading it as a fault.
