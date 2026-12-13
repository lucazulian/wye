# Pull requests

Wye can read the pull requests of the service your repository is hosted on, open one in the
[review](review.md), and send back what you did there: files marked as viewed, replies, resolved
threads and the review itself. It also lists the checks of a commit and shows the log of one
that failed. GitHub, and GitHub Enterprise installations, are the one service supported.

It works through the GitHub command-line program, `gh`: once you have signed in with it, Wye
asks it for the token. A service is asked only for a repository whose remote `origin` is on it,
and only when you use a command of this page or open a review of a branch, which looks for the
branch's pull request. With `git.hosting` set to `"none"`, every command on this page says
which setting is missing and sends nothing.

## Setting it up

```jsonc
{
    "git": {
        "hosting": "github", // "github" (default) or "none": nothing is asked of any service
        "hosting_api": ""    // the API of an installation of your own, for example
                             // "https://github.example.com/api/v3"; default "" (the API of the
                             // host of the remote: api.github.com for github.com)
    }
}
```

- **Which repository**: the remote `origin`, as `git config --get remote.origin.url` prints it.
  `https://host/owner/repo`, `git@host:owner/repo` and `ssh://git@host/owner/repo` are
  understood, with or without `.git`.
- **The token**: `GH_TOKEN`, then `GITHUB_TOKEN`, from the environment; without either, the
  answer of `gh auth token` (the GitHub command-line program, if it is installed and signed
  in). Wye never writes the token anywhere. It is sent only over https, or over plain http to
  `127.0.0.1` and `localhost` (the tests), and `hosting_api` refuses any other address.
- A token needs read access to pull requests and checks, and write access to pull requests to
  send reviews, replies and viewed marks.

### Signing in

When a command of this page finds no token, a list titled "Connect with the GitHub CLI" shows
the command to run in a terminal:

```sh
gh auth login --hostname github.com --scopes repo,read:org
```

(with the host of your remote in place of `github.com`). Its answers:

| Answer | What it does |
| --- | --- |
| Cancel | Nothing |
| Connect with GitHub CLI | Asks for the pull requests again, once you have signed in; if there is still no token the list comes back as "Could not connect: …" with the reason |
| Run gh auth login in a terminal | Opens a terminal tab of Wye running the command |
| Copy the command | Puts the command on the clipboard |

Wye never asks for a password or a token itself. A review that only looks for the pull request
of its branch does not show the list: it stays a review of the branch.

## Opening a pull request

Git > Pull Requests… (`hosting-pull-requests`) lists the open pull requests: first those a
review is asked of you, then yours, then the others. Each row has its number and title, its
author, its branch and the branch it goes into, and when it was last updated; drafts say so.
Typing filters the list.

Enter opens the chosen one in the review tab, titled `Review: #15 Its title`:

- Its commits are taken from the repository when they are already there, else fetched with
  `git fetch origin refs/pull/N/head`. Nothing is checked out: the working tree stays as it is.
- It is compared with its base branch as `origin/BASE...HEAD`, what the pull request changed
  since it parted from its base: the same diff the service shows. When there is no
  `origin/BASE`, a local branch `BASE` is used.
- The files the service has as viewed by you are marked as read.
- The service's review threads are shown under their lines, with their replies, as the
  review's own comments are. Resolved threads are folded into one row, as here.
- The bar names the pull request's branch as the newer side, and its base as the older.
- The top bar shows the number and title, **Open** or **Draft**, "AUTHOR wants to merge HEAD
  into BASE", and what the checks say, which a click lists. At its right are **Review (N)**,
  which submits the review with the N comments written here, and `⋯`: Refresh, Copy GitHub
  link, Open on GitHub and Checks… (`hosting-pull-menu`).
