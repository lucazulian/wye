// Which Python a project uses (workspace/python_env): the files that say it, read as text,
// and the detection, on folders made for each test.
#include "test.h"

#include "base/arena.h"
#include "base/array.h"
#include "platform/os.h"
#include "workspace/python_env.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// --- the files, as text ---------------------------------------------------------------

TEST(python_version_clean_keeps_three_leading_numbers) {
    char v[24];
    CHECK(python_version_clean(S("3.12.4"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12.4"));
    CHECK(python_version_clean(S("3.12.4.final.0"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12.4"));
    CHECK(python_version_clean(S("3.13.0rc1"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.13.0"));
    CHECK(python_version_clean(S("3.12"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12"));
    CHECK(python_version_clean(S("3."), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3"));
    CHECK(python_version_clean(S("3.12.4 (main, Jun  6 2024) [Clang 15]"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12.4"));
    CHECK(python_version_clean(S("Python 3.9.6"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.9.6"));
    CHECK(python_version_clean(S("1.2.3.4"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("1.2.3"));
    // No number, or something that is not a word before it.
    CHECK(!python_version_clean(S(""), v, sizeof v));
    CHECK_EQ(v[0], 0);
    CHECK(!python_version_clean(S("system"), v, sizeof v));
    CHECK(!python_version_clean(S("/3.12"), v, sizeof v));
    CHECK(!python_version_clean(S("-3"), v, sizeof v));
    CHECK_EQ(v[0], 0);
    // A number too long to be part of a version ends it; a small buffer cuts, terminated.
    CHECK(python_version_clean(S("3.1234567"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12345"));
    char small[4];
    CHECK(python_version_clean(S("3.12.4"), small, sizeof small));
    CHECK_STR(str_from_cstr(small), S("3"));
    char five[5];
    CHECK(python_version_clean(S("3.12.4"), five, sizeof five));
    CHECK_STR(str_from_cstr(five), S("3.1"));
}

// A copy with nothing after it: a read past the end of it is one the sanitizer sees.
static Str alone(const char *text) {
    usize n = strlen(text);
    char *copy = malloc(n ? n : 1);
    memcpy(copy, text, n);
    return (Str){copy, n};
}

TEST(python_version_clean_reads_the_text_and_no_further) {
    char v[24];
    // The text ends where its length says, whatever the bytes after it are.
    CHECK(python_version_clean((Str){"3.129", 4}, v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12"));
    CHECK(python_version_clean((Str){"3.1", 2}, v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3"));
    CHECK(python_version_clean((Str){"12", 1}, v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("1"));
    CHECK(!python_version_clean((Str){"py3", 2}, v, sizeof v));
    const char *const whole[] = {"3.12.4", "3.12", "3.", "3", "Python 3.9"};
    const char *const cleaned[] = {"3.12.4", "3.12", "3", "3", "3.9"};
    for (usize i = 0; i < ARRAY_LEN(whole); i++) {
        Str text = alone(whole[i]);
        CHECK(python_version_clean(text, v, sizeof v));
        CHECK_STR(str_from_cstr(v), str_from_cstr(cleaned[i]));
        free((char *)text.ptr);
    }
    Str word = alone("system");
    CHECK(!python_version_clean(word, v, sizeof v));
    free((char *)word.ptr);
    // A dot with no number after it is not part of the version.
    CHECK(python_version_clean(S("3..4"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3"));
    CHECK(python_version_clean(S("3.x"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3"));
    CHECK(python_version_clean(S("3.12.x"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12"));
    // Five digits are a number, a sixth ends the version there.
    CHECK(python_version_clean(S("3.12345.6"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12345.6"));
    CHECK(python_version_clean(S("123456.7"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("12345"));
    // The word before the numbers is letters and spaces, from a to z and from A to Z.
    const char *const words[] = {"a 3", "z 3", "A 3", "Z 3", "az AZ 3"};
    for (usize i = 0; i < ARRAY_LEN(words); i++) {
        CHECK(python_version_clean(str_from_cstr(words[i]), v, sizeof v));
        CHECK_STR(str_from_cstr(v), S("3"));
    }
    const char *const not_words[] = {"` 3", "{ 3", "@ 3", "[ 3", "v_3", "v\t3"};
    for (usize i = 0; i < ARRAY_LEN(not_words); i++)
        CHECK(!python_version_clean(str_from_cstr(not_words[i]), v, sizeof v));
}

TEST(python_pyvenv_cfg_gives_version_home_and_prompt) {
    PyvenvCfg c;
    CHECK(pyvenv_cfg_parse(S("home = /usr/local/bin\ninclude-system-site-packages = false\n"
                             "version = 3.12.4\nprompt = 'proj'\n"),
                           &c));
    CHECK_STR(str_from_cstr(c.version), S("3.12.4"));
    CHECK_STR(str_from_cstr(c.home), S("/usr/local/bin"));
    CHECK_STR(str_from_cstr(c.prompt), S("proj"));
    // virtualenv and uv write version_info; spaces around = are optional; CRLF.
    CHECK(pyvenv_cfg_parse(S("home=/opt/py/bin\r\nversion_info = 3.11.9.final.0\r\nprompt=x\r\n"),
                           &c));
    CHECK_STR(str_from_cstr(c.version), S("3.11.9"));
    CHECK_STR(str_from_cstr(c.home), S("/opt/py/bin"));
    CHECK_STR(str_from_cstr(c.prompt), S("x"));
    // A double-quoted prompt loses its quotes; a lone quote stays.
    CHECK(pyvenv_cfg_parse(S("prompt = \"a b\"\n"), &c));
    CHECK_STR(str_from_cstr(c.prompt), S("a b"));
    CHECK(pyvenv_cfg_parse(S("prompt = '\n"), &c));
    CHECK_STR(str_from_cstr(c.prompt), S("'"));
    CHECK(pyvenv_cfg_parse(S("prompt = 'a\"\n"), &c));
    CHECK_STR(str_from_cstr(c.prompt), S("'a\""));
    // Quotes with nothing between them are an empty prompt.
    CHECK(pyvenv_cfg_parse(S("prompt = ''\n"), &c));
    CHECK_EQ(c.prompt[0], 0);
    CHECK(pyvenv_cfg_parse(S("prompt = \"\"\n"), &c));
    CHECK_EQ(c.prompt[0], 0);
    // A prompt that just fits is kept, with or without its quotes; one byte more is not.
    char fits[80], quoted[80];
    memset(fits, 'p', sizeof fits);
    snprintf(quoted, sizeof quoted, "prompt = '%.63s'\n", fits);
    CHECK(pyvenv_cfg_parse(str_from_cstr(quoted), &c));
    CHECK_EQ(strlen(c.prompt), 63);
    snprintf(quoted, sizeof quoted, "prompt = %.63s\n", fits);
    CHECK(pyvenv_cfg_parse(str_from_cstr(quoted), &c));
    CHECK_EQ(strlen(c.prompt), 63);
    snprintf(quoted, sizeof quoted, "prompt = %.64s\n", fits);
    CHECK(pyvenv_cfg_parse(str_from_cstr(quoted), &c));
    CHECK_EQ(c.prompt[0], 0);
    // A file with keys and no version is still one.
    CHECK(pyvenv_cfg_parse(S("home = /x\n"), &c));
    CHECK_EQ(c.version[0], 0);
    // A version that is not one is left out, not kept as text.
    CHECK(pyvenv_cfg_parse(S("version = $(rm -rf)\n"), &c));
    CHECK_EQ(c.version[0], 0);
}

TEST(python_pyvenv_cfg_refuses_what_is_not_one) {
    PyvenvCfg c;
    CHECK(!pyvenv_cfg_parse(S(""), &c));
    CHECK(!pyvenv_cfg_parse(S("just words\nand more\n"), &c));
    CHECK(!pyvenv_cfg_parse(S(" = value\n"), &c));
    CHECK(!pyvenv_cfg_parse((Str){"version = 3.1\0x", 15}, &c));
    CHECK_EQ(c.version[0], 0);
    // Too long a value is dropped, the rest kept.
    Arena *a = arena_new(0);
    char *big = arena_alloc_n(a, char, 3000);
    memset(big, 'a', 2999);
    big[2999] = 0;
    CHECK(pyvenv_cfg_parse(str_fmt(a, "home = /%s\nprompt = %s\nversion = 3.8\n", big, big), &c));
    CHECK_EQ(c.home[0], 0);
    CHECK_EQ(c.prompt[0], 0);
    CHECK_STR(str_from_cstr(c.version), S("3.8"));
    // A value that just fits is kept, one byte more is not.
    char *fits = arena_alloc_n(a, char, PYTHON_PATH_CAP + 1);
    memset(fits, 'b', PYTHON_PATH_CAP);
    fits[PYTHON_PATH_CAP - 1] = 0;
    CHECK(pyvenv_cfg_parse(str_fmt(a, "home = %s\n", fits), &c));
    CHECK_EQ(strlen(c.home), PYTHON_PATH_CAP - 1);
    fits[PYTHON_PATH_CAP - 1] = 'b';
    fits[PYTHON_PATH_CAP] = 0;
    CHECK(pyvenv_cfg_parse(str_fmt(a, "home = %s\n", fits), &c));
    CHECK_EQ(c.home[0], 0);
    // More than a pyvenv.cfg can be.
    char *huge = arena_alloc_n(a, char, PYTHON_FILE_MAX + 16);
    memset(huge, '\n', PYTHON_FILE_MAX + 16);
    memcpy(huge, "home = /x", 9);
    CHECK(pyvenv_cfg_parse((Str){huge, PYTHON_FILE_MAX}, &c));
    CHECK(!pyvenv_cfg_parse((Str){huge, PYTHON_FILE_MAX + 1}, &c));
    arena_free(a);
}

TEST(python_version_file_names_the_first_version) {
    char v[64];
    CHECK(python_version_file_parse(S("3.12.4\n"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12.4"));
    CHECK(python_version_file_parse(S("# pinned\n\n  3.11 3.10\n3.9\n"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.11"));
    CHECK(python_version_file_parse(S("pypy3.10-7.3.15\tx"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("pypy3.10-7.3.15"));
    CHECK(python_version_file_parse(S("3.13.0+debug"), v, sizeof v));
    // Nothing named, or a name that is a path or an option.
    CHECK(!python_version_file_parse(S(""), v, sizeof v));
    CHECK(!python_version_file_parse(S("# only a comment\n"), v, sizeof v));
    CHECK(!python_version_file_parse(S("../../etc\n"), v, sizeof v));
    CHECK(!python_version_file_parse(S("a/b\n"), v, sizeof v));
    CHECK(!python_version_file_parse(S("-rf\n"), v, sizeof v));
    CHECK(!python_version_file_parse(S(".hidden\n"), v, sizeof v));
    CHECK(!python_version_file_parse(S("3.12;ls\n"), v, sizeof v));
    CHECK(!python_version_file_parse((Str){"3.1\0", 4}, v, sizeof v));
    CHECK_EQ(v[0], 0);
    // The name must fit with its terminator.
    char small[5];
    CHECK(python_version_file_parse(S("3.12"), small, sizeof small));
    CHECK(!python_version_file_parse(S("3.123"), small, sizeof small));
    CHECK_EQ(small[0], 0);
}

TEST(python_version_file_takes_plain_names_only) {
    char v[64];
    // Letters from a to z and from A to Z, digits, and . _ - + after the first.
    CHECK(python_version_file_parse(S("az-AZ_09.x+y\n"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("az-AZ_09.x+y"));
    CHECK(python_version_file_parse(S("Zz"), v, sizeof v));
    CHECK(python_version_file_parse(S("_x"), v, sizeof v));
    CHECK(python_version_file_parse(S("+x"), v, sizeof v));
    const char *const strange[] = {"3.12`", "3.12{", "3.12@", "3.12[",  "3.12/", "3.12:", "3,12",
                                   "3.12*", "3.12~", "3.12'", "3.12\"", "3.12$", "3.12\\"};
    for (usize i = 0; i < ARRAY_LEN(strange); i++)
        CHECK(!python_version_file_parse(str_from_cstr(strange[i]), v, sizeof v));
    // A file that ends with the name, with no line end and nothing after it.
    Str last = alone("3.12.4");
    CHECK(python_version_file_parse(last, v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12.4"));
    free((char *)last.ptr);
    CHECK(python_version_file_parse(S("3.12.4\r\n"), v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.12.4"));
    // A NUL anywhere makes it no text at all, also after the line that names the version.
    CHECK(!python_version_file_parse((Str){"3.12\n\0", 6}, v, sizeof v));
    CHECK_EQ(v[0], 0);
    // As large as such a file can be, and one byte more.
    Arena *a = arena_new(0);
    char *huge = arena_alloc_n(a, char, PYTHON_FILE_MAX + 1);
    memset(huge, '\n', PYTHON_FILE_MAX + 1);
    memcpy(huge, "3.11", 4);
    CHECK(python_version_file_parse((Str){huge, PYTHON_FILE_MAX}, v, sizeof v));
    CHECK_STR(str_from_cstr(v), S("3.11"));
    CHECK(!python_version_file_parse((Str){huge, PYTHON_FILE_MAX + 1}, v, sizeof v));
    CHECK_EQ(v[0], 0);
    arena_free(a);
}

TEST(python_conda_name_is_the_top_level_name) {
    char n[64];
    CHECK(python_conda_name_parse(S("name: science\nchannels:\n  - defaults\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("science"));
    CHECK(
        python_conda_name_parse(S("channels: []\nname:   \"my-env\"  # the name\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("my-env"));
    CHECK(python_conda_name_parse(S("name: 'q'\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("q"));
    // Nested names are not the environment's; an empty or strange one is none.
    CHECK(!python_conda_name_parse(S("dependencies:\n  name: x\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name:\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: a b\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: ../x\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: '\n"), n, sizeof n));
    CHECK_EQ(n[0], 0);
    char small[4];
    CHECK(python_conda_name_parse(S("name: abc"), small, sizeof small));
    CHECK(!python_conda_name_parse(S("name: abcd"), small, sizeof small));
}

TEST(python_conda_name_is_read_as_yaml_writes_it) {
    char n[64];
    // No space after the colon, and a comment after the name.
    CHECK(python_conda_name_parse(S("name:abc\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("abc"));
    CHECK(python_conda_name_parse(S("name:abc # the name\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("abc"));
    CHECK(python_conda_name_parse(S("name: abc\r\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("abc"));
    CHECK(python_conda_name_parse(S("name: 'abc' # quoted\n"), n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("abc"));
    // Quotes around nothing, or one that is not closed, name nothing.
    CHECK(!python_conda_name_parse(S("name: ''\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: \"\"\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: \"abc\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: 'abc\"\n"), n, sizeof n));
    CHECK(!python_conda_name_parse(S("name: # nothing\n"), n, sizeof n));
    // The first name: decides, a second one is not looked for.
    CHECK(!python_conda_name_parse(S("name: a/b\nname: good\n"), n, sizeof n));
    CHECK_EQ(n[0], 0);
    // A NUL anywhere, also after the name.
    CHECK(!python_conda_name_parse((Str){"name: abc\n\0", 11}, n, sizeof n));
    CHECK_EQ(n[0], 0);
    // As large as such a file can be, and one byte more.
    Arena *a = arena_new(0);
    char *huge = arena_alloc_n(a, char, PYTHON_FILE_MAX + 1);
    memset(huge, '\n', PYTHON_FILE_MAX + 1);
    memcpy(huge, "name: big", 9);
    CHECK(python_conda_name_parse((Str){huge, PYTHON_FILE_MAX}, n, sizeof n));
    CHECK_STR(str_from_cstr(n), S("big"));
    CHECK(!python_conda_name_parse((Str){huge, PYTHON_FILE_MAX + 1}, n, sizeof n));
    CHECK_EQ(n[0], 0);
    arena_free(a);
}

TEST(python_pyproject_tells_uv_and_poetry) {
    CHECK_EQ(python_pyproject_manager(S("[project]\nname = \"x\"\n")), PYTHON_MANAGER_NONE);
    CHECK_EQ(python_pyproject_manager(S("[project]\n\n[tool.uv]\ndev-dependencies = []\n")),
             PYTHON_MANAGER_UV);
    CHECK_EQ(python_pyproject_manager(S("  [tool.uv.sources]\n")), PYTHON_MANAGER_UV);
    CHECK_EQ(python_pyproject_manager(S("[tool.poetry]\nname = \"x\"\n")), PYTHON_MANAGER_POETRY);
    CHECK_EQ(python_pyproject_manager(S("[tool.poetry.dependencies]\n")), PYTHON_MANAGER_POETRY);
    // The first table wins; other tools whose names start the same are not them.
    CHECK_EQ(python_pyproject_manager(S("[tool.poetry]\n[tool.uv]\n")), PYTHON_MANAGER_POETRY);
    CHECK_EQ(python_pyproject_manager(S("[tool.uvicorn]\n[tool.poetry-plugin]\n")),
             PYTHON_MANAGER_NONE);
    CHECK_EQ(python_pyproject_manager(S("[tool.uv")), PYTHON_MANAGER_NONE);
    CHECK_EQ(python_pyproject_manager(S("x = \"[tool.uv]\"\n")), PYTHON_MANAGER_NONE);
    // A table's name cut by the end of the text is not that table.
    CHECK_EQ(python_pyproject_manager((Str){"[tool.uv]", 8}), PYTHON_MANAGER_NONE);
    CHECK_EQ(python_pyproject_manager((Str){"[tool.poetry.x]", 12}), PYTHON_MANAGER_NONE);
    Str cut = alone("[tool.uv");
    CHECK_EQ(python_pyproject_manager(cut), PYTHON_MANAGER_NONE);
    free((char *)cut.ptr);
    CHECK_EQ(python_pyproject_manager(S("[tool.uv]\r\n")), PYTHON_MANAGER_UV);
    // Four megabytes are read, one byte more is not a pyproject.toml.
    usize most = MB(4);
    char *huge = malloc(most + 1);
    memset(huge, '\n', most + 1);
    memcpy(huge, "[tool.uv]", 9);
    CHECK_EQ(python_pyproject_manager((Str){huge, most}), PYTHON_MANAGER_UV);
    CHECK_EQ(python_pyproject_manager((Str){huge, most + 1}), PYTHON_MANAGER_NONE);
    free(huge);
}

TEST(python_conda_find_matches_a_folder_name) {
    char p[64];
    Str json = S("{\"envs\": [\"/opt/conda\", \"/opt/conda/envs/science\", "
                 "\"/home/a/.conda/envs/web/\", 7, \"relative/science2\"]}");
    CHECK(python_conda_find(json, S("science"), p, sizeof p));
    CHECK_STR(str_from_cstr(p), S("/opt/conda/envs/science"));
    CHECK(python_conda_find(json, S("web"), p, sizeof p));
    CHECK_STR(str_from_cstr(p), S("/home/a/.conda/envs/web/"));
    CHECK(python_conda_find(json, S("conda"), p, sizeof p));
    CHECK(!python_conda_find(json, S("scien"), p, sizeof p));
    CHECK_EQ(p[0], 0);
    CHECK(!python_conda_find(json, S("science2"), p, sizeof p)); // not absolute
    CHECK(!python_conda_find(json, S(""), p, sizeof p));
    CHECK(!python_conda_find(S("not json"), S("science"), p, sizeof p));
    CHECK(!python_conda_find(S("{\"envs\": \"/opt/science\"}"), S("science"), p, sizeof p));
    CHECK(!python_conda_find(S("{\"envs\": [\"/opt/sci\\u0001/science\"]}"), S("science"), p,
                             sizeof p));
    // A path that does not fit is no answer.
    char small[10];
    CHECK(!python_conda_find(S("{\"envs\": [\"/opt/aa/bb\"]}"), S("bb"), small, sizeof small));
    CHECK(python_conda_find(S("{\"envs\": [\"/opt/a/bb\"]}"), S("bb"), small, sizeof small));
}

TEST(python_conda_find_takes_paths_a_person_could_read) {
    char p[64];
    // A folder right under the root, and one with a space or a tilde in its path.
    CHECK(python_conda_find(S("{\"envs\": [\"/science\"]}"), S("science"), p, sizeof p));
    CHECK_STR(str_from_cstr(p), S("/science"));
    CHECK(python_conda_find(S("{\"envs\": [\"/opt/my envs/~x/science\"]}"), S("science"), p,
                            sizeof p));
    CHECK_STR(str_from_cstr(p), S("/opt/my envs/~x/science"));
    // Control characters, the last of them and DEL included, and at the very start.
    CHECK(!python_conda_find(S("{\"envs\": [\"/opt/a\\u001f/science\"]}"), S("science"), p,
                             sizeof p));
    CHECK(!python_conda_find(S("{\"envs\": [\"/opt/a\\u007f/science\"]}"), S("science"), p,
                             sizeof p));
    CHECK(!python_conda_find(S("{\"envs\": [\"\\u0001/science\"]}"), S("science"), p, sizeof p));
    // The first that matches is the answer.
    CHECK(python_conda_find(S("{\"envs\": [\"/a/x\", \"/b/x\"]}"), S("x"), p, sizeof p));
    CHECK_STR(str_from_cstr(p), S("/a/x"));
    // No name matches nothing, not even the root.
    CHECK(!python_conda_find(S("{\"envs\": [\"/\"]}"), S(""), p, sizeof p));
    CHECK(!python_conda_find(S("{\"envs\": [\"/\", \"/opt/x\"]}"), S("/"), p, sizeof p));
    // Four megabytes of answer are read, one byte more is not conda's.
    usize most = MB(4);
    char *huge = malloc(most + 1);
    memset(huge, ' ', most + 1);
    const char *start = "{\"envs\": [\"/opt/science\"]}";
    memcpy(huge, start, strlen(start));
    CHECK(python_conda_find((Str){huge, most}, S("science"), p, sizeof p));
    CHECK_STR(str_from_cstr(p), S("/opt/science"));
    CHECK(!python_conda_find((Str){huge, most + 1}, S("science"), p, sizeof p));
    CHECK_EQ(p[0], 0);
    free(huge);
}

// --- folders ---------------------------------------------------------------------------

typedef struct Fixture {
    Arena *a;
    char root[256]; // the project
    char home[256];
    PythonQuery q;
} Fixture;

static void remove_tree(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d)) != NULL;) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(path, &st) == 0 && S_ISDIR(st.st_mode))
            remove_tree(path);
        else
            unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

// Writes a file, making the folders above it.
static void put(Fixture *f, const char *base, const char *rel, const char *text) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", base, rel);
    for (char *p = path + strlen(base) + 1; (p = strchr(p, '/')) != NULL; p++) {
        *p = 0;
        mkdir(path, 0755);
        *p = '/';
    }
    CHECK(os_write_file(path, str_from_cstr(text)));
    UNUSED(f);
}

// Filled where it stays: the query points into the fixture itself.
static void fixture_begin(Fixture *out) {
    Fixture f = {.a = arena_new(0)};
    const char *tmp = getenv("TMPDIR");
    char base[200];
    snprintf(base, sizeof base, "%s/wye-python-XXXXXX", tmp && *tmp == '/' ? tmp : "/tmp");
    CHECK(test_temp_dir(base) != NULL);
    // The real path, so that what detection answers can be compared.
    char real[256];
    CHECK(realpath(base, real) != NULL);
    snprintf(f.root, sizeof f.root, "%s/project", real);
    snprintf(f.home, sizeof f.home, "%s/home", real);
    mkdir(f.root, 0755);
    mkdir(f.home, 0755);
    put(&f, f.home, "bin/python3", "#!/bin/sh\n");
    *out = f;
    out->q = (PythonQuery){.root = out->root,
                           .home = out->home,
                           .path_python = str_cstr(f.a, str_fmt(f.a, "%s/bin/python3", f.home)),
                           .trusted = true};
}

static void fixture_end(Fixture *f) {
    char base[256];
    snprintf(base, sizeof base, "%.*s", (int)(strrchr(f->root, '/') - f->root), f->root);
    remove_tree(base);
    arena_free(f->a);
}

static void venv(Fixture *f, const char *base, const char *rel, const char *version) {
    char path[512];
    snprintf(path, sizeof path, "%s/bin/python", rel);
    put(f, base, path, "#!/bin/sh\n");
    snprintf(path, sizeof path, "%s/pyvenv.cfg", rel);
    put(f, base, path, str_cstr(f->a, str_fmt(f->a, "home = /usr/bin\nversion = %s\n", version)));
}

static Str path_in(Fixture *f, const char *base, const char *rel) {
    return str_fmt(f->a, "%s/%s", base, rel);
}

TEST(python_detect_falls_back_to_the_path) {
    Fixture f;
    fixture_begin(&f);
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "bin/python3"));
    CHECK_STR(str_from_cstr(e.name), S("python3"));
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.held[0], 0);
    CHECK(!e.bad_setting);
    char label[128];
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("python3"));
    // No python at all.
    f.q.path_python = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.python[0], 0);
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("no python"));
    f.q.path_python = "relative/python3"; // not a path to run
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.python[0], 0);
    fixture_end(&f);
}

TEST(python_detect_finds_the_projects_folder) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, "env", "3.10.1");
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
    CHECK_EQ(e.flavor, PYTHON_VENV);
    CHECK_STR(str_from_cstr(e.name), S("env"));
    CHECK_STR(str_from_cstr(e.version), S("3.10.1"));
    // venv wins over env, .venv over venv.
    venv(&f, f.root, "venv", "3.11.2");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.name), S("venv"));
    venv(&f, f.root, ".venv", "3.12.4");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.name), S(".venv"));
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.root, ".venv/bin/python"));
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.root, ".venv"));
    CHECK_STR(str_from_cstr(e.version), S("3.12.4"));
    char label[128];
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S(".venv 3.12.4"));
    fixture_end(&f);
}

TEST(python_detect_wants_pyvenv_cfg_and_python_in_a_folder) {
    Fixture f;
    fixture_begin(&f);
    put(&f, f.root, ".venv/bin/python", "#!/bin/sh\n");      // no pyvenv.cfg
    put(&f, f.root, "venv/pyvenv.cfg", "version = 3.9.1\n"); // no python
    mkdir(str_cstr(f.a, path_in(&f, f.root, "env")), 0755);
    mkdir(str_cstr(f.a, path_in(&f, f.root, "env/bin")), 0755);
    mkdir(str_cstr(f.a, path_in(&f, f.root, "env/bin/python")), 0755); // a folder, not a program
    put(&f, f.root, "env/pyvenv.cfg", "version = 3.9.1\n");
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    // A pyvenv.cfg that is not one does not count.
    put(&f, f.root, ".venv/pyvenv.cfg", "nothing here\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    put(&f, f.root, ".venv/pyvenv.cfg", "home = /usr/bin\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
    CHECK_EQ(e.version[0], 0);
    fixture_end(&f);
}

TEST(python_detect_untrusted_holds_the_projects_environment) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    f.q.trusted = false;
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "bin/python3"));
    CHECK_STR(str_from_cstr(e.held), S(".venv"));
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.version[0], 0);
    char label[128];
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("python3 (.venv not trusted)"));
    // The same with no python3 at all: the project's is still not the answer.
    f.q.path_python = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.python[0], 0);
    CHECK_STR(str_from_cstr(e.held), S(".venv"));
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("no python (.venv not trusted)"));
    fixture_end(&f);
}

TEST(python_detect_setting_wins_and_may_be_a_folder_or_a_program) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    venv(&f, f.root, "tools/py", "3.11.0");
    venv(&f, f.home, "envs/shared", "3.10.9");
    PythonEnv e;
    // A folder, relative to the project.
    f.q.setting = "tools/py/";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.name), S("tools/py"));
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.root, "tools/py"));
    CHECK_STR(str_from_cstr(e.version), S("3.11.0"));
    CHECK_EQ(e.flavor, PYTHON_VENV);
    CHECK(!e.bad_setting);
    // A program inside an environment brings the environment along.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared/bin/python"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "envs/shared/bin/python"));
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.home, "envs/shared"));
    CHECK_STR(str_from_cstr(e.name), S("shared"));
    CHECK_STR(str_from_cstr(e.version), S("3.10.9"));
    // A program alone.
    f.q.setting = f.q.path_python;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_EQ(e.env[0], 0);
    CHECK_STR(str_from_cstr(e.name), S("python3"));
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    CHECK_EQ(e.version[0], 0);
    // One that is not there: said, and detection goes on.
    f.q.setting = "nowhere/python";
    python_env_detect(&f.q, &e);
    CHECK(e.bad_setting);
    CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
    // A folder with no python in it is not there either.
    f.q.setting = "tools";
    python_env_detect(&f.q, &e);
    CHECK(e.bad_setting);
    CHECK_STR(str_from_cstr(e.name), S(".venv"));
    fixture_end(&f);
}

TEST(python_detect_untrusted_uses_what_is_the_persons_own) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    venv(&f, f.home, "envs/shared", "3.10.9");
    f.q.trusted = false;
    PythonEnv e;
    // Outside the project: the person's, used untrusted. The project's is still named.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.name), S("shared"));
    CHECK_EQ(e.held[0], 0);
    // Inside the project: held, whether the setting or VIRTUAL_ENV says it.
    f.q.setting = ".venv";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S(".venv"));
    f.q.setting = ".venv/bin/python";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    f.q.setting = NULL;
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.root, ".venv"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S(".venv"));
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.held), S(""));
    // A folder beside the project whose name starts like it is not inside it.
    venv(&f, f.root, "../project2/.venv", "3.8.1");
    f.q.virtual_env = str_cstr(f.a, str_fmt(f.a, "%s2/.venv", f.root));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.version), S("3.8.1"));
    fixture_end(&f);
}

TEST(python_detect_virtual_env_comes_before_the_folder) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    venv(&f, f.home, "envs/shared", "3.10.9");
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.name), S("shared"));
    // One that is gone, or not a path, is passed over.
    f.q.virtual_env = "/nowhere/at/all";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
    f.q.virtual_env = ".venv";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
    // The project's own, activated: called as the project calls it.
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.root, ".venv"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.name), S(".venv"));
    fixture_end(&f);
}

TEST(python_detect_version_file_goes_through_pyenv) {
    Fixture f;
    fixture_begin(&f);
    put(&f, f.home, ".pyenv/versions/3.9.18/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.12.1/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.12.10/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.12.9/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.120.0/bin/python", "");
    put(&f, f.root, ".python-version", "3.9.18\n");
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VERSION_FILE);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, ".pyenv/versions/3.9.18/bin/python"));
    CHECK_STR(str_from_cstr(e.version), S("3.9.18"));
    CHECK_STR(str_from_cstr(e.name), S("pyenv"));
    CHECK_EQ(e.flavor, PYTHON_BARE);
    // A shorter name is the newest of its line, by number.
    put(&f, f.root, ".python-version", "3.12\n");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.version), S("3.12.10"));
    // One pyenv does not have falls through.
    put(&f, f.root, ".python-version", "3.8\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    put(&f, f.root, ".python-version", "3\n");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.version), S("3.120.0"));
    // PYENV_ROOT says where pyenv is.
    put(&f, f.home, "elsewhere/versions/3.8.2/bin/python", "");
    f.q.pyenv_root = str_cstr(f.a, path_in(&f, f.home, "elsewhere"));
    put(&f, f.root, ".python-version", "3.8\n");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.version), S("3.8.2"));
    // Untrusted, the file's choice is held.
    f.q.trusted = false;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S("pyenv"));
    // Without a home there is nowhere to look.
    f.q.trusted = true;
    f.q.pyenv_root = NULL;
    f.q.home = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    f.q.home = "relative/home"; // not a place to look in
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    f.q.pyenv_root = "relative/pyenv";
    f.q.home = f.home; // a root that is not a path leaves the home's
    put(&f, f.root, ".python-version", "3.9.18\n");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.version), S("3.9.18"));
    fixture_end(&f);
}

// A path of exactly len bytes under base, through folders with long names. Nothing is made.
static char *long_path(Fixture *f, const char *base, usize len) {
    char *path = arena_alloc_n(f->a, char, len + 1);
    usize n = strlen(base);
    memcpy(path, base, n);
    while (n < len) {
        usize name = MIN((usize)200, len - n - 1);
        if (len - n - 1 - name == 1) name--; // no room would be left for the next folder's name
        path[n++] = '/';
        memset(path + n, 'p', name);
        n += name;
    }
    path[len] = 0;
    return path;
}

// An empty file at an absolute path, and the folders above it: for a path so long that the
// name os_write_file writes through would not fit.
static void touch(const char *path) {
    char *copy = strdup(path);
    for (char *p = copy + 1; (p = strchr(p, '/')) != NULL; p++) {
        *p = 0;
        mkdir(copy, 0755);
        *p = '/';
    }
    FILE *file = fopen(copy, "w");
    CHECK(file != NULL);
    if (file) fclose(file);
    free(copy);
}

TEST(python_detect_fallback_is_an_answer_of_its_own) {
    Fixture f;
    fixture_begin(&f);
    PythonEnv e;
    // Nothing of what the answer held before stays in it.
    memset(&e, 0xff, sizeof e);
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    CHECK_STR(str_from_cstr(e.name), S("python3"));
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.version[0], 0);
    CHECK_EQ(e.held[0], 0);
    CHECK(!e.bad_setting);
    // A setting that names nothing is said also when python3 is the answer, or nothing is.
    f.q.setting = "nowhere/python";
    memset(&e, 0xff, sizeof e);
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK(e.bad_setting);
    CHECK_EQ(e.env[0], 0);
    f.q.path_python = NULL;
    memset(&e, 0xff, sizeof e);
    python_env_detect(&f.q, &e);
    CHECK(e.bad_setting);
    CHECK_EQ(e.python[0], 0);
    CHECK_EQ(e.name[0], 0);
    CHECK_EQ(e.env[0], 0);
    f.q.setting = "";
    python_env_detect(&f.q, &e);
    CHECK(!e.bad_setting);
    // The longest path that fits is python3's; one byte more is no path to keep.
    char *longest = arena_alloc_n(f.a, char, PYTHON_PATH_CAP + 1);
    memset(longest, 'x', PYTHON_PATH_CAP);
    longest[0] = '/';
    longest[PYTHON_PATH_CAP - 1] = 0;
    f.q.path_python = longest;
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(longest));
    longest[PYTHON_PATH_CAP - 1] = 'x';
    longest[PYTHON_PATH_CAP] = 0;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.python[0], 0);
    CHECK_EQ(e.name[0], 0);
    fixture_end(&f);
}

TEST(python_detect_reads_a_pyvenv_cfg_up_to_its_limit) {
    Fixture f;
    fixture_begin(&f);
    put(&f, f.root, ".venv/bin/python", "#!/bin/sh\n");
    char *cfg = arena_alloc_n(f.a, char, PYTHON_FILE_MAX + 2);
    memset(cfg, '\n', PYTHON_FILE_MAX + 1);
    memcpy(cfg, "version = 3.12.4", 16);
    cfg[PYTHON_FILE_MAX] = 0;
    put(&f, f.root, ".venv/pyvenv.cfg", cfg);
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_FOLDER);
    CHECK_STR(str_from_cstr(e.version), S("3.12.4"));
    cfg[PYTHON_FILE_MAX] = '\n';
    cfg[PYTHON_FILE_MAX + 1] = 0;
    put(&f, f.root, ".venv/pyvenv.cfg", cfg);
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    fixture_end(&f);
}

TEST(python_detect_setting_names_a_program_or_what_is_around_it) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.home, "envs/shared", "3.10.9");
    put(&f, f.home, "envs/shared/bin/python3.10", "#!/bin/sh\n");
    put(&f, f.home, "plain/bin/python", "#!/bin/sh\n");
    put(&f, f.home, "plain/bin/python3", "#!/bin/sh\n");
    put(&f, f.home, "conda/bin/python", "#!/bin/sh\n");
    put(&f, f.home, "conda/conda-meta/history", "");
    put(&f, f.root, "p", "#!/bin/sh\n");
    PythonEnv e;
    // Another program of an environment's bin is the one that runs, in that environment.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared/bin/python3.10"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "envs/shared/bin/python3.10"));
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.home, "envs/shared"));
    CHECK_STR(str_from_cstr(e.name), S("shared"));
    CHECK_EQ(e.flavor, PYTHON_VENV);
    CHECK_STR(str_from_cstr(e.version), S("3.10.9"));
    // A bin folder with no pyvenv.cfg beside it is not an environment's: the program alone.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "plain/bin/python3"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "plain/bin/python3"));
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_STR(str_from_cstr(e.name), S("python3"));
    // Only bin is where an environment keeps its programs: one in another of its folders, or
    // beside it, is a program alone.
    put(&f, f.home, "envs/shared/tools/python", "#!/bin/sh\n");
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared/tools/python"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "envs/shared/tools/python"));
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_EQ(e.version[0], 0);
    CHECK_STR(str_from_cstr(e.name), S("python"));
    put(&f, f.home, "envs/shared/python", "#!/bin/sh\n");
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared/python"));
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "envs/shared/python"));
    CHECK_EQ(e.env[0], 0);
    CHECK_STR(str_from_cstr(e.name), S("python"));
    // A folder with a python and no pyvenv.cfg is taken as it is, when the setting names it.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "plain///"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK(!e.bad_setting);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, "plain/bin/python"));
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.home, "plain"));
    CHECK_STR(str_from_cstr(e.name), S("plain"));
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_EQ(e.version[0], 0);
    // conda's own folder in it makes it a conda environment.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "conda"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.flavor, PYTHON_CONDA);
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.home, "conda"));
    // A name of one letter is a setting like any other, and is the name in the project.
    f.q.setting = "p";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.root, "p"));
    CHECK_STR(str_from_cstr(e.name), S("p"));
    // Slashes alone name nothing.
    f.q.setting = "/";
    python_env_detect(&f.q, &e);
    CHECK(e.bad_setting);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    // A name too long to show is cut, and stays the answer's own.
    char deep[128] = "tools/";
    memset(deep + 6, 'n', 70);
    put(&f, f.root, str_cstr(f.a, str_fmt(f.a, "%s/bin/python", deep)), "#!/bin/sh\n");
    f.q.setting = deep;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_EQ(strlen(e.name), sizeof e.name - 1);
    CHECK(!strncmp(e.name, deep, sizeof e.name - 1));
    CHECK_EQ(e.held[0], 0);
    put(&f, f.home, str_cstr(f.a, str_fmt(f.a, "%s/bin/python", deep + 6)), "#!/bin/sh\n");
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, deep + 6));
    python_env_detect(&f.q, &e);
    CHECK_EQ(strlen(e.name), sizeof e.name - 1);
    CHECK_EQ(e.name[0], 'n');
    CHECK_EQ(e.held[0], 0);
    fixture_end(&f);
}

TEST(python_detect_never_cuts_a_path_to_name_another_file) {
    Fixture f;
    fixture_begin(&f);
    // pyenv's python for 3.12.1 would be one byte longer than a path may be, and a file is where
    // that path ends when it is cut.
    usize tail = strlen("/versions/3.12.1/bin/python");
    char *pyenv = long_path(&f, f.home, PYTHON_PATH_CAP - tail);
    char *cut = str_cstr(f.a, str_fmt(f.a, "%s/versions/3.12.1/bin/pytho", pyenv));
    CHECK_EQ(strlen(cut), PYTHON_PATH_CAP - 1);
    touch(cut);
    CHECK(os_file_info(cut).exists);
    put(&f, f.root, ".python-version", "3.12.1\n");
    f.q.pyenv_root = pyenv;
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    // The same for a setting.
    f.q.pyenv_root = NULL;
    f.q.setting = str_cstr(f.a, str_fmt(f.a, "%sn", cut));
    python_env_detect(&f.q, &e);
    CHECK(e.bad_setting);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    f.q.setting = cut; // the longest that fits is a path like any other
    python_env_detect(&f.q, &e);
    CHECK(!e.bad_setting);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(cut));
    // Much longer than any path: no answer, and nothing read out of place.
    f.q.setting = long_path(&f, f.home, 3 * PYTHON_PATH_CAP);
    python_env_detect(&f.q, &e);
    CHECK(e.bad_setting);
    f.q.setting = NULL;
    f.q.pyenv_root = long_path(&f, "/nowhere", PYTHON_PATH_CAP + 100);
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    f.q.pyenv_root = long_path(&f, "/nowhere", PYTHON_PATH_CAP - 20);
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    PythonEnv list[4];
    CHECK_EQ(python_env_candidates(&f.q, list, 4), 1);
    fixture_end(&f);
}

TEST(python_detect_names_an_environment_by_its_place_in_the_project) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, "tools/py", "3.11.0");
    // A folder beside the project, with a name as long as the project's.
    venv(&f, f.root, "../projecu/x/shared", "3.8.1");
    PythonEnv e;
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.root, "tools/py"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.name), S("tools/py"));
    f.q.virtual_env =
        str_cstr(f.a, str_fmt(f.a, "%.*su/x/shared", (int)strlen(f.root) - 1, f.root));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.name), S("shared"));
    f.q.trusted = false;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV); // not the project's: used untrusted
    // VIRTUAL_ENV needs no pyvenv.cfg; conda's folder in it says what activating means.
    put(&f, f.home, "conda/bin/python", "#!/bin/sh\n");
    put(&f, f.home, "conda/conda-meta/history", "");
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.home, "conda"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_EQ(e.flavor, PYTHON_CONDA);
    CHECK_EQ(e.version[0], 0);
    fixture_end(&f);
}

