#!/bin/sh
# make smoke-browser: an agent and a shell script drive one browser, the scripted one
# (tests/fake_browser.c playing tests/data/browser/shop.json), through a running Wye. The
# scripted model opens a page and takes its picture; `wye ctl browser` reads the page, clicks,
# types, takes a picture and records; `wye ctl mcp` offers the same tools as an MCP server; a
# site the settings deny is refused to all of them.
#   browser.sh BIN RUN      BIN holds wye, fake_model, fake_browser and record_check
set -eu
bin=$1
run=$2
wye=$bin/wye
root=$(cd "$(dirname "$0")/../.." && pwd -P)
mkdir -p "$run/project" "$run/config" "$run/data"
printf 'notes\n' > "$run/project/notes.txt"
printf 'wait-file %s/done\nquit\n' "$run" > "$run/script"

"$bin/fake_model" --stay --port-file "$run/port" > /dev/null &
model=$!
wye_pid=
finish() {
    touch "$run/done"
    [ -z "$wye_pid" ] || wait "$wye_pid" || true
    kill "$model" 2> /dev/null || true
}
trap finish EXIT
i=0
until [ -s "$run/port" ]; do
    i=$((i + 1))
    [ $i -lt 100 ] || { echo "browser.sh: the scripted model never started" >&2; exit 1; }
    sleep 0.1
done
cat > "$run/config/settings.json" <<SETTINGS
{
    "inline_blame": false,
    "ai": {
        "base_url": "http://127.0.0.1:$(cat "$run/port")",
        "web": { "allowed_sites": ["shop.test"], "denied_sites": ["lan.test"] },
        "browser": { "program": "$bin/fake_browser" }
    }
}
SETTINGS
ANTHROPIC_API_KEY=test-key WYE_CONFIG_DIR="$run/config" WYE_DATA_DIR="$run/data" \
    WYE_FAKE_BROWSER_SCENARIO="$root/tests/data/browser/shop.json" \
    "$wye" --hidden --no-lsp --no-session --script "$run/script" "$run/project" \
    2> "$run/errors.txt" &
wye_pid=$!

cd "$run/project"
here=$(pwd -P)
i=0
until [ "$("$wye" ctl ping 2> /dev/null)" = "$here" ]; do
    i=$((i + 1))
    [ $i -lt 200 ] || { echo "browser.sh: Wye never answered" >&2; exit 1; }
    sleep 0.1
done
fail() {
    echo "smoke-browser: $1" >&2
    exit 1
}
ctl() {
    "$wye" ctl "$@"
}

# The agent opens a page in its browser. Nobody trusted the folder, so the rule that allows
# the site does not apply: the thread asks, and the script answers for the person.
id=$(ctl new "browse this: http://shop.test/")
ctl wait "$id" --timeout 60 > "$run/state.txt"
grep -qx asking "$run/state.txt" || fail "an untrusted folder's site was not asked about"
ctl answer "$id" yes
ctl wait "$id" --timeout 60 > "$run/state.txt"
ctl read "$id" > "$run/answer.txt"
grep -q '^browsed:' "$run/answer.txt" || fail "the agent did not browse: $(cat "$run/answer.txt")"

# The script reads the same page, in the same browser.
ctl browser "$id" snapshot > "$run/snapshot.txt"
grep -q 'link "Sign in"' "$run/snapshot.txt" || fail "the snapshot has no Sign in link"
ref() {
    sed -n "s/.*$1.*\[\(e[0-9]*\)\].*/\1/p" "$2" | head -1
}
sign_in=$(ref 'link "Sign in"' "$run/snapshot.txt")
[ -n "$sign_in" ] || fail "the Sign in link has no reference"

# Recorded from here, where the system has an encoder (macOS) or ffmpeg is installed.
recorded=no
if ctl browser "$id" record on 2> "$run/record.txt"; then recorded=yes; fi

