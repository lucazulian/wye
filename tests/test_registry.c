// Versions, the index of a registry, the extensions turned off, and installing from an archive.
#include "test.h"

#include "base/sha256.h"
#include "ext/registry.h"
#include "base/ed25519.h"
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

static const RegistryHost k_host = {.api = 2, .wye = {"0.9.5", 5}, .platform = "linux-x86_64"};

TEST(registry_index) {
    Arena *a = arena_new(0);
    Registry r;
    char error[200];
    CHECK(!ext_registry_parse(S("[]"), &k_host, a, &r, error, sizeof error));
    CHECK(!ext_registry_parse(S("not json"), &k_host, a, &r, error, sizeof error));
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
        &k_host, a, &r, error, sizeof error));
    CHECK_EQ(r.count, 2);
    CHECK_EQ(r.serial, 0);
    CHECK_EQ(r.revoked_count, 0);
    const RegistryEntry *e = r.entries;
    CHECK_STR(e[0].id, S("quill"));
    CHECK_STR(e[0].version, S("0.2.0"));
    CHECK_STR(e[0].archive, S("q2.tar.gz"));
    CHECK_EQ(e[0].api, 1);
    CHECK(!e[0].native && !e[0].wye.len && !e[0].repository.len && !e[0].license.len);
    CHECK_EQ(e[0].permissions.exec_count + e[0].permissions.net_count, 0);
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

// An index of version 2 (tests/data/registry/index-v2.json): of each extension, the highest
// version this Wye can install. The file lists, beside the versions that can be offered, one
// of each kind that cannot: a later API, a later Wye, a "wye" that is no version, an API that
// is no API, permissions no manifest may have, a revoked one, one for another platform.
TEST(registry_index_version_2) {
    Arena *a = arena_new(0);
    Registry r;
    char error[200];
    Str index;
    CHECK(os_read_file(a, WYE_SOURCE_DIR "/tests/data/registry/index-v2.json", &index));
    CHECK(ext_registry_parse(index, &k_host, a, &r, error, sizeof error));
    CHECK_EQ(r.serial, 12);
    CHECK_EQ(r.count, 3);
    if (r.count == 3) {
        const RegistryEntry *both = &r.entries[0], *quill = &r.entries[1], *tidy = &r.entries[2];
        CHECK_STR(both->id, S("both"));
        CHECK_STR(both->version, S("2.0.0"));
        CHECK_STR(both->archive, S("b2"));
        CHECK_STR(quill->version, S("0.3.0"));
        CHECK_STR(quill->archive, S("quill-linux.tar.gz"));
        CHECK(quill->native);
        CHECK_STR(quill->repository, S("")); // not https: not shown
        CHECK_STR(tidy->name, S("Tidy"));
        CHECK_STR(tidy->version, S("1.2.0"));
        CHECK_STR(tidy->archive, S("tidy-1.2.0.tar.gz"));
        CHECK_EQ(tidy->api, 2);
        CHECK_STR(tidy->wye, S("0.9.0"));
        CHECK_STR(tidy->repository, S("https://example.com/someone/wye-tidy"));
        CHECK_STR(tidy->license, S("MIT"));
        CHECK_STR(ext_permissions_text(a, &tidy->permissions),
                  S("run clang-format; reach a.org; run the action save"));
    }
    CHECK_EQ(r.revoked_count, 2);
    CHECK_STR(ext_registry_revoked(&r, S("tidy"), S("1.4.0")), S("It sent files away."));
    CHECK_STR(ext_registry_revoked(&r, S("tidy"), S("0.5.0")), S("It sent files away."));
    CHECK_STR(ext_registry_revoked(&r, S("tidy"), S("1.2.0")), S(""));
    CHECK_STR(ext_registry_revoked(&r, S("quill"), S("1.4.0")), S(""));
    CHECK_STR(ext_registry_revoked(&r, S("gone"), S("1.0.0")), S("no reason given"));

    // Another reader: an older Wye with the first API, on a Mac.
    RegistryHost old = {.api = 1, .wye = S("0.8.0"), .platform = "macos-arm64"};
    CHECK(ext_registry_parse(index, &old, a, &r, error, sizeof error));
    CHECK_EQ(r.count, 3);
    if (r.count == 3) {
        CHECK_STR(r.entries[1].archive, S("quill-mac.tar.gz"));
        CHECK_STR(r.entries[2].version, S("1.3.0"));
        CHECK_STR(r.entries[2].archive, S("m"));
    }
    // A platform nothing is published for.
    RegistryHost other = {.api = 2, .wye = S("0.9.5"), .platform = "other"};
    CHECK(ext_registry_parse(index, &other, a, &r, error, sizeof error));
    CHECK_EQ(r.count, 2);

    // The boundary of "wye": this very version runs it, and the next does not.
    Str edge = S("{\"extensions\":[{\"id\":\"edge\",\"versions\":[{\"version\":\"1.0.0\","
                 "\"archive\":\"x\",\"wye\":\"0.9.5\",\"api\":2,\"sha256\":\"" SHA "\"}]}]}");
    CHECK(ext_registry_parse(edge, &k_host, a, &r, error, sizeof error));
    CHECK_EQ(r.count, 1);
    arena_free(a);
}

