# Thin wrapper around CMake so every common task is one command.
#
#   make            build with ASan + UBSan
#   make test       unit tests and fuzz smoke tests under ASan/UBSan, then TSan
#   make fuzz       run every fuzz target for FUZZ_SECONDS (default 30)
#   make converge   long convergence run: make converge DURATION=3600
#   make properties every property test with PROP_SCALE times its cases (default 20)
#   make mutate     mutation testing: make mutate SRC=src/text/rope.c FILTER=rope_ [MUTATE_ARGS=...]
#   make app-test   the application tests of tests/app/<area>/*.wye under ASan/UBSan (needs a
#                   display): TESTS=filter words, TAGS=tag, JOBS=n, ALL=1 for slow ones too
#   make screenshots  macOS: every picture of the README taken again: the editor, the search and
#                   a preview on a copy of Wye's sources, the review, the agent, the Markdown preview,
#                   a notebook, Python, a value as a table, a spreadsheet
#   make bench      frame times, typing, a large file, start-up and memory on the optimised
#                   build (needs a display): BENCH_SECONDS=5; the report is build/bench/report.txt
#   make smoke      drive the application with scripted input under ASan/UBSan (needs a display)
#   make smoke-lsp  the same for language server features, with a scripted server
#   make smoke-menus  the menu bar, context menus, file commands, switching project
#   make smoke-preview  the image viewer, the Markdown preview and the SVG preview
#   make smoke-keycast  the keystrokes overlay: the keys shown, toggled, faded, its settings and font
#   make smoke-a11y  the panels toured with a screen reader's tree: nothing pressable without a name
#   make smoke-search  a replacement across 20 files, reviewed in one tab
#   make smoke-terminal  a shell, vi, find in the output and a task in the dock
#   make smoke-tests  Go tests run from the gutter: a failure, run again, results (needs go)
#   make smoke-git  staging, commits and branches on a temporary repository
#   make smoke-review  a branch reviewed: files marked, a comment, the guide, an edit through it
#   make smoke-compare  wye --diff on two files: both layouts, an edit saved, the patch copied
#   make smoke-share  two instances editing one file over a socket
#   make smoke-debug  breakpoints, stepping and variables with a scripted debug adapter
#   make smoke-gdb    a board debugged through a scripted gdb: flash, breakpoint, registers, peripherals
#   make smoke-device  a scripted board on USB: the serial monitor, a task that flashes a UF2 file
#   make smoke-collab  a project shared through a relay, a disconnection in the middle
#   make smoke-remote  a folder opened over a scripted ssh and in a scripted container
#   make collab-soak  relay, host and guests as processes typing at each other: DURATION=600
#   make smoke-agent  a scripted model proposes a change to several files, accepted in parts
#   make smoke-control  a shell script drives a running Wye with `wye ctl`: a thread in a worktree
#   make smoke-browser  an agent and `wye ctl browser` drive the scripted browser: a page, a picture, a video
#   make browser        the same module against a real Chromium and pages served here (not in CI)
#   make smoke-predict  edit predictions from a scripted local model: ghost text, ghost lines, a box, Tab and undo
#   make smoke-voice    voice input from a scripted whisper-server: dictation and spoken commands
#   make smoke-record   screen recording: the window with sound, a pause, a tab; the videos checked
#   make smoke-ext  an extension brings a language and a command
#   make smoke-db   the Database panel, a table, a SQL console and query plans against a scripted server
#   make smoke-containers  the Containers tab against a scripted Docker: graph, stop, logs, remove
#   make smoke-kube        the Kubernetes tab against a scripted kubectl: graph, watch, detail, logs
#   make smoke-notebook  a notebook run in a scripted kernel: cells, input, interrupt, restart, the file saved
#   make smoke-windows  several windows in one process: a shared edit, a tab moved, `wye PATH` handed over
#   make smoke-hot-exit  unsaved changes and an untitled tab back after Wye is killed, and after a quit
#   make lsp        check the language server client against a real clangd, on Wye's sources
#   make dap        check the debugger against a real lldb-dap, on a crash and on Wye's tests
#   make pg         check data sources against a real PostgreSQL started for the run
#   make sqlite     check SQLite data sources against the real sqlite3 program
#   make docker     check the Containers tab's engine against the real Docker, on a throwaway project
#   make jupyter    check the notebook's kernel client against a real ipykernel (JUPYTER_PYTHON, or a venv made in build/jupyter)
#   make servers    download every language server Wye knows and try it
#   make run        build the optimised editor and open FILE
#   make app        macOS: build/Wye.app with its icon, for the Dock or /Applications
#   make release    optimised build
#   make format     clang-format the sources (the whole tree)
#   make format-check  fail if lines changed since BASE (default main) are not clang-formatted
#   make werror     the debug build with warnings as errors, as CI, in build/werror
#   make coverage   which lines the tests run: unit tests, application tests and smoke targets
#                   on a build with clang's coverage, a table per file, build/coverage/html and
#                   build/coverage/lcov.info, which Wye shows beside the lines
#   make check      everything a change must pass: format-check, werror, test, app-test and
#                   every smoke target (needs a display); stops at the first failure
#   make ci-linux   the Linux jobs of CI in a container (needs Docker): make test with clang
#                   and -Werror, then with gcc; CI_CC=gcc for one of them
#   make ci-linux-shell  a shell in that container, on the build of CI_CC (default clang)
#   make clean

FUZZ_SECONDS ?= 30
DURATION ?= 3600
FILE ?= .
BASE ?= main
WERROR ?= OFF
CMAKE_FLAGS := -DWYE_WERROR=$(WERROR)

.PHONY: all debug tsan sanopt release test fuzz converge properties mutate app-test screenshots smoke smoke-lsp smoke-share smoke-menus smoke-preview smoke-keycast smoke-a11y smoke-search smoke-terminal smoke-tests smoke-git smoke-review smoke-compare smoke-debug smoke-gdb smoke-device smoke-collab smoke-remote collab-soak smoke-agent smoke-control smoke-browser browser smoke-predict smoke-voice smoke-record smoke-ext smoke-db smoke-containers smoke-kube smoke-notebook smoke-windows smoke-hot-exit pg sqlite docker jupyter lsp dap predict servers app run bench format format-check werror check ci-linux ci-linux-image ci-linux-shell coverage clean

all: debug

build/%/build.ninja:
	cmake --preset $* $(CMAKE_FLAGS)

debug: build/debug/build.ninja
	cmake --build build/debug
	@ln -sf build/debug/compile_commands.json compile_commands.json

tsan: build/tsan/build.ninja
	cmake --build build/tsan

sanopt: build/sanopt/build.ninja
	cmake --build build/sanopt

release: build/release/build.ninja
	cmake --build build/release

