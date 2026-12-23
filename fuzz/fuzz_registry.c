// A registry's index, its signature and the state file on arbitrary bytes: parsing never
// crashes, what is offered is valid and for this reader, and only what the key signed verifies.
//
// Random bytes are rarely even JSON, so the input is used twice: as an index as it is, and as
// choices among pieces of indexes of both versions.
#include "base/arena.h"
#include "base/array.h"
#include "base/ed25519.h"
#include "ext/extension.h"
#include "ext/registry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SHA "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"

static const RegistryHost k_hosts[] = {
    {.api = 2, .wye = {"0.9.5", 5}, .platform = "linux-x86_64"},
    {.api = 1, .wye = {"0.1.0", 5}, .platform = "macos-arm64"},
    {.api = 2, .wye = {"", 0}, .platform = "other"},
};

// Entries valid, sorted, one per id, and nothing a reader cannot install or that was revoked.
static void check_index(Str text, const RegistryHost *host) {
    Arena *a = arena_new(0);
    Registry r;
    char error[200] = "";
    if (ext_registry_parse(text, host, a, &r, error, sizeof error)) {
        for (u32 i = 0; i < r.count; i++) {
            const RegistryEntry *e = &r.entries[i];
            ASSERT(extension_id_ok(e->id) && ext_version_valid(e->version));
            ASSERT(e->sha256.len == 64 && e->archive.len && e->name.len);
            ASSERT(e->api >= 1 && e->api <= host->api);
            if (e->wye.len) ASSERT(ext_version_compare(e->wye, host->wye) <= 0);
            ASSERT(!ext_registry_revoked(&r, e->id, e->version).len);
            ASSERT(!e->repository.len || str_starts_with(e->repository, S("https://")));
            if (i) ASSERT(str_cmp(r.entries[i - 1].id, e->id) < 0);
            Str url = ext_registry_resolve(a, S("/r/index.json"), e->archive);
            ASSERT(!url.len || str_find(url, S("/../")) == STR_NPOS);
            // Permissions an index lists are those a manifest could.
            for (u32 k = 0; k < e->permissions.exec_count; k++)
                ASSERT(str_find_char(e->permissions.exec[k], '/') == STR_NPOS);
            for (u32 k = 0; k < e->permissions.action_count; k++)
                ASSERT(!ext_action_forbidden(e->permissions.actions[k]));
            ext_permissions_text(a, &e->permissions);
        }
        for (u32 i = 0; i < r.revoked_count; i++) {
            ASSERT(extension_id_ok(r.revoked[i].id) && r.revoked[i].version_count);
            ASSERT(r.revoked[i].reason.len);
            ASSERT(ext_registry_revoked(&r, r.revoked[i].id, r.revoked[i].versions[0]).len);
        }
    } else {
        ASSERT(error[0]);
    }
    arena_free(a);
}

// The state file: ids that are ids, registries listed once, and a round trip that keeps them.
static void check_state(Str text) {
    Arena *a = arena_new(0);
    Str *ids;
    u32 m = ext_disabled_parse(text, a, &ids);
    for (u32 i = 0; i < m; i++) ASSERT(extension_id_ok(ids[i]));
    RegistrySeen *seen, *back;
    u32 n = ext_seen_parse(text, a, &seen);
    ASSERT(n <= EXT_MAX_SEEN);
    for (u32 i = 0; i < n; i++)
        for (u32 k = 0; k < i; k++) ASSERT(!str_eq(seen[i].index, seen[k].index));
    Str written = ext_state_write(a, ids, m, seen, n);
    ASSERT(ext_seen_parse(written, a, &back) == n);
    for (u32 i = 0; i < n; i++)
        ASSERT(str_eq(back[i].index, seen[i].index) && back[i].serial == seen[i].serial &&
               back[i].checked == seen[i].checked);
    if (n) {
        // A serial only grows.
        u64 was = seen[0].serial;
        ASSERT(ext_seen_accept(&seen[0], was));
        ASSERT(was == 0 || !ext_seen_accept(&seen[0], was - 1));
        ASSERT(seen[0].serial == was);
        ext_seen_of(a, &seen, &n, S("/another/index.json"));
        ASSERT(n <= EXT_MAX_SEEN);
    }
    arena_free(a);
}

// Versions from the text, against each other: an order.
static void check_versions(Str text) {
    usize cut1 = text.len / 3, cut2 = 2 * text.len / 3;
    Str v[3] = {str_sub(text, 0, cut1), str_sub(text, cut1, cut2), str_sub(text, cut2, text.len)};
    for (int i = 0; i < 3; i++) {
        ASSERT(ext_version_compare(v[i], v[i]) == 0);
        for (int k = 0; k < 3; k++)
            ASSERT(ext_version_compare(v[i], v[k]) == -ext_version_compare(v[k], v[i]));
    }
}

