#!/bin/sh
# make screenshots: the pictures that need a program beside Wye, each from a script of
# tests/app/pictures/ run in a hidden Wye of 1200 by 800 points.
#   pictures.sh BIN OUT SOURCES [NAME...]
# BIN is the build folder (wye and the stand-ins of tests/), OUT where the BMP files go,
# SOURCES a copy of Wye's sources that is a git repository. With names, only those pictures.
# Every run is in a folder of /tmp, so that no picture shows the path of a home folder.
set -eu
bin=$(cd "$1" && pwd)
out=$(mkdir -p "$2" && cd "$2" && pwd)
sources=$(cd "$3" && pwd)
shift 3
here=$(cd "$(dirname "$0")" && pwd)
root=/tmp/wye-pictures
rm -rf "$root"
mkdir -p "$root"
trap 'rm -rf "$root"' EXIT

# wait_for_file PATH: until a program started in the background wrote it, ten seconds at most.
wait_for_file() {
    i=0
    until [ -s "$1" ]; do
        i=$((i + 1))
        [ $i -lt 100 ] || { echo "pictures.sh: $1 was never written" >&2; return 1; }
        sleep 0.1
    done
}

# shoot NAME PROJECT [wye flags]: runs pictures/NAME.script in a hidden Wye on PROJECT, with
# @DIR@ the folder of the run and @OUT@ the folder of the pictures.
shoot() {
    name=$1
    project=$2
    shift 2
    run=$root/$name
    mkdir -p "$run/config" "$run/data"
    sed -e "s|@DIR@|$run|g" -e "s|@OUT@|$out|g" "$here/pictures/$name.script" > "$run/script"
    WYE_CONFIG_DIR="$run/config" WYE_DATA_DIR="$run/data" SHELL=/bin/sh \
        "$bin/wye" --hidden --no-session "$@" --script "$run/script" "$project"
    test -s "$out/$name.bmp" || { echo "pictures.sh: $name.bmp was not taken" >&2; exit 1; }
}

# Completion and a problem from the real clangd, on the sources of src/.
language_servers() {
    command -v clangd > /dev/null || { echo "pictures.sh: language-servers skipped, no clangd"; return; }
    run=$root/language-servers
    mkdir -p "$run/project"
    cp -R "$sources/src" "$run/project/src"
    printf -- '-Isrc\n-std=c11\n-D_POSIX_C_SOURCE=200809L\n-D_DARWIN_C_SOURCE\n' \
        > "$run/project/compile_flags.txt"
    shoot language-servers "$run/project"
}

# A shell in the dock, on the copy of the sources.
terminal() {
    shoot terminal "$sources" --no-lsp
}

# A table of a PostgreSQL that is tests/fake_pg.c. The password is the stand-in's own.
data_sources() {
    run=$root/data-sources
    mkdir -p "$run/project" "$run/config"
    "$bin/fake_pg" --auth scram --password picture-pass > "$run/port" &
    pg=$!
    wait_for_file "$run/port" || { kill $pg; exit 1; }
    port=$(cat "$run/port")
    printf '{ "inline_blame": false, "data_sources": {\n  "dev": { "host": "127.0.0.1", "port": %s, "database": "app", "user": "me", "password": "$WYE_PICTURE_PG_PASSWORD", "color": "green" },\n  "production": { "host": "127.0.0.1", "port": %s, "database": "app", "user": "me", "password": "$WYE_PICTURE_PG_PASSWORD", "production": true } } }\n' \
        "$port" "$port" > "$run/config/settings.json"
    PGPASSFILE=$run/no-pgpass WYE_PICTURE_PG_PASSWORD=picture-pass shoot data-sources "$run/project" --no-lsp || {
        kill $pg
        exit 1
    }
    kill $pg
    wait $pg 2> /dev/null || true
}

