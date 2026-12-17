#include "workspace/python_packages.h"

#include "base/json.h"
#include "workspace/tasks.h"

#include <stdlib.h>
#include <string.h>

static bool is_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool pip_name_ok(Str name) {
    if (!name.len || name.len > PIP_NAME_MAX) return false;
    for (usize i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        // A mark is never the first character.
        bool mark = i > 0 && (c == '.' || c == '_' || c == '-');
        if (!is_alnum(c) && !mark) return false;
    }
    return true;
}

// A version: digits, letters and the marks of PEP 440 ("1.0", "2.1.0rc1", "1!2.0+local.1").
static bool version_ok(Str v) {
    if (!v.len || v.len > PIP_VERSION_MAX) return false;
    for (usize i = 0; i < v.len; i++) {
        char c = v.ptr[i];
        bool mark = i > 0 && (c == '.' || c == '_' || c == '-' || c == '+' || c == '!');
        if (!is_alnum(c) && !mark) return false;
    }
    return true;
}

bool pip_requirement_ok(Str text) {
    text = str_trim(text);
    if (!text.len || text.len > 1000) return false;
    bool word_start = true;
    for (usize i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c == ' ') {
            word_start = true;
            continue;
        }
        // Each requirement starts with a name: never an option, a path or a URL.
        if (word_start && !is_alnum(c)) return false;
        word_start = false;
        // strchr finds the terminator too: a NUL byte is none of these.
        if (!is_alnum(c) && (!c || !strchr("._-[],=<>!~+*", c))) return false;
    }
    return true;
}

static const JsonValue *list_of(Arena *arena, Str json) {
    if (json.len > MB(16)) return NULL;
    const JsonValue *v = json_parse(arena, str_trim(json), NULL);
    return v && v->type == JSON_ARRAY ? v : NULL;
}

