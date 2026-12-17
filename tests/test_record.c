// Screen recording without the screen: the clock, the crop and the sizes, the pictures, the
// names, the Matroska stream and the writer, against tests/fake_ffmpeg.c and, on macOS, the
// system's encoder.
#include "test.h"

#include "platform/os.h"
#include "platform/record.h"
#include "record/mkv.h"
#include "record/record.h"
#include "record/writer.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MS 1000000ull

// --- the clock ---------------------------------------------------------------------------

TEST(record_clock_first_frame_at_zero) {
    RecordClock c;
    record_clock_start(&c, 5000 * MS, 30);
    CHECK_EQ(c.state, RECORD_RECORDING);
    u64 pts = 99;
    CHECK(record_clock_frame(&c, 5004 * MS, &pts));
    CHECK_EQ(pts, 0);
    CHECK_EQ(c.frames, 1);
}

TEST(record_clock_fps_is_clamped) {
    RecordClock c;
    record_clock_start(&c, 0, 1);
    CHECK_EQ(c.fps, RECORD_FPS_MIN);
    record_clock_start(&c, 0, 500);
    CHECK_EQ(c.fps, RECORD_FPS_MAX);
    record_clock_start(&c, 0, 24);
    CHECK_EQ(c.fps, 24);
}

TEST(record_clock_one_frame_a_slot) {
    RecordClock c;
    record_clock_start(&c, 0, 30); // a slot is 33.3 ms
    u64 pts;
    CHECK(record_clock_frame(&c, 0, &pts));
    CHECK(!record_clock_frame(&c, 16 * MS, &pts)); // 60 Hz: every other frame
    CHECK(c.owed);
    CHECK_EQ(c.skipped, 1);
    CHECK(record_clock_frame(&c, 34 * MS, &pts));
    CHECK_EQ(pts, 34 * MS);
    CHECK(!c.owed);
    CHECK(!record_clock_frame(&c, 50 * MS, &pts));
    CHECK(record_clock_frame(&c, 67 * MS, &pts));
    CHECK_EQ(c.frames, 3);
}

TEST(record_clock_wait_for_owed_frame) {
    RecordClock c;
    record_clock_start(&c, 0, 10); // 100 ms slots
    u64 pts;
    CHECK_EQ(record_clock_wait_ms(&c, 0, 500), 500); // nothing owed
    CHECK(record_clock_frame(&c, 0, &pts));
    CHECK(!record_clock_frame(&c, 30 * MS, &pts));
    CHECK_EQ(record_clock_wait_ms(&c, 30 * MS, 500), 70);
    CHECK_EQ(record_clock_wait_ms(&c, 30 * MS, 20), 20);
    CHECK_EQ(record_clock_wait_ms(&c, 120 * MS, 500), 0);
    record_clock_pause(&c, 40 * MS);
    CHECK_EQ(record_clock_wait_ms(&c, 50 * MS, 500), 500); // paused: nothing is due
}

TEST(record_clock_pause_takes_time_out) {
    RecordClock c;
    record_clock_start(&c, 1000 * MS, 30);
    u64 pts;
    CHECK(record_clock_frame(&c, 1000 * MS, &pts));
    CHECK_EQ(record_clock_media_ns(&c, 1500 * MS), 500 * MS);
    CHECK_EQ(record_clock_pause(&c, 1500 * MS), RECORD_PAUSED);
    CHECK_EQ(record_clock_media_ns(&c, 9000 * MS), 500 * MS);
    CHECK(!record_clock_frame(&c, 2000 * MS, &pts)); // nothing while paused
    CHECK_EQ(record_clock_pause(&c, 4500 * MS), RECORD_RECORDING);
    CHECK_EQ(record_clock_media_ns(&c, 4600 * MS), 600 * MS);
    CHECK(record_clock_frame(&c, 4600 * MS, &pts));
    CHECK_EQ(pts, 600 * MS);
    CHECK_EQ(record_clock_stop(&c, 5000 * MS), 1000 * MS);
    CHECK_EQ(c.state, RECORD_FINISHING);
    CHECK(!record_clock_frame(&c, 5100 * MS, &pts));
    CHECK_EQ(record_clock_media_ns(&c, 9999 * MS), 1000 * MS);
}

