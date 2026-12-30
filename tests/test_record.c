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
    // The hour shows from 60 minutes on, not a second before or after.
    record_elapsed_text(3599 * 1000 * MS, t, sizeof t);
    CHECK_STR(str_from_cstr(t), S("59:59"));
    record_elapsed_text(3600 * 1000 * MS, t, sizeof t);
    CHECK_STR(str_from_cstr(t), S("1:00:00"));
}

TEST(record_file_name_with_slashes_at_the_end) {
    char name[256];
    record_file_name(name, sizeof name, "/tmp//", 2026, 1, 2, 3, 4, 5, 0);
    CHECK_STR(str_from_cstr(name), S("/tmp/Wye Recording 2026-01-02 at 03.04.05.mp4"));
}

// --- the edges of the clock and the geometry ---------------------------------------------

TEST(record_clock_edges) {
    RecordClock c;
    // A clock that went back before the start: no time, not a wrapped one.
    record_clock_start(&c, 100 * MS, 30);
    CHECK_EQ(record_clock_media_ns(&c, 50 * MS), 0);
    // A period is a whole second over the rate.
    record_clock_start(&c, 0, 10);
    CHECK_EQ(record_clock_period_ns(&c), 100 * MS);
    record_clock_start(&c, 0, 50);
    CHECK_EQ(record_clock_period_ns(&c), 20 * MS);
}

TEST(record_clock_wait_counts_from_the_last_slot) {
    RecordClock c;
    record_clock_start(&c, 0, 10); // 100 ms slots
    u64 pts;
    CHECK(record_clock_frame(&c, 0, &pts));
    CHECK(record_clock_frame(&c, 140 * MS, &pts)); // in the second slot
    CHECK(!record_clock_frame(&c, 150 * MS, &pts));
    CHECK_EQ(record_clock_wait_ms(&c, 150 * MS, 1000), 50); // the third slot starts at 200 ms
    // Rounded up to the next millisecond: 1 ms and 1 ns is 2 ms.
    CHECK_EQ(record_clock_wait_ms(&c, 200 * MS - 1000001, 1000), 2);
}

TEST(record_clock_pause_forgets_a_frame_owed) {
    RecordClock c;
    record_clock_start(&c, 0, 10);
    u64 pts;
    CHECK(record_clock_frame(&c, 0, &pts));
    CHECK(!record_clock_frame(&c, 30 * MS, &pts));
    CHECK(c.owed);
    record_clock_pause(&c, 40 * MS);
    record_clock_pause(&c, 500 * MS);
    // Resuming writes a frame anyway; nothing is waited for before it.
    CHECK(!c.owed);
    CHECK_EQ(record_clock_wait_ms(&c, 510 * MS, 1000), 1000);
}

TEST(record_clock_audio_slack_is_a_quarter_second) {
    RecordClock c;
    u64 silence;
    // At 1 s, 16000 samples are due; 4000 of them (250 ms) may be missing without silence.
    record_clock_start(&c, 0, 30);
    CHECK_EQ(record_clock_audio(&c, 1000 * MS, 12000, &silence), 0);
    CHECK_EQ(silence, 0);
    record_clock_start(&c, 0, 30);
    CHECK_EQ(record_clock_audio(&c, 1000 * MS, 11999, &silence), 4001);
    CHECK_EQ(silence, 4001);
}

TEST(record_geometry_edges) {
    // The smallest crop that can be encoded is 2 x 2, and nothing is all zeros.
    RecordRect r = record_crop((RecordRect){4, 6, 2, 2}, 100, 100);
    CHECK(r.x == 4 && r.y == 6 && r.w == 2 && r.h == 2);
    r = record_crop((RecordRect){4, 6, 1, 1}, 100, 100);
    CHECK(r.x == 0 && r.y == 0 && r.w == 0 && r.h == 0);
    // A size that makes no sense still gives the smallest video, with a sane height.
    i32 w, h;
    record_video_size(-4, 5000, &w, &h);
    CHECK_EQ(w, 2);
    CHECK_EQ(h, 2160);
    record_video_size(5000, -4, &w, &h);
    CHECK_EQ(w, 3840);
    CHECK_EQ(h, 2);
    // Nothing to fit: all zeros, whichever side is missing.
    i32 bad[4][4] = {{0, 10, 10, 10}, {10, 0, 10, 10}, {10, 10, 0, 10}, {10, 10, 10, 0}};
    for (int i = 0; i < 4; i++) {
        r = record_fit(bad[i][0], bad[i][1], bad[i][2], bad[i][3]);
        CHECK(r.x == 0 && r.y == 0 && r.w == 0 && r.h == 0);
    }
}