bool pip_list_parse(Str json, Arena *arena, PipPackages *out) {
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *list = list_of(scratch.arena, json);
    u32 count = list ? list->item_count : 0;
    // Not mutated: one item more is a read past the list, which no test sees for certain.
    for (u32 i = 0; i < count && out->len < PIP_MAX_PACKAGES; i++) { // mutate: ignore
        const JsonValue *v = list->items[i];
        Str name = json_str(json_get(v, "name"), S(""));
        Str version = json_str(json_get(v, "version"), S(""));
        if (!pip_name_ok(name) || !version_ok(version)) continue;
        Str location = json_str(json_get(v, "editable_project_location"), S(""));
        if (location.len > 4096 || str_find_char(location, 0) != STR_NPOS) location = S("");
        PipPackage p = {.name = str_dup(arena, name),
                        .version = str_dup(arena, version),
                        .latest = S(""),
                        .location = str_dup(arena, location)};
        array_push(out, p);
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return list != NULL;
}

// Names are the same whatever their case, and with - _ . taken for one another (PEP 503).
static int name_cmp(Str a, Str b) {
    // Not mutated: one character more is a read past the shorter name.
    for (usize i = 0; i < a.len && i < b.len; i++) { // mutate: ignore
        char x = a.ptr[i], y = b.ptr[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x == '_' || x == '.') x = '-';
        if (y == '_' || y == '.') y = '-';
        if (x < y) return -1;
        if (x > y) return 1;
    }
    if (a.len < b.len) return -1;
    return a.len > b.len;
}

bool pip_list_outdated(Str json, Arena *arena, PipPackages *packages) {
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *list = list_of(scratch.arena, json);
    // Not mutated: as in pip_list_parse.
    for (u32 i = 0; list && i < list->item_count && i < PIP_MAX_PACKAGES; i++) { // mutate: ignore
        const JsonValue *v = list->items[i];
        Str name = json_str(json_get(v, "name"), S(""));
        Str latest = json_str(json_get(v, "latest_version"), S(""));
        if (!pip_name_ok(name) || !version_ok(latest)) continue;
        for (usize k = 0; k < packages->len; k++) {
            PipPackage *p = &packages->items[k];
            if (name_cmp(p->name, name) != 0) continue;
            // A package listed twice is told twice.
            if (!str_eq(p->version, latest)) p->latest = str_dup(arena, latest);
        }
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer)
    return list != NULL;
}

u32 pip_outdated_count(const PipPackages *packages) {
    u32 n = 0;
    for (usize i = 0; i < packages->len; i++) n += packages->items[i].latest.len > 0;
    return n;
}

static int package_cmp(const void *a, const void *b) {
    const PipPackage *x = a, *y = b;
    int c = name_cmp(x->name, y->name);
    return c ? c : str_cmp(x->name, y->name);
}

void pip_list_sort(PipPackages *packages) {
    if (packages->len) qsort(packages->items, packages->len, sizeof *packages->items, package_cmp);
}

// --- commands -----------------------------------------------------------------------------

static Str quoted(Arena *arena, const char *s) {
    return tasks_quote(arena, str_from_cstr(s));
}

Str python_cmd_create_env(Arena *arena, const char *python, bool uv) {
    if (uv) return S("uv venv");
    if (!python || !*python) return S("");
    return str_fmt(arena, "%.*s -m venv .venv", STR_ARG(quoted(arena, python)));
}

Str python_cmd_install_deps(Arena *arena, const char *python, PythonManager manager,
                            bool requirements, const char **why) {
    *why = "";
    switch (manager) {
    case PYTHON_MANAGER_UV:
        return S("uv sync");
    case PYTHON_MANAGER_POETRY:
        return S("poetry install");
    case PYTHON_MANAGER_CONDA:
        return S("conda env update --file environment.yml");
    case PYTHON_MANAGER_PIP:
        if (!python || !*python) break;
        return str_fmt(arena, "%.*s -m pip install %s", STR_ARG(quoted(arena, python)),
                       requirements ? "-r requirements.txt" : "-e .");
    default:
        *why = "the project has no pyproject.toml, requirements.txt or environment.yml";
        return S("");
    }
    *why = "there is no Python to install with";
    return S("");
}

// Each requirement a word of its own, quoted: ">" and "[" are the shell's otherwise.
static Str words(Arena *arena, Str text) {
    Str out = S("");
    // Not mutated: a step past the end finds no word, or reads one byte past the text.
    for (usize i = 0; i < text.len;) { // mutate: ignore
        usize end = i;
        while (end < text.len && text.ptr[end] != ' ') end++; // mutate: ignore
        if (end > i)
            out = str_fmt(arena, "%.*s %.*s", STR_ARG(out),
                          STR_ARG(tasks_quote(arena, str_sub(text, i, end))));
        i = end + 1;
    }
    return out;
}

static Str pip(Arena *arena, const char *python, bool uv, const char *verb, Str args) {
    if (uv) {
        // uv's pip takes the interpreter to act on, and asks nothing.
        bool uninstall = !strcmp(verb, "uninstall -y");
        return str_fmt(arena, "uv pip %s --python %.*s%.*s", uninstall ? "uninstall" : verb,
                       STR_ARG(quoted(arena, python)), STR_ARG(args));
    }
    return str_fmt(arena, "%.*s -m pip %s%.*s", STR_ARG(quoted(arena, python)), verb,
                   STR_ARG(args));
}

Str python_cmd_install(Arena *arena, const char *python, bool uv, Str requirements) {
    if (!python || !*python || !pip_requirement_ok(requirements)) return S("");
    return pip(arena, python, uv, "install", words(arena, requirements));
}

Str python_cmd_upgrade(Arena *arena, const char *python, bool uv, Str name) {
    if (!python || !*python || !pip_name_ok(name)) return S("");
    return pip(arena, python, uv, "install --upgrade", words(arena, name));
}

Str python_cmd_uninstall(Arena *arena, const char *python, bool uv, Str name) {
    if (!python || !*python || !pip_name_ok(name)) return S("");
    return pip(arena, python, uv, "uninstall -y", words(arena, name));
}

#define OUTDATED_MARK "--outdated--"

Str python_cmd_list(Arena *arena, const char *python) {
    if (!python || !*python) return S("");
    Str q = quoted(arena, python);
    return str_fmt(
        arena,
        "%.*s -m pip list --format=json --disable-pip-version-check && echo && echo " OUTDATED_MARK
        " && %.*s -m pip list --outdated --format=json "
        "--disable-pip-version-check",
        STR_ARG(q), STR_ARG(q));
}

void pip_list_split(Str output, Str *installed, Str *outdated) {
    usize at = str_find(output, S(OUTDATED_MARK));
    *installed = str_trim(at == STR_NPOS ? output : str_sub(output, 0, at));
    *outdated =
        at == STR_NPOS ? S("") : str_trim(str_sub(output, at + strlen(OUTDATED_MARK), output.len));
}
