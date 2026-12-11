#include "collab/session.h"

#include "base/arena.h"
#include "base/array.h"
#include "base/map.h"
#include "base/utf8.h"
#include "collab/crypto.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>

// Messages, inside the encrypted channel. Integers are little endian; a
// string is a u32 length and its bytes; an anchor is replica, value, offset
// (u32 each) and a bias byte; a version is a u32 count and that many u32.
enum {
    M_HELLO = 1,    // guest: u32 protocol, name, u32 replica to resume (0: none), token[16]
    M_WELCOME,      // host: u32 protocol, u32 replica, token[16]
    M_REFUSED,      // host: reason; the host hangs up
    M_FILES,        // host: u8 truncated, u32 count, (u8 is_dir, path)*
    M_PEERS,        // host: u32 count, (u32 replica, u8 flags, u32 following, name, path)*
    M_LOCATION,     // guest: u32 following, path
    M_OPEN,         // guest: u64 request, path
    M_OPEN_FAILED,  // host: u64 request, reason
    M_BUFFER,       // host: u64 request, u32 buffer, u8 dirty, path, base text
    M_OPS,          // both: u32 buffer, (u32 length, operation)*
    M_BUFFER_READY, // host: u32 buffer; its history has been sent
    M_CLOSE,        // guest: u32 buffer
    M_RESYNC,       // guest, after reconnecting: u32 buffer, version
    M_SYNCED,       // host: u32 buffer, version; what the guest lacked came before
    M_BUFFER_GONE,  // host: u32 buffer
    M_SAVE,         // guest: u64 request, u32 buffer
    M_SAVED,        // host: u64 request, u32 buffer, u8 ok, reason
    M_DIRTY,        // host: u32 buffer, u8 dirty
    M_LSP_REQUEST,  // guest: u64 request, u32 buffer, u8 kind, u8 trigger, anchor
    M_LSP_REPLY,    // host: u64 request, u8 kind, u8 ok, then by kind
    M_DIAGNOSTICS,  // host: u32 buffer, u32 count, (anchor, anchor, u8 severity, message)*
};

enum { PEER_HOST = 1, PEER_READ_ONLY = 2, PEER_ONLINE = 4 };

#define MAX_NAME (SESSION_NAME_MAX - 1)
#define MAX_REASON 300
#define MAX_TEXT MB(64) // a file's base text
#define MAX_PEERS 4096  // replicas a session hands out
#define MAX_CONNS 128   // connections at once
#define MAX_OPEN 256    // buffers one guest holds
#define MAX_PENDING 256
#define MAX_LOCATIONS 200
#define MAX_COMPLETIONS 500
#define MAX_DIAGNOSTICS 2000
#define MAX_HOVER KB(64)
#define MAX_FIELD KB(4)
#define OPS_BATCH KB(24)
#define CHECK_EVERY_NS 300000000ull

typedef struct HostBuffer {
    Session *s;
    u32 id;
    char *path;
    Buffer *buf;
    bool dirty;
    u64 diag_hash;
} HostBuffer;

typedef struct HostConn HostConn;

typedef struct Peer {
    u32 replica;
    u8 token[16];
    char name[SESSION_NAME_MAX];
    bool read_only;
    char path[SESSION_MAX_PATH];
    u32 following;
    U32Array open; // buffer ids
    // Of those, the ones a guest that came back has not asked to catch up on
    // yet: nothing new is sent for them, or it would hide what was lost.
    U32Array stale;
    HostConn *conn; // NULL while it is away
} Peer;

struct HostConn {
    u32 id;
    NetSecure sec;
    Peer *peer; // NULL until it has said hello
};

typedef struct PendingLsp {
    u64 tag, request;
    u32 replica, offset;
    u8 kind;
} PendingLsp;

typedef struct GuestBuffer {
    Session *s;
    u32 id;
    char *path;
    Buffer *buf;
    u64 request;
    bool loading; // the history is still arriving; the buffer is ours
    bool live;    // operations flow
    bool gone;    // the host dropped it
    bool dirty;
    Arena *diag_arena;
    SessionDiagnostic *diags;
    u32 diag_count;
} GuestBuffer;

typedef struct QueuedEvent {
    SessionEvent ev;
    Arena *arena;
} QueuedEvent;

struct Session {
    SessionConfig cfg;
    char *name, *password, *root;
    NetLink *link;
    bool no_network, fast_retry;
    SessionState state;
    char error[160];
    u64 revision, files_revision;
    u64 retry_at_ns, check_at_ns;
    u32 attempts;
    bool ever_online;
    u32 replica;

    Arena *files_arena;
    Array(SessionFile) files;
    bool files_truncated;
    Map file_set; // hash of a path -> its place in `files`, plus one (host)

    Array(Participant) people;
    char path[SESSION_MAX_PATH]; // where this side is
    u32 following;

    // Host.
    Array(HostBuffer *) buffers;
    Array(Peer *) peers;
    Array(HostConn *) conns;
    Array(PendingLsp) pending;
    u32 next_buffer, next_replica;

    // Guest.
    NetSecure sec;
    bool sec_live, hello_sent, read_only;
    u8 token[16];
    Array(GuestBuffer *) gbufs;
    U32Array closed_offline;
    u64 next_request;

    Array(QueuedEvent) events;
    usize event_pos;
    Arena *event_arena; // of the event handed over last
    ByteBuf scratch;
};

// --- writing and reading messages -------------------------------------------------

static void w_u8(ByteBuf *b, u8 v) {
    array_push(b, v);
}
static void w_u32(ByteBuf *b, u32 v) {
    u8 bytes[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)};
    array_append(b, bytes, 4);
}
static void w_u64(ByteBuf *b, u64 v) {
    w_u32(b, (u32)v);
    w_u32(b, (u32)(v >> 32));
}
static void w_str(ByteBuf *b, Str s) {
    w_u32(b, (u32)s.len);
    array_append(b, (const u8 *)s.ptr, s.len);
}
static void w_anchor(ByteBuf *b, Anchor a) {
    w_u32(b, a.ins.replica);
    w_u32(b, a.ins.value);
    w_u32(b, a.offset);
    w_u8(b, (u8)a.bias);
}
static void w_version(ByteBuf *b, const Version *v) {
    w_u32(b, v->len);
    for (u32 i = 0; i < v->len; i++) w_u32(b, v->values[i]);
}

// What a buffer's log holds, as a version: the measure of what the other side
// need not send again. The buffer's own version will not do: it also counts
// selections, which are not logged, and one of those arriving after a
// connection was lost would hide the edits that were lost before it.
static void w_log_version(ByteBuf *b, const Buffer *buf) {
    Version v = {0};
    usize n = buf_op_count(buf);
    for (usize i = 0; i < n; i++) version_observe(&v, buf_op(buf, i)->id);
    w_version(b, &v);
    version_free(&v);
}

typedef struct Reader {
    const u8 *p;
    usize len, pos;
    bool bad;
} Reader;

