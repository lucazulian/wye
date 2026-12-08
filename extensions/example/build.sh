#!/bin/sh
# Rebuilds example.wasm from example.c. Building Wye never needs this: the
# built module is kept next to its source.
#
# Needs a clang with the wasm32 target and wasm-ld. Apple's clang has neither;
# Homebrew's do (brew install llvm lld). CLANG and WASM_LD override the search.
set -e
cd "$(dirname "$0")"
find_tool() {
    for dir in $(ls -d /opt/homebrew/opt/llvm*/bin /opt/homebrew/opt/lld*/bin \
        /usr/local/opt/llvm*/bin /usr/local/opt/lld*/bin /usr/lib/llvm-*/bin 2>/dev/null); do
        [ -x "$dir/$1" ] && echo "$dir/$1" && return
    done
    command -v "$1" || true
}
CLANG=${CLANG:-$(find_tool clang)}
WASM_LD=${WASM_LD:-$(find_tool wasm-ld)}
[ -n "$CLANG" ] && [ -n "$WASM_LD" ] || { echo "build.sh: clang or wasm-ld not found" >&2; exit 1; }
"$CLANG" --target=wasm32 -O2 -nostdlib -ffreestanding -Wall -Wextra -c example.c -o example.o
"$WASM_LD" --no-entry --strip-all example.o -o example.wasm
rm -f example.o
ls -l example.wasm
