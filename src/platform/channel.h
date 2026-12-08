// platform/channel: a byte stream (pipe pair or socket) served by its own
// thread, so the main thread never blocks on the other side.
#ifndef WYE_CHANNEL_H
#define WYE_CHANNEL_H

#include "base/array.h"
#include "base/base.h"

typedef struct Channel Channel;

// Takes ownership of the descriptors (they may be the same one). `wake` is
// called from the channel's thread when bytes arrive or the stream ends.
Channel *channel_open(int read_fd, int write_fd, void (*wake)(void *user), void *user);
// Stops reading while this much has not been received yet (64 MB otherwise).
void channel_set_limit(Channel *ch, usize bytes);
// Queues bytes to be written. Never blocks; ignored once the stream has ended.
void channel_send(Channel *ch, const void *data, usize len);
// Appends the bytes received so far to out. False once the other side has
// closed the stream and everything it sent has been handed over.
bool channel_receive(Channel *ch, ByteBuf *out);
// Waits up to timeout_ms for what was queued to be written, then closes.
void channel_close(Channel *ch, u32 timeout_ms);

#endif
