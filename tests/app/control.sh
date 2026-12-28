#!/bin/sh
# make smoke-control: a shell script drives a running Wye through `wye ctl`. It starts a
# thread in a worktree of its own with a message, waits for the agent to finish, and writes
# the agent's answer and the diff of what it proposed next to the run.
#   control.sh WYE RUN
set -eu
wye=$1
run=$2
cd "$run/project"
# Wye is starting: its socket answers once the project is open. Until then a window open on
# a folder above this run (the repository itself, in which build/ lies) would answer instead
# and receive every command, so the wait is for this project's window.
here=$(pwd -P)
i=0
until [ "$("$wye" ctl ping 2> /dev/null)" = "$here" ]; do
    i=$((i + 1))
    [ $i -lt 200 ] || { echo "control.sh: Wye never answered" >&2; exit 1; }
    sleep 0.1
done
"$wye" ctl ping > "$run/ping.txt"
id=$("$wye" ctl new --worktree smoke "edit three")
"$wye" ctl wait "$id" --timeout 60 > "$run/state.txt"
"$wye" ctl read "$id" > "$run/answer.txt"
"$wye" ctl diff "$id" > "$run/diff.txt"
"$wye" ctl threads > "$run/threads.txt"
"$wye" ctl query agent.mode > "$run/mode.txt"
# A file opened at a line, written as a compiler writes a place: the column is let go.
"$wye" ctl open a.txt:7:3
[ "$("$wye" ctl query cursor)" = "7:1" ] || { echo "control.sh: open a.txt:7:3 did not go to line 7" >&2; exit 1; }
# Mistakes are said, with their exit status.
set +e
"$wye" ctl send no-such-thread hello 2> "$run/refused.txt"
echo "send: $?" >> "$run/refused.txt"
"$wye" ctl --socket "$run/nobody.sock" ping 2>> "$run/refused.txt"
echo "nobody: $?" >> "$run/refused.txt"
# A timeout that is not a whole number of seconds is refused, not read as none.
for seconds in 60s abc -5; do
    "$wye" ctl wait "$id" --timeout "$seconds" > /dev/null 2>&1
    [ $? = 2 ] || { echo "control.sh: --timeout $seconds was accepted" >&2; exit 1; }
done
"$wye" ctl --skill | head -3 > "$run/skill.txt"
exit 0
