#include "text/document.h"

#include "base/utf8.h"
#include "platform/os.h"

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
    doc->has_bom = str_starts_with(raw, S("\xEF\xBB\xBF"));
    if (doc->has_bom) raw = str_sub(raw, 3, raw.len);
    doc->lossy = !utf8_valid(raw);
    if (doc->lossy) raw = utf8_sanitize(arena, raw);
    doc->line_ending = text_detect_line_ending(raw);
    return text_normalize_newlines(arena, raw);
}

static void remember_disk(Document *doc) {
    FileInfo info = os_file_info(doc->path);
    doc->on_disk = info.exists;
    doc->disk_size = info.size;
    doc->disk_mtime_ns = info.mtime_ns;
    version_free(&doc->saved_version);
    doc->saved_version = version_clone(buf_version(doc->buf));
}

Document *doc_new(u32 replica) {
    Document *doc = calloc(1, sizeof *doc);
    ASSERT(doc);
    doc->buf = buf_new(replica, S(""));
    return doc;
}

Document *doc_open(u32 replica, const char *path) {
    ArenaMark scratch = scratch_begin(NULL);
    Str raw;
    if (!os_read_file(scratch.arena, path, &raw)) {
        scratch_end(scratch);
        return NULL;
    }
    Document *doc = calloc(1, sizeof *doc);
    ASSERT(doc);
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

bool doc_save(Document *doc, const char *path) {
    if (path && (!doc->path || strcmp(path, doc->path) != 0)) {
        free(doc->path);
        doc->path = dup_cstr(path);
    }
    if (!doc->path) return false;

    const Rope *rope = buf_text(doc->buf);
    ByteBuf out = {0};
    if (doc->has_bom) array_append(&out, (const u8 *)"\xEF\xBB\xBF", 3);
    RopeIter it;
    rope_iter_init(&it, rope, 0, rope_len(rope));
    Str chunk;
    while (rope_iter_next(&it, &chunk)) {
        if (doc->line_ending == LINE_ENDING_LF) {
            array_append(&out, (const u8 *)chunk.ptr, chunk.len);
            continue;
        }
        for (usize i = 0; i < chunk.len; i++) {
            if (chunk.ptr[i] == '\n') array_push(&out, (u8)'\r');
            array_push(&out, (u8)chunk.ptr[i]);
        }
    }
    bool ok = os_write_file(doc->path, (Str){(const char *)out.items, out.len});
    array_free(&out);
    if (ok) remember_disk(doc);
    return ok;
}

bool doc_is_dirty(const Document *doc) {
    if (!doc->path) return buf_len(doc->buf) > 0;
    return !version_eq(&doc->saved_version, buf_version(doc->buf));
}

DiskState doc_disk_state(const Document *doc) {
    if (!doc->path) return DISK_UNCHANGED;
    FileInfo info = os_file_info(doc->path);
    if (!info.exists) return doc->on_disk ? DISK_DELETED : DISK_UNCHANGED;
    if (!doc->on_disk || info.size != doc->disk_size || info.mtime_ns != doc->disk_mtime_ns)
        return DISK_MODIFIED;
    return DISK_UNCHANGED;
}

bool doc_reload(Document *doc) {
    if (!doc->path) return false;
    ArenaMark scratch = scratch_begin(NULL);
    Str raw;
    if (!os_read_file(scratch.arena, doc->path, &raw)) {
        scratch_end(scratch);
        return false;
    }
    Str text = decode_file(scratch.arena, raw, doc);
    buf_edit(doc->buf, 0, buf_len(doc->buf), text);
    remember_disk(doc);
    scratch_end(scratch);
    return true;
}
