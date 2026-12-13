#include "workspace/review.h"

#include "base/json.h"
#include "base/sha256.h"
#include "workspace/git.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- what is compared ---------------------------------------------------------------------

// A ref git will not take for an option or for more than one word.
static bool plain_ref(Str s, char *out, usize cap) {
    if (!s.len || s.len >= cap || s.ptr[0] == '-') return false;
    // git has no ref that starts or ends with a dot, and one beside the dots of a range would
    // read as part of them.
    if (s.ptr[0] == '.' || s.ptr[s.len - 1] == '.') return false;
    for (usize i = 0; i < s.len; i++) {
        u8 c = (u8)s.ptr[i];
        if (c <= ' ' || c == 0x7f || c == ':' || c == '\\') return false;
    }
    if (str_find(s, S("..")) != STR_NPOS) return false;
    memcpy(out, s.ptr, s.len);
    out[s.len] = 0;
    return true;
}

bool review_base_parse(Str spec, ReviewBase *out) {
    memset(out, 0, sizeof *out);
    spec = str_trim(spec);
    if (str_eq(spec, S("head")) || str_eq(spec, S("HEAD"))) {
        out->kind = REVIEW_HEAD;
        return true;
    }
    if (str_eq(spec, S("index"))) {
        out->kind = REVIEW_INDEX;
        return true;
    }
    if (str_ends_with(spec, S("^!"))) {
        out->kind = REVIEW_COMMIT;
        return plain_ref(str_sub(spec, 0, spec.len - 2), out->a, sizeof out->a);
    }
    usize dots = str_find(spec, S(".."));
    if (dots != STR_NPOS) {
        out->kind = REVIEW_RANGE;
        out->symmetric = dots + 2 < spec.len && spec.ptr[dots + 2] == '.';
        usize rest = dots + (out->symmetric ? 3 : 2);
        return plain_ref(str_sub(spec, 0, dots), out->a, sizeof out->a) &&
               plain_ref(str_sub(spec, rest, spec.len), out->b, sizeof out->b);
    }
    out->kind = REVIEW_MERGE_BASE;
    return plain_ref(spec, out->a, sizeof out->a);
}

void review_base_spec(const ReviewBase *b, char *out, usize cap) {
    switch (b->kind) {
    case REVIEW_HEAD:
        snprintf(out, cap, "head");
        break;
    case REVIEW_INDEX:
        snprintf(out, cap, "index");
        break;
    case REVIEW_MERGE_BASE:
        snprintf(out, cap, "%s", b->a);
        break;
    case REVIEW_COMMIT:
        snprintf(out, cap, "%s^!", b->a);
        break;
    case REVIEW_RANGE:
        snprintf(out, cap, "%s%s%s", b->a, b->symmetric ? "..." : "..", b->b);
        break;
    }
}

void review_base_sides(const ReviewBase *b, char *newer, usize ncap, char *older, usize ocap) {
    newer[0] = older[0] = 0;
    switch (b->kind) {
    case REVIEW_HEAD:
        snprintf(older, ocap, "head");
        break;
    case REVIEW_INDEX:
        snprintf(older, ocap, "index");
        break;
    case REVIEW_MERGE_BASE:
        snprintf(older, ocap, "%s", b->a);
        break;
    case REVIEW_COMMIT:
        snprintf(newer, ncap, "%s", b->a);
        break;
    case REVIEW_RANGE:
        snprintf(newer, ncap, "%s", b->b);
        snprintf(older, ocap, "%s", b->a);
        break; // mutate: ignore (the last case)
    }
}

bool review_base_compose(Str newer, Str older, bool two_dots, ReviewBase *out) {
    newer = str_trim(newer);
    older = str_trim(older);
    if (!newer.len) {
        return review_base_parse(older, out) && out->kind != REVIEW_RANGE &&
               out->kind != REVIEW_COMMIT;
    }
    memset(out, 0, sizeof *out); // mutate: ignore (every field is set below)
    // "A...B^!" would read as one commit, not as two sides.
    if (str_ends_with(newer, S("^!")) || str_ends_with(older, S("^!"))) return false;
    if (str_eq(older, S("head")) || str_eq(older, S("index"))) older = S("HEAD");
    if (str_eq(newer, older)) return false;
    out->kind = REVIEW_RANGE;
    out->symmetric = !two_dots;
    return plain_ref(older, out->a, sizeof out->a) && plain_ref(newer, out->b, sizeof out->b);
}

static Str first_line(Str s) {
    return str_trim(str_sub(s, 0, MIN(str_find_char(s, '\n'), s.len)));
}

// The commit a ref names, or empty.
static Str commit_of(Arena *arena, const char *dir, const char *ref) {
    const char *spec = str_cstr(arena, str_fmt(arena, "%s^{commit}", ref));
    GitResult r =
        git_run(arena, dir, (const char *[]){"rev-parse", "--verify", "--quiet", spec, NULL});
    return r.code == 0 ? first_line(r.out) : S("");
}

static Str merge_base(Arena *arena, const char *dir, Str a, Str b) {
    const char *x = str_cstr(arena, a), *y = str_cstr(arena, b);
    GitResult r = git_run(arena, dir, (const char *[]){"merge-base", x, y, NULL});
    return r.code == 0 ? first_line(r.out) : S("");
}

