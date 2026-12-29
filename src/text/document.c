#include "text/document.h"

#include "base/pool.h"
#include "platform/os.h"
#include "text/diff.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>

LineEnding text_detect_line_ending(Str s) {
    // The first line break decides.
    usize i = str_find_char(s, '\n');
    if (i != STR_NPOS && i > 0 && s.ptr[i - 1] == '\r') return LINE_ENDING_CRLF;
    return LINE_ENDING_LF;
}

Str text_normalize_newlines(Arena *arena, Str s) {
    if (str_find_char(s, '\r') == STR_NPOS) return s;
    char *out = arena_push(arena, s.len + 1, 1);
    usize o = 0;
    for (usize i = 0; i < s.len; i++) {
        if (s.ptr[i] == '\r') {
            out[o++] = '\n';
            if (i + 1 < s.len && s.ptr[i + 1] == '\n') i++;
        } else {
            out[o++] = s.ptr[i];
        }
    }
    out[o] = 0;
    return (Str){out, o};
}

static char *dup_cstr(const char *s) {
    usize n = strlen(s) + 1;
    char *p = malloc(n);
    ASSERT(p);
    memcpy(p, s, n);
    return p;
}

// Decodes file bytes into buffer text, recording what was learned on the way.
static Str decode_file(Arena *arena, Str raw, Document *doc) {
    Str bom = encoding_bom(doc->encoding);
    if (doc->encoding_chosen)
        doc->has_bom = bom.len && str_starts_with(raw, bom);
    else
        doc->encoding = encoding_detect(raw, doc->fallback, &doc->has_bom);
    if (doc->has_bom) raw = str_sub(raw, encoding_bom(doc->encoding).len, raw.len);
    Str text = encoding_decode(arena, doc->encoding, raw, &doc->lossy);
    doc->line_ending = text_detect_line_ending(text);
    return text_normalize_newlines(arena, text);
}

static void take_disk(Document *doc) {
    FileInfo info = os_file_info(doc->path);
    doc->on_disk = info.exists;
    doc->disk_size = info.size;
    doc->disk_mtime_ns = info.mtime_ns;
}

static void remember_disk(Document *doc) {
    take_disk(doc);
    version_free(&doc->saved_version);
    doc->saved_version = version_clone(buf_edit_version(doc->buf));
}

Document *doc_new(u32 replica) {
    Document *doc = calloc(1, sizeof *doc);
    ASSERT(doc);
    doc->buf = buf_new(replica, S(""));
    doc->fallback = ENCODING_FALLBACK_DEFAULT;
    return doc;
}

Document *doc_open(u32 replica, const char *path) {
    return doc_open_as(replica, path, ENCODING_FALLBACK_DEFAULT);
}

Document *doc_open_as(u32 replica, const char *path, Encoding fallback) {
    ArenaMark scratch = scratch_begin(NULL);
    Str raw;
    if (!os_read_file(scratch.arena, path, &raw)) {
        scratch_end(scratch);
        return NULL;
    }
    // Testing it takes a 4 GB file. mutate: ignore
    if (raw.len >= UINT32_MAX) { // offsets in a buffer are 32 bits; mutate: ignore
        scratch_end(scratch);    // mutate: ignore
        errno = EFBIG;           // mutate: ignore
        return NULL;
    }
    Document *doc = calloc(1, sizeof *doc);
    ASSERT(doc);
    doc->fallback = fallback;
    Str text = decode_file(scratch.arena, raw, doc);
    doc->buf = buf_new(replica, text);
    doc->path = dup_cstr(path);
    remember_disk(doc);
    scratch_end(scratch);
    return doc;
}

void doc_free(Document *doc) {
    if (!doc) return;
    buf_free(doc->buf);
    version_free(&doc->saved_version);
    free(doc->path);
    free(doc);
}

// The text as the file holds it but for its encoding: UTF-8, with the document's line endings.
static Str text_with_line_endings(Arena *arena, const Document *doc) {
    Str text = rope_to_str(buf_text(doc->buf), arena);
    if (doc->line_ending == LINE_ENDING_LF) return text;
    usize breaks = 0;
    for (usize i = 0; i < text.len; i++) breaks += text.ptr[i] == '\n';
    char *out = arena_push(arena, text.len + breaks + 1, 1);
    usize o = 0;
    for (usize i = 0; i < text.len; i++) {
        if (text.ptr[i] == '\n') out[o++] = '\r';
        out[o++] = text.ptr[i];
    }
    return (Str){out, o};
}