TEST(record_blit_bilinear_values) {
    const u8 fill[4] = {7, 8, 9, 10};
    // Twice as wide: a source pixel's centre falls at a quarter and three quarters between
    // two output pixels. Each channel its own values, so that none is taken for another.
    u8 src[2 * 1 * 4] = {0, 255, 40, 200, 255, 0, 80, 100};
    u8 dst[4 * 2 * 4];
    record_blit(src, 2, 1, 8, dst, 4, 2, fill);
    static const u8 want_row[16] = {0,   255, 40, 200, 64,  191, 50, 175,
                                    191, 64,  70, 125, 255, 0,   80, 100};
    for (int y = 0; y < 2; y++)
        for (int i = 0; i < 16; i++) CHECK_EQ(dst[y * 16 + i], want_row[i]);
    // Twice as tall: the same between rows.
    u8 col[1 * 2 * 4] = {0, 255, 40, 200, 255, 0, 80, 100};
    u8 tall[2 * 4 * 4];
    record_blit(col, 1, 2, 4, tall, 2, 4, fill);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 2; x++)
            for (int ch = 0; ch < 4; ch++)
                CHECK_EQ(tall[(y * 2 + x) * 4 + ch], want_row[y * 4 + ch]);
    // Half as wide: two pixels averaged, rounded to the nearest.
    u8 row4[4 * 1 * 4] = {0, 0, 0, 0, 101, 101, 101, 101, 200, 200, 200, 200, 251, 251, 251, 251};
    u8 half[2 * 1 * 4];
    record_blit(row4, 4, 1, 16, half, 2, 1, fill);
    CHECK_EQ(half[0], 51);
    CHECK_EQ(half[4], 226);
    // One pixel wide in the video: the picture, not the fill.
    u8 one[1 * 8 * 4];
    memset(one, 33, sizeof one);
    u8 out[4 * 4 * 4];
    record_blit(one, 1, 8, 4, out, 4, 4, fill);
    CHECK_EQ(out[(0 * 4 + 1) * 4], 33);
    CHECK_EQ(out[(0 * 4 + 0) * 4], 7);
    CHECK_EQ(out[(0 * 4 + 2) * 4], 7);
    // A picture of nothing: only the fill.
    memset(out, 0, sizeof out);
    record_blit(one, 0, 8, 4, out, 4, 4, fill);
    for (int i = 0; i < 16; i++) CHECK_EQ(out[i * 4 + 3], 10);
}

// Bilinear in both directions, from a reference in doubles: every pixel within one of it.
TEST(record_blit_matches_a_reference) {
    enum { SW = 3, SH = 3, DW = 7, DH = 7 };
    u8 src[SW * SH * 4], dst[DW * DH * 4];
    for (int y = 0; y < SH; y++)
        for (int x = 0; x < SW; x++)
            for (int ch = 0; ch < 4; ch++)
                src[(y * SW + x) * 4 + ch] = (u8)((x * 97 + y * 41 + ch * 53) % 256);
    const u8 fill[4] = {0, 0, 0, 0};
    record_blit(src, SW, SH, SW * 4, dst, DW, DH, fill);
    int wrong = 0;
    for (int y = 0; y < DH; y++)
        for (int x = 0; x < DW; x++) {
            f64 fx = CLAMP((x + 0.5) * SW / DW - 0.5, 0.0, SW - 1.0);
            f64 fy = CLAMP((y + 0.5) * SH / DH - 0.5, 0.0, SH - 1.0);
            int x0 = (int)fx, y0 = (int)fy, x1 = MIN(x0 + 1, SW - 1), y1 = MIN(y0 + 1, SH - 1);
            f64 tx = fx - x0, ty = fy - y0;
            for (int ch = 0; ch < 4; ch++) {
#define AT(X, Y) ((f64)src[((Y) * SW + (X)) * 4 + ch])
                f64 top = AT(x0, y0) + (AT(x1, y0) - AT(x0, y0)) * tx;
                f64 bottom = AT(x0, y1) + (AT(x1, y1) - AT(x0, y1)) * tx;
#undef AT
                f64 want = top + (bottom - top) * ty;
                f64 got = dst[(y * DW + x) * 4 + ch];
                if (got < want - 1 || got > want + 1) wrong++;
            }
        }
    CHECK_EQ(wrong, 0);
}

// The arrow as record.c draws it, kept here to check every pixel of it.
static const char *const k_arrow[] = {
    "X...........", "XX..........", "XoX.........", "XooX........", "XoooX.......",
    "XooooX......", "XoooooX.....", "XooooooX....", "XoooooooX...", "XooooooooX..",
    "XoooooooooX.", "XooooooXXXXX", "XoooXooX....", "XooX.XooX...", "XoX..XooX...",
    "XX....XooX..", "X.....XooX..", ".......XooX.", ".......XXX..",
};

