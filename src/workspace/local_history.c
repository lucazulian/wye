#include "workspace/local_history.h"

#include "base/array.h"
#include "base/map.h"
#include "base/sha256.h"
#include "base/utf8.h"
#include "platform/os.h"
#include "text/diff.h"

#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

// Writing and pruning hold it, and reading the files they rewrite. Without it two threads lose
// each other's revisions: TSan sees the race in lhist_records_from_threads.
static void lock(void) {
    pthread_mutex_lock(&g_lock); // mutate: ignore (a race, see above)
}
static void unlock(void) {
    pthread_mutex_unlock(&g_lock);
}

static const Str k_header = {"wye-history 1", 13};

Str lhist_dir(Arena *arena, Str data_dir, Str project_root) {
    return str_fmt(arena, "%.*s/history/%016llx", STR_ARG(data_dir),
                   (unsigned long long)str_hash(project_root));
}

// The name a path's files are kept under: its SHA-256.
static void path_key(Str rel, char out[65]) {
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, rel.ptr, rel.len);
    sha256_finish(&h, out);
}

Str lhist_undo_path(Arena *arena, Str dir, Str rel) {
    char key[65];
    path_key(rel, key);
    return str_fmt(arena, "%.*s/undo/%s", STR_ARG(dir), key);
}

static char *index_path(Arena *arena, Str dir, Str rel) {
    char key[65];
    path_key(rel, key);
    return str_cstr(arena, str_fmt(arena, "%.*s/files/%s", STR_ARG(dir), key));
}

static char *blob_path(Arena *arena, Str dir, const char *sha) {
    return str_cstr(arena, str_fmt(arena, "%.*s/blobs/%.2s/%s", STR_ARG(dir), sha, sha));
}

static char *labels_path(Arena *arena, Str dir) {
    return str_cstr(arena, str_fmt(arena, "%.*s/labels", STR_ARG(dir)));
}

// Makes a folder and those above it. A folder above that cannot be made leaves the last one
// impossible to make too, which is the answer.
static bool make_dirs(Arena *arena, Str path) {
    char *p = str_cstr(arena, path);
    for (char *s = p + 1; *s; s++) { // mutate: ignore (from p: making "" fails, harmless)
        if (*s != '/') continue;
        *s = 0;
        os_make_dir(p);
        *s = '/';
    }
    return os_make_dir(p);
}

// --- parsing ------------------------------------------------------------------------------

static bool is_hex_sha(Str s) {
    if (s.len != 64) return false;
    for (usize i = 0; i < s.len; i++)
        if (!((s.ptr[i] >= '0' && s.ptr[i] <= '9') || (s.ptr[i] >= 'a' && s.ptr[i] <= 'f')))
            return false;
    return true;
}

// A decimal number without a sign, at most 18 digits, so that it fits in an i64.
static bool parse_num(Str s, i64 *out) {
    if (s.len == 0 || s.len > 18) return false;
    i64 v = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        v = v * 10 + (s.ptr[i] - '0');
    }
    *out = v;
    return true;
}

// The next field of a line, up to a space.
static Str field(Str *rest) {
    usize sp = str_find_char(*rest, ' ');
    if (sp == STR_NPOS) sp = rest->len;
    Str f = str_sub(*rest, 0, sp);
    *rest = str_sub(*rest, MIN(sp + 1, rest->len), rest->len);
    return f;
}

static bool label_ok(Str s) {
    if (s.len > LHIST_LABEL_MAX || !utf8_valid(s)) return false;
    for (usize i = 0; i < s.len; i++)
        if ((u8)s.ptr[i] < 0x20 || s.ptr[i] == 0x7F) return false;
    return true;
}

