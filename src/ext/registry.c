#include "ext/registry.h"

#include "base/array.h"
#include "base/ed25519.h"
#include "base/json.h"
#include "base/sha256.h"
#include "ext/extension.h"
#include "platform/os.h"
#include "platform/process.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_LISTED KB(512) // what tar lists of an archive
#define MAX_PARTS 4

// --- versions ----------------------------------------------------------------------------

typedef struct SemVer {
    u64 parts[MAX_PARTS];
    u32 count;
    Str pre; // after '-', before '+'; empty for a release
} SemVer;

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool parse_version(Str s, SemVer *out) {
    memset(out, 0, sizeof *out);
    if (s.len && (s.ptr[0] == 'v' || s.ptr[0] == 'V')) s = str_sub(s, 1, s.len);
    usize plus = str_find_char(s, '+');
    if (plus != STR_NPOS) s = str_sub(s, 0, plus);
    usize dash = str_find_char(s, '-');
    if (dash != STR_NPOS) {
        out->pre = str_sub(s, dash + 1, s.len);
        s = str_sub(s, 0, dash);
        if (!out->pre.len) return false;
        for (usize i = 0; i < out->pre.len; i++) {
            char c = out->pre.ptr[i];
            if (!is_digit(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '.' &&
                c != '-')
                return false;
        }
    }
    while (s.len) {
        if (out->count == MAX_PARTS) return false;
        usize dot = str_find_char(s, '.');
        Str part = str_sub(s, 0, dot == STR_NPOS ? s.len : dot);
        if (!part.len || part.len > 9) return false;
        u64 v = 0;
        for (usize i = 0; i < part.len; i++) {
            if (!is_digit(part.ptr[i])) return false;
            v = v * 10 + (u64)(part.ptr[i] - '0');
        }
        out->parts[out->count++] = v;
        if (dot == STR_NPOS) break;
        s = str_sub(s, dot + 1, s.len);
        if (!s.len) return false; // "1.2."
    }
    return out->count > 0;
}

bool ext_version_valid(Str version) {
    SemVer v;
    return parse_version(version, &v);
}

static int sign(i64 d) {
    return d < 0 ? -1 : d > 0;
}

static int text_cmp(Str a, Str b) {
    usize n = MIN(a.len, b.len);
    int c = n ? memcmp(a.ptr, b.ptr, n) : 0; // an empty Str may have no pointer
    return c ? sign(c) : sign((i64)a.len - (i64)b.len);
}

static bool all_digits(Str s) {
    for (usize i = 0; i < s.len; i++)
        if (!is_digit(s.ptr[i])) return false;
    return s.len > 0;
}

// Pre-release identifiers, dot by dot: numbers as numbers, below words; fewer parts first.
static int pre_cmp(Str a, Str b) {
    while (a.len && b.len) {
        usize da = str_find_char(a, '.'), db = str_find_char(b, '.');
        Str pa = str_sub(a, 0, da == STR_NPOS ? a.len : da);
        Str pb = str_sub(b, 0, db == STR_NPOS ? b.len : db);
        bool na = all_digits(pa), nb = all_digits(pb);
        int c = na && nb   ? (pa.len != pb.len ? sign((i64)pa.len - (i64)pb.len) : text_cmp(pa, pb))
                : na != nb ? (na ? -1 : 1)
                           : text_cmp(pa, pb);
        if (c) return c;
        a = da == STR_NPOS ? S("") : str_sub(a, da + 1, a.len);
        b = db == STR_NPOS ? S("") : str_sub(b, db + 1, b.len);
    }
    return sign((i64)(a.len != 0) - (i64)(b.len != 0));
}

int ext_version_compare(Str a, Str b) {
    SemVer va, vb;
    bool oa = parse_version(a, &va), ob = parse_version(b, &vb);
    if (!oa || !ob) return oa != ob ? (oa ? 1 : -1) : text_cmp(a, b);
    for (u32 i = 0; i < MAX_PARTS; i++)
        if (va.parts[i] != vb.parts[i]) return va.parts[i] < vb.parts[i] ? -1 : 1;
    if (!va.pre.len || !vb.pre.len) return sign((i64)(vb.pre.len != 0) - (i64)(va.pre.len != 0));
    return pre_cmp(va.pre, vb.pre);
}

// --- the index ---------------------------------------------------------------------------------

static bool sha256_ok(Str s) {
    if (s.len != 64) return false;
    for (usize i = 0; i < s.len; i++)
        if (!is_digit(s.ptr[i]) && !(s.ptr[i] >= 'a' && s.ptr[i] <= 'f')) return false;
    return true;
}

// One line of text, not too long, or empty.
static Str line_of(const JsonValue *v, usize max) {
    Str s = json_str(v, S(""));
    if (s.len > max || str_find_char(s, '\n') != STR_NPOS) return S("");
    return s;
}

static int entry_cmp(const void *a_, const void *b_) {
    const RegistryEntry *a = a_, *b = b_;
    return str_cmp(a->id, b->id);
}

// A whole number that a JSON number holds exactly.
static bool whole(const JsonValue *v, u64 *out) {
    if (!v || v->type != JSON_NUMBER || !(v->number >= 0) || v->number > 9007199254740992.0)
        return false;
    *out = (u64)v->number;
    return (f64)*out == v->number;
}

Str ext_registry_revoked(const Registry *registry, Str id, Str version) {
    for (u32 i = 0; i < registry->revoked_count; i++) {
        const RegistryRevoked *r = &registry->revoked[i];
        if (!str_eq(r->id, id)) continue;
        for (u32 k = 0; k < r->version_count; k++)
            if (ext_version_compare(r->versions[k], version) == 0) return r->reason;
    }
    return S("");
}

static void parse_revoked(const JsonValue *root, Arena *arena, Registry *out) {
    const JsonValue *list = json_get(root, "revoked");
    if (!list || list->type != JSON_ARRAY) return;
    out->revoked = arena_alloc_n(arena, RegistryRevoked, list->item_count + 1);
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *e = list->items[i];
        const JsonValue *versions = json_get(e, "versions");
        RegistryRevoked r = {.id = line_of(json_get(e, "id"), 64),
                             .reason = line_of(json_get(e, "reason"), 300)};
        if (!extension_id_ok(r.id) || !versions || versions->type != JSON_ARRAY) continue;
        // A reason is always shown: one that is missing is said to be.
        if (!r.reason.len) r.reason = S("no reason given");
        r.versions = arena_alloc_n(arena, Str, versions->item_count + 1);
        for (u32 k = 0; k < versions->item_count; k++) {
            Str version = line_of(versions->items[k], 64);
            if (ext_version_valid(version)) r.versions[r.version_count++] = version;
        }
        if (r.version_count) out->revoked[out->revoked_count++] = r;
    }
}