# A prediction offered as ghost text by tests/fake_model.c, started as llama-server.
edit_predictions() {
    run=$root/edit-predictions
    mkdir -p "$run/project" "$run/config"
    printf '#include <stdio.h>\n\nstruct Shape {\n    int w;\n    int h;\n};\n\nint area(struct Shape s) {\n    return s.w * s.h;\n}\n' \
        > "$run/project/shapes.c"
    printf 'load-ms 100\n' > "$run/model.gguf"
    printf '{ "inline_blame": false, "edit_predictions": { "enabled": true, "model": "custom", "server_path": "%s", "custom": { "prompt_format": "sweep", "debounce_ms": 50, "model_path": "%s" } } }\n' \
        "$bin/fake_model" "$run/model.gguf" > "$run/config/settings.json"
    shoot edit-predictions "$run/project" --no-lsp
}

# A function offered as ghost lines under the comment that asks for it, by the same model.
edit_prediction_lines() {
    run=$root/edit-prediction-lines
    mkdir -p "$run/project" "$run/config"
    printf '#include <math.h>\n\n\ndouble square_area(double side) {\n    return side * side;\n}\n' \
        > "$run/project/circle.c"
    printf 'load-ms 100\n' > "$run/model.gguf"
    printf '{ "inline_blame": false, "edit_predictions": { "enabled": true, "model": "custom", "server_path": "%s", "custom": { "prompt_format": "sweep", "debounce_ms": 50, "model_path": "%s" } } }\n' \
        "$bin/fake_model" "$run/model.gguf" > "$run/config/settings.json"
    shoot edit-prediction-lines "$run/project" --no-lsp
}

# A board debugged through tests/fake_gdb.c: registers and the peripherals of its chip.
embedded() {
    run=$root/embedded
    mkdir -p "$run/project/.wye"
    seq -f 'int line%g;' 1 10 > "$run/project/prog.c"
    printf 'not really a program\n' > "$run/project/prog.elf"
    cp "$here/../data/device/board.svd" "$run/project/board.svd"
    printf '[{ "label": "board", "adapter": "gdb-mi", "gdb": "%s", "program": "prog.elf",\n  "server": "echo probe ready; exec sleep 600",\n  "target": "localhost:3333", "connectCommands": ["monitor reset halt"], "load": true,\n  "svd": "board.svd" }]\n' \
        "$bin/fake_gdb" > "$run/project/.wye/debug.json"
    shoot embedded "$run/project" --no-lsp
}

# Two people on one project through a relay of this machine: the host's window, with the
# guest's cursor and selection in the file.
collaboration() {
    run=$root/collaboration
    mkdir -p "$run/host/src/text" "$run/guest" "$run/config-host" "$run/config-guest"
    cp "$sources/src/text/rope.c" "$sources/src/text/rope.h" "$run/host/src/text/"
    printf '{"collab": {"name": "Grace"}}\n' > "$run/config-guest/settings.json"
    "$bin/wye-relay" --bind 127.0.0.1 --port 0 --port-file "$run/port" > "$run/relay.log" 2>&1 &
    relay=$!
    wait_for_file "$run/port" || { kill $relay; exit 1; }
    printf '{"collab": {"relay": "127.0.0.1:%s", "name": "Ada"}}\n' "$(cat "$run/port")" \
        > "$run/config-host/settings.json"
    for who in host guest; do
        sed -e "s|@DIR@|$run|g" -e "s|@OUT@|$out|g" "$here/pictures/collaboration-$who.script" \
            > "$run/$who.script"
    done
    WYE_CONFIG_DIR="$run/config-host" WYE_COLLAB_INVITE_FILE="$run/invitation" \
        "$bin/wye" --hidden --no-lsp --no-session --script "$run/host.script" "$run/host" &
    host=$!
    wait_for_file "$run/invitation" || { kill $relay $host; exit 1; }
    WYE_CONFIG_DIR="$run/config-guest" \
        "$bin/wye" --hidden --no-lsp --no-session --script "$run/guest.script" "$run/guest" || true
    wait $host || true
    kill $relay
    test -s "$out/collaboration.bmp" || { echo "pictures.sh: collaboration.bmp was not taken" >&2; exit 1; }
}

