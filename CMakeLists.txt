cmake_minimum_required(VERSION 3.20)
project(wye C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()

set(WYE_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. 'address,undefined' or 'thread'")
option(WYE_WERROR "Treat warnings as errors" OFF)
option(WYE_LIBFUZZER "Link fuzz targets against libFuzzer (needs upstream clang)" OFF)
set(WYE_APP "AUTO" CACHE STRING "Build the graphical application: AUTO, ON or OFF")

add_compile_definitions(_POSIX_C_SOURCE=200809L _DARWIN_C_SOURCE _DEFAULT_SOURCE)
add_compile_options(-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes
                    -Wno-unused-parameter -fno-omit-frame-pointer)
if(WYE_WERROR)
  add_compile_options(-Werror)
endif()
if(WYE_SANITIZE)
  add_compile_options(-fsanitize=${WYE_SANITIZE} -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${WYE_SANITIZE})
endif()

if(WYE_LIBFUZZER)
  # Coverage instrumentation everywhere, so libFuzzer can steer into the libraries.
  add_compile_options(-fsanitize=fuzzer-no-link)
endif()

find_package(Threads REQUIRED)
include_directories(src)

# --- Headless modules (1-5 in docs/PROMPT.md): never link graphics. ---------

add_library(wye_base STATIC
  src/base/arena.c src/base/array.c src/base/str.c src/base/map.c
  src/base/utf8.c src/base/grapheme.c src/base/pool.c
  src/base/regex.c src/base/fuzzy.c src/base/json.c)
target_link_libraries(wye_base PUBLIC Threads::Threads m)

add_library(wye_os STATIC src/platform/os.c src/platform/watch.c src/platform/channel.c
  src/platform/process.c)
target_link_libraries(wye_os PUBLIC wye_base)
if(APPLE)
  target_link_libraries(wye_os PUBLIC "-framework CoreServices")
endif()

add_library(wye_text STATIC
  src/text/tree.c src/text/rope.c src/text/buffer.c src/text/op_codec.c
  src/text/document.c src/text/diff.c src/text/patch.c)
target_link_libraries(wye_text PUBLIC wye_os)

# Third-party code (see third_party/README.md) is built without Wye's warning
# flags: it is not ours to fix.
add_library(tree_sitter STATIC third_party/tree-sitter/src/lib.c)
target_include_directories(tree_sitter PRIVATE third_party/tree-sitter/src
                           PUBLIC third_party/tree-sitter/include)
target_compile_options(tree_sitter PRIVATE -w)

set(MD third_party/tree-sitter-markdown)
add_library(wye_grammars STATIC
  third_party/tree-sitter-c/src/parser.c
  third_party/tree-sitter-json/src/parser.c
  third_party/tree-sitter-python/src/parser.c third_party/tree-sitter-python/src/scanner.c
  ${MD}/tree-sitter-markdown/src/parser.c ${MD}/tree-sitter-markdown/src/scanner.c
  ${MD}/tree-sitter-markdown-inline/src/parser.c ${MD}/tree-sitter-markdown-inline/src/scanner.c
  third_party/tree-sitter-cpp/src/parser.c third_party/tree-sitter-cpp/src/scanner.c
  third_party/tree-sitter-rust/src/parser.c third_party/tree-sitter-rust/src/scanner.c
  third_party/tree-sitter-javascript/src/parser.c third_party/tree-sitter-javascript/src/scanner.c
  third_party/tree-sitter-typescript/typescript/src/parser.c
  third_party/tree-sitter-typescript/typescript/src/scanner.c
  third_party/tree-sitter-bash/src/parser.c third_party/tree-sitter-bash/src/scanner.c
  third_party/tree-sitter-yaml/src/parser.c third_party/tree-sitter-yaml/src/scanner.c
  third_party/tree-sitter-toml/src/parser.c third_party/tree-sitter-toml/src/scanner.c
  third_party/tree-sitter-elixir/src/parser.c third_party/tree-sitter-elixir/src/scanner.c
  third_party/tree-sitter-erlang/src/parser.c third_party/tree-sitter-erlang/src/scanner.c)
target_compile_options(wye_grammars PRIVATE -w)
# TypeScript's scanner lives in a shared header that expects this on the path.
set_source_files_properties(third_party/tree-sitter-typescript/typescript/src/scanner.c
  PROPERTIES INCLUDE_DIRECTORIES
  ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-typescript/typescript/src)
# The generated parsers are large tables: sanitizing them only slows the tests.
target_compile_options(wye_grammars PRIVATE -fno-sanitize=all)

include(cmake/embed.cmake)
set(Q ${CMAKE_SOURCE_DIR}/queries)
set(TP ${CMAKE_SOURCE_DIR}/third_party)
embed_text(${CMAKE_BINARY_DIR}/embedded_queries.c
  k_query_c_highlights ${TP}/tree-sitter-c/queries/highlights.scm
  k_query_c_folds ${Q}/c/folds.scm
  k_query_c_indents ${Q}/c/indents.scm
  k_query_c_outline ${Q}/c/outline.scm
  k_query_json_highlights ${Q}/json/highlights.scm
  k_query_json_folds ${Q}/json/folds.scm
  k_query_json_indents ${Q}/json/indents.scm
  k_query_json_outline ${Q}/json/outline.scm
  k_query_python_highlights ${TP}/tree-sitter-python/queries/highlights.scm
  k_query_python_folds ${Q}/python/folds.scm
  k_query_python_indents ${Q}/python/indents.scm
  k_query_python_outline ${Q}/python/outline.scm
  k_query_cpp_highlights ${TP}/tree-sitter-cpp/queries/highlights.scm
  k_query_cpp_injections ${TP}/tree-sitter-cpp/queries/injections.scm
  k_query_cpp_folds ${Q}/cpp/folds.scm
  k_query_cpp_indents ${Q}/cpp/indents.scm
  k_query_cpp_outline ${Q}/cpp/outline.scm
  k_query_rust_highlights ${TP}/tree-sitter-rust/queries/highlights.scm
  k_query_rust_injections ${TP}/tree-sitter-rust/queries/injections.scm
  k_query_rust_folds ${Q}/rust/folds.scm
  k_query_rust_indents ${Q}/rust/indents.scm
  k_query_rust_outline ${Q}/rust/outline.scm
  k_query_javascript_highlights ${TP}/tree-sitter-javascript/queries/highlights.scm
  k_query_javascript_injections ${Q}/javascript/injections.scm
  k_query_javascript_folds ${Q}/javascript/folds.scm
  k_query_javascript_indents ${Q}/javascript/indents.scm
  k_query_javascript_outline ${Q}/javascript/outline.scm
  k_query_typescript_highlights ${TP}/tree-sitter-typescript/queries/highlights.scm
  k_query_typescript_folds ${Q}/typescript/folds.scm
  k_query_typescript_indents ${Q}/typescript/indents.scm
  k_query_typescript_outline ${Q}/typescript/outline.scm
  k_query_bash_highlights ${TP}/tree-sitter-bash/queries/highlights.scm
  k_query_bash_folds ${Q}/bash/folds.scm
  k_query_bash_indents ${Q}/bash/indents.scm
  k_query_bash_outline ${Q}/bash/outline.scm
  k_query_yaml_highlights ${TP}/tree-sitter-yaml/queries/highlights.scm
  k_query_yaml_folds ${Q}/yaml/folds.scm
  k_query_yaml_indents ${Q}/yaml/indents.scm
  k_query_yaml_outline ${Q}/yaml/outline.scm
  k_query_toml_highlights ${TP}/tree-sitter-toml/queries/highlights.scm
  k_query_toml_folds ${Q}/toml/folds.scm
  k_query_toml_indents ${Q}/toml/indents.scm
  k_query_toml_outline ${Q}/toml/outline.scm
  k_query_elixir_highlights ${TP}/tree-sitter-elixir/queries/highlights.scm
  k_query_elixir_injections ${Q}/elixir/injections.scm
  k_query_elixir_folds ${Q}/elixir/folds.scm
  k_query_elixir_indents ${Q}/elixir/indents.scm
  k_query_elixir_outline ${Q}/elixir/outline.scm
  k_query_erlang_highlights ${TP}/tree-sitter-erlang/queries/highlights.scm
  k_query_erlang_folds ${Q}/erlang/folds.scm
  k_query_erlang_indents ${Q}/erlang/indents.scm
  k_query_erlang_outline ${Q}/erlang/outline.scm
  k_query_markdown_highlights ${TP}/tree-sitter-markdown/tree-sitter-markdown/queries/highlights.scm
  k_query_markdown_injections ${TP}/tree-sitter-markdown/tree-sitter-markdown/queries/injections.scm
  k_query_markdown_folds ${Q}/markdown/folds.scm
  k_query_markdown_outline ${Q}/markdown/outline.scm
  k_query_markdown_inline_highlights
    ${TP}/tree-sitter-markdown/tree-sitter-markdown-inline/queries/highlights.scm)

add_library(wye_language STATIC src/language/language.c src/language/syntax.c
  src/language/rpc.c src/language/snippet.c src/language/lsp.c src/language/lsp_parse.c
  ${CMAKE_BINARY_DIR}/embedded_queries.c)
target_link_libraries(wye_language PUBLIC wye_text PRIVATE tree_sitter wye_grammars ${CMAKE_DL_LIBS})

add_library(wye_display STATIC src/display/display_map.c)
target_link_libraries(wye_display PUBLIC wye_language)

add_library(wye_editor STATIC src/editor/editor.c)
target_link_libraries(wye_editor PUBLIC wye_display)

# A grammar built as a shared library, to test loading grammars at run time.
add_library(test_grammar_json MODULE third_party/tree-sitter-json/src/parser.c)
target_compile_options(test_grammar_json PRIVATE -w)
set(GRAMMAR_DIR ${CMAKE_BINARY_DIR}/test-grammars/json)
set_target_properties(test_grammar_json PROPERTIES PREFIX "" OUTPUT_NAME "json"
                      LIBRARY_OUTPUT_DIRECTORY ${GRAMMAR_DIR})
file(MAKE_DIRECTORY ${GRAMMAR_DIR}/queries)
configure_file(queries/json/highlights.scm
               ${GRAMMAR_DIR}/queries/highlights.scm COPYONLY)
configure_file(queries/json/outline.scm ${GRAMMAR_DIR}/queries/outline.scm COPYONLY)
# The same grammar again with an injection query of its own, to test combined
# injections: every string's content parsed together as one JSON document.
set(INJECT_DIR ${CMAKE_BINARY_DIR}/test-grammars-inject/json)
file(MAKE_DIRECTORY ${INJECT_DIR}/queries)
configure_file(queries/json/highlights.scm ${INJECT_DIR}/queries/highlights.scm COPYONLY)
file(WRITE ${INJECT_DIR}/queries/injections.scm
     "((string (string_content) @injection.content) (#set! injection.language \"json\") (#set! injection.combined))\n")
file(WRITE ${INJECT_DIR}/language.json
     "{ \"name\": \"json\", \"extensions\": [\"json\"], \"library\": \"../../test-grammars/json/json${CMAKE_SHARED_MODULE_SUFFIX}\" }\n")
file(WRITE ${GRAMMAR_DIR}/language.json
     "{ \"name\": \"json\", \"extensions\": [\"json\", \"jsonc\"], \"library\": \"json${CMAKE_SHARED_MODULE_SUFFIX}\", \"indent_width\": 2 }\n")

# Headless building blocks of later phases: .gitignore rules (phase 4) and the
# terminal core (phase 8).
add_library(wye_workspace STATIC src/workspace/ignore.c src/workspace/project.c
  src/workspace/config.c src/ui/layout.c)
target_link_libraries(wye_workspace PUBLIC wye_os)

# A buffer shared between two processes over a socket (phase 11 grows from it).
add_library(wye_collab STATIC src/collab/share.c)
target_link_libraries(wye_collab PUBLIC wye_text)

add_library(wye_term STATIC src/term/term.c)
target_link_libraries(wye_term PUBLIC wye_base)

# --- Tests ------------------------------------------------------------------

enable_testing()
# A scripted language server the tests talk to as a real child process.
add_executable(fake_lsp tests/fake_lsp.c)
target_link_libraries(fake_lsp PRIVATE wye_language)

# The client against a real clangd, on Wye's own sources: make lsp.
add_executable(lsp_check tests/lsp_check.c)
target_link_libraries(lsp_check PRIVATE wye_editor)

add_executable(wye_tests
  tests/test_main.c tests/test_base.c tests/test_utf8.c tests/test_pool.c
  tests/test_tree.c tests/test_rope.c tests/test_buffer.c tests/test_document.c
  tests/test_display.c tests/test_editor.c
  tests/test_regex.c tests/test_fuzzy.c tests/test_json.c tests/test_diff.c
  tests/test_ignore.c tests/test_term.c tests/test_workspace.c tests/test_language.c
  tests/test_lsp.c tests/test_collab.c
  fuzz/fuzz_converge.c)
target_include_directories(wye_tests PRIVATE tests fuzz)
target_compile_definitions(wye_tests PRIVATE
  WYE_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
  WYE_TEST_GRAMMAR_DIR="${CMAKE_BINARY_DIR}/test-grammars"
  WYE_TEST_INJECT_DIR="${CMAKE_BINARY_DIR}/test-grammars-inject"
  WYE_FAKE_LSP="$<TARGET_FILE:fake_lsp>"
  WYE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_dependencies(wye_tests test_grammar_json fake_lsp)
target_link_libraries(wye_tests PRIVATE wye_editor wye_workspace wye_term wye_collab)
add_test(NAME unit COMMAND wye_tests)

# --- Fuzz targets -------------------------------------------------------------
# Each target defines LLVMFuzzerTestOneInput. With WYE_LIBFUZZER they are real
# libFuzzer binaries; otherwise fuzz/fuzz_main.c drives them with random input.

foreach(target utf8 rope ops converge editor regex json diff term syntax lsp)
  add_executable(fuzz_${target} fuzz/fuzz_${target}.c)
  target_include_directories(fuzz_${target} PRIVATE fuzz)
  target_link_libraries(fuzz_${target} PRIVATE wye_editor wye_term)
  if(WYE_LIBFUZZER)
    target_compile_options(fuzz_${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(fuzz_${target} PRIVATE -fsanitize=fuzzer)
  else()
    target_sources(fuzz_${target} PRIVATE fuzz/fuzz_main.c)
    add_test(NAME fuzz_${target} COMMAND fuzz_${target} --seconds 3)
  endif()
endforeach()

# GCC's stack-use-after-return detection makes the tree tests over a hundred
# times slower. The clang builds keep it on.
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  get_property(all_tests DIRECTORY PROPERTY TESTS)
  set_tests_properties(${all_tests} PROPERTIES
    ENVIRONMENT "ASAN_OPTIONS=detect_stack_use_after_return=0")
endif()

# --- Graphical application (modules platform/window, gfx, app) --------------

if(NOT WYE_APP STREQUAL "OFF")
  find_package(PkgConfig)
  if(PkgConfig_FOUND)
    pkg_check_modules(SDL3 IMPORTED_TARGET sdl3)
    pkg_check_modules(FREETYPE IMPORTED_TARGET freetype2)
    pkg_check_modules(HARFBUZZ IMPORTED_TARGET harfbuzz)
  endif()
  find_package(OpenGL)
  if(SDL3_FOUND AND FREETYPE_FOUND AND HARFBUZZ_FOUND AND OpenGL_FOUND)
    set(WYE_BUILD_APP ON)
  elseif(WYE_APP STREQUAL "ON")
    message(FATAL_ERROR "WYE_APP=ON needs SDL3, FreeType, HarfBuzz and OpenGL")
  else()
    message(STATUS "SDL3/FreeType/HarfBuzz/OpenGL not all found: building headless only")
  endif()
endif()

if(WYE_BUILD_APP)
  add_library(wye_window STATIC src/platform/window_sdl.c)
  target_link_libraries(wye_window PUBLIC wye_os PkgConfig::SDL3)
  if(APPLE)
    # The menu bar, the Trash and the Finder need Cocoa: one Objective-C file.
    enable_language(OBJC)
    target_sources(wye_window PRIVATE src/platform/cocoa.m)
    set_source_files_properties(src/platform/cocoa.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(wye_window PUBLIC "-framework Cocoa")
  endif()

  add_library(wye_gfx STATIC src/gfx/renderer.c src/gfx/font.c)
  target_link_libraries(wye_gfx PUBLIC wye_base PkgConfig::FREETYPE PkgConfig::HARFBUZZ
                        OpenGL::GL)
  target_compile_definitions(wye_gfx PUBLIC GL_SILENCE_DEPRECATION)

  add_executable(wye src/app/main.c src/app/ui.c src/app/editor_view.c src/app/workspace.c
                 src/app/panels.c src/app/assist.c src/app/menus.c src/app/files.c
                 src/app/icon.c)
  target_link_libraries(wye PRIVATE wye_editor wye_workspace wye_collab wye_window
                        wye_gfx)
endif()
