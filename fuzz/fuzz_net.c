// Everything the network can hand to the collaboration code.
//  - relay frames, invitations and the handshake on arbitrary bytes;
//  - sealed records: whatever is done to a valid stream, the receiver yields
//    a prefix of what was sent and nothing else;
//  - session messages, to a host and to a guest: raw bytes, and messages of
//    the right shape with wrong contents, so that the handlers behind the
//    decoders are reached. Buffers must stay sound whatever arrives.
#include "base/array.h"
#include "collab/net.h"
#include "collab/session.h"

int LLVMFuzzerTestOneInput(const u8 *data, usize size);

typedef struct In {
    const u8 *p;
    usize len, pos;
} In;

static u8 byte(In *in) {
    return in->pos < in->len ? in->p[in->pos++] : 0;
}

static void check_frames(const u8 *data, usize size) {
    usize pos = 0;
    ByteBuf again = {0};
    for (;;) {
        RelayMsg m;
        usize used = 0;
        int got = relay_decode(data + pos, size - pos, &m, &used);
        if (got <= 0) break;
        ASSERT(used >= 5 && used <= size - pos);
        if (m.data) ASSERT(m.data >= data + pos && m.data + m.len <= data + pos + used);
        // What was understood can be written again and is understood the same.
        array_clear(&again);
        relay_encode(&m, &again);
        RelayMsg back;
        usize used2 = 0;
        ASSERT(relay_decode(again.items, again.len, &back, &used2) == 1 && used2 == again.len);
        ASSERT(back.type == m.type && back.conn == m.conn && back.len == m.len);
        pos += used;
    }
    array_free(&again);
    Invitation inv;
    if (invitation_parse((Str){(const char *)data, size}, &inv)) {
        char text[INVITATION_MAX + 64];
        Invitation back;
        invitation_format(&inv, text, sizeof text);
        ASSERT(invitation_parse(str_from_cstr(text), &back) && back.port == inv.port);
    }
}

static const u8 k_secret[NET_SECRET_LEN] = {1, 2, 3};

// Arbitrary bytes to either side of a handshake, in pieces.
static void check_handshake(In *in, bool host) {
    NetSecure s;
    ByteBuf out = {0};
    secure_init(&s, host, k_secret);
    if (!host) secure_start(&s, &out);
    bool ok = true;
    while (ok && in->pos < in->len) {
        usize want = (usize)byte(in) + 1, n = MIN(want, in->len - in->pos);
        ok = secure_receive(&s, in->p + in->pos, n, &out);
        in->pos += n;
        const u8 *msg;
        usize len;
        // Nobody without the secret gets a message through.
        ASSERT(!secure_next(&s, &msg, &len));
    }
    ASSERT(!s.ready);
    secure_free(&s);
    array_free(&out);
}

// A valid stream, damaged as the input says.
static void check_records(In *in) {
    NetSecure host, guest;
    ByteBuf a = {0}, b = {0}, wire = {0};
    secure_init(&host, true, k_secret);
    secure_init(&guest, false, k_secret);
    secure_start(&guest, &a);
    ASSERT(secure_receive(&host, a.items, a.len, &b));
    array_clear(&a);
    ASSERT(secure_receive(&guest, b.items, b.len, &a));
    array_clear(&b);
    ASSERT(secure_receive(&host, a.items, a.len, &b) && host.ready && guest.ready);
    u32 count = 1 + byte(in) % 5;
    u8 text[300];
    for (u32 i = 0; i < count; i++) {
        memset(text, 'a' + (int)i, sizeof text);
        secure_send(&guest, text, 10 + i * 60, &wire);
    }
    u8 how = byte(in);
    usize at = ((usize)byte(in) << 8 | byte(in)) % wire.len;
    bool damaged = how % 4 != 0;
    if (how % 4 == 1) {
        wire.items[at] ^= (u8)(1u << (byte(in) % 8));
    } else if (how % 4 == 2) {
        wire.len = at; // cut
    } else if (how % 4 == 3) {
        // A piece taken out of the middle.
        usize want = (usize)byte(in) + 1, n = MIN(want, wire.len - at);
        memmove(wire.items + at, wire.items + at + n, wire.len - at - n);
        wire.len -= n;
    }
    secure_receive(&host, wire.items, wire.len, &b);
    const u8 *msg;
    usize len;
    u32 got = 0;
    while (secure_next(&host, &msg, &len)) {
        ASSERT(got < count && len == 10 + got * 60);
        for (usize i = 0; i < len; i++) ASSERT(msg[i] == 'a' + (int)got);
        got++;
    }
    if (!damaged) ASSERT(got == count);
    secure_free(&host);
    secure_free(&guest);
    array_free(&a);
    array_free(&b);
    array_free(&wire);
}

