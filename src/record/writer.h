// record/writer: the thread that encodes a recording, so that the main thread never waits
// for the encoder. The main thread fills a frame buffer from a small pool and queues it, and
// queues the microphone's samples; the writer hands them to the encoder (the system's own,
// platform/record.h, or ffmpeg, record/ffmpeg.h) and gives the buffer back.
//
// When the encoder is slower than the frames come, the pool runs dry and frames are dropped
// (record_writer_buffer returns NULL), never queued without end. Samples are never dropped.
#ifndef WYE_RECORD_WRITER_H
#define WYE_RECORD_WRITER_H

#include "base/base.h"

typedef enum RecordBackend {
    RECORD_BACKEND_AUTO,   // the system's encoder where there is one, else ffmpeg
    RECORD_BACKEND_FFMPEG, // ffmpeg in any case
} RecordBackend;

typedef struct RecordWriterOptions {
    const char *path; // the .mp4 file
    u32 width, height, fps;
    bool audio; // a track of RECORD_AUDIO_RATE samples
    RecordBackend backend;
    const char *ffmpeg;   // the program for the ffmpeg backend: a path, or "" for "ffmpeg"
    const char *log_path; // what ffmpeg says; NULL: nowhere
    // Called from the writer's thread when it has finished, or failed.
    void (*wake)(void *user);
    void *user;
} RecordWriterOptions;

typedef struct RecordWriter RecordWriter;

// The backend that would be used, as a word ("AVFoundation", "ffmpeg"), or NULL with the
// reason in `error` when there is none (no ffmpeg installed).
const char *record_backend_name(RecordBackend backend, const char *ffmpeg, char *error, usize cap);
// Opens the encoder and starts the thread. NULL, with the reason in `error`, when it cannot.
RecordWriter *record_writer_start(const RecordWriterOptions *o, char *error, usize cap);
// A buffer of width*height*4 bytes for the next frame, or NULL when every buffer is waiting to
// be encoded: the frame is dropped.
u8 *record_writer_buffer(RecordWriter *w);
// Queues a buffer from record_writer_buffer, filled with BGRA pixels, top row first.
void record_writer_frame(RecordWriter *w, u8 *buffer, u64 pts_ns);
// Queues `n` samples, the first of them the at'th of the recording (copied).
void record_writer_audio(RecordWriter *w, const i16 *samples, usize n, u64 at);
// No more: the last frame lasts until end_ns, and the file is finished. Returns at once.
void record_writer_finish(RecordWriter *w, u64 end_ns);
// Whether the thread has finished the file (or given up on it). Never blocks.
bool record_writer_done(RecordWriter *w);
// Whether the encoder has failed (the disk is full...), with the reason; the recording should
// stop. Once done, false means the file was written.
bool record_writer_failed(RecordWriter *w, char *error, usize cap);
u64 record_writer_dropped(RecordWriter *w);
// Waits for the thread and frees everything. After finish; or alone, to give up (the file is
// then finished as far as it got).
void record_writer_free(RecordWriter *w);

#endif