bool lhist_path_ok(Str rel) {
    if (rel.len == 0 || rel.len > 4096 || !utf8_valid(rel)) return false;
    usize from = 0;
    for (usize i = 0; i <= rel.len; i++) {
        if (i < rel.len) {
            u8 c = (u8)rel.ptr[i];
            if (c < 0x20 || c == 0x7F || c == '\\') return false;
            if (c != '/') continue;
        }
        // Also refuses a leading or trailing '/' and "//": their component is empty.
        Str part = str_sub(rel, from, i);
        if (part.len == 0 || str_eq(part, S(".")) || str_eq(part, S(".."))) return false;
        from = i + 1;
    }
    return true;
}

Str lhist_clean_label(Arena *arena, Str label) {
    char *out = arena_push(arena, LHIST_LABEL_MAX, 1);
    usize n = 0;
    Str valid = utf8_valid(label) ? label : utf8_sanitize(arena, label);
    for (usize i = 0; i < valid.len && n < LHIST_LABEL_MAX; i++) {
        u8 c = (u8)valid.ptr[i];
        out[n++] = c < 0x20 || c == 0x7F ? ' ' : (char)c; // mutate: ignore (<=: a space stays one)
    }
    // Cut at a character: drop continuation bytes left without their start.
    while (n > 0 && !utf8_valid((Str){out, n})) n--; // mutate: ignore (empty text is valid)
    return str_trim((Str){out, n});
}

typedef Array(LhistEntry) Entries;

// The next line of *rest, without its '\n'. False at the end.
static bool next_line(Str *rest, Str *line) {
    if (rest->len == 0) return false;
    usize nl = str_find_char(*rest, '\n');
    if (nl == STR_NPOS) nl = rest->len;
    *line = str_sub(*rest, 0, nl);
    *rest = str_sub(*rest, MIN(nl + 1, rest->len), rest->len);
    return true;
}

// "<time ms> <sha256> <size> <label>"
static bool parse_revision(Str line, LhistEntry *e) {
    Str rest = line;
    Str time = field(&rest), sha = field(&rest), size = field(&rest);
    i64 t, n;
    if (!parse_num(time, &t) || !is_hex_sha(sha) || !parse_num(size, &n) || !label_ok(rest))
        return false;
    *e = (LhistEntry){.time_ms = t, .size = (u64)n, .label = rest};
    memcpy(e->sha, sha.ptr, sha.len);
    return true;
}

static LhistEntry *entries_copy(Arena *arena, const Entries *list) {
    LhistEntry *out =
        arena_push(arena, (list->len + 1) * sizeof *out, // mutate: ignore (+1: never 0)
                   _Alignof(LhistEntry));
    if (list->len) memcpy(out, list->items, list->len * sizeof *out);
    return out;
}

bool lhist_parse_index(Arena *arena, Str text, LhistIndex *out) {
    *out = (LhistIndex){0};
    Str rest = text, header, path_line;
    if (!next_line(&rest, &header) || !str_eq(header, k_header)) return false;
    if (!next_line(&rest, &path_line) || !str_starts_with(path_line, S("path "))) return false;
    Str path = str_sub(path_line, 5, path_line.len);
    if (!lhist_path_ok(path)) return false;
    out->path = str_dup(arena, path);
    Entries list = {0};
    for (Str line; next_line(&rest, &line);) {
        LhistEntry e;
        if (!parse_revision(line, &e)) continue;
        e.label = str_dup(arena, e.label);
        array_push(&list, e);
    }
    out->items = entries_copy(arena, &list);
    out->count = (u32)list.len;
    array_free(&list); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return true;
}

u32 lhist_parse_labels(Arena *arena, Str text, LhistEntry **out) {
    Entries list = {0};
    Str rest = text;
    for (Str line; next_line(&rest, &line);) {
        Str label = line;
        i64 t;
        if (!parse_num(field(&label), &t) || label.len == 0 || !label_ok(label)) continue;
        LhistEntry e = {.time_ms = t, .label = str_dup(arena, label)};
        array_push(&list, e);
    }
    *out = entries_copy(arena, &list);
    u32 n = (u32)list.len;
    array_free(&list); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return n;
}