TEST(registry_index_version_and_serial) {
    Arena *a = arena_new(0);
    Registry r;
    char error[200];
    CHECK(ext_registry_parse(S("{\"version\":1,\"extensions\":[]}"), &k_host, a, &r, error,
                             sizeof error));
    CHECK(ext_registry_parse(S("{\"version\":2,\"extensions\":[]}"), &k_host, a, &r, error,
                             sizeof error));
    error[0] = 0;
    CHECK(!ext_registry_parse(S("{\"version\":3,\"extensions\":[]}"), &k_host, a, &r, error,
                              sizeof error));
    CHECK(strstr(error, "version") != NULL);
    CHECK(!ext_registry_parse(S("{\"version\":0,\"extensions\":[]}"), &k_host, a, &r, error,
                              sizeof error));
    CHECK(!ext_registry_parse(S("{\"version\":\"2\",\"extensions\":[]}"), &k_host, a, &r, error,
                              sizeof error));
    static const char *const k_bad[] = {"-1", "1.5", "\"7\"", "1e300", "null", "9007199254740994"};
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++) {
        Str text = str_fmt(a, "{\"serial\":%s,\"extensions\":[]}", k_bad[i]);
        error[0] = 0;
        if (ext_registry_parse(text, &k_host, a, &r, error, sizeof error))
            test_fail(__FILE__, __LINE__, "serial %s taken", k_bad[i]);
        CHECK(strstr(error, "serial") != NULL);
    }
    CHECK(ext_registry_parse(S("{\"serial\":9007199254740992,\"extensions\":[]}"), &k_host, a, &r,
                             error, sizeof error));
    CHECK(r.serial == 9007199254740992ull);
    CHECK(ext_registry_parse(S("{\"serial\":0,\"extensions\":[]}"), &k_host, a, &r, error,
                             sizeof error));
    CHECK_EQ(r.serial, 0);
    arena_free(a);
}

// RFC 8032's TEST 1 and TEST 2 keys: published, so not secrets.
static const u8 k_seed[32] = {0x9d, 0x61, 0xb1, 0x9d, 0xef, 0xfd, 0x5a, 0x60, 0xba, 0x84, 0x4a,
                              0xf4, 0x92, 0xec, 0x2c, 0xc4, 0x44, 0x49, 0xc5, 0x69, 0x7b, 0x32,
                              0x69, 0x19, 0x70, 0x3b, 0xac, 0x03, 0x1c, 0xae, 0x7f, 0x60};
#define KEY "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
#define OTHER_KEY "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c"