TEST(python_detect_untrusted_holds_whatever_is_in_the_project) {
    Fixture f;
    fixture_begin(&f);
    f.q.trusted = false;
    PythonEnv e;
    // A program in the project with no environment around it.
    put(&f, f.root, "tools/python3", "#!/bin/sh\n");
    f.q.setting = "tools/python3";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(f.q.path_python));
    CHECK_STR(str_from_cstr(e.held), S("tools/python3"));
    CHECK(!e.bad_setting);
    f.q.setting = str_cstr(f.a, path_in(&f, f.root, "tools/python3"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S("tools/python3"));
    f.q.setting = NULL;
    // The project's folder is itself the environment.
    put(&f, f.root, "bin/python", "#!/bin/sh\n");
    put(&f, f.root, "pyvenv.cfg", "version = 3.12.4\n");
    f.q.virtual_env = f.root;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S("project"));
    f.q.trusted = true;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.name), S("project"));
    CHECK_STR(str_from_cstr(e.env), str_from_cstr(f.root));
    CHECK_EQ(e.held[0], 0);
    fixture_end(&f);
}

TEST(python_detect_untrusted_names_the_first_that_waits) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    put(&f, f.home, ".pyenv/versions/3.9.18/bin/python", "");
    put(&f, f.root, ".python-version", "3.9.18\n");
    put(&f, f.root, "pyproject.toml", "[tool.poetry]\n");
    put(&f, f.root, "environment.yml", "name: science\n");
    put(&f, f.root, "p", "#!/bin/sh\n");
    f.q.poetry = "/bin/poetry";
    f.q.conda = "/bin/conda";
    f.q.trusted = false;
    PythonEnv e;
    // The folder comes before Poetry, conda and pyenv.
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S(".venv"));
    // The setting before the folder, also with a name of one letter.
    f.q.setting = "p";
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.held), S("p"));
    f.q.setting = NULL;
    // Without the folder: pyenv's, which was found, before those that could not be asked.
    remove_tree(str_cstr(f.a, path_in(&f, f.root, ".venv")));
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.held), S("pyenv"));
    unlink(str_cstr(f.a, path_in(&f, f.root, ".python-version")));
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.held), S("Poetry environment"));
    // Poetry and conda only where the program is there to ask.
    f.q.poetry = NULL;
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.held), S("science"));
    f.q.conda = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.held[0], 0);
    f.q.conda = "/bin/conda";
    put(&f, f.root, "environment.yml", "name: q\n");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.held), S("q"));
    put(&f, f.root, "environment.yml", "channels: []\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.held[0], 0);
    // Trusted, nothing waits.
    f.q.trusted = true;
    f.q.poetry = "/bin/poetry";
    put(&f, f.root, "environment.yml", "name: science\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_EQ(e.held[0], 0);
    fixture_end(&f);
}

TEST(python_detect_with_no_folder_open) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.home, "envs/shared", "3.10.9");
    venv(&f, f.root, ".venv", "3.12.4");
    put(&f, f.root, ".python-version", "3.9.18\n");
    put(&f, f.home, ".pyenv/versions/3.9.18/bin/python", "");
    f.q.no_project = true;
    f.q.trusted = false;
    PythonEnv e;
    // Nothing of a folder is looked at, were one named.
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_EQ(e.held[0], 0);
    // The person's setting is used, by its own name: there is no project for it to be inside.
    const char *roots[] = {NULL, ""};
    for (usize i = 0; i < ARRAY_LEN(roots); i++) {
        f.q.root = roots[i];
        f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
        f.q.virtual_env = NULL;
        python_env_detect(&f.q, &e);
        CHECK_EQ(e.source, PYTHON_FROM_SETTING);
        CHECK_STR(str_from_cstr(e.name), S("shared"));
        CHECK_EQ(e.held[0], 0);
        f.q.setting = f.q.path_python;
        python_env_detect(&f.q, &e);
        CHECK_EQ(e.source, PYTHON_FROM_SETTING);
        CHECK_STR(str_from_cstr(e.name), S("python3"));
        f.q.setting = NULL;
        f.q.virtual_env = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
        python_env_detect(&f.q, &e);
        CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
        CHECK_STR(str_from_cstr(e.name), S("shared"));
    }
    fixture_end(&f);
}

