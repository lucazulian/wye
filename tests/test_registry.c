// Versions, the index of a registry, the extensions turned off, and installing from an archive.
#include "test.h"

#include "base/sha256.h"
#include "ext/registry.h"
#include "platform/os.h"
#include "platform/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

TEST(registry_versions) {
    static const struct {
        const char *a, *b;
        int want;
    } k_cases[] = {
        {"1.0.0", "1.0.0", 0},
        {"1.0", "1.0.0", 0},
        {"v1.2.3", "1.2.3", 0},
        {"1.2.3+build.5", "1.2.3", 0},
        {"1.2.3", "1.2.4", -1},
        {"1.10.0", "1.9.9", 1},
        {"2.0.0", "10.0.0", -1},
        {"1.0.0-rc.1", "1.0.0", -1},
        {"1.0.0", "1.0.0-rc.1", 1},
        {"1.0.0-alpha", "1.0.0-beta", -1},
        {"1.0.0-rc.2", "1.0.0-rc.10", -1},
        {"1.0.0-1", "1.0.0-alpha", -1},
        {"1.0.0-alpha", "1.0.0-alpha.1", -1},
        {"1.2.3.4", "1.2.3", 1},
        {"bad", "0.0.1", -1},
        {"0.0.1", "bad", 1},
        {"abc", "abd", -1},
        {"1.0.0-a.b", "1.0.0-a.b", 0},
        {"1.0.0-b", "1.0.0-a", 1},
    };
    for (usize i = 0; i < ARRAY_LEN(k_cases); i++) {
        int got = ext_version_compare(str_from_cstr(k_cases[i].a), str_from_cstr(k_cases[i].b));
        if (got != k_cases[i].want)
            test_fail(__FILE__, __LINE__, "%s vs %s: %d", k_cases[i].a, k_cases[i].b, got);
    }
    static const char *const k_bad[] = {"",    "v",    "1.",      ".1",         "1..2", "1.2.3.4.5",
                                        "1.x", "1.0-", "1.0-a_b", "1234567890", "-1"};
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++)
        if (ext_version_valid(str_from_cstr(k_bad[i])))
            test_fail(__FILE__, __LINE__, "\"%s\" taken", k_bad[i]);
    CHECK(ext_version_valid(S("0.1.0-beta.2+x")));
    CHECK(ext_version_valid(S("123456789.0")));
}

#define SHA "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"

