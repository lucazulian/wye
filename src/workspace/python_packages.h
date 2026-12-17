// workspace/python_packages: the packages of a Python environment, and the commands that
// change it. Headless.
//
// The list is what `pip list --format=json` prints, with what `pip list --outdated
// --format=json` adds; both come from a program run in the project and are taken as hostile:
// names and versions are kept only when they are made of what names and versions are made
// of, and the list is bounded. The commands are lines for a POSIX shell, every word that
// comes from outside quoted.
#ifndef WYE_PYTHON_PACKAGES_H
#define WYE_PYTHON_PACKAGES_H

#include "base/arena.h"
#include "base/array.h"
#include "base/base.h"
#include "base/str.h"
#include "workspace/python_env.h"

#define PIP_MAX_PACKAGES 20000
#define PIP_NAME_MAX 200   // bytes of a name
#define PIP_VERSION_MAX 80 // bytes of a version

typedef struct PipPackage {
    Str name;     // as pip writes it
    Str version;  // installed
    Str latest;   // "" unless pip said there is a newer one
    Str location; // "" unless it is an editable install: the project's folder
} PipPackage;
typedef Array(PipPackage) PipPackages;

// Appends the packages of `pip list --format=json`, in the order given, with their text in
// arena. False for text that is not a list of objects; entries that are not a package (no
// name, a name or a version of something else than letters, digits and . _ - + !) are left
// out, as is everything after PIP_MAX_PACKAGES.
bool pip_list_parse(Str json, Arena *arena, PipPackages *out);
// Fills `latest` from `pip list --outdated --format=json` for the packages it names. False
// for text that is not such a list; `packages` is then unchanged.
bool pip_list_outdated(Str json, Arena *arena, PipPackages *packages);
// How many have a newer version.
u32 pip_outdated_count(const PipPackages *packages);
// Sorted by name, whatever the case, as people look for them.
void pip_list_sort(PipPackages *packages);

// What a person may type to install: a name with extras and a version ("requests[socks]>=2",
// "numpy==2.1.0"), several separated by spaces. Not an option, a path, a URL or anything a
// shell would read.
bool pip_requirement_ok(Str text);
// A name as pip lists it: what upgrade and uninstall take.
bool pip_name_ok(Str name);

// The commands, for a POSIX shell. `python` is the interpreter; `uv` whether uv is installed.
// "" when there is nothing to run (and *why says it, where there is a why).
//
// A new environment in the project's folder: `uv venv`, else `python -m venv .venv`.
Str python_cmd_create_env(Arena *arena, const char *python, bool uv);
// The project's dependencies, by what manages them: `uv sync`, `poetry install`,
// `conda env update --file environment.yml`, `pip install -r requirements.txt`, or
// `pip install -e .` for a pyproject.toml alone.
Str python_cmd_install_deps(Arena *arena, const char *python, PythonManager manager,
                            bool requirements, const char **why);
// One or more requirements: `uv pip install` in a project uv manages, else `pip install`.
Str python_cmd_install(Arena *arena, const char *python, bool uv, Str requirements);
Str python_cmd_upgrade(Arena *arena, const char *python, bool uv, Str name);
Str python_cmd_uninstall(Arena *arena, const char *python, bool uv, Str name);
// The two lists, each on one line of JSON, the outdated one after a line "--outdated--"; the
// second is allowed to fail (no network).
Str python_cmd_list(Arena *arena, const char *python);
// Splits what python_cmd_list printed into the two texts.
void pip_list_split(Str output, Str *installed, Str *outdated);

#endif