// One version of an entry, filled into `r` when this Wye can install it: an API it has, a Wye
// no newer than it, an archive for its platform, everything well formed.
static bool offer(const JsonValue *v, const RegistryHost *host, Arena *arena, RegistryEntry *r) {
    r->version = line_of(json_get(v, "version"), 64);
    if (!ext_version_valid(r->version)) return false;
    u64 api = 1;
    const JsonValue *said = json_get(v, "api");
    if (said && (!whole(said, &api) || api < 1)) return false;
    if (api > host->api) return false;
    r->api = (u32)api;
    r->wye = line_of(json_get(v, "wye"), 64);
    if (json_get(v, "wye") && !ext_version_valid(r->wye)) return false;
    if (r->wye.len && ext_version_compare(r->wye, host->wye) > 0) return false;
    // An extension with a grammar has an archive per platform; the others have one.
    const JsonValue *where = v, *archives = json_get(v, "archives");
    if (archives) where = json_get(archives, host->platform);
    r->archive = line_of(json_get(where, "archive"), 2000);
    r->sha256 = json_str(json_get(where, "sha256"), S(""));
    if (!sha256_ok(r->sha256) || !r->archive.len) return false;
    r->native = json_bool(json_get(v, "native"), false);
    return ext_permissions_parse(json_get(v, "permissions"), arena, &r->permissions);
}

// Keeps in `best` the higher of it and the version `v`, when `v` can be offered.
static void consider(const JsonValue *v, const RegistryHost *host, Arena *arena,
                     const Registry *registry, const RegistryEntry *common, RegistryEntry *best,
                     bool *found) {
    RegistryEntry r = *common;
    if (!offer(v, host, arena, &r)) return;
    if (ext_registry_revoked(registry, r.id, r.version).len) return;
    if (*found && ext_version_compare(r.version, best->version) <= 0) return;
    *best = r;
    *found = true;
}

