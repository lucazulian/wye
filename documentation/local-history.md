# Local history

Wye keeps a history of every file of the project, apart from git: a revision each time a file
is saved, opened, reloaded because it changed on disk, or moved to the Trash from the file
tree. A file's revisions can be listed, compared with the text the file has now, and restored.
A file deleted from the project can be brought back from its last revision. Wye also keeps
undo across restarts: close a saved file or quit, open it again, and undo and redo work as
before.

Everything stays on the machine, in the data folder (see Where it is kept).

## Settings

```jsonc
{
    "local_history": {
        "enabled": true,      // record revisions of the project's files; default: true
        "max_age_days": 30,   // revisions, labels and kept undo older than this go:
                              // 1..3650 days; default: 30
        "max_size_mb": 512,   // then the oldest revisions go until the contents of the
                              // project's history take at most this: 1..100000 MB; default: 512
        "keep_undo": true,    // undo and redo of a file survive closing it and quitting;
                              // default: true
        "undo_max_kb": 8192   // a file whose kept history would take more than this keeps
                              // none: 16..1048576 KB; default: 8192
    }
}
```

`"local_history": false` turns both recording and kept undo off, and `true` turns both on with
the other keys at their defaults. Limits apply once each time a project is opened, in the
background.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `local-history` | | File > Local History > Show Local History…; the tab's and the file tree's context menus | Lists the revisions of the file (the active tab's, or the one chosen in the file tree), newest first |
| `local-history-restore-deleted` | | File > Local History > Restore Deleted File…; the file tree's context menu | Lists the files with a revision that are no longer in the project, to bring one back |
| `local-history-put-label` | | File > Local History > Put Label… | Asks for a label and marks this moment of the whole project with it |

All three are in the command palette too.

**The list of revisions.** Each row is a revision, named by what recorded it (`Saved`,
`Opened`, `Changed on disk`, `Reloaded from disk`, `Moved to the Trash`), with its time and
size, or a label of the project (`Label: ...`). Labels are put by hand, when a test run starts
(`Test run: ...`), and when a change an agent proposed is accepted (`Agent change accepted`,
`Agent changes accepted`). A label stands for the revision the file had at that moment.
Choosing a row asks what to do:

- **Compare with the current text** opens a [Compare](compare.md) tab with the revision at the
  left and the file as it is now at the right (its unsaved changes included). The file's side
  can be edited there. When they are the same, the status bar says so instead.
- **Restore this revision** opens the file and replaces its text with the revision's, as one
  edit: undo takes it back, and the file is saved when you save it.

**Deleted files.** The list shows the path and when its last revision was kept. Choosing one
writes that revision to its place, makes the folders above it if they are gone, and opens it.

**Undo kept across restarts.** When a file is let go (its last tab closed, the project
switched, Wye quit) and what it holds is what is on disk, its undo and redo are kept. When it
is opened again and the file still has that text, undo and redo work as before. When the file
changed on disk in the meantime, the kept undo is dropped. A file closed with its changes
discarded keeps the undo of its last save, which still matches the disk. A file that Wye
leaves with unsaved changes kept for the next start (see [Hot exit](hot-exit.md)) keeps the
undo of those changes instead, and gets it back with them.

## Where it is kept

Under the data folder (`$WYE_DATA_DIR`, else `<$WYE_CONFIG_DIR>/data`, else
`$XDG_DATA_HOME/wye`, else `~/.local/share/wye`), one folder per project:

| Path | What it holds |
| --- | --- |
| `history/<hash of the project's root>/blobs/` | The contents of every revision, stored once and named by their SHA-256 |
| `history/<hash>/files/` | One index per file: its path, then a line per revision (time, contents, size, label) |
| `history/<hash>/labels` | The project's labels, a line each |
| `history/<hash>/undo/` | The undo kept for each file |

Revisions with the same contents share them, in one file and across files. A file whose
contents are what its last revision holds adds nothing. Damaged files are not trusted: a line
of an index that does not parse is left out, contents that are not what their name says are
not shown, and a kept undo that does not read back is dropped.

Wye > Clean Up Files… removes the history of every project, kept undo included: see
[Clean up files](clean-up.md).

## Limits

- Only files inside the project folder are recorded; folders added to the project, files
  opened from elsewhere and files of a remote project are not.
- Files bigger than 8 MB are not recorded. Revisions are whole files, not differences.
- Revisions are recorded by Wye: a file changed on disk while Wye does not have it open, or
  changed by a program and then deleted before Wye saw it, has no revision of that state.
- A folder moved to the Trash is not recorded file by file; the Trash has it.
- The revision's side of a comparison cannot be edited; Restore this revision brings it back.
- A kept undo replays every edit of the file when it is opened again. It does not keep the
  cursors, and it is not kept for a guest's copy of a file shared by someone else.
