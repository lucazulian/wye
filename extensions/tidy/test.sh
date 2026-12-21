#!/bin/sh
# Tidy's own tests: each runs a command or a handler with wye-ext and compares what it
# prints with the file kept beside its input. WYE_EXT names the program (default: wye-ext).
set -e
cd "$(dirname "$0")"
WYE_EXT=${WYE_EXT:-wye-ext}
"$WYE_EXT" check .
"$WYE_EXT" run . strip_trailing --event will-save --project tests --file tests/trailing.txt |
    diff - tests/trailing.expected
"$WYE_EXT" run . new-note --project tests --answers tests/note.answers | diff - tests/note.expected
"$WYE_EXT" run . go-to-todo --project tests --answers tests/todo.answers | diff - tests/todo.expected
echo "tidy: ok"
