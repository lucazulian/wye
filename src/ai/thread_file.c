#include "ai/thread_file.h"

#include "base/sha256.h"
#include "base/utf8.h"
#include "platform/os.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static const char *const k_state_names[THREAD_STATE_COUNT] = {"idle", "working", "done", "failed",
                                                              "asking"};

const char *thread_state_name(ThreadState s) {
    return (u32)s < THREAD_STATE_COUNT ? k_state_names[s] : "idle";
}

bool thread_state_parse(Str name, ThreadState *out) {
    for (u32 i = 0; i < THREAD_STATE_COUNT; i++)
        if (str_eq(name, str_from_cstr(k_state_names[i]))) {
            *out = (ThreadState)i;
            return true;
        }
    return false;
}

bool thread_state_wants_person(ThreadState s) {
    return s == THREAD_ASKING || s == THREAD_DONE || s == THREAD_FAILED;
}

void thread_record_free(ThreadRecord *r) {
    free((char *)r->draft.ptr);
    transcript_clear(&r->transcript);
    ai_conversation_free(&r->conversation);
    queue_clear(&r->queue);
    agent_plan_free(&r->plan);
    *r = (ThreadRecord){0};
}

bool thread_id_valid(Str id) {
    if (!id.len || id.len >= sizeof((ThreadRecord *)0)->id) return false;
    for (usize i = 0; i < id.len; i++) {
        char c = id.ptr[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

void thread_new_id(char *out, usize cap) {
    static atomic_uint counter;
    u64 bits = 0;
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        if (read(fd, &bits, sizeof bits) != (ssize_t)sizeof bits) bits = 0;
        close(fd);
    }
    // Without the system's randomness, the clock, the process and a count still differ.
    bits ^= hash_u64(os_now_ns() ^ ((u64)getpid() << 32) ^ atomic_fetch_add(&counter, 1));
    snprintf(out, cap, "%010llx-%08llx", (unsigned long long)time(NULL),
             (unsigned long long)(bits & 0xffffffffull));
}

// --- writing ---------------------------------------------------------------------------------

static const char *const k_note_kinds[] = {"user", "assistant", "thought", "tool", "error", "info"};
static const char *const k_note_status[] = {"plain", "running", "done", "failed"};
static const char *const k_block_kinds[] = {"text", "tool_use", "tool_result", "opaque"};

static Str buf_str(const ByteBuf *b) {
    return (Str){(const char *)b->items, b->len};
}

static void put_field(JsonWriter *w, const char *key, const char *value) {
    json_key(w, key);
    json_write_str(w, str_from_cstr(value));
}

void thread_encode(const ThreadRecord *r, ByteBuf *out) {
    JsonWriter w = json_writer(out);
    json_begin_object(&w);
    json_key(&w, "version");
    json_write_int(&w, THREAD_FILE_VERSION);
    put_field(&w, "id", r->id);
    put_field(&w, "name", r->name);
    put_field(&w, "agent", r->agent);
    put_field(&w, "model", r->model);
    put_field(&w, "session", r->session);
    put_field(&w, "root", r->root);
    put_field(&w, "worktree", r->worktree);
    put_field(&w, "branch", r->branch);
    put_field(&w, "base", r->base);
    if (r->seen[0]) put_field(&w, "seen_worktree", r->seen);
    if (r->seen_branch[0]) put_field(&w, "seen_branch", r->seen_branch);
    put_field(&w, "mode", r->mode);
    if (r->review[0]) put_field(&w, "review", r->review);
    if (r->proposals[0]) put_field(&w, "proposals", r->proposals);
    if (r->parent[0]) put_field(&w, "parent", r->parent);
    if (r->plan.text) {
        json_key(&w, "plan");
        agent_plan_encode(&r->plan, &w);
    }
    json_key(&w, "created");
    json_write_int(&w, r->created);
    json_key(&w, "updated");
    json_write_int(&w, r->updated);
    json_key(&w, "archived");
    json_write_bool(&w, r->archived);
    json_key(&w, "unseen");
    json_write_bool(&w, r->unseen);
    json_key(&w, "shown");
    json_write_bool(&w, r->shown);
    json_key(&w, "order");
    json_write_int(&w, r->order);
    json_key(&w, "draft");
    json_write_str(&w, r->draft);

    json_key(&w, "notes");
    json_begin_array(&w);
    for (usize i = 0; i < r->transcript.notes.len; i++) {
        const Note *n = &r->transcript.notes.items[i];
        json_begin_object(&w);
        put_field(&w, "kind", k_note_kinds[n->kind]);
        if (n->status != NOTE_PLAIN) put_field(&w, "status", k_note_status[n->status]);
        json_key(&w, "text");
        json_write_str(&w, buf_str(&n->text));
        if (n->detail.len) {
            json_key(&w, "detail");
            json_write_str(&w, buf_str(&n->detail));
        }
        if (n->id[0]) put_field(&w, "id", n->id);
        if (n->at) {
            json_key(&w, "at");
            json_write_int(&w, n->at);
        }
        if (n->until && n->until != n->at) {
            json_key(&w, "until");
            json_write_int(&w, n->until);
        }
        if (n->pinned) {
            json_key(&w, "pinned");
            json_write_bool(&w, true);
        }
        json_end_object(&w);
    }
    json_end_array(&w);

    json_key(&w, "messages");
    json_begin_array(&w);
    for (usize i = 0; i < r->conversation.messages.len; i++) {
        const AiMessage *m = &r->conversation.messages.items[i];
        json_begin_object(&w);
        json_key(&w, "assistant");
        json_write_bool(&w, m->assistant);
        json_key(&w, "blocks");
        json_begin_array(&w);
        for (usize k = 0; k < m->blocks.len; k++) {
            const AiBlock *b = &m->blocks.items[k];
            json_begin_object(&w);
            put_field(&w, "kind", k_block_kinds[b->kind]);
            put_field(&w, "text", b->text ? b->text : "");
            if (b->id && b->id[0]) put_field(&w, "id", b->id);
            if (b->name && b->name[0]) put_field(&w, "name", b->name);
            if (b->signature && b->signature[0]) put_field(&w, "signature", b->signature);
            if (b->is_error) {
                json_key(&w, "error");
                json_write_bool(&w, true);
            }
            json_end_object(&w);
        }
        json_end_array(&w);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_key(&w, "context_tokens");
    json_write_int(&w, (i64)r->conversation.context);
    if (r->conversation.summary) {
        put_field(&w, "summary", r->conversation.summary);
        json_key(&w, "summarised");
        json_write_int(&w, (i64)r->conversation.summarised);
    }

    json_key(&w, "queue");
    json_begin_array(&w);
    for (usize i = 0; i < r->queue.items.len; i++) {
        const Queued *q = &r->queue.items.items[i];
        if (!q->text.len) continue; // images alone are not kept
        json_begin_object(&w);
        json_key(&w, "text");
        json_write_str(&w, q->text);
        json_key(&w, "shown");
        json_write_str(&w, q->shown);
        json_end_object(&w);
    }
    json_end_array(&w);
    json_end_object(&w);
}

// --- reading ---------------------------------------------------------------------------------

typedef struct Reader {
    Arena *arena;
    Str *error;
    bool ok;
} Reader;

static void fail(Reader *rd, const char *why) {
    if (rd->ok) *rd->error = str_fmt(rd->arena, "%s", why);
    rd->ok = false;
}

// A string member: missing is empty; anything but a string, or text that is not UTF-8, fails.
static Str text_of(Reader *rd, const JsonValue *obj, const char *key) {
    const JsonValue *v = json_get(obj, key);
    if (!v || v->type == JSON_NULL) return S("");
    if (v->type != JSON_STRING || !utf8_valid(v->string) ||
        memchr(v->string.ptr ? v->string.ptr : "", 0, v->string.len)) {
        fail(rd, "a text field is not text");
        return S("");
    }
    return v->string;
}

// Into a fixed field: too long fails, unless `cut`, which keeps what fits on a character
// boundary.
static void field(Reader *rd, const JsonValue *obj, const char *key, char *out, usize cap,
                  bool cut) {
    Str s = text_of(rd, obj, key);
    if (s.len >= cap) {
        if (!cut) {
            fail(rd, "a field is too long");
            s = S("");
        } else {
            s.len = cap - 1;
            while (s.len && !utf8_is_boundary((u8)s.ptr[s.len])) s.len--;
        }
    }
    memcpy(out, s.ptr ? s.ptr : "", s.len);
    out[s.len] = 0;
}

static i64 number(const JsonValue *obj, const char *key) {
    return json_int(json_get(obj, key), 0);
}

static int index_of(Str s, const char *const *names, int count) {
    for (int i = 0; i < count; i++)
        if (str_eq(s, str_from_cstr(names[i]))) return i;
    return -1;
}

static const JsonValue *list(Reader *rd, const JsonValue *obj, const char *key, u32 max) {
    const JsonValue *v = json_get(obj, key);
    if (!v) return NULL;
    if (v->type != JSON_ARRAY || v->item_count > max) {
        fail(rd, "a list is not a list, or too long");
        return NULL;
    }
    return v;
}

static void read_notes(Reader *rd, const JsonValue *notes, Transcript *t) {
    for (u32 i = 0; notes && rd->ok && i < notes->item_count; i++) {
        const JsonValue *o = notes->items[i];
        if (o->type != JSON_OBJECT) {
            fail(rd, "a note is not an object");
            return;
        }
        int kind = index_of(text_of(rd, o, "kind"), k_note_kinds, (int)ARRAY_LEN(k_note_kinds));
        Str status_name = text_of(rd, o, "status");
        int status = status_name.len
                         ? index_of(status_name, k_note_status, (int)ARRAY_LEN(k_note_status))
                         : NOTE_PLAIN;
        if (kind < 0 || status < 0) {
            fail(rd, "a note of an unknown kind");
            return;
        }
        Str text = text_of(rd, o, "text"), detail = text_of(rd, o, "detail");
        char id[sizeof((Note *)0)->id];
        field(rd, o, "id", id, sizeof id, false);
        if (!rd->ok) return;
        Note *n = transcript_add(t, (NoteKind)kind, text);
        // A call that was under way when the file was written never finished.
        n->status = status == NOTE_RUNNING ? NOTE_FAILED : (NoteStatus)status;
        array_append(&n->detail, (const u8 *)detail.ptr, detail.len);
        memcpy(n->id, id, sizeof id);
        // When it was said, if the file says: a time that cannot be one is taken as unknown.
        n->at = MAX(number(o, "at"), 0);
        n->until = MAX(number(o, "until"), n->at);
        // Only a message can be pinned: a pin on anything else is not one Wye wrote.
        n->pinned = note_is_message(n) && json_bool(json_get(o, "pinned"), false);
    }
}

static void read_messages(Reader *rd, const JsonValue *messages, AiConversation *c) {
    for (u32 i = 0; messages && rd->ok && i < messages->item_count; i++) {
        const JsonValue *o = messages->items[i];
        const JsonValue *blocks =
            o->type == JSON_OBJECT ? list(rd, o, "blocks", AI_MAX_BLOCKS) : NULL;
        if (!blocks || !blocks->item_count) {
            fail(rd, "a message has no blocks");
            return;
        }
        AiMessage *m = ai_add_message(c, json_bool(json_get(o, "assistant"), false));
        for (u32 k = 0; rd->ok && k < blocks->item_count; k++) {
            const JsonValue *b = blocks->items[k];
            int kind = b->type == JSON_OBJECT ? index_of(text_of(rd, b, "kind"), k_block_kinds,
                                                         (int)ARRAY_LEN(k_block_kinds))
                                              : -1;
            if (kind < 0) {
                fail(rd, "a block of an unknown kind");
                return;
            }
            Str text = text_of(rd, b, "text"), id = text_of(rd, b, "id"),
                name = text_of(rd, b, "name");
            if (id.len > 256 || name.len > 256) fail(rd, "a block's id or name is too long");
            if ((kind == AI_TOOL_USE || kind == AI_TOOL_RESULT) && !id.len)
                fail(rd, "a tool call without its id");
            if (!rd->ok) return;
            ai_add_block(m, (AiBlockKind)kind, text, id, name,
                         json_bool(json_get(b, "error"), false));
            ai_block_set_signature(&array_last(&m->blocks), text_of(rd, b, "signature"));
        }
    }
}

// The summary of a compacted thread, and how many messages it stands for. One that stands for
// messages the thread does not have, or that would leave the results of calls without their
// calls, is not a summary this version wrote.
static void read_summary(Reader *rd, const JsonValue *root, AiConversation *c) {
    Str summary = text_of(rd, root, "summary");
    if (!rd->ok || !summary.len) return;
    i64 summarised = number(root, "summarised");
    // The message after those it stands for, when there is one (a negative number is past
    // every message, as an unsigned one).
    const AiMessage *next =
        (u64)summarised < c->messages.len ? &c->messages.items[summarised] : NULL;
    if (summarised <= 0 || (u64)summarised > c->messages.len ||
        (next && !next->assistant && next->blocks.items[0].kind == AI_TOOL_RESULT)) {
        fail(rd, "its summary does not stand for its messages");
        return;
    }
    ai_conversation_set_summary(c, summary, (usize)summarised);
}

// Calls the model asked for and that were never answered (Wye stopped while they ran) get an
// answer, or no provider would take the conversation again.
static void answer_dangling(AiConversation *c) {
    if (!c->messages.len) return;
    const AiMessage *last = &array_last(&c->messages);
    if (!last->assistant) return;
    AiMessage results = {0};
    for (usize i = 0; i < last->blocks.len; i++) {
        const AiBlock *b = &last->blocks.items[i];
        if (b->kind == AI_TOOL_USE)
            ai_add_block(&results, AI_TOOL_RESULT,
                         S("Not finished: Wye was closed while this call was under way."),
                         str_from_cstr(b->id), S(""), true);
    }
    if (results.blocks.len)
        array_push(&c->messages, results);
    else
        ai_message_free(&results);
}

bool thread_decode(Str json, ThreadRecord *out, Arena *arena, Str *error) {
    *out = (ThreadRecord){0};
    Str why = S("");
    Reader rd = {arena, error, true};
    if (json.len > THREAD_FILE_MAX) {
        fail(&rd, "the file is too big");
        return false;
    }
    const JsonValue *root = json_parse(arena, json, &why);
    if (!root || root->type != JSON_OBJECT) {
        *error = str_fmt(arena, "not a thread: %.*s", STR_ARG(why.len ? why : S("not an object")));
        return false;
    }
    if (number(root, "version") != THREAD_FILE_VERSION) {
        *error = S("a thread written by another version of Wye");
        return false;
    }
    field(&rd, root, "id", out->id, sizeof out->id, false);
    if (rd.ok && !thread_id_valid(str_from_cstr(out->id))) fail(&rd, "the thread's id is not one");
    field(&rd, root, "name", out->name, sizeof out->name, true);
    field(&rd, root, "agent", out->agent, sizeof out->agent, false);
    field(&rd, root, "model", out->model, sizeof out->model, false);
    field(&rd, root, "session", out->session, sizeof out->session, false);
    field(&rd, root, "root", out->root, sizeof out->root, false);
    field(&rd, root, "worktree", out->worktree, sizeof out->worktree, false);
    field(&rd, root, "branch", out->branch, sizeof out->branch, false);
    field(&rd, root, "base", out->base, sizeof out->base, false);
    field(&rd, root, "seen_worktree", out->seen, sizeof out->seen, false);
    field(&rd, root, "seen_branch", out->seen_branch, sizeof out->seen_branch, false);
    field(&rd, root, "mode", out->mode, sizeof out->mode, false);
    field(&rd, root, "review", out->review, sizeof out->review, false);
    field(&rd, root, "proposals", out->proposals, sizeof out->proposals, false);
    field(&rd, root, "parent", out->parent, sizeof out->parent, false);
    if (rd.ok && out->parent[0] && !thread_id_valid(str_from_cstr(out->parent)))
        fail(&rd, "the id of the thread that delegated it is not one");
    const JsonValue *plan = json_get(root, "plan");
    if (rd.ok && plan && !agent_plan_decode(plan, &out->plan)) fail(&rd, "its plan is not one");
    out->created = number(root, "created");
    out->updated = number(root, "updated");
    out->archived = json_bool(json_get(root, "archived"), false);
    out->unseen = json_bool(json_get(root, "unseen"), false);
    out->shown = json_bool(json_get(root, "shown"), false);
    i64 order = number(root, "order");
    out->order = (i32)CLAMP(order, -1000000, 1000000);
    Str draft = text_of(&rd, root, "draft");
    const JsonValue *notes = list(&rd, root, "notes", THREAD_NOTES_MAX);
    const JsonValue *messages = list(&rd, root, "messages", THREAD_MESSAGES_MAX);
    const JsonValue *queue = list(&rd, root, "queue", QUEUE_MAX);
    read_notes(&rd, notes, &out->transcript);
    read_messages(&rd, messages, &out->conversation);
    i64 context = number(root, "context_tokens");
    out->conversation.context = (u64)CLAMP(context, 0, UINT32_MAX);
    read_summary(&rd, root, &out->conversation);
    for (u32 i = 0; queue && rd.ok && i < queue->item_count; i++) {
        Str text = text_of(&rd, queue->items[i], "text"),
            shown = text_of(&rd, queue->items[i], "shown");
        if (rd.ok && text.len) queue_push(&out->queue, text, shown, NULL, 0);
    }
    if (!rd.ok) {
        thread_record_free(out);
        return false;
    }
    if (draft.len) {
        char *copy = malloc(draft.len);
        ASSERT(copy);
        memcpy(copy, draft.ptr, draft.len);
        out->draft = (Str){copy, draft.len};
    }
    answer_dangling(&out->conversation);
    // What waits goes only when the person says so: the thread was not working on it.
    queue_hold(&out->queue, true);
    return true;
}

// --- files -----------------------------------------------------------------------------------

static char *file_of(Arena *arena, const char *dir, const char *id) {
    return str_cstr(arena, str_fmt(arena, "%s/%s.json", dir, id));
}

// Every folder of the path, from the top.
static bool make_dirs(const char *path) {
    char buf[2048];
    usize n = strlen(path);
    if (!n || n >= sizeof buf) return false;
    memcpy(buf, path, n + 1);
    for (usize i = 1; i < n; i++)
        if (buf[i] == '/') {
            buf[i] = 0;
            os_make_dir(buf);
            buf[i] = '/';
        }
    return os_make_dir(buf);
}

bool thread_save(const char *dir, const ThreadRecord *r) {
    if (!thread_id_valid(str_from_cstr(r->id)) || !make_dirs(dir)) return false;
    ByteBuf out = {0};
    thread_encode(r, &out);
    ArenaMark scratch = scratch_begin(NULL);
    bool ok = os_write_file(file_of(scratch.arena, dir, r->id), buf_str(&out));
    scratch_end(scratch);
    array_free(&out);
    return ok;
}

static const char *const k_image_exts[] = {"png", "jpg", "gif", "webp"};

bool thread_image_name_valid(Str name) {
    // The shortest name has a 3-letter extension; a shorter bound is refused by the
    // extension's check below, so mutants of it are equivalent.
    if (!str_starts_with(name, S("pasted-")) || name.len < 7 + 16 + 4) // mutate: ignore
        return false;
    for (usize i = 7; i < 7 + 16; i++) {
        char c = name.ptr[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    if (name.ptr[7 + 16] != '.') return false;
    Str ext = str_sub(name, 7 + 16 + 1, name.len);
    for (usize i = 0; i < ARRAY_LEN(k_image_exts); i++)
        if (str_eq(ext, str_from_cstr(k_image_exts[i]))) return true;
    return false;
}

bool thread_save_image(const char *dir, Str bytes, const char *ext,
                       char name[THREAD_IMAGE_NAME_MAX]) {
    name[0] = 0;
    if (!bytes.len) return false;
    Sha256 h;
    char hex[65];
    sha256_init(&h);
    sha256_update(&h, bytes.ptr, bytes.len);
    sha256_finish(&h, hex);
    snprintf(name, THREAD_IMAGE_NAME_MAX, "pasted-%.16s.%s", hex, ext);
    if (!thread_image_name_valid(str_from_cstr(name)) || !make_dirs(dir)) {
        name[0] = 0;
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    char *path = str_cstr(scratch.arena, str_fmt(scratch.arena, "%s/%s", dir, name));
    // Named by its contents: a file already there is this picture.
    bool ok = os_file_info(path).exists || os_write_file(path, bytes);
    scratch_end(scratch); // mutate: ignore (the scratch arena is reused, not leaked)
    if (!ok) name[0] = 0;
    return ok;
}

bool thread_load(const char *dir, const char *id, ThreadRecord *out, Arena *arena, Str *error) {
    *out = (ThreadRecord){0};
    if (!thread_id_valid(str_from_cstr(id))) {
        *error = S("not a thread's id");
        return false;
    }
    char *path = file_of(arena, dir, id);
    FileInfo info = os_file_info(path);
    Str text;
    if (!info.exists || info.size > THREAD_FILE_MAX || !os_read_file(arena, path, &text)) {
        *error = S("the thread's file cannot be read");
        return false;
    }
    if (!thread_decode(text, out, arena, error)) return false;
    if (strcmp(out->id, id) != 0) {
        thread_record_free(out);
        *error = S("the file holds another thread");
        return false;
    }
    return true;
}

bool thread_delete(const char *dir, const char *id) {
    if (!thread_id_valid(str_from_cstr(id))) return false;
    ArenaMark scratch = scratch_begin(NULL);
    bool ok = os_remove_file(file_of(scratch.arena, dir, id));
    scratch_end(scratch);
    return ok;
}

// A line that is only a picture, as Markdown writes it: ![...](...).
static bool picture_line(Str line) {
    return line.len > 4 && line.ptr[0] == '!' && line.ptr[1] == '[' &&
           line.ptr[line.len - 1] == ')';
}

void thread_title(Str name, const Transcript *t, char *out, usize cap) {
    if (name.len) {
        snprintf(out, cap, "%.*s", STR_ARG(name));
        return;
    }
    // The first line with words, in the first message that has one: a message told again by
    // an agent may start with blank lines and a picture.
    bool pictures = false;
    for (usize i = 0; t && i < t->notes.len; i++) {
        const Note *n = &t->notes.items[i];
        if (n->kind != NOTE_USER) continue;
        Str rest = {(const char *)n->text.items, n->text.len};
        while (rest.len) {
            usize nl = str_find_char(rest, '\n');
            Str line = str_trim(str_sub(rest, 0, nl == STR_NPOS ? rest.len : nl));
            rest = nl == STR_NPOS ? S("") : str_sub(rest, nl + 1, rest.len);
            if (!line.len) continue;
            if (picture_line(line)) {
                pictures = true;
                continue;
            }
            usize len = MIN(line.len, MIN(cap - 4, 28));
            while (len < line.len && len > 0 && !utf8_is_boundary((u8)line.ptr[len])) len--;
            snprintf(out, cap, "%.*s%s", (int)len, line.ptr, len < line.len ? "\xe2\x80\xa6" : "");
            return;
        }
    }
    snprintf(out, cap, "%s", pictures ? "Image" : "New Thread");
}

static int by_update(const void *x, const void *y) {
    const ThreadSummary *a = x, *b = y;
    if (a->updated != b->updated) return a->updated < b->updated ? 1 : -1;
    return strcmp(a->id, b->id);
}

u32 thread_list(const char *dir, Arena *arena, ThreadSummary **out) {
    *out = NULL;
    DIR *d = opendir(dir);
    if (!d) return 0;
    ThreadSummary *items = arena_alloc_n(arena, ThreadSummary, THREADS_LISTED);
    u32 n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < THREADS_LISTED) {
        Str name = str_from_cstr(e->d_name);
        if (!str_ends_with(name, S(".json"))) continue;
        Str id = str_sub(name, 0, name.len - 5);
        if (!thread_id_valid(id)) continue;
        ThreadSummary *s = &items[n++];
        *s = (ThreadSummary){0};
        snprintf(s->id, sizeof s->id, "%.*s", STR_ARG(id));
        ArenaMark scratch = scratch_begin(arena);
        ThreadRecord r;
        Str why;
        if (!thread_load(dir, s->id, &r, scratch.arena, &why)) {
            s->broken = true;
            snprintf(s->title, sizeof s->title, "%s (cannot be read)", s->id);
            scratch_end(scratch);
            continue;
        }
        memcpy(s->name, r.name, sizeof s->name);
        memcpy(s->agent, r.agent, sizeof s->agent);
        memcpy(s->branch, r.branch[0] ? r.branch : r.seen_branch, sizeof s->branch);
        s->created = r.created;
        s->updated = r.updated;
        s->archived = r.archived;
        s->unseen = r.unseen;
        s->order = r.order;
        s->failed = r.transcript.notes.len && array_last(&r.transcript.notes).kind == NOTE_ERROR;
        for (usize i = 0; i < r.transcript.notes.len; i++)
            s->messages += r.transcript.notes.items[i].kind == NOTE_USER;
        thread_title(str_from_cstr(r.name), &r.transcript, s->title, sizeof s->title);
        thread_record_free(&r);
        scratch_end(scratch);
    }
    closedir(d);
    qsort(items, n, sizeof *items, by_update);
    *out = items;
    return n;
}
