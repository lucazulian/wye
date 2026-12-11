# Review

The review shows a change as a list of cards, one card per file, in a single tab. You can
compare the working tree with the last commit, a branch with the point where it left the default
branch, one commit, or any range. Inside a changed line, the words that changed are marked. You
can mark files as reviewed, leave comments under the lines they are about, and read the change
in steps with the Guide. Marks and comments are kept between runs, outside the repository.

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
| Git > Compare Branches… (`review-compare`) | Two branches of your choice, neither of which has to be checked out (see below) |
| The action `review-open:BASE` | That base, without asking |

Review Against… offers, in order:

1. the `review.base` setting;
2. `head` and `index`;
3. the 30 most recently committed branches, local and remote;
4. the 15 latest commits, each as `REV^!`.

You can also type any base.

Compare Branches… asks twice. First the branch to review: the current branch comes first, then
the 40 most recently committed branches, local and remote. Then the branch it is compared with:
the default branch comes first. A name that is not in the list can be typed. Choosing `topic`
and then `main` opens `main...topic`. That is what `topic` changed since it parted from `main`,
which is what a pull request from `topic` into `main` shows. Changes made on `main` since then
are not in it, nor are the uncommitted edits of the working tree. Both sides are revisions, so
the review is read-only. The bar shows `topic ← main (merge base 1a2b3c4)`. To see the whole
difference between the two tips instead, type `main..topic` in Review Against….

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

The first row shows:

- the current branch, in bold. When the new side is a revision, the base you typed is shown
  instead;
- after `←`, what it is compared with, for example "the last commit", "the index",
  "main (merge base 1a2b3c4)" or "the commit 1a2b3c4";
- the lines added and removed, as `+N -M`;
- at the right, "N / M reviewed" with a progress bar.

The second row has:

- **Guide** and **Diff**: the two ways to read the change.
- **Files N**, in Diff only: shows or hides the Files column.
- **Commits N**: the number of commits the change spans. It is shown for a branch, a range or
  one commit.
- **Regenerate**, in Guide only: writes the guide again. A note next to it says how the guide
  was made.
- **Comments N**, at the right: the number of unresolved comments. A click goes to the next
  comment.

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

Between changes, a row such as "19 unchanged lines" shows the last hidden line. A click on the
row shows all the lines it hides. A click on the arrows' column at its left shows 20 lines at a
time:

- On the row above a file's first change, it shows the 20 lines just above that change.
- On the row below the last change, it shows the 20 lines just below it.
- On a row between two changes, the upper half shows 20 lines below the change above. The lower
  half shows 20 lines above the change below.

`review.context` sets how many unchanged lines show around each change from the start.

Removed lines come from the old revision. Added and unchanged lines come from the new side. Both
are drawn with the file's syntax colors and their own line numbers.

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
Comment on These Lines, Alt+Cmd+M, or `c` on a header or blank row comments on the cursor's line
or the selected lines. You can comment on added, unchanged or removed lines. A comment on removed
lines is about the old revision.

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

In Diff, the column at the left lists the files under their folders. Each file shows its count
of unresolved comments, `+N -M`, and a checkbox. At the top are "N / M reviewed" and a field for
filtering. The filter keeps the files whose path contains the text, ignoring case. A click on a
file goes to its card. A click on its checkbox marks it.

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
- Stage File;
- Revert File…;
- Collapse All Files and Expand All Files;
- Next Unreviewed File;
- Copy;
- Export Comments and Send Comments to Agent;
- Refresh.

Stage File and Revert File… work only when the new side is the working tree.

- **Stage File** saves the file if needed and runs `git add -A` on it.
- **Revert File…** asks first. It then puts the file back as it is on the old side: as staged
  for `index`, or as in the base otherwise. Your working-tree changes to it are lost. A new file
  is not reverted; move it to the Trash from the file tree instead.

### Actions

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `git-project-diff` | Ctrl+Shift+D (macOS), Alt+Ctrl+D (Linux) | Git, View: Review Changes | Review against `head` |
| `review-open:BASE` | | Git: Review Against Default Branch (`review-open:merge-base`) | Review against `BASE` |
| `review-open` | | Git: Review Against… | Ask for a base |
| `review-compare` | | Git: Compare Branches… | Ask for a branch to review, then the branch to compare it with; opens `BASE...BRANCH` |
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
| `review-list-up`, `review-list-down` | Up, Down, `k`, `j` in the list | | Move in the Files list |
| `review-list-open` | Enter in the list; Down, Enter in the filter | | Go to the selected file |
| `review-list-leave` | Escape in the list or filter | | Clear the filter or leave the column |
| `review-open-file` | Alt+Enter | Card menu: Open File | Open the file in an editor tab |
| `review-copy-path` | | Card menu | Copy the file's path |
| `review-file-history` | | Card menu | The file's git history |
| `review-stage-file` | | Card menu | Stage the file |
| `review-revert-file` | | Card menu: Revert File… | Put the file back as on the old side, after asking |

The contexts in `keymap.json` are:

- `review`: the cards. Keys not bound there fall back to `excerpts`, then to `editor`.
- `review-comment`: the comment box.
- `review-list`: the Files list.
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

A `context` outside 0 to 20 is clamped. An empty `base` keeps `"head"`. With `"comments": false`,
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
- Only the unified layout. A split, side-by-side layout is not built. Images and Markdown
  previews do not show in a review.
- The row of unchanged lines shows the last hidden line, not the enclosing function.
- The Files column does not list comments.
- The model's guide is only as good as its answer. Check its steps against the changes.
