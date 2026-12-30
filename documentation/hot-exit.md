# Hot exit

Wye quits without asking about unsaved changes, and has them back at the next start. The text
of every file with unsaved changes, and of every untitled tab that holds text, is kept on disk
beside the session. When the project is opened again each of them is in its tab, marked as
changed, with its cursor, its scroll position and its place among the tabs. The files
themselves are not touched: nothing is saved for you.

The texts are also written a moment after you type, not only when Wye is left. If Wye is
killed, or the machine goes down, the next start has what was typed up to about two seconds
before.

## Using it

There is nothing to do. With `"hot_exit": true`, the default:

| When | What happens |
| --- | --- |
| Quit (Cmd+Q, Wye > Quit Wye) | Wye ends at once; the unsaved texts are kept |
| The last window of a project is closed | The same, for that project |
| Another folder is opened in the window | The same: the texts are there when the first folder is opened again |
| Wye starts, or the folder is opened | Every kept text comes back in a tab |
| A file is saved (Cmd+S, Save All, autosave) | Its kept text is removed |
| A tab with unsaved changes is closed | Wye asks, as always: save, discard, or cancel. Discarding removes the kept text |
| A window is closed while its project has another | Wye asks about unsaved files whose last view closes with that window, including files edited only through search results or other excerpts |

What comes back with a text:

- **A file.** The file is read from disk, then given its unsaved text. Its undo comes back
  step by step when [local history](local-history.md) keeps undo (`local_history.keep_undo`,
  on by default) and the file is inside the project; otherwise one undo gives the file as it
  is on disk. It is still written in the [encoding](encodings.md) it had, also one chosen
  with Reopen with Encoding that its bytes do not tell.
- **An untitled tab.** Its text, the language chosen for it with View > Change Language… and
  the encoding chosen for it with Save with Encoding.
- **A file that changed on disk meanwhile.** The unsaved text comes back and the tab is
  yellow, as for a file that changed under your changes while Wye was open: the next save
  asks whether to overwrite the file, reload it, or cancel (see
  [Editing](editing.md#files-changed-on-disk)).
- **A file that was deleted meanwhile.** It comes back as a tab on its path with the unsaved
  text; saving writes the file again.
- **A file that had no tab.** One changed through search results or another tab of excerpts
  gets a tab of its own, after the tabs the session had.

Quit still asks in three cases, about the files concerned only: a text longer than 32 MB, a
file still being read in the background, and a text that could not be written to disk (the
status bar says so when it happens: `unsaved changes cannot be kept for the next start`).

A kept text that cannot be read back is not thrown away. It is renamed to end in `.damaged`,
and the status bar says where it is: `the unsaved text of PATH could not be read: it is kept
as …`. An untitled tab whose text is gone does not come back, and the status bar says that
too.

### When nothing is kept

Hot exit needs a session to come back to. With `--no-session` on the command line, or with
`"restore_session": false`, no start would bring a text back, so nothing is kept and Quit asks
about unsaved changes as it does with `"hot_exit": false`: save all, quit without saving, or
cancel.

Turning `hot_exit` off does not throw away what was kept before: at the next start those
texts come back once, their files are removed, and from then on leaving asks.

### Where the texts are

Each project has a folder beside its session, in the configuration folder (see
[Settings](settings.md)):

```
<configuration folder>/sessions/<hash of the project's folder>.json      the session
<configuration folder>/sessions/<hash of the project's folder>.unsaved/  the kept texts
    f-<SHA-256 of the file's path>    the unsaved text of a file
    u-<number>                        the text of an untitled tab
    u-<number>.damaged                one that could not be read, set aside
    <name>.pending-<number>           a text being written, not yet in its place
```

A text is written beside its place, as `NAME.pending-N`, on a background thread, and moved
into place only if, when the write ends, it is still the latest the document asked for and the
document has not been saved, closed or renamed meanwhile; otherwise it is removed. So a write
that ends late never replaces or removes a newer text. The `.pending-` files a crash left are
removed at the next start.

A kept text is one line of JSON, then the text as the editor holds it (UTF-8, `\n` line
endings):

```
{"wye_unsaved":1,"path":"/work/app/main.c","on_disk":true,"disk_size":"812",
 "disk_mtime_ns":"1765400000123456789","language":"","encoding":"utf-8","bom":false,
 "bytes":845}
#include <stdio.h>
...
```

`path` is empty for an untitled tab. `on_disk`, `disk_size` and `disk_mtime_ns` say what the
file was on disk when the text was last read from it or written to it, which is how a file
changed meanwhile is told. `encoding` and `bom` are what the text is written in when it is
saved, with a byte order mark or not. `bytes` is the length of the text: a file cut short is refused.
Each file is written to a temporary name and renamed, so a kept text is never half written.
The session lists the untitled tabs by their numbers, to put them back in their panes.

## Settings

```jsonc
{
    "hot_exit": true    // quit without asking, and bring unsaved changes and untitled tabs
                        // back at the next start: true or false; default: true
}
```

Related: `restore_session` (see [Projects and files](projects-and-files.md)), without which
nothing is kept, and `local_history.keep_undo` (see [Local history](local-history.md)), which
brings the undo of the unsaved changes back as well.

## Limits

- An untitled tab with no text is not kept: an empty tab does not come back.
- A text longer than 32 MB is not kept, nor is a file whose path is not valid UTF-8. Quit
  asks about those.
- A file's copy on a guest of a shared project, and the files of a remote project, are not
  kept: they are the host's, which saves them. The `--demo-peer` tab is not kept either.
  `wye-host` keeps a text here itself when it ends and cannot save a file, or would write over
  a change on disk: on its machine, for the Wye that next opens the folder there (see
  [Collaboration](collaboration.md#a-file-changed-on-disk)).
- Closing a window while its project has another window still asks: hot exit covers leaving
  a project, not closing one of its windows.
- Only the text, the cursor, the scroll position, soft wrap and the pinned mark come back.
  Selections, folds and several cursors do not. A language chosen by hand comes back for an
  untitled tab only: a file takes the language of its name.
- Step-by-step undo comes back only after a quit, for files inside the project, with
  `local_history.keep_undo` on and a history within `local_history.undo_max_kb`. After a
  crash, and for untitled tabs and files outside the project, there is one undo step for a
  file (to the text on disk) and none for an untitled tab.
- After a crash the text is as it was up to two seconds before, and a tab opened in the last
  30 seconds may come back after the others rather than in its place: the session is written
  every 30 seconds, and when a text is first kept.
- The texts are plain files in the configuration folder, readable by whoever can read it.
  They are not encrypted.
- A text kept by a run with a session is still there after runs without one (`--no-session`).
  If the file was changed and saved in such a run, the old unsaved text comes back at the
  next start with a session, on a yellow tab: saving asks before it overwrites anything.
- Two windows with no folder share one place for their untitled tabs: after a restart they
  all come back in the first of them.
- A write that ends after the document was saved, renamed with Save As, or closed and opened
  again is dropped; the text kept for the document then is the newer one, or none.
- Quitting waits for a text that is being written, and for whatever else the thread pool is
  doing, before it writes the last texts. That is the wait Wye already had when closing.
- Checked by unit tests, property tests, a fuzz target (`fuzz_hot_exit`) and a mutation run
  of `src/workspace/hot_exit.c`, by application tests (`tests/app/hot-exit/`) with the test's
  clock, and by `make smoke-hot-exit`, which kills a real Wye with SIGKILL and starts it
  again; all on hidden windows. A machine losing power, a full disk, and the question at Quit
  for a text over 32 MB were not tried.
