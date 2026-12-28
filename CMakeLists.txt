cmake_minimum_required(VERSION 3.20)
project(wye VERSION 0.9.6 LANGUAGES C)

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
option(WYE_COVERAGE "Record which lines the tests run, for make coverage (clang)" OFF)
set(WYE_APP "AUTO" CACHE STRING "Build the graphical application: AUTO, ON or OFF")
set(WYE_RENDERER "AUTO" CACHE STRING
    "What the application draws with: AUTO (Metal on macOS, OpenGL elsewhere), METAL or OPENGL")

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

if(WYE_COVERAGE)
  # clang's source-based coverage; the vendored code below opts out, it is not ours to test.
  add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
  add_link_options(-fprofile-instr-generate)
endif()

if(WYE_LIBFUZZER)
  # Coverage instrumentation everywhere, so libFuzzer can steer into the libraries.
  add_compile_options(-fsanitize=fuzzer-no-link)
endif()

find_package(Threads REQUIRED)
include_directories(src)

# TLS (src/platform/tls.c) is the one use of OpenSSL. Homebrew may link a newer major version
# as plain "openssl", whose headers would not match the libraries: take openssl@3 unless the
# caller named one.
if(APPLE AND NOT OPENSSL_ROOT_DIR AND NOT DEFINED ENV{OPENSSL_ROOT_DIR})
  find_program(BREW_PROGRAM brew)
  if(BREW_PROGRAM)
    execute_process(COMMAND ${BREW_PROGRAM} --prefix openssl@3
                    OUTPUT_VARIABLE openssl_prefix OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(openssl_prefix AND EXISTS "${openssl_prefix}/include/openssl/ssl.h")
      set(OPENSSL_ROOT_DIR ${openssl_prefix})
    endif()
  endif()
endif()
find_package(OpenSSL 3 REQUIRED)

# --- Headless modules: never link graphics. ---------------------------------

add_library(wye_base STATIC
  src/base/arena.c src/base/array.c src/base/str.c src/base/map.c
  src/base/utf8.c src/base/grapheme.c src/base/pool.c
  src/base/regex.c src/base/fuzzy.c src/base/json.c src/base/jsonc_edit.c src/base/sha256.c src/base/sha512.c src/base/ed25519.c src/base/sha1.c src/base/secret.c
  src/base/keys.c src/base/csv.c
  src/base/md5.c src/base/base64.c
  src/base/inflate.c src/base/zip.c src/base/png.c src/base/svg.c src/base/xml.c src/base/css_color.c)
target_link_libraries(wye_base PUBLIC Threads::Threads m)

add_library(wye_os STATIC src/platform/os.c src/platform/watch.c src/platform/channel.c
  src/platform/process.c src/platform/pty.c src/platform/socket.c src/platform/tls.c
  src/platform/crash.c src/platform/command.c src/platform/serial.c src/platform/record.c)
target_link_libraries(wye_os PUBLIC wye_base)
# Private: OpenSSL's headers are for tls.c alone; what links wye_os still gets the libraries.
target_link_libraries(wye_os PRIVATE OpenSSL::SSL OpenSSL::Crypto)
if(APPLE)
  target_link_libraries(wye_os PUBLIC "-framework CoreServices")
  # The system's video encoder for screen recording (platform/record.h): AVFoundation.
  target_sources(wye_os PRIVATE src/platform/record_avf.m)
  set_source_files_properties(src/platform/record_avf.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(wye_os PUBLIC "-framework AVFoundation" "-framework CoreMedia"
                        "-framework CoreVideo" "-framework Foundation")
endif()

# What the editor measures about itself, and its crash and hang reports: every module
# above can record into it.
add_library(wye_telemetry STATIC src/telemetry/telemetry.c src/telemetry/diagnostics.c
  src/telemetry/cpu.c src/telemetry/memory.c)
target_link_libraries(wye_telemetry PUBLIC wye_os)

add_library(wye_text STATIC
  src/text/tree.c src/text/rope.c src/text/buffer.c src/text/op_codec.c
  src/text/document.c src/text/encoding.c src/text/hex.c src/text/undo_file.c src/text/diff.c src/text/merge3.c src/text/patch.c src/text/markdown.c
  src/text/markdown_cells.c src/text/md_math.c src/text/mermaid.c
  src/text/mermaid_draw.c src/text/mermaid_flowchart.c src/text/mermaid_sequence.c
  src/text/mermaid_class.c src/text/mermaid_state.c src/text/mermaid_er.c
  src/text/mermaid_requirement.c src/text/mermaid_c4.c src/text/mermaid_pie.c
  src/text/mermaid_gantt.c src/text/mermaid_xychart.c src/text/mermaid_quadrant.c
  src/text/mermaid_sankey.c src/text/mermaid_radar.c src/text/mermaid_treemap.c
  src/text/mermaid_packet.c src/text/mermaid_journey.c src/text/mermaid_timeline.c
  src/text/mermaid_gitgraph.c src/text/mermaid_mindmap.c src/text/mermaid_kanban.c
  src/text/mermaid_block.c src/text/mermaid_architecture.c
  src/text/search.c src/text/multibuffer.c src/text/notebook.c)
target_link_libraries(wye_text PUBLIC wye_telemetry)

# Third-party code (see third_party/README.md) is built without Wye's warning
# flags: it is not ours to fix.
add_library(tree_sitter STATIC third_party/tree-sitter/src/lib.c)
target_include_directories(tree_sitter PRIVATE third_party/tree-sitter/src
                           PUBLIC third_party/tree-sitter/include)
target_compile_options(tree_sitter PRIVATE -w)
if(WYE_COVERAGE)
  target_compile_options(tree_sitter PRIVATE -fno-profile-instr-generate -fno-coverage-mapping)
endif()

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
  third_party/tree-sitter-typescript/tsx/src/parser.c
  third_party/tree-sitter-typescript/tsx/src/scanner.c
  third_party/tree-sitter-bash/src/parser.c third_party/tree-sitter-bash/src/scanner.c
  third_party/tree-sitter-yaml/src/parser.c third_party/tree-sitter-yaml/src/scanner.c
  third_party/tree-sitter-toml/src/parser.c third_party/tree-sitter-toml/src/scanner.c
  third_party/tree-sitter-elixir/src/parser.c third_party/tree-sitter-elixir/src/scanner.c
  third_party/tree-sitter-erlang/src/parser.c third_party/tree-sitter-erlang/src/scanner.c
  third_party/tree-sitter-lua/src/parser.c third_party/tree-sitter-lua/src/scanner.c
  third_party/tree-sitter-haskell/src/parser.c third_party/tree-sitter-haskell/src/scanner.c
  third_party/tree-sitter-ocaml/grammars/ocaml/src/parser.c
  third_party/tree-sitter-ocaml/grammars/ocaml/src/scanner.c
  third_party/tree-sitter-ocaml/grammars/interface/src/parser.c
  third_party/tree-sitter-ocaml/grammars/interface/src/scanner.c
  third_party/tree-sitter-lean/src/parser.c third_party/tree-sitter-lean/src/scanner.c
  third_party/tree-sitter-clojure/src/parser.c
  third_party/tree-sitter-gleam/src/parser.c third_party/tree-sitter-gleam/src/scanner.c
  third_party/tree-sitter-r/src/parser.c third_party/tree-sitter-r/src/scanner.c
  third_party/tree-sitter-roc/src/parser.c third_party/tree-sitter-roc/src/scanner.c
  third_party/tree-sitter-ruby/src/parser.c third_party/tree-sitter-ruby/src/scanner.c
  third_party/tree-sitter-zig/src/parser.c
  third_party/tree-sitter-latex/src/parser.c third_party/tree-sitter-latex/src/scanner.c
  third_party/tree-sitter-sql/src/parser.c third_party/tree-sitter-sql/src/scanner.c
  third_party/tree-sitter-go/src/parser.c
  third_party/tree-sitter-go-mod/src/parser.c
  third_party/tree-sitter-dockerfile/src/parser.c third_party/tree-sitter-dockerfile/src/scanner.c
  third_party/tree-sitter-caddyfile/src/parser.c third_party/tree-sitter-caddyfile/src/scanner.c
  third_party/tree-sitter-make/src/parser.c
  third_party/tree-sitter-cmake/src/parser.c third_party/tree-sitter-cmake/src/scanner.c
  third_party/tree-sitter-awk/src/parser.c third_party/tree-sitter-awk/src/scanner.c
  third_party/tree-sitter-css/src/parser.c third_party/tree-sitter-css/src/scanner.c
  third_party/tree-sitter-scss/src/parser.c third_party/tree-sitter-scss/src/scanner.c
  third_party/tree-sitter-less/src/parser.c third_party/tree-sitter-less/src/scanner.c
  third_party/tree-sitter-html/src/parser.c third_party/tree-sitter-html/src/scanner.c
  third_party/tree-sitter-query/src/parser.c
  third_party/tree-sitter-racket/src/parser.c third_party/tree-sitter-racket/src/scanner.c
  third_party/tree-sitter-asm/src/parser.c
  third_party/tree-sitter-commonlisp/src/parser.c
  third_party/tree-sitter-elisp/src/parser.c
  third_party/tree-sitter-scheme/src/parser.c
  third_party/tree-sitter-php/php/src/parser.c third_party/tree-sitter-php/php/src/scanner.c
  third_party/tree-sitter-objc/src/parser.c
  third_party/tree-sitter-fsharp/fsharp/src/parser.c third_party/tree-sitter-fsharp/fsharp/src/scanner.c
  third_party/tree-sitter-fsharp/fsharp_signature/src/parser.c
  third_party/tree-sitter-fsharp/fsharp_signature/src/scanner.c
  third_party/tree-sitter-julia/src/parser.c third_party/tree-sitter-julia/src/scanner.c
  third_party/tree-sitter-nim/src/parser.c third_party/tree-sitter-nim/src/scanner.c
  third_party/tree-sitter-elm/src/parser.c third_party/tree-sitter-elm/src/scanner.c
  third_party/tree-sitter-proto/src/parser.c
  third_party/tree-sitter-ada/src/parser.c
  third_party/tree-sitter-ini/src/parser.c
  third_party/tree-sitter-po/src/parser.c
  third_party/tree-sitter-diff/src/parser.c
  third_party/tree-sitter-gitcommit/src/parser.c third_party/tree-sitter-gitcommit/src/scanner.c
  third_party/tree-sitter-csv/csv/src/parser.c
  third_party/tree-sitter-csv/tsv/src/parser.c
  third_party/tree-sitter-java/src/parser.c
  third_party/tree-sitter-kotlin/src/parser.c third_party/tree-sitter-kotlin/src/scanner.c
  third_party/tree-sitter-c-sharp/src/parser.c third_party/tree-sitter-c-sharp/src/scanner.c
  third_party/tree-sitter-swift/src/parser.c third_party/tree-sitter-swift/src/scanner.c
  third_party/tree-sitter-prolog/src/parser.c
  third_party/tree-sitter-perl/src/parser.c third_party/tree-sitter-perl/src/scanner.c
  third_party/tree-sitter-scala/src/parser.c third_party/tree-sitter-scala/src/scanner.c
  third_party/tree-sitter-graphql/src/parser.c
  third_party/tree-sitter-openscad/src/parser.c
  third_party/tree-sitter-pio/src/parser.c third_party/tree-sitter-pio/src/scanner.c
  third_party/tree-sitter-ifc/src/parser.c
  third_party/tree-sitter-hcl/src/parser.c third_party/tree-sitter-hcl/src/scanner.c
  third_party/tree-sitter-nix/src/parser.c third_party/tree-sitter-nix/src/scanner.c
  third_party/tree-sitter-xml/xml/src/parser.c third_party/tree-sitter-xml/xml/src/scanner.c
  third_party/tree-sitter-xml/dtd/src/parser.c third_party/tree-sitter-xml/dtd/src/scanner.c)
target_compile_options(wye_grammars PRIVATE -w)
# Scanners that expect their own headers on the path: TypeScript's two, Gleam's, HTML's,
# OCaml's two, Racket's, Nix's, XML's, DTD's, PHP's and F#'s two (the last four through a shared
# common/scanner.h, which looks for them too), Git commit messages' and Perl's, whose tables are
# headers.
foreach(part typescript tsx)
  set_source_files_properties(third_party/tree-sitter-typescript/${part}/src/scanner.c
    PROPERTIES INCLUDE_DIRECTORIES
    ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-typescript/${part}/src)
endforeach()
set_source_files_properties(third_party/tree-sitter-html/src/scanner.c
  PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-html/src)
set_source_files_properties(third_party/tree-sitter-gleam/src/scanner.c
  PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-gleam/src)
set_source_files_properties(third_party/tree-sitter-latex/src/scanner.c
  PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-latex/src)
foreach(part racket nix xml/xml xml/dtd php/php fsharp/fsharp fsharp/fsharp_signature gitcommit
    perl)
  set_source_files_properties(third_party/tree-sitter-${part}/src/scanner.c
    PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-${part}/src)
endforeach()
# Prolog's and GraphQL's parsers were generated by an old tree-sitter, which wrote
# <tree_sitter/parser.h>.
foreach(part prolog graphql)
  set_source_files_properties(third_party/tree-sitter-${part}/src/parser.c
    PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-${part}/src)
endforeach()
foreach(part ocaml interface)
  set_source_files_properties(third_party/tree-sitter-ocaml/grammars/${part}/src/scanner.c
    PROPERTIES INCLUDE_DIRECTORIES
    ${CMAKE_SOURCE_DIR}/third_party/tree-sitter-ocaml/grammars/${part}/src)
endforeach()
# The generated parsers are large tables: sanitizing them only slows the tests.
target_compile_options(wye_grammars PRIVATE -fno-sanitize=all)
if(WYE_COVERAGE)
  target_compile_options(wye_grammars PRIVATE -fno-profile-instr-generate -fno-coverage-mapping)
endif()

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
  k_query_python_runnables ${Q}/python/runnables.scm
  k_query_python_cells ${Q}/python/cells.scm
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
  k_query_rust_runnables ${Q}/rust/runnables.scm
  k_query_javascript_highlights ${TP}/tree-sitter-javascript/queries/highlights.scm
  k_query_javascript_injections ${Q}/javascript/injections.scm
  k_query_javascript_runnables ${Q}/javascript/runnables.scm
  k_query_javascript_folds ${Q}/javascript/folds.scm
  k_query_javascript_indents ${Q}/javascript/indents.scm
  k_query_javascript_outline ${Q}/javascript/outline.scm
  k_query_typescript_highlights ${TP}/tree-sitter-typescript/queries/highlights.scm
  k_query_typescript_folds ${Q}/typescript/folds.scm
  k_query_typescript_indents ${Q}/typescript/indents.scm
  k_query_typescript_outline ${Q}/typescript/outline.scm
  k_query_jsx_highlights ${Q}/jsx/highlights.scm
  k_query_tsx_folds ${Q}/tsx/folds.scm
  k_query_tsx_indents ${Q}/tsx/indents.scm
  k_query_tsx_outline ${Q}/tsx/outline.scm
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
  k_query_lua_highlights ${TP}/tree-sitter-lua/queries/highlights.scm
  k_query_lua_folds ${Q}/lua/folds.scm
  k_query_lua_indents ${Q}/lua/indents.scm
  k_query_lua_outline ${Q}/lua/outline.scm
  k_query_haskell_highlights ${Q}/haskell/highlights.scm
  k_query_haskell_folds ${Q}/haskell/folds.scm
  k_query_haskell_indents ${Q}/haskell/indents.scm
  k_query_haskell_outline ${Q}/haskell/outline.scm
  k_query_ocaml_highlights ${TP}/tree-sitter-ocaml/queries/highlights.scm
  k_query_ocaml_folds ${Q}/ocaml/folds.scm
  k_query_ocaml_indents ${Q}/ocaml/indents.scm
  k_query_ocaml_outline ${Q}/ocaml/outline.scm
  k_query_ocaml_interface_outline ${Q}/ocaml/outline_interface.scm
  k_query_lean_highlights ${TP}/tree-sitter-lean/queries/highlights.scm
  k_query_lean_folds ${Q}/lean/folds.scm
  k_query_lean_indents ${Q}/lean/indents.scm
  k_query_lean_outline ${Q}/lean/outline.scm
  k_query_clojure_highlights ${Q}/clojure/highlights.scm
  k_query_clojure_folds ${Q}/clojure/folds.scm
  k_query_clojure_indents ${Q}/clojure/indents.scm
  k_query_clojure_outline ${Q}/clojure/outline.scm
  k_query_gleam_highlights ${Q}/gleam/highlights.scm
  k_query_gleam_folds ${Q}/gleam/folds.scm
  k_query_gleam_indents ${Q}/gleam/indents.scm
  k_query_gleam_outline ${Q}/gleam/outline.scm
  k_query_r_highlights ${TP}/tree-sitter-r/queries/highlights.scm
  k_query_r_folds ${Q}/r/folds.scm
  k_query_r_indents ${Q}/r/indents.scm
  k_query_r_outline ${Q}/r/outline.scm
  k_query_roc_highlights ${TP}/tree-sitter-roc/queries/highlights.scm
  k_query_roc_folds ${Q}/roc/folds.scm
  k_query_roc_indents ${Q}/roc/indents.scm
  k_query_roc_outline ${Q}/roc/outline.scm
  k_query_ruby_highlights ${Q}/ruby/highlights.scm
  k_query_ruby_folds ${Q}/ruby/folds.scm
  k_query_ruby_indents ${Q}/ruby/indents.scm
  k_query_ruby_outline ${Q}/ruby/outline.scm
  k_query_zig_highlights ${Q}/zig/highlights.scm
  k_query_zig_folds ${Q}/zig/folds.scm
  k_query_zig_indents ${Q}/zig/indents.scm
  k_query_zig_outline ${Q}/zig/outline.scm
  k_query_latex_highlights ${Q}/latex/highlights.scm
  k_query_latex_injections ${Q}/latex/injections.scm
  k_query_latex_folds ${Q}/latex/folds.scm
  k_query_latex_indents ${Q}/latex/indents.scm
  k_query_latex_outline ${Q}/latex/outline.scm
  k_query_latex_runnables ${Q}/latex/runnables.scm
  k_query_sql_upstream_highlights ${TP}/tree-sitter-sql/queries/highlights.scm
  k_query_sql_highlights ${Q}/sql/highlights.scm
  k_query_sql_folds ${Q}/sql/folds.scm
  k_query_sql_indents ${Q}/sql/indents.scm
  k_query_sql_outline ${Q}/sql/outline.scm
  k_query_go_highlights ${Q}/go/highlights.scm
  k_query_go_folds ${Q}/go/folds.scm
  k_query_go_indents ${Q}/go/indents.scm
  k_query_go_outline ${Q}/go/outline.scm
  k_query_go_runnables ${Q}/go/runnables.scm
  k_query_gomod_highlights ${TP}/tree-sitter-go-mod/queries/highlights.scm
  k_query_gomod_folds ${Q}/gomod/folds.scm
  k_query_gomod_indents ${Q}/gomod/indents.scm
  k_query_gomod_outline ${Q}/gomod/outline.scm
  k_query_dockerfile_highlights ${TP}/tree-sitter-dockerfile/queries/highlights.scm
  k_query_dockerfile_injections ${Q}/dockerfile/injections.scm
  k_query_dockerfile_folds ${Q}/dockerfile/folds.scm
  k_query_dockerfile_indents ${Q}/dockerfile/indents.scm
  k_query_dockerfile_outline ${Q}/dockerfile/outline.scm
  k_query_caddyfile_highlights ${TP}/tree-sitter-caddyfile/queries/highlights.scm
  k_query_caddyfile_folds ${Q}/caddyfile/folds.scm
  k_query_caddyfile_indents ${Q}/caddyfile/indents.scm
  k_query_caddyfile_outline ${Q}/caddyfile/outline.scm
  k_query_makefile_highlights ${TP}/tree-sitter-make/queries/highlights.scm
  k_query_cmake_highlights ${TP}/tree-sitter-cmake/queries/highlights.scm
  k_query_cmake_folds ${Q}/cmake/folds.scm
  k_query_cmake_indents ${Q}/cmake/indents.scm
  k_query_cmake_outline ${Q}/cmake/outline.scm
  k_query_awk_highlights ${Q}/awk/highlights.scm
  k_query_awk_folds ${Q}/awk/folds.scm
  k_query_awk_indents ${Q}/awk/indents.scm
  k_query_awk_outline ${Q}/awk/outline.scm
  k_query_makefile_injections ${Q}/makefile/injections.scm
  k_query_makefile_runnables ${Q}/makefile/runnables.scm
  k_query_makefile_folds ${Q}/makefile/folds.scm
  k_query_makefile_indents ${Q}/makefile/indents.scm
  k_query_makefile_outline ${Q}/makefile/outline.scm
  k_query_css_highlights ${TP}/tree-sitter-css/queries/highlights.scm
  k_query_css_folds ${Q}/css/folds.scm
  k_query_css_indents ${Q}/css/indents.scm
  k_query_css_outline ${Q}/css/outline.scm
  k_query_scss_highlights ${TP}/tree-sitter-scss/queries/highlights.scm
  k_query_scss_folds ${Q}/scss/folds.scm
  k_query_scss_indents ${Q}/scss/indents.scm
  k_query_scss_outline ${Q}/scss/outline.scm
  k_query_less_highlights ${TP}/tree-sitter-less/queries/highlights.scm
  k_query_less_folds ${Q}/less/folds.scm
  k_query_less_indents ${Q}/less/indents.scm
  k_query_less_outline ${Q}/less/outline.scm
  k_query_html_highlights ${TP}/tree-sitter-html/queries/highlights.scm
  k_query_html_injections ${TP}/tree-sitter-html/queries/injections.scm
  k_query_html_folds ${Q}/html/folds.scm
  k_query_html_indents ${Q}/html/indents.scm
  k_query_html_outline ${Q}/html/outline.scm
  k_query_query_highlights ${Q}/query/highlights.scm
  k_query_query_folds ${Q}/query/folds.scm
  k_query_query_indents ${Q}/query/indents.scm
  k_query_query_outline ${Q}/query/outline.scm
  k_query_racket_highlights ${Q}/racket/highlights.scm
  k_query_racket_folds ${Q}/racket/folds.scm
  k_query_racket_indents ${Q}/racket/indents.scm
  k_query_racket_outline ${Q}/racket/outline.scm
  k_query_racket_locals ${Q}/racket/locals.scm
  k_query_asm_highlights ${Q}/asm/highlights.scm
  k_query_asm_folds ${Q}/asm/folds.scm
  k_query_asm_indents ${Q}/asm/indents.scm
  k_query_asm_outline ${Q}/asm/outline.scm
  k_query_commonlisp_highlights ${Q}/commonlisp/highlights.scm
  k_query_commonlisp_folds ${Q}/commonlisp/folds.scm
  k_query_commonlisp_indents ${Q}/commonlisp/indents.scm
  k_query_commonlisp_outline ${Q}/commonlisp/outline.scm
  k_query_elisp_highlights ${TP}/tree-sitter-elisp/queries/highlights.scm
  k_query_elisp_folds ${Q}/elisp/folds.scm
  k_query_elisp_indents ${Q}/elisp/indents.scm
  k_query_elisp_outline ${Q}/elisp/outline.scm
  k_query_lisp_highlights ${Q}/lisp/highlights.scm
  k_query_lisp_folds ${Q}/lisp/folds.scm
  k_query_lisp_indents ${Q}/lisp/indents.scm
  k_query_lisp_outline ${Q}/lisp/outline.scm
  k_query_php_upstream_highlights ${TP}/tree-sitter-php/queries/highlights.scm
  k_query_php_highlights ${Q}/php/highlights.scm
  k_query_php_injections ${Q}/php/injections.scm
  k_query_php_folds ${Q}/php/folds.scm
  k_query_php_indents ${Q}/php/indents.scm
  k_query_php_outline ${Q}/php/outline.scm
  k_query_objc_highlights ${Q}/objc/highlights.scm
  k_query_objc_outline ${Q}/objc/outline.scm
  k_query_fsharp_highlights ${TP}/tree-sitter-fsharp/queries/highlights.scm
  k_query_fsharp_folds ${Q}/fsharp/folds.scm
  k_query_fsharp_indents ${Q}/fsharp/indents.scm
  k_query_fsharp_outline ${Q}/fsharp/outline.scm
  k_query_fsharp_signature_highlights ${Q}/fsharp/highlights_signature.scm
  k_query_fsharp_signature_folds ${Q}/fsharp/folds_signature.scm
  k_query_fsharp_signature_indents ${Q}/fsharp/indents_signature.scm
  k_query_fsharp_signature_outline ${Q}/fsharp/outline_signature.scm
  k_query_julia_highlights ${TP}/tree-sitter-julia/queries/highlights.scm
  k_query_julia_folds ${Q}/julia/folds.scm
  k_query_julia_indents ${Q}/julia/indents.scm
  k_query_julia_outline ${Q}/julia/outline.scm
  k_query_nim_highlights ${TP}/tree-sitter-nim/queries/highlights.scm
  k_query_nim_folds ${Q}/nim/folds.scm
  k_query_nim_indents ${Q}/nim/indents.scm
  k_query_nim_outline ${Q}/nim/outline.scm
  k_query_elm_highlights ${TP}/tree-sitter-elm/queries/highlights.scm
  k_query_elm_folds ${Q}/elm/folds.scm
  k_query_elm_indents ${Q}/elm/indents.scm
  k_query_elm_outline ${Q}/elm/outline.scm
  k_query_proto_highlights ${TP}/tree-sitter-proto/queries/highlights.scm
  k_query_proto_folds ${Q}/proto/folds.scm
  k_query_proto_indents ${Q}/proto/indents.scm
  k_query_proto_outline ${Q}/proto/outline.scm
  k_query_ada_highlights ${TP}/tree-sitter-ada/queries/highlights.scm
  k_query_ada_folds ${Q}/ada/folds.scm
  k_query_ada_indents ${Q}/ada/indents.scm
  k_query_ada_outline ${Q}/ada/outline.scm
  k_query_ini_upstream_highlights ${TP}/tree-sitter-ini/queries/highlights.scm
  k_query_ini_highlights ${Q}/ini/highlights.scm
  k_query_ini_folds ${Q}/ini/folds.scm
  k_query_ini_outline ${Q}/ini/outline.scm
  k_query_po_highlights ${TP}/tree-sitter-po/queries/highlights.scm
  k_query_diff_highlights ${TP}/tree-sitter-diff/queries/highlights.scm
  k_query_diff_folds ${Q}/diff/folds.scm
  k_query_diff_outline ${Q}/diff/outline.scm
  k_query_gitcommit_highlights ${TP}/tree-sitter-gitcommit/queries/highlights.scm
  k_query_gitcommit_injections ${TP}/tree-sitter-gitcommit/queries/injections.scm
  k_query_csv_highlights ${Q}/csv/highlights.scm
  k_query_tsv_highlights ${Q}/tsv/highlights.scm
  k_query_java_highlights ${TP}/tree-sitter-java/queries/highlights.scm
  k_query_java_folds ${Q}/java/folds.scm
  k_query_java_indents ${Q}/java/indents.scm
  k_query_java_outline ${Q}/java/outline.scm
  k_query_kotlin_highlights ${TP}/tree-sitter-kotlin/queries/highlights.scm
  k_query_kotlin_folds ${Q}/kotlin/folds.scm
  k_query_kotlin_indents ${Q}/kotlin/indents.scm
  k_query_kotlin_outline ${Q}/kotlin/outline.scm
  k_query_csharp_highlights ${TP}/tree-sitter-c-sharp/queries/highlights.scm
  k_query_csharp_folds ${Q}/csharp/folds.scm
  k_query_csharp_indents ${Q}/csharp/indents.scm
  k_query_csharp_outline ${Q}/csharp/outline.scm
  k_query_swift_highlights ${TP}/tree-sitter-swift/queries/highlights.scm
  k_query_swift_folds ${Q}/swift/folds.scm
  k_query_swift_indents ${Q}/swift/indents.scm
  k_query_swift_outline ${Q}/swift/outline.scm
  k_query_prolog_highlights ${Q}/prolog/highlights.scm
  k_query_prolog_folds ${Q}/prolog/folds.scm
  k_query_prolog_indents ${Q}/prolog/indents.scm
  k_query_prolog_outline ${Q}/prolog/outline.scm
  k_query_perl_highlights ${Q}/perl/highlights.scm
  k_query_perl_folds ${Q}/perl/folds.scm
  k_query_perl_indents ${Q}/perl/indents.scm
  k_query_perl_outline ${Q}/perl/outline.scm
  k_query_scala_highlights ${TP}/tree-sitter-scala/queries/highlights.scm
  k_query_scala_folds ${Q}/scala/folds.scm
  k_query_scala_indents ${Q}/scala/indents.scm
  k_query_scala_outline ${Q}/scala/outline.scm
  k_query_graphql_highlights ${TP}/tree-sitter-graphql/queries/graphql/highlights.scm
  k_query_graphql_folds ${Q}/graphql/folds.scm
  k_query_graphql_indents ${Q}/graphql/indents.scm
  k_query_graphql_outline ${Q}/graphql/outline.scm
  k_query_hcl_highlights ${Q}/hcl/highlights.scm
  k_query_hcl_folds ${Q}/hcl/folds.scm
  k_query_hcl_indents ${Q}/hcl/indents.scm
  k_query_hcl_outline ${Q}/hcl/outline.scm
  k_query_terraform_highlights ${Q}/terraform/highlights.scm
  k_query_arduino_highlights ${Q}/arduino/highlights.scm
  k_query_openscad_highlights ${TP}/tree-sitter-openscad/queries/highlights.scm
  k_query_openscad_folds ${Q}/openscad/folds.scm
  k_query_openscad_indents ${Q}/openscad/indents.scm
  k_query_openscad_outline ${Q}/openscad/outline.scm
  k_query_stl_highlights ${Q}/stl/highlights.scm
  k_query_stl_outline ${Q}/stl/outline.scm
  k_query_step_highlights ${Q}/step/highlights.scm
  k_query_step_folds ${Q}/step/folds.scm
  k_query_step_outline ${Q}/step/outline.scm
  k_query_pio_highlights ${TP}/tree-sitter-pio/queries/highlights.scm
  k_query_pio_injections ${TP}/tree-sitter-pio/queries/injections.scm
  k_query_pio_folds ${Q}/pio/folds.scm
  k_query_pio_outline ${Q}/pio/outline.scm
  k_query_nix_highlights ${Q}/nix/highlights.scm
  k_query_nix_folds ${Q}/nix/folds.scm
  k_query_nix_indents ${Q}/nix/indents.scm
  k_query_nix_outline ${Q}/nix/outline.scm
  k_query_xml_highlights ${Q}/xml/highlights.scm
  k_query_xml_folds ${Q}/xml/folds.scm
  k_query_xml_indents ${Q}/xml/indents.scm
  k_query_xml_outline ${Q}/xml/outline.scm
  k_query_dtd_highlights ${Q}/dtd/highlights.scm
  k_query_dtd_folds ${Q}/dtd/folds.scm
  k_query_dtd_indents ${Q}/dtd/indents.scm
  k_query_dtd_outline ${Q}/dtd/outline.scm
  k_query_markdown_highlights ${TP}/tree-sitter-markdown/tree-sitter-markdown/queries/highlights.scm
  k_query_markdown_injections ${TP}/tree-sitter-markdown/tree-sitter-markdown/queries/injections.scm
  k_query_markdown_folds ${Q}/markdown/folds.scm
  k_query_markdown_outline ${Q}/markdown/outline.scm
  k_query_markdown_inline_highlights
    ${TP}/tree-sitter-markdown/tree-sitter-markdown-inline/queries/highlights.scm)

