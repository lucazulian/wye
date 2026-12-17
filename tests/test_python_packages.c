// The packages of a Python environment (workspace/python_packages): what pip prints, read,
// and the commands that change an environment.
#include "test.h"

#include "base/arena.h"
#include "workspace/python_packages.h"

#include <string.h>

TEST(pip_list_reads_names_and_versions) {
    Arena *a = arena_new(0);
    PipPackages list = {0};
    CHECK(pip_list_parse(S("[{\"name\": \"requests\", \"version\": \"2.32.3\"},\n"
                           " {\"name\": \"numpy\", \"version\": \"2.1.0rc1\"},\n"
                           " {\"name\": \"sums\", \"version\": \"0.1.0\", "
                           "\"editable_project_location\": \"/home/a/sums\"},\n"
                           " {\"name\": \"zope.interface\", \"version\": \"1!6.4+local.1\"}]\n"),
                         a, &list));
    CHECK_EQ(list.len, 4);
    if (list.len == 4) {
        CHECK_STR(list.items[0].name, S("requests"));
        CHECK_STR(list.items[0].version, S("2.32.3"));
        CHECK_STR(list.items[0].latest, S(""));
        CHECK_STR(list.items[0].location, S(""));
        CHECK_STR(list.items[1].version, S("2.1.0rc1"));
        CHECK_STR(list.items[2].location, S("/home/a/sums"));
        CHECK_STR(list.items[3].name, S("zope.interface"));
        CHECK_STR(list.items[3].version, S("1!6.4+local.1"));
    }
    // Appends.
    CHECK(pip_list_parse(S("[{\"name\": \"six\", \"version\": \"1.16.0\"}]"), a, &list));
    CHECK_EQ(list.len, 5);
    array_free(&list);
    arena_free(a);
}

TEST(pip_list_leaves_out_what_is_not_a_package) {
    Arena *a = arena_new(0);
    PipPackages list = {0};
    CHECK(pip_list_parse(S("[7, \"x\", {}, {\"name\": \"a\"}, {\"version\": \"1\"},"
                           " {\"name\": \"\", \"version\": \"1\"},"
                           " {\"name\": \"-r\", \"version\": \"1\"},"
                           " {\"name\": \"a b\", \"version\": \"1\"},"
                           " {\"name\": \"a;b\", \"version\": \"1\"},"
                           " {\"name\": \"a/b\", \"version\": \"1\"},"
                           " {\"name\": \"ok\", \"version\": \"1 2\"},"
                           " {\"name\": \"ok\", \"version\": \"\"},"
                           " {\"name\": \"ok\", \"version\": \"$(x)\"},"
                           " {\"name\": \"ok\", \"version\": \"-1\"},"
                           " {\"name\": 3, \"version\": \"1\"},"
                           " {\"name\": \"kept_one\", \"version\": \"1\", "
                           "\"editable_project_location\": 9}]"),
                         a, &list));
    CHECK_EQ(list.len, 1);
    if (list.len == 1) {
        CHECK_STR(list.items[0].name, S("kept_one"));
        CHECK_STR(list.items[0].location, S(""));
    }
    array_free(&list);
    list = (PipPackages){0};
    // Not a list at all.
    CHECK(!pip_list_parse(S(""), a, &list));
    CHECK(!pip_list_parse(S("{\"name\": \"a\", \"version\": \"1\"}"), a, &list));
    CHECK(!pip_list_parse(S("WARNING: pip is old\n[]"), a, &list));
    CHECK(!pip_list_parse(S("[{\"name\": \"a\", \"version\": \"1\"}"), a, &list));
    CHECK_EQ(list.len, 0);
    CHECK(pip_list_parse(S("  []\n"), a, &list));
    CHECK_EQ(list.len, 0);
    // Names and versions of the longest length are kept, longer ones are not.
    char name[PIP_NAME_MAX + 2], version[PIP_VERSION_MAX + 2];
    memset(name, 'n', sizeof name);
    memset(version, '1', sizeof version);
    CHECK(pip_list_parse(str_fmt(a, "[{\"name\":\"%.*s\",\"version\":\"%.*s\"}]", PIP_NAME_MAX,
                                 name, PIP_VERSION_MAX, version),
                         a, &list));
    CHECK_EQ(list.len, 1);
    CHECK(pip_list_parse(
        str_fmt(a, "[{\"name\":\"%.*s\",\"version\":\"1\"}]", PIP_NAME_MAX + 1, name), a, &list));
    CHECK(pip_list_parse(
        str_fmt(a, "[{\"name\":\"n\",\"version\":\"%.*s\"}]", PIP_VERSION_MAX + 1, version), a,
        &list));
    CHECK_EQ(list.len, 1);
    array_free(&list);
    arena_free(a);
}