// The tree with nothing in it, in the hash the repository uses.
static Str empty_tree(Arena *arena, const char *dir) {
    GitResult r = git_run(arena, dir, (const char *[]){"rev-parse", "--show-object-format", NULL});
    if (r.code == 0 && str_eq(first_line(r.out), S("sha256")))
        return S("6ef19b41225c5369f1c104d45d8d85efa9b057b53b14b4b9b939dd74decc5321");
    return S("4b825dc642cb6eb9a060e54bf8d69288fbee4904");
}

static void set(char *out, usize cap, Str s) {
    snprintf(out, cap, "%.*s", (int)MIN(s.len, cap - 1), s.ptr);
}

static bool fail(Arena *arena, Str *error, const char *fmt, const char *what) {
    if (error) *error = str_fmt(arena, fmt, what);
    return false;
}

bool review_resolve(Arena *arena, const char *dir, const ReviewBase *base, ReviewSides *out,
                    Str *error) {
    memset(out, 0, sizeof *out);
    if (error) *error = S("");
    Str head = commit_of(arena, dir, "HEAD");
    switch (base->kind) {
    case REVIEW_HEAD:
        set(out->old_rev, sizeof out->old_rev, head.len ? head : empty_tree(arena, dir));
        snprintf(out->label, sizeof out->label, "%s",
                 head.len ? "the last commit" : "an empty repository");
        return true;
    case REVIEW_INDEX:
        out->old_index = true;
        snprintf(out->label, sizeof out->label, "the index");
        return true;
    case REVIEW_MERGE_BASE: {
        Str c = commit_of(arena, dir, base->a);
        if (!c.len) return fail(arena, error, "%s names no commit here", base->a);
        if (!head.len) return fail(arena, error, "%s", "nothing is committed yet");
        Str mb = merge_base(arena, dir, head, c);
        if (!mb.len) return fail(arena, error, "HEAD and %s have no commit in common", base->a);
        set(out->old_rev, sizeof out->old_rev, mb);
        snprintf(out->label, sizeof out->label, "%s (merge base %.7s)", base->a, out->old_rev);
        return true;
    }
    case REVIEW_COMMIT: {
        Str c = commit_of(arena, dir, base->a);
        if (!c.len) return fail(arena, error, "%s names no commit here", base->a);
        const char *parent = str_cstr(arena, str_fmt(arena, "%.*s^1", STR_ARG(c)));
        Str p = commit_of(arena, dir, parent);
        set(out->old_rev, sizeof out->old_rev, p.len ? p : empty_tree(arena, dir));
        set(out->new_rev, sizeof out->new_rev, c);
        snprintf(out->label, sizeof out->label, "the commit %.7s", out->new_rev);
        return true;
    }
    case REVIEW_RANGE: {
        Str a = commit_of(arena, dir, base->a), b = commit_of(arena, dir, base->b);
        if (!a.len) return fail(arena, error, "%s names no commit here", base->a);
        if (!b.len) return fail(arena, error, "%s names no commit here", base->b);
        if (base->symmetric) {
            a = merge_base(arena, dir, a, b);
            if (!a.len) return fail(arena, error, "%s has no commit in common with it", base->a);
        }
        set(out->old_rev, sizeof out->old_rev, a);
        set(out->new_rev, sizeof out->new_rev, b);
        // What the older side is; the newer one, base->b, is named beside it by the view.
        if (base->symmetric)
            snprintf(out->label, sizeof out->label, "%s (merge base %.7s)", base->a, out->old_rev);
        else
            snprintf(out->label, sizeof out->label, "%s", base->a);
        return true;
    }
    }
    return false;
}

Str review_default_branch(Arena *arena, const char *dir) {
    GitResult r = git_run(
        arena, dir,
        (const char *[]){"symbolic-ref", "--quiet", "--short", "refs/remotes/origin/HEAD", NULL});
    if (r.code == 0 && first_line(r.out).len) return first_line(r.out);
    static const char *const names[] = {"main", "master"};
    for (usize i = 0; i < ARRAY_LEN(names); i++)
        if (commit_of(arena, dir, names[i]).len) return str_from_cstr(names[i]);
    return S("");
}

// --- the files ----------------------------------------------------------------------------

// Cuts the next record of a list separated by NUL; false at the end.
static bool next_record(Str *s, Str *out) {
    if (!s->len) return false;
    usize n = str_find_char(*s, 0);
    if (n == STR_NPOS) n = s->len;
    *out = str_sub(*s, 0, n);
    *s = str_sub(*s, MIN(n + 1, s->len), s->len);
    return true;
}

u32 review_parse_name_status(Str text, Arena *arena, ReviewFile **out) {
    u32 records = 0;
    for (usize i = 0; i < text.len; i++) records += text.ptr[i] == 0;
    *out = arena_alloc_n(arena, ReviewFile, records / 2 + 1);
    u32 n = 0;
    Str status, path;
    while (next_record(&text, &status)) {
        if (!status.len || status.ptr[0] < 'A' || status.ptr[0] > 'Z') break;
        ReviewFile f = {.status = status.ptr[0]};
        bool two = f.status == 'R' || f.status == 'C';
        if (two) {
            if (!next_record(&text, &f.from) || !f.from.len) break;
        }
        if (!next_record(&text, &path) || !path.len) break;
        f.path = str_dup(arena, path);
        if (two) f.from = str_dup(arena, f.from);
        (*out)[n++] = f;
    }
    return n;
}