// --- session messages ---------------------------------------------------------------

static Buffer *g_file[2];
static u32 g_held;

static Buffer *fz_open(void *user, Str path, char *error, usize cap) {
    UNUSED(user);
    UNUSED(error);
    UNUSED(cap);
    g_held++;
    return g_file[str_eq(path, S("a.c")) ? 0 : 1];
}
static void fz_release(void *user, Str path, Buffer *buf) {
    UNUSED(user);
    UNUSED(path);
    UNUSED(buf);
    ASSERT(g_held > 0);
    g_held--;
}
static bool fz_save(void *user, Str path, Buffer *buf, char *error, usize cap) {
    UNUSED(user);
    UNUSED(path);
    UNUSED(buf);
    UNUSED(error);
    UNUSED(cap);
    return true;
}

static void put32(ByteBuf *b, u32 v) {
    for (int i = 0; i < 4; i++) array_push(b, (u8)(v >> (8 * i)));
}
static void put_str(ByteBuf *b, const char *s) {
    put32(b, (u32)strlen(s));
    array_append(b, (const u8 *)s, strlen(s));
}

static const char *const k_paths[] = {"a.c", "src/b.txt", "../x", "", "/abs/path", "a.c/", "zz"};

// A message of the right shape for its type, filled from the input.
static void shaped(In *in, ByteBuf *m, u8 type, Buffer *shadow) {
    array_push(m, type);
    u32 small = byte(in) % 4;
    const char *path = k_paths[byte(in) % ARRAY_LEN(k_paths)];
    switch (type) {
    case 1: // hello
        put32(m, byte(in) % 3);
        put_str(m, "fuzz");
        put32(m, byte(in) % 20);
        for (int i = 0; i < 16; i++) array_push(m, byte(in));
        break;
    case 2: // welcome
        put32(m, 1);
        put32(m, 14 + byte(in) % 8);
        for (int i = 0; i < 16; i++) array_push(m, 0);
        break;
    case 4: // files
        array_push(m, 0);
        put32(m, small);
        for (u32 i = 0; i < small; i++) {
            array_push(m, byte(in) % 2);
            put_str(m, k_paths[byte(in) % ARRAY_LEN(k_paths)]);
        }
        break;
    case 5: // peers
        put32(m, small);
        for (u32 i = 0; i < small; i++) {
            put32(m, 14 + byte(in) % 6);
            array_push(m, byte(in) % 8);
            put32(m, byte(in) % 20);
            put_str(m, "someone");
            put_str(m, path);
        }
        break;
    case 6: // location
        put32(m, small);
        put_str(m, path);
        break;
    case 7:  // open
    case 16: // save
        put32(m, byte(in));
        put32(m, 0);
        if (type == 7)
            put_str(m, path);
        else
            put32(m, small);
        break;
    case 9: // buffer
        put32(m, byte(in));
        put32(m, 0);
        put32(m, small);
        array_push(m, byte(in) % 2);
        put_str(m, path);
        put_str(m, "int alpha = 1;\nalpha++;\n");
        break;
    case 10: { // operations: real ones, sometimes spoiled
        put32(m, small);
        u32 n = 1 + byte(in) % 3;
        for (u32 i = 0; i < n; i++) {
            u32 len = buf_len(shadow), start = len ? byte(in) % (len + 1) : 0;
            u8 kind = byte(in) % 8;
            const Operation *op = kind == 0   ? buf_undo(shadow)
                                  : kind == 1 ? buf_redo(shadow)
                                              : buf_edit(shadow, start, MIN(len, start + kind % 3),
                                                         S("xy"));
            if (!op) continue;
            usize at = m->len;
            put32(m, 0);
            op_encode(op, m);
            u32 size = (u32)(m->len - at - 4);
            for (int k = 0; k < 4; k++) m->items[at + k] = (u8)(size >> (8 * k));
            if (byte(in) % 5 == 0) m->items[at + 4 + byte(in) % size] ^= byte(in);
        }
        break;
    }
    case 13:   // resync
    case 14: { // synced
        put32(m, small);
        u32 n = byte(in) % 20;
        put32(m, n);
        for (u32 i = 0; i < n; i++) put32(m, byte(in) % 4 ? byte(in) : 0xffffffffu);
        break;
    }
    case 17: // saved
        put32(m, byte(in));
        put32(m, 0);
        put32(m, small);
        array_push(m, byte(in) % 2);
        put_str(m, "no");
        break;
    case 18: // dirty
        put32(m, small);
        array_push(m, byte(in));
        break;
    case 19: // language server request
        put32(m, byte(in));
        put32(m, 0);
        put32(m, small);
        array_push(m, byte(in) % 5);
        array_push(m, byte(in));
        for (int i = 0; i < 13; i++) array_push(m, byte(in) % 20);
        break;
    case 20: { // language server reply
        put32(m, byte(in));
        put32(m, 0);
        u8 kind = byte(in) % 5;
        array_push(m, kind);
        array_push(m, 1);
        if (kind == 1) {
            put_str(m, "hover text");
        } else if (kind == 2) {
            put32(m, small);
            for (u32 i = 0; i < small; i++) {
                array_push(m, byte(in) % 2);
                put32(m, byte(in));
                put32(m, byte(in));
                array_push(m, 1);
                put_str(m, k_paths[byte(in) % ARRAY_LEN(k_paths)]);
            }
        } else {
            array_push(m, 0);
            put32(m, small);
            for (u32 i = 0; i < small; i++) {
                put32(m, 3);
                array_push(m, 0);
                put32(m, byte(in));
                put32(m, byte(in));
                for (int k = 0; k < 5; k++) put_str(m, "item");
            }
        }
        break;
    }
    case 21: // diagnostics
        put32(m, small);
        put32(m, small);
        for (u32 i = 0; i < small; i++) {
            for (int k = 0; k < 26; k++) array_push(m, byte(in) % 30);
            array_push(m, byte(in));
            put_str(m, "problem");
        }
        break;
    default: // buffer ready, close, gone, and whatever has one small number
        put32(m, small);
        break;
    }
    // Sometimes too short, sometimes with something after it.
    u8 tail = byte(in) % 8;
    if (tail == 0 && m->len > 1) m->len -= 1 + byte(in) % (m->len - 1);
    if (tail == 1) array_push(m, byte(in));
}

