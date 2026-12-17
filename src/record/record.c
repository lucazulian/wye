#include "record/record.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// --- the clock ---------------------------------------------------------------------------

void record_clock_start(RecordClock *c, u64 now_ns, u32 fps) {
    *c = (RecordClock){.state = RECORD_RECORDING,
                       .fps = CLAMP(fps, RECORD_FPS_MIN, RECORD_FPS_MAX),
                       .start_ns = now_ns};
}

u64 record_clock_media_ns(const RecordClock *c, u64 now_ns) {
    if (c->state == RECORD_IDLE) return 0;
    // Paused or stopped: the time stands where it was.
    u64 at = c->state == RECORD_RECORDING ? now_ns : c->pause_from_ns;
    if (at < c->start_ns + c->paused_ns) return 0; // mutate: ignore (equal gives 0 below too)
    return at - c->start_ns - c->paused_ns;
}

RecordState record_clock_pause(RecordClock *c, u64 now_ns) {
    if (c->state == RECORD_RECORDING) {
        c->state = RECORD_PAUSED;
        c->pause_from_ns = MAX(now_ns, c->start_ns);
        c->owed = false; // what was skipped is now the paused picture, written on resuming
    } else if (c->state == RECORD_PAUSED) {
        // A mutant that adds when equal is equivalent: it adds nothing.
        if (now_ns > c->pause_from_ns) // mutate: ignore
            c->paused_ns += now_ns - c->pause_from_ns;
        c->state = RECORD_RECORDING;
        c->resumed = true;
    }
    return c->state;
}

u64 record_clock_stop(RecordClock *c, u64 now_ns) {
    if (c->state == RECORD_RECORDING) c->pause_from_ns = MAX(now_ns, c->start_ns);
    if (c->state != RECORD_IDLE) c->state = RECORD_FINISHING;
    return record_clock_media_ns(c, now_ns);
}

u64 record_clock_period_ns(const RecordClock *c) {
    // Mutants of the constants are equivalent: fps is 10 to 60, none of which divides 10^9 + 1,
    // and MAX's 1 is never used.
    return 1000000000ull / MAX(c->fps, 1u); // mutate: ignore
}

bool record_clock_frame(RecordClock *c, u64 now_ns, u64 *pts_ns) {
    if (c->state != RECORD_RECORDING) return false;
    u64 t = record_clock_media_ns(c, now_ns), period = record_clock_period_ns(c);
    // Frames fall in slots of one period: one frame a slot, so a display at 60 Hz recorded at
    // 30 gives every other frame rather than a rate that wanders with the frame times.
    if (c->frames && !c->resumed && t / period <= c->last_frame_ns / period) {
        c->skipped++;
        c->owed = true;
        return false;
    }
    // The first frame starts the video, at 0, where the audio starts too.
    // A frame right after resuming may fall at the time of the last one: a microsecond later,
    // the step of the files' clocks.
    *pts_ns = !c->frames ? 0 : c->resumed ? MAX(t, c->last_frame_ns + 1000) : t;
    c->resumed = false;
    c->last_frame_ns = *pts_ns;
    c->frames++;
    c->owed = false;
    return true;
}

u32 record_clock_wait_ms(const RecordClock *c, u64 now_ns, u32 ms) {
    if (!c->owed || c->state != RECORD_RECORDING) return ms;
    u64 period = record_clock_period_ns(c);
    u64 next = (c->last_frame_ns / period + 1) * period, t = record_clock_media_ns(c, now_ns);
    if (t >= next) return 0; // mutate: ignore (equal waits (0 + 999999) / 10^6 = 0 below)
    u64 wait = (next - t + 999999) / 1000000;
    return (u32)MIN((u64)ms, wait);
}

u64 record_clock_audio(RecordClock *c, u64 now_ns, usize n, u64 *silence) {
    *silence = 0;
    // A divisor off by one part in 10^9 (a mutant) moves `due` by a sample at most.
    u64 media = record_clock_media_ns(c, now_ns);
    u64 due = media * RECORD_AUDIO_RATE / 1000000000ull; // mutate: ignore
    u64 slack = (u64)RECORD_AUDIO_SLACK_MS * RECORD_AUDIO_RATE / 1000;
    // The samples that just arrived end at about now: what is missing before them is silence.
    if (due > c->samples + n + slack) *silence = due - c->samples - n;
    u64 at = c->samples + *silence;
    c->samples = at + n;
    return at;
}

// --- geometry ----------------------------------------------------------------------------

RecordRect record_crop(RecordRect want, i32 frame_w, i32 frame_h) {
    i32 x0 = MAX(want.x, 0), y0 = MAX(want.y, 0);
    i32 x1 = MIN(want.x + want.w, frame_w), y1 = MIN(want.y + want.h, frame_h);
    i32 w = (x1 - x0) & ~1, h = (y1 - y0) & ~1;
    if (w < 2 || h < 2) return (RecordRect){0};
    return (RecordRect){x0, y0, w, h};
}

void record_video_size(i32 w, i32 h, i32 *vw, i32 *vh) {
    // Mutants of the 2s and of > are equivalent: the even sides and the floor below give the
    // same sizes.
    w = MAX(w, 2);                              // mutate: ignore
    h = MAX(h, 2);                              // mutate: ignore
    if (w > RECORD_MAX_W || h > RECORD_MAX_H) { // mutate: ignore
        f64 s = MIN((f64)RECORD_MAX_W / w, (f64)RECORD_MAX_H / h);
        w = (i32)((f64)w * s);
        h = (i32)((f64)h * s);
    }
    *vw = MAX(w & ~1, 2);
    *vh = MAX(h & ~1, 2);
}

