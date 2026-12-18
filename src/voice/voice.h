// voice/voice: speech to text for dictation and spoken commands. Headless.
//
// The application records the microphone (platform/window), feeds the samples to a
// VoiceListener, which says when the person has stopped speaking, and sends what was said,
// as a WAV file, to a speech recognition server: whisper-server (whisper.cpp) that Wye runs
// on this machine (server.h), or a service that speaks OpenAI's /v1/audio/transcriptions.
// The text that comes back is either typed where the keyboard is (voice_dictation) or
// read as a command (voice_command_parse), which names one of Wye's actions.
//
//   settings.c    the "voice" settings and the table of models
//   audio.c       WAV files, and the listener that hears where speech starts and ends
//   transcribe.c  the request to the server and its answer
//   command.c     spoken commands, dictated text, the vocabulary hint
//   server.c      gets a model and keeps whisper-server running
#ifndef WYE_VOICE_H
#define WYE_VOICE_H

#include "base/array.h"
#include "base/arena.h"
#include "base/json.h"
#include "base/str.h"
#include "workspace/settings_schema.h"

#define VOICE_RATE 16000         // samples per second, mono, what Whisper is trained on
#define VOICE_FRAME 320          // 20 ms: the listener's unit
#define VOICE_MAX_SECONDS 600    // the most one recording may last
#define VOICE_NO_SPEECH_MS 10000 // without a word for this long, a recording is dropped
#define VOICE_HOLD_MS 400        // a shortcut held this long is push-to-talk
#define VOICE_TEXT_MAX 4096      // bytes of transcript kept
#define VOICE_TIMEOUT_MS 120000  // for an answer from the server

// --- settings and models (settings.c) ---------------------------------------------------

typedef struct VoiceModel {
    const char *name;
    const char *file, *url, *sha256; // the download
    u64 bytes;
    const char *size, *note; // for the person choosing
} VoiceModel;

u32 voice_model_count(void);
const VoiceModel *voice_model_at(u32 index);
const VoiceModel *voice_model_find(Str name);

// whisper-server itself: a build of whisper.cpp's release for a machine (Linux only: the
// project publishes none for macOS), or its source, which is compiled where there is none.
typedef struct VoiceServerBuild {
    const char *system, *machine; // as uname says: "Linux", "x86_64"; NULL for the source
    const char *file, *url, *sha256;
    u64 bytes;
    const char *top; // the folder the archive unpacks to
} VoiceServerBuild;

#define VOICE_SERVER_VERSION "b5907"
const VoiceServerBuild *voice_server_build(const char *system, const char *machine);
const VoiceServerBuild *voice_server_source(void);

typedef enum VoiceEngine { VOICE_ENGINE_WHISPER, VOICE_ENGINE_API } VoiceEngine;

// What a spoken command that matches nothing does.
typedef enum VoiceFallback {
    VOICE_FALLBACK_PALETTE, // the command palette opens with the words typed in it
    VOICE_FALLBACK_AGENT,   // the words are sent to the agent panel
    VOICE_FALLBACK_NONE,    // the status bar says it was not understood
} VoiceFallback;

// A phrase of the person's own: "phrase" -> action, with "{text}" at its end for words
// typed after the action runs.
typedef struct VoicePhrase {
    char *phrase; // normalised (see voice_normalize), without "{text}"
    char *action;
    bool has_text;
} VoicePhrase;

// A model for one language: "models": {"it": "large-v3-turbo-q5_0"}.
#define VOICE_LANGUAGE_MODELS 16
typedef struct VoiceLanguageModel {
    char language[4];
    char model[48];
} VoiceLanguageModel;