TEST(python_detect_pyenv_takes_the_newest_release_of_a_line) {
    Fixture f;
    fixture_begin(&f);
    const char *const have[] = {"3.8.20",   "3.9.1",      "3.9.18",    "3.10.2",   "3.12",
                                "3.12.1",   "3.13.0",     "3.13.0rc1", "3.13.0a1", "3.13-dev",
                                "3.14.0b2", "3.15.99rc1", "3.15.10",   "3.15.9",   "3.16.1-debug"};
    for (usize i = 0; i < ARRAY_LEN(have); i++)
        put(&f, f.home, str_cstr(f.a, str_fmt(f.a, ".pyenv/versions/%s/bin/python", have[i])), "");
    // What a short name asks for, and what it gets.
    const char *const asked[][2] = {
        {"3.9", "3.9.18"},         // 18 after 1
        {"3.8", "3.8.20"},         //
        {"3.10", "3.10.2"},        // not 3.1 with something after it
        {"3.12", "3.12"},          // the name itself, when pyenv has it
        {"3.13", "3.13.0"},        // the release, not what came before it
        {"3.15", "3.15.10"},       // 10 after 9, and not the candidate of a later one
        {"3.13.0rc1", "3.13.0rc1"} // by its whole name, anything pyenv has
    };
    PythonEnv e;
    for (usize i = 0; i < ARRAY_LEN(asked); i++) {
        put(&f, f.root, ".python-version", asked[i][0]);
        python_env_detect(&f.q, &e);
        CHECK_EQ(e.source, PYTHON_FROM_VERSION_FILE);
        CHECK_STR(str_from_cstr(e.python),
                  str_fmt(f.a, "%s/.pyenv/versions/%s/bin/python", f.home, asked[i][1]));
    }
    // A line with no release at all, and one pyenv does not have: python3.
    const char *const none[] = {"3.14", "3.16", "3.1", "3.7", "3.13.0r", "2"};
    for (usize i = 0; i < ARRAY_LEN(none); i++) {
        put(&f, f.root, ".python-version", none[i]);
        python_env_detect(&f.q, &e);
        CHECK_EQ(e.source, PYTHON_FROM_PATH);
    }
    // Of all of them, the newest release there is.
    put(&f, f.root, ".python-version", "3");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, ".pyenv/versions/3.15.10/bin/python"));
    CHECK_STR(str_from_cstr(e.version), S("3.15.10"));
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.held[0], 0);
    // A name longer than any version is passed over; the longest that is kept is a version.
    char name[80] = "3.9.";
    memset(name + 4, '9', 60);
    put(&f, f.home, str_cstr(f.a, str_fmt(f.a, ".pyenv/versions/%s/bin/python", name)), "");
    put(&f, f.root, ".python-version", "3.9");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python), path_in(&f, f.home, ".pyenv/versions/3.9.18/bin/python"));
    name[63] = 0;
    put(&f, f.home, str_cstr(f.a, str_fmt(f.a, ".pyenv/versions/%s/bin/python", name)), "");
    python_env_detect(&f.q, &e);
    CHECK_STR(str_from_cstr(e.python),
              str_fmt(f.a, "%s/.pyenv/versions/%s/bin/python", f.home, name));
    fixture_end(&f);
}

