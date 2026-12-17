// record: screen recording without the screen. What a recording of the window or of a tab
// decides that does not need a window: its states and its clock (which frames are written and
// when, pauses taken out, the audio kept in step), the part of the frame it takes and the size
// of the video, how a frame of another size goes into it, the pointer drawn into it, and the
// file's name.
//
// The application (src/app/record.c) reads frames back from the renderer and the microphone's
// samples, asks this module what to do with them, and hands them to a RecordWriter
// (record/writer.h), which encodes them on a thread of its own.
#ifndef WYE_RECORD_H
#define WYE_RECORD_H

#include "base/base.h"

// The microphone's samples: 16-bit mono at this rate, the rate voice input records at, so
// that the two share one device.
#define RECORD_AUDIO_RATE 16000
#define RECORD_FPS_MIN 10
#define RECORD_FPS_MAX 60
// The largest video: what hardware H.264 encoders take. A larger window is scaled down.
#define RECORD_MAX_W 3840
#define RECORD_MAX_H 2160
// Audio that falls this far behind the video (a microphone that stalled, or one that opened
// late) is made up with silence, so that what follows stays in step.
#define RECORD_AUDIO_SLACK_MS 250

typedef enum RecordState {
    RECORD_IDLE,
    RECORD_RECORDING,
    RECORD_PAUSED,
    RECORD_FINISHING, // stopped: the file is being written
} RecordState;

// The clock of one recording. Media time is the time since the start without the pauses:
// a frame and an audio sample are stamped with it.
typedef struct RecordClock {
    RecordState state;
    u32 fps;
    u64 start_ns;
    u64 paused_ns;     // the pauses that have ended, added up
    u64 pause_from_ns; // when the current pause began
    u64 last_frame_ns; // media time of the last frame written
    u64 frames;        // frames written
    u64 skipped;       // frames drawn too soon after the last one, not written
    bool owed;         // the last frame drawn was skipped: one is due at the next slot
    bool resumed;      // just resumed: the next frame is written whatever its slot
    u64 samples;       // audio samples written, silence included
} RecordClock;

void record_clock_start(RecordClock *c, u64 now_ns, u32 fps);
// Pauses, or resumes when paused. Returns the new state.
RecordState record_clock_pause(RecordClock *c, u64 now_ns);
// Stops: RECORD_FINISHING, and the media time the video ends at.
u64 record_clock_stop(RecordClock *c, u64 now_ns);
// Media time at now_ns: frozen while paused.
u64 record_clock_media_ns(const RecordClock *c, u64 now_ns);
// The time between two frames at the clock's rate.
u64 record_clock_period_ns(const RecordClock *c);
// A frame was drawn at now_ns: true when it is to be written, with its time in *pts_ns. Never
// while paused or stopped; at most fps a second, except the first after a pause, which shows
// what changed during it. Times only grow.
bool record_clock_frame(RecordClock *c, u64 now_ns, u64 *pts_ns);
// Milliseconds until a skipped frame may be written, for the main loop to wake and draw it;
// `ms` when none is owed (or less, as the result is min(ms, wait)).
u32 record_clock_wait_ms(const RecordClock *c, u64 now_ns, u32 ms);
// Audio: `n` samples have arrived. Returns where they go (in samples from the start) and, in
// *silence, how many samples of silence go before them to make up for audio that fell more
// than RECORD_AUDIO_SLACK_MS behind. Advances the count.
u64 record_clock_audio(RecordClock *c, u64 now_ns, usize n, u64 *silence);

// A rectangle in framebuffer pixels.
typedef struct RecordRect {
    i32 x, y, w, h;
} RecordRect;

// The part of a frame_w x frame_h frame a recording takes: `want` kept inside the frame, with
// even sides (as H.264 needs), at least 2 x 2. Zero sized when the frame is smaller than that.
RecordRect record_crop(RecordRect want, i32 frame_w, i32 frame_h);
// The video's size for a first frame of w x h: the same, or scaled down to fit RECORD_MAX_W x
// RECORD_MAX_H with its shape kept; sides even.
void record_video_size(i32 w, i32 h, i32 *vw, i32 *vh);
// Where a src_w x src_h picture goes in a dst_w x dst_h video: as large as fits with its
// shape kept, centred; the rest is bars.
RecordRect record_fit(i32 src_w, i32 src_h, i32 dst_w, i32 dst_h);
// Copies a 4-byte-per-pixel picture (src_stride bytes a row) into a dst_w x dst_h one (tightly
// packed): unchanged when the sizes are the same, otherwise scaled to fit with bars of `fill`
// (four bytes in the pixel's own order) around it. Linear filtering: a halving averages 2 x 2.
void record_blit(const u8 *src, i32 src_w, i32 src_h, usize src_stride, u8 *dst, i32 dst_w,
                 i32 dst_h, const u8 fill[4]);
// The arrow pointer, `scale` times its size in points, its tip at (x, y), into a
// 4-byte-per-pixel picture: black and white, so the order of the channels does not matter.
void record_draw_pointer(u8 *pixels, i32 w, i32 h, f32 x, f32 y, f32 scale);

// "Wye Recording 2026-12-17 at 10.31.05.mp4" in `folder`; " 2", " 3"... before the extension
// when `attempt` is 1, 2... (for a name that is taken). The fields are the local time's.
void record_file_name(char *out, usize cap, const char *folder, int year, int month, int day,
                      int hour, int minute, int second, u32 attempt);
// "0:07", "12:34", "1:02:03": a recording's length as the status bar shows it.
void record_elapsed_text(u64 ns, char *out, usize cap);

#endif
