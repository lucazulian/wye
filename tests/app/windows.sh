#!/bin/sh
# make smoke-windows: one Wye with several windows, and a second `wye` command that reaches it.
#   windows.sh WYE FAKE_LSP RUN SCRIPT
# Starts Wye hidden on RUN/project with SCRIPT (tests/app/windows.script, its @DIR@ replaced),
# and while the script waits runs `wye PATH` twice more with the same configuration: each
# must hand its path to the first and leave by itself.
set -eu
wye=$1
fake_lsp=$2
run=$3
script=$4
mkdir -p "$run/project" "$run/other" "$run/config"
printf '{ "inline_blame": false, "lsp": { "c": { "command": ["%s"] } } }\n' "$fake_lsp" \
    > "$run/config/settings.json"
printf 'int helper(int a);\n\nint main(void) {\n    return helper(1);\n}\n' > "$run/project/one.c"
printf 'int helper(int a) {\n    return a;\n}\n' > "$run/project/two.c"
printf 'first\nsecond\n' > "$run/other/x.txt"
sed "s|@DIR@|$run|g" "$script" > "$run/script"
export WYE_CONFIG_DIR="$run/config" WYE_DATA_DIR="$run/data"

"$wye" --hidden --script "$run/script" "$run/project" 2> "$run/errors.txt" &
first=$!
i=0
until [ -e "$run/ready" ]; do
    i=$((i + 1))
    if [ $i -ge 600 ] || ! kill -0 $first 2> /dev/null; then
        echo "windows.sh: the first Wye never got to wait for the second" >&2
        cat "$run/errors.txt" >&2
        exit 1
    fi
    sleep 0.1
done

# A command that hands its path over leaves at once. One that does not would be a second Wye
# with a window of its own: it is given ten seconds, stopped, and the run fails.
hand() {
    "$wye" --hidden "$@" 2>> "$run/second.txt" &
    second=$!
    n=0
    while kill -0 $second 2> /dev/null; do
        n=$((n + 1))
        if [ $n -ge 100 ]; then
            kill $second
            echo "windows.sh: wye $* did not reach the running Wye" >&2
            kill $first
            exit 1
        fi
        sleep 0.1
    done
    wait $second
}
hand "$run/other"
hand --line 2 "$run/project/two.c"
touch "$run/handed"

status=0
wait $first || status=$?
cat "$run/errors.txt" "$run/second.txt" >&2
[ $status = 0 ] || { echo "windows.sh: the script failed" >&2; exit 1; }
[ ! -s "$run/errors.txt" ] && [ ! -s "$run/second.txt" ] || { echo "windows.sh: something was said on stderr" >&2; exit 1; }
grep -qx '// BAD' "$run/project/one.c" || { echo "windows.sh: the shared edit was not saved" >&2; exit 1; }
# The list of windows the restart read, and the socket gone with the process.
grep -q '"windows"' "$run/config/sessions/windows.json"
echo "smoke-windows: ok"