# A folder opened over ssh, which is tests/fake_remote.c: the far side is wye-host on this
# machine, in a folder of the run.
remote_development() {
    run=$root/remote-development
    mkdir -p "$run/srv/app" "$run/project" "$run/config"
    cp -R "$sources/src/text" "$run/srv/app/text"
    printf '{"collab": {"name": "Ada"}, "remote": {"ssh": "%s", "docker": "%s", "host_command": "%s", "servers": false}}\n' \
        "$bin/fake_remote" "$bin/fake_remote" "$bin/wye-host" > "$run/config/settings.json"
    shoot remote-development "$run/project" --no-lsp
}

# Dictation: a WAV file for the microphone, tests/fake_whisper.c for whisper-server.
voice_input() {
    run=$root/voice-input
    mkdir -p "$run/project" "$run/config"
    printf 'Notes of the meeting\n\n' > "$run/project/notes.md"
    cp "$here/../data/voice/speech.wav" "$run/speech.wav"
    printf 'load-ms 200\nreply The relay keeps no text: it only passes encrypted operations on.\n' > "$run/model.txt"
    printf '{ "inline_blame": false, "voice": { "enabled": true, "server_path": "%s", "model_path": "%s", "silence_ms": 500 } }\n' \
        "$bin/fake_whisper" "$run/model.txt" > "$run/config/settings.json"
    shoot voice-input "$run/project" --no-lsp
}

# The window being recorded, with tests/fake_ffmpeg.c as the encoder.
recording() {
    run=$root/recording
    mkdir -p "$run/config" "$run/videos"
    printf '{ "inline_blame": false, "record": { "folder": "%s", "encoder": "ffmpeg", "ffmpeg": "%s" } }\n' \
        "$run/videos" "$bin/fake_ffmpeg" > "$run/config/settings.json"
    shoot recording "$sources" --no-lsp
}

# An agent's browser: a real one of the Chromium family on the pages of tests/data/browser/site,
# served on this machine by browser_check, with tests/fake_model.c as the model.
agent_browser() {
    program=$("$bin/browser_check" --find 2> /dev/null) || {
        echo "pictures.sh: agent-browser skipped, no browser of the Chromium family"
        return
    }
    run=$root/agent-browser
    mkdir -p "$run/project" "$run/config" "$run/data"
    cp "$sources/src/text/rope.c" "$run/project/"
    "$bin/browser_check" --serve "$here/../data/browser/site" "$run/site-port" &
    site=$!
    "$bin/fake_model" --stay --port-file "$run/model-port" > /dev/null &
    model=$!
    wait_for_file "$run/site-port" && wait_for_file "$run/model-port" || { kill $site $model; exit 1; }
    port=$(cat "$run/site-port")
    printf '{ "inline_blame": false, "sidebar_width": 400, "ai": { "base_url": "http://127.0.0.1:%s", "browser": { "program": "%s" }, "web": { "allowed_sites": ["127.0.0.1:%s"] } } }\n' \
        "$(cat "$run/model-port")" "$program" "$port" > "$run/config/settings.json"
    sed -e "s|@OUT@|$out|g" -e "s|@PORT@|$port|g" "$here/pictures/agent-browser.script" > "$run/script"
    ANTHROPIC_API_KEY=test-key WYE_CONFIG_DIR="$run/config" WYE_DATA_DIR="$run/data" \
        "$bin/wye" --hidden --no-lsp --no-session --script "$run/script" "$run/project" || true
    kill $site $model
    wait $site $model 2> /dev/null || true
    test -s "$out/agent-browser.bmp" || { echo "pictures.sh: agent-browser.bmp was not taken" >&2; exit 1; }
}

all="language_servers terminal data_sources edit_predictions edit_prediction_lines embedded collaboration remote_development voice_input recording agent_browser"
[ $# -gt 0 ] || set -- $all
for picture; do
    "$(echo "$picture" | tr - _)"
done
