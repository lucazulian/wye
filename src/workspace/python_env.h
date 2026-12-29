// workspace/python_env: which Python a project uses. Headless.
//
// python_env_detect looks, in this order, at the "python.interpreter" setting, at VIRTUAL_ENV,
// at an environment folder in the project (.venv, venv, env), at Poetry and conda, at
// .python-version through pyenv, and at last at python3 from PATH. The first that resolves is
// the answer.
//
// An interpreter inside the project, or one the project's files choose, is a program the
// project ships: it is the answer only when the folder is trusted. Otherwise the answer is
// python3 from PATH and `held` names what waits for trust. The setting and VIRTUAL_ENV are the
// person's own, and are used untrusted as long as they point outside the project.
//
// Every file read here comes from the project and is taken as hostile: the parsers keep what
// they understand, bound every length and return failure on the rest. Nothing here runs the
// project's interpreter except python_env_ask_version, which the caller calls after trust.
#ifndef WYE_PYTHON_ENV_H
#define WYE_PYTHON_ENV_H

#include "base/arena.h"
#include "base/base.h"
#include "base/json.h"
#include "base/str.h"

#define PYTHON_PATH_CAP 1024
#define PYTHON_FILE_MAX KB(256) // more than this is not a pyvenv.cfg or a .python-version

typedef enum PythonSource {
    PYTHON_FROM_PATH, // python3 from PATH
    PYTHON_FROM_SETTING,
    PYTHON_FROM_VIRTUAL_ENV,
    PYTHON_FROM_FOLDER, // .venv, venv or env in the project
    PYTHON_FROM_POETRY,
    PYTHON_FROM_CONDA,
    PYTHON_FROM_VERSION_FILE, // .python-version, through pyenv
    PYTHON_SOURCE_COUNT,
} PythonSource;

// What activating the environment means.
typedef enum PythonFlavor {
    PYTHON_BARE,  // an interpreter and nothing around it
    PYTHON_VENV,  // a folder with pyvenv.cfg: VIRTUAL_ENV
    PYTHON_CONDA, // a conda environment: CONDA_PREFIX
} PythonFlavor;

// What installs the project's dependencies.
typedef enum PythonManager {
    PYTHON_MANAGER_NONE,
    PYTHON_MANAGER_UV,
    PYTHON_MANAGER_POETRY,
    PYTHON_MANAGER_CONDA,
    PYTHON_MANAGER_PIP, // requirements.txt, or a pyproject.toml nobody else claims
} PythonManager;

typedef struct PythonEnv {
    PythonSource source;
    PythonFlavor flavor;
    char python[PYTHON_PATH_CAP]; // the executable, absolute; "" when there is none at all
    char env[PYTHON_PATH_CAP];    // the environment's folder; "" for a bare interpreter
    char version[24];             // "3.12.4"; "" while it is not known
    char name[64];                // ".venv", "python3", the environment's folder name
    char held[64];                // the project's environment that waits for trust; "" for none
    bool bad_setting;             // the setting names nothing that is there
} PythonEnv;

// Runs a program to its end and gives what it printed, in arena. False when it could not run,
// failed or printed too much.
typedef bool (*PythonRun)(void *user, char *const argv[], Arena *arena, Str *out);
// The real one: process_capture with a timeout. Blocks, so off the main thread.
bool python_run_process(void *user, char *const argv[], Arena *arena, Str *out);

typedef struct PythonQuery {
    const char *root;        // the project's folder, absolute
    const char *setting;     // "python.interpreter"; NULL or "" to detect
    const char *virtual_env; // $VIRTUAL_ENV; NULL for none
    const char *home;        // $HOME, where ~/.pyenv is looked for; NULL for none
    const char *pyenv_root;  // $PYENV_ROOT; NULL for home/.pyenv
    const char *path_python; // python3 from PATH, absolute; NULL when it is not installed
    const char *poetry;      // the poetry program, absolute; NULL when it is not installed
    const char *conda;       // the conda program
    bool trusted;            // the folder is trusted
    bool no_project;         // no folder is open: only the setting, VIRTUAL_ENV and PATH
    PythonRun run;           // asks poetry and conda; NULL to leave them out (never blocks then)
    void *user;
} PythonQuery;

