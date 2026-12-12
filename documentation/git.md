# Git

When the project folder is inside a git repository, Wye shows what changed since the last
commit, lets you stage and revert single changes, and has a panel to stage files and commit.
Branches, stashes, amend, the log with its graph, fetch, pull, push, blame and file history
are in the menus.

Wye runs the `git` command for all of this, so git must be installed. Your hooks, commit signing,
worktrees and configuration apply as usual. Repositories that use SHA-256 object names work like
any other, since git itself reads them.

In this document "Cmd" means Command on macOS and Control on Linux. A few keys are different on
Linux; they are marked.

## Changes in the editor

A bar beside the line numbers marks what differs from the last commit:

| Mark | Meaning |
| --- | --- |
| Green bar | Added lines |
| Yellow bar | Changed lines |
| Red mark between two lines | Lines removed there |
| Fainter bar | The change is staged |

The marks follow the text as you type, saved or not. The colors are the theme's `good`, `warn`
and `bad` colors (see [themes.md](themes.md)).

The editor's scroll bar marks the same changes: each one where its lines are in the
whole file, in the same colors, fainter once staged, under the thumb. A glance at the scroll bar
shows where a long file was changed; F7 and Shift+F7 go to the next and previous change (the
scroll bar itself cannot be clicked or dragged). The marks show and fade with the scroll bar:
with `"scrollbar": { "show": "auto" }`, while the file scrolls or the pointer is over its right
edge (see [Display](display.md)).
`"scrollbar": { "git_diff": false }` turns these marks off; `"git": { "git_gutter": "hide" }`
turns off the bars beside the line numbers. A multibuffer's scroll bar has no marks.

### Working with a change

Put the cursor in a change, then:

| Key | Action | What it does |
| --- | --- | --- |
| F7, Shift+F7 | `git-next-change`, `git-previous-change` | Moves to the next or previous change in the file, wrapping around |
| Cmd+' | `git-show-change` | Opens the change in place, or closes it |
| Cmd+Y | `git-stage-hunk` | Stages this change only |
| | `git-stage-lines` | Stages the changed lines of the selection only (Git > Stage Selected Lines, editor menu) |
| Cmd+Shift+Y | `git-unstage-hunk` | Unstages it |
| Alt+Cmd+Z | `git-revert-hunk` | Puts the lines back as they are in the last commit; Cmd+Z brings the change back |

Clicking the bar also opens the change in place. The old lines appear in red at the change,
in a gap between two rows of the text, with buttons: Stage (Unstage once it is staged), Revert,
and one to close it. One change is open at a time in each view.

Staging a change works on the text as it is in the editor, even unsaved. Wye keeps the line
endings, the byte order mark and the file mode the index has. It refuses when:

- the index changed meanwhile (try again);
- the file is not UTF-8;
- the file has a git filter, such as Git LFS or git-crypt. Stage such a file whole, from the
  panel.

**Staging lines.** Select some lines of a change, or put the cursor on one, and choose Git >
Stage Selected Lines. Only those lines go into the index: within a change, the first selected
line of the text replaces the first line the index had there, and so on; when the change has
fewer lines than before, the lines it lost go with its last line, and lines that were only
removed go with the line under their red mark. The rest of the change stays unstaged. A
selection that holds no unstaged change says so.

The same keys work in the excerpts of a review, where the change at the cursor belongs to the
file the excerpt comes from.

### Merge conflicts

A merge, rebase, cherry-pick or stash that git cannot finish leaves regions like this in the
file:

```text
<<<<<<< HEAD
  alias Ledger.CostCenters
||||||| 3c86260a37
=======
  alias Ledger.CashBalance
>>>>>>> env/prod
```

Wye finds every such region in an open file, whether or not git lists it as conflicted, and
draws it with each side tinted: ours in green (`conflict_ours`), the common ancestor in grey when
git writes it (`merge.conflictStyle` `diff3` or `zdiff3`, `conflict_base`) and theirs in blue
(`conflict_theirs`), the marker lines a little stronger. After its text, each marker line says
in the same color what the lines below it are: `current change (ours)`, `common ancestor (base)`,
`incoming change (theirs)`. What a language server reports inside a region (the markers are
not code, so it usually reports errors there) is neither underlined nor colors the line
number until the region is solved.

