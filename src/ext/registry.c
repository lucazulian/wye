#include "ext/registry.h"

#include "base/array.h"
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
    return text_cmp(a->id, b->id);
}

bool ext_registry_parse(Str json, Arena *arena, RegistryEntry **out, u32 *count, char *error,
                        usize error_cap) {
    *out = NULL;
    *count = 0;
    const JsonValue *root = json_parse(arena, json, NULL);
    const JsonValue *list = json_get(root, "extensions");
    if (!list || list->type != JSON_ARRAY) {
        snprintf(error, error_cap, "not an index of extensions: no \"extensions\" list");
        return false;
    }
    *out = arena_alloc_n(arena, RegistryEntry, list->item_count + 1);
    u32 n = 0;
    for (u32 i = 0; i < list->item_count; i++) {
        const JsonValue *e = list->items[i];
        RegistryEntry r = {.id = line_of(json_get(e, "id"), 64),
                           .name = line_of(json_get(e, "name"), 100),
                           .version = line_of(json_get(e, "version"), 64),
                           .description = line_of(json_get(e, "description"), 600),
                           .archive = line_of(json_get(e, "archive"), 2000),
                           .sha256 = json_str(json_get(e, "sha256"), S("")),
                           .native = json_bool(json_get(e, "native"), false)};
        if (!extension_id_ok(r.id) || !ext_version_valid(r.version) || !sha256_ok(r.sha256) ||
            !r.archive.len)
            continue;
        if (!r.name.len) r.name = r.id;
        // The same id again: the higher version stays.
        u32 k = 0;
        while (k < n && !str_eq((*out)[k].id, r.id)) k++;
        if (k < n) {
            if (ext_version_compare(r.version, (*out)[k].version) > 0) (*out)[k] = r;
            continue;
        }
        (*out)[n++] = r;
    }
    if (n) qsort(*out, n, sizeof **out, entry_cmp);
    *count = n;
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

Str ext_disabled_write(Arena *arena, const Str *ids, u32 count) {
    ByteBuf b = {0};
    JsonWriter w = json_writer(&b);
    json_begin_object(&w);
    json_key(&w, "disabled");
    json_begin_array(&w);
    for (u32 i = 0; i < count; i++) json_write_str(&w, ids[i]);
    json_end_array(&w);
    json_end_object(&w);
    array_push(&b, '\n');
    Str s = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
    return s;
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