static const u8 *r_take(Reader *r, usize n) {
    if (r->bad || r->len - r->pos < n) {
        r->bad = true;
        return NULL;
    }
    const u8 *p = r->p + r->pos;
    r->pos += n;
    return p;
}
static u8 r_u8(Reader *r) {
    const u8 *p = r_take(r, 1);
    return p ? p[0] : 0;
}
static u32 r_u32(Reader *r) {
    const u8 *p = r_take(r, 4);
    return p ? (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24 : 0;
}
static u64 r_u64(Reader *r) {
    u64 lo = r_u32(r);
    return lo | (u64)r_u32(r) << 32;
}
// Text: longer than max, or not UTF-8, spoils the message.
static Str r_str(Reader *r, usize max) {
    u32 n = r_u32(r);
    if (n > max) r->bad = true;
    const u8 *p = r_take(r, n);
    Str s = {(const char *)p, p ? n : 0};
    if (p && !utf8_valid(s)) r->bad = true;
    return r->bad ? (Str){"", 0} : s;
}
static Anchor r_anchor(Reader *r) {
    Anchor a;
    a.ins.replica = r_u32(r);
    a.ins.value = r_u32(r);
    a.offset = r_u32(r);
    a.bias = r_u8(r) ? BIAS_RIGHT : BIAS_LEFT;
    return a;
}
// The caller frees the version.
static Version r_version(Reader *r) {
    Version v = {0};
    u32 n = r_u32(r);
    if (n > REPLICA_MAX + 1 || (r->len - r->pos) / 4 < n) r->bad = true;
    if (r->bad || !n) return v;
    v.values = malloc(n * sizeof(u32));
    ASSERT(v.values);
    v.len = v.cap = n;
    for (u32 i = 0; i < n; i++) v.values[i] = r_u32(r);
    return v;
}
static bool r_done(const Reader *r) {
    return !r->bad && r->pos == r->len;
}

// A path a host may be asked for: relative, no "." or ".." parts, no control bytes.
static bool path_ok(Str path) {
    if (!path.len || path.len >= SESSION_MAX_PATH || path.ptr[0] == '/') return false;
    usize start = 0;
    for (usize i = 0; i <= path.len; i++) {
        if (i < path.len && (u8)path.ptr[i] < 32) return false;
        if (i < path.len && path.ptr[i] != '/') continue;
        Str part = str_sub(path, start, i);
        if (!part.len || str_eq(part, S(".")) || str_eq(part, S(".."))) return false;
        start = i + 1;
    }
    return true;
}

static void copy_name(char *out, usize cap, Str s) {
    usize n = MIN(s.len, cap - 1);
    while (n > 0 && n < s.len && ((u8)s.ptr[n] & 0xc0) == 0x80) n--; // not inside a character
    if (n) memcpy(out, s.ptr, n);
    out[n] = 0;
    for (usize i = 0; i < n; i++)
        if ((u8)out[i] < 32) out[i] = ' ';
}

static void touch(Session *s) {
    s->revision++;
}

static void set_error(Session *s, const char *text) {
    snprintf(s->error, sizeof s->error, "%s", text);
}

// --- events ---------------------------------------------------------------------

static QueuedEvent *event_push(Session *s, SessionEventKind kind) {
    QueuedEvent q = {.arena = arena_new(KB(4))};
    q.ev.kind = kind;
    array_push(&s->events, q);
    return &array_last(&s->events);
}

static void event_simple(Session *s, SessionEventKind kind, u64 request, Buffer *buf, Str path,
                         bool ok, Str message) {
    QueuedEvent *q = event_push(s, kind);
    q->ev.request = request;
    q->ev.buf = buf;
    q->ev.ok = ok;
    q->ev.path = str_dup(q->arena, path);
    q->ev.message = str_dup(q->arena, message);
}

bool session_next_event(Session *s, SessionEvent *ev) {
    if (s->event_arena) arena_free(s->event_arena);
    s->event_arena = NULL;
    if (s->event_pos >= s->events.len) {
        array_clear(&s->events);
        s->event_pos = 0;
        return false;
    }
    QueuedEvent *q = &s->events.items[s->event_pos++];
    *ev = q->ev;
    s->event_arena = q->arena;
    return true;
}

// --- sending ---------------------------------------------------------------------

static void conn_send(Session *s, HostConn *c, const ByteBuf *msg) {
    if (!c || !c->sec.ready || !s->link) return;
    ByteBuf wire = {0};
    secure_send(&c->sec, msg->items, msg->len, &wire);
    link_send(s->link, c->id, wire.items, wire.len);
    array_free(&wire);
}

static void peer_send(Session *s, Peer *p, const ByteBuf *msg) {
    if (p->conn) conn_send(s, p->conn, msg);
}

static void guest_send(Session *s, const ByteBuf *msg) {
    if (s->state != SESSION_ONLINE && !s->hello_sent) return;
    if (!s->link || !s->sec_live || !s->sec.ready) return;
    ByteBuf wire = {0};
    secure_send(&s->sec, msg->items, msg->len, &wire);
    link_send(s->link, 0, wire.items, wire.len);
    array_free(&wire);
}

static bool peer_has(const Peer *p, u32 buffer) {
    for (usize i = 0; i < p->open.len; i++)
        if (p->open.items[i] == buffer) return true;
    return false;
}

static bool peer_stale(const Peer *p, u32 buffer) {
    for (usize i = 0; i < p->stale.len; i++)
        if (p->stale.items[i] == buffer) return true;
    return false;
}

// To every guest that is here and has the buffer open, but one.
static void buffer_broadcast(Session *s, u32 buffer, const ByteBuf *msg, const Peer *except) {
    for (usize i = 0; i < s->peers.len; i++) {
        Peer *p = s->peers.items[i];
        if (p != except && p->conn && peer_has(p, buffer) && !peer_stale(p, buffer))
            peer_send(s, p, msg);
    }
}

static void broadcast(Session *s, const ByteBuf *msg) {
    for (usize i = 0; i < s->peers.len; i++) peer_send(s, s->peers.items[i], msg);
}

// --- participants ----------------------------------------------------------------

static void host_people(Session *s) {
    array_clear(&s->people);
    Participant me = {.replica = s->replica, .host = true, .self = true, .online = true};
    snprintf(me.name, sizeof me.name, "%s", s->name);
    snprintf(me.path, sizeof me.path, "%s", s->path);
    me.following = s->following;
    array_push(&s->people, me);
    for (usize i = 0; i < s->peers.len; i++) {
        const Peer *p = s->peers.items[i];
        Participant q = {.replica = p->replica,
                         .online = p->conn != NULL,
                         .read_only = p->read_only,
                         .following = p->following};
        memcpy(q.name, p->name, sizeof q.name);
        memcpy(q.path, p->path, sizeof q.path);
        array_push(&s->people, q);
    }
    ByteBuf m = {0};
    w_u8(&m, M_PEERS);
    w_u32(&m, (u32)s->people.len);
    for (usize i = 0; i < s->people.len; i++) {
        const Participant *q = &s->people.items[i];
        w_u32(&m, q->replica);
        w_u8(&m, (u8)((q->host ? PEER_HOST : 0) | (q->read_only ? PEER_READ_ONLY : 0) |
                      (q->online ? PEER_ONLINE : 0)));
        w_u32(&m, q->following);
        w_str(&m, str_from_cstr(q->name));
        w_str(&m, str_from_cstr(q->path));
    }
    broadcast(s, &m);
    array_free(&m);
    touch(s);
}

u32 session_participants(const Session *s, const Participant **out) {
    *out = s->people.items;
    return (u32)s->people.len;
}

void session_set_location(Session *s, Str path, u32 following) {
    if (path.len >= SESSION_MAX_PATH) path.len = 0;
    if (str_eq(path, str_from_cstr(s->path)) && following == s->following) return;
    if (path.len) memcpy(s->path, path.ptr, path.len);
    s->path[path.len] = 0;
    s->following = following;
    if (s->cfg.host) {
        host_people(s);
    } else {
        ByteBuf m = {0};
        w_u8(&m, M_LOCATION);
        w_u32(&m, following);
        w_str(&m, path);
        guest_send(s, &m);
        array_free(&m);
    }
}

void session_set_read_only(Session *s, u32 replica, bool read_only) {
    if (!s->cfg.host) return;
    for (usize i = 0; i < s->peers.len; i++) {
        if (s->peers.items[i]->replica != replica) continue;
        s->peers.items[i]->read_only = read_only;
        host_people(s);
    }
}

bool session_read_only(const Session *s) {
    return !s->cfg.host && s->read_only;
}

// --- files -----------------------------------------------------------------------

static void files_clear(Session *s) {
    if (s->files_arena) arena_free(s->files_arena);
    s->files_arena = arena_new(0);
    array_clear(&s->files);
    map_clear(&s->file_set);
}

static void send_files(Session *s, Peer *only) {
    ByteBuf m = {0};
    w_u8(&m, M_FILES);
    w_u8(&m, s->files_truncated);
    w_u32(&m, (u32)s->files.len);
    for (usize i = 0; i < s->files.len; i++) {
        w_u8(&m, s->files.items[i].is_dir);
        w_str(&m, s->files.items[i].path);
    }
    if (only)
        peer_send(s, only, &m);
    else
        broadcast(s, &m);
    array_free(&m);
}

// Whether a path names a file the host shares. The hash only finds it: a guest that made
// another path with the same hash would otherwise read a file the host left out.
static bool file_shared(const Session *s, Str path) {
    u64 place = 0;
    if (!map_get(&s->file_set, str_hash(path), &place)) return false;
    if (place && place <= s->files.len && str_eq(s->files.items[place - 1].path, path))
        return !s->files.items[place - 1].is_dir;
    // Two shared files with one hash: the map holds the later one.
    for (usize i = 0; i < s->files.len; i++)
        if (!s->files.items[i].is_dir && str_eq(s->files.items[i].path, path)) return true;
    return false;
}

void session_set_files(Session *s, const SessionFile *files, u32 count, bool truncated) {
    if (!s->cfg.host) return;
    files_clear(s);
    s->files_truncated = truncated || count > SESSION_MAX_FILES;
    for (u32 i = 0; i < MIN(count, SESSION_MAX_FILES); i++) {
        if (!path_ok(files[i].path) || !utf8_valid(files[i].path)) continue;
        SessionFile f = {str_dup(s->files_arena, files[i].path), files[i].is_dir};
        array_push(&s->files, f);
        if (!f.is_dir) map_put(&s->file_set, str_hash(f.path), s->files.len);
    }
    s->files_revision++;
    send_files(s, NULL);
    touch(s);
}

u32 session_files(const Session *s, const SessionFile **out, bool *truncated) {
    *out = s->files.items;
    if (truncated) *truncated = s->files_truncated;
    return (u32)s->files.len;
}

u64 session_files_revision(const Session *s) {
    return s->files_revision;
}

// --- host: buffers ---------------------------------------------------------------

static HostBuffer *host_buffer(Session *s, u32 id) {
    for (usize i = 0; i < s->buffers.len; i++)
        if (s->buffers.items[i]->id == id) return s->buffers.items[i];
    return NULL;
}

static void ops_begin(ByteBuf *m, u32 buffer) {
    array_clear(m);
    w_u8(m, M_OPS);
    w_u32(m, buffer);
}

static void ops_add(ByteBuf *m, const Operation *op) {
    usize at = m->len;
    w_u32(m, 0);
    op_encode(op, m);
    u32 n = (u32)(m->len - at - 4);
    for (int i = 0; i < 4; i++) m->items[at + i] = (u8)(n >> (8 * i));
}

// The host's own operations go to everybody who has the buffer.
static void host_op(void *user, const Operation *op) {
    HostBuffer *hb = user;
    ByteBuf m = {0};
    ops_begin(&m, hb->id);
    ops_add(&m, op);
    buffer_broadcast(hb->s, hb->id, &m, NULL);
    array_free(&m);
}

// Every logged operation `seen` does not cover (all of them when NULL).
static void send_history(Session *s, Peer *p, const HostBuffer *hb, const Version *seen) {
    ByteBuf m = {0};
    ops_begin(&m, hb->id);
    usize n = buf_op_count(hb->buf);
    for (usize i = 0; i < n; i++) {
        const Operation *op = buf_op(hb->buf, i);
        if (seen && version_observed(seen, op->id)) continue;
        ops_add(&m, op);
        if (m.len > OPS_BATCH) {
            peer_send(s, p, &m);
            ops_begin(&m, hb->id);
        }
    }
    if (m.len > 5) peer_send(s, p, &m);
    array_free(&m);
}

static void send_dirty(Session *s, const HostBuffer *hb, Peer *only) {
    ByteBuf m = {0};
    w_u8(&m, M_DIRTY);
    w_u32(&m, hb->id);
    w_u8(&m, hb->dirty);
    if (only)
        peer_send(s, only, &m);
    else
        buffer_broadcast(s, hb->id, &m, NULL);
    array_free(&m);
}

// Diagnostics as anchors, so they land in the right place on a guest whose
// text is a little ahead or behind. Returns a hash of what was written.
static u64 encode_diagnostics(Session *s, const HostBuffer *hb, ByteBuf *m) {
    LspDoc *doc =
        s->cfg.ops.lsp ? s->cfg.ops.lsp(s->cfg.ops.user, str_from_cstr(hb->path), hb->buf) : NULL;
    ArenaMark scratch = scratch_begin(NULL);
    LspDiagnostic *d = NULL;
    u32 n = doc ? lsp_diagnostics(doc, scratch.arena, &d) : 0;
    n = MIN(n, MAX_DIAGNOSTICS);
    u32 len = buf_len(hb->buf);
    w_u8(m, M_DIAGNOSTICS);
    w_u32(m, hb->id);
    w_u32(m, n);
    u64 hash = hash_u64(n + 1);
    for (u32 i = 0; i < n; i++) {
        u32 start = MIN(d[i].start, len), end = CLAMP(d[i].end, start, len);
        Str message =
            str_sub(d[i].message, 0, utf8_valid_prefix(str_sub(d[i].message, 0, MAX_FIELD)));
        w_anchor(m, buf_anchor_at(hb->buf, start, BIAS_RIGHT));
        w_anchor(m, buf_anchor_at(hb->buf, end, BIAS_LEFT));
        w_u8(m, (u8)d[i].severity);
        w_str(m, message);
        hash = hash_u64(hash ^ start) ^ hash_u64(((u64)end << 8) | (u64)d[i].severity) ^
               str_hash(message);
    }
    scratch_end(scratch);
    return hash;
}

static void send_diagnostics(Session *s, HostBuffer *hb, Peer *only) {
    ByteBuf m = {0};
    u64 hash = encode_diagnostics(s, hb, &m);
    if (only) {
        peer_send(s, only, &m);
    } else if (hash != hb->diag_hash) {
        hb->diag_hash = hash;
        buffer_broadcast(s, hb->id, &m, NULL);
    }
    array_free(&m);
}

// Releases the buffers nobody holds any more.
static void host_release_unused(Session *s) {
    for (usize i = s->buffers.len; i-- > 0;) {
        HostBuffer *hb = s->buffers.items[i];
        bool held = false;
        for (usize k = 0; k < s->peers.len && !held; k++)
            held = peer_has(s->peers.items[k], hb->id);
        if (held) continue;
        buf_set_op_listener(hb->buf, NULL, NULL);
        if (s->cfg.ops.release)
            s->cfg.ops.release(s->cfg.ops.user, str_from_cstr(hb->path), hb->buf);
        free(hb->path);
        free(hb);
        array_remove(&s->buffers, i);
    }
}

bool session_shares_buffer(const Session *s, const Buffer *buf) {
    for (usize i = 0; i < s->buffers.len; i++)
        if (s->buffers.items[i]->buf == buf) return true;
    return false;
}

void session_forget_buffer(Session *s, Buffer *buf) {
    for (usize i = 0; i < s->buffers.len; i++) {
        HostBuffer *hb = s->buffers.items[i];
        if (hb->buf != buf) continue;
        ByteBuf m = {0};
        w_u8(&m, M_BUFFER_GONE);
        w_u32(&m, hb->id);
        buffer_broadcast(s, hb->id, &m, NULL);
        array_free(&m);
        for (usize k = 0; k < s->peers.len; k++) {
            U32Array *open = &s->peers.items[k]->open;
            for (usize j = open->len; j-- > 0;)
                if (open->items[j] == hb->id) array_remove(open, j);
        }
        buf_set_op_listener(buf, NULL, NULL);
        free(hb->path);
        free(hb);
        array_remove(&s->buffers, i);
        return;
    }
}

static void open_failed(Session *s, Peer *p, u64 request, const char *reason) {
    ByteBuf m = {0};
    w_u8(&m, M_OPEN_FAILED);
    w_u64(&m, request);
    w_str(&m, str_from_cstr(reason));
    peer_send(s, p, &m);
    array_free(&m);
}

static void host_open(Session *s, Peer *p, u64 request, Str path) {
    if (!path_ok(path) || !file_shared(s, path)) {
        open_failed(s, p, request, "not a file of the shared project");
        return;
    }
    if (p->open.len >= MAX_OPEN) {
        open_failed(s, p, request, "too many files open");
        return;
    }
    HostBuffer *hb = NULL;
    for (usize i = 0; i < s->buffers.len; i++)
        if (str_eq(str_from_cstr(s->buffers.items[i]->path), path)) hb = s->buffers.items[i];
    if (hb && peer_has(p, hb->id)) {
        open_failed(s, p, request, "already open");
        return;
    }
    if (!hb) {
        char error[MAX_REASON] = "cannot open the file";
        Buffer *buf =
            s->cfg.ops.open ? s->cfg.ops.open(s->cfg.ops.user, path, error, sizeof error) : NULL;
        if (buf && buf_base_text(buf).len > MAX_TEXT) {
            if (s->cfg.ops.release) s->cfg.ops.release(s->cfg.ops.user, path, buf);
            buf = NULL;
            snprintf(error, sizeof error, "the file is too large to share");
        }
        if (!buf) {
            error[sizeof error - 1] = 0;
            open_failed(s, p, request, utf8_valid(str_from_cstr(error)) ? error : "cannot open");
            return;
        }
        hb = calloc(1, sizeof *hb);
        ASSERT(hb);
        hb->s = s;
        hb->id = ++s->next_buffer;
        hb->path = strndup(path.ptr, path.len);
        hb->buf = buf;
        hb->dirty = s->cfg.ops.dirty && s->cfg.ops.dirty(s->cfg.ops.user, path, buf);
        array_push(&s->buffers, hb);
        buf_set_op_listener(buf, host_op, hb);
    }
    array_push(&p->open, hb->id);
    ByteBuf m = {0};
    w_u8(&m, M_BUFFER);
    w_u64(&m, request);
    w_u32(&m, hb->id);
    w_u8(&m, hb->dirty);
    w_str(&m, path);
    w_str(&m, buf_base_text(hb->buf));
    peer_send(s, p, &m);
    send_history(s, p, hb, NULL);
    array_clear(&m);
    w_u8(&m, M_BUFFER_READY);
    w_u32(&m, hb->id);
    peer_send(s, p, &m);
    array_free(&m);
    send_diagnostics(s, hb, p);
    touch(s);
}

// Operations from a guest: applied here and passed on to the others.
static bool host_ops(Session *s, Peer *p, Reader *r) {
    u32 id = r_u32(r);
    HostBuffer *hb = host_buffer(s, id);
    bool known = hb && peer_has(p, id);
    ByteBuf m = {0};
    while (!r->bad && r->pos < r->len) {
        u32 n = r_u32(r);
        const u8 *bytes = r_take(r, n);
        if (!bytes) break;
        usize used = 0;
        Operation *op = op_decode(bytes, n, &used);
        if (!op || used != n || op->id.replica != p->replica) {
            // Nobody speaks for another replica.
            op_free(op);
            r->bad = true;
            break;
        }
        // A buffer closed a moment ago, or a guest that may only watch: dropped.
        bool allowed = known && (op->kind == OP_SELECTIONS || !p->read_only);
        ApplyResult res = allowed ? buf_apply(hb->buf, op) : APPLY_INVALID;
        if (res == APPLY_OK || res == APPLY_DEFERRED) {
            ops_begin(&m, id);
            w_u32(&m, n);
            array_append(&m, bytes, n);
            buffer_broadcast(s, id, &m, p);
        }
        op_free(op);
    }
    array_free(&m);
    touch(s);
    return !r->bad;
}

static void host_resync(Session *s, Peer *p, u32 id, const Version *seen) {
    HostBuffer *hb = host_buffer(s, id);
    ByteBuf m = {0};
    if (!hb || !peer_has(p, id)) {
        w_u8(&m, M_BUFFER_GONE);
        w_u32(&m, id);
        peer_send(s, p, &m);
    } else {
        for (usize i = 0; i < p->stale.len; i++) {
            if (p->stale.items[i] != id) continue;
            array_remove(&p->stale, i);
            break;
        }
        send_history(s, p, hb, seen);
        w_u8(&m, M_SYNCED);
        w_u32(&m, id);
        w_log_version(&m, hb->buf);
        peer_send(s, p, &m);
        send_dirty(s, hb, p);
        send_diagnostics(s, hb, p);
    }
    array_free(&m);
}

// --- host: language servers -------------------------------------------------------

static void lsp_reply_head(ByteBuf *m, const PendingLsp *q, bool ok) {
    w_u8(m, M_LSP_REPLY);
    w_u64(m, q->request);
    w_u8(m, q->kind);
    w_u8(m, ok);
}

static Str clip(Str s, usize max) {
    return str_sub(s, 0, utf8_valid_prefix(str_sub(s, 0, max)));
}

// A language server may answer after the session it answered for is gone,
// and another may live at the same address by then: sessions are looked up,
// and tags are never used twice. Main thread only, like the servers.
static Array(Session *) g_sessions;
static u64 g_next_tag;

static void host_lsp_reply(void *user, u64 tag, LspReply *reply) {
    Session *s = NULL;
    for (usize i = 0; i < g_sessions.len; i++)
        if (g_sessions.items[i] == user) s = user;
    if (!s) return;
    PendingLsp q = {0};
    for (usize i = 0; i < s->pending.len; i++) {
        if (s->pending.items[i].tag != tag) continue;
        q = s->pending.items[i];
        array_remove(&s->pending, i);
        break;
    }
    Peer *p = NULL;
    for (usize i = 0; i < s->peers.len; i++)
        if (s->peers.items[i]->replica == q.replica) p = s->peers.items[i];
    if (!q.tag || !p) return;
    ByteBuf m = {0};
    ArenaMark scratch = scratch_begin(NULL);
    lsp_reply_head(&m, &q, reply->result != NULL);
    if (!reply->result) {
    } else if (q.kind == SLSP_HOVER) {
        Str text = lsp_parse_markup(json_get(reply->result, "contents"), scratch.arena);
        w_str(&m, clip(utf8_sanitize(scratch.arena, text), MAX_HOVER));
    } else if (q.kind == SLSP_DEFINITION) {
        LspLocation *loc;
        u32 n = lsp_parse_locations(reply->doc, reply->result, scratch.arena, &loc);
        n = MIN(n, MAX_LOCATIONS);
        Str root = str_from_cstr(s->root);
        w_u32(&m, n);
        for (u32 i = 0; i < n; i++) {
            Str path = loc[i].path;
            bool inside = root.len && str_starts_with(path, root) && path.len > root.len &&
                          path.ptr[root.len] == '/';
            if (inside) path = str_sub(path, root.len + 1, path.len);
            inside = inside && file_shared(s, path);
            w_u8(&m, inside);
            w_u32(&m, loc[i].start.row);
            w_u32(&m, loc[i].start.col);
            w_u8(&m, loc[i].start.utf8);
            // Where the host keeps things outside the project is its own business.
            w_str(&m, inside ? path : S(""));
        }
    } else {
        LspCompletionItem *items;
        bool incomplete = false;
        u32 n = lsp_parse_completion(reply, scratch.arena, &items, &incomplete);
        if (n > MAX_COMPLETIONS) incomplete = true;
        n = MIN(n, MAX_COMPLETIONS);
        w_u8(&m, incomplete);
        w_u32(&m, n);
        // Items without a range replace the word before the place asked about.
        u32 word = q.offset;
        char c;
        while (word > 0 && rope_read(&reply->at.text, word - 1, word, &c) == 1 &&
               (c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') ||
                (u8)c >= 0x80))
            word--;
        for (u32 i = 0; i < n; i++) {
            const LspCompletionItem *it = &items[i];
            u32 start = it->has_range ? it->start : word, end = it->has_range ? it->end : q.offset;
            w_u32(&m, it->kind);
            w_u8(&m, it->snippet);
            w_u32(&m, start <= q.offset ? q.offset - start : 0);
            w_u32(&m, end > q.offset ? end - q.offset : 0);
            w_str(&m, clip(utf8_sanitize(scratch.arena, it->label), MAX_FIELD));
            w_str(&m, clip(utf8_sanitize(scratch.arena, it->detail), MAX_FIELD));
            w_str(&m, clip(utf8_sanitize(scratch.arena, it->filter), MAX_FIELD));
            w_str(&m, clip(utf8_sanitize(scratch.arena, it->sort), MAX_FIELD));
            w_str(&m, clip(utf8_sanitize(scratch.arena, it->insert), MAX_FIELD));
        }
    }
    peer_send(s, p, &m);
    scratch_end(scratch);
    array_free(&m);
}

static void host_lsp(Session *s, Peer *p, u64 request, u32 id, u8 kind, u8 trigger, Anchor at) {
    PendingLsp q = {.tag = ++g_next_tag, .request = request, .replica = p->replica, .kind = kind};
    HostBuffer *hb = host_buffer(s, id);
    LspDoc *doc = hb && peer_has(p, id) && s->cfg.ops.lsp
                      ? s->cfg.ops.lsp(s->cfg.ops.user, str_from_cstr(hb->path), hb->buf)
                      : NULL;
    u64 sent = 0;
    if (doc && lsp_doc_ready(doc)) {
        BufferSnapshot snap = buf_snapshot(hb->buf);
        u32 offset = 0;
        bool found = snapshot_anchor_resolve(&snap, at, &offset);
        snapshot_free(&snap);
        q.offset = offset;
        if (s->pending.len >= MAX_PENDING) array_remove(&s->pending, 0);
        array_push(&s->pending, q);
        if (!found) {
        } else if (kind == SLSP_HOVER) {
            sent = lsp_request_at(doc, "textDocument/hover", offset, (LspExtra){0}, host_lsp_reply,
                                  s, q.tag);
        } else if (kind == SLSP_DEFINITION) {
            sent = lsp_request_at(doc, "textDocument/definition", offset, (LspExtra){0},
                                  host_lsp_reply, s, q.tag);
        } else {
            char context[64] = "{\"triggerKind\":1}";
            bool word = trigger == '_' || (trigger >= '0' && trigger <= '9') ||
                        ((trigger | 32) >= 'a' && (trigger | 32) <= 'z');
            if (trigger > 32 && trigger < 127 && !word)
                snprintf(context, sizeof context,
                         "{\"triggerKind\":2,\"triggerCharacter\":\"%s%c\"}",
                         trigger == '"' || trigger == '\\' ? "\\" : "", trigger);
            sent = lsp_request_at(doc, "textDocument/completion", offset,
                                  (LspExtra){"context", str_from_cstr(context)}, host_lsp_reply, s,
                                  q.tag);
        }
        if (!sent) (void)array_pop(&s->pending);
    }
    if (sent) return;
    ByteBuf m = {0};
    lsp_reply_head(&m, &q, false);
    peer_send(s, p, &m);
    array_free(&m);
}

// --- host: connections -----------------------------------------------------------

static HostConn *host_conn(Session *s, u32 id) {
    for (usize i = 0; i < s->conns.len; i++)
        if (s->conns.items[i]->id == id) return s->conns.items[i];
    return NULL;
}

static void host_conn_drop(Session *s, HostConn *c, bool kick) {
    if (kick && s->link) link_kick(s->link, c->id);
    if (c->peer) {
        c->peer->conn = NULL;
        c->peer->following = 0;
    }
    bool known = c->peer != NULL;
    for (usize i = 0; i < s->conns.len; i++) {
        if (s->conns.items[i] != c) continue;
        array_remove(&s->conns, i);
        break;
    }
    secure_free(&c->sec);
    free(c);
    if (known) host_people(s);
}

static void refuse(Session *s, HostConn *c, const char *reason) {
    ByteBuf m = {0};
    w_u8(&m, M_REFUSED);
    w_str(&m, str_from_cstr(reason));
    conn_send(s, c, &m);
    array_free(&m);
    host_conn_drop(s, c, false); // the guest hangs up when it has read why
}

static void host_hello(Session *s, HostConn *c, Reader *r) {
    u32 protocol = r_u32(r);
    Str name = r_str(r, MAX_NAME);
    u32 resume = r_u32(r);
    const u8 *token = r_take(r, 16);
    if (!r_done(r)) {
        host_conn_drop(s, c, true);
        return;
    }
    if (protocol != SESSION_PROTOCOL) {
        refuse(s, c, "this Wye speaks another version of the protocol");
        return;
    }
    Peer *p = NULL;
    for (usize i = 0; i < s->peers.len && resume; i++) {
        Peer *q = s->peers.items[i];
        if (q->replica == resume && crypto_equal(q->token, token, 16)) p = q;
    }
    if (p && p->conn) host_conn_drop(s, p->conn, true); // the old line had died unnoticed
    if (!p) {
        if (s->peers.len >= MAX_PEERS) {
            refuse(s, c, "the session is full");
            return;
        }
        p = calloc(1, sizeof *p);
        ASSERT(p);
        p->replica = s->next_replica++;
        p->read_only = s->cfg.guests_read_only;
        os_random(p->token, sizeof p->token);
        array_push(&s->peers, p);
    }
    copy_name(p->name, sizeof p->name, name.len ? name : S("guest"));
    array_clear(&p->stale);
    for (usize i = 0; i < p->open.len; i++) array_push(&p->stale, p->open.items[i]);
    p->conn = c;
    c->peer = p;
    ByteBuf m = {0};
    w_u8(&m, M_WELCOME);
    w_u32(&m, SESSION_PROTOCOL);
    w_u32(&m, p->replica);
    array_append(&m, p->token, 16);
    peer_send(s, p, &m);
    array_free(&m);
    send_files(s, p);
    host_people(s);
}

static void host_save(Session *s, Peer *p, u64 request, u32 id) {
    HostBuffer *hb = host_buffer(s, id);
    char error[MAX_REASON] = "";
    bool ok = false;
    if (!hb || !peer_has(p, id))
        snprintf(error, sizeof error, "the file is not open");
    else if (p->read_only)
        snprintf(error, sizeof error, "read-only guests cannot save");
    else if (!s->cfg.ops.save)
        snprintf(error, sizeof error, "the host cannot save");
    else
        ok =
            s->cfg.ops.save(s->cfg.ops.user, str_from_cstr(hb->path), hb->buf, error, sizeof error);
    error[sizeof error - 1] = 0;
    ByteBuf m = {0};
    w_u8(&m, M_SAVED);
    w_u64(&m, request);
    w_u32(&m, id);
    w_u8(&m, ok);
    w_str(&m, ok || !utf8_valid(str_from_cstr(error)) ? S("") : str_from_cstr(error));
    peer_send(s, p, &m);
    array_free(&m);
    s->check_at_ns = 0; // the dirty mark follows at once
}

// False when the message makes no sense: the guest is dropped.
static bool host_message(Session *s, HostConn *c, const u8 *data, usize len) {
    Reader r = {data, len, 0, false};
    u8 type = r_u8(&r);
    if (!c->peer) {
        if (type != M_HELLO) return false;
        host_hello(s, c, &r);
        return true; // host_hello dropped the connection itself if it had to
    }
    Peer *p = c->peer;
    switch (type) {
    case M_LOCATION: {
        u32 following = r_u32(&r);
        Str path = r_str(&r, SESSION_MAX_PATH - 1);
        if (!r_done(&r)) return false;
        copy_name(p->path, sizeof p->path, path);
        p->following = following;
        host_people(s);
        return true;
    }
    case M_OPEN: {
        u64 request = r_u64(&r);
        Str path = r_str(&r, SESSION_MAX_PATH - 1);
        if (!r_done(&r)) return false;
        host_open(s, p, request, path);
        return true;
    }
    case M_OPS:
        return host_ops(s, p, &r);
    case M_CLOSE: {
        u32 id = r_u32(&r);
        if (!r_done(&r)) return false;
        for (usize i = 0; i < p->open.len; i++) {
            if (p->open.items[i] != id) continue;
            array_remove(&p->open, i);
            break;
        }
        host_release_unused(s);
        return true;
    }
    case M_RESYNC: {
        u32 id = r_u32(&r);
        Version seen = r_version(&r);
        bool ok = r_done(&r);
        if (ok) host_resync(s, p, id, &seen);
        version_free(&seen);
        return ok;
    }
    case M_SAVE: {
        u64 request = r_u64(&r);
        u32 id = r_u32(&r);
        if (!r_done(&r)) return false;
        host_save(s, p, request, id);
        return true;
    }
    case M_LSP_REQUEST: {
        u64 request = r_u64(&r);
        u32 id = r_u32(&r);
        u8 kind = r_u8(&r), trigger = r_u8(&r);
        Anchor at = r_anchor(&r);
        if (!r_done(&r) || kind < SLSP_HOVER || kind > SLSP_COMPLETION) return false;
        host_lsp(s, p, request, id, kind, trigger, at);
        return true;
    }
    default:
        return false;
    }
}

// --- guest -----------------------------------------------------------------------

static GuestBuffer *guest_buffer(const Session *s, u32 id) {
    for (usize i = 0; i < s->gbufs.len; i++)
        if (s->gbufs.items[i]->id == id && !s->gbufs.items[i]->gone) return s->gbufs.items[i];
    return NULL;
}

static GuestBuffer *guest_buffer_of(const Session *s, const Buffer *buf) {
    for (usize i = 0; i < s->gbufs.len; i++)
        if (s->gbufs.items[i]->buf == buf) return s->gbufs.items[i];
    return NULL;
}

static void guest_op(void *user, const Operation *op) {
    GuestBuffer *gb = user;
    Session *s = gb->s;
    // While cut off, operations stay in the buffer's log: resync sends them.
    if (!gb->live || gb->gone || s->state != SESSION_ONLINE) return;
    if (s->read_only && op->kind != OP_SELECTIONS) return;
    ByteBuf m = {0};
    ops_begin(&m, gb->id);
    ops_add(&m, op);
    guest_send(s, &m);
    array_free(&m);
}

static bool guest_filter(void *user, u32 start, u32 end, Str text) {
    UNUSED(start);
    UNUSED(end);
    UNUSED(text);
    GuestBuffer *gb = user;
    return gb->gone || !gb->s->read_only;
}

static void gbuf_free(GuestBuffer *gb, bool free_buffer) {
    if (gb->buf && free_buffer) {
        buf_free(gb->buf);
    } else if (gb->buf) {
        buf_set_op_listener(gb->buf, NULL, NULL);
        buf_set_edit_filter(gb->buf, NULL, NULL);
    }
    if (gb->diag_arena) arena_free(gb->diag_arena);
    free(gb->path);
    free(gb);
}

static void gbuf_remove(Session *s, GuestBuffer *gb, bool free_buffer) {
    for (usize i = 0; i < s->gbufs.len; i++) {
        if (s->gbufs.items[i] != gb) continue;
        array_remove(&s->gbufs, i);
        break;
    }
    gbuf_free(gb, free_buffer);
}

// The host no longer follows the buffer: its owner keeps the text.
static void gbuf_gone(Session *s, GuestBuffer *gb) {
    if (gb->gone) return;
    gb->gone = true;
    gb->live = false;
    gb->diag_count = 0;
    event_simple(s, SEV_GONE, 0, gb->buf, str_from_cstr(gb->path), false, S(""));
}

// Publishes the selections again: they are not part of the history.
static void republish_selections(Session *s, GuestBuffer *gb) {
    u32 n = 0;
    const Selection *sel = buf_selections(gb->buf, s->replica, &n);
    if (!n) return;
    Selection *copy = malloc(n * sizeof *copy);
    ASSERT(copy);
    memcpy(copy, sel, n * sizeof *copy);
    buf_set_selections(gb->buf, copy, n);
    free(copy);
}

static void guest_welcome(Session *s, Reader *r) {
    u32 protocol = r_u32(r), replica = r_u32(r);
    const u8 *token = r_take(r, 16);
    if (!r_done(r) || protocol != SESSION_PROTOCOL || replica < SESSION_FIRST_GUEST ||
        replica > REPLICA_MAX)
        return;
    if (s->replica && s->replica != replica) {
        // The host does not know us any more (it was restarted): what we
        // hold belongs to a session that is over.
        for (usize i = 0; i < s->gbufs.len; i++) gbuf_gone(s, s->gbufs.items[i]);
    }
    s->replica = replica;
    memcpy(s->token, token, 16);
    s->state = SESSION_ONLINE;
    s->ever_online = true;
    s->attempts = 0;
    s->error[0] = 0;
    ByteBuf m = {0};
    for (usize i = 0; i < s->closed_offline.len; i++) {
        array_clear(&m);
        w_u8(&m, M_CLOSE);
        w_u32(&m, s->closed_offline.items[i]);
        guest_send(s, &m);
    }
    array_clear(&s->closed_offline);
    for (usize i = 0; i < s->gbufs.len; i++) {
        GuestBuffer *gb = s->gbufs.items[i];
        if (gb->gone) continue;
        array_clear(&m);
        w_u8(&m, M_RESYNC);
        w_u32(&m, gb->id);
        w_log_version(&m, gb->buf);
        guest_send(s, &m);
    }
    array_clear(&m);
    w_u8(&m, M_LOCATION);
    w_u32(&m, s->following);
    w_str(&m, str_from_cstr(s->path));
    guest_send(s, &m);
    array_free(&m);
    touch(s);
}

static void guest_files(Session *s, Reader *r) {
    bool truncated = r_u8(r) != 0;
    u32 count = r_u32(r);
    if (r->bad || count > SESSION_MAX_FILES) return;
    files_clear(s);
    s->files_truncated = truncated;
    for (u32 i = 0; i < count && !r->bad; i++) {
        bool is_dir = r_u8(r) != 0;
        Str path = r_str(r, SESSION_MAX_PATH - 1);
        if (r->bad || !path_ok(path)) continue;
        SessionFile f = {str_dup(s->files_arena, path), is_dir};
        array_push(&s->files, f);
    }
    s->files_revision++;
    touch(s);
}

static void guest_peers(Session *s, Reader *r) {
    u32 count = r_u32(r);
    if (r->bad || count > MAX_PEERS + 1) return;
    array_clear(&s->people);
    for (u32 i = 0; i < count; i++) {
        Participant p = {0};
        p.replica = r_u32(r);
        u8 flags = r_u8(r);
        p.following = r_u32(r);
        Str name = r_str(r, MAX_NAME), path = r_str(r, SESSION_MAX_PATH - 1);
        if (r->bad) break;
        p.host = flags & PEER_HOST;
        p.read_only = flags & PEER_READ_ONLY;
        p.online = flags & PEER_ONLINE;
        p.self = p.replica == s->replica;
        copy_name(p.name, sizeof p.name, name);
        copy_name(p.path, sizeof p.path, path);
        if (p.self) s->read_only = p.read_only;
        array_push(&s->people, p);
    }
    touch(s);
}

static void guest_buffer_start(Session *s, Reader *r) {
    u64 request = r_u64(r);
    u32 id = r_u32(r);
    bool dirty = r_u8(r) != 0;
    Str path = r_str(r, SESSION_MAX_PATH - 1), base = r_str(r, MAX_TEXT);
    if (!r_done(r) || !path_ok(path) || guest_buffer(s, id) || !s->replica) return;
    GuestBuffer *gb = calloc(1, sizeof *gb);
    ASSERT(gb);
    gb->s = s;
    gb->id = id;
    gb->request = request;
    gb->path = strndup(path.ptr, path.len);
    gb->buf = buf_new(s->replica, base);
    gb->loading = true;
    gb->dirty = dirty;
    array_push(&s->gbufs, gb);
}

static void guest_ops(Session *s, Reader *r) {
    GuestBuffer *gb = guest_buffer(s, r_u32(r));
    while (gb && !r->bad && r->pos < r->len) {
        u32 n = r_u32(r);
        const u8 *bytes = r_take(r, n);
        if (!bytes) break;
        usize used = 0;
        Operation *op = op_decode(bytes, n, &used);
        // Our own operations come back only as history we already have.
        if (op && used == n) buf_apply(gb->buf, op);
        op_free(op);
    }
    touch(s);
}

// What the host has not seen of this buffer, from its log.
static void guest_catch_up(Session *s, GuestBuffer *gb, const Version *seen) {
    ByteBuf m = {0};
    ops_begin(&m, gb->id);
    usize n = buf_op_count(gb->buf);
    for (usize i = 0; i < n && !s->read_only; i++) {
        const Operation *op = buf_op(gb->buf, i);
        if (op->id.replica != s->replica || version_observed(seen, op->id)) continue;
        ops_add(&m, op);
        if (m.len > OPS_BATCH) {
            guest_send(s, &m);
            ops_begin(&m, gb->id);
        }
    }
    if (m.len > 5) guest_send(s, &m);
    array_free(&m);
    gb->live = true;
    republish_selections(s, gb);
}

static void guest_diagnostics(Session *s, Reader *r) {
    GuestBuffer *gb = guest_buffer(s, r_u32(r));
    u32 count = r_u32(r);
    if (!gb || r->bad || count > MAX_DIAGNOSTICS) return;
    Arena *arena = arena_new(KB(4));
    SessionDiagnostic *d = arena_alloc_n(arena, SessionDiagnostic, MAX(count, 1));
    for (u32 i = 0; i < count; i++) {
        d[i].start = r_anchor(r);
        d[i].end = r_anchor(r);
        u8 severity = r_u8(r);
        d[i].severity = (u8)CLAMP(severity, LSP_ERROR, LSP_HINT);
        d[i].message = str_dup(arena, r_str(r, MAX_FIELD));
    }
    if (!r_done(r)) {
        arena_free(arena);
        return;
    }
    if (gb->diag_arena) arena_free(gb->diag_arena);
    gb->diag_arena = arena;
    gb->diags = d;
    gb->diag_count = count;
    if (!gb->loading)
        event_simple(s, SEV_DIAGNOSTICS, 0, gb->buf, str_from_cstr(gb->path), true, S(""));
    touch(s);
}

static void guest_lsp_reply(Session *s, Reader *r) {
    u64 request = r_u64(r);
    u8 kind = r_u8(r);
    bool ok = r_u8(r) != 0;
    if (r->bad || kind < SLSP_HOVER || kind > SLSP_COMPLETION) return;
    QueuedEvent *q = event_push(s, SEV_LSP);
    SessionEvent *ev = &q->ev;
    ev->request = request;
    ev->lsp = (SessionLspKind)kind;
    ev->path = ev->message = ev->text = S("");
    if (!ok) return;
    if (kind == SLSP_HOVER) {
        ev->text = str_dup(q->arena, r_str(r, MAX_HOVER));
    } else if (kind == SLSP_DEFINITION) {
        u32 n = r_u32(r);
        if (r->bad || n > MAX_LOCATIONS) n = 0;
        ev->locations = arena_alloc_n(q->arena, SessionLocation, MAX(n, 1));
        for (u32 i = 0; i < n && !r->bad; i++) {
            SessionLocation *l = &ev->locations[ev->count];
            l->in_project = r_u8(r) != 0;
            l->pos.row = r_u32(r);
            l->pos.col = r_u32(r);
            l->pos.utf8 = r_u8(r) != 0;
            Str path = r_str(r, SESSION_MAX_PATH - 1);
            if (r->bad || (l->in_project && !path_ok(path))) continue;
            l->path = str_dup(q->arena, path);
            ev->count++;
        }
    } else {
        ev->incomplete = r_u8(r) != 0;
        u32 n = r_u32(r);
        if (r->bad || n > MAX_COMPLETIONS) n = 0;
        ev->items = arena_alloc_n(q->arena, SessionCompletion, MAX(n, 1));
        for (u32 i = 0; i < n; i++) {
            SessionCompletion it = {0};
            it.kind = r_u32(r);
            it.snippet = r_u8(r) != 0;
            it.before = r_u32(r);
            it.after = r_u32(r);
            it.label = str_dup(q->arena, r_str(r, MAX_FIELD));
            it.detail = str_dup(q->arena, r_str(r, MAX_FIELD));
            it.filter = str_dup(q->arena, r_str(r, MAX_FIELD));
            it.sort = str_dup(q->arena, r_str(r, MAX_FIELD));
            it.insert = str_dup(q->arena, r_str(r, MAX_FIELD));
            if (r->bad) break;
            ev->items[ev->count++] = it;
        }
    }
    ev->ok = true;
}

static void end_session(Session *s, const char *why);

static void guest_message(Session *s, const u8 *data, usize len) {
    Reader r = {data, len, 0, false};
    u8 type = r_u8(&r);
    if (type == M_WELCOME) {
        guest_welcome(s, &r);
        return;
    }
    if (type == M_REFUSED) {
        Str reason = r_str(&r, MAX_REASON);
        char text[MAX_REASON + 1];
        copy_name(text, sizeof text, reason.len ? reason : S("the host refused"));
        end_session(s, text);
        return;
    }
    if (!s->replica) return; // nothing else means anything before the welcome
    switch (type) {
    case M_FILES:
        guest_files(s, &r);
        break;
    case M_PEERS:
        guest_peers(s, &r);
        break;
    case M_BUFFER:
        guest_buffer_start(s, &r);
        break;
    case M_OPS:
        guest_ops(s, &r);
        break;
    case M_BUFFER_READY: {
        GuestBuffer *gb = guest_buffer(s, r_u32(&r));
        if (!gb || !gb->loading || !r_done(&r)) break;
        gb->loading = false;
        gb->live = true;
        buf_set_op_listener(gb->buf, guest_op, gb);
        buf_set_edit_filter(gb->buf, guest_filter, gb);
        event_simple(s, SEV_OPENED, gb->request, gb->buf, str_from_cstr(gb->path), true, S(""));
        break;
    }
    case M_OPEN_FAILED: {
        u64 request = r_u64(&r);
        Str reason = r_str(&r, MAX_REASON);
        if (r_done(&r)) event_simple(s, SEV_OPEN_FAILED, request, NULL, S(""), false, reason);
        break;
    }
    case M_SYNCED: {
        GuestBuffer *gb = guest_buffer(s, r_u32(&r));
        Version seen = r_version(&r);
        if (gb && !gb->loading && r_done(&r)) guest_catch_up(s, gb, &seen);
        version_free(&seen);
        break;
    }
    case M_BUFFER_GONE: {
        GuestBuffer *gb = guest_buffer(s, r_u32(&r));
        if (gb && r_done(&r)) gbuf_gone(s, gb);
        break;
    }
    case M_SAVED: {
        u64 request = r_u64(&r);
        GuestBuffer *gb = guest_buffer(s, r_u32(&r));
        bool ok = r_u8(&r) != 0;
        Str reason = r_str(&r, MAX_REASON);
        if (gb && r_done(&r))
            event_simple(s, SEV_SAVED, request, gb->buf, str_from_cstr(gb->path), ok, reason);
        break;
    }
    case M_DIRTY: {
        GuestBuffer *gb = guest_buffer(s, r_u32(&r));
        bool dirty = r_u8(&r) != 0;
        if (gb && r_done(&r)) gb->dirty = dirty;
        touch(s);
        break;
    }
    case M_LSP_REPLY:
        guest_lsp_reply(s, &r);
        break;
    case M_DIAGNOSTICS:
        guest_diagnostics(s, &r);
        break;
    default:
        break; // from a newer host: ignored
    }
}

u64 session_open(Session *s, Str path) {
    u64 request = ++s->next_request;
    if (s->cfg.host || s->state != SESSION_ONLINE || !path_ok(path)) {
        event_simple(s, SEV_OPEN_FAILED, request, NULL, path, false,
                     s->state == SESSION_ONLINE ? S("not a file of the shared project")
                                                : S("not connected to the host"));
        return request;
    }
    ByteBuf m = {0};
    w_u8(&m, M_OPEN);
    w_u64(&m, request);
    w_str(&m, path);
    guest_send(s, &m);
    array_free(&m);
    return request;
}

void session_close(Session *s, Buffer *buf) {
    GuestBuffer *gb = guest_buffer_of(s, buf);
    if (!gb) return;
    if (!gb->gone) {
        if (s->state == SESSION_ONLINE) {
            ByteBuf m = {0};
            w_u8(&m, M_CLOSE);
            w_u32(&m, gb->id);
            guest_send(s, &m);
            array_free(&m);
        } else {
            array_push(&s->closed_offline, gb->id);
        }
    }
    // Events still queued must not name a buffer that is about to be freed.
    for (usize i = s->event_pos; i < s->events.len; i++)
        if (s->events.items[i].ev.buf == buf) s->events.items[i].ev.buf = NULL;
    gbuf_remove(s, gb, false);
}

u64 session_save(Session *s, Buffer *buf) {
    GuestBuffer *gb = guest_buffer_of(s, buf);
    u64 request = ++s->next_request;
    if (!gb || gb->gone || !gb->live || s->state != SESSION_ONLINE) {
        event_simple(s, SEV_SAVED, request, buf, gb ? str_from_cstr(gb->path) : S(""), false,
                     S("not connected to the host"));
        return request;
    }
    ByteBuf m = {0};
    w_u8(&m, M_SAVE);
    w_u64(&m, request);
    w_u32(&m, gb->id);
    guest_send(s, &m);
    array_free(&m);
    return request;
}

bool session_buffer_dirty(const Session *s, const Buffer *buf) {
    const GuestBuffer *gb = guest_buffer_of(s, buf);
    return gb && gb->dirty;
}

bool session_buffer_attached(const Session *s, const Buffer *buf) {
    const GuestBuffer *gb = guest_buffer_of(s, buf);
    return gb && !gb->gone;
}

u64 session_lsp_request(Session *s, Buffer *buf, SessionLspKind kind, u32 offset, char trigger) {
    GuestBuffer *gb = guest_buffer_of(s, buf);
    if (!gb || gb->gone || !gb->live || s->state != SESSION_ONLINE) return 0;
    u64 request = ++s->next_request;
    ByteBuf m = {0};
    w_u8(&m, M_LSP_REQUEST);
    w_u64(&m, request);
    w_u32(&m, gb->id);
    w_u8(&m, (u8)kind);
    w_u8(&m, (u8)trigger);
    w_anchor(&m, buf_anchor_at(buf, offset, BIAS_LEFT));
    guest_send(s, &m);
    array_free(&m);
    return request;
}

u32 session_diagnostics(const Session *s, const Buffer *buf, const SessionDiagnostic **out) {
    const GuestBuffer *gb = guest_buffer_of(s, buf);
    *out = gb ? gb->diags : NULL;
    return gb ? gb->diag_count : 0;
}

// --- the connection ---------------------------------------------------------------

static void link_start(Session *s) {
    NetLinkConfig lc = {.host = s->cfg.invitation.host,
                        .port = s->cfg.invitation.port,
                        .role = s->cfg.host ? ROLE_HOST : ROLE_GUEST,
                        .password = s->password,
                        .wake = s->cfg.wake,
                        .user = s->cfg.wake_user,
                        .use_fds = s->cfg.link_fds,
                        .read_fd = s->cfg.link_read_fd,
                        .write_fd = s->cfg.link_write_fd};
    memcpy(lc.room, s->cfg.invitation.room, NET_ROOM_LEN);
    if (s->cfg.host) invitation_claim(&s->cfg.invitation, lc.claim);
    s->link = link_open(&lc);
}

// Everything that depended on the connection is forgotten.
static void link_down(Session *s) {
    link_close(s->link, 0);
    s->link = NULL;
    if (s->cfg.host) {
        while (s->conns.len) host_conn_drop(s, array_last(&s->conns), false);
    } else {
        if (s->sec_live) secure_free(&s->sec);
        s->sec_live = s->hello_sent = false;
        for (usize i = s->gbufs.len; i-- > 0;) {
            GuestBuffer *gb = s->gbufs.items[i];
            gb->live = false;
            if (!gb->loading) continue;
            // Half received: nobody has seen it.
            event_simple(s, SEV_OPEN_FAILED, gb->request, NULL, str_from_cstr(gb->path), false,
                         S("the connection was lost"));
            gbuf_remove(s, gb, true);
        }
    }
}

static void end_session(Session *s, const char *why) {
    link_down(s);
    s->state = SESSION_ENDED;
    set_error(s, why);
    if (!s->cfg.host)
        for (usize i = 0; i < s->gbufs.len; i++) gbuf_gone(s, s->gbufs.items[i]);
    touch(s);
}

static void go_offline(Session *s, const char *why) {
    link_down(s);
    s->state = s->ever_online ? SESSION_OFFLINE : SESSION_CONNECTING;
    set_error(s, why);
    // 0.5 s, 1 s, 2 s ... 15 s, with some spread so that guests do not all
    // come back in the same instant.
    u64 wait_ms = MIN(15000u, 500u << MIN(s->attempts, 5u));
    if (s->fast_retry) wait_ms = 20;
    u8 spread;
    os_random(&spread, 1);
    wait_ms += wait_ms * spread / 1024;
    s->attempts++;
    s->retry_at_ns = os_now_ns() + wait_ms * 1000000ull;
    touch(s);
}

static void link_lost(Session *s, RelayError error) {
    bool fatal = error == RELAY_BAD_PASSWORD || error == RELAY_ROOM_TAKEN;
    // A first attempt that finds nobody is a wrong or stale invitation.
    if (!s->cfg.host && !s->ever_online && s->attempts >= 4) fatal = true;
    // Descriptors handed over once cannot be connected again.
    if (s->cfg.link_fds) fatal = true;
    if (fatal)
        end_session(s, relay_error_text(error));
    else
        go_offline(s, relay_error_text(error));
}

static void host_poll(Session *s, const LinkEvent *ev) {
    switch (ev->kind) {
    case LINK_OPEN:
        s->state = SESSION_ONLINE;
        s->ever_online = true;
        s->attempts = 0;
        s->error[0] = 0;
        touch(s);
        break;
    case LINK_JOINED: {
        if (host_conn(s, ev->conn) || s->conns.len >= MAX_CONNS) {
            link_kick(s->link, ev->conn);
            break;
        }
        HostConn *c = calloc(1, sizeof *c);
        ASSERT(c);
        c->id = ev->conn;
        secure_init(&c->sec, true, s->cfg.invitation.secret);
        array_push(&s->conns, c);
        break;
    }
    case LINK_LEFT: {
        HostConn *c = host_conn(s, ev->conn);
        if (c) host_conn_drop(s, c, false);
        break;
    }
    case LINK_DATA: {
        HostConn *c = host_conn(s, ev->conn);
        if (!c) break;
        array_clear(&s->scratch);
        bool ok = secure_receive(&c->sec, ev->data, ev->len, &s->scratch);
        if (s->scratch.len) link_send(s->link, c->id, s->scratch.items, s->scratch.len);
        const u8 *msg;
        usize len;
        u32 id = c->id;
        // A message may end the connection it came on: look it up each time.
        while (ok && (c = host_conn(s, id)) != NULL && secure_next(&c->sec, &msg, &len))
            ok = host_message(s, c, msg, len);
        c = host_conn(s, id);
        if (!ok && c) host_conn_drop(s, c, true);
        break;
    }
    case LINK_CLOSED:
        link_lost(s, ev->error);
        break;
    default:
        break;
    }
}

static void guest_poll(Session *s, const LinkEvent *ev) {
    switch (ev->kind) {
    case LINK_OPEN:
        secure_init(&s->sec, false, s->cfg.invitation.secret);
        s->sec_live = true;
        array_clear(&s->scratch);
        secure_start(&s->sec, &s->scratch);
        link_send(s->link, 0, s->scratch.items, s->scratch.len);
        break;
    case LINK_DATA: {
        if (!s->sec_live) break;
        array_clear(&s->scratch);
        bool ok = secure_receive(&s->sec, ev->data, ev->len, &s->scratch);
        if (s->scratch.len) link_send(s->link, 0, s->scratch.items, s->scratch.len);
        if (!ok) {
            // Before the first welcome this is a wrong secret; later, a line
            // somebody meddled with: try again from the start.
            if (s->ever_online)
                go_offline(s, "the connection was tampered with");
            else
                end_session(s, "the invitation's secret is not this session's");
            break;
        }
        if (s->sec.ready && !s->hello_sent) {
            s->hello_sent = true;
            ByteBuf m = {0};
            w_u8(&m, M_HELLO);
            w_u32(&m, SESSION_PROTOCOL);
            w_str(&m, str_from_cstr(s->name));
            w_u32(&m, s->replica);
            array_append(&m, s->token, 16);
            guest_send(s, &m);
            array_free(&m);
        }
        const u8 *msg;
        usize len;
        while (s->sec_live && secure_next(&s->sec, &msg, &len)) guest_message(s, msg, len);
        break;
    }
    case LINK_CLOSED:
        link_lost(s, ev->error);
        break;
    default:
        break;
    }
}

void session_poll(Session *s) {
    if (s->state == SESSION_ENDED || s->no_network) return;
    u64 now = os_now_ns();
    if (!s->link && now >= s->retry_at_ns) link_start(s);
    LinkEvent ev;
    while (s->link && link_poll(s->link, &ev)) {
        if (s->cfg.host)
            host_poll(s, &ev);
        else
            guest_poll(s, &ev);
    }
    if (s->cfg.host && now >= s->check_at_ns) {
        s->check_at_ns = now + CHECK_EVERY_NS;
        for (usize i = 0; i < s->buffers.len; i++) {
            HostBuffer *hb = s->buffers.items[i];
            bool dirty = s->cfg.ops.dirty &&
                         s->cfg.ops.dirty(s->cfg.ops.user, str_from_cstr(hb->path), hb->buf);
            if (dirty != hb->dirty) {
                hb->dirty = dirty;
                send_dirty(s, hb, NULL);
            }
            if (s->cfg.ops.lsp) send_diagnostics(s, hb, NULL);
        }
    }
}

// --- life cycle -------------------------------------------------------------------

static Session *session_make(const SessionConfig *config, bool no_network) {
    Session *s = calloc(1, sizeof *s);
    ASSERT(s);
    s->cfg = *config;
    char name[SESSION_NAME_MAX];
    Str given = str_from_cstr(config->name ? config->name : "");
    copy_name(name, sizeof name, utf8_valid(given) && given.len ? given : S("someone"));
    s->name = strdup(name);
    s->password = strdup(config->password ? config->password : "");
    s->root = strdup(config->root ? config->root : "");
    s->cfg.name = s->cfg.password = s->cfg.root = NULL;
    s->no_network = no_network;
    s->files_arena = arena_new(0);
    s->next_replica = SESSION_FIRST_GUEST;
    if (config->host) {
        s->replica = SESSION_HOST_REPLICA;
        host_people(s);
        array_push(&g_sessions, s);
    }
    return s;
}

Session *session_new(const SessionConfig *config) {
    return session_make(config, false);
}

Session *session_debug_new(const SessionConfig *config) {
    Session *s = session_make(config, true);
    s->state = SESSION_ONLINE;
    if (config->host) {
        // A guest that has been welcomed, for session_debug_message.
        HostConn *c = calloc(1, sizeof *c);
        Peer *p = calloc(1, sizeof *p);
        ASSERT(c && p);
        c->id = 1;
        c->peer = p;
        p->conn = c;
        p->replica = s->next_replica++;
        snprintf(p->name, sizeof p->name, "guest");
        array_push(&s->conns, c);
        array_push(&s->peers, p);
    } else {
        s->replica = SESSION_FIRST_GUEST;
    }
    return s;
}

void session_debug_message(Session *s, const u8 *data, usize len) {
    if (!s->cfg.host) {
        guest_message(s, data, len);
    } else if (s->conns.len && !host_message(s, s->conns.items[0], data, len)) {
        // A real guest would be dropped here; this one stays, to hear more.
    }
}

void session_debug_drop(Session *s) {
    if (s->state == SESSION_ENDED || !s->link) return;
    go_offline(s, "dropped on purpose");
}

void session_debug_fast_retry(Session *s) {
    s->fast_retry = true;
}

void session_free(Session *s) {
    if (!s) return;
    for (usize i = 0; i < g_sessions.len; i++) {
        if (g_sessions.items[i] != s) continue;
        array_remove(&g_sessions, i);
        break;
    }
    if (!g_sessions.len) array_free(&g_sessions);
    link_close(s->link, 300);
    s->link = NULL;
    while (s->conns.len) {
        HostConn *c = array_pop(&s->conns);
        secure_free(&c->sec);
        free(c);
    }
    for (usize i = 0; i < s->peers.len; i++) {
        array_free(&s->peers.items[i]->open);
        array_free(&s->peers.items[i]->stale);
        free(s->peers.items[i]);
    }
    array_clear(&s->peers);
    host_release_unused(s);
    for (usize i = 0; i < s->gbufs.len; i++)
        gbuf_free(s->gbufs.items[i], s->gbufs.items[i]->loading);
    if (s->sec_live) secure_free(&s->sec);
    if (s->event_arena) arena_free(s->event_arena);
    for (usize i = s->event_pos; i < s->events.len; i++) arena_free(s->events.items[i].arena);
    arena_free(s->files_arena);
    map_free(&s->file_set);
    array_free(&s->files);
    array_free(&s->people);
    array_free(&s->buffers);
    array_free(&s->peers);
    array_free(&s->conns);
    array_free(&s->pending);
    array_free(&s->gbufs);
    array_free(&s->closed_offline);
    array_free(&s->events);
    array_free(&s->scratch);
    crypto_wipe(s->password, strlen(s->password));
    crypto_wipe(&s->cfg.invitation, sizeof s->cfg.invitation);
    free(s->password);
    free(s->name);
    free(s->root);
    free(s);
}

SessionState session_state(const Session *s) {
    return s->state;
}
const char *session_error(const Session *s) {
    return s->error;
}
bool session_is_host(const Session *s) {
    return s->cfg.host;
}
u32 session_replica(const Session *s) {
    return s->replica;
}
u64 session_revision(const Session *s) {
    return s->revision;
}