add_library(wye_language STATIC src/language/language.c src/language/syntax.c src/language/cells.c
  src/language/rpc.c src/language/snippet.c src/language/lsp.c src/language/lsp_parse.c
  src/language/install.c
  src/language/python_syntax.c src/language/python_inspect.c src/language/python_refactor.c
  src/language/python_postfix.c
  ${CMAKE_BINARY_DIR}/embedded_queries.c)
target_link_libraries(wye_language PUBLIC wye_text PRIVATE tree_sitter wye_grammars ${CMAKE_DL_LIBS})

add_library(wye_display STATIC src/display/display_map.c src/display/indent_guides.c
  src/display/minimap.c)
target_link_libraries(wye_display PUBLIC wye_language)

add_library(wye_editor STATIC src/editor/editor.c src/editor/transform.c
  src/editor/emmet.c src/editor/html_tags.c src/editor/modal.c src/editor/modal_text.c
  src/editor/modal_vim.c src/editor/modal_helix.c src/editor/modal_ex.c)
target_link_libraries(wye_editor PUBLIC wye_display)

# A grammar built as a shared library, to test loading grammars at run time.
add_library(test_grammar_json MODULE third_party/tree-sitter-json/src/parser.c)
target_compile_options(test_grammar_json PRIVATE -w -fno-sanitize=all) # see test_grammar_quill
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