static u32 count_of(Str s, bool *binary) {
    if (str_eq(s, S("-"))) {
        *binary = true;
        return 0;
    }
    u32 n = 0;
    for (usize i = 0; i < s.len && i < 9; i++)
        if (s.ptr[i] >= '0' && s.ptr[i] <= '9') n = n * 10 + (u32)(s.ptr[i] - '0');
    return n;
}

void review_apply_numstat(Str text, ReviewFile *files, u32 count) {
    Str rec;
    u32 from = 0;
    while (next_record(&text, &rec)) {
        usize t1 = str_find_char(rec, '\t');
        if (t1 == STR_NPOS) break;
        Str rest = str_sub(rec, t1 + 1, rec.len);
        usize t2 = str_find_char(rest, '\t');
        if (t2 == STR_NPOS) break;
        Str path = str_sub(rest, t2 + 1, rest.len);
        if (!path.len) { // a rename: the old name, then the new one
            Str old_name;
            if (!next_record(&text, &old_name) || !next_record(&text, &path)) break;
        }
        bool binary = false;
        u32 added = count_of(str_sub(rec, 0, t1), &binary);
        u32 removed = count_of(str_sub(rest, 0, t2), &binary);
        // Both lists come in the same order: look from where the last one was found.
        for (u32 k = 0; k < count; k++) {
            u32 i = (from + k) % count;
            if (!str_eq(files[i].path, path)) continue;
            files[i].added = added;
            files[i].removed = removed;
            files[i].binary = binary;
            from = i + 1;
            break;
        }
    }
}

static int file_cmp(const void *a, const void *b) {
    return str_cmp(((const ReviewFile *)a)->path, ((const ReviewFile *)b)->path);
}

u32 review_list(Arena *arena, const char *dir, const ReviewSides *sides, bool ignore_space,
                ReviewFile **out, u32 *total, Str *error) {
    if (error) *error = S("");
    *out = NULL;
    *total = 0;
    const char *args[16];
    u32 n = 0;
    args[n++] = "diff";
    args[n++] = "--no-ext-diff";
    args[n++] = "--no-color";
    args[n++] = "--name-status";
    args[n++] = "-z";
    args[n++] = "-M";
    if (ignore_space) args[n++] = "-w";
    if (!sides->old_index) args[n++] = sides->old_rev;
    if (sides->new_rev[0]) args[n++] = sides->new_rev;
    args[n++] = "--";
    args[n] = NULL;
    GitResult names = git_run(arena, dir, args);
    if (names.code != 0) {
        if (error) *error = first_line(names.err.len ? names.err : S("git diff failed"));
        return 0;
    }
    ReviewFile *files;
    u32 count = review_parse_name_status(names.out, arena, &files);
    args[3] = "--numstat";
    GitResult stats = git_run(arena, dir, args);
    if (stats.code == 0) review_apply_numstat(stats.out, files, count);
    if (!sides->new_rev[0]) {
        GitResult others = git_run(
            arena, dir, (const char *[]){"ls-files", "--others", "--exclude-standard", "-z", NULL});
        u32 extra = 0;
        for (usize i = 0; i < others.out.len; i++) extra += others.out.ptr[i] == 0;
        if (others.code == 0 && extra) {
            ReviewFile *all = arena_alloc_n(arena, ReviewFile, count + extra + 1);
            memcpy(all, files, sizeof *files * count);
            Str rest = others.out, path;
            while (next_record(&rest, &path))
                if (path.len)
                    all[count++] = (ReviewFile){.path = str_dup(arena, path), .status = 'A'};
            files = all;
        }
    }
    qsort(files, count, sizeof *files, file_cmp);
    *total = count;
    *out = files;
    return MIN(count, REVIEW_MAX_FILES);
}

bool review_read_side(Arena *arena, const char *dir, const ReviewSides *sides, bool old_side,
                      Str path, Str *out) {
    *out = S("");
    if (!old_side && !sides->new_rev[0]) return false;
    const char *rev = old_side ? sides->old_rev : sides->new_rev;
    const char *spec = sides->old_index && old_side
                           // Stage 0 by name: ":1:notes" alone would be stage 1 of "notes".
                           ? str_cstr(arena, str_fmt(arena, ":0:%.*s", STR_ARG(path)))
                           : str_cstr(arena, str_fmt(arena, "%s:%.*s", rev, STR_ARG(path)));
    GitResult size = git_run(arena, dir, (const char *[]){"cat-file", "-s", spec, NULL});
    if (size.code != 0) return false;
    if (strtoull(str_cstr(arena, first_line(size.out)), NULL, 10) > REVIEW_MAX_FILE_BYTES)
        return false;
    GitResult r = git_run(arena, dir, (const char *[]){"cat-file", "blob", spec, NULL});
    if (r.code != 0) return false;
    *out = r.out;
    return true;
}

// --- what is kept ---------------------------------------------------------------------------