bool ext_registry_parse(Str json, const RegistryHost *host, Arena *arena, Registry *out,
                        char *error, usize error_cap) {
    *out = (Registry){0};
    const JsonValue *root = json_parse(arena, json, NULL);
    const JsonValue *list = json_get(root, "extensions");
    if (!list || list->type != JSON_ARRAY) {
        snprintf(error, error_cap, "not an index of extensions: no \"extensions\" list");
        return false;
    }
    u64 format = 1;
    const JsonValue *said = json_get(root, "version");
    if (said && (!whole(said, &format) || format < 1 || format > EXT_INDEX_VERSION)) {
        snprintf(error, error_cap, "an index of a version this Wye does not read (it reads %d)",
                 EXT_INDEX_VERSION);
        return false;
    }
    if (json_get(root, "serial") && !whole(json_get(root, "serial"), &out->serial)) {
        snprintf(error, error_cap, "the index's \"serial\" is not a whole number");
        return false;
    }
    parse_revoked(root, arena, out);
    out->entries = arena_alloc_n(arena, RegistryEntry, list->item_count + 1);
    u32 n = 0;
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *e = list->items[i];
        RegistryEntry common = {.id = line_of(json_get(e, "id"), 64),
                                .name = line_of(json_get(e, "name"), 100),
                                .description = line_of(json_get(e, "description"), 600),
                                .repository = line_of(json_get(e, "repository"), 300),
                                .license = line_of(json_get(e, "license"), 100)};
        if (!extension_id_ok(common.id)) continue;
        if (!common.name.len) common.name = common.id;
        // Shown beside a button that installs: only an address a browser would open safely.
        if (!str_starts_with(common.repository, S("https://"))) common.repository = S("");
        // The entry is a version itself, as an index of version 1 writes it, or lists them.
        RegistryEntry r;
        bool found = false;
        if (json_get(e, "version")) consider(e, host, arena, out, &common, &r, &found);
        const JsonValue *versions = json_get(e, "versions");
        for (u32 k = 0; versions && versions->type == JSON_ARRAY && k < versions->item_count; k++)
            consider(versions->items[k], host, arena, out, &common, &r, &found);
        if (!found) continue;
        // The same id again: the higher version stays.
        u32 k = 0;
        while (k < n && !str_eq(out->entries[k].id, r.id)) k++;
        if (k < n) {
            if (ext_version_compare(r.version, out->entries[k].version) > 0) out->entries[k] = r;
            continue;
        }
        out->entries[n++] = r;
    }
    if (n) qsort(out->entries, n, sizeof *out->entries, entry_cmp);
    out->count = n;
    return true;
}

// --- the signature -----------------------------------------------------------------------

