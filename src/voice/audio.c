// WAV files, and the listener: where speech starts and ends in what the microphone gives.
#include "voice/voice.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// Quieter than this is never speech, whatever the room: about -36 dBFS.
#define SPEECH_MIN_RMS 500.0f
// Louder than the background by this much is speech.
#define SPEECH_OVER_FLOOR 3.0f
#define SPEECH_HEARD_FRAMES 5 // 100 ms of speech before a silence may end the recording
#define PAD_FRAMES 15         // 300 ms kept around the speech

static void put_u16(ByteBuf *b, u16 v) {
    u8 x[2] = {(u8)v, (u8)(v >> 8)};
    array_append(b, x, 2);
}

static void put_u32(ByteBuf *b, u32 v) {
    u8 x[4] = {(u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24)};
    array_append(b, x, 4);
}

void voice_wav_encode(const i16 *samples, usize count, u32 rate, ByteBuf *out) {
    u32 bytes = (u32)MIN(count, (usize)0x7fffffff / 2 - 64) * 2;
    array_append(out, (const u8 *)"RIFF", 4);
    put_u32(out, 36 + bytes);
    array_append(out, (const u8 *)"WAVEfmt ", 8);
    put_u32(out, 16);
    put_u16(out, 1); // PCM
    put_u16(out, 1); // mono
    put_u32(out, rate);
    put_u32(out, rate * 2);
    put_u16(out, 2);
    put_u16(out, 16);
    array_append(out, (const u8 *)"data", 4);
    put_u32(out, bytes);
    for (u32 i = 0; i < bytes / 2; i++) put_u16(out, (u16)samples[i]);
}

