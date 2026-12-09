# Phase 9: git

What changed since the last commit, staging by hunk, blame, branches, a panel to commit from
and a diff of the whole project that can be edited.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): Wye's commits are staged and made from the git
panel. **Possible, not yet practised**: `make smoke-git` stages one change of two, commits it
from the panel, then commits the rest, in a temporary repository, and checks the history with
git. Wye's own next commits are for its author to make there.

## Using it

| Keys (macOS) | Action |
| --- | --- |
| Ctrl+Shift+G (Ctrl+Alt+G on Linux) | Git panel |
| Up, Down, Space, Enter | In the panel: choose a file, stage or unstage it, see its diff |
| Cmd+Y, Cmd+Shift+Y | In the panel: stage, unstage everything |
| Tab, Cmd+Enter | To the message and back; commit |
| F7, Shift+F7 | Next, previous change in the file |
| Cmd+Y, Cmd+Shift+Y | In the editor: stage, unstage the change at the cursor |
| Click the bar, or Cmd+' | Open the change in place: the old lines in red, with Stage, Revert, Close |
| Alt+Cmd+Z | Revert the change at the cursor (undo brings it back) |
| Ctrl+Shift+D (Ctrl+Alt+D on Linux) | Project diff: now the review of [phases G1-G4](phase-g1-g4-review.md), against the last commit |

The bar beside the line numbers is green for added lines, yellow for changed, red where lines
were removed, and fainter once staged. All of this works in the project diff too.

The Git menu also has Switch Branch (typing a new name creates the branch), Fetch, Pull and Push.
These three run in a terminal, where they can ask for a password. The file tree's menu has
Restore File (it asks first), Add to .gitignore and View History. `"inline_blame": false` turns
off the note about who wrote the current line.

## Design

- **The `git` command does the work** (`src/workspace/git.c`), always off the main thread. So
  hooks, signing, worktrees and SHA-256 repositories behave as usual. Commands that only look
  take no locks. Paths are literal: `[id].tsx` is a name, not a pattern.
- **Changes** are the line diff of three texts: last commit, index, and the buffer as it is now,
  saved or not. Files over 64 KB are compared in the background, when typing pauses.
- **Staging a hunk** builds the new content of the index and gives it to git, keeping its line
  endings and the file's mode. It works on unsaved text. It is refused if the index changed
  meanwhile, if the file is not UTF-8, and if it has a git filter (git-crypt, LFS), whose
  content must not be stored as it is.
- **Staging a whole file** from the panel saves it first.
- **Keeping up**: the status is read again after saves, changes in the project's files, and
  when HEAD or the index change, looked at once a second.
- **An opened change** is drawn in a gap between two rows of the view: the text, the cursor and
  the line numbers know nothing about it. One at a time in each view.
- **The project diff** is a multibuffer: added lines can be edited, removed ones are shown only.
  It has become the review view, which also compares with branches, commits and ranges; see
  [phase-g1-g4-review.md](phase-g1-g4-review.md).

## Verification

- `tests/test_git.c`: status and blame parsing; random texts where staging hunks one at a time
  ends with the index equal to the text, and unstaging them with the commit.
- `make smoke-git`, above; also on Linux (Debian 13, container, virtual display).
- Typing in a committed 50,000-line file (2.8 MB): mean 1.4 ms, max 3.9 ms, no frame over 8 ms.
  Comparing it takes 10 to 27 ms, hence the background.
- By hand on a scratch repository: two hunks staged in quick succession, CRLF, a name with
  brackets, a renamed file, images, a file with a filter.

## Limits

- Conflicts are marked but there is no help to solve them; commit from a terminal when a merge
  leaves nothing staged.
- No amend, stash, or graph of the history. Pull only fast-forwards.
- Files over 4 MB have no change marks; the project diff shows the first 300 files.
- Opening a folder runs `git status` in it, and git runs the filters that the repository's own
  `.git/config` defines. A cloned repository has none; a copied `.git` folder might.
