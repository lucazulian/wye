#include "record/writer.h"
#include "base/arena.h"
#include "platform/record.h"
#include "record/ffmpeg.h"
#include "record/record.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Frames waiting to be encoded, at most: one is the last frame, kept to end the video with.
#define POOL 4

enum { ITEM_FRAME, ITEM_AUDIO, ITEM_END };

typedef struct Item {
    struct Item *next;
    int kind;
    u8 *frame;
    i16 *samples;
    usize n;
    u64 t; // a frame's time, the first sample's index, or the end
} Item;

struct RecordWriter {
    pthread_t thread;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    Item *head, *tail; // under mu
    u8 *pool[POOL];
    bool busy[POOL]; // under mu: queued, being encoded, or the last frame
    u8 *last;        // the writer thread's
    u64 last_pts;
    usize frame_bytes;
    u64 period; // between two frames at the highest rate
    PlatformVideo *system;
    Ffmpeg *ffmpeg;
    bool ended; // record_writer_finish was called (main thread)
    atomic_bool done, failed;
    char error[256]; // written before `failed` is set
    atomic_ullong dropped;
    void (*wake)(void *user);
    void *user;
};

const char *record_backend_name(RecordBackend backend, const char *ffmpeg, char *error, usize cap) {
    if (backend == RECORD_BACKEND_AUTO && platform_video_available()) return "AVFoundation";
    ArenaMark scratch = scratch_begin(NULL);
    bool found = ffmpeg_find(scratch.arena, ffmpeg) != NULL;
    scratch_end(scratch);
    if (found) return "ffmpeg";
    snprintf(error, cap, "recording needs ffmpeg, which is not installed%s",
             ffmpeg && *ffmpeg ? " where record.ffmpeg says" : "");
    return NULL;
}

static void release_buffer(RecordWriter *w, u8 *buffer) {
    for (int i = 0; i < POOL; i++)
        if (w->pool[i] == buffer) w->busy[i] = false;
}

static void fail(RecordWriter *w, const char *error) {
    if (atomic_load(&w->failed)) return;
    snprintf(w->error, sizeof w->error, "%s", error);
    atomic_store(&w->failed, true);
    if (w->wake) w->wake(w->user);
}

static bool encode_frame(RecordWriter *w, const u8 *frame, u64 pts, char *error, usize cap) {
    return w->system ? platform_video_frame(w->system, frame, pts, error, cap)
                     : ffmpeg_frame(w->ffmpeg, frame, pts, error, cap);
}

static void *writer_main(void *arg) {
    RecordWriter *w = arg;
    char error[256];
    for (;;) {
        pthread_mutex_lock(&w->mu);
        while (!w->head) pthread_cond_wait(&w->cv, &w->mu);
        Item *it = w->head;
        w->head = it->next;
        if (!w->head) w->tail = NULL;
        pthread_mutex_unlock(&w->mu);

        bool failed = atomic_load(&w->failed);
        if (it->kind == ITEM_FRAME) {
            bool ok = !failed && encode_frame(w, it->frame, it->t, error, sizeof error);
            if (!ok && !failed) fail(w, error);
            pthread_mutex_lock(&w->mu);
            if (ok) {
                // This one is now the last frame, and the one before goes back to the pool.
                if (w->last) release_buffer(w, w->last);
                w->last = it->frame;
                w->last_pts = it->t;
            } else {
                release_buffer(w, it->frame);
            }
            pthread_mutex_unlock(&w->mu);
        } else if (it->kind == ITEM_AUDIO) {
            bool ok = failed || (w->system ? platform_video_audio(w->system, it->samples, it->n,
                                                                  it->t, error, sizeof error)
                                           : ffmpeg_audio(w->ffmpeg, it->samples, it->n, it->t,
                                                          error, sizeof error));
            if (!ok) fail(w, error);
            free(it->samples);
        } else {
            // The last picture stays until the end: written again one frame before it, since a
            // frame lasts one period (the stream's default duration, the end of the session in
            // AVFoundation), however long the picture stood still before.
            u64 before = it->t > w->period ? it->t - w->period : 0;
            if (!failed && w->last && before > w->last_pts &&
                !encode_frame(w, w->last, before, error, sizeof error))
                fail(w, error);
            bool ok = w->system ? platform_video_finish(w->system, it->t, error, sizeof error)
                                : ffmpeg_finish(w->ffmpeg, it->t, error, sizeof error);
            w->system = NULL;
            w->ffmpeg = NULL;
            if (!ok) fail(w, error);
            free(it);
            atomic_store(&w->done, true);
            if (w->wake) w->wake(w->user);
            return NULL;
        }
        free(it);
    }
}

