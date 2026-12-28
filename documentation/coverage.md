# Code coverage

Wye shows which lines the tests ran. It measures nothing itself: the language's own tool writes
a report (`pytest --cov`, `cargo llvm-cov`, `go test -coverprofile`, `llvm-cov export`...), and
Wye reads it and draws it beside the code.

![A file with its coverage marks, the percentages in the tree and the Coverage tab](screenshots/coverage.png)

## What is shown

| Where | What |
| --- | --- |
| Gutter | A mark beside every line the report speaks of: a thin bar for a line that ran, a wide bar for one that did not, a wide dashed bar for one that ran with branches not taken. The three have their own colors (`coverage_covered`, `coverage_uncovered`, `coverage_partial` in [Themes](themes.md)) and their own shapes, so they can be told apart without the colors |
| Status bar, on hover | The pointer over a mark says the line's counts: `line 7 ran 3 times, 1 of 2 branches taken; not taken: 0`. Run > Coverage > Show Line's Counts says the same for the cursor's line |
| Scroll bar | The lines that did not run, in the middle of the track |
| Lines | With `coverage.highlight_lines`, the background of the lines that did not run or ran in part is tinted |
| Status bar | The percentage of the file in front, colored by the thresholds. A click opens the Coverage tab. `coverage: stale` when the file is newer than its report |
| File tree | With `coverage.show_in_tree`, the percentage of each file and folder. A folder's figure is counted over the lines of its files, not as the mean of their percentages |
| Coverage tab | Run > Coverage > Summary: the total first, then a row per file with its lines, percentage, branches and a bar; then the reports that are loaded, and the paths that were not found |
| Review | The header of a file says `changed lines: 18 of 25 covered`: of the lines the change added or modified that the report speaks of, how many ran. Those that did not run are marked in the review's gutter |

The marks are on lines, not on line numbers: lines typed above move them, and a marked line
that is edited loses its mark, since the report says nothing of the new text.

In the Coverage tab a click on a column's name sorts by it, and a second click the other way;
the total stays first. Filter Summary… keeps the files whose path contains what is typed, and
the total is then theirs. Enter, or a double click, on a file's row opens it at its first line
that did not run in full. Export… writes everything loaded as one LCOV file.

Next Uncovered Line and Previous Uncovered Line move the cursor through the lines that did not
run and, with `coverage.branches`, those with branches not taken. They go round at the ends of
the file. In a review they go through the changed lines only, from one file to the next.

## Where reports come from

| How | What happens |
| --- | --- |
| `coverage.files` | Paths or patterns (`*`, `**`, `?`), relative to the project. The reports they name are read when the project opens, and again when they are written again; one that is deleted is forgotten |
| Run with Coverage | On a test's ▶: its context menu, Alt+click, the editor's context menu, or Run > Run with Coverage at Cursor. The test runs with its coverage tool, which writes a report to a temporary file; Wye reads it when the run ends and removes it. It takes the place of the last such run's report |
| A task | A task of `tasks.json` with `"coverage": "path"` has that report read when its command ends (see [Terminal and tasks](terminal-and-tasks.md)). A relative path starts at the project folder |
| Load Report… | Run > Coverage > Load Report… asks for a path, relative to the project or absolute. The report is read again when it is written again |

Several reports are added up: a line's count is the sum of its counts, and a line that ran in
any of them is covered. Clear forgets every report loaded by hand, by a task or by a run; those
of `coverage.files` stay as long as the setting names them.

Run with Coverage uses these commands, written in each language's `runnables.scm` as
`run.coverage` (see [Languages](languages.md)):

| Language | Command | Needs |
| --- | --- | --- |
| Python | `python -m pytest --cov --cov-branch --cov-report=lcov:FILE FILE::TEST` | `pytest-cov` in the project's environment |
| Rust | `cargo llvm-cov --lcov --output-path FILE test NAME` | `cargo-llvm-cov` |
| Go | `go test -coverprofile=FILE -covermode=count -run '^NAME$' .` | nothing more than `go` |

A ▶ whose language names no such command has no Run with Coverage.

Wye's own `make coverage` writes `build/coverage/lcov.info`; this repository's `coverage` task
runs it and shows the result.

## Formats

The format is told from the content, not from the file's name.

| Format | Written by | What is read |
| --- | --- | --- |
| LCOV (`.info`) | `lcov`, `llvm-cov export -format=lcov`, `cargo llvm-cov --lcov`, `pytest --cov-report=lcov`, Jest and Vitest (`lcov` reporter) | `SF`, `DA`, `BRDA`, `FN`, `FNDA`, `end_of_record`; the other records are skipped |
| Cobertura XML | `coverage xml`, `gcovr --xml`, JVM and .NET tools | `<source>`, `<class filename>`, `<line number hits>`, `condition-coverage` |
| Go cover profile | `go test -coverprofile` | Modes `set`, `count` and `atomic` |

A report that is none of these, or that is malformed, is refused with the reason, in the status
bar and beside its name in the Coverage tab; what was loaded stays. A report over 512 MB is not
read.

## Paths

A report names files as the tool saw them, often on another machine. Each path is looked for in
this order:

1. as it is, when it is inside the project;
2. relative to the report's folder, to the `<source>` folders of a Cobertura report, then to
   the project folder;
3. with a prefix replaced through `coverage.path_map`;
4. by its longest ending that exactly one file of the project has.

