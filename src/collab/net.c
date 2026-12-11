#include "collab/net.h"

#include "base/sha256.h"
#include "collab/crypto.h"
#include "platform/channel.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <stdio.h>
#include <stdlib.h>

static void put_u32(ByteBuf *b, u32 v) {
    u8 bytes[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)};
    array_append(b, bytes, 4);
}

static u32 get_u32(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

// --- frames -------------------------------------------------------------------

const char *relay_error_text(RelayError e) {
    switch (e) {
    case RELAY_OK:
        return "closed";
    case RELAY_BAD_PASSWORD:
        return "the relay refused the password";
    case RELAY_NO_ROOM:
        return "nobody is sharing under this invitation now";
    case RELAY_ROOM_TAKEN:
        return "the room belongs to somebody else";
    case RELAY_FULL:
        return "the relay is full";
    case RELAY_PROTOCOL:
        return "the relay did not understand";
    case RELAY_UNREACHABLE:
        return "cannot reach the address";
    case RELAY_LOST:
        return "the connection was lost";
    }
    return "closed";
}

int relay_decode(const u8 *data, usize len, RelayMsg *msg, usize *used) {
    if (len < 4) return 0;
    u32 size = get_u32(data);
    if (size < 1 || size > NET_MAX_FRAME) return -1;
    if (len - 4 < size) return 0;
    const u8 *p = data + 5;
    usize n = size - 1;
    memset(msg, 0, sizeof *msg);
    msg->type = (RelayType)data[4];
    *used = 4 + (usize)size;
    switch (msg->type) {
    case RL_HELLO:
        if (n != 4 + 1 + NET_ROOM_LEN + 32 || get_u32(p) != NET_RELAY_MAGIC) return -1;
        if (p[4] != ROLE_HOST && p[4] != ROLE_GUEST) return -1;
        msg->role = (RelayRole)p[4];
        memcpy(msg->room, p + 5, NET_ROOM_LEN);
        memcpy(msg->bytes, p + 5 + NET_ROOM_LEN, 32);
        return 1;
    case RL_CHALLENGE:
    case RL_AUTH:
        if (n != 32) return -1;
        memcpy(msg->bytes, p, 32);
        return 1;
    case RL_READY:
    case RL_JOINED:
    case RL_LEFT:
    case RL_KICK:
        if (n != 4) return -1;
        msg->conn = get_u32(p);
        return 1;
    case RL_ERROR:
        if (n != 1 || p[0] > RELAY_PROTOCOL) return -1;
        msg->error = (RelayError)p[0];
        return 1;
    case RL_DATA:
        msg->data = p;
        msg->len = n;
        return 1;
    case RL_HOST_DATA:
        if (n < 4) return -1;
        msg->conn = get_u32(p);
        msg->data = p + 4;
        msg->len = n - 4;
        return 1;
    case RL_PING:
    case RL_PONG:
        return n == 0 ? 1 : -1;
    default:
        return -1;
    }
}

void relay_encode(const RelayMsg *msg, ByteBuf *out) {
    usize at = out->len;
    put_u32(out, 0);
    array_push(out, (u8)msg->type);
    switch (msg->type) {
    case RL_HELLO:
        put_u32(out, NET_RELAY_MAGIC);
        array_push(out, (u8)msg->role);
        array_append(out, msg->room, NET_ROOM_LEN);
        array_append(out, msg->bytes, 32);
        break;
    case RL_CHALLENGE:
    case RL_AUTH:
        array_append(out, msg->bytes, 32);
        break;
    case RL_READY:
    case RL_JOINED:
    case RL_LEFT:
    case RL_KICK:
        put_u32(out, msg->conn);
        break;
    case RL_ERROR:
        array_push(out, (u8)msg->error);
        break;
    case RL_HOST_DATA:
        put_u32(out, msg->conn);
        array_append(out, msg->data, msg->len);
        break;
    case RL_DATA:
        array_append(out, msg->data, msg->len);
        break;
    default:
        break;
    }
    u32 size = (u32)(out->len - at - 4);
    ASSERT(size <= NET_MAX_FRAME);
    for (int i = 0; i < 4; i++) out->items[at + i] = (u8)(size >> (8 * i));
}

void relay_auth_mac(u8 mac[32], Str password, const u8 nonce[32], const RelayMsg *hello) {
    static const char salt[] = "wye relay password v1";
    u8 key[32], data[32 + 1 + NET_ROOM_LEN + 32];
    hkdf_sha256(key, 32, salt, sizeof salt - 1, password.ptr, password.len, NULL, 0);
    memcpy(data, nonce, 32);
    data[32] = (u8)hello->role;
    memcpy(data + 33, hello->room, NET_ROOM_LEN);
    memcpy(data + 33 + NET_ROOM_LEN, hello->bytes, 32);
    hmac_sha256(mac, key, 32, data, sizeof data);
    crypto_wipe(key, sizeof key);
}

// --- the end-to-end channel ----------------------------------------------------
//
//   guest -> host   "WYS1", guest's ephemeral public key
//   host -> guest   host's ephemeral public key, tag of the host
//   guest -> host   tag of the guest
//
//   transcript = SHA-256("wye collab handshake v1" || first message || host's key)
//   keys       = HKDF-SHA-256(salt = room secret, ikm = X25519 shared secret,
//                             info = "wye collab keys v1" || transcript), 128 bytes:
//                guest-to-host key, host-to-guest key, host's tag key, guest's tag key
//   tag        = HMAC-SHA-256(tag key, "host" or "guest" || transcript)
//
// Then records: u32 length, ChaCha20-Poly1305 of (u8 flags, bytes) with the
// direction's key, the number of the record as nonce and the length as
// associated data. Flag 1 marks the last record of a message.

#define HELLO_LEN 36
#define REPLY_LEN 64
#define TAG_LEN 32
static const u8 k_secure_magic[4] = {'W', 'Y', 'S', '1'};

void secure_init(NetSecure *s, bool host, const u8 secret[NET_SECRET_LEN]) {
    memset(s, 0, sizeof *s);
    s->host = host;
    memcpy(s->secret, secret, NET_SECRET_LEN);
    os_random(s->eph_secret, 32);
    x25519_public(s->eph_public, s->eph_secret);
}

void secure_free(NetSecure *s) {
    array_free(&s->in);
    array_free(&s->partial);
    array_free(&s->inbox);
    crypto_wipe(s, sizeof *s);
}

void secure_start(NetSecure *s, ByteBuf *out) {
    ASSERT(!s->host && s->step == 0);
    u8 hello[HELLO_LEN];
    memcpy(hello, k_secure_magic, 4);
    memcpy(hello + 4, s->eph_public, 32);
    array_append(out, hello, HELLO_LEN);
    // The transcript starts with what was sent.
    memcpy(s->transcript, hello + 4, 32);
    s->step = 1;
}

// Both keys are known: derives everything. False for a degenerate key.
static bool derive(NetSecure *s, const u8 guest_public[32], const u8 host_public[32],
                   const u8 peer_public[32], u8 my_tag[32]) {
    static const char label[] = "wye collab handshake v1", info_label[] = "wye collab keys v1";
    u8 shared[32], okm[128], info[sizeof info_label - 1 + 32], data[5 + 32];
    bool ok = x25519(shared, s->eph_secret, peer_public);
    Sha256 h;
    sha256_init(&h);
    sha256_update(&h, label, sizeof label - 1);
    sha256_update(&h, k_secure_magic, 4);
    sha256_update(&h, guest_public, 32);
    sha256_update(&h, host_public, 32);
    sha256_final(&h, s->transcript);
    memcpy(info, info_label, sizeof info_label - 1);
    memcpy(info + sizeof info_label - 1, s->transcript, 32);
    hkdf_sha256(okm, sizeof okm, s->secret, NET_SECRET_LEN, shared, 32, info, sizeof info);
    memcpy(s->send_key, okm + (s->host ? 32 : 0), 32);
    memcpy(s->recv_key, okm + (s->host ? 0 : 32), 32);
    memcpy(data, "host\0", 5);
    memcpy(data + 5, s->transcript, 32);
    hmac_sha256(s->host ? my_tag : s->confirm, okm + 64, 32, data, sizeof data);
    memcpy(data, "guest", 5);
    hmac_sha256(s->host ? s->confirm : my_tag, okm + 96, 32, data, sizeof data);
    crypto_wipe(shared, sizeof shared);
    crypto_wipe(okm, sizeof okm);
    crypto_wipe(s->eph_secret, sizeof s->eph_secret);
    crypto_wipe(s->secret, sizeof s->secret);
    return ok;
}

static void record_nonce(u8 nonce[12], u64 count) {
    memset(nonce, 0, 4);
    for (int i = 0; i < 8; i++) nonce[4 + i] = (u8)(count >> (8 * i));
}

// Consumes what it can of s->in. False on anything wrong.
static bool secure_pump(NetSecure *s, ByteBuf *out) {
    usize pos = 0;
    bool ok = true;
    while (ok) {
        usize left = s->in.len - pos;
        // Before anything arrives the buffer has no memory, and NULL + 0 is undefined in C.
        const u8 *p = left ? s->in.items + pos : NULL;
        if (!s->ready && s->host && s->step == 0) {
            if (left < HELLO_LEN) break;
            if (memcmp(p, k_secure_magic, 4) != 0) return false;
            u8 tag[32], guest_public[32];
            memcpy(guest_public, p + 4, 32);
            ok = derive(s, guest_public, s->eph_public, guest_public, tag);
            array_append(out, s->eph_public, 32);
            array_append(out, tag, 32);
            s->step = 1;
            pos += HELLO_LEN;
        } else if (!s->ready && s->host) {
            if (left < TAG_LEN) break;
            ok = crypto_equal(p, s->confirm, 32);
            s->ready = ok;
            pos += TAG_LEN;
        } else if (!s->ready) {
            if (s->step != 1) return false; // the guest has not spoken yet
            if (left < REPLY_LEN) break;
            u8 tag[32], guest_public[32], host_public[32];
            memcpy(guest_public, s->eph_public, 32);
            memcpy(host_public, p, 32);
            ok = derive(s, guest_public, host_public, host_public, tag);
            ok = crypto_equal(p + 32, s->confirm, 32) && ok;
            if (ok) array_append(out, tag, 32);
            s->ready = ok;
            pos += REPLY_LEN;
        } else {
            if (left < 4) break;
            u32 size = get_u32(p);
            if (size < AEAD_TAG + 1 || size > SECURE_RECORD_MAX + 1 + AEAD_TAG) return false;
            if (left - 4 < size) break;
            u8 nonce[12];
            record_nonce(nonce, s->recv_count++);
            usize plain = size - AEAD_TAG, at = s->partial.len;
            array_reserve(&s->partial, at + plain);
            if (!aead_open(s->partial.items + at, p + 4, plain, p, 4, s->recv_key, nonce))
                return false;
            u8 flags = s->partial.items[at];
            if (flags > 1) return false;
            // The flag byte is dropped: the message's bytes follow one another.
            memmove(s->partial.items + at, s->partial.items + at + 1, plain - 1);
            s->partial.len = at + plain - 1;
            if (s->partial.len > SECURE_MESSAGE_MAX) return false;
            if (flags & 1) {
                put_u32(&s->inbox, (u32)s->partial.len);
                array_append(&s->inbox, s->partial.items, s->partial.len);
                array_clear(&s->partial);
            }
            pos += 4 + (usize)size;
        }
    }
    if (pos) {
        memmove(s->in.items, s->in.items + pos, s->in.len - pos);
        s->in.len -= pos;
    }
    return ok;
}

bool secure_receive(NetSecure *s, const u8 *data, usize len, ByteBuf *out) {
    if (s->failed) return false;
    // Messages already handed over are gone.
    if (s->inbox_pos) {
        memmove(s->inbox.items, s->inbox.items + s->inbox_pos, s->inbox.len - s->inbox_pos);
        s->inbox.len -= s->inbox_pos;
        s->inbox_pos = 0;
    }
    array_append(&s->in, data, len);
    if (!secure_pump(s, out)) {
        s->failed = true;
        s->ready = false;
    }
    return !s->failed;
}

bool secure_next(NetSecure *s, const u8 **msg, usize *len) {
    if (s->failed || s->inbox.len - s->inbox_pos < 4) return false;
    u32 size = get_u32(s->inbox.items + s->inbox_pos);
    *msg = s->inbox.items + s->inbox_pos + 4;
    *len = size;
    s->inbox_pos += 4 + (usize)size;
    return true;
}

void secure_send(NetSecure *s, const u8 *msg, usize len, ByteBuf *out) {
    ASSERT(s->ready);
    usize pos = 0;
    do {
        usize n = MIN(len - pos, SECURE_RECORD_MAX);
        bool last = pos + n == len;
        u32 size = (u32)(1 + n + AEAD_TAG);
        usize at = out->len;
        put_u32(out, size);
        array_reserve(out, out->len + size);
        u8 *body = out->items + at + 4;
        body[0] = last ? 1 : 0;
        if (n) memcpy(body + 1, msg + pos, n);
        u8 nonce[12];
        record_nonce(nonce, s->send_count++);
        aead_seal(body, body, 1 + n, out->items + at, 4, s->send_key, nonce);
        out->len += size;
        pos += n;
    } while (pos < len);
}

// --- invitations -----------------------------------------------------------------

static void put_hex(char *out, const u8 *bytes, usize n) {
    for (usize i = 0; i < n; i++) {
        out[2 * i] = "0123456789abcdef"[bytes[i] >> 4];
        out[2 * i + 1] = "0123456789abcdef"[bytes[i] & 15];
    }
    out[2 * n] = 0;
}

static bool get_hex(Str s, u8 *out, usize n) {
    if (s.len != 2 * n) return false;
    for (usize i = 0; i < 2 * n; i++) {
        char c = s.ptr[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = (u8)(i % 2 ? out[i / 2] | v : v << 4);
    }
    return true;
}

void invitation_format(const Invitation *inv, char *out, usize cap) {
    char room[2 * NET_ROOM_LEN + 1], secret[2 * NET_SECRET_LEN + 1];
    put_hex(room, inv->room, NET_ROOM_LEN);
    put_hex(secret, inv->secret, NET_SECRET_LEN);
    bool v6 = strchr(inv->host, ':') != NULL;
    snprintf(out, cap, "wye://%s%s%s:%u/%s#%s", v6 ? "[" : "", inv->host, v6 ? "]" : "",
             (unsigned)inv->port, room, secret);
    crypto_wipe(secret, sizeof secret);
}

bool invitation_parse(Str text, Invitation *out) {
    memset(out, 0, sizeof *out);
    text = str_trim(text);
    if (text.len > INVITATION_MAX || !str_starts_with(text, S("wye://"))) return false;
    text = str_sub(text, 6, text.len);
    usize slash = str_find_char(text, '/'), hash = str_find_char(text, '#');
    if (slash == STR_NPOS || hash == STR_NPOS || hash < slash) return false;
    char address[300];
    if (slash >= sizeof address) return false;
    memcpy(address, text.ptr, slash);
    address[slash] = 0;
    if (strlen(address) != slash) return false; // a NUL inside
    for (usize i = 0; i < slash; i++)
        if ((u8)address[i] <= ' ' || (u8)address[i] >= 127) return false;
    if (!socket_parse_address(address, out->host, sizeof out->host, &out->port)) return false;
    return get_hex(str_sub(text, slash + 1, hash), out->room, NET_ROOM_LEN) &&
           get_hex(str_sub(text, hash + 1, text.len), out->secret, NET_SECRET_LEN);
}

void invitation_claim(const Invitation *inv, u8 claim[32]) {
    static const char info[] = "wye relay claim v1";
    hkdf_sha256(claim, 32, inv->room, NET_ROOM_LEN, inv->secret, NET_SECRET_LEN, info,
                sizeof info - 1);
}

// --- a connection to a relay -----------------------------------------------------

#define PING_EVERY_NS 10000000000ull
#define SILENCE_MAX_NS 40000000000ull
#define DATA_CHUNK KB(48)

typedef enum LinkStep { STEP_CONNECTING, STEP_HELLO, STEP_AUTH, STEP_OPEN, STEP_CLOSED } LinkStep;

struct NetLink {
    NetLinkConfig cfg;
    char *host, *password;
    SocketConnect *connecting;
    Channel *ch;
    LinkStep step;
    bool reported; // LINK_CLOSED was handed over
    RelayError error;
    RelayMsg hello;
    ByteBuf in, out;
    usize in_pos;
    u64 heard_ns, ping_ns;
};

static void link_put(NetLink *l, const RelayMsg *msg);

NetLink *link_open(const NetLinkConfig *config) {
    NetLink *l = calloc(1, sizeof *l);
    ASSERT(l);
    l->cfg = *config;
    l->host = strdup(config->host ? config->host : "");
    l->password = strdup(config->password ? config->password : "");
    l->hello.type = RL_HELLO;
    l->hello.role = config->role;
    memcpy(l->hello.room, config->room, NET_ROOM_LEN);
    if (config->role == ROLE_HOST) memcpy(l->hello.bytes, config->claim, 32);
    if (config->use_fds) {
        l->ch = channel_open(config->read_fd, config->write_fd, config->wake, config->user);
        l->step = STEP_HELLO;
        l->heard_ns = l->ping_ns = os_now_ns();
        link_put(l, &l->hello);
        return l;
    }
    l->connecting = socket_connect(l->host, config->port, 8000, config->wake, config->user);
    if (!l->connecting) {
        l->step = STEP_CLOSED;
        l->error = RELAY_UNREACHABLE;
    }
    return l;
}

static void link_fail(NetLink *l, RelayError error) {
    if (l->step == STEP_CLOSED) return;
    l->step = STEP_CLOSED;
    l->error = error;
}

static void link_flush(NetLink *l) {
    if (l->ch && l->out.len) channel_send(l->ch, l->out.items, l->out.len);
    array_clear(&l->out);
}

static void link_put(NetLink *l, const RelayMsg *msg) {
    relay_encode(msg, &l->out);
    link_flush(l);
}

bool link_poll(NetLink *l, LinkEvent *ev) {
    memset(ev, 0, sizeof *ev);
    u64 now = os_now_ns();
    if (l->step == STEP_CONNECTING) {
        int fd, state = socket_connect_poll(l->connecting, &fd);
        if (state == 0) return false;
        l->connecting = NULL;
        if (state > 0) l->ch = channel_open(fd, fd, l->cfg.wake, l->cfg.user);
        if (!l->ch) {
            link_fail(l, RELAY_UNREACHABLE);
        } else {
            l->step = STEP_HELLO;
            l->heard_ns = l->ping_ns = now;
            link_put(l, &l->hello);
        }
    }
    bool open = true;
    if (l->ch && l->step != STEP_CLOSED) {
        if (l->in_pos) {
            memmove(l->in.items, l->in.items + l->in_pos, l->in.len - l->in_pos);
            l->in.len -= l->in_pos;
            l->in_pos = 0;
        }
        usize before = l->in.len;
        open = channel_receive(l->ch, &l->in);
        if (l->in.len != before) l->heard_ns = now;
    }
    while (l->step != STEP_CLOSED) {
        RelayMsg m;
        usize used = 0;
        if (l->in_pos == l->in.len) break; // nothing to decode (and maybe no buffer yet)
        int got = relay_decode(l->in.items + l->in_pos, l->in.len - l->in_pos, &m, &used);
        if (got < 0) link_fail(l, RELAY_PROTOCOL);
        if (got <= 0) break;
        l->in_pos += used;
        if (m.type == RL_PING) {
            link_put(l, &(RelayMsg){.type = RL_PONG});
        } else if (m.type == RL_PONG) {
        } else if (m.type == RL_ERROR) {
            link_fail(l, m.error == RELAY_OK ? RELAY_PROTOCOL : m.error);
        } else if (l->step == STEP_HELLO && m.type == RL_CHALLENGE) {
            RelayMsg auth = {.type = RL_AUTH};
            relay_auth_mac(auth.bytes, str_from_cstr(l->password), m.bytes, &l->hello);
            link_put(l, &auth);
            l->step = STEP_AUTH;
        } else if (l->step == STEP_AUTH && m.type == RL_READY) {
            l->step = STEP_OPEN;
            ev->kind = LINK_OPEN;
            ev->conn = m.conn;
            return true;
        } else if (l->step == STEP_OPEN && l->cfg.role == ROLE_HOST &&
                   (m.type == RL_JOINED || m.type == RL_LEFT || m.type == RL_HOST_DATA)) {
            ev->kind = m.type == RL_JOINED ? LINK_JOINED
                       : m.type == RL_LEFT ? LINK_LEFT
                                           : LINK_DATA;
            ev->conn = m.conn;
            ev->data = m.data;
            ev->len = m.len;
            return true;
        } else if (l->step == STEP_OPEN && l->cfg.role == ROLE_GUEST && m.type == RL_DATA) {
            ev->kind = LINK_DATA;
            ev->data = m.data;
            ev->len = m.len;
            return true;
        } else {
            link_fail(l, RELAY_PROTOCOL);
        }
    }
    if (l->step != STEP_CLOSED && l->step != STEP_CONNECTING) {
        if (!open || now - l->heard_ns > SILENCE_MAX_NS) {
            link_fail(l, l->step == STEP_OPEN ? RELAY_LOST : RELAY_UNREACHABLE);
        } else if (now - l->ping_ns > PING_EVERY_NS) {
            l->ping_ns = now;
            link_put(l, &(RelayMsg){.type = RL_PING});
        }
    }
    if (l->step == STEP_CLOSED && !l->reported) {
        l->reported = true;
        ev->kind = LINK_CLOSED;
        ev->error = l->error;
        return true;
    }
    return false;
}

void link_send(NetLink *l, u32 conn, const u8 *data, usize len) {
    if (l->step != STEP_OPEN) return;
    bool host = l->cfg.role == ROLE_HOST;
    for (usize pos = 0; pos < len; pos += DATA_CHUNK) {
        RelayMsg m = {.type = host ? RL_HOST_DATA : RL_DATA,
                      .conn = conn,
                      .data = data + pos,
                      .len = MIN(len - pos, DATA_CHUNK)};
        relay_encode(&m, &l->out);
    }
    link_flush(l);
}

void link_kick(NetLink *l, u32 conn) {
    if (l->step == STEP_OPEN && l->cfg.role == ROLE_HOST)
        link_put(l, &(RelayMsg){.type = RL_KICK, .conn = conn});
}

void link_close(NetLink *l, u32 flush_ms) {
    if (!l) return;
    socket_connect_cancel(l->connecting);
    channel_close(l->ch, flush_ms);
    array_free(&l->in);
    array_free(&l->out);
    crypto_wipe(l->password, strlen(l->password));
    free(l->password);
    free(l->host);
    free(l);
}
