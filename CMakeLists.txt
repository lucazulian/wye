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

add_library(wye_os STATIC src/platform/os.c src/platform/watch.c)
target_link_libraries(wye_os PUBLIC wye_base)
if(APPLE)
  target_link_libraries(wye_os PUBLIC "-framework CoreServices")
endif()

add_library(wye_text STATIC
  src/text/tree.c src/text/rope.c src/text/buffer.c src/text/op_codec.c
  src/text/document.c src/text/diff.c)
target_link_libraries(wye_text PUBLIC wye_os)

add_library(wye_display STATIC src/display/display_map.c)
target_link_libraries(wye_display PUBLIC wye_text)

add_library(wye_editor STATIC src/editor/editor.c)
target_link_libraries(wye_editor PUBLIC wye_display)

# Headless building blocks of later phases: .gitignore rules (phase 4) and the
# terminal core (phase 8).
add_library(wye_workspace STATIC src/workspace/ignore.c src/workspace/project.c
  src/workspace/config.c src/ui/layout.c)
target_link_libraries(wye_workspace PUBLIC wye_os)

add_library(wye_term STATIC src/term/term.c)
target_link_libraries(wye_term PUBLIC wye_base)

# --- Tests ------------------------------------------------------------------

enable_testing()
add_executable(wye_tests
  tests/test_main.c tests/test_base.c tests/test_utf8.c tests/test_pool.c
  tests/test_tree.c tests/test_rope.c tests/test_buffer.c tests/test_document.c
  tests/test_display.c tests/test_editor.c
  tests/test_regex.c tests/test_fuzzy.c tests/test_json.c tests/test_diff.c
  tests/test_ignore.c tests/test_term.c tests/test_workspace.c
  fuzz/fuzz_converge.c)
target_include_directories(wye_tests PRIVATE tests fuzz)
target_compile_definitions(wye_tests PRIVATE
  WYE_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
target_link_libraries(wye_tests PRIVATE wye_editor wye_workspace wye_term)
add_test(NAME unit COMMAND wye_tests)

# --- Fuzz targets -------------------------------------------------------------
# Each target defines LLVMFuzzerTestOneInput. With WYE_LIBFUZZER they are real
# libFuzzer binaries; otherwise fuzz/fuzz_main.c drives them with random input.

foreach(target utf8 rope ops converge editor regex json diff term)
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

  add_library(wye_gfx STATIC src/gfx/renderer.c src/gfx/font.c)
  target_link_libraries(wye_gfx PUBLIC wye_base PkgConfig::FREETYPE PkgConfig::HARFBUZZ
                        OpenGL::GL)
  target_compile_definitions(wye_gfx PUBLIC GL_SILENCE_DEPRECATION)

  add_executable(wye src/app/main.c src/app/ui.c src/app/editor_view.c src/app/workspace.c
                 src/app/panels.c src/app/icon.c)
  target_link_libraries(wye PRIVATE wye_editor wye_workspace wye_window wye_gfx)
endif()
