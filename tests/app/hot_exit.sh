#!/bin/sh
# make smoke-hot-exit: unsaved changes and an untitled tab survive Wye being killed, and
# then a quit that asks nothing.
#   hot_exit.sh WYE RUN
# Starts Wye hidden on RUN/project four times with the same configuration folder:
#   1. types in a file and in an untitled tab, waits for the texts to be written down, and
#      is killed (SIGKILL) where it stands;
#   2. must have both back, edits one more, and quits: nothing is asked;
#   3. must have both back again, saves the file, closes the untitled tab, and quits;
#   4. must come back with the file as saved and nothing unsaved.
set -eu
wye=$1
run=$2
mkdir -p "$run/project" "$run/config"
printf 'line one\nline two\n' > "$run/project/a.txt"
export WYE_CONFIG_DIR="$run/config" WYE_DATA_DIR="$run/data"

fail() {
    echo "hot_exit.sh: $1" >&2
    [ ! -e "$run/errors.txt" ] || cat "$run/errors.txt" >&2
    exit 1
}

# Runs Wye on the project with the script given on stdin, to its end.
run_script() {
    cat > "$run/script"
    "$wye" --hidden --no-lsp --script "$run/script" "$run/project" 2> "$run/errors.txt" ||
        fail "run $1 failed"
    [ ! -s "$run/errors.txt" ] || fail "run $1 said something on stderr"
}

# How many texts are kept for the project.
kept() {
    find "$run/config/sessions" -path '*.unsaved/*' \( -name 'f-*' -o -name 'u-*' \) \
        ! -name '*.damaged' 2> /dev/null | wc -l | tr -d ' '
}

cat > "$run/script" << EOF
key cmd-p
text a.txt
key enter
wait-for line one
text typed-
key cmd-n
text loose notes
wait 3000
dump $run/ready
wait 60000
quit
EOF
"$wye" --hidden --no-lsp --script "$run/script" "$run/project" 2> "$run/errors.txt" &
first=$!
i=0
until [ -e "$run/ready" ]; do
    i=$((i + 1))
    if [ $i -ge 600 ] || ! kill -0 $first 2> /dev/null; then
        fail "the first Wye never got to wait"
    fi
    sleep 0.1
done
[ "$(kept)" = 2 ] || fail "two texts should be kept before the kill, not $(kept)"
kill -9 $first
wait $first 2> /dev/null || true
grep -q 'line one' "$run/project/a.txt" && ! grep -q typed "$run/project/a.txt" ||
    fail "the file on disk changed"

run_script 2 << EOF
wait-for loose notes
expect tabs a.txt,*untitled
expect text loose notes
expect dirty true
click tab "a.txt"
expect line 1 typed-line one
expect dirty true
text again-
action quit
EOF
[ "$(kept)" = 2 ] || fail "two texts should be kept after the quit, not $(kept)"

run_script 3 << EOF
wait-for again
expect tabs *a.txt,untitled
expect line 1 typed-again-line one
expect dirty true
key cmd-s
click tab "untitled"
expect text loose notes
key cmd-w
key down
key enter
expect tabs *a.txt
action quit
EOF
[ "$(kept)" = 0 ] || fail "nothing should be kept once saved and closed, but $(kept) are"
grep -q 'typed-again-line one' "$run/project/a.txt" || fail "the file was not saved"

run_script 4 << EOF
wait-for again
expect tabs *a.txt
expect dirty false
action quit
EOF
echo "smoke-hot-exit: passed"