// A scripted poetry and conda: what was asked, and what to say.
typedef struct Tools {
    Fixture *f;
    const char *poetry_says, *conda_says, *python_says;
    u32 calls;
    char asked[256];
} Tools;

static bool tools_run(void *user, char *const argv[], Arena *arena, Str *out) {
    Tools *t = user;
    t->calls++;
    t->asked[0] = 0;
    for (u32 i = 0; argv[i]; i++) {
        usize n = strlen(t->asked);
        snprintf(t->asked + n, sizeof t->asked - n, "%s%s", i ? " " : "", argv[i]);
    }
    const char *says = !strcmp(argv[0], "/bin/poetry")  ? t->poetry_says
                       : !strcmp(argv[0], "/bin/conda") ? t->conda_says
                                                        : t->python_says;
    if (!says) return false;
    *out = str_dup(arena, str_from_cstr(says));
    return true;
}

TEST(python_detect_asks_poetry_for_its_environment) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.home, "cache/proj-abc-py3.12", "3.12.2");
    put(&f, f.root, "pyproject.toml", "[tool.poetry]\nname = \"proj\"\n");
    Tools t = {.f = &f,
               .poetry_says = str_cstr(f.a, str_fmt(f.a, "%s/cache/proj-abc-py3.12\n", f.home))};
    f.q.poetry = "/bin/poetry";
    f.q.run = tools_run;
    f.q.user = &t;
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_POETRY);
    CHECK_STR(str_from_cstr(e.name), S("proj-abc-py3.12"));
    CHECK_STR(str_from_cstr(e.version), S("3.12.2"));
    CHECK_STR(str_from_cstr(t.asked),
              str_fmt(f.a, "/bin/poetry --directory %s env info -p", f.root));
    // Untrusted it is not asked, and named as what waits.
    t.calls = 0;
    f.q.trusted = false;
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 0);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_STR(str_from_cstr(e.held), S("Poetry environment"));
    f.q.trusted = true;
    // An answer that is not a folder with a python, or no answer, falls through.
    t.poetry_says = "/nowhere\n";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_EQ(e.held[0], 0); // nothing waits for trust in a trusted folder
    t.poetry_says = "relative/path\n";
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    t.poetry_says = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    // Not a Poetry project, no poetry, or no way to ask: not asked.
    t.calls = 0;
    f.q.poetry = NULL;
    python_env_detect(&f.q, &e);
    f.q.poetry = "/bin/poetry";
    f.q.run = NULL;
    python_env_detect(&f.q, &e);
    f.q.run = tools_run;
    put(&f, f.root, "pyproject.toml", "[project]\nname = \"proj\"\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 0);
    unlink(str_cstr(f.a, path_in(&f, f.root, "pyproject.toml")));
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 0);
    // Poetry's folder is taken as it is, with or without a pyvenv.cfg.
    put(&f, f.home, "cache/bare/bin/python", "#!/bin/sh\n");
    put(&f, f.root, "pyproject.toml", "[tool.poetry]\n");
    t.poetry_says = str_cstr(f.a, str_fmt(f.a, "  %s/cache/bare\r\n", f.home));
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 1);
    CHECK_EQ(e.source, PYTHON_FROM_POETRY);
    CHECK_EQ(e.flavor, PYTHON_BARE);
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.home, "cache/bare"));
    // With no folder open there is no project to be Poetry's.
    f.q.no_project = true;
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 1);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    fixture_end(&f);
}

