// record/ffmpeg: a recording encoded by ffmpeg, started as a child. Frames and samples go to
// its stdin as a Matroska stream (record/mkv.h), which carries their times; ffmpeg turns it
// into H.264 and AAC in an .mp4 file. The backend of systems without an encoder of their own
// (Linux), and of any system when the settings ask for it.
//
// Every call but ffmpeg_find blocks on the pipe: call them from the writer's thread.
#ifndef WYE_RECORD_FFMPEG_H
#define WYE_RECORD_FFMPEG_H

#include "base/arena.h"
#include "base/base.h"

typedef struct Ffmpeg Ffmpeg;

// The program to run: `program` when it names one ("" for "ffmpeg"), found on the search path;
// NULL when it is not installed.
char *ffmpeg_find(Arena *arena, const char *program);
// Starts `program` (a path) writing `path`. What it says goes to log_path (NULL: nowhere).
// NULL, with the reason in `error`, when it cannot start.
Ffmpeg *ffmpeg_open(const char *program, const char *path, u32 width, u32 height, u32 fps,
                    bool audio, u32 rate, const char *log_path, char *error, usize cap);
bool ffmpeg_frame(Ffmpeg *f, const u8 *bgra, u64 pts_ns, char *error, usize cap);
bool ffmpeg_audio(Ffmpeg *f, const i16 *samples, usize n, u64 at, char *error, usize cap);
// Ends the stream at end_ns, waits for ffmpeg to finish the file, and frees f.
bool ffmpeg_finish(Ffmpeg *f, u64 end_ns, char *error, usize cap);

#endif