static void hex16(Sha256 *h, char out[33]) {
    char full[65];
    sha256_finish(h, full);
    memcpy(out, full, 32);
    out[32] = 0;
}

void review_hunk_key(Str path, Str old_lines, Str new_lines, char out[33]) {
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, path.ptr, path.len);
    sha256_update(&h, "\0", 1);
    sha256_update(&h, old_lines.ptr, old_lines.len);
    sha256_update(&h, "\0", 1);
    sha256_update(&h, new_lines.ptr, new_lines.len);
    hex16(&h, out);
}

void review_store_init(ReviewStore *s) {
    memset(s, 0, sizeof *s);
    s->arena = arena_new(0);
    s->next_id = 1;
}

void review_store_free(ReviewStore *s) {
    array_free(&s->reviewed);
    array_free(&s->paths);
    array_free(&s->comments);
    if (s->arena) arena_free(s->arena);
    memset(s, 0, sizeof *s);
}

static void store_clear(ReviewStore *s) {
    review_store_free(s);
    review_store_init(s);
}

Str review_store_str(ReviewStore *s, Str text) {
    return str_dup(s->arena, text);
}

static bool is_key(Str k) {
    if (k.len != 32) return false;
    for (usize i = 0; i < k.len; i++)
        if (!((k.ptr[i] >= '0' && k.ptr[i] <= '9') || (k.ptr[i] >= 'a' && k.ptr[i] <= 'f')))
            return false;
    return true;
}

static bool get_str(const JsonValue *o, const char *key, bool needed, Str *out) {
    const JsonValue *v = json_get(o, key);
    if (!v) {
        *out = S("");
        return !needed;
    }
    if (v->type != JSON_STRING) return false;
    *out = v->string;
    return true;
}

static bool get_int(const JsonValue *o, const char *key, i64 lo, i64 hi, i64 *out) {
    const JsonValue *v = json_get(o, key);
    if (!v) return true;
    if (v->type != JSON_NUMBER || v->number < (f64)lo || v->number > (f64)hi) return false;
    *out = (i64)v->number;
    return true;
}

static bool load_comment(ReviewStore *s, const JsonValue *c) {
    if (!c || c->type != JSON_OBJECT) return false;
    ReviewComment k = {0};
    Str side;
    i64 id = 0, first = 0, last = 0, time = 0;
    if (!get_str(c, "path", true, &k.path) || !k.path.len || !get_str(c, "text", true, &k.text) ||
        !get_str(c, "side", false, &side) || !get_str(c, "object", false, &k.object) ||
        !get_str(c, "quote", false, &k.quote) || !get_str(c, "author", false, &k.author) ||
        !get_int(c, "id", 1, (i64)1 << 52, &id) || !get_int(c, "first", 0, 1 << 30, &first) ||
        !get_int(c, "last", 0, 1 << 30, &last) || !get_int(c, "time", 0, (i64)1 << 40, &time) ||
        first > last || !id)
        return false;
    if (side.len && !str_eq(side, S("old")) && !str_eq(side, S("new"))) return false;
    const JsonValue *resolved = json_get(c, "resolved");
    if (resolved && resolved->type != JSON_BOOL) return false;
    k.old_side = str_eq(side, S("old"));
    k.id = (u64)id;
    k.first = (u32)first;
    k.last = (u32)last;
    k.time = time;
    k.resolved = resolved && resolved->boolean;
    if (review_find_comment(s, k.id)) return false;
    ReviewComment *added = review_add_comment(s, &k);
    added->id = k.id;
    const JsonValue *replies = json_get(c, "replies");
    if (replies && replies->type != JSON_ARRAY) return false;
    for (u32 i = 0; replies && i < replies->item_count; i++) {
        const JsonValue *r = replies->items[i];
        Str author, text;
        i64 when = 0;
        if (r->type != JSON_OBJECT || !get_str(r, "author", false, &author) ||
            !get_str(r, "text", true, &text) || !get_int(r, "time", 0, (i64)1 << 40, &when))
            return false;
        review_add_reply(s, added, author, text, when);
    }
    s->next_id = MAX(s->next_id, k.id + 1);
    return true;
}

static bool load_guide(ReviewStore *s, const JsonValue *g) {
    if (!g) return true;
    Str diff;
    const JsonValue *steps = json_get(g, "steps"), *model = json_get(g, "from_model");
    if (g->type != JSON_OBJECT || !get_str(g, "diff", true, &diff) || !is_key(diff) || !steps ||
        steps->type != JSON_ARRAY || (model && model->type != JSON_BOOL))
        return false;
    ReviewGuide out = {.from_model = model && model->boolean};
    out.steps = arena_alloc_n(s->arena, ReviewStep, steps->item_count + 1);
    for (u32 i = 0; i < steps->item_count; i++) {
        const JsonValue *st = steps->items[i], *hunks = json_get(st, "hunks");
        ReviewStep step = {0};
        if (st->type != JSON_OBJECT || !get_str(st, "title", true, &step.title) ||
            !get_str(st, "body", false, &step.body) || !hunks || hunks->type != JSON_ARRAY)
            return false;
        step.title = str_dup(s->arena, step.title);
        step.body = str_dup(s->arena, step.body);
        step.hunks = arena_push_zero(s->arena, sizeof *step.hunks * (hunks->item_count + 1), 1);
        for (u32 k = 0; k < hunks->item_count; k++) {
            const JsonValue *h = hunks->items[k];
            if (h->type != JSON_STRING || !is_key(h->string)) return false;
            memcpy(step.hunks[step.hunk_count++], h->string.ptr, 32);
        }
        out.steps[out.step_count++] = step;
    }
    s->guide = out;
    memcpy(s->guide_diff, diff.ptr, 32);
    s->guide_diff[32] = 0;
    return true;
}

