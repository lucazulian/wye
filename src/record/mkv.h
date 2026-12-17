// record/mkv: a Matroska stream of raw frames and raw audio, what the ffmpeg backend feeds
// ffmpeg on its stdin. Matroska carries a time with every frame, so a recording that writes a
// frame only when something changed keeps its timing, and the audio stays in step, through a
// single pipe. Nothing is compressed here: ffmpeg does that.
//
// The stream is written in order: mkv_begin once, then one block per frame or run of samples,
// each in a cluster of its own. The segment's size is left unknown, as for a live stream.
#ifndef WYE_RECORD_MKV_H
#define WYE_RECORD_MKV_H

#include "base/array.h"
#include "base/base.h"

enum { MKV_TRACK_VIDEO = 1, MKV_TRACK_AUDIO = 2 };

// The header, the segment's start and the tracks: video of width x height in BGRA, top row
// first, at most fps frames a second, and with `audio` 16-bit mono at `rate`. A frame is said to
// last 1/fps (DefaultDuration): what the last one lasts, whatever the gaps between the others.
void mkv_begin(ByteBuf *out, u32 width, u32 height, u32 fps, bool audio, u32 rate);
// What goes before a block's `len` bytes of data (a frame's width*height*4 bytes, or the
// samples in little-endian order), for `track`, at pts_ns. The data follows it unchanged.
void mkv_block_header(ByteBuf *out, u32 track, u64 pts_ns, u64 len);

// The size of an element's length as written: the bytes, and the value read back from them.
// For the tests; `len` is 1 to 8.
usize mkv_write_size(u8 *out, u64 value);
bool mkv_read_size(const u8 *in, usize cap, u64 *value, usize *len);

#endif