TEST(python_detect_asks_conda_for_the_named_environment) {
    Fixture f;
    fixture_begin(&f);
    put(&f, f.home, "conda/envs/science/bin/python", "");
    put(&f, f.home, "conda/envs/science/conda-meta/history", "");
    put(&f, f.root, "environment.yml", "name: science\n");
    Tools t = {.f = &f,
               .conda_says = str_cstr(
                   f.a, str_fmt(f.a, "{\"envs\": [\"%s/conda\", \"%s/conda/envs/science\"]}",
                                f.home, f.home))};
    f.q.conda = "/bin/conda";
    f.q.run = tools_run;
    f.q.user = &t;
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_CONDA);
    CHECK_EQ(e.flavor, PYTHON_CONDA);
    CHECK_STR(str_from_cstr(e.name), S("science"));
    CHECK_STR(str_from_cstr(e.env), path_in(&f, f.home, "conda/envs/science"));
    CHECK_STR(str_from_cstr(t.asked), S("/bin/conda env list --json"));
    // Poetry is asked first when the project is both.
    venv(&f, f.home, "cache/p", "3.12.2");
    put(&f, f.root, "pyproject.toml", "[tool.poetry]\n");
    f.q.poetry = "/bin/poetry";
    t.poetry_says = str_cstr(f.a, path_in(&f, f.home, "cache/p"));
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_POETRY);
    f.q.poetry = NULL;
    // Untrusted: held by its name, conda not asked.
    t.calls = 0;
    f.q.trusted = false;
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 0);
    CHECK_STR(str_from_cstr(e.held), S("science"));
    f.q.trusted = true;
    // conda does not have it.
    put(&f, f.root, "environment.yml", "name: other\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    // No environment.yml name: conda is not asked.
    t.calls = 0;
    put(&f, f.root, "environment.yml", "channels: []\n");
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 0);
    // What conda lists is a conda environment, whatever is in its folder; a name of one letter
    // is a name.
    put(&f, f.home, "conda/envs/q/bin/python", "");
    put(&f, f.root, "environment.yml", "name: q\n");
    t.conda_says = str_cstr(f.a, str_fmt(f.a, "{\"envs\": [\"%s/conda/envs/q\"]}", f.home));
    python_env_detect(&f.q, &e);
    CHECK_EQ(t.calls, 1);
    CHECK_EQ(e.source, PYTHON_FROM_CONDA);
    CHECK_EQ(e.flavor, PYTHON_CONDA);
    CHECK_STR(str_from_cstr(e.name), S("q"));
    venv(&f, f.home, "conda/envs/q", "3.11.1");
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.flavor, PYTHON_CONDA);
    CHECK_STR(str_from_cstr(e.version), S("3.11.1"));
    // No conda to ask, or no way to ask it.
    t.calls = 0;
    f.q.conda = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    f.q.conda = "/bin/conda";
    f.q.run = NULL;
    python_env_detect(&f.q, &e);
    CHECK_EQ(e.source, PYTHON_FROM_PATH);
    CHECK_EQ(t.calls, 0);
    fixture_end(&f);
}