typedef struct VoiceSettings {
    bool enabled;
    VoiceEngine engine;
    char model[48];
    char language[16]; // "auto" or a code: "en", "it"
    bool download;
    char server_path[1024]; // whisper-server; empty: looked up in the PATH
    char model_path[1024];  // a ggml model file of the person's own, instead of `model`
    char api_url[512];      // the "api" engine's full address
    char api_model[64];
    char api_key_env[64]; // the variable that holds the key; empty: none sent
    u32 silence_ms;       // 0: a recording ends only when asked
    u32 max_seconds;
    VoiceFallback fallback;
    bool vocabulary; // names near the cursor go with the audio, as a hint
    // The recording device, by the name the system gives it; empty: the system's default.
    char microphone[128];
    // Models for some languages, used instead of `model` when that language is spoken.
    VoiceLanguageModel language_models[VOICE_LANGUAGE_MODELS];
    u32 language_model_count;
    VoicePhrase *phrases;
    u32 phrase_count;
    char error[200]; // what is wrong with the settings; empty when nothing
} VoiceSettings;

// `object` is the value of "voice" in the settings, or NULL. Always leaves usable values; a
// mistake is described in `error` and turns voice input off.
void voice_settings_parse(const JsonValue *object, VoiceSettings *out);
// Writes the members of "voice" for *s: parsing them gives *s back, when *s has no error.
void voice_settings_write(JsonWriter *w, const VoiceSettings *s);
// The rows of the members voice_settings_write writes, as keys under "voice".
const SettingRow *voice_settings_schema(u32 *count);
void voice_settings_free(VoiceSettings *s);
// Whether two settings run the same server (the rest can change under a running one).
bool voice_settings_same_server(const VoiceSettings *a, const VoiceSettings *b);
// The model for a language ("auto" or a code): its own from "models", else "model".
const char *voice_model_for(const VoiceSettings *s, const char *language);

// --- audio (audio.c) --------------------------------------------------------------------

// 16-bit PCM, mono, at `rate`.
void voice_wav_encode(const i16 *samples, usize count, u32 rate, ByteBuf *out);
// A WAV file of 8- or 16-bit PCM, one or two channels, 8 to 48 kHz, as mono samples at
// VOICE_RATE (malloc'd, the caller frees). The file is input from outside: anything else is
// a failure, with the reason in `error`.
bool voice_wav_decode(Str data, i16 **samples, usize *count, const char **error);

typedef enum VoiceListen {
    VOICE_LISTEN_GOING,
    VOICE_LISTEN_DONE,    // speech, then silence for silence_ms
    VOICE_LISTEN_FULL,    // max_seconds reached
    VOICE_LISTEN_NOTHING, // no speech at all for VOICE_NO_SPEECH_MS
} VoiceListen;

typedef struct VoiceListener {
    Array(i16) samples;
    u32 silence_ms, max_ms;
    i16 frame[VOICE_FRAME];
    u32 frame_len;
    u32 frames, speech_frames;
    u32 first_speech, last_speech; // frame indices, valid once speech_frames > 0
    u32 quiet_run;                 // frames of silence since the last speech
    f32 floor;                     // the background's loudness, as RMS
    f32 peak;                      // the loudest speech frame
    f32 level;                     // of the last frame, 0 to 1, for a meter
    VoiceListen state;
} VoiceListener;

// silence_ms 0: never ends by itself on silence, nor on the lack of speech.
void voice_listener_init(VoiceListener *l, u32 silence_ms, u32 max_seconds);
void voice_listener_free(VoiceListener *l);
VoiceListen voice_listener_feed(VoiceListener *l, const i16 *samples, usize count);
bool voice_listener_heard(const VoiceListener *l);
u32 voice_listener_ms(const VoiceListener *l);
// The part with speech in it, with a little silence around it: what is worth sending.
// Everything when no speech was told apart.
void voice_listener_speech(const VoiceListener *l, usize *start, usize *count);

// --- transcription (transcribe.c) -------------------------------------------------------