# An extension for `make smoke-ext` and the tests: the JSON grammar again,
# under the name of a language Wye does not know, with the example's commands.
if(APPLE)
  set(EXT_LIBRARY_SUFFIX ".dylib")
else()
  set(EXT_LIBRARY_SUFFIX ".so")
endif()
set(TEST_EXT_DIR ${CMAKE_BINARY_DIR}/test-extension/quill)
add_library(test_grammar_quill MODULE third_party/tree-sitter-json/src/parser.c)
# Not instrumented, as the grammars built into Wye are not: the tests load and
# close these libraries more than once, and ASan loses track of the globals of
# an instrumented library that is closed and opened again.
target_compile_options(test_grammar_quill PRIVATE -w -fno-sanitize=all)
target_compile_definitions(test_grammar_quill PRIVATE tree_sitter_json=tree_sitter_quill)
set_target_properties(test_grammar_quill PROPERTIES PREFIX "" OUTPUT_NAME "quill"
                      SUFFIX "${EXT_LIBRARY_SUFFIX}"
                      LIBRARY_OUTPUT_DIRECTORY ${TEST_EXT_DIR}/grammar)
file(MAKE_DIRECTORY ${TEST_EXT_DIR}/queries ${TEST_EXT_DIR}/themes)
configure_file(queries/json/highlights.scm ${TEST_EXT_DIR}/queries/highlights.scm COPYONLY)
configure_file(queries/json/outline.scm ${TEST_EXT_DIR}/queries/outline.scm COPYONLY)
configure_file(extensions/example/example.wasm ${TEST_EXT_DIR}/commands.wasm COPYONLY)
set(WYE_FAKE_LSP ${CMAKE_BINARY_DIR}/fake_lsp)
configure_file(tests/data/quill-extension.json ${TEST_EXT_DIR}/extension.json @ONLY)
configure_file(tests/data/quill-night.json ${TEST_EXT_DIR}/themes/night.json COPYONLY)