TEST(python_candidates_lists_each_interpreter_once) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    venv(&f, f.root, "venv", "3.11.2");
    venv(&f, f.home, "envs/shared", "3.10.9");
    put(&f, f.home, ".pyenv/versions/3.9.18/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.12.1/bin/python", "");
    put(&f, f.home, ".pyenv/versions/.hidden/bin/python", "");
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
    PythonEnv list[16];
    u32 n = python_env_candidates(&f.q, list, 16);
    CHECK_EQ(n, 6);
    if (n == 6) {
        CHECK_STR(str_from_cstr(list[0].name), S("shared")); // the detected one first
        CHECK_STR(str_from_cstr(list[1].name), S(".venv"));
        CHECK_STR(str_from_cstr(list[2].name), S("venv"));
        CHECK_STR(str_from_cstr(list[3].name), S("python3"));
        CHECK_STR(str_from_cstr(list[4].name), S("pyenv 3.12.1")); // newest first
        CHECK_STR(str_from_cstr(list[5].name), S("pyenv 3.9.18"));
    }
    // No more than there is room for.
    CHECK_EQ(python_env_candidates(&f.q, list, 2), 2);
    CHECK_EQ(python_env_candidates(&f.q, list, 0), 0);
    // Untrusted, the project's are not offered.
    f.q.trusted = false;
    n = python_env_candidates(&f.q, list, 16);
    CHECK_EQ(n, 4);
    for (u32 i = 0; i < n; i++) CHECK(strncmp(list[i].python, f.root, strlen(f.root)) != 0);
    fixture_end(&f);
}

TEST(python_candidates_come_from_every_source) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    venv(&f, f.home, "envs/shared", "3.10.9");
    venv(&f, f.home, "cache/poetry", "3.11.7");
    put(&f, f.home, "conda/envs/science/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.9.18/bin/python", "");
    put(&f, f.home, ".pyenv/versions/3.8.20/bin/python", "");
    put(&f, f.root, "pyproject.toml", "[tool.poetry]\n");
    put(&f, f.root, "environment.yml", "name: science\n");
    put(&f, f.root, ".python-version", "3.9.18\n");
    Tools t = {.f = &f,
               .poetry_says = str_cstr(f.a, path_in(&f, f.home, "cache/poetry")),
               .conda_says =
                   str_cstr(f.a, str_fmt(f.a, "{\"envs\": [\"%s/conda/envs/science\"]}", f.home))};
    f.q.poetry = "/bin/poetry";
    f.q.conda = "/bin/conda";
    f.q.run = tools_run;
    f.q.user = &t;
    // The setting and VIRTUAL_ENV say the same; the folder is the project's .venv again.
    f.q.setting = str_cstr(f.a, path_in(&f, f.home, "envs/shared"));
    f.q.virtual_env = str_cstr(f.a, path_in(&f, f.root, ".venv"));
    PythonEnv list[16];
    memset(list, 0xff, sizeof list);
    u32 n = python_env_candidates(&f.q, list, 16);
    CHECK_EQ(n, 7);
    if (n == 7) {
        CHECK_EQ(list[0].source, PYTHON_FROM_SETTING);
        CHECK_STR(str_from_cstr(list[0].name), S("shared"));
        CHECK_EQ(list[1].source, PYTHON_FROM_VIRTUAL_ENV);
        CHECK_STR(str_from_cstr(list[1].name), S(".venv"));
        CHECK_EQ(list[2].source, PYTHON_FROM_POETRY);
        CHECK_STR(str_from_cstr(list[2].name), S("poetry"));
        CHECK_EQ(list[3].source, PYTHON_FROM_CONDA);
        CHECK_STR(str_from_cstr(list[3].name), S("science"));
        // The one .python-version names is pyenv's 3.9.18, listed once.
        CHECK_EQ(list[4].source, PYTHON_FROM_VERSION_FILE);
        CHECK_STR(str_from_cstr(list[4].name), S("pyenv"));
        CHECK_STR(str_from_cstr(list[4].version), S("3.9.18"));
        CHECK_EQ(list[5].source, PYTHON_FROM_PATH);
        CHECK_STR(str_from_cstr(list[6].name), S("pyenv 3.8.20"));
        CHECK_EQ(list[6].source, PYTHON_FROM_VERSION_FILE);
        CHECK_EQ(list[6].flavor, PYTHON_BARE);
        CHECK_EQ(list[6].env[0], 0);
        CHECK_EQ(list[6].held[0], 0);
        CHECK(!list[6].bad_setting);
    }
    // Asked again into the list it filled, it answers the same.
    CHECK_EQ(python_env_candidates(&f.q, list, 16), 7);
    CHECK_EQ(python_env_candidates(&f.q, list, 7), 7);
    CHECK_EQ(python_env_candidates(&f.q, list, 6), 6);
    CHECK_STR(str_from_cstr(list[5].name), S("python3"));
    // Untrusted, poetry and conda are not asked, and what the project chooses is not offered.
    t.calls = 0;
    f.q.trusted = false;
    n = python_env_candidates(&f.q, list, 16);
    CHECK_EQ(t.calls, 0);
    CHECK_EQ(n, 4);
    if (n == 4) {
        CHECK_STR(str_from_cstr(list[0].name), S("shared"));
        CHECK_STR(str_from_cstr(list[1].name), S("python3"));
        CHECK_STR(str_from_cstr(list[2].name), S("pyenv 3.9.18"));
        CHECK_STR(str_from_cstr(list[3].name), S("pyenv 3.8.20"));
    }
    fixture_end(&f);
}

TEST(python_candidates_list_pyenv_newest_first) {
    Fixture f;
    fixture_begin(&f);
    // Names in no order at all, some with more than a version to them.
    char longest[64] = "3.11.0-";
    memset(longest + 7, 'x', 48);
    const char *const have[] = {"3.9.18", "3.12.1",         "3.8.20", "3.12",   "3.10.2", "3.9.1",
                                "3.19.0", "pypy3.10-7.3.1", "3.20.0", "system", longest};
    for (usize i = 0; i < ARRAY_LEN(have); i++)
        put(&f, f.home, str_cstr(f.a, str_fmt(f.a, ".pyenv/versions/%s/bin/python", have[i])), "");
    put(&f, f.home, ".pyenv/versions/3.7.1/bin/README", "no python in this one");
    put(&f, f.home, ".pyenv/versions/-3.6/bin/python", "");
    // By number, 3.10 before 3.9; the same numbers with fewer of them after; no number last.
    const char *const order[] = {"pyenv 3.20.0",         "pyenv 3.19.0", "pyenv 3.12.1",
                                 "pyenv 3.12",           NULL,           "pyenv 3.10.2",
                                 "pyenv pypy3.10-7.3.1", "pyenv 3.9.18", "pyenv 3.9.1",
                                 "pyenv 3.8.20",         "pyenv system"};
    PythonEnv list[16];
    u32 n = python_env_candidates(&f.q, list, 16);
    CHECK_EQ(n, 12);
    CHECK_STR(str_from_cstr(list[0].name), S("python3"));
    for (usize i = 0; n == 12 && i < ARRAY_LEN(order); i++)
        if (order[i]) CHECK_STR(str_from_cstr(list[1 + i].name), str_from_cstr(order[i]));
    if (n == 12) {
        // A name too long to show whole is cut to fifty bytes.
        CHECK_STR(str_from_cstr(list[5].name), str_fmt(f.a, "pyenv %.50s", longest));
        CHECK_STR(str_from_cstr(list[5].version), S("3.11.0"));
        CHECK(
            str_ends_with(str_from_cstr(list[5].python), str_fmt(f.a, "/%s/bin/python", longest)));
        CHECK_EQ(list[11].version[0], 0);
    }
    // With no room for all, those that come first on the disk, still newest first.
    n = python_env_candidates(&f.q, list, 4);
    CHECK_EQ(n, 4);
    CHECK_STR(str_from_cstr(list[0].name), S("python3"));
    // Without python3, pyenv's are all there is; with nothing at all, nothing.
    f.q.path_python = NULL;
    memset(list, 0xff, sizeof list);
    n = python_env_candidates(&f.q, list, 16);
    CHECK_EQ(n, 11);
    CHECK_STR(str_from_cstr(list[0].name), S("pyenv 3.20.0"));
    CHECK_STR(str_from_cstr(list[10].name), S("pyenv system"));
    PythonEnv exactly[11];
    CHECK_EQ(python_env_candidates(&f.q, exactly, 11), 11);
    CHECK_STR(str_from_cstr(exactly[10].name), S("pyenv system"));
    f.q.home = NULL;
    CHECK_EQ(python_env_candidates(&f.q, list, 16), 0);
    fixture_end(&f);
}

TEST(python_ask_version_reads_what_python_prints) {
    Fixture f;
    fixture_begin(&f);
    Tools t = {.f = &f, .python_says = "3.12.4 (main, Jun  6 2024, 18:26:44) [Clang 15.0.0]\n"};
    PythonEnv e = {0};
    CHECK(!python_env_ask_version(&e, tools_run, &t)); // no python to ask
    CHECK_EQ(t.calls, 0);
    snprintf(e.python, sizeof e.python, "/bin/python9");
    CHECK(!python_env_ask_version(&e, NULL, NULL));
    CHECK(python_env_ask_version(&e, tools_run, &t));
    CHECK_STR(str_from_cstr(e.version), S("3.12.4"));
    CHECK_STR(str_from_cstr(t.asked), S("/bin/python9 -c import sys; print(sys.version)"));
    t.python_says = "Traceback (most recent call last):\n";
    CHECK(!python_env_ask_version(&e, tools_run, &t));
    CHECK_EQ(e.version[0], 0);
    t.python_says = NULL;
    snprintf(e.version, sizeof e.version, "1.2");
    CHECK(!python_env_ask_version(&e, tools_run, &t));
    CHECK_EQ(e.version[0], 0);
    // A program with a name of one letter is one to ask.
    snprintf(e.python, sizeof e.python, "p");
    t.python_says = "3.9.6\n";
    CHECK(python_env_ask_version(&e, tools_run, &t));
    CHECK_STR(str_from_cstr(e.version), S("3.9.6"));
    // Only the start of what it prints is looked at: sixty-four bytes.
    char says[128];
    memset(says, 'w', sizeof says);
    snprintf(says + 62, sizeof says - 62, "3129");
    t.python_says = says;
    CHECK(python_env_ask_version(&e, tools_run, &t));
    CHECK_STR(str_from_cstr(e.version), S("31"));
    memset(says, 'w', 64);
    snprintf(says + 64, sizeof says - 64, "3.12");
    CHECK(!python_env_ask_version(&e, tools_run, &t));
    CHECK_EQ(e.version[0], 0);
    fixture_end(&f);
}

TEST(python_env_label_says_name_version_and_what_waits) {
    PythonEnv e = {0};
    char label[160];
    snprintf(e.python, sizeof e.python, "p");
    snprintf(e.name, sizeof e.name, "n");
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("n"));
    snprintf(e.version, sizeof e.version, "3");
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("n 3"));
    snprintf(e.held, sizeof e.held, "q");
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("n 3 (q not trusted)"));
    e.version[0] = 0;
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("n (q not trusted)"));
    // With no python its name and version are not said, what waits still is.
    e.python[0] = 0;
    snprintf(e.version, sizeof e.version, "3.1");
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("no python (q not trusted)"));
    e.held[0] = 0;
    python_env_label(&e, label, sizeof label);
    CHECK_STR(str_from_cstr(label), S("no python"));
    // A label that does not fit is cut, terminated, wherever the cut falls.
    snprintf(e.python, sizeof e.python, "/bin/python3");
    snprintf(e.name, sizeof e.name, "python3");
    snprintf(e.version, sizeof e.version, "3.12.4");
    snprintf(e.held, sizeof e.held, ".venv");
    const char *whole = "python3 3.12.4 (.venv not trusted)";
    for (usize cap = 1; cap <= strlen(whole) + 1; cap++) {
        memset(label, 'x', sizeof label);
        python_env_label(&e, label, cap);
        CHECK_EQ(strlen(label), cap - 1);
        CHECK(!strncmp(label, whole, cap - 1));
        CHECK_EQ(label[cap], 'x');
    }
}