static int hex_digit(char c) {
    if (is_digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool ext_registry_key_parse(Str hex, u8 key[ED25519_KEY]) {
    if (hex.len != 2 * ED25519_KEY) return false;
    for (usize i = 0; i < ED25519_KEY; i++) {
        int high = hex_digit(hex.ptr[2 * i]), low = hex_digit(hex.ptr[2 * i + 1]);
        if (high < 0 || low < 0) return false;
        key[i] = (u8)(high << 4 | low);
    }
    return true;
}

Str ext_registry_key_for(Str index, Str own_key) {
    if (own_key.len) return own_key;
    if (sizeof EXT_PUBLIC_REGISTRY > 1 && str_eq(index, S(EXT_PUBLIC_REGISTRY)))
        return S(EXT_PUBLIC_REGISTRY_KEY);
    return S("");
}

bool ext_registry_verify(Str index, Str signature, Str key_hex, char *error, usize error_cap) {
    u8 key[ED25519_KEY];
    if (!ext_registry_key_parse(key_hex, key)) {
        snprintf(error, error_cap, "the registry's key is not 64 hexadecimal digits");
        return false;
    }
    if (signature.len != ED25519_SIGNATURE) {
        snprintf(error, error_cap, "the index's signature is not the 64 bytes of one");
        return false;
    }
    if (!ed25519_verify(key, index, (const u8 *)signature.ptr)) {
        snprintf(error, error_cap, "the index is not what the registry's key signed");
        return false;
    }
    return true;
}

static bool has_dotdot(Str path) {
    for (Str rest = path; rest.len;) {
        usize slash = str_find_char(rest, '/');
        Str part = str_sub(rest, 0, slash == STR_NPOS ? rest.len : slash);
        if (str_eq(part, S(".."))) return true;
        rest = slash == STR_NPOS ? S("") : str_sub(rest, slash + 1, rest.len);
    }
    return false;
}

Str ext_registry_resolve(Arena *arena, Str index, Str archive) {
    if (str_starts_with(archive, S("https://"))) return archive;
    if (str_find(archive, S("://")) != STR_NPOS && !str_starts_with(archive, S("file://")))
        return S("");
    if (str_starts_with(archive, S("file://")) || (archive.len && archive.ptr[0] == '/'))
        return has_dotdot(archive) ? S("") : archive;
    if (!archive.len || has_dotdot(archive)) return S("");
    // Beside the index: what comes before its last '/'.
    usize slash = index.len;
    while (slash > 0 && index.ptr[slash - 1] != '/') slash--;
    if (!slash) return archive;
    return str_fmt(arena, "%.*s%.*s", (int)slash, index.ptr, STR_ARG(archive));
}

// --- turned off --------------------------------------------------------------------------------

u32 ext_disabled_parse(Str json, Arena *arena, Str **out) {
    const JsonValue *list = json_get(json_parse(arena, json, NULL), "disabled");
    u32 total = list && list->type == JSON_ARRAY ? list->item_count : 0, n = 0;
    *out = arena_alloc_n(arena, Str, total + 1);
    for (u32 i = 0; i < total; i++) {
        Str id = json_str(list->items[i], S(""));
        bool seen = false;
        for (u32 k = 0; k < n; k++) seen |= str_eq((*out)[k], id);
        if (extension_id_ok(id) && !seen) (*out)[n++] = id;
    }
    return n;
}

u32 ext_seen_parse(Str json, Arena *arena, RegistrySeen **out) {
    const JsonValue *list = json_get(json_parse(arena, json, NULL), "registries");
    u32 total = list && list->type == JSON_ARRAY ? MIN(list->item_count, EXT_MAX_SEEN) : 0, n = 0;
    *out = arena_alloc_n(arena, RegistrySeen, total + 1);
    for (u32 i = 0; i < total; i++) {
        const JsonValue *e = list->items[i];
        RegistrySeen seen = {.index = line_of(json_get(e, "index"), 1200)};
        bool again = false;
        for (u32 k = 0; k < n; k++) again |= str_eq((*out)[k].index, seen.index);
        if (!seen.index.len || again) continue;
        // What is not a number is as if it had never been written.
        if (!whole(json_get(e, "serial"), &seen.serial)) seen.serial = 0;
        if (!whole(json_get(e, "checked"), &seen.checked)) seen.checked = 0;
        (*out)[n++] = seen;
    }
    return n;
}

RegistrySeen *ext_seen_of(Arena *arena, RegistrySeen **seen, u32 *count, Str index) {
    for (u32 i = 0; i < *count; i++)
        if (str_eq((*seen)[i].index, index)) return &(*seen)[i];
    // Full: the first one written makes room, and its registry is read as if for the first time.
    u32 keep = MIN(*count, (u32)EXT_MAX_SEEN - 1), from = *count - keep;
    RegistrySeen *grown = arena_alloc_n(arena, RegistrySeen, keep + 1);
    for (u32 i = 0; i < keep; i++) grown[i] = (*seen)[from + i];
    grown[keep] = (RegistrySeen){.index = str_dup(arena, index)};
    *seen = grown;
    *count = keep + 1;
    return &grown[keep];
}

bool ext_seen_accept(RegistrySeen *seen, u64 serial) {
    if (serial < seen->serial) return false;
    seen->serial = serial;
    return true;
}

Str ext_state_write(Arena *arena, const Str *disabled, u32 disabled_count, const RegistrySeen *seen,
                    u32 seen_count) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "disabled");
    json_begin_array(&w);
    for (u32 i = 0; i < disabled_count; i++) json_write_str(&w, disabled[i]);
    json_end_array(&w);
    json_key(&w, "registries");
    json_begin_array(&w);
    for (u32 i = 0; i < seen_count; i++) {
        json_begin_object(&w);
        json_key(&w, "index");
        json_write_str(&w, seen[i].index);
        json_key(&w, "serial");
        json_write_int(&w, (i64)seen[i].serial);
        json_key(&w, "checked");
        json_write_int(&w, (i64)seen[i].checked);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
    array_push(&b, '\n');
    Str s = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
}

bool ext_update_due(u64 checked, u64 now) {
    // A time ahead of the clock is one the clock was moved back from: asked again.
    return checked > now || now - checked >= EXT_UPDATE_SECONDS;
}

// --- fetching and unpacking ----------------------------------------------------------------

// Runs a program to its end, at most timeout_s; its output into `out` when given.
static bool run(char *const argv[], u32 timeout_s, Arena *arena, Str *out) {
    Process *p = process_start(argv, NULL, NULL, NULL, NULL);
    if (!p) return false;
    ByteBuf text = {0};
    u64 deadline = os_now_ns() + (u64)timeout_s * 1000000000ull;
    bool ended = false;
    while (!ended && os_now_ns() < deadline) {
        ended = !channel_receive(process_channel(p), &text);
        if (text.len > MAX_LISTED) break;
        if (!ended) os_sleep_ms(5);
    }
    int code = process_stop(p, ended ? 2000 : 0);
    if (out) *out = str_dup(arena, (Str){(const char *)text.items, text.len});
    array_free(&text);
    return ended && code == 0;
}

static const char *local_path(const char *url) {
    if (!strncmp(url, "file://", 7)) {
        const char *rest = url + 7;
        return rest[0] == '/' ? rest : NULL; // file://host/... is not a local file
    }
    return url[0] == '/' ? url : NULL;
}

bool ext_registry_fetch(const char *url, const char *to, u64 max_bytes, char *error,
                        usize error_cap) {
    const char *path = local_path(url);
    if (path) {
        FileInfo info = os_file_info(path);
        if (!info.exists || info.is_dir) {
            snprintf(error, error_cap, "%s: no such file", path);
            return false;
        }
        if (info.size > max_bytes) {
            snprintf(error, error_cap, "%s is larger than %llu bytes", path,
                     (unsigned long long)max_bytes);
            return false;
        }
        os_remove_file(to); // a copy does not go over a file that is there
        if (!os_copy_path(path, to)) {
            snprintf(error, error_cap, "cannot read %s", path);
            return false;
        }
        return true;
    }
    if (strncmp(url, "https://", 8) != 0) {
        snprintf(error, error_cap, "only https://, file:// and paths are fetched: %.200s", url);
        return false;
    }
    char limit[32];
    snprintf(limit, sizeof limit, "%llu", (unsigned long long)max_bytes);
    char *argv[] = {"curl",
                    "-fsSL",
                    "--proto",
                    "=https",
                    "--proto-redir",
                    "=https",
                    "--connect-timeout",
                    "15",
                    "--max-filesize",
                    limit,
                    "-o",
                    (char *)to,
                    (char *)url,
                    NULL};
    if (!run(argv, 300, NULL, NULL) || os_file_info(to).size > max_bytes) {
        snprintf(error, error_cap, "cannot download %.300s", url);
        os_remove_file(to);
        return false;
    }
    return true;
}

static bool digest_ok(const char *path, Str expected) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    Sha256 s;
    sha256_init(&s);
    u8 buf[16384];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) sha256_update(&s, buf, (usize)n);
    close(fd);
    char hex[65];
    sha256_finish(&s, hex);
    return n == 0 && str_eq(str_from_cstr(hex), expected);
}