TEST(record_clock_frame_after_resuming) {
    RecordClock c;
    record_clock_start(&c, 0, 30);
    u64 pts;
    CHECK(record_clock_frame(&c, 0, &pts));
    CHECK(record_clock_frame(&c, 40 * MS, &pts));
    record_clock_pause(&c, 40 * MS);
    record_clock_pause(&c, 900 * MS);
    // The same media time as the last frame: written all the same, just after it.
    CHECK(record_clock_frame(&c, 900 * MS, &pts));
    CHECK_EQ(pts, 40 * MS + 1000);
    CHECK(!record_clock_frame(&c, 905 * MS, &pts)); // then one a slot again
    CHECK(record_clock_frame(&c, 1000 * MS, &pts));
    CHECK_EQ(pts, 140 * MS);
}

TEST(record_clock_stop_while_paused) {
    RecordClock c;
    record_clock_start(&c, 0, 30);
    record_clock_pause(&c, 200 * MS);
    CHECK_EQ(record_clock_stop(&c, 900 * MS), 200 * MS);
    CHECK_EQ(record_clock_pause(&c, 1000 * MS), RECORD_FINISHING); // no resuming a stopped one
    RecordClock idle = {0};
    CHECK_EQ(record_clock_media_ns(&idle, 1000 * MS), 0);
    CHECK_EQ(record_clock_stop(&idle, 1000 * MS), 0);
    CHECK_EQ(idle.state, RECORD_IDLE);
}

TEST(record_clock_audio_keeps_step) {
    RecordClock c;
    record_clock_start(&c, 0, 30);
    u64 silence;
    // In time: no silence, the samples follow each other.
    CHECK_EQ(record_clock_audio(&c, 100 * MS, 1600, &silence), 0);
    CHECK_EQ(silence, 0);
    CHECK_EQ(record_clock_audio(&c, 200 * MS, 1600, &silence), 1600);
    CHECK_EQ(silence, 0);
    // A little late (within the slack): still none.
    CHECK_EQ(record_clock_audio(&c, 500 * MS, 1600, &silence), 3200);
    CHECK_EQ(silence, 0);
    // A second behind: made up with silence, up to now.
    u64 at = record_clock_audio(&c, 2000 * MS, 1600, &silence);
    CHECK_EQ(silence, 2000 * 16 - 4800 - 1600);
    CHECK_EQ(at, 4800 + silence);
    CHECK_EQ(c.samples, 2000 * 16);
}

// --- geometry ----------------------------------------------------------------------------

TEST(record_crop_inside_and_even) {
    RecordRect r = record_crop((RecordRect){10, 20, 301, 201}, 1000, 800);
    CHECK_EQ(r.x, 10);
    CHECK_EQ(r.y, 20);
    CHECK_EQ(r.w, 300);
    CHECK_EQ(r.h, 200);
    r = record_crop((RecordRect){-10, -5, 2000, 2000}, 1001, 799);
    CHECK_EQ(r.x, 0);
    CHECK_EQ(r.y, 0);
    CHECK_EQ(r.w, 1000);
    CHECK_EQ(r.h, 798);
    r = record_crop((RecordRect){5, 5, 1, 100}, 1000, 800);
    CHECK_EQ(r.w, 0);
    r = record_crop((RecordRect){990, 5, 100, 100}, 1000, 800);
    CHECK_EQ(r.w, 10);
    r = record_crop((RecordRect){999, 5, 100, 100}, 1000, 800);
    CHECK_EQ(r.w, 0);
    CHECK_EQ(r.h, 0);
}

TEST(record_video_size_fits_the_encoder) {
    i32 w, h;
    record_video_size(2560, 1600, &w, &h);
    CHECK_EQ(w, 2560);
    CHECK_EQ(h, 1600);
    record_video_size(5120, 2880, &w, &h);
    CHECK_EQ(w, 3840);
    CHECK_EQ(h, 2160);
    record_video_size(6000, 1000, &w, &h);
    CHECK_EQ(w, 3840);
    CHECK_EQ(h, 640);
    record_video_size(1001, 3001, &w, &h);
    CHECK(w <= RECORD_MAX_W && h <= RECORD_MAX_H && w % 2 == 0 && h % 2 == 0);
    CHECK_EQ(h, 2160);
    record_video_size(0, 1, &w, &h);
    CHECK_EQ(w, 2);
    CHECK_EQ(h, 2);
}

