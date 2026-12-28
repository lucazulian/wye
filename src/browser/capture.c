#include "browser/capture.h"

#include "base/png.h"
#include "platform/os.h"
#include "record/record.h"
#include "record/writer.h"

#include <stdlib.h>
#include <string.h>

bool capture_png_size(Str png, u32 *width, u32 *height) {
    *width = *height = 0;
    // The signature, then the first chunk, which is the header: its length, "IHDR", the sides.
    if (png.len < 24 || !png_is(png) || memcmp(png.ptr + 12, "IHDR", 4) != 0) return false;
    const u8 *p = (const u8 *)png.ptr + 16;
    u32 w = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    u32 h = (u32)p[4] << 24 | (u32)p[5] << 16 | (u32)p[6] << 8 | p[7];
    if (!w || !h || w > PNG_MAX_SIDE || h > PNG_MAX_SIDE) return false;
    *width = w, *height = h;
    return true;
}

bool capture_save(const char *path, Str png) {
    u32 w, h;
    return capture_png_size(png, &w, &h) && os_write_file(path, png);
}

void capture_fit(const u8 *rgba, u32 width, u32 height, u8 *bgra, u32 out_width, u32 out_height) {
    static const u8 k_black[4] = {0, 0, 0, 255};
    record_blit(rgba, (i32)width, (i32)height, (usize)width * 4, bgra, (i32)out_width,
                (i32)out_height, k_black);
    // The copy kept the order of the bytes: red and blue change places, and nothing shows
    // through a video.
    for (usize i = 0, n = (usize)out_width * out_height; i < n; i++) {
        u8 *px = bgra + 4 * i, red = px[0];
        px[0] = px[2];
        px[2] = red;
        px[3] = 255;
    }
}

struct BrowserCapture {
    RecordWriter *writer;
    RecordClock clock;
    i32 width, height;
    u64 frames;
    bool finished;
};

BrowserCapture *capture_start(const char *path, u32 width, u32 height, const char *ffmpeg,
                              void (*wake)(void *user), void *user, char *error, usize cap) {
    i32 w, h;
    record_video_size((i32)width, (i32)height, &w, &h);
    RecordWriterOptions o = {.path = path,
                             .width = (u32)w,
                             .height = (u32)h,
                             .fps = 30,
                             .backend = RECORD_BACKEND_AUTO,
                             .ffmpeg = ffmpeg ? ffmpeg : "",
                             .wake = wake,
                             .user = user};
    RecordWriter *writer = record_writer_start(&o, error, cap);
    if (!writer) return NULL;
    BrowserCapture *c = calloc(1, sizeof *c);
    ASSERT(c);
    c->writer = writer;
    c->width = w, c->height = h;
    record_clock_start(&c->clock, os_now_ns(), 30);
    return c;
}

void capture_frame(BrowserCapture *c, const u8 *rgba, u32 width, u32 height, u64 now_ns) {
    u64 pts;
    if (c->finished || !width || !height || !record_clock_frame(&c->clock, now_ns, &pts)) return;
    u8 *buffer = record_writer_buffer(c->writer);
    if (!buffer) return; // the encoder is behind: this picture is left out
    capture_fit(rgba, width, height, buffer, (u32)c->width, (u32)c->height);
    record_writer_frame(c->writer, buffer, pts);
    c->frames++;
}

void capture_finish(BrowserCapture *c, u64 now_ns) {
    if (c->finished) return;
    c->finished = true;
    record_writer_finish(c->writer, record_clock_stop(&c->clock, now_ns));
}

bool capture_done(BrowserCapture *c) {
    return record_writer_done(c->writer);
}

bool capture_failed(BrowserCapture *c, char *error, usize cap) {
    return record_writer_failed(c->writer, error, cap);
}

u64 capture_frames(const BrowserCapture *c) {
    return c->frames;
}

void capture_free(BrowserCapture *c) {
    if (!c) return;
    record_writer_free(c->writer);
    free(c);
}
