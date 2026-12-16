# Inline assistant

The inline assistant rewrites a part of a file as you describe it, or writes a command in a
terminal from a description. It asks the model of the [AI agent](ai-agent.md) (`ai.model`, with
the same provider and key), outside any thread.

## Using it

| Action | Default key | Menu | What it does |
| --- | --- | --- | --- |
| `inline-assist` | Ctrl+Enter (in a file and in a terminal) | Edit > Inline Assist…; the editor's and the terminal's context menus | Ask for a change of the selection, or a command |
| `inline-assist-cancel` | | | Stop a request under way |

**In a file.** Select what to change (with nothing selected, the cursor's line), press
Ctrl+Enter and write what to do: "make it a loop", "add error handling", "translate the
comments". The model gets the file's name and language, the part, and up to 8 KB of the text
before and after it. Its answer is proposed as the agent's changes are: the new lines are
tinted and marked in the gutter, and Alt+Cmd+Y accepts them, Alt+Cmd+N puts the old text back
(see "Proposed changes" in [AI agent](ai-agent.md)). A fence around the answer is taken off,
and the part keeps its own ending: a line break when it had one. A file that has no name yet is
changed directly, and undo takes the change back. What is typed in the part while the model
answers moves with it: the answer replaces the part where it is then.

**In a terminal.** Ctrl+Enter in a terminal asks for a command: "find the largest files", "undo
the last commit but keep the changes". The model gets what the terminal shows and the shell's
name. The command is typed at the prompt and not run: read it, then press Enter. Only its first
line is typed, and nothing that a terminal would take as a key (a line break, a tab, an escape
or another control character).

The status bar says what happens: asking, the keys to accept or reject, or why nothing came.

## Settings

The inline assistant has none of its own: it uses `ai.provider`, `ai.model`, `ai.base_url`,
`ai.api_key_env` and `ai.max_tokens` (see [AI agent](ai-agent.md)).

## Limits

- One request at a time; a new one replaces the one under way.
- The answer comes whole, not word by word, and is not shown before it is in.
- In a file, the change is of one part with one cursor; the change proposed is of the whole
  file's text, so the Agent Changes tab lists it with the agent's own. Proposed changes are
  kept for the run.
- External agents are not used: the inline assistant always asks the model of Wye Agent.
- Checked against the scripted model of the tests (`tests/fake_model.c`), not a real one.
