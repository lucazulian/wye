#include "workspace/js_test.h"

#include "base/json.h"
#include "platform/os.h"
#include "workspace/tasks.h"

#include <string.h>

// Which runner one place of package.json names: the text of a script, or a list of packages.
static JsRunner runner_in_script(Str script) {
    if (str_find(script, S("vitest")) != STR_NPOS) return JS_RUNNER_VITEST;
    if (str_find(script, S("jest")) != STR_NPOS) return JS_RUNNER_JEST;
    return JS_RUNNER_NONE;
}

static JsRunner runner_in_packages(const JsonValue *deps) {
    if (json_get(deps, "vitest")) return JS_RUNNER_VITEST;
    if (json_get(deps, "jest")) return JS_RUNNER_JEST;
    return JS_RUNNER_NONE;
}

JsRunner js_test_runner_named(Str package_json) {
    ArenaMark scratch = scratch_begin(NULL);
    JsonValue *root = json_parse(scratch.arena, package_json, NULL);
    JsRunner r = runner_in_script(json_str(json_path(root, "scripts.test"), S("")));
    if (!r) r = runner_in_packages(json_get(root, "devDependencies"));
    if (!r) r = runner_in_packages(json_get(root, "dependencies"));
    scratch_end(scratch); // mutate: ignore (as in js_test_find)
    return r;
}

// The runner the package.json of a folder names, if it has one.
static JsRunner runner_in_folder(Arena *scratch, Str folder) {
    const char *path = str_cstr(scratch, str_fmt(scratch, "%.*s/package.json", STR_ARG(folder)));
    Str text;
    // A package.json is small; a huge one is not read.
    if (os_file_info(path).size >= MB(4)) return JS_RUNNER_NONE; // mutate: ignore (a limit)
    if (!os_read_file(scratch, path, &text)) return JS_RUNNER_NONE;
    return js_test_runner_named(text);
}

JsRunner js_test_find(Arena *arena, const char *file, const char *root, Str *dir) {
    *dir = S("");
    Str at = str_from_cstr(file);
    ArenaMark scratch = scratch_begin(arena);
    Str top = str_from_cstr(root ? root : "/");
    Str prefix = str_ends_with(top, S("/")) ? top : str_fmt(scratch.arena, "%.*s/", STR_ARG(top));
    // The walk goes up to the project's folder for a file inside it, else up to "/".
    bool inside = str_starts_with(at, prefix);
    usize shortest = inside ? MAX(prefix.len - 1, 1) : 1; // mutate: ignore (none is shorter)
    JsRunner found = JS_RUNNER_NONE;
    for (usize end = at.len; !found && end-- > 0;) { // mutate: ignore (/package.json: not ours)
        if (at.ptr[end] != '/') continue;
        Str folder = {at.ptr, MAX(end, 1)}; // mutate: ignore ("" and "/": one package.json)
        if (folder.len < shortest) break;
        found = runner_in_folder(scratch.arena, folder);
        if (found) *dir = str_dup(arena, folder);
    }
    scratch_end(scratch); // mutate: ignore (a mark left open keeps scratch memory, nothing else)
    return found;
}

Str js_test_command(Arena *arena, JsRunner runner, Str dir, Str file) {
    Str prefix = str_ends_with(dir, S("/")) ? dir : str_fmt(arena, "%.*s/", STR_ARG(dir));
    if (str_starts_with(file, prefix)) file = str_sub(file, prefix.len, file.len);
    Str cd = str_fmt(arena, "cd %.*s && ", STR_ARG(tasks_quote(arena, dir)));
    Str path = tasks_quote(arena, file);
    switch (runner) {
    case JS_RUNNER_VITEST:
        return str_fmt(arena,
                       "%.*snpx vitest run --reporter=default --reporter=json "
                       "--outputFile.json={junit} %.*s",
                       STR_ARG(cd), STR_ARG(path));
    case JS_RUNNER_JEST:
        return str_fmt(arena,
                       "%.*snpx jest --json --outputFile={junit} --testLocationInResults "
                       "--runTestsByPath %.*s",
                       STR_ARG(cd), STR_ARG(path));
    default:
        return S("");
    }
}

Str js_test_regex_escape(Arena *arena, Str text) {
    char *out = arena_push(arena, text.len * 2 + 1, 1); // mutate: ignore (room to spare)
    usize n = 0;
    for (usize i = 0; i < text.len; i++) {
        if (strchr("\\^$.*+?()[]{}|/", text.ptr[i]) && text.ptr[i]) out[n++] = '\\';
        out[n++] = text.ptr[i];
    }
    return (Str){out, n};
}
