# Review with the agent

A conversation with the agent about the review open: about the pull request when the review is
of one, else about the changes of the branch. The agent explains the change or a part of it,
and reviews it; the comments it proposes become cards you accept as review comments, discuss
until they read right, or dismiss.

## Using it

Open a review first ([Review](review.md), or a pull request from [Pull requests](hosting.md)).
Its bar then has two buttons left of Comments: Explain and Ask Agent (shown while the agent is
on, and when the bar has room for them). The box of a comment being written on lines has the
agent's buttons after Cancel, about the lines of the comment wherever the cursor has gone since:
Explain while nothing is written, Ask Agent once something is (what is written is the question),
and Review. Each closes the box without adding a comment.

| Do | How |
| --- | --- |
| Talk about the review | Ask Agent in the review's bar, or Git > Talk with Agent About Review (`review-agent`) |
| Ask for a review | Git > Ask Agent for a Review (`review-agent-review`), or Review under the agent's field |
| Explain the whole change | Git > Ask Agent to Explain the Change (`review-agent-explain`), or Explain under the field |
| Explain the lines selected | Explain in the review's bar, `alt-cmd-e`, or Explain with Agent in the review's context menu (`review-explain`) |
| Ask about the lines selected | `alt-cmd-q`, or Ask Agent About This in the context menu (`review-ask`) |
| Review the lines selected, a file or the change | Review with Agent in the context menu, or Review in the comment's box (`review-agent-review-selection`) |

The first three are also in the Agent menu: Talk About Review, Ask for a Review, Explain the
Change.

Each review base has one thread of the agent panel, named "Review: " and the base (or the pull
request). The first time you ask, Wye makes the thread, in plan mode: the agent reads the
project but changes nothing and runs nothing. Asking again goes to the same thread.

The first message of the thread also carries, unseen in the transcript: how to propose comments,
the pull request's title and description, what is compared, the list of files, the diff (up to
200 KB; more is left out and the agent is told) and the comments written so far. Later messages
are sent as they are typed.

### Explaining a selection

`review-explain`, `review-ask` and `review-agent-review-selection` take what the cursor of the
review is on (or the lines of the comment being written):

- the lines selected, or the line of the cursor, with their side (removed lines are named as
  such), sent as a diff;
- on a file's header, the whole file's diff;
- elsewhere, the whole change.

`review-explain` sends the question at once ("Explain a.txt:3" in the transcript);
`review-ask` attaches the lines as "About a.txt:3" and puts the keyboard in the field for your
question. `review-agent-review-selection` asks for a review of that part alone ("Review
a.txt:3"): comments proposed on its lines, as cards, and nothing about what is fine.

### Proposals

The agent proposes a comment as a block of its answer, which the panel shows as a card:

```
Proposal 1 · src/a.c:10-12
  The comment, as it would be posted.
  Accept · Discuss · Dismiss · Copy
```

Proposals are numbered in the order they are made, through the whole thread. A pending comment
proposal also waits under its lines in the review, with an accent border and the same buttons.

| Button | What it does |
| --- | --- |
| Accept | Makes it a comment of yours on its lines, as if you had written it (`review-proposal-accept:N`) |
| Use as summary | For the proposed summary: it becomes what Submit Review offers as the summary, which you can still change; without a pull request it is copied (`review-proposal-summary:N`) |
| Discuss | Attaches the proposal to your next message, as "About proposal N", and puts the keyboard in the field; the agent answers with the proposal written again under the same number (`review-proposal-discuss:N`) |
| Dismiss | Takes it away from the review; the card shows Restore (`review-proposal-dismiss:N`, `review-proposal-restore:N`) |
| Copy | Copies its text (`review-proposal-copy:N`) |

In the review, the context menu of a proposal's card (a right click on it) has Accept Proposal,
Discuss Proposal and Dismiss Proposal (`review-accept-proposal`, `review-discuss-proposal`,
`review-dismiss-proposal`), which act on the proposal the cursor is on.

A proposal written again shows its new text in the latest card; the earlier cards say "written
again below". A proposal accepted or dismissed and then written again waits again.

Accept is refused, and the text copied instead, when the review does not show the file, the
side or the lines; for a pull request, also when the lines are not in its diff (a change and
three lines on either side), since GitHub accepts comments only there. The comments accepted are
sent with Submit Review like the others.

What became of each proposal is kept with the thread, so it survives a restart.

## Settings

None of its own: the model, its key and the permission modes are the agent's
([AI agent](ai-agent.md)).

## Limits

- Checked only against the scripted model of the tests (`tests/fake_model.c`), not yet with a
  real model: how well a real one follows the block format is not known.
- An external agent (ACP) gets the same first message, but whether it keeps to plan mode is up
  to it.
- The diff given is cut at 200 KB; the agent can read the files, not the rest of the diff.
- A proposal on a file the review does not show cannot be accepted; it can only be copied.
- One review thread per base: a second conversation about the same review is a thread of your
  own, without the diff.
- A block the agent opens and never closes is shown as it was written, not as a card.
- `src/app/review_agent.c` (the cards, the record of what became of each proposal, the
  actions) is covered by the application tests in `tests/app/review-agent/`, not by unit tests
  or mutation testing, which reach only the headless `src/ai/proposal.c`. The buttons drawn in
  the review rows and in the panel are checked by eye.
