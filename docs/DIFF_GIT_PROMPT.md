# Review and git in depth

## Purpose

This is the plan for making Wye's git tools strong enough to review a change of thirty files
without leaving the editor, and to do the daily git work that today still needs a terminal. It
has thirteen phases in three stages, named G1 to G13. Stage 1 is the review view, modelled on
what Linear and GitHub show when a pull request is reviewed; stages 2 and 3 are the rest of git.

It complements [PROMPT.md](PROMPT.md) (phase 9 built the base) and lists the work of item 12 of
[MISSING_FEATURES.md](MISSING_FEATURES.md). [AGENTIC_PROMPT.md](AGENTIC_PROMPT.md) phase A6
describes a Changes view for agent threads: it should be built on the review view of stage 1,
not as a second one.

Nothing described here exists yet unless "Where git stands" says so.

## Where git stands

Stage 1 (G1-G4) is built: see [phase-g1-g4-review.md](phase-g1-g4-review.md) for what it does
and what it leaves out (the split layout, previews of Markdown and images). The table below is
the state before it.

| Area | What exists (phase 9) | What is missing |
| --- | --- | --- |
| Comparison | Last commit, index and the live buffer, per file | Any other base: a branch, the merge base, a commit, a range |
| Project diff | A multibuffer of every changed file, 3 lines of context, added lines editable | File headers with counts, folding, "reviewed", a file list, words changed inside a line |
| Staging | By file and by hunk, also on unsaved text | By line; discard from the panel |
| Commits | Commit from the panel | Amend, sign-off, message from the diff, hook output |
| History | File history from the tree's menu, inline blame of the cursor's line | A log with its graph, a commit view, blame of the whole file |
| Branches | Switch, create, fetch, fast-forward pull, push | Compare, merge, rebase, cherry-pick, stash, tags, worktrees |
| Conflicts | Marked | Solved |
| Hosting | Nothing | Pull requests: list, check out, review, comment, CI status |

`git` is run as a child process (`git_run` in `src/workspace/git.c`), off the main thread. Its
output is parsed by `git_parse_status` and `git_parse_blame`, which have unit tests but no fuzz
target.

## Ground rules

The rules of PROMPT.md and AGENTS.md hold. In addition:

- **`git` does the work.** No library, no reading of `.git` by hand beyond what phase 9 already
  watches. Hooks, signing, worktrees, filters and SHA-256 repositories then behave as they do
  in a terminal.
- **git's output is untrusted.** File names, commit messages and author names come from other
  people. Every new parser of git output is headless, returns failure on malformed input, has
  unit tests and is covered by a fuzz target (`fuzz_git`, added in G1, covering status, blame,
  name-status, numstat, log and conflict markers).
- **Review state is anchored.** Comments and marks that outlive an edit are `Anchor`s in the
  buffer they refer to. A comment on a revision that is not checked out is anchored in the
  read-only document of that revision, and stored with the revision's object name.
- **Nothing destructive without asking.** Discarding changes, dropping a stash, resetting,
  rebasing, force pushing: each asks first, and says what will be lost. Where git can undo it
  (the reflog), the confirmation says how.
- **Headless first.** Choosing what to compare, the per-file counts, the word diff, the review
  state, the log graph layout and conflict parsing live in `src/workspace` or `src/text` with
  tests. `src/app` only draws and routes input.
- **Every command is a named action** in `k_actions`, and in the Git menu or the context menu
  of what it acts on.
- **Everything new can be turned off.** The settings are the `"review"` and `"git"` objects
  below. With the defaults off, Wye behaves as it does today.
- **The network is opt-in.** Stage 3's hosting features talk to a service only when the person
  configured one. Tokens come from the environment or `gh auth token`, never from a file Wye
  writes.

## Settings

```jsonc
"review": {
    "base": "merge-base",      // "head", "merge-base" (with "base_branch"), or a ref; default: "head"
    "base_branch": "main",     // default: the remote's HEAD, else "main", else "master"
    "context": 3,              // lines around a change, 0..20; default: 3
    "word_diff": true,         // words changed inside a line; default: true
    "ignore_whitespace": false,// default: false
    "layout": "unified",       // "unified" or "split"; default: "unified"
    "collapse_reviewed": true, // a file marked reviewed folds; default: true
    "file_list": true,         // the Files list beside the diff; default: true
    "comments": true,          // default: true
    "guide": false             // steps written by the model; needs "ai"; default: false
},
"git": {
    "blame_gutter": false,     // blame of every line beside the numbers; default: false
    "commit_message_ai": false,// draft a message from the staged diff; default: false
    "sign_off": false,         // default: false
    "pull": "ff-only",         // "ff-only", "rebase" or "merge"; default: "ff-only"
    "hosting": "none"          // "none" or "github"; default: "none"
}
```

