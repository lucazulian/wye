// workspace/js_test: which test runner a JavaScript or TypeScript file's tests run with, and
// the command that starts it. The runner is the one the nearest package.json above the file
// names (Vitest or Jest), and it runs from that package.json's folder, with a JSON report
// that workspace/test_results reads (TEST_FORMAT_JEST).
//
// A package.json is a file of the project: it is read as hostile, and only says which of the
// two known runners to start; nothing in it becomes part of a command.
#ifndef WYE_JS_TEST_H
#define WYE_JS_TEST_H

#include "base/arena.h"
#include "base/str.h"

typedef enum JsRunner { JS_RUNNER_NONE, JS_RUNNER_JEST, JS_RUNNER_VITEST } JsRunner;

// The runner a package.json's text names: its `test` script first, then its dependencies and
// devDependencies. Vitest wins over Jest when both are named in the same place.
JsRunner js_test_runner_named(Str package_json);

// The runner for a file: the nearest package.json, going up from the file's folder, that
// names one. The walk stops after `root` when the file is inside it (NULL: up to /). Its
// folder in *dir, allocated in `arena`.
JsRunner js_test_find(Arena *arena, const char *file, const char *root, Str *dir);

// What `{jstest}` in a runnable's command becomes: the runner started in `dir` on `file`, given
// relative to `dir` (Jest compares paths after resolving links, so an absolute path through a
// link would match no test), with its JSON report written to {junit}.
Str js_test_command(Arena *arena, JsRunner runner, Str dir, Str file);

// `text` with every regular expression metacharacter escaped, for a runner's -t.
Str js_test_regex_escape(Arena *arena, Str text);

#endif