static u32 get_u32(const u8 *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static u16 get_u16(const u8 *p) {
    return (u16)(p[0] | p[1] << 8);
}

bool voice_wav_decode(Str data, i16 **samples, usize *count, const char **error) {
    *samples = NULL;
    *count = 0;
    const u8 *p = (const u8 *)data.ptr;
    if (data.len < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WAVE", 4) != 0) {
        *error = "not a WAV file";
        return false;
    }
    u16 format = 0, channels = 0, bits = 0;
    u32 rate = 0;
    bool has_fmt = false;
    const u8 *pcm = NULL;
    usize pcm_len = 0;
    usize at = 12;
    while (at + 8 <= data.len) {
        u32 size = get_u32(p + at + 4);
        usize body = at + 8;
        usize avail = data.len - body;
        if (!memcmp(p + at, "fmt ", 4)) {
            if (size < 16 || avail < 16) {
                *error = "the format chunk is too short";
                return false;
            }
            format = get_u16(p + body);
            channels = get_u16(p + body + 2);
            rate = get_u32(p + body + 4);
            bits = get_u16(p + body + 14);
            // WAVE_FORMAT_EXTENSIBLE: the real format is the first two bytes of the GUID.
            if (format == 0xFFFE && size >= 26 && avail >= 26) format = get_u16(p + body + 24);
            has_fmt = true;
        } else if (!memcmp(p + at, "data", 4)) {
            pcm = p + body;
            pcm_len = MIN((usize)size, avail); // a recording cut short is still read
            break;
        }
        if ((usize)size > avail) break;
        at = body + size + (size & 1);
    }
    if (!has_fmt || !pcm) {
        *error = "the WAV file has no format or no data";
        return false;
    }
    if (format != 1 || (bits != 16 && bits != 8) || channels < 1 || channels > 2 || rate < 8000 ||
        rate > 48000) {
        *error = "only 8- or 16-bit PCM, mono or stereo, 8 to 48 kHz";
        return false;
    }
    usize frame = (usize)channels * (bits / 8);
    usize frames = pcm_len / frame;
    if (frames > (usize)rate * VOICE_MAX_SECONDS) frames = (usize)rate * VOICE_MAX_SECONDS;
    usize n = (usize)((u64)frames * VOICE_RATE / rate);
    i16 *out = malloc(MAX(n, 1) * sizeof(i16));
    ASSERT(out);
    for (usize i = 0; i < n; i++) {
        // Nearest sample before, linearly towards the next: enough for speech.
        f64 pos = (f64)i * rate / VOICE_RATE;
        usize k = (usize)pos;
        f64 frac = pos - (f64)k;
        f64 v[2] = {0, 0};
        for (int j = 0; j < 2; j++) {
            usize idx = MIN(k + (usize)j, frames - 1);
            f64 sum = 0;
            for (u16 c = 0; c < channels; c++) {
                const u8 *s = pcm + idx * frame + (usize)c * (bits / 8);
                sum += bits == 16 ? (f64)(i16)get_u16(s) : ((f64)s[0] - 128.0) * 256.0;
            }
            v[j] = sum / channels;
        }
        f64 x = v[0] + (v[1] - v[0]) * frac;
        out[i] = (i16)CLAMP(lround(x), -32768, 32767);
    }
    *samples = out;
    *count = n;
    return true;
}

// --- the listener -----------------------------------------------------------------------

void voice_listener_init(VoiceListener *l, u32 silence_ms, u32 max_seconds) {
    *l = (VoiceListener){.silence_ms = silence_ms,
                         .max_ms = CLAMP(max_seconds, 1, VOICE_MAX_SECONDS) * 1000};
}

void voice_listener_free(VoiceListener *l) {
    array_free(&l->samples);
}

static void listen_frame(VoiceListener *l) {
    f64 sum = 0;
    for (u32 i = 0; i < VOICE_FRAME; i++) sum += (f64)l->frame[i] * l->frame[i];
    f32 rms = (f32)sqrt(sum / VOICE_FRAME);
    l->level = MIN(rms / 8000.0f, 1.0f);
    // The background is the quietest the frames have been lately: it follows any drop at
    // once and creeps up by 1% a frame, so a steady noise becomes the background within a
    // few seconds while the pauses between words keep it low. It starts as a quiet room.
    if (!l->frames) l->floor = SPEECH_MIN_RMS / SPEECH_OVER_FLOOR;
    l->floor = MIN(rms, l->floor * 1.01f);
    bool speech = rms >= MAX(SPEECH_MIN_RMS, l->floor * SPEECH_OVER_FLOOR);
    if (speech) {
        if (!l->speech_frames) l->first_speech = l->frames;
        l->last_speech = l->frames;
        l->speech_frames++;
        l->peak = MAX(l->peak, rms);
        l->quiet_run = 0;
    } else {
        l->quiet_run++;
    }
    l->frames++;
    u32 ms = l->frames * 20;
    bool ended = l->silence_ms && l->speech_frames >= SPEECH_HEARD_FRAMES &&
                 l->quiet_run * 20 >= l->silence_ms;
    // What seemed speech before the background was known, and is no louder than the
    // background turned out to be, was the background: a fan heard from the first frame.
    if (ended && l->peak < l->floor * SPEECH_OVER_FLOOR) {
        l->speech_frames = 0;
        l->peak = 0;
        ended = false;
    }
    if (ms >= l->max_ms) {
        l->state = VOICE_LISTEN_FULL;
    } else if (ended) {
        l->state = VOICE_LISTEN_DONE;
    } else if (l->silence_ms && l->speech_frames < SPEECH_HEARD_FRAMES &&
               ms >= VOICE_NO_SPEECH_MS) {
        l->state = VOICE_LISTEN_NOTHING;
    }
}

VoiceListen voice_listener_feed(VoiceListener *l, const i16 *samples, usize count) {
    for (usize i = 0; i < count && l->state == VOICE_LISTEN_GOING; i++) {
        array_push(&l->samples, samples[i]);
        l->frame[l->frame_len++] = samples[i];
        if (l->frame_len == VOICE_FRAME) {
            listen_frame(l);
            l->frame_len = 0;
        }
    }
    return l->state;
}

bool voice_listener_heard(const VoiceListener *l) {
    return l->speech_frames >= SPEECH_HEARD_FRAMES;
}

u32 voice_listener_ms(const VoiceListener *l) {
    return (u32)MIN((u64)l->samples.len * 1000 / VOICE_RATE, 0xffffffffu);
}

void voice_listener_speech(const VoiceListener *l, usize *start, usize *count) {
    *start = 0;
    *count = l->samples.len;
    if (!l->speech_frames) return;
    usize first = l->first_speech > PAD_FRAMES ? l->first_speech - PAD_FRAMES : 0;
    usize last = (usize)l->last_speech + 1 + PAD_FRAMES;
    usize from = MIN(first * VOICE_FRAME, l->samples.len);
    usize to = MIN(last * VOICE_FRAME, l->samples.len);
    *start = from;
    *count = to - from;
}