TEST(python_run_process_gives_what_a_program_prints) {
    Arena *a = arena_new(0);
    Str out = S("before");
    char *hello[] = {"/bin/sh", "-c", "echo hello", NULL};
    CHECK(python_run_process(NULL, hello, a, &out));
    CHECK_STR(out, S("hello\n"));
    char *quiet[] = {"/bin/sh", "-c", "exit 0", NULL};
    CHECK(python_run_process(NULL, quiet, a, &out));
    CHECK_EQ(out.len, 0);
    // One that fails, one that is not there, one that prints more than an answer is.
    char *fails[] = {"/bin/sh", "-c", "echo hello; exit 1", NULL};
    CHECK(!python_run_process(NULL, fails, a, &out));
    char *missing[] = {"/nowhere/at/all/python", NULL};
    CHECK(!python_run_process(NULL, missing, a, &out));
    char *floods[] = {"/bin/sh", "-c", "head -c 600000 /dev/zero", NULL};
    CHECK(!python_run_process(NULL, floods, a, &out));
    arena_free(a);
}

// What an environment variable held, to put back.
static char *env_keep(const char *name) {
    const char *value = getenv(name);
    return value ? strdup(value) : NULL;
}

static void env_restore(const char *name, char *kept) {
    if (kept)
        setenv(name, kept, 1);
    else
        unsetenv(name);
    free(kept);
}

TEST(python_detect_here_goes_by_this_process_and_asks_the_version) {
    Fixture f;
    fixture_begin(&f);
    char *virtual_env = env_keep("VIRTUAL_ENV"), *home = env_keep("HOME"),
         *pyenv = env_keep("PYENV_ROOT");
    // An environment whose python says a version of its own, to tell when it was asked.
    venv(&f, f.home, "envs/shared", "3.10.9");
    const char *python = str_cstr(f.a, path_in(&f, f.home, "envs/shared/bin/python"));
    put(&f, f.home, "envs/shared/bin/python", "#!/bin/sh\necho '3.7.5 (default, a script)'\n");
    chmod(python, 0755);
    put(&f, f.home, ".pyenv/versions/3.9.18/bin/python", "#!/bin/sh\necho 3.9.18\n");
    chmod(str_cstr(f.a, path_in(&f, f.home, ".pyenv/versions/3.9.18/bin/python")), 0755);
    setenv("VIRTUAL_ENV", str_cstr(f.a, path_in(&f, f.home, "envs/shared")), 1);
    setenv("HOME", f.home, 1);
    unsetenv("PYENV_ROOT");
    PythonEnv e;
    // The version pyvenv.cfg gives is the answer: the python is not run for it.
    memset(&e, 0xff, sizeof e);
    python_env_detect_here(f.root, NULL, true, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.python), str_from_cstr(python));
    CHECK_STR(str_from_cstr(e.version), S("3.10.9"));
    put(&f, f.home, "envs/shared/pyvenv.cfg", "version = 3\n");
    python_env_detect_here(f.root, NULL, true, &e);
    CHECK_STR(str_from_cstr(e.version), S("3"));
    // Without one the python is asked.
    put(&f, f.home, "envs/shared/pyvenv.cfg", "home = /usr/bin\n");
    python_env_detect_here(f.root, NULL, true, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_STR(str_from_cstr(e.version), S("3.7.5"));
    // The setting comes first, and the home is where pyenv is looked for.
    python_env_detect_here(f.root, str_cstr(f.a, path_in(&f, f.home, "envs/shared/")), true, &e);
    CHECK_EQ(e.source, PYTHON_FROM_SETTING);
    CHECK_STR(str_from_cstr(e.version), S("3.7.5"));
    unsetenv("VIRTUAL_ENV");
    put(&f, f.root, ".python-version", "3.9\n");
    python_env_detect_here(f.root, NULL, true, &e);
    CHECK_EQ(e.source, PYTHON_FROM_VERSION_FILE);
    CHECK_STR(str_from_cstr(e.version), S("3.9.18"));
    put(&f, f.home, "elsewhere/versions/3.9.2/bin/python", "#!/bin/sh\necho 3.9.2\n");
    setenv("PYENV_ROOT", str_cstr(f.a, path_in(&f, f.home, "elsewhere")), 1);
    python_env_detect_here(f.root, NULL, true, &e);
    CHECK_STR(str_from_cstr(e.version), S("3.9.2"));
    env_restore("VIRTUAL_ENV", virtual_env);
    env_restore("HOME", home);
    env_restore("PYENV_ROOT", pyenv);
    fixture_end(&f);
}

TEST(python_env_vars_put_the_environment_first) {
    Arena *a = arena_new(0);
    PythonEnv e = {.flavor = PYTHON_VENV};
    snprintf(e.env, sizeof e.env, "/p/.venv");
    char *vars[2];
    CHECK_EQ(python_env_vars(&e, "/usr/bin:/bin", a, vars), 2);
    CHECK_STR(str_from_cstr(vars[0]), S("VIRTUAL_ENV=/p/.venv"));
    CHECK_STR(str_from_cstr(vars[1]), S("PATH=/p/.venv/bin:/usr/bin:/bin"));
    CHECK_EQ(python_env_vars(&e, "", a, vars), 2);
    CHECK_STR(str_from_cstr(vars[1]), S("PATH=/p/.venv/bin"));
    CHECK_EQ(python_env_vars(&e, NULL, a, vars), 2);
    CHECK_STR(str_from_cstr(vars[1]), S("PATH=/p/.venv/bin"));
    CHECK_STR(python_env_shell_prefix(&e, a),
              S("export VIRTUAL_ENV='/p/.venv' PATH='/p/.venv/bin':\"$PATH\"; "));
    e.flavor = PYTHON_CONDA;
    CHECK_EQ(python_env_vars(&e, "/bin", a, vars), 2);
    CHECK_STR(str_from_cstr(vars[0]), S("CONDA_PREFIX=/p/.venv"));
    CHECK_STR(python_env_shell_prefix(&e, a),
              S("export CONDA_PREFIX='/p/.venv' PATH='/p/.venv/bin':\"$PATH\"; "));
    // A quote in the path cannot end the shell's word.
    snprintf(e.env, sizeof e.env, "/p/it's");
    CHECK_STR(python_env_shell_prefix(&e, a),
              S("export CONDA_PREFIX='/p/it'\\''s' PATH='/p/it'\\''s/bin':\"$PATH\"; "));
    // A bare interpreter has nothing to activate.
    e.flavor = PYTHON_BARE;
    CHECK_EQ(python_env_vars(&e, "/bin", a, vars), 0);
    CHECK_EQ(python_env_shell_prefix(&e, a).len, 0);
    e.flavor = PYTHON_VENV;
    e.env[0] = 0;
    CHECK_EQ(python_env_vars(&e, "/bin", a, vars), 0);
    CHECK_EQ(python_env_shell_prefix(&e, a).len, 0);
    arena_free(a);
}

TEST(python_env_has_module_looks_in_site_packages) {
    Fixture f;
    fixture_begin(&f);
    venv(&f, f.root, ".venv", "3.12.4");
    PythonEnv e;
    python_env_detect(&f.q, &e);
    CHECK_EQ(python_env_has_module(&e, "debugpy"), -1); // no lib folder to look in
    put(&f, f.root, ".venv/lib/python3.12/site-packages/pytest/__init__.py", "");
    put(&f, f.root, ".venv/lib/python3.12/site-packages/six.py", "");
    put(&f, f.root, ".venv/lib/other/site-packages/debugpy/__init__.py", "");
    CHECK_EQ(python_env_has_module(&e, "pytest"), 1);
    CHECK_EQ(python_env_has_module(&e, "six"), 1);
    CHECK_EQ(python_env_has_module(&e, "debugpy"), 0);
    CHECK_EQ(python_env_has_module(&e, "__init__"), 0);
    // Only the folders of a python: python3.12, not one whose name merely starts alike.
    put(&f, f.root, ".venv/lib/pytho/site-packages/numpy/__init__.py", "");
    put(&f, f.root, ".venv/lib/pytho/site-packages/attr.py", "");
    CHECK_EQ(python_env_has_module(&e, "numpy"), 0);
    CHECK_EQ(python_env_has_module(&e, "attr"), 0);
    // Any of them will do, and a module is a folder or one file.
    put(&f, f.root, ".venv/lib/python3.11/site-packages/numpy/__init__.py", "");
    CHECK_EQ(python_env_has_module(&e, "numpy"), 1);
    put(&f, f.root, ".venv/lib/python3.12/site-packages/attr", "not a folder, not attr.py");
    CHECK_EQ(python_env_has_module(&e, "attr"), 0);
    PythonEnv bare = {0};
    CHECK_EQ(python_env_has_module(&bare, "pytest"), -1);
    fixture_end(&f);
}

TEST(python_manager_goes_by_the_projects_files) {
    Fixture f;
    fixture_begin(&f);
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_NONE);
    put(&f, f.root, "environment.yml", "name: x\n");
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_CONDA);
    put(&f, f.root, "requirements.txt", "requests\n");
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_PIP);
    put(&f, f.root, "poetry.lock", "");
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_POETRY);
    put(&f, f.root, "uv.lock", "");
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_UV);
    // What pyproject.toml says outright wins over the lock files.
    put(&f, f.root, "pyproject.toml", "[tool.poetry]\n");
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_POETRY);
    fixture_end(&f);
    fixture_begin(&f);
    put(&f, f.root, "pyproject.toml", "[project]\nname = \"x\"\n");
    CHECK_EQ(python_manager_detect(f.root), PYTHON_MANAGER_PIP);
    CHECK_STR(str_from_cstr(python_manager_name(PYTHON_MANAGER_UV)), S("uv"));
    CHECK_STR(str_from_cstr(python_manager_name(PYTHON_MANAGER_POETRY)), S("poetry"));
    CHECK_STR(str_from_cstr(python_manager_name(PYTHON_MANAGER_CONDA)), S("conda"));
    CHECK_STR(str_from_cstr(python_manager_name(PYTHON_MANAGER_PIP)), S("pip"));
    CHECK_STR(str_from_cstr(python_manager_name(PYTHON_MANAGER_NONE)), S(""));
    CHECK_STR(str_from_cstr(python_manager_name((PythonManager)99)), S(""));
    CHECK_STR(str_from_cstr(python_manager_name((PythonManager)(PYTHON_MANAGER_PIP + 1))), S(""));
    fixture_end(&f);
}

// --- the answer as JSON -----------------------------------------------------------------

