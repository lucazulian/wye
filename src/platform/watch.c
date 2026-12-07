#include "platform/watch.h"

#include <stdlib.h>

#ifdef __APPLE__
#include <CoreServices/CoreServices.h>

struct Watcher {
    FSEventStreamRef stream;
    dispatch_queue_t queue;
    void (*changed)(void *user);
    void *user;
};

static void on_events(ConstFSEventStreamRef stream, void *info, size_t count, void *paths,
                      const FSEventStreamEventFlags *flags, const FSEventStreamEventId *ids) {
    (void)stream, (void)count, (void)paths, (void)flags, (void)ids;
    Watcher *w = info;
    w->changed(w->user);
}

Watcher *watch_start(const char *root, void (*changed)(void *user), void *user) {
    Watcher *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->changed = changed;
    w->user = user;
    CFStringRef path = CFStringCreateWithCString(NULL, root, kCFStringEncodingUTF8);
    if (!path) {
        free(w);
        return NULL;
    }
    CFArrayRef paths = CFArrayCreate(NULL, (const void **)&path, 1, &kCFTypeArrayCallBacks);
    FSEventStreamContext ctx = {0, w, NULL, NULL, NULL};
    // 0.3 s of latency coalesces the burst of events a build or a checkout makes.
    w->stream = FSEventStreamCreate(NULL, on_events, &ctx, paths, kFSEventStreamEventIdSinceNow,
                                    0.3, kFSEventStreamCreateFlagNoDefer);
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
    void (*changed)(void *user);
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
            w->changed(w->user);
        }
    }
    return NULL;
}

Watcher *watch_start(const char *root, void (*changed)(void *user), void *user) {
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
