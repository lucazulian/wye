// ext/registry: versions of extensions, which installed ones are turned off, and a registry to
// install and update them from. Headless.
//
// A registry is an index, a JSON file at an https:// address, a file:// one or a path:
//
//   { "version": 2,
//     "serial": 12,                          // grows with every index published
//     "extensions": [
//       { "id": "quill", "name": "Quill", "description": "The Quill language.",
//         "repository": "https://example.com/someone/wye-quill", "license": "MIT",
//         "versions": [
//           { "version": "0.2.0",
//             "api": 2,                      // the extension API its module uses; 1 when absent
//             "wye": "0.9.0",                // the lowest Wye that runs it; any when absent
//             "permissions": { "exec": ["quillfmt"] },   // as its manifest declares them
//             "native": false,               // it brings a grammar or a language server
//             "archive": "quill-0.2.0.tar.gz",   // https://, file://, a path, or relative
//             "sha256": "9f86d081884c7d65..." }, // of the archive: 64 lowercase hex digits
//           { "version": "0.3.0", "native": true,
//             "archives": {                  // one per platform, for what brings a grammar
//               "macos-arm64": { "archive": "...", "sha256": "..." },
//               "linux-x86_64": { "archive": "...", "sha256": "..." } } } ] } ],
//     "revoked": [ { "id": "quill", "versions": ["0.1.0"], "reason": "It sent files away." } ] }
//
// An entry may also be one version itself ("version", "archive", "sha256", "native" beside its
// "id"), which is all an index of version 1 has. Of an extension's versions Wye offers the
// highest one it can install: an API it has, a Wye no newer than itself, an archive for its
// platform, not revoked.
//
// The index may be signed: index.json.sig, beside it, is the 64 bytes of an Ed25519 signature
// (base/ed25519.h) of the index's bytes. The index holds the digest of every archive, so the
// one signature covers them all. Which key a registry's index must be signed with is never
// taken from the registry: it is the public registry's, compiled in, or the one the setting
// "extension_registry_key" names. A registry with neither is read unsigned. "serial" is what
// keeps an old index, signed in its day, from being served again: the reader remembers the
// highest it has accepted (ext_seen_parse) and refuses a lower one.
//
// The archive is a .tar.gz of the extension's folder (extension.json at its top, or in its one
// folder). It is downloaded, its digest checked, its members checked (no absolute paths, no
// "..", no links), and unpacked into a fresh folder; installing it is extension_install's,
// which checks the extension as it checks any folder. The index and the archive are hostile
// input: entries of the wrong shape are skipped, and the archive's manifest must have the id
// and the version the index gives.
#ifndef WYE_EXT_REGISTRY_H
#define WYE_EXT_REGISTRY_H

#include "base/arena.h"
#include "base/ed25519.h"
#include "base/str.h"
#include "ext/extension.h"

// The public registry's index and the key its indexes are signed with (64 hexadecimal
// digits). Both empty: none is published yet, and "extension_registry" starts empty.
#define EXT_PUBLIC_REGISTRY ""
#define EXT_PUBLIC_REGISTRY_KEY ""
// The highest "version" of an index this reader takes.
#define EXT_INDEX_VERSION 2

// Semantic versions: "1.2.3", "v1.2", "2.0.0-beta.2", "1.0.0+build". Up to four numbers.
bool ext_version_valid(Str version);
// -1, 0 or 1. A pre-release comes before its release ("1.0.0-rc.1" < "1.0.0"), and its parts
// compare as numbers when both are; build metadata is ignored. An invalid version comes before
// every valid one, and invalid ones compare as text.
int ext_version_compare(Str a, Str b);

// What an index offers of one extension: its highest version this Wye can install.
typedef struct RegistryEntry {
    Str id, name, version, description;
    Str archive; // as the index wrote it, for this platform
    Str sha256;
    bool native;
    u32 api;                    // 1 when the index does not say
    Str wye;                    // the lowest Wye that runs it; empty for any
    ExtPermissions permissions; // as the index says; the archive's manifest is what counts
    Str repository;             // https://..., or empty
    Str license;
} RegistryEntry;

