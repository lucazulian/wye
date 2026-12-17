// platform/record: the system's own video encoder, where it has one. On macOS that is
// AVFoundation (AVAssetWriter): H.264 in hardware and AAC, into an .mp4 file. Elsewhere there
// is none, and a recording goes through ffmpeg instead (record/ffmpeg.h).
//
// Every call but platform_video_available blocks (on the encoder taking a frame, on the file
// being finished): call them from a thread of their own, as record/writer.c does.
#ifndef WYE_PLATFORM_RECORD_H
#define WYE_PLATFORM_RECORD_H

#include "base/base.h"

typedef struct PlatformVideo PlatformVideo;

// Whether this system has an encoder of its own.
bool platform_video_available(void);
// Starts a file at `path` (replaced if it is there): video of width x height (even), at up to
// fps frames a second, and with `audio` a track of 16-bit mono samples at `rate`. NULL, with
// the reason in `error`, when it cannot.
PlatformVideo *platform_video_open(const char *path, u32 width, u32 height, u32 fps, bool audio,
                                   u32 rate, char *error, usize cap);
// A frame: width*height pixels in BGRA, top row first, shown from pts_ns on. Times only grow.
bool platform_video_frame(PlatformVideo *v, const u8 *bgra, u64 pts_ns, char *error, usize cap);
// `n` samples, the first of them the at'th of the recording.
bool platform_video_audio(PlatformVideo *v, const i16 *samples, usize n, u64 at, char *error,
                          usize cap);
// Ends the file at end_ns and frees v. False when the file could not be finished.
bool platform_video_finish(PlatformVideo *v, u64 end_ns, char *error, usize cap);

#endif
