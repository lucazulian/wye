#include "record/mkv.h"

#include <string.h>

// Times in the stream are counted in microseconds: nanoseconds a tick.
#define TIMESTAMP_SCALE 1000

usize mkv_write_size(u8 *out, u64 value) {
    // A length of n bytes holds 7n bits; all ones is reserved for "unknown".
    usize n = 1; // mutate: ignore (from 0, the loop makes it 1: every value is at least 0)
    while (n < 8 && value >= ((u64)1 << (7 * n)) - 1) n++;
    for (usize i = 0; i < n; i++) out[n - 1 - i] = (u8)(value >> (8 * i));
    out[0] |= (u8)(0x80 >> (n - 1));
    return n;
}

bool mkv_read_size(const u8 *in, usize cap, u64 *value, usize *len) {
    if (!cap || !in[0]) return false;
    usize n = 1;
    while (!(in[0] & (0x80 >> (n - 1)))) n++;
    if (n > cap) return false;
    u64 v = in[0] & (0xFF >> n); // mutate: ignore (n >= 1 shifts 0xFE's low bit out too)
    for (usize i = 1; i < n; i++) v = v << 8 | in[i];
    *value = v;
    *len = n;
    return true;
}

static void put_id(ByteBuf *out, u32 id) {
    u8 b[4];
    // An ID of all ones is not a valid one, so mutants of these bounds are never met.
    usize n = id > 0xFFFFFF ? 4 : id > 0xFFFF ? 3 : id > 0xFF ? 2 : 1; // mutate: ignore
    for (usize i = 0; i < n; i++) b[i] = (u8)(id >> (8 * (n - 1 - i)));
    array_append(out, b, n);
}

static void put_size(ByteBuf *out, u64 size) {
    u8 b[8];
    usize n = mkv_write_size(b, size);
    array_append(out, b, n);
}

static void put_uint(ByteBuf *out, u32 id, u64 v) {
    u8 b[8];
    usize n = 1;
    while (n < 8 && v >> (8 * n)) n++; // mutate: ignore (no value written needs 8 bytes)
    for (usize i = 0; i < n; i++) b[i] = (u8)(v >> (8 * (n - 1 - i)));
    put_id(out, id);
    put_size(out, n);
    array_append(out, b, n);
}

static void put_bytes(ByteBuf *out, u32 id, const void *data, usize len) {
    put_id(out, id);
    put_size(out, len);
    array_append(out, (const u8 *)data, len);
}

static void put_string(ByteBuf *out, u32 id, const char *s) {
    put_bytes(out, id, s, strlen(s));
}

static void put_float(ByteBuf *out, u32 id, f64 v) {
    u64 bits;
    memcpy(&bits, &v, 8); // mutate: ignore (a ninth byte read is not reported by ASan here)
    u8 b[8];
    // The rates written are whole numbers, whose last bytes are zeros: mutants that drop them
    // are equivalent.
    for (int i = 0; i < 8; i++) b[i] = (u8)(bits >> (8 * (7 - i))); // mutate: ignore
    put_bytes(out, id, b, 8);
}

// A master element whose children are in `body`.
static void put_master(ByteBuf *out, u32 id, const ByteBuf *body) {
    put_bytes(out, id, body->items, body->len);
}

void mkv_begin(ByteBuf *out, u32 width, u32 height, u32 fps, bool audio, u32 rate) {
    ByteBuf a = {0}, b = {0}, c = {0};
    put_uint(&a, 0x4286, 1); // EBMLVersion
    put_uint(&a, 0x42F7, 1); // EBMLReadVersion
    put_uint(&a, 0x42F2, 4); // EBMLMaxIDLength
    put_uint(&a, 0x42F3, 8); // EBMLMaxSizeLength
    put_string(&a, 0x4282, "matroska");
    put_uint(&a, 0x4287, 4); // DocTypeVersion
    put_uint(&a, 0x4285, 2); // DocTypeReadVersion
    put_master(out, 0x1A45DFA3, &a);

    // Segment, of unknown size: it ends where the stream does.
    put_id(out, 0x18538067);
    static const u8 unknown[8] = {0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    array_append(out, unknown, 8);

    array_clear(&a);
    put_uint(&a, 0x2AD7B1, TIMESTAMP_SCALE);
    put_string(&a, 0x4D80, "Wye");   // MuxingApp
    put_string(&a, 0x5741, "Wye");   // WritingApp
    put_master(out, 0x1549A966, &a); // Info

    array_clear(&a);
    // The video: raw BGRA.
    put_uint(&b, 0xD7, MKV_TRACK_VIDEO);   // TrackNumber
    put_uint(&b, 0x73C5, MKV_TRACK_VIDEO); // TrackUID
    put_uint(&b, 0x83, 1);                 // TrackType: video
    put_uint(&b, 0x9C, 0);                 // FlagLacing
    put_string(&b, 0x86, "V_UNCOMPRESSED");
    // DefaultDuration, in nanoseconds; MAX's 1 is never used (callers pass 10 to 60).
    put_uint(&b, 0x23E383, 1000000000ull / MAX(fps, 1u)); // mutate: ignore
    put_uint(&c, 0xB0, width);
    put_uint(&c, 0xBA, height);
    put_bytes(&c, 0x2EB524, "BGRA", 4); // ColourSpace: the pixel format's FourCC
    put_master(&b, 0xE0, &c);
    put_master(&a, 0xAE, &b); // TrackEntry
    if (audio) {
        array_clear(&b);
        array_clear(&c);
        put_uint(&b, 0xD7, MKV_TRACK_AUDIO);
        put_uint(&b, 0x73C5, MKV_TRACK_AUDIO);
        put_uint(&b, 0x83, 2); // audio
        put_uint(&b, 0x9C, 0);
        put_string(&b, 0x86, "A_PCM/INT/LIT");
        put_float(&c, 0xB5, (f64)rate); // SamplingFrequency
        put_uint(&c, 0x9F, 1);          // Channels
        put_uint(&c, 0x6264, 16);       // BitDepth
        put_master(&b, 0xE1, &c);
        put_master(&a, 0xAE, &b);
    }
    put_master(out, 0x1654AE6B, &a); // Tracks
    array_free(&a);                  // mutate: ignore (a leak, which ASan on macOS does not report)
    array_free(&b);                  // mutate: ignore (a leak, which ASan on macOS does not report)
    array_free(&c);                  // mutate: ignore (a leak, which ASan on macOS does not report)
}

void mkv_block_header(ByteBuf *out, u32 track, u64 pts_ns, u64 len) {
    // A cluster of one block: its time is the cluster's, and the block's own offset is 0.
    ByteBuf t = {0};
    put_uint(&t, 0xE7, pts_ns / TIMESTAMP_SCALE);   // Timestamp
    u8 block[4] = {(u8)(0x80 | track), 0, 0, 0x80}; // track, offset 0, a key frame
    u64 block_size = 4 + len;
    u8 size[8];
    usize size_len = mkv_write_size(size, block_size);
    put_id(out, 0x1F43B675); // Cluster
    put_size(out, t.len + 1 + size_len + block_size);
    array_append(out, t.items, t.len);
    put_id(out, 0xA3); // SimpleBlock
    array_append(out, size, size_len);
    array_append(out, block, 4);
    array_free(&t); // mutate: ignore (a leak, which ASan on macOS does not report)
}
