# Updates

Wye is published on GitHub, as releases and as its source. It can say when there is something
newer than the build that runs: a release, or commits of the `main` branch. It only says so.
Nothing is downloaded and nothing is installed: a release is taken from its page, and a build
from source is brought up to date with git.

![A newer release: the item of the status bar and its card](screenshots/update.png)

## What is asked, and when

`"updates.channel"` chooses what is looked for.

| Channel | What is asked of the hosting service | What counts as newer |
| --- | --- | --- |
| `stable` (the default) | The latest release of the repository: `GET …/releases/latest` | A release whose version is higher than this build's. Drafts and prereleases never are |
| `unstable` | The commits of `main` that the commit this build was made from lacks: `GET …/compare/COMMIT...main` | One commit or more |
| `off` | Nothing | Nothing |

The question is asked once when Wye starts and once a day while it runs, in the background,
once for the process whatever the number of its windows. A change of the channel asks again.
A question that fails says nothing and waits for the next one.

The request goes to `api.github.com`, without a token and without anything about you or your
projects. On the unstable channel its address holds the commit the build was made from. This
is the one request Wye makes that nobody asked for: `"channel": "off"` stops it.

A window nobody sees never asks by itself: a run with `--hidden`, `--script`, `--test`,
`--screenshot` or `--bench`. There only Check for Updates asks.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `check-for-updates` | | Wye > Check for Updates… | Asks now, and says in the status bar what came of it; opens the card when there is something newer |
| `toggle-update` | | A click on the status bar's item | Shows or hides the card of what was found |
| `update-view` | | The card's View Release or View Changes | Opens the release's page, or the comparison of the commits, in the browser |
| `update-copy-command` | | The card's Copy Update Command | Unstable channel: copies `git pull && make release` |
| `update-skip` | | The card's Skip This Version or Skip These Commits | Takes what was found out of the status bar; the next release, or the next commit, is shown again |

When there is something newer, the status bar has an item in green left of the branch:
`Update: Wye 0.9.6`, or `Update: 14 commits`. While there is nothing newer there is no item.

A click on it opens a card above it. The card has the title (`Wye 0.9.6 is available`,
`14 new commits on main`), what you have, and up to four lines: the first items of the lists
in the release's notes, or the newest commits with their short names, newest first. A last
line counts the rest. Escape or a click elsewhere closes the card.

What was skipped is kept in `updates.json` in the configuration folder, so it stays skipped
when Wye starts again. Check for Updates still opens the card for it.

## Settings

```jsonc
{
    "updates": {
        "channel": "stable", // what is looked for: "stable" (releases), "unstable" (commits
                             // of main) or "off" (nothing is asked); default: "stable"
        "api": ""            // the repository asked, as its address in the hosting service's
                             // API, such as "https://api.github.com/repos/you/wye" for a
                             // fork with releases of its own; https, or http on this
                             // machine; "" is Wye's own; default: ""
    }
}
```

A channel that is not one of the three words, and an address that is not https (or http to
`127.0.0.1` or `localhost`), leave the previous value.

## Limits

- Nothing is downloaded, installed or restarted. View Release opens a page.
- The unstable channel needs a build that knows its commit, made in a git checkout, and a
  commit the repository has. A build from an archive of the source, and a commit that was
  never pushed, find nothing: Check for Updates says why. Changes not committed are not
  looked at.
- The unstable channel lists the commits the service lists, 250 at most; the count is the
  service's. An answer over 8 MB is not read, which a very large comparison can be.
- Versions are numbers with dots, four at most (`0.9.6`, `v1.2.3.4`). A release tagged
  otherwise is not understood, and is treated as a failed check.
- Only lists (`- item`, `* item`) of a release's notes are shown, without their Markdown.
- GitHub answers 60 requests an hour for one address without a token. Behind an address
  many people share, a check can fail for that reason.
- There is no key by default, and no notification other than the item of the status bar.
- What a machine has checked: the answers read (unit, property and mutation tests, a fuzz
  target), and Check for Updates, the item, the card and its buttons against a scripted
  service (application tests in `tests/app/updates/`). What it has not: the check Wye makes
  by itself at start and once a day, which a hidden window never makes, and a request to the
  real `api.github.com`. Both still need a person.
