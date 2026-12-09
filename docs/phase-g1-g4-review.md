# Phases G1-G4: Review

Stage 1 of [DIFF_GIT_PROMPT.md](DIFF_GIT_PROMPT.md). A change is reviewed against any base, file
by file or in steps, with words changed inside a line marked, files marked reviewed, and
comments under the lines they are about. All of this is kept across restarts. The project diff
of phase 9 is now this view, with the base "head".

Exit criterion of the stage: the 32-file change of a real branch is reviewed against `main`:
every file read and marked, five comments left, the remaining files found from the file list,
and the same state found again after restarting.

State: what a machine checks is met (`make smoke-review`, below). The view shows a branch with
uncommitted edits against `main`. An edit typed in the review is saved to the file. Marks and
comments are written to the store and read back. The full exit criterion, a person reviewing a
real 32-file branch, has not been done yet.

## Using it

| Key, menu or action | What it does |
| --- | --- |
| Git > Review Changes, Ctrl+Shift+D (Ctrl+Alt+D on Linux) | The working tree against the last commit |
| Git > Review Against Default Branch (`review-open:merge-base`) | Against the merge base with `review.base_branch`, else the remote's HEAD, `main` or `master` |
| Git > Review Against… (`review-open`) | Asks: the base of the settings, head, index, recent branches, recent commits, or a typed ref or range |
| Git > Compare Branches… (`review-compare`) | Asks for the branch to review, then the branch to compare it with, and opens `BASE...BRANCH`: what the branch changed since it parted, as a pull request shows it; neither needs to be checked out |
| `review-open:REF` | Directly: `head`, `index`, a branch (from its merge base), `A..B`, `A...B`, `REV^!` |
| Alt+Down, Alt+Up | Next file, previous file |
| F7, Shift+F7 | Next change, previous change |
| `review-toggle-reviewed`; `r` on a header or blank row | Marks the file reviewed (it folds, and the next unreviewed one comes) |
| `n`, `p` on a header or blank row | Next file, previous file |
| Click on a header | Folds or unfolds the file; on the checkbox, marks it; on `⋯`, its menu |
| Click on "N unchanged lines" | Shows them; in the arrows' column, 20 at a time up or down |
| The `+` in the gutter of a line, Alt+Cmd+M, `c` on a blank row | A comment on the line, or on the lines of the selection |
| Cmd+Enter, Escape in a comment | Saves it, drops it |
| Resolve, Reply, Delete on a comment | As they say; resolved comments fold to one row "N resolved comments from A and B" |
| Guide, Diff (the bar) | The change in steps, or file by file |
| Files N (the bar), `review-focus-files` | The column of files with a filter; Up, Down, `j`, `k`, Enter, Space marks, Escape |
| Comments N (the bar), `review-next-comment` | Goes to the next comment |
| Git > Export Review Comments | The comments as a Markdown checklist, in a tab and on the clipboard |
| Git > Send Review Comments to Agent | The unresolved comments, with file and lines, attached to the agent's next message |
| Context menu of a card | Comment, mark, fold, open the file, copy its path, its history, stage it, revert it (asks first), collapse or expand all, refresh |

The other actions: `review-refresh`, `review-next-unreviewed`, `review-collapse-all`,
`review-expand-all`, `review-toggle-file`, `review-guide`, `review-diff`,
`review-regenerate-guide`, `review-next-step`, `review-previous-step`, `review-toggle-files`,
`review-open-file`, `review-copy-path`, `review-stage-file`, `review-revert-file`,
`review-file-history`. Their contexts in `keymap.json` are `review`, `review-comment`,
`review-list` and `review-filter`.

Settings: the `"review"` object in [settings.example.jsonc](settings.example.jsonc).

## Design

**Headless part, `src/workspace/review.c`.**