// The bytes as a signature and a key: nothing that was not signed verifies, whatever the
// lengths; and what a seed made of them signs verifies under its key alone.
static void check_signature(const u8 *data, usize size) {
    char error[200];
    usize cut = size / 2;
    Str index = {(const char *)data, cut}, rest = {(const char *)data + cut, size - cut};
    char hex[65];
    for (usize i = 0; i < 64; i++) hex[i] = "0123456789abcdefABCDEFxg -"[data[i % size] % 26];
    hex[64] = 0;
    u8 key[ED25519_KEY];
    Str key_hex = {hex, 64};
    bool is_key = ext_registry_key_parse(key_hex, key);
    // An all-zero digit pair first makes y = 1 likelier than chance: the neutral point is a
    // key under which a forged signature passes, and no other is.
    static const u8 k_neutral[ED25519_KEY] = {1};
    if (ext_registry_verify(index, rest, key_hex, error, sizeof error))
        ASSERT(is_key && rest.len == ED25519_SIGNATURE && !memcmp(key, k_neutral, sizeof key));

    u8 seed[ED25519_KEY] = {0}, public_key[ED25519_KEY], signature[ED25519_SIGNATURE];
    memcpy(seed, data, MIN(size, sizeof seed));
    ed25519_public(seed, public_key);
    ed25519_sign(seed, index, signature);
    for (usize i = 0; i < ED25519_KEY; i++) snprintf(hex + 2 * i, 3, "%02x", public_key[i]);
    Str good = {(const char *)signature, sizeof signature};
    ASSERT(ext_registry_verify(index, good, key_hex, error, sizeof error));
    ASSERT(!ext_registry_verify(rest.len ? rest : S("x"), good, key_hex, error, sizeof error) ||
           str_eq(rest, index));
    signature[data[0] % ED25519_SIGNATURE] ^= 1;
    ASSERT(!ext_registry_verify(index, good, key_hex, error, sizeof error));
}

// Indexes out of pieces.
static void index_from_tokens(const u8 *data, usize size, ByteBuf *out) {
    static const char *const tokens[] = {
        "{",
        "}",
        "[",
        "]",
        ",",
        ":",
        "\"extensions\"",
        "\"extensions\":[",
        "\"versions\"",
        "\"versions\":[",
        "\"version\"",
        "\"version\":2,",
        "\"version\":3,",
        "\"serial\"",
        "\"serial\":7,",
        "\"revoked\"",
        "\"revoked\":[{\"id\":\"a\",\"versions\":[\"1.0.0\"],\"reason\":\"r\"}]",
        "\"reason\"",
        "\"id\"",
        "\"id\":\"a\",",
        "\"id\":\"b\",",
        "\"a\"",
        "\"name\"",
        "\"description\"",
        "\"repository\"",
        "\"https://example.com/a\"",
        "\"http://example.com/a\"",
        "\"license\"",
        "\"MIT\"",
        "\"api\"",
        "\"api\":2,",
        "\"wye\"",
        "\"0.9.0\"",
        "\"99.0\"",
        "\"1.0.0\"",
        "\"2.0.0-rc.1\"",
        "\"native\"",
        "\"archive\"",
        "\"archive\":\"a.tar.gz\",\"sha256\":\"" SHA "\"",
        "\"../a.tar.gz\"",
        "\"sha256\"",
        "\"" SHA "\"",
        "\"archives\"",
        "\"linux-x86_64\"",
        "\"macos-arm64\"",
        "\"permissions\"",
        "\"permissions\":{\"exec\":[\"tr\"],\"net\":[\"a.org\"],\"actions\":[\"save\"]}",
        "\"exec\"",
        "\"/bin/sh\"",
        "\"install-extension\"",
        "\"disabled\"",
        "\"registries\"",
        "\"index\"",
        "\"checked\"",
        "{\"version\":\"1.1.0\",\"archive\":\"b.tar.gz\",\"sha256\":\"" SHA "\"}",
        "true",
        "7",
        "1.5",
        "-1",
        "null",
        "\"\"",
    };
    for (usize i = 0; i < size && out->len < 4096; i++) {
        const char *t = tokens[data[i] % ARRAY_LEN(tokens)];
        array_append(out, (const u8 *)t, strlen(t));
    }
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str raw = {(const char *)data, size};
    ByteBuf made = {0};
    index_from_tokens(data, size, &made);
    Str text = {(const char *)made.items, made.len};
    const RegistryHost *host = &k_hosts[size % ARRAY_LEN(k_hosts)];
    check_index(raw, host);
    check_index(text, host);
    check_state(raw);
    check_state(text);
    check_versions(raw);
    if (size && size % 16 == 0) check_signature(data, size); // slow: one input in sixteen
    array_free(&made);
    return 0;
}