# Headless building blocks of the workspace: .gitignore rules and the
# terminal core.
add_library(wye_workspace STATIC src/workspace/ignore.c src/workspace/project.c
  src/workspace/config.c src/workspace/settings_schema.c src/workspace/theme_palettes.c src/workspace/icon_theme.c src/workspace/keycast.c src/workspace/project_search.c src/workspace/tasks.c src/workspace/disk_usage.c src/workspace/code_stats.c src/workspace/git.c src/workspace/conflict.c src/workspace/rebase.c src/workspace/spell.c src/workspace/user_snippets.c src/workspace/review.c
  src/workspace/test_results.c src/workspace/js_test.c src/workspace/bookmarks.c
  src/workspace/coverage.c
  src/workspace/worktree.c
  src/workspace/windows.c
  src/workspace/hot_exit.c
  src/workspace/local_history.c
  src/workspace/editorconfig.c
  src/workspace/macro.c
  src/workspace/python_env.c src/workspace/python_packages.c src/workspace/python_data.c
  src/ui/layout.c)
target_link_libraries(wye_workspace PUBLIC wye_text)

# Collaboration: a buffer shared over a socket, and what the
# network needs around it.
add_library(wye_collab STATIC src/collab/share.c
  src/collab/net.c src/collab/crypto.c src/collab/relay.c src/collab/session.c
  src/collab/hosting.c src/collab/remote.c)