// Versions the registry took back: installed, they are turned off.
typedef struct RegistryRevoked {
    Str id, reason;
    Str *versions;
    u32 version_count;
} RegistryRevoked;

typedef struct Registry {
    u64 serial; // 0 for an index that has none
    RegistryEntry *entries;
    u32 count;
    RegistryRevoked *revoked;
    u32 revoked_count;
} Registry;

// What the reader can install: EXT_API_VERSION, its own version, os_platform().
typedef struct RegistryHost {
    u32 api;
    Str wye;
    const char *platform;
} RegistryHost;

// The entries of an index, sorted by id, each the highest version `host` can install; for an
// id listed twice, the higher of the two. Entries and versions of the wrong shape are skipped.
// False (with the reason) when the text is not an index at all, is of a later version than
// EXT_INDEX_VERSION, or has a "serial" that is not a whole number.
bool ext_registry_parse(Str json, const RegistryHost *host, Arena *arena, Registry *out,
                        char *error, usize error_cap);
// Why this version of this extension was revoked; empty when it was not.
Str ext_registry_revoked(const Registry *registry, Str id, Str version);

// The key the index at this address must be signed with: `own_key` (the setting) when there is
// one, the public registry's for its address, and none, empty, for any other.
Str ext_registry_key_for(Str index, Str own_key);
// A key as it is written: 64 hexadecimal digits.
bool ext_registry_key_parse(Str hex, u8 key[ED25519_KEY]);
// Whether `signature` (the bytes of index.json.sig) is the key's signature of the index.
bool ext_registry_verify(Str index, Str signature, Str key_hex, char *error, usize error_cap);
// Where an entry's archive is: absolute ones as they are, relative ones beside the index.
// Empty for an address of another kind (http://, a path with "..").
Str ext_registry_resolve(Arena *arena, Str index, Str archive);

// <config>/extensions.json: { "disabled": ["id", ...],
//                              "registries": [ { "index": "https://...", "serial": 12,
//                                                "checked": 1790000000 } ] }
// The ids of the extensions turned off; ids that are not ids are skipped.
u32 ext_disabled_parse(Str json, Arena *arena, Str **out);
// What is remembered of each registry read, by its index's address: the highest serial
// accepted, and when updates were last looked for by themselves (seconds since 1970).
typedef struct RegistrySeen {
    Str index;
    u64 serial, checked;
} RegistrySeen;
enum { EXT_MAX_SEEN = 64, EXT_UPDATE_SECONDS = 24 * 60 * 60 };
u32 ext_seen_parse(Str json, Arena *arena, RegistrySeen **out);
// The record of the registry at this address, added (and `seen` made anew) when there is none.
RegistrySeen *ext_seen_of(Arena *arena, RegistrySeen **seen, u32 *count, Str index);
// Takes note of an index read with this serial. False, and nothing noted, for a serial lower
// than one accepted before: an old index served again.
bool ext_seen_accept(RegistrySeen *seen, u64 serial);
Str ext_state_write(Arena *arena, const Str *disabled, u32 disabled_count, const RegistrySeen *seen,
                    u32 seen_count);
// Whether updates are to be looked for again: a day after the last time.
bool ext_update_due(u64 checked, u64 now);

// Fetches a file: https:// with curl (no redirect to anything but https), file:// or a path by
// copying it. At most max_bytes. Blocks: for the thread pool.
bool ext_registry_fetch(const char *url, const char *to, u64 max_bytes, char *error,
                        usize error_cap);
// Checks an archive's digest and members, unpacks it into a new folder under tmp_dir, and
// gives the folder that holds extension.json, which must have this id and version.
// `unpacked` is the folder to remove afterwards with ext_registry_remove_tree.
bool ext_registry_unpack(const char *archive, Str sha256, Str id, Str version, const char *tmp_dir,
                         char *unpacked, usize unpacked_cap, char *folder, usize folder_cap,
                         char *error, usize error_cap);
// Makes the archive of an extension's folder, as a registry serves it: a .tar.gz with the
// folder's files at its top.
bool ext_registry_pack(const char *dir, const char *archive, char *error, usize error_cap);
// Removes a folder this module made, and all it holds.
void ext_registry_remove_tree(const char *path);

#endif
