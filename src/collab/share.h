// collab/share: one buffer shared between two Wye processes on the same
// machine, over a Unix socket. No server, no encryption, no reconnection:
// it exercises the CRDT between real processes, without a network.
#ifndef WYE_SHARE_H
#define WYE_SHARE_H

#include "base/base.h"
#include "base/str.h"
#include "text/buffer.h"

typedef struct Share Share;

typedef enum ShareState {
    SHARE_WAITING,   // host: nobody joined yet; guest: the text is still arriving
    SHARE_CONNECTED, // operations flow both ways
    SHARE_CLOSED,    // the other side left or sent something invalid
} ShareState;

// Offers buf at socket_path (only this user can connect). `name` tells the
// guest what it is looking at. A guest that leaves can be followed by another.
// `wake` is called from another thread when there is something to poll.
// NULL on failure (see errno).
Share *share_host(const char *socket_path, Buffer *buf, Str name, void (*wake)(void *), void *user);
Share *share_join(const char *socket_path, void (*wake)(void *), void *user);
// Accepts, receives and applies what has arrived. Call from the main thread.
ShareState share_poll(Share *share);
// The shared buffer. A guest's exists from the first SHARE_CONNECTED on; the
// caller owns it, and must free the share before it.
Buffer *share_buffer(const Share *share);
// Messages received so far: redraw when it changes.
u64 share_received(const Share *share);
Str share_name(const Share *share);
void share_free(Share *share);

#endif
