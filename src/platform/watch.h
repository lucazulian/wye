// platform/watch: notice changes under a folder.
#ifndef WYE_WATCH_H
#define WYE_WATCH_H

#include "base/base.h"

typedef struct Watcher Watcher;

// Calls `changed` (on another thread) shortly after something changes below
// root, with the paths that changed, relative to root and '/' separated; ""
// is root itself. count 0 means that anything below root may have changed.
// The paths are only valid during the call. Bursts are coalesced. On macOS
// this uses FSEvents; elsewhere it falls back to calling `changed` with no
// paths every few seconds, so the receiver must be cheap when nothing
// actually changed.
typedef void WatchChanged(void *user, const char *const *paths, u32 count);
Watcher *watch_start(const char *root, WatchChanged *changed, void *user);
void watch_stop(Watcher *watcher);

#endif