TEST(registry_index) {
    Arena *a = arena_new(0);
    RegistryEntry *e;
    u32 n;
    char error[200];
    CHECK(!ext_registry_parse(S("[]"), a, &e, &n, error, sizeof error));
    CHECK(!ext_registry_parse(S("not json"), a, &e, &n, error, sizeof error));
    CHECK(ext_registry_parse(
        S("{\"extensions\":["
          "{\"id\":\"zeta\",\"version\":\"1.0.0\",\"archive\":\"z.tar.gz\",\"sha256\":\"" SHA "\"},"
          "{\"id\":\"quill\",\"name\":\"Quill\",\"version\":\"0.1.0\",\"description\":\"Q\","
          "\"archive\":\"q1.tar.gz\",\"sha256\":\"" SHA "\",\"native\":true},"
          "{\"id\":\"quill\",\"version\":\"0.2.0\",\"archive\":\"q2.tar.gz\",\"sha256\":\"" SHA
          "\"},"
          "{\"id\":\"quill\",\"version\":\"0.1.5\",\"archive\":\"q3.tar.gz\",\"sha256\":\"" SHA
          "\"},"
          "{\"id\":\"Bad Id\",\"version\":\"1.0\",\"archive\":\"x\",\"sha256\":\"" SHA "\"},"
          "{\"id\":\"nover\",\"version\":\"x\",\"archive\":\"x\",\"sha256\":\"" SHA "\"},"
          "{\"id\":\"nosha\",\"version\":\"1.0\",\"archive\":\"x\",\"sha256\":\"ABC\"},"
          "{\"id\":\"noarchive\",\"version\":\"1.0\",\"sha256\":\"" SHA "\"},"
          "{\"id\":\"twolines\",\"version\":\"1.0\",\"archive\":\"a\\nb\",\"sha256\":\"" SHA "\"},"
          "7]}"),
        a, &e, &n, error, sizeof error));
    CHECK_EQ(n, 2);
    CHECK_STR(e[0].id, S("quill"));
    CHECK_STR(e[0].version, S("0.2.0"));
    CHECK_STR(e[0].archive, S("q2.tar.gz"));
    CHECK_STR(e[1].id, S("zeta"));
    CHECK_STR(e[1].name, S("zeta")); // no name: its id
    // Archives: beside the index, or where they say, never over http or through "..".
    CHECK_STR(ext_registry_resolve(a, S("https://h.org/r/index.json"), S("q.tar.gz")),
              S("https://h.org/r/q.tar.gz"));
    CHECK_STR(ext_registry_resolve(a, S("/srv/r/index.json"), S("sub/q.tar.gz")),
              S("/srv/r/sub/q.tar.gz"));
    CHECK_STR(ext_registry_resolve(a, S("index.json"), S("q.tar.gz")), S("q.tar.gz"));
    CHECK_STR(ext_registry_resolve(a, S("/r/i.json"), S("https://cdn.org/q.tar.gz")),
              S("https://cdn.org/q.tar.gz"));
    CHECK_STR(ext_registry_resolve(a, S("/r/i.json"), S("file:///x/q.tar.gz")),
              S("file:///x/q.tar.gz"));
    CHECK_STR(ext_registry_resolve(a, S("/r/i.json"), S("/x/q.tar.gz")), S("/x/q.tar.gz"));
    CHECK_EQ(ext_registry_resolve(a, S("/r/i.json"), S("http://h/q.tar.gz")).len, 0);
    CHECK_EQ(ext_registry_resolve(a, S("/r/i.json"), S("ftp://h/q.tar.gz")).len, 0);
    CHECK_EQ(ext_registry_resolve(a, S("/r/i.json"), S("../q.tar.gz")).len, 0);
    CHECK_EQ(ext_registry_resolve(a, S("/r/i.json"), S("/x/../q.tar.gz")).len, 0);
    CHECK_EQ(ext_registry_resolve(a, S("/r/i.json"), S("")).len, 0);
    arena_free(a);
}

TEST(registry_disabled) {
    Arena *a = arena_new(0);
    Str *ids;
    CHECK_EQ(ext_disabled_parse(S("{\"disabled\":[\"quill\",\"Bad Id\",3,\"zeta\",\"quill\"]}"), a,
                                &ids),
             2);
    CHECK_STR(ids[0], S("quill"));
    CHECK_STR(ids[1], S("zeta"));
    Str text = ext_disabled_write(a, ids, 2);
    Str *again;
    CHECK_EQ(ext_disabled_parse(text, a, &again), 2);
    CHECK_STR(again[1], S("zeta"));
    CHECK_EQ(ext_disabled_parse(S("garbage"), a, &ids), 0);
    CHECK_EQ(ext_disabled_parse(S("{\"disabled\":{}}"), a, &ids), 0);
    arena_free(a);
}

static bool run_tar(char *const argv[]) {
    Process *p = process_start(argv, NULL, NULL, NULL, NULL);
    if (!p) return false;
    ByteBuf out = {0};
    while (channel_receive(process_channel(p), &out)) os_sleep_ms(1);
    array_free(&out);
    return process_stop(p, 5000) == 0;
}

static Str digest_of(Arena *a, const char *path) {
    Str data;
    if (!os_read_file(a, path, &data)) return S("");
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, data.ptr, data.len);
    char hex[65];
    sha256_finish(&s, hex);
    return str_dup(a, str_from_cstr(hex));
}