bool doc_unencodable(const Document *doc, u32 *at) {
    // A buffer holds valid UTF-8, which the Unicode encodings write whole: the usual case,
    // answered without a copy of the text.
    if (!encoding_is_single_byte(doc->encoding)) return false; // mutate: ignore (the same answer)
    ArenaMark scratch = scratch_begin(NULL);
    usize bad = encoding_unencodable(doc->encoding, rope_to_str(buf_text(doc->buf), scratch.arena));
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    if (bad != STR_NPOS && at) *at = (u32)bad;
    return bad != STR_NPOS;
}

void doc_set_encoding(Document *doc, Encoding encoding, bool bom) {
    doc->encoding = encoding;
    doc->has_bom = bom && encoding_bom(encoding).len > 0;
    doc->encoding_chosen = true;
}

// The file's bytes: the mark, then the text in the document's encoding and line endings.
// False, with errno EILSEQ, when the encoding has no bytes for a character of the text.
static bool encode_file(const Document *doc, ByteBuf *out) {
    ArenaMark scratch = scratch_begin(NULL);
    if (doc->has_bom) {
        Str bom = encoding_bom(doc->encoding);
        array_append(out, (const u8 *)bom.ptr, bom.len);
    }
    bool ok = encoding_encode(out, doc->encoding, text_with_line_endings(scratch.arena, doc));
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    if (!ok) errno = EILSEQ;
    return ok;
}

bool doc_save(Document *doc, const char *path) {
    const char *target = path ? path : doc->path;
    if (!target) {
        errno = ENOENT;
        return false;
    }
    ByteBuf out = {0};
    bool ok =
        encode_file(doc, &out) && os_write_file(target, (Str){(const char *)out.items, out.len});
    int error = errno;
    array_free(&out); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
    if (!ok) {
        errno = error; // mutate: ignore (free does not change errno here; C does not promise it)
        return false;
    }
    // Only now is the file the document's: a save that failed leaves it bound to the old one.
    if (target != doc->path) {
        char *taken = dup_cstr(target);
        free(doc->path); // mutate: ignore (a leak, not seen by LeakSanitizer on macOS)
        doc->path = taken;
    }
    remember_disk(doc);
    return true;
}

bool doc_is_dirty(const Document *doc) {
    if (!doc->path) return buf_len(doc->buf) > 0;
    // Cursors are operations too, and say nothing about the file.
    return !version_eq(&doc->saved_version, buf_edit_version(doc->buf));
}

DiskState doc_disk_state(const Document *doc) {
    if (!doc->path) return DISK_UNCHANGED;
    FileInfo info = os_file_info(doc->path);
    if (!info.exists) return doc->on_disk ? DISK_DELETED : DISK_UNCHANGED;
    if (!doc->on_disk || info.size != doc->disk_size || info.mtime_ns != doc->disk_mtime_ns)
        return DISK_MODIFIED;
    return DISK_UNCHANGED;
}

DocSave doc_save_if_unchanged(Document *doc) {
    if (doc_disk_state(doc) == DISK_MODIFIED) return DOC_SAVE_CHANGED_ON_DISK;
    return doc_save(doc, NULL) ? DOC_SAVED : DOC_SAVE_FAILED;
}

void doc_accept_disk(Document *doc) {
    if (doc->path) take_disk(doc);
}

void doc_set_text(Document *doc, Str text) {
    ArenaMark scratch = scratch_begin(NULL);
    // Only the lines that differ, so cursors, folds and excerpts elsewhere in
    // the file stay where they are.
    Str old = rope_to_str(buf_text(doc->buf), scratch.arena);
    DiffHunks hunks = {0};
    diff_lines(old, text, &hunks);
    Rope next = rope_from_str(text), now = rope_clone(buf_text(doc->buf));
    buf_transaction_begin(doc->buf);
    for (usize i = hunks.len; i-- > 0;) {
        DiffHunk h = hunks.items[i];
        u32 a = rope_line_start(&now, h.old_start),
            b = rope_line_start(&now, h.old_start + h.old_count);
        u32 c = rope_line_start(&next, h.new_start),
            d = rope_line_start(&next, h.new_start + h.new_count);
        buf_edit(doc->buf, a, b, str_sub(text, c, d));
    }
    // What is left is at most a newline at the end of the file.
    rope_free(&now);
    if (!rope_eq(buf_text(doc->buf), &next)) buf_edit(doc->buf, 0, buf_len(doc->buf), text);
    buf_transaction_end(doc->buf);
    rope_free(&next);
    array_free(&hunks);
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
}