typedef struct VoiceRequest {
    VoiceEngine engine;
    Str url;       // whisper: "http://127.0.0.1:PORT/inference"; api: the endpoint
    Str model;     // api only
    Str api_key;   // api only; empty: no Authorization header
    Str language;  // "auto" or a code
    Str prompt;    // a hint of words to expect; may be empty
    Str wav;       // the audio
    bool via_curl; // tests
} VoiceRequest;

// The multipart body of a request and its Content-Type, in `arena`.
void voice_build_body(const VoiceRequest *req, Arena *arena, Str *body, Str *content_type);
// What the server answered: the text, or why there is none (in `arena`).
bool voice_parse_response(int status, Str body, Arena *arena, Str *text, Str *error);

typedef struct VoiceCall VoiceCall;
// Starts the request on a thread of its own; everything in req is copied. `wake` is called
// from that thread when there is something to poll for.
VoiceCall *voice_call_start(const VoiceRequest *req, void (*wake)(void *user), void *user);
// Main thread. False while the answer is still coming; true once it is over, with the text
// or the error (in `arena`).
bool voice_call_poll(VoiceCall *c, Arena *arena, Str *text, Str *error);
// The HTTP status of the answer; 0 while none has come, or when the server never answered.
int voice_call_status(const VoiceCall *c);
// Stops it and frees it. Safe at any time; NULL is ignored.
void voice_call_free(VoiceCall *c);

// --- commands and dictation (command.c) --------------------------------------------------

typedef enum VoiceCommandKind {
    VOICE_CMD_NONE,    // nothing was said
    VOICE_CMD_ACTION,  // run `action`, type `text` (if any) where it put the keyboard, run `then`
    VOICE_CMD_TYPE,    // type `text`
    VOICE_CMD_AGENT,   // send `text` to the agent
    VOICE_CMD_UNKNOWN, // nothing matched: `text` is what was said, for the fallback
} VoiceCommandKind;

typedef struct VoiceCommand {
    VoiceCommandKind kind;
    char action[128];
    char text[512];
    char then[64];
} VoiceCommand;

// Lower case, punctuation as spaces, one space between words. `map`, when given, receives
// for every byte of the result the offset in `s` it came from (s.len + 1 entries).
Str voice_normalize(Arena *arena, Str s, u32 **map);
// Reads a transcript as a command: the person's phrases first, then the built-in ones (in
// English and in Italian), then the name of an action said as words ("toggle soft wrap").
// `exists` says whether an action of that name exists.
void voice_command_parse(Str transcript, const VoiceSettings *settings,
                         bool (*exists)(const char *action), VoiceCommand *out);
// A transcript as text to type after the character `before` (0: none): annotations such as
// "[BLANK_AUDIO]" dropped, "new line" and "a capo" as line breaks, a space in front when
// the word would otherwise run into the one before.
Str voice_dictation(Arena *arena, Str transcript, u32 before);
// Names found in `text` around `cursor`, the nearest first, as a hint for the recogniser:
// "Names: buf_insert, AnchorSet." Empty when there are none.
Str voice_vocabulary(Arena *arena, Str text, u32 cursor);
// The actions the built-in phrases run ("" for those that type or ask the agent), so that
// the application can check that each exists.
u32 voice_builtin_count(void);
const char *voice_builtin_action(u32 index);
// A number said in words or in digits ("42", "forty two", "quarantadue"); false when it is not.
bool voice_parse_number(Str words, u32 *out);

// --- the status bar ---------------------------------------------------------------------

typedef enum VoiceSetupState {
    VOICE_SETUP_OFF,
    VOICE_SETUP_DOWNLOADING, // message: what
    VOICE_SETUP_BUILDING,    // whisper-server, from its source
    VOICE_SETUP_STARTING,
    VOICE_SETUP_READY,
    VOICE_SETUP_FAILED,
} VoiceSetupState;

typedef struct VoiceSetup {
    VoiceSetupState state;
    u32 percent;       // downloading
    char message[200]; // failed: why
} VoiceSetup;

#endif