TEST(pip_list_outdated_fills_the_newer_versions) {
    Arena *a = arena_new(0);
    PipPackages list = {0};
    CHECK(pip_list_parse(S("[{\"name\": \"Requests\", \"version\": \"2.31.0\"},"
                           " {\"name\": \"typing_extensions\", \"version\": \"4.9.0\"},"
                           " {\"name\": \"six\", \"version\": \"1.16.0\"},"
                           " {\"name\": \"pip\", \"version\": \"24.0\"}]"),
                         a, &list));
    CHECK_EQ(pip_outdated_count(&list), 0);
    CHECK(pip_list_outdated(
        S("[{\"name\": \"requests\", \"version\": \"2.31.0\", \"latest_version\": \"2.32.3\"},"
          " {\"name\": \"typing-extensions\", \"version\": \"4.9.0\", \"latest_version\": "
          "\"4.12.2\"},"
          " {\"name\": \"six\", \"version\": \"1.16.0\", \"latest_version\": \"1.16.0\"},"
          " {\"name\": \"pip\", \"latest_version\": \"; rm\"},"
          " {\"name\": \"absent\", \"latest_version\": \"9\"}, 4]"),
        a, &list));
    CHECK_STR(list.items[0].latest, S("2.32.3")); // names match whatever their case
    CHECK_STR(list.items[1].latest, S("4.12.2")); // and with - and _ taken for one another
    CHECK_STR(list.items[2].latest, S(""));       // the same version is not newer
    CHECK_STR(list.items[3].latest, S(""));       // a version that is not one
    CHECK_EQ(pip_outdated_count(&list), 2);
    // Text that is not a list leaves what there is.
    CHECK(!pip_list_outdated(S("ERROR: no network"), a, &list));
    CHECK(!pip_list_outdated(S(""), a, &list));
    CHECK_EQ(pip_outdated_count(&list), 2);
    // A name that is only the start of another is not it.
    CHECK(pip_list_outdated(S("[{\"name\": \"si\", \"latest_version\": \"3\"},"
                              " {\"name\": \"sixty\", \"latest_version\": \"3\"}]"),
                            a, &list));
    CHECK_STR(list.items[2].latest, S(""));
    pip_list_sort(&list);
    CHECK_STR(list.items[0].name, S("pip"));
    CHECK_STR(list.items[1].name, S("Requests"));
    CHECK_STR(list.items[2].name, S("six"));
    CHECK_STR(list.items[3].name, S("typing_extensions"));
    array_free(&list);
    PipPackages none = {0};
    pip_list_sort(&none);
    CHECK_EQ(pip_outdated_count(&none), 0);
    arena_free(a);
}

