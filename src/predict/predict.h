// predict/predict: asks a local model for the next edit while the person types. Headless.
//
// The main thread tells the Predictor about every local edit and polls it once per loop
// with the document that has the keyboard. The Predictor keeps the history of edits, sends
// one request at a time to a server that speaks /v1/completions (llama-server), and turns
// a good answer into a prediction: changes anchored in the buffer, which the application
// shows and, when accepted, applies as an ordinary edit. Nothing of an answer enters the
// buffer by itself.
//
// models.c holds the table of models and the settings; server.c gets and runs the server.
#ifndef WYE_PREDICT_H
#define WYE_PREDICT_H

#include "base/json.h"
#include "predict/prompt.h"
#include "workspace/settings_schema.h"

#define PREDICT_MAX_FILE_BYTES MB(10)
#define PREDICT_TIMEOUT_MS 30000
#define PREDICT_REST_MS 300    // the cursor has rested: warm the server up
#define PREDICT_RETAKE_MS 2000 // without typing: take the excerpt again
#define PREDICT_MAX_OUTPUT_TOKENS 512
#define PREDICT_LOG_MAX 100
#define PREDICT_SLEEP_MS (600 * 1000)

// --- settings and models (models.c) --------------------------------------------------------

typedef struct PredictModel {
    const char *name;
    const char *file, *url, *sha256; // the download
    u64 bytes;
    PredictFormat format;
    u32 max_prompt_tokens, debounce_ms;
    const char *size, *speed, *note; // for the person choosing
} PredictModel;

u32 predict_model_count(void);
const PredictModel *predict_model_at(u32 index);
const PredictModel *predict_model_find(Str name);

// A build of llama-server for one kind of machine.
typedef struct PredictServerBuild {
    const char *system, *machine; // as uname says: "Darwin", "arm64"
    const char *file, *url, *sha256;
} PredictServerBuild;

#define PREDICT_SERVER_VERSION "b12977"
const PredictServerBuild *predict_server_build(const char *system, const char *machine);

typedef struct PredictSettings {
    bool enabled;
    bool subtle; // shown only while Alt is held
    char model[48];
    bool download;
    char server_path[1024];
    char **disabled_languages, **disabled_globs;
    u32 language_count, glob_count;
    // With "model": "custom".
    PredictFormat custom_format;
    u32 custom_max_prompt_tokens, custom_debounce_ms;
    char custom_model_path[1024]; // a GGUF file that Wye serves, or
    char custom_api_url[256];     // a server that is already running
    char custom_model[128];       // the name to send it
    char error[200];              // what is wrong with the settings; empty when nothing
} PredictSettings;

// `object` is the value of "edit_predictions" in the settings, or NULL. Always leaves
// usable values; a mistake is described in `error` and turns predictions off.
void predict_settings_parse(const JsonValue *object, PredictSettings *out);
// Writes the members of "edit_predictions" for *s: parsing them gives *s back, when *s has no
// error. The "custom" object is written whatever the model, with its values.
void predict_settings_write(JsonWriter *w, const PredictSettings *s);
void predict_settings_free(PredictSettings *s);
// The rows of the members predict_settings_write writes, as keys under "edit_predictions".
const SettingRow *predict_settings_schema(u32 *count);
bool predict_settings_same(const PredictSettings *a, const PredictSettings *b);
// Whether a file may be sent to the model: its language and its path are not turned off.
bool predict_settings_allow(const PredictSettings *s, Str language, Str path);

// "**" any folders, "*" within a name, "?" one character.
bool predict_glob_match(Str glob, Str path);
// "http://" on this machine only: 127.x.x.x, localhost or [::1].
bool predict_url_is_loopback(Str url);

// --- the engine -------------------------------------------------------------------------

typedef struct PredictConfig {
    char name[48]; // as shown: "sweep-1.5b"
    PredictFormat format;
    u32 max_prompt_tokens, debounce_ms;
    char url[256];         // "http://host:port", without a path
    char unix_socket[104]; // or a socket
    char model[128];       // sent as "model" when not empty
} PredictConfig;

// The document with the keyboard, as the engine sees it.
typedef struct PredictDoc {
    const void *id; // the same for the same document; never looked into
    Str path;       // as the model is told
    const Buffer *buf;
    u32 cursor;
} PredictDoc;