bool doc_reload(Document *doc) {
    if (!doc->path) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str raw;
    if (!os_read_file(scratch.arena, doc->path, &raw)) {
        scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
        return false;
    }
    doc_set_text(doc, decode_file(scratch.arena, raw, doc));
    remember_disk(doc);
    scratch_end(scratch);
    return true;
}

bool doc_reload_as(Document *doc, Encoding encoding) {
    Encoding was = doc->encoding;
    bool was_chosen = doc->encoding_chosen;
    doc->encoding = encoding;
    doc->encoding_chosen = true;
    if (doc_reload(doc)) return true;
    doc->encoding = was;
    doc->encoding_chosen = was_chosen;
    return false;
}

Str doc_decode(Arena *arena, Str raw, Encoding fallback) {
    Document scratch_doc = {.fallback = fallback};
    return decode_file(arena, raw, &scratch_doc);
}

Str doc_decode_as(Arena *arena, Str raw, Encoding encoding) {
    Document scratch_doc = {.encoding = encoding, .encoding_chosen = true};
    return decode_file(arena, raw, &scratch_doc);
}

// --- loading on the thread pool ----------------------------------------------------

struct DocLoad {
    char *path;
    usize chunk;
    Encoding fallback;
    ThreadPool *pool;
    atomic_int refs; // the main thread's and, once started, the job's
    atomic_bool cancelled;
    atomic_int state; // DocLoadState
    atomic_int error; // errno of a failed load
    _Atomic u64 done, total;
    u64 woken_at;     // job only: bytes read at the last wake
    Document *result; // the job's, until doc_load_finish takes its text
};

static void load_release(DocLoad *l) {
    // A mutant here leaks, which LeakSanitizer sees on Linux only.
    if (atomic_fetch_sub(&l->refs, 1) != 1) return; // mutate: ignore
    doc_free(l->result);                            // mutate: ignore
    free(l->path);                                  // mutate: ignore
    free(l);                                        // mutate: ignore
}

// Completions only wake the main thread, which polls: nothing to run, and nothing lost when
// the pool is freed with one pending.
static void load_wake(void *arg) {
    UNUSED(arg);
}

static bool load_progress(void *user, u64 done, u64 total) {
    DocLoad *l = user;
    atomic_store(&l->total, total);
    atomic_store(&l->done, done);
    // A wake for every 2% read moves a bar smoothly, and is few enough to cost nothing.
    // Only how often the main thread wakes, which no headless test sees.
    if (done - l->woken_at >= total / 50) {       // mutate: ignore
        l->woken_at = done;                       // mutate: ignore
        pool_post_main(l->pool, load_wake, NULL); // mutate: ignore
    }
    return !atomic_load(&l->cancelled);
}

static void load_job(void *arg) {
    DocLoad *l = arg;
    Arena *arena = arena_new(0); // mutate: ignore (the default block size)
    // What is on disk is looked at before reading, so a change made while the file is read is
    // seen as one afterwards.
    FileInfo info = os_file_info(l->path);
    Str raw;
    int error = 0;
    if (atomic_load(&l->cancelled)) {
        error = ECANCELED; // mutate: ignore (the read would stop at its first chunk anyway)
    } else if (!os_read_file_chunked(arena, l->path, &raw, l->chunk, load_progress, l)) {
        error = errno ? errno : EIO;
    } else if (raw.len >= UINT32_MAX) { // mutate: ignore (testing it takes a 4 GB file)
        error = EFBIG;                  // mutate: ignore
    } else {
        Document *doc = calloc(1, sizeof *doc);
        ASSERT(doc);
        doc->fallback = l->fallback;
        Str text = decode_file(arena, raw, doc);
        // Nobody looks at a cancelled load.
        if (atomic_load(&l->cancelled)) {
            free(doc);         // mutate: ignore
            error = ECANCELED; // mutate: ignore
        } else {
            doc->buf = buf_new(1, text);
            doc->on_disk = info.exists;
            doc->disk_size = info.size;
            doc->disk_mtime_ns = info.mtime_ns;
            l->result = doc;
        }
    }
    arena_free(arena); // mutate: ignore (a leak)
    atomic_store(&l->error, error);
    atomic_store(&l->state, error ? DOC_LOAD_FAILED : DOC_LOAD_DONE);
    if (!atomic_load(&l->cancelled)) pool_post_main(l->pool, load_wake, NULL); // mutate: ignore
    load_release(l); // mutate: ignore (a leak)
}

