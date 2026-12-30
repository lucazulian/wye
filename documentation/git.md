# Git

When the project folder is inside a git repository, Wye shows what changed since the last
commit, lets you stage and revert single changes, and has a panel to stage files and commit.
Branches, stashes, amend, merging and rebasing, the log with its graph and its search, fetch,
pull, push, blame and file history are in the menus.

![The git panel with a staged file and a commit message, and the changes since the last commit](screenshots/git.png)

Wye runs the `git` command for all of this, so git must be installed. Your hooks, commit signing,
worktrees and configuration apply as usual. Repositories that use SHA-256 object names work like
any other, since git itself reads them.

A repository whose own configuration has git run a command on its files is used only once you
have trusted its folder: see [A repository that runs commands](#a-repository-that-runs-commands).

In this document "Cmd" means Command on macOS and Control on Linux. A few keys are different on
Linux; they are marked.

## Several folders in one project

When folders were added to the project (File > Add Folder to Project…, see
[projects-and-files.md](projects-and-files.md#several-folders-in-one-project)), git looks at one
of them at a time: the folder of the file tree's selection, or the folder of the file in front,
whichever changed last. Selecting a row of another folder in the tree, or bringing a file of
another folder to the front, moves git there. The title bar then shows that folder's name and
its branch, and the status bar, the Git panel, the branch picker, the log, the change marks
beside the line numbers and the colors of the tree and of the tabs are all of its repository.
A folder that is not in a repository shows no branch and an empty panel.

Git stays where it is while an interactive rebase is being prepared or a model writes the
commit message. When the folder git looks at is taken out of the project, git goes back to the
project's own folder. A review keeps the repository it was opened in; the agent works in the
project's own folder, whatever folder git looks at.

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
scroll bar itself cannot be clicked or dragged). The marks are there from the moment the file is
opened and stay when the scroll bar fades (`"scrollbar": { "show": "auto" }`, see
[Display](display.md)); with `"show": "never"` there are none.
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
| | `git-unstage-lines` | Unstages the staged changes of the selection's lines only (Git > Unstage Selected Lines, editor menu) |
| Alt+Cmd+Z | `git-revert-hunk` | Puts the lines back as they are in the last commit; Cmd+Z brings the change back |

Clicking the bar also opens the change in place. The old lines appear in red at the change,
in a gap between two rows of the text. The gap's first row says how many lines were removed and
added, and has at its right, in the interface's font, Stage (Unstage once it is staged, with a
`staged` badge beside the counts), Revert, and after a hairline a cross that closes it. As
above a conflict, each choice follows a square in the color of the lines it keeps: green for
Stage, which keeps the new lines, red for Revert, which keeps the ones shown in red. None has a
frame or a fill of its own; each is lit under the pointer. The buttons stop where the minimap
begins. One change is open at a time in each view.

![A change opened in place: the line that was there in red above the new one, Stage, Revert and the cross at the right of the band, and the change marked at the right edge, where the scroll bar has faded](screenshots/opened-change.png)

Staging a change works on the text as it is in the editor, even unsaved. Wye keeps the line
endings, the byte order mark and the file mode the index has. It refuses when:

- the index changed meanwhile (try again);
- the file is not UTF-8 (its change marks are right, see [Encodings](encodings.md), but it is
  staged whole);
- the file has a git filter, such as Git LFS or git-crypt. Stage such a file whole, from the
  panel.

**Staging lines.** Select some lines of a change, or put the cursor on one, and choose Git >
Stage Selected Lines. Only those lines go into the index: within a change, the first selected
line of the text replaces the first line the index had there, and so on; when the change has
fewer lines than before, the lines it lost go with its last line, and lines that were only
removed go with the line under their red mark. The rest of the change stays unstaged. A
selection that holds no unstaged change says so.

**Unstaging lines.** Git > Unstage Selected Lines is the way back: the staged changes of the
selected lines, or of the cursor's line, leave the index, which there holds again what the
last commit has; the other staged lines of the same change stay staged, and the file is not
touched. The lines are those of the text as it is now, found in the index through what was
typed since. A staged removal goes back with the line under its mark. A selection that holds
no staged change says so.

The same keys work in the excerpts of a review, where the change at the cursor belongs to the
file the excerpt comes from.

### Merge conflicts

![A merge conflict with each side tinted and the buttons that take one side, both or the base](screenshots/merge-conflict.png)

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

A row above the region's first line chooses, in the interface's font so that it does not read as
a line of the file. After the word Use come the choices, each with a square in the color of the
lines it keeps (Both has the two) and lit under the pointer; Resolve with Agent is set apart, in
the accent color. At the right the row says which conflict of the file it is (`Conflict 1 of 3`),
where the window is wide enough:

| Choice | Action | What it does |
| --- | --- | --- |
| HEAD (the label after `<<<<<<<`, else Ours) | `conflict-use-ours` | Keeps our lines |
| env/prod (the label after `>>>>>>>`, else Theirs) | `conflict-use-theirs` | Keeps their lines |
| Both | `conflict-use-both` | Keeps our lines, then theirs |
| Base | `conflict-use-base` | Keeps the common ancestor's lines; only for a region that has them |
| Resolve with Agent | `conflict-resolve-with-agent` | Opens a new thread of the agent, asked to resolve this region by editing the file. What it writes is marked in the file, and it can be followed ([ai-agent.md](ai-agent.md#following-the-agent)) |

Each choice replaces the whole region, markers included, in one edit: Cmd+Z brings the region
back. The same actions act on the region the cursor is in, from the Git menu and from the
editor's context menu, which lists them first when the click is in a conflict. Git > Next
Conflict and Previous Conflict (`conflict-next`, `conflict-previous`) move between the regions
of the file, round its end. When the last region is gone, the status bar says so.

Git > Mark Resolved (`git-mark-resolved`) stages the file once no conflict region is left.
With regions left it says how many. If the file is still loading, has changed on disk or
cannot be saved, Wye leaves the conflict unresolved in git.

When every file is resolved, Git > Continue Merge or Rebase (`git-continue`) finishes what was
under way (a merge, a rebase, a cherry-pick or a revert) in a terminal tab, with git's
own message and no editor opened. Git > Abort Merge or Rebase… (`git-abort`) asks first, then
gives it up with `git merge --abort` (or `rebase`, `cherry-pick`, `revert`) and reloads the open
files. Both are greyed out when nothing is under way.

### The merge editor

Git > Merge Editor (`conflict-merge-editor`), with a file in conflict in front, puts the two
sides beside it; the same action takes them away again:

```text
 Ours · HEAD            │ Result · 1 conflict left     │ Theirs · topic
  5  delay = delay * 3; │  Use ▪ HEAD  ▪ topic  ...    │  5  delay = MIN(delay * 2, MAX);
  6  return delay;      │  <<<<<<< HEAD                │  6  return delay;
```

- **Ours**, at the left, is the file as your branch has it (stage 2 of the index); **Theirs**,
  at the right, as the branch being merged has it (stage 3). Both are read-only and drawn with
  the file's syntax colors. The names after them are those of the file's conflict markers.
- **Result**, in the middle, is the file itself: the tab you already had, with its conflict
  regions and their buttons, undo, find and everything else. What you resolve and type there is
  the result; there is nothing else to save.
- Each side is marked where it differs from the common ancestor: green for lines only that
  side changed, yellow for lines both changed the same way, red for the lines of a conflict.
  Lines a side removed show as a rule between two lines.
- The sides follow the file as it scrolls, so that the first line on screen is the same place
  in all three. The wheel over a side scrolls the file. A click on a line of a side puts the
  cursor on that line in the file.
- The header of the result says how many conflicts are left, and "no conflict left: Mark
  Resolved" when there are none.

Git > Reset Result to Conflicts (`merge-reset-result`) writes the file again as the merge left
it, every conflict open, with the common ancestor's lines between the two sides
(`||||||| base`) whatever the repository's `merge.conflictStyle` is, so that Use Base works.
It is one edit: Cmd+Z brings back what you had. Wye makes that text itself from the three
versions, as `git merge-file --diff3` does (see Limits).

The editor needs a tab at least 720 points wide; in a narrower one the file shows alone until
it is widened.

The agent's thread starts with a message naming the file, the lines and the two sides, with
the region's text; what the agent changes is reviewed as any change of the agent's is
([ai-agent.md](ai-agent.md)).

### Who wrote this line

When the cursor rests on a line for 0.4 s, a note at the end of the line says who last changed
it, when, and the subject of that commit: "Ada, 3 days ago, Fix the parser". Lines changed since
the last commit say "not committed yet". Turn the note off with `"inline_blame": false`.

With `"git": { "blame_gutter": true }`, or Git > Show Blame Column (`git-toggle-blame`), a
column after the line numbers says it for every line of the file at once:

```text
 1  Ada Lovelace  3mo  int main(void) {
 2                         int n = 0;
 3  Bob Stone      2d      n = read_header();
 4  not committed          n++;
```

- The first line of each run of lines from one commit shows the author, cut to fit, and how long
  ago: `now`, `40m`, `5h`, `12d`, `3mo`, `2y`. The lines under it, from the same commit, are
  blank.
- Lines changed since the last commit say "not committed".
- A bar at the column's left edge, beside every line, says how long ago the line was written:
  strong for a recent line, faint for an old one, so what changed lately stands out in a long
  file.
- A click in the column opens the commit of that line in the review view, as does Git > Show
  Commit of Line (`git-show-line-commit`) for the cursor's line.
- Show Blame Column turns the column on or off until the settings are read again; the setting
  is what a new window starts with.

![The blame column: authors and ages after the line numbers, and a bar beside every line, faint at the top where the lines are years old and strong at the bottom where they are of today](screenshots/blame.png)

The limits of the bar's five colors are fixed, not relative to the file: in a file nobody has
touched for years no line looks recent. Each color is one of the theme's:

| Color | The line was written |
| --- | --- |
| `blame_day` | Less than a day ago, or is not committed yet |
| `blame_week` | Less than 7 days ago |
| `blame_month` | Less than 30 days ago |
| `blame_year` | Less than 365 days ago |
| `blame_older` | Before that |

A theme that does not name them gets its `accent`, fainter at each step. Change them for any
theme in `settings.json`, or in a theme file ([Themes](themes.md)); a color with no opacity
(`#00000000`) draws no bar:

```jsonc
{
    "theme_overrides": {
        "blame_day": "#ff5533",
        "blame_week": "#ff9944",
        "blame_month": "#ddbb55",
        "blame_year": "#6688aa",
        "blame_older": "#44556680"
    }
}
```

The column shows in files that are committed, and not in groups of excerpts (the review, search
results). It needs line numbers to be shown.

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

Staging a whole file saves its unsaved changes first. Stage All saves every changed text file
with a path in the repository, even one whose edits are still only in the editor and so do
not appear in `git status`. If a save fails, Wye stops before staging anything. Files already
saved stay on disk. Unstaging a file that is staged in full runs `git reset` on it. Otherwise
its box stages it with `git add -A`.

The Commit button says how many files are staged and on which branch. Committing needs at least
one staged file and a message. Wye runs `git commit` with your message; the status bar then shows
the new commit, and the message field is cleared.

With `"git": { "sign_off": true }`, each commit, an amend included, ends with a
`Signed-off-by:` line for the name and address git is set up with (`git commit -s`). Git writes
the line once, however often the commit is amended.

### A message written by the model

With `"git": { "commit_message_ai": true }` and a model set up in the `"ai"` settings (see
[ai-agent.md](ai-agent.md)), **Write Message** shows in the corner of the message field, and Git
> Write Commit Message (`git-generate-message`) does the same from the keyboard:

1. Wye reads the staged changes (`git diff --cached`) and the subjects of the last ten commits.
2. It sends them to the model, asking for a subject of at most 72 characters in the style of
   those subjects and, when the change needs explaining, a short body.
3. The answer replaces what the field holds, as one edit: Cmd+Z in the field brings back what
   you had written. A code fence or quotes around the answer are taken off, and the subject is
   followed by one blank line.

Nothing is committed: read the message, change it, then commit. The field says "Writing the
message…" meanwhile, and the status bar says why when no message comes: nothing is staged, no
model is set up, or the service's error.

The setting is off by default because the staged changes leave your machine: they go to the
service the `"ai"` settings name, and nowhere else. With the setting off the action says so and
asks nothing. A diff over 60 KB is sent up to that size, cut at the end of a line, and the model
is told the rest is not shown.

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
branch there; otherwise it opens in the middle of the window. It has four tabs: Branches,
Stashes, Remote and Tags; Tab and Shift+Tab, or a click, move between them.

Branches lists the local branches: the one checked out first, with a check mark, then the
others from the most recently committed. Each shows its name and, under it, the author of its
last commit, when that was and its subject. Typing filters the list by name. Choose one to switch
to it. Type a name that matches none and press Enter (or click the row "Create branch") to
create that branch and switch to it.

Stashes lists the stashes, newest first: the stash's message, then its name (`stash@{N}`) and
when it was made. Choose one to apply it with `git stash apply`; the stash is kept.

Remote lists the branches of the remotes as of the last fetch, such as `origin/topic`, from the
most recently committed. Choosing one switches to the local branch of the same name (`topic`),
which git creates and sets to follow the remote one when it does not exist yet
(`git switch --guess topic`). A remote's `HEAD` is not listed.

Tags lists the tags, newest first. Choosing one checks out its commit on no branch
(`git switch --detach TAG`); the status bar and the title then show `(detached)`. Switch to a
branch to leave that state.

After a switch, the open files that have no unsaved changes show the files of the branch.

### Merging and rebasing

| Menu | Action | What it does |
| --- | --- | --- |
| Git > Merge Branch… | `git-merge-branch` | Lists the other branches, local and remote; the one chosen is merged into the branch checked out (`git merge --no-edit BRANCH`) |
| Git > Rebase onto Branch… | `git-rebase-branch` | The same list; the commits of the branch checked out are made again on top of the one chosen (`git rebase BRANCH`) |

Both save the open files of the repository that have unsaved changes first. If a save fails,
Wye stops before running git. This also applies to Continue Merge or Rebase and to interactive
rebase. Undo a merge or a rebase with Git > Abort Merge or Rebase… while it is
under way. When the two branches changed the same lines, the command stops, the status bar says
"conflicts: resolve them, then Continue Merge or Rebase, or Abort", and the files show their
conflicts (see [Merge conflicts](#merge-conflicts)). Neither is offered while a merge, rebase,
cherry-pick or revert is under way.

### Stashes

| Menu | Action | What it does |
| --- | --- | --- |
| Git > Stash Changes | `git-stash` | Saves the open files of the repository that have unsaved changes, then puts every change away, untracked files included (`git stash push --include-untracked`). The files go back to the last commit |
| Git > Pop Stash… | `git-stash-pop` | Lists the stashes; the one chosen is applied and dropped (`git stash pop`) |
| Git > Apply Stash… | `git-stash-apply` | The same, and the stash is kept (`git stash apply`) |
| Git > Drop Stash… | `git-stash-drop` | Lists the stashes; the one chosen is dropped after a question with Cancel first |

Stash Changes, Pop Stash and Apply Stash stop if Wye cannot save a changed file of the
repository. Drop Stash leaves the working files alone.

The open files that have no unsaved changes show what is on disk once the command is done. A
stash that does not apply cleanly leaves conflict regions, solved as above.

## Interactive rebase

Git > Interactive Rebase… (`git-rebase-interactive`) rewrites the last commits of the branch:
their order, which are kept, which are melded together. It asks from which commit, listing the
last 50 of the branch; that commit and those after it are then listed in a read-only tab,
"Interactive Rebase", oldest first, as `git rebase -i` lists them:

```text
pick    8b7f1d9  Add the parser
fixup   b488fab  Fix a typo in the parser
drop    51b7d0c  Debug output
pick    0a2bd11  Add the lexer
```

In the Git Log, Rebase Interactively from Here in the context menu, or the same action, starts
from the commit of the cursor's line without asking.

| Key (in the list) | Action | What happens to the commit of the cursor's line |
| --- | --- | --- |
| `p` | `rebase-pick` | Kept as it is |
| `r` | `rebase-reword` | Kept, with a new message that git asks for |
| `e` | `rebase-edit` | The rebase stops after it, so that it can be changed |
| `s` | `rebase-squash` | Melded into the commit before it; git asks for the message of the two |
| `f` | `rebase-fixup` | Melded into the commit before it, whose message is kept |
| `d` | `rebase-drop` | Left out |
| Alt+Up, Alt+Down | `rebase-move-up`, `rebase-move-down` | Moved one line up or down |
| Cmd+Enter | `rebase-start` | Runs the rebase with the list as it is (also Git > Start Rebase) |

The same actions are in the list's context menu. After a letter the cursor goes down a line,
so a run of commits is marked by pressing the letter again. Closing the tab gives the rebase
up: nothing has been done until Start Rebase.

Start Rebase first checks the list: a squash or fixup needs a commit before it to meld into,
and a list that drops every commit is refused. It then saves the open files of the repository
and runs the rebase:

- A list of picks, fixups, drops and moves runs in the background. The status bar says
  "rebased", the tab closes, and the open files show the result.
- A list with a reword, an edit or a squash, or with a line that is not a commit, runs in a
  terminal tab, where git opens your editor for the messages and stops where asked.
- When a commit does not apply, the rebase stops with the conflict in the file, as any rebase
  (see [Merge conflicts](#merge-conflicts)): resolve, then Continue, or Abort.

Lines that are not commits (`exec`, `break`, `label`, `update-ref` and the like, which git
writes for some configurations) show dimmed. They are given back to git as they are: they
cannot be changed or moved, though commits can be moved past them.

The list is git's own: Wye asks git for it and hands it back changed, so what git would have
listed is what you see (see How it works). The rebase refuses to start when the branch has
moved since the list was made; ask for the list again. Git itself refuses to rebase over
changes that are not committed: commit or stash them first.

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
| | `git-log-compare` | Git > Compare Selected Commits; the log's context menu | Compares the commits at the two ends of the selection in the review view (`OLDER..NEWER`) |
| | `git-log-search` | Git > Search Log…; the log's context menu | Shows only the commits a search finds |

Choosing Git > Log again reads the history again into the same tab.

To compare two commits, put the cursor on one, extend the selection to the other (Shift+Down,
or a drag) and choose Compare Selected Commits. The review shows what the newer of the two has
that the older has not. The commits between them need not be selected line by line: only the
two ends count.

Search Log… asks for what to look for:

| Typed | Commits shown | Git's option |
| --- | --- | --- |
| `fix the lexer` | Those whose message holds that text, whatever its case | `--grep`, `--fixed-strings`, `--regexp-ignore-case` |
| `author:ada` | Those written by someone whose name or address holds it | `--author` |
| `path:src/text` | Those that touched that file or folder | `-- PATH` |
| `code:rope_split(` | Those that added or removed that text | `-S` |
| nothing | All of them again | |

The text is searched as written, not as a pattern. A search leaves out the commits between
those it finds, so each is drawn alone, without the lines of the graph. The status bar says how
many were found.

Git > History of Selected Lines (`git-line-history`) runs `git log -L FIRST,LAST:FILE` in a
terminal tab for the lines of the selection, or the cursor's line: every commit that changed
them, each with its change to those lines. The lines are counted in the last commit, so save
and commit first when the file has changes above them.

Fetch, Pull and Push run in the background, from the top folder of the repository. The status
bar says which one is running ("git push…") and then what git answered ("git pull: Already up
to date."); the panel and the title bar follow. One runs at a time.

Nothing can be typed to a command in the background, so git and ssh are told not to ask for a
name, a password or a passphrase on a terminal: they fail and say why. A program you have set
to ask in a window (`SSH_ASKPASS`, `GIT_ASKPASS`), a credential helper and an ssh agent work as
they do elsewhere. When a command fails, a question shows git's last line and offers **Run in
a Terminal**: the same command in a terminal tab (see
[terminal-and-tasks.md](terminal-and-tasks.md)), where git can ask and all it writes is read.

| Menu | Command run |
| --- | --- |
| Git > Fetch | `git fetch --all --prune` |
| Git > Pull | What `git.pull` says: `git pull --ff-only` (default), `git pull --rebase` or `git pull --no-rebase` |
| Git > Pull with Rebase | `git pull --rebase`: your commits again, on top of the remote's |
| Git > Pull with Merge | `git pull --no-rebase`: a merge commit when both moved |
| Git > Push | `git push`, or `git push -u origin HEAD` when the branch follows nothing yet |
| Git > Force Push… | After a question with Cancel first: `git push --force-with-lease`, with `-u origin HEAD` when the branch follows nothing yet |

Force Push… is for a branch whose history you rewrote (an amend, a rebase). It replaces the
remote branch only when the remote is still where your last fetch saw it; when someone pushed
since, git refuses. Wye never runs a plain `--force`.

## Files in the file tree

The context menu of the file tree has three git entries:

- **Restore File** asks "Put FILE back as last committed?" with Cancel first. "Discard the
  changes" runs `git checkout HEAD -- FILE` and reloads the file if it is open.
- **Add to .gitignore** adds the file or folder, as `/path` (with a final `/` for a folder), to
  the `.gitignore` at the top of the repository. Save `.gitignore` first if it is open with
  changes. The line names that entry alone: a character of its name that git reads as part of
  a pattern (`*`, `?`, `[`, `\`, and spaces at the end) is written with a backslash before
  it, so `a[1].txt` is added as `/a\[1].txt` and does not ignore `a1.txt`. The status bar
  says which line was added. When `.gitignore` is there and cannot be read, or cannot be
  written, nothing is added and the status bar says why; a name with a line break in it
  cannot be written as a line, and is refused.
- **View History** runs `git log --stat --decorate -- FILE` in a terminal tab. With no file
  chosen, it shows the history of the whole repository.

## Reviewing changes

Ctrl+Shift+D (Ctrl+Alt+D on Linux), View > Review Changes or Git > Review Changes opens the
review view: every change of the project against the last commit, in one scrolling view, where
the added lines can be edited and the change marks and staging keys work. The Git menu also
reviews against the default branch or any other base, and has the review guide and the review
comments. Enter on a file in the git panel opens the review at that file. See
[review.md](review.md).

Git > Pull Requests… opens a pull request of the remote `origin` in the review, on GitHub,
GitLab (merge requests) or Bitbucket Cloud, with its threads, viewed files and checks, and Git >
Submit Review… sends the review back. See [hosting.md](hosting.md).

## A repository that runs commands

The configuration of a repository (`.git/config`, and the files it includes) can name commands
that git runs by itself on the files it reads: the filters of `.gitattributes`
(`filter.NAME.clean`, `smudge` and `process`). Git runs them for a plain `git status`, which Wye
asks for as soon as a folder is opened. A folder that came from an archive or a shared disk
brings its `.git/config` with it, so opening it would run what its author wrote there.

Where a repository's configuration names such a command, Wye does not run git in it until the
folder is trusted:

- The status bar says `git is not run here: the folder is not trusted to run filter.NAME.clean
  in .git/config`, and Wye asks once "Trust this repository's authors?", with **Not now** first
  and **Trust this folder** second. **Help > Trust This Folder…** asks again.
- Until then the folder is shown as one without a repository: no branch, no change marks, no git
  panel, and every git action says why it was not run.
- Once the folder is trusted, git runs in it as anywhere else, its filters included.

A filter of your own configuration (`~/.gitconfig`, where Git LFS writes its own) is yours and
needs no trust. A worktree made elsewhere, as an agent thread's, goes by the trust of the
repository it belongs to. A file the configuration includes counts as part of it, unless it is
in a folder you trusted.

In a folder that is not trusted, Wye also does not look inside submodules, which are
repositories with a configuration of their own: `git status` and `git diff` are run with
`--ignore-submodules=dirty`, so a submodule shows as changed when it is at another commit, not
when files in it were edited.

Folder trust is described in
[Projects and files](projects-and-files.md#folder-trust).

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
| `git-unstage-lines` | | Git > Unstage Selected Lines; editor menu | Unstages the staged changes of the selection's lines |
| `git-unstage-hunk` | Cmd+Shift+Y, in the editor | Git > Unstage Change | Unstages the change at the cursor |
| `git-revert-hunk` | Alt+Cmd+Z, in the editor | Git > Revert Change; editor menu | Reverts the change at the cursor |
| `git-show-change` | Cmd+', in the editor | Git > Show Change; editor menu | Opens or closes the change in place |
| `git-next-change` | F7, in the editor | Git > Next Change | Next change in the file |
| `git-previous-change` | Shift+F7, in the editor | Git > Previous Change | Previous change in the file |
| `conflict-use-ours` | | Git > Use Ours; editor menu in a conflict; HEAD (our label) above a conflict | Keeps our side of the conflict at the cursor |
| `conflict-use-theirs` | | Git > Use Theirs; editor menu in a conflict; (their label) above a conflict | Keeps their side |
| `conflict-use-both` | | Git > Use Both; editor menu in a conflict; Both above a conflict | Keeps our side, then theirs |
| `conflict-use-base` | | Git > Use Base; editor menu in a conflict; Base above a conflict | Keeps the common ancestor's lines (diff3 regions only) |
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
| `git-switch-branch` | | Git > Switch Branch…; the branch in the status bar or the title bar | Switches to or creates a branch, follows a remote one, checks out a tag, or applies a stash |
| `git-fetch` | | Git > Fetch | Fetches every remote |
| `git-pull` | | Git > Pull | Pulls, as `git.pull` says |
| `git-pull-rebase` | | Git > Pull with Rebase | Pulls, with the local commits again on top |
| `git-pull-merge` | | Git > Pull with Merge | Pulls, with a merge commit |
| `git-push` | | Git > Push | Pushes the branch |
| `git-push-force` | | Git > Force Push… | Pushes with `--force-with-lease`, after asking |
| `git-merge-branch` | | Git > Merge Branch… | Merges a branch chosen from a list into this one |
| `git-rebase-branch` | | Git > Rebase onto Branch… | Rebases this branch onto one chosen from a list |
| `git-generate-message` | | Git > Write Commit Message; Write Message in the message field | Asks the model for a commit message for what is staged |
| `git-toggle-blame` | | Git > Show Blame Column | Shows or hides the blame column |
| `git-show-line-commit` | | Git > Show Commit of Line; a click in the blame column | Reviews the commit that last changed the cursor's line |
| `git-log-search` | | Git > Search Log…; log menu | Shows only the commits a search finds |
| `git-rebase-interactive` | | Git > Interactive Rebase…; log menu: Rebase Interactively from Here | Lists the commits to rebase, from one chosen |
| `rebase-pick`, `rebase-reword`, `rebase-edit`, `rebase-squash`, `rebase-fixup`, `rebase-drop` | `p`, `r`, `e`, `s`, `f`, `d`, in the list | The list's menu | Chooses what happens to the commit of the cursor's line |
| `rebase-move-up`, `rebase-move-down` | Alt+Up, Alt+Down, in the list | The list's menu | Moves that commit |
| `rebase-start` | Cmd+Enter, in the list | Git > Start Rebase; the list's menu | Runs the rebase |
| `conflict-merge-editor` | | Git > Merge Editor | Shows or hides the two sides of a file in conflict beside it |
| `merge-reset-result` | | Git > Reset Result to Conflicts | Writes the file again with every conflict open |
| `git-log-compare` | | Git > Compare Selected Commits; log menu | Compares the two ends of the selection in the log |
| `git-line-history` | | Git > History of Selected Lines | `git log -L` of the selected lines, in a terminal |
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

    "git": {
        // The bars beside the line numbers: "tracked_files" (default) or "hide".
        "git_gutter": "tracked_files",
        // A column after the line numbers saying who last changed each line.
        // Default: false.
        "blame_gutter": false,
        // Write Message in the commit field: the staged changes are sent to the model of
        // "ai", which writes the message. Default: false.
        "commit_message_ai": false,
        // Every commit ends with a Signed-off-by line (git commit -s). Default: false.
        "sign_off": false,
        // What Git > Pull does when the branch and its upstream have both moved:
        // "ff-only" (default: refuse), "rebase" or "merge".
        "pull": "ff-only",
        // Pull requests, their threads and checks. github.com, gitlab.com and bitbucket.org
        // are their own service; another host is "github" (default: GitHub Enterprise) or
        // "gitlab" (an installation of GitLab); "none": no service is asked. See hosting.md.
        "hosting": "github",
        // The API of an installation of one's own, such as
        // "https://github.example.com/api/v3" or "https://gitlab.example.com/api/v4".
        // Default: "" (the remote's host).
        "hosting_api": "",
    },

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
- In a folder that is not trusted, each git command is preceded by one that only reads the
  configuration (`git config --show-scope --show-origin --includes --get-regexp` for the filter
  keys). A filter the repository's own configuration names, in a file that is not in a trusted
  folder, stops the command before git is run. `git status` and `git diff` are then given
  `--ignore-submodules=dirty`.
- The diff of the staged changes that a commit message is written from is read with
  `--no-ext-diff` and `--no-textconv`, and blame with `--no-textconv`: the diff programs a
  repository configures are not run for them.
- Staging lines builds the new content of the index from the selected lines, the same way a
  change is staged, with the same refusals.
- An interactive rebase takes two runs of git. The first is `git rebase -i` with a sequence
  editor that copies the list out and fails, which git takes as "do not rebase": nothing is
  changed, and the list is exactly the one git would have opened. The second is the same command
  with a sequence editor that copies the changed list in. Before it, git is asked whether the
  branch is still at the commit the list was made for.
- The merge editor reads the three versions of the file from the index (`git show :1:FILE`,
  `:2:`, `:3:`), merges them by lines to know who changed what, and compares each side with the
  file as it is now to keep the three columns at the same place.
- The log is read with `git log --format` and its fields separated by NUL; lines of any other
  shape are skipped. The graph is laid out by Wye from the parents of each commit, a column per
  branch, at most 64 columns: branches beyond that are drawn in the last one.

## Limits

- Files over 4 MB have no change marks. Files git does not track yet have no marks either.
- The merge editor keeps the three columns at the same first line; it does not put every line
  beside its counterpart, and a conflict is resolved with the buttons in the file, not by
  picking lines from a side. It needs both sides in the index: a file one side deleted, or one
  already marked resolved, has none. Its marks come from Wye's own three-way merge, which
  agrees with git's except where lines repeat near a change (about 8 in 100 random texts of
  ten lines differ in where a conflict starts or ends, 1 in 100 in whether there is one); the
  file itself is always git's, unless Reset Result to Conflicts is used. Files over 4 MB are
  not followed line by line. The drawing of the sides is checked by eye; the tests check what
  each side holds and where it is scrolled.
- An interactive rebase lists what git lists: merges are left out as git leaves them out, and
  `--rebase-merges`, `--autosquash` and `--onto` are for a terminal. A comment character set
  with `core.commentChar` is not known. The path through a terminal (reword, edit, squash)
  has no automated test.
- A file over 16 MB is not searched for conflicts,
  and a region whose markers are longer than seven characters (`conflict-marker-size`) is not
  recognised.
- Hiding a server's diagnostics inside a region has no automated test: the application tests
  run without language servers. The colors of the choices and the notes are drawn, not queried;
  the tests check what each band says, which choice is under the pointer and what each marker
  line says. Whether the band's count is hidden in a narrow window is not tested.
- Unstaging lines follows staging them: within a change, the n-th line of the index goes back
  to the n-th line of the commit, and the newline at the end of the file goes with the last
  line. Lines the text gained since they were staged are in no line of the index.
- What is held back in a folder that is not trusted is what git would run without being asked:
  filters, and the same in submodules. What you ask git for runs as git runs it in a terminal:
  a commit runs the repository's hooks, a fetch or a push its credential helper and ssh command,
  a merge its merge drivers. Do not commit, pull or push in a repository whose authors you do
  not trust.
- The check costs one more run of git before every git command in a folder that is not trusted.
  It needs git 2.26 or later; with an older git the configuration cannot be listed, and git is
  not run there until the folder is trusted.
- When the project is a folder inside a repository, trusting it does not cover the
  repository's configuration above it: open the repository's own folder and trust that. The
  question does not offer to trust every project of the folder above, as the one for language
  servers does.
- The log shows at most 3,000 commits. A search is one of the four kinds, not several at once,
  and does not start an interactive rebase. The graph is drawn with characters, in
  the text's color.
- Stash Changes takes no message: git names the stash after the branch and the last commit.
- A remote branch is switched to under the name after the remote's: `origin/topic` gives
  `topic`. When two remotes have a branch of that name, or the remote's own name holds a `/`,
  git refuses and says so; switch from a terminal then.
- Merge Branch… and Rebase onto Branch… take git's defaults: no squash, no fast-forward choice,
  no `--onto`.
- The blame column is as wide as 17 characters; an author's name with wide characters (CJK)
  can push the age out of line. It is not shown without line numbers. Its drawing is checked by
  eye; the tests check what each line's cell says and which of the five ages its bar has.
- The ages of the bars cannot be set, only their colors, and the minimap does not show them.
- The message a model writes is only as good as its answer: read it. Only the staged changes
  are sent, never the files around them.
- History of Selected Lines counts lines in the last commit, and its output is a terminal's:
  it is not a review.
- Fetch, pull and push show no progress while they run, only their name, and cannot be
  stopped from Wye. A pull that stops on conflicts fails like any other: the question shows
  git's last line, and the conflicts are in the files. The application tests run them against
  a repository on the same disk; no test asks for a password.
- With several folders in the project, git looks at one repository at a time: files of the
  other folders have no change marks and their names no colors until git moves to them, and two
  panes side by side with files of two repositories mark only one. A log tab opened before git
  moved says it is of another folder; open the log again. Pull requests are those of the
  repository git looks at. The colors of the tree and of the tabs are drawn, not queried: the
  tests check the branch, the title and the Git panel's count.
- Git runs the filters that the repository's own `.git/config` defines when it reads the status.
  A cloned repository has none; a `.git` folder copied from somebody else might.