static void check_session(In *in, bool host) {
    const char *text = "int alpha = 1;\nalpha++;\n";
    g_file[0] = buf_new(SESSION_HOST_REPLICA, str_from_cstr(text));
    g_file[1] = buf_new(SESSION_HOST_REPLICA, S(""));
    // Speaks as the replica the other side expects operations from.
    Buffer *shadow =
        buf_new(host ? SESSION_FIRST_GUEST : SESSION_HOST_REPLICA, str_from_cstr(text));
    SessionConfig config = {.host = host,
                            .name = "fuzz",
                            .ops = {.open = fz_open, .release = fz_release, .save = fz_save}};
    Session *s = session_debug_new(&config);
    SessionFile files[2] = {{S("a.c"), false}, {S("src/b.txt"), false}};
    if (host) session_set_files(s, files, 2, false);
    Array(Buffer *) mine = {0};
    ByteBuf m = {0};
    for (u32 step = 0; step < 64 && in->pos < in->len; step++) {
        array_clear(&m);
        u8 type = byte(in);
        if (type & 0x80) {
            usize want = byte(in), n = MIN(want, in->len - in->pos);
            array_append(&m, in->p + in->pos, n);
            in->pos += n;
        } else {
            shaped(in, &m, (u8)(1 + type % 22), shadow);
        }
        session_debug_message(s, m.items, m.len);
        SessionEvent ev;
        while (session_next_event(s, &ev)) {
            if (ev.kind != SEV_OPENED) continue;
            ASSERT(ev.buf);
            array_push(&mine, ev.buf);
            // And uses what it was handed, as an editor would.
            buf_edit(ev.buf, 0, 0, S("typed "));
            session_lsp_request(s, ev.buf, SLSP_HOVER, 1, 0);
            session_save(s, ev.buf);
            const SessionDiagnostic *d;
            u32 n = session_diagnostics(s, ev.buf, &d);
            for (u32 i = 0; i < n; i++) buf_anchor_offset(ev.buf, d[i].start);
        }
        if (!host && byte(in) % 16 == 0) session_open(s, S("a.c"));
    }
    const Participant *people;
    session_participants(s, &people);
    const SessionFile *list;
    session_files(s, &list, NULL);
    for (usize i = 0; i < mine.len; i++) {
        buf_check(mine.items[i]);
        if (byte(in) % 2) session_close(s, mine.items[i]);
    }
    session_free(s);
    for (usize i = 0; i < mine.len; i++) buf_free(mine.items[i]);
    ASSERT(g_held == 0);
    for (int i = 0; i < 2; i++) {
        buf_check(g_file[i]);
        buf_free(g_file[i]);
    }
    buf_free(shadow);
    array_free(&mine);
    array_free(&m);
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    check_frames(data, size);
    In in = {data, size, 0};
    switch (byte(&in) % 8) {
    case 0:
        check_handshake(&in, true);
        break;
    case 1:
        check_handshake(&in, false);
        break;
    case 2:
        check_records(&in);
        break;
    case 3:
    case 4:
    case 5:
        check_session(&in, true);
        break;
    default:
        check_session(&in, false);
        break;
    }
    return 0;
}