bool ext_registry_pack(const char *dir, const char *archive, char *error, usize error_cap) {
    // What the folder holds at its top, named one by one: hidden files and what a build
    // leaves behind stay out, and the archive has no "." of its own.
    Array(char *) argv = {0};
    char *head[] = {"tar", "-czf", (char *)archive, "-C", (char *)dir};
    for (u32 i = 0; i < ARRAY_LEN(head); i++) array_push(&argv, head[i]);
    usize fixed = argv.len;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        usize n = strlen(e->d_name);
        if (e->d_name[0] == '.' || (n > 2 && !strcmp(e->d_name + n - 2, ".o"))) continue;
        array_push(&argv, strdup(e->d_name));
    }
    if (d) closedir(d);
    bool some = argv.len > fixed;
    array_push(&argv, NULL);
    bool ok = some && run(argv.items, 300, NULL, NULL);
    for (usize i = fixed; i + 1 < argv.len; i++) free(argv.items[i]);
    array_free(&argv);
    if (!ok) snprintf(error, error_cap, "tar could not write %s", archive);
    return ok;
}

void ext_registry_remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            usize n = strlen(path) + strlen(e->d_name) + 2;
            char *child = malloc(n);
            ASSERT(child);
            snprintf(child, n, "%s/%s", path, e->d_name);
            ext_registry_remove_tree(child);
            free(child);
        }
        if (d) closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