bool review_store_load(ReviewStore *s, Str json) {
    store_clear(s);
    ArenaMark scratch = scratch_begin(s->arena);
    const JsonValue *root = json_parse(scratch.arena, json, NULL);
    bool ok = root && root->type == JSON_OBJECT && json_int(json_get(root, "version"), 0) == 1;
    const JsonValue *reviewed = ok ? json_get(root, "reviewed") : NULL;
    const JsonValue *comments = ok ? json_get(root, "comments") : NULL;
    const JsonValue *paths = ok ? json_get(root, "paths") : NULL;
    if (paths && paths->type != JSON_ARRAY) ok = false;
    for (u32 i = 0; ok && paths && i < paths->item_count; i++) {
        const JsonValue *p = paths->items[i];
        if (p->type != JSON_STRING || !p->string.len || str_find_char(p->string, 0) != STR_NPOS)
            ok = false;
        else
            review_mark_path(s, p->string, true);
    }
    if (reviewed && reviewed->type != JSON_ARRAY) ok = false;
    if (comments && comments->type != JSON_ARRAY) ok = false;
    for (u32 i = 0; ok && reviewed && i < reviewed->item_count; i++) {
        const JsonValue *k = reviewed->items[i];
        if (k->type != JSON_STRING || !is_key(k->string))
            ok = false;
        else
            review_set_reviewed(s, str_cstr(scratch.arena, k->string), true);
    }
    for (u32 i = 0; ok && comments && i < comments->item_count; i++)
        ok = load_comment(s, comments->items[i]);
    if (ok) ok = load_guide(s, json_get(root, "guide"));
    i64 next = 1;
    if (ok && !get_int(root, "next_id", 1, (i64)1 << 52, &next)) ok = false;
    if (ok) s->next_id = MAX(s->next_id, (u64)next);
    scratch_end(scratch);
    if (!ok) store_clear(s);
    return ok;
}