TEST(record_fit_centres_with_bars) {
    RecordRect r = record_fit(400, 300, 400, 300);
    CHECK(r.x == 0 && r.y == 0 && r.w == 400 && r.h == 300);
    r = record_fit(200, 300, 400, 300); // narrower: bars at the sides
    CHECK_EQ(r.w, 200);
    CHECK_EQ(r.h, 300);
    CHECK_EQ(r.x, 100);
    CHECK_EQ(r.y, 0);
    r = record_fit(800, 300, 400, 300); // wider: bars above and below
    CHECK_EQ(r.w, 400);
    CHECK_EQ(r.h, 150);
    CHECK_EQ(r.y, 75);
    r = record_fit(0, 300, 400, 300);
    CHECK_EQ(r.w, 0);
}

TEST(record_blit_copies_and_scales) {
    // The same size: rows copied from a picture with a wider stride.
    u8 src[4 * 3 * 4], dst[2 * 3 * 4];
    for (int i = 0; i < (int)sizeof src; i++) src[i] = (u8)i;
    const u8 fill[4] = {1, 2, 3, 255};
    record_blit(src, 2, 3, 4 * 4, dst, 2, 3, fill);
    CHECK_EQ(dst[0], 0);
    CHECK_EQ(dst[8], 16);
    CHECK_EQ(dst[23], 16 * 2 + 7);
    // Half the size: each pixel the average of four.
    u8 big[4 * 4 * 4], half[2 * 2 * 4];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            for (int c = 0; c < 4; c++) big[(y * 4 + x) * 4 + c] = (u8)((x + y) % 2 ? 200 : 100);
    record_blit(big, 4, 4, 16, half, 2, 2, fill);
    for (int i = 0; i < 16; i++) CHECK_EQ(half[i], 150);
    // Another shape: bars of the fill colour.
    u8 tall[2 * 4 * 4], wide[4 * 2 * 4];
    memset(tall, 9, sizeof tall);
    record_blit(tall, 2, 4, 8, wide, 4, 2, fill);
    CHECK_EQ(wide[0], 1); // the left bar
    CHECK_EQ(wide[3], 255);
    CHECK_EQ(wide[4 * 1 + 0], 9); // the picture, in the middle
    CHECK_EQ(wide[4 * 3 + 2], 3); // the right bar
}

TEST(record_pointer_drawn_at_its_tip) {
    u8 px[40 * 40 * 4];
    memset(px, 77, sizeof px);
    record_draw_pointer(px, 40, 40, 10, 10, 1);
    CHECK_EQ(px[(10 * 40 + 10) * 4], 0);       // the tip: outline
    CHECK_EQ(px[(15 * 40 + 11) * 4], 255);     // inside
    CHECK_EQ(px[(9 * 40 + 10) * 4], 77);       // above it, untouched
    CHECK_EQ(px[(10 * 40 + 12) * 4], 77);      // to its right, untouched
    CHECK_EQ(px[(10 * 40 + 10) * 4 + 3], 255); // opaque
    // Twice the size, cut by the edge without writing outside.
    memset(px, 77, sizeof px);
    record_draw_pointer(px, 40, 40, 30, 30, 2);
    CHECK_EQ(px[(39 * 40 + 30) * 4], 0);
    CHECK_EQ(px[(31 * 40 + 31) * 4], 0);
    record_draw_pointer(px, 40, 40, -5, -5, 1); // partly off the picture
    record_draw_pointer(px, 40, 40, 5, 5, 0);   // no size: nothing
}

// --- names -------------------------------------------------------------------------------

TEST(record_file_names) {
    char name[256];
    record_file_name(name, sizeof name, "/Users/a/Movies", 2026, 12, 7, 9, 5, 3, 0);
    CHECK_STR(str_from_cstr(name), S("/Users/a/Movies/Wye Recording 2026-12-07 at 09.05.03.mp4"));
    record_file_name(name, sizeof name, "/tmp/", 2026, 1, 2, 23, 59, 58, 1);
    CHECK_STR(str_from_cstr(name), S("/tmp/Wye Recording 2026-01-02 at 23.59.58 2.mp4"));
    record_file_name(name, sizeof name, "/", 2026, 1, 2, 3, 4, 5, 2);
    CHECK_STR(str_from_cstr(name), S("/Wye Recording 2026-01-02 at 03.04.05 3.mp4"));
    record_file_name(name, sizeof name, "", 2026, 1, 2, 3, 4, 5, 0);
    CHECK_STR(str_from_cstr(name), S("Wye Recording 2026-01-02 at 03.04.05.mp4"));
}