RecordWriter *record_writer_start(const RecordWriterOptions *o, char *error, usize cap) {
    if (!o->width || !o->height || (o->width | o->height) & 1) {
        snprintf(error, cap, "a video's sides must be even");
        return NULL;
    }
    const char *backend = record_backend_name(o->backend, o->ffmpeg, error, cap);
    if (!backend) return NULL;
    RecordWriter *w = calloc(1, sizeof *w);
    ASSERT(w);
    w->frame_bytes = (usize)o->width * o->height * 4;
    w->period = 1000000000ull / CLAMP(o->fps, RECORD_FPS_MIN, RECORD_FPS_MAX);
    w->wake = o->wake;
    w->user = o->user;
    if (!strcmp(backend, "ffmpeg")) {
        ArenaMark scratch = scratch_begin(NULL);
        char *program = ffmpeg_find(scratch.arena, o->ffmpeg);
        w->ffmpeg = program ? ffmpeg_open(program, o->path, o->width, o->height,
                                          CLAMP(o->fps, RECORD_FPS_MIN, RECORD_FPS_MAX), o->audio,
                                          RECORD_AUDIO_RATE, o->log_path, error, cap)
                            : NULL;
        scratch_end(scratch);
    } else {
        w->system = platform_video_open(o->path, o->width, o->height, o->fps, o->audio,
                                        RECORD_AUDIO_RATE, error, cap);
    }
    if (!w->system && !w->ffmpeg) {
        free(w);
        return NULL;
    }
    for (int i = 0; i < POOL; i++) {
        w->pool[i] = malloc(w->frame_bytes);
        ASSERT(w->pool[i]);
    }
    pthread_mutex_init(&w->mu, NULL);
    pthread_cond_init(&w->cv, NULL);
    ASSERT(pthread_create(&w->thread, NULL, writer_main, w) == 0);
    return w;
}

static void push(RecordWriter *w, Item *it) {
    pthread_mutex_lock(&w->mu);
    if (w->tail)
        w->tail->next = it;
    else
        w->head = it;
    w->tail = it;
    pthread_cond_signal(&w->cv);
    pthread_mutex_unlock(&w->mu);
}

u8 *record_writer_buffer(RecordWriter *w) {
    if (w->ended) return NULL;
    u8 *buffer = NULL;
    pthread_mutex_lock(&w->mu);
    for (int i = 0; i < POOL && !buffer; i++) {
        if (w->busy[i]) continue;
        w->busy[i] = true;
        buffer = w->pool[i];
    }
    pthread_mutex_unlock(&w->mu);
    if (!buffer) atomic_fetch_add(&w->dropped, 1);
    return buffer;
}

void record_writer_frame(RecordWriter *w, u8 *buffer, u64 pts_ns) {
    Item *it = calloc(1, sizeof *it);
    ASSERT(it);
    *it = (Item){.kind = ITEM_FRAME, .frame = buffer, .t = pts_ns};
    push(w, it);
}

void record_writer_audio(RecordWriter *w, const i16 *samples, usize n, u64 at) {
    if (w->ended || !n) return;
    Item *it = calloc(1, sizeof *it);
    ASSERT(it);
    *it = (Item){.kind = ITEM_AUDIO, .samples = malloc(n * sizeof *samples), .n = n, .t = at};
    ASSERT(it->samples);
    memcpy(it->samples, samples, n * sizeof *samples);
    push(w, it);
}

void record_writer_finish(RecordWriter *w, u64 end_ns) {
    if (w->ended) return;
    w->ended = true;
    Item *it = calloc(1, sizeof *it);
    ASSERT(it);
    *it = (Item){.kind = ITEM_END, .t = end_ns};
    push(w, it);
}

bool record_writer_done(RecordWriter *w) {
    return atomic_load(&w->done);
}

bool record_writer_failed(RecordWriter *w, char *error, usize cap) {
    if (!atomic_load(&w->failed)) return false;
    if (cap) snprintf(error, cap, "%s", w->error);
    return true;
}

u64 record_writer_dropped(RecordWriter *w) {
    return atomic_load(&w->dropped);
}

void record_writer_free(RecordWriter *w) {
    if (!w) return;
    record_writer_finish(w, 0);
    pthread_join(w->thread, NULL);
    pthread_mutex_destroy(&w->mu);
    pthread_cond_destroy(&w->cv);
    for (int i = 0; i < POOL; i++) free(w->pool[i]);
    free(w);
}