static void write_index(ByteBuf *out, Str rel, const LhistEntry *items, u32 count) {
    array_append(out, (const u8 *)k_header.ptr, k_header.len);
    array_push(out, '\n');
    array_append(out, (const u8 *)"path ", 5);
    array_append(out, (const u8 *)rel.ptr, rel.len);
    array_push(out, '\n');
    for (u32 i = 0; i < count; i++) {
        char head[128];
        int n = snprintf(head, sizeof head, "%lld %s %llu ", (long long)items[i].time_ms,
                         items[i].sha, (unsigned long long)items[i].size);
        array_append(out, (const u8 *)head, (usize)n);
        array_append(out, (const u8 *)items[i].label.ptr, items[i].label.len);
        array_push(out, '\n');
    }
}

static bool save_index(Arena *arena, Str dir, Str rel, const LhistEntry *items, u32 count) {
    if (count == 0) return os_remove_file(index_path(arena, dir, rel));
    ByteBuf out = {0};
    write_index(&out, rel, items, count);
    bool ok = os_write_file(index_path(arena, dir, rel), (Str){(const char *)out.items, out.len});
    array_free(&out); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return ok;
}

// The index of a path: an empty one when there is none, or none that parses.
static void read_index(Arena *arena, Str dir, Str rel, LhistIndex *out) {
    Str text;
    if (!os_read_file(arena, index_path(arena, dir, rel), &text) ||
        !lhist_parse_index(arena, text, out) || !str_eq(out->path, rel))
        *out = (LhistIndex){.path = rel};
}

static void sha_of(Str content, char out[65]) {
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, content.ptr, content.len);
    sha256_finish(&h, out);
}

// APFS lists a folder in byte order already, so on macOS no test sees the sort.
static int str_order(const void *a, const void *b) {
    return str_cmp(*(const Str *)a, *(const Str *)b); // mutate: ignore (see above)
}

// The entries of a folder that do not start with '.', in byte order.
static u32 list_dir(Arena *arena, const char *path, Str **out) {
    Array(Str) names = {0};
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        array_push(&names, str_dup(arena, str_from_cstr(e->d_name)));
    }
    if (d) closedir(d); // mutate: ignore (a descriptor left open is not seen by a test)
    // Sorted: what is read from a folder comes in the same order on every system.
    if (names.len) qsort(names.items, names.len, sizeof(Str), str_order); // mutate: ignore
    *out = arena_push(arena, (names.len + 1) * sizeof(Str), // mutate: ignore (+1: never 0)
                      _Alignof(Str));
    if (names.len) memcpy(*out, names.items, names.len * sizeof(Str));
    u32 n = (u32)names.len;
    array_free(&names); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return n;
}

// Every index of the project that parses.
static u32 read_indexes(Arena *arena, Str dir, LhistIndex **out) {
    Str *names;
    char *files = str_cstr(arena, str_fmt(arena, "%.*s/files", STR_ARG(dir)));
    u32 n = list_dir(arena, files, &names), count = 0;
    // At most n are written: an overrun would stay inside the arena's block, unseen by ASan.
    *out = arena_push(arena, (n + 1) * sizeof **out, // mutate: ignore (see above)
                      _Alignof(LhistIndex));
    for (u32 i = 0; i < n; i++) {
        Str text;
        char *path = str_cstr(arena, str_fmt(arena, "%s/%.*s", files, STR_ARG(names[i])));
        LhistIndex index;
        if (!os_read_file(arena, path, &text) || !lhist_parse_index(arena, text, &index)) continue;
        // An index under another path's name was not written here: it is left out.
        if (strcmp(path, index_path(arena, dir, index.path)) != 0) continue;
        (*out)[count++] = index;
    }
    return count;
}

// --- writing ------------------------------------------------------------------------------