ctl browser "$id" click "$sign_in" > "$run/click.txt"
grep -q 'http://shop.test/login' "$run/click.txt" || fail "the click did not reach the login page"
ctl browser "$id" snapshot > "$run/login.txt"
email=$(ref 'textbox "Email"' "$run/login.txt")
[ -n "$email" ] || fail "the Email field has no reference"
ctl browser "$id" type "$email" someone@example.invalid > "$run/type.txt"
grep -q '^Typed 23 bytes' "$run/type.txt" || grep -q 'Typed 23 bytes' "$run/type.txt" ||
    fail "nothing was typed: $(cat "$run/type.txt")"
ctl browser "$id" screenshot "$run/shot.png" > "$run/shot.txt"
[ "$(head -c 4 "$run/shot.png" | tail -c 3)" = PNG ] || fail "the screenshot is not a PNG"

# The agent again, on the browser the script left: it is shown the picture it takes.
ctl send "$id" "picture this: http://shop.test/"
ctl wait "$id" --timeout 60 > /dev/null
ctl read "$id" > "$run/pictured.txt"
grep -q '^pictured: 1 picture' "$run/pictured.txt" || fail "the agent saw no picture: $(cat "$run/pictured.txt")"

# The same tools as an MCP server, for an external agent.
printf '%s\n' \
    '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}}' \
    '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
    '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
    '{"jsonrpc":"2.0","id":"three","method":"tools/call","params":{"name":"browser_snapshot","arguments":{}}}' \
    '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"browser_open","arguments":{"url":"http://lan.test/"}}}' \
    '{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"read_file","arguments":{"path":"notes.txt"}}}' \
    'not json' |
    ctl mcp "$id" > "$run/mcp.txt"
[ "$(wc -l < "$run/mcp.txt" | tr -d ' ')" = 6 ] || fail "the MCP server gave $(wc -l < "$run/mcp.txt") answers, not 6"
sed -n 1p "$run/mcp.txt" | grep -q '"protocolVersion":"2025-06-18".*"name":"wye-browser"' || fail "MCP: initialize"
sed -n 2p "$run/mcp.txt" | grep -q '"name":"browser_open".*"name":"browser_pages"' || fail "MCP: tools/list"
sed -n 2p "$run/mcp.txt" | grep -q '"name":"read_file"' && fail "MCP: a tool that is not the browser's"
sed -n 3p "$run/mcp.txt" | grep -q '"id":"three".*heading \\"Shop\\".*"isError":false' || fail "MCP: the snapshot"
sed -n 4p "$run/mcp.txt" | grep -q '"isError":true' || fail "MCP: a denied site was reached"
sed -n 5p "$run/mcp.txt" | grep -q '"isError":true' || fail "MCP: read_file was run"
sed -n 6p "$run/mcp.txt" | grep -q '"error":{"code":-32700' || fail "MCP: a line that is not JSON"

# A site the settings deny is refused to the script too, and said with a failing status.
if ctl browser "$id" open http://lan.test/ > "$run/denied.txt" 2>&1; then fail "a denied site was opened"; fi
grep -q 'rules refuse lan.test' "$run/denied.txt" || fail "the refusal does not say why: $(cat "$run/denied.txt")"

if [ $recorded = yes ]; then
    ctl browser "$id" record off
    i=0
    until ctl query browser | grep -q 'recording:no'; do
        i=$((i + 1))
        [ $i -lt 300 ] || fail "the recording never ended"
        sleep 0.1
    done
    video=$(ls "$run/data/browser/$id/recordings/"*.mp4 2> /dev/null | head -1)
    [ -n "$video" ] || fail "no video was written"
    "$bin/record_check" "$video" > "$run/tracks.txt"
    grep -q '^video ' "$run/tracks.txt" || fail "the video has no video track"
    ctl read "$id" --transcript | grep -q 'Recorded the browser: ' || fail "the conversation does not name the video"
else
    echo "smoke-browser: not recorded ($(cat "$run/record.txt"))"
fi

ctl browser "$id" close
ctl query browser | grep -q 'running:no' || fail "the browser still runs after close"
ls "$run/data/browser/$id/screenshots/"*.png > /dev/null || fail "no screenshot was kept"

touch "$run/done"
wait "$wye_pid" || fail "Wye ended with a failure"
wye_pid=
cat "$run/errors.txt"
[ ! -s "$run/errors.txt" ] || fail "Wye wrote to its standard error"
echo "smoke-browser: ok"