// The example extension, packed as a registry would serve it, fetched and unpacked; a wrong
// digest, a wrong version and a link inside the archive are each refused.
TEST(registry_fetch_and_unpack) {
    Arena *a = arena_new(0);
    char tmp[] = "/tmp/wye-registry-test-XXXXXX";
    CHECK(test_temp_dir(tmp) != NULL);
    char *example = str_cstr(a, str_fmt(a, "%s/extensions", WYE_SOURCE_DIR));
    char *archive = str_cstr(a, str_fmt(a, "%s/example.tar.gz", tmp));
    char *argv[] = {"tar", "-czf", archive, "-C", example, "example", NULL};
    CHECK(run_tar(argv));
    Str sha = digest_of(a, archive);
    CHECK_EQ(sha.len, 64);
    char error[300], unpacked[4096], folder[4096];
    char *copy = str_cstr(a, str_fmt(a, "%s/fetched.tar.gz", tmp));
    CHECK(ext_registry_fetch(str_cstr(a, str_fmt(a, "file://%s", archive)), copy, MB(8), error,
                             sizeof error));
    CHECK(!ext_registry_fetch(archive, copy, 10, error, sizeof error)); // too large
    CHECK(!ext_registry_fetch("http://example.invalid/x", copy, MB(8), error, sizeof error));
    CHECK(!ext_registry_fetch("/no/such/file", copy, MB(8), error, sizeof error));
    CHECK(ext_registry_unpack(copy, sha, S("example"), S("1.0.0"), tmp, unpacked, sizeof unpacked,
                              folder, sizeof folder, error, sizeof error));
    CHECK(str_ends_with(str_from_cstr(folder), S("/example")));
    CHECK(os_file_info(str_cstr(a, str_fmt(a, "%s/example.wasm", folder))).exists);
    ext_registry_remove_tree(unpacked);
    CHECK(!os_file_info(unpacked).exists);
    // The index promised another version, or another digest.
    CHECK(!ext_registry_unpack(copy, sha, S("example"), S("1.0.1"), tmp, unpacked, sizeof unpacked,
                               folder, sizeof folder, error, sizeof error));
    CHECK(str_find(str_from_cstr(error), S("not example 1.0.1")) != STR_NPOS);
    ext_registry_remove_tree(unpacked);
    CHECK(!ext_registry_unpack(copy, S(SHA), S("example"), S("1.0.0"), tmp, unpacked,
                               sizeof unpacked, folder, sizeof folder, error, sizeof error));
    CHECK(!unpacked[0]);
    // A link inside: refused before anything is unpacked.
    char *linked = str_cstr(a, str_fmt(a, "%s/linked", tmp));
    os_make_dir(linked);
    os_write_file(str_cstr(a, str_fmt(a, "%s/extension.json", linked)), S("{}"));
    CHECK(symlink("/etc/passwd", str_cstr(a, str_fmt(a, "%s/passwd", linked))) == 0);
    char *bad = str_cstr(a, str_fmt(a, "%s/bad.tar.gz", tmp));
    char *argv2[] = {"tar", "-czf", bad, "-C", tmp, "linked", NULL};
    CHECK(run_tar(argv2));
    CHECK(!ext_registry_unpack(bad, digest_of(a, bad), S("linked"), S("1.0.0"), tmp, unpacked,
                               sizeof unpacked, folder, sizeof folder, error, sizeof error));
    CHECK(str_find(str_from_cstr(error), S("link")) != STR_NPOS);
    // Not an archive at all.
    char *junk = str_cstr(a, str_fmt(a, "%s/junk.tar.gz", tmp));
    os_write_file(junk, S("junk"));
    CHECK(!ext_registry_unpack(junk, digest_of(a, junk), S("x"), S("1.0.0"), tmp, unpacked,
                               sizeof unpacked, folder, sizeof folder, error, sizeof error));
    ext_registry_remove_tree(tmp);
    CHECK(!os_file_info(tmp).exists);
    arena_free(a);
}