void review_store_write(const ReviewStore *s, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "version");
    json_write_int(&w, 1);
    json_key(&w, "next_id");
    json_write_int(&w, (i64)s->next_id);
    json_key(&w, "reviewed");
    json_begin_array(&w);
    for (usize i = 0; i < s->reviewed.len; i++)
        json_write_str(&w, str_from_cstr(s->reviewed.items[i]));
    json_end_array(&w);
    json_key(&w, "paths");
    json_begin_array(&w);
    for (usize i = 0; i < s->paths.len; i++) json_write_str(&w, str_from_cstr(s->paths.items[i]));
    json_end_array(&w);
    json_key(&w, "comments");
    json_begin_array(&w);
    for (usize i = 0; i < s->comments.len; i++) {
        const ReviewComment *c = &s->comments.items[i];
        if (c->host) continue; // the service keeps its own
        json_begin_object(&w);
        json_key(&w, "id");
        json_write_int(&w, (i64)c->id);
        json_key(&w, "path");
        json_write_str(&w, c->path);
        json_key(&w, "side");
        json_write_str(&w, c->old_side ? S("old") : S("new"));
        json_key(&w, "object");
        json_write_str(&w, c->object);
        json_key(&w, "first");
        json_write_int(&w, c->first);
        json_key(&w, "last");
        json_write_int(&w, c->last);
        json_key(&w, "quote");
        json_write_str(&w, c->quote);
        json_key(&w, "author");
        json_write_str(&w, c->author);
        json_key(&w, "text");
        json_write_str(&w, c->text);
        json_key(&w, "time");
        json_write_int(&w, c->time);
        json_key(&w, "resolved");
        json_write_bool(&w, c->resolved);
        json_key(&w, "replies");
        json_begin_array(&w);
        for (u32 k = 0; k < c->reply_count; k++) {
            json_begin_object(&w);
            json_key(&w, "author");
            json_write_str(&w, c->replies[k].author);
            json_key(&w, "text");
            json_write_str(&w, c->replies[k].text);
            json_key(&w, "time");
            json_write_int(&w, c->replies[k].time);
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    if (s->guide.step_count) {
        json_key(&w, "guide");
        json_begin_object(&w);
        json_key(&w, "diff");
        json_write_str(&w, str_from_cstr(s->guide_diff));
        json_key(&w, "from_model");
        json_write_bool(&w, s->guide.from_model);
        json_key(&w, "steps");
        json_begin_array(&w);
        for (u32 i = 0; i < s->guide.step_count; i++) {
            const ReviewStep *st = &s->guide.steps[i];
            json_begin_object(&w);
            json_key(&w, "title");
            json_write_str(&w, st->title);
            json_key(&w, "body");
            json_write_str(&w, st->body);
            json_key(&w, "hunks");
            json_begin_array(&w);
            for (u32 k = 0; k < st->hunk_count; k++) json_write_str(&w, (Str){st->hunks[k], 32});
            json_end_array(&w);
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_object(&w);
    array_push(out, '\n');
}

Str review_store_path(Arena *arena, Str data_dir, Str repo_top, Str base_spec) {
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, repo_top.ptr, repo_top.len);
    sha256_update(&h, "\0", 1);
    sha256_update(&h, base_spec.ptr, base_spec.len);
    char key[33];
    hex16(&h, key);
    return str_fmt(arena, "%.*s/review/%s.json", STR_ARG(data_dir), key);
}

bool review_is_reviewed(const ReviewStore *s, const char *key) {
    for (usize i = 0; i < s->reviewed.len; i++)
        if (!strcmp(s->reviewed.items[i], key)) return true;
    return false;
}

void review_set_reviewed(ReviewStore *s, const char *key, bool on) {
    for (usize i = 0; i < s->reviewed.len; i++) {
        if (strcmp(s->reviewed.items[i], key)) continue;
        if (!on) {
            s->reviewed.items[i] = array_last(&s->reviewed);
            s->reviewed.len--;
        }
        return;
    }
    if (on) array_push(&s->reviewed, str_cstr(s->arena, str_from_cstr(key)));
}

bool review_path_marked(const ReviewStore *s, Str path) {
    for (usize i = 0; i < s->paths.len; i++)
        if (str_eq(str_from_cstr(s->paths.items[i]), path)) return true;
    return false;
}

void review_mark_path(ReviewStore *s, Str path, bool on) {
    for (usize i = 0; i < s->paths.len; i++) {
        if (!str_eq(str_from_cstr(s->paths.items[i]), path)) continue;
        if (!on) {
            s->paths.items[i] = array_last(&s->paths);
            s->paths.len--;
        }
        return;
    }
    if (on && path.len && str_find_char(path, 0) == STR_NPOS)
        array_push(&s->paths, str_cstr(s->arena, path));
}

void review_keep_only(ReviewStore *s, char (*keys)[33], u32 count) {
    usize kept = 0;
    for (usize i = 0; i < s->reviewed.len; i++) {
        bool found = false;
        for (u32 k = 0; k < count && !found; k++) found = !strcmp(keys[k], s->reviewed.items[i]);
        if (found) s->reviewed.items[kept++] = s->reviewed.items[i];
    }
    s->reviewed.len = kept;
}

ReviewComment *review_add_comment(ReviewStore *s, const ReviewComment *c) {
    ReviewComment k = *c;
    k.id = s->next_id++;
    k.path = str_dup(s->arena, c->path);
    k.object = str_dup(s->arena, c->object);
    k.quote = str_dup(s->arena, c->quote);
    k.author = str_dup(s->arena, c->author);
    k.text = str_dup(s->arena, c->text);
    k.replies = NULL;
    k.reply_count = 0;
    array_push(&s->comments, k);
    ReviewComment *added = &array_last(&s->comments);
    for (u32 i = 0; i < c->reply_count; i++)
        review_add_reply(s, added, c->replies[i].author, c->replies[i].text, c->replies[i].time);
    return added;
}

void review_add_reply(ReviewStore *s, ReviewComment *c, Str author, Str text, i64 time) {
    ReviewReply *grown = arena_alloc_n(s->arena, ReviewReply, c->reply_count + 1);
    if (c->reply_count) memcpy(grown, c->replies, sizeof *grown * c->reply_count);
    grown[c->reply_count++] =
        (ReviewReply){str_dup(s->arena, author), str_dup(s->arena, text), time};
    c->replies = grown;
}

ReviewComment *review_find_comment(ReviewStore *s, u64 id) {
    for (usize i = 0; i < s->comments.len; i++)
        if (s->comments.items[i].id == id) return &s->comments.items[i];
    return NULL;
}

void review_remove_comment(ReviewStore *s, u64 id) {
    for (usize i = 0; i < s->comments.len; i++) {
        if (s->comments.items[i].id != id) continue;
        memmove(&s->comments.items[i], &s->comments.items[i + 1],
                sizeof(ReviewComment) * (s->comments.len - i - 1));
        s->comments.len--;
        return;
    }
}

void review_remove_host_comments(ReviewStore *s) {
    usize kept = 0;
    for (usize i = 0; i < s->comments.len; i++)
        if (!s->comments.items[i].host) s->comments.items[kept++] = s->comments.items[i];
    s->comments.len = kept;
}

// Text on the lines after the first, indented to stay inside its list item.
static void indented(ByteBuf *out, Str text, const char *indent) {
    text = str_trim(text);
    for (usize i = 0; i < text.len; i++) {
        array_push(out, (u8)text.ptr[i]);
        if (text.ptr[i] == '\n') array_append(out, indent, strlen(indent));
    }
}

void review_comments_markdown(const ReviewStore *s, Str title, bool unresolved_only, ByteBuf *out) {
    ArenaMark scratch = scratch_begin(NULL);
    Str head = str_fmt(scratch.arena, "# Review comments: %.*s\n\n", STR_ARG(title));
    array_append(out, head.ptr, head.len);
    u32 shown = 0;
    for (usize i = 0; i < s->comments.len; i++) {
        const ReviewComment *c = &s->comments.items[i];
        if (unresolved_only && c->resolved) continue;
        Str lines = c->first == c->last
                        ? str_fmt(scratch.arena, "line %u", c->first + 1)
                        : str_fmt(scratch.arena, "lines %u-%u", c->first + 1, c->last + 1);
        Str item = str_fmt(scratch.arena, "- [%c] `%.*s` %.*s%s", c->resolved ? 'x' : ' ',
                           STR_ARG(c->path), STR_ARG(lines),
                           c->old_side ? " (removed lines, as they were)" : "");
        array_append(out, item.ptr, item.len);
        if (c->author.len) {
            Str by = str_fmt(scratch.arena, ", %.*s", STR_ARG(c->author));
            array_append(out, by.ptr, by.len);
        }
        array_append(out, ":\n  ", 4);
        indented(out, c->text, "  ");
        array_push(out, '\n');
        for (u32 k = 0; k < c->reply_count; k++) {
            Str r = str_fmt(scratch.arena, "  - %.*s: ",
                            STR_ARG(c->replies[k].author.len ? c->replies[k].author : S("reply")));
            array_append(out, r.ptr, r.len);
            indented(out, c->replies[k].text, "    ");
            array_push(out, '\n');
        }
        shown++;
    }
    if (!shown) array_append(out, "No comments.\n", 13);
    scratch_end(scratch);
}

// --- the guide ------------------------------------------------------------------------------

void review_diff_key(const ReviewGuideHunk *h, u32 n, char out[33]) {
    Sha256 s;
    sha256_init(&s);
    for (u32 i = 0; i < n; i++) sha256_update(&s, h[i].key, 32);
    hex16(&s, out);
}

void review_guide_prompt(const ReviewGuideHunk *h, u32 n, usize budget, Arena *arena, Str *system,
                         Str *user) {
    *system = S(
        "You explain a code change to the person reviewing it. The message lists the changes, "
        "each with a name like H3, its file, and its lines in unified diff form. Group them into "
        "steps a reviewer reads in order, from what the rest builds on to what uses it: usually "
        "three to eight steps, each one idea that makes sense on its own. Answer with only a JSON "
        "object, no code fence and no other text: {\"steps\": [{\"title\": \"...\", \"body\": "
        "\"...\", \"hunks\": [\"H1\", \"H2\"]}]}. A title is a short phrase in the imperative "
        "(\"Record single-use attempts\"). A body is two to four plain sentences: what the step "
        "changes and why, naming functions and files. Every change goes in exactly one step. Do "
        "not describe what the diff does not show.");
    ByteBuf b = {0};
    usize used = 0;
    for (u32 i = 0; i < n; i++) {
        u32 added = 0, removed = 0;
        for (usize k = 0; k < h[i].lines.len; k++)
            if (k == 0 || h[i].lines.ptr[k - 1] == '\n')
                added += h[i].lines.ptr[k] == '+', removed += h[i].lines.ptr[k] == '-';
        Str head = str_fmt(arena, "H%u %.*s, line %u, +%u -%u\n", i + 1, STR_ARG(h[i].path),
                           h[i].new_start + 1, added, removed);
        array_append(&b, head.ptr, head.len);
        if (used + h[i].lines.len <= budget) {
            array_append(&b, "```diff\n", 8);
            array_append(&b, h[i].lines.ptr, h[i].lines.len);
            if (h[i].lines.len && h[i].lines.ptr[h[i].lines.len - 1] != '\n') array_push(&b, '\n');
            array_append(&b, "```\n", 4);
            used += h[i].lines.len;
        } else {
            array_append(&b, "(not shown: over the size limit)\n", 34);
        }
        array_push(&b, '\n');
    }
    *user = str_dup(arena, (Str){(const char *)b.items, b.len});
    array_free(&b);
}

// "H12", "h12" or 12: the change's index, or -1.
static i64 hunk_name(const JsonValue *v, u32 n) {
    i64 k = -1;
    if (v->type == JSON_NUMBER && v->number >= 1 && v->number <= n) k = (i64)v->number - 1;
    if (v->type == JSON_STRING && v->string.len > 1 && v->string.len < 12 &&
        (v->string.ptr[0] == 'H' || v->string.ptr[0] == 'h')) {
        i64 x = 0;
        for (usize i = 1; i < v->string.len; i++) {
            if (v->string.ptr[i] < '0' || v->string.ptr[i] > '9') return -1;
            x = x * 10 + (v->string.ptr[i] - '0');
        }
        if (x >= 1 && x <= n) k = x - 1;
    }
    return k;
}

static Str clip(Arena *arena, Str s, usize max) {
    s = str_trim(s);
    if (s.len > max) {
        s.len = max;
        while (s.len && ((u8)s.ptr[s.len] & 0xC0) == 0x80) s.len--;
    }
    return str_dup(arena, s);
}

bool review_parse_guide(Str answer, const ReviewGuideHunk *h, u32 n, Arena *arena, ReviewGuide *out,
                        Str *error) {
    memset(out, 0, sizeof *out);
    if (error) *error = S("");
    usize open = str_find_char(answer, '{'), close = STR_NPOS;
    for (usize i = answer.len; i-- > 0;)
        if (answer.ptr[i] == '}') {
            close = i;
            break;
        }
    if (open == STR_NPOS || close == STR_NPOS || close < open) {
        if (error) *error = S("the answer holds no JSON object");
        return false;
    }
    ArenaMark scratch = scratch_begin(arena);
    const JsonValue *root =
        json_parse(scratch.arena, str_sub(answer, open, close + 1), error ? error : NULL);
    const JsonValue *steps = root ? json_get(root, "steps") : NULL;
    if (!steps || steps->type != JSON_ARRAY) {
        if (error) *error = str_dup(arena, root ? S("the answer has no list of steps") : *error);
        scratch_end(scratch);
        return false;
    }
    u8 *claimed = arena_push_zero(scratch.arena, n + 1, 1);
    out->steps = arena_alloc_n(arena, ReviewStep, steps->item_count + 2);
    out->from_model = true;
    for (u32 i = 0; i < steps->item_count && i < 64; i++) {
        const JsonValue *st = steps->items[i];
        const JsonValue *title = json_get(st, "title"), *body = json_get(st, "body");
        const JsonValue *hunks = json_get(st, "hunks");
        if (st->type != JSON_OBJECT || !title || title->type != JSON_STRING ||
            !str_trim(title->string).len || !hunks || hunks->type != JSON_ARRAY)
            continue;
        ReviewStep step = {
            .title = clip(arena, title->string, 160),
            .body = body && body->type == JSON_STRING ? clip(arena, body->string, 2000) : S("")};
        step.hunks = arena_push_zero(arena, sizeof *step.hunks * (hunks->item_count + 1), 1);
        for (u32 k = 0; k < hunks->item_count; k++) {
            i64 x = hunk_name(hunks->items[k], n);
            if (x < 0 || claimed[x]) continue;
            claimed[x] = 1;
            memcpy(step.hunks[step.hunk_count++], h[x].key, 33);
        }
        if (step.hunk_count) out->steps[out->step_count++] = step;
    }
    if (!out->step_count && n) {
        if (error) *error = S("no step of the answer names a change of this diff");
        scratch_end(scratch);
        memset(out, 0, sizeof *out);
        return false;
    }
    u32 rest = 0;
    for (u32 i = 0; i < n; i++) rest += !claimed[i];
    if (rest) {
        ReviewStep other = {.title = S("Other changes"),
                            .body = S("The changes no step above explains.")};
        other.hunks = arena_push_zero(arena, sizeof *other.hunks * rest, 1);
        for (u32 i = 0; i < n; i++)
            if (!claimed[i]) memcpy(other.hunks[other.hunk_count++], h[i].key, 33);
        out->steps[out->step_count++] = other;
    }
    scratch_end(scratch);
    return true;
}

static Str folder_of(Str path) {
    usize slash = path.len;
    while (slash > 0 && path.ptr[slash - 1] != '/') slash--;
    return str_sub(path, 0, slash ? slash - 1 : 0);
}

void review_guide_by_folder(const ReviewGuideHunk *h, u32 n, Arena *arena, ReviewGuide *out) {
    memset(out, 0, sizeof *out);
    out->steps = arena_alloc_n(arena, ReviewStep, n + 1);
    u8 *done = arena_push_zero(arena, n + 1, 1);
    for (u32 i = 0; i < n; i++) {
        if (done[i]) continue;
        Str folder = folder_of(h[i].path);
        ReviewStep step = {.title = folder.len ? str_dup(arena, folder) : S("The top folder")};
        u32 count = 0, files = 0;
        for (u32 k = i; k < n; k++) count += str_eq(folder_of(h[k].path), folder);
        step.hunks = arena_push_zero(arena, sizeof *step.hunks * count, 1);
        for (u32 k = i; k < n; k++) {
            if (done[k] || !str_eq(folder_of(h[k].path), folder)) continue;
            done[k] = 1;
            files += k == i || !str_eq(h[k].path, h[k - 1].path);
            memcpy(step.hunks[step.hunk_count++], h[k].key, 33);
        }
        step.body = str_fmt(arena, "%u change%s in %u file%s of this folder.", step.hunk_count,
                            step.hunk_count == 1 ? "" : "s", files, files == 1 ? "" : "s");
        out->steps[out->step_count++] = step;
    }
}

void review_guide_copy(ReviewStore *s, const ReviewGuide *g, const char *diff_key) {
    ReviewGuide copy = {.from_model = g->from_model};
    copy.steps = arena_alloc_n(s->arena, ReviewStep, g->step_count + 1);
    for (u32 i = 0; i < g->step_count; i++) {
        const ReviewStep *st = &g->steps[i];
        ReviewStep c = {.title = str_dup(s->arena, st->title),
                        .body = str_dup(s->arena, st->body),
                        .hunk_count = st->hunk_count};
        c.hunks = arena_push_zero(s->arena, sizeof *c.hunks * (st->hunk_count + 1), 1);
        if (st->hunk_count) memcpy(c.hunks, st->hunks, sizeof *c.hunks * st->hunk_count);
        copy.steps[copy.step_count++] = c;
    }
    s->guide = copy;
    snprintf(s->guide_diff, sizeof s->guide_diff, "%s", diff_key);
}
