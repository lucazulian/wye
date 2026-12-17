#include "record/ffmpeg.h"
#include "platform/os.h"
#include "platform/process.h"
#include "platform/socket.h"
#include "record/mkv.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // macOS: the socket has SO_NOSIGPIPE instead
#endif

struct Ffmpeg {
    int fd; // our end of the socket that is ffmpeg's stdin
    int pid;
    usize frame_bytes;
    bool audio;
    u32 rate;
    ByteBuf head;
};

char *ffmpeg_find(Arena *arena, const char *program) {
    return process_find(arena, program && *program ? program : "ffmpeg");
}

static bool send_all(Ffmpeg *f, const void *data, usize len, char *error, usize cap) {
    const u8 *p = data;
    while (len) {
        ssize_t n = send(f->fd, p, MIN(len, (usize)1 << 20), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            snprintf(error, cap, "ffmpeg stopped reading: %s", n < 0 ? strerror(errno) : "closed");
            return false;
        }
        p += n;
        len -= (usize)n;
    }
    return true;
}

// The video encoder ffmpeg has: H.264 when it was built with it, else MPEG-4 part 2, which
// every ffmpeg has and QuickTime plays.
static bool has_x264(const char *program) {
    usize cap = 1 << 20, len = 0;
    char *out = malloc(cap), err[64];
    if (!out) return false;
    char *argv[] = {(char *)program, "-hide_banner", "-encoders", NULL};
    int code = process_capture(argv, out, cap - 1, &len, err, sizeof err, 10000);
    out[code == 0 ? len : 0] = 0;
    bool found = strstr(out, " libx264 ") != NULL;
    free(out);
    return found;
}

Ffmpeg *ffmpeg_open(const char *program, const char *path, u32 width, u32 height, u32 fps,
                    bool audio, u32 rate, const char *log_path, char *error, usize cap) {
    bool x264 = has_x264(program);
    char *argv[40];
    int n = 0;
    argv[n++] = (char *)program;
    argv[n++] = "-hide_banner";
    argv[n++] = "-loglevel";
    argv[n++] = "error";
    argv[n++] = "-y";
    argv[n++] = "-f";
    argv[n++] = "matroska";
    argv[n++] = "-i";
    argv[n++] = "pipe:0";
    argv[n++] = "-c:v";
    if (x264) {
        argv[n++] = "libx264";
        argv[n++] = "-preset";
        argv[n++] = "veryfast";
        argv[n++] = "-crf";
        argv[n++] = "20";
    } else {
        argv[n++] = "mpeg4";
        argv[n++] = "-q:v";
        argv[n++] = "3";
    }
    argv[n++] = "-pix_fmt";
    argv[n++] = "yuv420p";
    // Keep the frames' own times: one is written only when something changed.
    argv[n++] = "-fps_mode";
    argv[n++] = "passthrough";
    if (audio) {
        argv[n++] = "-c:a";
        argv[n++] = "aac";
        argv[n++] = "-b:a";
        argv[n++] = "64k";
    }
    argv[n++] = "-movflags";
    argv[n++] = "+faststart";
    argv[n++] = (char *)path;
    argv[n] = NULL;

    int fds[2];
    if (!socket_pair(fds)) {
        snprintf(error, cap, "cannot start ffmpeg: %s", strerror(errno));
        return NULL;
    }
    int pid = process_start_on(argv, fds[1], log_path);
    close(fds[1]);
    if (pid < 0) {
        snprintf(error, cap, "cannot start %s: %s", program, strerror(errno));
        close(fds[0]);
        return NULL;
    }
    Ffmpeg *f = calloc(1, sizeof *f);
    ASSERT(f);
    f->fd = fds[0];
    f->pid = pid;
    f->frame_bytes = (usize)width * height * 4;
    f->audio = audio;
    f->rate = rate ? rate : 1;
    mkv_begin(&f->head, width, height, fps, audio, rate);
    if (!send_all(f, f->head.items, f->head.len, error, cap)) {
        close(f->fd);
        process_end(f->pid, 1000);
        array_free(&f->head);
        free(f);
        return NULL;
    }
    return f;
}

static bool block(Ffmpeg *f, u32 track, u64 pts_ns, const void *data, usize len, char *error,
                  usize cap) {
    array_clear(&f->head);
    mkv_block_header(&f->head, track, pts_ns, len);
    return send_all(f, f->head.items, f->head.len, error, cap) &&
           send_all(f, data, len, error, cap);
}

bool ffmpeg_frame(Ffmpeg *f, const u8 *bgra, u64 pts_ns, char *error, usize cap) {
    return block(f, MKV_TRACK_VIDEO, pts_ns, bgra, f->frame_bytes, error, cap);
}

bool ffmpeg_audio(Ffmpeg *f, const i16 *samples, usize n, u64 at, char *error, usize cap) {
    if (!f->audio || !n) return true;
    // Little-endian, as the track says; every system Wye builds on is.
    return block(f, MKV_TRACK_AUDIO, at * 1000000000ull / f->rate, samples, n * 2, error, cap);
}

bool ffmpeg_finish(Ffmpeg *f, u64 end_ns, char *error, usize cap) {
    UNUSED(end_ns); // the writer sent the last frame again at the end
    close(f->fd);   // the end of the stream: ffmpeg finishes the file and leaves
    int code = -1;
    bool ended = false;
    // A long recording takes ffmpeg a moment to finish: up to two minutes.
    for (u32 waited = 0; waited < 120000 && !(ended = process_ended(f->pid, &code)); waited += 10)
        os_sleep_ms(10);
    if (!ended) process_end(f->pid, 1000);
    bool ok = ended && code == 0;
    if (!ok)
        snprintf(error, cap, ended ? "ffmpeg failed (exit code %d)" : "ffmpeg did not finish",
                 code);
    array_free(&f->head);
    free(f);
    return ok;
}
