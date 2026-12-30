# Clean up files

Wye writes files for itself: logs, local history, downloaded language servers and models. This
says how much of the disk the ones it can do without take, warns when that is over a limit, and
removes them.

![The About panel, with the size of the files over the limit and the Clean Up button](screenshots/about.png)

## Use

| Action | Key | Menu | What it does |
| --- | --- | --- | --- |
| `clean-up-files` | | Wye > Clean Up Files… | Measures the files and opens the list of what can be removed |
| `about` | | Wye > About Wye | Shows the total, beside the button Clean Up… that opens the same list |

The first row of the list, Everything below, removes all of them; each other row removes one kind.
Every row has its size, and a kind that takes nothing has no row. Enter or a click removes at once
and for good, not to the Trash; Escape removes nothing. The status bar then says how much was
removed and how much stays because it is in use.

| Row | What it removes |
| --- | --- |
| Recent projects | `recent.json`: the list of File > Open Recent |
| Logs and reports | `logs/`, and the hang and crash reports of `diagnostics/` |
| Local history | `history/`: earlier versions of files, and undo kept across restarts, of every project. They cannot be brought back. See [Local history](local-history.md) |
| Downloads | Language servers and external agents (`servers/`), and the programs and models of [edit predictions](edit-predictions.md) and [voice input](voice-input.md). Wye downloads them again when it needs them, where the settings let it |

The first two are in the configuration folder, except the reports; the rest is in the data folder
(see [Settings](settings.md#where-settings-live)).

A download is kept while it is in use: a program of yours was started from it or was given it, as
a model is, or it is being downloaded. To remove it, close what uses it and clean up again.

Nothing else is ever removed: settings and keys, trusted folders, sessions and unsaved texts,
breakpoints, agent threads with their worktrees and browsers, sign-ins, reviews, dictionaries,
themes, extensions.

## The warning

The files are measured in the background when Wye starts, when the About panel or the list opens,
and after a clean up. When they are found over the limit, the status bar says so once, and the
About panel shows the size in the color of warnings for as long as they are.

## Settings

```jsonc
{
    "storage": {
        "limit_mb": 50 // files that can be cleaned up taking more MB than this are warned about:
                       // 0.001..1000000 (clamped), 0 for no warning; default: 50
    }
}
```

An MB is 1024 * 1024 bytes. Language servers and models count, and one of them can be over 50 MB
by itself: raise the limit if you keep them.

## Limits

- The limit only warns: nothing is removed by itself. Local history has limits of its own that
  are applied (`local_history.max_size_mb` and `max_age_days`).
- The files are not measured again while Wye runs, but for the moments above.
- A language server or an agent is one item with all its versions: while one version runs, the
  older ones stay too.
- A log a running language server is writing is removed; the server writes to it again only from
  its next start.
- Files of a few moments in the system's temporary folder are not counted: they are removed by
  what made them.
- What a program uses is known from its command line. One that opened a download without naming it
  there is not seen.
- Tested with unit and property tests, and application tests of the panel and the list
  (`tests/app/storage/`). The drawing of the panel is covered by no headless test, and mutation
  testing does not reach the half of the search for running programs that is Linux's.