A path that is not found is listed in the Coverage tab as `Not found: PATH`, as the report
gives it, so the missing `path_map` entry can be seen.

## Stale reports

A file written after its report may have other lines at the report's numbers. Such a file is
stale: the status bar says `coverage: stale`, and `coverage.stale` says what happens to its
marks: `"dim"` draws them faded, `"hide"` removes them, `"show"` leaves them as they are. A new
report makes the file current again.

## Keys and menus

No action has a default key; give them one in the [keymap](keymap.md).

| Action | Menu | What it does |
| --- | --- | --- |
| `coverage-open-summary` | Run > Coverage > Summary; a click on the status bar's percentage | Opens the Coverage tab |
| `coverage-load` | Run > Coverage > Load Report… | Asks for a report's path and reads it. `coverage-load:PATH` reads PATH without asking |
| `coverage-clear` | Run > Coverage > Clear | Forgets the reports loaded by hand, by a task or by a run |
| `coverage-toggle` | Run > Coverage > Show in Editor | Turns the marks, tints and scroll bar marks off, or on again, until Wye is closed; the figures stay |
| `coverage-next-uncovered` | Run > Coverage > Next Uncovered Line | The next line that did not run in full |
| `coverage-previous-uncovered` | Run > Coverage > Previous Uncovered Line | The one before |
| `coverage-show-line` | Run > Coverage > Show Line's Counts | Says the counts of the cursor's line in the status bar |
| `coverage-filter` | Run > Coverage > Filter Summary… | Keeps the files of the Coverage tab whose path contains the text; empty for all |
| `coverage-export` | Run > Coverage > Export as LCOV…; Export… in the tab | Writes everything loaded as one LCOV file; a file that exists is not replaced |
| `run-at-cursor-with-coverage` | Run > Run with Coverage at Cursor; the ▶'s menu: Run with Coverage; editor menu: Run This Line's Test with Coverage; Alt+click on the ▶ | Runs the test of the cursor's line with its coverage tool |

## Settings

```jsonc
{
    "gutter": {
        "coverage": true                // the marks beside the lines; default: true
    },
    "coverage": {
        "show": true,                   // marks, tints and scroll bar marks when a report is loaded; default: true
        "files": [],                    // reports read with the project and again when they change: paths or
                                        // patterns, relative to the project, 16 at most; default: none
        "highlight_lines": false,       // also tints the lines that did not run or ran in part; default: false
        "show_in_tree": false,          // percentages beside files and folders in the tree; default: false
        "status_bar": true,             // the percentage of the file in front in the status bar; default: true
        "branches": true,               // partial marks when the report has branches; false: a line ran or
                                        // did not; default: true
        "thresholds": {
            "warn": 80,                 // 0..100: a figure under it is in the warning color; default: 80
            "bad": 50                   // 0..100: a figure under it is in the error color; default: 50
        },
        "path_map": [],                 // [["/home/ci/work/", ""], ...]: prefixes of the reports' paths
                                        // replaced before the files are looked for, 16 at most; default: none
        "stale": "dim"                  // "dim", "hide" or "show": the marks of a file written after its
                                        // report; default: "dim"
    }
}
```

## Limits

- Wye does not measure coverage: no instrumentation and no tracing. Without the language's tool
  (`pytest-cov`, `cargo-llvm-cov`) Run with Coverage fails as the tool's absence does, in the
  terminal.
- Three formats. JaCoCo XML, llvm-cov's JSON and `.profdata` are not read; convert them to LCOV.
- A path or the name of a function or branch is kept as one line of at most 512 bytes, without
  white space at its ends: a line break inside one, which Cobertura can write, is read as a
  space.
- A stale file's marks are dimmed, hidden or shown as they are: they are not moved through the
  file's changes since the report.
- A marked line that is edited loses its mark until a report is read again, also when the edit
  is undone.
- Cobertura says how many of a line's branches ran, not which: the first ones are shown as
  taken. A branch without a name is called by its number.
- A Go profile has blocks, not lines: a line's count is the largest of the blocks over it, and
  every line of a block is marked, also a blank one or a comment inside it. Go profiles have no
  branches.
- Files are found by `go`'s import path only through its ending or `coverage.path_map`: two
  packages with files of one name and the same last folders are ambiguous, and listed as not
  found.
- Run with Coverage exists for Python, Rust and Go. JavaScript tests run with Jest or Vitest
  have none; their `lcov` report can be named in `coverage.files`.
- Of the commands run at once (Run Failed Tests Again), only the last one's report is read.
- The hit counts are said in the status bar, not in a tooltip beside the mark, and Show in
  Editor has no check mark in the menu.
- No coverage over time, or compared between two runs, beyond the changed lines of a review.
  The review's figure counts the files whose newer side is the working tree's; a review of two
  commits has none.
- Reports are read from this machine's disk: a guest of a shared project and a remote project
  show no coverage.
- Checked by: unit and property tests of the readers, merging, paths, summaries and marks
  (`tests/test_coverage.c`, `coverage_prop_*`), a fuzz target (`fuzz_coverage`), application
  tests (`tests/app/coverage/`), `make smoke-tests` (a Go test run with coverage) and
  `make smoke-terminal` (a task that writes a report). Python's and Rust's commands are checked
  as text only: no test runs `pytest-cov` or `cargo-llvm-cov`. The drawing of the marks is seen
  in the picture above, not checked by a test.