TEST(pip_list_names_match_from_a_to_z_and_limits_hold) {
    Arena *a = arena_new(0);
    PipPackages list = {0};
    char *loc = arena_push(a, 4097, 1);
    memset(loc, 'd', 4097);
    CHECK(pip_list_parse(
        str_fmt(
            a,
            "[{\"name\": \"A\", \"version\": \"1\"}, {\"name\": \"z\", \"version\": \"1\"},"
            " {\"name\": \"q_r.s\", \"version\": \"1\"}, {\"name\": \"t-u\", \"version\": \"1\"},"
            " {\"name\": \"t-u\", \"version\": \"1\"},"
            " {\"name\": \"long\", \"version\": \"1\", \"editable_project_location\": \"%.*s\"},"
            " {\"name\": \"longer\", \"version\": \"1\", \"editable_project_location\": \"%.*s\"},"
            " {\"name\": \"nul\", \"version\": \"1\", \"editable_project_location\": "
            "\"a\\u0000b\"}, {\"name\": \"a$\", \"version\": \"1\"},"
            " {\"name\": \"ok\", \"version\": \"1$\"}, {\"name\": \"ok\", \"version\": \"+1\"}]",
            4096, loc, 4097, loc),
        a, &list));
    CHECK_EQ(list.len, 8);
    CHECK_EQ(list.items[5].location.len, 4096);
    CHECK_EQ(list.items[6].location.len, 0);
    CHECK_EQ(list.items[7].location.len, 0);
    CHECK(pip_list_outdated(S("[{\"name\": \"a\", \"latest_version\": \"2\"},"
                              " {\"name\": \"Z\", \"latest_version\": \"3\"},"
                              " {\"name\": \"q-r-s\", \"latest_version\": \"4\"},"
                              " {\"name\": \"T_u\", \"latest_version\": \"5\"}]"),
                            a, &list));
    CHECK_STR(list.items[0].latest, S("2"));
    CHECK_STR(list.items[1].latest, S("3"));
    CHECK_STR(list.items[2].latest, S("4"));
    CHECK_STR(list.items[3].latest, S("5"));
    CHECK_STR(list.items[4].latest, S("5")); // listed twice, told twice
    CHECK_EQ(pip_outdated_count(&list), 5);
    CHECK(pip_list_outdated(S("[{\"name\": \"t.u\", \"latest_version\": \"6\"}]"), a, &list));
    CHECK_STR(list.items[3].latest, S("6"));
    array_free(&list);

    // Capital letters on either side, to the last of them; every mark a version may hold.
    CHECK(pip_list_parse(S("[{\"name\": \"QZ\", \"version\": \"1_0\"},"
                           " {\"name\": \"ya\", \"version\": \"1-0\"},"
                           " {\"name\": \"plus\", \"version\": \"1+local\"},"
                           " {\"name\": \"epoch\", \"version\": \"1!2.0\"}]"),
                         a, &list));
    CHECK_EQ(list.len, 4);
    CHECK(pip_list_outdated(S("[{\"name\": \"qz\", \"latest_version\": \"2\"},"
                              " {\"name\": \"YA\", \"latest_version\": \"3\"}]"),
                            a, &list));
    CHECK_STR(list.items[0].latest, S("2"));
    CHECK_STR(list.items[1].latest, S("3"));
    array_free(&list);

    // A list of exactly sixteen megabytes is read; one byte more is not.
    usize big = MB(16);
    char *text = malloc(big + 1);
    memset(text, ' ', big + 1);
    text[0] = '[';
    text[big - 1] = ']';
    CHECK(pip_list_parse((Str){text, big}, a, &list));
    text[big - 1] = ' ';
    text[big] = ']';
    CHECK(!pip_list_parse((Str){text, big + 1}, a, &list));
    CHECK_EQ(list.len, 0);
    free(text);
    array_free(&list);
    arena_free(a);
}

TEST(pip_list_sort_orders_names_as_people_read_them) {
    Arena *a = arena_new(0);
    PipPackages list = {0};
    CHECK(pip_list_parse(S("[{\"name\": \"b\", \"version\": \"1\"},"
                           " {\"name\": \"a.b\", \"version\": \"1\"},"
                           " {\"name\": \"A\", \"version\": \"1\"},"
                           " {\"name\": \"a-b\", \"version\": \"1\"},"
                           " {\"name\": \"a\", \"version\": \"1\"},"
                           " {\"name\": \"ab\", \"version\": \"1\"},"
                           " {\"name\": \"a_b\", \"version\": \"1\"}]"),
                         a, &list));
    pip_list_sort(&list);
    static const char *const want[] = {"A", "a", "a-b", "a.b", "a_b", "ab", "b"};
    for (usize i = 0; i < ARRAY_LEN(want) && i < list.len; i++)
        CHECK_STR(list.items[i].name, str_from_cstr(want[i]));
    array_free(&list);
    arena_free(a);
}