typedef enum PredictOutcome {
    PREDICT_PENDING,
    PREDICT_SHOWN,
    PREDICT_ACCEPTED,
    PREDICT_DISMISSED,
    PREDICT_REJECTED,  // the answer was no good (see the verdict)
    PREDICT_LATE,      // the text had changed
    PREDICT_CANCELLED, // an edit made it pointless
    PREDICT_FAILED,    // the server did not answer
    PREDICT_TIMED_OUT,
} PredictOutcome;

typedef struct PredictStats {
    u32 requests, shown, accepted, dismissed, rejected, late, cancelled, failed;
    u32 median_ms, p90_ms, median_first_ms; // of answers that arrived, among the last hundred
    u64 tokens_in, tokens_out;
    PredictVerdict last_verdict;
} PredictStats;

// One change of the prediction on screen, in the buffer as it is now.
typedef struct PredictShown {
    u32 start, end; // what it replaces
    Str text;       // with this (owned by the Predictor until the next call)
    u32 cursor;     // where the cursor goes in `text` when accepted
    u32 remaining;  // changes of this prediction not yet accepted, this one included
} PredictShown;

typedef struct Predictor Predictor;

// `wake` is called from another thread when there is something to poll for.
Predictor *predictor_new(void (*wake)(void *user), void *user);
void predictor_free(Predictor *p);
// The server to ask, or NULL for none: whatever was going on is dropped.
void predictor_configure(Predictor *p, const PredictConfig *config);
const PredictConfig *predictor_config(const Predictor *p);

// A local edit was made. `before` is the text it was made on; rows first to last of the
// text now hold what changed.
void predictor_edited(Predictor *p, const PredictDoc *doc, const Rope *before, u32 first_row,
                      u32 last_row, u64 now_ms);
// Something else changed a document's text (a remote edit, a reload, formatting): the
// typing before it and the typing after it are not one burst.
void predictor_interrupted(Predictor *p);
void predictor_closed(Predictor *p, const void *doc_id, Str path);

// Once per loop, with the document that may be predicted in or NULL. True when what is
// shown may have changed.
bool predictor_poll(Predictor *p, const PredictDoc *doc, u64 now_ms);
// When the next poll has something to do without anything arriving; 0 for never.
u64 predictor_next_ms(const Predictor *p);
// Asks now, without waiting for typing.
void predictor_ask(Predictor *p, u64 now_ms);

// The change to show: the nearest to the cursor of those left. False when there is none,
// or when the text no longer is what the prediction was made for (it is then dropped).
bool predictor_shown(Predictor *p, const PredictDoc *doc, PredictShown *out);
// How a change is put on the screen. An insertion that fits around the lines that are there
// is ghost text: the part that stays on the line of `start`, and whole lines above or below
// that line. Anything else (text replaced, or new lines in the middle of a line) is shown
// beside the text, in a box.
typedef struct PredictLayout {
    bool ghost;
    Str on_line; // ghost text at `start`; empty for none
    Str lines;   // ghost lines, without the newline that ends the last one
    u32 line_count;
    bool above; // the lines go above the line of `start`, not below it
} PredictLayout;

// `text` is the text the change is made on; the layout's strings are parts of `with`.
PredictLayout predict_layout(const Rope *text, u32 start, u32 end, Str with);

// The change predictor_shown gave is about to be applied whole by the caller.
void predictor_accept(Predictor *p, const PredictDoc *doc);
void predictor_dismiss(Predictor *p);

bool predictor_busy(const Predictor *p);
// Whether the server failed to answer since the last call (to say so once).
bool predictor_take_unreachable(Predictor *p, char *why, usize cap);
void predictor_stats(const Predictor *p, PredictStats *out);

// --- the status bar ------------------------------------------------------------------------

typedef enum PredictSetupState {
    PREDICT_SETUP_OFF,
    PREDICT_SETUP_DOWNLOADING,
    PREDICT_SETUP_STARTING,
    PREDICT_SETUP_READY,
    PREDICT_SETUP_FAILED,
} PredictSetupState;

typedef struct PredictSetup {
    PredictSetupState state;
    char name[48];
    u32 percent; // downloading
    u64 total_bytes;
    char message[200]; // failed: why
    bool sleeps;       // the server unloads the model when idle
} PredictSetup;

typedef enum PredictStatusTone {
    PREDICT_TONE_NORMAL,
    PREDICT_TONE_DIM,
    PREDICT_TONE_BAD
} PredictStatusTone;

// The text of the segment: full, or short for a narrow window. Empty when off. `p` may be
// NULL before the server is there.
PredictStatusTone predict_status(const Predictor *p, const PredictSetup *setup, u64 now_ms,
                                 bool narrow, char *out, usize cap);

#endif
