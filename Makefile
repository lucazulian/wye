# Thin wrapper around CMake so every common task is one command.
#
#   make            build with ASan + UBSan
#   make test       unit tests and fuzz smoke tests under ASan/UBSan, then TSan
#   make fuzz       run every fuzz target for FUZZ_SECONDS (default 30)
#   make converge   long convergence run: make converge DURATION=3600
#   make smoke      drive the application with scripted input under ASan/UBSan (needs a display)
#   make smoke-lsp  the same for language server features, with a scripted server
#   make smoke-menus  the menu bar, context menus, file commands, switching project
#   make smoke-preview  the image viewer and the Markdown preview
#   make smoke-search  a replacement across 20 files, reviewed in one tab
#   make smoke-terminal  a shell, vi and a task in the dock
#   make smoke-git  staging, commits and branches on a temporary repository
#   make smoke-share  two instances editing one file over a socket
#   make lsp        check the language server client against a real clangd, on Wye's sources
#   make servers    download every language server Wye knows and try it
#   make run        build the optimised editor and open FILE
#   make app        macOS: build/Wye.app with its icon, for the Dock or /Applications
#   make release    optimised build
#   make format     clang-format the sources
#   make clean

FUZZ_SECONDS ?= 30
DURATION ?= 3600
FILE ?= .
WERROR ?= OFF
CMAKE_FLAGS := -DWYE_WERROR=$(WERROR)

.PHONY: all debug tsan sanopt release test fuzz converge smoke smoke-lsp smoke-share smoke-menus smoke-preview smoke-search smoke-terminal smoke-git lsp servers app run format clean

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

test: debug tsan
	ctest --test-dir build/debug --output-on-failure
	ctest --test-dir build/tsan --output-on-failure

fuzz: sanopt
	@for t in utf8 rope ops converge editor regex json diff term syntax lsp preview multi; do \
		echo "== fuzz_$$t ($(FUZZ_SECONDS)s)"; \
		build/sanopt/fuzz_$$t --seconds $(FUZZ_SECONDS) || exit 1; \
	done

converge: sanopt
	build/sanopt/fuzz_converge --seconds $(DURATION) --replicas 5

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
		&& grep -q '^    return 7;' build/smoke/project/code.c \
		&& test -f build/smoke/config/sessions/*.json && echo "smoke: ok"

# A scripted language server, so the outcome is always the same.
SMOKE_LSP := build/smoke-lsp
smoke-lsp: debug
	@mkdir -p $(SMOKE_LSP)/project $(SMOKE_LSP)/config
	@printf '{ "format_on_save": true, "inlay_hints": true,\n  "lsp": { "c": { "command": ["%s"] } } }\n' \
		$(CURDIR)/build/debug/fake_lsp > $(SMOKE_LSP)/config/settings.json
	@printf 'int helper(int a);   \n\nint main(void) {\n    return helper(1);\n}\n' > $(SMOKE_LSP)/project/one.c
	@printf 'int helper(int a) {\n    return a;\n}\n' > $(SMOKE_LSP)/project/two.c
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_LSP)/config build/debug/wye --hidden --no-session \
		--script tests/app/lsp.script $(SMOKE_LSP)/project
	@cmp $(SMOKE_LSP)/project/one.c tests/app/lsp-one.expected \
		&& cmp $(SMOKE_LSP)/project/two.c tests/app/lsp-two.expected && echo "smoke-lsp: ok"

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
smoke-preview: debug
	@mkdir -p $(SMOKE_PREVIEW)/project $(SMOKE_PREVIEW)/config
	@cp docs/logo/anteprima.png $(SMOKE_PREVIEW)/project/picture.png
	@printf -- '- [ ] one\n- [ ] two\n' > $(SMOKE_PREVIEW)/project/notes.md
	WYE_CONFIG_DIR=$(CURDIR)/$(SMOKE_PREVIEW)/config build/debug/wye --hidden --no-lsp --no-session \
		--script tests/app/preview.script $(SMOKE_PREVIEW)/project
	@cmp docs/logo/anteprima.png $(SMOKE_PREVIEW)/project/picture.png
	@printf -- '# Title\n\n- [x] one\n- [ ] two\n- [ ] three\n' | cmp - $(SMOKE_PREVIEW)/project/notes.md \
		&& echo "smoke-preview: ok"

# Phase 7's exit criterion.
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

# Phase 8, with a plain sh. Every run has a folder of its own.
smoke-terminal: debug
	$(eval TERM_RUN := build/smoke-terminal/$(shell date +%s))
	@mkdir -p $(TERM_RUN)/project/.wye $(TERM_RUN)/config
	@printf '[{"label": "write", "command": "echo task > task.txt"}]\n' > $(TERM_RUN)/project/.wye/tasks.json
	@sed "s|@DIR@|$(TERM_RUN)|" tests/app/terminal.script > $(TERM_RUN)/script
	SHELL=/bin/sh WYE_CONFIG_DIR=$(CURDIR)/$(TERM_RUN)/config build/debug/wye --hidden --no-lsp \
		--no-session --script $(TERM_RUN)/script $(TERM_RUN)/project
	@grep -q one-42 $(TERM_RUN)/project/typed.txt
	@grep -q 'from vi' $(TERM_RUN)/project/vi.txt
	@grep -Eq 'size [1-9][0-9]* [1-9][0-9]+' $(TERM_RUN)/project/size.txt
	@grep -q task $(TERM_RUN)/project/task.txt && echo "smoke-terminal: ok"

# Phase 9's exit criterion, on a repository made for the run.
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

# Phase 6's exit criterion. Needs clangd; writes nothing but clangd's index in .cache.
lsp: debug
	build/debug/lsp_check $(CURDIR)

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
	@touch build/Wye.app
	@echo "built build/Wye.app (open it, or drag it to /Applications or the Dock)"

run: release
	build/release/wye $(FILE)

format:
	clang-format -i $$(find src tests fuzz -name '*.c' -o -name '*.h')

clean:
	rm -rf build compile_commands.json