TEST(pip_list_split_separates_the_two_lists) {
    Str installed, outdated;
    pip_list_split(S("[{\"name\":\"a\"}]\n\n--outdated--\n[{\"name\":\"b\"}]\n"), &installed,
                   &outdated);
    CHECK_STR(installed, S("[{\"name\":\"a\"}]"));
    CHECK_STR(outdated, S("[{\"name\":\"b\"}]"));
    pip_list_split(S("[]\n--outdated--\n"), &installed, &outdated);
    CHECK_STR(installed, S("[]"));
    CHECK_STR(outdated, S(""));
    pip_list_split(S(" [1] "), &installed, &outdated);
    CHECK_STR(installed, S("[1]"));
    CHECK_STR(outdated, S(""));
    pip_list_split(S(""), &installed, &outdated);
    CHECK_EQ(installed.len + outdated.len, 0);
}

TEST(pip_requirement_is_names_with_extras_and_versions) {
    static const char *const good[] = {"requests",       "requests[socks]>=2.0,<3",
                                       "numpy==2.1.0",   " pandas  ",
                                       "a b c",          "pkg~=1.4.2",
                                       "x!=1.0",         "Django>=4.2.*",
                                       "zope.interface", "a_b-c",
                                       "pkg==1.0+local"};
    static const char *const bad[] = {"",
                                      " ",
                                      "-r requirements.txt",
                                      "--index-url=x",
                                      "pkg -e .",
                                      "./local",
                                      "/abs/path",
                                      "git+https://x/y",
                                      "a;b",
                                      "a|b",
                                      "a&b",
                                      "a$(b)",
                                      "a`b`",
                                      "a\"b",
                                      "a'b",
                                      "a\\b",
                                      "a\nb",
                                      "a\tb",
                                      "pkg @ file:///x",
                                      "a>b{c}",
                                      "a(b)",
                                      "a#b",
                                      ".hidden",
                                      "[extra]"};
    for (usize i = 0; i < ARRAY_LEN(good); i++) CHECK(pip_requirement_ok(str_from_cstr(good[i])));
    for (usize i = 0; i < ARRAY_LEN(bad); i++) CHECK(!pip_requirement_ok(str_from_cstr(bad[i])));
    char big[1100];
    memset(big, 'a', sizeof big);
    // A NUL byte is no character of a requirement, wherever it is.
    CHECK(!pip_requirement_ok((Str){"a\0b", 3}));
    CHECK(!pip_requirement_ok((Str){"ab\0", 3}));
    CHECK(pip_requirement_ok((Str){big, 1000}));
    CHECK(!pip_requirement_ok((Str){big, 1001}));
    CHECK(pip_name_ok(S("a")));
    CHECK(pip_name_ok(S("Zope.Interface_2-x")));
    CHECK(!pip_name_ok(S("")));
    CHECK(!pip_name_ok(S("a[b]")));
    CHECK(!pip_name_ok(S("a>=1")));
    CHECK(!pip_name_ok(S("_a")));
    CHECK(!pip_name_ok(S(".a")));
    CHECK(!pip_name_ok(S("a+b")));
    CHECK(pip_name_ok((Str){big, PIP_NAME_MAX}));
    CHECK(!pip_name_ok((Str){big, PIP_NAME_MAX + 1}));
}

