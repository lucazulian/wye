## Purpose

This is the plan for testing Wye through the application itself: a suite that drives the real editor with clicks, keys, scrolling and typing, checks what happened, and fails when it is wrong. It has ten phases in three stages, named T1 to T10. The first four are the core; the rest is what else testing needs.

It complements [PROMPT.md](PROMPT.md). Every phase of that plan from now on adds its tests to this suite before it is called done.

## Where testing stands

| Layer | What exists | What it proves |
| --- | --- | --- |
| Unit tests | 133 tests in `tests/`, one runner, ASan + UBSan and TSan | Headless modules behave: base, text, display, editor, workspace |
| Fuzzing | 9 targets in `fuzz/`, libFuzzer in CI, a bundled driver elsewhere | No crash, no broken invariant, CRDT convergence |
| Application | `--script` with `key`, `text`, `click`, `drag`, `scroll`, `action`, `wait`, `shot`, `quit`; `--hidden`; one script, `make smoke` | The application survives a tour of its features and writes the right files |

The gap is the third row. The smoke script drives the application but checks almost nothing: a command that silently does the wrong thing passes. It is one long script, so one failure hides the rest. It clicks at coordinates, so a font or layout change breaks it. It waits in milliseconds, so it is slow and can be flaky. Nothing checks what is drawn.

## Ground rules

- **Tests drive the real application.** Synthetic input enters where real input enters, as `Event` values in `handle_event`. No test calls an action's function directly, except through the `action` command, which is itself a feature.
- **Assert on state, not on pixels.** What the editor holds (text, cursors, tabs, focus) is exact and stable. Pixels are compared only for what can only be seen.
- **Every test is hermetic.** Its own project folder, its own configuration folder, no session from a previous run, no network, no dependence on the machine's fonts beyond the ones the suite names.
- **Never a visible window.** Application tests run with `--hidden`. A visible test window receives the user's real keystrokes; this happened once.
- **No sleeping.** A test waits for a condition or advances a clock it controls. A `wait` in milliseconds of real time is a bug in the test.
- **A failure says what was expected, what was found, and how to rerun it.**
- **Sanitizers are on.** The application suite runs the ASan + UBSan build, like everything else.
- **A bug fixed is a test added.** The test is written first and must fail before the fix.

## Stage 1: the suite (phases T1-T4)

The stage ends when every user-visible behaviour of phases 3 and 4 has a test that fails if it breaks.

### Phase T1: assertions

Give scripts a way to check, and the application a way to say what it holds.

- **State queries.** One function in the application, `app_query(app, name, out)`, answers named questions about the current state as text. It is the only place tests read state from, so the vocabulary below is also its list of cases.
- **`expect NAME VALUE`.** Compares a query with a value. On mismatch the application prints the script file and line, the query, the expected and the actual value, then exits with status 1. The first failure ends the test: later steps would only add noise.
- **`expect-not NAME VALUE`** and **`expect-match NAME REGEX`** (the regular expression engine is already in `base/regex.c`).
- **Quoting.** Values are the rest of the line, with `\n`, `\t` and `\\` understood. Multi-line text can also be given as a block, so documents are readable in a script:

```
expect text <<
line one
line TWO
>>
```

- **Vocabulary**, at least:

| Query | Value |
| --- | --- |
| `text` | Text of the active tab's buffer |
| `line N` | Text of line N |
| `cursor` | `row:col` of the primary cursor, 1-based |
| `cursors` | Number of selections |
| `selection` | Selected text of the primary selection |
| `selections` | Every selection as `row:col-row:col`, comma separated |
| `focus` | `editor`, `find`, `replace`, `picker`, `tree` |
| `tabs` | Names of the active pane's tabs, comma separated, the active one marked with `*` |
| `tab` | Name of the active tab |
| `panes` | Number of leaf panes |
| `layout` | The pane tree, for example `row(tabs:2, column(tabs:1, tabs:1))` |
| `dirty` | `true` or `false` for the active document |
| `status` | Text of the status bar message |
| `picker` | `closed`, or the picker's title |
| `picker.items` | Number of items; `picker.item N` is the label of item N; `picker.selected` its index |
| `find.count`, `find.current` | Matches and the selected one |
| `tree.rows` | Visible rows of the file tree; `tree.row N` its path; `tree.selected` |
| `scroll` | First visible display row of the active view |
| `rows` | Display rows of the active view (wrap and folds included) |
| `folded N` | Whether buffer line N starts a fold |
| `file PATH` | Contents of a file on disk, relative to the test's project |
| `exists PATH` | `true` or `false` |
| `setting NAME` | Current value of a setting |
| `theme` | Name of the active theme |
| `binding ACTION` | Keys bound to an action |
| `clipboard` | Clipboard text |
| `remote.cursors` | Number of carets of other replicas in the active buffer |