static Str written(Arena *a, const PythonEnv *e) {
    ByteBuf out = {0};
    JsonWriter w = json_writer(&out);
    python_env_write(&w, e);
    Str text = str_dup(a, (Str){(const char *)out.items, out.len});
    array_free(&out);
    return text;
}

TEST(python_env_json_round_trip) {
    Arena *a = arena_new(0);
    PythonEnv e = {.source = PYTHON_FROM_FOLDER, .flavor = PYTHON_VENV, .bad_setting = true};
    snprintf(e.python, sizeof e.python, "/srv/app/.venv/bin/python");
    snprintf(e.env, sizeof e.env, "/srv/app/.venv");
    snprintf(e.version, sizeof e.version, "3.12.4");
    snprintf(e.name, sizeof e.name, ".venv");
    snprintf(e.held, sizeof e.held, "x \"y\"");
    PythonEnv back;
    CHECK(python_env_read(written(a, &e), &back));
    CHECK(python_env_same(&e, &back));
    CHECK(back.bad_setting);
    // Same notices every member.
    PythonEnv other = e;
    other.version[0] = '4';
    CHECK(!python_env_same(&e, &other));
    other = e, other.held[0] = 0;
    CHECK(!python_env_same(&e, &other));
    other = e, other.name[0] = 'x';
    CHECK(!python_env_same(&e, &other));
    other = e, other.env[1] = 'x';
    CHECK(!python_env_same(&e, &other));
    other = e, other.python[1] = 'x';
    CHECK(!python_env_same(&e, &other));
    other = e, other.flavor = PYTHON_CONDA;
    CHECK(!python_env_same(&e, &other));
    other = e, other.source = PYTHON_FROM_PATH;
    CHECK(!python_env_same(&e, &other));
    other = e, other.bad_setting = false;
    CHECK(!python_env_same(&e, &other));
    arena_free(a);
}

TEST(python_env_json_refuses_what_is_not_an_answer) {
    PythonEnv e;
    CHECK(python_env_read(S("{\"source\": 0, \"flavor\": 0}"), &e));
    CHECK_EQ(e.python[0], 0);
    CHECK(python_env_read(S("{\"source\": 6, \"flavor\": 2, \"python\": \"/a\"}"), &e));
    CHECK_EQ(e.source, PYTHON_FROM_VERSION_FILE);
    CHECK_EQ(e.flavor, PYTHON_CONDA);
    static const char *const bad[] = {
        "",
        "[]",
        "{}",
        "{\"source\": 7, \"flavor\": 0}",
        "{\"source\": -1, \"flavor\": 0}",
        "{\"source\": 0, \"flavor\": 3}",
        "{\"source\": 0, \"flavor\": -1}",
        "{\"source\": 0}",
        "{\"flavor\": 0}",
        "{\"source\": 0, \"flavor\": 0, \"python\": \"bin/python\"}",
        "{\"source\": 0, \"flavor\": 0, \"env\": \"venv\"}",
        "{\"source\": 0, \"flavor\": 0, \"python\": 3}",
        "{\"source\": 0, \"flavor\": 0, \"name\": \"a\\nb\"}",
        "{\"source\": 0, \"flavor\": 0, \"held\": \"a\\u007fb\"}",
        "{\"source\": 0, \"flavor\": 0, \"version\": \"3.12.4.final\"}",
        "{\"source\": 0, \"flavor\": 0, \"version\": \"three\"}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        memset(&e, 0xff, sizeof e);
        CHECK(!python_env_read(str_from_cstr(bad[i]), &e));
        CHECK_EQ(e.python[0], 0);
        CHECK_EQ(e.source, 0);
    }
    // Members that do not fit.
    Arena *a = arena_new(0);
    char *big = arena_alloc_n(a, char, 2000);
    memset(big, 'a', 1999);
    big[1999] = 0;
    CHECK(!python_env_read(str_fmt(a, "{\"source\": 0, \"flavor\": 0, \"python\": \"/%s\"}", big),
                           &e));
    CHECK(!python_env_read(str_fmt(a, "{\"source\": 0, \"flavor\": 0, \"name\": \"%.64s\"}", big),
                           &e));
    CHECK(python_env_read(str_fmt(a, "{\"source\": 0, \"flavor\": 0, \"name\": \"%.63s\"}", big),
                          &e));
    CHECK_EQ(strlen(e.name), 63);
    arena_free(a);
}

TEST(python_env_json_reads_what_is_there_and_leaves_the_rest_empty) {
    PythonEnv e;
    // Members that are absent are empty, whatever the answer held before.
    memset(&e, 0xff, sizeof e);
    CHECK(python_env_read(S("{\"source\": 2, \"flavor\": 1}"), &e));
    CHECK_EQ(e.source, PYTHON_FROM_VIRTUAL_ENV);
    CHECK_EQ(e.flavor, PYTHON_VENV);
    CHECK_EQ(e.python[0], 0);
    CHECK_EQ(e.env[0], 0);
    CHECK_EQ(e.version[0], 0);
    CHECK_EQ(e.name[0], 0);
    CHECK_EQ(e.held[0], 0);
    CHECK(!e.bad_setting);
    CHECK(python_env_read(S("{\"source\": 0, \"flavor\": 0, \"bad_setting\": true}"), &e));
    CHECK(e.bad_setting);
    // Spaces are text; the control characters are not, wherever they stand.
    CHECK(python_env_read(S("{\"source\": 0, \"flavor\": 0, \"name\": \"my env\"}"), &e));
    CHECK_STR(str_from_cstr(e.name), S("my env"));
    CHECK(python_env_read(S("{\"source\": 0, \"flavor\": 0, \"name\": \"~\"}"), &e));
    static const char *const bad[] = {
        "{\"source\": 0, \"flavor\": 0, \"name\": \"\\u0001abc\"}",
        "{\"source\": 0, \"flavor\": 0, \"name\": \"abc\\u001f\"}",
        "{\"source\": 0, \"flavor\": 0, \"name\": \"\\u007f\"}",
        // One byte that is not a path, and one that is not a version.
        "{\"source\": 0, \"flavor\": 0, \"python\": \"p\"}",
        "{\"source\": 0, \"flavor\": 0, \"env\": \"e\"}",
        "{\"source\": 0, \"flavor\": 0, \"version\": \"x\"}",
        "{\"source\": 0, \"flavor\": 0, \"version\": \"3.\"}",
        "{\"source\": 0, \"flavor\": 0, \"version\": \" 3\"}",
    };
    for (usize i = 0; i < ARRAY_LEN(bad); i++) {
        memset(&e, 0xff, sizeof e);
        CHECK(!python_env_read(str_from_cstr(bad[i]), &e));
        CHECK_EQ(e.name[0], 0);
        CHECK_EQ(e.version[0], 0);
    }
    CHECK(python_env_read(S("{\"source\": 0, \"flavor\": 0, \"version\": \"3\"}"), &e));
    CHECK_STR(str_from_cstr(e.version), S("3"));
    CHECK(python_env_read(S("{\"source\": 0, \"flavor\": 0, \"python\": \"/\", \"env\": \"/\"}"),
                          &e));
    // An answer is a line: sixty-four kilobytes are read, one byte more is refused.
    usize most = KB(64);
    char *huge = malloc(most + 1);
    memset(huge, ' ', most + 1);
    const char *start = "{\"source\": 1, \"flavor\": 0, \"python\": \"/bin/python9\"}";
    memcpy(huge, start, strlen(start));
    CHECK(python_env_read((Str){huge, most}, &e));
    CHECK_STR(str_from_cstr(e.python), S("/bin/python9"));
    CHECK(!python_env_read((Str){huge, most + 1}, &e));
    CHECK_EQ(e.python[0], 0);
    CHECK_EQ(e.source, 0);
    free(huge);
}

TEST(python_choice_is_kept_per_project) {
    Fixture f;
    fixture_begin(&f);
    const char *before = getenv("WYE_CONFIG_DIR");
    char *saved = before ? strdup(before) : NULL;
    setenv("WYE_CONFIG_DIR", str_cstr(f.a, path_in(&f, f.home, "config")), 1);
    char got[64] = "before";
    CHECK(!python_choice_get(S("/p/one"), got, sizeof got));
    CHECK_EQ(got[0], 0);
    CHECK(python_choice_set(S("/p/one"), S("/envs/a")));
    CHECK(python_choice_set(S("/p/two"), S(".venv")));
    CHECK(python_choice_get(S("/p/one"), got, sizeof got));
    CHECK_STR(str_from_cstr(got), S("/envs/a"));
    CHECK(python_choice_get(S("/p/two"), got, sizeof got));
    CHECK_STR(str_from_cstr(got), S(".venv"));
    CHECK(!python_choice_get(S("/p"), got, sizeof got));
    // Chosen again: the new one, once.
    python_choice_set(S("/p/one"), S("/envs/b"));
    CHECK(python_choice_get(S("/p/one"), got, sizeof got));
    CHECK_STR(str_from_cstr(got), S("/envs/b"));
    Str json;
    CHECK(os_read_file(f.a, str_cstr(f.a, path_in(&f, f.home, "config/python.json")), &json));
    CHECK_STR(json, S("{\"/p/two\":\".venv\",\"/p/one\":\"/envs/b\"}"));
    // One that does not fit is none.
    char small[7];
    CHECK(!python_choice_get(S("/p/one"), small, sizeof small));
    CHECK_EQ(small[0], 0);
    CHECK(python_choice_get(S("/p/two"), small, sizeof small));
    // Forgotten.
    python_choice_set(S("/p/one"), S(""));
    CHECK(!python_choice_get(S("/p/one"), got, sizeof got));
    CHECK(python_choice_get(S("/p/two"), got, sizeof got));
    // A file that is not a list of choices is none, and is replaced by the next choice.
    CHECK(os_write_file(str_cstr(f.a, path_in(&f, f.home, "config/python.json")), S("[1, 2")));
    CHECK(!python_choice_get(S("/p/two"), got, sizeof got));
    python_choice_set(S("/p/two"), S("x"));
    CHECK(python_choice_get(S("/p/two"), got, sizeof got));
    CHECK(os_write_file(str_cstr(f.a, path_in(&f, f.home, "config/python.json")),
                        S("{\"/p/two\": 7}")));
    CHECK(!python_choice_get(S("/p/two"), got, sizeof got));
    // A path with a NUL in it is not one.
    CHECK(os_write_file(str_cstr(f.a, path_in(&f, f.home, "config/python.json")),
                        S("{\"/p/two\": \"/envs\\u0000/a\"}")));
    snprintf(got, sizeof got, "before");
    CHECK(!python_choice_get(S("/p/two"), got, sizeof got));
    CHECK_EQ(got[0], 0);
    // A choice that cannot be written says so: here the configuration folder is under a file.
    setenv("WYE_CONFIG_DIR", str_cstr(f.a, path_in(&f, f.home, "config/python.json/under")), 1);
    CHECK(!python_choice_set(S("/p/one"), S("/envs/c")));
    CHECK(!python_choice_get(S("/p/one"), got, sizeof got));
    if (saved)
        setenv("WYE_CONFIG_DIR", saved, 1);
    else
        unsetenv("WYE_CONFIG_DIR");
    free(saved);
    fixture_end(&f);
}