TEST(registry_signature) {
    Arena *a = arena_new(0);
    char error[200] = "";
    Str index = S("{\"version\":2,\"serial\":3,\"extensions\":[]}\n");
    u8 bytes[ED25519_SIGNATURE];
    ed25519_sign(k_seed, index, bytes);
    Str signature = {(const char *)bytes, sizeof bytes};
    CHECK(ext_registry_verify(index, signature, S(KEY), error, sizeof error));
    CHECK_EQ(error[0], 0);
    // The key in capitals is the same key.
    CHECK(ext_registry_verify(index, signature,
                              S("D75A980182B10AB7D54BFED3C964073A0EE172F3DAA62325AF021A68F707511A"),
                              error, sizeof error));

    // A byte of the index changed, one added, one taken away.
    char changed[64];
    memcpy(changed, index.ptr, index.len);
    changed[22] = '4'; // the serial
    CHECK(!ext_registry_verify((Str){changed, index.len}, signature, S(KEY), error, sizeof error));
    CHECK(strstr(error, "not what the registry's key signed") != NULL);
    CHECK(
        !ext_registry_verify(str_concat(a, index, S(" ")), signature, S(KEY), error, sizeof error));
    CHECK(!ext_registry_verify(str_sub(index, 0, index.len - 1), signature, S(KEY), error,
                               sizeof error));
    // Another key.
    CHECK(!ext_registry_verify(index, signature, S(OTHER_KEY), error, sizeof error));
    // No signature, half of one, one with a byte more: none is a signature.
    error[0] = 0;
    CHECK(!ext_registry_verify(index, S(""), S(KEY), error, sizeof error));
    CHECK(strstr(error, "64 bytes") != NULL);
    CHECK(!ext_registry_verify(index, str_sub(signature, 0, 63), S(KEY), error, sizeof error));
    CHECK(
        !ext_registry_verify(index, str_concat(a, signature, S("x")), S(KEY), error, sizeof error));
    // What is not a key.
    static const char *const k_bad[] = {
        "", "d75a", KEY "00", "g75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511 "};
    for (usize i = 0; i < ARRAY_LEN(k_bad); i++) {
        error[0] = 0;
        if (ext_registry_verify(index, signature, str_from_cstr(k_bad[i]), error, sizeof error))
            test_fail(__FILE__, __LINE__, "key \"%s\" taken", k_bad[i]);
        CHECK(strstr(error, "64 hexadecimal digits") != NULL);
    }
    u8 key[ED25519_KEY];
    CHECK(ext_registry_key_parse(S(KEY), key));
    CHECK_EQ(key[0], 0xd7);
    CHECK_EQ(key[1], 0x5a);
    CHECK_EQ(key[31], 0x1a);
    CHECK(ext_registry_key_parse(
        S("0123456789abcdefABCDEF0000000000000000000000000000000000000009af"), key));
    CHECK_EQ(key[0], 0x01);
    CHECK_EQ(key[4], 0x89);
    CHECK_EQ(key[5], 0xab);
    CHECK_EQ(key[7], 0xef);
    CHECK_EQ(key[8], 0xab);
    CHECK_EQ(key[10], 0xef);
    CHECK_EQ(key[31], 0xaf);

    // Which key an address is held to: the one the settings name, whatever the address.
    CHECK_STR(ext_registry_key_for(S("https://mine.example/index.json"), S(KEY)), S(KEY));
    CHECK_STR(ext_registry_key_for(S("https://mine.example/index.json"), S("")), S(""));
    CHECK_STR(ext_registry_key_for(S(""), S("")), S(""));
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
    Str text = ext_state_write(a, ids, 2, NULL, 0);
    Str *again;
    CHECK_EQ(ext_disabled_parse(text, a, &again), 2);
    CHECK_STR(again[1], S("zeta"));
    CHECK_EQ(ext_disabled_parse(S("garbage"), a, &ids), 0);
    CHECK_EQ(ext_disabled_parse(S("{\"disabled\":{}}"), a, &ids), 0);
    arena_free(a);
}