- **`dump`** prints every query and its value. It is what a person runs to write a new test, and what the failure report attaches.
- **Exit status.** 0 when the script ended and every expectation held; 1 for a failed expectation; 2 for a malformed script (unknown command, unknown query, unterminated block). A script that ends without `quit` is an error, so a truncated script cannot pass. A sanitizer report keeps its own status.
- **The clipboard in tests** is a variable inside the application, never the system clipboard: a test must not read or overwrite what the user copied.

**Done when** every step of the current smoke script that changes something is followed by an expectation, and breaking any one feature it covers (for example making `cmd-z` a no-op) makes it fail with a message naming the line.

### Phase T2: named targets

Stop pointing at pixels. The application already computes the rectangle of everything it draws; tests ask for those.

- **A target registry.** While drawing a frame, panels record what they drew: kind, name, rectangle. It is rebuilt every frame, like the layout. Kinds, at least: `tab`, `tab-close`, `tree` row, `picker` item, `pane`, `divider`, `sidebar-edge`, `field` (find, replace, picker query), `status`, `gutter` line, and positions in the text.
- **Mouse commands take a target instead of coordinates.** The click lands at the centre of the target's rectangle, through the same `EV_MOUSE_DOWN` and `EV_MOUSE_UP` events.

```
click tab "buffer.c"
click tab-close "buffer.c"
middle-click tab "notes.md"
click tree "src/text"
double-click text 12:4
click text 3:1 shift
click text 5:9 alt
click gutter 20
drag text 2:1 to text 4:8
drag divider 1 by 120 0
drag sidebar-edge by -60 0
scroll pane 2 by 0 400
scroll tree by 0 200
click picker 3
```

- **Text positions.** `text ROW:COL` is a buffer position in the active view, converted through the display map and the view's geometry, so it stays right with wrap, folds, wide characters and any font size. `text ROW:COL in pane N` addresses another pane.
- **A target that is not on screen is an error**, with a message that says so: `click tab "x.c"` fails if there is no such tab; `click text 900:1` fails if line 900 is not visible. Tests scroll first, as a user would. This is itself a check that the thing is visible.
- **Ambiguity is an error.** Two tabs with the same name must be addressed as `tab "a.c" in pane 2`.
- **`expect-visible TARGET`** and **`expect-hidden TARGET`**.
- **`hover TARGET`** sends a move event, for behaviour that depends on the pointer.
- **Raw coordinates remain** for the few tests that are about geometry itself (a click just past the end of a line, on the right half of a wide character, between two panes).
- **Modifiers** are written after the target: `shift`, `alt`, `cmd`, `ctrl`. **Click counts** have their own commands: `click`, `double-click`, `triple-click`.

**Done when** the whole suite passes unchanged at font size 9 and at font size 20, with the sidebar hidden and with it 400 points wide.

### Phase T3: one test per behaviour

Turn one script into a suite, and make it deterministic.

- **Layout.** `tests/app/<area>/<name>.wye`, one behaviour per file, named for the behaviour: `editing/undo-groups-typing.wye`, `panes/split-shares-buffer.wye`, `saving/conflict-asks-before-overwrite.wye`.
- **A header declares the fixture**, so a test is readable alone:

```
# Saving a file that changed on disk asks before overwriting.
project basic
open a.txt
settings { "soft_wrap": false }
window 1200 800 scale 2
---
double-click text 2:6
text TWO
disk-write a.txt "changed outside\n"
key cmd-s
expect picker The file changed on disk since it was opened
key enter
expect file a.txt <<
line one
line TWO
line three
>>
quit
```

- **Fixtures.** `tests/app/fixtures/<name>/` are small projects copied into a fresh temporary folder for each test: `basic` (a few text files and a `.gitignore`), `unicode` (CJK, emoji, combining marks, tabs), `code` (C sources with nesting, for folds and brackets), `large` (generated, 200,000 lines), `tree` (deep folders, many files, ignored folders, symbolic links). Fixtures are data, never edited by a test in place.
- **The runner** (`tests/app/run`, a small C program or script, invoked by `make app-test` and by ctest): finds the tests, gives each a temporary project and `WYE_CONFIG_DIR`, runs `wye --hidden --test FILE`, enforces a timeout, collects status and output, prints one line per test and a summary. It runs tests in parallel, since each is its own process and folder. A name filter runs a subset. A failed test leaves its folder in place and prints the command that reruns it.
- **A controlled clock.** In test mode the application's time comes from the script, not from the system. `advance MS` moves it. Cursor blinking, undo grouping, smooth scrolling, the status message timeout, the session timer and double-click timing all read that clock, so they are testable and instant. Nothing in a test waits for real time.
- **Waiting for work, not for time.** `settle` runs frames until nothing is pending: no scan on the thread pool, no completion queued, no animation, no dirty flag. It has a frame limit and fails if the application never becomes idle, which is a bug of its own. The harness settles after every command by default; `nosettle` before a command opts out, for tests of the intermediate state.
- **The outside world as commands**, so tests of watching and conflicts do not need a second process: `disk-write PATH TEXT`, `disk-append`, `disk-delete`, `disk-mkdir`, `disk-rename`, `disk-touch`. They act on the test's project, then deliver the change as the watcher would. One separate test uses the real watcher.
- **Restart inside a test.** `restart` shuts the workspace down and starts it again with the same project and configuration, for session restore, settings persistence and crash-free shutdown.
- **A fixed window.** Size and scale come from the header, not from the display, so layout is the same everywhere.
- **Fixed fonts.** Tests name a font shipped with the suite (a small open-licence monospace font and an emoji-free fallback) through `settings`. Tests that need the system's emoji or CJK fonts are tagged and skipped where those are missing.
- **Tags** in the header: `slow`, `visual`, `macos`, `needs-emoji-font`. The runner selects by tag.

**The inventory.** Each line is at least one test. Phase 3:

- Typing, newline with indentation, tab and outdent, backspace by grapheme and by indent stop, delete word and to line ends.
- Auto-close, step over a closer, wrap a selection, delete an empty pair, quotes after a word.
- Movement by grapheme over combining marks and ZWJ emoji, by word, line, page, document; goal column across short lines.
- Selection by shift and motion, by click and shift-click, by drag, by double and triple click, by dragging words and lines, from the gutter.
- Multiple cursors: add above and below, alt-click, select next occurrence, merge when they meet, escape.
- Clipboard: copy and cut a selection, a whole line, several selections, paste one line per cursor.
- Undo and redo: grouping by time and by cursor movement, restored selections, redo cleared by a new edit.
- Find: literal, case, whole word, regular expression, invalid expression, next and previous with wrap-around, results following edits, replace one, replace all as one undo step.
- Soft wrap on and off, wrap at a space, a line with no spaces, the cursor at a wrap point.
- Folds: fold and unfold by indentation, the cursor entering a fold, editing above and inside a fold.
- Bracket matching and jump, across lines, with no match.
- Autoscroll on typing at the bottom, on find, on go to line; wheel scrolling; scrolling a pane that is not focused.
- Remote edits and carets from the simulated peer: my cursor holds its place, their caret is counted.
- Wide characters: clicks on both halves, cursor columns, selection rectangles.

Phase 4:

