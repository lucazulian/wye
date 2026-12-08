# Phase 7: project search and the multibuffer

A multibuffer is one text made of pieces of several files. It looks and edits like a file;
what is typed in it goes to the files it shows. Search results, references, problems and the
changes of a rename all use it.

**Exit criterion** (from [PROMPT.md](PROMPT.md)): a replacement across 20 files can be reviewed
and corrected from a single multibuffer. **Met.** `make smoke-search` does it with scripted
input: search, replace in 20 files (one of them open with unsaved changes), undo, redo, correct
one by hand, save, then compare the files on disk.

## Using it

| Keys | Action |
| --- | --- |
| Cmd+Shift+F, Cmd+Shift+H | Find in project, replace in project |
| Tab, Enter | Next field; search |
| Alt+Cmd+C, W, R | Match case, whole word, regular expression |
| Cmd+Enter in the fields | Replace in the results |
| Alt+Enter | Open the file at the cursor |
| Shift+Enter | Show more lines around the cursor |
| Cmd+S | Save every file that was changed |
| Cmd+T | Go to a symbol of the project, from the language server |
| Shift+F12, Cmd+Shift+M | References and problems, as excerpts |

The files field takes folders and patterns, with `!` to leave some out: `src, *.h, !test*`.
"Find in Folder" in the file tree's menu fills it in. Replacement text can use `$1` and `$0`
when searching with a regular expression; so can the find bar of a single file.

Nothing is written until it is saved. Undo in the results undoes the change in every file.

## Design

**Text** (`src/text/multibuffer.c`). The excerpts' text is an ordinary buffer, so the editor,
the display map and find work on it unchanged. Each excerpt is delimited by two anchors in its
source. An edit is checked before it is made: one that would cross from a file into another, or
touch a separator or deleted text, is refused whole. Then it is made in the source too. Changes
made elsewhere (another tab, a reload, another person) come back through the source's log.

**Files nobody has open** are loaded without a tab, and without a language server or syntax
tree until a part of them is on screen. They go when the last excerpts showing them do; one
with unsaved changes gets a tab instead.

**Search** (`src/workspace/project_search.c`) runs on the thread pool, one job per group of
files, and results appear as they are found. Open files are searched as they are in the editor.
A new search cancels the one before.

**Reloading** a file that changed on disk now applies only the lines that differ, so excerpts,
cursors and folds stay where they were.

## Verification

- `tests/test_multi.c` and `fuzz_multi`: random edits in the excerpts and in the sources, with
  undo and redo, always leave the two in agreement.
- `make smoke-lsp` covers references, problems and a rename over files that are not open.

## Limits

- Only valid UTF-8 text is searched, in files up to 8 MB, and results stop at 10,000.
- An edit across two excerpts is refused rather than split.
- Excerpts are not restored with the session.
