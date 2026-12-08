# Thin wrapper around CMake so every common task is one command.
#
#   make            build with ASan + UBSan
#   make test       unit tests and fuzz smoke tests under ASan/UBSan, then TSan
#   make fuzz       run every fuzz target for FUZZ_SECONDS (default 30)
#   make converge   long convergence run: make converge DURATION=3600
#   make smoke      drive the application with scripted input under ASan/UBSan (needs a display)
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

.PHONY: all debug tsan sanopt release test fuzz converge smoke app run format clean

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
	@for t in utf8 rope ops converge editor regex json diff term syntax; do \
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
	@touch build/Wye.app
	@echo "built build/Wye.app (open it, or drag it to /Applications or the Dock)"

run: release
	build/release/wye $(FILE)

format:
	clang-format -i $$(find src tests fuzz -name '*.c' -o -name '*.h')

clean:
	rm -rf build compile_commands.json