DocLoad *doc_load_new(const char *path, usize chunk, Encoding fallback) {
    DocLoad *l = calloc(1, sizeof *l);
    ASSERT(l);
    l->path = dup_cstr(path);
    l->fallback = fallback;
    l->chunk = chunk ? chunk : DOC_LOAD_CHUNK; // mutate: ignore (only the size of a read)
    atomic_init(&l->refs, 1);
    // Zero, as calloc left them: the stores are for the atomics' sake.
    atomic_init(&l->cancelled, false);        // mutate: ignore
    atomic_init(&l->state, DOC_LOAD_WAITING); // mutate: ignore
    atomic_init(&l->error, 0);                // mutate: ignore
    atomic_init(&l->done, 0);                 // mutate: ignore
    atomic_init(&l->total, 0);                // mutate: ignore
    return l;
}

void doc_load_start(DocLoad *l, ThreadPool *pool) {
    if (atomic_load(&l->state) != DOC_LOAD_WAITING) return;
    l->pool = pool;
    atomic_store(&l->state, DOC_LOAD_RUNNING);
    atomic_fetch_add(&l->refs, 1);
    pool_submit_named(pool, "Files", load_job, l);
}

DocLoadState doc_load_poll(const DocLoad *load, u64 *done, u64 *total) {
    DocLoad *l = (DocLoad *)load; // C11 atomics are not read through a const pointer
    if (done) *done = atomic_load(&l->done);
    if (total) *total = atomic_load(&l->total);
    return (DocLoadState)atomic_load(&l->state);
}

int doc_load_error(const DocLoad *load) {
    return atomic_load(&((DocLoad *)load)->error);
}

bool doc_load_finish(DocLoad *l, Document *doc) {
    if (atomic_load(&l->state) != DOC_LOAD_DONE || !l->result) return false;
    Document *got = l->result;
    if (!buf_adopt_base(doc->buf, got->buf)) {
        // The document was written to after all: the text replaces what it holds, as one edit.
        ArenaMark scratch = scratch_begin(NULL);
        buf_edit(doc->buf, 0, buf_len(doc->buf), rope_to_str(buf_text(got->buf), scratch.arena));
        scratch_end(scratch); // mutate: ignore (scratch memory kept)
    }
    doc->line_ending = got->line_ending;
    doc->encoding = got->encoding;
    doc->fallback = got->fallback;
    doc->has_bom = got->has_bom;
    doc->lossy = got->lossy;
    doc->on_disk = got->on_disk;
    doc->disk_size = got->disk_size;
    doc->disk_mtime_ns = got->disk_mtime_ns;
    version_free(&doc->saved_version); // mutate: ignore (a leak)
    doc->saved_version = version_clone(buf_edit_version(doc->buf));
    l->result = NULL;
    doc_free(got); // mutate: ignore (a leak)
    return true;
}

void doc_load_free(DocLoad *l) {
    if (!l) return;
    atomic_store(&l->cancelled, true); // mutate: ignore (the load only runs to its end)
    load_release(l);                   // mutate: ignore (a leak)
}

Document *doc_new_loading(u32 replica, const char *path, u64 disk_size, i64 disk_mtime_ns) {
    Document *doc = doc_new(replica);
    doc->path = dup_cstr(path);
    doc->on_disk = true;
    doc->disk_size = disk_size;
    doc->disk_mtime_ns = disk_mtime_ns;
    return doc;
}
