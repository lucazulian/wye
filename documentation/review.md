# Review

The review shows a change as a list of cards, one card per file, in a single tab. You can
compare the working tree with the last commit, a branch with the point where it left the default
branch, one commit, or any range, and change either side from the top bar. The lines show in one
column or with the old and the new side by side. Inside a changed line, the words that changed
are marked. You mark each change as reviewed, and the review shows what is left to read. You
leave comments under the lines they are about and find them again in the Discussion, read the
change commit by commit, or in steps with the Guide. Marks and comments are kept between runs, outside the repository.

The review needs the project to be in a git repository. See [git.md](git.md) for the rest of
Wye's git support.

In the tables below, Cmd is Command on macOS and Control on Linux.

## Using it

### Opening a review

| How | What is compared |
| --- | --- |
| Git > Review Changes, View > Review Changes, Ctrl+Shift+D on macOS, Alt+Ctrl+D on Linux | The working tree against the last commit (`head`) |
| A file in the git panel | The same, scrolled to that file |
| Git > Review Against Default Branch | The working tree against the merge base with the default branch |
| Git > Review Against… | Asks for a base (see below) |
| Git > Compare Branches (`review-compare`) | The current branch against the default branch, without asking; either side can then be changed (see below) |
| The action `review-open:BASE` | That base, without asking |

Review Against… offers, in order:

1. the `review.base` setting;
2. `head` and `index`;
3. the 30 most recently committed branches, local and remote;
4. the 15 latest commits, each as `REV^!`.

You can also type any base.

### Comparing branches

Compare Branches opens the review most often wanted: the branch checked out, with what is not
committed yet, against the point where it left the default branch (`merge-base`). The default
branch is `review.base_branch`, or else the remote's HEAD (`origin/HEAD`), `main` or `master`.
Nothing is asked.

Either side can then be changed, or both, one after the other. The two names in the top bar are
buttons:

| Click, or menu | Action | What it asks |
| --- | --- | --- |
| The branch on the left; Git > Review Another Branch… | `review-choose-branch` | The newer side: the branch to review |
| The name after `←`; Git > Compare with Another Branch… | `review-choose-base` | The older side: what it is compared with |

Both are also in the card menu. Each opens a list:

- For the newer side: "working tree" first, which is the branch checked out with what is not
  committed, then the 40 most recently committed branches, local and remote.
- For the older side: the default branch first, then `head` and `index` when the newer side is
  the working tree, then the same branches.

The other side's own name is left out. A name that is not in the list can be typed: a tag, a
commit, any ref.

Changing one side keeps the other:

| Newer side | Older side | Base opened | Lines can be edited |
| --- | --- | --- | --- |
| working tree | `main` | `main` (the merge base with it) | Yes |
| working tree | `head` or `index` | `head`, `index` | Yes |
| `topic` | `main` | `main...topic` | No |

`main...topic` is what `topic` changed since it parted from `main`, which is what a pull request
from `topic` into `main` shows. Changes made on `main` since then are not in it. Neither branch
has to be checked out. Both sides are revisions, so the review is read-only. The bar shows
`topic ← main (merge base 1a2b3c4)`.