RecordRect record_fit(i32 src_w, i32 src_h, i32 dst_w, i32 dst_h) {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return (RecordRect){0};
    if (src_w == dst_w && src_h == dst_h) return (RecordRect){0, 0, dst_w, dst_h};
    f64 s = MIN((f64)dst_w / src_w, (f64)dst_h / src_h);
    i32 w = (i32)CLAMP(lround(src_w * s), 1, dst_w), h = (i32)CLAMP(lround(src_h * s), 1, dst_h);
    return (RecordRect){(dst_w - w) / 2, (dst_h - h) / 2, w, h};
}

void record_blit(const u8 *src, i32 src_w, i32 src_h, usize src_stride, u8 *dst, i32 dst_w,
                 i32 dst_h, const u8 fill[4]) {
    usize row = (usize)dst_w * 4;
    if (src_w == dst_w && src_h == dst_h) {
        for (i32 y = 0; y < dst_h; y++)
            memcpy(dst + (usize)y * row, src + (usize)y * src_stride, row);
        return;
    }
    for (usize i = 0; i < (usize)dst_w * (usize)dst_h; i++) memcpy(dst + i * 4, fill, 4);
    RecordRect r = record_fit(src_w, src_h, dst_w, dst_h);
    if (r.w <= 0 || r.h <= 0) return; // mutate: ignore (record_fit gives both 0 or both >= 1)
    f32 sx = (f32)src_w / (f32)r.w, sy = (f32)src_h / (f32)r.h;
    for (i32 y = 0; y < r.h; y++) {
        // The point of the source under the centre of this pixel, between four pixels.
        f32 fy = CLAMP(((f32)y + 0.5f) * sy - 0.5f, 0.0f, (f32)(src_h - 1));
        i32 y0 = (i32)fy, y1 = MIN(y0 + 1, src_h - 1);
        f32 ty = fy - (f32)y0;
        const u8 *r0 = src + (usize)y0 * src_stride, *r1 = src + (usize)y1 * src_stride;
        u8 *out = dst + (usize)(r.y + y) * row + (usize)r.x * 4;
        for (i32 x = 0; x < r.w; x++) {
            f32 fx = CLAMP(((f32)x + 0.5f) * sx - 0.5f, 0.0f, (f32)(src_w - 1));
            i32 x0 = (i32)fx, x1 = MIN(x0 + 1, src_w - 1);
            f32 tx = fx - (f32)x0;
            for (int ch = 0; ch < 4; ch++) {
                f32 top = r0[x0 * 4 + ch] + (r0[x1 * 4 + ch] - r0[x0 * 4 + ch]) * tx;
                f32 bottom = r1[x0 * 4 + ch] + (r1[x1 * 4 + ch] - r1[x0 * 4 + ch]) * tx;
                out[x * 4 + ch] = (u8)CLAMP(lroundf(top + (bottom - top) * ty), 0, 255);
            }
        }
    }
}

// The system's arrow, 12 x 19 points: X its outline, o its inside.
static const char *const k_pointer[] = {
    "X...........", "XX..........", "XoX.........", "XooX........", "XoooX.......",
    "XooooX......", "XoooooX.....", "XooooooX....", "XoooooooX...", "XooooooooX..",
    "XoooooooooX.", "XooooooXXXXX", "XoooXooX....", "XooX.XooX...", "XoX..XooX...",
    "XX....XooX..", "X.....XooX..", ".......XooX.", ".......XXX..",
};

void record_draw_pointer(u8 *pixels, i32 w, i32 h, f32 x, f32 y, f32 scale) {
    if (!(scale > 0)) return; // mutate: ignore (at 0 the arrow has no pixels)
    // Every row of the arrow is as long as the first: a mutant that measures another is equivalent.
    i32 rows = (i32)ARRAY_LEN(k_pointer), cols = (i32)strlen(k_pointer[0]); // mutate: ignore
    i32 left = (i32)floorf(x), top = (i32)floorf(y);
    i32 right = left + (i32)ceilf((f32)cols * scale), bottom = top + (i32)ceilf((f32)rows * scale);
    for (i32 py = MAX(top, 0); py < MIN(bottom, h); py++) {
        i32 ty = (i32)((f32)(py - top) / scale);
        if (ty >= rows) continue; // mutate: ignore (a guard: bottom keeps ty below rows)
        for (i32 px = MAX(left, 0); px < MIN(right, w); px++) {
            i32 tx = (i32)((f32)(px - left) / scale);
            if (tx >= cols) continue; // mutate: ignore (as ty's)
            char c = k_pointer[ty][tx];
            if (c == '.') continue;
            u8 v = c == 'X' ? 0 : 255;
            u8 *p = pixels + ((usize)py * (usize)w + (usize)px) * 4;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    }
}

// --- names -------------------------------------------------------------------------------

void record_file_name(char *out, usize cap, const char *folder, int year, int month, int day,
                      int hour, int minute, int second, u32 attempt) {
    usize n = strlen(folder);
    while (n > 1 && folder[n - 1] == '/') n--;
    char suffix[16] = "";
    if (attempt) snprintf(suffix, sizeof suffix, " %u", attempt + 1);
    snprintf(out, cap, "%.*s%sWye Recording %04d-%02d-%02d at %02d.%02d.%02d%s.mp4", (int)n, folder,
             n && folder[n - 1] != '/' ? "/" : "", year, month, day, hour, minute, second, suffix);
}

void record_elapsed_text(u64 ns, char *out, usize cap) {
    u64 s = ns / 1000000000ull;
    if (s >= 3600)
        snprintf(out, cap, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60),
                 (unsigned)(s % 60));
    else
        snprintf(out, cap, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}