TEST(record_elapsed_texts) {
    char t[32];
    record_elapsed_text(0, t, sizeof t);
    CHECK_STR(str_from_cstr(t), S("0:00"));
    record_elapsed_text(7999 * MS, t, sizeof t);
    CHECK_STR(str_from_cstr(t), S("0:07"));
    record_elapsed_text(754 * 1000 * MS, t, sizeof t);
    CHECK_STR(str_from_cstr(t), S("12:34"));
    record_elapsed_text(3723 * 1000 * MS, t, sizeof t);
    CHECK_STR(str_from_cstr(t), S("1:02:03"));
}

// --- Matroska ----------------------------------------------------------------------------

TEST(mkv_sizes_round_trip) {
    static const u64 values[] = {0,     1,     126,      127,           128,
                                 16382, 16383, 1u << 20, 0xFFFFFFFFull, ((u64)1 << 56) - 2};
    static const usize lens[] = {1, 1, 1, 2, 2, 2, 3, 3, 5, 8};
    for (usize i = 0; i < ARRAY_LEN(values); i++) {
        u8 b[8];
        usize n = mkv_write_size(b, values[i]), len;
        u64 back;
        CHECK_EQ(n, lens[i]);
        CHECK(mkv_read_size(b, n, &back, &len));
        CHECK_EQ(back, values[i]);
        CHECK_EQ(len, n);
        CHECK(n == 1 || !mkv_read_size(b, n - 1, &back, &len)); // cut short
    }
    u8 zero = 0;
    u64 v;
    usize len;
    CHECK(!mkv_read_size(&zero, 1, &v, &len));
    CHECK(!mkv_read_size(&zero, 0, &v, &len));
}

// A reader of the stream mkv.c writes, for the tests: the blocks in order, by track and time.
typedef struct Block {
    u32 track;
    u64 us;
    usize len;
    const u8 *data;
} Block;

static u32 read_id(const u8 *p, usize cap, usize *len) {
    if (!cap) return 0;
    usize n = p[0] & 0x80 ? 1 : p[0] & 0x40 ? 2 : p[0] & 0x20 ? 3 : 4;
    if (n > cap) return 0;
    u32 id = 0;
    for (usize i = 0; i < n; i++) id = id << 8 | p[i];
    *len = n;
    return id;
}

static u64 read_uint(const u8 *p, usize n) {
    u64 v = 0;
    for (usize i = 0; i < n; i++) v = v << 8 | p[i];
    return v;
}

// Reads the blocks after the tracks; returns how many, or -1 when the stream is broken.
static int mkv_blocks(const u8 *s, usize len, Block *out, int cap, bool *has_codec) {
    usize at = 0, n;
    u64 size;
    u32 id = read_id(s, len, &n);
    if (id != 0x1A45DFA3) return -1;
    at += n;
    if (!mkv_read_size(s + at, len - at, &size, &n)) return -1;
    at += n + size;
    id = read_id(s + at, len - at, &n);
    if (id != 0x18538067) return -1;
    at += n + 8; // the unknown size
    int count = 0;
    while (at < len) {
        id = read_id(s + at, len - at, &n);
        if (!id) return -1;
        at += n;
        if (!mkv_read_size(s + at, len - at, &size, &n)) return -1;
        at += n;
        if (size > len - at) return -1;
        if (id == 0x1654AE6B) {
            Str tracks = {(const char *)s + at, size};
            *has_codec = str_find(tracks, S("V_UNCOMPRESSED")) != STR_NPOS &&
                         str_find(tracks, S("BGRA")) != STR_NPOS;
        } else if (id == 0x1F43B675) {
            const u8 *c = s + at;
            usize m, k;
            u64 inner;
            if (read_id(c, size, &m) != 0xE7 || !mkv_read_size(c + m, size - m, &inner, &k))
                return -1;
            u64 us = read_uint(c + m + k, inner);
            usize b = m + k + inner;
            if (read_id(c + b, size - b, &m) != 0xA3 ||
                !mkv_read_size(c + b + m, size - b - m, &inner, &k))
                return -1;
            const u8 *block = c + b + m + k;
            if (count < cap) out[count] = (Block){block[0] & 0x7F, us, inner - 4, block + 4};
            count++;
        }
        at += size;
    }
    return count;
}

