#include "workspace/python_env.h"

#include "platform/os.h"
#include "platform/process.h"
#include "workspace/config.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void copy(char *dst, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    if (n) memcpy(dst, s.ptr, n);
    dst[n] = 0;
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_name_char(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' ||
           c == '_' || c == '-' || c == '+';
}

// A name of a version or of an environment: nothing a path or an option could be made of.
static bool plain_name(Str s) {
    if (!s.len || s.ptr[0] == '-' || s.ptr[0] == '.') return false;
    for (usize i = 0; i < s.len; i++)
        if (!is_name_char(s.ptr[i])) return false;
    return true;
}

static Str next_line(Str *rest) {
    usize nl = str_find_char(*rest, '\n');
    Str line = str_sub(*rest, 0, nl == STR_NPOS ? rest->len : nl);
    *rest = nl == STR_NPOS ? S("") : str_sub(*rest, nl + 1, rest->len);
    return line;
}

// --- the files, as text ---------------------------------------------------------------

bool python_version_clean(Str text, char *out, usize cap) {
    out[0] = 0;
    usize i = 0;
    while (i < text.len && !is_digit(text.ptr[i])) {
        // Only a word before the numbers ("Python 3.12"), not anything at all.
        char c = text.ptr[i];
        if (!(c == ' ' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
        i++;
    }
    usize n = 0, parts = 0;
    for (;;) {
        usize digits = 0;
        while (i < text.len && is_digit(text.ptr[i]) && digits < 5 && n + 2 < cap)
            out[n++] = text.ptr[i++], digits++;
        if (!digits) break;
        parts++;
        // Anything but a dot ends it, and so does a number too long to be a version's.
        if (parts == 3 || i == text.len || text.ptr[i] != '.') break;
        out[n++] = text.ptr[i++];
    }
    if (n && out[n - 1] == '.') n--; // a dot with no number after it
    out[n] = 0;
    return parts > 0;
}

// A value without the quotes some tools write around it.
static Str unquoted(Str s) {
    if (s.len >= 2 && (s.ptr[0] == '\'' || s.ptr[0] == '"') && s.ptr[s.len - 1] == s.ptr[0])
        return str_sub(s, 1, s.len - 1);
    return s;
}

bool pyvenv_cfg_parse(Str text, PyvenvCfg *out) {
    memset(out, 0, sizeof *out);
    if (text.len > PYTHON_FILE_MAX || str_find_char(text, 0) != STR_NPOS) return false;
    bool any = false;
    while (text.len) {
        Str line = next_line(&text);
        usize eq = str_find_char(line, '=');
        if (eq == STR_NPOS) continue;
        Str key = str_trim(str_sub(line, 0, eq)), value = str_trim(str_sub(line, eq + 1, line.len));
        if (!key.len) continue;
        any = true;
        if (str_eq(key, S("version")) || str_eq(key, S("version_info"))) {
            python_version_clean(value, out->version, sizeof out->version);
        } else if (str_eq(key, S("home"))) {
            if (value.len < sizeof out->home) copy(out->home, sizeof out->home, value);
        } else if (str_eq(key, S("prompt"))) {
            value = unquoted(value);
            if (value.len < sizeof out->prompt) copy(out->prompt, sizeof out->prompt, value);
        }
    }
    return any;
}

bool python_version_file_parse(Str text, char *out, usize cap) {
    out[0] = 0;
    if (text.len > PYTHON_FILE_MAX || str_find_char(text, 0) != STR_NPOS) return false;
    while (text.len) {
        Str line = str_trim(next_line(&text));
        if (!line.len || line.ptr[0] == '#') continue;
        // Several versions may be named on a line; the first is the one `python` runs.
        Str name = str_sub(line, 0, MIN(str_find_char(line, ' '), str_find_char(line, '\t')));
        if (!plain_name(name) || name.len >= cap) return false;
        copy(out, cap, name);
        return true;
    }
    return false;
}

bool python_conda_name_parse(Str text, char *out, usize cap) {
    out[0] = 0;
    if (text.len > PYTHON_FILE_MAX || str_find_char(text, 0) != STR_NPOS) return false;
    while (text.len) {
        Str line = next_line(&text);
        if (!str_starts_with(line, S("name:"))) continue;
        Str name = str_sub(line, 5, line.len);
        usize hash = str_find(name, S(" #"));
        if (hash != STR_NPOS) name = str_sub(name, 0, hash);
        name = unquoted(str_trim(name));
        if (!plain_name(name) || name.len >= cap) return false;
        copy(out, cap, name);
        return true;
    }
    return false;
}

PythonManager python_pyproject_manager(Str text) {
    if (text.len > MB(4)) return PYTHON_MANAGER_NONE;
    while (text.len) {
        Str line = str_trim(next_line(&text));
        if (!str_starts_with(line, S("[tool."))) continue;
        Str table = str_sub(line, 6, line.len);
        static const struct {
            const char *name;
            PythonManager manager;
        } k_tables[] = {{"uv", PYTHON_MANAGER_UV}, {"poetry", PYTHON_MANAGER_POETRY}};
        for (usize i = 0; i < ARRAY_LEN(k_tables); i++) {
            Str name = str_from_cstr(k_tables[i].name);
            // [tool.uv] and [tool.uv.sources], not [tool.uvicorn].
            if (str_starts_with(table, name) && table.len > name.len &&
                (table.ptr[name.len] == ']' || table.ptr[name.len] == '.'))
                return k_tables[i].manager;
        }
    }
    return PYTHON_MANAGER_NONE;
}

static Str base_name(Str path) {
    while (path.len && path.ptr[path.len - 1] == '/') path.len--;
    usize slash = STR_NPOS;
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/') slash = i;
    return slash == STR_NPOS ? path : str_sub(path, slash + 1, path.len);
}

// Text a person could read on one line: no control characters.
static bool printable(Str s) {
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7f) return false;
    return true;
}

static bool clean_path(Str s, usize cap) {
    return s.len && s.len < cap && s.ptr[0] == '/' && printable(s);
}

bool python_conda_find(Str json, Str name, char *out, usize cap) {
    out[0] = 0;
    if (!name.len || json.len > MB(4)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *envs = json_get(json_parse(scratch.arena, json, NULL), "envs");
    bool found = false;
    for (u32 i = 0; envs && envs->type == JSON_ARRAY && i < envs->item_count && !found; i++) {
        Str path = json_str(envs->items[i], S(""));
        if (!clean_path(path, cap) || !str_eq(base_name(path), name)) continue;
        copy(out, cap, path);
        found = true;
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return found;
}

// --- the answer as JSON -----------------------------------------------------------------

void python_env_write(JsonWriter *w, const PythonEnv *e) {
    json_begin_object(w);
    json_key(w, "source");
    json_write_int(w, e->source);
    json_key(w, "flavor");
    json_write_int(w, e->flavor);
    json_key(w, "python");
    json_write_str(w, str_from_cstr(e->python));
    json_key(w, "env");
    json_write_str(w, str_from_cstr(e->env));
    json_key(w, "version");
    json_write_str(w, str_from_cstr(e->version));
    json_key(w, "name");
    json_write_str(w, str_from_cstr(e->name));
    json_key(w, "held");
    json_write_str(w, str_from_cstr(e->held));
    json_key(w, "bad_setting");
    json_write_bool(w, e->bad_setting);
    json_end_object(w);
}

// A member that is a string of printable text shorter than cap. An absent one leaves out as it
// is: empty, in an answer that starts empty.
static bool read_text(const JsonValue *v, const char *key, char *out, usize cap) {
    const JsonValue *m = json_get(v, key);
    if (!m) return true;
    if (m->type != JSON_STRING || m->string.len >= cap || !printable(m->string)) return false;
    copy(out, cap, m->string);
    return true;
}

bool python_env_read(Str json, PythonEnv *out) {
    memset(out, 0, sizeof *out);
    if (json.len > KB(64)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    const JsonValue *v = json_parse(scratch.arena, json, NULL);
    bool ok = v && v->type == JSON_OBJECT;
    i64 source = json_int(json_get(v, "source"), -1), flavor = json_int(json_get(v, "flavor"), -1);
    ok = ok && source >= 0 && source < PYTHON_SOURCE_COUNT && flavor >= PYTHON_BARE &&
         flavor <= PYTHON_CONDA;
    ok = ok && read_text(v, "python", out->python, sizeof out->python) &&
         read_text(v, "env", out->env, sizeof out->env) &&
         read_text(v, "version", out->version, sizeof out->version) &&
         read_text(v, "name", out->name, sizeof out->name) &&
         read_text(v, "held", out->held, sizeof out->held);
    // Paths are absolute or absent, and the version is one.
    ok = ok && (!out->python[0] || out->python[0] == '/') && (!out->env[0] || out->env[0] == '/');
    char version[sizeof out->version];
    ok = ok && (!out->version[0] ||
                (python_version_clean(str_from_cstr(out->version), version, sizeof version) &&
                 !strcmp(version, out->version)));
    if (ok) {
        out->source = (PythonSource)source;
        out->flavor = (PythonFlavor)flavor;
        out->bad_setting = json_bool(json_get(v, "bad_setting"), false);
    } else {
        memset(out, 0, sizeof *out);
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return ok;
}

// --- looking on disk ------------------------------------------------------------------

static bool read_small(Arena *arena, const char *path, Str *out) {
    FileInfo info = os_file_info(path);
    return info.exists && !info.is_dir && info.size <= PYTHON_FILE_MAX &&
           os_read_file(arena, path, out);
}

// Whether a path is under the project's folder. Nothing is when no folder is open.
static bool inside(const char *path, const char *root) {
    usize n = root ? strlen(root) : 0;
    return n && !strncmp(path, root, n) && path[n] == '/';
}

// The environment in a folder: its bin/python, and its version when pyvenv.cfg tells.
static bool env_at(const char *dir, bool need_cfg, PythonEnv *e) {
    ArenaMark scratch = scratch_begin(NULL);
    char *python = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/bin/python", dir));
    char *cfg = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/pyvenv.cfg", dir));
    char *conda = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/conda-meta", dir));
    FileInfo exe = os_file_info(python);
    Str text;
    PyvenvCfg parsed = {0};
    bool has_cfg = read_small(scratch.arena, cfg, &text) && pyvenv_cfg_parse(text, &parsed);
    // A python that fits leaves room for its folder, which is shorter.
    bool fits = strlen(python) < sizeof e->python; // mutate: ignore (macOS opens no path so long)
    bool ok = fits && exe.exists && !exe.is_dir && (has_cfg || !need_cfg);
    if (ok) {
        snprintf(e->python, sizeof e->python, "%s", python);
        snprintf(e->env, sizeof e->env, "%s", dir);
        snprintf(e->version, sizeof e->version, "%s", parsed.version);
        e->flavor = has_cfg ? PYTHON_VENV : os_file_info(conda).is_dir ? PYTHON_CONDA : PYTHON_BARE;
        copy(e->name, sizeof e->name, base_name(str_from_cstr(dir)));
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return ok;
}

static long number(const char **s) {
    return strtol(*s, (char **)s, 10);
}

// Numbers compared as numbers: 3.9.18 is before 3.12.1. Both are numbers and dots, nothing else.
static bool version_before(const char *a, const char *b) {
    while (*b) {
        long x = number(&a), y = number(&b);
        if (x != y) return x < y;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return false;
}

static bool numbers_and_dots(const char *s) {
    for (; *s; s++)
        if (!is_digit(*s) && *s != '.') return false;
    return true;
}

// Where pyenv keeps its versions. False when there is nowhere to look.
static bool pyenv_versions_dir(const PythonQuery *q, char *out, usize cap) {
    if (q->pyenv_root && q->pyenv_root[0] == '/')
        snprintf(out, cap, "%s/versions", q->pyenv_root);
    else if (q->home && q->home[0] == '/')
        snprintf(out, cap, "%s/.pyenv/versions", q->home);
    else
        return false; // mutate: ignore (true would look in whatever the buffer holds: no folder)
    return true;
}

static bool pyenv_at(const char *versions, const char *name, PythonEnv *e) {
    char python[PYTHON_PATH_CAP];
    if ((usize)snprintf(python, sizeof python, "%s/%s/bin/python", versions, name) >= sizeof python)
        return false;
    FileInfo exe = os_file_info(python);
    if (!exe.exists || exe.is_dir) return false;
    PythonEnv found = {.source = PYTHON_FROM_VERSION_FILE};
    memcpy(found.python, python, sizeof python);
    python_version_clean(str_from_cstr(name), found.version, sizeof found.version);
    snprintf(found.name, sizeof found.name, "pyenv");
    *e = found;
    return true;
}

// The version pyenv has for a name: the name itself, or for "3.12" the newest 3.12.x. As pyenv
// does, a release only: not 3.12.0rc1 or 3.12-dev, which are had by their whole name.
static bool pyenv_find(const PythonQuery *q, const char *want, PythonEnv *e) {
    char versions[PYTHON_PATH_CAP];
    if (!pyenv_versions_dir(q, versions, sizeof versions)) return false;
    if (pyenv_at(versions, want, e)) return true;
    DIR *dir = opendir(versions);
    if (!dir) return false;
    char best[64] = "";
    usize n = strlen(want);
    for (struct dirent *d; (d = readdir(dir)) != NULL;) {
        if (strncmp(d->d_name, want, n) != 0 || d->d_name[n] != '.' ||
            strlen(d->d_name) >= sizeof best || !numbers_and_dots(d->d_name + n))
            continue;
        if (!*best || version_before(best + n, d->d_name + n))
            snprintf(best, sizeof best, "%s", d->d_name);
    }
    closedir(dir); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return *best && pyenv_at(versions, best, e);
}

bool python_run_process(void *user, char *const argv[], Arena *arena, Str *out) {
    UNUSED(user);
    usize cap = KB(256); // mutate: ignore (more than any of them prints; the very byte is not told)
    usize len;
    char *text = arena_alloc_n(arena, char, cap);
    char err[256];
    u32 patience_ms = 15000; // mutate: ignore (only how long it waits)
    if (process_capture(argv, text, cap, &len, err, sizeof err, patience_ms) != 0) return false;
    *out = (Str){text, len};
    return true;
}

PythonManager python_manager_detect(const char *root) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    PythonManager m = PYTHON_MANAGER_NONE;
    Str text;
    bool pyproject = read_small(a, str_cstr(a, str_fmt(a, "%s/pyproject.toml", root)), &text);
    if (pyproject) m = python_pyproject_manager(text);
    if (m == PYTHON_MANAGER_NONE) {
        if (os_file_info(str_cstr(a, str_fmt(a, "%s/uv.lock", root))).exists)
            m = PYTHON_MANAGER_UV;
        else if (os_file_info(str_cstr(a, str_fmt(a, "%s/poetry.lock", root))).exists)
            m = PYTHON_MANAGER_POETRY;
        else if (os_file_info(str_cstr(a, str_fmt(a, "%s/requirements.txt", root))).exists)
            m = PYTHON_MANAGER_PIP;
        else if (os_file_info(str_cstr(a, str_fmt(a, "%s/environment.yml", root))).exists)
            m = PYTHON_MANAGER_CONDA;
        else if (pyproject)
            m = PYTHON_MANAGER_PIP;
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return m;
}

const char *python_manager_name(PythonManager m) {
    static const char *const k_names[] = {"", "uv", "poetry", "conda", "pip"};
    return (usize)m < ARRAY_LEN(k_names) ? k_names[m] : "";
}

// --- detection ------------------------------------------------------------------------

// python3 from PATH, into an answer that is empty or says only what waits for trust.
static bool from_path(const PythonQuery *q, PythonEnv *e) {
    if (!q->path_python || q->path_python[0] != '/' || strlen(q->path_python) >= sizeof e->python)
        return false;
    e->source = PYTHON_FROM_PATH; // mutate: ignore (what an empty answer says already)
    snprintf(e->python, sizeof e->python, "%s", q->path_python);
    snprintf(e->name, sizeof e->name, "python3");
    return true;
}

// The name of an environment inside the project is its path from the root.
static void name_in_project(const PythonQuery *q, PythonEnv *e) {
    const char *of = e->env[0] ? e->env : e->python; // mutate: ignore (no folder is one byte long)
    if (inside(of, q->root)) copy(e->name, sizeof e->name, str_from_cstr(of + strlen(q->root) + 1));
}

// 1: the setting, a python or an environment's folder; relative paths from the root.
static bool from_setting(const PythonQuery *q, PythonEnv *e) {
    if (!q->setting || !q->setting[0]) return false;
    char path[PYTHON_PATH_CAP];
    usize n =
        (usize)(q->setting[0] == '/' ? snprintf(path, sizeof path, "%s", q->setting)
                                     : snprintf(path, sizeof path, "%s/%s", q->root, q->setting));
    // A path cut short would name another file.
    bool ok = n < sizeof path;
    while (ok && n && path[n - 1] == '/') path[--n] = 0;
    FileInfo info = os_file_info(path);
    ok = ok && info.exists;
    if (ok && info.is_dir) {
        ok = env_at(path, false, e);
    } else if (ok) {
        // A python in an environment's bin belongs to that environment.
        char dir[PYTHON_PATH_CAP];
        snprintf(dir, sizeof dir, "%s", path);
        char *slash = strrchr(dir, '/');
        if (slash) *slash = 0;
        slash = strrchr(dir, '/');
        if (!slash || strcmp(slash, "/bin") || (*slash = 0, !env_at(dir, true, e)))
            copy(e->name, sizeof e->name, base_name(str_from_cstr(path)));
        snprintf(e->python, sizeof e->python, "%s", path);
    }
    e->bad_setting = !ok;
    if (ok) {
        e->source = PYTHON_FROM_SETTING;
        name_in_project(q, e);
    }
    return ok;
}

static bool from_virtual_env(const PythonQuery *q, PythonEnv *e) {
    if (!q->virtual_env || q->virtual_env[0] != '/' || !env_at(q->virtual_env, false, e))
        return false;
    e->source = PYTHON_FROM_VIRTUAL_ENV;
    name_in_project(q, e);
    return true;
}

static const char *const k_folders[] = {".venv", "venv", "env"};

static bool from_folder(const PythonQuery *q, u32 which, PythonEnv *e) {
    char dir[PYTHON_PATH_CAP];
    // A name cut short here leaves no room for its python, and env_at refuses it.
    snprintf(dir, sizeof dir, "%s/%s", q->root, k_folders[which]);
    if (!env_at(dir, true, e)) return false;
    e->source = PYTHON_FROM_FOLDER;
    return true;
}

static bool from_poetry(const PythonQuery *q, PythonEnv *e) {
    if (!q->run || !q->poetry) return false;
    ArenaMark scratch = scratch_begin(NULL);
    char *argv[] = {(char *)q->poetry, "--directory", (char *)q->root, "env", "info", "-p", NULL};
    Str out;
    bool ok = q->run(q->user, argv, scratch.arena, &out);
    out = ok ? str_trim(out) : S("");
    ok = ok && clean_path(out, sizeof e->env) && env_at(str_cstr(scratch.arena, out), false, e);
    if (ok) e->source = PYTHON_FROM_POETRY;
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return ok;
}

static bool from_conda(const PythonQuery *q, const char *name, PythonEnv *e) {
    if (!q->run || !q->conda) return false;
    ArenaMark scratch = scratch_begin(NULL);
    char *argv[] = {(char *)q->conda, "env", "list", "--json", NULL};
    Str out;
    char dir[PYTHON_PATH_CAP];
    bool ok = q->run(q->user, argv, scratch.arena, &out) &&
              python_conda_find(out, str_from_cstr(name), dir, sizeof dir) && env_at(dir, false, e);
    if (ok) {
        e->source = PYTHON_FROM_CONDA;
        e->flavor = PYTHON_CONDA;
    }
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return ok;
}

// What the project's files point at.
typedef struct ProjectFiles {
    bool poetry; // pyproject.toml is Poetry's
    char conda_name[64];
    char version_file[64];
} ProjectFiles;

static ProjectFiles read_project_files(const PythonQuery *q) {
    ProjectFiles f = {0};
    if (q->no_project) return f;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    Str text;
    if (read_small(a, str_cstr(a, str_fmt(a, "%s/pyproject.toml", q->root)), &text))
        f.poetry = python_pyproject_manager(text) == PYTHON_MANAGER_POETRY;
    if (read_small(a, str_cstr(a, str_fmt(a, "%s/environment.yml", q->root)), &text))
        python_conda_name_parse(text, f.conda_name, sizeof f.conda_name);
    if (read_small(a, str_cstr(a, str_fmt(a, "%s/.python-version", q->root)), &text))
        python_version_file_parse(text, f.version_file, sizeof f.version_file);
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return f;
}

// One source by its place in the order; `folder` chooses among the project's folders.
static bool resolve(const PythonQuery *q, const ProjectFiles *f, PythonSource source, u32 folder,
                    PythonEnv *e) {
    memset(e, 0, sizeof *e);
    switch (source) {
    case PYTHON_FROM_SETTING:
        return from_setting(q, e);
    case PYTHON_FROM_VIRTUAL_ENV:
        return from_virtual_env(q, e);
    case PYTHON_FROM_FOLDER:
        return !q->no_project && from_folder(q, folder, e);
    case PYTHON_FROM_POETRY:
        return f->poetry && from_poetry(q, e);
    case PYTHON_FROM_CONDA:
        return f->conda_name[0] && from_conda(q, f->conda_name, e);
    case PYTHON_FROM_VERSION_FILE:
        return f->version_file[0] && pyenv_find(q, f->version_file, e);
    default:
        return from_path(q, e);
    }
}

// Whether an answer is the project's to give: inside its folder, or chosen by its files.
static bool of_project(const PythonQuery *q, const PythonEnv *e) {
    if (e->source == PYTHON_FROM_SETTING || e->source == PYTHON_FROM_VIRTUAL_ENV)
        return inside(e->python, q->root) || inside(e->env, q->root);
    return e->source != PYTHON_FROM_PATH;
}

void python_env_detect(const PythonQuery *q, PythonEnv *out) {
    ProjectFiles files = read_project_files(q);
    // Untrusted, poetry and conda are not asked: what they would say is the project's choice.
    PythonQuery quiet = *q;
    if (!q->trusted) quiet.run = NULL;
    char held[sizeof out->held] = "";
    bool bad_setting = false;
    for (int source = PYTHON_FROM_SETTING; source < PYTHON_SOURCE_COUNT; source++) {
        for (u32 folder = 0; folder < ARRAY_LEN(k_folders); folder++) {
            PythonEnv e;
            bool found = resolve(&quiet, &files, (PythonSource)source, folder, &e);
            bad_setting |= e.bad_setting;
            if (found && (q->trusted || !of_project(q, &e))) {
                *out = e;
                out->bad_setting = bad_setting;
                return;
            }
            if (found && !held[0]) memcpy(held, e.name, sizeof held);
            if (source != PYTHON_FROM_FOLDER) break;
        }
    }
    // What could not be asked untrusted is still named, so that the person knows why.
    if (!q->trusted && !held[0]) {
        if (files.poetry && q->poetry)
            snprintf(held, sizeof held, "Poetry environment");
        else if (files.conda_name[0] && q->conda)
            snprintf(held, sizeof held, "%s", files.conda_name);
    }
    memset(out, 0, sizeof *out);
    memcpy(out->held, held, sizeof held);
    out->bad_setting = bad_setting;
    from_path(q, out);
}

void python_env_detect_here(const char *root, const char *setting, bool trusted, PythonEnv *out) {
    ArenaMark scratch = scratch_begin(NULL);
    PythonQuery q = {.root = root,
                     .setting = setting,
                     .virtual_env = getenv("VIRTUAL_ENV"),
                     .home = getenv("HOME"),
                     .pyenv_root = getenv("PYENV_ROOT"),
                     .path_python = process_find(scratch.arena, "python3"),
                     .poetry = process_find(scratch.arena, "poetry"),
                     .conda = process_find(scratch.arena, "conda"),
                     .trusted = trusted,
                     .run = python_run_process};
    python_env_detect(&q, out);
    // Asking is refused by itself when there is no python to ask.
    if (!out->version[0]) python_env_ask_version(out, python_run_process, NULL);
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
}

static bool listed(const PythonEnv *list, u32 n, const PythonEnv *e) {
    for (u32 i = 0; i < n; i++)
        if (!strcmp(list[i].python, e->python)) return true;
    return false;
}

u32 python_env_candidates(const PythonQuery *q, PythonEnv *out, u32 cap) {
    u32 n = 0;
    ProjectFiles files = read_project_files(q);
    PythonQuery quiet = *q;
    if (!q->trusted) quiet.run = NULL;
    PythonEnv e;
    python_env_detect(q, &e);
    bool any = e.python[0] != 0; // mutate: ignore (no path is one byte long)
    if (n < cap && any) out[n++] = e;
    for (int source = PYTHON_FROM_SETTING; source <= PYTHON_SOURCE_COUNT; source++) {
        for (u32 folder = 0; folder < ARRAY_LEN(k_folders); folder++) {
            PythonSource s =
                source == PYTHON_SOURCE_COUNT ? PYTHON_FROM_PATH : (PythonSource)source;
            if (resolve(&quiet, &files, s, folder, &e) && (q->trusted || !of_project(q, &e)) &&
                n < cap && !listed(out, n, &e))
                out[n++] = e;
            if (s != PYTHON_FROM_FOLDER) break;
        }
    }
    // Every version pyenv has. readdir's order is the disk's: newest first reads better and is
    // the same everywhere.
    char versions[PYTHON_PATH_CAP];
    DIR *dir = pyenv_versions_dir(q, versions, sizeof versions) ? opendir(versions) : NULL;
    u32 first = n;
    for (struct dirent *d; dir && (d = readdir(dir)) != NULL;) {
        if (!plain_name(str_from_cstr(d->d_name)) || !pyenv_at(versions, d->d_name, &e)) continue;
        snprintf(e.name, sizeof e.name, "pyenv %.*s", 50, d->d_name);
        if (n == cap || listed(out, n, &e)) continue;
        u32 at = n++;
        for (; at > first && version_before(out[at - 1].version, e.version); at--)
            out[at] = out[at - 1];
        out[at] = e;
    }
    if (dir) closedir(dir); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return n;
}

bool python_env_ask_version(PythonEnv *e, PythonRun run, void *user) {
    if (!e->python[0] || !run) return false;
    ArenaMark scratch = scratch_begin(NULL);
    char *argv[] = {e->python, "-c", "import sys; print(sys.version)", NULL};
    Str out;
    bool ok =
        run(user, argv, scratch.arena, &out) &&
        python_version_clean(str_sub(out, 0, MIN(out.len, 64)), e->version, sizeof e->version);
    if (!ok) e->version[0] = 0;
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return ok;
}

bool python_env_same(const PythonEnv *a, const PythonEnv *b) {
    return a->source == b->source && a->flavor == b->flavor && !strcmp(a->python, b->python) &&
           !strcmp(a->env, b->env) && !strcmp(a->version, b->version) &&
           !strcmp(a->name, b->name) && !strcmp(a->held, b->held) &&
           a->bad_setting == b->bad_setting;
}

// --- using the answer -------------------------------------------------------------------

void python_env_label(const PythonEnv *e, char *out, usize cap) {
    const char *name = e->python[0] ? e->name : "no python";
    const char *version = e->python[0] ? e->version : "";
    snprintf(out, cap, "%s%s%s%s%s%s", name, version[0] ? " " : "", version, e->held[0] ? " (" : "",
             e->held, e->held[0] ? " not trusted)" : "");
}

u32 python_env_vars(const PythonEnv *e, const char *path, Arena *arena, char *out[2]) {
    if (!e->env[0] || e->flavor == PYTHON_BARE) return 0;
    u32 n = 0;
    out[n++] = str_cstr(arena, str_fmt(arena, "%s=%s",
                                       e->flavor == PYTHON_CONDA ? "CONDA_PREFIX" : "VIRTUAL_ENV",
                                       e->env));
    out[n++] = str_cstr(arena, path && *path ? str_fmt(arena, "PATH=%s/bin:%s", e->env, path)
                                             : str_fmt(arena, "PATH=%s/bin", e->env));
    return n;
}

// In single quotes for a POSIX shell.
static Str shell_quote(Arena *arena, const char *s) {
    Str out = S("'");
    for (; *s; s++)
        out = *s == '\'' ? str_concat(arena, out, S("'\\''")) : str_concat(arena, out, (Str){s, 1});
    return str_concat(arena, out, S("'"));
}

Str python_env_shell_prefix(const PythonEnv *e, Arena *arena) {
    if (!e->env[0] || e->flavor == PYTHON_BARE) return S("");
    Str bin = shell_quote(arena, str_cstr(arena, str_fmt(arena, "%s/bin", e->env)));
    return str_fmt(arena, "export %s=%.*s PATH=%.*s:\"$PATH\"; ",
                   e->flavor == PYTHON_CONDA ? "CONDA_PREFIX" : "VIRTUAL_ENV",
                   STR_ARG(shell_quote(arena, e->env)), STR_ARG(bin));
}

int python_env_has_module(const PythonEnv *e, const char *module) {
    if (!*e->env) return -1;
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    char *lib = str_cstr(a, str_fmt(a, "%s/lib", e->env));
    DIR *dir = opendir(lib);
    int found = dir ? 0 : -1;
    for (struct dirent *d; dir && !found && (d = readdir(dir)) != NULL;) {
        if (!str_starts_with(str_from_cstr(d->d_name), S("python"))) continue;
        char *package = str_cstr(a, str_fmt(a, "%s/%s/site-packages/%s", lib, d->d_name, module));
        char *file = str_cstr(a, str_fmt(a, "%s.py", package));
        found = os_file_info(package).is_dir || os_file_info(file).exists;
    }
    if (dir) closedir(dir); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch);   // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return found;
}

// --- the choice of a project --------------------------------------------------------------

static char *choice_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/python.json", STR_ARG(config_dir(arena))));
}

bool python_choice_get(Str root, char *out, usize cap) {
    out[0] = 0;
    ArenaMark scratch = scratch_begin(NULL);
    Str json;
    const JsonValue *all = read_small(scratch.arena, choice_file(scratch.arena), &json)
                               ? json_parse(scratch.arena, json, NULL)
                               : NULL;
    Str path = S("");
    for (u32 i = 0; all && all->type == JSON_OBJECT && i < all->member_count; i++)
        if (str_eq(all->members[i].key, root)) path = json_str(all->members[i].value, S(""));
    bool ok = path.len > 0 && path.len < cap && str_find_char(path, 0) == STR_NPOS;
    if (ok) copy(out, cap, path);
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    return ok;
}

bool python_choice_set(Str root, Str path) {
    ArenaMark scratch = scratch_begin(NULL);
    char *file = choice_file(scratch.arena);
    Str json;
    const JsonValue *all =
        read_small(scratch.arena, file, &json) ? json_parse(scratch.arena, json, NULL) : NULL;
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    json_begin_object(&w);
    for (u32 i = 0; all && all->type == JSON_OBJECT && i < all->member_count; i++) {
        if (str_eq(all->members[i].key, root)) continue;
        json_key(&w, str_cstr(scratch.arena, all->members[i].key));
        json_write_value(&w, all->members[i].value);
    }
    if (path.len) {
        json_key(&w, str_cstr(scratch.arena, root));
        json_write_str(&w, path);
    }
    json_end_object(&w);
    mkdir(str_cstr(scratch.arena, config_dir(scratch.arena)), 0755);
    bool ok = os_write_file(file, (Str){(const char *)out.items, out.len});
    int error = errno;
    array_free(&out);     // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch); // mutate: ignore (scratch memory kept longer, nothing a caller sees)
    errno = error;        // mutate: ignore (free does not change errno here; C does not promise it)
    return ok;
}
