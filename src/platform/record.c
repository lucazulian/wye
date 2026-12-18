// Systems without an encoder of their own: recordings go through ffmpeg (record/ffmpeg.c).
// macOS has record_avf.m instead of this.
#include "platform/record.h"

#include <stdio.h>

#ifndef __APPLE__

bool platform_video_available(void) {
    return false;
}

PlatformVideo *platform_video_open(const char *path, u32 width, u32 height, u32 fps, bool audio,
                                   u32 rate, char *error, usize cap) {
    UNUSED(path);
    UNUSED(width);
    UNUSED(height);
    UNUSED(fps);
    UNUSED(audio);
    UNUSED(rate);
    snprintf(error, cap, "this system has no video encoder of its own");
    return NULL;
}

bool platform_video_frame(PlatformVideo *v, const u8 *bgra, u64 pts_ns, char *error, usize cap) {
    UNUSED(v);
    UNUSED(bgra);
    UNUSED(pts_ns);
    snprintf(error, cap, "no encoder");
    return false;
}

bool platform_video_audio(PlatformVideo *v, const i16 *samples, usize n, u64 at, char *error,
                          usize cap) {
    UNUSED(v);
    UNUSED(samples);
    UNUSED(n);
    UNUSED(at);
    snprintf(error, cap, "no encoder");
    return false;
}

bool platform_video_finish(PlatformVideo *v, u64 end_ns, char *error, usize cap) {
    UNUSED(v);
    UNUSED(end_ns);
    snprintf(error, cap, "no encoder");
    return false;
}

#endif
