#include "ai/thread_search.h"

#include "base/utf8.h"
#include "text/search.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>

#define LINE_BEFORE 40 // bytes of a long line kept before the match

typedef struct Message {
    u32 note;
    u8 kind;
    i64 at;
    Str text;
} Message;

typedef struct Indexed {
    char id[40], title[96];
    i64 updated;
    Array(Message) messages;
} Indexed;

struct ThreadIndex {
    Arena *arena; // the messages' text
    Array(Indexed) threads;
};

ThreadIndex *thread_index_new(void) {
    ThreadIndex *x = calloc(1, sizeof *x);
    ASSERT(x);
    x->arena = arena_new(0); // mutate: ignore (the size of its first block, not what it holds)
    return x;
}

void thread_index_free(ThreadIndex *x) {
    if (!x) return;
    for (usize i = 0; i < x->threads.len; i++)
        array_free(&x->threads.items[i].messages); // mutate: ignore (a leak, unseen on macOS)
    array_free(&x->threads);                       // mutate: ignore (the same)
    arena_free(x->arena);                          // mutate: ignore (the same)
    free(x);                                       // mutate: ignore (the same)
}

u32 thread_index_threads(const ThreadIndex *x) {
    return (u32)x->threads.len;
}

static bool has_thread(const ThreadIndex *x, const char *id) {
    for (usize i = 0; i < x->threads.len; i++)
        if (!strcmp(x->threads.items[i].id, id)) return true;
    return false;
}

static Indexed indexed(ThreadIndex *x, const char *id, const char *title, const Transcript *t) {
    Indexed in = {0}; // mutate: ignore (the first byte of the id, written just below)
    snprintf(in.id, sizeof in.id, "%s", id);
    snprintf(in.title, sizeof in.title, "%s", title);
    for (usize i = 0; i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        if (!note_is_message(n)) continue;
        Message m = {(u32)i, (u8)n->kind, n->at,
                     str_dup(x->arena, (Str){(const char *)n->text.items, n->text.len})};
        array_push(&in.messages, m);
    }
    return in;
}

void thread_index_add(ThreadIndex *x, const char *id, const char *title, const Transcript *t) {
    if (has_thread(x, id)) return;
    Indexed in = indexed(x, id, title, t);
    array_push(&x->threads, in);
}

static int by_update(const void *a_, const void *b_) {
    const Indexed *a = a_, *b = b_;
    if (a->updated != b->updated) return a->updated < b->updated ? 1 : -1;
    return strcmp(a->id, b->id);
}

u32 thread_index_add_dir(ThreadIndex *x, const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    Array(Indexed) read = {0};
    struct dirent *e;
    while ((e = readdir(d)) != NULL && read.len < THREADS_LISTED) {
        Str name = str_from_cstr(e->d_name);
        if (!str_ends_with(name, S(".json"))) continue;
        Str id = str_sub(name, 0, name.len - 5);
        char id_text[sizeof((ThreadRecord *)0)->id]; // a valid id fits
        if (!thread_id_valid(id)) continue;
        snprintf(id_text, sizeof id_text, "%.*s", STR_ARG(id));
        if (has_thread(x, id_text)) continue;
        ArenaMark scratch = scratch_begin(NULL);
        ThreadRecord r;
        Str why;
        if (thread_load(dir, id_text, &r, scratch.arena, &why)) {
            char title[96];
            thread_title(str_from_cstr(r.name), &r.transcript, title, sizeof title);
            Indexed in = indexed(x, id_text, title, &r.transcript);
            in.updated = r.updated;
            array_push(&read, in);
            thread_record_free(&r); // mutate: ignore (a leak, which no test on macOS sees)
        }
        scratch_end(scratch); // mutate: ignore (memory given back later, at the caller's mark)
    }
    closedir(d); // mutate: ignore (a folder left open, which no test sees)
    if (read.len) qsort(read.items, read.len, sizeof *read.items, by_update);
    for (usize i = 0; i < read.len; i++) array_push(&x->threads, read.items[i]);
    u32 added = (u32)read.len;
    array_free(&read); // mutate: ignore (a leak, which no test on macOS sees)
    return added;
}

// The line of a text that a match begins in, as a result shows it.
static Str found_line(Arena *arena, Str text, SearchHit hit) {
    usize start = hit.start, end = hit.start;
    while (start > 0 && text.ptr[start - 1] != '\n') start--;
    while (end < text.len && text.ptr[end] != '\n') end++;
    // mutate: ignore (what is asked is trimmed, so a match never begins with a blank)
    while (start < hit.start && (text.ptr[start] == ' ' || text.ptr[start] == '\t')) start++;
    while (end > hit.end && (text.ptr[end - 1] == ' ' || text.ptr[end - 1] == '\t')) end--;
    bool cut_before = hit.start - start > LINE_BEFORE;
    if (cut_before) {
        start = hit.start - LINE_BEFORE;
        while (start < hit.start && !utf8_is_boundary((u8)text.ptr[start])) start++;
    }
    bool cut_after = end - start > THREAD_FOUND_LINE;
    if (cut_after) {
        end = start + THREAD_FOUND_LINE;
        while (end > start && !utf8_is_boundary((u8)text.ptr[end])) end--;
    }
    Str line = str_fmt(arena, "%s%.*s%s", cut_before ? "\xe2\x80\xa6" : "", (int)(end - start),
                       text.ptr + start, cut_after ? "\xe2\x80\xa6" : "");
    // A tab has no width of its own in a list.
    for (usize i = 0; i < line.len; i++) // mutate: ignore (never a tab first, a NUL after the end)
        if (line.ptr[i] == '\t') ((char *)line.ptr)[i] = ' ';
    return line;
}

u32 thread_index_search(const ThreadIndex *x, Str query, u32 max, Arena *arena, ThreadFound **out) {
    *out = NULL;
    query = str_trim(query);
    Search *s = search_new(query, 0, NULL);
    if (!s || !max) {
        search_free(s); // mutate: ignore (a leak, which no test on macOS sees)
        return 0;
    }
    ThreadFound *found = arena_alloc_n(arena, ThreadFound, max);
    u32 n = 0;
    SearchHits hits = {0};
    for (usize i = 0; i < x->threads.len && n < max; i++) {
        const Indexed *in = &x->threads.items[i];
        for (usize k = in->messages.len; k-- > 0 && n < max;) {
            const Message *m = &in->messages.items[k];
            array_clear(&hits);
            search_all(s, m->text, 1, &hits);
            if (!hits.len) continue;
            found[n++] = (ThreadFound){in->id,  in->title,
                                       m->note, (NoteKind)m->kind,
                                       m->at,   found_line(arena, m->text, hits.items[0])};
        }
    }
    array_free(&hits); // mutate: ignore (a leak, which no test on macOS sees)
    search_free(s);    // mutate: ignore (the same)
    *out = found;
    return n;
}