A row of buttons above the region's first line chooses. Each button is tinted with the color of
the lines it keeps (Use Both is neutral) and lights up under the pointer:

| Button | Action | What it does |
| --- | --- | --- |
| Use HEAD (the label after `<<<<<<<`, else Ours) | `conflict-use-ours` | Keeps our lines |
| Use env/prod (the label after `>>>>>>>`, else Theirs) | `conflict-use-theirs` | Keeps their lines |
| Use Both | `conflict-use-both` | Keeps our lines, then theirs |
| Use Base | `conflict-use-base` | Keeps the common ancestor's lines; only for a region that has them |
| Resolve with Agent | `conflict-resolve-with-agent` | Opens a new thread of the agent, asked to resolve this region by editing the file |

Each choice replaces the whole region, markers included, in one edit: Cmd+Z brings the region
back. The same actions act on the region the cursor is in, from the Git menu and from the
editor's context menu, which lists them first when the click is in a conflict. Git > Next
Conflict and Previous Conflict (`conflict-next`, `conflict-previous`) move between the regions
of the file, round its end. When the last region is gone, the status bar says so.

Git > Mark Resolved (`git-mark-resolved`) stages the file once no region is left in it, which is
how git learns that the conflict is solved; with regions left it says how many. When every file
is resolved, Git > Continue Merge or Rebase (`git-continue`) finishes what was under way (a
merge, a rebase, a cherry-pick or a revert, as git's own files say) in a terminal tab, with git's
own message and no editor opened. Git > Abort Merge or Rebase… (`git-abort`) asks first, then
gives it up with `git merge --abort` (or `rebase`, `cherry-pick`, `revert`) and reloads the open
files. Both are greyed out when nothing is under way.

The agent's thread starts with a message naming the file, the lines and the two sides, with
the region's text; what the agent changes is reviewed as any change of the agent's is
([agent.md](agent.md)).

### Who wrote this line

When the cursor rests on a line for 0.4 s, a note at the end of the line says who last changed
it, when, and the subject of that commit: "Ada, 3 days ago, Fix the parser". Lines changed since
the last commit say "not committed yet". Turn the note off with `"inline_blame": false`.

## The git panel

Press Ctrl+Shift+G (Ctrl+Alt+G on Linux), choose View > Git Panel, or click the branch icon in
the status bar. The panel lists every changed file, untracked files included, and has a field
for the commit message and a Commit button below.

Each row has a box and a letter:

- The box is filled when the file is staged, and shows a dash when only part of it is.
- The letter is git's status: `M` modified, `A` added, `D` deleted, `R` renamed, `?`
  untracked, `!` in conflict.
- The file name comes first, then its folder.

Click the box to stage or unstage the file. Click the name to open its changes in the review
view (see below).

| Key (in the panel) | Action | What it does |
| --- | --- | --- |
| Up, Down | `git-previous-file`, `git-next-file` | Chooses a file |
| Space | `git-toggle-staged` | Stages or unstages the file |
| Enter | `git-open-file-diff` | Opens the file's changes in the review view |
| Cmd+Y | `git-stage-all` | Stages everything |
| Cmd+Shift+Y | `git-unstage-all` | Unstages everything |
| Tab | `git-commit-message` | Moves to the message field, and back |
| Cmd+Enter | `git-commit` | Commits |

In the message field, Enter starts a new line, Tab goes back to the list and Cmd+Enter commits.

Staging a whole file, or everything, first saves the files that have unsaved changes, since git
stages what is on disk. Unstaging a file that is staged in full runs `git reset` on it;
otherwise its box stages it with `git add -A`.

The Commit button says how many files are staged and on which branch. Committing needs at least
one staged file and a message. Wye runs `git commit` with your message; the status bar then shows
the new commit, and the message field is cleared.

Git > Amend Last Commit (`git-amend`) puts what is staged into the last commit instead of a new
one. With a message in the field, the commit takes it; with the field empty, it keeps its own
(`git commit --amend --no-edit`). Nothing needs to be staged to change only the message. Amending
a commit that was already pushed rewrites history: push it then with care, from a terminal.

Press Ctrl+Shift+G again while in the panel to go back to the file tree when they share a side,
or to hide the panel.

The file tree also colors changed files: green for new and untracked files, yellow for changed
ones, red for conflicts. A folder takes the color of a changed file inside it.

## Branches and the remote

The right side of the status bar shows the branch, with `*` when there are changes, `+N` when
you have N commits not pushed and `-N` when the branch it follows has N you do not have. Click
it, or the branch beside the folder's name in the title bar, to switch branch.

Git > Switch Branch… opens the branch picker. Opened from the title bar, it hangs under the
branch there; otherwise it opens in the middle of the window. It has two tabs, Branches and
Stashes; Tab and Shift+Tab, or a click, move between them.

Branches lists the local branches: the one checked out first, with a check mark, then the
others from the most recently committed. Each shows its name and, under it, the author of its
last commit, when that was and its subject. Typing filters the list by name. Choose one to switch
to it. Type a name that matches none and press Enter (or click the row "Create branch") to
create that branch and switch to it.

Stashes lists the stashes, newest first: the stash's message, then its name (`stash@{N}`) and
when it was made. Choose one to apply it with `git stash apply`; the stash is kept.

### Stashes

| Menu | Action | What it does |
| --- | --- | --- |
| Git > Stash Changes | `git-stash` | Saves the open files of the repository that have unsaved changes, then puts every change away, untracked files included (`git stash push --include-untracked`). The files go back to the last commit |
| Git > Pop Stash… | `git-stash-pop` | Lists the stashes; the one chosen is applied and dropped (`git stash pop`) |
| Git > Apply Stash… | `git-stash-apply` | The same, and the stash is kept (`git stash apply`) |
| Git > Drop Stash… | `git-stash-drop` | Lists the stashes; the one chosen is dropped after a question with Cancel first |

The open files that have no unsaved changes show what is on disk once the command is done. A
stash that does not apply cleanly leaves conflict regions, solved as above.

## The log

Git > Log (`git-log`) opens a read-only tab, "Git Log", with the history of every local
branch, remote branch and tag, and of `HEAD`, newest first and parents after their children
(`git log --topo-order`), at most 3,000 commits. Each line has the graph, the short hash, the
branches and tags that point at the commit in parentheses, the subject, the author and the day:

```text
◎─╮  3c86260  (HEAD -> main) Merge branch 'parser'  — Ada, 2026-12-10
│ ●  9f1e2aa  (parser) Read the header first  — Bob, 2026-12-09
● │  51b7d0c  Fix the status bar  — Ada, 2026-12-08
●─╯  0a2bd11  First  — Ada, 2026-12-01
```

`●` is a commit, `◎` a merge. Each branch has a column; a line joins a commit to its parents.
The log is drawn in the theme's syntax colors: each column of the graph in a color of its own
(eight in turn), the hash as a number, `HEAD` as a keyword, local branches as functions,
remote branches as strings, tags as constants, and the author and day as a comment. The
subject keeps the text color.
The log is text: find, select and copy work as in any tab.

| Key (in the log) | Action | Menu | What it does |
| --- | --- | --- | --- |
| Enter | `git-log-show-commit` | Git > Show Commit; the log's context menu | Opens the commit of the cursor's line in the review view (`HASH^!`) |
| | `git-log-cherry-pick` | Git > Cherry-Pick Commit; the log's context menu | Applies that commit to the branch checked out |
| | `git-log-copy-hash` | Git > Copy Commit Hash; the log's context menu | Copies its full hash |

Choosing Git > Log again reads the history again into the same tab.

Fetch, Pull and Push run in a terminal tab (see [terminal-and-tasks.md](terminal-and-tasks.md)),
from the top folder of the repository, so that git can ask for a password or a passphrase there:

| Menu | Command run |
| --- | --- |
| Git > Fetch | `git fetch --all --prune` |
| Git > Pull | `git pull --ff-only` |
| Git > Push | `git push`, or `git push -u origin HEAD` when the branch follows nothing yet |

## Files in the file tree

The context menu of the file tree has three git entries:

- **Restore File** asks "Put FILE back as last committed?" with Cancel first. "Discard the
  changes" runs `git checkout HEAD -- FILE` and reloads the file if it is open.
- **Add to .gitignore** adds the file or folder, as `/path` (with a final `/` for a folder), to
  the `.gitignore` at the top of the repository. Save `.gitignore` first if it is open with
  changes.
- **View History** runs `git log --stat --decorate -- FILE` in a terminal tab. With no file
  chosen, it shows the history of the whole repository.

## Reviewing changes

Ctrl+Shift+D (Ctrl+Alt+D on Linux), View > Review Changes or Git > Review Changes opens the
review view: every change of the project against the last commit, in one scrolling view, where
the added lines can be edited and the change marks and staging keys work. The Git menu also
reviews against the default branch or any other base, and has the review guide and the review
comments. Enter on a file in the git panel opens the review at that file. See
[review.md](review.md).

## Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `git-panel` | Ctrl+Shift+G (Linux: Ctrl+Alt+G) | View > Git Panel | Shows the git panel, or leaves it |
| `toggle-git-panel` | | Status bar branch icon | Shows or hides the git panel |
| `git-previous-file` | Up, in the panel | | Previous file |
| `git-next-file` | Down, in the panel | | Next file |
| `git-toggle-staged` | Space, in the panel | | Stages or unstages the file |
| `git-open-file-diff` | Enter, in the panel | | Opens the file in the review view |
| `git-commit-message` | Tab, in the panel or the message | | Moves between the list and the message |
| `git-stage-all` | Cmd+Y, in the panel | Git > Stage All | Stages every change |
| `git-unstage-all` | Cmd+Shift+Y, in the panel | | Unstages everything |
| `git-commit` | Cmd+Enter, in the panel or the message | Git > Commit | Commits what is staged |
| `git-amend` | | Git > Amend Last Commit | Puts what is staged, and the message if one is written, into the last commit |
| `git-stage-hunk` | Cmd+Y, in the editor | Git > Stage Change; editor menu | Stages the change at the cursor |
| `git-stage-lines` | | Git > Stage Selected Lines; editor menu | Stages the changed lines of the selection |
| `git-unstage-hunk` | Cmd+Shift+Y, in the editor | Git > Unstage Change | Unstages the change at the cursor |
| `git-revert-hunk` | Alt+Cmd+Z, in the editor | Git > Revert Change; editor menu | Reverts the change at the cursor |
| `git-show-change` | Cmd+', in the editor | Git > Show Change; editor menu | Opens or closes the change in place |
| `git-next-change` | F7, in the editor | Git > Next Change | Next change in the file |
| `git-previous-change` | Shift+F7, in the editor | Git > Previous Change | Previous change in the file |
| `conflict-use-ours` | | Git > Use Ours; editor menu in a conflict; Use HEAD above a conflict | Keeps our side of the conflict at the cursor |
| `conflict-use-theirs` | | Git > Use Theirs; editor menu in a conflict; Use (their label) above a conflict | Keeps their side |
| `conflict-use-both` | | Git > Use Both; editor menu in a conflict; Use Both above a conflict | Keeps our side, then theirs |
| `conflict-use-base` | | Git > Use Base; editor menu in a conflict; Use Base above a conflict | Keeps the common ancestor's lines (diff3 regions only) |
| `conflict-resolve-with-agent` | | Git > Resolve Conflict with Agent; editor menu in a conflict; Resolve with Agent above a conflict | Asks a new agent thread to resolve the conflict |
| `conflict-next` | | Git > Next Conflict | Next conflict in the file |
| `conflict-previous` | | Git > Previous Conflict | Previous conflict in the file |
| `git-mark-resolved` | | Git > Mark Resolved | Stages the file once no conflict is left in it |
| `git-continue` | | Git > Continue Merge or Rebase | Continues the merge, rebase, cherry-pick or revert under way, in a terminal |
| `git-abort` | | Git > Abort Merge or Rebase… | Gives it up, after asking |
| `git-stash` | | Git > Stash Changes | Stashes every change, untracked files included |
| `git-stash-pop` | | Git > Pop Stash… | Applies a stash and drops it |
| `git-stash-apply` | | Git > Apply Stash… | Applies a stash and keeps it |
| `git-stash-drop` | | Git > Drop Stash… | Drops a stash, after asking |
| `git-log` | | Git > Log | The history with its graph |
| `git-log-show-commit` | Enter, in the log | Git > Show Commit; log menu | Reviews the commit of the cursor's line |
| `git-log-cherry-pick` | | Git > Cherry-Pick Commit; log menu | Cherry-picks it |
| `git-log-copy-hash` | | Git > Copy Commit Hash; log menu | Copies its hash |
| `git-switch-branch` | | Git > Switch Branch…; the branch in the status bar or the title bar | Switches to or creates a branch, or applies a stash |
| `git-fetch` | | Git > Fetch | Fetches every remote |
| `git-pull` | | Git > Pull | Pulls, fast-forward only |
| `git-push` | | Git > Push | Pushes the branch |
| `git-file-history` | | File tree menu: View History | Shows the log of a file |
| `git-restore-file` | | File tree menu: Restore File | Discards the changes of a file |
| `git-ignore-file` | | File tree menu: Add to .gitignore | Ignores a file or folder |
| `git-project-diff` | Ctrl+Shift+D (Linux: Ctrl+Alt+D) | View > Review Changes; Git > Review Changes | Reviews the project against the last commit |

## Settings

```jsonc
{
    // The note at the end of the cursor's line saying who last changed it.
    // Default: true.
    "inline_blame": true,

    // The bars beside the line numbers: "tracked_files" (default) or "hide".
    "git": { "git_gutter": "tracked_files" },

    // The changes marked on an editor's scroll bar: true (default) or false.
    "scrollbar": { "git_diff": true },

    // Where the git panel goes: "left", "right", "top" or "bottom".
    // Absent: the side of "sidebar_position". See settings.md.
    "panel_positions": { "git": "left" },

    // How the review view compares and shows changes: see review.md.
    "review": {},
}
```

## How it works

- Git runs in the background, never on the thread that draws the window.
- Wye adds these options to every git command it runs: `-c core.fsmonitor=false` (a file monitor
  the repository configures is not started), `--no-optional-locks` (looking at the repository
  does not lock it, so a git running elsewhere is not disturbed) and `--literal-pathspecs` (a
  file named `[id].tsx` is a name, not a pattern).
- The changes of a file are the difference between three texts: the last commit, the index, and
  the text in the editor. Files over 64 KB are compared in the background after a short pause in
  typing.
- The status is read again shortly after a save or a change to the project's files; several
  changes close together count once. Once a second Wye also checks whether `HEAD`, the index or
  the branch's log changed, so commits and `git add` made in a terminal show up too.
- Opening a folder runs `git status` in it.
- Staging lines builds the new content of the index from the selected lines, the same way a
  change is staged, with the same refusals.
- The log is read with `git log --format` and its fields separated by NUL; lines of any other
  shape are skipped. The graph is laid out by Wye from the parents of each commit, a column per
  branch, at most 64 columns: branches beyond that are drawn in the last one.

## Limits

- Files over 4 MB have no change marks. Files git does not track yet have no marks either.
- Conflicts are solved region by region in the file; there is no three-way merge editor with
  the two sides and the result side by side. A file over 16 MB is not searched for conflicts,
  and a region whose markers are longer than seven characters (`conflict-marker-size`) is not
  recognised.
- Hiding a server's diagnostics inside a region has no automated test: the application tests
  run without language servers. The colors of the buttons and the notes are drawn, not queried;
  the tests check which button is under the pointer and what each marker line says.
- Lines are staged, not unstaged: unstage a whole change with Cmd+Shift+Y.
- The log shows at most 3,000 commits, has no search of its own beyond Find, and does not
  compare two commits or start an interactive rebase. The graph is drawn with characters, in
  the text's color.
- Stash Changes takes no message: git names the stash after the branch and the last commit.
- Pull only fast-forwards.
- Only local branches are listed in Switch Branch; remote ones are not.
- Git runs the filters that the repository's own `.git/config` defines when it reads the status.
  A cloned repository has none; a `.git` folder copied from somebody else might.
