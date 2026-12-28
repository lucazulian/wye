// browser/capture: what is kept of how a page looks. Headless.
//
// A screenshot is a PNG the browser made: here its size is read before it is believed, and it
// is written to a file. A recording is the pictures the browser sends as a page changes
// (Page.screencastFrame), handed to a RecordWriter (record/writer.h), which encodes them on its
// own thread: the same writer, clock and bounds as a recording of Wye's own window.
#ifndef WYE_BROWSER_CAPTURE_H
#define WYE_BROWSER_CAPTURE_H

#include "base/base.h"
#include "base/str.h"

// The size a PNG says it has. False for what does not begin as a PNG does, or has a side of 0
// or beyond what a picture can have here.
bool capture_png_size(Str png, u32 *width, u32 *height);
// Writes a picture to a file. False when it is no PNG or the file cannot be written.
bool capture_save(const char *path, Str png);

// Copies a page's picture (RGBA, top row first) into a video frame (BGRA, opaque): scaled to
// fit with its shape kept and black around it when the sizes differ.
void capture_fit(const u8 *rgba, u32 width, u32 height, u8 *bgra, u32 out_width, u32 out_height);

typedef struct BrowserCapture BrowserCapture;

// Starts a recording into `path` (an .mp4) of pages `width` by `height`. `ffmpeg` is the
// program for where the system has no encoder ("" for the one on the PATH). NULL, with why.
BrowserCapture *capture_start(const char *path, u32 width, u32 height, const char *ffmpeg,
                              void (*wake)(void *user), void *user, char *error, usize cap);
// A picture of the page as it is at now_ns. More often than 30 a second they are left out.
void capture_frame(BrowserCapture *c, const u8 *rgba, u32 width, u32 height, u64 now_ns);
// No more pictures: the file is finished, on the writer's thread. Returns at once.
void capture_finish(BrowserCapture *c, u64 now_ns);
// Whether the file is finished, or given up on.
bool capture_done(BrowserCapture *c);
// Whether the encoder failed, with why. Once done, false means the file was written.
bool capture_failed(BrowserCapture *c, char *error, usize cap);
u64 capture_frames(const BrowserCapture *c);
// Waits for the writer and frees it.
void capture_free(BrowserCapture *c);

#endif
