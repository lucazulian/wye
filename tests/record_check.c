// record_check: what make smoke-record checks in the files a recording leaves.
//
//   record_check FILE.mp4
//       prints the tracks of an .mp4 file, one a line: "video 1280x800 12.500 s 87 samples",
//       "audio 16000 Hz 12.480 s 196 samples".
//   record_check --synthetic SECONDS FILE.mp4 [ffmpeg|auto] [FFMPEG]
//       records SECONDS of a made-up session through record/record.h and record/writer.h, as
//       the editor does but with a clock of its own: a frame every two seconds and the
//       microphone's samples every 100 ms, with a pause in the middle. Then reads the file back
//       and fails unless the sound and the picture end within 100 ms of each other.
#include "base/arena.h"
#include "base/base.h"
#include "platform/os.h"
#include "record/record.h"
#include "record/writer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Track {
    char kind[8]; // "video", "audio" or the handler's own four letters
    u32 width, height, timescale, samples;
    u64 duration;
    u64 edit; // what its edit list shows, in the movie's timescale; 0 without one
    u32 movie_scale;
} Track;

static u32 g_movie_scale; // the mvhd's, read before the tracks

static u32 be32(const u8 *p) {
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

static u64 be64(const u8 *p) {
    return (u64)be32(p) << 32 | be32(p + 4);
}

// Walks the boxes of [p, end), going into the containers on the way to the tracks' details.
static void walk(const u8 *p, const u8 *end, Track *tracks, u32 *count) {
    while (end - p >= 8) {
        u64 size = be32(p);
        const u8 *body = p + 8;
        if (size == 1 && end - p >= 16) {
            size = be64(p + 8);
            body = p + 16;
        } else if (size == 0) {
            size = (u64)(end - p);
        }
        if (size < 8 || size > (u64)(end - p)) return;
        const u8 *next = p + size;
        char type[5] = {(char)p[4], (char)p[5], (char)p[6], (char)p[7], 0};
        Track *t = *count ? &tracks[*count - 1] : NULL;
        usize len = (usize)(next - body);
        if (!strcmp(type, "trak") && *count < 8) {
            tracks[(*count)++] = (Track){.movie_scale = g_movie_scale};
            walk(body, next, tracks, count);
        } else if (!strcmp(type, "mvhd") && len >= 20) {
            g_movie_scale = be32(body + (body[0] == 1 ? 20 : 12));
        } else if (t && !strcmp(type, "elst") && len >= 8) {
            // The segments shown: an empty one (media time -1) shifts, the others play.
            u32 n = be32(body + 4);
            bool wide = body[0] == 1;
            const u8 *e = body + 8;
            for (u32 i = 0; i < n && e + (wide ? 20 : 12) <= next; i++, e += wide ? 20 : 12) {
                u64 d = wide ? be64(e) : be32(e);
                i64 media = wide ? (i64)be64(e + 8) : (i64)(i32)be32(e + 4);
                if (media >= 0) t->edit += d;
            }
        } else if (!strcmp(type, "moov") || !strcmp(type, "mdia") || !strcmp(type, "minf") ||
                   !strcmp(type, "edts") || !strcmp(type, "stbl")) {
            walk(body, next, tracks, count);
        } else if (t && !strcmp(type, "tkhd") && len >= 84) {
            t->width = be32(next - 8) >> 16;
            t->height = be32(next - 4) >> 16;
        } else if (t && !strcmp(type, "mdhd") && len >= 24) {
            if (body[0] == 1 && len >= 36) {
                t->timescale = be32(body + 20);
                t->duration = be64(body + 24);
            } else {
                t->timescale = be32(body + 12);
                t->duration = be32(body + 16);
            }
        } else if (t && !strcmp(type, "hdlr") && len >= 12) {
            const u8 *h = body + 8;
            if (!memcmp(h, "vide", 4))
                snprintf(t->kind, sizeof t->kind, "video");
            else if (!memcmp(h, "soun", 4))
                snprintf(t->kind, sizeof t->kind, "audio");
            else
                snprintf(t->kind, sizeof t->kind, "%.4s", (const char *)h);
        } else if (t && !strcmp(type, "stsz") && len >= 12) {
            t->samples = be32(body + 8);
        }
        p = next;
    }
}

static u32 read_tracks(const char *path, Track *tracks) {
    ArenaMark scratch = scratch_begin(NULL);
    Str data;
    u32 count = 0;
    if (os_read_file(scratch.arena, path, &data))
        walk((const u8 *)data.ptr, (const u8 *)data.ptr + data.len, tracks, &count);
    scratch_end(scratch);
    return count;
}

// How long it plays: its edit list's, which leaves out an encoder's priming and padding, else
// its media's.
static f64 seconds(const Track *t) {
    if (t->edit && t->movie_scale) return (f64)t->edit / t->movie_scale;
    return t->timescale ? (f64)t->duration / t->timescale : 0;
}

static void print_tracks(const Track *tracks, u32 n) {
    for (u32 i = 0; i < n; i++) {
        const Track *t = &tracks[i];
        if (!strcmp(t->kind, "audio"))
            printf("audio %u Hz %.3f s %u samples\n", t->timescale, seconds(t), t->samples);
        else
            printf("%s %ux%u %.3f s %u samples\n", t->kind, t->width, t->height, seconds(t),
                   t->samples);
    }
}

static int synthetic(f64 length, const char *path, const char *backend, const char *ffmpeg) {
    const u32 w = 320, h = 200;
    RecordWriterOptions o = {.path = path,
                             .width = w,
                             .height = h,
                             .fps = 30,
                             .audio = true,
                             .backend = backend && !strcmp(backend, "ffmpeg")
                                            ? RECORD_BACKEND_FFMPEG
                                            : RECORD_BACKEND_AUTO,
                             .ffmpeg = ffmpeg ? ffmpeg : ""};
    char error[256];
    RecordWriter *writer = record_writer_start(&o, error, sizeof error);
    if (!writer) {
        fprintf(stderr, "record_check: %s\n", error);
        return 1;
    }
    RecordClock c;
    u64 now = 1000000000ull, end_at = now + (u64)(length * 1e9);
    record_clock_start(&c, now, 30);
    i16 samples[1600];
    u64 next_frame = now, pause_at = now + (u64)(length * 0.5e9),
        resumed_at = pause_at + 3000000000ull;
    u32 tone = 0;
    for (; now < end_at; now += 100000000ull) { // 100 ms a step
        if (now == pause_at) record_clock_pause(&c, now);
        if (now == resumed_at) record_clock_pause(&c, now);
        if (c.state == RECORD_RECORDING) {
            for (u32 i = 0; i < ARRAY_LEN(samples); i++, tone++)
                samples[i] = (i16)(sin(tone * 2 * 3.14159265 * 440 / RECORD_AUDIO_RATE) * 3000);
            u64 silence;
            u64 at = record_clock_audio(&c, now, ARRAY_LEN(samples), &silence);
            record_writer_audio(writer, samples, ARRAY_LEN(samples), at);
        }
        u64 pts;
        if (now >= next_frame && record_clock_frame(&c, now, &pts)) {
            u8 *buf = NULL;
            // The encoder may be behind: wait for a buffer, as a frame dropped would be lost.
            for (int k = 0; k < 2000 && !(buf = record_writer_buffer(writer)); k++) os_sleep_ms(1);
            if (buf) {
                memset(buf, (int)(pts / 1000000000ull * 7), (usize)w * h * 4);
                record_writer_frame(writer, buf, pts);
            }
            next_frame = now + 2000000000ull;
        }
    }
    u64 end = record_clock_stop(&c, now);
    record_writer_finish(writer, end);
    while (!record_writer_done(writer)) os_sleep_ms(10);
    bool failed = record_writer_failed(writer, error, sizeof error);
    record_writer_free(writer);
    if (failed) {
        fprintf(stderr, "record_check: %s\n", error);
        return 1;
    }
    Track tracks[8];
    u32 n = read_tracks(path, tracks);
    print_tracks(tracks, n);
    const Track *video = NULL, *audio = NULL;
    for (u32 i = 0; i < n; i++) {
        if (!strcmp(tracks[i].kind, "video")) video = &tracks[i];
        if (!strcmp(tracks[i].kind, "audio")) audio = &tracks[i];
    }
    f64 expect = (f64)end / 1e9;
    if (!video || !audio) {
        fprintf(stderr, "record_check: a track is missing\n");
        return 1;
    }
    printf("recorded %.3f s; video %.3f s, audio %.3f s, apart by %.0f ms\n", expect,
           seconds(video), seconds(audio), fabs(seconds(video) - seconds(audio)) * 1000);
    if (fabs(seconds(video) - seconds(audio)) > 0.1 || fabs(seconds(video) - expect) > 0.1) {
        fprintf(stderr, "record_check: the sound and the picture are out of step\n");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 4 && !strcmp(argv[1], "--synthetic"))
        return synthetic(atof(argv[2]), argv[3], argc > 4 ? argv[4] : NULL,
                         argc > 5 ? argv[5] : NULL);
    if (argc != 2) {
        fprintf(stderr, "usage: record_check FILE.mp4 | --synthetic SECONDS FILE.mp4 [ffmpeg|auto] "
                        "[FFMPEG]\n");
        return 2;
    }
    Track tracks[8];
    u32 n = read_tracks(argv[1], tracks);
    if (!n) {
        fprintf(stderr, "record_check: %s: no tracks\n", argv[1]);
        return 1;
    }
    print_tracks(tracks, n);
    return 0;
}
