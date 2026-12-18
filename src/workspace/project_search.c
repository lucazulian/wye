#include "workspace/project_search.h"

#include "base/utf8.h"
#include "platform/os.h"
#include "workspace/ignore.h"

#include <stdatomic.h>
#include <stdlib.h>

typedef struct Slot {
    Str path; // absolute
    const Rope *open;
    atomic_int state; // 0 not looked at, 1 nothing found, 2 found
    Document *doc;
    SearchHits hits;
} Slot;

struct ProjectSearch {
    Arena *arena;
    Search *search;
    Slot *slots;
    u32 count, next;   // next: the one the caller gets to see next
    atomic_uint taken; // the one a worker looks at next
    atomic_bool cancel;
    atomic_uint users; // the owner and the jobs
    Array(Rope) ropes;
    ThreadPool *pool;
    Encoding fallback;
};

typedef struct Globs {
    IgnoreSet *include, *exclude;
    bool any_include;
} Globs;

static Globs globs_new(Str files) {
    Globs g = {ignore_new(), ignore_new(), false};
    while (files.len) {
        usize n = 0;
        while (n < files.len && files.ptr[n] != ',' && files.ptr[n] != ' ') n++;
        Str word = str_sub(files, 0, n);
        files = str_sub(files, n + 1, files.len);
        if (!word.len) continue;
        bool out = word.ptr[0] == '!';
        if (out) word = str_sub(word, 1, word.len);
        ignore_add(out ? g.exclude : g.include, S(""), word);
        g.any_include |= !out;
    }
    return g;
}

// A rule can name the file or any folder above it.
static bool matches(const IgnoreSet *set, Str path) {
    for (usize i = 0; i < path.len; i++)
        if (path.ptr[i] == '/' && ignore_match(set, str_sub(path, 0, i), true)) return true;
    return ignore_match(set, path, false);
}

static bool globs_want(const Globs *g, Str path) {
    return (!g->any_include || matches(g->include, path)) && !matches(g->exclude, path);
}

static void globs_free(Globs *g) {
    ignore_free(g->include);
    ignore_free(g->exclude);
}

bool psearch_wants(Str files, Str path) {
    Globs g = globs_new(files);
    bool want = globs_want(&g, path);
    globs_free(&g);
    return want;
}

// Text, as far as its bytes tell: UTF-16, whose zeros are letters, or bytes with no zero
// among the first ones that are UTF-8 or that the fallback encoding reads.
static bool is_text(Str raw, Encoding fallback) {
    Encoding encoding = encoding_detect(raw, fallback, NULL);
    if (encoding == ENCODING_UTF16LE || encoding == ENCODING_UTF16BE) return true;
    if (memchr(raw.ptr, 0, MIN(raw.len, 8000))) return false;
    return encoding != ENCODING_UTF8 || utf8_valid(raw);
}

static void look(ProjectSearch *ps, Slot *s) {
    Arena *arena = arena_new(0);
    int state = 1;
    if (s->open) {
        search_all(ps->search, rope_to_str(s->open, arena), PSEARCH_MAX_HITS, &s->hits);
        state = s->hits.len ? 2 : 1;
    } else {
        const char *path = s->path.ptr;
        Str raw;
        if (os_file_info(path).size <= PSEARCH_MAX_FILE && os_read_file(arena, path, &raw) &&
            raw.len && is_text(raw, ps->fallback)) {
            // A first look at the bytes, when they are UTF-8 as the pattern is; the matches
            // that count are those in the document.
            bool utf8 = encoding_detect(raw, ps->fallback, NULL) == ENCODING_UTF8;
            if (utf8) search_all(ps->search, raw, 1, &s->hits);
            if (!utf8 || s->hits.len || str_find_char(raw, '\r') != STR_NPOS) {
                array_clear(&s->hits);
                s->doc = doc_open_as(1, path, ps->fallback);
                if (s->doc)
                    search_all(ps->search, rope_to_str(buf_text(s->doc->buf), arena),
                               PSEARCH_MAX_HITS, &s->hits);
                state = s->hits.len ? 2 : 1;
                if (state == 1) {
                    doc_free(s->doc);
                    s->doc = NULL;
                }
            }
        }
    }
    arena_free(arena);
    atomic_store(&s->state, state);
}

static void release(ProjectSearch *ps) {
    if (atomic_fetch_sub(&ps->users, 1) != 1) return;
    for (u32 i = 0; i < ps->count; i++) {
        doc_free(ps->slots[i].doc);
        array_free(&ps->slots[i].hits);
    }
    for (usize i = 0; i < ps->ropes.len; i++) rope_free(&ps->ropes.items[i]);
    array_free(&ps->ropes);
    search_free(ps->search);
    arena_free(ps->arena);
    free(ps);
}

static void nothing(void *arg) {
    UNUSED(arg);
}

static void work(void *arg) {
    ProjectSearch *ps = arg;
    ThreadPool *pool = ps->pool;
    for (u32 i; !atomic_load(&ps->cancel) && (i = atomic_fetch_add(&ps->taken, 1)) < ps->count;) {
        look(ps, &ps->slots[i]);
        if (atomic_load(&ps->slots[i].state) == 2 || i % 256 == 0)
            pool_post_main(pool, nothing, NULL);
    }
    release(ps);
    pool_post_main(pool, nothing, NULL); // wakes the main thread
}

ProjectSearch *psearch_start(ThreadPool *pool, const ProjectSnapshot *project, Search *search,
                             Str files, const OpenText *open, u32 open_count, Encoding fallback) {
    ProjectSearch *ps = calloc(1, sizeof *ps);
    ASSERT(ps);
    ps->fallback = fallback;
    ps->arena = arena_new(0);
    ps->search = search;
    ps->pool = pool;
    ps->slots = arena_alloc_n(ps->arena, Slot, project->file_count + 1);
    array_reserve(&ps->ropes, open_count + 1); // slots point into it
    Globs g = globs_new(files);
    for (u32 i = 0; i < project->count; i++) {
        const ProjectEntry *e = &project->entries[i];
        if (e->is_dir || !globs_want(&g, e->path)) continue;
        Slot *s = &ps->slots[ps->count++];
        Str full = project_abs_path(project, project->root, ps->arena, e->path);
        s->path = (Str){str_cstr(ps->arena, full), full.len};
        for (u32 k = 0; k < open_count; k++) {
            if (!str_eq(open[k].path, e->path)) continue;
            array_push(&ps->ropes, rope_clone(&open[k].text));
            s->open = &array_last(&ps->ropes);
        }
    }
    globs_free(&g);
    // One thread stays free for the rest of the editor.
    u32 jobs = MAX(pool_thread_count(pool), 2) - 1;
    atomic_store(&ps->users, jobs + 1);
    for (u32 i = 0; i < jobs; i++) pool_submit_named(pool, "Project search", work, ps);
    return ps;
}

bool psearch_next(ProjectSearch *ps, FileHits *out) {
    while (ps->next < ps->count) {
        Slot *s = &ps->slots[ps->next];
        int state = atomic_load(&s->state);
        if (state == 0) return false;
        ps->next++;
        if (state != 2) continue;
        *out = (FileHits){s->path, s->doc, s->hits};
        s->doc = NULL;
        memset(&s->hits, 0, sizeof s->hits);
        return true;
    }
    return false;
}

bool psearch_done(const ProjectSearch *ps) {
    return ps->next == ps->count;
}

void psearch_free(ProjectSearch *ps) {
    if (!ps) return;
    atomic_store(&ps->cancel, true);
    release(ps);
}