target_link_libraries(wye_collab PUBLIC wye_language wye_workspace)
# The relay, and a host without a window (remote development). Headless: they
# build on a server that has neither a display nor the graphics libraries.
add_executable(wye-relay src/collab/relay_main.c)
target_link_libraries(wye-relay PRIVATE wye_collab)
add_executable(wye-host src/collab/host_main.c)
target_link_libraries(wye-host PRIVATE wye_collab)
# Relay, host and guests as real processes typing at each other: make collab-soak.
add_executable(collab_soak tests/collab_soak.c)
target_link_libraries(collab_soak PRIVATE wye_collab)

# A board on USB: UF2 files, bootloader drives, the flash. Over base and platform only.
add_library(wye_device STATIC src/device/uf2.c src/device/flash.c)
target_link_libraries(wye_device PUBLIC wye_os)

# The debug adapter client, and the adapter that drives gdb for targets behind a gdb server.
add_library(wye_debug STATIC
  src/debug/dap.c src/debug/dap_config.c
  src/debug/gdbmi.c src/debug/svd.c src/debug/gdb_adapter.c)
target_link_libraries(wye_debug PUBLIC wye_language)
# That adapter as a program of its own, which the editor starts beside itself. Headless.
add_executable(wye-gdb src/debug/gdb_main.c)
target_link_libraries(wye-gdb PRIVATE wye_debug)

# The HTTP client and child processes with pipes (once part of wye_ai, moved out so
# that wye_docker can use them). Over base and platform only.
add_library(wye_net STATIC src/net/http.c src/net/http_file.c src/net/spawn.c src/net/control.c src/net/instance.c
  src/net/hosting.c src/net/hosting_github.c src/net/hosting_gitlab.c src/net/hosting_bitbucket.c
  src/net/zmtp.c src/net/jupyter.c src/net/update.c src/net/http_serve.c
  src/net/oauth.c)
target_link_libraries(wye_net PUBLIC wye_os)

# Documents made into text: Office, OpenDocument, EPUB, RTF, ZIP archives and web pages; and
# spreadsheets and CSV as cells. Over text for the code pages of RTF.
add_library(wye_office STATIC
  src/office/office.c src/office/office_ooxml.c src/office/office_odf.c src/office/office_legacy.c
  src/office/sheet.c src/office/html_text.c src/office/receipt.c)
target_link_libraries(wye_office PUBLIC wye_text)

# What a screen reader is told about a window: the tree of its controls, the comparison of two
# frames, the requests that come back, and texts read through rope clones. Over text for the
# rope. For Linux, the trees as AT-SPI objects and the D-Bus client that serves them; the
# sounds of what a line has, as samples.
add_library(wye_a11y STATIC src/a11y/a11y.c src/a11y/dbus.c src/a11y/atspi.c
  src/a11y/atspi_bridge.c src/a11y/sounds.c)
target_link_libraries(wye_a11y PUBLIC wye_text)

# The web for an agent: the sites it may reach, a search service, and a browser of the
# Chromium family driven as a child process over the Chrome DevTools Protocol. Headless.
add_library(wye_browser STATIC src/browser/site_rules.c src/browser/search.c src/browser/cdp.c
  src/browser/snapshot.c src/browser/capture.c src/browser/browser.c)
target_link_libraries(wye_browser PUBLIC wye_net wye_record)

# Model providers, tools, MCP, the agent loop and ACP.
add_library(wye_ai STATIC
  src/ai/provider.c src/ai/gemini.c src/ai/image_gen.c src/ai/tools.c src/ai/web.c src/ai/mcp.c src/ai/mcp_http.c src/ai/mcp_apps.c src/ai/agent.c src/ai/acp.c
  src/ai/rules.c src/ai/thread_file.c src/ai/proposal.c src/ai/command_rules.c src/ai/inline_assist.c
  src/ai/follow.c src/ai/checkpoint.c src/ai/rule_library.c src/ai/profile.c
  src/ai/agent_plan.c)
target_link_libraries(wye_ai PUBLIC wye_net wye_language wye_workspace wye_office wye_browser)

# The WebAssembly interpreter and the extension loader.
# extensions/wye.h goes into the tool, which writes it into a new extension's folder.
embed_text(${CMAKE_BINARY_DIR}/embedded_ext_sdk.c
  k_ext_sdk_header ${CMAKE_SOURCE_DIR}/extensions/wye.h)
add_library(wye_ext STATIC
  src/ext/wasm.c src/ext/extension.c src/ext/run.c src/ext/registry.c src/ext/tool.c
  ${CMAKE_BINARY_DIR}/embedded_ext_sdk.c)
target_link_libraries(wye_ext PUBLIC wye_language wye_workspace)
# The tool of an extension's author, and of a registry's checks. Headless.
add_executable(wye-ext src/ext/ext_main.c)
target_link_libraries(wye-ext PRIVATE wye_ext)

# Edit predictions from a local model.
add_library(wye_predict STATIC
  src/predict/history.c src/predict/prompt.c src/predict/predict.c src/predict/models.c
  src/predict/server.c)
target_link_libraries(wye_predict PUBLIC wye_ai)

# Voice input: dictation and spoken commands through a Whisper server. Reuses the download
# of edit predictions (predict_fetch), hence over wye_predict.
add_library(wye_voice STATIC
  src/voice/settings.c src/voice/audio.c src/voice/transcribe.c src/voice/command.c
  src/voice/server.c)
target_link_libraries(wye_voice PUBLIC wye_predict)