- File finder: fuzzy order, opening the result, no match, files appearing after a scan.
- Command palette: every action is listed, shows its binding, runs when chosen.
- Tabs: open, switch by click and by key, close by button, by middle click and by key, reuse of an untouched untitled tab.
- Panes: split right and down, focus next, drag a divider, closing the last tab removes the pane, the same file in two panes shares text and undo and keeps separate cursors.
- File tree: expand and collapse by mouse and keys, open a file, the open file is marked, scrolling, ignored files absent, a new file on disk appears, a deleted one goes.
- Saving: save, save as, save all, a new file created on first save, the dirty mark, atomic write keeps permissions.
- Conflicts: reload when clean, the question when dirty with each of its three answers, a deleted file.
- Closing with unsaved changes: each answer, with one view and with two views of the file. Quitting with unsaved files: each answer.
- Settings: each key applies on save, a broken file changes nothing and reports the position, a change from outside is picked up.
- Keymap: a user binding wins, `null` unbinds, a context limits a binding, a bad key name is reported.
- Themes: built-in ones, a user theme, a broken theme.
- Session: panes, tabs, cursors, scroll, sidebar and expanded folders survive `restart`; missing files are skipped; `--no-session` neither reads nor writes.
- Go to line: valid, out of range, not a number.
- Command-line options: a file, a folder, a missing file, `--line`.

**Done when** the inventory is covered by about 150 tests, `make app-test` runs them all in under a minute, and twenty consecutive runs produce no failure.

### Phase T4: comparing images

For what can only be seen.

- **`expect-image NAME`** captures the frame and compares it with `tests/app/golden/<platform>/<test>/<NAME>.png`. **`expect-image NAME of TARGET`** compares only a target's rectangle, which is how most visual tests should be written: a tab bar, a gutter, five lines of text, not the whole window.
- **Comparison.** Exact first. If not equal, a tolerant comparison: a pixel differs when any channel differs by more than a threshold, and the test fails when more than a small fraction of pixels differ or any 8x8 block differs entirely. Thresholds are per test, default strict.
- **On failure** the runner writes three files next to the test's output: actual, expected, and a difference image with changed pixels highlighted, and prints their paths.
- **Updating goldens** is explicit: `make app-test UPDATE_GOLDEN=1` rewrites them, and the changed images are reviewed in the commit like code. A golden is never updated to make a failing test pass without looking at the difference image.
- **PNG, not BMP.** A small PNG writer and reader (stored or deflate-compressed, no dependency) so goldens are compact in the repository.
- **Determinism.** Visual tests use the suite's own fonts, the fixed window size and scale, the controlled clock (the caret is on at time zero), and no animation in flight. Goldens are kept per platform, because rasterisation differs between FreeType builds and GPUs. A platform with no golden for a test reports it as skipped, not passed.
- **What gets a visual test**, and nothing more: selection and current-line rectangles, find-match and bracket highlights, the caret at a wrap point, wide and combining characters on the grid, tab expansion, the fold marker, the gutter, the scrollbar thumb, tab bar states (active, dirty, conflict), the picker, the find bar, the status bar, both built-in themes, HiDPI at scale 1 and 2, remote carets and selections in each replica color, the frame-time meter.
- **Checks without goldens**, cheaper and portable: the frame is not blank; text pixels exist inside the text area and none outside the window's panes; two frames of an idle window are identical; the caret rectangle is at the cell the display map says.
- **Renderer-level tests.** A separate small program draws known primitives (a filled rectangle, a rounded one, a bordered one, a glyph at each subpixel offset) into a framebuffer and checks coverage numerically: corner pixels, edge antialiasing sums, glyph bounding boxes.

**Done when** deliberately breaking each of these is caught by a failing image test with a readable difference image: selection color, caret position by one cell, tab width, a missing line number, the fold marker.

## Stage 2: closer to reality (phases T5-T7)

The stage ends when the suite also covers what synthetic `Event` values skip, and runs on every push.

### Phase T5: the real event layer

Scripts inject `Event` values, so `window_sdl.c` is never exercised: key translation, modifiers, wheel units, scale conversion, text input.

