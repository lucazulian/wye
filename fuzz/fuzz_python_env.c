// The files a project says its Python with (pyvenv.cfg, .python-version, environment.yml,
// pyproject.toml), what conda prints and an answer from the far side of a remote project, on
// arbitrary bytes. What a parser accepts must be bounded, terminated and of the form it
// promises; an answer that is read must be written back the same.
#include "base/arena.h"
#include "base/array.h"
#include "workspace/python_env.h"

#include <string.h>

static void check_name(const char *name, usize cap) {
    usize n = strlen(name);
    ASSERT(n > 0 && n < cap);
    ASSERT(name[0] != '-' && name[0] != '.');
    ASSERT(!strchr(name, '/'));
}

static void check_version(const char *version) {
    char again[24];
    if (!version[0]) return;
    ASSERT(python_version_clean(str_from_cstr(version), again, sizeof again));
    ASSERT(!strcmp(again, version));
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str text = {(const char *)data, size};

    PyvenvCfg cfg;
    if (pyvenv_cfg_parse(text, &cfg)) {
        check_version(cfg.version);
        ASSERT(strlen(cfg.home) < sizeof cfg.home && strlen(cfg.prompt) < sizeof cfg.prompt);
    } else {
        ASSERT(!cfg.version[0] && !cfg.home[0] && !cfg.prompt[0]);
    }

    char version[24];
    if (python_version_clean(text, version, sizeof version))
        check_version(version);
    else
        ASSERT(!version[0]);

    char name[64];
    if (python_version_file_parse(text, name, sizeof name))
        check_name(name, sizeof name);
    else
        ASSERT(!name[0]);
    if (python_conda_name_parse(text, name, sizeof name))
        check_name(name, sizeof name);
    else
        ASSERT(!name[0]);

    PythonManager m = python_pyproject_manager(text);
    ASSERT(m == PYTHON_MANAGER_NONE || m == PYTHON_MANAGER_UV || m == PYTHON_MANAGER_POETRY);

    // The name to look for is the start of the input, so that some inputs find it.
    char path[PYTHON_PATH_CAP];
    usize cut = size ? data[0] % 16 : 0;
    Str want = str_sub(text, MIN(1, size), MIN(1 + cut, size));
    if (python_conda_find(text, want, path, sizeof path)) {
        ASSERT(path[0] == '/' && strlen(path) < sizeof path);
    } else {
        ASSERT(!path[0]);
    }

    PythonEnv e;
    if (python_env_read(text, &e)) {
        ASSERT(!e.python[0] || e.python[0] == '/');
        ASSERT(!e.env[0] || e.env[0] == '/');
        check_version(e.version);
        ByteBuf out = {0};
        JsonWriter w = json_writer(&out);
        python_env_write(&w, &e);
        PythonEnv back;
        ASSERT(python_env_read((Str){(const char *)out.items, out.len}, &back));
        ASSERT(python_env_same(&e, &back));
        char label[256];
        python_env_label(&e, label, sizeof label);
        ASSERT(strlen(label) < sizeof label);
        array_free(&out);
    }
    return 0;
}