With `git.hosting` set, a branch that has an open pull request gets its threads, checks and
Submit Review in this review too (see
[A branch with a pull request](hosting.md#a-branch-with-a-pull-request)).

Some choices need the other side to follow:

- Choosing a branch for the newer side while the older side is the last commit, the index, or
  the parent of one commit puts the default branch on the older side (`HEAD` when the branch
  chosen is the default branch itself).
- A review opened as `A..B` keeps its two dots: it stays the whole difference between the two
  tips. To get that from the start, type `main..topic` in Review Against….
- A branch compared with itself is refused, and so is a name that is not a plain ref (one with
  `..`, blanks or `:`, or starting with `-`).

| Base | Old side | New side |
| --- | --- | --- |
| `head` | The last commit (an empty tree when nothing is committed yet) | The working tree |
| `index` | The index (what is staged) | The working tree, so you see what is not staged |
| A branch, tag or commit, such as `main` | Where HEAD and that ref parted (their merge base) | The working tree |
| `merge-base` | As above, with `review.base_branch`, or else the remote's HEAD (`origin/HEAD`), `main` or `master` | The working tree |
| `A..B` | `A` | `B` |
| `A...B` | Where `A` and `B` parted | `B` |
| `REV^!` | The first parent of `REV` | `REV` |

A base is refused if it looks like a command-line option (it starts with `-`), or if it contains
blanks, control characters, `:` or `\`.

There is one review tab. Opening another base replaces it, after saving the state of the
current one. The tab is named "Review" for `head`, and "Review: BASE" otherwise.

### The top bar

The bar has the same rows for every review; a pull request opened from Git > Pull Requests…
(see [Pull requests](hosting.md)) names itself in place of the branches.

The first row shows what is reviewed:

- for a branch or the working tree, the branch reviewed, then "since" and what it is compared
  with, for example "the last commit", "main" with "(merge base 1a2b3c4)" after it, or "its
  parent" for one commit. Both are buttons: a click chooses another branch to review, or
  something else to compare with (see [Comparing branches](#comparing-branches)). When the
  branch has a pull request, `#N` and what its checks say follow; a click lists the checks;
- for a pull request, `#N` and its title; a second row has **Open** or **Draft**, "AUTHOR wants
  to merge HEAD into BASE", the lines added and removed, and what its checks say;
- at the right, **Agent** while the agent is on (its thread about the review, see
  [Review with the agent](review-agent.md)) and, with a pull request, **Review (N)**, which
  sends the review with the N comments written here, and `⋯`, its menu.

The next row has the sections of the tab:

| Section | What it shows |
| --- | --- |
| **Review** (**Changes** for a pull request) | The changes, as cards. Its number is the changes not read yet, or the files of a pull request |
| **Commits** | The commits of what is reviewed. See [Commits](#commits) |
| **Discussion** | The comments, those open and those resolved. See [Discussion](#discussion) |

A pull request has them in the order Discussion, Changes, Commits.

With the changes shown, a last row chooses which of them:

- **Unreviewed**, **Reviewed** and **All**, each with its count of changes. A review opens on
  Unreviewed: what is marked as read leaves the list, and when nothing is left it says "All
  changes reviewed.";
- "N files", `+N −M`;
- **Show unchanged lines**, which shows every file whole, and **Hide unchanged lines**, which
  goes back to the lines around the changes. It applies with **All**.

In the Guide the last row has **Guide**, **Changes** (back to the cards) and **Regenerate**,
with a note that says how the guide was made. The Guide is opened with Git > Review Guide; the
split layout with Git > Review Side by Side or the card menu (see [Layouts](#layouts)).

### Changes, one at a time

Each change of a file has a header row above its lines:

- `@@ -A,B +C,D @@` as `git diff` writes it, then the function, type or section the lines are
  in. The row also stands for the unchanged lines hidden above it: a click on it shows them
  (see [File cards](#file-cards));
- **Revert**, when the review is of the working tree: the first click asks ("Click again to
  revert", for four seconds), the second puts the lines back as they were on the old side. It
  is an edit of the file, not saved, which undo takes back;
- **Mark as reviewed**, a checkbox, when the file has two changes or more.
  `review-toggle-change-reviewed` does the same for the change the cursor is in. A file with
  one change has the box of its card alone, which marks the file and so the change.

A change is known by its lines: when they are edited it is not reviewed any more, and the same
change is read wherever it shows, among all the changes or in one commit.

### Commits

The Commits list the commits of what is reviewed, the newest first, at most 300: those of the
branch or range, the one commit, or the last commits of the current branch when the working
tree is reviewed. Each row has the short hash, the subject, the author and how long ago.

A click, or Enter on the row chosen with Up and Down (`k`, `j`), shows that commit alone: its
changes take the place of all of them, under a row "Commit 1a2b3c4: subject". The marks are the
same ones. **Show all changes** goes back. While one commit is shown no comment is written, and
none is listed under the lines: comments are on all the changes.

Escape leaves the list for the changes.

### Discussion

The Discussion lists the comments of the review as cards: **Open** and **Resolved**, each with
its count. A card has where the comment is (`path:LINE`), the first lines it is on, who wrote
it and when, its text and its replies. A click on the card, or Enter on the one chosen with Up
and Down, shows the comment where it was made, among all the changes.

| Button | What it does |
| --- | --- |
| **Reply** | Goes to the comment among the changes and starts the answer there |
| **Resolve**, **Unresolve** | Marks it resolved, or open again |
| **Copy and resolve** | Copies where it is, its lines and what was said, as text, and resolves it |

For a pull request the Discussion starts with what the pull request says it is and its
conversation (the comments on the whole of it), and ends with a card that has what its checks
say, **Show checks**, and **Comment**, which asks for a comment and adds it to the
conversation. A comment written here and not sent yet says **Draft**. See
[Pull requests](hosting.md).

### File cards

Each file is a card with a header. The header shows:

- a fold triangle;
- the file's icon and name, in green when the file was added and in red when it was deleted;
- the old name with `→` when the file was renamed;
- the file's folder;
- `+N -M`;
- a **Reviewed** checkbox;
- a `⋯` button for the file's menu.

The header stays at the top of the view while you scroll through its card.

- A click on the header folds or unfolds the card.
- A click on the checkbox marks the file reviewed, or not. A file is reviewed when all of its
  changes are. If only some of them are, the box shows a partial mark.
- When `review.collapse_reviewed` is on, a file you mark folds. Marking it with the
  `review-toggle-reviewed` action (or `r`) also moves to the next file that is not reviewed.
- If you mark a file and its changes are then edited, it is no longer reviewed. Its header says
  **changed since reviewed**.

Binary files, files over 4 MB, and files renamed or copied without changes get a one-line note
in place of their lines. So do files whose only change is their mode.

Between changes, a row such as "19 unchanged lines" also names where the lines below it are:
the line that opens the function, type or section they are in, as the file's outline has it
(see [search.md](search.md)), such as `static int relay_next_delay(int delay) {`. When the
lines are in none, or the language has no outline, it shows the last hidden line. A click on the
row shows all the lines it hides. A click on the arrows' column at its left shows 20 lines at a
time:

- On the row above a file's first change, it shows the 20 lines just above that change.
- On the row below the last change, it shows the 20 lines just below it.
- On a row between two changes, the upper half shows 20 lines below the change above. The lower
  half shows 20 lines above the change below.

`review.context` sets how many unchanged lines show around each change from the start.

Removed lines come from the old revision. Added and unchanged lines come from the new side. Both
are drawn with the file's syntax colors and their own line numbers.

### Coverage of the changed lines

With a coverage report loaded ([Code coverage](coverage.md)), the header of a file says how
much of the change the tests ran: `changed lines: 18 of 25 covered`, counted over the lines the
change added or modified that the report speaks of. The lines that did not run are marked in
the gutter, and Run > Coverage > Next Uncovered Line goes through them, from one file to the
next. A file whose newer side is not the working tree's has no figure.

### Layouts

| Layout | What it shows |
| --- | --- |
| Unified | One column: removed lines, then the lines that replaced them |
| Split | Two columns: the old side on the left, the new side on the right, each line beside the one it replaced |

**Unified** and **Split** in the second row of the bar choose one, as do Git > Review Side by
Side (`review-toggle-layout`) and Unified Layout and Split Layout in the card menu. A review
starts in the layout `review.layout` names.

In the split layout:

- Removed lines are on the left and added lines on the right, paired by their position in the
  change, with the changed words marked on both. A side with fewer lines has blank rows, so the
  two sides stay level. Unchanged lines show on both.
- File headers, "N unchanged lines" rows, notes and comments run across both columns.
- The right column is the review as in the unified layout: the cursor is there, and so are
  typing, selections and find. The left column is for reading: it scrolls with the right one,
  and has no cursor of its own.
- A `+` appears in the gutter of the left column too. On a removed line it starts a comment on
  that line as it was; dragged over several lines, on those lines as they were. With the
  keyboard, F7 also stops on the blank rows beside lines that were
  only removed, and `c` there comments on the removed line.
- Lines are not wrapped, whatever `soft_wrap` says: a wrapped line would put the two sides out
  of step.
- A tab narrower than 560 points shows the unified layout until it is wide enough again, and
  the status bar says so when Split is chosen there. The Guide is always unified.

### Words changed inside a line

When `review.word_diff` is on, a removed line and the added line that replaced it show the words
that changed, in the theme colors `diff_word_added` and `diff_word_removed` (see
[themes.md](themes.md)). Lines are paired by their position in the change: the first removed
line with the first added line, and so on.

A word is a run of letters, digits and `_`. A run of blanks counts as one, and any other
character counts on its own. Words are not marked when:

- a line has no partner, for example an added line beyond the number of removed ones;
- either line is longer than 2000 bytes or has more than 256 words;
- fewer than a third of the words stayed the same. Marking words would only hide that the whole
  line changed.

### Editing through the review

When the new side is the working tree (`head`, `index`, a branch or `merge-base`), its lines are
the open file itself. You can type in them, and save with Cmd+S as usual. The cards follow the
edit about a quarter of a second later.

Removed lines, and every line of a review whose new side is a revision (`A..B`, `A...B`,
`REV^!`), are read-only. Typing there says so in the status bar. An edit cannot cross from one
file into another.

Saving, committing, or a file changing on disk lists the files again.

### Comments

Hover over the gutter of a line and a `+` appears. Clicking it starts a comment on that line.
Dragging it up or down selects the lines it passes over, and the comment on all of them starts
when you let go. Comment on These Lines, Alt+Cmd+M, or `c` on a header or blank row comments on
the cursor's line or the selected lines. You can comment on added, unchanged or removed lines. A
comment on removed lines is about the old revision.

A comment is on the lines of one side. When the lines it covers start or end on a removed line:

- with only removed and unchanged lines, it is on the old revision's lines, as they were;
- with added lines too, it is on the new side's lines inside the selection. Removed lines at its
  ends are left out.

The comment box opens under the lines:

| Key or button | What it does |
| --- | --- |
| Enter | A new line in the comment |
| Cmd+Enter, **Comment** | Save it |
| Escape, **Cancel** | Drop it |

Each comment shows its author (git's `user.name`), its text and its replies. It has three
buttons:

- **Delete** removes it.
- **Reply** opens a box for a reply.
- **Resolve** marks it resolved. On a resolved comment the button is **Reopen**.

On each line, resolved comments fold into one row, such as "2 resolved comments from Ada and
Bob". A click on that row opens them.

A comment remembers its lines and their text. If the file changed before the review opens again,
the comment goes back to where that text is now. While the review is open, a comment moves with
edits. If its lines are no longer shown in the review, it is listed at the end of its file's card,
under "Comments on lines this review no longer shows:".

### Exporting comments and sending them to the agent

- **Git > Export Review Comments** (or Export Comments in a card's menu) writes every comment as
  a Markdown checklist. Each item gives the file and lines, the author, the text and the replies.
  Resolved comments are checked. The list opens in a tab named `Review Comments.md` and is also
  copied to the clipboard.
- **The agent** explains the change or the lines selected, and proposes comments you accept,
  discuss or dismiss: see [Review with the agent](review-agent.md).
- **Git > Send Review Comments to Agent** attaches the unresolved comments, in the same form, to
  the agent's next message. It also opens the agent panel. See [ai-agent.md](ai-agent.md).

Both need at least one comment.

### The Guide

The Guide presents the change as a sequence of steps. Each step has a title, a short text, and
only its own changes. The left column holds each step's text, beside its cards:

- a counter such as "01 / 07";
- a **Reviewed** checkbox;
- the step's files.

The step's text stays in view while its cards scroll. Clicking a file goes to its card. Clicking
the checkbox marks every change of the step reviewed, or not.

The Guide and the Diff share one state. A step is reviewed when all of its changes are, and a
file when all of its changes are, whichever view they were marked in. In the Guide, an
"unchanged lines" row whose lines hold changes of another step does not unfold. It says
"N lines, with changes of another step".

There are two ways to make the guide:

- **By folder**: one step per folder, in the order of the files. This is what you get when
  `review.guide` is off, or when no model is set up.
- **By the model**: with `"guide": true`, the model of the `"ai"` settings writes the steps (see
  [ai-agent.md](ai-agent.md)). The steps are grouped by folder until it answers. The model sees
  the changes up to about 60 KB. Changes beyond that are named only with their line counts.
  Changes the model leaves out go into a last step, "Other changes". If the answer does not
  fit, Wye keeps the folder steps and the note says why.

The guide is kept with the review and used again while the diff stays the same. **Regenerate**
makes it again.

### The Files column

With the changes shown, the column at the left lists under their folders the files that have a
change the bar's choice shows. Each file has a letter for what happened to it (`A` added, `M`
modified, `D` deleted, `R` renamed), its name, its count of unresolved comments, and a mark
when all of it is read. At the top is a field for
filtering. The filter keeps the files whose path contains the text, ignoring case. A click on a
file goes to its card. A name too long for the column ends with
`…`; the card shows it whole. The list has a scroll bar, shown as `scrollbar.show` says (see
[settings.md](settings.md)).

`review-focus-files` puts the keyboard in the filter field:

| Key | Where | What it does |
| --- | --- | --- |
| Down, Enter | Filter field | Go to the first file that matches |
| Escape | Filter field | Clear the filter; when it is empty, leave the column |
| Up, Down, `k`, `j` | List | Previous file, next file |
| Enter | List | Go to the file's card |
| Space | List | Mark the file of the chosen row reviewed, or not; the view stays where it is |
| Escape | List | Leave the column |

The column, and the Guide's column, are hidden when the tab is narrower than 500 points.

### Keys in the cards

| Key | What it does |
| --- | --- |
| F7, Shift+F7 | Next change, previous change |
| Alt+Down, Alt+Up | Next file, previous file |
| Alt+Enter | Open the file at the cursor's line |
| Alt+Cmd+M | Comment on the cursor's line or the selection |
| `n`, `p` (on a header or blank row) | Next file, previous file |
| `r` (on a header or blank row) | Mark the file reviewed, or not |
| `c` (on a header or blank row) | Comment |

Every other key works as in any group of excerpts (see [search.md](search.md)), and then as in
the editor.

### The card menu

Right-click a card, or click `⋯` on its header. The menu has:

- Comment on These Lines;
- Mark File Reviewed;
- Fold File;
- Open File;
- Copy Path;
- File History;
- Preview File, for a Markdown file, a picture, an SVG or a PDF (see below);
- Stage File;
- Revert File…;
- Collapse All Files and Expand All Files;
- Review Another Branch… and Compare with Another Branch…;
- Unified Layout and Split Layout;
- Next Unreviewed File;
- Copy;
- Export Comments and Send Comments to Agent;
- Refresh.

Stage File and Revert File… work only when the new side is the working tree.

- **Stage File** saves the file if needed and runs `git add -A` on it.
- **Revert File…** asks first. It then puts the file back as it is on the old side: as staged
  for `index`, or as in the base otherwise. Your working-tree changes to it are lost. A new file
  is not reverted; move it to the Trash from the file tree instead.

### Previewing a file

Preview File (`review-preview-file`) shows the file under the cursor as it reads rather than as
text, in a tab of its own: a Markdown file rendered, a picture, an SVG drawn, or a PDF. It is
the side the cursor is on: the newer one, or the older one on a removed line. A deleted file
shows its older side, an added one its newer.

The working tree's file is shown where it is. A revision of a Markdown file is the review's own
copy of it. A picture, an SVG or a PDF of a revision is copied out of git under the data folder
(`review-preview/` in the data folder, see [settings.md](settings.md)), into a folder named by its
content, and opened from there; the project is not touched.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `git-project-diff` | Ctrl+Shift+D (macOS), Alt+Ctrl+D (Linux) | Git, View: Review Changes | Review against `head` |
| `review-open:BASE` | | Git: Review Against Default Branch (`review-open:merge-base`) | Review against `BASE` |
| `review-open` | | Git: Review Against… | Ask for a base |
| `review-compare` | | Git: Compare Branches | Review the current branch against the default branch (`merge-base`) |
| `review-choose-branch` | | Git: Review Another Branch…; card menu; the branch in the bar | Choose the newer side of the open review |
| `review-choose-base` | | Git: Compare with Another Branch…; card menu; the name after `←` in the bar | Choose the older side of the open review |
| `review-section-changes`, `review-section-commits`, `review-section-discussion` | | Git: Review: Changes, Commits, Discussion; card menu; the bar | Show that section |
| `review-filter-unreviewed`, `review-filter-reviewed`, `review-filter-all` | | Git: Review: Unreviewed Changes, Reviewed Changes, All Changes; card menu; the bar | Choose which changes are shown |
| `review-toggle-unchanged` | | Git: Review: Show Unchanged Lines; card menu; the bar | Show every unchanged line, or only those around the changes |
| `review-toggle-change-reviewed` | | Card menu: Mark Change Reviewed; **Mark as reviewed** on the change | Mark the change the cursor is in reviewed, or not |
| `review-layout-unified`, `review-layout-split` | | Card menu: Unified Layout, Split Layout | Choose the layout |
| `review-toggle-layout` | | Git: Review Side by Side | Switch between the two layouts |
| `review-refresh` | | Card menu | List the files again |
| `review-next-file`, `review-previous-file` | Alt+Down, Alt+Up | | Next or previous card |
| `review-next-unreviewed` | | Git; card menu | Next file not reviewed |
| `review-toggle-reviewed` | Space in the Files list | Card menu: Mark File Reviewed | Mark the file reviewed, or not |
| `review-toggle-file` | | Card menu: Fold File | Fold or unfold the card |
| `review-collapse-all`, `review-expand-all` | | Card menu | Fold or unfold every card |
| `review-next-change`, `review-previous-change` | F7, Shift+F7 | | Next or previous change |
| `review-comment` | Alt+Cmd+M | Card menu: Comment on These Lines | Start a comment |
| `review-comment-save` | Cmd+Enter in a comment | | Save the comment |
| `review-comment-cancel` | Escape in a comment | | Drop it |
| `review-next-comment` | | Card menu: Next Comment | Go to the next comment |
| `review-comment-reply` | | Card menu: Reply to Comment | Reply to the comment the cursor is on |
| `review-comment-resolve` | | Card menu: Resolve or Reopen Comment | Resolve the comment the cursor is on, or open it again |
| `review-comment-delete` | | Card menu: Delete Comment | Delete the comment the cursor is on |
| `review-show-hidden` | | Card menu: Show What Is Folded Here | With the cursor on "N unchanged lines" or "N resolved comments": show them |
| `review-toggle-step-reviewed` | | Card menu: Mark Step Reviewed | In the guide: mark the step the cursor is in, or unmark it |
| `review-export-comments` | | Git; card menu | Comments as a Markdown checklist, in a tab and on the clipboard |
| `review-send-comments` | | Git; card menu | Unresolved comments to the agent |
| `review-guide`, `review-diff` | | Git: Review Guide | Switch to the Guide or the Diff |
| `review-regenerate-guide` | | | Make the guide again |
| `review-next-step`, `review-previous-step` | | | Next or previous step of the Guide |
| `review-toggle-files` | | | Show or hide the Files column |
| `review-focus-files` | | | Go to the Files filter |
| `review-list-up`, `review-list-down` | Up, Down, `k`, `j` in the list | | Move in the Files list, the Commits or the Discussion |
| `review-list-open` | Enter in the list; Down, Enter in the filter | | Go to the selected file; show the commit alone; show the comment |
| `review-list-leave` | Escape in the list or filter | | Clear the filter or leave the column; leave the Commits or the Discussion for the changes |
| `review-open-file` | Alt+Enter | Card menu: Open File | Open the file in an editor tab |
| `review-copy-path` | | Card menu | Copy the file's path |
| `review-file-history` | | Card menu | The file's git history |
| `review-preview-file` | | Card menu | The file rendered: Markdown, a picture, an SVG or a PDF, on the side the cursor is on |
| `review-stage-file` | | Card menu | Stage the file |
| `review-revert-file` | | Card menu: Revert File… | Put the file back as on the old side, after asking |

The contexts in `keymap.json` are:

- `review`: the cards. Keys not bound there fall back to `excerpts`, then to `editor`.
- `review-comment`: the comment box.
- `review-list`: the Files list, the Commits and the Discussion.
- `review-filter`: its filter field.

See [keymap.md](keymap.md).

## Settings

```jsonc
{
    "review": {
        "base": "head",             // first in Review Against…: "head", "index",
                                    // "merge-base", a ref, "A..B", "A...B" or "REV^!";
                                    // default: "head"
        "base_branch": "main",      // what "merge-base" compares with;
                                    // default: "" (origin/HEAD, else main, else master)
        "context": 3,               // unchanged lines around a change, 0 to 20; default: 3
        "layout": "unified",        // "unified": one column; "split": the old side and the
                                    // new side by side; default: "unified"
        "word_diff": true,          // mark the words changed inside a line; default: true
        "ignore_whitespace": false, // compare with blanks ignored, in the list of files
                                    // (git diff -w) and in the changes; default: false
        "collapse_reviewed": true,  // a file marked reviewed folds; default: true
        "file_list": true,          // the Files column is shown when a review opens;
                                    // default: true
        "comments": true,           // comments under the lines; default: true
        "guide": false,             // the Guide's steps written by the model of "ai";
                                    // otherwise one step per folder; default: false
    },
    "theme_overrides": {
        "colors": {
            "diff_word_added": "#2ea04859",   // wye-dark; wye-light: "#2a9d4a4d"
            "diff_word_removed": "#78081bcc", // wye-dark; wye-light: "#d03a3a4d"
        },
    },
}
```

A `context` outside 0 to 20 is clamped. An empty `base` keeps `"head"`. A `layout` that is
neither name keeps the one it had. With `"comments": false`,
comments are neither shown nor started. Any comments already saved stay saved.

## How it works

- **Where state is kept.** Each repository and base has one file,
  `<data folder>/review/<hash>.json`. It holds which changes were marked reviewed, which files were once marked, the comments with
  their replies, and the last guide. The data folder is the first of these that applies:
  1. `$WYE_DATA_DIR`;
  2. `$WYE_CONFIG_DIR/data`;
  3. `$XDG_DATA_HOME/wye`;
  4. `~/.local/share/wye`.

  Nothing is written into the repository.
- **One state per base.** The state of a review is keyed by the base as written. So `main` and
  `merge-base` have separate states, even when they compare the same commits.
- **Marks follow the content.** A change is identified by its file and the text of its old and
  new lines. If a change is edited, it counts as a new change and is no longer reviewed. When a
  review opens, marks of changes that no longer exist are dropped.
- **A damaged state file** is ignored as a whole, and the review starts anew. The status bar says
  so.
- **Listing** runs `git diff --name-status` and `--numstat` in the background. When the new side
  is the working tree, untracked files are listed as added. Revisions are read with `git
  cat-file`.

## Limits

- At most 300 files are shown. The status bar says how many were left out. Files over 4 MB and
  binary files are listed with a note, without their content.
- One review tab at a time.
- In the split layout the left column has no cursor: no selection, copy or find there, and a
  comment on a removed line that has a new line beside it is started with the mouse (the `+`
  in the left gutter), or in the unified layout. Long lines are cut at the column's edge
  rather than wrapped; the two columns scroll sideways separately. The Guide has no split
  layout.
- Pictures and rendered Markdown are not drawn inside the cards: Preview File shows them in a
  tab of their own, one side at a time. Two versions of a picture are not shown side by side.
- The copies Preview File makes under the data folder are not removed.
- The threads of a pull request on lines no longer in the diff are not shown (see
  [Pull requests](hosting.md#limits)).
- The row of unchanged lines names the enclosing function only for languages that have an
  outline, and only once the file's syntax is parsed; until then it shows the last hidden line.
- Changing a side from the bar lists 40 branches; other refs are typed. The state of a review
  (marks, comments) belongs to its base as written, so `main` and `main...topic` do not share
  it.
- The drawing of the two columns is checked by an application test of which line is beside
  which (`tests/app/review/split-layout-lines-up.wye`) and by looking at a screenshot; no test
  compares images.
- The Files column does not list comments; the Discussion does.
- With **Unreviewed** or **Reviewed** chosen, comments on changes the choice hides are not
  under the lines, and `review-next-comment` does not stop on them: choose **All**, or go
  from the Discussion. **Show unchanged lines** applies with **All**.
- One commit shown alone has no comments and takes none. Its marks are those of the review,
  shared through the lines of each change: a commit that changes lines again that a later
  commit of the review also changes has changes of its own, marked on their own.
- The Commits list at most 300 commits and cannot be searched. A commit's message is not
  shown past its subject.
- The Discussion shows Markdown as it is written. A reply and a new comment are written among
  the changes, not in the Discussion.
- There is no button for the Guide or for the split layout in the bar: both are in the Git
  menu, the card menu and the palette.
- The pages (Commits, Discussion), the bar and the headers of the changes are drawn by code no
  headless test reaches: they are checked by the application tests of `tests/app/review` and
  `tests/app/hosting`, through what a click on them does, and by looking at screenshots.
- A comment is on one side: lines selected from a removed line into added ones leave the
  removed lines out (see [Comments](#comments)). A drag along the gutter that ends on a header,
  a comment or a row of hidden lines starts no comment.
- The model's guide is only as good as its answer. Check its steps against the changes.