- **Inject at the SDL level.** A second injection mode pushes `SDL_Event` values into SDL's queue (`SDL_PushEvent`), so they pass through `translate` like real ones. A handful of tests run in this mode: every named key and modifier combination, mouse coordinates at scale 1 and 2, wheel notches against trackpad deltas, a resize, a display change, a file drop, a quit request.
- **A unit test of translation**, without a window: `translate` is given constructed SDL events and its output compared.
- **Text input and composition.** Synthetic `SDL_EVENT_TEXT_EDITING` followed by `SDL_EVENT_TEXT_INPUT` sequences for a dead key, a Japanese composition and a cancelled one; the test expects the composing text shown, then committed or discarded, and the input rectangle reported at the caret.
- **A manual checklist**, because no injection replaces a real input method, a real trackpad or a second monitor: `docs/manual-test-checklist.md`, a page to go through before a phase is closed, with the date and the machine recorded. It covers a real IME (Japanese, a dead-key layout), trackpad momentum, a mouse wheel, drag to another display with a different density, system clipboard to and from another application, dropping a file from the file manager, sleep and wake, full screen.

**Done when** remapping one key in `translate_key` or inverting the wheel direction fails a test.

### Phase T6: continuous integration with a display

- **macOS**: the runner has a window server. `make app-test` becomes a required step, replacing the optional smoke step.
- **Linux**: build SDL3 from source in CI (it is not packaged on the runner image) and cache it; run under a virtual display (Xvfb) with Mesa's software renderer. This is also the first time the Linux application runs at all: expect to fix real bugs, starting with the OpenGL headers and the polling watcher.
- **Goldens for the CI platforms** are generated on CI, downloaded as an artifact and committed after review, since they cannot be produced on a developer machine.
- **Artifacts on failure**: each failed test's output, state dump, and difference images.
- **Flake policy.** A test that fails once without a code change is a bug to fix that week. It may be tagged `quarantine` with an issue number, which keeps it running and reported but not blocking; there is no automatic retry.
- **Time budget**: the application suite stays under two minutes per platform in CI. `slow` tests run nightly.

**Done when** a pull request that breaks a behaviour on Linux only is stopped by CI.

### Phase T7: record and replay

- **`--record FILE`** writes every event the application receives as a script, with the controlled clock's timestamps, plus the settings and the window size in a header.
- A recording replays under `--test` and reproduces the session. A crash or a wrong behaviour found by hand becomes a test by trimming a recording and adding expectations.
- Recordings never contain file contents or paths outside the project, and are written only when asked.
- **Minimising**: a helper that removes commands from a failing script while it still fails, to shrink a long recording to the few steps that matter.

**Done when** a bug found during a day of use is turned into a failing test in under ten minutes.

## Stage 3: beyond the application (phases T8-T10)

### Phase T8: fuzzing and properties

