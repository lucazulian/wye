// Voice input on arbitrary bytes: what comes from outside is a WAV file (a script's audio)
// and a server's answer, whose text then goes through the command reader, the dictation and
// the vocabulary. None of them crashes, and what they make holds together: decoded audio
// encodes again to a file that decodes to the same samples, dictated text is valid UTF-8
// when the transcript is, and a command's words come from the transcript.
#include "base/arena.h"
#include "base/array.h"
#include "base/utf8.h"
#include "voice/voice.h"

#include <stdlib.h>
#include <string.h>

static bool all_exist(const char *name) {
    return name[0] == 't'; // a few names "exist", to reach that path
}

int LLVMFuzzerTestOneInput(const u8 *data, usize size);
int LLVMFuzzerTestOneInput(const u8 *data, usize size) {
    Str in = {(const char *)data, size};
    ArenaMark scratch = scratch_begin(NULL);

    i16 *samples;
    usize count;
    const char *error;
    if (voice_wav_decode(in, &samples, &count, &error)) {
        ASSERT(count <= (usize)VOICE_RATE * VOICE_MAX_SECONDS);
        ByteBuf wav = {0};
        voice_wav_encode(samples, count, VOICE_RATE, &wav);
        i16 *again;
        usize n;
        ASSERT(voice_wav_decode((Str){(const char *)wav.items, wav.len}, &again, &n, &error));
        ASSERT(n == count && (!n || !memcmp(again, samples, n * sizeof(i16))));
        free(again);
        array_free(&wav);
        VoiceListener l;
        voice_listener_init(&l, 500, 5);
        voice_listener_feed(&l, samples, count);
        usize start, len;
        voice_listener_speech(&l, &start, &len);
        ASSERT(start + len <= l.samples.len);
        voice_listener_free(&l);
        free(samples);
    }

    Str text, err;
    if (voice_parse_response(size ? 200 + data[0] % 300 : 200, in, scratch.arena, &text, &err)) {
        ASSERT(text.len <= VOICE_TEXT_MAX);
        ASSERT(utf8_valid(text));
    }

    // The bytes as a transcript.
    VoiceCommand c;
    voice_command_parse(in, NULL, all_exist, &c);
    ASSERT(strlen(c.text) < sizeof c.text && strlen(c.action) < sizeof c.action);
    u32 before = size ? data[size - 1] : 0;
    Str dictated = voice_dictation(scratch.arena, in, before);
    if (utf8_valid(in)) {
        ASSERT(utf8_valid(dictated));
        ASSERT(utf8_valid(str_from_cstr(c.text)));
    }
    Str hint = voice_vocabulary(scratch.arena, in, size ? data[0] * 31u : 0);
    ASSERT(hint.len <= 400);
    u32 number;
    voice_parse_number(in, &number);
    u32 *map;
    Str norm = voice_normalize(scratch.arena, in, &map);
    for (usize i = 0; i < norm.len; i++) ASSERT(map[i] < size);
    scratch_end(scratch);
    return 0;
}
