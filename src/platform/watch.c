#include "platform/watch.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__
#include <CoreServices/CoreServices.h>

struct Watcher {
    FSEventStreamRef stream;
    dispatch_queue_t queue;
    WatchChanged *changed;
    void *user;
    char root[PATH_MAX]; // as FSEvents spells it: symbolic links resolved
    size_t root_len;
};

// Events that say a whole subtree may have changed, or that some were lost.
#define WHOLE_TREE                                                                                 \
    (kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagUserDropped |                 \
     kFSEventStreamEventFlagKernelDropped | kFSEventStreamEventFlagRootChanged |                   \
     kFSEventStreamEventFlagMount | kFSEventStreamEventFlagUnmount)

static void on_events(ConstFSEventStreamRef stream, void *info, size_t count, void *paths,
                      const FSEventStreamEventFlags *flags, const FSEventStreamEventId *ids) {
    (void)stream, (void)ids;
    Watcher *w = info;
    char **abs = paths;
    const char **rel = malloc(MAX(count, 1) * sizeof *rel);
    ASSERT(rel);
    u32 n = 0;
    for (size_t i = 0; i < count; i++) {
        const char *p = abs[i];
        // A path outside root, as a different spelling of it would be, is
        // reported as "anything may have changed" rather than guessed at.
        if ((flags[i] & WHOLE_TREE) || strncmp(p, w->root, w->root_len) != 0 ||
            (w->root_len > 1 && p[w->root_len] != '/' && p[w->root_len] != 0)) {
            n = 0;
            break;
        }
        p += w->root_len;
        while (*p == '/') p++;
        rel[n++] = p;
    }
    w->changed(w->user, n ? rel : NULL, n);
    free(rel);
}

Watcher *watch_start(const char *root, WatchChanged *changed, void *user) {
    Watcher *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->changed = changed;
    w->user = user;
    if (!realpath(root, w->root)) snprintf(w->root, sizeof w->root, "%s", root);
    w->root_len = strlen(w->root);
    while (w->root_len > 1 && w->root[w->root_len - 1] == '/') w->root[--w->root_len] = 0;
    CFStringRef path = CFStringCreateWithCString(NULL, root, kCFStringEncodingUTF8);
    if (!path) {
        free(w);
        return NULL;
    }
    CFArrayRef paths = CFArrayCreate(NULL, (const void **)&path, 1, &kCFTypeArrayCallBacks);
    FSEventStreamContext ctx = {0, w, NULL, NULL, NULL};
    // 0.3 s of latency coalesces the burst of events a build or a checkout makes.
    // File events name the file that changed rather than its folder, so a
    // .DS_Store written next to the sources can be told from the sources.
    w->stream =
        FSEventStreamCreate(NULL, on_events, &ctx, paths, kFSEventStreamEventIdSinceNow, 0.3,
                            kFSEventStreamCreateFlagNoDefer | kFSEventStreamCreateFlagFileEvents);
    CFRelease(paths);
    CFRelease(path);
    if (!w->stream) {
        free(w);
        return NULL;
    }
    w->queue = dispatch_queue_create("wye.watch", DISPATCH_QUEUE_SERIAL);
    FSEventStreamSetDispatchQueue(w->stream, w->queue);
    FSEventStreamStart(w->stream);
    return w;
}

void watch_stop(Watcher *w) {
    if (!w) return;
    FSEventStreamStop(w->stream);
    FSEventStreamInvalidate(w->stream);
    FSEventStreamRelease(w->stream);
    // Let a callback that is already running finish before freeing.
    dispatch_sync(w->queue, ^{
                  });
    dispatch_release(w->queue);
    free(w);
}

#else
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

struct Watcher {
    pthread_t thread;
    atomic_bool stop;
    WatchChanged *changed;
    void *user;
};

static void *poll_main(void *arg) {
    Watcher *w = arg;
    int ticks = 0;
    while (!atomic_load(&w->stop)) {
        struct timespec ts = {0, 100 * 1000000L};
        nanosleep(&ts, NULL);
        if (++ticks >= 30) { // every three seconds
            ticks = 0;
            w->changed(w->user, NULL, 0);
        }
    }
    return NULL;
}

Watcher *watch_start(const char *root, WatchChanged *changed, void *user) {
    (void)root;
    Watcher *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->changed = changed;
    w->user = user;
    if (pthread_create(&w->thread, NULL, poll_main, w) != 0) {
        free(w);
        return NULL;
    }
    return w;
}

void watch_stop(Watcher *w) {
    if (!w) return;
    atomic_store(&w->stop, true);
    pthread_join(w->thread, NULL);
    free(w);
}
#endif