// What a pixel of a 40 x 40 picture holds once the arrow is drawn at (x0, y0), `scale` times
// its size, over a picture of 77s: -1 for untouched, else the grey it was given.
static int arrow_at(int px, int py, int x0, int y0, int scale) {
    if (px < x0 || py < y0) return -1;
    int tx = (px - x0) / scale, ty = (py - y0) / scale;
    if (ty >= 19 || tx >= 12) return -1;
    char c = k_arrow[ty][tx];
    return c == '.' ? -1 : c == 'X' ? 0 : 255;
}

TEST(record_pointer_every_pixel) {
    static const int cases[][3] = {{10, 10, 1}, {30, 25, 2}, {-5, -7, 1}, {-3, 2, 2}, {0, 0, 1}};
    u8 px[40 * 40 * 4];
    for (usize k = 0; k < ARRAY_LEN(cases); k++) {
        memset(px, 77, sizeof px);
        int x0 = cases[k][0], y0 = cases[k][1], s = cases[k][2];
        record_draw_pointer(px, 40, 40, (f32)x0, (f32)y0, (f32)s);
        int wrong = 0;
        for (int y = 0; y < 40; y++)
            for (int x = 0; x < 40; x++) {
                int want = arrow_at(x, y, x0, y0, s);
                const u8 *p = px + (y * 40 + x) * 4;
                if (want < 0 ? (p[0] != 77 || p[1] != 77 || p[2] != 77 || p[3] != 77)
                             : (p[0] != want || p[1] != want || p[2] != want || p[3] != 255))
                    wrong++;
            }
        CHECK_EQ(wrong, 0);
    }
    memset(px, 77, sizeof px);
    record_draw_pointer(px, 40, 40, 5, 5, 0); // no size: nothing
    record_draw_pointer(px, 40, 40, 5, 5, -1);
    for (usize i = 0; i < sizeof px; i++)
        if (px[i] != 77) {
            CHECK(false);
            break;
        }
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

// The bytes the real ffmpeg was shown to read (make smoke-record, record_check --synthetic):
// any change to an element, its ID, its size or its value must be made on purpose, and
// checked against ffmpeg again.
static const u8 k_head_audio[] = {
    0x1a, 0x45, 0xdf, 0xa3, 0xa3, 0x42, 0x86, 0x81, 0x01, 0x42, 0xf7, 0x81, 0x01, 0x42, 0xf2, 0x81,
    0x04, 0x42, 0xf3, 0x81, 0x08, 0x42, 0x82, 0x88, 0x6d, 0x61, 0x74, 0x72, 0x6f, 0x73, 0x6b, 0x61,
    0x42, 0x87, 0x81, 0x04, 0x42, 0x85, 0x81, 0x02, 0x18, 0x53, 0x80, 0x67, 0x01, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x15, 0x49, 0xa9, 0x66, 0x92, 0x2a, 0xd7, 0xb1, 0x82, 0x03, 0xe8, 0x4d,
    0x80, 0x83, 0x57, 0x79, 0x65, 0x57, 0x41, 0x83, 0x57, 0x79, 0x65, 0x16, 0x54, 0xae, 0x6b, 0xe8,
    0xae, 0xb5, 0xd7, 0x81, 0x01, 0x73, 0xc5, 0x81, 0x01, 0x83, 0x81, 0x01, 0x9c, 0x81, 0x00, 0x86,
    0x8e, 0x56, 0x5f, 0x55, 0x4e, 0x43, 0x4f, 0x4d, 0x50, 0x52, 0x45, 0x53, 0x53, 0x45, 0x44, 0x23,
    0xe3, 0x83, 0x84, 0x01, 0xfc, 0xa0, 0x55, 0xe0, 0x8e, 0xb0, 0x81, 0x04, 0xba, 0x81, 0x02, 0x2e,
    0xb5, 0x24, 0x84, 0x42, 0x47, 0x52, 0x41, 0xae, 0xaf, 0xd7, 0x81, 0x02, 0x73, 0xc5, 0x81, 0x02,
    0x83, 0x81, 0x02, 0x9c, 0x81, 0x00, 0x86, 0x8d, 0x41, 0x5f, 0x50, 0x43, 0x4d, 0x2f, 0x49, 0x4e,
    0x54, 0x2f, 0x4c, 0x49, 0x54, 0xe1, 0x91, 0xb5, 0x88, 0x40, 0xcf, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x9f, 0x81, 0x01, 0x62, 0x64, 0x81, 0x10,
};
static const u8 k_head_video[] = {
    0x1a, 0x45, 0xdf, 0xa3, 0xa3, 0x42, 0x86, 0x81, 0x01, 0x42, 0xf7, 0x81, 0x01, 0x42, 0xf2, 0x81,
    0x04, 0x42, 0xf3, 0x81, 0x08, 0x42, 0x82, 0x88, 0x6d, 0x61, 0x74, 0x72, 0x6f, 0x73, 0x6b, 0x61,
    0x42, 0x87, 0x81, 0x04, 0x42, 0x85, 0x81, 0x02, 0x18, 0x53, 0x80, 0x67, 0x01, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0x15, 0x49, 0xa9, 0x66, 0x92, 0x2a, 0xd7, 0xb1, 0x82, 0x03, 0xe8, 0x4d,
    0x80, 0x83, 0x57, 0x79, 0x65, 0x57, 0x41, 0x83, 0x57, 0x79, 0x65, 0x16, 0x54, 0xae, 0x6b, 0xb8,
    0xae, 0xb6, 0xd7, 0x81, 0x01, 0x73, 0xc5, 0x81, 0x01, 0x83, 0x81, 0x01, 0x9c, 0x81, 0x00, 0x86,
    0x8e, 0x56, 0x5f, 0x55, 0x4e, 0x43, 0x4f, 0x4d, 0x50, 0x52, 0x45, 0x53, 0x53, 0x45, 0x44, 0x23,
    0xe3, 0x83, 0x83, 0xfe, 0x50, 0x2a, 0xe0, 0x90, 0xb0, 0x82, 0x05, 0x00, 0xba, 0x82, 0x02, 0xd0,
    0x2e, 0xb5, 0x24, 0x84, 0x42, 0x47, 0x52, 0x41,
};
static const u8 k_block_video[] = {
    0x1f, 0x43, 0xb6, 0x75, 0xab, 0xe7, 0x83, 0x12, 0xd6, 0x87, 0xa3, 0xa4, 0x81, 0x00, 0x00, 0x80,
};
static const u8 k_block_audio[] = {
    0x1f, 0x43, 0xb6, 0x75, 0x41, 0x4a, 0xe7, 0x81, 0x00, 0xa3, 0x41, 0x44, 0x82, 0x00, 0x00, 0x80,
};

static bool bytes_are(ByteBuf *b, const u8 *want, usize n) {
    bool same = b->len == n && !memcmp(b->items, want, n);
    array_clear(b);
    return same;
}

// The value of the first DefaultDuration in a stream's header.
static u64 default_duration(const ByteBuf *b) {
    for (usize i = 0; i + 4 < b->len; i++)
        if (b->items[i] == 0x23 && b->items[i + 1] == 0xE3 && b->items[i + 2] == 0x83) {
            usize n = b->items[i + 3] & 0x7F;
            u64 v = 0;
            for (usize k = 0; k < n && i + 4 + k < b->len; k++) v = v << 8 | b->items[i + 4 + k];
            return v;
        }
    return 0;
}

TEST(mkv_frame_lasts_one_period) {
    ByteBuf b = {0};
    static const u32 rates[] = {10, 11, 13, 24, 30, 60};
    for (usize i = 0; i < ARRAY_LEN(rates); i++) {
        array_clear(&b);
        mkv_begin(&b, 4, 2, rates[i], false, 16000);
        CHECK_EQ(default_duration(&b), 1000000000ull / rates[i]);
    }
    array_free(&b);
}

TEST(mkv_bytes_as_ffmpeg_reads_them) {
    ByteBuf b = {0};
    mkv_begin(&b, 4, 2, 30, true, 16000);
    CHECK(bytes_are(&b, k_head_audio, sizeof k_head_audio));
    mkv_begin(&b, 1280, 720, 60, false, 16000);
    CHECK(bytes_are(&b, k_head_video, sizeof k_head_video));
    mkv_block_header(&b, MKV_TRACK_VIDEO, 1234567890ull, 32);
    CHECK(bytes_are(&b, k_block_video, sizeof k_block_video));
    mkv_block_header(&b, MKV_TRACK_AUDIO, 0, 320);
    CHECK(bytes_are(&b, k_block_audio, sizeof k_block_audio));
    array_free(&b);
    // A size too large for eight bytes still takes eight, never a ninth.
    u8 size[9] = {0};
    CHECK_EQ(mkv_write_size(size, ((u64)1 << 56) - 1), 8);
    CHECK_EQ(size[0], 0x01);
    CHECK_EQ(size[8], 0);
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
    CHECK(test_temp_dir(out) != NULL);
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