Each key needs the usual work: a field in `Settings`, a default, parsing with clamping, a test
in `tests/test_workspace.c`, and an entry in [settings.example.jsonc](settings.example.jsonc).

## Stage 1: review (phases G1-G4)

The stage ends when the 32-file change of a real branch is reviewed against `main` in Wye: every
file read and marked, five comments left, the remaining files found from the file list, and the
same state found again after restarting.

### Phase G1: any comparison

- **A new module, `src/workspace/review.c`** (headless). A `ReviewBase` is one of: the last
  commit (today's project diff), the merge base of HEAD and a branch, a commit, a range `A..B`,
  or the index. It resolves to two object names (or "the working tree") with `git rev-parse`
  and `git merge-base`.
- **The list of files** comes from `git diff --name-status -z -M` and `--numstat -z`, parsed
  into `ReviewFile { path, from, status, added, removed, binary }`. Renames are shown as such.
- **The "after" side** is the live document when the newer side is the working tree, so it
  stays editable as in phase 9. Otherwise it is a read-only document filled from
  `git cat-file blob`, shared by every view of the same revision and path.
- **The "before" side** is read the same way, in the background, like `load_base` today.
- **Choosing the base**: the action `review-open` asks with the picker (recent branches, the
  merge base with `base_branch`, a commit from the log, a typed ref or range).
  `review-open:REF` takes it directly. The project diff (Ctrl+Shift+D) becomes the review view
  with the base "head", so there is only one view.
- **Limits stay explicit**: over 300 files or 4 MB a file, the view says what it left out
  instead of dropping it silently.
- **Tests**: parsing with odd names (spaces, newlines, brackets, non-UTF-8), renames, binary
  files, an empty repository, a detached HEAD; a temporary repository with two branches.
  `fuzz_git` added.

**Done when** `review-open:main` on a branch with commits and uncommitted edits shows both,
and editing an added line in the review edits the file.

### Phase G2: the review view

What the first screenshot of Linear shows, drawn by `src/app`.

- **File header**: the file icon, the name, the folder in a fainter color, `+N -M`, a
  "Reviewed" checkbox and a `...` menu (open the file, copy the path, revert the file, stage
  it, view its history). Clicking the header folds the file.
- **Hidden lines**: between excerpts, a row "19 unchanged lines" with arrows. Clicking it calls
  `multi_expand` up, down or fully. The header row of each excerpt shows the enclosing
  function or heading, from the outline query (as `git diff` does with `-W`).
- **Words changed inside a line**: `diff_words` in `src/text/diff.c` pairs the removed and added
  lines of a hunk and returns the changed byte ranges of each side, at word boundaries, with a
  limit beyond which the whole line is marked. Drawn as a stronger background
  (`diff_word_added` and `diff_word_removed` in `THEME_COLORS`). Also used by the gutter peek of
  phase 9 and by the agent's review tab. `fuzz_diff` covers it.
- **Split layout**: with `"layout": "split"`, two columns, old on the left and new on the right,
  rows aligned by hunk. The unified view comes first; the split one can wait until G4 is done.
- **Files list**: a side panel (`SIDE_REVIEW`, or a column inside the tab) with the tree of
  changed files, their counts, their status letter and their reviewed state. A filter field,
  `j`/`k` and Enter. Progress, for example "12 / 32 reviewed", at the top.
- **Reviewed state**: stored per repository and per base, keyed by path and by the hash of both
  sides (`git hash-object` of the after side when it is the working tree). If either side
  changes, the file is unreviewed again and its header says so. Kept in the data folder
  (`WYE_DATA_DIR`), never in the repository.
- **Source and preview**: for Markdown and images, the header offers Source or Preview, reusing
  `markdown_view.c` and the image viewer. An image diff shows old and new side by side.
- **Keys and actions**: `review-next-file`, `review-previous-file`, `review-toggle-reviewed`,
  `review-collapse-all`, `review-expand-all`, `review-next-unreviewed`, plus F7 and Shift+F7 as
  today. In the review tab, without a modifier when the cursor is on a header line, `n`, `p`
  and `r`.
- **Whitespace**: `"ignore_whitespace"` passes `-w` to the diff of both the list and the hunks.
- **Tests**: `diff_words` cases, review state invalidation, a new `make smoke-review` that opens
  a branch against `main` in a temporary repository, marks two files and checks the stored
  state.

**Done when** the screenshot's flow works: headers with counts and checkboxes, unchanged lines
expanded on click, words highlighted, reviewed files folded, and the state survives a restart.

### Phase G3: comments

- **A comment** is a note on a span of one side of the diff: two anchors, the path, the side,
  the object name of that side, the text, the author (`user.name` from git), a time, and
  replies. A comment on a removed line is anchored in the read-only document of the old side.
- **Writing one**: a comment icon in the gutter of the hovered line, or the action
  `review-comment` on the selection, opens an editor in a gap below the line (the same
  mechanism as the change peek of phase 9). Cmd+Enter saves it.
- **Seeing them**: drawn below their line, folded to one line once resolved; a count in the tab
  bar ("Comments 5"); `review-next-comment`; a list in the Files panel.
- **Storage**: one JSON file per repository and base in the data folder. Optional export as a
  Markdown checklist (`review-export-comments`), which is also what can be pasted into a pull
  request or given to the agent.
- **The agent**: "Send comments to the agent" puts the unresolved comments, with their file and
  lines, in the next message of the agent panel (phase 12). This is the bridge to A6.
- **Tests**: anchors surviving edits above and inside the span; a comment on a deleted line;
  storage round trip; a malformed store file is ignored, not trusted.

**Done when** five comments made on a branch survive edits to the commented files and a
restart, and the export lists them with the right lines.

### Phase G4: the guide

What the second screenshot shows: the change explained in steps.

- **Steps**: the model of the `ai` settings receives the list of files and the hunks (trimmed to
  a budget) and answers with JSON: an array of steps, each with a title, a few sentences, and
  the hunks it covers by file and line range. The answer is untrusted: parsed by
  `review_parse_guide`, validated (every hunk exists, each hunk in at most one step, the rest
  go to a last step "Other changes") and fuzzed.
- **The view**: a tab "Guide" with the step's text on the left, its files with counts below it,
  and a multibuffer of only that step's hunks on the right. "01 / 06", previous, next, and a
  "Reviewed" checkbox per step that marks its hunks.
- **Cached** per base and diff hash, so reopening does not ask again; "Regenerate" asks again.
- **Without a model**, the guide falls back to grouping by folder.
- **Tests** with `tests/fake_model.c`: a valid answer, an answer naming hunks that do not
  exist, an answer that is not JSON, a cut stream.

**Done when** a 30-file branch opens as six or so steps, each readable on its own, and the
reviewed marks of the guide and of the diff view are the same state.

## Stage 2: git in depth (phases G5-G10)

The stage ends when a week of Wye's own development (branches, commits, a rebase, a conflict,
a stash) is done without opening a terminal for git.