TEST(python_commands_for_environments_and_packages) {
    Arena *a = arena_new(0);
    const char *py = "/my proj/.venv/bin/python", *why = NULL;
    CHECK_STR(python_cmd_create_env(a, "/usr/bin/python3", false),
              S("/usr/bin/python3 -m venv .venv"));
    CHECK_STR(python_cmd_create_env(a, "/opt/my py/python3", false),
              S("'/opt/my py/python3' -m venv .venv"));
    CHECK_STR(python_cmd_create_env(a, "/usr/bin/python3", true), S("uv venv"));
    CHECK_STR(python_cmd_create_env(a, "", true), S("uv venv"));
    CHECK_STR(python_cmd_create_env(a, "", false), S(""));
    CHECK_STR(python_cmd_create_env(a, NULL, false), S(""));

    CHECK_STR(python_cmd_install_deps(a, py, PYTHON_MANAGER_UV, true, &why), S("uv sync"));
    CHECK_STR(python_cmd_install_deps(a, py, PYTHON_MANAGER_POETRY, true, &why),
              S("poetry install"));
    CHECK_STR(python_cmd_install_deps(a, py, PYTHON_MANAGER_CONDA, false, &why),
              S("conda env update --file environment.yml"));
    CHECK_STR(python_cmd_install_deps(a, py, PYTHON_MANAGER_PIP, true, &why),
              S("'/my proj/.venv/bin/python' -m pip install -r requirements.txt"));
    CHECK_STR(python_cmd_install_deps(a, py, PYTHON_MANAGER_PIP, false, &why),
              S("'/my proj/.venv/bin/python' -m pip install -e ."));
    CHECK_STR(str_from_cstr(why), S(""));
    CHECK_STR(python_cmd_install_deps(a, py, PYTHON_MANAGER_NONE, true, &why), S(""));
    CHECK_STR(str_from_cstr(why),
              S("the project has no pyproject.toml, requirements.txt or environment.yml"));
    CHECK_STR(python_cmd_install_deps(a, "", PYTHON_MANAGER_PIP, true, &why), S(""));
    CHECK_STR(str_from_cstr(why), S("there is no Python to install with"));
    CHECK_STR(python_cmd_install_deps(a, NULL, PYTHON_MANAGER_PIP, true, &why), S(""));
    // The managers that are programs of their own need no Python here.
    CHECK_STR(python_cmd_install_deps(a, "", PYTHON_MANAGER_UV, true, &why), S("uv sync"));
    CHECK_STR(str_from_cstr(why), S(""));

    CHECK_STR(python_cmd_install(a, py, false, S(" requests[socks]>=2  numpy ")),
              S("'/my proj/.venv/bin/python' -m pip install 'requests[socks]>=2' numpy"));
    CHECK_STR(python_cmd_install(a, py, true, S("numpy==2.1.0")),
              S("uv pip install --python '/my proj/.venv/bin/python' numpy==2.1.0"));
    CHECK_STR(python_cmd_install(a, py, false, S("-r x")), S(""));
    CHECK_STR(python_cmd_install(a, "", false, S("numpy")), S(""));
    CHECK_STR(python_cmd_install(a, NULL, true, S("numpy")), S(""));
    CHECK_STR(python_cmd_upgrade(a, py, false, S("numpy")),
              S("'/my proj/.venv/bin/python' -m pip install --upgrade numpy"));
    CHECK_STR(python_cmd_upgrade(a, py, true, S("numpy")),
              S("uv pip install --upgrade --python '/my proj/.venv/bin/python' numpy"));
    CHECK_STR(python_cmd_upgrade(a, py, false, S("numpy>=2")), S(""));
    CHECK_STR(python_cmd_upgrade(a, "", false, S("numpy")), S(""));
    CHECK_STR(python_cmd_uninstall(a, py, false, S("numpy")),
              S("'/my proj/.venv/bin/python' -m pip uninstall -y numpy"));
    CHECK_STR(python_cmd_uninstall(a, py, true, S("numpy")),
              S("uv pip uninstall --python '/my proj/.venv/bin/python' numpy"));
    CHECK_STR(python_cmd_uninstall(a, py, false, S("a b")), S(""));
    CHECK_STR(python_cmd_uninstall(a, NULL, false, S("numpy")), S(""));
    CHECK_STR(python_cmd_list(a, "/usr/bin/python3"),
              S("/usr/bin/python3 -m pip list --format=json --disable-pip-version-check && echo "
                "&& echo --outdated-- && /usr/bin/python3 -m pip list --outdated --format=json "
                "--disable-pip-version-check"));
    CHECK_STR(python_cmd_list(a, ""), S(""));
    CHECK_STR(python_cmd_list(a, NULL), S(""));
    arena_free(a);
}