TEST(mkv_stream_reads_back) {
    ByteBuf b = {0};
    mkv_begin(&b, 4, 2, 30, true, RECORD_AUDIO_RATE);
    u8 frame[4 * 2 * 4];
    memset(frame, 0xAB, sizeof frame);
    mkv_block_header(&b, MKV_TRACK_VIDEO, 0, sizeof frame);
    array_append(&b, frame, sizeof frame);
    i16 samples[3] = {1, -1, 300};
    mkv_block_header(&b, MKV_TRACK_AUDIO, 1500 * MS, sizeof samples);
    array_append(&b, (const u8 *)samples, sizeof samples);
    Block blocks[4];
    bool codec = false;
    CHECK_EQ(mkv_blocks(b.items, b.len, blocks, 4, &codec), 2);
    CHECK(codec);
    CHECK_EQ(blocks[0].track, MKV_TRACK_VIDEO);
    CHECK_EQ(blocks[0].len, sizeof frame);
    CHECK_EQ(blocks[0].data[5], 0xAB);
    CHECK_EQ(blocks[1].track, MKV_TRACK_AUDIO);
    CHECK_EQ(blocks[1].us, 1500000);
    CHECK_EQ(blocks[1].len, 6);
    CHECK(!memcmp(blocks[1].data, samples, 6));
    array_free(&b);
}

// --- the writer --------------------------------------------------------------------------

static void temp_dir(char *out, usize cap) {
    snprintf(out, cap, "/tmp/wye-record-XXXXXX");
    CHECK(mkdtemp(out) != NULL);
}

static atomic_int g_wakes;

static void count_wake(void *user) {
    UNUSED(user);
    atomic_fetch_add(&g_wakes, 1);
}

static bool wait_done(RecordWriter *w) {
    for (int i = 0; i < 3000 && !record_writer_done(w); i++) os_sleep_ms(5);
    return record_writer_done(w);
}

TEST(record_writer_through_ffmpeg) {
    char dir[64], path[128], error[256] = "";
    temp_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/a.mp4", dir);
    atomic_store(&g_wakes, 0);
    RecordWriterOptions o = {.path = path,
                             .width = 4,
                             .height = 2,
                             .fps = 30,
                             .audio = true,
                             .backend = RECORD_BACKEND_FFMPEG,
                             .ffmpeg = WYE_FAKE_FFMPEG,
                             .wake = count_wake};
    CHECK_STR(str_from_cstr(
                  record_backend_name(RECORD_BACKEND_FFMPEG, WYE_FAKE_FFMPEG, error, sizeof error)),
              S("ffmpeg"));
    RecordWriter *w = record_writer_start(&o, error, sizeof error);
    CHECK(w != NULL);
    if (!w) return;
    for (u32 i = 0; i < 3; i++) {
        u8 *buf = record_writer_buffer(w);
        CHECK(buf != NULL);
        if (!buf) continue;
        memset(buf, (int)(10 + i), 4 * 2 * 4);
        record_writer_frame(w, buf, i * 100 * MS);
        i16 s[160] = {0};
        record_writer_audio(w, s, ARRAY_LEN(s), i * 1600);
    }
    record_writer_finish(w, 1000 * MS);
    CHECK(wait_done(w));
    CHECK(!record_writer_failed(w, error, sizeof error));
    CHECK(record_writer_buffer(w) == NULL); // finished: no more frames
    record_writer_free(w);
    CHECK(atomic_load(&g_wakes) >= 1);

    ArenaMark scratch = scratch_begin(NULL);
    Str file;
    CHECK(os_read_file(scratch.arena, path, &file));
    Block blocks[16];
    bool codec = false;
    int n = mkv_blocks((const u8 *)file.ptr, file.len, blocks, 16, &codec);
    CHECK(codec);
    CHECK_EQ(n, 7); // three frames, three runs of samples, the last frame again before the end
    u32 video = 0;
    u64 last_us = 0;
    for (int i = 0; i < MIN(n, 16); i++) {
        if (blocks[i].track != MKV_TRACK_VIDEO) continue;
        CHECK(video == 0 || blocks[i].us > last_us);
        last_us = blocks[i].us;
        video++;
    }
    CHECK_EQ(video, 4);
    CHECK_EQ(last_us, 966666);           // one period (33.3 ms) before the end: it lasts one period
    CHECK_EQ(blocks[n - 1].data[0], 12); // the last frame's pixels
    scratch_end(scratch);
    unlink(path);
    rmdir(dir);
}