- The tab has three sections, **Discussion**, **Changes** and **Commits**, as every review has
  (see [The top bar](review.md#the-top-bar)). The Discussion starts with the pull request's
  description and its conversation, lists the threads, open or resolved, and ends with the
  checks and **Comment**. Comments of yours that are not sent yet say **Draft**.

Git > Refresh Pull Request (`hosting-refresh`) asks the service again for the viewed marks, the
threads and the checks.

## A branch with a pull request

A review of a branch opened any other way also finds the branch's pull request: Compare
Branches, Review Against Default Branch, or a branch chosen in the review's bar. When the review
lists its files, Wye asks the service for the open pull requests and takes the one whose branch
is the branch reviewed. Of several, it takes the one into the branch it is compared with. The
branch reviewed is the current branch when the newer side is the working tree.

The review stays as it was opened, the working tree against its base, so its lines can still be
edited. It gets what a pull request opened from the list has: the number and the checks in the
bar, the threads under their lines, the viewed marks, and Submit Review. The comments already
written in it go with the review when it is sent.

Before sending, Wye checks that the lines of the review are those of the pull request. Otherwise
it sends nothing, and the status bar says why:

| What is checked | When it fails |
| --- | --- |
| The branch is at the pull request's commit | `fix-handshake is at 1a2b3c4 here and at 5d6e7f8 in #15: push it, or pull, then submit` |
| A file commented on has no change that is not committed (with the working tree as the newer side) | `src/a.c has changes that are not in #15: commit and push them, then submit` |
| With a comment on removed lines: the older side is where the pull request parted from its base | `the review's older side is not where #15 parted from origin/main: compare with origin/main to comment on removed lines` |

The comments stay in the review, to be sent once that is fixed.

## Working on it

| What you do in the review | What is sent |
| --- | --- |
| Mark a file as read (the header's checkbox, `review-toggle-reviewed`) | The file is marked as viewed |
| Take the mark away | The file is no longer viewed |
| Reply to a thread of the service | The reply, at once |
| Resolve a thread of the service, or open it again | Its new state, at once |
| Delete a thread of the service | Nothing: it is deleted on the service, not here |
| Write a comment of your own | Nothing yet: it is a draft, and goes with the review |
| **Comment** in the Discussion, Git > Comment on Pull Request… (`hosting-comment`) | A comment on the pull request itself, in its conversation, at once |

A file is viewed on the service when all its changes are read here. The review's own comments
stay in the review until you submit it.

## Submitting the review

Git > Submit Review… (`hosting-submit-review`), or **Review (N)** in the bar, asks
how to send it: Cancel (the first answer, so Enter alone sends nothing), Comment, Approve or
Request changes. Then a summary. It may be left empty for an approval, or when there are
comments of yours to send; the service refuses a comment or a request for changes that says
nothing at all, and here a comment with no summary and no comment of yours is not sent: the
status bar says "Nothing to submit yet.". On a pull request of your own, as far as the list of
pull requests said who you are, the answers are Cancel and Comment: the service takes no
approval and no request for changes from the author. A summary the agent proposed and you chose with Use as summary
([Review with the agent](review-agent.md)) is already in the field, to keep or change.

The comments you wrote in this review and did not resolve go with it, each on its lines and its
side (a comment on removed lines is on the old side). Once the service has the review, those
comments are removed from the review's own and come back as threads of the service.

## Checks

Git > Checks… (`hosting-checks`) lists the checks of the pull request under review, or of the
commit checked out when no pull request is open: failed first, then those still running, then
those that passed or were skipped, each with how long it took.

Enter on a check shows its log in a read-only tab, `Check: NAME`, with the times at the start of
lines, colours and other escape sequences removed, and the markers of an annotation written as
a word (`##[error]` becomes `Error: `). Places the log names, such as
`tests/test_collab.c:214` or `src/a.c:88:14`, are coloured, and the cursor starts at the first.

| Key | Action | What it does |
| --- | --- | --- |
| Enter | `hosting-open-log-line` | Opens the file the line names, at its line and column |
| | `hosting-rerun-check` | Asks, then runs the check again on the service |

A path is opened only when it is a file of the project: as written under the repository or the
project folder, else the longest end of it that is one (a log names files as the machine that
ran it had them). A path that climbs with `..` is never opened. The log's context menu has both
actions and Checks….

## Actions

| Action | Menu | What it does |
| --- | --- | --- |
| `hosting-pull-requests` | Git > Pull Requests… | Lists the open pull requests; Enter opens one in the review |
| `hosting-refresh` | Git > Refresh Pull Request | The viewed marks, threads and checks again |
| `hosting-submit-review` | Git > Submit Review… | Sends the review as a comment, an approval or a request for changes |
| `hosting-comment` | Git > Comment on Pull Request… | Asks for a comment and adds it to the pull request's conversation |
| `hosting-pull-menu` | `⋯` in the review's bar | Refresh, Copy GitHub link, Open on GitHub, Checks… |
| `hosting-checks` | Git > Checks… | The checks of the pull request, or of HEAD |
| `hosting-open-log-line` | Git > Open File of Log Line | In a check's log: the file of the line (Enter) |
| `hosting-rerun-check` | Git > Run Check Again… | In a check's log: runs that check again, after asking |

## How it works

`src/net/hosting.h` and `hosting_github.c` hold the client: headless, with every request built
and every answer parsed apart from the network, so they are tested and fuzzed (`fuzz_hosting`).
It uses the REST API for pull requests, comments, the conversation, reviews and checks, and the GraphQL API for
viewed marks and resolved threads, which REST does not have. Every answer is bounded and
checked; a failure is a message in the status bar that never holds the token.

`src/app/hosting.c` runs each question on the thread pool with a client of its own and gives the
answer to the review. The service's threads live in the review next to its own comments, marked
as the service's, and are never written to the review's file under the data folder.

A hidden window and an application test ask only a service on this machine (`127.0.0.1`,
`localhost`) and never look for a token of yours: a scripted run cannot reach GitHub.

The tests talk to `tests/fake_github.c`, a scripted service on `127.0.0.1` with three pull
requests, their threads, conversation, viewed files and checks; the application tests in `tests/app/hosting/`
start one for each test (the `github` header, see [testing.md](testing.md)).

## Limits

- GitHub and GitHub Enterprise only. GitLab, Bitbucket and others are not supported.
- `GH_ENTERPRISE_TOKEN` is not read; give an installation's token as `GH_TOKEN`.
- Threads on lines that are no longer in the diff (outdated) are not shown; the status bar says
  how many there are. Threads on files the review does not show (over the limits of the review)
  are not shown either.
- A reply or a resolved state is shown at once and sent in the background; if the service
  refuses it, the status bar says so, and Refresh Pull Request shows what the service has.
- A comment written here and sent with a review comes back as a single comment: replies you
  wrote to your own comment before submitting are not sent.
- Pull requests from a fork are opened through `refs/pull/N/head`, which needs the remote
  `origin` to be the repository the pull request was made to.
- A pull request is looked for when a review of a branch opens. One created after that is found
  when the review is opened again. A branch whose pull request comes from a fork with the same
  branch name may be taken for it.
- In a review of a branch with changes that are not pushed, the service's threads are placed by
  the lines of the pull request, and may stand under other lines here.
- Creating, merging or closing a pull request, editing its description, and pending (draft)
  reviews on the service are not done here: a draft is a comment kept by Wye until the review
  is sent. The Discussion shows the description, the conversation and the review threads; the
  reviews themselves (who approved), the commits pushed, labels and other events of the
  timeline are not shown, and Markdown shows as it is written.
- There is no list of pull requests across repositories, and nothing is kept to send later
  when the service cannot be reached: a failure is said in the status bar.
- Signing in is done by `gh` in a terminal; Wye has no page for a token. The list that says
  how was checked against a repository with no token (`signed-out` in the tests), not against
  `gh` itself.
- The rule for a pull request of your own depends on the list of pull requests having been
  asked in this run; a branch's pull request found on its own offers the three answers, and
  the service refuses the ones it does not take. No test opens a pull request of the
  person's own.
- The log of a check is its last 4 MB. Its groups are flattened: the name of a group stays, its
  end marker goes.
- `src/app/hosting.c` has no mutation testing: `make mutate` rebuilds the unit tests, which do
  not link the application. Its behaviour is pinned by the application tests in
  `tests/app/hosting/`; the client under it has unit tests, properties, a fuzz target and
  mutation runs.
- Whether something is drawn right (the bar's pill, the coloured places in a log) is checked by
  looking, not by a test; the behaviour is checked by the application tests against the scripted
  service, never against GitHub itself.