// Every member a plain file or a folder, inside the folder it is unpacked into.
static bool members_ok(const char *archive, Arena *arena, char *error, usize error_cap) {
    Str names, long_list;
    char *list[] = {"tar", "-tzf", (char *)archive, NULL};
    char *verbose[] = {"tar", "-tvzf", (char *)archive, NULL};
    if (!run(list, 60, arena, &names) || !run(verbose, 60, arena, &long_list)) {
        snprintf(error, error_cap, "the archive cannot be read as a .tar.gz");
        return false;
    }
    for (Str rest = names; rest.len;) {
        usize eol = str_find_char(rest, '\n');
        Str name = str_sub(rest, 0, eol == STR_NPOS ? rest.len : eol);
        rest = eol == STR_NPOS ? S("") : str_sub(rest, eol + 1, rest.len);
        if (name.len && (name.ptr[0] == '/' || has_dotdot(name))) {
            snprintf(error, error_cap, "the archive has a member outside its folder: %.*s",
                     (int)MIN(name.len, 200), name.ptr);
            return false;
        }
    }
    // The type is the first letter of the mode: '-' a file, 'd' a folder.
    for (Str rest = long_list; rest.len;) {
        usize eol = str_find_char(rest, '\n');
        Str line = str_sub(rest, 0, eol == STR_NPOS ? rest.len : eol);
        rest = eol == STR_NPOS ? S("") : str_sub(rest, eol + 1, rest.len);
        if (line.len && line.ptr[0] != '-' && line.ptr[0] != 'd') {
            snprintf(error, error_cap, "the archive holds a link or a device: %.*s",
                     (int)MIN(line.len, 200), line.ptr);
            return false;
        }
    }
    return true;
}

// The folder of the unpacked archive that holds extension.json: its top, or its one folder.
static bool find_manifest(const char *top, char *out, usize cap) {
    char path[4200];
    snprintf(path, sizeof path, "%s/extension.json", top);
    if (os_file_info(path).exists) {
        snprintf(out, cap, "%s", top);
        return true;
    }
    DIR *d = opendir(top);
    u32 folders = 0;
    char one[4096] = "";
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", top, e->d_name);
        if (!os_file_info(path).is_dir) continue;
        folders++;
        snprintf(one, sizeof one, "%s", path);
    }
    if (d) closedir(d);
    if (folders != 1) return false;
    snprintf(path, sizeof path, "%s/extension.json", one);
    if (!os_file_info(path).exists) return false;
    snprintf(out, cap, "%s", one);
    return true;
}

bool ext_registry_unpack(const char *archive, Str sha256, Str id, Str version, const char *tmp_dir,
                         char *unpacked, usize unpacked_cap, char *folder, usize folder_cap,
                         char *error, usize error_cap) {
    unpacked[0] = folder[0] = 0;
    if (!digest_ok(archive, sha256)) {
        snprintf(error, error_cap,
                 "the archive is not the one the registry lists: its SHA-256 "
                 "differs");
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    bool ok = members_ok(archive, scratch.arena, error, error_cap);
    char dir[4096];
    snprintf(dir, sizeof dir, "%s/wye-extension-XXXXXX", tmp_dir);
    if (ok && !mkdtemp(dir)) {
        snprintf(error, error_cap, "cannot make a folder in %s", tmp_dir);
        ok = false;
    }
    if (ok) {
        snprintf(unpacked, unpacked_cap, "%s", dir);
        char *tar[] = {"tar", "-xzf", (char *)archive, "-C", dir, NULL};
        if (!run(tar, 300, NULL, NULL)) {
            snprintf(error, error_cap, "the archive cannot be unpacked");
            ok = false;
        } else if (!find_manifest(dir, folder, folder_cap)) {
            snprintf(error, error_cap, "the archive holds no extension.json");
            ok = false;
        }
    }
    if (ok) {
        // The manifest must be what the index announced.
        char manifest_path[4200];
        snprintf(manifest_path, sizeof manifest_path, "%s/extension.json", folder);
        Str text;
        char why[200];
        Extension *ext = os_read_file(scratch.arena, manifest_path, &text)
                             ? extension_parse(text, why, sizeof why)
                             : NULL;
        if (!ext) {
            snprintf(error, error_cap, "its extension.json is not valid");
            ok = false;
        } else if (!str_eq(ext->id, id) || ext_version_compare(ext->version, version) != 0) {
            snprintf(error, error_cap, "the archive holds %.*s %.*s, not %.*s %.*s",
                     STR_ARG(ext->id), STR_ARG(ext->version), STR_ARG(id), STR_ARG(version));
            ok = false;
        }
        extension_free(ext);
    }
    scratch_end(scratch);
    return ok;
}