// What is remembered of the registries read: a serial only grows.
TEST(registry_serials_remembered) {
    Arena *a = arena_new(0);
    RegistrySeen *seen;
    u32 n = ext_seen_parse(
        S("{\"disabled\":[],\"registries\":["
          "{\"index\":\"https://r.org/index.json\",\"serial\":5,\"checked\":1790000000},"
          "{\"index\":\"/srv/r/index.json\",\"serial\":\"x\",\"checked\":-4},"
          "{\"index\":\"https://r.org/index.json\",\"serial\":9},"
          "{\"serial\":9},{\"index\":\"\"},{\"index\":\"a\\nb\"},7]}"),
        a, &seen);
    CHECK_EQ(n, 2);
    CHECK_STR(seen[0].index, S("https://r.org/index.json"));
    CHECK_EQ(seen[0].serial, 5);
    CHECK_EQ(seen[0].checked, 1790000000);
    CHECK_STR(seen[1].index, S("/srv/r/index.json"));
    CHECK_EQ(seen[1].serial, 0);
    CHECK_EQ(seen[1].checked, 0);
    CHECK_EQ(ext_seen_parse(S("garbage"), a, &seen), 0);
    CHECK_EQ(ext_seen_parse(S("{\"registries\":{}}"), a, &seen), 0);

    n = 0;
    seen = NULL;
    RegistrySeen *r = ext_seen_of(a, &seen, &n, S("https://r.org/index.json"));
    CHECK_EQ(n, 1);
    CHECK_EQ(r->serial, 0);
    CHECK(ext_seen_accept(r, 0)); // an index with no serial, again and again
    CHECK(ext_seen_accept(r, 5));
    CHECK(ext_seen_accept(r, 5));  // the same index read twice
    CHECK(!ext_seen_accept(r, 4)); // an older one, signed in its day
    CHECK_EQ(r->serial, 5);
    CHECK(!ext_seen_accept(r, 0));
    CHECK(ext_seen_accept(r, 6));
    CHECK_EQ(r->serial, 6);
    // Another registry has its own; the first is found again.
    RegistrySeen *other = ext_seen_of(a, &seen, &n, S("/srv/r/index.json"));
    CHECK_EQ(n, 2);
    CHECK(ext_seen_accept(other, 1));
    other->checked = 77;
    CHECK_EQ(ext_seen_of(a, &seen, &n, S("https://r.org/index.json"))->serial, 6);
    CHECK_EQ(n, 2);

    // Written and read back.
    Str ids[] = {S("quill")};
    Str text = ext_state_write(a, ids, 1, seen, n);
    RegistrySeen *back;
    Str *off;
    CHECK_EQ(ext_seen_parse(text, a, &back), 2);
    CHECK_STR(back[0].index, S("https://r.org/index.json"));
    CHECK_EQ(back[0].serial, 6);
    CHECK_STR(back[1].index, S("/srv/r/index.json"));
    CHECK_EQ(back[1].serial, 1);
    CHECK_EQ(back[1].checked, 77);
    CHECK_EQ(ext_disabled_parse(text, a, &off), 1);

    // No more than EXT_MAX_SEEN are kept: the first written goes.
    for (u32 i = 0; i < EXT_MAX_SEEN + 3; i++)
        ext_seen_of(a, &seen, &n, str_fmt(a, "/r%u/index.json", i))->serial = i;
    CHECK_EQ(n, EXT_MAX_SEEN);
    CHECK_STR(seen[n - 1].index, str_fmt(a, "/r%u/index.json", EXT_MAX_SEEN + 2));
    CHECK_EQ(seen[n - 1].serial, EXT_MAX_SEEN + 2);
    CHECK_STR(seen[0].index, S("/r3/index.json"));
    CHECK_EQ(ext_seen_parse(ext_state_write(a, NULL, 0, seen, n), a, &back), EXT_MAX_SEEN);

    // Updates are looked for a day after the last time.
    CHECK(ext_update_due(0, 1790000000));
    CHECK(!ext_update_due(1790000000, 1790000000));
    CHECK(!ext_update_due(1790000000, 1790000000 + EXT_UPDATE_SECONDS - 1));
    CHECK(ext_update_due(1790000000, 1790000000 + EXT_UPDATE_SECONDS));
    CHECK(ext_update_due(1790000001, 1790000000)); // the clock went back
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
    CHECK(mkdtemp(tmp) != NULL);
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
