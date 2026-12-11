// Tests of the collaboration transport, relay and project sharing.
#include "test.h"

#include "base/rng.h"
#include "collab/crypto.h"
#include "collab/net.h"
#include "collab/relay.h"
#include "collab/session.h"
#include "platform/os.h"
#include "platform/socket.h"

#include <stdlib.h>
#include <unistd.h>

// --- crypto: the vectors of the RFCs ------------------------------------------------

static void unhex(const char *hex, u8 *out, usize n) {
    ASSERT(strlen(hex) == 2 * n);
    for (usize i = 0; i < n; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        out[i] = (u8)v;
    }
}

static bool is_hex(const u8 *bytes, usize n, const char *hex) {
    u8 want[512];
    ASSERT(n <= sizeof want);
    unhex(hex, want, n);
    return memcmp(bytes, want, n) == 0;
}

TEST(crypto_x25519_rfc7748) {
    u8 k[32], u[32], out[32];
    unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", k, 32);
    unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", u, 32);
    CHECK(x25519(out, k, u));
    CHECK(is_hex(out, 32, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"));
    unhex("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d", k, 32);
    unhex("e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493", u, 32);
    CHECK(x25519(out, k, u));
    CHECK(is_hex(out, 32, "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957"));
    // The iterated test: once, then a thousand times.
    memset(k, 0, 32);
    memset(u, 0, 32);
    k[0] = u[0] = 9;
    for (int i = 0; i < 1000; i++) {
        x25519(out, k, u);
        memcpy(u, k, 32);
        memcpy(k, out, 32);
        if (i == 0)
            CHECK(
                is_hex(k, 32, "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079"));
    }
    CHECK(is_hex(k, 32, "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51"));
    // Diffie-Hellman, section 6.1.
    u8 a[32], b[32], a_pub[32], b_pub[32], s1[32], s2[32];
    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a, 32);
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b, 32);
    x25519_public(a_pub, a);
    x25519_public(b_pub, b);
    CHECK(is_hex(a_pub, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"));
    CHECK(is_hex(b_pub, 32, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
    CHECK(x25519(s1, a, b_pub) && x25519(s2, b, a_pub));
    CHECK(is_hex(s1, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"));
    CHECK(memcmp(s1, s2, 32) == 0);
    // A point of small order gives nothing to build keys on.
    memset(u, 0, 32);
    CHECK(!x25519(out, a, u));
    u[0] = 1;
    CHECK(!x25519(out, a, u));
}

static const char k_sunscreen[] = "Ladies and Gentlemen of the class of '99: If I could offer you "
                                  "only one tip for the future, sunscreen would be it.";

TEST(crypto_chacha20_poly1305_rfc8439) {
    u8 key[32], nonce[12], text[200], tag[16];
    usize n = sizeof k_sunscreen - 1;
    CHECK_EQ(n, 114);
    // 2.4.2: the cipher alone.
    for (int i = 0; i < 32; i++) key[i] = (u8)i;
    unhex("000000000000004a00000000", nonce, 12);
    memcpy(text, k_sunscreen, n);
    chacha20_xor(text, n, key, nonce, 1);
    CHECK(is_hex(text, n,
                 "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0b"
                 "f91b65c5524733ab8f593dabcd62b3571639d624e65152ab8f530c359f0861d8"
                 "07ca0dbf500d6a6156a38e088a22b65e52bc514d16ccf806818ce91ab7793736"
                 "5af90bbf74a35be6b40b8eedf2785e42874d"));
    // 2.5.2: the authenticator alone.
    unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key, 32);
    poly1305(tag, (const u8 *)"Cryptographic Forum Research Group", 34, key);
    CHECK(is_hex(tag, 16, "a8061dc1305136c6c22b8baf0c0127a9"));
    // 2.8.2: both together.
    u8 aad[12], sealed[200], opened[200];
    for (int i = 0; i < 32; i++) key[i] = (u8)(0x80 + i);
    unhex("070000004041424344454647", nonce, 12);
    unhex("50515253c0c1c2c3c4c5c6c7", aad, 12);
    aead_seal(sealed, (const u8 *)k_sunscreen, n, aad, 12, key, nonce);
    CHECK(is_hex(sealed, n,
                 "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6"
                 "3dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b36"
                 "92ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc"
                 "3ff4def08e4b7a9de576d26586cec64b6116"));
    CHECK(is_hex(sealed + n, 16, "1ae10b594f09e26a7e902ecbd0600691"));
    CHECK(aead_open(opened, sealed, n, aad, 12, key, nonce));
    CHECK(memcmp(opened, k_sunscreen, n) == 0);
    // Any bit changed anywhere is noticed.
    for (usize i = 0; i < n + 16; i += 7) {
        sealed[i] ^= 4;
        CHECK(!aead_open(opened, sealed, n, aad, 12, key, nonce));
        sealed[i] ^= 4;
    }
    aad[3] ^= 1;
    CHECK(!aead_open(opened, sealed, n, aad, 12, key, nonce));
    // Every length around the block sizes round-trips.
    Rng rng = rng_seed(5);
    for (usize len = 0; len < 200; len++) {
        u8 in[200], mid[216], back[200];
        for (usize i = 0; i < len; i++) in[i] = (u8)rng_next(&rng);
        aead_seal(mid, in, len, aad, len % 13, key, nonce);
        CHECK(aead_open(back, mid, len, aad, len % 13, key, nonce));
        CHECK(memcmp(in, back, len) == 0);
    }
}

TEST(crypto_hmac_hkdf_rfc5869) {
    u8 out[64], ikm[22], salt[13], info[10];
    hmac_sha256(out, "Jefe", 4, "what do ya want for nothing?", 28);
    CHECK(is_hex(out, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    memset(ikm, 0x0b, sizeof ikm);
    for (int i = 0; i < 13; i++) salt[i] = (u8)i;
    for (int i = 0; i < 10; i++) info[i] = (u8)(0xf0 + i);
    hkdf_sha256(out, 42, salt, 13, ikm, 22, info, 10);
    CHECK(is_hex(out, 42,
                 "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
                 "34007208d5b887185865"));
    hkdf_sha256(out, 42, NULL, 0, ikm, 22, NULL, 0);
    CHECK(is_hex(out, 42,
                 "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d"
                 "9d201395faa4b61a96c8"));
    CHECK(crypto_equal("same", "same", 4) && !crypto_equal("same", "sane", 4));
    u8 a[32], b[32];
    os_random(a, 32);
    os_random(b, 32);
    CHECK(memcmp(a, b, 32) != 0);
}

// --- the end-to-end channel ---------------------------------------------------------

typedef struct Pair {
    NetSecure host, guest;
    ByteBuf to_host, to_guest;
} Pair;

static bool pair_handshake(Pair *p, const u8 *host_secret, const u8 *guest_secret) {
    memset(p, 0, sizeof *p);
    secure_init(&p->host, true, host_secret);
    secure_init(&p->guest, false, guest_secret);
    secure_start(&p->guest, &p->to_host);
    bool ok = secure_receive(&p->host, p->to_host.items, p->to_host.len, &p->to_guest);
    array_clear(&p->to_host);
    ok = ok && secure_receive(&p->guest, p->to_guest.items, p->to_guest.len, &p->to_host);
    array_clear(&p->to_guest);
    ok = ok && secure_receive(&p->host, p->to_host.items, p->to_host.len, &p->to_guest);
    array_clear(&p->to_host);
    return ok && p->host.ready && p->guest.ready;
}

static void pair_free(Pair *p) {
    secure_free(&p->host);
    secure_free(&p->guest);
    array_free(&p->to_host);
    array_free(&p->to_guest);
}

TEST(secure_channel_carries_messages) {
    u8 secret[32];
    os_random(secret, 32);
    Pair p;
    CHECK(pair_handshake(&p, secret, secret));
    // Small, empty, and one that takes several records; fed a byte at a time.
    usize big = SECURE_RECORD_MAX * 3 + 17;
    u8 *data = malloc(big);
    for (usize i = 0; i < big; i++) data[i] = (u8)(i * 31 + i / 251);
    secure_send(&p.guest, (const u8 *)"hello", 5, &p.to_host);
    secure_send(&p.guest, data, 0, &p.to_host);
    secure_send(&p.guest, data, big, &p.to_host);
    ByteBuf none = {0};
    for (usize i = 0; i < p.to_host.len; i += 1 + i % 977)
        CHECK(secure_receive(&p.host, p.to_host.items + i, MIN(1 + i % 977, p.to_host.len - i),
                             &none));
    CHECK_EQ(none.len, 0);
    const u8 *msg;
    usize len;
    CHECK(secure_next(&p.host, &msg, &len) && len == 5 && memcmp(msg, "hello", 5) == 0);
    CHECK(secure_next(&p.host, &msg, &len) && len == 0);
    CHECK(secure_next(&p.host, &msg, &len) && len == big && memcmp(msg, data, big) == 0);
    CHECK(!secure_next(&p.host, &msg, &len));
    // And the other way, with keys of its own.
    secure_send(&p.host, (const u8 *)"welcome", 7, &p.to_guest);
    CHECK(secure_receive(&p.guest, p.to_guest.items, p.to_guest.len, &none));
    CHECK(secure_next(&p.guest, &msg, &len) && len == 7 && memcmp(msg, "welcome", 7) == 0);
    CHECK(memcmp(p.host.send_key, p.host.recv_key, 32) != 0);
    // What travels does not contain what was said.
    bool leaked = false;
    for (usize i = 0; i + 7 <= p.to_guest.len; i++)
        leaked |= memcmp(p.to_guest.items + i, "welcome", 7) == 0;
    CHECK(!leaked);
    free(data);
    array_free(&none);
    pair_free(&p);
}

// Nothing received yet, then nothing again: the empty input buffer has no memory behind it,
// which must not be used for arithmetic (UBSan: "applying zero offset to null pointer").
TEST(secure_channel_takes_empty_input) {
    u8 secret[NET_SECRET_LEN] = {1, 2, 3};
    NetSecure host;
    ByteBuf out = {0};
    secure_init(&host, true, secret);
    CHECK(secure_receive(&host, NULL, 0, &out));
    CHECK(secure_receive(&host, (const u8 *)"1", 1, &out));
    CHECK_EQ(out.len, 0);
    secure_free(&host);
    array_free(&out);
}

TEST(secure_channel_refuses_strangers_and_tampering) {
    u8 secret[32], other[32];
    os_random(secret, 32);
    memcpy(other, secret, 32);
    other[31] ^= 1;
    Pair p;
    // A guest without the room's secret: both ends notice.
    CHECK(!pair_handshake(&p, secret, other));
    CHECK(!p.guest.ready && !p.host.ready);
    pair_free(&p);

    // Somebody in the middle swaps a key of the handshake.
    memset(&p, 0, sizeof p);
    secure_init(&p.host, true, secret);
    secure_init(&p.guest, false, secret);
    secure_start(&p.guest, &p.to_host);
    p.to_host.items[10] ^= 0x40;
    CHECK(secure_receive(&p.host, p.to_host.items, p.to_host.len, &p.to_guest));
    CHECK(!secure_receive(&p.guest, p.to_guest.items, p.to_guest.len, &p.to_host));
    pair_free(&p);

    // A key of small order from the other side.
    memset(&p, 0, sizeof p);
    secure_init(&p.host, true, secret);
    u8 hello[36] = {'W', 'Y', 'S', '1'};
    CHECK(!secure_receive(&p.host, hello, sizeof hello, &p.to_guest));
    pair_free(&p);

    ByteBuf none = {0}, one = {0}, two = {0};
    const u8 *msg;
    usize len;
    // A changed bit, in the length or in the body.
    for (usize at = 0; at < 30; at += 3) {
        CHECK(pair_handshake(&p, secret, secret));
        secure_send(&p.guest, (const u8 *)"an operation", 12, &p.to_host);
        p.to_host.items[at] ^= 1;
        bool ok = secure_receive(&p.host, p.to_host.items, p.to_host.len, &none);
        CHECK(!ok || !secure_next(&p.host, &msg, &len));
        // A broken length may just wait for bytes that never come; it must
        // never yield a message, and what follows is refused too.
        secure_send(&p.guest, (const u8 *)"next", 4, &one);
        ok = secure_receive(&p.host, one.items, one.len, &none);
        CHECK(!ok || !secure_next(&p.host, &msg, &len));
        array_clear(&one);
        pair_free(&p);
    }
    // The same record twice.
    CHECK(pair_handshake(&p, secret, secret));
    secure_send(&p.guest, (const u8 *)"once", 4, &one);
    CHECK(secure_receive(&p.host, one.items, one.len, &none));
    CHECK(secure_next(&p.host, &msg, &len));
    CHECK(!secure_receive(&p.host, one.items, one.len, &none));
    CHECK(!secure_receive(&p.host, one.items, one.len, &none)); // and it stays closed
    pair_free(&p);
    // Two records in the wrong order.
    array_clear(&one);
    CHECK(pair_handshake(&p, secret, secret));
    secure_send(&p.guest, (const u8 *)"first", 5, &one);
    secure_send(&p.guest, (const u8 *)"second", 6, &two);
    CHECK(!secure_receive(&p.host, two.items, two.len, &none));
    pair_free(&p);
    // A record dropped from the middle.
    array_clear(&one);
    array_clear(&two);
    CHECK(pair_handshake(&p, secret, secret));
    secure_send(&p.guest, (const u8 *)"first", 5, &one);
    secure_send(&p.guest, (const u8 *)"second", 6, &one);
    array_clear(&one);
    secure_send(&p.guest, (const u8 *)"third", 5, &one);
    CHECK(!secure_receive(&p.host, one.items, one.len, &none));
    pair_free(&p);
    // A message cut before its last record never comes out.
    array_clear(&one);
    CHECK(pair_handshake(&p, secret, secret));
    u8 *data = calloc(1, SECURE_RECORD_MAX + 100);
    secure_send(&p.guest, data, SECURE_RECORD_MAX + 100, &one);
    CHECK(secure_receive(&p.host, one.items, one.len - 150, &none));
    CHECK(!secure_next(&p.host, &msg, &len));
    free(data);
    pair_free(&p);
    // A record sent back to its author is not accepted either.
    array_clear(&one);
    CHECK(pair_handshake(&p, secret, secret));
    secure_send(&p.host, (const u8 *)"mine", 4, &one);
    CHECK(!secure_receive(&p.host, one.items, one.len, &none));
    pair_free(&p);
    CHECK_EQ(none.len, 0);
    array_free(&none);
    array_free(&one);
    array_free(&two);
}

// An address others on the network can use is one of this machine's, never empty.
TEST(socket_local_address_is_an_ipv4_address) {
    char address[64] = "";
    socket_local_address(address, sizeof address);
    unsigned a, b, c, d;
    char rest;
    CHECK_EQ(sscanf(address, "%u.%u.%u.%u%c", &a, &b, &c, &d, &rest), 4);
    CHECK(a < 256 && b < 256 && c < 256 && d < 256);
    char tiny[4] = "zzz";
    socket_local_address(tiny, sizeof tiny); // cut, and still a string
    CHECK(strlen(tiny) < sizeof tiny);
}

// A connection is made in the background and found by polling; one given up before it ends
// leaves nothing behind (the sanitizers say so).
TEST(socket_connects_and_gives_up) {
    u16 port = 0;
    int listener = socket_listen("127.0.0.1", 0, &port);
    CHECK(listener >= 0 && port != 0);
    SocketConnect *c = socket_connect("127.0.0.1", port, 2000, NULL, NULL);
    CHECK(c != NULL);
    int fd = -1, state = 0;
    for (int i = 0; c && i < 2000 && (state = socket_connect_poll(c, &fd)) == 0; i++)
        os_sleep_ms(1);
    CHECK_EQ(state, 1);
    CHECK(fd >= 0);
    int accepted = -1;
    for (int i = 0; i < 2000 && (accepted = socket_accept(listener)) < 0; i++) os_sleep_ms(1);
    CHECK(accepted >= 0);
    if (fd >= 0) close(fd);
    if (accepted >= 0) close(accepted);
    // Given up at once, then after it has had time to connect.
    socket_connect_cancel(socket_connect("127.0.0.1", port, 2000, NULL, NULL));
    c = socket_connect("127.0.0.1", port, 2000, NULL, NULL);
    os_sleep_ms(50);
    socket_connect_cancel(c);
    close(listener);
    // Nobody listens there any more: the attempt fails, it does not hang.
    c = socket_connect("127.0.0.1", port, 2000, NULL, NULL);
    state = 0;
    for (int i = 0; c && i < 4000 && (state = socket_connect_poll(c, &fd)) == 0; i++)
        os_sleep_ms(1);
    CHECK_EQ(state, -1);
}

TEST(relay_frames_and_invitations) {
    ByteBuf b = {0};
    RelayMsg hello = {.type = RL_HELLO, .role = ROLE_GUEST}, m;
    memset(hello.room, 7, sizeof hello.room);
    relay_encode(&hello, &b);
    relay_encode(&(RelayMsg){.type = RL_HOST_DATA, .conn = 9, .data = (const u8 *)"abc", .len = 3},
                 &b);
    relay_encode(&(RelayMsg){.type = RL_PING}, &b);
    usize used = 0, pos = 0;
    CHECK_EQ(relay_decode(b.items, 3, &m, &used), 0);
    CHECK_EQ(relay_decode(b.items, b.len, &m, &used), 1);
    CHECK(m.type == RL_HELLO && m.role == ROLE_GUEST && m.room[5] == 7);
    pos += used;
    CHECK_EQ(relay_decode(b.items + pos, b.len - pos - 1, &m, &used), 1);
    CHECK(m.type == RL_HOST_DATA && m.conn == 9 && m.len == 3 && memcmp(m.data, "abc", 3) == 0);
    pos += used;
    CHECK_EQ(relay_decode(b.items + pos, b.len - pos, &m, &used), 1);
    CHECK(m.type == RL_PING && pos + used == b.len);
    u8 huge[5] = {0xff, 0xff, 0xff, 0x7f, RL_DATA}, odd[5] = {1, 0, 0, 0, 99};
    CHECK_EQ(relay_decode(huge, 5, &m, &used), -1);
    CHECK_EQ(relay_decode(odd, 5, &m, &used), -1);
    // The proof of the password depends on the password and on the challenge.
    u8 nonce[32] = {1}, mac1[32], mac2[32], mac3[32];
    relay_auth_mac(mac1, S("open sesame"), nonce, &hello);
    relay_auth_mac(mac2, S("open sesamf"), nonce, &hello);
    nonce[0] = 2;
    relay_auth_mac(mac3, S("open sesame"), nonce, &hello);
    CHECK(memcmp(mac1, mac2, 32) != 0 && memcmp(mac1, mac3, 32) != 0);
    array_free(&b);

    Invitation inv = {.port = 4455}, back;
    snprintf(inv.host, sizeof inv.host, "relay.example.org");
    os_random(inv.room, sizeof inv.room);
    os_random(inv.secret, sizeof inv.secret);
    char text[INVITATION_MAX];
    invitation_format(&inv, text, sizeof text);
    CHECK(invitation_parse(str_from_cstr(text), &back));
    CHECK(!strcmp(back.host, inv.host) && back.port == 4455);
    CHECK(memcmp(back.room, inv.room, sizeof inv.room) == 0);
    CHECK(memcmp(back.secret, inv.secret, sizeof inv.secret) == 0);
    snprintf(inv.host, sizeof inv.host, "::1");
    invitation_format(&inv, text, sizeof text);
    CHECK(invitation_parse(str_from_cstr(text), &back) && !strcmp(back.host, "::1"));
    CHECK(!invitation_parse(S("wye://host/abc#def"), &back));
    CHECK(!invitation_parse(S("http://host:1/abc#def"), &back));
    CHECK(!invitation_parse(S(""), &back));
    // The relay's proof of ownership tells nothing about the secret itself.
    u8 claim[32];
    invitation_claim(&inv, claim);
    CHECK(memcmp(claim, inv.secret, 32) != 0);
}

// --- a project shared through a relay, on loopback -------------------------------------

#define FILES 3

typedef struct FakeProject {
    const char *path[FILES];
    Buffer *buf[FILES];
    char *disk[FILES]; // what was last "saved"
    Version saved[FILES];
    u32 opens[FILES], saves;
    bool refuse_save;
    LspManager *lsp;
    LspDoc *doc[FILES];
} FakeProject;

static int project_index(const FakeProject *p, Str path) {
    for (int i = 0; i < FILES; i++)
        if (str_eq(path, str_from_cstr(p->path[i]))) return i;
    return -1;
}

static Buffer *project_open(void *user, Str path, char *error, usize cap) {
    FakeProject *p = user;
    int i = project_index(p, path);
    if (i < 0) {
        snprintf(error, cap, "no such file");
        return NULL;
    }
    p->opens[i]++;
    return p->buf[i];
}

static void project_release(void *user, Str path, Buffer *buf) {
    FakeProject *p = user;
    int i = project_index(p, path);
    ASSERT(i >= 0 && p->buf[i] == buf && p->opens[i] > 0);
    p->opens[i]--;
}

static bool project_save(void *user, Str path, Buffer *buf, char *error, usize cap) {
    FakeProject *p = user;
    int i = project_index(p, path);
    if (i < 0 || p->refuse_save) {
        snprintf(error, cap, "the disk is full");
        return false;
    }
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(buf), scratch.arena);
    free(p->disk[i]);
    p->disk[i] = strndup(text.ptr, text.len);
    scratch_end(scratch);
    version_free(&p->saved[i]);
    p->saved[i] = version_clone(buf_version(buf));
    p->saves++;
    return true;
}

static bool project_dirty(void *user, Str path, Buffer *buf) {
    FakeProject *p = user;
    int i = project_index(p, path);
    return i >= 0 && !version_eq(&p->saved[i], buf_version(buf));
}

static LspDoc *project_lsp(void *user, Str path, Buffer *buf) {
    UNUSED(buf);
    FakeProject *p = user;
    int i = project_index(p, path);
    return i >= 0 ? p->doc[i] : NULL;
}

static void project_init(FakeProject *p) {
    static const char *paths[FILES] = {"a.c", "src/b.txt", "notes.md"};
    static const char *texts[FILES] = {"int alpha = 1;\nalpha++;\n", "second file\n", ""};
    memset(p, 0, sizeof *p);
    for (int i = 0; i < FILES; i++) {
        p->path[i] = paths[i];
        p->buf[i] = buf_new(SESSION_HOST_REPLICA, str_from_cstr(texts[i]));
        p->disk[i] = strdup(texts[i]);
        p->saved[i] = version_clone(buf_version(p->buf[i]));
    }
}

static void project_free(FakeProject *p) {
    for (int i = 0; i < FILES; i++) {
        CHECK_EQ(p->opens[i], 0); // everything handed out came back
        buf_check(p->buf[i]);
        buf_free(p->buf[i]);
        free(p->disk[i]);
        version_free(&p->saved[i]);
    }
}

#define GUESTS 2

typedef struct Guest {
    Session *s;
    Buffer *buf[FILES]; // by index of the project's files; NULL when not open
    u64 open_request[FILES];
    u32 opened, open_failed, saved_ok, saved_bad, gone, lsp_replies, diagnostics;
    char last_message[128];
    char hover[64];
    u32 locations, items;
    SessionLocation location;
    char location_path[64];
    char item_insert[64];
    u32 item_before;
} Guest;

typedef struct World {
    Relay *relay;
    u16 port;
    Invitation inv;
    FakeProject project;
    Session *host;
    Guest guest[GUESTS];
} World;

static void guest_events(World *w, Guest *g) {
    SessionEvent ev;
    while (session_next_event(g->s, &ev)) {
        snprintf(g->last_message, sizeof g->last_message, "%.*s", STR_ARG(ev.message));
        switch (ev.kind) {
        case SEV_OPENED: {
            int i = project_index(&w->project, ev.path);
            CHECK(i >= 0 && !g->buf[i] && ev.buf);
            if (i >= 0) g->buf[i] = ev.buf;
            g->opened++;
            break;
        }
        case SEV_OPEN_FAILED:
            g->open_failed++;
            break;
        case SEV_SAVED:
            if (ev.ok)
                g->saved_ok++;
            else
                g->saved_bad++;
            break;
        case SEV_GONE:
            g->gone++;
            break;
        case SEV_DIAGNOSTICS:
            g->diagnostics++;
            break;
        case SEV_LSP:
            g->lsp_replies++;
            if (ev.lsp == SLSP_HOVER) snprintf(g->hover, sizeof g->hover, "%.*s", STR_ARG(ev.text));
            if (ev.lsp == SLSP_DEFINITION) {
                g->locations = ev.count;
                if (ev.count) {
                    g->location = ev.locations[0];
                    snprintf(g->location_path, sizeof g->location_path, "%.*s",
                             STR_ARG(ev.locations[0].path));
                }
            }
            if (ev.lsp == SLSP_COMPLETION) {
                g->items = ev.count;
                if (ev.count) {
                    snprintf(g->item_insert, sizeof g->item_insert, "%.*s",
                             STR_ARG(ev.items[0].insert));
                    g->item_before = ev.items[0].before;
                }
            }
            break;
        }
    }
}

static void world_poll(World *w) {
    if (w->project.lsp) lsp_poll(w->project.lsp);
    if (w->host) session_poll(w->host);
    for (int i = 0; i < GUESTS; i++) {
        if (!w->guest[i].s) continue;
        session_poll(w->guest[i].s);
        guest_events(w, &w->guest[i]);
    }
}

static bool everyone_online(World *w) {
    if (session_state(w->host) != SESSION_ONLINE) return false;
    for (int i = 0; i < GUESTS; i++)
        if (w->guest[i].s && session_state(w->guest[i].s) != SESSION_ONLINE) return false;
    return true;
}

// Every replica of every open file has the same history and the same text.
static bool converged(World *w) {
    if (!everyone_online(w)) return false;
    for (int f = 0; f < FILES; f++)
        for (int i = 0; i < GUESTS; i++) {
            Buffer *b = w->guest[i].buf[f];
            if (!b || !session_buffer_attached(w->guest[i].s, b)) continue;
            if (!version_eq(buf_version(b), buf_version(w->project.buf[f]))) return false;
        }
    return true;
}

#define WAIT_FOR(w, cond)                                                                          \
    do {                                                                                           \
        for (int tries_ = 0; tries_ < 8000 && !(cond); tries_++) {                                 \
            world_poll(w);                                                                         \
            os_sleep_ms(1);                                                                        \
        }                                                                                          \
        CHECK(cond);                                                                               \
    } while (0)

static void check_same_texts(World *w) {
    WAIT_FOR(w, converged(w));
    for (int f = 0; f < FILES; f++)
        for (int i = 0; i < GUESTS; i++) {
            Buffer *b = w->guest[i].buf[f];
            if (!b || !session_buffer_attached(w->guest[i].s, b)) continue;
            CHECK(rope_eq(buf_text(b), buf_text(w->project.buf[f])));
            CHECK_EQ(buf_deferred_count(b), 0);
            buf_check(b);
        }
    for (int f = 0; f < FILES; f++) CHECK_EQ(buf_deferred_count(w->project.buf[f]), 0);
}

static Session *start_guest(World *w, const char *name, const Invitation *inv,
                            const char *password) {
    Session *s =
        session_new(&(SessionConfig){.invitation = *inv, .name = name, .password = password});
    session_debug_fast_retry(s);
    return s;
}

static void world_start(World *w, const char *password, bool guests_read_only) {
    memset(w, 0, sizeof *w);
    int fd = socket_listen("127.0.0.1", 0, &w->port);
    CHECK(fd >= 0 && w->port);
    w->relay = relay_new(fd, &(RelayConfig){.password = password});
    relay_start(w->relay);
    project_init(&w->project);
    snprintf(w->inv.host, sizeof w->inv.host, "127.0.0.1");
    w->inv.port = w->port;
    os_random(w->inv.room, sizeof w->inv.room);
    os_random(w->inv.secret, sizeof w->inv.secret);
    w->host = session_new(&(SessionConfig){.host = true,
                                           .invitation = w->inv,
                                           .name = "host",
                                           .password = password,
                                           .root = "/tmp",
                                           .guests_read_only = guests_read_only,
                                           .ops = {.user = &w->project,
                                                   .open = project_open,
                                                   .release = project_release,
                                                   .save = project_save,
                                                   .dirty = project_dirty,
                                                   .lsp = project_lsp}});
    session_debug_fast_retry(w->host);
    SessionFile files[FILES + 1] = {{S("src"), true}};
    for (int i = 0; i < FILES; i++)
        files[i + 1] = (SessionFile){str_from_cstr(w->project.path[i]), false};
    session_set_files(w->host, files, FILES + 1, false);
    WAIT_FOR(w, session_state(w->host) == SESSION_ONLINE);
}

static void world_stop(World *w) {
    for (int i = 0; i < GUESTS; i++) {
        Guest *g = &w->guest[i];
        if (!g->s) continue;
        for (int f = 0; f < FILES; f++)
            if (g->buf[f]) session_close(g->s, g->buf[f]);
        session_free(g->s);
        for (int f = 0; f < FILES; f++) buf_free(g->buf[f]);
    }
    session_free(w->host);
    relay_free(w->relay);
    project_free(&w->project);
}

static void random_edit(Rng *rng, Buffer *b) {
    static const char *words[] = {"a", "hello ", "\n", "日本", "🙂", "xyz"};
    u32 len = buf_len(b), start = len ? rng_below(rng, len + 1) : 0;
    u32 kind = rng_below(rng, 10);
    if (kind == 0)
        buf_undo(b);
    else if (kind == 1)
        buf_redo(b);
    else
        buf_edit(b, start, MIN(len, start + rng_below(rng, 5)),
                 str_from_cstr(words[rng_below(rng, ARRAY_LEN(words))]));
}

// A random edit by a random participant on a random file it has open.
static void random_step(World *w, Rng *rng) {
    u32 who = rng_below(rng, GUESTS + 1), f = rng_below(rng, FILES);
    Buffer *b = who == GUESTS ? w->project.buf[f] : w->guest[who].buf[f];
    if (b) random_edit(rng, b);
}

static void open_file(World *w, int guest, int file) {
    Guest *g = &w->guest[guest];
    u32 before = g->opened;
    g->open_request[file] = session_open(g->s, str_from_cstr(w->project.path[file]));
    WAIT_FOR(w, g->opened == before + 1);
}

TEST(session_shares_a_project_through_a_relay) {
    World w;
    world_start(&w, NULL, false);
    buf_edit(w.project.buf[0], 0, 0, S("// made before anyone joined\n"));
    // Participants are listed in the order they reached the host, and two guests started
    // together may get there in either order: grace joins once the host has ada.
    const Participant *people;
    w.guest[0].s = start_guest(&w, "ada", &w.inv, NULL);
    WAIT_FOR(&w, session_participants(w.host, &people) == 2);
    w.guest[1].s = start_guest(&w, "grace", &w.inv, NULL);
    WAIT_FOR(&w, everyone_online(&w));
    CHECK_EQ(relay_room_count(w.relay), 1);
    CHECK_EQ(relay_connection_count(w.relay), 3);

    // Replicas are the host's to give, and all different.
    u32 r0 = session_replica(w.guest[0].s), r1 = session_replica(w.guest[1].s);
    CHECK(r0 >= SESSION_FIRST_GUEST && r1 >= SESSION_FIRST_GUEST && r0 != r1);
    CHECK_EQ(session_replica(w.host), SESSION_HOST_REPLICA);

    // The file list.
    const SessionFile *files;
    bool truncated = true;
    WAIT_FOR(&w, session_files(w.guest[1].s, &files, &truncated) == FILES + 1);
    CHECK(!truncated && files[0].is_dir && str_eq(files[0].path, S("src")));
    CHECK_STR(files[2].path, S("src/b.txt"));

    // Who is there.
    WAIT_FOR(&w, session_participants(w.guest[0].s, &people) == 3);
    CHECK(people[0].host && !strcmp(people[0].name, "host") && people[0].online);
    u32 selves = 0;
    for (int i = 0; i < 3; i++) selves += people[i].self;
    CHECK_EQ(selves, 1);
    CHECK_EQ(session_participants(w.host, &people), 3);
    CHECK(people[0].self && !strcmp(people[1].name, "ada") && !strcmp(people[2].name, "grace"));

    // Opening: the base text and the history arrive, then operations.
    open_file(&w, 0, 0);
    open_file(&w, 1, 0);
    open_file(&w, 0, 1);
    open_file(&w, 1, 2);
    CHECK(rope_eq(buf_text(w.guest[0].buf[0]), buf_text(w.project.buf[0])));
    CHECK_EQ(buf_replica(w.guest[0].buf[0]), r0);
    CHECK_EQ(w.project.opens[0], 1); // one buffer on the host, however many guests
    // What is not in the list cannot be asked for.
    session_open(w.guest[0].s, S("../secret"));
    session_open(w.guest[0].s, S("/etc/passwd"));
    session_open(w.guest[0].s, S("nothing.txt"));
    session_open(w.guest[0].s, S("a.c"));
    WAIT_FOR(&w, w.guest[0].open_failed == 4);

    // Everybody types, undoes and redoes at once, on every open file.
    Rng rng = rng_seed(2026);
    for (int i = 0; i < 1500; i++) {
        random_step(&w, &rng);
        if (rng_below(&rng, 3) == 0) world_poll(&w);
    }
    check_same_texts(&w);
    CHECK(buf_len(w.project.buf[0]) > 0);

    // Where people are, and whom they follow.
    session_set_location(w.guest[0].s, S("a.c"), SESSION_HOST_REPLICA);
    session_set_location(w.host, S("src/b.txt"), 0);
    WAIT_FOR(&w, session_participants(w.guest[1].s, &people) == 3 &&
                     !strcmp(people[1].path, "a.c") && !strcmp(people[0].path, "src/b.txt"));
    CHECK_EQ(people[1].following, SESSION_HOST_REPLICA);

    // Saving happens on the host.
    CHECK(project_dirty(&w.project, S("a.c"), w.project.buf[0]));
    WAIT_FOR(&w, session_buffer_dirty(w.guest[1].s, w.guest[1].buf[0]));
    session_save(w.guest[0].s, w.guest[0].buf[0]);
    WAIT_FOR(&w, w.guest[0].saved_ok == 1);
    ArenaMark scratch = scratch_begin(NULL);
    CHECK_STR(str_from_cstr(w.project.disk[0]),
              rope_to_str(buf_text(w.guest[0].buf[0]), scratch.arena));
    scratch_end(scratch);
    WAIT_FOR(&w, !session_buffer_dirty(w.guest[1].s, w.guest[1].buf[0]));
    w.project.refuse_save = true;
    session_save(w.guest[0].s, w.guest[0].buf[1]);
    WAIT_FOR(&w, w.guest[0].saved_bad == 1);
    CHECK(!strcmp(w.guest[0].last_message, "the disk is full"));
    w.project.refuse_save = false;

    // The project's files change.
    SessionFile more[2] = {{S("a.c"), false}, {S("new.txt"), false}};
    u64 revision = session_files_revision(w.guest[0].s);
    session_set_files(w.host, more, 2, false);
    WAIT_FOR(&w, session_files_revision(w.guest[0].s) != revision);
    CHECK_EQ(session_files(w.guest[0].s, &files, NULL), 2);
    CHECK_STR(files[1].path, S("new.txt"));

    // A guest closes a file: the host lets go of it once nobody has it.
    session_close(w.guest[1].s, w.guest[1].buf[2]);
    buf_free(w.guest[1].buf[2]);
    w.guest[1].buf[2] = NULL;
    WAIT_FOR(&w, w.project.opens[2] == 0);
    CHECK_EQ(w.project.opens[0], 1);
    buf_edit(w.project.buf[2], 0, 0, S("the host alone\n")); // nobody listens: no harm
    world_poll(&w);
    world_stop(&w);
}

// Selections are not logged, so one lost with a connection never comes
// again: nothing may wait for it, and one that comes late is still taken.
TEST(buffer_edits_do_not_wait_for_selections) {
    Buffer *a = buf_new(1, S("ab")), *b = buf_new(2, S("ab"));
    Selection sel = {buf_anchor_at(a, 1, BIAS_LEFT), buf_anchor_at(a, 1, BIAS_LEFT), 0};
    buf_set_selections(a, &sel, 1); // lost
    CHECK_EQ(buf_apply(b, buf_edit(a, 1, 1, S("X"))), APPLY_OK);
    CHECK_EQ(buf_deferred_count(b), 0);
    Operation *late = op_clone(buf_set_selections(a, &sel, 1));
    CHECK_EQ(buf_apply(b, buf_edit(a, 0, 0, S("Y"))), APPLY_OK);
    CHECK_EQ(buf_apply(b, late), APPLY_OK); // overtaken by an edit of its author
    CHECK_EQ(buf_apply(b, late), APPLY_DUPLICATE);
    u32 n = 0;
    buf_selections(b, 1, &n);
    CHECK_EQ(n, 1);
    CHECK(rope_eq(buf_text(a), buf_text(b)));
    op_free(late);
    buf_free(a);
    buf_free(b);
}

TEST(session_resyncs_after_a_disconnection) {
    World w;
    world_start(&w, "a password for the relay", false);
    w.guest[0].s = start_guest(&w, "ada", &w.inv, "a password for the relay");
    w.guest[1].s = start_guest(&w, "grace", &w.inv, "a password for the relay");
    WAIT_FOR(&w, everyone_online(&w));
    open_file(&w, 0, 0);
    open_file(&w, 1, 0);
    open_file(&w, 1, 1);
    u32 r0 = session_replica(w.guest[0].s), r1 = session_replica(w.guest[1].s);
    Rng rng = rng_seed(77);
    for (int round = 0; round < 6; round++) {
        for (int i = 0; i < 150; i++) {
            random_step(&w, &rng);
            if (rng_below(&rng, 3) == 0) world_poll(&w);
        }
        // The line goes: everybody's (even rounds), or one guest's own.
        if (round % 2 == 0)
            relay_drop_all(w.relay);
        else
            session_debug_drop(w.guest[round % GUESTS].s);
        // Cut off, each keeps editing its own copy.
        for (int i = 0; i < 120; i++) random_step(&w, &rng);
        if (round % 2 == 0) {
            WAIT_FOR(&w, session_state(w.guest[0].s) != SESSION_ONLINE &&
                             session_state(w.guest[1].s) != SESSION_ONLINE);
            CHECK(session_state(w.guest[0].s) == SESSION_OFFLINE);
            // A save asked for while away is refused, not lost.
            u32 bad = w.guest[0].saved_bad;
            session_save(w.guest[0].s, w.guest[0].buf[0]);
            world_poll(&w);
            CHECK_EQ(w.guest[0].saved_bad, bad + 1);
        }
        for (int i = 0; i < 120; i++) {
            random_step(&w, &rng);
            if (rng_below(&rng, 4) == 0) world_poll(&w);
        }
        check_same_texts(&w);
    }
    // The same people came back, not new ones.
    CHECK_EQ(session_replica(w.guest[0].s), r0);
    CHECK_EQ(session_replica(w.guest[1].s), r1);
    const Participant *people;
    CHECK_EQ(session_participants(w.host, &people), 3);
    CHECK_EQ(w.guest[0].gone + w.guest[1].gone, 0);
    CHECK_EQ(relay_room_count(w.relay), 1);

    // A file closed while away is let go by the host afterwards.
    session_debug_drop(w.guest[1].s);
    session_close(w.guest[1].s, w.guest[1].buf[1]);
    buf_free(w.guest[1].buf[1]);
    w.guest[1].buf[1] = NULL;
    WAIT_FOR(&w, w.project.opens[1] == 0);
    check_same_texts(&w);

    // The host's own line fails for good: the guests' buffers stay, cut off.
    session_free(w.host);
    w.host = NULL;
    for (int i = 0; i < 300; i++) {
        world_poll(&w);
        os_sleep_ms(1);
    }
    CHECK(session_state(w.guest[0].s) == SESSION_OFFLINE);
    CHECK(buf_edit(w.guest[0].buf[0], 0, 0, S("alone ")) != NULL);
    world_stop(&w);
}

TEST(session_permissions) {
    World w;
    world_start(&w, NULL, true);
    w.guest[0].s = start_guest(&w, "ada", &w.inv, NULL);
    w.guest[1].s = start_guest(&w, "grace", &w.inv, NULL);
    WAIT_FOR(&w, everyone_online(&w));
    WAIT_FOR(&w, session_read_only(w.guest[0].s) && session_read_only(w.guest[1].s));
    open_file(&w, 0, 0);
    open_file(&w, 1, 0);
    // A guest that may only watch: its buffer refuses, and it cannot save.
    u32 len = buf_len(w.guest[0].buf[0]);
    CHECK(buf_edit(w.guest[0].buf[0], 0, 0, S("nope")) == NULL);
    CHECK_EQ(buf_len(w.guest[0].buf[0]), len);
    session_save(w.guest[0].s, w.guest[0].buf[0]);
    WAIT_FOR(&w, w.guest[0].saved_bad == 1);
    CHECK_EQ(w.project.saves, 0);
    // It still sees what the host types, and its cursor is seen.
    buf_edit(w.project.buf[0], 0, 0, S("host "));
    Selection sel = {buf_anchor_at(w.guest[0].buf[0], 2, BIAS_LEFT),
                     buf_anchor_at(w.guest[0].buf[0], 4, BIAS_LEFT), 0};
    buf_set_selections(w.guest[0].buf[0], &sel, 1);
    u32 r0 = session_replica(w.guest[0].s), count = 0;
    WAIT_FOR(&w, (buf_selections(w.project.buf[0], r0, &count), count == 1));
    WAIT_FOR(&w, (buf_selections(w.guest[1].buf[0], r0, &count), count == 1));
    check_same_texts(&w);

    // The host lets one of them write, while connected.
    session_set_read_only(w.host, r0, false);
    WAIT_FOR(&w, !session_read_only(w.guest[0].s));
    CHECK(session_read_only(w.guest[1].s));
    CHECK(buf_edit(w.guest[0].buf[0], 0, 0, S("ada ")) != NULL);
    check_same_texts(&w);
    ArenaMark scratch = scratch_begin(NULL);
    CHECK(str_starts_with(rope_to_str(buf_text(w.project.buf[0]), scratch.arena), S("ada host ")));
    scratch_end(scratch);
    // And takes it back.
    session_set_read_only(w.host, r0, true);
    WAIT_FOR(&w, session_read_only(w.guest[0].s));
    CHECK(buf_edit(w.guest[0].buf[0], 0, 0, S("nope")) == NULL);
    const Participant *people;
    session_participants(w.host, &people);
    CHECK(people[1].read_only && people[2].read_only && !people[0].read_only);
    world_stop(&w);
}

static void w32(ByteBuf *b, u32 v) {
    for (int i = 0; i < 4; i++) array_push(b, (u8)(v >> (8 * i)));
}

// What a guest that ignores its own buffer's refusal would send.
TEST(session_host_drops_what_a_guest_may_not_send) {
    FakeProject project;
    project_init(&project);
    SessionConfig config = {.host = true,
                            .name = "host",
                            .guests_read_only = false,
                            .ops = {.user = &project,
                                    .open = project_open,
                                    .release = project_release,
                                    .save = project_save}};
    Session *host = session_debug_new(&config);
    SessionFile files[1] = {{S("a.c"), false}};
    session_set_files(host, files, 1, false);
    ByteBuf m = {0};
    // Opens a.c as the guest the debug session comes with (replica 16, buffer 1).
    array_push(&m, 7);
    w32(&m, 1);
    w32(&m, 0);
    w32(&m, 3);
    array_append(&m, (const u8 *)"a.c", 3);
    session_debug_message(host, m.items, m.len);
    CHECK_EQ(project.opens[0], 1);

    Buffer *mine = buf_new(SESSION_FIRST_GUEST, buf_base_text(project.buf[0]));
    Buffer *watcher = buf_new(SESSION_FIRST_GUEST, buf_base_text(project.buf[0]));
    Buffer *other = buf_new(SESSION_FIRST_GUEST + 1, buf_base_text(project.buf[0]));
    u32 len = buf_len(project.buf[0]);
    for (int pass = 0; pass < 3; pass++) {
        // 0: an edit signed by another replica; 1: read-only; 2: allowed.
        const Operation *op = buf_edit(pass == 0   ? other
                                       : pass == 1 ? watcher
                                                   : mine,
                                       0, 0, S("x"));
        if (pass == 1) session_set_read_only(host, SESSION_FIRST_GUEST, true);
        if (pass == 2) session_set_read_only(host, SESSION_FIRST_GUEST, false);
        array_clear(&m);
        array_push(&m, 10);
        w32(&m, 1);
        usize at = m.len;
        w32(&m, 0);
        op_encode(op, &m);
        u32 n = (u32)(m.len - at - 4);
        memcpy(m.items + at, &(u8[4]){(u8)n, (u8)(n >> 8), (u8)(n >> 16), (u8)(n >> 24)}, 4);
        session_debug_message(host, m.items, m.len);
        CHECK_EQ(buf_len(project.buf[0]), pass == 2 ? len + 1 : len);
    }
    array_free(&m);
    buf_free(mine);
    buf_free(watcher);
    buf_free(other);
    session_free(host);
    project_free(&project);
}

TEST(session_refuses_the_wrong_secret_and_password) {
    World w;
    world_start(&w, "right", false);
    // The right room, the wrong secret: the handshake with the host fails.
    Invitation bad = w.inv;
    bad.secret[0] ^= 1;
    w.guest[0].s = start_guest(&w, "eve", &bad, "right");
    WAIT_FOR(&w, session_state(w.guest[0].s) == SESSION_ENDED);
    CHECK(strstr(session_error(w.guest[0].s), "secret") != NULL);
    // The wrong password: the relay does not even say whether the room exists.
    w.guest[1].s = start_guest(&w, "mallory", &w.inv, "wrong");
    WAIT_FOR(&w, session_state(w.guest[1].s) == SESSION_ENDED);
    CHECK(strstr(session_error(w.guest[1].s), "password") != NULL);
    const Participant *people;
    CHECK_EQ(session_participants(w.host, &people), 1); // nobody got in
    session_free(w.guest[0].s);
    session_free(w.guest[1].s);
    // A room nobody hosts.
    Invitation nowhere = w.inv;
    nowhere.room[0] ^= 1;
    w.guest[0].s = start_guest(&w, "late", &nowhere, "right");
    w.guest[1].s = NULL;
    WAIT_FOR(&w, session_state(w.guest[0].s) == SESSION_ENDED);
    // A second host cannot take the room of the first.
    Session *thief = session_new(
        &(SessionConfig){.host = true, .invitation = bad, .name = "thief", .password = "right"});
    for (int i = 0; i < 4000 && session_state(thief) != SESSION_ENDED; i++) {
        session_poll(thief);
        world_poll(&w);
        os_sleep_ms(1);
    }
    CHECK(session_state(thief) == SESSION_ENDED);
    CHECK(session_state(w.host) == SESSION_ONLINE);
    session_free(thief);
    world_stop(&w);
}

// --- language servers through the host ------------------------------------------------

static void lsp_message(void *user, Str text) {
    UNUSED(user);
    UNUSED(text);
}

TEST(session_language_server_through_the_host) {
    World w;
    world_start(&w, NULL, false);
    Arena *arena = arena_new(0);
    ThreadPool *pool = pool_new(1);
    FakeProject *p = &w.project;
    p->lsp = lsp_new((LspHost){.user = p, .message = lsp_message}, "/tmp", NULL, pool);
    Str config = str_fmt(arena, "{\"c\":{\"command\":[\"%s\",\"--utf8\"]}}", WYE_FAKE_LSP);
    CHECK(lsp_configure(p->lsp, json_parse(arena, config, NULL)));
    buf_edit(p->buf[0], buf_len(p->buf[0]), buf_len(p->buf[0]), S("int x = BAD;\n"));
    p->doc[0] = lsp_doc_open(p->lsp, S("c"), "/tmp/a.c", p->buf[0]);
    CHECK(p->doc[0] != NULL);
    w.guest[0].s = start_guest(&w, "ada", &w.inv, NULL);
    WAIT_FOR(&w, everyone_online(&w));
    WAIT_FOR(&w, lsp_doc_ready(p->doc[0]));
    open_file(&w, 0, 0);
    Guest *g = &w.guest[0];
    Buffer *b = g->buf[0];

    // Problems found on the host show up at the guest, where its text has them.
    const SessionDiagnostic *d;
    WAIT_FOR(&w, session_diagnostics(g->s, b, &d) == 1);
    ArenaMark scratch = scratch_begin(NULL);
    Str text = rope_to_str(buf_text(b), scratch.arena);
    u32 bad = (u32)str_find(text, S("BAD"));
    CHECK_EQ(buf_anchor_offset(b, d[0].start), bad);
    CHECK_EQ(buf_anchor_offset(b, d[0].end), bad + 3);
    CHECK_EQ(d[0].severity, LSP_ERROR);
    // They move with the text the guest types before the host hears of it.
    buf_edit(b, 0, 0, S("// top\n"));
    CHECK_EQ(buf_anchor_offset(b, d[0].start), bad + 7);
    check_same_texts(&w);
    scratch_end(scratch);

    // Hover: the fake server answers with the word under the cursor.
    u32 alpha = 7 + 4; // "// top\nint alpha"
    CHECK(session_lsp_request(g->s, b, SLSP_HOVER, alpha + 2, 0) != 0);
    WAIT_FOR(&w, g->lsp_replies == 1);
    CHECK(!strcmp(g->hover, "word alpha"));
    // Definition: every "alpha" of the file, as a path of the project.
    CHECK(session_lsp_request(g->s, b, SLSP_DEFINITION, alpha + 1, 0) != 0);
    WAIT_FOR(&w, g->lsp_replies == 2);
    CHECK_EQ(g->locations, 2);
    CHECK(g->location.in_project && !strcmp(g->location_path, "a.c"));
    CHECK_EQ(g->location.pos.row, 1);
    CHECK_EQ(g->location.pos.col, 4);
    // Completion, after typing two letters at the end.
    u32 end = buf_len(b);
    buf_edit(b, end, end, S("co"));
    CHECK(session_lsp_request(g->s, b, SLSP_COMPLETION, end + 2, 'o') != 0);
    WAIT_FOR(&w, g->lsp_replies == 3);
    CHECK_EQ(g->items, 3);
    CHECK(!strcmp(g->item_insert, "compute(${1:int a}, ${2:int b})$0"));
    CHECK_EQ(g->item_before, 2); // the two letters are replaced
    // A file no server follows answers at once, with nothing.
    open_file(&w, 0, 1);
    CHECK(session_lsp_request(g->s, g->buf[1], SLSP_HOVER, 0, 0) != 0);
    WAIT_FOR(&w, g->lsp_replies == 4);

    // The host fixes the problem: the mark goes away at the guest.
    scratch = scratch_begin(NULL);
    text = rope_to_str(buf_text(p->buf[0]), scratch.arena);
    bad = (u32)str_find(text, S("BAD"));
    buf_edit(p->buf[0], bad, bad + 3, S("1"));
    scratch_end(scratch);
    WAIT_FOR(&w, session_diagnostics(g->s, b, &d) == 0);
    check_same_texts(&w);

    lsp_doc_close(p->doc[0]);
    p->doc[0] = NULL;
    world_stop(&w);
    lsp_free(p->lsp);
    pool_free(pool);
    arena_free(arena);
}