- **Fuzz the application's command stream.** A target that feeds random valid script commands to the workspace (headless: the workspace and panels logic without a window, with a null renderer) and checks invariants after each: the pane tree is well formed, every tab's document is in the document list with the right view count, focus points at something that exists, no selection is out of range. This needs the application split so that `workspace.c` builds without SDL and OpenGL.
- **Extend `fuzz_editor`** with remote operations from a second replica and with two editors on the same buffer.
- **New targets**: the display map alone (random edits, wrap widths, folds, inlays, against a naive layout of the whole text); settings, keymap and theme files; session files; `.gitignore` matching against `git check-ignore` on generated cases; fuzzy matching (never crashes, a match's positions are in order and spell the pattern).
- **A corpus** per target, kept in the repository and grown by CI; crashes are added as regression inputs.
- **Convergence**: the nightly run goes from 45 minutes to several hours on a self-hosted or scheduled machine, and its seed and duration are recorded in `docs/phase-1-crdt-buffer.md` when it passes.
- **Property tests in the unit suite**: a session written and read back gives the same workspace; any sequence of splits and closes leaves a valid pane tree; a layout's children never overlap or leave their parent.
- **Failure injection**: file operations behind a seam that tests can make fail (disk full, permission denied, a file vanishing between stat and open), to check that saving never loses the buffer and reports the error.

**Done when** each new target has run for an hour without a finding, and the application command fuzzer has found and had fixed at least the bugs it finds in its first day.

### Phase T9: performance as a test

Frame time is a requirement of the plan, so it is tested, not only measured by hand.

- **Deterministic work counters** rather than milliseconds, for CI: draw calls, glyphs and rectangles per frame, lines shaped per frame, lines laid out per edit, tree nodes allocated per keystroke. A test fails when a counter exceeds its budget, for example more than 12 draw calls for a full editor frame, or more than a handful of lines laid out after typing one character in a 200,000-line file.
- **Timed benchmarks** on a quiet machine, nightly, with results appended to a history file: scroll frame time (mean, p99, max), keystroke-to-frame time, time to open a 20 MB file, project scan of 100,000 files, find across a large file, startup to first frame. A regression of more than 20% against the trailing median fails the nightly job.
- **Scripted benchmarks**: `--bench-script FILE` measures frame time while a script types, scrolls and switches tabs, which is closer to use than a scroll sweep.
- **Memory**: peak memory after opening and editing the large fixture, and after a long scripted session, to catch unbounded growth beyond the history the CRDT keeps by design.
- **The frames-presented question** left open in phase 2 is settled here: one run on an idle machine, recorded with its date.

**Done when** adding an accidental per-frame layout of the whole file fails a counter test in CI.

### Phase T10: coverage and upkeep

- **Coverage reports** for the unit and application suites together (`-fprofile-instr-generate`, `llvm-cov`), as `make coverage`. The report is read for untested behaviour, not chased as a number; a file with low coverage is a list of tests to write.
- **Mutation spot checks**: before closing a phase, break a few behaviours on purpose and confirm a test fails. A behaviour that can be broken silently gets a test.
- **Leak checks**: LeakSanitizer on Linux for the unit and application suites, with a clean shutdown path that frees everything.
- **TSan for the application**: a run of the application suite under ThreadSanitizer, to cover the thread pool, the watcher and the completion queue in real use.
- **Test hygiene**: tests are formatted and reviewed like code; a test's first comment line says what behaviour it protects; fixtures are small and shared; the suite's own harness has tests (a script with a failing expectation must exit 1, a truncated script must exit 2).
- **The rule for new phases**: each phase of PROMPT.md and AGENTIC_PROMPT.md lists its tests in its own document, adds the queries and targets it needs to T1 and T2's vocabularies, and is not done until `make test`, `make app-test` and the fuzzers pass. Phase 5 needs a `highlight ROW:COL` query; phase 6 a fake language server speaking JSON-RPC from a script; phase 8 a fake pty fed from a file; phase 9 a throwaway Git repository as a fixture; phase 11 two application processes in one test.

**Done when** the coverage report shows no action and no panel without a test, and the mutation spot check of every closed phase is recorded.

## Order of work

1. T1 and T3 together: assertions, the runner, the controlled clock, `settle`, the first fifty tests converted from the smoke script and the phase 3 list. This gives most of the value.
2. T2, then the rest of the inventory.
3. T6 for macOS as soon as the suite is stable, so it stops regressing.
4. T4, T5.
5. T6 for Linux, T7, T8, T9, T10 as later phases need them.

## Risks

- **Flaky tests destroy trust faster than missing tests.** Mitigation: the controlled clock and `settle` before the suite grows; no real-time waits; no retries.
- **Golden images become noise.** Mitigation: few of them, cropped to a target, per platform, updated only by an explicit command and reviewed.
- **The harness grows into a second application.** Mitigation: queries and targets read state the application already has; the script language stays line-based, with no variables, loops or conditions. A test that needs logic is a unit test.
- **Tests that mirror the implementation.** Mitigation: tests are written from the behaviour list in each phase document, in the user's terms, never from the code.
- **The suite slows development.** Mitigation: parallel processes, hidden windows, no sleeping, a time budget enforced in CI.