TEST(record_writer_ffmpeg_that_refuses) {
    char dir[64], path[128], error[256] = "";
    temp_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/refuse.mp4", dir);
    RecordWriterOptions o = {.path = path,
                             .width = 64,
                             .height = 64,
                             .fps = 30,
                             .backend = RECORD_BACKEND_FFMPEG,
                             .ffmpeg = WYE_FAKE_FFMPEG};
    RecordWriter *w = record_writer_start(&o, error, sizeof error);
    if (w) {
        // It left: a frame or the end finds the pipe closed.
        for (int i = 0; i < 40; i++) {
            u8 *buf = record_writer_buffer(w);
            if (buf) record_writer_frame(w, buf, (u64)i * 100 * MS);
            os_sleep_ms(2);
        }
        record_writer_finish(w, 5000 * MS);
        CHECK(wait_done(w));
        CHECK(record_writer_failed(w, error, sizeof error));
        CHECK(error[0] != 0);
        record_writer_free(w);
    } else {
        CHECK(error[0] != 0);
    }
    rmdir(dir);
}

TEST(record_writer_refuses_odd_sizes_and_missing_ffmpeg) {
    char error[256] = "";
    RecordWriterOptions o = {.path = "/tmp/never.mp4",
                             .width = 5,
                             .height = 4,
                             .backend = RECORD_BACKEND_FFMPEG,
                             .ffmpeg = WYE_FAKE_FFMPEG};
    CHECK(record_writer_start(&o, error, sizeof error) == NULL);
    CHECK(strstr(error, "even") != NULL);
    o.width = 4;
    o.ffmpeg = "/nonexistent/wye-no-ffmpeg";
    CHECK(record_writer_start(&o, error, sizeof error) == NULL);
    CHECK(strstr(error, "ffmpeg") != NULL);
    CHECK(record_backend_name(RECORD_BACKEND_FFMPEG, "/nonexistent/wye-no-ffmpeg", error,
                              sizeof error) == NULL);
}

TEST(record_writer_drops_frames_when_full) {
    char dir[64], path[128], error[256] = "";
    temp_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/b.mp4", dir);
    RecordWriterOptions o = {.path = path,
                             .width = 2,
                             .height = 2,
                             .fps = 30,
                             .backend = RECORD_BACKEND_FFMPEG,
                             .ffmpeg = WYE_FAKE_FFMPEG};
    RecordWriter *w = record_writer_start(&o, error, sizeof error);
    CHECK(w != NULL);
    if (!w) return;
    // Buffers taken and never queued: the pool runs dry and the next frame is dropped.
    u32 got = 0;
    while (record_writer_buffer(w) && got < 100) got++;
    CHECK(got < 100);
    CHECK_EQ(record_writer_dropped(w), 1);
    record_writer_free(w); // gives up: nothing was written but the header
    unlink(path);
    rmdir(dir);
}

// The system's own encoder, where there is one: a short video with sound, read back as an
// .mp4 file.
TEST(record_writer_system_encoder) {
    if (!platform_video_available()) return;
    char dir[64], path[128], error[256] = "";
    temp_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/c.mp4", dir);
    RecordWriterOptions o = {
        .path = path, .width = 64, .height = 48, .fps = 30, .audio = true, .wake = count_wake};
    RecordWriter *w = record_writer_start(&o, error, sizeof error);
    CHECK(w != NULL);
    if (!w) {
        printf("  %s\n", error);
        return;
    }
    i16 tone[1600];
    for (int i = 0; i < 1600; i++) tone[i] = (i16)(i % 40 < 20 ? 4000 : -4000);
    for (u32 i = 0; i < 5; i++) {
        u8 *buf = NULL;
        for (int k = 0; k < 200 && !(buf = record_writer_buffer(w)); k++) os_sleep_ms(5);
        CHECK(buf != NULL);
        if (!buf) continue;
        memset(buf, (int)(i * 40), 64 * 48 * 4);
        record_writer_frame(w, buf, i * 100 * MS);
        record_writer_audio(w, tone, ARRAY_LEN(tone), (u64)i * 1600);
    }
    record_writer_finish(w, 600 * MS);
    CHECK(wait_done(w));
    bool failed = record_writer_failed(w, error, sizeof error);
    CHECK(!failed);
    if (failed) printf("  %s\n", error);
    record_writer_free(w);
    ArenaMark scratch = scratch_begin(NULL);
    Str file;
    CHECK(os_read_file(scratch.arena, path, &file));
    CHECK(file.len > 200);
    CHECK(file.len > 8 && !memcmp(file.ptr + 4, "ftyp", 4));
    CHECK(str_find(file, S("avc1")) != STR_NPOS); // H.264
    CHECK(str_find(file, S("mp4a")) != STR_NPOS); // AAC
    scratch_end(scratch);
    unlink(path);
    rmdir(dir);
}
