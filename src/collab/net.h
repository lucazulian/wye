// collab/net: the encrypted connection between Wye instances (phase 11). Headless.
//
// Three layers, each usable by itself:
//
//   frames   what travels on a TCP connection to a relay: u32 length, u8 type,
//            payload. The relay reads these and nothing inside RL_DATA.
//   NetSecure  the end-to-end channel between a host and one guest, carried
//            as the payload of RL_DATA frames: a handshake with ephemeral
//            X25519 keys authenticated by the room's secret, then AEAD records.
//            A state machine over bytes, with no socket in it.
//   NetLink  a connection to a relay as the host of a room or as a guest.
//
// The construction is described in docs/phase-11-collaboration.md. It is
// written by hand and has not been audited.
#ifndef WYE_NET_H
#define WYE_NET_H

#include "base/array.h"
#include "base/base.h"
#include "base/str.h"

// --- frames -------------------------------------------------------------------

#define NET_MAX_FRAME (KB(64) + 64) // type and payload
#define NET_ROOM_LEN 16
#define NET_SECRET_LEN 32
#define NET_RELAY_MAGIC 0x31525957u // "WYR1"

typedef enum RelayType {
    RL_HELLO = 1, // to the relay: u32 magic, u8 role, room[16], claim[32]
    RL_CHALLENGE, // from the relay: nonce[32]
    RL_AUTH,      // to the relay: mac[32]
    RL_READY,     // from the relay: u32 connection id (0 for the host)
    RL_ERROR,     // from the relay: u8 RelayError, then it hangs up
    RL_JOINED,    // to the host: u32 connection id of a guest
    RL_LEFT,      // to the host: u32 connection id
    RL_DATA,      // guest <-> relay: opaque bytes for or from the host
    RL_HOST_DATA, // host <-> relay: u32 connection id, opaque bytes
    RL_KICK,      // from the host: u32 connection id to hang up on
    RL_PING,      // either way; answered with RL_PONG
    RL_PONG,
    RL_TYPE_COUNT
} RelayType;

typedef enum RelayRole { ROLE_HOST = 1, ROLE_GUEST = 2 } RelayRole;

typedef enum RelayError {
    RELAY_OK,
    RELAY_BAD_PASSWORD,
    RELAY_NO_ROOM,    // a guest asked for a room that has no host now
    RELAY_ROOM_TAKEN, // a host asked for a room that belongs to another
    RELAY_FULL,
    RELAY_PROTOCOL,
    // Only on the client's side:
    RELAY_UNREACHABLE,
    RELAY_LOST,
} RelayError;
const char *relay_error_text(RelayError e);

typedef struct RelayMsg {
    RelayType type;
    RelayRole role;        // RL_HELLO
    u8 room[NET_ROOM_LEN]; // RL_HELLO
    u8 bytes[32];          // claim, nonce or mac
    u32 conn;              // RL_READY, RL_JOINED, RL_LEFT, RL_HOST_DATA, RL_KICK
    RelayError error;      // RL_ERROR
    const u8 *data;        // RL_DATA, RL_HOST_DATA: points into the input
    usize len;
} RelayMsg;

// Reads one frame from the start of data. 1: *msg and *used are set; 0: more
// bytes are needed; -1: malformed, hang up.
int relay_decode(const u8 *data, usize len, RelayMsg *msg, usize *used);
void relay_encode(const RelayMsg *msg, ByteBuf *out);
// What a client must send as RL_AUTH: HMAC over the challenge and its own
// RL_HELLO, keyed by the password (which may be empty).
void relay_auth_mac(u8 mac[32], Str password, const u8 nonce[32], const RelayMsg *hello);

// --- the end-to-end channel ----------------------------------------------------

#define SECURE_RECORD_MAX KB(32)  // plaintext of one record
#define SECURE_MESSAGE_MAX MB(96) // a message reassembled from records

typedef struct NetSecure {
    bool host, ready, failed;
    int step;
    u8 secret[NET_SECRET_LEN];
    u8 eph_secret[32], eph_public[32];
    u8 transcript[32]; // hash of both hellos
    u8 confirm[32];    // what the other side must send to prove it has the keys
    u8 send_key[32], recv_key[32];
    u64 send_count, recv_count;
    ByteBuf in;      // bytes not consumed yet
    ByteBuf partial; // a message whose last record has not arrived
    ByteBuf inbox;   // complete messages: u32 length, bytes
    usize inbox_pos;
} NetSecure;

void secure_init(NetSecure *s, bool host, const u8 secret[NET_SECRET_LEN]);
void secure_free(NetSecure *s);
// The guest speaks first: appends its hello to out.
void secure_start(NetSecure *s, ByteBuf *out);
// Takes bytes from the other side. Handshake replies are appended to out.
// False when the other side is not who it should be, or the stream was
// tampered with, replayed, reordered or cut: the connection must be closed.
bool secure_receive(NetSecure *s, const u8 *data, usize len, ByteBuf *out);
// The next whole message, valid until the next call of secure_receive.
bool secure_next(NetSecure *s, const u8 **msg, usize *len);
// Seals a message (only once ready) and appends the records to out.
void secure_send(NetSecure *s, const u8 *msg, usize len, ByteBuf *out);

// --- invitations -----------------------------------------------------------------

typedef struct Invitation {
    char host[256];
    u16 port;
    u8 room[NET_ROOM_LEN];
    u8 secret[NET_SECRET_LEN];
} Invitation;

#define INVITATION_MAX 400
// "wye://host:port/<room in hex>#<secret in hex>"
void invitation_format(const Invitation *inv, char *out, usize cap);
bool invitation_parse(Str text, Invitation *out);
// What the host shows the relay to take its room back after a disconnection:
// derived from the secret, and useless for reading the session.
void invitation_claim(const Invitation *inv, u8 claim[32]);

// --- a connection to a relay -----------------------------------------------------

typedef struct NetLink NetLink;

typedef struct NetLinkConfig {
    const char *host;
    u16 port;
    RelayRole role;
    u8 room[NET_ROOM_LEN];
    u8 claim[32];         // hosts only
    const char *password; // of the relay; NULL for none
    void (*wake)(void *user);
    void *user;
    // Talk to the relay over these descriptors instead of connecting to host and port: a
    // wye-host at the far end of ssh, whose stdin and stdout lead to the relay. Taken over.
    bool use_fds;
    int read_fd, write_fd;
} NetLinkConfig;

typedef enum LinkEventKind {
    LINK_NONE,
    LINK_OPEN,   // the relay accepted us
    LINK_JOINED, // host: a guest connected (conn)
    LINK_LEFT,   // host: a guest went away (conn)
    LINK_DATA,   // bytes from conn (host) or from the host (guest)
    LINK_CLOSED, // over: see error
} LinkEventKind;

typedef struct LinkEvent {
    LinkEventKind kind;
    u32 conn;
    const u8 *data; // valid until the next link_poll
    usize len;
    RelayError error;
} LinkEvent;

// Starts connecting; never blocks. NULL only for an address that cannot be one.
NetLink *link_open(const NetLinkConfig *config);
// The next thing that happened; false when there is nothing new. After
// LINK_CLOSED nothing more comes.
bool link_poll(NetLink *link, LinkEvent *ev);
// conn is ignored for guests. The bytes are cut into frames as needed.
void link_send(NetLink *link, u32 conn, const u8 *data, usize len);
void link_kick(NetLink *link, u32 conn);
// Sends what is queued (waiting up to flush_ms) and hangs up.
void link_close(NetLink *link, u32 flush_ms);

#endif
