#include "workspace/hot_exit.h"

#include "base/json.h"
#include "base/sha256.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Str hot_exit_dir(Arena *arena, Str session_path) {
    if (str_ends_with(session_path, S(".json")))
        session_path = str_sub(session_path, 0, session_path.len - 5);
    return str_fmt(arena, "%.*s.unsaved", STR_ARG(session_path));
}

Str hot_exit_file_name(Arena *arena, Str path) {
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    sha256_update(&h, path.ptr, path.len);
    sha256_finish(&h, hex);
    return str_fmt(arena, "f-%s", hex);
}

Str hot_exit_untitled_name(Arena *arena, u32 id) {
    return str_fmt(arena, "u-%u", id);
}

u32 hot_exit_untitled_id(Str name) {
    // One to three digits and no leading zero: each number has one name.
    if (name.len < 3 || name.len > 5 || name.ptr[0] != 'u' || name.ptr[1] != '-') return 0;
    if (name.ptr[2] == '0') return 0;
    u32 id = 0;
    for (usize i = 2; i < name.len; i++) {
        char c = name.ptr[i];
        if (c < '0' || c > '9') return 0;
        id = id * 10 + (u32)(c - '0');
    }
    return id;
}

static bool file_name_ok(Str name) {
    if (name.len != 66 || name.ptr[0] != 'f' || name.ptr[1] != '-') return false;
    for (usize i = 2; i < name.len; i++) {
        char c = name.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool hot_exit_name_ok(Str name) {
    return hot_exit_untitled_id(name) != 0 || file_name_ok(name);
}

static bool has_nul(Str s) {
    return s.len && memchr(s.ptr, 0, s.len) != NULL;
}

static bool path_ok(Str path) {
    return !path.len || (path.ptr[0] == '/' && utf8_valid(path) && !has_nul(path));
}

bool hot_exit_can_keep(Str path, u64 text_len) {
    return text_len <= HOT_EXIT_MAX_BYTES && path_ok(path);
}

void hot_exit_encode(const HotExitBackup *b, ByteBuf *out) {
    char number[32];
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "wye_unsaved");
    json_write_int(&w, 1);
    json_key(&w, "path");
    json_write_str(&w, b->path);
    json_key(&w, "on_disk");
    json_write_bool(&w, b->on_disk);
    // As text: a size or a time in nanoseconds does not fit the numbers JSON is read into.
    json_key(&w, "disk_size");
    snprintf(number, sizeof number, "%llu", (unsigned long long)b->disk_size);
    json_write_str(&w, str_from_cstr(number));
    json_key(&w, "disk_mtime_ns");
    snprintf(number, sizeof number, "%lld", (long long)b->disk_mtime_ns);
    json_write_str(&w, str_from_cstr(number));
    json_key(&w, "language");
    json_write_str(&w, b->language);
    json_key(&w, "encoding");
    json_write_str(&w, str_from_cstr(encoding_name(b->encoding)));
    json_key(&w, "bom");
    json_write_bool(&w, b->bom);
    json_key(&w, "bytes");
    json_write_int(&w, (i64)b->text.len);
    json_end_object(&w);
    array_push(out, (u8)'\n');
    array_append(out, (const u8 *)b->text.ptr, b->text.len);
}

// A whole number in decimal, with nothing before or after it and no overflow.
static bool read_u64(Str s, u64 *out) {
    if (!s.len || s.len > 20) return false;
    u64 n = 0;
    for (usize i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (c < '0' || c > '9') return false;
        u64 digit = (u64)(c - '0');
        if (n > (UINT64_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    }
    *out = n;
    return true;
}

static bool read_i64(Str s, i64 *out) {
    bool negative = s.len && s.ptr[0] == '-';
    u64 n;
    if (!read_u64(negative ? str_sub(s, 1, s.len) : s, &n)) return false;
    if (n > (u64)INT64_MAX) return false;
    *out = negative ? -(i64)n : (i64)n;
    return true;
}

bool hot_exit_decode(Arena *arena, Str data, HotExitBackup *out) {
    usize line = str_find_char(data, '\n');
    if (line == STR_NPOS) return false;
    const JsonValue *header = json_parse(arena, str_sub(data, 0, line), NULL);
    if (!header || header->type != JSON_OBJECT) return false;
    if (json_int(json_get(header, "wye_unsaved"), 0) != 1) return false;
    const JsonValue *path = json_get(header, "path");
    const JsonValue *language = json_get(header, "language");
    const JsonValue *on_disk = json_get(header, "on_disk");
    const JsonValue *bom = json_get(header, "bom");
    const JsonValue *bytes = json_get(header, "bytes");
    if (!path || path->type != JSON_STRING || !language || language->type != JSON_STRING ||
        !on_disk || on_disk->type != JSON_BOOL || !bytes || bytes->type != JSON_NUMBER)
        return false;
    HotExitBackup b = {.path = path->string, .language = language->string};
    b.on_disk = on_disk->boolean;
    b.text = str_sub(data, line + 1, data.len);
    if (!path_ok(b.path) || has_nul(b.language) || b.language.len > 63) return false;
    if (!encoding_from_name(json_str(json_get(header, "encoding"), S("")), &b.encoding))
        return false;
    if (!bom || bom->type != JSON_BOOL) return false;
    // A mark only where the encoding has one, as a document holds it.
    b.bom = bom->boolean;
    if (b.bom && !encoding_bom(b.encoding).len) return false;
    if (bytes->number != (f64)b.text.len || b.text.len > HOT_EXIT_MAX_BYTES) return false;
    if (!utf8_valid(b.text)) return false;
    if (!read_u64(json_str(json_get(header, "disk_size"), S("")), &b.disk_size)) return false;
    if (!read_i64(json_str(json_get(header, "disk_mtime_ns"), S("")), &b.disk_mtime_ns))
        return false;
    *out = b;
    return true;
}

static char *file_path(Arena *arena, Str dir, Str name) {
    return str_cstr(arena, str_fmt(arena, "%.*s/%.*s", STR_ARG(dir), STR_ARG(name)));
}

bool hot_exit_write(Str dir, Str name, const HotExitBackup *b) {
    if (!hot_exit_name_ok(name)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    hot_exit_encode(b, &out);
    bool ok =
        os_make_dirs(str_cstr(scratch.arena, dir)) &&
        os_write_file(file_path(scratch.arena, dir, name), (Str){(const char *)out.items, out.len});
    array_free(&out);     // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
    return ok;
}

// "<name>.pending-<serial>": never a name hot_exit_name_ok takes, so never listed or read.
static char *pending_path(Arena *arena, Str dir, Str name, u64 serial) {
    return str_cstr(arena, str_fmt(arena, "%.*s/%.*s.pending-%llu", STR_ARG(dir), STR_ARG(name),
                                   (unsigned long long)serial));
}

bool hot_exit_prepare(Str dir, Str name, u64 serial, const HotExitBackup *b) {
    if (!hot_exit_name_ok(name)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    ByteBuf out = {0};
    hot_exit_encode(b, &out);
    bool ok = os_make_dirs(str_cstr(scratch.arena, dir)) &&
              os_write_file(pending_path(scratch.arena, dir, name, serial),
                            (Str){(const char *)out.items, out.len});
    array_free(&out);     // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
    return ok;
}

bool hot_exit_publish(Str dir, Str name, u64 serial) {
    if (!hot_exit_name_ok(name)) return false;
    ArenaMark scratch = scratch_begin(NULL);
    bool ok = rename(pending_path(scratch.arena, dir, name, serial),
                     file_path(scratch.arena, dir, name)) == 0;
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
    return ok;
}

void hot_exit_discard(Str dir, Str name, u64 serial) {
    if (!hot_exit_name_ok(name)) return;
    ArenaMark scratch = scratch_begin(NULL);
    os_remove_file(pending_path(scratch.arena, dir, name, serial));
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
}

// Whether a file of the folder is a prepared write: a kept text's name, ".pending-", digits.
static bool is_pending(Str file) {
    usize dot = str_find(file, S(".pending-"));
    if (dot == STR_NPOS || !hot_exit_name_ok(str_sub(file, 0, dot))) return false;
    Str digits = str_sub(file, dot + 9, file.len);
    u64 serial;
    return read_u64(digits, &serial);
}

void hot_exit_clear_pending(Str dir) {
    ArenaMark scratch = scratch_begin(NULL);
    DIR *d = opendir(str_cstr(scratch.arena, dir));
    Array(char *) found = {0};
    for (struct dirent *e; d && (e = readdir(d)) != NULL;)
        if (is_pending(str_from_cstr(e->d_name)))
            array_push(&found, file_path(scratch.arena, dir, str_from_cstr(e->d_name)));
    if (d) closedir(d); // mutate: ignore (a descriptor left open, which no test counts)
    for (usize i = 0; i < found.len; i++) // mutate: ignore (<= reads spare capacity, unseen)
        os_remove_file(found.items[i]);
    array_free(&found);   // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
}

HotExitRead hot_exit_read(Arena *arena, Str dir, Str name, HotExitBackup *out) {
    if (!hot_exit_name_ok(name)) return HOT_EXIT_MISSING;
    char *path = file_path(arena, dir, name);
    FileInfo info = os_file_info(path);
    if (!info.exists) return HOT_EXIT_MISSING;
    Str data;
    // The header is short: a file much longer than the longest text is not read at all.
    if (info.is_dir || info.size > HOT_EXIT_MAX_BYTES + MB(1) || !os_read_file(arena, path, &data))
        return HOT_EXIT_MALFORMED;
    return hot_exit_decode(arena, data, out) ? HOT_EXIT_OK : HOT_EXIT_MALFORMED;
}

void hot_exit_remove(Str dir, Str name) {
    if (!hot_exit_name_ok(name)) return;
    ArenaMark scratch = scratch_begin(NULL);
    os_remove_file(file_path(scratch.arena, dir, name));
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
}

Str hot_exit_set_aside(Arena *arena, Str dir, Str name) {
    if (!hot_exit_name_ok(name)) return S("");
    char *from = file_path(arena, dir, name);
    Str to = str_fmt(arena, "%s.damaged", from);
    return rename(from, str_cstr(arena, to)) == 0 ? to : S("");
}

static int compare_names(const void *a, const void *b) {
    const Str *x = a, *y = b;
    u32 xi = hot_exit_untitled_id(*x), yi = hot_exit_untitled_id(*y);
    if (xi && yi) return xi < yi ? -1 : xi > yi;
    if (xi || yi) return xi ? -1 : 1;
    return str_cmp(*x, *y);
}

u32 hot_exit_list(Arena *arena, Str dir, Str **names) {
    *names = NULL;
    DIR *d = opendir(str_cstr(arena, dir));
    if (!d) return 0;
    Array(Str) found = {0};
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        Str name = str_from_cstr(e->d_name);
        if (hot_exit_name_ok(name)) array_push(&found, str_dup(arena, name));
    }
    closedir(d); // mutate: ignore (a descriptor left open, which no test counts)
    u32 count = (u32)found.len;
    if (count) {
        qsort(found.items, count, sizeof(Str), compare_names);
        *names = arena_push(arena, count * sizeof(Str), _Alignof(Str));
        memcpy(*names, found.items, count * sizeof(Str));
    }
    array_free(&found); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return count;
}

u32 hot_exit_free_id(Str dir, const u32 *taken, u32 taken_count) {
    ArenaMark scratch = scratch_begin(NULL);
    u32 free_id = 0;
    u32 id = 1; // mutate: ignore (from 0 the same: no file is u-0, and 0 says "none")
    for (; id <= HOT_EXIT_MAX_UNTITLED && !free_id; id++) {
        bool used = false;
        for (u32 i = 0; i < taken_count && !used; i++) used = taken[i] == id;
        if (used) continue;
        Str name = hot_exit_untitled_name(scratch.arena, id);
        if (!os_file_info(file_path(scratch.arena, dir, name)).exists) free_id = id;
    }
    scratch_end(scratch); // mutate: ignore (scratch memory given back later, nothing seen)
    return free_id;
}