- **Bases.** `review_base_parse` takes a spec and refuses what could be an option or a
  pathspec: a leading `-`, control characters, `:`, `\`, or `..` inside a ref.
  `review_resolve` turns the spec into two sides with `rev-parse --verify` and `merge-base`.
  An empty repository is compared with the empty tree of its object format (SHA-1 or SHA-256).
- **Files.** `review_list` lists them with `diff --name-status -z -M` and `--numstat -z`. When
  the newer side is the working tree, untracked files are added from `ls-files --others`. The
  list is sorted and capped at 300 files; the status line says what was left out.
  `review_read_side` reads a revision with `cat-file`, after checking its size against 4 MB.
- **The store.** One JSON file per repository and base, at
  `<data folder>/review/<hash>.json`. It holds the reviewed changes, the paths once marked,
  the comments with their replies, and the last guide with the key of the diff it was made for.
  Loading is strict and all-or-nothing: a file that does not parse is ignored, and the review
  starts anew.
- **Keys.** A change (hunk) is keyed by the SHA-256 of its path, its old lines and its new
  lines. A file is reviewed when all its changes are, and a step of the guide when all of its
  changes are. So the Diff and the Guide share one state. Editing a line of a reviewed change
  makes a new key, and that file is unreviewed again. Its header then says "changed since
  reviewed", because its path is still among those once marked.
- **Comments.** A comment is stored as lines plus the text of those lines (the quote). When the
  review opens, it is placed with anchors: where it was if the quote is still there, else where
  the quote now is. While the review is open, its lines move with edits. They go back into the
  store as lines and quote.
- **The guide.** `review_guide_prompt` names the changes H1, H2… inside a budget of 60 KB.
  `review_parse_guide` accepts `{"steps":[{"title","body","hunks":["H1",...]}]}`. It drops
  unknown names and second claims on a change, and puts unclaimed changes in a last step
  "Other changes". Without a model, `review_guide_by_folder` makes one step per folder.

**Text part, `src/text`.**

- `diff_words` tokenizes two lines into words, blank runs and single symbols, and runs an LCS
  over the tokens. It returns the changed byte ranges of each side. It gives up, and nothing is
  marked inside the line, when the lines are longer than 2000 bytes or 256 tokens, or when
  fewer than a third of the words are kept.
- `diff_lines_ignoring_space` compares with blanks removed.
- `MultiBuffer` gained three things:
  - `EXCERPT_SPACE` parts: blank rows that belong to no file.
  - Ranged `EXCERPT_DELETED` parts: lines of a document of the old side, drawn with its syntax
    and its line numbers.
  - `multi_protect`, which refuses edits through a source.

**Application part, `src/app/review.c`.**

- **The tab.** The review is a tab of excerpts, all joined with no gap. Everything that is not
  text of a file is drawn on `EXCERPT_SPACE` rows through two hooks of `EditorView`:
  - `gap_row` draws the space between cards, a file's header, the rows that unfold
    "N unchanged lines" (with the last hidden line at the left), comment threads, the composer
    and the room of a step.
  - `words` returns the changed spans of an added or removed row.
- **Old side.** Removed lines come from a read-only document of the old revision. Such
  documents are made once per path and content, and held by the tab.
- **New side.** Added lines are the live document when the newer side is the working tree, so
  they can be edited. Otherwise they come from a read-only revision.
- **Refreshing.** Listing runs on the thread pool. It runs again when git's generation changes
  (a save, a commit, a file changed on disk). When a file shown is edited, its changes are
  computed again after 250 ms, and the cards are rebuilt only if the lines moved.
- **The two columns.** In Diff, the left column is the list of files with progress and a
  filter. In Guide, it holds the text of each step, beside its cards: "01 / 07", a Reviewed
  checkbox, and the step's files. Each step's text stays at the top while its cards scroll.
- **A step's cards.** Each step shows only its own changes. Lines that hold changes of another
  step do not unfold, and their row says so.

## Verification

- Unit tests:
  - `review_base_specs`, `review_name_status_and_numstat` (odd names, renames, binary);
  - `review_store_round_trip`, `review_store_refuses_bad_files`;
  - `review_guide_from_a_model` (unknown and repeated hunks, not JSON);
  - `review_against_a_branch` (a temporary repository with two branches, detached HEAD,
    uncommitted edits);
  - `diff_words_*`, `diff_ignoring_space`, `multibuffer_space_rows_hold_no_text`,
    `multibuffer_old_side_and_protected_sources`, `config_settings_review`.
- Fuzz targets: `fuzz_git`, which is new, covers status, blame, name-status with numstat, the
  store, the guide and base specs. `fuzz_diff` now also covers `diff_words`; `fuzz_multi`
  covers space rows.
- `make smoke-review` uses a temporary repository with a branch `topic` (a changed file, a new
  one, a deleted one) and an uncommitted edit. In the running editor it:
  - opens `review-open:main` and marks `a.c`;
  - comments on a removed line;
  - types in `src/util.c` through the review and saves;
  - marks it, opens the Guide and exports the comments;
  - compares `topic` with `main` through Compare Branches and marks a file there, which is kept
    in a second store of its own.

  The Makefile then checks the file on disk, the stored marks, paths, comment and guide, and
  that stderr is empty.
- `make smoke-git` opens the review in place of the old project diff.

## Limits

- **Not built yet:**
  - The split layout (`"layout": "split"`).
  - Source or Preview for Markdown and images.
  - Image diffs.
  - The enclosing function on the "unchanged lines" row: the row shows the last hidden line.
  - A list of comments in the Files column.
  - Word marks in the gutter peek of phase 9.
- **One review tab** at a time; opening another base replaces it, after saving its state.
- **Files over 4 MB, binary files, and more than 300 files** are listed but not shown.
- **Comments on deleted files** sit on the old side. Comments whose lines are no longer shown
  are gathered at the end of their file's card.
- **The model's guide** is checked only by unit tests of its parser. No smoke target drives a
  model through the Guide; `make smoke-review` uses the guide by folder.
- **The exit criterion** of the stage (a real 32-file branch reviewed by a person) needs a
  person.