# The application tests need a display: they are `make app-test`, not part of this.
# The short fuzz runs go beside the unit tests, one per core, rather than after them.
CPUS := $(shell getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
test: debug tsan
	ctest --test-dir build/debug --output-on-failure -LE app -j $(CPUS)
	ctest --test-dir build/tsan --output-on-failure -LE app -j $(CPUS)

fuzz: sanopt
	@for t in utf8 rope ops converge editor regex json diff term sixel syntax lsp snippets preview multi \
			dap net http wasm pg sql sqlite mysql tds git telemetry docker kube voice icons thread history control http_file testresults bookmarks spell merge3 hosting proposal plan pcb uf2 gdbmi svd code_stats editorconfig emmet html_tags inline_assist html_text rule python_env pip_list python_code notebook zmtp jupyter_msg python_data instance jsonc_edit keymap update encoding hot_exit macro agent_plan zip office import oauth mcp_remote receipt mesh a11y dbus coverage site_rules search cdp snapshot; do \
		echo "== fuzz_$$t ($(FUZZ_SECONDS)s)"; \
		build/sanopt/fuzz_$$t --seconds $(FUZZ_SECONDS) || exit 1; \
	done

converge: sanopt
	build/sanopt/fuzz_converge --seconds $(DURATION) --replicas 5

# The property tests (tests/test_properties.c) with more cases than `make test` gives them.
PROP_SCALE ?= 20
properties: sanopt
	WYE_PROP_SCALE=$(PROP_SCALE) build/sanopt/wye_tests _prop_

# Mutants of SRC, each tested with `wye_tests FILTER`, in its own build folder build/mutate
# (configured like sanopt); see tools/mutate.py --help for MUTATE_ARGS.
SRC ?=
FILTER ?=
MUTATE_ARGS ?=
mutate:
	@test -n "$(SRC)" || (echo "usage: make mutate SRC=src/x/file.c FILTER=test_filter" && exit 2)
	python3 tools/mutate.py $(SRC) --filter '$(FILTER)' $(MUTATE_ARGS)

# One process per test, each with a copy of its fixture and its own configuration folder
# under build/app-test; a failed test leaves its folder there.
TESTS ?=
TAGS ?=
JOBS ?=
ALL ?=
app-test: debug
	build/debug/wye_app_test --wye build/debug/wye --tests tests/app --work build/app-test \
		$(if $(JOBS),--jobs $(JOBS)) $(foreach t,$(TAGS),--tag $(t)) $(if $(ALL),--all) $(TESTS)

# The pictures of the review and of agent threads in the README, taken again from the scripted
# GitHub and the scripted model of the tests
# (tests/app/screenshots/*.wye, each with a hidden window of 1440 by 900 points). macOS: sips
# turns the BMP files into PNG. The picture of the icon in the menu bar is drawn by the system:
# the icon and its menu show on the screen for a third of a second.
# The first three pictures of the README, and those of Project Statistics, the hex editor,
# Compare and git, are taken on a copy of Wye's own sources, a repository of its own so that
# the bar says "main" and no change. The one of git saves two files of the copy, so it is last.
# tests/app/pictures.sh takes those that need a program beside Wye (a language server, a
# shell, a database, a relay and a guest...), each in a folder of /tmp.
README_SHOTS := build/readme-shots
screenshots: debug
	@mkdir -p build/screenshots
	build/debug/wye_app_test --wye build/debug/wye --tests tests/app --work build/app-test \
		--tag screenshot screenshots/
	@for name in pull-request pull-request-discussion branch-review; do \
		sips -s format png build/screenshots/$$name.bmp \
			--out documentation/screenshots/review-$$name.png > /dev/null || exit 1; \
	done
	@for name in agent-threads agent-threads-overview agent-plan agent-delegate agent-follow agent-find markdown-preview mermaid notebook python data-table spreadsheet settings-editor update theme-picker key-bindings containers podman kubernetes modal-editing accessibility 3d-model 3d-model-text circuit-board circuit-board-text debugger http-client merge-conflict blame opened-change project-list coverage menu-bar-icon about; do \
		sips -s format png build/screenshots/$$name.bmp \
			--out documentation/screenshots/$$name.png > /dev/null || exit 1; \
	done; echo "screenshots: documentation/screenshots/review-*.png, agent-threads*.png, agent-plan.png, agent-delegate.png, agent-follow.png, agent-find.png, markdown-preview.png, mermaid.png, notebook.png, python.png, data-table.png, spreadsheet.png, settings-editor.png, update.png, theme-picker.png, key-bindings.png, containers.png, podman.png, kubernetes.png, modal-editing.png, accessibility.png, 3d-model.png, 3d-model-text.png, circuit-board.png, circuit-board-text.png, debugger.png, http-client.png, merge-conflict.png, blame.png, opened-change.png, project-list.png, coverage.png, menu-bar-icon.png, about.png"
	@rm -rf $(README_SHOTS) && mkdir -p $(README_SHOTS)/project/queries $(README_SHOTS)/project/tests
	@cp -R documentation extensions icons src AGENTS.md CMakeLists.txt Makefile README.md $(README_SHOTS)/project/
	@cp -R queries/c $(README_SHOTS)/project/queries/ && cp tests/*.c tests/*.h $(README_SHOTS)/project/tests/
	@git -C $(README_SHOTS)/project init -q -b main && git -C $(README_SHOTS)/project add -A \
		&& git -C $(README_SHOTS)/project -c user.name=wye -c user.email=wye@example.com \
			-c commit.gpgsign=false commit -q -m "Sources"
	@sh tests/app/pictures.sh build/debug build/screenshots $(README_SHOTS)/project
	@for name in language-servers terminal data-sources edit-predictions edit-prediction-lines embedded collaboration remote-development voice-input recording agent-browser; do \
		test -f build/screenshots/$$name.bmp || continue; \
		sips -s format png build/screenshots/$$name.bmp \
			--out documentation/screenshots/$$name.png > /dev/null || exit 1; \
	done; echo "screenshots: documentation/screenshots/language-servers.png, terminal.png, data-sources.png, edit-predictions.png, edit-prediction-lines.png, embedded.png, collaboration.png, remote-development.png, voice-input.png, recording.png, agent-browser.png"
	@for name in editor search preview project-statistics hex-editor compare git; do \
		rm -rf $(README_SHOTS)/config && mkdir -p $(README_SHOTS)/config; \
		WYE_CONFIG_DIR=$(CURDIR)/$(README_SHOTS)/config build/debug/wye --test tests/app/readme/$$name.wye \
			--no-lsp $(README_SHOTS)/project || exit 1; \
		sips -s format png build/screenshots/$$name.bmp \
			--out documentation/screenshots/$$name.png > /dev/null || exit 1; \
	done; echo "screenshots: documentation/screenshots/editor.png, search.png, preview.png, project-statistics.png, hex-editor.png, compare.png, git.png"

# A throwaway project and configuration folder, so nothing of the user's is touched.
smoke: debug
	@rm -rf build/smoke && mkdir -p build/smoke/project/sub build/smoke/config
	@printf 'line one\nline two\n    if (x) {\n        y();\n    }\nline six\n' > build/smoke/project/alpha.txt
	@printf 'beta file\nwith two lines\n' > build/smoke/project/sub/beta.txt
	@printf 'int main(void) {\n    return 0;\n}\n\nstatic int helper(int a) {\n    return a;\n}\n' > build/smoke/project/code.c
	@printf 'ignored.txt\n' > build/smoke/project/.gitignore && touch build/smoke/project/ignored.txt
	WYE_CONFIG_DIR=$(CURDIR)/build/smoke/config build/debug/wye --hidden \
		--script tests/app/smoke.script build/smoke/project
	@test -f build/smoke/project/gamma.txt && grep -q LINE build/smoke/project/alpha.txt \
		&& grep -q '^    // return 7;' build/smoke/project/code.c \
		&& test -f 'build/smoke/project/code copy.c' && test -f 'build/smoke/project/code copy 2.c' \
		&& test -f build/smoke/config/sessions/windows.json \
		&& ls build/smoke/config/sessions/*.json | grep -qv '/windows\.json$$' && echo "smoke: ok"

# A scripted language server, so the outcome is always the same.
SMOKE_LSP := build/smoke-lsp
smoke-lsp: debug
	@mkdir -p $(SMOKE_LSP)/project $(SMOKE_LSP)/config/snippets
	@printf '{ "format_on_save": true, "inlay_hints": true,\n  "lsp": { "c": { "command": ["%s"] } } }\n' \
		$(CURDIR)/build/debug/fake_lsp > $(SMOKE_LSP)/config/settings.json
	@printf '{ "Commit": { "prefix": "comz", "body": "commit($$1);" } }\n' \
		> $(SMOKE_LSP)/config/snippets/c.json
	@printf 'int helper(int a);   \n\nint main(void) {\n    return helper(1);\n}\n' > $(SMOKE_LSP)/project/one.c
	@printf 'int helper(int a) {\n    return a;\n}\n' > $(SMOKE_LSP)/project/two.c
	@rm -rf $(SMOKE_LSP)/trash $(SMOKE_LSP)/project/moved.c $(SMOKE_LSP)/project/renamed.c
	@mkdir -p $(SMOKE_LSP)/trash
	@printf 'int old;\n' > $(SMOKE_LSP)/project/old.c
	@printf 'int stale;\n' > $(SMOKE_LSP)/project/stale.c
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_LSP)/config WYE_TRASH_DIR=$(CURDIR)/$(SMOKE_LSP)/trash \
		build/debug/wye --hidden --no-session --script tests/app/lsp.script $(SMOKE_LSP)/project
	@cmp $(SMOKE_LSP)/project/one.c tests/app/lsp-one.expected \
		&& cmp $(SMOKE_LSP)/project/two.c tests/app/lsp-two.expected \
		&& printf 'int moved;\n' | cmp - $(SMOKE_LSP)/project/moved.c \
		&& printf 'int old;\n' | cmp - $(SMOKE_LSP)/project/renamed.c \
		&& test ! -e $(SMOKE_LSP)/project/old.c && test ! -e $(SMOKE_LSP)/project/stale.c \
		&& ls -R $(SMOKE_LSP)/trash | grep -q stale.c && echo "smoke-lsp: ok"

# Both instances type at the same time; their copies must end up the same.
SMOKE_SHARE := build/smoke-share
smoke-share: debug
	@mkdir -p $(SMOKE_SHARE)/project $(SMOKE_SHARE)/config
	@printf 'shared line\n' > $(SMOKE_SHARE)/project/host.txt
	@printf '' > $(SMOKE_SHARE)/project/guest.txt
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_SHARE)/config build/debug/wye --hidden --no-session \
		--host $(SMOKE_SHARE)/sock --script tests/app/share-host.script $(SMOKE_SHARE)/project/host.txt & \
	for i in $$(seq 100); do test -S $(SMOKE_SHARE)/sock && break; sleep 0.1; done; \
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_SHARE)/config build/debug/wye --hidden --no-session \
		--join $(SMOKE_SHARE)/sock --script tests/app/share-guest.script $(SMOKE_SHARE)/project && wait
	@cmp $(SMOKE_SHARE)/project/host.txt $(SMOKE_SHARE)/project/guest.txt \
		&& grep -q 'from the host' $(SMOKE_SHARE)/project/guest.txt \
		&& grep -q 'from the guest' $(SMOKE_SHARE)/project/host.txt && echo "smoke-share: ok"

# Menus, file commands and switching project. Trashed files go to a folder of
# the test, not to the real Trash.
SMOKE_MENUS = build/smoke-menus/$(MENUS_RUN)
smoke-menus: debug
	$(eval MENUS_RUN := $(shell date +%s))
	@mkdir -p $(SMOKE_MENUS)/first/sub $(SMOKE_MENUS)/second $(SMOKE_MENUS)/config $(SMOKE_MENUS)/trash
	@printf 'alpha\n' > $(SMOKE_MENUS)/first/a.txt
	@printf 'beta\n' > $(SMOKE_MENUS)/first/b.txt
	@printf 'int c;\n' > $(SMOKE_MENUS)/first/sub/c.c
	@printf 'other\n' > $(SMOKE_MENUS)/second/other.txt
	@sed "s|@DIR@|$(SMOKE_MENUS)|" tests/app/menus.script > $(SMOKE_MENUS)/script
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_MENUS)/config WYE_TRASH_DIR=$(CURDIR)/$(SMOKE_MENUS)/trash \
		build/debug/wye --hidden --no-lsp --script $(SMOKE_MENUS)/script $(SMOKE_MENUS)/first \
		2> $(SMOKE_MENUS)/errors.txt; cat $(SMOKE_MENUS)/errors.txt; test ! -s $(SMOKE_MENUS)/errors.txt
	@printf 'alpha\nalpha\nback again' | cmp - $(SMOKE_MENUS)/first/a.txt
	@printf 'created from the tree!' | cmp - $(SMOKE_MENUS)/first/made/renamed.txt
	@printf 'a.txtother\n' | cmp - $(SMOKE_MENUS)/second/other.txt
	@test ! -e $(SMOKE_MENUS)/first/made/new.txt && test ! -e $(SMOKE_MENUS)/first/b.txt \
		&& test -f $(SMOKE_MENUS)/trash/b.txt && grep -q second $(SMOKE_MENUS)/config/recent.json \
		&& echo "smoke-menus: ok"

SMOKE_PREVIEW := build/smoke-preview
# A square of one color, and four pixels of that color in a row as a screenshot holds them
# (blue, green, red, alpha, in hexadecimal): the preview of the SVG is looked for in two
# screenshots, which must be newer than the picture copied for the run.
SMOKE_SVG := <svg xmlns="http://www.w3.org/2000/svg" width="120" height="120"><rect width="120" height="120" fill="\#%s"/></svg>\n
SMOKE_RED := 0000ffff0000ffff0000ffff0000ffff
SMOKE_GREEN := 00ff00ff00ff00ff00ff00ff00ff00ff
SMOKE_HEX = od -An -v -tx1 $(SMOKE_PREVIEW)/svg-$(1).bmp | tr -d ' \n'
smoke-preview: debug
	@mkdir -p $(SMOKE_PREVIEW)/project $(SMOKE_PREVIEW)/config
	@cp tests/data/preview/picture.png $(SMOKE_PREVIEW)/project/picture.png
	@printf -- '- [ ] one\n- [ ] two\n' > $(SMOKE_PREVIEW)/project/notes.md
	@printf '$(SMOKE_SVG)' ff0000 >$(SMOKE_PREVIEW)/project/shape.svg
	@rm -f $(SMOKE_PREVIEW)/project/copied.txt
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_PREVIEW)/config build/debug/wye --hidden --no-lsp --no-session \
		--script tests/app/preview.script $(SMOKE_PREVIEW)/project
	@cmp tests/data/preview/picture.png $(SMOKE_PREVIEW)/project/picture.png
	@printf -- 'one\ntwo\nthree' | cmp - $(SMOKE_PREVIEW)/project/copied.txt
	@printf -- '# Title\n\n- [x] one\n- [ ] two\n- [ ] three\n' | cmp - $(SMOKE_PREVIEW)/project/notes.md
	@printf '$(SMOKE_SVG)' 00ff00 | cmp - $(SMOKE_PREVIEW)/project/shape.svg
	@test $(SMOKE_PREVIEW)/svg-before.bmp -nt $(SMOKE_PREVIEW)/project/picture.png
	@test $(SMOKE_PREVIEW)/svg-after.bmp -nt $(SMOKE_PREVIEW)/project/picture.png
	@$(call SMOKE_HEX,before) | grep -q $(SMOKE_RED)
	@! $(call SMOKE_HEX,before) | grep -q $(SMOKE_GREEN)
	@$(call SMOKE_HEX,after) | grep -q $(SMOKE_GREEN)
	@! $(call SMOKE_HEX,after) | grep -q $(SMOKE_RED) \
		&& echo "smoke-preview: ok"

# The keystrokes overlay: with the default settings; turned on by settings.json with
# every key and the clicks; and with a font of the settings, one that exists and one that
# does not. The bubbles and the font are compared as text.
KEYCAST_RUNS := default all courier missing
smoke-keycast: debug
	$(eval KEYCAST_RUN := $(CURDIR)/build/smoke-keycast/$(shell date +%s))
	@for run in $(KEYCAST_RUNS); do mkdir -p $(KEYCAST_RUN)/$$run/project $(KEYCAST_RUN)/$$run/config; \
		printf 'one\ntwo\n' > $(KEYCAST_RUN)/$$run/project/notes.txt; done
	@printf '{ "keystrokes": { "show": true, "mode": "all", "mouse_clicks": true, "font_size": 24, "keystroke_delay": 10 } }\n' \
		> $(KEYCAST_RUN)/all/config/settings.json
	@printf '{ "keystrokes": { "show": true, "font": "Courier New" } }\n' > $(KEYCAST_RUN)/courier/config/settings.json
	@printf '{ "keystrokes": { "show": true, "font": "No Such Font Wye" } }\n' > $(KEYCAST_RUN)/missing/config/settings.json
	@sed "s|@DIR@|$(KEYCAST_RUN)/default|" tests/app/keycast.script > $(KEYCAST_RUN)/default/script
	@sed "s|@DIR@|$(KEYCAST_RUN)/all|" tests/app/keycast-all.script > $(KEYCAST_RUN)/all/script
	@for run in courier missing; do \
		sed "s|@DIR@|$(KEYCAST_RUN)/$$run|" tests/app/keycast-font.script > $(KEYCAST_RUN)/$$run/script; done
	@for run in $(KEYCAST_RUNS); do \
		WYE_CONFIG_DIR=$(KEYCAST_RUN)/$$run/config build/debug/wye --hidden --no-lsp --no-session \
			--script $(KEYCAST_RUN)/$$run/script $(KEYCAST_RUN)/$$run/project 2> $(KEYCAST_RUN)/$$run/errors.txt; \
		cat $(KEYCAST_RUN)/$$run/errors.txt; test ! -s $(KEYCAST_RUN)/$$run/errors.txt || exit 1; done
	@for f in off commands faded hidden menu; do \
		cmp tests/app/keycast-$$f.expected $(KEYCAST_RUN)/default/$$f.txt || exit 1; done
	@grep -q '^keystrokes: on$$' $(KEYCAST_RUN)/all/start.txt && grep -q '^bubble: .*P' $(KEYCAST_RUN)/all/start.txt
	@cmp tests/app/keycast-all.expected $(KEYCAST_RUN)/all/all.txt
	@cmp tests/app/keycast-all-off.expected $(KEYCAST_RUN)/all/off.txt
	@grep -q '^font: 16 pt, .*Courier New' $(KEYCAST_RUN)/courier/font.txt || { cat $(KEYCAST_RUN)/courier/font.txt; exit 1; }
	@cmp tests/app/keycast-missing.expected $(KEYCAST_RUN)/missing/font.txt
	@for f in default/commands all/all courier/font missing/font; do test -s $(KEYCAST_RUN)/$$f.bmp || exit 1; done
	@echo "smoke-keycast: ok"

# The panels toured with the tree a screen reader is given: every control has a name.
SMOKE_A11Y := build/smoke-a11y
smoke-a11y: debug
	@mkdir -p $(SMOKE_A11Y)/project/src $(SMOKE_A11Y)/config
	@printf '# Notes\n\nSome notes.\n' > $(SMOKE_A11Y)/project/notes.md
	@printf 'int main(void) { return 0; }\n' > $(SMOKE_A11Y)/project/src/main.c
	@printf '{ "accessibility": { "screen_reader": "on" } }\n' > $(SMOKE_A11Y)/config/settings.json
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_A11Y)/config build/debug/wye --hidden --no-lsp --no-session \
		--script tests/app/a11y.script $(SMOKE_A11Y)/project
	@echo "smoke-a11y: ok"

# A replacement across 20 files, in one multibuffer.
SMOKE_SEARCH := build/smoke-search
smoke-search: debug
	@mkdir -p $(SMOKE_SEARCH)/project/src $(SMOKE_SEARCH)/config
	@for i in $$(seq -w 1 20); do \
		printf "line one\\nint f$$i old_name;\\nline three\\nfour\\nfive\\nsix\\nseven\\neight\\n" \
			> $(SMOKE_SEARCH)/project/src/f$$i.c; done
	@printf 'old_name stays\n' > $(SMOKE_SEARCH)/project/src/skip.c
	@printf 'old_name stays\n' > $(SMOKE_SEARCH)/project/other.c
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_SEARCH)/config build/debug/wye --hidden --no-lsp --no-session \
		--script tests/app/search.script $(SMOKE_SEARCH)/project
	@test $$(grep -l new_name $(SMOKE_SEARCH)/project/src/*.c | wc -l) -eq 20
	@test $$(grep -l old_name $(SMOKE_SEARCH)/project/src/*.c $(SMOKE_SEARCH)/project/*.c | wc -l) -eq 2
	@grep -q 'new_name unsaved' $(SMOKE_SEARCH)/project/src/f07.c
	@grep -q 'f03 new_name; // keptX' $(SMOKE_SEARCH)/project/src/f03.c && echo "smoke-search: ok"

# The terminal, with a plain sh. Every run has a folder of its own.
smoke-terminal: debug
	$(eval TERM_RUN := build/smoke-terminal/$(shell date +%s))
	@mkdir -p $(TERM_RUN)/project/.wye $(TERM_RUN)/config
	@cp tests/app/terminal-tasks.json $(TERM_RUN)/project/.wye/tasks.json
	@sed "s|@DIR@|$(TERM_RUN)|" tests/app/terminal.script > $(TERM_RUN)/script
	SHELL=/bin/sh WYE_CONFIG_DIR=$(CURDIR)/$(TERM_RUN)/config build/debug/wye --hidden --no-lsp \
		--no-session --script $(TERM_RUN)/script $(TERM_RUN)/project
	@grep -q one-42 $(TERM_RUN)/project/typed.txt
	@grep -q 'from vi' $(TERM_RUN)/project/vi.txt
	@grep -Eq 'size [1-9][0-9]* [1-9][0-9]+' $(TERM_RUN)/project/size.txt
	@grep -q task $(TERM_RUN)/project/task.txt && echo "smoke-terminal: ok"

# Tests run from the gutter, on a Go module made for the run. Go's cache stays in the run's
# folder, and no toolchain is downloaded. Build the module before the first timed wait so
# that compiling Go's standard library from scratch cannot use up the wait for a test result.
smoke-tests: debug
	$(eval TESTS_RUN := $(CURDIR)/build/smoke-tests/$(shell date +%s))
	@if ! command -v go >/dev/null; then echo "smoke-tests: skipped, go is not installed"; \
		exit 0; fi; \
	mkdir -p $(TESTS_RUN)/project $(TESTS_RUN)/config $(TESTS_RUN)/gocache && \
	printf 'module example.com/m\n\ngo 1.21\n' > $(TESTS_RUN)/project/go.mod && \
	cp tests/data/tests/math_test.go tests/data/tests/math.go $(TESTS_RUN)/project/ && \
	sed "s|@DIR@|$(TESTS_RUN)|" tests/app/tests.script > $(TESTS_RUN)/script && \
	export GOCACHE=$(TESTS_RUN)/gocache GOTOOLCHAIN=local GOFLAGS=-mod=mod && \
	go -C $(TESTS_RUN)/project test -run '^$$' . && \
	SHELL=/bin/sh WYE_CONFIG_DIR=$(TESTS_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(TESTS_RUN)/script $(TESTS_RUN)/project && echo "smoke-tests: ok"

# Git, on a repository made for the run.
GIT_PLAIN := GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null
smoke-git: debug
	$(eval GIT_RUN := $(CURDIR)/build/smoke-git/$(shell date +%s))
	@mkdir -p $(GIT_RUN)/project $(GIT_RUN)/config
	@seq -f 'int line%g;' 1 40 > $(GIT_RUN)/project/a.c
	@cd $(GIT_RUN)/project && export $(GIT_PLAIN) && git init -q -b main && \
		git config user.name Test && git config user.email test@example.com && \
		git add a.c && git commit -q -m Start && echo new > b.txt
	@sed "s|@DIR@|$(GIT_RUN)|" tests/app/git.script > $(GIT_RUN)/script
	$(GIT_PLAIN) WYE_CONFIG_DIR=$(GIT_RUN)/config build/debug/wye --hidden --no-lsp \
		--no-session --script $(GIT_RUN)/script $(GIT_RUN)/project
	@cd $(GIT_RUN)/project && test "$$(git log --format=%s | tr '\n' '|')" = "The rest|First change|Start|"
	@cd $(GIT_RUN)/project && test "$$(git log -1 --format=%b HEAD~1)" = "With a body."
	@cd $(GIT_RUN)/project && git show HEAD~1:a.c | grep -q first && ! git show HEAD~1:a.c | grep -q last
	@cd $(GIT_RUN)/project && git show HEAD:a.c | grep -q last && git show HEAD:b.txt | grep -q new
	@cd $(GIT_RUN)/project && test "$$(git branch --show-current)" = topic
	@cd $(GIT_RUN)/project && test -z "$$(git status --porcelain)" && echo "smoke-git: ok"

# The review of a change: a branch against main, with a change left in the working tree.
smoke-review: debug
	$(eval REVIEW_RUN := $(CURDIR)/build/smoke-review/$(shell date +%s))
	@mkdir -p $(REVIEW_RUN)/project/src $(REVIEW_RUN)/config
	@cd $(REVIEW_RUN)/project && export $(GIT_PLAIN) && git init -q -b main && \
		git config user.name "Ada Test" && git config user.email test@example.com && \
		seq -f 'int line%g = 0;' 1 60 > a.c && echo gone > old.txt && \
		printf 'static int helper(int x) {\n    return x + 1;\n}\n' > src/util.c && \
		git add -A && git commit -q -m Start && git switch -q -c topic && \
		sed -i.bak -e 's/int line10 = 0;/int line10 = 42;/' -e 's/int line50 = 0;/long line50 = 7;/' a.c && \
		echo 'int extra = 1;' >> a.c && rm a.c.bak && printf 'int fresh(void) {\n    return 3;\n}\n' > src/new.c && \
		git rm -q old.txt && git add -A && git commit -q -m Topic && \
		sed -i.bak 's/return x + 1;/return x + 2;/' src/util.c && rm src/util.c.bak
	@sed "s|@DIR@|$(REVIEW_RUN)|" tests/app/review.script > $(REVIEW_RUN)/script
	$(GIT_PLAIN) WYE_CONFIG_DIR=$(REVIEW_RUN)/config build/debug/wye --hidden --no-lsp \
		--no-session --script $(REVIEW_RUN)/script $(REVIEW_RUN)/project 2> $(REVIEW_RUN)/errors.txt; \
		cat $(REVIEW_RUN)/errors.txt; test ! -s $(REVIEW_RUN)/errors.txt
	@grep -q 'helper(int x) { // checked' $(REVIEW_RUN)/project/src/util.c
	@cat $(REVIEW_RUN)/config/data/review/*.json > $(REVIEW_RUN)/store.json
	@grep -q '"paths":\["a.c","src/util.c","old.txt"\]' $(REVIEW_RUN)/store.json
	@grep -q '"resolved":true,"replies":\[{"author":"Ada Test","text":"Agreed."' $(REVIEW_RUN)/store.json
	@grep -q '"path":"old.txt","side":"old"' $(REVIEW_RUN)/store.json
	@grep -q '"text":"This should stay zero."' $(REVIEW_RUN)/store.json
	@grep -q '"title":"src"' $(REVIEW_RUN)/store.json
	@test "$$(ls $(REVIEW_RUN)/config/data/review/*.json | wc -l)" -eq 2
	@grep -q '"paths":\["a.c"\]' $(REVIEW_RUN)/store.json && echo "smoke-review: ok"

# Two files compared from the command line, with wye --diff: the new one edited and saved
# through the comparison, the old one left as it was.
smoke-compare: debug
	$(eval COMPARE_RUN := $(CURDIR)/build/smoke-compare/$(shell date +%s))
	@mkdir -p $(COMPARE_RUN)/config && cp -R tests/app/fixtures/compare $(COMPARE_RUN)/project
	@cp $(COMPARE_RUN)/project/old.txt $(COMPARE_RUN)/old.orig
	cd $(COMPARE_RUN)/project && WYE_CONFIG_DIR=$(COMPARE_RUN)/config $(CURDIR)/build/debug/wye \
		--hidden --no-lsp --no-session --script $(CURDIR)/tests/app/compare.script \
		--diff old.txt new.txt $(COMPARE_RUN)/project 2> $(COMPARE_RUN)/errors.txt; \
		cat $(COMPARE_RUN)/errors.txt; test ! -s $(COMPARE_RUN)/errors.txt
	@cmp -s $(COMPARE_RUN)/old.orig $(COMPARE_RUN)/project/old.txt
	@grep -qx 'line 3 changed again' $(COMPARE_RUN)/project/new.txt && echo "smoke-compare: ok"

# The debugger: a scripted debug adapter, so the outcome is always the same.
smoke-debug: debug
	$(eval DEBUG_RUN := $(CURDIR)/build/smoke-debug/$(shell date +%s))
	@mkdir -p $(DEBUG_RUN)/project/.wye $(DEBUG_RUN)/config
	@seq -f 'int line%g;' 1 10 > $(DEBUG_RUN)/project/prog.c
	@printf '// What to debug.\n[{ "label": "fake", "command": ["%s"], "program": "prog.c" }]\n' \
		$(CURDIR)/build/debug/fake_dap > $(DEBUG_RUN)/project/.wye/debug.json
	@sed "s|@DIR@|$(DEBUG_RUN)|" tests/app/debug.script > $(DEBUG_RUN)/script
	WYE_CONFIG_DIR=$(DEBUG_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(DEBUG_RUN)/script $(DEBUG_RUN)/project 2> $(DEBUG_RUN)/errors.txt; \
		cat $(DEBUG_RUN)/errors.txt; test ! -s $(DEBUG_RUN)/errors.txt
	@grep -q '^break: prog.c:3$$' $(DEBUG_RUN)/before.txt && grep -q '^break: prog.c:8$$' $(DEBUG_RUN)/before.txt
	@grep -q '^state: stopped: breakpoint' $(DEBUG_RUN)/stop1.txt
	@grep -q '^frame: \* main prog.c:3$$' $(DEBUG_RUN)/stop1.txt && grep -q '^mark: prog.c:3$$' $(DEBUG_RUN)/stop1.txt
	@grep -q '^var:   counter = 3$$' $(DEBUG_RUN)/stop1.txt && grep -q '^break: prog.c:3 placed$$' $(DEBUG_RUN)/stop1.txt
	@grep -q '^state: stopped: step' $(DEBUG_RUN)/stop2.txt && grep -q '^mark: prog.c:4$$' $(DEBUG_RUN)/stop2.txt
	@grep -q '^watch: counter \* 2 = 8$$' $(DEBUG_RUN)/stop2.txt && grep -q '^var:     x = 40$$' $(DEBUG_RUN)/stop2.txt
	@grep -q '^break: prog.c:9 placed$$' $(DEBUG_RUN)/stop2.txt && ! grep -q 'prog.c:8' $(DEBUG_RUN)/stop2.txt
	@grep -q '^mark: prog.c:9$$' $(DEBUG_RUN)/stop3.txt && grep -q '^var:   counter = 9$$' $(DEBUG_RUN)/stop3.txt
	@grep -q '^state: exited with code 3$$' $(DEBUG_RUN)/end.txt && ! grep -q '^frame' $(DEBUG_RUN)/end.txt
	@printf 'hello from the program\ncounter\n4\nnonsense\nerror: no such thing\nthe program is done\n' > $(DEBUG_RUN)/console.expected
	@sed -n '/^console:/,$$p' $(DEBUG_RUN)/end.txt | grep -E '^(hello|counter$$|4$$|nonsense|error|the program)' | cmp - $(DEBUG_RUN)/console.expected
	@grep -q '"rows":\[2,8\]' $(DEBUG_RUN)/config/debug/*.json && echo "smoke-debug: ok"

# A board on USB. tests/fake_board.c stands for it in the run's folder: its serial port is a
# pseudo-terminal, its bootloader drive a folder. The monitor shows what it prints; a task
# copies the firmware, the board is sent to its bootloader, takes the file and starts again.
smoke-device: debug
	$(eval DEVICE_RUN := $(CURDIR)/build/smoke-device/$(shell date +%s))
	@mkdir -p $(DEVICE_RUN)/project/.wye $(DEVICE_RUN)/config
	@printf 'not firmware\n' > $(DEVICE_RUN)/project/README.md
	@printf '[{"label": "deploy", "command": "cp %s firmware.uf2", "flash": "firmware.uf2", "monitor": true}]\n' \
		$(CURDIR)/tests/data/device/blink.uf2 > $(DEVICE_RUN)/project/.wye/tasks.json
	@sed "s|@DIR@|$(DEVICE_RUN)|" tests/app/device.script > $(DEVICE_RUN)/script
	@build/debug/fake_board $(DEVICE_RUN)/board --stay & BOARD=$$!; \
	trap 'kill $$BOARD 2> /dev/null' EXIT; \
	for i in $$(seq 100); do test -s $(DEVICE_RUN)/board/ready && break; sleep 0.1; done; \
	SHELL=/bin/sh WYE_DEVICES_DIR=$(DEVICE_RUN)/board WYE_CONFIG_DIR=$(DEVICE_RUN)/config \
		build/debug/wye --hidden --no-lsp --no-session --script $(DEVICE_RUN)/script \
		$(DEVICE_RUN)/project 2> $(DEVICE_RUN)/errors.txt; STATUS=$$?; \
	cat $(DEVICE_RUN)/errors.txt; test $$STATUS -eq 0 && test ! -s $(DEVICE_RUN)/errors.txt
	@cmp $(DEVICE_RUN)/board/flashed.uf2 tests/data/device/blink.uf2
	@grep -q '^2$$' $(DEVICE_RUN)/board/ready
	@test ! -e $(DEVICE_RUN)/board/volumes/FAKE-UF2 && echo "smoke-device: ok"

# Debugging through gdb. tests/fake_gdb.c stands for gdb, the probe and the board; the
# adapter between it and the editor is the real one (wye-gdb). The configuration starts a
# gdb server too, which has to be gone when the session is over.
smoke-gdb: debug
	$(eval GDB_RUN := $(CURDIR)/build/smoke-gdb/$(shell date +%s))
	@mkdir -p $(GDB_RUN)/project/.wye $(GDB_RUN)/config
	@seq -f 'int line%g;' 1 10 > $(GDB_RUN)/project/prog.c
	@printf 'not really a program\n' > $(GDB_RUN)/project/prog.elf
	@cp tests/data/device/board.svd $(GDB_RUN)/project/board.svd
	@printf '[{ "label": "board", "adapter": "gdb-mi", "gdb": "%s", "program": "prog.elf",\n  "server": "echo $$$$ > server.pid; echo probe ready; exec sleep 600",\n  "target": "localhost:3333", "connectCommands": ["monitor reset halt"], "load": true,\n  "svd": "board.svd" }]\n' \
		$(CURDIR)/build/debug/fake_gdb > $(GDB_RUN)/project/.wye/debug.json
	@sed "s|@DIR@|$(GDB_RUN)|" tests/app/gdb.script > $(GDB_RUN)/script
	WYE_CONFIG_DIR=$(GDB_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(GDB_RUN)/script $(GDB_RUN)/project 2> $(GDB_RUN)/errors.txt; \
		cat $(GDB_RUN)/errors.txt; test ! -s $(GDB_RUN)/errors.txt
	@grep -q '^state: stopped: breakpoint$$' $(GDB_RUN)/stop1.txt && grep -q '^frame: \* main prog.c:3$$' $(GDB_RUN)/stop1.txt
	@grep -q '^var:   counter = 3$$' $(GDB_RUN)/stop1.txt && grep -q '^break: prog.c:3 placed$$' $(GDB_RUN)/stop1.txt
	@grep -q '^var: Peripherals$$' $(GDB_RUN)/stop1.txt && ! grep -q 'TIMER' $(GDB_RUN)/stop1.txt
	@printf 'probe ready\ntarget halted due to debug-request\nLoading section .text, 800 bytes\nLoading section .data, 200 bytes\nWrote 1000 bytes to the target.\n' > $(GDB_RUN)/console.expected
	@sed -n '/^probe ready/,$$p' $(GDB_RUN)/stop1.txt | cmp - $(GDB_RUN)/console.expected
	@grep -q '^var:   sp = 0x20001000$$' $(GDB_RUN)/stop2.txt && grep -q '^var:     COUNT = 0x07060504$$' $(GDB_RUN)/stop2.txt
	@grep -q '^var:     CLEAR = <write-only>$$' $(GDB_RUN)/stop2.txt && grep -q '^var:       ENABLE \[0\] = 0$$' $(GDB_RUN)/stop2.txt
	@grep -q '^state: stopped: pause$$' $(GDB_RUN)/stop3.txt && grep -q '^frame: \* loop prog.c:10$$' $(GDB_RUN)/stop3.txt
	@grep -q '^frame:   main prog.c:5$$' $(GDB_RUN)/stop3.txt && grep -q '^Line 4 of "prog.c".$$' $(GDB_RUN)/stop3.txt
	@! grep -q '^frame' $(GDB_RUN)/end.txt && grep -q '^-target-detach$$' $(GDB_RUN)/project/gdb.log
	@grep -q '^-target-download$$' $(GDB_RUN)/project/gdb.log && ! grep -q 'data-read-memory-bytes 0x40000008' $(GDB_RUN)/project/gdb.log
	@! kill -0 $$(cat $(GDB_RUN)/project/server.pid) 2> /dev/null && echo "smoke-gdb: ok"

# Collaboration: host, guest and relay on this machine.
# Three processes: the relay, the host's window and the guest's. Both type in
# one file while the relay hangs up on them four times; the guest then edits a
# second file, and the host writes both. What the host has on disk and what
# the guest was looking at must be the same bytes. The host takes its picture when it
# sees the guest's first edit. Wait for that before disconnecting them, even on a slow start.
smoke-collab: debug
	$(eval COLLAB_RUN := $(CURDIR)/build/smoke-collab/$(shell date +%s))
	@mkdir -p $(COLLAB_RUN)/host $(COLLAB_RUN)/guest $(COLLAB_RUN)/config-host $(COLLAB_RUN)/config-guest
	@printf 'shared start\n' > $(COLLAB_RUN)/host/shared.txt
	@printf 'notes of the host\n' > $(COLLAB_RUN)/host/notes.txt
	@printf '{"collab": {"name": "Grace"}}\n' > $(COLLAB_RUN)/config-guest/settings.json
	@sed "s|@DIR@|$(COLLAB_RUN)|" tests/app/collab-host.script > $(COLLAB_RUN)/host.script
	@sed "s|@DIR@|$(COLLAB_RUN)|" tests/app/collab-guest.script > $(COLLAB_RUN)/guest.script
	@build/debug/wye-relay --bind 127.0.0.1 --port 0 --port-file $(COLLAB_RUN)/port > $(COLLAB_RUN)/relay.log 2>&1 & RELAY=$$!; \
	trap 'kill $$RELAY 2> /dev/null' EXIT; \
	for i in $$(seq 100); do test -s $(COLLAB_RUN)/port && break; sleep 0.1; done; \
	printf '{"collab": {"relay": "127.0.0.1:%s", "name": "Ada"}}\n' $$(cat $(COLLAB_RUN)/port) > $(COLLAB_RUN)/config-host/settings.json; \
	WYE_CONFIG_DIR=$(COLLAB_RUN)/config-host WYE_COLLAB_INVITE_FILE=$(COLLAB_RUN)/invitation build/debug/wye --hidden --no-lsp \
		--no-session --script $(COLLAB_RUN)/host.script $(COLLAB_RUN)/host 2> $(COLLAB_RUN)/host.err & HOST=$$!; \
	for i in $$(seq 200); do test -s $(COLLAB_RUN)/invitation && break; sleep 0.1; done; \
	WYE_CONFIG_DIR=$(COLLAB_RUN)/config-guest build/debug/wye --hidden --no-lsp \
		--no-session --script $(COLLAB_RUN)/guest.script $(COLLAB_RUN)/guest 2> $(COLLAB_RUN)/guest.err & GUEST=$$!; \
	for i in $$(seq 200); do test -s $(COLLAB_RUN)/host-panel.bmp && break; sleep 0.1; done; \
	for i in 1 2 3 4; do kill -USR1 $$RELAY; sleep 2; done; \
	wait $$GUEST; wait $$HOST; \
	cat $(COLLAB_RUN)/host.err $(COLLAB_RUN)/guest.err; test ! -s $(COLLAB_RUN)/host.err && test ! -s $(COLLAB_RUN)/guest.err
	@test $$(grep -c 'hanging up on 2 connections' $(COLLAB_RUN)/relay.log) -ge 3
	@test $$(grep -c 'host line' $(COLLAB_RUN)/host/shared.txt) -eq 24 && test $$(grep -c 'guest line' $(COLLAB_RUN)/host/shared.txt) -eq 24
	@grep -q 'the guest was here' $(COLLAB_RUN)/host/notes.txt && test ! -e $(COLLAB_RUN)/guest/shared.txt
	@cmp $(COLLAB_RUN)/host/shared.txt $(COLLAB_RUN)/guest/guest-copy.txt && echo "smoke-collab: ok"

# Remote development (Open Remote Project) against tests/fake_remote, which stands in for ssh
# and docker and runs wye-host --stdio here. The file must be saved on the far side by both
# transports, the terminal must open in the far folder, and the invitation, which carries the
# secret, must never be on a command line.
smoke-remote: debug
	$(eval REMOTE_RUN := $(CURDIR)/build/smoke-remote/$(shell date +%s))
	@mkdir -p $(REMOTE_RUN)/far $(REMOTE_RUN)/project $(REMOTE_RUN)/config
	@printf 'far away\n' > $(REMOTE_RUN)/far/code.txt
	@printf '{"remote": {"ssh": "%s", "docker": "%s", "host_command": "%s", "servers": false}}\n' \
		$(CURDIR)/build/debug/fake_remote $(CURDIR)/build/debug/fake_remote \
		$(CURDIR)/build/debug/wye-host > $(REMOTE_RUN)/config/settings.json
	@sed "s|@DIR@|$(REMOTE_RUN)|" tests/app/remote.script > $(REMOTE_RUN)/script
	@SHELL=/bin/sh WYE_FAKE_REMOTE_LOG=$(REMOTE_RUN)/transport-args.txt \
		WYE_CONFIG_DIR=$(REMOTE_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(REMOTE_RUN)/script $(REMOTE_RUN)/project 2> $(REMOTE_RUN)/errors.txt; \
	cat $(REMOTE_RUN)/errors.txt; test ! -s $(REMOTE_RUN)/errors.txt
	@test "$$(head -1 $(REMOTE_RUN)/far/code.txt)" = "edited from here"
	@grep -q '^container line$$' $(REMOTE_RUN)/far/code.txt
	@test "$$(cat $(REMOTE_RUN)/terminal-pwd.txt)" = "$(REMOTE_RUN)/far"
	@grep -q '^BatchMode=yes$$' $(REMOTE_RUN)/transport-args.txt \
		&& grep -q '^--stdio$$' $(REMOTE_RUN)/transport-args.txt
	@! grep -q 'wye://' $(REMOTE_RUN)/transport-args.txt && echo "smoke-remote: ok"

# The long version without windows: a relay, a host and three guests as five
# processes, random edits, undo and redo on three files, the relay and the
# guests themselves cutting connections all along. Texts are compared at the end.
collab-soak: debug
	build/debug/collab_soak $(DURATION)

# The agent: a scripted model, no network.
# The key is the one the scripted model asks for; nothing here is a secret.
# C5: a shell script starts a thread in a worktree of its own through the control socket, waits
# for it, and gets its answer and the diff of what it proposed; the project stays as it was.
smoke-control: debug
	$(eval CTL_RUN := $(CURDIR)/build/smoke-control/$(shell date +%s))
	@mkdir -p $(CTL_RUN)/project/sub $(CTL_RUN)/config
	@seq -f 'line %02g' 1 20 > $(CTL_RUN)/project/a.txt
	@printf 'alpha\nbeta\ngamma\n' > $(CTL_RUN)/project/sub/b.txt
	@cd $(CTL_RUN)/project && git init -q -b main && git add -A && \
		git -c user.name=Wye -c user.email=test@example.invalid -c commit.gpgsign=false \
		-c core.hooksPath=/dev/null commit -q -m start
	@printf 'wait-file %s/done\nquit\n' $(CTL_RUN) > $(CTL_RUN)/script
	@build/debug/fake_model --stay --port-file $(CTL_RUN)/port > /dev/null & model=$$!; \
	trap "kill $$model" EXIT; \
	for i in $$(seq 100); do test -s $(CTL_RUN)/port && break; sleep 0.1; done; \
	printf '{ "ai": { "base_url": "http://127.0.0.1:%s" }, "inline_blame": false }\n' \
		"$$(cat $(CTL_RUN)/port)" > $(CTL_RUN)/config/settings.json; \
	ANTHROPIC_API_KEY=test-key WYE_CONFIG_DIR=$(CTL_RUN)/config WYE_DATA_DIR=$(CTL_RUN)/data \
		build/debug/wye --hidden --no-lsp --no-session --script $(CTL_RUN)/script \
		$(CTL_RUN)/project 2> $(CTL_RUN)/errors.txt & wye=$$!; \
	tests/app/control.sh $(CURDIR)/build/debug/wye $(CTL_RUN); status=$$?; \
	touch $(CTL_RUN)/done; wait $$wye; cat $(CTL_RUN)/errors.txt; \
	test $$status = 0 && test ! -s $(CTL_RUN)/errors.txt
	@grep -qxE 'idle|done' $(CTL_RUN)/state.txt \
		|| { echo "smoke-control: the wait ended as $$(cat $(CTL_RUN)/state.txt)"; exit 1; }
	@grep -qx 'Done: three files changed.' $(CTL_RUN)/answer.txt
	@grep -qx '+line 02 changed by the agent' $(CTL_RUN)/diff.txt
	@grep -qx -- '--- /dev/null' $(CTL_RUN)/diff.txt && grep -qx '+++ b/c.txt' $(CTL_RUN)/diff.txt
	@grep -q ' on wye/smoke-' $(CTL_RUN)/threads.txt
	@grep -qx 'ask' $(CTL_RUN)/mode.txt
	@grep -qx 'send: 1' $(CTL_RUN)/refused.txt && grep -qx 'nobody: 3' $(CTL_RUN)/refused.txt
	@grep -qx 'name: wye' $(CTL_RUN)/skill.txt
	@seq -f 'line %02g' 1 20 | cmp - $(CTL_RUN)/project/a.txt
	@test ! -e $(CTL_RUN)/project/c.txt
	@echo "smoke-control: ok"

# An agent's browser, with the scripted one: tests/app/browser.sh starts the model, Wye and the
# checks, and says what failed.
smoke-browser: debug
	@mkdir -p build/smoke-browser
	@tests/app/browser.sh $(CURDIR)/build/debug $(CURDIR)/build/smoke-browser/$(shell date +%s)

# browser/browser against a real browser of the Chromium family and the pages of
# tests/data/browser/site served on this machine. BROWSER names the program; without it the
# first one found is run. Not part of CI.
BROWSER ?=
browser: debug
	build/debug/browser_check tests/data/browser/site $(BROWSER)

smoke-agent: debug
	$(eval AGENT_RUN := $(CURDIR)/build/smoke-agent/$(shell date +%s))
	@mkdir -p $(AGENT_RUN)/project/sub $(AGENT_RUN)/config
	@seq -f 'line %02g' 1 20 > $(AGENT_RUN)/project/a.txt
	@printf 'alpha\nbeta\ngamma\n' > $(AGENT_RUN)/project/sub/b.txt
	@printf 'int y = 0;\n' > $(AGENT_RUN)/project/code.c
	@: > $(AGENT_RUN)/project/copied.txt
	@: > $(AGENT_RUN)/project/edited.txt
	@: > $(AGENT_RUN)/project/threads.txt
	@cp tests/data/png/gray8.png $(AGENT_RUN)/project/pic.png
	@cp icons/container.svg $(AGENT_RUN)/project/icon.svg
	@sed "s|@DIR@|$(AGENT_RUN)|" tests/app/agent.script > $(AGENT_RUN)/script
	@build/debug/fake_model --stay --port-file $(AGENT_RUN)/port > /dev/null & model=$$!; \
	trap "kill $$model" EXIT; \
	for i in $$(seq 100); do test -s $(AGENT_RUN)/port && break; sleep 0.1; done; \
	printf '{ "ai": { "base_url": "http://127.0.0.1:%s" }, "inline_blame": false }\n' \
		"$$(cat $(AGENT_RUN)/port)" > $(AGENT_RUN)/config/settings.json; \
	ANTHROPIC_API_KEY=test-key WYE_CONFIG_DIR=$(AGENT_RUN)/config \
		GIT_CEILING_DIRECTORIES=$(AGENT_RUN) build/debug/wye --hidden \
		--no-lsp --no-session --script $(AGENT_RUN)/script $(AGENT_RUN)/project \
		2> $(AGENT_RUN)/errors.txt; cat $(AGENT_RUN)/errors.txt; test ! -s $(AGENT_RUN)/errors.txt
	@seq -f 'line %02g' 1 20 | sed 's/^line 02$$/line 02 changed by the agent/' \
		| cmp - $(AGENT_RUN)/project/a.txt
	@printf 'alpha\nbeta, improved\ngamma\n' | cmp - $(AGENT_RUN)/project/sub/b.txt
	@printf 'a new file\nby the agent\n' | cmp - $(AGENT_RUN)/project/c.txt
	@head -1 $(AGENT_RUN)/project/copied.txt | grep -qx 'slow'
	@test "$$(tail -n +2 $(AGENT_RUN)/project/copied.txt | head -n 11)" = \
		"$$(printf '## You\n\nslow\n\n## Agent\n\nslowly does it\n\n## You\n\nedit three')" \
		|| { echo "smoke-agent: the copied thread is not as expected"; exit 1; }
	@grep -qx 'Done: three files changed.' $(AGENT_RUN)/project/copied.txt
	@grep -qx 'say hello' $(AGENT_RUN)/project/edited.txt \
		&& grep -q '^Hello, w' $(AGENT_RUN)/project/edited.txt \
		&& test -z "$$(grep 'edit again' $(AGENT_RUN)/project/edited.txt)" \
		|| { echo "smoke-agent: the edited message did not take the old one's place"; exit 1; }
	@grep -qx 'thread 12' $(AGENT_RUN)/project/threads.txt \
		&& test -z "$$(grep 'thread 11' $(AGENT_RUN)/project/threads.txt)" \
		|| { echo "smoke-agent: a twelfth thread was not opened"; exit 1; }
	@printf 'int y = 0;\nint x = 1 + 42;\nint z = 2 +' | cmp - $(AGENT_RUN)/project/code.c \
		&& echo "smoke-agent: ok"

# Edit predictions: the scripted model is started as llama-server on a Unix
# socket, offers an edit as ghost text, whole lines as ghost lines and a rename in a box;
# nothing is downloaded.
smoke-predict: debug
	$(eval PREDICT_RUN := $(CURDIR)/build/smoke-predict/$(shell date +%s))
	@mkdir -p $(PREDICT_RUN)/project $(PREDICT_RUN)/config
	@printf '#include <stdio.h>\n\nstruct Shape {\n    int w;\n    int h;\n};\n\nint area(struct Shape s) {\n    return s.w * s.h;\n}\n' \
		| tee $(PREDICT_RUN)/project/shapes.c > $(PREDICT_RUN)/project/kept.c
	@printf 'int renamed_value = 1;\nint keep = 2;\nint z = 3;\nint use = old_value;\nint more = old_value;\n' \
		> $(PREDICT_RUN)/project/names.c
	@printf 'int first_todo;\n' > $(PREDICT_RUN)/project/dismissed.c
	@printf 'int before;\n\nint after;\n' > $(PREDICT_RUN)/project/lines.c
	@printf 'load-ms 100\n' > $(PREDICT_RUN)/model.gguf
	@printf '{ "inline_blame": false, "edit_predictions": { "enabled": true, "model": "custom", "server_path": "%s", "custom": { "prompt_format": "sweep", "debounce_ms": 50, "model_path": "%s" } } }\n' \
		"$(CURDIR)/build/debug/fake_model" "$(PREDICT_RUN)/model.gguf" \
		> $(PREDICT_RUN)/config/settings.json
	@sed "s|@DIR@|$(PREDICT_RUN)|" tests/app/predict.script > $(PREDICT_RUN)/script
	WYE_CONFIG_DIR=$(PREDICT_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(PREDICT_RUN)/script $(PREDICT_RUN)/project \
		2> $(PREDICT_RUN)/errors.txt; cat $(PREDICT_RUN)/errors.txt; test ! -s $(PREDICT_RUN)/errors.txt
	@grep -q '    int depth;' $(PREDICT_RUN)/project/shapes.c
	@grep -q 'return s.w \* s.h;' $(PREDICT_RUN)/project/shapes.c
	@grep -q 'return s.w \* s.h \* s.depth;' $(PREDICT_RUN)/project/kept.c
	@test "$$(grep -c renamed_value $(PREDICT_RUN)/project/names.c)" = 3
	@grep -q 'first_todo' $(PREDICT_RUN)/project/dismissed.c
	@printf 'int before;\n// the area of a circle\ndouble circle_area(double r) {\n    return 3.14159 * r * r;\n}\nint after; // add a line here\nint added_line;\n' \
		| cmp -s - $(PREDICT_RUN)/project/lines.c
	@! pgrep -f "$(PREDICT_RUN)/model.gguf" > /dev/null && echo "smoke-predict: ok"

# Voice input against a scripted whisper-server (tests/fake_whisper.c started as the real one
# is) and a WAV file in place of the microphone: a dictation, three commands, words that are
# no command, and a recording dropped. The data folder is the run's: the server's log goes there.
smoke-voice: debug
	$(eval VOICE_RUN := $(CURDIR)/build/smoke-voice/$(shell date +%s))
	@mkdir -p $(VOICE_RUN)/project $(VOICE_RUN)/config $(VOICE_RUN)/data
	@printf 'one\ntwo\nthree\n' > $(VOICE_RUN)/project/notes.txt
	@cp tests/data/voice/speech.wav $(VOICE_RUN)/speech.wav
	@printf 'log %s\nload-ms 200\nreply Hello from the microphone.\nreply Go to line 3.\nreply Delete line.\nreply Save.\nreply Make it faster.\nreply Fallo più veloce.\n' \
		"$(VOICE_RUN)/requests.log" > $(VOICE_RUN)/model.txt
	@printf '{ "inline_blame": false, "voice": { "enabled": true, "server_path": "%s", "model_path": "%s", "silence_ms": 500 } }\n' \
		"$(CURDIR)/build/debug/fake_whisper" "$(VOICE_RUN)/model.txt" > $(VOICE_RUN)/config/settings.json
	@sed "s|@DIR@|$(VOICE_RUN)|" tests/app/voice.script > $(VOICE_RUN)/script
	WYE_CONFIG_DIR=$(VOICE_RUN)/config WYE_DATA_DIR=$(VOICE_RUN)/data build/debug/wye --hidden \
		--no-lsp --no-session --script $(VOICE_RUN)/script $(VOICE_RUN)/project \
		2> $(VOICE_RUN)/errors.txt; cat $(VOICE_RUN)/errors.txt; test ! -s $(VOICE_RUN)/errors.txt
	@printf 'one\ntwo\nHello from the microphone.' | cmp - $(VOICE_RUN)/project/notes.txt
	@test "$$(grep -c '^inference language=auto' $(VOICE_RUN)/requests.log)" = 5
	@test "$$(grep -c '^inference language=it' $(VOICE_RUN)/requests.log)" = 1
	@grep -q '^state idle$$' $(VOICE_RUN)/state.txt
	@grep -q '^setup ready$$' $(VOICE_RUN)/state.txt
	@! pgrep -f "$(VOICE_RUN)/model.txt" > /dev/null && echo "smoke-voice: ok"

# Screen recording with the system's encoder: the window, with the script's WAV file as its
# sound and a pause, then a tab. record_check reads the videos: each has a picture and a sound
# track. Then a 10-minute
# session with a pause is encoded without the editor, with the system's encoder and, where it is
# installed, with ffmpeg, and its picture and sound must end within 100 ms of each other.
smoke-record: debug
	$(eval RECORD_RUN := $(CURDIR)/build/smoke-record/$(shell date +%s))
	@mkdir -p $(RECORD_RUN)/project $(RECORD_RUN)/config $(RECORD_RUN)/videos
	@printf 'one\ntwo\nthree\n' > $(RECORD_RUN)/project/notes.txt
	@cp tests/data/voice/speech.wav $(RECORD_RUN)/speech.wav
	@printf '{ "inline_blame": false, "record": { "folder": "%s", "fps": 30 } }\n' \
		"$(RECORD_RUN)/videos" > $(RECORD_RUN)/config/settings.json
	@sed "s|@DIR@|$(RECORD_RUN)|" tests/app/record.script > $(RECORD_RUN)/script
	WYE_CONFIG_DIR=$(RECORD_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(RECORD_RUN)/script $(RECORD_RUN)/project/notes.txt \
		2> $(RECORD_RUN)/errors.txt; cat $(RECORD_RUN)/errors.txt; test ! -s $(RECORD_RUN)/errors.txt
	@grep -q '^error $$' $(RECORD_RUN)/window.txt && grep -q '^error $$' $(RECORD_RUN)/tab.txt
	@test "$$(ls $(RECORD_RUN)/videos | grep -c '^Wye Recording .*\.mp4$$')" = 2
	@build/debug/record_check "$$(sed -n 's/^file //p' $(RECORD_RUN)/window.txt)" \
		> $(RECORD_RUN)/window-tracks.txt && cat $(RECORD_RUN)/window-tracks.txt
	@grep -q '^video ' $(RECORD_RUN)/window-tracks.txt && grep -q '^audio 16000 Hz' $(RECORD_RUN)/window-tracks.txt
	@build/debug/record_check "$$(sed -n 's/^file //p' $(RECORD_RUN)/tab.txt)" \
		> $(RECORD_RUN)/tab-tracks.txt && cat $(RECORD_RUN)/tab-tracks.txt
	@grep -q '^video ' $(RECORD_RUN)/tab-tracks.txt && grep -q '^audio 16000 Hz' $(RECORD_RUN)/tab-tracks.txt
	build/debug/record_check --synthetic 600 $(RECORD_RUN)/synthetic.mp4 auto
	@if command -v ffmpeg > /dev/null; then \
		build/debug/record_check --synthetic 600 $(RECORD_RUN)/synthetic-ffmpeg.mp4 ffmpeg; fi
	@echo "smoke-record: ok"

# Edit predictions against a real model: downloads llama-server and the model into
# PREDICT_DATA when they are not there (1.5 GB for sweep-1.5b, 5.1 GB for zeta-2.1), then
# runs the cases of tests/data/predict/cases. LLAMA_SERVER names a server that is already
# installed. Needs the network; not part of CI.
MODEL ?= sweep-1.5b
PREDICT_DATA ?= $(CURDIR)/build/predict
predict: debug
	@mkdir -p $(PREDICT_DATA)
	build/debug/predict_check $(MODEL) $(PREDICT_DATA) tests/data/predict/cases $(LLAMA_SERVER)

# Extensions: an extension installed from a folder of the test.
# What it shows: a language Wye does not know, added without recompiling.
smoke-ext: debug
	$(eval EXT_RUN := $(CURDIR)/build/smoke-ext/$(shell date +%s))
	@mkdir -p $(EXT_RUN)/project $(EXT_RUN)/config $(EXT_RUN)/trash
	@printf '{"b": [1, true, "text"],   \n"a": null}\n' > $(EXT_RUN)/project/notes.quill
	@printf '{ "theme": "quill-night", "format_on_save": true }\n' > $(EXT_RUN)/config/settings.json
	@sed "s|@DIR@|$(EXT_RUN)|; s|@EXT@|$(CURDIR)/build/debug/test-extension/quill|" \
		tests/app/ext.script > $(EXT_RUN)/script
	WYE_TRASH_DIR=$(EXT_RUN)/trash WYE_CONFIG_DIR=$(EXT_RUN)/config build/debug/wye --hidden \
		--no-session --script $(EXT_RUN)/script $(EXT_RUN)/project \
		2> $(EXT_RUN)/errors.txt; cat $(EXT_RUN)/errors.txt; test ! -s $(EXT_RUN)/errors.txt
	@printf 'language plain text\nspans 0\nbackground #282c33\n' | cmp - $(EXT_RUN)/before.txt
	@printf 'language quill\nspans 6\nbackground #101a2c\n' | cmp - $(EXT_RUN)/installed.txt
	@printf '"a": null}\n{"b": [1, true, "text"],\n' | cmp - $(EXT_RUN)/project/notes.quill
	@cmp $(EXT_RUN)/before.txt $(EXT_RUN)/removed.txt
	@test ! -e $(EXT_RUN)/config/extensions/quill && test -f $(EXT_RUN)/trash/quill/extension.json \
		&& echo "smoke-ext: ok"

# Data sources: the Database panel, a table, a SQL console and its safety questions, against
# tests/fake_pg.c. The password is a placeholder the fake server asks for, not a secret; the
# last check is that it was written into no file, the script that types it aside.
smoke-db: debug
	$(eval DB_RUN := $(CURDIR)/build/smoke-db/$(shell date +%s))
	@mkdir -p $(DB_RUN)/project $(DB_RUN)/config $(DB_RUN)/trash
	@sed "s|@DIR@|$(DB_RUN)|" tests/app/db.script > $(DB_RUN)/script
	@build/debug/fake_pg --auth scram --password smoke-pass > $(DB_RUN)/port & pg=$$!; \
	trap "kill $$pg" EXIT; \
	for i in $$(seq 100); do test -s $(DB_RUN)/port && break; sleep 0.1; done; \
	port=$$(cat $(DB_RUN)/port); \
	printf '{ "inline_blame": false, "data_sources": {\n  "dev": { "host": "127.0.0.1", "port": %s, "database": "app", "user": "me#app", "password": "$$WYE_SMOKE_PG_PASSWORD", "color": "green" },\n  "ask": { "host": "127.0.0.1", "port": %s, "database": "app", "user": "me" },\n  "scratch": { "host": "127.0.0.1", "port": %s, "database": "app", "user": "me", "password": "$$WYE_SMOKE_PG_PASSWORD", "read_only": false, "production": true } } }\n' \
		$$port $$port $$port > $(DB_RUN)/config/settings.json; \
	PGPASSFILE=$(DB_RUN)/no-pgpass WYE_SMOKE_PG_PASSWORD=smoke-pass WYE_TRASH_DIR=$(DB_RUN)/trash \
		WYE_CONFIG_DIR=$(DB_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(DB_RUN)/script $(DB_RUN)/project 2> $(DB_RUN)/errors.txt; \
	cat $(DB_RUN)/errors.txt; test ! -s $(DB_RUN)/errors.txt
	@grep -q '^grid public.users rows=1000 complete counted' $(DB_RUN)/table.txt
	@grep -q '^count=1000$$' $(DB_RUN)/table.txt
	@grep -q '^view row=[1-9][0-9]*$$' $(DB_RUN)/table.txt
	@grep -q '^view row=[1-9][0-9]$$' $(DB_RUN)/grid-scrolled.txt
	@test "$$(head -1 $(DB_RUN)/project/users.json)" = "[" \
		&& test "$$(grep -c '^  {"id": ' $(DB_RUN)/project/users.json)" = 1000
	@test "$$(head -1 $(DB_RUN)/numbers.csv)" = n && test "$$(tail -1 $(DB_RUN)/numbers.csv)" = 1200 \
		&& test "$$(wc -l < $(DB_RUN)/numbers.csv | tr -d ' ')" = 1201 \
		&& test ! -e $(DB_RUN)/numbers.csv.part
	@grep -q '	NULL	' $(DB_RUN)/table.txt
	@grep -q '^grid public.users rows=5 complete' $(DB_RUN)/filtered.txt
	@grep -q '^996	user996@example.com' $(DB_RUN)/filtered.txt
	@grep -q '^source dev \[connected\]' $(DB_RUN)/final.txt
	@grep -q '^source ask \[connected\]' $(DB_RUN)/final.txt
	@grep -q 'dev> NOTICE: a notice from the server' $(DB_RUN)/final.txt
	@grep -q 'dev> NOTICE: approve this login at https://gate.example/login' $(DB_RUN)/final.txt
	@grep -q 'refused: UPDATE is not a statement that only reads.*"read_only": false' $(DB_RUN)/final.txt
	@grep -q 'ERROR 42P01: relation "missing_table" does not exist' $(DB_RUN)/final.txt
	@grep -q 'ERROR 57014: canceling statement' $(DB_RUN)/final.txt
	@grep -q 'scratch> DELETE FROM users  —  not run' $(DB_RUN)/final.txt
	@grep -q 'scratch> UPDATE users SET email = NULL WHERE id = 1  —  UPDATE 0' $(DB_RUN)/final.txt
	@grep -q '^changes=2 rows=2$$' $(DB_RUN)/edited.txt \
		&& grep -q '^1	new@example.com	' $(DB_RUN)/edited.txt \
		&& grep -q '^2	NULL	' $(DB_RUN)/edited.txt
	@grep -q 'scratch> 2 rows updated$$' $(DB_RUN)/final.txt
	@grep -q '^plan dev nodes=2 selected=1 compare=off baseline=none$$' $(DB_RUN)/plan-estimated.txt \
		&& grep -q '^  Seq Scan on orders  cost 800.00  rows 50$$' $(DB_RUN)/plan-estimated.txt
	@grep -q '^Sort  self 80.0 ms  total 480 ms .*\[disk\]  | was cost 950.00 (same)$$' $(DB_RUN)/plan-before.txt \
		&& grep -q '^  Seq Scan on orders .*\[slow\]  \[estimate under x100\]  \[filter\]' $(DB_RUN)/plan-before.txt \
		&& grep -q '^  ! The filter read 100.0k rows to keep 5000' $(DB_RUN)/plan-before.txt
	@grep -q '^plan dev nodes=2 selected=1 compare=on baseline=previous$$' $(DB_RUN)/plan-after.txt \
		&& grep -q 'before 481 ms (-99%)' $(DB_RUN)/plan-after.txt \
		&& grep -q '^Limit .*  | new$$' $(DB_RUN)/plan-after.txt \
		&& grep -q '^  Index Scan using orders_total_idx on orders .*  | was Seq Scan on orders, self 400 ms (-99%)$$' $(DB_RUN)/plan-after.txt \
		&& grep -q '^gone: Sort$$' $(DB_RUN)/plan-after.txt \
		&& grep -q '^  Before: Seq Scan on orders, 400 ms in itself (-99%)$$' $(DB_RUN)/plan-after.txt
	@grep -q '^plan dev nodes=2 selected=0 compare=on baseline=kept$$' $(DB_RUN)/plan-kept.txt
	@grep -q 'dev> EXPLAIN ANALYZE SELECT \* FROM orders WHERE total > 10 ORDER BY total DESC  —  plan · ' $(DB_RUN)/final.txt \
		&& grep -q 'dev> EXPLAIN ANALYZE UPDATE users SET email = NULL  —  refused: ANALYZE runs the statement' $(DB_RUN)/final.txt \
		&& grep -q 'FROM Ymissing_table' $(DB_RUN)/config/consoles/dev.sql
	@grep -q '^ModifyTable on users  self 1.00 ms' $(DB_RUN)/plan-write.txt
	@grep -q '^in_transaction$$' $(DB_RUN)/plan-rolled-back.txt && grep -q '^f$$' $(DB_RUN)/plan-rolled-back.txt
	@grep -q 'FROM Xmissing_table' $(DB_RUN)/config/consoles/dev.sql
	@grep -q '^panel top=[1-9][0-9]* selected=0$$' $(DB_RUN)/scrolled.txt
	@# The other engines, one source each: SQLite in the real sqlite3 program, MySQL and SQL
	@# Server against their stand-ins.
	@mkdir -p $(DB_RUN)/engines/project/data $(DB_RUN)/engines/config
	@sqlite3 $(DB_RUN)/engines/project/data/app.db "CREATE TABLE users(id INTEGER PRIMARY KEY, \
		email TEXT); WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 30) \
		INSERT INTO users SELECT i, 'user' || i || '@example.com' FROM n; \
		CREATE VIEW active_users AS SELECT id FROM users;"
	@build/debug/fake_mysql --password smoke-pass > $(DB_RUN)/engines/mysql.port & my=$$!; \
	build/debug/fake_mssql --password smoke-pass > $(DB_RUN)/engines/mssql.port & ms=$$!; \
	trap "kill $$my $$ms" EXIT; \
	for i in $$(seq 600); do test -s $(DB_RUN)/engines/mysql.port && \
		test -s $(DB_RUN)/engines/mssql.port && break; sleep 0.1; done; \
	for e in sqlite mysql sqlserver; do \
		case $$e in \
		sqlite) src='"driver": "sqlite", "file": "data/app.db"'; schema=main; rows=30;; \
		mysql) src="\"driver\": \"mysql\", \"host\": \"127.0.0.1\", \"port\": $$(cat $(DB_RUN)/engines/mysql.port), \"user\": \"me\""; schema=app; rows=500;; \
		sqlserver) src="\"driver\": \"sqlserver\", \"host\": \"127.0.0.1\", \"port\": $$(cat $(DB_RUN)/engines/mssql.port), \"user\": \"sa\""; schema=dbo; rows=500;; \
		esac; \
		printf '{ "data_sources": { "src": { %s, "database": "app", "password": "$$WYE_SMOKE_PG_PASSWORD", "read_only": false } } }\n' \
			"$$src" > $(DB_RUN)/engines/config/settings.json; \
		sed "s|@DIR@|$(DB_RUN)/engines|g;s|@NAME@|$$e|g;s|@SCHEMA@|$$schema|g;s|@ROWS@|$$rows|g" \
			tests/app/db-engines.script > $(DB_RUN)/engines/$$e.script; \
		PGPASSFILE=$(DB_RUN)/no-pgpass WYE_SMOKE_PG_PASSWORD=smoke-pass \
			WYE_CONFIG_DIR=$(DB_RUN)/engines/config build/debug/wye --hidden --no-lsp --no-session \
			--script $(DB_RUN)/engines/$$e.script $(DB_RUN)/engines/project \
			2> $(DB_RUN)/engines/$$e.errors || { cat $(DB_RUN)/engines/$$e.errors; exit 1; }; \
		test ! -s $(DB_RUN)/engines/$$e.errors || { cat $(DB_RUN)/engines/$$e.errors; exit 1; }; \
	done
	@grep -q '^  app.db$$' $(DB_RUN)/engines/sqlite-tree.txt \
		&& grep -q '^grid main.users rows=30 complete' $(DB_RUN)/engines/sqlite-table.txt \
		&& test "$$(sqlite3 $(DB_RUN)/engines/project/data/app.db 'SELECT email FROM users WHERE id = 1')" = new@example.com
	@grep -q '^grid app.users rows=500' $(DB_RUN)/engines/mysql-table.txt \
		&& grep -q '^grid dbo.users rows=500' $(DB_RUN)/engines/sqlserver-table.txt
	@for e in sqlite mysql sqlserver; do \
		grep -q 'src> 1 row updated$$' $(DB_RUN)/engines/$$e-final.txt \
			&& grep -q '^grid result rows=1 complete' $(DB_RUN)/engines/$$e-final.txt || exit 1; \
	done
	@grep -q '^30$$' $(DB_RUN)/engines/sqlite-final.txt
	@! grep -rq smoke-pass $(DB_RUN)/config $(DB_RUN)/project $(DB_RUN)/*.txt $(DB_RUN)/engines \
		&& echo "smoke-db: ok"

# The Containers tab against tests/fake_docker.c serving 34 containers in 9 projects. A
# link named docker to the fake, first in PATH, is the program the terminal tabs run. Nothing the
# run wrote, nor stderr, may hold an environment value of the scenario (they all contain
# "smoke-secret").
smoke-containers: debug
	$(eval DK_RUN := $(CURDIR)/build/smoke-containers/$(shell date +%s))
	@mkdir -p $(DK_RUN)/project $(DK_RUN)/config $(DK_RUN)/trash $(DK_RUN)/bin
	@ln -sf $(CURDIR)/build/debug/fake_docker $(DK_RUN)/bin/docker
	@sed "s|@DIR@|$(DK_RUN)|" tests/app/containers.script > $(DK_RUN)/script
	@sock=$$(mktemp -d /tmp/wye_dk_XXXXXX)/d.sock; \
	build/debug/fake_docker --socket $$sock --scenario tests/data/docker/demo.json \
		> $(DK_RUN)/fake.out < /dev/null & fake=$$!; \
	trap "kill $$fake" EXIT; \
	for i in $$(seq 100); do grep -q ready $(DK_RUN)/fake.out 2>/dev/null && break; sleep 0.1; done; \
	PATH=$(DK_RUN)/bin:$$PATH DOCKER_HOST=unix://$$sock WYE_TRASH_DIR=$(DK_RUN)/trash \
		WYE_CONFIG_DIR=$(DK_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(DK_RUN)/script $(DK_RUN)/project 2> $(DK_RUN)/errors.txt; \
	cat $(DK_RUN)/errors.txt; test ! -s $(DK_RUN)/errors.txt
	@grep -e '^box ' -e '^link ' $(DK_RUN)/graph.txt | diff tests/data/docker/demo.expected -
	@test "$$(grep -c '^card .* inside' $(DK_RUN)/graph.txt)" = 34 && ! grep -q ' outside' $(DK_RUN)/graph.txt
	@grep -q '^card shop backend shop-backend-1 running ' $(DK_RUN)/graph.txt
	@grep -q '^card shop backend shop-backend-1 exited ' $(DK_RUN)/stopped.txt
	@grep -q '^detail shop-backend-1 view=Env' $(DK_RUN)/detail.txt
	@grep -q '^stats shop-backend-1 readings=[1-9]' $(DK_RUN)/detail.txt
	@grep -q '^chart shop-backend-1 Memory · limit 512.0 MB · stopped, last reading$$' $(DK_RUN)/detail.txt
	@grep -q '^env shop-backend-1 DATABASE_URL password-masked' $(DK_RUN)/detail.txt
	@grep -q '^card shop backend shop-backend-1 ' $(DK_RUN)/final.txt
	@! grep -rq smoke-secret $(DK_RUN) && echo "smoke-containers: ok"

smoke-kube: debug
	$(eval KB_RUN := $(CURDIR)/build/smoke-kube/$(shell date +%s))
	@mkdir -p $(KB_RUN)/project $(KB_RUN)/config $(KB_RUN)/bin
	@ln -sf $(CURDIR)/build/debug/fake_kube $(KB_RUN)/bin/kubectl
	@sed "s|@DIR@|$(KB_RUN)|" tests/app/kube.script > $(KB_RUN)/script
	@PATH=$(KB_RUN)/bin:$$PATH FAKE_KUBE_SCENARIO=$(CURDIR)/tests/data/kube/demo.json \
		WYE_CONFIG_DIR=$(KB_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(KB_RUN)/script $(KB_RUN)/project 2> $(KB_RUN)/errors.txt; \
	cat $(KB_RUN)/errors.txt; test ! -s $(KB_RUN)/errors.txt
	@grep -q '^card Deployment/shop/backend failing ready=2/3 pods=3 restarts=7 reason=CrashLoopBackOff$$' $(KB_RUN)/graph.txt
	@grep -q '^link Ingress/shop/shop -> Service/shop/backend$$' $(KB_RUN)/graph.txt
	@grep -q '^card Deployment/shop/worker idle ready=0/0 ' $(KB_RUN)/graph.txt
	@grep -q '^detail Deployment/shop/backend view=Pods$$' $(KB_RUN)/detail.txt
	@grep -q '^row backend-7c9f8d-ax9q: .*CrashLoopBackOff$$' $(KB_RUN)/detail.txt
	@grep -q '^kubernetes context=prod-eu state=ready synced' $(KB_RUN)/context.txt
	@! pgrep -f '$(KB_RUN)/bin/kubectl' > /dev/null && echo "smoke-kube: ok"

# The Containers engine against the real Docker: a throwaway Compose project of Postgres, Redis,
# RabbitMQ, Nginx and two services (tests/docker/compose.yml) under build/docker, the links and
# the stats checked by docker_check, then taken down whatever the outcome. Pulls the images the
# first time.
docker: debug
	@mkdir -p build/docker
	@cp tests/docker/compose.yml build/docker/compose.yml
	docker compose -p wye-docker-check -f build/docker/compose.yml up -d
	@build/debug/docker_check wye-docker-check; status=$$?; \
	docker compose -p wye-docker-check -f build/docker/compose.yml down; exit $$status

# Data sources against a real PostgreSQL. Needs initdb, pg_ctl and postgres on
# the PATH (Homebrew's postgresql@16 or later); the throwaway cluster of the last run is in
# build/pg/cluster, removed at the start of the next. Takes a little over a minute.
pg: debug
	rm -rf build/pg/cluster
	@mkdir -p build/pg
	build/debug/pg_check $(CURDIR)/build/pg/cluster

# SQLite data sources against the real sqlite3 program, on a database made in build/sqlite.
sqlite: debug
	rm -rf build/sqlite
	@mkdir -p build/sqlite
	build/debug/sqlite_check $(CURDIR)/build/sqlite

# A notebook run in a kernel, against tests/fake_kernel.c: the project's own interpreter (a
# script in its .venv) starts it, as an environment with ipykernel would. The outputs are then
# looked for in the file the editor saved, and nothing may have been said on stderr.
smoke-notebook: debug
	$(eval NOTEBOOK_RUN := $(CURDIR)/build/smoke-notebook/$(shell date +%s))
	@mkdir -p $(NOTEBOOK_RUN)/config
	@cp -R tests/app/fixtures/kernel $(NOTEBOOK_RUN)/project
	@sed "s|@DIR@|$(NOTEBOOK_RUN)|" tests/app/notebook.script > $(NOTEBOOK_RUN)/script
	WYE_CONFIG_DIR=$(NOTEBOOK_RUN)/config WYE_TEST_BIN=$(CURDIR)/build/debug \
		build/debug/wye --hidden --no-lsp --no-session \
		--script $(NOTEBOOK_RUN)/script $(NOTEBOOK_RUN)/project 2> $(NOTEBOOK_RUN)/errors.txt; \
		status=$$?; cat $(NOTEBOOK_RUN)/errors.txt; test $$status -eq 0 || exit 1
	@test ! -s $(NOTEBOOK_RUN)/errors.txt
	@test -s $(NOTEBOOK_RUN)/notebook.bmp
	@grep -q '^notebook.kernel  idle$$' $(NOTEBOOK_RUN)/state.txt
	@grep -q '"data":{"text/plain":"42"},"execution_count":2,' $(NOTEBOOK_RUN)/project/run.ipynb
	@grep -q '"ename":"ValueError","evalue":"bad","output_type":"error"' $(NOTEBOOK_RUN)/project/run.ipynb
	@grep -q '"text":\["Who? Ada\\n","Ada\\n"\]' $(NOTEBOOK_RUN)/project/run.ipynb
	@grep -q '"ename":"KeyboardInterrupt"' $(NOTEBOOK_RUN)/project/run.ipynb
	@grep -q '"image/png":"iVBOR' $(NOTEBOOK_RUN)/project/run.ipynb
	@grep -q "name 'x' is not defined" $(NOTEBOOK_RUN)/project/run.ipynb
	@python3 -c "import json,sys; json.load(open(sys.argv[1]))" $(NOTEBOOK_RUN)/project/run.ipynb
	@! pgrep -f "fake_kernel.*$(NOTEBOOK_RUN)" > /dev/null
	@echo "smoke-notebook: ok"

# Several windows in one process, with the scripted language server: two windows on one
# project that share a document, its problems and one server; a tab moved to a window of its
# own; a second and a third `wye` command that hand a folder and a file to the first and
# leave; and every window brought back after a restart. tests/app/windows.sh starts them.
smoke-windows: debug
	@tests/app/windows.sh $(CURDIR)/build/debug/wye $(CURDIR)/build/debug/fake_lsp \
		$(CURDIR)/build/smoke-windows/$(shell date +%s) tests/app/windows.script

# Hot exit with real processes: Wye killed with unsaved changes in a file and in an untitled
# tab, started again with both, left with Quit and started again, then with the file saved and
# the tab closed. tests/app/hot_exit.sh starts them.
smoke-hot-exit: debug
	@tests/app/hot_exit.sh $(CURDIR)/build/debug/wye $(CURDIR)/build/smoke-hot-exit/$(shell date +%s)

# The notebook's kernel client against a real ipykernel: the hand-written ZMTP and Jupyter
# messages talking to libzmq and IPython. JUPYTER_PYTHON names an interpreter that has
# ipykernel; without it a virtual environment is made in build/jupyter (needs the network).
JUPYTER_PYTHON ?= $(CURDIR)/build/jupyter/venv/bin/python
jupyter: debug
	@if [ ! -x "$(JUPYTER_PYTHON)" ]; then \
		python3 -m venv build/jupyter/venv && build/jupyter/venv/bin/python -m pip install -q ipykernel; \
	fi
	build/debug/jupyter_check $(JUPYTER_PYTHON)

# The language server client on Wye's own sources. Needs clangd; writes nothing but clangd's
# index in .cache.
lsp: debug
	build/debug/lsp_check $(CURDIR)

# The debugger against a real adapter. Needs lldb-dap (Xcode, or LLVM 18 and later): a
# program made to crash, then Wye's own tests, both under the debugger.
dap: debug
	@mkdir -p build/dap
	$(CC) -g -O0 -o build/dap/crash tests/dap_crash.c
	build/debug/dap_check $(CURDIR) build/dap/crash
	$(eval DAP_RUN := $(CURDIR)/build/dap/$(shell date +%s))
	@mkdir -p $(DAP_RUN)/project/.wye $(DAP_RUN)/config
	@printf '[{ "label": "crash", "adapter": "lldb-dap", "program": "%s" }]\n' \
		$(CURDIR)/build/dap/crash > $(DAP_RUN)/project/.wye/debug.json
	@sed "s|@DIR@|$(DAP_RUN)|" tests/app/debug-real.script > $(DAP_RUN)/script
	WYE_CONFIG_DIR=$(DAP_RUN)/config build/debug/wye --hidden --no-lsp --no-session \
		--script $(DAP_RUN)/script $(DAP_RUN)/project 2> $(DAP_RUN)/errors.txt; \
		cat $(DAP_RUN)/errors.txt; test ! -s $(DAP_RUN)/errors.txt
	@grep -Eq '^state: stopped: exception \((EXC_BAD_ACCESS|signal SIGSEGV)' $(DAP_RUN)/crash.txt
	@grep -q '^frame: \* poke .*tests/dap_crash.c:10$$' $(DAP_RUN)/crash.txt
	@grep -q '^frame:   fill .*tests/dap_crash.c:19$$' $(DAP_RUN)/crash.txt
	@grep -q '^mark: .*tests/dap_crash.c:10$$' $(DAP_RUN)/crash.txt
	@grep -q '^frame: \* fill ' $(DAP_RUN)/caller.txt && grep -q '^mark: .*tests/dap_crash.c:19$$' $(DAP_RUN)/caller.txt \
		&& echo "dap: the crash was investigated in the editor"

# Downloads every language server into build/servers (about 600 MB) and checks
# that each one starts and finds a mistake. Copies in PATH are not used.
servers: debug
	WYE_IGNORE_INSTALLED_SERVERS=1 build/debug/servers_check $(CURDIR)/build/servers

# macOS: the bundle gives the application its name and icon in the Dock and
# the Finder. The icon is drawn by the program itself (src/app/icon.c), at
# every size the icon set needs.
app: release
	@mkdir -p build/Wye.app/Contents/MacOS build/Wye.app/Contents/Resources build/wye.iconset
	@for s in 16 32 128 256 512; do \
		build/release/wye --write-icon build/wye.iconset/icon_$${s}x$${s}.png $$s; \
		build/release/wye --write-icon build/wye.iconset/icon_$${s}x$${s}@2x.png $$((s * 2)); \
	done
	@iconutil -c icns build/wye.iconset -o build/Wye.app/Contents/Resources/wye.icns
	@cp build/release/wye build/Wye.app/Contents/MacOS/wye
	@cp packaging/macos/Info.plist build/Wye.app/Contents/Info.plist
	@v=$$(build/release/wye --version | sed "s/^wye //; s/+.*//"); \
		plutil -replace CFBundleShortVersionString -string $$v build/Wye.app/Contents/Info.plist && \
		plutil -replace CFBundleVersion -string $$v build/Wye.app/Contents/Info.plist
	@# The linker signs only the program, and that signature does not bind the
	@# Info.plist: macOS then sees a process with no bundle identifier and
	@# refuses its notifications. An ad-hoc signature of the whole bundle binds it.
	@codesign --force --sign - build/Wye.app
	@touch build/Wye.app
	@echo "built build/Wye.app (open it, or drag it to /Applications or the Dock)"

run: release
	build/release/wye $(FILE)

# The measures a change is compared by, one command and one report: frame times while a file
# is scrolled and while it is typed in (the keystroke's work is inside the frame), a file of
# 100,000 lines opened and scrolled, and the time to the first frame and the memory of one
# window and of three more. On the optimised build, with a hidden window, on a copy of one of
# Wye's sources in build/bench, with a configuration folder of its own (a benchmark keeps no
# session, so nothing of a run is left for the next). The numbers are of this machine as busy
# as it is: compare two reports made here, one after the other.
BENCH_SECONDS ?= 5
BENCH_DIR := build/bench
BENCH_WYE := WYE_CONFIG_DIR=$(CURDIR)/$(BENCH_DIR)/config build/release/wye --hidden --bench $(BENCH_SECONDS)
bench: release
	@mkdir -p $(BENCH_DIR)/project $(BENCH_DIR)/config
	@cp src/app/agent.c $(BENCH_DIR)/project/sample.c
	@for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do cat src/app/agent.c; done \
		> $(BENCH_DIR)/project/large.c
	@{ echo "$$(build/release/wye --version | head -1), $$(uname -sm), $$(date -u +%Y-%m-%dT%H:%MZ)"; \
	   echo "== scrolling $$(wc -l < $(BENCH_DIR)/project/sample.c | tr -d ' ') lines"; \
	   $(BENCH_WYE) $(BENCH_DIR)/project/sample.c || exit 1; \
	   echo "== typing"; \
	   $(BENCH_WYE) --bench-type $(BENCH_DIR)/project/sample.c || exit 1; \
	   echo "== scrolling $$(wc -l < $(BENCH_DIR)/project/large.c | tr -d ' ') lines"; \
	   $(BENCH_WYE) $(BENCH_DIR)/project/large.c || exit 1; \
	   echo "== windows"; \
	   $(BENCH_WYE) --bench-windows 3 $(BENCH_DIR)/project || exit 1; \
	 } > $(BENCH_DIR)/report.txt 2>&1 || { cat $(BENCH_DIR)/report.txt; exit 1; }
	@cat $(BENCH_DIR)/report.txt
	@echo "bench: the report is $(BENCH_DIR)/report.txt"

format:
	clang-format -i $$(find src tests fuzz -name '*.c' -o -name '*.h')

# The debug build with warnings as errors, as CI builds. A folder of its own: WERROR=ON only
# reaches a build folder when it is first configured, and switching build/debug back and forth
# would rebuild it whole each time.
werror:
	@[ -f build/werror/build.ninja ] || cmake --preset debug -B build/werror -DWYE_WERROR=ON
	cmake --build build/werror

SMOKE_TARGETS := smoke smoke-lsp smoke-menus smoke-preview smoke-keycast smoke-a11y smoke-search \
	smoke-terminal smoke-tests smoke-git smoke-review smoke-compare smoke-share smoke-debug smoke-gdb smoke-device smoke-collab smoke-agent smoke-control smoke-browser \
	smoke-predict smoke-voice smoke-record smoke-ext smoke-db smoke-containers smoke-kube smoke-remote smoke-notebook \
	smoke-windows smoke-hot-exit

# What a change must pass before it is done (AGENTS.md), one after the other, stopping at the
# first failure. The long runs (fuzz, converge, properties, mutate) and the checks against
# real programs (lsp, dap, pg, docker, servers) are not part of it.
check:
	@$(MAKE) --no-print-directory format-check
	@$(MAKE) --no-print-directory werror
	@$(MAKE) --no-print-directory test
	@$(MAKE) --no-print-directory app-test
	@for t in $(SMOKE_TARGETS); do \
		echo "== $$t"; $(MAKE) --no-print-directory $$t || exit 1; \
	done
	@echo "check: everything passed"

# The Linux jobs of .github/workflows/ci.yml, in a container of the runner's Ubuntu
# (packaging/ci/Dockerfile): `make test` with each compiler of CI_CC, clang with -Werror and
# gcc without, as the workflow's matrix. The repository is mounted, not copied, and each
# compiler has its build folder in build/ci-linux, mounted where the container expects build/:
# the builds of this machine are not touched and a second run rebuilds only what changed. Like
# the matrix, a compiler that fails does not stop the other. seccomp is off so that the
# container may run without address randomisation where ThreadSanitizer needs it.
CI_CC ?= clang gcc
CI_IMAGE := wye-ci-linux
CI_RUN = docker run --rm $(2) --security-opt seccomp=unconfined \
	--user $$(id -u):$$(id -g) -e HOME=/tmp -e CC=$(1) \
	-e GIT_CONFIG_COUNT=1 -e GIT_CONFIG_KEY_0=safe.directory -e GIT_CONFIG_VALUE_0=/src \
	-v "$(CURDIR)":/src -v "$(CURDIR)/build/ci-linux/$(1)":/src/build $(CI_IMAGE)

ci-linux-image:
	@docker build -q -t $(CI_IMAGE) - < packaging/ci/Dockerfile > /dev/null

ci-linux: ci-linux-image
	@failed=""; for cc in $(CI_CC); do \
		[ $$cc = clang ] && werror=ON || werror=OFF; \
		echo "== ci-linux: $$cc (WERROR=$$werror)"; \
		mkdir -p build/ci-linux/$$cc; \
		$(call CI_RUN,$$cc) make test WERROR=$$werror || failed="$$failed $$cc"; \
	done; \
	if [ -n "$$failed" ]; then echo "ci-linux: failed with$$failed"; exit 1; fi; \
	echo "ci-linux: passed with $(CI_CC)"

# A shell where `make ci-linux` ran, to run one test again or a debugger on it.
ci-linux-shell: ci-linux-image
	@mkdir -p build/ci-linux/$(firstword $(CI_CC))
	@$(call CI_RUN,$(firstword $(CI_CC)),-it) bash

# Which lines the tests run. The unit tests always; the application tests and the smoke
# targets too where the application is built (they need a display), run from a copy of this
# file that names build/coverage where it names build/debug. A smoke target that fails here is
# said and left out: this build has no sanitizers and is not a check. Needs clang, and
# llvm-cov and llvm-profdata (with Xcode, through xcrun).
LLVM_TOOL = $(shell command -v llvm-$(1) >/dev/null 2>&1 && echo llvm-$(1) || echo xcrun llvm-$(1))
COVERAGE_SMOKES ?= $(SMOKE_TARGETS)
COVERAGE_IGNORE := (third_party|tests|fuzz|build)/
coverage: build/coverage/build.ninja
	cmake --build build/coverage
	@rm -rf build/coverage/prof build/coverage/html && mkdir -p build/coverage/prof
	@echo "coverage: unit tests"
	@LLVM_PROFILE_FILE=$(CURDIR)/build/coverage/prof/unit-%p.profraw build/coverage/wye_tests \
		> build/coverage/unit.log 2>&1 || (tail -20 build/coverage/unit.log; exit 1)
	@if [ -x build/coverage/wye ]; then \
		sed -e 's|build/debug|build/coverage|g' \
			-e 's|@ln -sf build/coverage/compile_commands.json compile_commands.json|@true|' \
			Makefile > build/coverage/Makefile.app; \
		export LLVM_PROFILE_FILE=$(CURDIR)/build/coverage/prof/app-%p.profraw; \
		for t in app-test $(COVERAGE_SMOKES); do \
			echo "coverage: $$t"; \
			$(MAKE) --no-print-directory -f build/coverage/Makefile.app $$t \
				> build/coverage/$$t.log 2>&1 || echo "coverage: $$t failed, see build/coverage/$$t.log"; \
		done; \
	else echo "coverage: the application is not built here: unit tests only"; fi
	@$(call LLVM_TOOL,profdata) merge -sparse build/coverage/prof/*.profraw -o build/coverage/wye.profdata
	@objects="build/coverage/wye_tests"; \
	for o in wye wye-relay wye-host wye-gdb; do [ -x build/coverage/$$o ] && objects="$$objects -object build/coverage/$$o"; done; \
	$(call LLVM_TOOL,cov) show $$objects -instr-profile=build/coverage/wye.profdata \
		-ignore-filename-regex='$(COVERAGE_IGNORE)' -format=html -output-dir=build/coverage/html > /dev/null; \
	$(call LLVM_TOOL,cov) report $$objects -instr-profile=build/coverage/wye.profdata \
		-ignore-filename-regex='$(COVERAGE_IGNORE)' | tee build/coverage/report.txt | tail -1; \
	$(call LLVM_TOOL,cov) export $$objects -instr-profile=build/coverage/wye.profdata \
		-ignore-filename-regex='$(COVERAGE_IGNORE)' -format=lcov > build/coverage/lcov.info
	@echo "coverage: per file in build/coverage/report.txt, per line in build/coverage/html/index.html,"
	@echo "coverage: as LCOV in build/coverage/lcov.info (Wye shows it: Run > Coverage > Load Report)"

# Only the lines changed since BASE, uncommitted changes included: the tree is not formatted
# uniformly, so checking whole files would report lines nobody touched. Needs git-clang-format,
# which comes with clang-format.
format-check:
	@out=$$(git clang-format --diff --extensions c,h $(BASE) -- src tests fuzz 2>&1); status=$$?; \
	case "$$out" in \
	*"diff --git"*) echo "$$out"; \
		echo "Lines changed since $(BASE) are not formatted. Fix them with:"; \
		echo "    git clang-format $(BASE) -- src tests fuzz"; exit 1;; \
	esac; \
	if [ $$status -ne 0 ]; then echo "$$out"; exit $$status; fi; \
	echo "Lines changed since $(BASE) are formatted."

clean:
	rm -rf build compile_commands.json
