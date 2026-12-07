// platform/watch: notice changes under a folder.
#ifndef WYE_WATCH_H
#define WYE_WATCH_H

#include "base/base.h"

typedef struct Watcher Watcher;

// Calls `changed` (on another thread) shortly after something changes below
// root. Bursts are coalesced. On macOS this uses FSEvents; elsewhere it falls
// back to calling `changed` every few seconds, so the receiver must be cheap
// when nothing actually changed.
Watcher *watch_start(const char *root, void (*changed)(void *user), void *user);
void watch_stop(Watcher *watcher);

#endif
