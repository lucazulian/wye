// ext/registry: versions of extensions, which installed ones are turned off, and a registry to
// install and update them from. Headless.
//
// A registry is an index, a JSON file at an https:// address, a file:// one or a path:
//
//   { "extensions": [
//       { "id": "quill", "name": "Quill", "version": "0.2.0",
//         "description": "The Quill language.",
//         "archive": "quill-0.2.0.tar.gz",   // https://, file://, a path, or relative to the index
//         "sha256": "9f86d081884c7d65...",   // of the archive: 64 lowercase hexadecimal digits
//         "native": false } ] }              // it brings a grammar or a language server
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
#include "base/str.h"

// Semantic versions: "1.2.3", "v1.2", "2.0.0-beta.2", "1.0.0+build". Up to four numbers.
bool ext_version_valid(Str version);
// -1, 0 or 1. A pre-release comes before its release ("1.0.0-rc.1" < "1.0.0"), and its parts
// compare as numbers when both are; build metadata is ignored. An invalid version comes before
// every valid one, and invalid ones compare as text.
int ext_version_compare(Str a, Str b);

typedef struct RegistryEntry {
    Str id, name, version, description;
    Str archive; // as the index wrote it
    Str sha256;
    bool native;
} RegistryEntry;
// The entries of an index, sorted by id; for an id listed twice, the highest version. Entries
// with an invalid id, version, archive or digest are skipped. False (with the reason) when the
// text is not an index at all.
bool ext_registry_parse(Str json, Arena *arena, RegistryEntry **out, u32 *count, char *error,
                        usize error_cap);
// Where an entry's archive is: absolute ones as they are, relative ones beside the index.
// Empty for an address of another kind (http://, a path with "..").
Str ext_registry_resolve(Arena *arena, Str index, Str archive);

// The ids of the extensions turned off, from <config>/extensions.json: { "disabled": [...] }.
// Ids that are not ids are skipped.
u32 ext_disabled_parse(Str json, Arena *arena, Str **out);
Str ext_disabled_write(Arena *arena, const Str *ids, u32 count);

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