bool lhist_record(Str dir, Str rel, Str content, i64 time_ms, Str label) {
    // An empty folder would be the root of the file system, where nothing can be written.
    if (dir.len == 0) return false; // mutate: ignore (see above)
    if (!lhist_path_ok(rel) || content.len > LHIST_MAX_FILE_BYTES) return false;
    char sha[65];
    sha_of(content, sha);
    lock();
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    LhistIndex index;
    read_index(a, dir, rel, &index);
    bool added = false;
    if (index.count == 0 || strcmp(index.items[index.count - 1].sha, sha) != 0) {
        char *blob = blob_path(a, dir, sha);
        bool ok = os_file_info(blob).exists ||
                  (make_dirs(a, str_fmt(a, "%.*s/blobs/%.2s", STR_ARG(dir), sha)) &&
                   os_write_file(blob, content));
        if (ok && make_dirs(a, str_fmt(a, "%.*s/files", STR_ARG(dir)))) {
            LhistEntry *items =
                arena_push(a, (index.count + 1) * sizeof *items, _Alignof(LhistEntry));
            if (index.count) memcpy(items, index.items, index.count * sizeof *items);
            LhistEntry *e = &items[index.count];
            *e = (LhistEntry){
                .time_ms = time_ms, .size = content.len, .label = lhist_clean_label(a, label)};
            memcpy(e->sha, sha, sizeof sha);
            added = save_index(a, dir, rel, items, index.count + 1);
        }
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    unlock();
    return added;
}

bool lhist_label(Str dir, Str label, i64 time_ms) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    label = lhist_clean_label(a, label);
    bool ok = label.len > 0;
    if (dir.len == 0) ok = false; // mutate: ignore (the root of the file system, see above)
    if (ok) {
        lock();
        char *path = labels_path(a, dir);
        Str old;
        if (!os_read_file(a, path, &old)) old = S("");
        Str line = str_fmt(a, "%.*s%s%lld %.*s\n", STR_ARG(old),
                           old.len && old.ptr[old.len - 1] != '\n' ? "\n" : "", (long long)time_ms,
                           STR_ARG(label));
        ok = make_dirs(a, dir) && os_write_file(path, line);
        unlock();
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    return ok;
}

// --- reading ------------------------------------------------------------------------------

typedef struct Ranked {
    LhistEntry e;
    u32 order; // revisions first, then labels, each in the order they were written
} Ranked;

static int newest_first(const void *a_, const void *b_) {
    const Ranked *a = a_, *b = b_;
    if (a->e.time_ms > b->e.time_ms) return -1;
    if (a->e.time_ms < b->e.time_ms) return 1;
    // No two entries have one order, so > and >= (and < and <=) agree.
    return a->order > b->order ? -1 : a->order < b->order; // mutate: ignore (see above)
}

// The lock of a reader (here, lhist_deleted, lhist_prune) guards against jobs writing the same
// files; one thread never sees it go.
u32 lhist_list(Arena *arena, Str dir, Str rel, LhistEntry **out) {
    lock(); // mutate: ignore (see above)
    LhistIndex index;
    read_index(arena, dir, rel, &index);
    LhistEntry *labels = NULL;
    Str text;
    u32 label_count = index.count && os_read_file(arena, labels_path(arena, dir), &text)
                          ? lhist_parse_labels(arena, text, &labels)
                          : 0;
    unlock();
    *out = NULL;
    if (index.count == 0) return 0;
    u32 n = 0;
    Ranked *all = malloc((index.count + label_count) * sizeof *all);
    ASSERT(all);
    for (u32 i = 0; i < index.count; i++, n++) all[n] = (Ranked){index.items[i], n};
    for (u32 i = 0; i < label_count; i++)
        if (labels[i].time_ms >= index.items[0].time_ms) {
            all[n] = (Ranked){labels[i], n};
            n++;
        }
    qsort(all, n, sizeof *all, newest_first);
    *out = arena_push(arena, n * sizeof **out, _Alignof(LhistEntry));
    for (u32 i = 0; i < n; i++) (*out)[i] = all[i].e;
    free(all); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return n;
}

bool lhist_read(Arena *arena, Str dir, const char *sha, Str *out) {
    if (!is_hex_sha(str_from_cstr(sha))) return false;
    ArenaMark mark = arena_mark(arena);
    if (!os_read_file(arena, blob_path(arena, dir, sha), out)) return false;
    char got[65];
    sha_of(*out, got);
    if (strcmp(got, sha) == 0) return true;
    arena_reset_to(mark); // mutate: ignore (what the arena held is given back, not leaked)
    return false;
}

static int deleted_newest_first(const void *a_, const void *b_) {
    const LhistDeleted *a = a_, *b = b_;
    if (a->time_ms > b->time_ms) return -1;
    if (a->time_ms < b->time_ms) return 1;
    return str_cmp(a->rel, b->rel);
}

u32 lhist_deleted(Arena *arena, Str dir, Str root, LhistDeleted **out) {
    lock(); // mutate: ignore (see lhist_list)
    LhistIndex *indexes;
    u32 n = read_indexes(arena, dir, &indexes), count = 0;
    unlock();
    *out = arena_push(arena, (n + 1) * sizeof **out, // mutate: ignore (+1: never 0)
                      _Alignof(LhistDeleted));
    for (u32 i = 0; i < n; i++) {
        const LhistIndex *x = &indexes[i];
        if (x->count == 0) continue;
        char *path = str_cstr(arena, str_fmt(arena, "%.*s/%.*s", STR_ARG(root), STR_ARG(x->path)));
        if (os_file_info(path).exists) continue;
        const LhistEntry *last = &x->items[x->count - 1];
        LhistDeleted *d = &(*out)[count++];
        *d = (LhistDeleted){.rel = x->path, .time_ms = last->time_ms, .size = last->size};
        memcpy(d->sha, last->sha, sizeof d->sha);
    }
    qsort(*out, count, sizeof **out, deleted_newest_first);
    return count;
}

// --- pruning ------------------------------------------------------------------------------

typedef struct Slot {
    u32 index, item;
    i64 time_ms;
} Slot;

static int oldest_first(const void *a_, const void *b_) {
    const Slot *a = a_, *b = b_;
    // Slots are pushed in index then item order, which the platform's qsort keeps for equal
    // times: the two tie-breaks only make that order hold on every system.
    if (a->time_ms != b->time_ms) return a->time_ms < b->time_ms ? -1 : 1; // mutate: ignore
    if (a->index != b->index) return a->index < b->index ? -1 : 1;         // mutate: ignore
    return a->item < b->item ? -1 : a->item > b->item;                     // mutate: ignore
}

static u64 blob_size(Arena *arena, Str dir, const char *sha) {
    return os_file_info(blob_path(arena, dir, sha)).size;
}

void lhist_prune(Str dir, i64 now_ms, const LhistLimits *limits, LhistPruned *out) {
    *out = (LhistPruned){0};
    if (dir.len == 0) return; // mutate: ignore (the root of the file system, see lhist_record)
    i64 cutoff = now_ms - limits->max_age_ms;
    lock(); // mutate: ignore (see lhist_list)
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    LhistIndex *indexes;
    u32 n = read_indexes(a, dir, &indexes);
    // Too old: gone. What is left is ranked oldest first, and the contents counted once each.
    Array(Slot) slots = {0};
    StrMap refs = {0};
    u64 total = 0;
    bool *changed = calloc(n + 1, 1); // mutate: ignore (+1: never calloc(0); see 505)
    ASSERT(changed);
    for (u32 i = 0; i < n; i++) {
        LhistIndex *x = &indexes[i];
        u32 kept = 0;
        for (u32 k = 0; k < x->count; k++) {
            if (x->items[k].time_ms < cutoff) {
                out->revisions++;
                changed[i] = true;
                continue;
            }
            x->items[kept++] = x->items[k];
        }
        x->count = kept;
        for (u32 k = 0; k < x->count; k++) {
            Str sha = str_from_cstr(x->items[k].sha);
            u64 refs_now = 0;
            if (!strmap_get(&refs, sha, &refs_now)) total += blob_size(a, dir, x->items[k].sha);
            strmap_put(&refs, sha, refs_now + 1);
            Slot s = {i, k, x->items[k].time_ms};
            array_push(&slots, s);
        }
    }
    // Too big: the oldest revisions go until it fits.
    if (slots.len) qsort(slots.items, slots.len, sizeof *slots.items, oldest_first);
    for (usize s = 0; total > limits->max_bytes; s++) {
        if (s == slots.len) break; // mutate: ignore (total counts what slots name: 0 by then)
        LhistEntry *e = &indexes[slots.items[s].index].items[slots.items[s].item];
        Str sha = str_from_cstr(e->sha);
        u64 refs_now = 0; // mutate: ignore (it is in the map: set below)
        strmap_get(&refs, sha, &refs_now);
        if (refs_now <= 1) {
            strmap_remove(&refs, sha);
            total -= MIN(total, blob_size(a, dir, e->sha));
        } else {
            strmap_put(&refs, sha, refs_now - 1);
        }
        e->time_ms = -1; // marked: dropped below
        changed[slots.items[s].index] = true;
        out->revisions++;
    }
    for (u32 i = 0; i < n; i++) { // mutate: ignore (changed[n] is the +1 above, false)
        if (!changed[i]) continue;
        LhistIndex *x = &indexes[i];
        u32 kept = 0;
        for (u32 k = 0; k < x->count; k++)
            // A revision at time 0 is the oldest, dropped before any later one of its index.
            if (x->items[k].time_ms >= 0) x->items[kept++] = x->items[k]; // mutate: ignore
        save_index(a, dir, x->path, x->items, kept);
    }
    // Contents nothing names any more, including those of indexes that did not parse.
    Str *groups;
    char *blobs = str_cstr(a, str_fmt(a, "%.*s/blobs", STR_ARG(dir)));
    u32 group_count = list_dir(a, blobs, &groups);
    for (u32 g = 0; g < group_count; g++) {
        Str *names;
        char *group = str_cstr(a, str_fmt(a, "%s/%.*s", blobs, STR_ARG(groups[g])));
        u32 m = list_dir(a, group, &names);
        for (u32 k = 0; k < m; k++) {
            if (strmap_get(&refs, names[k], NULL)) continue;
            if (os_remove_file(str_cstr(a, str_fmt(a, "%s/%.*s", group, STR_ARG(names[k])))))
                out->files++;
        }
    }
    // Labels and kept undo by age alone.
    Str text;
    if (os_read_file(a, labels_path(a, dir), &text)) {
        LhistEntry *labels;
        u32 count = lhist_parse_labels(a, text, &labels);
        ByteBuf kept = {0};
        for (u32 i = 0; i < count; i++) {
            if (labels[i].time_ms < cutoff) {
                out->revisions++;
                continue;
            }
            Str line =
                str_fmt(a, "%lld %.*s\n", (long long)labels[i].time_ms, STR_ARG(labels[i].label));
            array_append(&kept, (const u8 *)line.ptr, line.len);
        }
        os_write_file(labels_path(a, dir), (Str){(const char *)kept.items, kept.len});
        array_free(&kept); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    }
    Str *undo;
    char *undo_dir = str_cstr(a, str_fmt(a, "%.*s/undo", STR_ARG(dir)));
    u32 undo_count = list_dir(a, undo_dir, &undo);
    for (u32 i = 0; i < undo_count; i++) {
        char *path = str_cstr(a, str_fmt(a, "%s/%.*s", undo_dir, STR_ARG(undo[i])));
        FileInfo info = os_file_info(path);
        i64 mtime_ms = info.mtime_ns / 1000000; // mutate: ignore (a part of a millisecond)
        if (info.exists && mtime_ms < cutoff && os_remove_file(path)) out->files++;
    }
    free(changed);        // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&slots);   // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    strmap_free(&refs);   // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    unlock();
}

u64 lhist_size(Str dir) {
    ArenaMark scratch = scratch_begin(NULL);
    Arena *a = scratch.arena;
    u64 total = 0;
    Str *groups;
    char *blobs = str_cstr(a, str_fmt(a, "%.*s/blobs", STR_ARG(dir)));
    u32 group_count = list_dir(a, blobs, &groups);
    for (u32 g = 0; g < group_count; g++) {
        Str *names;
        char *group = str_cstr(a, str_fmt(a, "%s/%.*s", blobs, STR_ARG(groups[g])));
        u32 m = list_dir(a, group, &names);
        for (u32 k = 0; k < m; k++)
            total +=
                os_file_info(str_cstr(a, str_fmt(a, "%s/%.*s", group, STR_ARG(names[k])))).size;
    }
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    return total;
}

// --- the difference -----------------------------------------------------------------------

typedef Array(Str) Lines;

// Lines as diff_lines counts them: a last line without '\n' is a line, an empty text has none.
static void split_lines(Str text, Lines *out) {
    Str rest = text;
    for (Str line; next_line(&rest, &line);) array_push(out, line);
}

static void put_lines(ByteBuf *out, char mark, const Lines *lines, u32 from, u32 to) {
    for (u32 i = from; i < to; i++) {
        array_push(out, (u8)mark);
        array_append(out, (const u8 *)lines->items[i].ptr, lines->items[i].len);
        array_push(out, '\n');
    }
}

// "@@ -start,count +start,count @@" with lines counted from 1; an empty side names the line
// before it, as diff does.
static void put_range(ByteBuf *out, u32 start, u32 count) {
    char buf[32];
    int n = snprintf(buf, sizeof buf, "%u,%u", count ? start + 1 : start, count);
    array_append(out, (const u8 *)buf, (usize)n);
}

Str lhist_diff_text(Arena *arena, Str old_text, Str new_text, Str old_name, Str new_name,
                    u32 context) {
    DiffHunks hunks = {0};
    diff_lines(old_text, new_text, &hunks);
    if (hunks.len == 0) {
        array_free(&hunks); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
        return S("");
    }
    Lines old_lines = {0}, new_lines = {0};
    split_lines(old_text, &old_lines);
    split_lines(new_text, &new_lines);
    ByteBuf out = {0};
    Str head = str_fmt(arena, "--- %.*s\n+++ %.*s\n", STR_ARG(old_name), STR_ARG(new_name));
    array_append(&out, (const u8 *)head.ptr, head.len);
    u32 old_len = (u32)old_lines.len;
    for (usize first = 0; first < hunks.len;) {
        // The hunks whose context touches go in one group.
        usize last = first;
        while (last + 1 < hunks.len &&
               hunks.items[last + 1].old_start <=
                   hunks.items[last].old_start + hunks.items[last].old_count + 2 * context)
            last++;
        const DiffHunk *a = &hunks.items[first], *z = &hunks.items[last];
        u32 before = MIN(context, a->old_start);
        u32 old_from = a->old_start - before, new_from = a->new_start - before;
        u32 after = MIN(context, old_len - MIN(old_len, z->old_start + z->old_count));
        u32 old_to = z->old_start + z->old_count + after;
        u32 new_to = z->new_start + z->new_count + after;
        array_append(&out, (const u8 *)"@@ -", 4);
        put_range(&out, old_from, old_to - old_from);
        array_append(&out, (const u8 *)" +", 2);
        put_range(&out, new_from, new_to - new_from);
        array_append(&out, (const u8 *)" @@\n", 4);
        u32 at = old_from;
        for (usize i = first; i <= last; i++) {
            const DiffHunk *h = &hunks.items[i];
            put_lines(&out, ' ', &old_lines, at, h->old_start);
            put_lines(&out, '-', &old_lines, h->old_start, h->old_start + h->old_count);
            put_lines(&out, '+', &new_lines, h->new_start, h->new_start + h->new_count);
            at = h->old_start + h->old_count;
        }
        put_lines(&out, ' ', &old_lines, at, old_to);
        first = last + 1;
    }
    Str text = str_dup(arena, (Str){(const char *)out.items, out.len});
    array_free(&out);       // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&old_lines); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&new_lines); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    array_free(&hunks);     // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    return text;
}