# Data sources: the protocols of PostgreSQL, MySQL and SQL Server, the sqlite3 program,
# connections, the catalog and the SQL tokenizer the safety rules go by.
add_library(wye_db STATIC
  src/db/pg_proto.c src/db/pg.c src/db/db.c src/db/sql.c src/db/sources.c src/db/catalog.c
  src/db/export.c src/db/edit.c src/db/import.c src/db/plan.c src/db/session.c src/db/mysql.c
  src/db/tds.c src/db/sqlite.c)
# wye_net for the sqlite3 program, run with its stderr on a pipe of its own.
target_link_libraries(wye_db PUBLIC wye_net)

# Containers: where Docker and Podman listen, the Engine API, the model of the machine, the
# topology of Compose projects and pods, the layout of the graph, and the podman program asked
# for a socket. Over the HTTP client only.
add_library(wye_docker STATIC
  src/docker/endpoint.c src/docker/model.c src/docker/topology.c src/docker/layout.c
  src/docker/engine.c src/docker/podman.c)
target_link_libraries(wye_docker PUBLIC wye_net)

# Kubernetes, read only, through kubectl: its configuration, the proxy it runs, the API's
# objects and the graph of a cluster. Over the HTTP client only.
add_library(wye_kube STATIC src/kube/model.c src/kube/topology.c src/kube/engine.c)
target_link_libraries(wye_kube PUBLIC wye_net)

# Printed circuit boards: the Gerber, Excellon and KiCad readers and the renderer that draws
# a board into pixels on the processor. Over base only.
add_library(wye_pcb STATIC
  src/pcb/pcb.c src/pcb/gerber.c src/pcb/excellon.c src/pcb/kicad.c src/pcb/render.c)
target_link_libraries(wye_pcb PUBLIC wye_base)

# 3D models: the STL reader and the renderer that draws a model into pixels on the processor.
# Over base only.
add_library(wye_mesh STATIC src/mesh/mesh.c src/mesh/stl.c src/mesh/render.c)
target_link_libraries(wye_mesh PUBLIC wye_base)

# Screen recording without the screen: its clock, the part of the frame it takes, the file's
# name, and the thread that hands frames to the encoder (the system's, or ffmpeg's through a
# Matroska stream). Over base and platform only.
add_library(wye_record STATIC
  src/record/record.c src/record/mkv.c src/record/ffmpeg.c src/record/writer.c)
target_link_libraries(wye_record PUBLIC wye_os)

# The debugger, collaboration, the agent and the later features, without a window.
add_library(wye_later INTERFACE)
target_link_libraries(wye_later INTERFACE wye_collab wye_debug wye_ai wye_ext wye_predict wye_db
  wye_docker wye_kube wye_voice wye_pcb wye_mesh wye_device wye_record wye_a11y)

add_library(wye_term STATIC src/term/term.c src/term/sixel.c src/term/keys.c)
target_link_libraries(wye_term PUBLIC wye_base)

# --- Tests ------------------------------------------------------------------

enable_testing()
# A scripted language server the tests talk to as a real child process.
add_executable(fake_lsp tests/fake_lsp.c)
target_link_libraries(fake_lsp PRIVATE wye_language)

# A scripted board on USB: a serial port (a pseudo-terminal) and a bootloader drive (a folder).
add_executable(fake_board tests/fake_board.c)

# A scripted debug adapter, likewise.
add_executable(fake_dap tests/fake_dap.c)
target_link_libraries(fake_dap PRIVATE wye_language wye_workspace)
add_executable(fake_kernel tests/fake_kernel.c)
target_link_libraries(fake_kernel PRIVATE wye_net wye_workspace)

# A scripted gdb, speaking its machine interface, with a made-up target behind it.
add_executable(fake_gdb tests/fake_gdb.c)
target_link_libraries(fake_gdb PRIVATE wye_debug)

# The debugger against a real lldb-dap: make dap.
add_executable(dap_check tests/dap_check.c)
target_link_libraries(dap_check PRIVATE wye_debug)

# The same for the agent: a scripted model, MCP server and external agent.
add_executable(fake_model tests/fake_model.c)
target_link_libraries(fake_model PRIVATE wye_base)
add_executable(fake_mcp tests/fake_mcp.c)
target_link_libraries(fake_mcp PRIVATE wye_base)
add_executable(fake_mcp_http tests/fake_mcp_http.c)
target_link_libraries(fake_mcp_http PRIVATE wye_net)
add_executable(fake_acp tests/fake_acp.c)
target_link_libraries(fake_acp PRIVATE wye_base)

# A stand-in for ffmpeg: keeps the Matroska stream a recording sends it, for the tests and
# make smoke-record on a machine without ffmpeg.
add_executable(fake_ffmpeg tests/fake_ffmpeg.c)
target_link_libraries(fake_ffmpeg PRIVATE wye_base)

# What make smoke-record checks in the .mp4 files a recording leaves, and a long recording made
# up from a clock of its own, to see the sound and the picture end together.
add_executable(record_check tests/record_check.c)
target_link_libraries(record_check PRIVATE wye_record)

# A scripted whisper-server for voice input, started by Wye as the real one is.
add_executable(fake_whisper tests/fake_whisper.c)
target_link_libraries(fake_whisper PRIVATE wye_base)

# A scripted PostgreSQL server, with TLS, for the database client and make smoke-db.
add_executable(fake_pg tests/fake_pg.c)
target_include_directories(fake_pg PRIVATE tests)
target_link_libraries(fake_pg PRIVATE wye_db)

# A scripted SQL Server (TDS 7.4), TLS inside PRELOGIN included, for the tests.
add_executable(fake_mssql tests/fake_mssql.c)
target_include_directories(fake_mssql PRIVATE tests)
target_link_libraries(fake_mssql PRIVATE wye_db)

# A scripted MySQL server, with TLS, for the MySQL client and make smoke-db.
add_executable(fake_mysql tests/fake_mysql.c)
target_link_libraries(fake_mysql PRIVATE wye_db)

# A stand-in for the sqlite3 program, for the SQLite data sources' tests.
add_executable(fake_sqlite3 tests/fake_sqlite3.c)

# A scripted Docker Engine API on a Unix socket, for the tests and make smoke-containers. Run as
# `docker` (a link named so), it is also the command-line program the terminal tabs run.
add_executable(fake_docker tests/fake_docker.c)
target_link_libraries(fake_docker PRIVATE wye_net)

# A scripted kubectl: its configuration, a proxy that serves a scripted cluster on a Unix
# socket, logs. For the tests and make smoke-kube, run as `kubectl` (a link named so).
add_executable(fake_kube tests/fake_kube.c)
target_link_libraries(fake_kube PRIVATE wye_net)
# A scripted browser: the DevTools Protocol on descriptors 3 and 4, playing a scenario file.
add_executable(fake_browser tests/fake_browser.c)
target_link_libraries(fake_browser PRIVATE wye_net)
add_executable(browser_check tests/browser_check.c)
target_link_libraries(browser_check PRIVATE wye_browser)

# A scripted hosting service (pull requests, checks, review comments) over HTTP.
add_executable(fake_github tests/fake_github.c)
target_link_libraries(fake_github PRIVATE wye_base)
# GitLab's merge requests and Bitbucket Cloud's pull requests, on a shared HTTP server.
add_executable(fake_gitlab tests/fake_gitlab.c tests/fake_serve.c)
target_link_libraries(fake_gitlab PRIVATE wye_base)
add_executable(fake_bitbucket tests/fake_bitbucket.c tests/fake_serve.c)
target_link_libraries(fake_bitbucket PRIVATE wye_base)

# ssh and docker exec for remote projects: runs the command here (tests/fake_remote.c).
add_executable(fake_remote tests/fake_remote.c)
target_link_libraries(fake_remote PRIVATE wye_base)

# `make docker`: the Containers engine against the real daemon, on a throwaway Compose project.
add_executable(docker_check tests/docker_check.c)
target_link_libraries(docker_check PRIVATE wye_docker)

# The client against a real clangd, on Wye's own sources: make lsp.
# make predict: edit predictions against a real model; not a test.
add_executable(predict_check tests/predict_check.c)
target_link_libraries(predict_check PRIVATE wye_predict)

# `make pg`: data sources against a real PostgreSQL started for the run.
add_executable(pg_check tests/pg_check.c)
target_link_libraries(pg_check PRIVATE wye_db)
# `make sqlite`: SQLite data sources against the real sqlite3 program.
add_executable(sqlite_check tests/sqlite_check.c)
target_link_libraries(sqlite_check PRIVATE wye_db)
add_executable(jupyter_check tests/jupyter_check.c)
target_link_libraries(jupyter_check PRIVATE wye_net wye_workspace)