void python_env_detect(const PythonQuery *q, PythonEnv *out);
// The same from this process's own environment (VIRTUAL_ENV, HOME, PYENV_ROOT, PATH), asking
// poetry, conda and the interpreter for its version: what the far side of a remote project
// answers. Blocks.
void python_env_detect_here(const char *root, const char *setting, bool trusted, PythonEnv *out);
// Every interpreter there is to choose from, the detected one first, each once: the sources
// above that resolve, the versions pyenv has, python3 from PATH. Returns how many.
u32 python_env_candidates(const PythonQuery *q, PythonEnv *out, u32 cap);
// Fills e->version by running `python -c "import sys; print(sys.version)"`. The caller has
// checked trust. False, and the version left empty, when the answer is not a version.
bool python_env_ask_version(PythonEnv *e, PythonRun run, void *user);
// Whether two answers name the same interpreter, version and held environment.
bool python_env_same(const PythonEnv *a, const PythonEnv *b);

// ".venv 3.12.4", "python3 3.9.6 (.venv not trusted)", "no python".
void python_env_label(const PythonEnv *e, char *out, usize cap);
// What a terminal or a task needs to run in the environment: two "NAME=value"
// (VIRTUAL_ENV or CONDA_PREFIX, and PATH with the environment's bin first, before `path`).
// Returns how many; 0 for a bare interpreter.
u32 python_env_vars(const PythonEnv *e, const char *path, Arena *arena, char *out[2]);
// The same for a line given to a POSIX shell, to put before the command: a login shell builds
// its PATH again, so the folder is put first after that. "" for a bare interpreter.
Str python_env_shell_prefix(const PythonEnv *e, Arena *arena);
// Whether the environment has a module installed, told from its site-packages without running
// anything: 1 yes, 0 no, -1 cannot tell (a bare interpreter).
int python_env_has_module(const PythonEnv *e, const char *module);

// What the project's files say installs its dependencies.
PythonManager python_manager_detect(const char *root);
const char *python_manager_name(PythonManager m);

// --- the files, as text ---------------------------------------------------------------

typedef struct PyvenvCfg {
    char version[24]; // "version" or "version_info", as three numbers at most
    char home[PYTHON_PATH_CAP];
    char prompt[64];
} PyvenvCfg;

// pyvenv.cfg: lines of "key = value". False for text that has no such line, a NUL in it, or
// more than PYTHON_FILE_MAX bytes.
bool pyvenv_cfg_parse(Str text, PyvenvCfg *out);
// "3.12.4.final.0", "3.12.4+", "Python 3.12.4 (main...)": the leading numbers, three at most.
// False when there are none.
bool python_version_clean(Str text, char *out, usize cap);
// .python-version: the first version named. False when there is none, or it is not a name
// pyenv could have (a path, an option).
bool python_version_file_parse(Str text, char *out, usize cap);
// environment.yml: the value of its top-level "name:". False when there is none, or it is not
// a plain name.
bool python_conda_name_parse(Str text, char *out, usize cap);
// pyproject.toml: PYTHON_MANAGER_UV for a [tool.uv...] table, PYTHON_MANAGER_POETRY for
// [tool.poetry...], else PYTHON_MANAGER_NONE.
PythonManager python_pyproject_manager(Str text);
// `conda env list --json`: the environment whose folder is called `name`. False when the text
// is not that, or has none.
bool python_conda_find(Str json, Str name, char *out, usize cap);

// The interpreter chosen for a project in the picker, kept per project in python.json of the
// configuration folder: it comes before the setting. `path` empty forgets the choice. Getting
// gives "" (and false) when there is none. The key is the project's folder; the application
// keeps other answers of a project there under keys of its own ("FOLDER\nnotice").
bool python_choice_get(Str root, char *out, usize cap);
// Setting is false, with errno, when python.json could not be written.
bool python_choice_set(Str root, Str path);

// An answer as JSON, for the far side of a remote project to give (wye-host --python-env),
// and read back. Reading takes the text as hostile: false unless every member is of its type
// and length, and the paths are absolute.
void python_env_write(JsonWriter *w, const PythonEnv *e);
bool python_env_read(Str json, PythonEnv *out);

#endif
