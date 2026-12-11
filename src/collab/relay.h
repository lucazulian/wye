// collab/relay: the server that lets a host and its guests find each other.
//
// It checks an optional password, keeps rooms, and forwards the bytes of
// RL_DATA frames between a room's host and its guests. Those bytes are sealed
// between the two ends (collab/net.h): the relay cannot read or change them,
// and it never learns a room's secret. One thread, one poll loop.
#ifndef WYE_RELAY_H
#define WYE_RELAY_H

#include "base/base.h"

typedef struct Relay Relay;

typedef struct RelayConfig {
    const char *password; // NULL or "": anybody may use the relay
    u32 max_rooms;        // 0: 256
    u32 max_guests;       // per room; 0: 32
    u32 max_connections;  // 0: 1024
    u32 room_idle_ms;     // a room without its host is forgotten after this; 0: 10 minutes
    u32 silence_ms;       // a connection that says nothing for this long is closed; 0: 60 s
    usize queue_bytes;    // per connection, before its senders are made to wait; 0: 4 MB
} RelayConfig;

// Takes over a listening socket (platform/socket.h).
Relay *relay_new(int listen_fd, const RelayConfig *config);
void relay_free(Relay *relay);
// One round: waits up to timeout_ms for something to do, and does it.
void relay_step(Relay *relay, int timeout_ms);

// The same on a thread of its own, until relay_free.
void relay_start(Relay *relay);

// Serves a connection that did not come through the listening socket: one end of a socketpair
// whose other end is a transport's stdin and stdout (ssh, docker exec). Only before relay_start.
void relay_adopt(Relay *relay, int fd);

// From any thread. Hangs up on everybody at the next round; rooms are kept,
// so hosts and guests can come back. The test hook for a lost connection.
void relay_drop_all(Relay *relay);
u32 relay_room_count(const Relay *relay);
u32 relay_connection_count(const Relay *relay);

#endif