add_executable(lsp_check tests/lsp_check.c)
target_link_libraries(lsp_check PRIVATE wye_editor)

# Downloads every language server Wye knows and tries it: make servers.
add_executable(servers_check tests/servers_check.c)
target_link_libraries(servers_check PRIVATE wye_language)

add_executable(wye_tests
  tests/test_main.c tests/test_base.c tests/test_ed25519.c tests/test_utf8.c tests/test_pool.c
  tests/test_tree.c tests/test_rope.c tests/test_buffer.c tests/test_document.c tests/test_a11y.c tests/test_atspi.c
  tests/test_local_history.c
  tests/test_hot_exit.c
  tests/test_display.c tests/test_editor.c tests/test_modal.c tests/test_emmet.c tests/test_html_tags.c
  tests/test_regex.c tests/test_fuzzy.c tests/test_json.c tests/test_jsonc_edit.c tests/test_settings_schema.c tests/test_diff.c
  tests/test_ignore.c tests/test_term.c tests/test_workspace.c tests/test_windows.c tests/test_language.c tests/test_cells.c tests/test_notebook.c tests/test_jupyter.c
  tests/test_test_results.c
  tests/test_bookmarks.c
  tests/test_coverage.c
  tests/test_hex.c
  tests/test_editorconfig.c tests/test_encoding.c tests/test_inline_assist.c
  tests/test_macro.c
  tests/test_lsp.c tests/test_collab.c tests/test_preview.c tests/test_mermaid_draw.c tests/test_mermaid_sequence.c tests/test_mermaid_graphs.c tests/test_mermaid_charts.c tests/test_mermaid_misc.c tests/test_multi.c tests/test_terminal.c tests/test_git.c tests/test_conflict.c tests/test_merge3.c tests/test_rebase.c tests/test_spell.c tests/test_snippets.c
  tests/test_review.c
  tests/test_dap.c
  tests/test_device.c tests/test_gdb.c tests/test_svd.c tests/test_disk_usage.c tests/test_code_stats.c tests/test_python.c tests/test_python_packages.c tests/test_python_data.c
  tests/test_python_code.c
  tests/test_net.c
  tests/test_ai.c tests/test_mcp_remote.c tests/test_gemini.c tests/test_threads.c tests/test_proposal.c
  tests/test_checkpoint.c tests/test_rule_library.c tests/test_profile.c tests/test_html_text.c
  tests/test_site_rules.c tests/test_web_search.c tests/test_browser.c tests/test_cdp.c
  tests/test_zip.c tests/test_office.c tests/test_receipt.c tests/test_csv.c
  tests/test_agent_plan.c
  tests/test_ext.c tests/test_registry.c
  tests/test_predict.c
  tests/test_telemetry.c
  tests/test_tls.c
  tests/test_db.c
  tests/test_db_rows.c
  tests/test_db_mysql.c
  tests/test_db_sqlite.c
  tests/test_db_tds.c
  tests/test_plan.c
  tests/test_docker.c
  tests/test_kube.c
  tests/test_pcb.c
  tests/test_mesh.c
  tests/test_voice.c
  tests/test_record.c
  tests/test_icons.c
  tests/test_http_file.c tests/test_remote.c tests/test_hosting.c tests/test_update.c
  tests/test_hosting_services.c
  tests/prop.c tests/test_prop.c tests/test_properties.c
  fuzz/fuzz_converge.c)