### Phase G5: conflicts

- Parse conflict markers (`<<<<<<<`, `|||||||`, `=======`, `>>>>>>>`), including diff3 style, in
  `src/workspace` with a fuzz target.
- Each region drawn as blocks with Ours, Theirs, Both and Base buttons above it; each choice is
  one edit, undone like any other.
- `merge-editor` on a conflicted file: three columns (ours, result, theirs) built on the
  multibuffer, from the index stages 1, 2 and 3 (`git cat-file blob :2:path`).
- The panel lists conflicted files first; "Mark resolved" stages them; "Continue" and "Abort"
  for a merge, rebase or cherry-pick in progress (read from `.git/MERGE_HEAD`,
  `rebase-merge/`...).

### Phase G6: commits

- Amend (the panel's message is filled with the last one), sign-off, `--no-verify` only behind
  a confirmation.
- Output of hooks shown in a panel when a commit fails, instead of a one-line status.
- Message from the staged diff by the model, with `"commit_message_ai"`; it fills the field and
  is never committed without the person pressing commit.
- Discard from the panel (file or hunk), asking first.
- Line staging: stage or unstage the selected lines of a hunk, by building the index content
  from the selection (an extension of `git_stage_hunk`, with the same random tests).

### Phase G7: history

- A log view: `git log --format` with fields separated by NUL, parsed and fuzzed; the graph
  laid out by a headless function (lanes, merges, branch and tag labels); search by message,
  author, path.
- A commit view: its message, its files, and its diff in the review view of G2 (base is the
  parent). From there: check out, create a branch, cherry-pick, revert, copy the hash.
- Blame in the gutter for the whole file (`"blame_gutter"`), with the age as a color;
  clicking a line opens its commit. "Blame before this commit" to dig further back.
- History of a selection: `git log -L` on the selected lines.

### Phase G8: branches and remotes

- Compare two branches: the review view with a range base (G1), plus the commits each has.
- Merge and rebase onto a branch, with the conflicts of G5.
- Pull with `"pull": "rebase"` or `"merge"`; push of a new branch with its upstream named as
  the local branch; force push only with `--force-with-lease` and a confirmation naming the
  branch.
- Tags: list, create, push.
- Interactive rebase: the todo list as an editable list (pick, reword, squash, fixup, drop,
  reorder by dragging), given to git through `GIT_SEQUENCE_EDITOR` pointing at a file Wye
  writes. Reword and conflicts stop in Wye.

### Phase G9: stash and worktrees

- Stash with a message, including untracked files; a list with each stash's diff in the review
  view; apply, pop, drop (asking first).
- Worktrees: list, add one for a branch, open it as a project, remove it. This is also what
  AGENTIC_PROMPT.md phase A1 needs.

### Phase G10: submodules and large repositories

- Submodules shown in the panel with their state; update; open as a project.
- Large repositories: the status and the review list read incrementally, with
  `core.untrackedCache` and `fsmonitor` respected, and the 300-file limit replaced by paging.
- Partial clones and sparse checkouts: no blob is fetched without the person asking.

## Stage 3: hosting (phases G11-G13)

Only with `"git": { "hosting": "github" }`. The ends: reviewing a colleague's pull request in
Wye, with the comments arriving on GitHub.

### Phase G11: pull requests

- Through the GitHub REST API, over the HTTP client of `src/ai/http.c`, with a token from
  `GH_TOKEN`, `GITHUB_TOKEN` or `gh auth token`. Every response parsed as untrusted JSON.
- A list of pull requests: mine, to review, recent; their state and checks.
- Check out a pull request (`git fetch origin pull/N/head:pr-N`), and open it in the review
  view with its base, title and description in a header.
- Reviewed marks read from and written to GitHub's "Viewed" state where the API allows it.

### Phase G12: remote comments

- Comments of G3 published as a review (pending, then submitted as comment, approve or request
  changes); comments from GitHub shown in the same places, with their threads.
- Replying and resolving from Wye.

### Phase G13: checks

- The status of CI for HEAD and for each pull request in the status bar and the panel.
- The log of a failed job opened in a tab, with file and line references made clickable.

## Order of work

1. G1 and G2: most of the value, no network and no model.
2. G3, then G6 and G5: daily use.
3. G7 and G8.
4. G4 when the review view has settled.
5. G9, G10.
6. Stage 3, only if reviewing other people's pull requests in Wye turns out to matter.

## Decisions, open

- **Where comments live.** The data folder keeps them private and out of the repository; a
  `.wye/review/` file could be committed and shared. Data folder by default; export covers
  sharing.
- **Split layout.** Two aligned columns need the view to scroll both sides together; it may be
  better as its own view than as a mode of the multibuffer.
- **Guide budget.** A 1,500-line diff does not fit every model. Trim by file, send counts for
  the rest, or ask the model in several rounds.
- **GitHub only.** GitLab and others would follow the same shape; nothing in stage 3 should
  name GitHub outside one provider file.

## Risks

- **Review on a non-checked-out revision** means read-only documents that look editable. They
  must refuse edits visibly, as deleted excerpts do today.
- **Reviewed state invalidated too often** (formatting on save changes the hash) makes the
  checkbox useless. Invalidate per hunk, not per file, if this happens.
- **git versions.** `--porcelain=v2`, `merge-base`, `log -L` and `-M` are old enough; check the
  oldest git CI has.
- **Model output in the guide** can misdescribe code. It must always show the real hunks next to
  the text, and never hide a hunk because no step claimed it.