target_include_directories(wye_tests PRIVATE tests fuzz)
target_compile_definitions(wye_tests PRIVATE
  WYE_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
  WYE_TEST_GRAMMAR_DIR="${CMAKE_BINARY_DIR}/test-grammars"
  WYE_TEST_INJECT_DIR="${CMAKE_BINARY_DIR}/test-grammars-inject"
  WYE_FAKE_LSP="$<TARGET_FILE:fake_lsp>"
  WYE_FAKE_DAP="$<TARGET_FILE:fake_dap>"
  WYE_FAKE_KERNEL="$<TARGET_FILE:fake_kernel>"
  WYE_FAKE_BOARD="$<TARGET_FILE:fake_board>"
  WYE_FAKE_GDB="$<TARGET_FILE:fake_gdb>"
  WYE_GDB_BIN="$<TARGET_FILE:wye-gdb>"
  WYE_FAKE_MODEL="$<TARGET_FILE:fake_model>"
  WYE_FAKE_MCP="$<TARGET_FILE:fake_mcp>"
  WYE_FAKE_MCP_HTTP="$<TARGET_FILE:fake_mcp_http>"
  WYE_FAKE_ACP="$<TARGET_FILE:fake_acp>"
  WYE_FAKE_PG="$<TARGET_FILE:fake_pg>"
  WYE_FAKE_MSSQL="$<TARGET_FILE:fake_mssql>"
  WYE_FAKE_MYSQL="$<TARGET_FILE:fake_mysql>"
  WYE_FAKE_SQLITE3="$<TARGET_FILE:fake_sqlite3>"
  WYE_FAKE_DOCKER="$<TARGET_FILE:fake_docker>"
  WYE_FAKE_KUBE="$<TARGET_FILE:fake_kube>"
  WYE_FAKE_BROWSER="$<TARGET_FILE:fake_browser>"
  WYE_FAKE_WHISPER="$<TARGET_FILE:fake_whisper>"
  WYE_FAKE_FFMPEG="$<TARGET_FILE:fake_ffmpeg>"
  WYE_FAKE_REMOTE="$<TARGET_FILE:fake_remote>"
  WYE_FAKE_GITHUB="$<TARGET_FILE:fake_github>"
  WYE_FAKE_GITLAB="$<TARGET_FILE:fake_gitlab>"
  WYE_FAKE_BITBUCKET="$<TARGET_FILE:fake_bitbucket>"
  WYE_HOST_BIN="$<TARGET_FILE:wye-host>"
  WYE_TEST_EXTENSION_DIR="${CMAKE_BINARY_DIR}/test-extension/quill"
  WYE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_dependencies(wye_tests test_grammar_json test_grammar_quill fake_lsp)
add_dependencies(wye_tests fake_dap fake_kernel fake_board fake_gdb wye-gdb)
add_dependencies(wye_tests fake_mysql)
add_dependencies(wye_tests fake_model fake_mcp fake_mcp_http fake_acp fake_pg fake_docker fake_kube fake_whisper fake_ffmpeg fake_browser)
add_dependencies(wye_tests fake_remote fake_github fake_gitlab fake_bitbucket wye-host)
add_dependencies(wye_tests fake_sqlite3)
add_dependencies(wye_tests fake_mssql)
# wye_workspace comes through wye_later (collab, ai and ext link it). Listing it here too would
# put it twice on the link line, which Apple's linker warns about.
target_link_libraries(wye_tests PRIVATE wye_editor wye_term wye_later)
add_test(NAME unit COMMAND wye_tests)
# The mutation testing tool's own tests (its tokenizer and operators), when Python is there.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME mutate_selftest COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/mutate.py --self-test)
  # One process holds every window: src/app keeps no state outside App, AppWindow and Wye.
  add_test(NAME app_globals COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tools/check_app_globals.py)
endif()

# --- Fuzz targets -------------------------------------------------------------
# Each target defines LLVMFuzzerTestOneInput. With WYE_LIBFUZZER they are real
# libFuzzer binaries; otherwise fuzz/fuzz_main.c drives them with random input.

foreach(target utf8 rope ops converge editor regex json diff term sixel syntax lsp snippets preview multi
        dap net http wasm pg sql sqlite mysql tds git telemetry docker kube voice icons thread history control http_file testresults bookmarks spell merge3 hosting proposal plan pcb uf2 gdbmi svd code_stats
        editorconfig emmet html_tags inline_assist html_text rule python_env pip_list python_code notebook zmtp jupyter_msg python_data instance jsonc_edit update encoding hot_exit macro agent_plan zip office import oauth mcp_remote receipt ed25519 extension registry mesh a11y dbus coverage site_rules search cdp snapshot)
  add_executable(fuzz_${target} fuzz/fuzz_${target}.c)
  target_include_directories(fuzz_${target} PRIVATE fuzz)
  target_link_libraries(fuzz_${target} PRIVATE wye_editor wye_term wye_later)
  if(WYE_LIBFUZZER)
    target_compile_options(fuzz_${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(fuzz_${target} PRIVATE -fsanitize=fuzzer)
  else()
    target_sources(fuzz_${target} PRIVATE fuzz/fuzz_main.c)
    add_test(NAME fuzz_${target} COMMAND fuzz_${target} --seconds 3)
  endif()
endforeach()

if(WYE_SANITIZE MATCHES "thread")
  foreach(target wye_tests lsp_check fuzz_editor fuzz_syntax)
    target_sources(${target} PRIVATE tests/tsan.c)
  endforeach()
endif()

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
  # Metal is part of macOS; OpenGL has to be found.
  if(WYE_RENDERER STREQUAL "AUTO")
    if(APPLE)
      set(WYE_USE_METAL ON)
    else()
      set(WYE_USE_METAL OFF)
    endif()
  elseif(WYE_RENDERER STREQUAL "METAL")
    if(NOT APPLE)
      message(FATAL_ERROR "WYE_RENDERER=METAL needs macOS")
    endif()
    set(WYE_USE_METAL ON)
  elseif(WYE_RENDERER STREQUAL "OPENGL")
    set(WYE_USE_METAL OFF)
  else()
    message(FATAL_ERROR "WYE_RENDERER is AUTO, METAL or OPENGL, not ${WYE_RENDERER}")
  endif()
  if(WYE_USE_METAL)
    set(WYE_GPU_NAME "Metal")
    set(WYE_GPU_FOUND ON)
  else()
    set(WYE_GPU_NAME "OpenGL")
    find_package(OpenGL)
    set(WYE_GPU_FOUND ${OpenGL_FOUND})
  endif()
  if(SDL3_FOUND AND FREETYPE_FOUND AND HARFBUZZ_FOUND AND WYE_GPU_FOUND)
    set(WYE_BUILD_APP ON)
  elseif(WYE_APP STREQUAL "ON")
    message(FATAL_ERROR "WYE_APP=ON needs SDL3, FreeType, HarfBuzz and ${WYE_GPU_NAME}")
  else()
    message(STATUS
            "SDL3/FreeType/HarfBuzz/${WYE_GPU_NAME} not all found: building headless only")
  endif()
endif()

if(WYE_BUILD_APP)
  add_library(wye_window STATIC src/platform/window_sdl.c)
  target_link_libraries(wye_window PUBLIC wye_os wye_a11y PkgConfig::SDL3)
  if(APPLE)
    # The menu bar, the Trash and the Finder need Cocoa: one Objective-C file; what screen
    # readers are told, NSAccessibility, another.
    enable_language(OBJC)
    target_sources(wye_window PRIVATE src/platform/cocoa.m src/platform/accessibility_cocoa.m)
    set_source_files_properties(src/platform/cocoa.m src/platform/accessibility_cocoa.m
                                PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(wye_window PUBLIC "-framework Cocoa" "-framework ImageIO"
                          "-framework QuartzCore" "-framework UserNotifications")
  else()
    target_sources(wye_window PRIVATE src/platform/accessibility_atspi.c)
  endif()

  # One backend is built: the window has to make what that backend draws to.
  add_library(wye_gfx STATIC src/gfx/batch.c src/gfx/font.c)
  target_link_libraries(wye_gfx PUBLIC wye_base PkgConfig::FREETYPE PkgConfig::HARFBUZZ)
  if(WYE_USE_METAL)
    enable_language(OBJC)
    target_sources(wye_gfx PRIVATE src/gfx/renderer_metal.m)
    set_source_files_properties(src/gfx/renderer_metal.m PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(wye_gfx PUBLIC "-framework Metal" "-framework QuartzCore"
                          "-framework Foundation" "-framework CoreGraphics")
    target_compile_definitions(wye_window PRIVATE WYE_METAL)
  else()
    target_sources(wye_gfx PRIVATE src/gfx/renderer.c)
    target_link_libraries(wye_gfx PUBLIC OpenGL::GL)
    target_compile_definitions(wye_gfx PUBLIC GL_SILENCE_DEPRECATION)
  endif()

  # File and interface icons, all Wye's own.
  file(GLOB icon_files CONFIGURE_DEPENDS icons/*.svg)
  set(icon_args)
  set(icon_list "// Generated by CMakeLists.txt. Do not edit.\n#define FILE_ICONS(X)")
  foreach(file ${icon_files})
    get_filename_component(name ${file} NAME_WE)
    list(APPEND icon_args k_icon_${name} ${file})
    string(APPEND icon_list " \\\n    X(${name})")
  endforeach()
  embed_text(${CMAKE_BINARY_DIR}/embedded_icons.c ${icon_args})
  # What `wye ctl --skill` prints: the skill that teaches an agent to drive Wye.
  embed_text(${CMAKE_BINARY_DIR}/embedded_skill.c
    k_wye_skill ${CMAKE_SOURCE_DIR}/documentation/skills/wye/SKILL.md)
  file(WRITE ${CMAKE_BINARY_DIR}/generated/file_icons.h.tmp "${icon_list}\n")
  configure_file(${CMAKE_BINARY_DIR}/generated/file_icons.h.tmp
                 ${CMAKE_BINARY_DIR}/generated/file_icons.h COPYONLY)

  add_executable(wye src/app/main.c src/app/ui.c src/app/widgets.c src/app/a11y.c src/app/editor_view.c src/app/workspace.c
                 src/app/panels.c src/app/assist.c src/app/lsp_more.c src/app/spell.c src/app/menus.c src/app/files.c src/app/large_files.c
                 src/app/local_history.c
                 src/app/about.c src/app/defaults.c src/app/preview.c src/app/markdown_view.c src/app/pdf_view.c src/app/pcb_view.c src/app/mesh_view.c src/app/keycast.c src/app/zen.c src/app/modal_editing.c src/app/autosave.c src/app/encoding.c src/app/hot_exit.c src/app/macros.c src/app/tab_switcher.c src/app/assistant.c src/app/agent_context.c src/app/agent_web.c src/app/agent_browser.c src/app/tags.c src/app/refactor.c src/app/multi.c
                 src/app/terminal.c src/app/tests.c src/app/bookmarks.c src/app/coverage.c src/app/color_picker.c src/app/hex_view.c src/app/python.c src/app/notebook.c src/app/notebook_kernel.c src/app/data_view.c src/app/sheet_view.c src/app/git.c src/app/conflicts.c src/app/merge.c src/app/hosting.c src/app/review.c src/app/review_agent.c src/app/compare.c src/app/hints.c src/app/status_bar.c src/app/telemetry.c
                 src/app/debug.c src/app/device.c
                 src/app/collab.c
                 src/app/agent.c
                 src/app/control.c src/app/control_mcp.c
                 ${CMAKE_BINARY_DIR}/embedded_skill.c
                 src/app/predict.c
                 src/app/voice.c src/app/mic.c src/app/record.c
                 src/app/query.c src/app/update.c
                 src/app/extensions.c src/app/ext_run.c
                 src/app/outline.c
                 src/app/database.c src/app/grid.c src/app/plan_view.c src/app/console.c
                 src/app/http_client.c
                 src/app/containers.c src/app/container_detail.c src/app/kube.c src/app/stats_view.c src/app/settings_view.c
                 src/app/file_icons.c ${CMAKE_BINARY_DIR}/embedded_icons.c
                 src/app/icon.c)
  if(CMAKE_BUILD_TYPE MATCHES "^Rel" AND NOT WYE_SANITIZE)
    set(channel "release")
  else()
    set(channel "debug")
  endif()
  add_custom_target(wye_version
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DVERSION=${PROJECT_VERSION}
            -DCHANNEL=${channel} -DOUTPUT=${CMAKE_BINARY_DIR}/generated/version.h
            -P ${CMAKE_SOURCE_DIR}/cmake/version.cmake
    BYPRODUCTS ${CMAKE_BINARY_DIR}/generated/version.h
    COMMENT "Looking up the commit" VERBATIM)
  add_dependencies(wye wye_version)
  target_include_directories(wye PRIVATE ${CMAKE_BINARY_DIR}/generated)
  # wye_workspace comes through wye_later, as for wye_tests.
  target_link_libraries(wye PRIVATE wye_editor wye_term wye_later wye_window wye_gfx)

  # The runner of the application tests (tests/app/<area>/*.wye): `make app-test`.
  add_executable(wye_app_test tests/app_test.c)
  target_link_libraries(wye_app_test PRIVATE wye_os)
  add_dependencies(wye_app_test wye fake_github fake_gitlab fake_bitbucket fake_mcp fake_model)
  add_test(NAME app COMMAND wye_app_test --wye $<TARGET_FILE:wye>
           --tests ${CMAKE_SOURCE_DIR}/tests/app --work ${CMAKE_BINARY_DIR}/app-test)
  set_tests_properties(app PROPERTIES LABELS app)
endif()
